#include "ScrollFollow.h"
#include "ScrollFollowDebug.h"
#include "../CV/VisualMotionTracker.h"
#include "../Graphics/FreezeCapture.h"
#include "../Drawing/Draw3/Draw3.Product.h"
#include "../Drawing/Draw3/Draw3.DiagnosticOutput.h"
#include "../../IdtState.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <cstdio>
#include <vector>

import Inkeys.UI.Freeze;
import Inkeys.UI.Bar;

namespace Inkeys::Business::ScrollFollow
{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
	namespace LiveTrace
	{
		namespace { std::atomic<std::shared_ptr<Observer>> observer; }
		void Install(std::shared_ptr<Observer> value) noexcept { observer.store(std::move(value), std::memory_order_release); }
	}
#endif
	namespace
	{
		namespace Draw = Inkeys::Drawing::Draw3;
		namespace Capture = Inkeys::Graphics::FreezeCapture;
		using Clock = std::chrono::steady_clock;
		std::atomic_bool shutdownRequested = false;
		struct Service;
		std::atomic<Service*> existingService = nullptr;
		// 显示侧运动模型：把间隔不均、频率低于显示刷新率的可信测量，变成任意时刻都能取值的连续位置。
		// 纯数值：不持锁、不读时钟，时间（秒）全部由调用方给出；位置单位与测量相同。
		struct MotionModel
		{
			// 外推提前量的上限：要盖住“采集到发布”的延迟再加一个测量间隔，否则两次测量之间会停顿，稳态下也一直落后。
			static constexpr double MaximumLead = 0.100;
			static constexpr double CorrectionTime = 0.040; // 纠偏按指数收敛的时间常数
			static constexpr double VelocityBlend = 0.6;    // 新速度样本的权重
			static constexpr double StopSpeed = 1.0;        // 低于此速度（像素/秒）视为静止
			static constexpr double StepDistance = 24.0;    // 从静止一步走出这么远时直接到位，不做平滑过渡
			static constexpr double GapReset = 0.25;        // 两次测量相隔超过这么久视为失测过：不跨越缺口估速，也不从旧位置平滑过渡
			static constexpr double MinimumInterval = 0.002; // 间隔短于此不估速，避免除以接近零的时间
			struct Point { double x = 0, y = 0; };
			bool valid = false;
			double time = 0, offsetTime = 0, stability = 0;
			Point position{}, velocity{}, offset{};
			int still = 0;
			[[nodiscard]] Point Evaluate(double now) const noexcept
			{
				if (!valid) return position;
				// 速度越稳定，敢用的提前量越多；没有新测量时最多外推到上限，之后停住，不会一直滑出去。
				const double lead = std::min(std::max(0.0, now - time), MaximumLead * stability);
				const double decay = std::exp(-std::max(0.0, now - offsetTime) / CorrectionTime);
				return { position.x + velocity.x * lead + offset.x * decay, position.y + velocity.y * lead + offset.y * decay };
			}
			// at：这次测量对应画面的采集时刻；now：当前时刻（测量到达时已经过了采集、追踪的延迟）。
			// 返回 false 表示这次测量没有被采用（数值非有限，或时间不晚于上一次）。
			bool Measure(double at, double x, double y, double now) noexcept
			{
				if (!std::isfinite(at) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(now)) return false;
				// 第一次测量，或失测了一段时间之后的第一次：直接到位，速度从头估起。
				if (!valid || at - time > GapReset) { *this = {}; valid = true; time = at; offsetTime = now; position = { x, y }; return true; }
				if (at <= time) return false;
				const double interval = at - time;
				if (interval < MinimumInterval) { position = { x, y }; return true; }
				const Point shown = Evaluate(now);
				const Point sample{ (x - position.x) / interval, (y - position.y) / interval };
				const double moved = std::hypot(x - position.x, y - position.y);
				const double before = std::hypot(velocity.x, velocity.y), after = std::hypot(sample.x, sample.y);
				still = moved < .01 ? still + 1 : 0;
				// 从静止一步走出很远：可能是没有过渡动画的滚动（走一步就停），也可能是快速滚动的第一帧，这一刻分不出来。
				// 两种情况都直接到位、暂不外推；速度照常记下，下一次测量若继续移动就开始外推，若停住则速度归零。
				const bool step = before < StopSpeed && moved >= StepDistance;
				if (still >= 2) { velocity = {}; stability = 0; }
				else
				{
					// 刚起步（此前没有速度）时还不外推；速度变化越大，提前量用得越少。
					const double change = std::hypot(sample.x - velocity.x, sample.y - velocity.y);
					stability = before < StopSpeed ? 0 : std::clamp(1 - 2 * change / std::max(before, after), 0.0, 1.0);
					// 起步时直接采用第一段速度，之后按权重平滑。
					velocity = before < StopSpeed ? sample : Point{ velocity.x + VelocityBlend * (sample.x - velocity.x), velocity.y + VelocityBlend * (sample.y - velocity.y) };
				}
				position = { x, y }; time = at; offset = {}; offsetTime = now;
				// 上面那种情况直接到位。其余情况记下“此刻正在显示的位置”与新估计之差，让它随时间收敛，纠偏时不来回跳。
				if (!step) { const Point fresh = Evaluate(now); offset = { shown.x - fresh.x, shown.y - fresh.y }; }
				return true;
			}
		};
		struct QueuedFrame
		{
			// 采集回调里拷出的工作区裁剪：紧凑 top-down BGRA，行距为宽×4。frame.bgra 不保留。
			Capture::Frame frame{};
			std::vector<std::uint32_t> pixels;
			int left = 0, top = 0, right = 0, bottom = 0; // 交付像素坐标下的工作区
			Clock::time_point queuedAt{};
			std::chrono::microseconds copy{};
			std::uint64_t overwritten = 0;
		};
		struct Context
		{
			std::shared_ptr<Draw::Follow::Channel> channel;
			CV::VisualMotionTracker tracker; // 仅追踪线程使用；测试端口下由投帧的调用线程使用。
			// 最新帧单槽：采集线程填好 spare 后与 slot 交换，追踪线程取走时与 working 交换；来不及处理的旧帧直接被覆盖。
			std::mutex slotMutex;
			std::condition_variable slotReady;
			QueuedFrame slot, spare, working; // spare 仅采集线程，working 仅追踪线程，slot 持锁访问
			bool pending = false, closed = false, synchronous = false;
			std::uint64_t overwritten = 0;
			std::uint64_t trackedSequence = 0; // 仅处理帧的线程：上一次交给 Tracker 或录制的采集序号
			// 运动模型及其发布状态：追踪线程写入测量，追踪线程与控制线程都可能发布，全部在 motionMutex 内。
			bool modelEnabled = false;
			std::mutex motionMutex;
			MotionModel motion;
			Draw::Follow::Identity motionIdentity{};
			double trustedX = 0, trustedY = 0, publishedX = 0, publishedY = 0;
			std::uint64_t measurementSequence = 0, publishSequence = 0, publishedMeasurement = 0;
			Clock::time_point measuredAt{}, evaluatedAt{};
			void Close() noexcept { { std::scoped_lock lock(slotMutex); closed = true; } slotReady.notify_all(); }
			std::atomic_bool initialized = false, tracking = false, paused = false;
			std::atomic_bool lost = false; // Tracker 最近一次结果处于丢失状态；仅用于业务状态显示，不停采集
			std::atomic<Debug::PauseCause> debugPauseCause = Debug::PauseCause::None;
			std::atomic_uint64_t captureSession = 0;
			std::uint64_t session = 0;
			std::mutex resultMutex;
			CV::MotionResult result{};
		};
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
		// 仅内部CLI替换外部边界；真实Tick/Frame/Tracker不替换，不创建HWND或控制线程。
		struct TestPorts
		{
			std::shared_ptr<Draw::Follow::Channel> channel = std::make_shared<Draw::Follow::Channel>();
			Capture::Snapshot capture{};
			Capture::FrameCallback callback;
			Draw::Shortcuts::Scope scope{};
			Clock::time_point now = Clock::time_point{} + std::chrono::seconds(100);
			std::uint64_t projection = 0, acknowledged = ~std::uint64_t{0}, acknowledgedRevision = 0, nextCapture = 11;
			unsigned holds = 0, starts = 0, stops = 0;
			bool available = true, beginAllowed = true, motionModel = false;
			Capture::StartStatus startStatus = Capture::StartStatus::Started;
		};
		thread_local TestPorts* testPorts = nullptr;
		thread_local Service* testService = nullptr;
#endif
		Clock::time_point Now() noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return testPorts->now;
#endif
			return Clock::now();
		}
		struct HostPort
		{
			std::shared_ptr<Draw::Follow::Channel> FollowChannel() const noexcept
			{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
				if (testPorts) return testPorts->channel;
#endif
				return Draw::ProductHost().FollowChannel();
			}
			bool BeginFollow(std::uint64_t session, const std::shared_ptr<Draw::Follow::Channel>& channel) const noexcept
			{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
				if (testPorts) return testPorts->beginAllowed && !testPorts->holds && channel == testPorts->channel && channel->Begin(session);
#endif
				return Draw::ProductHost().BeginFollow(session, channel);
			}
			void EndFollow(Draw::Follow::Disposition disposition, const std::shared_ptr<Draw::Follow::Channel>& channel = {}) const noexcept
			{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
				if (testPorts) { if (!channel || channel == testPorts->channel) { testPorts->channel->Seal(disposition); testPorts->channel->OwnerEnd(testPorts->channel->Read().session); } return; }
#endif
				Draw::ProductHost().EndFollow(disposition, channel);
			}
			bool HoldFollowAction(bool hold, const std::shared_ptr<Draw::Follow::Channel>& channel) const noexcept
			{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
				if (testPorts) { if (!channel || channel != testPorts->channel) return false; if (hold) ++testPorts->holds; else if (testPorts->holds) --testPorts->holds; return true; }
#endif
				return Draw::ProductHost().HoldFollowAction(hold, channel);
			}
		};
		Draw::Shortcuts::Scope CurrentScope() noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return testPorts->scope;
#endif
			return Draw::CaptureProductShortcutContext().scope;
		}
		Capture::Snapshot CaptureSnapshot() noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return testPorts->capture;
#endif
			return Capture::GetSnapshot();
		}
		Capture::StartResult StartCapture(Capture::FrameCallback callback) noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) { ++testPorts->starts; if (testPorts->startStatus != Capture::StartStatus::Started) return {testPorts->startStatus, 0}; testPorts->callback = std::move(callback); testPorts->capture = {}; testPorts->capture.ready = testPorts->capture.publishing = testPorts->capture.occupied = true; testPorts->capture.session = testPorts->nextCapture++; return {Capture::StartStatus::Started, testPorts->capture.session}; }
#endif
			return Capture::Start(std::move(callback));
		}
		void StopCapture(Capture::StopReason reason = Capture::StopReason::Requested) noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) { ++testPorts->stops; testPorts->capture.publishing = false; testPorts->capture.reason = reason; return; }
#endif
			Capture::Stop(reason);
		}
		void WakeHost() noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return;
#endif
			Draw::ProductHost().WakeFollow();
		}
		std::uint64_t ProjectionEpoch() noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return testPorts->projection;
#endif
			return ScrollFollowProjectionEpoch();
		}
		std::uint64_t Project(bool enabled) noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return testPorts->projection = ((testPorts->projection & ~std::uint64_t{1}) + 2) | (enabled ? 1u : 0u);
#endif
			return RequestScrollFollowProjection(enabled);
		}
		bool Acknowledged(std::uint64_t epoch, std::uint64_t revision = 0) noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return testPorts->acknowledged == epoch && testPorts->acknowledgedRevision >= revision;
#endif
			return ScrollFollowPresentationAcknowledged(epoch, revision);
		}
		void RefreshPresentation() noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return;
#endif
			RequestScrollFollowPresentationRefresh();
		}
		void RefreshUi() noexcept
		{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testPorts) return;
#endif
			// Host可先于Bar资源就绪；沿原刷新入口保留唤醒并保护未初始化的文字对象。
			Inkeys::UI::Bar::RefreshToolState();
		}
		bool Capability() noexcept
		{
			// 可选功能动态查询版本；不增加 Win7 缺失入口的硬导入。
			using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
			const auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
			OSVERSIONINFOW version{}; version.dwOSVersionInfoSize = sizeof(version);
			BOOL wow64 = FALSE;
			return fn && fn(&version) == 0 && (version.dwMajorVersion > 6 ||
				(version.dwMajorVersion == 6 && version.dwMinorVersion >= 3)) &&
				IsWow64Process(GetCurrentProcess(), &wow64) && !wow64;
		}
		std::atomic_bool diagnostics = false, verboseFrames = false;
		void Log(const char* event, std::uint64_t session) noexcept
		{
			if (diagnostics.load()) Draw::DiagnosticOutput::Printf(Draw::DiagnosticOutput::Stream::Error,
				"[ScrollFollow] event=%s session=%llu\n", event, static_cast<unsigned long long>(session));
		}
		void Track(const std::shared_ptr<Context>& context, const QueuedFrame& queued) noexcept;
		std::atomic_bool motionModel = true;
		double Seconds(Clock::time_point time) noexcept { return std::chrono::duration<double>(time.time_since_epoch()).count(); }
		struct Measurement { double x = 0, y = 0; std::uint64_t sequence = 0; Clock::time_point at{}; Draw::Follow::Identity identity{}; };
		// 置暂停与发布共用 motionMutex：发布在锁内检查暂停标志，置暂停也在锁内，检查之后、发布之前不会再插进一次暂停。
		void MarkPaused(Context& context) noexcept { std::scoped_lock lock(context.motionMutex); context.paused.store(true); }
		// 按当前时刻从运动模型取位置并发布；measurement 非空时先把这次测量写入模型。
		// 取时、写入、取值、发布都在同一把锁内：追踪线程与控制线程都会调用，序号更大的发布不能带着更早时刻的位置。
		// 位置与依据的测量都没有变化时不发布，静止时不反复唤醒绘制线程。
		bool PublishModel(const std::shared_ptr<Context>& context, const Measurement* measurement = nullptr) noexcept
		{
			{
				std::scoped_lock lock(context->motionMutex);
				// 暂停可能发生在这一帧的追踪计算期间；提交前再查一次。
				if (context->paused.load() || shutdownRequested.load(std::memory_order_acquire)) return false;
				const auto now = std::max(Now(), context->evaluatedAt);
				context->evaluatedAt = now;
				if (measurement && context->motion.Measure(Seconds(measurement->at), measurement->x, measurement->y, Seconds(now)))
				{
					context->trustedX = measurement->x; context->trustedY = measurement->y; context->measurementSequence = measurement->sequence;
					context->measuredAt = measurement->at; context->motionIdentity = measurement->identity;
				}
				if (!context->motion.valid) return false;
				const auto point = context->motion.Evaluate(Seconds(now));
				if (context->publishSequence && context->publishedMeasurement == context->measurementSequence
					&& std::abs(point.x - context->publishedX) < .01 && std::abs(point.y - context->publishedY) < .01) return false;
				Draw::Follow::Target target{ context->session, context->publishSequence + 1, context->motionIdentity, point.x, point.y };
				target.readCompletedAt = context->measuredAt;
				target.trustedX = context->trustedX; target.trustedY = context->trustedY;
				target.measurement = context->measurementSequence; target.predicted = true;
				// 在同一把锁内发布，两条线程的发布序号才不会乱序。
				if (!context->channel->Publish(target)) return false;
				++context->publishSequence; context->publishedX = point.x; context->publishedY = point.y;
				context->publishedMeasurement = context->measurementSequence;
			}
			WakeHost();
			return true;
		}
		// 采集回调（原 MagnifierThread）：只裁剪、拷贝、入槽，不在这里运行 Tracker。
		void Frame(const std::shared_ptr<Context>& context, const Capture::Frame& frame) noexcept
		{
			const auto owner = context->channel->Read();
			if (shutdownRequested.load(std::memory_order_acquire) || !owner.publishing || owner.session != context->session ||
				frame.session != context->captureSession.load(std::memory_order_acquire) || context->paused.load()) return;
			// 半分辨率后端交付的一个像素对应 2×2 个源像素；工作区换算到交付像素时向内取整。
			const int scale = frame.sourcePixelsPerPixelX >= 2 ? 2 : 1;
			const int left = std::max(0, (frame.geometry.workArea.left - frame.geometry.sourceRect.left + scale - 1) / scale);
			const int top = std::max(0, (frame.geometry.workArea.top - frame.geometry.sourceRect.top + scale - 1) / scale);
			const int right = std::min(frame.width, (frame.geometry.workArea.right - frame.geometry.sourceRect.left) / scale);
			const int bottom = std::min(frame.height, (frame.geometry.workArea.bottom - frame.geometry.sourceRect.top) / scale);
			if (right <= left || bottom <= top) { Debug::LatchPause(context->debugPauseCause, Debug::PauseCause::InvalidRoi); MarkPaused(*context); return; }
			const auto copyBegan = Clock::now();
			auto& spare = context->spare;
			const std::size_t rowPixels = static_cast<std::size_t>(right - left);
			try { spare.pixels.resize(rowPixels * static_cast<std::size_t>(bottom - top)); }
			catch (...) { Debug::LatchPause(context->debugPauseCause, Debug::PauseCause::ControlFailure); MarkPaused(*context); return; }
			const auto* source = reinterpret_cast<const std::uint8_t*>(frame.bgra.data());
			for (int row = top; row < bottom; ++row)
				std::memcpy(spare.pixels.data() + static_cast<std::size_t>(row - top) * rowPixels,
					source + static_cast<std::size_t>(row) * frame.strideBytes + static_cast<std::size_t>(left) * 4, rowPixels * 4);
			spare.frame = frame; spare.frame.bgra = {};
			spare.left = left; spare.top = top; spare.right = right; spare.bottom = bottom;
			spare.queuedAt = Clock::now();
			spare.copy = std::chrono::duration_cast<std::chrono::microseconds>(spare.queuedAt - copyBegan);
			if (context->synchronous) { spare.overwritten = 0; Track(context, spare); return; }
			{
				std::scoped_lock lock(context->slotMutex);
				if (context->closed) return;
				if (context->pending) ++context->overwritten;
				spare.overwritten = context->overwritten;
				std::swap(context->slot, spare);
				context->pending = true;
			}
			context->slotReady.notify_one();
		}
		// 追踪线程：等槽里出现新帧，取走后处理；会话结束时由 Close 唤醒退出。
		void TrackLoop(const std::shared_ptr<Context>& context) noexcept
		{
			for (;;)
			{
				{
					std::unique_lock lock(context->slotMutex);
					context->slotReady.wait(lock, [&] { return context->closed || context->pending; });
					if (context->closed) return;
					std::swap(context->slot, context->working);
					context->pending = false;
				}
				Track(context, context->working);
			}
		}
		void Track(const std::shared_ptr<Context>& context, const QueuedFrame& queued) noexcept
		{
			const auto& frame = queued.frame;
			const int left = queued.left, top = queued.top, right = queued.right, bottom = queued.bottom;
			// 排队期间会话可能已结束或暂停，处理前重新核对。
			const auto owner = context->channel->Read();
			if (shutdownRequested.load(std::memory_order_acquire) || !owner.publishing || owner.session != context->session ||
				frame.session != context->captureSession.load(std::memory_order_acquire) || context->paused.load()) return;
			const bool prescaled = frame.sourcePixelsPerPixelX >= 2;
			const std::size_t rowBytes = static_cast<std::size_t>(right - left) * 4;
			CV::MotionFrame input;
			input.image = { reinterpret_cast<const std::uint8_t*>(queued.pixels.data()),
				queued.pixels.size() * 4, rowBytes, right - left, bottom - top, CV::MotionPixelFormat::Bgra32 };
			// 半分辨率帧已是 Tracker 的处理分辨率；Tracker 输出仍是源像素，下面发布时不再乘比例。
			input.image.processingResolution = prescaled;
			input.timestampSeconds = std::chrono::duration<double>(frame.timestamp.time_since_epoch()).count();
			input.sequence = frame.sequence;
			input.inputLowInformation = frame.quality.status == Capture::QualityStatus::LowInformation;
			CV::MotionResult result;
			Debug::ChannelPtr debugChannel;
			Debug::WriteLease debugLease;
			std::optional<Debug::FrameMetadata> debugMetadata;
			double totalTrackerMs = 0;
			bool targetPublished = false;
			const auto prepareDebug = [&](Debug::Operation operation) noexcept
			{
				if (!Debug::Enabled() || !(debugChannel = Debug::Current())) return;
				auto& metadata = debugMetadata.emplace();
				metadata.identity = { debugChannel->Generation(), context->session, frame.session, frame.sequence, frame.geometry.displayGeneration };
				metadata.operation = operation; metadata.geometry = frame.geometry; metadata.quality = frame.quality; metadata.statistics = frame.statistics;
				metadata.roi = { left, top, right, bottom }; metadata.captureWidth = frame.width; metadata.captureHeight = frame.height;
				metadata.captureStrideBytes = frame.strideBytes; metadata.sourcePixelsPerPixelX = frame.sourcePixelsPerPixelX;
				metadata.sourcePixelsPerPixelY = frame.sourcePixelsPerPixelY; metadata.sampledAt = frame.timestamp; metadata.sampleInterval = frame.sampleInterval;
				metadata.slotCopy = queued.copy; metadata.slotOverwritten = queued.overwritten; metadata.previousSequence = context->trackedSequence;
				metadata.slotWait = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - queued.queuedAt);
				if (operation != Debug::Operation::AwaitTracking) debugLease = debugChannel->BeginFrame(metadata, input.image);
			};
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			auto operation = LiveTrace::Operation::AwaitTracking;
#endif
			if (!context->initialized.load())
			{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
				operation = LiveTrace::Operation::Initialize;
#endif
				prepareDebug(Debug::Operation::Initialize);
				const auto trackerBegan = debugChannel ? Clock::now() : Clock::time_point{};
				result = context->tracker.Initialize(input, debugLease.Tracker());
				if (debugChannel) totalTrackerMs = std::chrono::duration<double, std::milli>(Clock::now() - trackerBegan).count();
				if (debugChannel && debugMetadata) debugChannel->RecordInput(*debugMetadata, input, &result);
				if (result.accepted) context->initialized.store(true);
			}
			else if (context->tracking.load())
			{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
				operation = LiveTrace::Operation::Process;
#endif
				prepareDebug(Debug::Operation::Process);
				const auto trackerBegan = debugChannel ? Clock::now() : Clock::time_point{};
				result = context->tracker.Process(input, debugLease.Tracker());
				if (debugChannel) totalTrackerMs = std::chrono::duration<double, std::milli>(Clock::now() - trackerBegan).count();
				if (debugChannel && debugMetadata) debugChannel->RecordInput(*debugMetadata, input, &result);
				if (result.accepted)
				{
					const double x = result.total.x * (prescaled ? 1.0 : frame.sourcePixelsPerPixelX), y = result.total.y * (prescaled ? 1.0 : frame.sourcePixelsPerPixelY);
					if (context->modelEnabled)
					{
						// 测量交给运动模型，并立刻按当前时刻发布一次；两次测量之间由控制线程按节拍继续发布。
						const Measurement measurement{ x, y, frame.sequence, frame.timestamp, owner.identity };
						targetPublished = PublishModel(context, &measurement);
					}
					else
					{
						{
							// 与置暂停共用同一把锁，理由同 PublishModel。
							std::scoped_lock lock(context->motionMutex);
							if (!context->paused.load())
							{
								Draw::Follow::Target target{ context->session, frame.sequence, owner.identity, x, y };
								target.readCompletedAt = frame.timestamp;
								targetPublished = context->channel->Publish(target);
							}
						}
						if (targetPublished) WakeHost();
					}
				}
				context->lost.store(result.state == CV::MotionState::Lost);
				if (result.state == CV::MotionState::Paused)
				{
					Debug::LatchPause(context->debugPauseCause, Debug::PauseCause::TrackerPaused); MarkPaused(*context);
				}
			}
			else
			{
				prepareDebug(Debug::Operation::AwaitTracking);
				if (debugChannel && debugMetadata) debugChannel->RecordInput(*debugMetadata, input);
			}
			context->trackedSequence = frame.sequence;
			{ std::scoped_lock lock(context->resultMutex); context->result = result; }
			// AwaitTracking 没有执行 CV：仍保留原业务 store，但不能发布成假拒绝。
			if (debugChannel && debugMetadata && debugMetadata->operation != Debug::Operation::AwaitTracking)
			{
				debugChannel->RecordMotion(*debugMetadata, result, totalTrackerMs);
				(void)debugLease.Publish(targetPublished, totalTrackerMs);
			}
			// 原逐帧诊断只追加现成特征身份统计；relay代次本身不能证明初始点已全部离屏。
			if (verboseFrames.load()) Draw::DiagnosticOutput::Printf(Draw::DiagnosticOutput::Stream::Error,
				"[ScrollFollow] session=%llu capture_session=%llu frame=%llu accepted=%d reason=%s total_px=(%.4f,%.4f) confidence=%.4f inliers=%d fb_p95=%.4f residual_p95=%.4f coverage=(%.3f,%.3f) relay=%llu initial_survivors=%d added=%d retained=%d retired=%d pw_us=%lld attempted=%d forward=%d backward=%d fb_valid=%d point_inlier_ratio=%.6f spatial_inlier_ratio=%.6f survival_ratio=%.6f reference_cells=%d occupied_cells=%d inlier_cells=%d interior_cells=%d runner_up_ratio=%.6f affine_variation=%.6f affine_residual=%.6f reference_sequence=%llu consecutive_rejects=%d\n",
				static_cast<unsigned long long>(context->session), static_cast<unsigned long long>(frame.session),
				static_cast<unsigned long long>(frame.sequence), result.accepted, CV::MotionReasonName(result.reason), result.total.x, result.total.y, result.confidence, result.statistics.inliers,
				result.statistics.fbP95, result.statistics.residualP95, result.statistics.coverageX, result.statistics.coverageY,
				static_cast<unsigned long long>(result.statistics.relayGeneration), result.statistics.initialSurvivors, result.statistics.added, result.statistics.retained, result.statistics.retired,
				static_cast<long long>(frame.statistics.lastReadDuration.count()),
				result.statistics.attempted, result.statistics.forward, result.statistics.backward, result.statistics.fbValid,
				result.statistics.pointInlierRatio, result.statistics.spatialInlierRatio, result.statistics.survivalRatio,
				result.statistics.referenceCells, result.statistics.occupiedCells, result.statistics.inlierCells, result.statistics.interiorCells,
				result.statistics.runnerUpRatio, result.statistics.affineVariation, result.statistics.affineResidual,
				static_cast<unsigned long long>(result.statistics.referenceSequence), result.statistics.consecutiveRejects);
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (auto observer = LiveTrace::observer.load(std::memory_order_acquire))
				observer->Observe({context->session, frame.session, frame.geometry.displayGeneration,
					frame.geometry.sourceRect.left, frame.geometry.sourceRect.top, frame.width, frame.height,
					frame.geometry.sourceRect.left + left * (prescaled ? 2 : 1), frame.geometry.sourceRect.top + top * (prescaled ? 2 : 1),
					frame.geometry.sourceRect.right, frame.geometry.sourceRect.bottom,
					frame.geometry.workArea.left, frame.geometry.workArea.top, frame.geometry.workArea.right, frame.geometry.workArea.bottom,
					frame.sourcePixelsPerPixelX, frame.sourcePixelsPerPixelY}, operation, input, result);
#endif
		}
		struct Action { std::uint64_t id = 0; bool completed = false, gated = false, retired = false; std::uint64_t publishedRevision = 0; Draw::Shortcuts::Scope scope{}; std::shared_ptr<Draw::Follow::Channel> channel; };
		struct Service
		{
			std::mutex mutex;
			std::condition_variable wake;
			State state = State::Off;
			std::atomic<State> visibleState = State::Off;
			std::atomic_uint64_t visibleSession = 0;
			bool toggle = false, stop = false, shutdown = false, retired = false, serviceHold = false;
			std::uint64_t nextSession = 1, nextAction = 1, projection = 0;
			std::array<Action, 64> actions{};
			std::shared_ptr<Context> context;
			Clock::time_point started{}, nextStart{}, lastStatistics{};
			Capture::Statistics statistics{};
			EndReason stopReason = EndReason::Toggle;
			bool captureStarted = false, projected = false, restoring = false, cleanupLogged = false;
			std::jthread worker;
			// 追踪线程不归 Context 所有：它自己持有 Context，若由 Context 析构来等待它会变成自己等自己。
			std::jthread tracker;
			explicit Service(bool runWorker = true) { if (runWorker) { worker = std::jthread([this](std::stop_token token) { Run(token); }); existingService.store(this, std::memory_order_release); } }
			~Service()
			{
				if (existingService.load(std::memory_order_acquire) == this) existingService.store(nullptr, std::memory_order_release);
				worker.request_stop(); wake.notify_all();
				// 先等控制线程退出，再关闭帧槽；tracker 随成员析构退出。
				if (worker.joinable()) worker.join();
				if (context) context->Close();
			}
			void Change(State next) noexcept
			{
				if (state == next) return;
				// 会话回到 Off 后不再有帧需要处理，让追踪线程退出。
				if (next == State::Off && context) context->Close();
				state = next; visibleState.store(next); visibleSession.store(context ? context->session : 0);
				Log(next == State::Off ? "off" : next == State::Initializing ? "initializing" :
					next == State::Tracking ? "tracking" : next == State::Paused ? "paused" : next == State::Lost ? "lost" : "stopping", context ? context->session : 0);
				RefreshUi();
			}
			void StartTracker() noexcept
			{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
				// 测试端口下投一帧就要同步出结果，不启动线程；运动模型只在用例明确要求时打开。
				if (testPorts) { context->synchronous = true; context->modelEnabled = testPorts->motionModel; return; }
#endif
				context->modelEnabled = motionModel.load(std::memory_order_acquire);
				// 上一会话的线程在回到 Off 时已被关闭，这里的赋值只是回收它。线程建不起来时退回在采集线程上直接处理。
				try { tracker = std::jthread([context = context] { TrackLoop(context); }); }
				catch (...) { context->synchronous = true; }
			}
			void Run(std::stop_token token) noexcept
			{
				while (!token.stop_requested())
				{
					std::unique_lock lock(mutex);
					wake.wait_for(lock, std::chrono::milliseconds(16));
					if (token.stop_requested()) break;
					try { Tick(); if (shutdown) return; } catch (...) { if (context) Debug::LatchPause(context->debugPauseCause, Debug::PauseCause::ControlFailure); stop = true; Log("control-failure", context ? context->session : 0); }
				}
			}
			void PublishDebugStatus(const Debug::ChannelPtr& channel, const Capture::Snapshot* observedCapture = nullptr) noexcept
			{
				if (!channel || !channel->Active()) return;
				Debug::LiveStatus status;
				status.state = state; status.observedAt = Now();
				if (context)
				{
					status.businessSession = context->session; status.captureSession = context->captureSession.load(std::memory_order_acquire);
					status.awaitTracking = context->initialized.load() && !context->tracking.load() && state == State::Initializing;
					status.pauseCause = context->debugPauseCause.load(std::memory_order_acquire);
					const auto capture = observedCapture ? *observedCapture : CaptureSnapshot();
					status.ownsCapture = Draw::Follow::OwnsCaptureSession(captureStarted, status.captureSession, capture.session);
					if (status.ownsCapture) status.capture = capture;
					const auto owner = context->channel->Read();
					status.ownerLatestSequence = owner.latest.sequence; status.ownerAppliedSequence = owner.applied;
					status.appliedTiming = { owner.appliedTiming.sequence, owner.appliedTiming.readCompletedAt, owner.appliedTiming.publishedAt, owner.appliedTiming.appliedAt, owner.appliedTiming.presentedAt };
					status.presentedTiming = { owner.presentedTiming.sequence, owner.presentedTiming.readCompletedAt, owner.presentedTiming.publishedAt, owner.presentedTiming.appliedAt, owner.presentedTiming.presentedAt };
					status.viewportX = owner.viewportX; status.viewportY = owner.viewportY; status.viewportClamped = owner.clamped;
				}
				channel->UpdateStatus(status);
			}
			void Tick()
			{
				const auto now = Now();
				struct DebugOnExit
				{
					Service& service; Debug::ChannelPtr channel;
					~DebugOnExit() { if (channel) service.PublishDebugStatus(channel); }
				} debugOnExit{ *this, Debug::Enabled() ? Debug::Current() : Debug::ChannelPtr{} };
				const HostPort host;
				if (shutdownRequested.load(std::memory_order_acquire)) shutdown = true;
				if (shutdown)
				{
					StopCapture(Capture::StopReason::Shutdown);
					host.EndFollow(Draw::Follow::Disposition::Shutdown, context ? context->channel : nullptr);
					if (context) { context->tracking = false; MarkPaused(*context); }
					toggle = false; stop = false; Change(State::Off); return;
				}
				if (toggle)
				{
					toggle = false;
					if (state != State::Off) stop = true;
					else if (std::none_of(actions.begin(), actions.end(), [](const Action& a) { return a.id != 0; }) && Available())
					{
						auto candidate = std::make_shared<Context>(); candidate->channel = host.FollowChannel();
						candidate->session = nextSession++;
						if (host.BeginFollow(candidate->session, candidate->channel))
						{
							context = std::move(candidate); serviceHold = host.HoldFollowAction(true, context->channel);
							StartTracker();
							started = now; nextStart = now; captureStarted = projected = restoring = cleanupLogged = false;
							retired = false; stop = false; statistics = {}; Change(State::Initializing);
						}
					}
				}
				if (!context || state == State::Off)
				{
					if (context && captureStarted && !cleanupLogged)
					{
						const auto drained = CaptureSnapshot();
						if (drained.session == context->captureSession.load() && !drained.occupied && !drained.inFlight)
						{ cleanupLogged = true; Log("capture-drained", context->session); }
					}
					for (auto& action : actions) if (action.id && action.completed && (action.scope != CurrentScope() || Acknowledged(ProjectionEpoch(), action.publishedRevision)))
					{ const auto channel = action.channel; const bool gated = action.gated; action = {}; if (gated) host.HoldFollowAction(false, channel); }
					return;
				}
				const auto owner = context->channel->Read();
				const auto capture = CaptureSnapshot();
				const bool ownsCapture = Draw::Follow::OwnsCaptureSession(captureStarted, context->captureSession.load(), capture.session);
				if (owner.endQueued || owner.phase == Draw::Follow::Phase::Failed || owner.phase == Draw::Follow::Phase::Retired) stop = true;
				if (owner.disposition != Draw::Follow::Disposition::Restore || (ownsCapture && (capture.reason == Capture::StopReason::GeometryChanged ||
					capture.reason == Capture::StopReason::FreezeActive || capture.reason == Capture::StopReason::Shutdown || capture.reason == Capture::StopReason::Unavailable)))
				{
					// 仅保留本次 backend 的几何/失效故障；owner/Freeze 退休不能冒充捕获拒绝。
					if (debugOnExit.channel && ownsCapture && capture.statistics.apiFailures != statistics.apiFailures
						&& (capture.reason == Capture::StopReason::GeometryChanged || capture.reason == Capture::StopReason::Unavailable)
						&& (capture.failureStage == Capture::FailureStage::Begin || capture.failureStage == Capture::FailureStage::Update || capture.failureStage == Capture::FailureStage::Read))
						PublishDebugStatus(debugOnExit.channel, &capture);
					retired = true; stop = true;
					for (auto& action : actions) if (action.id) action.retired = true;
					host.EndFollow(Draw::Follow::Disposition::RetireScene, context->channel);
				}
				if (state == State::Initializing && !stop)
				{
					if (owner.phase == Draw::Follow::Phase::Active && !captureStarted && now >= nextStart)
					{
						const auto result = StartCapture([context = context](const Capture::Frame& frame) { Frame(context, frame); });
						captureStarted = result.status == Capture::StartStatus::Started;
						if (captureStarted) context->captureSession.store(result.session, std::memory_order_release);
						nextStart = now + std::chrono::milliseconds(80);
					}
					if (context->initialized.load() && !projected)
					{ projection = Project(true); projected = true; }
					if (projected && Acknowledged(projection))
					{ context->tracking = true; statistics = ownsCapture ? capture.statistics : Capture::Statistics{}; Change(State::Tracking); }
					if (now - started > std::chrono::seconds(5)) { Debug::LatchPause(context->debugPauseCause, Debug::PauseCause::InitializationTimeout); Log("initialization-timeout", context->session); stop = true; }
				}
				if ((state == State::Tracking || state == State::Lost || state == State::Paused) && !stop && ownsCapture)
				{
					// Capture 仅将无效缓冲/近黑列为质量故障；低信息及短时失配由 Tracker 独立判断与恢复。
					if (capture.statistics.rejected != statistics.rejected)
					{
						Debug::LatchPause(context->debugPauseCause, capture.failureStage != Capture::FailureStage::Quality
							&& capture.statistics.apiFailures != statistics.apiFailures ? Debug::PauseCause::CaptureApi : Debug::PauseCause::CaptureQuality);
						MarkPaused(*context); Log("capture-invalid", context->session);
					}
					if (capture.statistics.apiFailures != statistics.apiFailures || !capture.publishing || owner.clamped)
					{
						const auto cause = capture.statistics.apiFailures != statistics.apiFailures ? Debug::PauseCause::CaptureApi
							: !capture.publishing ? (capture.reason == Capture::StopReason::StartupTimeout ? Debug::PauseCause::CaptureStartupTimeout
								: capture.reason == Capture::StopReason::ResultTimeout ? Debug::PauseCause::CaptureResultTimeout : Debug::PauseCause::CaptureUnavailable)
							: Debug::PauseCause::ViewportClamped;
						Debug::LatchPause(context->debugPauseCause, cause);
						MarkPaused(*context); if (state != State::Paused) Log(owner.clamped ? "viewport-clamped" : "capture-unavailable", context->session);
					}
					statistics = capture.statistics;
					if (context->paused.load())
					{
						context->tracking = false;
						// Stop 后原 worker 的 End 可覆盖最近故障；先保留本次判定所用的真实快照。
						if (debugOnExit.channel && capture.failureStage != Capture::FailureStage::None)
							PublishDebugStatus(debugOnExit.channel, &capture);
						StopCapture(); Change(State::Paused);
					}
					// 丢失不是暂停：采集与追踪照常，只是没有新位移；Tracker 重新对上后回到跟踪。
					else if (state == State::Tracking && context->lost.load()) Change(State::Lost);
					else if (state == State::Lost && !context->lost.load()) Change(State::Tracking);
				}
				// 两次测量之间由这里按控制线程的节拍补帧；位置没有变化时 PublishModel 自己会跳过。
				if (state == State::Tracking && !stop && context->modelEnabled && context->tracking.load() && !context->paused.load())
					(void)PublishModel(context);
				if (stop && state != State::Stopping)
				{
					Log(stopReason == EndReason::ToolIntent ? "end-tool-intent" : stopReason == EndReason::Freeze ? "end-freeze" : stopReason == EndReason::Workspace ? "end-workspace" : stopReason == EndReason::CanvasCommand ? "end-canvas-command" : "end-toggle", context->session);
					context->tracking = false; host.EndFollow(retired ? Draw::Follow::Disposition::RetireScene : Draw::Follow::Disposition::Restore, context->channel);
					StopCapture(); stop = false; Change(State::Stopping);
				}
				if (state == State::Stopping)
				{
					const auto end = context->channel->Read();
					if (!restoring && (end.phase == Draw::Follow::Phase::Presented || end.phase == Draw::Follow::Phase::Failed || end.phase == Draw::Follow::Phase::Retired || retired))
					{ projection = Project(false); restoring = true; }
					if (restoring && (retired || Acknowledged(projection)))
					{
						context->channel->Handoff(context->session); WakeHost();
						if (retired || !context->channel->Blocked())
						{
							if (serviceHold) { host.HoldFollowAction(false, context->channel); serviceHold = false; }
							stop = false; Change(State::Off);
						}
					}
				}
				if (diagnostics.load() && now - lastStatistics >= std::chrono::seconds(1))
				{
					lastStatistics = now;
					CV::MotionResult motion; { std::scoped_lock resultLock(context->resultMutex); motion = context->result; }
					Draw::DiagnosticOutput::Printf(Draw::DiagnosticOutput::Stream::Error,
						"[ScrollFollow] stats session=%llu capture=%llu rejected=%llu api_failures=%llu owner_seq=%llu viewport_px=(%.3f,%.3f) reason=%s confidence=%.3f tracked=%d inliers=%d fb_p95=%.3f residual_p95=%.3f coverage=(%.3f,%.3f) relay=%llu pw_us=%lld occupied=%d inflight=%d clamp=%d\n",
						static_cast<unsigned long long>(context->session), static_cast<unsigned long long>(capture.statistics.accepted),
						static_cast<unsigned long long>(capture.statistics.rejected), static_cast<unsigned long long>(capture.statistics.apiFailures),
						static_cast<unsigned long long>(owner.applied), owner.viewportX, owner.viewportY, CV::MotionReasonName(motion.reason), motion.confidence,
						motion.statistics.fbValid, motion.statistics.inliers, motion.statistics.fbP95, motion.statistics.residualP95,
						motion.statistics.coverageX, motion.statistics.coverageY, static_cast<unsigned long long>(motion.statistics.relayGeneration),
						static_cast<long long>(capture.statistics.lastReadDuration.count()), capture.occupied, capture.inFlight, owner.clamped);
				}
			}
		};
		Service& Get() {
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (testService) return *testService;
#endif
			static Service service; return service;
		}
	}
	bool Available() noexcept
	{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
		if (testPorts) return !shutdownRequested.load() && testPorts->available && !testPorts->capture.occupied;
#endif
		const auto capture = CaptureSnapshot();
		static const bool capable = Capability();
		return !shutdownRequested.load(std::memory_order_acquire) && capable && Draw::ProductRunning() && capture.ready && !capture.occupied && !Inkeys::UI::Freeze::IsActive() &&
			Draw::ProductHost().ProductBridge().Snapshot().workspace == Draw::Bridge::Workspace::Desktop;
	}
	Snapshot GetSnapshot() noexcept { auto& s = Get(); return {s.visibleState.load(), s.visibleSession.load(), Available()}; }
	void RequestToggle() noexcept { if (shutdownRequested.load()) return; auto& s = Get(); {std::scoped_lock lock(s.mutex); if (!s.shutdown) s.toggle = !s.toggle;} s.wake.notify_all(); }
	void RequestStop(EndReason reason) noexcept
	{
		auto& s = Get(); {std::scoped_lock lock(s.mutex); s.toggle = false; s.stop = true; s.stopReason = reason;
			if (s.context && s.state != State::Off) HostPort{}.EndFollow(Draw::Follow::Disposition::Restore, s.context->channel);
			StopCapture(); } s.wake.notify_all();
	}
	ActionPreparation PrepareAction(EndReason reason) noexcept
	{
		if (shutdownRequested.load()) return {{}, ActionState::Retired};
		auto& s = Get(); std::scoped_lock lock(s.mutex);
		if (s.shutdown || (s.retired && s.state != State::Off)) return {{}, ActionState::Retired};
		for (auto& action : s.actions) if (!action.id)
		{
			action = {s.nextAction++, false, false}; action.scope = CurrentScope(); action.channel = s.context ? s.context->channel : HostPort{}.FollowChannel(); if (s.state != State::Off) action.gated = HostPort{}.HoldFollowAction(true, action.channel);
			if (s.state != State::Off) { s.stop = true; s.stopReason = reason; HostPort{}.EndFollow(Draw::Follow::Disposition::Restore, s.context->channel); StopCapture(); s.wake.notify_all(); }
			return {{action.id}, s.state == State::Off ? ActionState::Ready : ActionState::Pending};
		}
		return {};
	}
	ActionState PollAction(ActionTicket ticket) noexcept
	{
		if (shutdownRequested.load(std::memory_order_acquire)) return ActionState::Retired;
		auto& s = Get(); std::scoped_lock lock(s.mutex);
		if (s.shutdown || (s.retired && s.state != State::Off)) return ActionState::Retired;
		for (const auto& a : s.actions) if (a.id == ticket.id && ticket.id)
			return a.retired || a.scope != CurrentScope() ? ActionState::Retired : s.state == State::Off ? ActionState::Ready : ActionState::Pending;
		return ActionState::Failed;
	}
	void CompleteAction(ActionTicket ticket, std::uint64_t publishedStateRevision) noexcept
	{
		auto& s = Get(); std::scoped_lock lock(s.mutex);
		for (auto& a : s.actions) if (a.id == ticket.id && ticket.id) { a.completed = true; a.publishedRevision = publishedStateRevision; RefreshPresentation(); }
		s.wake.notify_all();
	}
	void CancelAction(ActionTicket ticket) noexcept
	{
		auto& s = Get(); std::scoped_lock lock(s.mutex);
		for (auto& a : s.actions) if (a.id == ticket.id && ticket.id) { const auto channel = a.channel; const bool gated = a.gated; a = {}; if (gated) HostPort{}.HoldFollowAction(false, channel); }
	}
	void RetireScene(EndReason reason) noexcept
	{
		auto& s = Get(); {std::scoped_lock lock(s.mutex); s.toggle = false; for (auto& action : s.actions) if (action.id) action.retired = true; if (s.state != State::Off) {s.retired = true; s.stop = true; s.stopReason = reason;
			HostPort{}.EndFollow(Draw::Follow::Disposition::RetireScene, s.context->channel); } StopCapture(); } s.wake.notify_all();
	}
	void RequestShutdownNoWait() noexcept
	{
		shutdownRequested.store(true, std::memory_order_release);
		if (auto* service = existingService.load(std::memory_order_acquire)) service->wake.notify_all();
	}
	void RequestShutdown() noexcept
	{
		RequestShutdownNoWait();
		HostPort{}.EndFollow(Draw::Follow::Disposition::Shutdown);
		StopCapture(Capture::StopReason::Shutdown);
	}
	void SetDiagnostics(bool enabled, bool verbose) noexcept { diagnostics = enabled; verboseFrames = enabled && verbose; }
	void SetMotionModel(bool enabled) noexcept { motionModel.store(enabled, std::memory_order_release); }

	int RunScrollFollowControlTests() noexcept
	{
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
		int failures = 0;
		const auto check = [&](bool condition, const char* label)
		{ if (!condition) { ++failures; std::fprintf(stderr, "[ScrollFollowControl] FAIL %s\n", label); } };
		struct DebugScope
		{
			Debug::ChannelPtr channel = Debug::Activate();
			~DebugScope() { Debug::Deactivate(channel); }
		};
		// 本接缝只在当前CLI线程生效；没有替换普通进程绑定、启动Host、窗口或控制worker。
		struct Environment
		{
			TestPorts ports;
			Service service{false};
			bool previousShutdown = shutdownRequested.exchange(false);
			Environment() { testPorts = &ports; testService = &service; ports.scope.hostGeneration = 1; ports.scope.pageEpoch = 1; }
			~Environment() { testService = nullptr; testPorts = nullptr; shutdownRequested = previousShutdown; }
			void Begin()
			{
				RequestToggle(); service.Tick();
				Draw::Follow::Identity identity;
				identity.host = ports.scope.hostGeneration; identity.scene = 7; identity.device = 3;
				identity.workspace[0] = 13; identity.page[0] = 17; identity.width = 640; identity.height = 480;
				ports.channel->OwnerBegin(service.context->session, identity, 40, 60); service.Tick();
			}
			void Emit(unsigned sequence, int dx = 0, unsigned seed = 0, bool blank = false, std::uint64_t captureSession = 0)
			{
				std::vector<std::uint32_t> pixels(640 * 480);
				for (int y = 0; y < 480; ++y) for (int x = 0; x < 640; ++x)
				{
					std::uint32_t value = static_cast<std::uint32_t>((x - dx + 4096) / 4) * 0x9e3779b9u ^ static_cast<std::uint32_t>(y / 4) * 0x85ebca6bu ^ seed;
					value ^= value >> 16; value *= 0x7feb352du; value ^= value >> 15;
					const auto gray = blank ? 255u : 20u + value % 216u;
					pixels[static_cast<std::size_t>(y) * 640 + x] = 0xff000000u | gray * 0x010101u;
				}
				Capture::Frame frame;
				frame.bgra = pixels; frame.width = 640; frame.height = 480; frame.strideBytes = 640 * 4;
				frame.geometry = {{0,0,640,480},{0,0,640,480},{16,24,624,456},1,640,480};
				frame.timestamp = ports.now + std::chrono::milliseconds(sequence * 50);
				frame.sequence = sequence; frame.session = captureSession ? captureSession : ports.capture.session;
				frame.quality.status = blank ? Capture::QualityStatus::LowInformation : Capture::QualityStatus::Valid;
				if (ports.callback) ports.callback(frame);
			}
			void Track() { Begin(); Emit(1); service.Tick(); ports.acknowledged = ports.projection; service.Tick(); }
			void PresentEnd()
			{
				const auto state = ports.channel->Read();
				if (const auto final = ports.channel->Pending(true))
					ports.channel->Applied(final->session, final->sequence, state.baseX-final->x, state.baseY-final->y, false);
				ports.channel->Presented(state.session);
			}
			void End()
			{
				service.Tick(); PresentEnd(); service.Tick();
				ports.acknowledged = ports.projection; service.Tick(); ports.channel->BarrierReady(); service.Tick();
			}
		};
		try
		{
			{
				// 运动模型（纯数值）。测量每 1/30 秒一次，到达时已过去 40 毫秒；按 1/60 秒取值，与真实轨迹比较。
				// worst：起步 0.5 秒之后的最大偏差；hold：同样条件下“收到测量才动”的最大偏差；beyond：越过终点的最大量；
				// backward：相邻两次取值之间往回走的最大量（轨迹单调向前时应为零，说明纠偏没有造成来回跳）。
				struct Outcome { double worst = 0, hold = 0, beyond = 0, last = 0, backward = 0; };
				const auto simulate = [](const auto& truth, double duration, double silentAfter = 1e9)
				{
					Outcome outcome; MotionModel model; double nextMeasure = 0, held = 0;
					const double end = truth(duration);
					for (double now = 0; now <= duration + 1e-9; now += 1.0 / 60)
					{
						while (nextMeasure + .040 <= now + 1e-9 && nextMeasure <= silentAfter)
						{ model.Measure(nextMeasure, 0, truth(nextMeasure), nextMeasure + .040); held = truth(nextMeasure); nextMeasure += 1.0 / 30; }
						if (!model.valid) continue;
						const double value = model.Evaluate(now).y;
						outcome.backward = std::max(outcome.backward, outcome.last - value);
						outcome.last = value;
						if (now >= .5) { outcome.worst = std::max(outcome.worst, std::abs(outcome.last - truth(now))); outcome.hold = std::max(outcome.hold, std::abs(held - truth(now))); }
						outcome.beyond = std::max(outcome.beyond, outcome.last - end);
					}
					return outcome;
				};
				const auto steady = simulate([](double t) { return 600 * t; }, 1.5);
				check(steady.worst <= 1 && steady.hold >= 30 && steady.backward <= .01, "model follows constant speed within a pixel, never stepping back, where holding lags by tens");
				const auto fast = simulate([](double t) { return 2400 * t; }, 1.5);
				check(fast.worst <= 1 && fast.hold >= 120 && fast.backward <= .01, "fast scrolling that starts from rest is not mistaken for a step");
				const auto glide = simulate([](double t) { return 900 * (1 - std::exp(-t / .5)); }, 3.0);
				check(glide.worst <= .5 * glide.hold && glide.beyond <= 1 && std::abs(glide.last - 900 * (1 - std::exp(-3.0 / .5))) <= 1,
					"model halves the lag of a decelerating glide and does not pass the resting position");
				const auto halt = simulate([](double t) { return 600 * std::min(t, .75); }, 1.5);
				check(halt.beyond <= 600 * .08 && std::abs(halt.last - 450) <= 1, "abrupt stop overshoot is bounded by the pipeline delay and settles back");
				const auto jump = simulate([](double t) { return t < .75 ? 0.0 : 120.0; }, 1.5);
				check(jump.beyond <= .01 && std::abs(jump.last - 120) <= .01, "a step from rest lands exactly without overshoot");
				const auto turn = simulate([](double t) { return t < .75 ? 600 * t : 450 - 600 * (t - .75); }, 1.5);
				check(turn.worst <= turn.hold + 600 * .08 && std::abs(turn.last) <= 1, "a full-speed reversal stays bounded and converges again");
				// 丢失：0.5 秒之后不再有测量，位置最多外推到提前量上限就停住。
				MotionModel lost;
				for (double at = 0; at <= .5; at += 1.0 / 30) (void)lost.Measure(at, 0, 600 * at, at + .040);
				const double frozen = lost.Evaluate(.8).y;
				check(std::abs(frozen - lost.Evaluate(2.0).y) <= .01 && frozen <= lost.position.y + 600 * MotionModel::MaximumLead + 1, "without measurements the model freezes after the lead limit");
				// 失测两秒后的第一次测量：直接到位，不带旧速度，也不从冻结的位置平滑过渡。
				check(lost.Measure(2.5, 0, 5000, 2.54) && lost.Evaluate(2.54).y == 5000 && lost.Evaluate(2.6).y == 5000, "the first measurement after a gap lands exactly and carries no stale velocity");
				// 非有限值、时间不晚于上一次的测量不被采用；间隔极短时不估速。
				MotionModel guarded; (void)guarded.Measure(1, 0, 10, 1.04);
				check(!guarded.Measure(1, 0, 20, 1.05) && !guarded.Measure(.9, 0, 20, 1.05) && !guarded.Measure(1.1, 0, std::nan(""), 1.14)
					&& guarded.Measure(1.0005, 0, 12, 1.05) && std::isfinite(guarded.Evaluate(1.2).y) && std::abs(guarded.Evaluate(1.2).y) < 1000,
					"non-finite, stale and near-simultaneous measurements cannot corrupt the model");
			}
			{
				// 运动模型接入：发布序号由模型自己递增并注明依据的测量；会话结束的终值取可信测量，不取外推值。
				Environment e; e.ports.motionModel = true; e.Track();
				e.Emit(2, 4); e.service.Tick();
				const auto first = e.ports.channel->Read().latest;
				check(e.service.context->modelEnabled && first.predicted && first.measurement == 2 && first.sequence >= 1,
					"model publishes with its own sequence and names the measurement");
				e.Emit(3, 8); e.Emit(4, 12);
				// 帧时间戳是 now 之后 50 毫秒的倍数；把时钟拨到最后一帧之后，才有真正的提前量。
				e.ports.now += std::chrono::milliseconds(4 * 50 + 30); e.service.Tick();
				const auto second = e.ports.channel->Read().latest;
				check(second.predicted && second.measurement == 4 && second.sequence > first.sequence
					&& std::hypot(second.x - second.trustedX, second.y - second.trustedY) > .5, "tick publishes an extrapolated position ahead of the last measurement");
				// 外推出来的位置已经被应用之后再结束：终值仍取可信测量，并且带着更大的序号被重新应用。
				e.ports.channel->Applied(second.session, second.sequence, 0, 0, false);
				RequestStop(EndReason::Toggle);
				const auto sealed = e.ports.channel->Read();
				const auto final = e.ports.channel->Pending(true);
				check(!sealed.final.predicted && sealed.final.x == second.trustedX && sealed.final.y == second.trustedY
					&& sealed.final.sequence == sealed.latest.sequence + 1 && final && final->x == second.trustedX,
					"session end re-applies the trusted measurement rather than the extrapolated position");
				const auto publishedBefore = e.service.context->publishSequence;
				e.ports.now += std::chrono::milliseconds(16);
				check(!PublishModel(e.service.context) && e.service.context->publishSequence == publishedBefore && e.ports.channel->Read().latest.sequence == sealed.latest.sequence,
					"a publish after the seal is refused and leaves the sequence untouched");
				e.End();
				check(e.service.state == State::Off, "model session ends through the existing barrier");
			}
			{
				DebugScope debug; Environment e;
				check(debug.channel != nullptr, "debug model enabled without HWND");
				e.ports.capture.reason = Capture::StopReason::GeometryChanged; e.ports.capture.session = 9;
				e.ports.startStatus = Capture::StartStatus::NotReady; e.Begin();
				check(e.service.state == State::Initializing && !e.service.captureStarted && e.ports.holds == 1, "old Capture reason cannot retire new Initialize");
				e.ports.now += std::chrono::milliseconds(100); e.ports.startStatus = Capture::StartStatus::Started; e.service.Tick();
				e.Emit(1,0,0,true); e.service.Tick();
				check(!e.service.context->initialized && e.service.state == State::Initializing, "rejected F0 stays in warmup");
				e.Emit(2,0,0,false,9); check(!e.service.context->initialized, "wrong Capture session frame ignored");
				e.Emit(3); e.service.Tick();
				check(e.service.context->initialized && e.service.projected && e.service.state == State::Initializing && !e.service.context->tracking, "real F0 requests selection but waits pair ACK");
				if (debug.channel)
				{
					check(debug.channel->ConsumeLatest() && debug.channel->Displayed()->metadata.identity.sequence == 3, "debug publishes actual F0 cropped input");
					const auto calls = debug.channel->ReadLive().counters.trackerCalls;
					e.Emit(31); e.service.Tick();
					check(e.service.context->result.reason == CV::MotionReason::NotInitialized && debug.channel->ReadLive().counters.trackerCalls == calls
						&& !debug.channel->ConsumeLatest() && debug.channel->Displayed()->metadata.identity.sequence == 3
						&& debug.channel->ReadLive().status.awaitTracking, "actual AwaitTracking preserves original store without fake CV frame");
					check(debug.channel->Displayed()->metadata.roi.left == 16 && debug.channel->Displayed()->metadata.roi.top == 24
						&& debug.channel->Displayed()->width == 608 && debug.channel->Displayed()->height == 432, "debug exact production WorkArea crop");
				}
				e.ports.acknowledged = e.ports.projection - 2; e.service.Tick();
				check(e.service.state == State::Initializing, "old projection ACK cannot start Tracking");
				e.ports.acknowledged = e.ports.projection; e.service.Tick(); e.Emit(4,4);
				check(e.service.state == State::Tracking && e.ports.channel->Read().latest.sequence == 4 && std::abs(e.ports.channel->Read().latest.x - 4) < .1, "real Tracker original-pixel motion reaches actual Channel");
				const auto last = e.ports.channel->Read().latest;
				auto action = PrepareAction(); check(action.state == ActionState::Pending && e.ports.holds == 2, "action adds own hold before reliable End");
				e.Emit(5,8); check(e.ports.channel->Read().final.sequence == last.sequence, "late valid Tracker frame cannot pass sealed End");
				e.service.Tick(); check(PollAction(action.ticket) == ActionState::Pending, "processed End is not action Ready");
				e.PresentEnd(); e.service.Tick(); check(PollAction(action.ticket) == ActionState::Pending, "full presented End still waits original output ACK");
				e.ports.acknowledged = e.ports.projection; e.service.Tick();
				check(e.service.state == State::Stopping && e.ports.channel->Read().handoff, "control only hands off matching final session");
				e.ports.channel->BarrierReady(); e.service.Tick();
				check(PollAction(action.ticket) == ActionState::Ready && e.ports.holds == 1, "End only returns service hold, action remains closed");
				CompleteAction(action.ticket, 42); e.ports.acknowledgedRevision = 41; e.service.Tick();
				check(e.ports.holds == 1, "action real publication receipt must be acknowledged");
				e.ports.acknowledgedRevision = 42; e.service.Tick();
				check(e.ports.holds == 0 && PollAction(action.ticket) == ActionState::Failed, "completed action releases exactly its hold");
				check(!Available(), "undrained Capture still prevents restart");
			}
			{
				DebugScope debug; Environment e; e.Track();
				e.Emit(2,0,0x12345678u); e.service.Tick();
				check(e.service.state == State::Tracking && !e.service.context->result.accepted && e.service.context->result.statistics.consecutiveRejects == 1, "ordinary first visual reject retains Tracking");
				e.Emit(3,0,0x12345678u); e.service.Tick();
				check(e.service.state == State::Tracking && e.service.context->result.statistics.consecutiveRejects == 2, "ordinary second visual reject retains reference");
				e.Emit(4,0,0x12345678u); e.service.Tick();
				check(e.service.state == State::Tracking, "third ordinary reject remains in bounded recovery");
				for (unsigned seq=5; seq<=25 && e.service.state==State::Tracking; ++seq) { e.Emit(seq,0,0x12345678u); e.service.Tick(); }
				// 普通失配到期：进入丢失，采集与追踪照常，不是暂停。
				for (unsigned seq=26; seq<=27 && e.service.state==State::Tracking; ++seq) { e.Emit(seq,0,0x12345678u); e.service.Tick(); }
				check(e.service.state == State::Lost && e.service.context->tracking && !e.service.context->paused && e.ports.capture.publishing, "recovery timeout enters Lost and keeps capture running");
				if (debug.channel)
				{
					e.service.Tick();
					check(debug.channel->ConsumeLatest() && debug.channel->Displayed()->metadata.identity.sequence >= 20
						&& !debug.channel->Displayed()->tracker.result.accepted && debug.channel->Displayed()->tracker.result.state == CV::MotionState::Lost
						&& debug.channel->ReadLive().status.pauseCause == Debug::PauseCause::None, "lost frames reach the debug channel without a pause cause");
				}
				// 这次会话还没有锁定过目标：新画面到来后重新开始发现，业务状态回到跟踪，随后的位移照常发布。
				e.Emit(40,4); e.service.Tick();
				check(e.service.state == State::Tracking && e.ports.channel->Read().latest.sequence == 0, "Lost returns to Tracking once the Tracker resumes, without publishing a guess");
				e.Emit(41,8); e.service.Tick();
				check(e.ports.channel->Read().latest.sequence == 41, "tracking continues after recovery");
				RequestStop(); e.End(); check(e.service.state == State::Off && e.ports.holds == 0, "recovered session can end and return hold");
			}
			{
				DebugScope debug; Environment e; check(debug.channel && debug.channel->ArmRecording(), "arm before next session");
				e.Begin(); e.Emit(1); e.service.Tick(); e.Emit(2);
				e.ports.acknowledged=e.ports.projection; e.service.Tick(); e.Emit(3,4); e.service.Tick();
				debug.channel->FinishRecording(); const auto recording=debug.channel->TakeRecording();
				check(recording && recording->info.completePrefix && recording->inputs.size()==3 &&
					recording->inputs[0].metadata.operation==Debug::Operation::Initialize && recording->inputs[1].metadata.operation==Debug::Operation::AwaitTracking &&
					!recording->inputs[1].hasMotion && recording->inputs[2].hasMotion, "actual business records every call type independently of preview");
				e.Emit(4,0,0,true); ++e.ports.capture.statistics.accepted; ++e.ports.capture.statistics.lowInformation; e.service.Tick();
				check(e.service.state==State::Tracking && !e.service.context->result.accepted && e.service.context->result.statistics.consecutiveRejects==1,
					"low-information delivery stays in tracker recovery, not capture failure");
			}
			{
				DebugScope debug; Environment e; e.Track(); ++e.ports.capture.statistics.rejected; e.ports.capture.failureStage = Capture::FailureStage::Quality; e.service.Tick();
				check(e.service.state == State::Paused, "one severe rejected capture pauses immediately");
				e.service.Tick();
				check(debug.channel && debug.channel->ReadLive().status.pauseCause == Debug::PauseCause::CaptureQuality
					&& debug.channel->ReadLive().counters.trackerRejected == 0, "actual quality pause is independent from Tracker rejection");
			}
			{
				DebugScope debug; Environment e; e.Track(); ++e.ports.capture.statistics.apiFailures;
				e.ports.capture.failureStage = Capture::FailureStage::Read; e.ports.capture.nativeError = 123; e.ports.capture.nativeErrorValid = true;
				e.ports.capture.lastFailureAt = e.ports.now; e.service.Tick();
				check(e.service.state == State::Paused, "one new Read API failure pauses immediately");
				e.service.Tick();
				check(debug.channel && debug.channel->ReadLive().status.pauseCause == Debug::PauseCause::CaptureApi
					&& debug.channel->ReadLive().status.capture.nativeError == 123 && debug.channel->ReadLive().status.capture.nativeErrorValid,
					"actual API pause retains source/error after Requested stop");
				if (debug.channel)
				{
					const auto paused = debug.channel->ReadLive();
					const bool beforeStop = std::any_of(paused.summaries.begin(), paused.summaries.begin() + paused.count, [&](const Debug::NumericSummary& summary)
					{ return summary.captureFailure.valid && summary.captureFailure.stage == Capture::FailureStage::Read
						&& summary.captureFailure.reason == Capture::StopReason::None && summary.captureFailure.at == e.ports.now
						&& summary.captureFailure.nativeErrorValid && summary.captureFailure.nativeError == 123; });
					check(beforeStop, "actual Tick records original API snapshot before Requested stop");
					e.ports.capture.failureStage = Capture::FailureStage::End; e.ports.capture.reason = Capture::StopReason::BackendFailure;
					e.ports.capture.nativeError = 0; e.ports.capture.nativeErrorValid = false; e.service.Tick();
					const auto ended = debug.channel->ReadLive();
					check(ended.status.pauseCause == Debug::PauseCause::CaptureApi && ended.status.capture.failureStage == Capture::FailureStage::End
						&& std::any_of(ended.summaries.begin(), ended.summaries.begin() + ended.count, [](const Debug::NumericSummary& summary)
						{ return summary.captureFailure.valid && summary.captureFailure.stage == Capture::FailureStage::Read
							&& summary.captureFailure.reason == Capture::StopReason::None && summary.captureFailure.nativeErrorValid && summary.captureFailure.nativeError == 123; }),
						"actual Read failure event survives latest End fault");
				}
			}
			{
				DebugScope debug; Environment e; e.Track(); const auto owner = e.ports.channel->Read();
				e.ports.channel->Applied(owner.session, owner.applied, owner.viewportX, owner.viewportY, true); e.service.Tick(); e.service.Tick();
				check(e.service.state == State::Paused && debug.channel && debug.channel->ReadLive().status.pauseCause == Debug::PauseCause::ViewportClamped,
					"actual viewport clamp first cause");
			}
			{
				DebugScope debug; Environment e; e.Track(); Capture::Frame invalid;
				invalid.width = 640; invalid.height = 480; invalid.session = e.ports.capture.session; invalid.sequence = 2;
				invalid.geometry.workArea = {1000,24,1200,456}; e.ports.callback(invalid); e.service.Tick(); e.service.Tick();
				check(e.service.state == State::Paused && debug.channel && debug.channel->ReadLive().status.pauseCause == Debug::PauseCause::InvalidRoi
					&& debug.channel->ReadLive().counters.trackerCalls == 1, "actual invalid ROI pauses without fake Tracker result");
			}
			{
				DebugScope debug; Environment e; e.Track(); ++e.ports.capture.statistics.apiFailures; ++e.ports.capture.statistics.rejected;
				e.ports.capture.reason = Capture::StopReason::GeometryChanged; e.ports.capture.publishing = false;
				e.ports.capture.failureStage = Capture::FailureStage::Read; e.ports.capture.lastFailureAt = e.ports.now;
				e.ports.capture.nativeError = 321; e.ports.capture.nativeErrorValid = true; e.service.Tick();
				if (debug.channel)
				{
					const auto live = debug.channel->ReadLive();
					check(std::any_of(live.summaries.begin(), live.summaries.begin() + live.count, [](const Debug::NumericSummary& summary)
					{ return summary.captureFailure.valid && summary.captureFailure.stage == Capture::FailureStage::Read
						&& summary.captureFailure.reason == Capture::StopReason::GeometryChanged && summary.captureFailure.nativeError == 321
						&& summary.captureFailure.nativeErrorValid && !summary.hasMotion; })
						&& e.ports.channel->Read().disposition == Draw::Follow::Disposition::RetireScene
						&& live.status.pauseCause == Debug::PauseCause::None && live.counters.trackerRejected == 0,
						"actual geometry capture retirement preserves source without fake pause/rejection");
				}
			}
			{
				Environment e; e.Begin(); e.ports.now += std::chrono::seconds(6); e.service.Tick(); e.End();
				check(e.service.state == State::Off && !e.service.context->tracking && e.ports.holds == 0, "F0 timeout rolls back to original output");
			}
			{
				Environment e; e.Track(); const auto first = PrepareAction(); const auto second = PrepareAction();
				check(e.ports.holds == 3 && first.ticket.id != second.ticket.id, "two actions retain independent holds");
				CancelAction(first.ticket); CancelAction(first.ticket); check(e.ports.holds == 2, "cancel is idempotent and retains other blocker");
				RetireScene(EndReason::Workspace); e.service.Tick();
				check(PollAction(second.ticket) == ActionState::Retired && e.ports.channel->Read().disposition == Draw::Follow::Disposition::RetireScene, "scene retirement cancels pending action without Window ACK");
				CancelAction(second.ticket); check(e.ports.holds == 0, "retirement and cancellation return only own holds");
			}
			{
				Environment e; const auto offAction = PrepareAction(); RequestToggle(); e.service.Tick();
				check(e.service.state == State::Off && !e.service.context, "Off action excludes new Begin");
				CancelAction(offAction.ticket); e.Track(); const auto action = PrepareAction(); e.service.Tick();
				RequestShutdown(); e.service.Tick();
				check(e.service.state == State::Off && e.service.shutdown && PollAction(action.ticket) == ActionState::Retired &&
					e.ports.channel->Read().disposition == Draw::Follow::Disposition::Shutdown && e.ports.channel->BarrierReady(), "Shutdown upgrades pending normal End and never waits visible ACK");
				CancelAction(action.ticket); check(e.ports.holds == 1, "shutdown cancellation cannot release service hold");
			}
			{
				Environment e; e.Track(); const auto action = PrepareAction(); const auto oldChannel = e.ports.channel;
				e.ports.channel = std::make_shared<Draw::Follow::Channel>(); ++e.ports.scope.hostGeneration; e.ports.holds = 1;
				CancelAction(action.ticket); check(e.ports.holds == 1, "old action cannot return new Host hold");
				RequestStop(); check(!e.ports.channel->Read().endQueued, "old service Stop cannot seal new Host");
				oldChannel->Seal(Draw::Follow::Disposition::RetireScene); e.service.Tick();
				check(e.service.state == State::Off && e.ports.holds == 1, "old service cleanup cannot return new Host hold");
			}
		}
		catch (...) { ++failures; std::fputs("[ScrollFollowControl] FAIL exception\n", stderr); }
		std::fprintf(stderr, "[ScrollFollowControl] failures=%d; actual Tick/Frame/Tracker, external Capture/Host/ACK are seams; no HWND\n", failures);
		return failures ? 1 : 0;
#else
		return 2;
#endif
	}
}
