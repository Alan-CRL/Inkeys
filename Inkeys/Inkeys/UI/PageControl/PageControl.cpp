module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include "../../../../Tests/support/Record.h"
#include "../../../../Tests/support/Shard.h"
#include "../../../../Tests/support/SessionLog.h"
#include <windowsx.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi.h>
#include <tpcshrd.h>
#include <wrl/client.h>

#include <condition_variable>
#include <coroutine>
#include <deque>
#include <exception>
#include "../Whiteboard/Whiteboard.Theme.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nLocales.h"
#include "../../../IdtState.h"
#include "../../../IdtI18nKeys.g.h"
#include "../Ppt/Ppt.Recovery.h"
#include "../../../PptWaitingDiagnostics.h"
#include "../../Drawing/Draw3/Draw3.PptTiming.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Input/UiPointerInput.h"
#include "../../Input/UiTouchRouting.h"
#include "../../Input/UiPointerDiagnostics.h"
#include "../../Input/MouseHook.Transport.h"
#include "../../Helper/Helper.Fatal.h"
#include "../../Window/Window.MessageDispatch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#ifdef MessageBox
#undef MessageBox
#endif

#include <cstdint>

module Inkeys.UI.PageControl;

import Inkeys.UI.Bar;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.UI.MessageBox;
import Inkeys.UI.Whiteboard;
import Inkeys.UI.UI3.FramePacing;
import Inkeys.UI.UI3.Animation;
import Inkeys.UI.Bar.EraserAttributeMotion;
import Inkeys.UI.RenderPipeline;
import Inkeys.Display;
import Inkeys.Other.Config;
import Inkeys.Message;
import Inkeys.Window;
import Inkeys.UI.UI3.DirtyRegion;
import Inkeys.UI.UI3.LoadingIndicator;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.PresentDecision;
import Inkeys.UI.Bar.Haptics;
import Inkeys.Plugin.UiCenter;

using namespace Inkeys::UI::UI3;

namespace UiDiag = Inkeys::Input::UiPointer::Diagnostics;
namespace PageHaptics = Inkeys::UI::Bar::Haptics;

namespace Inkeys::UI::PageControl
{
	namespace
	{
		using namespace std::chrono_literals;
		namespace WaitTrace=Inkeys::Business::PptWaitTrace;
		WaitTrace::Fields WaitingFields(const PptState& ppt,int surface=-1,std::uint64_t revision=0) noexcept
		{
			WaitTrace::Fields fields;if(!WaitTrace::Enabled())return fields;
			fields.session=ppt.navigationWaiting.session;fields.epoch=ppt.navigationWaiting.epoch;
			fields.direction=static_cast<unsigned>(ppt.navigationWaiting.direction);fields.surface=surface;
			if(IsPptPagePreparing(ppt)){fields.session=ppt.layout.session;fields.epoch=0;fields.direction=0;fields.flags|=WaitTrace::Preparing;}
			fields.layoutSession=ppt.layout.session;fields.layoutEpoch=ppt.layout.epoch;
			fields.publication=ppt.publicationRevision;fields.revision=revision;
			fields.flags|=(ppt.navigationWaiting.waiting?WaitTrace::Waiting:0)|(ppt.presentationVisible?WaitTrace::Visible:0)
				|(ppt.presentationActive?WaitTrace::PositionActive:0);return fields;
		}

		struct LocalWheelRequest
		{
			Business::PptSessionToken session;
			short delta = 0;
			std::uint64_t generation = 0;
		};
		// 本地 HWND 与 Hook 是不同 producer；本地通道独立有界，不共享 Hook SPSC。
		std::mutex localWheelMutex;
		std::array<LocalWheelRequest, 64> localWheels{};
		std::size_t localWheelRead = 0, localWheelWrite = 0, localWheelCount = 0;
		std::atomic_uint64_t wheelInputGeneration = 1;
		Input::HookTransport::WheelAccumulator globalWheelAccumulator;
		Input::HookTransport::WheelAccumulator localWheelAccumulator;
		std::uint64_t localWheelSession = 0;

		template<typename CaptureSession>
		void EnqueueLocalWheel(short delta,CaptureSession&& captureSession) noexcept
		{
			if (!delta) return;
			const auto generation = wheelInputGeneration.load(std::memory_order_acquire);
			const auto token = captureSession();
			if (!CanAcceptPptWheel(token)) return;
			std::scoped_lock lock(localWheelMutex);
			if (localWheelCount == localWheels.size()) return;
			localWheels[localWheelWrite] = { token, delta, generation };
			localWheelWrite = (localWheelWrite + 1) % localWheels.size();
			++localWheelCount;
		}

		void EnqueueLocalWheel(short delta) noexcept
		{
			EnqueueLocalWheel(delta,[]{return Business::CapturePptInputSession();});
		}

		using Microsoft::WRL::ComPtr;
		using Client = Inkeys::UI::RenderPipeline::Client;
		using FrameContext = Inkeys::UI::RenderPipeline::FrameContext;
		using FrameResult = Inkeys::UI::RenderPipeline::FrameResult;
		using FrameStage = Inkeys::UI::RenderPipeline::FrameStage;
		using FrameStageTimer = Inkeys::UI::RenderPipeline::FrameStageTimer;
		using Scene = Inkeys::UI::Bar::BarPageSurface;
		using PageContent = Inkeys::UI::Bar::BarPageSurfaceContent;
		using WidgetId = Inkeys::UI::Bar::BarSurfaceButtonId;
		using WindowRole = Inkeys::Window::WindowRole;
		namespace PointerInput = Inkeys::Input::UiPointer;
		constexpr UINT PointerWakeMessage = WM_APP + 0x351;
		constexpr UINT PointerCancelMessage = WM_APP + 0x352;
		constexpr UINT_PTR PointerTimer = 0x353;

		constexpr WidgetId DragWidget = 1;
		constexpr WidgetId PreviousWidget = 2;
		constexpr WidgetId PageWidget = 3;
		constexpr WidgetId NextWidget = 4;
		constexpr WidgetId MoreWidget = 5;
		[[nodiscard]] constexpr PptPointerRegion PointerRegionForWidget(
			WidgetId widget) noexcept
		{
			if (widget == DragWidget) return PptPointerRegion::DragHandle;
			if (widget == PreviousWidget) return PptPointerRegion::Previous;
			if (widget == PageWidget) return PptPointerRegion::Page;
			if (widget == NextWidget) return PptPointerRegion::Next;
			return PptPointerRegion::Background;
		}
		[[nodiscard]] double LayoutTransitionDurationSeconds() noexcept
		{
			return ButtonDefaultOperationDurationSeconds;
		}

		[[nodiscard]] PptKeyboardRepeatTiming QueryPptKeyboardRepeatTiming() noexcept
		{
			UINT keyboardDelay = PptKeyboardDelayFallback;
			UINT keyboardSpeed = PptKeyboardSpeedFallback;
			if (!SystemParametersInfoW(
				SPI_GETKEYBOARDDELAY, 0, &keyboardDelay, 0))
				keyboardDelay = PptKeyboardDelayFallback;
			if (!SystemParametersInfoW(
				SPI_GETKEYBOARDSPEED, 0, &keyboardSpeed, 0))
				keyboardSpeed = PptKeyboardSpeedFallback;
			return ResolvePptKeyboardRepeatTiming(keyboardDelay, keyboardSpeed);
		}
		constexpr auto DragCandidateTraceInterval = 100ms;

		[[nodiscard]] const char* SurfaceName(std::size_t index) noexcept
		{
			constexpr std::array names{
				"bottom-left", "bottom-right", "middle-left", "middle-right" };
			return index < names.size() ? names[index] : "unknown";
		}

		// 帧事务与帧目标日志里的宿主角色名。
		[[nodiscard]] const char* SurfaceRoleName(std::size_t index) noexcept
		{
			constexpr std::array names{
				"page-bottom-left", "page-bottom-right", "page-middle-left", "page-middle-right" };
			return index < names.size() ? names[index] : "page-unknown";
		}

		[[nodiscard]] const char* PointerRegionName(
			PptPointerRegion region) noexcept
		{
			switch (region)
			{
			case PptPointerRegion::Background: return "background";
			case PptPointerRegion::DragHandle: return "drag-handle";
			case PptPointerRegion::Previous: return "previous";
			case PptPointerRegion::Page: return "page";
			case PptPointerRegion::Next: return "next";
			}
			return "unknown";
		}

		void TraceDrag(const char* format, ...) noexcept
		{
			// 指针处理路径：Debug 档未开启时不格式化；只做非阻塞日志投递，不再同步写 stdout/调试器。
			if (!Inkeys::Log::Enabled(Inkeys::Log::Level::Debug)) return;
			char detail[768]{};
			va_list arguments;
			va_start(arguments, format);
			(void)_vsnprintf_s(detail, sizeof(detail), _TRUNCATE,
				format, arguments);
			va_end(arguments);
			char line[896]{};
			const int length = sprintf_s(line, "[PageControlDrag] %s", detail);
			if (length > 0)
				(void)Inkeys::Log::TryWrite(Inkeys::Log::Level::Debug, Inkeys::Log::Module::PageControl,
					std::nullopt, std::string_view(line, static_cast<std::size_t>(length)));
		}

		constexpr std::array<Client, 4> Clients{
			Client::PptBottomLeft,
			Client::PptBottomRight,
			Client::PptMiddleLeft,
			Client::PptMiddleRight,
		};
		constexpr std::array<WindowRole, 4> Roles{
			WindowRole::PptBottomLeft,
			WindowRole::PptBottomRight,
			WindowRole::PptMiddleLeft,
			WindowRole::PptMiddleRight,
		};

		struct AnimatedBounds
		{
			std::array<UiValueClass,5> values;
			std::chrono::steady_clock::time_point frameTime{};
			Inkeys::UI::UI3::FrameAnimationClock clock{};
			double left = 0.0;
			double top = 0.0;
			double right = 1.0;
			double bottom = 1.0;
			double scale = 1.0;
			RECT target{ 0, 0, 1, 1 };
			double targetScale = 1.0;
			bool initialized = false;
			bool active = false;
			bool sceneSized = false, rightAnchored = false;
			double anchorX = 0, anchorBottom = 0;
		};

		struct SurfaceState
		{
			// PPT 翻页窗口是 ULW 呈现：声明保活像素能力（推进但像素未变的帧提交 1 px），调试框由宿主按管线给出的范围描边。
			Scene scene{ Inkeys::UI::UI3::SurfacePresenterCaps{ true } };
			// 帧目标由宿主持有：放在堆上保持地址稳定，SurfaceState 整体移动/重置时与场景的绑定不失效。
			// 声明在 scene 之后：析构时先于场景销毁（场景析构不访问它）；移动赋值按声明顺序先换 scene，
			// 旧场景解绑时旧帧目标仍存活。
			std::unique_ptr<FrameTarget> frameTarget = std::make_unique<FrameTarget>();
			// 帧事务首次失败/恢复的日志闩锁。
			FrameTransactionLogState presentLog;
			SurfaceState() { scene.BindFrameTarget(frameTarget.get()); }
			WorkspaceMode configuredMode = WorkspaceMode::Hidden;
			AnimatedBounds bounds;
			RECT appliedSceneBounds{};
			float appliedSceneScale = 1.0F;
			bool appliedSceneBoundsReady = false;
			bool sceneConfigured = false;
			bool lightingSubscribed = false;
			bool targetVisible = false;
			// 最近一次交给 Scene 的透明度目标（显隐 × 闲置淡化）。
			double opacityTarget = 0.0;
			// 上一帧是否处于可淡化的 PPT 可见态；白板→PPT 时底部控件不经过隐藏也须重新计时。
			bool idleEligible = false;
			std::uint64_t idleSession = 0;
			// 最近一次交给 Scene 的分页内容；淡出期间保持不变。
			PageContent configuredContent{};
			bool inputLocked = true;
			bool borderCursorPointerInside = false;
			bool dragging = false;
			bool dragPending = false;
			bool pointerActive = false;
			std::uint64_t pointerGeneration = 0;
			PptPointerRegion dragRegion = PptPointerRegion::Background;
			bool pressedNext = false;
			// 本次按压的输入设备，长按计时期间按它复核设备开关。
			bool pressedPen = false, pressedTouch = false;
			POINT dragStartScreen{};
			PptLayoutState dragStartLayout{};
			PptLayoutState feasibleLayout{};
			std::chrono::steady_clock::time_point lastDragCandidateTrace{};
			std::uint64_t suppressedDirectCandidateTraces = 0;
			std::uint64_t suppressedPresentationBusyTraces = 0;
			std::chrono::steady_clock::time_point lastRejectedInputTrace{};
			PptContinuousPress continuousPress;
			Business::PptSessionToken pressedShowToken;
			std::uint64_t pressedWorkspaceEpoch = 0;
			std::chrono::steady_clock::time_point pressStarted{};
			std::chrono::steady_clock::time_point lastRepeat{};
			std::uint64_t pressedCaptureTicket=0;
			PptKeyboardRepeatTiming repeatTiming{};
			std::uint64_t observedRevision = 0;
			std::uint64_t localeRevision = 0;
			WhiteboardState renderedWhiteboard;
			WorkspaceMode pressedMode=WorkspaceMode::Hidden;
			std::uint64_t pressedPptSession=0;
			std::uint64_t pressedPptLayoutEpoch=0;
			PptRecovery::State pressedPptRecovery;
			SIZE backingCapacity{ 1, 1 };
			SIZE committedPresentationSize{};
			SIZE committedBackingCapacity{};
			std::uint64_t committedDeviceGeneration = 0;
			std::uint64_t committedWindowPresentationRevision = 0;
			HWND committedWindowHandle = nullptr;
			std::uint64_t committedWindowGeneration = 0;
			bool committedPresentationReady = false;
			// 最后一次成功提交像素时场景所处的界面尺寸档位及该档布局是否已落定（拖动直移据此判断旧像素能否复用）。
			bool committedCompact = false, committedCompactSettled = true;
			// 换档布局过渡进行中：换档配置时置位，采集到无动画的帧时清除。
			bool compactTransitionPending = false;
			bool forceFullPresentation = true;
			bool windowCommitFailureActive = false;
			// 提交阶段失败的帧计数退避序号（每次出帧调度递增，UI3 SurfacePresentDecision 按它判断能否重试）。
			std::uint64_t presentAttemptFrameSerial = 0;
			const char* lastFailureStage = nullptr;
			HRESULT lastFailureHr = S_OK;
			DWORD lastFailureError = ERROR_SUCCESS;
			std::chrono::steady_clock::time_point lastFailureTrace{};
			std::chrono::steady_clock::time_point retryAfter{};
			std::uint64_t retryPublicationRevision = 0;
			std::uint64_t retryDeviceGeneration = 0;
			unsigned retryBitmapLimit = 0;
			unsigned repeatedFailureCount = 0;
		};

		// 宿主确保帧目标：设备代次将变化时先清场景自有设备资源，再 Ensure（先后与原场景资源入口一致）。
		[[nodiscard]] HRESULT EnsureSurfaceTarget(Scene& scene, FrameTarget& target,
			const Inkeys::UI::RenderPipeline::DeviceEpoch& epoch, UINT width, UINT height)
		{
			scene.PrepareDeviceGeneration(epoch.generation);
			return target.Ensure(epoch, width, height);
		}

		// 宿主生命周期日志：帧目标随 SurfaceState 构造即与场景绑定、随其重置解绑并销毁，
		// 这里只在四个分页宿主接入与退休的边沿各记一条。
		void LogSurfaceFrameTargets(bool bound) noexcept
		{
			for (std::size_t index = 0; index < 4; ++index)
				Inkeys::Log::TryFormat(Inkeys::Log::Level::Info, Inkeys::Log::Module::PageControl,
					"frame target {}: role={}, kind=GDI-compatible",
					bound ? "bound" : "unbound", SurfaceRoleName(index));
		}

		// 离屏测试用的独立场景：内容之外由测试自持帧目标，沿用原先的调用形态。
		struct HostedScene : Scene
		{
			// 成员先于基类析构，即帧目标先于场景销毁。
			FrameTarget target;
			HostedScene() { BindFrameTarget(&target); }
			[[nodiscard]] HRESULT EnsureDeviceResources(
				const Inkeys::UI::RenderPipeline::DeviceEpoch& epoch, UINT width, UINT height)
			{
				return EnsureSurfaceTarget(*this, target, epoch, width, height);
			}
			[[nodiscard]] ID2D1DeviceContext* DeviceContext() const noexcept { return target.DeviceContext(); }
			[[nodiscard]] FrameTarget& Target() noexcept { return target; }
			[[nodiscard]] UIRendering& Renderer() noexcept { return *target.BoundRenderer(); }
		};

		struct GroupLayoutBudgetCache
		{
			RECT monitor{};
			float dpiScale = 0.0F;
			float uiScale = 0.0F;
			std::uint64_t publicationRevision = 0;
			std::uint64_t directRevision = 0;
			std::uint64_t deviceGeneration = 0;
			PageControlSurfaceBudget budget{};
			bool valid = false;
		};

		// 成功/锁忙属于鼠标热路径；有界采样，并在下一条日志累计省略数量。
		[[nodiscard]] bool ShouldTraceDragCandidate(
			SurfaceState& state,
			std::chrono::steady_clock::time_point now) noexcept
		{
			if (state.lastDragCandidateTrace.time_since_epoch().count() != 0
				&& now - state.lastDragCandidateTrace
					< DragCandidateTraceInterval)
				return false;
			state.lastDragCandidateTrace = now;
			return true;
		}

		struct PointerClient
		{
			PointerInput::MouseChannel mouse;
			PointerInput::Touch::Context touchContext;
			PointerInput::Touch::Identity touchRoute;
			PointerInput::Session session;
			PointerInput::MouseGesture mouseGesture;
			std::uint64_t mouseGeneration = 0;
			bool rawTracking = false;
			std::uintptr_t touchDevice = 0;
			std::uint64_t touchGeneration = 0;
			std::uintptr_t nextSerial = 0;
			std::uint64_t semanticRevision = 0;
			std::uint64_t pressRevision = 0;
			std::uint64_t captureTicket = 0;
			POINT dragStartScreen{};
			bool dragCandidate = false;
			bool draining = false;
			// 笔按钮震动：WndProc 被动旁观本窗 Pointer 生成凭据，Touch Down 精确绑定后随本接触的输入事件交给 worker。
			std::mutex hapticMutex;
			PageHaptics::ContactTokens hapticTokens;
			unsigned hapticToken = 0;
			PageHaptics::Click haptic;
		};

		// 会话仅在 HWND owner 上推进；渲染线程只读 SurfaceState 中的有效性。
		std::array<PointerClient, 4> pointerClients;
		struct MiddleSnapState
		{
			std::uint64_t session = 0;
			std::uint64_t epoch = 0;
			std::uint64_t revision = 0;
			std::chrono::steady_clock::time_point started{};
			std::chrono::steady_clock::time_point sampledAt{};
			std::array<LONG, 2> startTop{};
			std::array<LONG, 2> targetTop{};
			std::array<SIZE, 2> size{};
			std::array<float, 2> scale{};
			bool latched = false;
			bool active = false;
		};
		constexpr auto MiddleSnapDuration = 140ms;
		MiddleSnapState middleSnap; // 与 SurfaceState 相同，由 renderTransactionMutex 保护。
		struct MiddleSnapRequest
		{
			PptLayoutState layout;
			std::chrono::steady_clock::time_point sampledAt{};
			bool centerSnapped = false;
		};
		std::mutex middleSnapRequestMutex;
		MiddleSnapRequest middleSnapRequest;
		void PublishMiddleSnapRequest(const PptLayoutState& layout, bool centerSnapped,
			std::chrono::steady_clock::time_point sampledAt)
		{
			// 输入忙时只交接最新绝对候选，不等待正在执行 GetDC 的 render owner。
			std::scoped_lock lock(middleSnapRequestMutex);
			middleSnapRequest = { layout, sampledAt, centerSnapped };
		}
		std::array<SurfaceState, 4> surfaces;
		struct NativePairMove
		{
			Inkeys::Window::WindowCandidate candidate;
			PptLayoutState layout;
			std::array<RECT, 2> logical{};
			std::array<float, 2> scale{};
			std::uint64_t nativeRevision = 0, dragRevision = 0, publicationRevision = 0;
			bool snapMoving = false, committed = false, released = false;
			unsigned observingMask = 3;
		};
		std::array<NativePairMove, 2> nativePairMoves;
		std::mutex nativePairMoveMutex;
		std::uint64_t hiddenTestNativePairCommits = 0;
		void CancelNativeSurfaceFrame(std::size_t index) noexcept;
		void CancelNativePairMove(std::size_t pairIndex) noexcept
		{
			std::scoped_lock pairLock(nativePairMoveMutex);
			auto& pending = nativePairMoves[pairIndex];
			if (pending.nativeRevision) Inkeys::Window::GetService().CancelCandidate(Roles[pairIndex * 2], pending.nativeRevision);
			pending = {};
		}
		std::array<std::uint64_t,4> nativeCaptureTickets{};
		std::atomic_uint64_t nextNativeCaptureTicket=1;
		constexpr bool ShouldReleasePageCapture(std::uint64_t captured,std::uint64_t requested) noexcept
		{return captured!=0&&captured==requested;}
		struct InputPresentation
		{
			WorkspaceMode mode=WorkspaceMode::Hidden;
			PageControlSurfaceBudget budget;
			bool visible=false,locked=true;
			std::uint64_t pptSession=0,semanticRevision=0,pressRevision=0,pptLayoutEpoch=0;
			PptRecovery::State pptRecovery;
			bool nativePending = false;
			std::uint64_t nativePublicationRevision = 0;
			bool endScreen = false;
		};
		std::atomic_uint64_t publishedRevision = 1;
		// 最近一次改变点击含义的发布。只有页码等内容变化时不推进，翻页期间已确认的按钮继续可用。
		std::atomic_uint64_t inputPublicationRevision = 1;
		// 调用者持有 snapshotMutex；先登记输入版本，读者不会看到新发布配旧输入身份。
		void AdvancePublicationLocked(bool changesInput) noexcept
		{
			const auto next = publishedRevision.load(std::memory_order_relaxed) + 1;
			if (changesInput) inputPublicationRevision.store(next, std::memory_order_release);
			publishedRevision.store(next, std::memory_order_release);
		}
		std::array<std::atomic_bool, 4> nativeInputBarrier{};
		std::mutex inputSnapshotMutex;
		std::array<InputPresentation,4> inputPresentations;
		std::atomic_uint64_t inputLifecycle=1;
		std::array<Inkeys::UI::UI3::UiDeadline,4> loadingDeadlines;
		// 闲置淡化信号跨输入 worker、发布线程与渲染线程；渲染线程只读后决定 Scene 透明度。
		struct IdleFadeSignals
		{
			std::atomic<std::int64_t> activity{ 0 };
			std::atomic_bool hovered{ false }, pressed{ false }, dimmed{ false };
			std::atomic_uint64_t consumedExternalTurn{ 0 };
		};
		std::array<IdleFadeSignals,4> idleFade;
		std::array<Inkeys::UI::UI3::UiDeadline,4> idleDeadlines;
		std::atomic_uint64_t externalTurnSerial{ 0 };
		std::atomic<std::int64_t> lastControlNavigation{ 0 };
		struct InputRegistrationContext {std::size_t index=0;std::uint64_t generation=0;};
		// 旧 registration 的取消回调可能晚到，代次和内存均保留到共享 worker 排空。
		std::vector<std::unique_ptr<InputRegistrationContext>> inputContexts;
		std::uint64_t inputSemanticRevision=0;
		std::uint64_t inputPressRevision=0;
		// 同会话换页的例行恢复在呈现后清除，按压身份只保留真实故障。
		[[nodiscard]] constexpr PptRecovery::State PressRecoveryIdentity(const PptRecovery::State& value) noexcept
		{ return PptPressRecovery(value); }
		void CommitInputPresentationLocked(std::size_t index,WorkspaceMode mode,
			const PageControlSurfaceBudget& budget,bool visible,bool locked,std::uint64_t pptSession,std::uint64_t pptLayoutEpoch=0,PptRecovery::State pptRecovery={},std::uint64_t nativePublicationRevision=0,bool endScreen=false)
		{
			const auto& previous=inputPresentations[index];
			const bool sameScope=previous.mode==mode
				&&(mode!=WorkspaceMode::PptCompact||(previous.pptSession==pptSession&&previous.pptLayoutEpoch==pptLayoutEpoch));
			// 新 Down 按原始恢复状态退休，已接纳的按压可以跨同会话的例行恢复。
			const bool sameSemantic=sameScope&&(mode!=WorkspaceMode::PptCompact||(previous.pptRecovery==pptRecovery&&previous.endScreen==endScreen));
			const bool samePress=sameScope&&(mode!=WorkspaceMode::PptCompact
				||PressRecoveryIdentity(previous.pptRecovery)==PressRecoveryIdentity(pptRecovery));
			const auto semanticRevision=sameSemantic&&previous.semanticRevision?previous.semanticRevision:++inputSemanticRevision;
			const auto pressRevision=samePress&&previous.pressRevision?previous.pressRevision:++inputPressRevision;
			inputPresentations[index]={mode,budget,visible,locked,pptSession,semanticRevision,pressRevision,pptLayoutEpoch,pptRecovery,false,nativePublicationRevision,endScreen};
		}
		InputPresentation InputSnapshot(std::size_t index)
		{std::scoped_lock lock(inputSnapshotMutex);auto input=inputPresentations[index];
			input.nativePending=nativeInputBarrier[index].load(std::memory_order_acquire)
				||(input.nativePublicationRevision&&input.nativePublicationRevision<inputPublicationRevision.load(std::memory_order_acquire));return input;}
		std::pair<InputPresentation,Inkeys::UI::Bar::BarSurfaceInputSample> CaptureInputSnapshot(std::size_t index,POINT local)
		{
			std::scoped_lock lock(inputSnapshotMutex);auto input=inputPresentations[index];
			input.nativePending=nativeInputBarrier[index].load(std::memory_order_acquire)
				||(input.nativePublicationRevision&&input.nativePublicationRevision<inputPublicationRevision.load(std::memory_order_acquire));
			return {input,input.visible?surfaces[index].scene.SamplePointer(local):Inkeys::UI::Bar::BarSurfaceInputSample{}};
		}


		GroupLayoutBudgetCache groupLayoutBudget;
		std::atomic_int hiddenTestBlockedUlwSurface = -1;
		std::atomic_int hiddenTestBlockedResourceSurface = -1;
		constexpr UINT HiddenTestOwnerGateMessage = WM_APP + 0x355;
		std::atomic<HANDLE> hiddenTestOwnerEntered = nullptr, hiddenTestOwnerRelease = nullptr;
		std::atomic_int hiddenTestBlockedNativeSurface = -1;
		std::atomic_int hiddenTestBlockedBoundsSurface = -1;
		std::atomic_bool hiddenTestMonitorEnabled = false;
		std::atomic_uint hiddenTestDpi = USER_DEFAULT_SCREEN_DPI;
		std::atomic<float> hiddenTestUiScale = 0.0F;
		std::atomic_bool hiddenTestBudgetOverrideEnabled = false;
		std::atomic_uint referenceCount = 0;
		std::atomic_bool initialized = false;
		std::atomic_uint64_t directMoveRevision = 1;
		std::atomic_bool debugEnabled = false;
		std::mutex lifecycleMutex;
		std::mutex snapshotMutex;
		std::mutex callbackMutex;
		std::mutex renderTransactionMutex;
		std::mutex presentationMutex;
		std::mutex dragCommitMutex;
		std::array<PptDragCommitTracker, 2> dragCommitTrackers;
		PptState publishedPpt;
		PptPageCommitState pageCommit;
		std::array<std::uint64_t, 2> handedOffDragVersions{};
		PptCallbacks pptCallbacks;
		Inkeys::Display::Subscription displaySubscription;
		thread_local bool releasingPageCapture = false;
		constexpr UINT ReleasePageCaptureMessage=WM_APP+0x247;
		thread_local const PointerInput::Sample* dispatchedPointer = nullptr;
		thread_local bool dispatchedMouseAccepted = false;

		struct PointerDispatchScope
		{
			const PointerInput::Sample* previous = dispatchedPointer;
			bool previousMouseAccepted = dispatchedMouseAccepted;
			explicit PointerDispatchScope(const PointerInput::Sample& sample,
				bool mouseAccepted = false) noexcept
			{
				dispatchedPointer = &sample;
				dispatchedMouseAccepted = mouseAccepted;
			}
			~PointerDispatchScope()
			{
				dispatchedPointer = previous;
				dispatchedMouseAccepted = previousMouseAccepted;
			}
		};

		[[nodiscard]] POINT PointerScreen(HWND hwnd, LPARAM lParam) noexcept
		{
			if (dispatchedPointer) return dispatchedPointer->screen;
			POINT screen{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ClientToScreen(hwnd, &screen);
			return screen;
		}

		[[nodiscard]] PointerInput::Sample NativePointerSample(
			HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept
		{
			PointerInput::Sample sample;
			sample.kind = message == WM_LBUTTONDOWN ? PointerInput::Kind::Down
				: message == WM_LBUTTONUP ? PointerInput::Kind::Up : PointerInput::Kind::Move;
			Inkeys::Window::MessageDispatch::Sample posted;
			if (Inkeys::Window::MessageDispatch::TryGet(hwnd, message, wParam, lParam, posted))
			{
				sample.screen = posted.screen;
				sample.messageTime = posted.time;
			}
			else
			{
				sample.screen = message==WM_MOUSEWHEEL?POINT{GET_X_LPARAM(lParam),GET_Y_LPARAM(lParam)}:PointerScreen(hwnd, lParam);
				sample.messageTime = static_cast<DWORD>(GetMessageTime());
			}
			sample.tick = Inkeys::Window::MessageDispatch::PostedTick(sample.messageTime);
			return sample;
		}

		[[nodiscard]] constexpr std::size_t Index(Client client) noexcept
		{
			return static_cast<std::size_t>(client)
				- static_cast<std::size_t>(Client::PptBottomLeft);
		}

		[[nodiscard]] std::size_t Index(HWND hwnd) noexcept
		{
			if(!hwnd)return Roles.size();
			auto& service = Inkeys::Window::GetService();
			for (std::size_t index = 0; index < Roles.size(); ++index)
				if (service.Handle(Roles[index]) == hwnd) return index;
			return Roles.size();
		}

		[[nodiscard]] Surface SurfaceFor(std::size_t index) noexcept
		{
			return static_cast<Surface>(index);
		}

		void RequestAll() noexcept
		{
			Inkeys::UI::RenderPipeline::Request(
				Inkeys::UI::RenderPipeline::PptPageMask());
		}

		void RequestSurface(std::size_t index) noexcept
		{
			Inkeys::UI::RenderPipeline::Request(Clients[index]);
		}

		// 交互重新计时并撤销外部翻页淡化，并请求一帧重新决策。
		void MarkIdleActivity(std::size_t index,
			std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now()) noexcept
		{
			if (index >= idleFade.size()) return;
			auto& signals = idleFade[index];
			signals.activity.store(now.time_since_epoch().count(), std::memory_order_release);
			signals.consumedExternalTurn.store(externalTurnSerial.load(std::memory_order_acquire),
				std::memory_order_release);
			// 渲染线程可能正基于旧活动时间决定淡化；无条件请求一帧，避免悬停下仍停在淡化态。
			RequestSurface(index);
		}

		// 悬停/按下期间不淡化；结束时重新计时并请求一帧以发布新的唤醒截止。
		void SetIdleEngaged(std::size_t index, std::atomic_bool IdleFadeSignals::* flag, bool engaged) noexcept
		{
			if (index >= idleFade.size()) return;
			if ((idleFade[index].*flag).exchange(engaged, std::memory_order_acq_rel) == engaged) return;
			MarkIdleActivity(index);
			if (!engaged) RequestSurface(index);
		}

		void ResetIdleFade(std::size_t index, std::chrono::steady_clock::time_point now) noexcept
		{
			if (index >= idleFade.size()) return;
			idleFade[index].hovered.store(false, std::memory_order_release);
			idleFade[index].pressed.store(false, std::memory_order_release);
			MarkIdleActivity(index, now);
		}

		[[nodiscard]] constexpr std::size_t DragPairIndex(
			std::size_t surfaceIndex) noexcept
		{
			return surfaceIndex < 2 ? 0 : 1;
		}

		[[nodiscard]] constexpr std::array<std::size_t, 2> DragPair(
			std::size_t pairIndex) noexcept
		{
			return pairIndex == 0
				? std::array<std::size_t, 2>{ 0, 1 }
				: std::array<std::size_t, 2>{ 2, 3 };
		}


		void RequestDragPair(std::size_t pairIndex) noexcept
		{
			const auto pair = DragPair(pairIndex);
			Inkeys::UI::RenderPipeline::Request(
				Inkeys::UI::RenderPipeline::Mask(Clients[pair[0]])
				| Inkeys::UI::RenderPipeline::Mask(Clients[pair[1]]));
		}

		void CopyDragPairPosition(std::size_t pairIndex,
			const PptLayoutState& source, PptLayoutState& target) noexcept
		{
			if (pairIndex == 0)
			{
				target.bottomPairWidth = source.bottomPairWidth;
				target.bottomPairHeight = source.bottomPairHeight;
			}
			else
			{
				target.middlePairWidth = source.middlePairWidth;
				target.middlePairHeight = source.middlePairHeight;
			}
		}

		[[nodiscard]] bool SameDragPairPosition(std::size_t pairIndex,
			const PptLayoutState& left, const PptLayoutState& right) noexcept
		{
			return pairIndex == 0
				? left.bottomPairWidth == right.bottomPairWidth
					&& left.bottomPairHeight == right.bottomPairHeight
				: left.middlePairWidth == right.middlePairWidth
					&& left.middlePairHeight == right.middlePairHeight;
		}

		[[nodiscard]] bool BeginDragTracking(std::size_t pairIndex,
			const PptLayoutState& layout) noexcept
		{
			std::scoped_lock dragLock(dragCommitMutex);
			std::scoped_lock snapshotLock(snapshotMutex);
			if (layout.session != publishedPpt.layout.session
				|| layout.epoch != publishedPpt.layout.epoch) return false;
			// tracker 身份始终使用发布的原始布局；runtime fit 只属于手势/实际几何。
			// pending 尚未收敛时再次 Down，不能用 fit 倍率覆盖同 revision 的候选身份。
			BeginPptDragTracking(dragCommitTrackers[pairIndex], publishedPpt.layout);
			return true;
		}

		struct DragPublicationSnapshot
		{
			PptLayoutState layout{};
			std::uint64_t revision = 0;
			bool replacedPending = false;
			std::uint64_t replacedRevision = 0;
		};

		[[nodiscard]] DragPublicationSnapshot PublishDragCandidate(
			std::size_t pairIndex, const PptLayoutState& candidate) noexcept
		{
			DragPublicationSnapshot result;
			{
				std::scoped_lock dragLock(dragCommitMutex);
				std::scoped_lock snapshotLock(snapshotMutex);
				result.revision = directMoveRevision.load(
					std::memory_order_relaxed) + 1;
				if (candidate.session != publishedPpt.layout.session
					|| candidate.epoch != publishedPpt.layout.epoch) return {};
				result.layout = publishedPpt.layout;
				result.layout.pairVersions[pairIndex] = result.revision;
				CopyDragPairPosition(pairIndex, candidate, result.layout);
				auto& tracker = dragCommitTrackers[pairIndex];
				if (!tracker.ownsLayout)
					BeginPptDragTracking(tracker, publishedPpt.layout);
				const auto publication = PublishPptDragCandidate(
					tracker, result.layout, result.revision);
				result.replacedPending = publication.replacedPending;
				result.replacedRevision = publication.replacedRevision;
				publishedPpt.layout = result.layout;
				// 先写完整 mailbox/layout，再以 release revision 对渲染线程发布。
				directMoveRevision.store(
					result.revision, std::memory_order_release);
			}
			return result;
		}

		struct DragCommitSnapshot
		{
			PptLayoutState layout{};
			std::uint64_t revision = 0;
			std::uint8_t committedSurfaceMask = 0;
			bool matched = false;
			bool completed = false;
			bool released = false;
			std::uint64_t directRevision = 0;
		};

		[[nodiscard]] DragCommitSnapshot ObservePendingDrag(
			std::size_t surfaceIndex, std::uint64_t revision) noexcept
		{
			std::scoped_lock lock(dragCommitMutex);
			const auto& tracker = dragCommitTrackers[
				DragPairIndex(surfaceIndex)];
			if (!tracker.pending || tracker.revision != revision) return {};
			return { tracker.layout, tracker.revision,
				tracker.committedSurfaceMask, true, false, tracker.released };
		}

		[[nodiscard]] DragCommitSnapshot CommitDragSurface(
			std::size_t surfaceIndex, const PptState& frame,
			bool geometryAtTarget) noexcept
		{
			const auto revision = frame.layout.pairVersions[DragPairIndex(surfaceIndex)];
			std::scoped_lock lock(dragCommitMutex);
			auto& tracker = dragCommitTrackers[DragPairIndex(surfaceIndex)];
			if (!tracker.pending || tracker.revision != revision) return {};
			DragCommitSnapshot result{ tracker.layout, tracker.revision,
				tracker.committedSurfaceMask, true, false, tracker.released };
			if (geometryAtTarget)
				result.completed = MarkPptDragFrameCommitted(tracker, frame, surfaceIndex);
			result.committedSurfaceMask = tracker.committedSurfaceMask;
			return result;
		}

		[[nodiscard]] DragCommitSnapshot CommitDragPairDirect(
			std::size_t pairIndex, std::uint64_t revision, bool geometryAtTarget) noexcept
		{
			std::scoped_lock lock(dragCommitMutex);
			auto& tracker = dragCommitTrackers[pairIndex];
			if (!tracker.pending || tracker.revision != revision) return {};
			DragCommitSnapshot result{ tracker.layout, tracker.revision,
				tracker.committedSurfaceMask, true, false, tracker.released };
			result.completed = geometryAtTarget && MarkPptDragSurfaceCommitted(tracker, revision,
				PptDragCommittedSurfaceMask);
			result.committedSurfaceMask = tracker.committedSurfaceMask;
			if (result.completed || !geometryAtTarget)
			{
				result.directRevision = directMoveRevision.load(
					std::memory_order_relaxed) + 1;
				// SurfaceState.bounds 已在 renderTransactionMutex 内写完，再发布提交 revision。
				directMoveRevision.store(
					result.directRevision, std::memory_order_release);
			}
			return result;
		}

		[[nodiscard]] PptDragReleaseResult EndDragTracking(
			std::size_t pairIndex, bool persist, const PptLayoutState& expected) noexcept
		{
			std::scoped_lock lock(dragCommitMutex);
			auto& tracker = dragCommitTrackers[pairIndex];
			if (tracker.layout.session != expected.session
				|| tracker.layout.epoch != expected.epoch) return {};
			return ReleasePptDragTracking(tracker, persist);
		}

		[[nodiscard]] PptDragRollbackResult RollbackDragTracking(
			std::size_t pairIndex) noexcept
		{
			CancelNativePairMove(pairIndex);
			PptDragRollbackResult result;
			{
				std::scoped_lock dragLock(dragCommitMutex);
				auto& tracker = dragCommitTrackers[pairIndex];
				result = RollbackPptDragTracking(tracker);
				if (!result.tracked) return result;
				std::scoped_lock snapshotLock(snapshotMutex);
				CopyDragPairPosition(pairIndex, result.layout,
					publishedPpt.layout);
				publishedPpt.layout.pairVersions[pairIndex] = result.layout.pairVersions[pairIndex];
				if (result.discardedPending)
				{
					const auto rollbackRevision = directMoveRevision.load(
						std::memory_order_relaxed) + 1;
					directMoveRevision.store(
						rollbackRevision, std::memory_order_release);
				}
			}
			return result;
		}

		void PreserveOwnedDragLayouts(PptState& state) noexcept
		{
			for (std::size_t pairIndex = 0;
				pairIndex < dragCommitTrackers.size(); ++pairIndex)
			{
				const auto& tracker = dragCommitTrackers[pairIndex];
				if (tracker.ownsLayout)
				{
					CopyDragPairPosition(pairIndex, tracker.layout, state.layout);
					state.layout.pairVersions[pairIndex] = tracker.layout.pairVersions[pairIndex];
				}
			}
		}

		// 调试等待仅属于控件，不写回真实业务快照或页面 ready/ACK。
		struct DebugNavigationDelay
		{
			std::chrono::steady_clock::time_point deadline{};
			std::size_t surface = 0;
			bool next = false, whiteboard = false;
			std::uint64_t session = 0, epoch = 0;
			int page = 0;
			std::uint64_t pressId = 0;
			Business::PptSessionToken showToken;
			std::uint64_t workspaceEpoch = 0;
			bool Pending() const noexcept { return deadline.time_since_epoch().count() != 0; }
			bool Matches(const PptState& ppt, const WhiteboardState& board) const noexcept
			{
				if (!Pending()) return false;
				if (whiteboard) return board.active && !board.switching
					&& board.generation == session && board.currentPage == page;
				return !ppt.whiteboardCovered && !board.active && !board.expandedLayoutTarget && !board.switching
					&& ppt.presentationVisible && ppt.presentationActive
					&& ppt.layout.session == session && ppt.layout.epoch == epoch
					&& ppt.currentPage == page && ppt.recovery.kind == PptRecovery::Kind::None;
			}
		};
		DebugNavigationDelay debugNavigationDelay; // snapshotMutex 保护，最多一个待发请求。
		void RetireDebugNavigationForSurface(std::size_t index) noexcept
		{
			bool retired=false;
			{ std::scoped_lock lock(snapshotMutex);
			  if(debugNavigationDelay.Pending()&&debugNavigationDelay.surface==index){
				debugNavigationDelay={};AdvancePublicationLocked(true);retired=true;
			  } }
			if(retired){RequestAll();Inkeys::UI::UI3::WakeInteractionWorker();}
		}
		void RetireStaleDebugNavigationLocked() noexcept
		{
			// 在发布边沿退休，页面离开后又返回也不能复活旧点击。
			if(!debugNavigationDelay.Matches(publishedPpt,{}))debugNavigationDelay={};
		}

		[[nodiscard]] PptState Snapshot() noexcept
		{
			std::scoped_lock lock(snapshotMutex);
			return publishedPpt;
		}

		struct RenderSnapshot
		{
			PptState ppt;
			std::uint64_t revision = 0;
			std::array<bool, 2> dragPositionOwned{};
		};

		[[nodiscard]] RenderSnapshot SnapshotForRender() noexcept
		{
			// 与候选发布相同的 D→S 顺序，同时采集 pair 所有权；不能在 S 内反取 D。
			std::scoped_lock dragLock(dragCommitMutex);
			std::scoped_lock snapshotLock(snapshotMutex);
			RenderSnapshot result{ publishedPpt,
				publishedRevision.load(std::memory_order_relaxed) };
			for (std::size_t pair = 0; pair < result.dragPositionOwned.size(); ++pair)
				result.dragPositionOwned[pair] = IsPptDragFrameOwned(
					dragCommitTrackers[pair], publishedPpt, pair * 2);
			return result;
		}

		struct LayoutMonitorInfo { RECT bounds; float dpiScale; float uiScale; };

		[[nodiscard]] LayoutMonitorInfo LayoutMonitor() noexcept
		{
			if (hiddenTestMonitorEnabled.load(std::memory_order_acquire)){
				const float dpiScale=static_cast<float>(hiddenTestDpi.load(std::memory_order_relaxed))/USER_DEFAULT_SCREEN_DPI;
				const float uiScale=hiddenTestUiScale.load(std::memory_order_relaxed);
				return {{-30000,-30000,-28080,-28920},dpiScale,uiScale>0?uiScale:dpiScale};
			}
			const auto snapshot = Inkeys::Display::GetSnapshot();
			if (const auto* monitor = snapshot ? snapshot->Primary() : nullptr)
			{
				// 分页仍按主屏布局，DPI 必须来自同一显示快照；退场 HWND 可能已移到邻屏。
				const UINT dpi = monitor->effectiveDpiX
					? monitor->effectiveDpiX : USER_DEFAULT_SCREEN_DPI;
				const double userZoom = std::clamp(static_cast<double>(Inkeys::config.UI.Bar.Zoom2), 0.5, 2.0);
				// 任务栏基准与主栏使用同一已落地尺寸，保证翻页控件与主栏倍率一致。
				const auto& sizeMetrics = ResolveBarSizeMetrics(Inkeys::UI::Bar::AppliedSizeMode());
				const float uiScale = static_cast<float>(Inkeys::Display::ResolveUiScaleBase(
					*snapshot, *monitor, static_cast<Inkeys::Display::UiScaleBaseMode>(
						Inkeys::config.UI.Bar.UseTaskbarHeightAsScaleBase.load()),
					sizeMetrics.barHeight, sizeMetrics.taskbarBasicQuantity) * userZoom);
				return { monitor->bounds, static_cast<float>(dpi) / USER_DEFAULT_SCREEN_DPI, uiScale };
			}
			return { { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) }, 1.0F, 1.0F };
		}

		[[nodiscard]] std::wstring PageNumber(int value, int maximum)
		{
			return value < 0 ? L"-"
				: std::to_wstring((std::min)(maximum, value));
		}

		std::atomic_uint64_t nextPptPressId = 0;

		void RetireContinuousPress(PptContinuousPress& press, std::uint64_t pressId)
		{
			const auto ended = press.Retire(pressId);
			if (!ended) return;
			std::function<void(std::uint64_t)> callback;
			{ std::scoped_lock lock(callbackMutex); callback = pptCallbacks.endContinuousPress; }
			if (callback) callback(ended);
		}

		void RetireContinuousPress(SurfaceState& state, std::uint64_t pressId)
		{
			if (!pressId || state.continuousPress.id != pressId) return;
			state.pressStarted = {};
			state.lastRepeat = {};
			state.repeatTiming = {};
			RetireContinuousPress(state.continuousPress, pressId);
		}

		void InvokeDirection(std::size_t surfaceIndex,bool next,WorkspaceMode expectedMode=WorkspaceMode::Hidden,
			bool allowDebugDelay=true, std::uint64_t pressId=0, const DebugNavigationDelay* delayed=nullptr)
		{
			if (surfaceIndex >= surfaces.size()) return;
			{ std::scoped_lock lock(snapshotMutex);
			  if (debugNavigationDelay.Matches(publishedPpt,{})) return; }
			decltype(PptCallbacks::nextPage) callback;
			decltype(PptCallbacks::repeatPage) repeatCallback;
			auto& state = surfaces[surfaceIndex];
			if (pressId && state.continuousPress.id != pressId) return;
			const auto ppt = Snapshot();
			const auto liveMode=ResolvePptWindowMode(SurfaceFor(surfaceIndex),ppt);
			if (liveMode != WorkspaceMode::PptCompact || (expectedMode != WorkspaceMode::Hidden && expectedMode != liveMode)) return;
			// 同步提升窗口或调试延迟期间可能换场，不能把旧按压重新归给当前放映。
			const auto session = delayed ? delayed->session : state.pressedPptSession;
			const auto& token = delayed ? delayed->showToken : state.pressedShowToken;
			const auto workspace = delayed ? delayed->workspaceEpoch : state.pressedWorkspaceEpoch;
			if ((session && session != ppt.layout.session) || (workspace && workspace != PptNavigationWorkspaceEpoch())
				|| (token.active && (token.localSession != ppt.layout.session || !Business::IsCurrentPptInputSession(token)))) return;
			const auto action = ResolvePptDirectionAction(next, ppt);
			if (pressId && !IsPptDirectionActionRepeatable(action))
			{
				RetireContinuousPress(state, pressId);
				return;
			}
			{
				std::scoped_lock lock(callbackMutex);
				if (ppt.presentationVisible && pressId) repeatCallback = pptCallbacks.repeatPage;
				// 结束图标只限制连发，单击仍由宿主按 Next 决定是否结束放映。
				else if (ppt.presentationVisible) callback = next ? pptCallbacks.nextPage : pptCallbacks.previousPage;
			}
			UiDiag::Log(SurfaceName(surfaceIndex),nullptr,"action",(callback||repeatCallback)?"direction_callback_dispatched":"no_direction_callback",0,nullptr,"next=%d mode=%u ppt_visible=%d page=%d total=%d",next,static_cast<unsigned>(liveMode),ppt.presentationVisible,ppt.currentPage,ppt.totalPage);
			if (!callback && !repeatCallback) return;
			if (allowDebugDelay && Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations
				&& ppt.currentPage > 0 && ppt.recovery.kind == PptRecovery::Kind::None)
			{
				// 先展示等待，再交给业务队列，人工延迟不消耗 COM/加载的真实超时预算。
				{ std::scoped_lock lock(snapshotMutex);
				  debugNavigationDelay = {std::chrono::steady_clock::now()+std::chrono::seconds(10),
					surfaceIndex,next,false,ppt.layout.session,
					ppt.layout.epoch,ppt.currentPage,pressId,token,workspace};
				  AdvancePublicationLocked(true); }
				RequestAll(); Inkeys::UI::UI3::WakeInteractionWorker();
				return;
			}
			// 先登记控件发起的翻页，随后的页码发布不能被误判为翻页笔/键盘翻页。
			const auto now = std::chrono::steady_clock::now();
			lastControlNavigation.store(now.time_since_epoch().count(), std::memory_order_release);
			MarkIdleActivity(surfaceIndex, now);
			if (pressId)
			{
				if (state.continuousPress.Dispatch(pressId, action))
					repeatCallback(next, pressId, state.pressedShowToken, state.pressedWorkspaceEpoch);
			}
			else callback(token, workspace);
		}

		// 返回是否已交给业务。
		bool InvokePptPreview(PptRecovery::State pressedRecovery = {})
		{
			const auto ppt = Snapshot();
			if (!ppt.presentationVisible || ppt.whiteboardCovered) return false;
			if (pressedRecovery.revision || ppt.recovery.revision)
			{
				if (!ppt.recovery.CanRetry(pressedRecovery)) return false;
				std::function<void(PptRecovery::State)> retry;
				{ std::scoped_lock lock(callbackMutex); retry = pptCallbacks.retryCanvas; }
				if (retry) retry(pressedRecovery);
				return static_cast<bool>(retry);
			}
			std::function<void()> callback;
			{
				std::scoped_lock lock(callbackMutex);
				callback = pptCallbacks.viewShow;
			}
			if (callback) callback();
			return static_cast<bool>(callback);
		}

		// 画布恢复的各个阶段里上一页、页码、下一页能不能按。界面灰显与插件查询共用这一份。
		[[nodiscard]] std::array<bool,3> ResolvePptRecoveryInteractive(const PptRecovery::State& recovery) noexcept
		{
			if(recovery.kind==PptRecovery::Kind::None)return {true,true,true};
			// 例行准备期间页码仍不可点；自动重试中全部锁定。
			if(recovery.kind==PptRecovery::Kind::Recovering)
				return recovery.ordinaryPreparation?std::array<bool,3>{true,false,true}:std::array<bool,3>{};
			// 失败：能重试时页码变成“重试”；上/下一页被画布恢复拦截，保持不可点。
			return {false,recovery.retryAvailable,false};
		}

		// 白板没有PPT场次，固定一个非零身份供加载指示器按“一次等待”门控。
		static constexpr std::uint64_t WhiteboardLoadingSession=~std::uint64_t{0};

		// 页码槽状态规范：左槽始终保留页码（失败类可重试时换成原因词），右槽换成状态词；
		// 文字、变浅与加载环都由Scene按同一个500ms门控展示，这里只给出“到点之后”的内容。
		static void AssignLoadState(PageContent& content,const PptState& ppt)
		{
			using Inkeys::UI::Bar::BarPageLoadState;
			const auto& labels=I18nKey.UI.Bar.CanvasRecovery;
			const auto kind=ppt.recovery.kind;
			if(!content.whiteboard){
				const auto allowed=ResolvePptRecoveryInteractive(ppt.recovery);
				for(std::size_t index=0;index<allowed.size();++index)content.interactive[index]=content.interactive[index]&&allowed[index];
			}
			if(content.whiteboard){
				if(content.switching){content.loadState=BarPageLoadState::Loading;content.statusSecondary=IW(labels.Wait);}
			}else if(kind==PptRecovery::Kind::Recovering&&ppt.recovery.ordinaryPreparation){
				// 例行准备期间长按连续翻页时沿用上游的等待提示开关。
				if(content.navigationWaitingPrevious||content.navigationWaitingNext){
					content.loadState=BarPageLoadState::Loading;content.statusSecondary=IW(labels.Wait);
				}
			}else if(kind==PptRecovery::Kind::Recovering){
				// 自动重试中：页码不变、全部锁定，右槽显示“恢复中”。
				content.loadState=BarPageLoadState::Loading;content.statusSecondary=IW(labels.Recovering);
			}else if(kind!=PptRecovery::Kind::None){
				const char* key=labels.Failed;
				switch(kind){
				case PptRecovery::Kind::Conflict:key=labels.Conflict;break;
				case PptRecovery::Kind::ReadFailed:key=labels.ReadFailed;break;
				case PptRecovery::Kind::PresentFailed:key=labels.PresentFailed;break;
				default:break;
				}
				if(ppt.recovery.retryAvailable){
					// 可重试：左槽原因词、右槽“重试”。
					content.loadState=BarPageLoadState::RetryableFailed;
					content.statusPrimary=IW(key);content.statusSecondary=IW(labels.Retry);
				}else{
					// 终态失败：页码不变、右槽原因词，整体保持灰色不可点（环退场）。
					content.loadState=BarPageLoadState::FinalFailed;content.statusSecondary=IW(key);
				}
			}else if(content.navigationWaitingPrevious||content.navigationWaitingNext){
				content.loadState=BarPageLoadState::Loading;content.statusSecondary=IW(labels.Wait);
			}
			if(content.loadState!=BarPageLoadState::None)content.kind=Inkeys::UI::Bar::BarPageContentKind::Status;
			// 小尺寸页码槽放不下状态词：保留页码，状态只由加载环与边框表达（空串表示不替换该槽）。
			if(content.compact){content.statusPrimary.clear();content.statusSecondary.clear();}
		}

		[[nodiscard]] PageContent BuildPageContent(std::size_t index,WorkspaceMode mode,
			const PptState& ppt,const WhiteboardState& whiteboard,
			BarSizeMode sizeMode = Inkeys::UI::Bar::AppliedSizeMode())
		{
			PageContent content;
			content.surface=static_cast<unsigned>(index);
			content.whiteboard=mode==WorkspaceMode::WhiteboardExpanded;
			// 小尺寸档位来自主栏已落地值；表面据此在下一次配置时切换 1×1/2×1 布局。
			content.compact=sizeMode==BarSizeMode::Compact;
			// 白板没有PPT场次；用固定非零身份让加载指示器在白板里同样按“一次等待”门控。
			content.loadingSession=content.whiteboard?WhiteboardLoadingSession:ppt.layout.session;
			// 工作区交接期间宿主也会置 switching；它只锁输入，不能把淡入/淡出中的页码换成“加载中”再换回。
			const bool pageSwitching=whiteboard.switching&&!::WhiteboardSwitching();
			content.switching=pageSwitching;
			content.nextIsAdd=whiteboard.nextIsAdd;content.nextIsEndShow=!content.whiteboard&&IsPptEndPage(ppt);
			// 已观测的页面Pending独立于命令outstanding，通用准备不猜测上/下页方向。
			const bool pagePreparing=IsPptPagePreparing(ppt);
			content.navigationWaitingPrevious=!content.whiteboard&&(pagePreparing||IsPptNavigationWaiting(ppt,false));
			content.navigationWaitingNext=!content.whiteboard&&(pagePreparing||IsPptNavigationWaiting(ppt,true));
			content.unsaved=whiteboard.unsaved;content.menu=whiteboard.menu;
			if(content.whiteboard){
				// 小尺寸页码槽宽有限：白板显示同样封顶 999（业务仍使用真实页数）。
				if(content.compact){content.currentPage=PageNumber(whiteboard.currentPage,999);content.totalPage=L"/"+PageNumber(whiteboard.totalPage,999);}
				else{content.currentPage=std::to_wstring(whiteboard.currentPage);content.totalPage=L"/"+std::to_wstring(whiteboard.totalPage);}

				content.enabled={whiteboard.previousEnabled,whiteboard.pageEnabled,whiteboard.nextEnabled};
				content.interactive={whiteboard.previousInteractive,whiteboard.pageInteractive,whiteboard.nextInteractive};
			}else{
				// 竖向槽与小尺寸 2×1 页码宽度有限，统一封顶 999，保证"999/999"放得下。
				const int maximum=index>=2||content.compact?999:9999;
				const int visibleCurrent=ppt.numericPageOverride?ppt.displayedCurrentPage:ppt.currentPage;
				const int visibleTotal=ppt.numericPageOverride?ppt.displayedTotalPage:ppt.totalPage;
				content.currentPage=PageNumber(visibleCurrent,maximum);content.totalPage=L"/"+PageNumber(visibleTotal,maximum);
			}
			content.previousLabel=IW(I18nKey.UI.Bar.MainButtons.WhiteboardPreviousLabel);
			content.nextLabel=IW(content.whiteboard&&whiteboard.nextIsAdd?I18nKey.UI.Bar.MainButtons.WhiteboardAddPageLabel:
				!content.whiteboard&&content.nextIsEndShow?I18nKey.UI.Bar.MainButtons.EndPresentationLabel:I18nKey.UI.Bar.MainButtons.WhiteboardNextLabel);
			content.moreLabel=IW(I18nKey.UI.Bar.MainButtons.MoreLabel);
			content.unsavedLabel=IW(I18nKey.UI.Bar.MainButtons.WhiteboardUnsavedLabel);
			content.actionLabels={IW(I18nKey.UI.Bar.MainButtons.CloseWhiteboardLabel),IW(I18nKey.UI.Bar.MainButtons.MinimizeWhiteboardLabel),IW(I18nKey.UI.Bar.MainButtons.WhiteboardThemeLabel)};
			content.patternLabels={IW(I18nKey.UI.Bar.MainButtons.WhiteboardBlankLabel),IW(I18nKey.UI.Bar.MainButtons.WhiteboardDotsLabel),IW(I18nKey.UI.Bar.MainButtons.WhiteboardGridLabel)};
			content.sectionLabels={IW(I18nKey.UI.Bar.MainButtons.WhiteboardBackgroundColorLabel),IW(I18nKey.UI.Bar.MainButtons.WhiteboardBackgroundStyleLabel)};
			content.backgroundRgb=whiteboard.backgroundRgb;content.pattern=whiteboard.pattern;
			if (!content.whiteboard)
			{
				std::scoped_lock lock(snapshotMutex);
				if (debugNavigationDelay.Matches(ppt, whiteboard))
				{
					content.interactive = {false,false,false};
					content.navigationWaitingPrevious = !debugNavigationDelay.next;
					content.navigationWaitingNext = debugNavigationDelay.next;
				}
			}
			AssignLoadState(content,ppt);
			return content;
		}

		[[nodiscard]] bool SameRect(const RECT& left, const RECT& right) noexcept
		{
			return EqualRect(&left, &right) != FALSE;
		}

		std::uint8_t VisiblePptMask(const PptState& ppt) noexcept;

		// 拖动与渲染共用同一代的保守预算；纯位置直移可复用原预算。
		[[nodiscard]] PageControlSurfaceBudget ResolveGroupBudgetLocked(
			const RenderSnapshot& snapshot, const RECT& monitor, float dpiScale,
			std::uint64_t directRevision, std::uint64_t deviceGeneration,
			bool reuseAfterDirectMove, float uiScale) noexcept
		{
			if (groupLayoutBudget.valid
				&& groupLayoutBudget.publicationRevision == snapshot.revision
				&& groupLayoutBudget.deviceGeneration == deviceGeneration
				&& groupLayoutBudget.dpiScale == dpiScale
				&& groupLayoutBudget.uiScale == uiScale
				&& SameRect(groupLayoutBudget.monitor, monitor)
				&& (reuseAfterDirectMove
					|| groupLayoutBudget.directRevision == directRevision))
				return groupLayoutBudget.budget;

			std::array<PageControlSurfaceBudget, 4> local{};
			for (std::size_t item = 0; item < local.size(); ++item)
			{
				const auto& state = surfaces[item];
				const float oldScale = NormalizeScale(state.appliedSceneScale);
				local[item].presentationOutsetDip =
					static_cast<float>(state.scene.PresentationOutsetPixels()) / oldScale;
				if (auto* context = state.frameTarget->DeviceContext())
					local[item].bitmapLimit = (std::min)(
						local[item].bitmapLimit, context->GetMaximumBitmapSize());
			}
			if (hiddenTestBudgetOverrideEnabled.load(std::memory_order_relaxed))
			{
				local[0] = { 10.0F, 16384 };
				local[1] = { 35.0F, 512 };
			}
			groupLayoutBudget = { monitor, dpiScale, uiScale, snapshot.revision,
				directRevision, deviceGeneration,
				ResolvePageControlGroupBudget(local,
					VisiblePptMask(snapshot.ppt)), true };
			return groupLayoutBudget.budget;
		}

		bool ApplySceneBounds(SurfaceState& state, const RECT& bounds,
			float scale) noexcept
		{
			const float normalizedScale = NormalizeScale(scale);
			// 当前 bounds 仍逐帧插值，字体单独接收同一动画的最终倍率。
			state.scene.SetFontTargetScale(state.bounds.initialized?state.bounds.targetScale:normalizedScale);
			if (!ShouldApplyPageControlSceneBounds(
				state.appliedSceneBoundsReady, state.appliedSceneBounds,
				state.appliedSceneScale, bounds, normalizedScale)) return true;
			if (!state.scene.SetBounds(bounds, normalizedScale)) return false;
			// Scene::SetBounds 即使输入不变也会唤醒；仅在成功应用后推进缓存。
			state.appliedSceneBounds = bounds;
			state.appliedSceneScale = normalizedScale;
			state.appliedSceneBoundsReady = true;
			return true;
		}

		void AdvanceBounds(AnimatedBounds& animation,std::chrono::steady_clock::time_point now) noexcept
		{
			if(animation.frameTime==now)return;
			// 第一次推进只建立基准（dt=0），之后按帧间隔推进。
			if(!animation.frameTime.time_since_epoch().count())animation.clock.Rebase(now);
			const double dt=animation.clock.Tick(now);
			animation.frameTime=now;
			const auto frame=UiAnimationAdvanceContextClass::ForFrame(dt,static_cast<double>(UiAnimationSpeedRate));
			if(!animation.active || UiHoldOnZeroDt(frame))return;
			animation.active=false;
			for(auto& value:animation.values)animation.active|=UiAdvanceAnimation(value,frame).active;
			if(animation.sceneSized){animation.anchorX=animation.values[0].val;animation.anchorBottom=animation.values[1].val;}
			else{animation.left=animation.values[0].val;animation.top=animation.values[1].val;
				animation.right=animation.values[2].val;animation.bottom=animation.values[3].val;}
			animation.scale=animation.values[4].val;
		}

		void RetargetBounds(AnimatedBounds& animation,const RECT& target,double scale,bool animate,
			std::chrono::steady_clock::time_point now) noexcept
		{
			AdvanceBounds(animation,now);
			if(animation.initialized&&SameRect(animation.target,target)&&animation.targetScale==scale
				&&(animate||!animation.active))return;
			const bool direct=!animation.initialized||!animate;
			// 底栏只动画水平/底部锚点和倍率，宽高始终来自 Scene 同帧列表几何。
			const std::array<double,5> targets=animation.sceneSized
				?std::array<double,5>{static_cast<double>(animation.rightAnchored?target.right:target.left),static_cast<double>(target.bottom),0,0,scale}
				:std::array<double,5>{static_cast<double>(target.left),static_cast<double>(target.top),static_cast<double>(target.right),static_cast<double>(target.bottom),scale};
			for(std::size_t i=0;i<animation.values.size();++i)
				if(direct)animation.values[i].SetDirect(targets[i]);else animation.values[i].SetTar(targets[i],LayoutTransitionDurationSeconds());
			animation.target=target;animation.targetScale=scale;animation.initialized=true;animation.active=!direct;
			if(animation.sceneSized){animation.anchorX=animation.values[0].val;animation.anchorBottom=animation.values[1].val;}
			else{animation.left=animation.values[0].val;animation.top=animation.values[1].val;
				animation.right=animation.values[2].val;animation.bottom=animation.values[3].val;}
			animation.scale=animation.values[4].val;
		}

		[[nodiscard]] RECT CurrentBounds(const AnimatedBounds& animation) noexcept
		{
			RECT result{
				static_cast<LONG>(std::lround(animation.left)),
				static_cast<LONG>(std::lround(animation.top)),
				static_cast<LONG>(std::lround(animation.right)),
				static_cast<LONG>(std::lround(animation.bottom)) };
			if (result.right <= result.left) result.right = result.left + 1;
			if (result.bottom <= result.top) result.bottom = result.top + 1;
			return result;
		}

		bool ApplyCurrentSceneBounds(SurfaceState& state) noexcept
		{
			if(state.bounds.sceneSized){
				const auto geometry=state.scene.Geometry();
				const double width=std::lround(geometry.bodyBounds.Width()*state.bounds.scale);
				const double height=std::lround(geometry.bodyBounds.Height()*state.bounds.scale);
				state.bounds.left=state.bounds.rightAnchored?state.bounds.anchorX-width:state.bounds.anchorX;
				state.bounds.right=state.bounds.left+width;state.bounds.bottom=state.bounds.anchorBottom;
				state.bounds.top=state.bounds.bottom-height;
			}
			return ApplySceneBounds(state,CurrentBounds(state.bounds),static_cast<float>(state.bounds.scale));
		}

		[[nodiscard]] bool MiddleSnapMatches(std::size_t index, const PptState& frame,
			const ResolvedSurfaceLayout& target) noexcept
		{
			if (index < 2 || !middleSnap.latched || !frame.presentationVisible
				|| frame.layout.session != middleSnap.session || frame.layout.epoch != middleSnap.epoch
				|| frame.layout.pairVersions[1] != middleSnap.revision
				|| frame.layout.middlePairHeight != 0.0F || target.mode != WorkspaceMode::PptCompact) return false;
			const std::size_t item = index - 2;
			return target.logicalBounds.top == middleSnap.targetTop[item]
				&& target.logicalBounds.right - target.logicalBounds.left == middleSnap.size[item].cx
				&& target.logicalBounds.bottom - target.logicalBounds.top == middleSnap.size[item].cy
				&& std::abs(target.scale - middleSnap.scale[item]) <= 0.0001F;
		}

		[[nodiscard]] RECT ResolveMiddleSnapBounds(std::size_t index,
			const ResolvedSurfaceLayout& target, std::chrono::steady_clock::time_point now) noexcept
		{
			RECT result = target.logicalBounds;
			if (!middleSnap.active) return result;
			// renderer 的整批 frameTime 可早于最新 owner 采样；两面共用单调时间，禁止回拉。
			middleSnap.sampledAt = (std::max)(now, middleSnap.sampledAt);
			const double progress = (std::clamp)(std::chrono::duration<double>(
				middleSnap.sampledAt - middleSnap.started).count() / std::chrono::duration<double>(MiddleSnapDuration).count(), 0.0, 1.0);
			const std::size_t item = index - 2;
			const LONG height = result.bottom - result.top;
			// 复用 UI3 PageControl 原有 cubic 曲线；仅 Y 修正，X 始终采用最新拖动目标。
			result.top = static_cast<LONG>(std::lround(middleSnap.startTop[item]
				+ (middleSnap.targetTop[item] - middleSnap.startTop[item]) * (1.0 - std::pow(1.0 - progress, 3.0))));
			result.bottom = result.top + height;
			if (progress >= 1.0) middleSnap.active = false;
			return result;
		}

		void UpdateMiddleSnap(const PptState& frame,
			const std::array<ResolvedSurfaceLayout, 2>& targets,
			bool centerSnapped, std::chrono::steady_clock::time_point now) noexcept
		{
			if (!centerSnapped) { middleSnap = {}; return; }
			bool sameTarget = middleSnap.latched && middleSnap.session == frame.layout.session
				&& middleSnap.epoch == frame.layout.epoch;
			for (std::size_t item = 0; item < targets.size(); ++item)
			{
				const auto& target = targets[item];
				const auto& state = surfaces[item + 2];
				const auto current = CurrentBounds(state.bounds);
				if (!state.bounds.initialized || state.configuredMode != WorkspaceMode::PptCompact
					|| !state.targetVisible || std::abs(state.bounds.scale - target.scale) > 0.0001
					|| current.right - current.left != target.logicalBounds.right - target.logicalBounds.left
					|| current.bottom - current.top != target.logicalBounds.bottom - target.logicalBounds.top)
				{ middleSnap = {}; return; } // 真实布局/DPI变化继续由原工作区动画处理。
				sameTarget = sameTarget && middleSnap.targetTop[item] == target.logicalBounds.top
					&& std::abs(middleSnap.scale[item] - target.scale) <= 0.0001F;
			}
			if (!sameTarget)
			{
				middleSnap = {};
				middleSnap.session = frame.layout.session;
				middleSnap.epoch = frame.layout.epoch;
				middleSnap.started = now; // 整个 pair 只有一个起始时刻，带内 Move/页发布不重启。
				middleSnap.sampledAt = now;
				middleSnap.latched = true;
				for (std::size_t item = 0; item < targets.size(); ++item)
				{
					const auto current = CurrentBounds(surfaces[item + 2].bounds);
					const auto& target = targets[item];
					middleSnap.startTop[item] = current.top;
					middleSnap.targetTop[item] = target.logicalBounds.top;
					middleSnap.size[item] = { target.logicalBounds.right - target.logicalBounds.left,
						target.logicalBounds.bottom - target.logicalBounds.top };
					middleSnap.scale[item] = target.scale;
					middleSnap.active = middleSnap.active || current.top != target.logicalBounds.top;
				}
			}
			middleSnap.revision = frame.layout.pairVersions[1];
		}

		[[nodiscard]] bool ConfigureSurface(std::size_t index, WorkspaceMode desiredMode,
			const PptState& ppt, const WhiteboardState& whiteboard,
			const RECT& monitor, const ResolvedSurfaceLayout& target,
			std::uint64_t revision,
			std::chrono::steady_clock::time_point now,
			bool dragPositionOwned, const char*& failedStage)
		{
			auto& state=surfaces[index];
			state.bounds.sceneSized=index<2;state.bounds.rightAnchored=index==1;
			const auto visualMode=desiredMode==WorkspaceMode::Hidden
				?(state.sceneConfigured?state.configuredMode:WorkspaceMode::PptCompact):desiredMode;
			const bool modeChanged=state.sceneConfigured&&state.configuredMode!=visualMode;
			// 淡出期间保留离场前内容：退场后的页码/加载状态与语言都不能在渐隐途中改写文字与按钮外观。
			const bool fadingOut=state.sceneConfigured&&desiredMode==WorkspaceMode::Hidden;
			const auto languageRevision = I18n::revision();
			if(!state.sceneConfigured || modeChanged || (!fadingOut&&(state.observedRevision!=revision || state.localeRevision!=languageRevision))){
				// 界面尺寸热切换同样走布局过渡，避免控件尺寸瞬间跳变。
				const bool compactChanged=state.sceneConfigured
					&&state.configuredContent.compact!=(Inkeys::UI::Bar::AppliedSizeMode()==BarSizeMode::Compact);
				const bool animate=(modeChanged&&ShouldAnimateWorkspaceLayout(SurfaceFor(index),state.configuredMode,visualMode,state.targetVisible))
					||(compactChanged&&state.targetVisible&&!modeChanged);
				WaitTrace::Fields contentFields;
				if(WaitTrace::Enabled()&&visualMode==WorkspaceMode::PptCompact){
					contentFields.session=ppt.layout.session;contentFields.layoutSession=ppt.layout.session;contentFields.layoutEpoch=ppt.layout.epoch;
					contentFields.publication=ppt.publicationRevision;contentFields.revision=revision;contentFields.surface=static_cast<int>(index);
					contentFields.mode=static_cast<unsigned>(visualMode);contentFields.recoveryKind=static_cast<unsigned>(ppt.recovery.kind);
					contentFields.contentCurrentPage=ppt.numericPageOverride?ppt.displayedCurrentPage:ppt.currentPage;
					contentFields.contentTotalPage=ppt.numericPageOverride?ppt.displayedTotalPage:ppt.totalPage;
					contentFields.flags=(ppt.presentationActive?WaitTrace::PositionActive:0)|(ppt.presentationVisible?WaitTrace::Visible:0);
				}
				// 仅包本次真实PPT配置；白板/无效上下文屏蔽外层，不能套用其PPT场次。
				bool configured;
				{ WaitTrace::ContentScope contentTrace(contentFields);
				  state.configuredContent=BuildPageContent(index,visualMode,ppt,whiteboard);
				  configured=state.scene.ConfigurePagination(state.configuredContent,animate?LayoutTransitionDurationSeconds():0);
				  if(compactChanged)state.compactTransitionPending=true; }
				if(!configured){
					failedStage="pagination-configure";
					auto fields=WaitingFields(ppt,static_cast<int>(index),revision);fields.mode=static_cast<unsigned>(visualMode);
					WaitTrace::Capture(WaitTrace::Stage::Configure,fields,WaitTrace::Result::ConfigureFailed);return false;
				}
				auto fields=WaitingFields(ppt,static_cast<int>(index),revision);fields.mode=static_cast<unsigned>(visualMode);
				WaitTrace::Capture(WaitTrace::Stage::Configure,fields,WaitTrace::Result::Configured);
				// 相同文字的新业务修订仍须经过成功提交，不能仅更新输入身份就提前确认页面。
				if(!state.scene.IsInvalidated())state.forceFullPresentation=true;
				if(!state.sceneConfigured){state.scene.SetHooks({{},[index]{RequestSurface(index);}});state.scene.SetOpacity(0,0);state.opacityTarget=0;}
			}
			if(index>=2){
				MiddleSnapRequest request;{std::scoped_lock lock(middleSnapRequestMutex);request=middleSnapRequest;}
				if(!request.layout.session)middleSnap={};
				else if(dragPositionOwned&&request.layout.session==ppt.layout.session&&request.layout.epoch==ppt.layout.epoch
					&&request.layout.pairVersions[1]==ppt.layout.pairVersions[1]){
					auto frame=ppt;
					// 从本帧实际 target 取相同有效尺度，fixture 未派生 uiScale 时也不重复 DPI。
					frame.uiScale=target.scale/NormalizeRuntimeControlScale(ppt.layout.middlePairScale);
					const std::array targets{ResolveSurfaceLayout(Surface::MiddleLeft,monitor,1.0F,frame,whiteboard),
						ResolveSurfaceLayout(Surface::MiddleRight,monitor,1.0F,frame,whiteboard)};
					UpdateMiddleSnap(ppt,targets,request.centerSnapped,request.sampledAt);
				}
			}
			const bool wasVisible=state.targetVisible;state.targetVisible=desiredMode!=WorkspaceMode::Hidden;
			if(modeChanged||(wasVisible&&!state.targetVisible)||(whiteboard.switching&&!state.renderedWhiteboard.switching)){
				// 工作区交接只投递取消；指针和长按仍由唯一输入 worker 清理。
				Inkeys::UI::UI3::SurfaceInputEvent cancel;cancel.window=Inkeys::Window::GetService().Handle(Roles[index]);
				cancel.generation=inputLifecycle.load(std::memory_order_acquire);cancel.message=WM_CANCELMODE;
				if(cancel.window)(void)Inkeys::UI::UI3::SubmitSurfaceInput(cancel);
			}
			const bool entering=!wasVisible&&state.targetVisible;
			if(!state.bounds.initialized&&entering&&index>=2)
				RetargetBounds(state.bounds,ResolveHiddenSurfaceBounds(SurfaceFor(index),monitor,target.logicalBounds),target.scale,false,now);
			{
				// 每次进入可淡化的 PPT 可见态（含从白板返回）都从不透明开始计时。
				const bool idleEligible=state.targetVisible&&desiredMode==WorkspaceMode::PptCompact
					&&ppt.idleFadeSeconds>0&&(index<2?ppt.idleFadeBottomPair:ppt.idleFadeMiddlePair);
				if(idleEligible&&(!state.idleEligible||state.idleSession!=ppt.layout.session)){
					// 同一可见栏只切配置时保留真实悬停/按压；场景/场次进入才退休旧接触。
					if(wasVisible&&!modeChanged&&state.idleSession==ppt.layout.session)MarkIdleActivity(index,now);
					else ResetIdleFade(index,now);
					state.scene.SetIdleFade(false,0);
				}
				state.idleEligible=idleEligible;state.idleSession=ppt.layout.session;
				auto& signals=idleFade[index];
				const auto fade=ResolvePptIdleFade({ppt.idleFadeSeconds,idleEligible,
					signals.hovered.load(std::memory_order_acquire)||signals.pressed.load(std::memory_order_acquire),
					signals.consumedExternalTurn.load(std::memory_order_acquire)!=externalTurnSerial.load(std::memory_order_acquire),
					std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(signals.activity.load(std::memory_order_acquire))),now});
				signals.dimmed.store(fade.dimmed,std::memory_order_release);
				if(idleDeadlines[index].Publish(fade.wake))Inkeys::UI::UI3::WakeInteractionWorker();
				// 显隐只负责工作区过渡；闲置在 Scene 内分开限制背景与内容。
				state.scene.SetIdleFade(fade.dimmed,desiredMode!=WorkspaceMode::PptCompact?0
					:fade.dimmed?PptIdleFadeOutSeconds:PptIdleFadeInSeconds);
				const double opacity=state.targetVisible?1.0:0.0;
				if(opacity!=state.opacityTarget){
					state.scene.SetOpacity(opacity,LayoutTransitionDurationSeconds());
					state.opacityTarget=opacity;
				}
			}
			const bool settleDragPosition = dragPositionOwned && wasVisible && state.targetVisible
				&& !modeChanged && desiredMode == WorkspaceMode::PptCompact && state.bounds.initialized
				&& std::abs(state.bounds.scale - target.scale) <= 0.0001
				&& state.bounds.target.right - state.bounds.target.left == target.logicalBounds.right - target.logicalBounds.left
				&& state.bounds.target.bottom - state.bounds.target.top == target.logicalBounds.bottom - target.logicalBounds.top;
			const bool animateBounds=!settleDragPosition&&state.bounds.initialized&&(wasVisible||state.targetVisible)&&(!entering||index>=2);
			if(!state.targetVisible&&state.bounds.initialized&&ShouldPreserveSurfaceBoundsWhileHiding(SurfaceFor(index))){
				AdvanceBounds(state.bounds,now);RetargetBounds(state.bounds,CurrentBounds(state.bounds),state.bounds.scale,false,now);
			}else if(settleDragPosition&&MiddleSnapMatches(index,ppt,target))
				RetargetBounds(state.bounds,ResolveMiddleSnapBounds(index,target,now),target.scale,false,now);
			else{
				if(index>=2)middleSnap={};
				RetargetBounds(state.bounds,target.logicalBounds,target.scale,animateBounds,now);
			}
			AdvanceBounds(state.bounds,now);
			state.scene.SetLoadingIndicatorVisible(state.targetVisible&&visualMode!=WorkspaceMode::Hidden);
			(void)state.scene.Advance(now);
			if(loadingDeadlines[index].Publish(state.scene.LoadingIndicatorDeadline()))Inkeys::UI::UI3::WakeInteractionWorker();
			state.inputLocked=ShouldLockSurfaceInput(state.targetVisible,
				(state.bounds.active||state.scene.Geometry().layoutAnimating)&&!settleDragPosition,WhiteboardWorkspaceSwitching(whiteboard));
			if(!ApplyCurrentSceneBounds(state)){failedStage="pagination-bounds";return false;}
			// 被冻结的修订不记为已观测，重新可见时按最新发布与语言重建内容。
			state.sceneConfigured=true;state.configuredMode=visualMode;if(!fadingOut){state.observedRevision=revision;state.localeRevision=languageRevision;}state.renderedWhiteboard=whiteboard;
			return true;
		}

		enum class PresentStatus : std::uint8_t
		{
			Success,
			Retry,
			DeviceLost,
		};

		// 四个翻页表面各用一个持续失败槽，健康表面的成功不能清掉另一表面的故障计时。
		[[nodiscard]] Inkeys::Fatal::FailureSlot PageFailureSlot(std::size_t index) noexcept
		{
			return static_cast<Inkeys::Fatal::FailureSlot>(
				static_cast<std::size_t>(Inkeys::Fatal::FailureSlot::UiPageControl) + (index < 4 ? index : 0));
		}

		struct PresentSceneResult
		{
			PresentStatus status = PresentStatus::Retry;
			bool continueRendering = false;
			const char* failureStage = "unknown";
			HRESULT failureHr = S_OK;
			DWORD failureError = ERROR_SUCCESS;
			bool resourcesFailed = false;
			bool deferred = false;
			// 提交阶段（资源、GetDC、ULW、ReleaseDC、EndDraw）失败：由 UI3 帧计数退避负责，宿主不再叠加时间退避。
			bool commitStage = false;
			bool pixelsSubmitted = false;
			std::uint64_t presentationRevision = 0;
			// 只关联本次实际像素提交的诊断attempt；无damage复用不得冒充本次画点。
			std::uint64_t waitingAttempt = 0;
		};

		// 每窗一帧的像素段（生产 RenderSurface 与离屏回调共用，回调只替换提交端 offscreenSink）：
		// 出帧分类、开帧、损伤与刷新范围、调试框范围、受理与重试全部走场景内的 UI3 表面帧管线（ui3-layers.md §7.1），
		// 宿主只做 ULW 提交与四步结果换算。Q-D1：ULW 四步成功即同步受理像素，窗口回执只确认命中、窗口、拖动与页 ACK。
		// forceFullReplacement 只供测试强制整窗；尺寸、底图、设备代次与 forceFullPresentation 的整窗替换在这里统一判定。
		[[nodiscard]] PresentSceneResult PresentPageFrame(std::size_t index,
			SurfaceState& state, HWND hwnd,
			const FrameContext& frameContext, const RECT& presentationBounds,
			SIZE backingCapacity, bool forceFullReplacement,
			bool showDebugFrames, bool hostAdvanced,
			const std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)>* offscreenSink=nullptr,
			std::uint64_t expectedDirectRevision=0,std::uint64_t expectedPublication=0) noexcept
		{
			PresentSceneResult result;
			auto* diagnostics = Inkeys::UI::RenderPipeline::CurrentFrameDiagnostics();
			if (diagnostics)
			{
				diagnostics->capacitySize = backingCapacity;
				diagnostics->viewport = presentationBounds;
				diagnostics->source = {};
				diagnostics->zoom = state.bounds.scale;
			}
			const UINT width = static_cast<UINT>(presentationBounds.right
				- presentationBounds.left);
			const UINT height = static_cast<UINT>(presentationBounds.bottom
				- presentationBounds.top);
			if ((!hwnd && !offscreenSink) || width == 0 || height == 0)
			{
				result.failureStage = "invalid-presentation";
				result.failureError = ERROR_INVALID_WINDOW_HANDLE;
				if (diagnostics) diagnostics->presentFailed = true;
				return result;
			}
			auto& scene = state.scene;
			auto& frame = scene.Frame();
			auto& decision = scene.PresentDecision();
			const SIZE presentationSize{ static_cast<LONG>(width), static_cast<LONG>(height) };
			// 整窗替换的结构事实（d0 B1）：与上次受理的尺寸、底图、设备代次不同，或宿主要求整窗（回执失败、配置等）。
			const bool replace = forceFullReplacement || state.forceFullPresentation
				|| !state.committedPresentationReady
				|| state.committedPresentationSize.cx != presentationSize.cx
				|| state.committedPresentationSize.cy != presentationSize.cy
				|| state.committedBackingCapacity.cx != backingCapacity.cx
				|| state.committedBackingCapacity.cy != backingCapacity.cy
				|| state.committedDeviceGeneration != frameContext.epoch.generation;
			// 不变量：开帧前推进与 Render 用同一 frameTime。Render 内的 Advance(now,false) 因此走同帧早退，
			// 开帧期间不会刷新光照或并入损伤（只可能出现字号策略的 RequireFull，管线把它留到下一帧）。
			(void)scene.Advance(frameContext.frameTime);
			if (replace) frame.RequireFull();
			// Q-D2：提交阶段失败的帧计数退避；序号按每次出帧调度递增，业务修订或设备代次变化即重置。
			if (++state.presentAttemptFrameSerial == 0)
			{
				state.presentAttemptFrameSerial = 1;
				decision.ResetFailureRecovery();
			}
			decision.ObserveDemandGeneration(expectedPublication);
			decision.ObserveDeviceGeneration(frameContext.epoch.generation);
			const auto facts = scene.TakeFrameFacts(hostAdvanced);
			(void)frame.Classify({ facts.advanced, false, facts.lighting, false, facts.progressOnly,
				showDebugFrames, false });
			// 续帧：宿主推进、场景动画/加载环/字号修正，或管线仍有出帧需求（整块重试、末帧）。
			const auto continueRendering = [&]
			{
				return hostAdvanced || scene.AnimationActive() || scene.LoadingIndicatorAnimationActive()
					|| scene.FontAnimationsActive() || decision.ShouldPresent();
			};
			if (!decision.ShouldPresent())
			{
				result.status = PresentStatus::Success;
				result.continueRendering = continueRendering();
				return result;
			}
			if (decision.HasFailureBackoff() && !decision.CanAttemptPresent(state.presentAttemptFrameSerial))
			{
				// 退避期内不尝试提交，也不计为新的失败。
				if (diagnostics) diagnostics->backoffSkipped = true;
				result.failureStage = "present-backoff";
				result.deferred = true;
				result.continueRendering = true;
				return result;
			}
			const HRESULT resourceHr = hiddenTestBlockedResourceSurface.load(
				std::memory_order_relaxed) == static_cast<int>(index)
				? E_OUTOFMEMORY : EnsureSurfaceTarget(scene, *state.frameTarget,
					frameContext.epoch,
					static_cast<UINT>((std::max)(1L, backingCapacity.cx)),
					static_cast<UINT>((std::max)(1L, backingCapacity.cy)));
			if (diagnostics)
			{
				diagnostics->resourceResult = resourceHr;
				diagnostics->presentFailed = FAILED(resourceHr);
				// Ensure 成功时实际 target 尺寸就是这次申请的 backing 容量。
				if (SUCCEEDED(resourceHr))
					diagnostics->targetSize = { (std::max)(1L, backingCapacity.cx),
						(std::max)(1L, backingCapacity.cy) };
			}
			// 开帧之前的资源失败没有计划：保留损伤整块重试，按资源失败类别进帧计数退避（同桌面主栏）。
			const auto failResources = [&](const char* stage, HRESULT hr)
			{
				frame.Retain();
				decision.RequireFullDirtyRetry();
				decision.RecordFailure(Inkeys::UI::Bar::BarPresentFailureClass::DeviceResources,
					frameContext.epoch.generation, expectedPublication, state.presentAttemptFrameSerial);
				result.failureStage = stage;
				result.failureHr = hr;
				result.commitStage = true;
			};
			if (FAILED(resourceHr))
			{
				failResources("resources", resourceHr);
				result.resourcesFailed = true;
				result.status = Inkeys::UI::UI3::UiIsDeviceLost(resourceHr)
					? PresentStatus::DeviceLost : PresentStatus::Retry;
				return result;
			}
			auto* rawContext = state.frameTarget->DeviceContext();
			auto* rawGdi = state.frameTarget->GdiInteropRenderTarget();
			if (!rawContext || !rawGdi)
			{
				if (diagnostics)
				{
					diagnostics->resourceResult = E_POINTER;
					diagnostics->presentFailed = true;
				}
				failResources("context", E_POINTER);
				return result;
			}
			// GDI interop 由帧事务在整个提交期间持有。
			ComPtr<ID2D1DeviceContext> context(rawContext);
			// 开帧 → 业务与刷新范围（1 px 保活像素属于 ULW 呈现）→ 调试覆盖层并入；规则全部在管线里。
			const bool registryHasDamage = scene.BeginFramePlan(false);
			const RECT windowTarget{ 0, 0, static_cast<LONG>(width),
				static_cast<LONG>(height) };
			const RECT business = frame.ResolveBusiness();
			const auto plan = frame.ResolvePresent({ business, windowTarget, replace, false, false,
				registryHasDamage, showDebugFrames });
			RECT framePresent = plan.present;
			if (plan.keepAlivePixel)
			{
				// 推进但像素未变：提交 1 像素保活脏区维持帧节奏；该像素按原样重画，不改变画面。
				framePresent = RECT{ windowTarget.left, windowTarget.top,
					windowTarget.left + 1, windowTarget.top + 1 };
			}
			const auto overlay = frame.ResolveDebugPresent({ framePresent, plan.business, windowTarget, {},
				replace, false, showDebugFrames, plan.debugFinalIdleFrame });
			const RECT presentDirty = overlay.present;
			const Inkeys::UI::UI3::SurfaceOverlayCommit overlayCommit{ showDebugFrames, {}, overlay.frameBounds,
				showDebugFrames ? windowTarget : RECT{} };
			// 四步结果经主栏同一换算交给 UI3 决策（失败类别、帧计数退避、整块重试需求）。
			const auto completeAttempt = [&](BOOL presented, HRESULT getDc, HRESULT releaseDc, HRESULT endDraw)
			{
				return decision.CompleteAttempt(Inkeys::UI::Bar::BarPresentAttemptResult::Acquired(
					getDc, presented, releaseDc, endDraw, presentationBounds),
					frameContext.epoch.generation, expectedPublication, state.presentAttemptFrameSerial);
			};
			if (Inkeys::UI::UI3::DirtyRegionTracker::IsEmpty(presentDirty))
			{
				// 本帧不光栅（ULW 声明了保活像素，正常不可达）：空批次同样成功收尾，不留打开的计划。
				(void)completeAttempt(TRUE, S_OK, S_OK, S_OK);
				(void)frame.Accept(plan.revision, overlayCommit);
				result.status = PresentStatus::Success;
				result.continueRendering = continueRendering();
				return result;
			}
			// 与主栏相同：先裁剪，再清理/绘制；保留的大位图不扩大实际工作量。
			FrameStageTimer drawTimer(diagnostics,FrameStage::Draw);
			context->SetTransform(D2D1::Matrix3x2F::Identity());
			// 帧事务：构造即 BeginDraw + 脏区裁剪 + 透明清空；此后每条路径都经它成对结束。
			FrameTransaction transaction(*state.frameTarget, D2D1::RectF(
				static_cast<FLOAT>(presentDirty.left),static_cast<FLOAT>(presentDirty.top),
				static_cast<FLOAT>(presentDirty.right),static_cast<FLOAT>(presentDirty.bottom)));
			WaitTrace::DrawStarted();
			(void)scene.Render(context.Get(),frameContext.frameTime);
			WaitTrace::DrawFinished();
			if (showDebugFrames)
			{
				// 红/绿框表示本帧 damage，蓝框直接表示当前 HWND 提交边界；范围与时机只由管线给出。
				ComPtr<ID2D1SolidColorBrush> damageBrush;
				ComPtr<ID2D1SolidColorBrush> windowBrush;
				const COLORREF damageColor =
					Inkeys::UI::UI3::ResolveDebugFrameColor(plan.debugFinalIdleFrame);
				(void)context->CreateSolidColorBrush(D2D1::ColorF(
					GetRValue(damageColor) / 255.0F,
					GetGValue(damageColor) / 255.0F,
					GetBValue(damageColor) / 255.0F, 1.0F), &damageBrush);
				constexpr COLORREF windowColor = Inkeys::UI::UI3::DebugTextureBoundaryColor;
				(void)context->CreateSolidColorBrush(D2D1::ColorF(
					GetRValue(windowColor) / 255.0F, GetGValue(windowColor) / 255.0F,
					GetBValue(windowColor) / 255.0F, 1.0F), &windowBrush);
				Inkeys::UI::UI3::StrokeDebugFrames(context.Get(), damageBrush.Get(), overlay.frame,
					windowBrush.Get(), Inkeys::UI::UI3::ResolveDebugBoundaryRect(windowTarget));
			}
			transaction.FinishDrawCommands();
			drawTimer.Stop();
			// 提交准备（留在宿主）：原生呈现租约与直移/发布修订核对，位于结束绘制命令之后、GetDC 之前。
			auto nativeLease = hwnd ? Inkeys::Window::GetService().TryAcquirePresentationLease(Roles[index])
				: Inkeys::Window::SurfacePresentationLease{};
			const bool nativeDeferred = hwnd && (!nativeLease
				|| (expectedDirectRevision && expectedDirectRevision != directMoveRevision.load(std::memory_order_acquire))
				|| (expectedPublication && expectedPublication != publishedRevision.load(std::memory_order_acquire)));
			if (nativeDeferred)
			{
				// 延后本帧：不取 DC、不提交，只成对 EndDraw。拒收当前计划并要求一次视觉重试（同桌面，不记提交失败）。
				const FrameTransactionResult deferred = transaction.EndWithoutPresent();
				state.presentLog.Report(SurfaceRoleName(index), deferred);
				const auto end = deferred.endDraw;
				frame.Reject(plan.revision);
				decision.RequireVisualRetry();
				if (FAILED(end))
				{
					decision.RecordFailure(Inkeys::UI::Bar::BarPresentFailureClass::EndDraw,
						frameContext.epoch.generation, expectedPublication, state.presentAttemptFrameSerial);
					result.commitStage = true;
				}
				result.failureStage = "native-presentation-busy"; result.failureHr = end; result.deferred = SUCCEEDED(end);
				result.status = Inkeys::UI::UI3::UiIsDeviceLost(end) ? PresentStatus::DeviceLost : PresentStatus::Retry;
				return result;
			}
			bool presented = false;
			DWORD ulwError = ERROR_SUCCESS;
			if (diagnostics) diagnostics->presentAttempted = true;
			// 提交端：ULW 或离屏测试 sink；失败时紧跟其后取 GetLastError（早于 ReleaseDC）。
			const auto presentPixels = [&](const FramePresentSource& pixels) -> FramePresentOutcome
			{
				POINT destination{ presentationBounds.left, presentationBounds.top };
				POINT sourcePoint{};
				SIZE size{ static_cast<LONG>(width), static_cast<LONG>(height) };
				BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
				UPDATELAYEREDWINDOWINFO info{};
				info.cbSize = sizeof(info);
				info.pptDst = &destination;
				info.psize = &size;
				info.pptSrc = &sourcePoint;
				info.hdcSrc = pixels.sourceDc;
				info.pblend = &blend;
				info.prcDirty = replace ? nullptr : &presentDirty;
				info.dwFlags = ULW_ALPHA;
				if (diagnostics) diagnostics->ulwAttempted = true;
				FrameStageTimer ulwTimer(diagnostics, FrameStage::ULW);
				if (hiddenTestBlockedUlwSurface.load(std::memory_order_relaxed)
					== static_cast<int>(index))
					ulwError = ERROR_GEN_FAILURE;
				else
				{
					SetLastError(ERROR_SUCCESS);
					presented = offscreenSink ? (*offscreenSink)(info)!=FALSE
						: UpdateLayeredWindowIndirect(hwnd, &info) != FALSE;
					if (!presented) ulwError = GetLastError();
					else if (nativeLease) result.presentationRevision = nativeLease.PixelsChanged(Roles[index]);
				}
				ulwTimer.Stop();
				return { presented, ulwError };
			};
			// GetDC / ReleaseDC / EndDraw 由事务执行，分步观察只用于原有的阶段计时。
			std::optional<FrameStageTimer> stepTimer;
			const auto observeStep = [&](FrameCommitStep step, bool begin)
			{
				if (!begin) { stepTimer.reset(); return; }
				stepTimer.emplace(diagnostics, step == FrameCommitStep::GetDC ? FrameStage::GetDC
					: step == FrameCommitStep::ReleaseDC ? FrameStage::ReleaseDC : FrameStage::EndDraw);
			};
			// GetDC(COPY) → 提交端 → ReleaseDC(空修改矩形) → EndDraw；std::ref 避免渲染线程逐帧堆分配。
			const FrameTransactionResult submitted = transaction.Commit(
				std::ref(presentPixels), std::ref(observeStep));
			state.presentLog.Report(SurfaceRoleName(index), submitted);
			// 保持本宿主原有口径：GetDC 成功却没有 DC 记 E_FAIL；未执行 ReleaseDC 记 S_OK。
			const HRESULT getDcHr = submitted.sourceDcMissing ? E_FAIL : submitted.getDc;
			const HRESULT releaseDcHr = submitted.releaseDcAttempted ? submitted.releaseDc : S_OK;
			const HRESULT endDrawHr = submitted.endDraw;
			if (diagnostics)
			{
				diagnostics->getDcResult = getDcHr;
				diagnostics->releaseDcResult = releaseDcHr;
				diagnostics->endDrawResult = endDrawHr;
				diagnostics->ulwError = ulwError;
				diagnostics->ulwSucceeded = presented;
				diagnostics->presentFailed = FAILED(getDcHr) || FAILED(releaseDcHr)
					|| FAILED(endDrawHr) || !presented;
				diagnostics->presentCommitted = !diagnostics->presentFailed;
			}
			const bool committed = completeAttempt(presented ? TRUE : FALSE, getDcHr, releaseDcHr, endDrawHr).IsCommitted();
			if (Inkeys::UI::UI3::UiIsDeviceLost(getDcHr) || Inkeys::UI::UI3::UiIsDeviceLost(releaseDcHr)
				|| Inkeys::UI::UI3::UiIsDeviceLost(endDrawHr))
			{
				result.failureStage = Inkeys::UI::UI3::UiIsDeviceLost(getDcHr) ? "getdc"
					: Inkeys::UI::UI3::UiIsDeviceLost(releaseDcHr) ? "releasedc" : "enddraw";
				result.failureHr = Inkeys::UI::UI3::UiIsDeviceLost(getDcHr) ? getDcHr
					: Inkeys::UI::UI3::UiIsDeviceLost(releaseDcHr) ? releaseDcHr : endDrawHr;
				result.failureError = ulwError;
				result.commitStage = true;
				scene.ReleaseDeviceResources();
				// 设备丢失：作废计划、保留损伤，下一次整块重画。
				frame.Retain();
				result.status = PresentStatus::DeviceLost;
				return result;
			}
			if (!committed)
			{
				result.failureStage = FAILED(getDcHr) ? "getdc"
					: FAILED(releaseDcHr) ? "releasedc"
					: FAILED(endDrawHr) ? "enddraw" : "ulw";
				result.failureHr = FAILED(getDcHr) ? getDcHr
					: FAILED(releaseDcHr) ? releaseDcHr : endDrawHr;
				result.failureError = ulwError;
				result.commitStage = true;
				scene.ReleaseDeviceResources();
				frame.Reject(plan.revision);
				return result;
			}
			// Q-D1：ULW 四步全部成功时分层窗口位图已是新像素，同步受理（CompleteAttempt 之后 Accept：跟踪器、
			// 开帧时的登记表候选与调试覆盖层一并确认）；回执只再确认命中、面板、窗口修订、拖动与页 ACK。
			(void)frame.Accept(plan.revision, overlayCommit);
			state.committedPresentationSize = presentationSize;
			state.committedBackingCapacity = backingCapacity;
			state.committedDeviceGeneration = frameContext.epoch.generation;
			state.committedPresentationReady = true; state.forceFullPresentation = false;
			result.status = PresentStatus::Success;result.pixelsSubmitted=true;
			result.continueRendering = continueRendering();
			return result;
		}

		void SetBoundsDirect(AnimatedBounds& bounds, const RECT& target,
			double scale) noexcept
		{
			bounds.left = target.left;
			bounds.top = target.top;
			bounds.right = target.right;
			bounds.bottom = target.bottom;
			bounds.scale = scale;
			bounds.target = target;
			bounds.targetScale = scale;
			bounds.initialized = true;
			bounds.active = false;
			bounds.anchorX=bounds.rightAnchored?target.right:target.left;bounds.anchorBottom=target.bottom;
			const std::array<double,5> values=bounds.sceneSized
				?std::array<double,5>{bounds.anchorX,bounds.anchorBottom,0,0,scale}
				:std::array<double,5>{static_cast<double>(target.left),static_cast<double>(target.top),static_cast<double>(target.right),static_cast<double>(target.bottom),scale};
			for(std::size_t i=0;i<bounds.values.size();++i)bounds.values[i].SetDirect(values[i]);
		}

		void ApplyDragPairBoundsDirect(std::size_t pairIndex,
			const PptLayoutState& layout) noexcept
		{
			auto snapshot = SnapshotForRender();
			auto& ppt = snapshot.ppt;
			if(layout.session!=ppt.layout.session||layout.epoch!=ppt.layout.epoch
				||layout.pairVersions[pairIndex]!=ppt.layout.pairVersions[pairIndex]
				||!SameDragPairPosition(pairIndex,layout,ppt.layout))return;
			ppt.presentationVisible = true;
			CopyDragPairPosition(pairIndex, layout, ppt.layout);
			const auto [monitor, dpiScale, uiScale] = LayoutMonitor();
			const auto deviceGeneration =
				Inkeys::UI::RenderPipeline::GetDeviceEpoch().generation;
			const auto pair = DragPair(pairIndex);
			std::unique_lock renderLock(renderTransactionMutex);
			const auto current=SnapshotForRender();
			if(current.ppt.layout.session!=layout.session||current.ppt.layout.epoch!=layout.epoch
				||current.ppt.layout.pairVersions[pairIndex]!=layout.pairVersions[pairIndex]
				||!SameDragPairPosition(pairIndex,current.ppt.layout,layout))return;
			const auto budget = ResolveGroupBudgetLocked(snapshot, monitor,
				dpiScale, directMoveRevision.load(std::memory_order_acquire),
				deviceGeneration, true, uiScale);
			ppt.uiScale = uiScale;
			ppt.compactSize = Inkeys::UI::Bar::AppliedSizeMode() == BarSizeMode::Compact;
			ppt = ResolveRuntimePageControlLayout(monitor, dpiScale, ppt,
				budget.presentationOutsetDip, budget.bitmapLimit);
			for (const std::size_t surfaceIndex : pair)
			{
				const auto target = ResolveSurfaceLayout(
					SurfaceFor(surfaceIndex), monitor, dpiScale, ppt, {});
				auto& pairState = surfaces[surfaceIndex];
				SetBoundsDirect(pairState.bounds, target.logicalBounds,
					target.scale);
				(void)ApplySceneBounds(pairState, target.logicalBounds,
					target.scale);
			}
		}

		template<typename ReadBounds, typename MoveWindow>
		[[nodiscard]] bool MovePairWindowsDirect(
			const std::array<std::size_t, 2>& indices,
			const std::array<RECT, 2>& targets, std::uint64_t revision,
			ReadBounds&& readBounds, MoveWindow&& moveWindow) noexcept
		{
			std::array<RECT, 2> original{};
			const std::size_t pairIndex = DragPairIndex(indices[0]);
			for (std::size_t item = 0; item < indices.size(); ++item)
			{
				if (!readBounds(item, original[item]))
				{
					TraceDrag("move-pair pair=%s revision=%llu result=failed "
						"stage=%s-get-window-rect surface=%s error=%lu",
						pairIndex == 0 ? "bottom" : "middle",
						static_cast<unsigned long long>(revision),
						item == 0 ? "first" : "second", SurfaceName(indices[item]),
						static_cast<unsigned long>(GetLastError()));
					return false;
				}
			}
			if (!moveWindow(0, targets[0]))
			{
				TraceDrag("move-pair pair=%s revision=%llu result=failed "
					"stage=first-set-window-pos surface=%s error=%lu",
					pairIndex == 0 ? "bottom" : "middle",
					static_cast<unsigned long long>(revision), SurfaceName(indices[0]),
					static_cast<unsigned long>(GetLastError()));
				return false;
			}
			if (moveWindow(1, targets[1])) return true;

			const DWORD secondError = GetLastError();
			// 第二窗失败时恢复已移动的第一窗，pair 由渲染 fallback 再整体收敛。
			const bool rollbackSucceeded = moveWindow(0, original[0]);
			const DWORD rollbackError = rollbackSucceeded ? ERROR_SUCCESS : GetLastError();
			TraceDrag("move-pair pair=%s revision=%llu result=failed "
				"stage=second-set-window-pos surface=%s error=%lu "
				"rollback_stage=first-set-window-pos rollback=%d rollback_error=%lu",
				pairIndex == 0 ? "bottom" : "middle",
				static_cast<unsigned long long>(revision), SurfaceName(indices[1]),
				static_cast<unsigned long>(secondError), rollbackSucceeded ? 1 : 0,
				static_cast<unsigned long>(rollbackError));
			return false;
		}

		bool QueueNativePairMove(const std::array<std::size_t, 2>& pair,
			const std::array<RECT, 2>& presentationTargets, const std::array<RECT, 2>& logicalTargets,
			const std::array<ResolvedSurfaceLayout, 2>& layouts, const DragPublicationSnapshot& publication,
			std::uint64_t publicationRevision, bool snapMoving)
		{
			auto& service = Inkeys::Window::GetService();
			NativePairMove request;
			request.layout = publication.layout; request.dragRevision = publication.revision;
			request.publicationRevision = publicationRevision; request.snapMoving = snapMoving;
			request.logical = logicalTargets; request.candidate.count = 2;
			request.candidate.frameSerial = publication.revision;
			request.candidate.workspaceRevision = publicationRevision;
			for (std::size_t item = 0; item < pair.size(); ++item)
			{
				const auto native = service.SurfaceSnapshot(Roles[pair[item]]);
				const auto& state = surfaces[pair[item]];
				if (!native || !native->known || !native->hwnd || !state.committedPresentationReady
					|| native->hwnd != state.committedWindowHandle || native->generation != state.committedWindowGeneration) return false;
				auto& target = request.candidate.targets[item];
				target.role = Roles[pair[item]]; target.hwnd = native->hwnd; target.generation = native->generation;
				target.bounds = presentationTargets[item]; target.applyBounds = target.verifyBounds = true;
				if (native->presentationRevision > state.committedWindowPresentationRevision) return false;
				target.presentationRevision = state.committedWindowPresentationRevision;
				target.requirePresentationMatch = true;
				request.scale[item] = layouts[item].scale;
			}
			CancelNativePairMove(pair[0] / 2);
			for (const auto index : pair) CancelNativeSurfaceFrame(index);
			request.nativeRevision = service.PublishCandidate(request.candidate);
			if (!request.nativeRevision) return false;
			for (const auto index : pair) nativeInputBarrier[index].store(true, std::memory_order_release);
			{ std::scoped_lock pairLock(nativePairMoveMutex); nativePairMoves[pair[0] / 2] = std::move(request); }
			// 只唤醒轻量回执消费，不把接纳当成功，也不要求下一条 Move 才收敛。
			RequestDragPair(pair[0] / 2);
			return true;
		}

		// 只有拿到 renderTransactionMutex 才读写 Scene/bounds；忙时仅发布候选并唤醒 render。
		template<typename MovePair>
		void UpdateDragLocked(std::size_t index, POINT screen, MovePair&& movePair,
			std::chrono::steady_clock::time_point sampleTime = std::chrono::steady_clock::now(),
			bool renderAvailable = true, bool nativeAsync = false)
		{
			auto& state = surfaces[index];
			const Surface moved = SurfaceFor(index);
			const bool left = moved == Surface::BottomLeft
				|| moved == Surface::MiddleLeft;
			const bool bottom = moved == Surface::BottomLeft
				|| moved == Surface::BottomRight;
			const float dx = static_cast<float>(screen.x - state.dragStartScreen.x);
			const float dy = static_cast<float>(screen.y - state.dragStartScreen.y);
			PptLayoutState candidate = state.dragStartLayout;
			if (bottom)
			{
				candidate.bottomPairWidth += left ? dx : -dx;
				candidate.bottomPairHeight -= dy;
			}
			else
			{
				candidate.middlePairWidth += left ? dx : -dx;
				candidate.middlePairHeight -= dy;
			}
			const auto [monitor, dpiScale, uiScale] = LayoutMonitor();
			const auto snapshot = SnapshotForRender();
			PptState ppt = snapshot.ppt;
			if (candidate.session != ppt.layout.session || candidate.epoch != ppt.layout.epoch)
			{
				state.dragging = state.dragPending = false;
				return;
			}
			const auto deviceGeneration =
				Inkeys::UI::RenderPipeline::GetDeviceEpoch().generation;
			const auto budget = renderAvailable ? ResolveGroupBudgetLocked(snapshot, monitor,
				dpiScale, directMoveRevision.load(std::memory_order_acquire),
				deviceGeneration, true, uiScale) : InputSnapshot(index).budget;
			ppt.uiScale = uiScale;
			ppt.compactSize = Inkeys::UI::Bar::AppliedSizeMode() == BarSizeMode::Compact;
			ppt = ResolveRuntimePageControlLayout(monitor, dpiScale, ppt,
				budget.presentationOutsetDip, budget.bitmapLimit);
			const std::size_t pairIndex = bottom ? 0 : 1;
			const auto constrained = ResolvePptDragCandidate(moved, monitor,
				dpiScale, ppt, candidate, state.feasibleLayout,
				Inkeys::UI::Bar::BarBottomDockThresholdDip);
			const bool unchanged = SameDragPairPosition(pairIndex,
				constrained.layout, state.feasibleLayout);
			if ((constrained.collisionRejected || constrained.clamped
				|| constrained.centerBlocked) && ShouldTraceDragCandidate(
					state, std::chrono::steady_clock::now()))
			{
				const auto pending = ObservePendingDrag(index,
					ppt.layout.pairVersions[pairIndex]);
				TraceDrag("constraint surface=%s collision=%d clamped=%d center_blocked=%d "
					"unchanged=%d raw=(%.1f,%.1f) accepted=(%.1f,%.1f) pending=%d mask=%u",
					SurfaceName(index), constrained.collisionRejected ? 1 : 0,
					constrained.clamped ? 1 : 0, constrained.centerBlocked ? 1 : 0,
					unchanged ? 1 : 0,
					bottom ? candidate.bottomPairWidth : candidate.middlePairWidth,
					bottom ? candidate.bottomPairHeight : candidate.middlePairHeight,
					bottom ? constrained.layout.bottomPairWidth : constrained.layout.middlePairWidth,
					bottom ? constrained.layout.bottomPairHeight : constrained.layout.middlePairHeight,
					pending.matched ? 1 : 0, static_cast<unsigned>(pending.committedSurfaceMask));
			}
			candidate = constrained.layout;
			if (unchanged)
			{
				if (!bottom && renderAvailable)
				{
					const bool wasActive = middleSnap.active;
					PptState unchangedPpt = ppt;
					unchangedPpt.layout = candidate;
					const std::array targets{
						ResolveSurfaceLayout(Surface::MiddleLeft, monitor, dpiScale, unchangedPpt, {}),
						ResolveSurfaceLayout(Surface::MiddleRight, monitor, dpiScale, unchangedPpt, {}) };
					UpdateMiddleSnap(unchangedPpt, targets, constrained.centerSnapped, sampleTime);
					const auto pending = ObservePendingDrag(index, ppt.layout.pairVersions[pairIndex]);
					if (!middleSnap.active || pending.matched)
					{
						if (middleSnap.active || wasActive) RequestDragPair(pairIndex);
						return;
					}
					// 已知目标仍为中心、实际几何尚未到位时，也须建立一次 pending 来持有动画。
				}
				else if(bottom)return;
			}
			const PptLayoutState previousFeasible = state.feasibleLayout;
			state.feasibleLayout = candidate;
			const auto publication = PublishDragCandidate(pairIndex, candidate);
			if (publication.revision == 0) return;
			if(!bottom)PublishMiddleSnapRequest(publication.layout,constrained.centerSnapped,sampleTime);
			if(!renderAvailable){RequestDragPair(pairIndex);return;}
			PptState previousPpt = ppt;
			CopyDragPairPosition(pairIndex, previousFeasible, previousPpt.layout);
			PptState candidatePpt = ppt;
			candidatePpt.layout = publication.layout;
			candidatePpt = ResolveRuntimePageControlLayout(monitor, dpiScale,
				candidatePpt, budget.presentationOutsetDip, budget.bitmapLimit);
			const auto pair = DragPair(pairIndex);
			std::array<ResolvedSurfaceLayout, 2> candidateLayouts{};
			std::array<PptDragPresentationTarget, 2> directTargets{};
			std::array<RECT, 2> presentationTargets{};
			for (std::size_t item = 0; item < pair.size(); ++item)
				candidateLayouts[item] = ResolveSurfaceLayout(SurfaceFor(pair[item]), monitor, dpiScale, candidatePpt, {});
			if (!bottom) UpdateMiddleSnap(candidatePpt, candidateLayouts, constrained.centerSnapped, sampleTime);
			const bool snapMoving = !bottom && middleSnap.active;
			std::array<RECT, 2> directLogicalTargets{};
			for (std::size_t item = 0; item < pair.size(); ++item)
			{
				const Surface pairSurface = SurfaceFor(pair[item]);
				const auto previousLayout = ResolveSurfaceLayout(pairSurface,
					monitor, dpiScale, previousPpt, {});
				auto& pairState = surfaces[pair[item]];
				directTargets[item] = ResolvePptDragPresentationTarget(
					previousLayout, candidateLayouts[item],
					pairState.scene.PresentationOutsetPixels());
				// 旧 Scene 的实际倍率不同于候选时不能做只移动 HWND 的快速路径。
				// 界面尺寸档位不同（倍率可能相同）时旧像素同样不可复用，必须走重绘路径。
				if (!pairState.appliedSceneBoundsReady
					|| std::abs(pairState.appliedSceneScale
						- candidateLayouts[item].scale) > 0.0001F
					|| pairState.committedCompact != candidatePpt.compactSize
					// 双向换档的布局过渡中提交的是中间尺寸像素，须等该档布局落定后才可直移。
					|| !pairState.committedCompactSettled)
					directTargets[item].pureTranslation = false;
				directLogicalTargets[item] = !bottom && MiddleSnapMatches(pair[item], candidatePpt, candidateLayouts[item])
					? ResolveMiddleSnapBounds(pair[item], candidateLayouts[item], sampleTime) : candidateLayouts[item].logicalBounds;
				presentationTargets[item] = directTargets[item].bounds;
				OffsetRect(&presentationTargets[item], 0,
					directLogicalTargets[item].top - candidateLayouts[item].logicalBounds.top);
			}
			if (!directTargets[0].pureTranslation
				|| !directTargets[1].pureTranslation)
			{
				TraceDrag("candidate pair=%s revision=%llu result=fallback "
					"reason=non-translation pending=1 request_pair=1",
					pairIndex == 0 ? "bottom" : "middle",
					static_cast<unsigned long long>(publication.revision));
				RequestDragPair(pairIndex);
				return;
			}

			if (nativeAsync)
			{
				if (!QueueNativePairMove(pair, presentationTargets, directLogicalTargets, candidateLayouts,
					publication, snapshot.revision, snapMoving)) RequestDragPair(pairIndex);
				return;
			}
			// 离屏 adapter 保留原同步成功/失败边界；产品路径只消费 owner 回执。
			std::unique_lock presentationLock(
				presentationMutex, std::try_to_lock);
			if (!presentationLock.owns_lock())
			{
				const auto traceNow = std::chrono::steady_clock::now();
				if (ShouldTraceDragCandidate(state, traceNow))
				{
					TraceDrag("candidate pair=%s revision=%llu result=fallback "
						"reason=presentation-lock-busy replaced=%d old_revision=%llu "
						"pending=1 request_pair=1 suppressed_direct=%llu "
						"suppressed_lock_busy=%llu",
						pairIndex == 0 ? "bottom" : "middle",
						static_cast<unsigned long long>(publication.revision),
						publication.replacedPending ? 1 : 0,
						static_cast<unsigned long long>(publication.replacedRevision),
						static_cast<unsigned long long>(
							state.suppressedDirectCandidateTraces),
						static_cast<unsigned long long>(
							state.suppressedPresentationBusyTraces));
					state.suppressedDirectCandidateTraces = 0;
					state.suppressedPresentationBusyTraces = 0;
				}
				else ++state.suppressedPresentationBusyTraces;
				RequestDragPair(pairIndex);
				return;
			}
			if (!movePair(pair, presentationTargets, publication.revision))
			{
				TraceDrag("candidate pair=%s revision=%llu result=fallback "
					"reason=window-move-failed pending=1 request_pair=1",
					pairIndex == 0 ? "bottom" : "middle",
					static_cast<unsigned long long>(publication.revision));
				RequestDragPair(pairIndex);
				return;
			}
			// 纯平移不触碰 Scene；松手后的唯一 RequestAll 再吸收最终布局。
			for (std::size_t item = 0; item < pair.size(); ++item)
				SetBoundsDirect(surfaces[pair[item]].bounds,
					directLogicalTargets[item], candidateLayouts[item].scale);
			const auto committed = CommitDragPairDirect(pairIndex, publication.revision, !snapMoving);
			if (committed.completed || (snapMoving && committed.matched))
			{
				for (std::size_t item = 0; item < pair.size(); ++item)
					Inkeys::UI::Bar::PublishBorderCursorSurfaceBounds(
						static_cast<unsigned int>(pair[item]),
						presentationTargets[item], true);
				if (snapMoving) RequestDragPair(pairIndex);
				const auto traceNow = std::chrono::steady_clock::now();
				if (ShouldTraceDragCandidate(state, traceNow))
				{
					TraceDrag("candidate pair=%s revision=%llu result=direct "
						"replaced=%d old_revision=%llu position=(%.1f,%.1f) "
						"delta=(%ld,%ld),(%ld,%ld) targets=(%ld,%ld),(%ld,%ld) "
						"direct_move_revision=%llu pending=%d request_pair=%d "
						"suppressed_direct=%llu suppressed_lock_busy=%llu",
						pairIndex == 0 ? "bottom" : "middle",
						static_cast<unsigned long long>(publication.revision),
						publication.replacedPending ? 1 : 0,
						static_cast<unsigned long long>(publication.replacedRevision),
						pairIndex == 0 ? publication.layout.bottomPairWidth
							: publication.layout.middlePairWidth,
						pairIndex == 0 ? publication.layout.bottomPairHeight
							: publication.layout.middlePairHeight,
						directTargets[0].deltaX, directTargets[0].deltaY,
						directTargets[1].deltaX, directTargets[1].deltaY,
						presentationTargets[0].left, presentationTargets[0].top,
						presentationTargets[1].left, presentationTargets[1].top,
						static_cast<unsigned long long>(committed.directRevision), snapMoving ? 1 : 0, snapMoving ? 1 : 0,
						static_cast<unsigned long long>(
							state.suppressedDirectCandidateTraces),
						static_cast<unsigned long long>(
							state.suppressedPresentationBusyTraces));
					state.suppressedDirectCandidateTraces = 0;
					state.suppressedPresentationBusyTraces = 0;
				}
				else ++state.suppressedDirectCandidateTraces;
			}
			else
			{
				TraceDrag("candidate pair=%s revision=%llu result=fallback "
					"reason=superseded pending=1 request_pair=1",
					pairIndex == 0 ? "bottom" : "middle",
					static_cast<unsigned long long>(publication.revision));
				RequestDragPair(pairIndex);
			}
		}

		void UpdateDrag(std::size_t index, POINT screen,
			std::chrono::steady_clock::time_point sampleTime = std::chrono::steady_clock::now())
		{
			std::unique_lock renderLock(renderTransactionMutex,std::try_to_lock);
			UpdateDragLocked(index, screen, [](const auto& pair,
				const auto& targets, std::uint64_t revision)
			{
				(void)pair; (void)targets; (void)revision; return false;
			},sampleTime,renderLock.owns_lock(),true);
		}

		void FlushCommittedDrag(std::size_t pair)
		{
			PptLayoutState layout;
			{
				std::scoped_lock lock(dragCommitMutex);
				const auto& tracker = dragCommitTrackers[pair];
				layout = tracker.committedLayout;
				if (layout.pairVersions[pair] == 0) return;
				// 已提交位置可在拖动中被开关保存；未提交候选不进入 facade。
				if (layout.pairVersions[pair] <= handedOffDragVersions[pair])
				{
					(void)CompletePptDragPersistence(dragCommitTrackers[pair], tracker.revision);
					return;
				}
			}
			std::function<void(std::size_t, PptLayoutState)> callback;
			{
				std::scoped_lock lock(callbackMutex);
				callback = pptCallbacks.commitPosition;
			}
			if (callback) callback(pair, layout);
			{
				std::scoped_lock lock(dragCommitMutex);
				const auto& tracker = dragCommitTrackers[pair];
				if (tracker.layout.session != layout.session || tracker.layout.epoch != layout.epoch) return;
				handedOffDragVersions[pair] = (std::max)(handedOffDragVersions[pair], layout.pairVersions[pair]);
				(void)CompletePptDragPersistence(dragCommitTrackers[pair], layout.pairVersions[pair]);
			}
		}

		std::uint8_t VisiblePptMask(const PptState& ppt) noexcept
		{
			std::uint8_t result = 0;
			for (std::size_t index = 0; index < 4; ++index)
				if (ResolvePptWindowMode(SurfaceFor(index), ppt) == WorkspaceMode::PptCompact)
					result |= static_cast<std::uint8_t>(1U << index);
			return result;
		}

		[[nodiscard]] PageControlSurfaceBudget GroupBudgetForFrame(
			const RenderSnapshot& snapshot, const RECT& monitor, float dpiScale,
			std::uint64_t directRevision,
			std::uint64_t deviceGeneration, float uiScale) noexcept
		{
			std::scoped_lock renderLock(renderTransactionMutex);
			return ResolveGroupBudgetLocked(snapshot, monitor, dpiScale,
				directRevision, deviceGeneration, false, uiScale);
		}

		[[nodiscard]] bool TracePageControlPresentEnabled() noexcept
		{
			static const bool enabled = []
			{
				wchar_t value[2]{};
				return GetEnvironmentVariableW(L"INKEYS_PAGECONTROL_PRESENT_TRACE",
					value, 2) != 0 && value[0] == L'1';
			}();
			return enabled;
		}

		// 失败日志与时间退避。Q-D2：时间退避只用于开帧之前的布局阶段（配置、底图上限、场景边界）与 window-receipt；
		// 提交阶段（资源、GetDC、ULW、ReleaseDC、EndDraw）传 timeBackoff=false，只记日志，退避由 UI3 帧计数负责。
		void TraceSurfaceStage(std::size_t index, const char* stage,
			HRESULT hr, DWORD error, const RenderSnapshot& snapshot,
			const RECT& monitor, float dpiScale,
			const PageControlSurfaceBudget& budget, const RECT& target,
			const RECT& presentation, bool recovered = false, bool timeBackoff = true) noexcept
		{
			auto& state = surfaces[index];
			const auto now = std::chrono::steady_clock::now();
			const bool sameFailure = !recovered && state.lastFailureStage == stage
				&& state.lastFailureHr == hr && state.lastFailureError == error
				&& state.retryPublicationRevision == snapshot.revision
				&& state.retryDeviceGeneration == groupLayoutBudget.deviceGeneration
				&& state.retryBitmapLimit == budget.bitmapLimit;
			if (recovered)
			{
				state.repeatedFailureCount = 0;
				state.retryAfter = {};
			}
			else
			{
				state.repeatedFailureCount = sameFailure
					? (std::min)(state.repeatedFailureCount + 1U, 1000U) : 1U;
				state.retryPublicationRevision = snapshot.revision;
				state.retryDeviceGeneration = groupLayoutBudget.deviceGeneration;
				state.retryBitmapLimit = budget.bitmapLimit;
				// 相同确定性失败不再每个 60 FPS 节拍重做布局/回执（0、0、100、200、400 ms）。
				state.retryAfter = !timeBackoff || state.repeatedFailureCount < 3 ? now
					: now + std::chrono::milliseconds((std::min)(
						500U, 100U << (std::min)(state.repeatedFailureCount - 3U, 2U)));
			}
			const bool trace = TracePageControlPresentEnabled()
				&& (recovered || !sameFailure || now - state.lastFailureTrace >= 2s);
			state.lastFailureStage = recovered ? nullptr : stage;
			state.lastFailureHr = hr;
			state.lastFailureError = error;
			if (!trace) return;
			state.lastFailureTrace = now;
			char line[1536]{};
			(void)sprintf_s(line, "[PageControlPresent] %s surface=%s stage=%s "
				"session=%llu publication=%llu direct=%llu device=%llu "
				"monitor=(%ld,%ld,%ld,%ld) dpi=%.2f outset=%.2f limit=%u "
				"target=(%ld,%ld,%ld,%ld) presentation=(%ld,%ld,%ld,%ld) "
				"backing=(%ld,%ld) targetVisible=%d animated=%d hr=0x%08lX error=%lu",
				recovered ? "recovered" : "retry", SurfaceName(index),
				stage ? stage : "none",
				static_cast<unsigned long long>(snapshot.ppt.layout.session),
				static_cast<unsigned long long>(snapshot.revision),
				static_cast<unsigned long long>(directMoveRevision.load(std::memory_order_relaxed)),
				static_cast<unsigned long long>(groupLayoutBudget.deviceGeneration),
				monitor.left, monitor.top, monitor.right, monitor.bottom,
				dpiScale, budget.presentationOutsetDip, budget.bitmapLimit,
				target.left, target.top, target.right, target.bottom,
				presentation.left, presentation.top, presentation.right,
				presentation.bottom, state.backingCapacity.cx,
				state.backingCapacity.cy, state.targetVisible ? 1 : 0,
				state.bounds.active ? 1 : 0,
				static_cast<unsigned long>(hr),
				static_cast<unsigned long>(error));
			// INKEYS_PAGECONTROL_PRESENT_TRACE 门控保留；渲染回调内只做非阻塞日志投递（Debug）。
			const auto traceLine = [&line]() noexcept
				{
					(void)Inkeys::Log::TryWrite(Inkeys::Log::Level::Debug, Inkeys::Log::Module::PageControl,
						std::nullopt, std::string_view(line, strnlen_s(line, sizeof(line))));
				};
			traceLine();
			// 诊断也消费 owner 快照，不能在 render 回调中重新同步查询其它 HWND。
			for (std::size_t item = 0; item < Roles.size(); ++item)
			{
				const auto native = Inkeys::Window::GetService().SurfaceSnapshot(Roles[item]);
				if (!native) continue;
				(void)sprintf_s(line, "[PageControlPresent] peer=%s hwnd=0x%llX generation=%llu known=%d visible=%d iconic=%d rect=(%ld,%ld,%ld,%ld) committed=%d",
					SurfaceName(item), static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(native->hwnd)),
					static_cast<unsigned long long>(native->generation), native->known ? 1 : 0, native->visible ? 1 : 0, native->iconic ? 1 : 0,
					native->bounds.left, native->bounds.top, native->bounds.right, native->bounds.bottom,
					surfaces[item].committedPresentationReady ? 1 : 0);
				traceLine();
			}
		}

		void AcknowledgePage(const PptState& frame, std::uint8_t committedMask)
		{
			bool visible = false;
			{
				std::scoped_lock lock(snapshotMutex);
				pageCommit.Publish(publishedPpt, VisiblePptMask(publishedPpt));
				if (!pageCommit.Commit(frame, committedMask)) return;
				visible = pageCommit.required != 0;
			}
			std::function<void(std::uint64_t, std::uint64_t, int, int, std::uint64_t)> callback;
			{
				std::scoped_lock lock(callbackMutex);
				callback = pptCallbacks.pagePresented;
			}
			Inkeys::Drawing::Draw3::TracePptTiming(visible ? "page-ui-commit" : "page-ui-hidden",
				frame.layout.session, frame.targetRevision);
			if (callback) callback(frame.layout.session, frame.targetRevision,
				frame.currentPage, frame.totalPage, frame.pageAckEpoch);
		}

		struct HiddenWindowPerformanceTiming
		{
			double presentSceneMs = 0.0;
			double setBoundsMs = 0.0;
			double visibilityMs = 0.0;
			double candidateReceiptMs = 0.0;
			double successfulPresentIntervalMs = 0.0;
			std::uint64_t nativeRevision = 0;
			bool nativeCommitted = false;
			bool pixelsCommitted = false;
		};
		thread_local HiddenWindowPerformanceTiming* hiddenWindowPerformanceTiming = nullptr;

		void ReleaseHiddenSurfaceResources(SurfaceState& state, bool hiddenCommitted)
		{
			if (!hiddenCommitted || state.targetVisible || state.bounds.active || state.scene.AnimationActive()
				|| state.pointerActive || state.dragging || state.dragPending || state.pressedCaptureTicket) return;
			// 设备资源可能已被失败路径释放，但 backing 水位仍在；两者都空才无需处理。
			const bool deviceHeld = state.frameTarget->DeviceContext() != nullptr;
			if (!deviceHeld && state.backingCapacity.cx == 1 && state.backingCapacity.cy == 1) return;
			// 原生命令与输入提交仍保留，只归还已隐藏客户端的像素与图形缓存。
			if (deviceHeld) state.scene.ReleaseDeviceResources();
			state.backingCapacity = { 1, 1 };
			state.committedPresentationReady = false;
			state.committedBackingCapacity = {};
			state.committedDeviceGeneration = 0;
			state.forceFullPresentation = true;
		}

		struct NativeSurfaceFrame
		{
			Inkeys::Window::WindowCandidate candidate;
			RenderSnapshot snapshot;
			PageControlSurfaceBudget budget;
			PresentSceneResult pixels;
			RECT monitor{}, target{}, presentation{};
			SIZE presentationSize{}, backing{};
			std::uint64_t revision = 0, sceneSerial = 0, deviceGeneration = 0, directRevision = 0;
			float dpiScale = 1, uiScale = 1;
			WorkspaceMode mode = WorkspaceMode::Hidden;
			bool shouldShow = false, targetVisible = false, inputLocked = true;
			bool pptFrame = false, dragGeometryAtTarget = false, keepAnimating = false;
			bool compact = false, compactSettled = true;
		};
		// 每窗仅保留最新候选；较早完成只用于退休原生命令，不能覆盖新帧快照。
		std::array<NativeSurfaceFrame, 4> nativeFrames;
		std::array<std::uint64_t, 4> nextNativeFrameSerial{};
		std::array<NativeSurfaceFrame, 4> confirmedNativeFrames;
		std::array<std::chrono::steady_clock::time_point, 4> hiddenTestLastSuccessfulPresent{};

		bool NativeFrameIdentityCurrent(const NativeSurfaceFrame& frame,
			const RenderSnapshot& snapshot, const FrameContext& context,
			const Inkeys::Window::WindowSurfaceState& native, const RECT& monitor,
			float dpiScale, float uiScale, std::uint64_t directRevision) noexcept
		{
			return frame.revision && frame.snapshot.revision == snapshot.revision
				&& frame.directRevision == directRevision && frame.deviceGeneration == context.epoch.generation
				&& frame.candidate.targets[0].hwnd == native.hwnd
				&& frame.candidate.targets[0].generation == native.generation
				&& SameRect(frame.monitor, monitor) && frame.dpiScale == dpiScale && frame.uiScale == uiScale;
		}

		// 除内容版本外身份不变，且之后没有改变点击含义的发布：旧的已确认输入仍然有效。
		bool NativeInputIdentityCurrent(const NativeSurfaceFrame& frame,
			const RenderSnapshot& snapshot, const FrameContext& context,
			const Inkeys::Window::WindowSurfaceState& native, const RECT& monitor,
			float dpiScale, float uiScale, std::uint64_t directRevision) noexcept
		{
			auto sameContent = snapshot;
			sameContent.revision = frame.snapshot.revision;
			return frame.snapshot.revision >= inputPublicationRevision.load(std::memory_order_acquire)
				&& NativeFrameIdentityCurrent(frame, sameContent, context, native, monitor, dpiScale, uiScale, directRevision);
		}

		// 点击未开放或内容未确认超过 1 秒的诊断，只由渲染线程访问；每次卡住记一条，恢复再记一条。
		// 内容未确认时点击仍可用，但画布收不到页码确认，表现为换页后不能书写。
		struct InputStall
		{
			std::chrono::steady_clock::time_point since{};
			unsigned stale = 0, rejected = 0;
			std::uint32_t mismatch = 0;
			DWORD error = 0;
			unsigned phase = 0;
			std::uint64_t confirmed = 0;
			bool logged = false;
		};
		std::array<InputStall, 4> inputStalls;

		void ObserveInputStall(std::size_t index, std::uint64_t published) noexcept
		{
			auto& stall = inputStalls[index];
			const auto input = InputSnapshot(index);
			const auto now = std::chrono::steady_clock::now();
			const bool waiting = nativeFrames[index].revision != 0;
			const bool contentPending = confirmedNativeFrames[index].snapshot.revision != published;
			const auto confirmed = confirmedNativeFrames[index].snapshot.revision;
			// 连续换页时版本一直前进，只要仍有新确认就重新计时；已记录的卡住必须等条件真正解除才算恢复。
			if (!stall.logged && stall.confirmed != confirmed)
			{
				stall = {};
				stall.confirmed = confirmed;
			}
			if ((!input.nativePending && !contentPending) || !surfaces[index].targetVisible)
			{
				if (stall.logged)
					Inkeys::Log::TryFormat(Inkeys::Log::Level::Info, Inkeys::Log::Module::PageControl,
						"[PagerInput] result=recovered surface={} elapsedMs={} stale={} rejected={} visible={}", SurfaceName(index),
						std::chrono::duration_cast<std::chrono::milliseconds>(now - stall.since).count(), stall.stale, stall.rejected, input.visible);
				stall = {};
				stall.confirmed = confirmed;
				return;
			}
			if (stall.since.time_since_epoch().count() == 0) stall.since = now;
			if (stall.logged || now - stall.since < 1s) return;
			stall.logged = true;
			const auto native = Inkeys::Window::GetService().SurfaceSnapshot(Roles[index]);
			Inkeys::Log::TryFormat(Inkeys::Log::Level::Warn, Inkeys::Log::Module::PageControl,
				"[PagerInput] result=stalled surface={} clickClosed={} barrier={} confirmed={} inputPublication={} published={} candidate={} "
				"stale={} rejected={} lastPhase={} lastError={} mismatch=0x{:X} nativeKnown={} nativeVisible={} locked={}",
				SurfaceName(index), input.nativePending, nativeInputBarrier[index].load(std::memory_order_acquire), stall.confirmed,
				inputPublicationRevision.load(std::memory_order_acquire), published, waiting, stall.stale, stall.rejected, stall.phase,
				stall.error, stall.mismatch, native && native->known, native && native->visible, input.locked);
		}

		void CancelNativeSurfaceFrame(std::size_t index) noexcept
		{
			auto& pending = nativeFrames[index];
			if (pending.revision) Inkeys::Window::GetService().CancelCandidate(Roles[index], pending.revision);
			pending.revision = 0;
		}

		// 只消费 owner 已发布的实际状态；这里绝不等待窗口线程或查询实时 HWND。
		bool ConsumeNativeSurfaceReceipt(std::size_t index, const RenderSnapshot& snapshot,
			const FrameContext& context, const Inkeys::Window::WindowSurfaceState& native,
			const RECT& monitor, float dpiScale, float uiScale, std::uint64_t directRevision)
		{
			auto& pending = nativeFrames[index];
			if (!pending.revision) return false;
			const auto receiptTrace=[&](WaitTrace::Result result){
				if(!WaitTrace::Enabled()||(!pending.snapshot.ppt.navigationWaiting.epoch&&!IsPptPagePreparing(pending.snapshot.ppt)))return;
				auto fields=WaitingFields(pending.snapshot.ppt,static_cast<int>(index),pending.snapshot.revision);
				fields.candidate=pending.revision;fields.frame=pending.candidate.frameSerial;fields.sceneSerial=pending.sceneSerial;
				fields.attempt=pending.pixels.waitingAttempt;
				fields.pixelRevision=pending.pixels.presentationRevision;fields.mode=static_cast<unsigned>(pending.mode);
				if(pending.shouldShow)fields.flags|=WaitTrace::ShouldShow;
				if(pending.pixels.pixelsSubmitted)fields.flags|=WaitTrace::PixelsSubmitted;
				WaitTrace::Capture(WaitTrace::Stage::NativeReceipt,fields,result);
			};
			std::unique_lock renderLock(renderTransactionMutex, std::try_to_lock);
			if (!renderLock.owns_lock()) return false;
			auto& state = surfaces[index];
			// 回执拒收、过期或身份变化：像素虽已受理，窗口服务未确认这一帧，下一帧整窗替换（管线同时整块）。
			const auto requireFullPresentation = [&state]
			{
				state.forceFullPresentation = true;
				state.scene.Frame().RequireFull();
			};
			if (!NativeFrameIdentityCurrent(pending, snapshot, context, native, monitor, dpiScale, uiScale, directRevision))
			{
				receiptTrace(WaitTrace::Result::CandidateStale);
				++inputStalls[index].stale;
				CancelNativeSurfaceFrame(index);
				requireFullPresentation();
				return false;
			}
			const auto receipt = Inkeys::Window::GetService().TryReadCandidateReceipt(Roles[index], pending.revision);
			if (!receipt)
			{
				if (!Inkeys::Window::GetService().CandidateCurrent(Roles[index], pending.revision))
				{ receiptTrace(WaitTrace::Result::CandidateStale);++inputStalls[index].stale;CancelNativeSurfaceFrame(index); requireFullPresentation(); }
				return false;
			}
			auto receiptLease = Inkeys::Window::GetService().TryAcquirePresentationLease(Roles[index]);
			if (!receiptLease) return false;
			const auto latestNative = Inkeys::Window::GetService().SurfaceSnapshot(Roles[index]);
			if (!latestNative || !latestNative->known) return false; // 快照正在更新，保留回执下一帧再读。
			const auto& actual = receipt->actual[0];
			const bool accepted = actual.known && receipt->phase == Inkeys::Window::CommandPhase::Committed
				&& receipt->revision == pending.revision && receipt->frameSerial == pending.candidate.frameSerial
				&& receipt->workspaceRevision == pending.snapshot.revision && receipt->count == 1 && receipt->completedMask == 1
				&& actual.hwnd == pending.candidate.targets[0].hwnd && actual.generation == pending.candidate.targets[0].generation
				&& actual.visible == pending.shouldShow && (!pending.shouldShow || (!actual.iconic && SameRect(actual.bounds, pending.presentation)
					&& actual.presentationRevision == pending.candidate.targets[0].presentationRevision
					&& actual.presentationRevision == receiptLease.Revision(Roles[index])))
				&& latestNative->known && latestNative->hwnd == actual.hwnd && latestNative->generation == actual.generation
				&& latestNative->visible == pending.shouldShow
				&& (!pending.shouldShow || (!latestNative->iconic && SameRect(latestNative->bounds, pending.presentation)));
			if (!accepted)
			{
				requireFullPresentation();
				state.windowCommitFailureActive = true;
				if (auto* diagnostics = Inkeys::UI::RenderPipeline::CurrentFrameDiagnostics()) diagnostics->presentFailed = true;
				receiptTrace(WaitTrace::Result::ReceiptRejected);
				{
					auto& stall = inputStalls[index];
					++stall.rejected; stall.phase = static_cast<unsigned>(receipt->phase); stall.error = receipt->error;
					// 位序：窗口身份、可见性、最小化、位置、像素版本、最新快照。
					stall.mismatch = (actual.hwnd != pending.candidate.targets[0].hwnd || actual.generation != pending.candidate.targets[0].generation ? 1u : 0u)
						| (actual.visible != pending.shouldShow ? 2u : 0u) | (actual.iconic ? 4u : 0u)
						| (!SameRect(actual.bounds, pending.presentation) ? 8u : 0u)
						| (actual.presentationRevision != receiptLease.Revision(Roles[index]) ? 16u : 0u)
						| (!latestNative->known || latestNative->visible != pending.shouldShow || !SameRect(latestNative->bounds, pending.presentation) ? 32u : 0u);
				}
				TraceSurfaceStage(index, "window-receipt", E_FAIL, receipt->error,
					pending.snapshot, monitor, dpiScale, pending.budget, pending.target, pending.presentation);
				CancelNativeSurfaceFrame(index);
				return false;
			}
			std::unique_lock presentationLock(presentationMutex, std::try_to_lock);
			if (!presentationLock.owns_lock()) return false;
			if (pending.snapshot.revision != publishedRevision.load(std::memory_order_acquire)
				|| pending.directRevision != directMoveRevision.load(std::memory_order_acquire)) return false;
			std::unique_lock inputCommitLock(inputSnapshotMutex);
			if (!state.scene.CommitPresentationCandidate(pending.sceneSerial, pending.shouldShow && !pending.inputLocked))
			{
				receiptTrace(WaitTrace::Result::CandidateStale);
				CancelNativeSurfaceFrame(index); requireFullPresentation(); return false;
			}
			if (pending.pixels.pixelsSubmitted)
			{
				// 尺寸、底图、设备代次已在 ULW 成功受理时记账；这里只记窗口确认的事实（拖动直移据此复用旧像素）。
				state.committedCompact = pending.compact;
				state.committedCompactSettled = pending.compactSettled;
				state.committedWindowPresentationRevision = actual.presentationRevision;
				state.committedWindowHandle = actual.hwnd; state.committedWindowGeneration = actual.generation;
			}
			CommitInputPresentationLocked(index, pending.mode, pending.budget,
				pending.targetVisible, pending.inputLocked, pending.snapshot.ppt.layout.session,
				pending.snapshot.ppt.layout.epoch, pending.snapshot.ppt.recovery, pending.snapshot.revision, IsPptEndPage(pending.snapshot.ppt));
			nativeInputBarrier[index].store(false, std::memory_order_release);
			inputCommitLock.unlock();
			{
				std::scoped_lock snapshotLock(snapshotMutex);
				pageCommit.FinishSurface(static_cast<std::uint8_t>(1U << index), pending.pptFrame);
			}
			(void)CommitDragSurface(index, pending.snapshot.ppt, pending.dragGeometryAtTarget);
			Inkeys::UI::Bar::PublishBorderCursorSurfaceBounds(static_cast<unsigned>(index), pending.presentation, pending.shouldShow);
			state.windowCommitFailureActive = false;
			if (state.lastFailureStage) TraceSurfaceStage(index, state.lastFailureStage, S_OK, ERROR_SUCCESS,
				pending.snapshot, monitor, dpiScale, pending.budget, pending.target, pending.presentation, true);
			if (hiddenWindowPerformanceTiming)
			{
				auto& timing = *hiddenWindowPerformanceTiming;
				timing.nativeCommitted = true; timing.pixelsCommitted = pending.pixels.pixelsSubmitted;
				timing.nativeRevision = pending.revision; timing.candidateReceiptMs = receipt->latencyMicroseconds / 1000.0;
				if (pending.pixels.pixelsSubmitted)
				{
					const auto now = std::chrono::steady_clock::time_point(std::chrono::steady_clock::duration(receipt->completedTicks));
					const auto previous = hiddenTestLastSuccessfulPresent[index];
					if (previous.time_since_epoch().count()) timing.successfulPresentIntervalMs = std::chrono::duration<double, std::milli>(now - previous).count();
					hiddenTestLastSuccessfulPresent[index] = now;
				}
			}
			receiptTrace(WaitTrace::Result::ReceiptCommitted);
			confirmedNativeFrames[index] = pending;
			const auto acknowledged = pending.snapshot.ppt;
			const auto mask = pending.pptFrame ? static_cast<std::uint8_t>(1U << index) : std::uint8_t{};
			pending.revision = 0;
			if (!pending.shouldShow && !pending.keepAnimating)
			{
				receiptLease.Reset();
				ReleaseHiddenSurfaceResources(state, true);
			}
			presentationLock.unlock(); renderLock.unlock(); receiptLease.Reset();
			FlushCommittedDrag(DragPairIndex(index));
			AcknowledgePage(acknowledged, mask);
			return true;
		}

		enum class PairMoveProgress { None, Pending, Committed };
		PairMoveProgress ConsumeNativePairMove(std::size_t index, const FrameContext& context)
		{
			const auto pairIndex = index / 2;
			std::unique_lock renderLock(renderTransactionMutex, std::try_to_lock);
			if (!renderLock.owns_lock()) return PairMoveProgress::Pending;
			std::unique_lock pairLock(nativePairMoveMutex, std::try_to_lock);
			if (!pairLock.owns_lock()) return PairMoveProgress::Pending;
			auto& pending = nativePairMoves[pairIndex];
			if (!pending.nativeRevision) return PairMoveProgress::None;
			auto& service = Inkeys::Window::GetService();
			const auto retire = [&] { service.CancelCandidate(Roles[pairIndex * 2], pending.nativeRevision); pending = {}; };
			const auto snapshot = SnapshotForRender();
			const auto pair = DragPair(pairIndex);
			if (snapshot.revision != pending.publicationRevision
				|| snapshot.ppt.layout.session != pending.layout.session || snapshot.ppt.layout.epoch != pending.layout.epoch
				|| snapshot.ppt.layout.pairVersions[pairIndex] != pending.dragRevision
				|| !SameDragPairPosition(pairIndex, snapshot.ppt.layout, pending.layout))
			{ retire(); return PairMoveProgress::None; }
			if (!pending.committed)
			{
				const auto receipt = service.TryReadCandidateReceipt(Roles[pair[0]], pending.nativeRevision);
				if (!receipt)
				{
					if (!service.CandidateCurrent(Roles[pair[0]], pending.nativeRevision)) { retire(); return PairMoveProgress::None; }
					(void)surfaces[index].scene.Advance(context.frameTime);
					return surfaces[index].scene.IsInvalidated() || surfaces[index].scene.AnimationActive()||surfaces[index].scene.LoadingIndicatorAnimationActive()
						? PairMoveProgress::None : PairMoveProgress::Pending;
				}
				auto lease = service.TryAcquirePresentationLease(Roles[pair[0]], Roles[pair[1]]);
				if (!lease) return PairMoveProgress::Pending;
				bool matched = receipt->phase == Inkeys::Window::CommandPhase::Committed
					&& receipt->revision == pending.nativeRevision && receipt->count == 2 && receipt->completedMask == 3
					&& receipt->frameSerial == pending.dragRevision && receipt->workspaceRevision == pending.candidate.workspaceRevision;
				for (std::size_t item = 0; item < pair.size(); ++item)
				{
					const auto& target = pending.candidate.targets[item];
					const auto& actual = receipt->actual[item];
					const auto native = service.SurfaceSnapshot(Roles[pair[item]]);
					matched = matched && native && native->known && actual.known
						&& native->hwnd == target.hwnd && native->generation == target.generation
						&& actual.hwnd == target.hwnd && actual.generation == target.generation
						&& SameRect(actual.bounds, target.bounds) && SameRect(native->bounds, target.bounds)
						&& actual.visible && native->visible && !actual.iconic && !native->iconic
						&& actual.presentationRevision == lease.Revision(Roles[pair[item]]);
				}
				if (!matched)
				{
					// Window owner 已负责整对撤回；UI 保留最新拖动目标，按生产呈现重试收敛。
					retire();
					for (const auto item : pair) surfaces[item].forceFullPresentation = true;
					RequestDragPair(pairIndex); return PairMoveProgress::None;
				}
				for (std::size_t item = 0; item < pair.size(); ++item)
				{
					SetBoundsDirect(surfaces[pair[item]].bounds, pending.logical[item], pending.scale[item]);
					surfaces[pair[item]].committedWindowPresentationRevision = receipt->actual[item].presentationRevision;
					nativeInputBarrier[pair[item]].store(false, std::memory_order_release);
					Inkeys::UI::Bar::PublishBorderCursorSurfaceBounds(static_cast<unsigned>(pair[item]), pending.candidate.targets[item].bounds, true);
				}
				const auto committed = CommitDragPairDirect(pairIndex, pending.dragRevision, !pending.snapMoving);
				if (!committed.matched) { retire(); return PairMoveProgress::None; }
				pending.committed = true; pending.released = committed.released;
				if (committed.completed && hiddenTestMonitorEnabled.load(std::memory_order_relaxed)) ++hiddenTestNativePairCommits;
				// 回执在两个客户端之间共享一次真实 pair commit；快照不依赖下一条输入包。
				for (std::size_t item = 0; item < pair.size(); ++item)
				{
					auto& confirmed = confirmedNativeFrames[pair[item]];
					confirmed.directRevision = committed.directRevision;
					confirmed.snapshot.ppt.layout = pending.layout;
					confirmed.presentation = pending.candidate.targets[item].bounds;
				}
			}
			pending.observingMask &= ~(1u << (index % 2));
			const bool requiresFrame = pending.snapMoving || pending.released;
			if (!pending.observingMask) pending = {};
			(void)surfaces[index].scene.Advance(context.frameTime);
			// 是否还要出帧只读管线状态：待呈现损伤、动画、调试开关边界/刷新与未提交的末帧、整块重试等出帧需求，
			// 直移确认快路不能直接休眠。
			auto& surfaceFrame = surfaces[index].scene.Frame();
			const bool debug = debugEnabled.load(std::memory_order_acquire);
			const bool visual = requiresFrame || surfaces[index].scene.IsInvalidated() || surfaces[index].scene.AnimationActive()||surfaces[index].scene.LoadingIndicatorAnimationActive()
				|| surfaceFrame.debug.refreshPending || debug != surfaceFrame.debug.observedEnabled
				|| (debug && !surfaceFrame.debug.sleepLatch.IsPresented())
				|| surfaces[index].scene.PresentDecision().ShouldPresent();
			if (!visual) surfaces[index].scene.SuspendForIdle(context.frameTime);
			pairLock.unlock(); renderLock.unlock();
			FlushCommittedDrag(pairIndex);
			return visual ? PairMoveProgress::None : PairMoveProgress::Committed;
		}

		FrameResult RenderSurface(std::size_t index,
			const FrameContext& frameContext)
		{
			auto* diagnostics = Inkeys::UI::RenderPipeline::CurrentFrameDiagnostics();
			if (!initialized.load(std::memory_order_acquire))
				return FrameResult::Idle;
			ObserveInputStall(index, publishedRevision.load(std::memory_order_acquire)); // 先于各提前返回，等待期间也要计时。
			auto& service = Inkeys::Window::GetService();
			const auto pairProgress = ConsumeNativePairMove(index, frameContext);
			if (pairProgress == PairMoveProgress::Pending) return FrameResult::Retry;
			if (pairProgress == PairMoveProgress::Committed) return FrameResult::Idle;
			const std::uint64_t frameDirectMoveRevision =
				directMoveRevision.load(std::memory_order_acquire);
			const auto native = service.SurfaceSnapshot(Roles[index]);
			if (!native || !native->known || !native->hwnd) return FrameResult::Retry;
			const HWND hwnd = native->hwnd;
			const auto [monitor, dpiScale, uiScale] = LayoutMonitor();
			auto renderSnapshot = SnapshotForRender();
			auto& ppt = renderSnapshot.ppt;
			(void)ConsumeNativeSurfaceReceipt(index, renderSnapshot, frameContext, *native,
				monitor, dpiScale, uiScale, frameDirectMoveRevision);
			std::unique_lock renderLock(renderTransactionMutex, std::try_to_lock);
			if (!renderLock.owns_lock()) return FrameResult::Retry;
			const auto groupBudget = ResolveGroupBudgetLocked(renderSnapshot,
				monitor, dpiScale, frameDirectMoveRevision,
				frameContext.epoch.generation, false, uiScale);
			ppt.uiScale = uiScale;
			ppt.compactSize = Inkeys::UI::Bar::AppliedSizeMode() == BarSizeMode::Compact;
			ppt = ResolveRuntimePageControlLayout(monitor, dpiScale, ppt,
				groupBudget.presentationOutsetDip, groupBudget.bitmapLimit);
			const Surface surface = SurfaceFor(index);
			const WorkspaceMode mode = ResolvePptWindowMode(surface, ppt);
			auto target = ResolveSurfaceLayout(surface, monitor,
				dpiScale, ppt, {});
			if (mode == WorkspaceMode::Hidden && index >= 2)
				target.logicalBounds = ResolveHiddenSurfaceBounds(
					surface, monitor, target.logicalBounds);

			PresentStatus presentStatus = PresentStatus::Success;
			PresentSceneResult completedPixels;
			SIZE completedPresentation{},completedBacking{};
			bool pixelsSubmitted=false;
			RECT presentation{};
			bool keepAnimating = false;
			bool shouldShow = false;
			bool pptFrame = false;
			bool dragGeometryAtTarget = false;
			{
				// render 锁仅覆盖本地视觉；输入路径正在交接时由下一批重试，不跨 owner 等待。
				// 直移可在 frame 取快照后完成；旧帧不得先以 ULW 覆盖新 HWND 坐标。
				if (!IsPageControlFrameRevisionCurrent(frameDirectMoveRevision,
					directMoveRevision.load(std::memory_order_acquire))
					|| renderSnapshot.revision != publishedRevision.load(std::memory_order_acquire))
					return FrameResult::Retry;
				auto& state = surfaces[index];
				if (state.lastFailureStage
					&& state.retryPublicationRevision == renderSnapshot.revision
					&& state.retryDeviceGeneration == frameContext.epoch.generation
					&& state.retryBitmapLimit == groupBudget.bitmapLimit
					&& std::chrono::steady_clock::now() < state.retryAfter)
					return FrameResult::Retry;
				const char* configureFailure = nullptr;
				if (!ConfigureSurface(index, mode, ppt, {}, monitor,
					target, renderSnapshot.revision, frameContext.frameTime,
					renderSnapshot.dragPositionOwned[DragPairIndex(index)], configureFailure))
				{
					state.forceFullPresentation = true;
					TraceSurfaceStage(index, configureFailure, E_FAIL,
						ERROR_SUCCESS, renderSnapshot, monitor, dpiScale,
						groupBudget, target.logicalBounds, {});
					return FrameResult::Retry;
				}
				const bool shouldSubscribeLighting =
					ShouldSubscribePageControlLighting(state.targetVisible,
						state.bounds.active || state.scene.AnimationActive());
				if (state.lightingSubscribed != shouldSubscribeLighting)
				{
					state.scene.SetSharedLightingSubscribed(
						shouldSubscribeLighting);
					state.lightingSubscribed = shouldSubscribeLighting;
				}
				(void)state.scene.Advance(frameContext.frameTime);
				const auto& pendingAfterAdvance = nativeFrames[index];
				if (pendingAfterAdvance.revision && !pendingAfterAdvance.keepAnimating&&!state.scene.LoadingIndicatorAnimationActive()
					&& NativeFrameIdentityCurrent(pendingAfterAdvance, renderSnapshot, frameContext,
						*native, monitor, dpiScale, uiScale, frameDirectMoveRevision)
					&& state.scene.IsPresentationCandidateCurrent(pendingAfterAdvance.sceneSerial))
					return FrameResult::Retry; // 只复用没有新反馈/光照变化的像素，owner 延迟不冻结新动画。
				presentation = state.scene.PresentationBounds();
				SIZE presentationSize{
					presentation.right - presentation.left,
					presentation.bottom - presentation.top };
				const SIZE targetContentSize{
					target.logicalBounds.right - target.logicalBounds.left,
					target.logicalBounds.bottom - target.logicalBounds.top };
				auto backing = ResolveStableBackingSize(
					state.backingCapacity, presentationSize, targetContentSize,
					state.scene.PresentationOutsetPixels(), state.bounds.scale,
					target.scale, groupBudget.bitmapLimit);
				if (!backing.fits)
				{
					// 动画中间帧若超过新设备容量，直接落到已适配的目标再提交。
					if (mode != WorkspaceMode::PptCompact)
					{
						TraceSurfaceStage(index, "backing-limit", E_INVALIDARG,
							ERROR_SUCCESS, renderSnapshot, monitor, dpiScale,
							groupBudget, target.logicalBounds, presentation);
						return FrameResult::Retry;
					}
					RetargetBounds(state.bounds, target.logicalBounds,
						target.scale, false, frameContext.frameTime);
					if (!ApplyCurrentSceneBounds(state))
					{
						TraceSurfaceStage(index, "scene-bounds", E_FAIL,
							ERROR_SUCCESS, renderSnapshot, monitor, dpiScale,
							groupBudget, target.logicalBounds, presentation);
						return FrameResult::Retry;
					}
					presentation = state.scene.PresentationBounds();
					presentationSize = SIZE{ presentation.right - presentation.left,
						presentation.bottom - presentation.top };
					backing = ResolveStableBackingSize(state.backingCapacity,
						presentationSize, targetContentSize,
						state.scene.PresentationOutsetPixels(), state.bounds.scale,
						target.scale, groupBudget.bitmapLimit);
					if (!backing.fits)
					{
						TraceSurfaceStage(index, "target-backing-limit", E_INVALIDARG,
							ERROR_SUCCESS, renderSnapshot, monitor, dpiScale,
							groupBudget, target.logicalBounds, presentation);
						return FrameResult::Retry;
					}
				}
				state.backingCapacity = backing.size;
				const LONG outset = state.scene.PresentationOutsetPixels();
				const RECT finalPresentation{ target.logicalBounds.left - outset,
					target.logicalBounds.top - outset, target.logicalBounds.right + outset,
					target.logicalBounds.bottom + outset };
				dragGeometryAtTarget = IsPptDragGeometryAtTarget(
					state.scene.LogicalBounds(), static_cast<float>(state.bounds.scale),
					target.logicalBounds, target.scale)
					&& SameRect(presentation, finalPresentation);
				const bool transitionDeadlineActive =
					state.bounds.active || state.scene.AnimationActive();
				const bool exitTransitionActive = !state.targetVisible
					&& transitionDeadlineActive;
				keepAnimating = ShouldContinuePageControlFrame(
					state.targetVisible, transitionDeadlineActive,
					state.bounds.active || (MiddleSnapMatches(index,ppt,target) && middleSnap.active), state.scene.AnimationActive()||state.scene.LoadingIndicatorAnimationActive(),
					false);
				shouldShow = ShouldKeepPageControlWindowVisible(
					state.targetVisible, exitTransitionActive);
				pptFrame = shouldShow && state.configuredMode == WorkspaceMode::PptCompact;
				const auto& inputFrame = confirmedNativeFrames[index];
				// 已接纳的按压继续保留；新位置/页面真实 ACK 前只关新业务准入，不取消整段手势。
				const bool inputChanged = !NativeInputIdentityCurrent(inputFrame, renderSnapshot, frameContext,
					*native, monitor, dpiScale, uiScale, frameDirectMoveRevision)
					|| inputFrame.mode != state.configuredMode || inputFrame.shouldShow != shouldShow
					|| inputFrame.inputLocked != state.inputLocked
					|| !SameRect(inputFrame.presentation, presentation);
				if (inputChanged) nativeInputBarrier[index].store(true, std::memory_order_release);
				if (shouldShow)
				{
					// 与发布共享短锁：新隐藏目标不能越过即将显示旧数字的在途帧。
					{
						std::scoped_lock snapshotLock(snapshotMutex);
						if (renderSnapshot.revision != publishedRevision.load(std::memory_order_acquire))
							return FrameResult::Retry;
						if (pptFrame) pageCommit.BeginSurface(static_cast<std::uint8_t>(1U << index));
					}

					// 旧 owner 只可核验 ULW 几何，不能 SetBounds 或回滚位置覆盖下一帧。
					// 整窗替换（尺寸、底图、设备代次、forceFullPresentation）由 PresentPageFrame 统一判定。
					CancelNativeSurfaceFrame(index);
					const auto presentStarted = hiddenWindowPerformanceTiming
						? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
					auto waitFields=WaitingFields(renderSnapshot.ppt,static_cast<int>(index),renderSnapshot.revision);
					waitFields.mode=static_cast<unsigned>(state.configuredMode);
					WaitTrace::DrawScope waitDraw(waitFields);
					const auto presentResult = PresentPageFrame(index, state, hwnd,
						frameContext, presentation, backing.size, false,
						debugEnabled.load(std::memory_order_acquire),
						keepAnimating, nullptr, frameDirectMoveRevision, renderSnapshot.revision);
					waitDraw.Pixels(presentResult.status==PresentStatus::Success
						?(presentResult.pixelsSubmitted?WaitTrace::Result::Submitted:WaitTrace::Result::NoPixels)
						:(presentResult.status==PresentStatus::DeviceLost?WaitTrace::Result::DeviceLost:WaitTrace::Result::Retry),
						presentResult.pixelsSubmitted,presentResult.presentationRevision,presentResult.failureHr,presentResult.failureError);
					if (hiddenWindowPerformanceTiming)
						hiddenWindowPerformanceTiming->presentSceneMs += std::chrono::duration<double, std::milli>(
							std::chrono::steady_clock::now() - presentStarted).count();
					presentStatus = presentResult.status;
					// 教学安全模式持续失败：每个表面独立计时，只计明确的 API 失败（延期、等待、无效几何/HWND 不算）；
					// 设备丢失另计到 UiDeviceRecovery。
					const auto pageFailureSlot = PageFailureSlot(index);
					// 只有真实提交了像素才算成功；无像素的 Success（复用旧帧）不清除失败计时。
					if (presentStatus == PresentStatus::Success && presentResult.pixelsSubmitted)
						Inkeys::Fatal::RecordSuccess(pageFailureSlot);
					else if (presentStatus == PresentStatus::Retry && !presentResult.deferred
						&& (FAILED(presentResult.failureHr) || presentResult.resourcesFailed
							|| (presentResult.failureError != ERROR_SUCCESS
								&& presentResult.failureError != ERROR_INVALID_WINDOW_HANDLE)))
						Inkeys::Fatal::RecordFailure(pageFailureSlot);
					keepAnimating = keepAnimating
						|| presentResult.continueRendering;
					if (presentStatus == PresentStatus::Success)
					{
						completedPixels=presentResult;completedPresentation=presentationSize;completedBacking=backing.size;
						completedPixels.waitingAttempt=presentResult.pixelsSubmitted?waitDraw.Id():0;
						pixelsSubmitted=presentResult.pixelsSubmitted;
					}
					else
					{
						state.forceFullPresentation = true;
						if (presentResult.resourcesFailed)
							state.backingCapacity = { 1, 1 };
						if (!presentResult.deferred) TraceSurfaceStage(index, presentResult.failureStage,
							presentResult.failureHr, presentResult.failureError,
							renderSnapshot, monitor, dpiScale, groupBudget,
							target.logicalBounds, presentation, false, !presentResult.commitStage);
					}
				}
			}
			if (diagnostics) diagnostics->presentCommitted = false; // ULW 成功不是完整窗口事务成功。
			if (presentStatus != PresentStatus::Success)
				return presentStatus == PresentStatus::DeviceLost ? FrameResult::DeviceLost : FrameResult::Retry;
			if (!IsPageControlFrameRevisionCurrent(frameDirectMoveRevision, directMoveRevision.load(std::memory_order_acquire))
				|| renderSnapshot.revision != publishedRevision.load(std::memory_order_acquire)) return FrameResult::Retry;
			auto& state = surfaces[index];
			const auto pendingDrag = ObservePendingDrag(index, ppt.layout.pairVersions[DragPairIndex(index)]);
			if (pendingDrag.matched && !shouldShow)
			{
				(void)RollbackDragTracking(DragPairIndex(index));
				renderLock.unlock(); FlushCommittedDrag(DragPairIndex(index)); return FrameResult::Retry;
			}
			const auto& confirmed = confirmedNativeFrames[index];
			// 输入仍关闭时不得休眠：重新提交候选，由新的回执打开。
			if (!pixelsSubmitted && !nativeFrames[index].revision
				&& (!shouldShow || !nativeInputBarrier[index].load(std::memory_order_acquire))
				&& NativeFrameIdentityCurrent(confirmed, renderSnapshot, frameContext, *native,
					monitor, dpiScale, uiScale, frameDirectMoveRevision)
				&& confirmed.shouldShow == shouldShow && native->visible == shouldShow
				&& confirmed.inputLocked == state.inputLocked
				&& (!shouldShow || (!native->iconic && SameRect(native->bounds, presentation)
					&& SameRect(confirmed.presentation, presentation))))
			{
				// Hide 确认时尚未结束的捕获，可在终态后的已确认隐藏快路补做退休。
				if (!shouldShow) Inkeys::Fatal::ClearFailure(PageFailureSlot(index));
				ReleaseHiddenSurfaceResources(state, !shouldShow && !keepAnimating);
				if (!keepAnimating) state.scene.SuspendForIdle(frameContext.frameTime);
				return keepAnimating ? FrameResult::Continue : FrameResult::Idle;
			}
			CancelNativeSurfaceFrame(index);
			NativeSurfaceFrame frame;
			frame.candidate.frameSerial = ++nextNativeFrameSerial[index];
			frame.candidate.workspaceRevision = renderSnapshot.revision;
			frame.candidate.count = 1;
			auto& candidateTarget = frame.candidate.targets[0];
			candidateTarget.role = Roles[index]; candidateTarget.hwnd = hwnd; candidateTarget.generation = native->generation;
			candidateTarget.bounds = presentation;
			// ULW 已原子提交像素及几何；Window Service 仅核验几何和管理显隐。
			candidateTarget.applyBounds = false; candidateTarget.verifyBounds = shouldShow;
			candidateTarget.requirePresentationMatch = shouldShow;
			candidateTarget.presentationRevision = pixelsSubmitted ? completedPixels.presentationRevision
				: state.committedWindowPresentationRevision;
			candidateTarget.visibility = shouldShow ? Inkeys::Window::WindowCandidateVisibility::Show : Inkeys::Window::WindowCandidateVisibility::Hide;
			frame.snapshot = renderSnapshot; frame.snapshot.ppt = ppt;
			frame.budget = groupBudget; frame.pixels = completedPixels;
			frame.monitor = monitor; frame.target = target.logicalBounds; frame.presentation = presentation;
			frame.presentationSize = completedPresentation; frame.backing = completedBacking;
			frame.deviceGeneration = frameContext.epoch.generation; frame.directRevision = frameDirectMoveRevision;
			frame.dpiScale = dpiScale; frame.uiScale = uiScale; frame.mode = state.configuredMode;
			frame.shouldShow = shouldShow; frame.targetVisible = state.targetVisible; frame.inputLocked = state.inputLocked;
			frame.pptFrame = pptFrame; frame.dragGeometryAtTarget = dragGeometryAtTarget; frame.keepAnimating = keepAnimating;
			frame.sceneSerial = state.scene.CapturePresentationCandidate();
			frame.compact = state.configuredContent.compact;
			if (state.compactTransitionPending && !state.scene.AnimationActive() && !state.bounds.active)
				state.compactTransitionPending = false;
			frame.compactSettled = !state.compactTransitionPending;
			const auto publishStarted = hiddenWindowPerformanceTiming ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
			frame.revision = service.PublishCandidate(frame.candidate);
			if (hiddenWindowPerformanceTiming)
				hiddenWindowPerformanceTiming->visibilityMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - publishStarted).count();
			if (!frame.revision) { state.forceFullPresentation = true; return FrameResult::Retry; }
			nativeFrames[index] = std::move(frame);
			return keepAnimating ? FrameResult::Continue : FrameResult::Retry;
		}

		[[nodiscard]] std::chrono::steady_clock::time_point InputSampleTime(
			const Inkeys::UI::UI3::SurfaceInputEvent& event) noexcept
		{
			const auto now=std::chrono::steady_clock::now();
			if(!event.tick)return now; // 离屏 fixture 没有原生时钟，沿用调用时刻。
			const auto tick=GetTickCount64();
			return now-std::chrono::milliseconds(tick>=event.tick?(std::min)(tick-event.tick,0x7fffffffULL):0);
		}

        std::chrono::steady_clock::time_point PageControlLongPressTick(std::chrono::steady_clock::time_point,void*);
        std::chrono::steady_clock::time_point DebugNavigationTick(std::chrono::steady_clock::time_point now,std::size_t index)
        {
            DebugNavigationDelay pending; bool dispatch=false;
            const auto lifecycle=inputLifecycle.load(std::memory_order_acquire);
            const auto input=InputSnapshot(index);
            { std::scoped_lock lock(snapshotMutex);
              if(!debugNavigationDelay.Pending()||debugNavigationDelay.surface!=index)return std::chrono::steady_clock::time_point::max();
              pending=debugNavigationDelay;
              const bool valid=pending.Matches(publishedPpt,{})&&input.visible
                  && input.mode==(pending.whiteboard?WorkspaceMode::WhiteboardExpanded:WorkspaceMode::PptCompact);
              if(valid&&now<pending.deadline)return pending.deadline;
              dispatch=valid;debugNavigationDelay={};AdvancePublicationLocked(true);
            }
            RequestAll();
            // 退休观察状态后重新走原准入检查；旧页、旧场次和隐藏控件不得迟到翻页。
            if(dispatch&&initialized.load(std::memory_order_acquire)
                && lifecycle==inputLifecycle.load(std::memory_order_acquire))InvokeDirection(index,pending.next,input.mode,false,pending.pressId,&pending);
            return std::chrono::steady_clock::time_point::max();
        }
        std::chrono::steady_clock::time_point PageControlInputTick(std::chrono::steady_clock::time_point now,void* context)
        {
            const auto* registration=static_cast<InputRegistrationContext*>(context);
            if(!registration||!initialized.load(std::memory_order_acquire)
                ||registration->generation!=inputLifecycle.load(std::memory_order_acquire)
                ||registration->index>=loadingDeadlines.size())return std::chrono::steady_clock::time_point::max();
            bool due=false;const auto deadline=loadingDeadlines[registration->index].Consume(now,due);
            bool idleDue=false;const auto idleDeadline=idleDeadlines[registration->index].Consume(now,idleDue);
            if(due||idleDue)RequestSurface(registration->index); // 只唤醒，Scene按最新loading/session重新判定。
            return (std::min)({deadline,idleDeadline,DebugNavigationTick(now,registration->index),PageControlLongPressTick(now,context)});
        }
		void PageControlInputCancel(const Inkeys::UI::UI3::SurfaceInputEvent& cancellation,void* context);
		// PPT 翻页激活反馈接收者：只对当前事件携带的本接触笔凭据发布，业务结果不影响；鼠标/手指/取消/长按重复无凭据或不通知。
		void PageActivated(void* opaque) noexcept
		{
			const auto* event=static_cast<const Inkeys::UI::UI3::SurfaceInputEvent*>(opaque);
			const auto source=event?std::static_pointer_cast<Inkeys::Drawing::Draw3::Haptics::ClickSource>(event->feedback):PageHaptics::Click{};
			const bool valid=source&&PageHaptics::Activate(source,GetTickCount64());
			const bool accepted=valid&&Inkeys::Drawing::Draw3::PublishProductHapticClick(source);
			Inkeys::Drawing::Draw3::HapticDiagnostics::Log("page_click","accepted=%d pointer=%u message=%u reason=%s",accepted,
				source?source->pointerId:0,event?event->message:0,!source?"no_pen_session":!valid?"invalid_source":accepted?"queued":"host_rejected");
		}
		void PageControlInputEvent(const Inkeys::UI::UI3::SurfaceInputEvent& event,void* context)
		{
			// 本事件分派期间绑定接收者：按钮原语与方向键按下在此作用域内通知；取消重入时内层覆盖、析构恢复外层。
			Inkeys::UI::UI3::ActivationFeedbackScope feedbackScope({const_cast<Inkeys::UI::UI3::SurfaceInputEvent*>(&event),&PageActivated});
			const HWND hwnd=event.window;const auto message=event.message;
			const auto lParam=event.lParam;
			const auto* registration=static_cast<InputRegistrationContext*>(context);
			if(registration&&(!initialized.load(std::memory_order_acquire)
				||registration->generation!=inputLifecycle.load(std::memory_order_acquire))) { UiDiag::Log("page",hwnd,"worker_reject","registration_lifecycle_changed",message,nullptr,"event_generation=%llu registered_generation=%llu",static_cast<unsigned long long>(event.generation),static_cast<unsigned long long>(registration->generation)); return; }
			const std::size_t index=registration?registration->index:Index(hwnd);
			if(index>=surfaces.size())return;auto& state=surfaces[index];
			const auto committed=InputSnapshot(index);
			if(message==WM_LBUTTONUP||message==WM_CANCELMODE||message==WM_CAPTURECHANGED)
				SetIdleEngaged(index,&IdleFadeSignals::pressed,false);
			if(message==WM_MOUSELEAVE||message==WM_CANCELMODE)SetIdleEngaged(index,&IdleFadeSignals::hovered,false);
			PointerInput::Sample diagnosticSample; if(UiDiag::Enabled()) { diagnosticSample.source=event.touch?PointerInput::Source::Touch:Inkeys::Message::IsPenGeneratedMouseMessage(message,event.extraInfo)?PointerInput::Source::Pen:PointerInput::Source::Mouse;diagnosticSample.kind=message==WM_LBUTTONDOWN?PointerInput::Kind::Down:message==WM_LBUTTONUP?PointerInput::Kind::Up:message==WM_CANCELMODE||message==WM_CAPTURECHANGED?PointerInput::Kind::Cancel:PointerInput::Kind::Move;diagnosticSample.screen=event.screenPoint;diagnosticSample.contact=event.contactId;diagnosticSample.generation=event.generation;diagnosticSample.tick=event.tick;diagnosticSample.messageTime=event.messageTime; }
			UiDiag::Log(SurfaceName(index),hwnd,"consume","dequeued",message,&diagnosticSample,"source_basis=event_touch_then_extra_signature generation_basis=surface_lifecycle extra=0x%llx mode=%u visible=%d locked=%d event_semantic=%llu current_semantic=%llu presented=%llu hit=%u logical_valid=%d capture=%d ticket=%llu",static_cast<unsigned long long>(event.extraInfo),static_cast<unsigned>(committed.mode),committed.visible,committed.locked,static_cast<unsigned long long>(event.semanticRevision),static_cast<unsigned long long>(committed.semanticRevision),static_cast<unsigned long long>(event.presentedRevision),static_cast<unsigned>(event.hitButtonId),event.logicalPointValid,event.captureOwned,static_cast<unsigned long long>(event.captureTicket));
			if(message==WM_LBUTTONDOWN&&event.captureTicket)state.pressedCaptureTicket=event.captureTicket;
			if (message == WM_MOUSEMOVE)
			{
				const auto livePpt = Snapshot();
				if(state.pointerActive&&(state.pressedMode!=committed.mode||::WhiteboardSwitching()
					||(state.pressedMode==WorkspaceMode::PptCompact&&(state.pressedPptSession!=livePpt.layout.session
						||state.pressedPptLayoutEpoch!=livePpt.layout.epoch
						||PressRecoveryIdentity(state.pressedPptRecovery)!=PressRecoveryIdentity(livePpt.recovery))))){
					auto cancel=event;cancel.message=WM_CANCELMODE;PageControlInputEvent(cancel,context);return;
				}
				const POINT screen=event.screenPoint;

				if (!committed.visible || committed.locked) return;
				// 只有真实鼠标悬停算作停留；触摸/笔合成的移动在抬起后不会收到 Leave。
				if (!event.touch && !Inkeys::Message::IsPointerGeneratedMouseMessage(message, event.extraInfo))
					SetIdleEngaged(index, &IdleFadeSignals::hovered, true);
				if (ShouldNotifyPageControlCursorEntered(
					state.borderCursorPointerInside, event.touch,
					Inkeys::Message::IsPointerGeneratedMouseMessage(
						message, event.extraInfo)))
				{
					state.borderCursorPointerInside = true;
					if(!offSignal) Inkeys::UI::UI3::NotifyLightingPointer({LightingPointerEventKind::Entered,static_cast<std::uintptr_t>(index)+1,screen,true});
				}
				if (state.dragPending && HasExceededPptDragThreshold(
					state.dragStartScreen, screen, GetSystemMetrics(SM_CXDRAG),
					GetSystemMetrics(SM_CYDRAG)))
				{
					state.dragPending = false;
					state.dragging = true;
					TraceDrag("threshold surface=%s start=(%ld,%ld) current=(%ld,%ld) "
						"result=dragging",
						SurfaceName(index), state.dragStartScreen.x,
						state.dragStartScreen.y, screen.x, screen.y);
					// Page 的标准 press 到阈值为止；转拖动时必须撤销而不是触发点击。
					state.scene.CancelPointer();
				}
				if (state.dragging)
				{
					UpdateDrag(index, screen,InputSampleTime(event));

					FlushCommittedDrag(DragPairIndex(index));
					return;
				}
				if (state.dragPending) return;
				const auto logical = (event.logicalPointValid?std::optional<POINT>(event.logicalPoint):std::nullopt);
				auto hit = static_cast<WidgetId>(event.hitButtonId);
				if (state.pressStarted.time_since_epoch().count() != 0)
				{
					const WidgetId expected = state.pressedNext
						? NextWidget : PreviousWidget;
					// 页面准备或自动重试会禁用按钮，已接纳的长按仍按已提交几何判断是否移出。
					if (state.pointerActive && !hit && logical && state.scene.CommittedButtonContains(expected,*logical))
						hit = expected;
					const bool sameDirectionHit = logical.has_value() && hit == expected;
					if (!ShouldKeepPptLongPressTracking(true,
						state.pointerActive, sameDirectionHit))
					{
						// 拖出箭头后本次按压彻底取消，移回也不能重新启动长按。
						RetireContinuousPress(state, state.continuousPress.id);
					}
				}
				if (logical) state.scene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Move,hit,event.screenPoint);
				else state.scene.PointerLeave();
				return;
			}
			if (message == WM_MOUSELEAVE)
			{
				bool notifyBorderCursor = false;
				{

					notifyBorderCursor = state.borderCursorPointerInside;
					state.borderCursorPointerInside = false;
					// 活动 Touch/Pen 接触期间的鼠标离开只是悬停追踪的延迟通知，不得清掉该接触刚建立的按压。
					if (!event.touch)
					{
						if (!state.dragging) state.scene.PointerLeave();
					}
				}
				if (!event.touch) RetireContinuousPress(state, state.continuousPress.id);
				if (notifyBorderCursor)
					if(!offSignal) Inkeys::UI::UI3::NotifyLightingPointer({LightingPointerEventKind::Left,static_cast<std::uintptr_t>(index)+1});
				return;
			}
			if (message == WM_LBUTTONDOWN)
			{
				// 动画帧可以更新命中几何，但排队的 Down 不能跨业务页面或放映会话重新解释。
				if(committed.nativePending || (event.semanticRevision&&event.semanticRevision!=committed.semanticRevision)) { UiDiag::Log(SurfaceName(index),hwnd,"worker_reject","semantic_revision_changed",message,&diagnosticSample,""); return; }
				const auto livePpt = Snapshot();
				if (committed.mode != WorkspaceMode::PptCompact || ResolvePptWindowMode(SurfaceFor(index), livePpt) != committed.mode
					|| committed.pptSession != livePpt.layout.session || committed.pptLayoutEpoch != livePpt.layout.epoch
					|| PressRecoveryIdentity(committed.pptRecovery) != PressRecoveryIdentity(livePpt.recovery)
					// 取得实时状态后再核对一次：两次读取之间进入结束页或换布局，必须先等画面确认。
					// 反向不拦：已从结束页退回时，按旧结束图标也只前进一页。
					|| (!committed.endScreen && IsPptEndPage(livePpt)) || InputSnapshot(index).nativePending) return;
				bool promotePpt = false;
				bool invokeDirectionOnDown = false;
				bool invokeNext = false;
				RetireContinuousPress(state, state.continuousPress.id);
				{

					if (!committed.visible || committed.locked) { UiDiag::Log(SurfaceName(index),hwnd,"worker_reject",!committed.visible?"hidden":"locked",message,&diagnosticSample,""); return; }
					const POINT local{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
					const auto logical = (event.logicalPointValid?std::optional<POINT>(event.logicalPoint):std::nullopt);
					if (!logical.has_value()) { UiDiag::Log(SurfaceName(index),hwnd,"worker_reject","logical_point_invalid",message,&diagnosticSample,""); return; }
					const auto hit = static_cast<WidgetId>(event.hitButtonId);
					const auto region = PointerRegionForWidget(hit);
					const auto inputPolicy = ResolveWorkspaceInputPolicy(
						committed.mode);
					const bool dragCandidate = inputPolicy.drag
						&& CanStartPptDrag(region)
						&&(region!=PptPointerRegion::Background||event.backgroundHit);
					const auto result = hit == Inkeys::UI::Bar::BarSurfaceNoButton
						? Inkeys::UI::Bar::BarSurfacePointerResult{}
						: state.scene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Down,static_cast<WidgetId>(event.hitButtonId),event.screenPoint);
					if (!result.consumed && !dragCandidate) { UiDiag::Log(SurfaceName(index),hwnd,"worker_reject","button_and_drag_miss",message,&diagnosticSample,"hit=%u",static_cast<unsigned>(event.hitButtonId)); return; }
					state.pressedMode=committed.mode;
					state.pressedPptSession=livePpt.layout.session;
					state.pressedPptLayoutEpoch=livePpt.layout.epoch;
					state.pressedPptRecovery=committed.pptRecovery;
					state.pointerActive=true;state.dragRegion=region;
					SetIdleEngaged(index,&IdleFadeSignals::pressed,true);
					if(index>=2){PublishMiddleSnapRequest({},false,{});RequestDragPair(1);}

					promotePpt = committed.mode == WorkspaceMode::PptCompact;
					auto ppt = Snapshot();
					if (dragCandidate)
					{
						state.dragging = StartsPptDragImmediately(region);
						state.dragPending = !state.dragging;
						state.dragStartScreen = event.screenPoint;
						const auto [monitor, dpiScale, uiScale] = LayoutMonitor();
						ppt.uiScale=uiScale;
						ppt.compactSize=Inkeys::UI::Bar::AppliedSizeMode()==BarSizeMode::Compact;
						ppt = ResolveRuntimePageControlLayout(monitor,dpiScale,ppt,
							committed.budget.presentationOutsetDip,committed.budget.bitmapLimit);
						state.dragStartLayout = ppt.layout;
						state.feasibleLayout = ppt.layout;
						state.lastDragCandidateTrace = {};
						state.suppressedDirectCandidateTraces = 0;
						state.suppressedPresentationBusyTraces = 0;
						if(!BeginDragTracking(DragPairIndex(index), ppt.layout)){
							state.dragging=state.dragPending=state.pointerActive=false;state.scene.CancelPointer();return;
						}
						TraceDrag("down surface=%s region=%s immediate=%d "
							"start=(%ld,%ld) position=(%.1f,%.1f)",
							SurfaceName(index), PointerRegionName(region),
							state.dragging ? 1 : 0,
							state.dragStartScreen.x, state.dragStartScreen.y,
							DragPairIndex(index) == 0 ? ppt.layout.bottomPairWidth
								: ppt.layout.middlePairWidth,
							DragPairIndex(index) == 0 ? ppt.layout.bottomPairHeight
								: ppt.layout.middlePairHeight);
					}
					else if (result.pressed == PreviousWidget
						|| result.pressed == NextWidget)
					{
						state.continuousPress.id = ++nextPptPressId;
						invokeNext = result.pressed == NextWidget;
						state.pressedShowToken = Business::CapturePptInputSession();
						state.pressedWorkspaceEpoch = PptNavigationWorkspaceEpoch();
						// 回退后旧结束图标可能仍在屏幕上，按它也只能前进一步。
						const bool repeatable = !(invokeNext && committed.endScreen)
							&& IsPptDirectionActionRepeatable(ResolvePptDirectionAction(invokeNext, ppt));
						const auto pressPolicy = ResolvePptDirectionPressPolicy(
							committed.mode, IsPptLongPressEnabledFor(ppt, event.pen, event.touch), repeatable);
						invokeDirectionOnDown = pressPolicy.invokeOnPointerDown;
						state.pressedPen = event.pen;
						state.pressedTouch = event.touch;
						if (ShouldKeepPptLongPressTracking(
							pressPolicy.trackLongPress, state.pointerActive, true))
						{
							state.pressedNext = invokeNext;
							state.pressStarted = InputSampleTime(event);
							state.repeatTiming = QueryPptKeyboardRepeatTiming();
							RequestSurface(index);
						}
					}
				}
				// Z 序和业务回调都可能同步进入 Window Service，必须位于 Scene 锁外。
				if (promotePpt)
					(void)Inkeys::Window::GetService().RequestPromotePptWindow(Roles[index]);
				if (invokeDirectionOnDown) { UiDiag::Log(SurfaceName(index),hwnd,"action_trigger","direction_on_down",message,&diagnosticSample,"next=%d mode=%u",invokeNext,static_cast<unsigned>(committed.mode));
					// 方向键按下即翻页即震；长按重复翻页（PageControlLongPressTick）不通知，同键 Up 的再次激活由同接触去重吸收。
					Inkeys::UI::UI3::NotifyActivation(); InvokeDirection(index,invokeNext,committed.mode); }
				return;
			}
			if (message == WM_LBUTTONUP)
			{
				state.pressedCaptureTicket=0;
				const auto livePpt = Snapshot();
				bool dragEnded = false;
				bool hadDragTracking = false;
				std::size_t dragPairIndex = DragPairIndex(index);
				std::uint64_t suppressedDirectCandidateTraces = 0;
				std::uint64_t suppressedPresentationBusyTraces = 0;
				bool shouldInvokeClick = false;
				WorkspaceMode releasedMode = WorkspaceMode::Hidden;
				Inkeys::UI::Bar::BarSurfaceButtonId clicked =
					Inkeys::UI::Bar::BarSurfaceNoButton;
				{

					const POINT local{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
					const bool acceptRelease = !committed.locked&&committed.visible&&state.pressedMode==committed.mode
						&&ResolvePptWindowMode(SurfaceFor(index),livePpt)==state.pressedMode
						&&!::WhiteboardSwitching()
						&&(state.pressedMode!=WorkspaceMode::PptCompact||(state.pressedPptSession==livePpt.layout.session&&state.pressedPptLayoutEpoch==livePpt.layout.epoch));
					// 拖动完成沿用已接纳按压的身份，按钮点击仍校验原始恢复状态。
					const bool acceptDrag = acceptRelease&&(state.pressedMode!=WorkspaceMode::PptCompact
						||PressRecoveryIdentity(state.pressedPptRecovery)==PressRecoveryIdentity(livePpt.recovery));
					const bool acceptInput = acceptRelease&&(state.pressedMode!=WorkspaceMode::PptCompact
						||state.pressedPptRecovery==livePpt.recovery);
					const bool sameLayout=state.dragStartLayout.session==livePpt.layout.session
						&&state.dragStartLayout.epoch==livePpt.layout.epoch;
					if(acceptDrag&&sameLayout&&ShouldStartPptDragOnRelease(state.pressedMode,state.dragRegion,
						state.dragging,state.dragPending,state.dragStartScreen,event.screenPoint,
						GetSystemMetrics(SM_CXDRAG),GetSystemMetrics(SM_CYDRAG))){
						// Move 可合并，Up 的末段位移仍必须进入相同候选/成对提交事务。
						state.scene.CancelPointer();state.dragPending=false;state.dragging=true;
						UpdateDrag(index,event.screenPoint,InputSampleTime(event));
					}
					UiDiag::Log(SurfaceName(index),hwnd,"release_decision",!acceptInput?"workspace_or_page_identity_changed":state.dragging?"dragging_no_click":"click_candidate",message,&diagnosticSample,"mode=%u pressed_mode=%u hit=%u",static_cast<unsigned>(committed.mode),static_cast<unsigned>(state.pressedMode),static_cast<unsigned>(event.hitButtonId));
					shouldInvokeClick = acceptInput&&!committed.nativePending&&!state.dragging;
					releasedMode = committed.mode;
					if (shouldInvokeClick)
					{
						if (const auto logical = (event.logicalPointValid?std::optional<POINT>(event.logicalPoint):std::nullopt))
							clicked = state.scene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Up,static_cast<WidgetId>(event.hitButtonId),event.screenPoint).clicked;
						else state.scene.CancelPointer();
					}
					else state.scene.CancelPointer();
					UiDiag::Log(SurfaceName(index),hwnd,"button_release",clicked==Inkeys::UI::Bar::BarSurfaceNoButton?"no_button_click":"button_activated",message,&diagnosticSample,"clicked=%u hit=%u should_invoke=%d",static_cast<unsigned>(clicked),static_cast<unsigned>(event.hitButtonId),shouldInvokeClick);
					hadDragTracking = state.dragging || state.dragPending;
					dragEnded = acceptDrag && sameLayout && state.dragging;
					state.pointerActive=false;
					state.dragging = false;
					state.dragPending = false;
					suppressedDirectCandidateTraces =
						state.suppressedDirectCandidateTraces;
					suppressedPresentationBusyTraces =
						state.suppressedPresentationBusyTraces;
					state.lastDragCandidateTrace = {};
					state.suppressedDirectCandidateTraces = 0;
					state.suppressedPresentationBusyTraces = 0;
				}
				RetireContinuousPress(state, state.continuousPress.id);
				const auto dragRelease = hadDragTracking
					? EndDragTracking(dragPairIndex, dragEnded,state.dragStartLayout)
					: PptDragReleaseResult{};

				if (dragEnded)
				{
					// Up 自己的布局吸收修订不是新业务身份；在同一短事务内交接给精确 pending pair。
					std::scoped_lock pairLock(nativePairMoveMutex);
					std::scoped_lock lock(snapshotMutex);
					const auto previous = publishedRevision.load(std::memory_order_relaxed);
					auto& native = nativePairMoves[dragPairIndex];
					if (native.nativeRevision && native.publicationRevision == previous
						&& native.dragRevision == dragRelease.revision && native.layout.session == livePpt.layout.session
						&& native.layout.epoch == livePpt.layout.epoch)
						native.publicationRevision = previous + 1;
					AdvancePublicationLocked(true);
				}
				if (shouldInvokeClick && releasedMode == WorkspaceMode::PptCompact
					&& clicked == PageWidget)
					InvokePptPreview(state.pressedPptRecovery);
				if (dragRelease.tracked)
				{
					TraceDrag("up surface=%s pair=%s revision=%llu dragged=%d "
						"pending=%d persist=%d position=(%.1f,%.1f) "
						"suppressed_direct=%llu suppressed_lock_busy=%llu",
						SurfaceName(index),
						dragPairIndex == 0 ? "bottom" : "middle",
						static_cast<unsigned long long>(dragRelease.revision),
						dragEnded ? 1 : 0, dragRelease.pending ? 1 : 0,
						dragRelease.persist ? 1 : 0,
						dragPairIndex == 0
							? dragRelease.layout.bottomPairWidth
							: dragRelease.layout.middlePairWidth,
						dragPairIndex == 0
							? dragRelease.layout.bottomPairHeight
							: dragRelease.layout.middlePairHeight,
						static_cast<unsigned long long>(
							suppressedDirectCandidateTraces),
						static_cast<unsigned long long>(
							suppressedPresentationBusyTraces));
					if (dragRelease.pending) RequestDragPair(dragPairIndex);
				}
				if (dragEnded) RequestAll();
				if (dragRelease.tracked) FlushCommittedDrag(dragPairIndex);
				return;
			}
			if (message == WM_MOUSEWHEEL)
			{
				// producer 已固定原会话；worker 只消费，禁止把旧滚轮重新归给当前放映。
				DrainLocalWheel();
				return;
			}
			if (message == WM_CANCELMODE || message == WM_CAPTURECHANGED)
			{
				if(!event.nativeCaptureReleased)PointerInput::Touch::RequestCancel({hwnd,event.touchRegistration,event.touchRouteGeneration});
				state.pressedCaptureTicket=0;
				bool rollbackDrag = false;
				const std::size_t dragPairIndex = DragPairIndex(index);
				{

					rollbackDrag = state.dragging || state.dragPending;
					if(index>=2&&(state.pointerActive||rollbackDrag)){PublishMiddleSnapRequest({},false,{});RequestDragPair(1);}
					state.pointerActive=false;
					if(state.borderCursorPointerInside){state.borderCursorPointerInside=false;if(!offSignal) Inkeys::UI::UI3::NotifyLightingPointer({LightingPointerEventKind::Left,static_cast<std::uintptr_t>(index)+1});}
					state.scene.CancelPointer();
					state.dragging = false;
					state.dragPending = false;
					state.lastDragCandidateTrace = {};
					state.suppressedDirectCandidateTraces = 0;
					state.suppressedPresentationBusyTraces = 0;
				}
				RetireContinuousPress(state, state.continuousPress.id);
				if (rollbackDrag)
				{
					const auto rollback = RollbackDragTracking(dragPairIndex);
					if (rollback.tracked)
					{
						if (rollback.discardedPending)
							(void)Inkeys::UI::RenderPipeline::PostControl([dragPairIndex,layout=rollback.layout]{ApplyDragPairBoundsDirect(dragPairIndex,layout);});
						TraceDrag("cancel surface=%s pair=%s revision=%llu "
							"discarded_pending=%d rollback_position=(%.1f,%.1f)",
							SurfaceName(index),
							dragPairIndex == 0 ? "bottom" : "middle",
							static_cast<unsigned long long>(rollback.revision),
							rollback.discardedPending ? 1 : 0,
							dragPairIndex == 0 ? rollback.layout.bottomPairWidth
								: rollback.layout.middlePairWidth,
							dragPairIndex == 0 ? rollback.layout.bottomPairHeight
								: rollback.layout.middlePairHeight);
						RequestDragPair(dragPairIndex);
						FlushCommittedDrag(dragPairIndex);
					}
				}
				// ReleaseCapture 会同步重入 WM_CAPTURECHANGED，必须在呈现锁外执行。

				return;
			}
		}

		std::chrono::steady_clock::time_point PageControlLongPressTick(std::chrono::steady_clock::time_point now,void* context)
		{
			const auto* registration=static_cast<InputRegistrationContext*>(context);
			if(!registration||!initialized.load(std::memory_order_acquire)
				||registration->generation!=inputLifecycle.load(std::memory_order_acquire))return std::chrono::steady_clock::time_point::max();
			const auto index=registration->index;
			if(index>=surfaces.size())return std::chrono::steady_clock::time_point::max();
			auto& state=surfaces[index];const auto input=InputSnapshot(index);
			const auto ppt = Snapshot();
			const bool enabled=input.visible&&!input.locked&&ResolvePptDirectionPressPolicy(input.mode,IsPptLongPressEnabledFor(ppt,state.pressedPen,state.pressedTouch)).trackLongPress
				&&ppt.presentationVisible&&!ppt.whiteboardCovered&&!::WhiteboardSwitching()
				&&(!state.pressedWorkspaceEpoch || state.pressedWorkspaceEpoch == PptInputWorkspaceEpoch())
				&&state.pressedPptSession==ppt.layout.session&&state.pressedPptLayoutEpoch==ppt.layout.epoch
				&&PressRecoveryIdentity(state.pressedPptRecovery)==PressRecoveryIdentity(ppt.recovery);
			if (!enabled)
			{
				RetireContinuousPress(state, state.continuousPress.id);
				return std::chrono::steady_clock::time_point::max();
			}
			if(state.pressStarted.time_since_epoch().count()==0)return std::chrono::steady_clock::time_point::max();
			const bool repeated=state.lastRepeat.time_since_epoch().count()!=0;
			if(ShouldTriggerPptLongPressRepeat(true,now-state.pressStarted,repeated,repeated?now-state.lastRepeat:std::chrono::steady_clock::duration::zero(),state.repeatTiming)){
				const bool next = state.pressedNext;
				const auto pressId = state.continuousPress.id;
				if (!IsPptDirectionActionRepeatable(ResolvePptDirectionAction(next, ppt)))
				{
					RetireContinuousPress(state, pressId);
					return std::chrono::steady_clock::time_point::max();
				}
				state.lastRepeat=ResolvePptLongPressRepeatAnchor(state.lastRepeat,now,repeated,state.repeatTiming);
				UiDiag::Log(SurfaceName(index),nullptr,"action_trigger","long_press_repeat",WM_TIMER,nullptr,"next=%d",next);
				InvokeDirection(index,next,WorkspaceMode::PptCompact,true,pressId);
			}
			if(state.pressStarted.time_since_epoch().count()==0)return std::chrono::steady_clock::time_point::max();
			return state.lastRepeat.time_since_epoch().count()?state.lastRepeat+state.repeatTiming.repeatInterval:state.pressStarted+state.repeatTiming.initialDelay;
		}
		void PageControlInputCancel(const Inkeys::UI::UI3::SurfaceInputEvent& cancellation,void* context)
		{
			const auto hwnd=cancellation.window;
			PointerInput::Touch::RequestCancel({hwnd,cancellation.touchRegistration,cancellation.touchRouteGeneration});
			const auto* registration=static_cast<InputRegistrationContext*>(context);
			if(!registration||registration->generation!=inputLifecycle.load(std::memory_order_acquire))return;
			const auto ticket=cancellation.captureTicket?cancellation.captureTicket:
				(!cancellation.touchRegistration&&registration->index<surfaces.size()?surfaces[registration->index].pressedCaptureTicket:0);
			auto event=cancellation;event.message=WM_CANCELMODE;
			PageControlInputEvent(event,context);
			// 捕获只能由窗口 owner 释放；投递不等待该窗口或渲染线程。
			if(hwnd&&ticket)PostMessageW(hwnd,ReleasePageCaptureMessage,static_cast<WPARAM>(ticket),0);
		}

		LRESULT CALLBACK PageControlWindowProc(HWND hwnd,UINT message,WPARAM wParam,LPARAM lParam);

		void ResetNativePointer(HWND hwnd,std::size_t index)
		{
			auto& client=pointerClients[index];
			UiDiag::Log(SurfaceName(index),hwnd,"session_reset","native_reset",WM_CANCELMODE,client.session.Active()?&client.session.Latest():nullptr,"channel=0x%llx touch_generation=%llu ticket=%llu semantic=%llu",static_cast<unsigned long long>(client.mouse.DiagnosticId()),static_cast<unsigned long long>(client.touchGeneration),static_cast<unsigned long long>(client.captureTicket),static_cast<unsigned long long>(client.semanticRevision));
			client.mouse.FinishMouse();
			// capture/准入失败可能尚未建立 Session，也须释放该 client 已申请的直接指针租约。
			client.mouse.EndTouch(client.touchGeneration);
			client.session.Reset();client.mouseGesture.Reset();client.rawTracking=false;
			client.captureTicket=0;client.semanticRevision=0;client.pressRevision=0;client.dragCandidate=false;client.touchRoute={};
			KillTimer(hwnd,PointerTimer);
		}

		[[nodiscard]] bool NativePointerCurrent(std::size_t index)
		{
			const auto input=InputSnapshot(index);
			const auto ppt = Snapshot();
			return input.visible&&!input.locked&&input.pressRevision==pointerClients[index].pressRevision
				&&ResolvePptWindowMode(SurfaceFor(index),ppt)==input.mode
				&&!::WhiteboardSwitching()
				&&(input.mode!=WorkspaceMode::PptCompact||(input.pptSession==ppt.layout.session&&input.pptLayoutEpoch==ppt.layout.epoch
					&&PressRecoveryIdentity(input.pptRecovery)==PressRecoveryIdentity(ppt.recovery)));
		}

		void DrainPointerMouse(HWND hwnd, std::size_t index)
		{
			if (!hwnd) return;
			auto& client = pointerClients[index];
			if (client.draining) return;
			client.draining = true;
			if (client.session.Active()
				&& client.session.Latest().source == PointerInput::Source::Mouse
				&& client.mouseGesture.SourceReplaced())
				(void)PageControlWindowProc(hwnd, PointerCancelMessage, 0, 0);
			PointerInput::Sample sample;
			while (client.mouse.TryPop(sample))
			{
				if (!client.session.Active()
					|| client.session.Latest().source != PointerInput::Source::Mouse) continue;
				if (sample.kind == PointerInput::Kind::Cancel)
				{
					client.rawTracking = false;
					// 未绑定补充失败只停 Raw；是否取消业务由共享策略按实际 Raw 归属裁决。
					const bool cancel = client.mouseGesture.AcceptRaw(sample);
					client.mouse.FinishMouse();
					if (cancel) (void)PageControlWindowProc(hwnd, PointerCancelMessage, 0, 0);
					continue;
				}
				if (!client.mouseGesture.AcceptRaw(sample)) continue;
				const auto accepted = client.mouseGesture.Latest();
				const UINT translated = accepted.kind == PointerInput::Kind::Up
					? WM_LBUTTONUP : WM_MOUSEMOVE;
				PointerDispatchScope scope(accepted, true);
				(void)PageControlWindowProc(hwnd, translated,
					translated == WM_LBUTTONUP ? 0 : MK_LBUTTON, 0);
			}
			client.draining = false;
		}

		// Native Mouse 与按值转交的 Touch 复用准入/入队段，不递归调用目标 WndProc。
		bool ProcessNativePointer(HWND hwnd,std::size_t index,UINT message,WPARAM wParam,LPARAM lParam,
			const PointerInput::Sample& pointer,bool normalized,PointerInput::Touch::Identity route={},
			const PageHaptics::Click& feedback={})
		{
			auto& client=pointerClients[index];
			// 真实 WM_MOUSELEAVE 是此前悬停追踪的延迟投递，会撞上刚建立的 Touch/Pen 按下；仍排入队列（边缘光效需要离开通知），
			// 但标记为活动接触期间，worker 不得据此清除该接触的按压状态。
			const bool leaveDuringContact=message==WM_MOUSELEAVE&&!normalized&&client.session.Active()&&client.session.Latest().source!=PointerInput::Source::Mouse;
			POINT local=pointer.screen;ScreenToClient(hwnd,&local);
			auto [input,sample]=CaptureInputSnapshot(index,local);
			UiDiag::Log(SurfaceName(index),hwnd,"presented_hit","snapshot",message,&pointer,"channel=0x%llx session=%p mode=%u visible=%d locked=%d logical_valid=%d client=%ld,%ld logical=%ld,%ld background=%d primary_background=%d hit=%u presented=%llu semantic=%llu ticket=%llu",static_cast<unsigned long long>(client.mouse.DiagnosticId()),&client.session,static_cast<unsigned>(input.mode),input.visible,input.locked,sample.valid,local.x,local.y,sample.logical.x,sample.logical.y,sample.background,sample.primaryBackground,static_cast<unsigned>(sample.hit),static_cast<unsigned long long>(sample.revision),static_cast<unsigned long long>(input.semanticRevision),static_cast<unsigned long long>(client.captureTicket));
			if(message==WM_LBUTTONDOWN){
				if(!normalized||!input.visible||input.locked||input.nativePending||!sample.background
					||(pointer.source==PointerInput::Source::Touch&&(input.semanticRevision!=client.touchContext.semantic
					||!IsWindowVisible(hwnd)||!IsWindowEnabled(hwnd)||Inkeys::UI::MessageBox::IsShowing()))) { UiDiag::Log(SurfaceName(index),hwnd,"down_reject",!normalized?"no_normalized_source":!input.visible?"hidden":input.locked?"locked":"background_miss",message,&pointer,""); return false; }
				const auto identity=input.semanticRevision;
				const auto region=PointerRegionForWidget(sample.hit);
				// SetCapture 可同步取消旧 HWND；完成后重新核对已呈现身份再建立新源。
				const auto captureBefore=pointer.source==PointerInput::Source::Touch?GetCapture():nullptr;
				const auto ticketBefore=nativeCaptureTickets[index];
				SetCapture(hwnd);
				if(pointer.source==PointerInput::Source::Touch&&!client.touchContext.Current(route)){
					if(PointerInput::Touch::ShouldRollbackPreparingCapture(client.touchContext,route,captureBefore,GetCapture(),ticketBefore,nativeCaptureTickets[index])){
						releasingPageCapture=true;ReleaseCapture();releasingPageCapture=false;
					}
					return false;
				}
				if(UiDiag::Enabled()) { UiDiag::ErrorScope diagnosticError; UiDiag::Log(SurfaceName(index),hwnd,"capture_acquire",GetCapture()==hwnd?"acquired":"failed",message,&pointer,"capture=%p",GetCapture()); }
				if(GetCapture()==hwnd)nativeCaptureTickets[index]=nextNativeCaptureTicket.fetch_add(1,std::memory_order_relaxed);
				local=pointer.screen;ScreenToClient(hwnd,&local);
				std::tie(input,sample)=CaptureInputSnapshot(index,local);
				PointerInput::BeginResult diagnosticBegin=PointerInput::BeginResult::Rejected;
				bool diagnosticBeginReached=false;
				if(!input.visible||input.locked||input.nativePending||identity!=input.semanticRevision||!sample.background
					||region!=PointerRegionForWidget(sample.hit)
					||(pointer.source==PointerInput::Source::Touch&&(!client.touchContext.Current(route)||!IsWindowVisible(hwnd)||!IsWindowEnabled(hwnd)||Inkeys::UI::MessageBox::IsShowing()))
					||(diagnosticBeginReached=true,diagnosticBegin=client.session.Begin(pointer))==PointerInput::BeginResult::Rejected
					||(pointer.source==PointerInput::Source::Mouse&&!client.mouseGesture.Begin(pointer))){
					if(UiDiag::Enabled()) { UiDiag::ErrorScope diagnosticError; UiDiag::Log(SurfaceName(index),hwnd,"down_reject",!input.visible?"hidden_after_capture":input.locked?"locked_after_capture":identity!=input.semanticRevision?"semantic_changed_after_capture":!sample.background?"background_miss_after_capture":region!=PointerRegionForWidget(sample.hit)?"region_changed_after_capture":pointer.source==PointerInput::Source::Touch&&!client.touchContext.Current(route)?"route_retired_after_capture":diagnosticBeginReached&&diagnosticBegin==PointerInput::BeginResult::Rejected?"session_begin_rejected":"mouse_gesture_begin_rejected",message,&pointer,"session=%p semantic_before=%llu semantic_after=%llu",&client.session,static_cast<unsigned long long>(identity),static_cast<unsigned long long>(input.semanticRevision)); }
					ResetNativePointer(hwnd,index);
					if(GetCapture()==hwnd){nativeCaptureTickets[index]=0;releasingPageCapture=true;ReleaseCapture();releasingPageCapture=false;}
					return false;
				}
				++client.nextSerial;client.semanticRevision=input.semanticRevision;client.pressRevision=input.pressRevision;
				client.captureTicket=nativeCaptureTickets[index];client.dragStartScreen=pointer.screen;
				client.dragCandidate=ResolveWorkspaceInputPolicy(input.mode).drag&&CanStartPptDrag(region)
					&&(region!=PptPointerRegion::Background||sample.primaryBackground);
				if(pointer.source==PointerInput::Source::Mouse&&client.dragCandidate){
					if(StartsPptDragImmediately(region))(void)client.mouseGesture.BeginDrag();
					client.mouse.SetWakeWindow(hwnd,PointerWakeMessage);
					client.rawTracking=client.mouse.BeginMouse(pointer.screen,pointer.messageTime);
				}
				if(!SetTimer(hwnd,PointerTimer,50,nullptr)&&pointer.source==PointerInput::Source::Touch){
					ResetNativePointer(hwnd,index);
					if(GetCapture()==hwnd){nativeCaptureTickets[index]=0;releasingPageCapture=true;ReleaseCapture();releasingPageCapture=false;}
					return false;
				}
			}
			Inkeys::UI::UI3::SurfaceInputEvent event;event.window=hwnd;
			event.message=message;
			event.wParam=wParam;event.lParam=MAKELPARAM(local.x,local.y);
			event.extraInfo=static_cast<ULONG_PTR>(GetMessageExtraInfo());
			event.generation=inputLifecycle.load(std::memory_order_acquire);
			event.touch=pointer.source==PointerInput::Source::Touch||leaveDuringContact;event.contactId=pointer.contact;
			if(event.touch){event.touchRegistration=route.registration;event.touchRouteGeneration=route.generation;}
			event.screenPoint=pointer.screen;event.messageTime=pointer.messageTime;event.tick=pointer.tick;
			event.logicalPoint=sample.logical;event.logicalPointValid=sample.valid;
			// 退场 popup 继续遮挡，但只有主体背景属于 PPT 拖动区。
			event.backgroundHit=sample.primaryBackground;event.hitButtonId=sample.hit;
			event.presentedRevision=sample.revision;event.semanticRevision=input.semanticRevision;
			if(message==WM_MOUSEMOVE){TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);}
			event.captureOwned=GetCapture()==hwnd;
			event.captureTicket=client.captureTicket?client.captureTicket:nativeCaptureTickets[index];
			event.nativeCaptureReleased=event.message==WM_CANCELMODE||event.message==WM_CAPTURECHANGED;
			// 不透明笔凭据：只有 Touch 接触的 Down/Move/Up 由 DeliverTouch 传入，worker 侧接收者还原后核对。
			event.feedback=feedback;
			const bool accepted=Inkeys::UI::UI3::SubmitSurfaceInput(event);
			UiDiag::Log(SurfaceName(index),hwnd,"queue",accepted?"accepted":"mailbox_or_registration_rejected",event.message,&pointer,"ticket=%llu generation=%llu semantic=%llu hit=%u",static_cast<unsigned long long>(event.captureTicket),static_cast<unsigned long long>(event.generation),static_cast<unsigned long long>(event.semanticRevision),static_cast<unsigned>(event.hitButtonId));
			if(!accepted&&(message==WM_LBUTTONDOWN||client.session.Active()))ResetNativePointer(hwnd,index);
			const bool release=!accepted||message==WM_LBUTTONUP||event.message==WM_CANCELMODE;
			// 先排入 Up，再释放本手势票据；晚到的取消不能释放下一次 Down。
			if(release&&ShouldReleasePageCapture(nativeCaptureTickets[index],event.captureTicket)){
				nativeCaptureTickets[index]=0;
				if(GetCapture()==hwnd){releasingPageCapture=true;ReleaseCapture();releasingPageCapture=false;UiDiag::Log(SurfaceName(index),hwnd,"capture_release","released",message,&pointer,"ticket=%llu",static_cast<unsigned long long>(event.captureTicket));}
			}
			if(message==WM_LBUTTONUP||event.message==WM_CANCELMODE||event.message==WM_CAPTURECHANGED)
				ResetNativePointer(hwnd,index);
			return accepted;
		}

		PointerInput::Touch::Probe ProbeTouch(void* opaque,const PointerInput::Touch::Packet& packet)
		{
			const auto index=static_cast<PointerClient*>(opaque)-pointerClients.data();
			const HWND hwnd=pointerClients[index].touchContext.window;if(!IsWindowVisible(hwnd))return {};
			POINT local=packet.screen;ScreenToClient(hwnd,&local);
			const auto [input,sample]=CaptureInputSnapshot(index,local);
			return {!input.visible||!sample.background?PointerInput::Touch::Hit::Miss:
				input.locked||input.nativePending||!IsWindowEnabled(hwnd)||Inkeys::UI::MessageBox::IsShowing()?PointerInput::Touch::Hit::Blocked:PointerInput::Touch::Hit::Accept,input.semanticRevision};
		}
		bool DeliverTouch(void* opaque,const PointerInput::Touch::Packet& packet,PointerInput::Touch::Identity route)
		{
			auto& client=*static_cast<PointerClient*>(opaque);const auto index=&client-pointerClients.data();
			const HWND hwnd=route.window;
			PointerInput::Sample sample;sample.source=PointerInput::Source::Touch;sample.kind=packet.kind;
			sample.screen=packet.screen;sample.messageTime=packet.messageTime;sample.tick=packet.tick;
			sample.device=reinterpret_cast<std::uintptr_t>(packet.input.hSource);sample.contact=packet.input.dwID;
			// 笔凭据与主栏 DeliverBarTouch 同规则：Down 按 device/time/原始点精确绑定本窗旁观到的 Pointer Down，后续包逐个核对，Up 须匹配 Pointer Up。
			const POINT hapticPoint{static_cast<LONG>(std::lround(packet.input.x/100.0)),static_cast<LONG>(std::lround(packet.input.y/100.0))};
			const bool hapticDiagnostic=Inkeys::Drawing::Draw3::HapticDiagnostics::Enabled();
			const char* hapticReason="none";const auto hapticBefore=client.hapticToken;
			if(packet.kind==PointerInput::Kind::Down){
				if(client.session.Active()){
					auto cancel=client.session.Latest();cancel.kind=PointerInput::Kind::Cancel;
					if(client.haptic)client.haptic->RevokeHard();
					(void)ProcessNativePointer(hwnd,index,WM_CANCELMODE,0,0,cancel,true,client.touchRoute);
				}
				if(!client.touchContext.Current(route))return false;
				sample.generation=++client.touchGeneration;client.touchRoute=route;
				if(!client.mouse.BeginTouch(sample.generation))return false;
				client.touchDevice=sample.device;
				{
					std::lock_guard lock(client.hapticMutex);
					client.hapticToken=client.hapticTokens.BindDown(packet.input,hapticPoint,GetTickCount64(),hapticDiagnostic?&hapticReason:nullptr);
					client.haptic=client.hapticTokens.Hold(client.hapticToken);
				}
			}else{
				if(client.touchRoute!=route||!NativePointerCurrent(index))return false;
				sample.generation=client.touchGeneration;
				if(!client.session.Accept(sample))return false;
				std::lock_guard lock(client.hapticMutex);
				client.hapticToken=client.hapticTokens.Touch(hapticBefore,packet.input,hapticPoint,packet.kind==PointerInput::Kind::Up,hapticDiagnostic?&hapticReason:nullptr);
			}
			if(hapticDiagnostic&&(packet.kind!=PointerInput::Kind::Move||(hapticBefore&&!client.hapticToken)))
				Inkeys::Drawing::Draw3::HapticDiagnostics::Log("page_touch","surface=%s phase=%s touch=%u flags=0x%lx source=%p time=%lu point=%ld,%ld token_before=%u token=%u match=%s",SurfaceName(index),
					packet.kind==PointerInput::Kind::Down?"down":packet.kind==PointerInput::Kind::Up?"up":"move",packet.input.dwID,packet.input.dwFlags,packet.input.hSource,packet.input.dwTime,hapticPoint.x,hapticPoint.y,hapticBefore,client.hapticToken,hapticReason);
			const UINT message=packet.kind==PointerInput::Kind::Down?WM_LBUTTONDOWN:packet.kind==PointerInput::Kind::Up?WM_LBUTTONUP:WM_MOUSEMOVE;
			// 只有关联仍成立（token 非零）的事件才携带凭据；失配的 Up/Move 传空，生产侧保留原引用供取消失效。
			const bool accepted=ProcessNativePointer(hwnd,index,message,message==WM_LBUTTONUP?0:MK_LBUTTON,0,sample,true,route,
				client.hapticToken?client.haptic:decltype(client.haptic){});
			// 抬起后本接触结束；事件已按值携带凭据，生产侧不再持有，避免推迟 token 槽复用。
			if(packet.kind==PointerInput::Kind::Up){client.haptic={};client.hapticToken=0;}
			return accepted;
		}
		void CancelTouch(void* opaque,PointerInput::Touch::Identity route,bool windowCleanup)
		{
			auto& client=*static_cast<PointerClient*>(opaque);if(client.touchRoute!=route)return;
			const auto index=&client-pointerClients.data();auto sample=client.session.Latest();
			sample.source=PointerInput::Source::Touch;sample.kind=PointerInput::Kind::Cancel;
			// 取消不发：先使本接触凭据失效，已排队的 Down/Up 事件即使仍携带凭据也不会发布。
			// 整窗清理只撤销未激活凭据（方向键按下即激活，动作已执行）；其余触摸路由取消为接触级 Hard（E3，design §10.6）。
			if(client.haptic){if(windowCleanup)client.haptic->RevokePending();else client.haptic->RevokeHard();}
			client.haptic={};client.hapticToken=0;
			(void)ProcessNativePointer(route.window,index,WM_CANCELMODE,0,0,sample,true,route);
		}

		LRESULT CALLBACK PageControlWindowProc(HWND hwnd, UINT message,
			WPARAM wParam, LPARAM lParam)
		{
			const std::size_t index = Index(hwnd);
			if(index>=surfaces.size())return message==WM_NCHITTEST?HTTRANSPARENT:DefWindowProcW(hwnd,message,wParam,lParam);
			// 仅屏外集成测试使用的 owner 故障门，不进入正常窗口调度。
			if (hiddenTestMonitorEnabled.load(std::memory_order_relaxed))
			{
				if (message == HiddenTestOwnerGateMessage)
				{
					if (const auto entered = hiddenTestOwnerEntered.load()) SetEvent(entered);
					if (const auto release = hiddenTestOwnerRelease.load()) (void)WaitForSingleObject(release, 5000);
					return 0;
				}
				if (message == WM_WINDOWPOSCHANGING && hiddenTestBlockedNativeSurface.load() == static_cast<int>(index))
				{
					auto* position = reinterpret_cast<WINDOWPOS*>(lParam);
					if (position && (position->flags & SWP_SHOWWINDOW)) position->flags &= ~SWP_SHOWWINDOW;
				}
				if (message == WM_WINDOWPOSCHANGING)
				{
					auto* position = reinterpret_cast<WINDOWPOS*>(lParam);
					auto expected = static_cast<int>(index);
					if (position && !(position->flags & SWP_NOMOVE)
						&& hiddenTestBlockedBoundsSurface.compare_exchange_strong(expected, -1)) ++position->x;
				}
			}
			auto& client = pointerClients[index];
			PointerInput::Touch::DrainCancels();
			if(message==PointerInput::Touch::CancelWakeMessage)return 0;
			// 隐藏边沿立即退休观察；不能等 tick，否则隐藏后重现会复活旧点击。
			if(message==WM_DESTROY||(message==WM_SHOWWINDOW&&!wParam))RetireDebugNavigationForSurface(index);
			if(message==WM_CANCELMODE||message==WM_DESTROY||(message==WM_SHOWWINDOW&&!wParam))PointerInput::Touch::CancelWindow(hwnd);
			if(message==WM_CAPTURECHANGED&&!releasingPageCapture)PointerInput::Touch::CancelTargetWindow(hwnd);
			if(message==WM_DESTROY)PointerInput::Touch::RetireTarget(hwnd);
			const bool diagnosticRaw=!dispatchedPointer&&UiDiag::Raw(SurfaceName(index),hwnd,message,wParam,lParam,client.mouse.DiagnosticId());
			if(diagnosticRaw) {
				UiDiag::ErrorScope diagnosticError;
				const auto observed=InputSnapshot(index);
				UiDiag::Log(SurfaceName(index),hwnd,"raw_context","before_filters",message,nullptr,"index=%zu mode=%u visible=%d locked=%d semantic=%llu channel=0x%llx session=%p active=%d active_source=%s active_generation=%llu ticket=%llu",index,static_cast<unsigned>(observed.mode),observed.visible,observed.locked,static_cast<unsigned long long>(observed.semanticRevision),static_cast<unsigned long long>(client.mouse.DiagnosticId()),&client.session,client.session.Active(),UiDiag::SourceName(client.session.Latest().source),static_cast<unsigned long long>(client.session.Latest().generation),static_cast<unsigned long long>(client.captureTicket));
			}
			if(message==ReleasePageCaptureMessage){
				// 旧代的释放仍需清理它拥有的捕获，但不得释放新 Down 已取得的捕获。
				if(!ShouldReleasePageCapture(nativeCaptureTickets[index],wParam)) { UiDiag::Log(SurfaceName(index),hwnd,"capture_release_request","stale_or_missing_ticket",message,nullptr,"requested_ticket=%llu owned_ticket=%llu channel=0x%llx",static_cast<unsigned long long>(wParam),static_cast<unsigned long long>(nativeCaptureTickets[index]),static_cast<unsigned long long>(client.mouse.DiagnosticId())); return 0; }
				nativeCaptureTickets[index]=0;
				if(client.captureTicket==wParam)ResetNativePointer(hwnd,index);
				releasingPageCapture=true;if(GetCapture()==hwnd)ReleaseCapture();releasingPageCapture=false;return 0;
			}
			if(message==WM_CAPTURECHANGED){nativeCaptureTickets[index]=0;if(releasingPageCapture)return 0;}
			// 笔按钮震动：与主栏相同，在 HandlePointer 之前被动旁观本窗 Pointer 生成/失效凭据；不消费消息、不改返回值与后续处理。
			PageHaptics::ObservePenHapticPointer(client.hapticMutex,client.hapticTokens,message,wParam,"page");
			// 阶段1探针（INKEYS_POINTER_PROBE=1）：接触阶段 Pointer 不交 DefWindowProc；默认关闭。
			if(!dispatchedPointer&&UiDiag::Probe::Swallow(SurfaceName(index),hwnd,message,wParam))return 0;
			// 手指/笔接触直接由 Pointer 进入业务（PointerMode）；返回 0 使系统不再派生 WM_TOUCH/兼容 Mouse。
			if(!dispatchedPointer&&PointerInput::Touch::HandlePointer(hwnd,message,wParam))return 0;
			if (!dispatchedPointer && Inkeys::Message::IsPointerGeneratedMouseMessage(
					message, GetMessageExtraInfo())) { if(UiDiag::Enabled()) { UiDiag::ErrorScope diagnosticError; UiDiag::Log(SurfaceName(index),hwnd,"filter","pointer_promoted_mouse",message,nullptr,"extra=0x%llx",static_cast<unsigned long long>(GetMessageExtraInfo())); } return 0; }
			if (message == WM_TABLET_QUERYSYSTEMGESTURESTATUS)
				return static_cast<LRESULT>(PageControlTabletGestureStatusFlags);
			PointerInput::Sample normalizedMouseSample;
			std::optional<PointerDispatchScope> normalizedMouseScope;
			if (message == PointerWakeMessage)
			{
				DrainPointerMouse(hwnd, index);
				return 0;
			}
			if (message == PointerCancelMessage)
			{
				if(wParam!=0&&client.nextSerial!=wParam)return 0;
				message = WM_CANCELMODE;
			}
			if (message == WM_TIMER && wParam == PointerTimer)
			{
				// 仅按住期间轮询桌面有效性并补 drain，处理安全桌面和通知投递失败。
				if (!PointerInput::CheckInputDesktop())
				{
					// 桌面失效是凭据级失效：先 Hard 撤销本窗全部凭据（含已激活），再走取消（E3，design §10.6）。
					{std::lock_guard lock(client.hapticMutex);client.hapticTokens.Invalidate();}
					if(client.haptic)client.haptic->RevokeHard();
					(void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
					return 0;
				}
				DrainPointerMouse(hwnd, index);
				const bool cancel=client.session.Active()&&!NativePointerCurrent(index);
				if(cancel)UiDiag::Log(SurfaceName(index),hwnd,"timer_cancel","native_semantic_or_workspace_invalid",message,&client.session.Latest(),"session=%p semantic=%llu",&client.session,static_cast<unsigned long long>(client.semanticRevision));
				if (cancel) (void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
				else if (!client.session.Active())
					KillTimer(hwnd, PointerTimer);
				return 0;
			}
			if (!dispatchedPointer && !client.draining
				&& message != WM_CANCELMODE && message != WM_DESTROY
				&& message != WM_CAPTURECHANGED
				&& !(message == WM_SHOWWINDOW && !wParam)
				&& client.session.Active())
				DrainPointerMouse(hwnd, index);
			if (message == WM_SHOWWINDOW && !wParam)
				(void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
			if (message == WM_DESTROY)
			{
				(void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
				client.mouse.SetWakeWindow(nullptr, 0);
			}
			if (message == WM_LBUTTONDOWN && !dispatchedPointer)
			{
				// 原消息立即建立按压；Raw 注册与配对结果不能阻断点击或长按。
				auto down = NativePointerSample(hwnd, message, wParam, lParam);
				if (client.session.Active())
				{
					if (client.session.Latest().source != PointerInput::Source::Mouse
						|| static_cast<LONG>(down.messageTime
							- client.session.Latest().messageTime) < 0) return 0;
					// 无捕获时旧 Up 可能落在窗外；下一次真实 Down 取消旧按压再重新命中。
					(void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
				}
				for (std::size_t other = 0; other < pointerClients.size(); ++other)
				{
					if (other == index) continue;
					const HWND otherWindow = Inkeys::Window::GetService().Handle(Roles[other]);
					DrainPointerMouse(otherWindow, other);
					if (!pointerClients[other].session.Active()) continue;
					if (pointerClients[other].session.Latest().source
						!= PointerInput::Source::Mouse) return 0;
					(void)PageControlWindowProc(otherWindow, WM_CANCELMODE, 0, 0);
				}
				down.generation = ++client.mouseGeneration;
				PointerDispatchScope scope(down);
				(void)PageControlWindowProc(hwnd, message, wParam, 0);
				return 0;
			}
			if (!dispatchedPointer
				&& (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)
				&& client.session.Active())
			{
				if (client.session.Latest().source != PointerInput::Source::Mouse) return 0;
				if (message == WM_MOUSEMOVE && (wParam & MK_LBUTTON) == 0) return 0;
				auto sample = NativePointerSample(hwnd, message, wParam, lParam);
				sample.generation = client.session.Latest().generation;
				PointerDispatchScope scope(sample);
				(void)PageControlWindowProc(hwnd, message, wParam, 0);
				return 0;
			}

			if ((message == WM_MOUSEMOVE || message == WM_LBUTTONUP)
				&& dispatchedPointer)
			{
				const bool invalid=client.session.Active()&&!NativePointerCurrent(index);
				if (invalid)
				{
					UiDiag::Log(SurfaceName(index),hwnd,"session","native_semantic_or_workspace_invalid",message,dispatchedPointer,"semantic=%llu",static_cast<unsigned long long>(client.semanticRevision));
					(void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
					return 0;
				}
				if (dispatchedPointer->source == PointerInput::Source::Mouse
					&& !dispatchedMouseAccepted)
				{
					if(client.dragCandidate&&HasExceededPptDragThreshold(client.dragStartScreen,dispatchedPointer->screen,
						GetSystemMetrics(SM_CXDRAG),GetSystemMetrics(SM_CYDRAG)))
						(void)client.mouseGesture.BeginDrag();
					if (!client.mouseGesture.AcceptNative(*dispatchedPointer))
					{
						if (client.mouseGesture.SourceReplaced())
							(void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
						return 0;
					}
					if (client.mouseGesture.Latest().kind == PointerInput::Kind::Cancel)
					{
						(void)PageControlWindowProc(hwnd, WM_CANCELMODE, 0, 0);
						return 0;
					}
					// 后续末段位移与命中使用归一化终态，不能再读取迟到消息的旧位置。
					normalizedMouseSample = client.mouseGesture.Latest();
					normalizedMouseScope.emplace(normalizedMouseSample, true);
				}
				// 来源校验先于入队；worker 统一采用合法 Up 的末段屏幕坐标。
				if (!client.session.Accept(*dispatchedPointer)) { UiDiag::Log(SurfaceName(index),hwnd,"session","source_generation_contact_rejected",message,dispatchedPointer,"session=%p active=%d active_source=%s active_generation=%llu active_device=0x%llx active_contact=%lu",&client.session,client.session.Active(),UiDiag::SourceName(client.session.Latest().source),static_cast<unsigned long long>(client.session.Latest().generation),static_cast<unsigned long long>(client.session.Latest().device),client.session.Latest().contact); return 0; }
			}
			else if (message == WM_LBUTTONUP) { UiDiag::Log(SurfaceName(index),hwnd,"session","up_without_normalized_session",message,nullptr,"active=%d channel=0x%llx",client.session.Active(),static_cast<unsigned long long>(client.mouse.DiagnosticId())); return 0; }
			if (message == WM_CAPTURECHANGED && client.session.Active()
				&& client.session.Latest().source == PointerInput::Source::Mouse
				&& client.rawTracking && client.mouseGesture.Dragging())
				return 0; // 实际拖动允许 Raw 延续；普通按压仍沿用捕获丢失取消。

			if (message == WM_TOUCH) return PointerInput::Touch::HandleMessage(hwnd,wParam,lParam);

			if(message==WM_NCHITTEST){
				RECT window{};GetWindowRect(hwnd,&window);
				const auto [input,sample]=CaptureInputSnapshot(index,{GET_X_LPARAM(lParam)-window.left,GET_Y_LPARAM(lParam)-window.top});
				if(!input.visible)return HTTRANSPARENT;
				if(PointerInput::Touch::QueryActive()&&sample.background&&!input.nativePending)return HTCLIENT;
				return ShouldAcceptPageControlClientHit(input.mode,sample.background,sample.hit!=0,input.locked||input.nativePending)?HTCLIENT:HTTRANSPARENT;
			}
			if(message==WM_MOUSEWHEEL){
				const auto input=InputSnapshot(index);
				if(input.visible&&!input.locked&&!input.nativePending&&ResolveWorkspaceInputPolicy(input.mode).wheel){
					// 控件上的滚轮属于控件交互：登记控件翻页并恢复该控件，不触发外部翻页淡化。
					const auto now=std::chrono::steady_clock::now();
					lastControlNavigation.store(now.time_since_epoch().count(),std::memory_order_release);
					MarkIdleActivity(index,now);
					// 在 HWND producer 固定 token/代次，排队期间切换会话只能丢弃旧输入。
					EnqueueLocalWheel(GET_WHEEL_DELTA_WPARAM(wParam));
					Inkeys::UI::UI3::WakeInteractionWorker();
				}
				return 0;
			}
			if(message==WM_MOUSEMOVE||message==WM_MOUSELEAVE||message==WM_LBUTTONDOWN||message==WM_LBUTTONUP
				||message==WM_CANCELMODE||message==WM_CAPTURECHANGED){
				const auto pointer=dispatchedPointer?*dispatchedPointer:NativePointerSample(hwnd,message,wParam,lParam);
				(void)ProcessNativePointer(hwnd,index,message,wParam,lParam,pointer,dispatchedPointer!=nullptr,client.touchRoute);
				return 0;
			}
			return DefWindowProcW(hwnd, message, wParam, lParam);
		}

	}


	struct WhiteboardPages::Impl
	{
		struct Side
		{
			// 图层块自己画调试框（ownsDebugOverlay）；Draw3 不提交保活像素。
			Scene scene{ Inkeys::UI::UI3::SurfacePresenterCaps{ false, true } };
			FrameTarget target{FrameTargetKind::ExternalContext};
			std::shared_ptr<const Bar::PageSurfaceHitLayout> candidate;
			std::uint64_t configured = 0, locale = 0;
			// 本批打开的管线计划（0 = 无）；光栅收尾（DrawEnded）或作废（Discard）后清零。
			std::uint64_t plannedRevision = 0;
			bool plannedPixels = false;
			bool compact = false;
			Side() { scene.BindFrameTarget(&target); }
		};
		struct LightingWake
		{
			std::atomic_uint64_t revision{0};
			std::function<void()> notify;
		};
		std::shared_ptr<LightingWake> lighting;
		Side sides[2];
		Whiteboard::PageStateTransaction pages;
		WhiteboardState state;
		DebugNavigationDelay delay;
		std::function<void()> deferredDirection;
		std::uint64_t revision = 1;
	};

	WhiteboardPages::WhiteboardPages() : impl_(std::make_unique<Impl>()) {}
	WhiteboardPages::~WhiteboardPages() = default;
	const WhiteboardState& WhiteboardPages::State() const { return impl_->state; }
	std::uint64_t WhiteboardPages::Revision() const
	{
		return impl_->revision + (impl_->lighting ? impl_->lighting->revision.load() : 0);
	}
	void WhiteboardPages::SetWake(std::function<void()> wake)
	{
		impl_->lighting = std::make_shared<Impl::LightingWake>();
		impl_->lighting->notify = std::move(wake);
		const std::weak_ptr<Impl::LightingWake> token = impl_->lighting;
		for (auto& item : impl_->sides) item.scene.SetHooks({{}, [token]{
			if (auto live = token.lock()) { ++live->revision; live->notify(); }
		}});
	}

	void WhiteboardPages::Update(int current, int total, bool switching, std::uint32_t rgb,
		int pattern, bool unsaved, std::uint64_t generation)
	{
		const auto page = impl_->pages.Publish(current, total, switching);
		const auto next = ResolveHostedPageSnapshot(impl_->state, page, rgb, pattern, unsaved, generation);
		if (!AreWhiteboardStatesEquivalent(impl_->state, next))
		{
			impl_->state = next;
			if (impl_->delay.Pending() && !impl_->delay.Matches({}, next))
			{
				impl_->delay = {};
				impl_->deferredDirection = {};
			}
			++impl_->revision;
		}
	}

	RECT WhiteboardPages::Prepare(unsigned side, RECT body, float scale, BarSizeMode sizeMode, Time now, POINT clientOrigin, bool settleAnimations)
	{
		if (impl_->delay.Pending() && now >= impl_->delay.deadline)
		{
			auto dispatch = std::move(impl_->deferredDirection);
			impl_->delay = {};
			++impl_->revision;
			if (dispatch) dispatch();
		}
		auto& item = impl_->sides[side];
		const auto locale = I18n::revision();
		const bool compact = sizeMode == BarSizeMode::Compact;
		if (item.configured != impl_->revision || item.locale != locale || item.compact != compact)
		{
			auto view = State();
			if (impl_->delay.Pending())
			{
				view.switching = true;
				view.previousInteractive = view.pageInteractive = view.nextInteractive = false;
			}
			auto content = BuildPageContent(side, WorkspaceMode::WhiteboardExpanded, {}, view, sizeMode);
			if (!item.scene.ConfigurePagination(content, 0))
				return {};
			item.configured = impl_->revision;
			item.locale = locale;
			item.compact = compact;
		}
		// 共享光源和命中使用屏幕坐标；层树中的块始终是白板客户坐标。
		OffsetRect(&body, clientOrigin.x, clientOrigin.y);
		if (!item.scene.SetBounds(body, scale)) return {};
		item.scene.SetSharedLightingDomain(Inkeys::UI::UI3::LightingDomain::Whiteboard);
		item.scene.SetSharedLightingSubscribed(static_cast<bool>(impl_->lighting));
		item.scene.SetFontTargetScale(scale);
		item.scene.SetLoadingIndicatorVisible(true);
		(void)item.scene.Advance(now, settleAnimations);
		RECT presentation = item.scene.PresentationBounds();
		OffsetRect(&presentation, -clientOrigin.x, -clientOrigin.y);
		return presentation;
	}

	HRESULT WhiteboardPages::Draw(unsigned side, ID2D1DeviceContext* dc,
		std::uint64_t generation, Time now, bool settleAnimations)
	{
		auto& item = impl_->sides[side];
		const RECT bounds = item.scene.PresentationBounds();
		const LONG width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
		item.scene.PrepareDeviceGeneration(generation);
		const HRESULT attached = item.target.AttachExternalContext(dc, generation, width, height);
		if (FAILED(attached)) return attached;
		item.target.BeginFrame(dc, D2D1::RectF(0, 0, static_cast<float>(width), static_cast<float>(height)));
		auto rendered = item.scene.Render(dc, now, settleAnimations);
		item.target.FinishDrawCommands(dc);
		if (!rendered.rendered) return E_FAIL;
		item.candidate = item.scene.FreezeHitLayout();
		return S_OK;
	}

	RECT WhiteboardPages::VisitLabelsForTest(unsigned side, const std::function<void(const std::wstring&, RECT)>& visit) const
	{
		impl_->sides[side].scene.VisitLabelsForTest(visit);
		return impl_->sides[side].scene.LogicalBounds();
	}

	void WhiteboardPages::DrawEnded(unsigned side, HRESULT result)
	{
		auto& item = impl_->sides[side];
		// S_FALSE：本批判定无需光栅，外部目标没有开始绘制。
		if (result != S_FALSE) item.target.NotifyExternalEndDraw(result);
		// 没有打开的计划（不出帧的批次、重复回调）不产生副作用。
		const auto revision = std::exchange(item.plannedRevision, 0);
		const bool pixels = std::exchange(item.plannedPixels, false);
		if (!revision) return;
		auto& frame = item.scene.Frame();
		// 按光栅确认（prestart §2.1）：光栅成功即受理；层表拒收由 Draw3 carry 与整层重建补画。
		// 有像素的计划却没有光栅（防御）与光栅失败同样拒收，下一次整块。
		if (FAILED(result) || (result == S_FALSE && pixels))
		{
			// §7.1：先向需求决策报告本次呈现失败（保留需求、置整块重试），再拒收修订。
			// 宿主不查询 CanAttemptPresent，不传帧序号，失败类别为 0：不进入按帧序号的退避门控。
			(void)static_cast<Inkeys::UI::UI3::SurfacePresentDecision&>(item.scene.PresentDecision())
				.CompleteAttempt(Inkeys::UI::UI3::SurfacePresentOutcome{ true, false });
			frame.Reject(revision);
			return;
		}
		// 先结束需求决策的这次尝试，再受理计划（顺序反过来出帧需求会被清掉）；空计划同样受理，推进登记表与末帧锁存。
		(void)static_cast<Inkeys::UI::UI3::SurfacePresentDecision&>(item.scene.PresentDecision())
			.CompleteAttempt(Inkeys::UI::UI3::SurfacePresentOutcome{ true, true });
		(void)frame.Accept(revision, {});
	}
	Inkeys::UI::UI3::SurfaceDamage WhiteboardPages::Plan(unsigned side, bool settleAnimations, bool debug, bool* finalFrame)
	{
		auto& item = impl_->sides[side];
		auto& scene = item.scene;
		auto& frame = scene.Frame();
		// 上一份计划未收尾（被取消的批次）：作废，迟到的受理按失败保留。
		if (item.plannedRevision) frame.Reject(item.plannedRevision);
		item.plannedRevision = 0;
		item.plannedPixels = false;
		// 定格帧整块；其余只报推进事实，分类只在管线里做（动画中无登记的变化由管线判定，不再自写整块）。
		if (settleAnimations) frame.RequireFull();
		const auto facts = scene.TakeFrameFacts(false, settleAnimations);
		const auto demand = frame.Classify({ facts.advanced, false, facts.lighting, false, facts.progressOnly, debug, false });
		// 本块末帧：定格帧、末帧锁存待呈现或本帧无活动（与主栏块同一派生）。
		if (finalFrame) *finalFrame = settleAnimations || demand.finalIdleFramePending || !demand.hasActiveRendering;
		if (!scene.PresentDecision().ShouldPresent()) return { RECT{}, false, 0 };
		const bool registryHasDamage = scene.BeginFramePlan(false);
		const RECT bounds = scene.PresentationBounds();
		const RECT extent{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
		const RECT business = frame.ResolveBusiness();
		const auto plan = frame.ResolvePresent({ business, extent, false, false, false, registryHasDamage, debug });
		Inkeys::UI::UI3::SurfaceDamage damage{ plan.present, scene.ResolvedFullDamage() || plan.fallback, plan.revision };
		item.plannedRevision = plan.revision;
		item.plannedPixels = !damage.Empty();
		return damage;
	}
	void WhiteboardPages::Accept(unsigned side)
	{
		auto& item = impl_->sides[side];
		if (!item.candidate) return;
		// 层表受理只提交命中与面板几何；像素已在 DrawEnded 按光栅确认。
		item.scene.AcceptBatchHitLayout(*item.candidate);
		item.candidate.reset();
	}
	std::uint64_t WhiteboardPages::AcceptedGeneration(unsigned side) const
	{
		return impl_->sides[side].scene.PresentedGeneration();
	}
	void WhiteboardPages::Withdraw(unsigned side)
	{
		Discard(side);
		impl_->sides[side].scene.WithdrawHitLayout();
		impl_->sides[side].scene.SetSharedLightingSubscribed(false);
		// 块被撤下：在途计划作废，再次出现的首帧整块（块的旧像素已不在屏上）。
		impl_->sides[side].scene.Frame().Retain();
		impl_->sides[side].scene.Frame().RequireFull();
		if (impl_->delay.Pending() && impl_->delay.surface == side)
		{
			impl_->delay = {};
			impl_->deferredDirection = {};
			++impl_->revision;
		}
	}

	static POINT PageLogicalPoint(const Scene& scene, POINT screen)
	{
		const POINT origin = scene.CommittedLogicalOrigin();
		return {screen.x - origin.x, screen.y - origin.y};
	}
	bool WhiteboardPages::HitTest(unsigned side, POINT screen) const
	{
		const auto& scene = impl_->sides[side].scene;
		const auto point = PageLogicalPoint(scene, screen);
		return scene.HitTest(point) || scene.HitTestBackground(point);
	}
	std::function<bool(POINT)> WhiteboardPages::NavigationHit(unsigned side) const
	{
		return impl_->sides[side].scene.CommittedScreenHit();
	}
	bool WhiteboardPages::ButtonPoint(unsigned side, unsigned id, POINT& screen) const
	{
		return impl_->sides[side].scene.CommittedButtonPoint(id,screen);
	}
	void WhiteboardPages::PointerDown(unsigned side, POINT screen)
	{
		auto& scene = impl_->sides[side].scene;
		(void)scene.PointerDown(PageLogicalPoint(scene, screen));
	}
	void WhiteboardPages::PointerMove(unsigned side, POINT screen)
	{
		auto& scene = impl_->sides[side].scene;
		(void)scene.PointerMove(PageLogicalPoint(scene, screen));
	}
	void WhiteboardPages::PointerUp(unsigned side, POINT screen, const WhiteboardCallbacks& callbacks,
		std::uint64_t generation, int currentPage)
	{
		auto& scene = impl_->sides[side].scene;
		const auto click = scene.PointerUp(PageLogicalPoint(scene, screen)).clicked;
		if (click) Invoke(side, click, callbacks, generation, currentPage);
	}
	void WhiteboardPages::PointerCancel(unsigned side) { (void)impl_->sides[side].scene.CancelPointer(); }
	void WhiteboardPages::PointerLeave(unsigned side) { (void)impl_->sides[side].scene.PointerLeave(); }

	void WhiteboardPages::Discard(unsigned side)
	{
		auto& item = impl_->sides[side];
		item.candidate.reset();
		// 光栅前取消、层表拒收或准备失败：打开的计划按失败收尾（过期修订的拒收被管线忽略）。
		if (const auto revision = std::exchange(item.plannedRevision, 0)) item.scene.Frame().Reject(revision);
		item.plannedPixels = false;
	}
	void WhiteboardPages::OpenMenu()
	{
		if (!impl_->state.active || impl_->state.switching || impl_->state.menu) return;
		impl_->state.menu = ResolveHostedPageMenu(0, MoreWidget, 0);
		++impl_->revision;
	}
	void WhiteboardPages::DismissMenu()
	{
		if (!impl_->state.menu) return;
		// 收起时作废已按下的主题/菜单项，即使旧命中仍在等待新批次受理。
		PointerCancel(0);
		impl_->state.menu = 0;
		++impl_->revision;
	}

	void WhiteboardPages::ReleaseDeviceResources()
	{
		for (auto& item : impl_->sides)
		{
			item.candidate.reset();
			// 设备重置：在途计划作废（场景随后整块）。
			item.plannedRevision = 0;
			item.plannedPixels = false;
			item.scene.Frame().Retain();
			item.scene.ReleaseDeviceResources();
		}
	}
	WhiteboardPages::Time WhiteboardPages::NextDue(unsigned side, Time now, bool settleAnimations) const
	{
		auto& scene = impl_->sides[side].scene;
		// 管线仍有出帧需求（整块重试、开帧后提出的整块、末帧）时立即申请批次。
		// 本块末帧锁存尚未受理（最后一拍活动帧受理后锁存复位、需求已清）：末帧只在下一次 Classify 判定，
		// 必须再申请一个批次（通常为空计划 S_FALSE）让本块受理自己的末帧（Q-D3/Q-D4）；受理后锁存已呈现，回到无期限。
		if (scene.PresentDecision().ShouldPresent() || !scene.Frame().debug.sleepLatch.IsPresented()) return now;
		return scene.AnimationActive() || scene.LoadingIndicatorAnimationActive(settleAnimations) ? now : BusinessDeadline(side);
	}

	WhiteboardPages::Time WhiteboardPages::BusinessDeadline(unsigned side) const
	{
		return (std::min)(impl_->sides[side].scene.LoadingIndicatorDeadline(),
			impl_->delay.Pending() ? impl_->delay.deadline : Time::max());
	}

	void WhiteboardPages::Invoke(unsigned side, std::uint32_t button, const WhiteboardCallbacks& callbacks)
	{
		Invoke(side, button, callbacks, State().generation, State().currentPage);
	}
	void WhiteboardPages::Invoke(unsigned side, std::uint32_t button, const WhiteboardCallbacks& callbacks,
		std::uint64_t generation, int currentPage)
	{
		auto& state = impl_->state;
		if (!state.active || state.switching || state.generation != generation || state.currentPage != currentPage) return;
		if (button == PreviousWidget || button == NextWidget)
		{
			auto& callback = button == NextWidget ? callbacks.nextPage : callbacks.previousPage;
			const bool enabled = button == NextWidget ? state.nextInteractive : state.previousInteractive;
			if (enabled && callback && !impl_->delay.Pending())
			{
				if (callbacks.cancelMenu) callbacks.cancelMenu();
				DismissMenu();
				if (Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations)
				{
					impl_->delay = {std::chrono::steady_clock::now() + std::chrono::seconds(10),
						side, button == NextWidget, true, state.generation, 0, state.currentPage};
					impl_->deferredDirection = callback;
					++impl_->revision;
				}
				else callback();
			}
			return;
		}
		if (side != 0) return;
		if (button == MoreWidget && !state.menu)
		{
			if (callbacks.requestMenu) callbacks.requestMenu();
			else OpenMenu();
			return;
		}
		if (button == MoreWidget || (button == 8 && state.menu))
		{
			if (button == MoreWidget && callbacks.cancelMenu) callbacks.cancelMenu();
			state.menu = ResolveHostedPageMenu(side, button, state.menu);
			++impl_->revision;
		}
		else if (state.menu && (button == 6 || button == 7))
		{
			if (callbacks.cancelMenu) callbacks.cancelMenu();
			state.menu = ResolveHostedPageMenu(side, button, state.menu);
			++impl_->revision;
			if (button == 6) NotifyWhiteboardWindowCloseRequested();
			else NotifyWhiteboardWindowViewRequested(true);
		}
		else if (state.menu == 2 && button >= 9 && button <= 17 && callbacks.changeTheme)
		{
			const auto rgb = button < 15 ? WhiteboardVisual::ThemeColors[button - 9] : state.backgroundRgb;
			const int pattern = button < 15 ? state.pattern : static_cast<int>(button - 15);
			callbacks.changeTheme(rgb, pattern, state.generation, state.currentPage);
		}
	}

	namespace
	{
		struct WhiteboardPluginItem { const char* list; const char* key; std::uint32_t button; };
		constexpr std::array<WhiteboardPluginItem, 15> WhiteboardPluginItems{{
			{ "pager.whiteboard", "Previous", PreviousWidget }, { "pager.whiteboard", "Next", NextWidget }, { "pager.whiteboard", "More", MoreWidget },
			{ "pager.whiteboard.menu", "Close", 6 }, { "pager.whiteboard.menu", "Minimize", 7 }, { "pager.whiteboard.menu", "Background", 8 },
			{ "pager.whiteboard.background", "Color1", 9 }, { "pager.whiteboard.background", "Color2", 10 }, { "pager.whiteboard.background", "Color3", 11 },
			{ "pager.whiteboard.background", "Color4", 12 }, { "pager.whiteboard.background", "Color5", 13 }, { "pager.whiteboard.background", "Color6", 14 },
			{ "pager.whiteboard.background", "Pattern1", 15 }, { "pager.whiteboard.background", "Pattern2", 16 }, { "pager.whiteboard.background", "Pattern3", 17 },
		}};
	}

	Inkeys::Plugin::UiElementSet WhiteboardPages::PluginElements(bool usable) const
	{
		using namespace Inkeys::Plugin;
		UiElementSet set;
		const auto& state = impl_->state;
		if (!state.active) return set;
		usable = usable && !state.switching && !impl_->delay.Pending();
		if (state.menu) set.openPanels |= UiPanelWhiteboardMenu;
		for (const auto& entry : WhiteboardPluginItems)
		{
			bool visible = true, enabled = usable, selected = false;
			switch (entry.button)
			{
			case PreviousWidget: enabled &= state.previousInteractive; break;
			case NextWidget: enabled &= state.nextInteractive; break;
			case MoreWidget: selected = state.menu != 0; break;
			case 6: case 7: visible = state.menu != 0; break;
			// “背景”只用来展开下一层，要求菜单已经展开；具体的颜色与纹理可以直接选。
			case 8: visible = state.menu != 0; enabled &= visible; selected = state.menu == 2; break;
			default:
				visible = state.menu == 2;
				selected = entry.button < 15 ? state.backgroundRgb == WhiteboardVisual::ThemeColors[entry.button - 9]
					: state.pattern == static_cast<int>(entry.button - 15);
				break;
			}
			UiElement element;
			element.list = entry.list;
			element.id = element.list + "/" + entry.key;
			element.flags = UiElementFixed | (visible ? UiElementVisible : 0) | (enabled ? UiElementEnabled : 0) | (selected ? UiElementSelected : 0);
			set.elements.push_back(std::move(element));
		}
		return set;
	}

	bool WhiteboardPages::InvokePlugin(std::string_view id, const WhiteboardCallbacks& callbacks)
	{
		const auto& state = impl_->state;
		for (const auto& entry : WhiteboardPluginItems)
		{
			if (id != std::string(entry.list) + "/" + entry.key) continue;
			// 菜单里的项目不要求菜单先展开，其余与指针按下走同一个入口。
			if (entry.button == 6) NotifyWhiteboardWindowCloseRequested();
			else if (entry.button == 7) NotifyWhiteboardWindowViewRequested(true);
			else if (entry.button >= 9)
			{
				if (!callbacks.changeTheme) return false;
				const bool color = entry.button < 15;
				callbacks.changeTheme(color ? WhiteboardVisual::ThemeColors[entry.button - 9] : state.backgroundRgb,
					color ? state.pattern : static_cast<int>(entry.button - 15), state.generation, state.currentPage);
			}
			else Invoke(0, entry.button, callbacks);
			return true;
		}
		return false;
	}

	void RegisterNativeTouchInput(std::size_t index,HWND hwnd)
	{
		if(index>=pointerClients.size())return;
		auto& client=pointerClients[index];
		(void)PointerInput::Touch::RegisterTarget(index+1,hwnd,client.touchContext,{ProbeTouch,DeliverTouch,CancelTouch},&client);
	}

	std::function<FrameResult(const FrameContext&)> CreatePageControlOffscreenRenderCallback(
		unsigned index,std::function<OffscreenSnapshot()> provider,RECT logicalBounds,float scale,
		std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)> sink,HWND inputIdentity)
	{
		struct Fixture
		{
			SurfaceState surface;
			OffscreenSnapshot last;
			bool configured=false;
			HWND identity=nullptr;
		};
		const auto destroy=[](Fixture* fixture){
			if(fixture->identity){
				Inkeys::UI::UI3::UnregisterInteractionSurface(fixture->identity);
				if(!Inkeys::UI::UI3::DrainInteractionSurfaceCallbacks()){
					// 即便调用方在共享 worker 释放最后引用，也要等当前 callback 返回后再销毁。
					// 按 WINAPI 回调类型转换，避免一元 + 在 Win32 下固定为 __cdecl。
					if(!QueueUserWorkItem([](void* context)->DWORD{
						if(Inkeys::UI::UI3::DrainInteractionSurfaceCallbacks())delete static_cast<Fixture*>(context);
						return 0;},fixture,WT_EXECUTEDEFAULT))OutputDebugStringA("[PageControlUI3] deferred fixture cleanup could not be queued\n");
					return;
				}
			}
			delete fixture;
		};
		auto fixture=std::shared_ptr<Fixture>(new Fixture,destroy);fixture->identity=inputIdentity;
		if(inputIdentity){
			Inkeys::UI::UI3::RegisterInteractionSurface(inputIdentity,1,+[](const Inkeys::UI::UI3::SurfaceInputEvent& event,void* context){
				auto& scene=static_cast<Fixture*>(context)->surface.scene;
				using Kind=Inkeys::UI::Bar::BarSurfacePointerEventKind;
				Kind kind;switch(event.message){
				case WM_MOUSEMOVE:kind=Kind::Move;break;case WM_LBUTTONDOWN:kind=Kind::Down;break;
				case WM_LBUTTONUP:kind=Kind::Up;break;case WM_MOUSELEAVE:kind=Kind::Leave;break;
				case WM_CANCELMODE:case WM_CAPTURECHANGED:kind=Kind::Cancel;break;default:return;
				}
				// 无 HWND 提交端约定 screenPoint 是呈现位图内坐标，仍读取最近成功的真实命中帧。
				const auto sample=scene.SamplePointer(event.screenPoint);(void)scene.ApplyPointer(kind,sample.hit,event.screenPoint);
			},nullptr,+[](const Inkeys::UI::UI3::SurfaceInputEvent&,void* context){(void)static_cast<Fixture*>(context)->surface.scene.CancelPointer();},fixture.get(),false);
		}
		return [fixture,index,provider=std::move(provider),logicalBounds,scale,sink=std::move(sink)](const FrameContext& frame) mutable
		{
			if(index>=4||!provider||!sink)return FrameResult::Idle;
			const auto snapshot=provider();
			const auto mode=ResolveWorkspaceMode(SurfaceFor(index),snapshot.ppt,snapshot.whiteboard);
			if(mode==WorkspaceMode::Hidden){fixture->surface.scene.SetLoadingIndicatorVisible(false);fixture->surface.scene.SuspendForIdle(frame.frameTime);return FrameResult::Idle;}
			auto& state=fixture->surface;
			if(!fixture->configured||!ArePptStatesEquivalent(fixture->last.ppt,snapshot.ppt)
				||!AreWhiteboardStatesEquivalent(fixture->last.whiteboard,snapshot.whiteboard)){
				const bool modeChanged=fixture->configured&&state.configuredMode!=mode;
				state.scene.ConfigurePagination(BuildPageContent(index,mode,snapshot.ppt,snapshot.whiteboard),modeChanged?LayoutTransitionDurationSeconds():0);
				state.configuredMode=mode;state.bounds.scale=scale;
				state.scene.SetBounds(logicalBounds,scale);state.scene.SetOpacity(1,0);state.scene.SetSharedLightingSubscribed(true);
				if(!state.scene.IsInvalidated())state.forceFullPresentation=true;
				fixture->last=snapshot;fixture->configured=true;
			}
			state.scene.SetLoadingIndicatorVisible(mode!=WorkspaceMode::Hidden);
			(void)state.scene.Advance(frame.frameTime);
			const RECT presentation=state.scene.PresentationBounds();
			const SIZE size{presentation.right-presentation.left,presentation.bottom-presentation.top};
			const SIZE capacity{(std::max)(state.backingCapacity.cx,size.cx),(std::max)(state.backingCapacity.cy,size.cy)};
			state.backingCapacity=capacity;
			// 与生产同一帧路径：出帧判定、整窗替换、受理与重试都在 PresentPageFrame，这里只替换提交端（sink）。
			const auto result=PresentPageFrame(index,state,nullptr,frame,presentation,capacity,false,false,
				state.scene.AnimationActive()||state.scene.LoadingIndicatorAnimationActive(),&sink);
			if(result.status!=PresentStatus::Success){state.forceFullPresentation=true;
				return result.status==PresentStatus::DeviceLost?FrameResult::DeviceLost:FrameResult::Retry;}
			// 离屏没有窗口回执：本帧提交了像素即确认命中（像素已由管线受理）。
			if(result.pixelsSubmitted)state.scene.CommitPresented(!snapshot.whiteboard.switching);
			if(!result.continueRendering)state.scene.SuspendForIdle(frame.frameTime);
			return result.continueRendering?FrameResult::Continue:FrameResult::Idle;
		};
	}


	static bool TestHostedPagePixels(bool hardware)
	{
		using namespace Inkeys::Drawing::Draw3;
		GraphicsDeviceResources product, reference;
		if (!InitializeGraphicsDevice(product, hardware, false) || !product.d2dContext)
		{
			std::fprintf(stderr, "[HostedPages] %s unavailable\n", hardware ? "hardware" : "WARP");
			return !hardware;
		}
		if (!InitializeGraphicsDevice(reference, hardware, false) || !reference.d2dDevice) return false;
		DXGI_ADAPTER_DESC productAdapter{}, referenceAdapter{};
		if (FAILED(product.adapter->GetDesc(&productAdapter)) || FAILED(reference.adapter->GetDesc(&referenceAdapter))
			|| productAdapter.AdapterLuid.HighPart != referenceAdapter.AdapterLuid.HighPart
			|| productAdapter.AdapterLuid.LowPart != referenceAdapter.AdapterLuid.LowPart) return false;
		RenderPipeline::DeviceEpoch epoch;
		epoch.d2dDevice = reference.d2dDevice;
		epoch.generation = reference.d2dGeneration;

		const auto readPixels = [](ID2D1DeviceContext* dc, ID2D1Bitmap1* source, D2D1_RECT_U area)
		{
			std::vector<BYTE> pixels;
			ComPtr<ID2D1Bitmap1> cpu;
			const auto size = D2D1::SizeU(area.right - area.left, area.bottom - area.top);
			const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
				D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
			if (FAILED(dc->CreateBitmap(size, nullptr, 0, &props, &cpu))
				|| FAILED(cpu->CopyFromBitmap(nullptr, source, &area))) return pixels;
			D2D1_MAPPED_RECT map{};
			if (FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ, &map))) return pixels;
			for (UINT y = 0; y < size.height; ++y)
				pixels.insert(pixels.end(), map.bits + y*map.pitch, map.bits + y*map.pitch + size.width*4);
			cpu->Unmap();
			return pixels;
		};
		for (unsigned side = 0; side < 2; ++side)
		for (int menu = 0; menu <= (side ? 0 : 2); ++menu)
		{
			WhiteboardPages pages;
			pages.Update(2, 4, false, 0x123B32, 1, true, 7);
			if (menu) pages.Invoke(0, MoreWidget, {});
			if (menu == 2) pages.Invoke(0, 8, {});
			HostedScene expected;
			const RECT body{100, 500, side ? 330 : 405, 580};
			if (!expected.ConfigurePagination(BuildPageContent(side, WorkspaceMode::WhiteboardExpanded, {}, pages.State()))
				|| !expected.SetBounds(body, 1)) return false;
			expected.SetFontTargetScale(1);
			expected.SetLoadingIndicatorVisible(true);
			const auto origin = std::chrono::steady_clock::now();
			auto now = origin;
			RECT bounds{};
			for (int frame = 0; frame <= 60; ++frame)
			{
				now = origin + std::chrono::milliseconds(frame * 20);
				bounds = pages.Prepare(side, body, 1, Bar::AppliedSizeMode(), now);
				(void)expected.Advance(now);
			}
			auto referenceBounds = expected.PresentationBounds();
			if (IsRectEmpty(&bounds) || !EqualRect(&bounds, &referenceBounds)) return false;
			const UINT w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
			if (FAILED(expected.EnsureDeviceResources(epoch, w, h))) return false;
			auto* ref = expected.DeviceContext();
			auto clip = D2D1::RectF(0, 0, static_cast<float>(w), static_cast<float>(h));
			expected.Target().BeginFrame(ref, clip);
			(void)expected.Render(ref, now);
			expected.Target().FinishDrawCommands(ref);
			if (FAILED(expected.Target().EndFrame(ref))) return false;
			ComPtr<ID2D1Image> image;
			ComPtr<ID2D1Bitmap1> bitmap;
			ref->GetTarget(&image);
			if (!image || FAILED(image.As(&bitmap))) return false;
			const auto baseline = readPixels(ref, bitmap.Get(), {0,0,w,h});

			auto* dc = product.d2dContext.Get();
			const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
				D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
			ComPtr<ID2D1Bitmap1> atlas;
			if (FAILED(dc->CreateBitmap(D2D1::SizeU(w+11, h+7), nullptr, 0, &props, &atlas))) return false;
			dc->SetTarget(atlas.Get());
			dc->SetDpi(96, 96);
			dc->SetTransform(D2D1::Matrix3x2F::Translation(11.f, 7.f));
			const auto draw = [&]
			{
				dc->BeginDraw();
				dc->Clear(D2D1::ColorF(0, 0.f));
				const auto result = pages.Draw(side, dc, product.d2dGeneration, now);
				const auto ended = dc->EndDraw();
				pages.DrawEnded(side, ended);
				return SUCCEEDED(result) && SUCCEEDED(ended);
			};
			if (!draw() || pages.AcceptedGeneration(side)) return false;
			const auto actual = readPixels(dc, atlas.Get(), {11,7,w+11,h+7});
			// 模拟提交失败：候选作废后下一轮重新绘制才可发布。
			pages.Discard(side);
			pages.Accept(side);
			if (pages.AcceptedGeneration(side) || !draw()) return false;
			pages.Accept(side);
			if (!pages.AcceptedGeneration(side)) return false;
			dc->SetTarget(nullptr);
			if (actual.empty() || actual.size() != baseline.size()) return false;
			unsigned maximum = 0, opaque = 0;
			for (size_t i = 0; i < actual.size(); ++i)
			{
				maximum = (std::max)(maximum, static_cast<unsigned>(std::abs(int(actual[i])-int(baseline[i]))));
				if ((i % 4) == 3 && actual[i]) ++opaque;
			}
			std::fprintf(stderr, "[HostedPages] %s side=%u menu=%d maxChannelDelta=%u visiblePixels=%u\n",
				hardware ? "hardware" : "WARP", side, menu, maximum, opaque);
			// 同适配器、独立设备的相同 BGRA8 几何，允许最后一次颜色量化相差一档。
			if (!opaque || maximum > 1) return false;
			if (!side)
			{
				// 只用拒收重试后已受理的命中，覆盖拖出取消、菜单待开、主题内跳转与按住时让位。
				WhiteboardCallbacks actions;
				unsigned requests = 0, changes = 0;
				actions.requestMenu = [&] { ++requests; };
				actions.changeTheme = [&](std::uint32_t, int, std::uint64_t, int) { ++changes; };
				POINT point{};
				if (!pages.ButtonPoint(0, menu == 2 ? 9 : menu == 1 ? 8 : MoreWidget, point)) return false;
				pages.PointerDown(0, point);
				pages.PointerMove(0, {-3000, -3000});
				pages.PointerUp(0, {-3000, -3000}, actions, 7, 2);
				if (requests || changes || pages.State().menu != menu) return false;
				pages.PointerDown(0, point);
				if (menu == 2) pages.DismissMenu();
				pages.PointerUp(0, point, actions, 7, 2);
				if (changes || requests != (menu == 0 ? 1u : 0u) || pages.State().menu != (menu == 1 ? 2 : 0)) return false;
				if (!menu)
				{
					pages.OpenMenu();
					if (pages.State().menu != 1) return false;
					pages.Update(3, 4, false, 0x123B32, 1, true, 8);
					if (pages.State().menu) return false;
				}
			}
		}
		return true;
	}

	int RunOffscreenTests()
	{
		// 本函数内独立构造的场景都由测试自持帧目标；SurfaceState 仍使用自己的宿主帧目标。
		using Scene=HostedScene;
		int failures=0;
		const auto Check=[&](bool valid,const char* why, std::source_location where = std::source_location::current()){ (void)Inkeys::Testing::Record(valid, why, where); if(!valid){++failures;std::fprintf(stderr,"[PageControlUI3] FAIL %s\n",why);}};
		// 从 Draw3 的真实状态组合投影，避免只手填 pagePreparing 而漏掉恢复门禁。
		const auto projectPreparation=[](const PptState& frame,bool retrying=false){
			using namespace Inkeys::Drawing::Draw3;
			Bridge::ProductState desired;
			desired.workspace=Bridge::Workspace::Presentation;
			auto target=std::make_shared<Bridge::PresentationTarget>();
			target->sessionRevision=frame.layout.session;target->targetRevision=9;
			target->totalPages=frame.totalPage;
			target->pageKind=IsPptEndPage(frame)?Bridge::PresentationPageKind::EndScreen:Bridge::PresentationPageKind::Slide;
			if(frame.currentPage>0)target->pageIndex=frame.currentPage;
			desired.presentationTarget=target;
			auto recovery=ProjectCanvasRecovery(nullptr,desired,false);
			recovery.revision=1;
			recovery.status=retrying?CanvasRecoveryStatus::Retrying:CanvasRecoveryStatus::Recovering;
			recovery.reason=retrying?CanvasRecoveryReason::CurrentLoadIoError:CanvasRecoveryReason::None;
			return PptRecovery::Project(recovery,desired,frame.layout.session,false,false);
		};
		// 场景级用例与生产 PresentPageFrame 同序走表面帧管线（分类 → 开帧 → 解析 → 提交成功后受理），只省去 ULW 提交。
		struct PagePlan{std::uint64_t revision=0;RECT present{};};
		const auto openPagePlan=[](Scene& scene){
			auto& frame=scene.Frame();const auto facts=scene.TakeFrameFacts(false);
			(void)frame.Classify({facts.advanced,false,facts.lighting,false,facts.progressOnly,false,false});
			const bool registry=scene.BeginFramePlan(false);const auto bounds=scene.PresentationBounds();
			const RECT client{0,0,bounds.right-bounds.left,bounds.bottom-bounds.top};
			const RECT business=frame.ResolveBusiness();
			const auto plan=frame.ResolvePresent({business,client,false,false,false,registry,false});
			return PagePlan{plan.revision,plan.present};
		};
		const auto acceptPagePlan=[](Scene& scene,std::uint64_t revision){
			(void)static_cast<SurfacePresentDecision&>(scene.PresentDecision()).CompleteAttempt(SurfacePresentOutcome{true,true});
			return scene.Frame().Accept(revision,{});
		};
		Check(TestHostedPagePixels(true), "hosted page blocks match the independent hardware reference");
		Check(TestHostedPagePixels(false), "hosted page blocks match the independent WARP reference when available");
        {
            // 用真正PageControlInputTick验证无长按早退仍保留视觉deadline。
            const bool previous=initialized.exchange(true);const auto saved=loadingDeadlines[0].ticks.load();const auto savedIdle=idleDeadlines[0].ticks.exchange(0);
            const auto press=surfaces[0].pressStarted,repeat=surfaces[0].lastRepeat;
            const auto savedPress = std::exchange(surfaces[0].continuousPress, PptContinuousPress{ 1 });
            const auto savedTiming = surfaces[0].repeatTiming;
            RetireContinuousPress(surfaces[0], 1);
            const auto now=std::chrono::steady_clock::now();const auto due=now+std::chrono::seconds(10);
            loadingDeadlines[0].Publish(due);InputRegistrationContext registration{0,inputLifecycle.load()};
            Check(PageControlInputTick(now,&registration)==due,"real PageControl input tick preserves visual deadline with no pointer or long press");
            loadingDeadlines[0].ticks.store(saved);idleDeadlines[0].ticks.store(savedIdle);surfaces[0].pressStarted=press;surfaces[0].lastRepeat=repeat;initialized.store(previous);
            surfaces[0].continuousPress = savedPress;
            surfaces[0].repeatTiming = savedTiming;
        }
		{
			// 无窗口驱动生产延迟入口与截止，验证不写业务状态、不堆积和旧会话取消。
			const auto savedPpt=publishedPpt;
			const auto savedDelay=debugNavigationDelay;const auto savedInput=InputSnapshot(0);
			const auto savedCallbacks=pptCallbacks;const auto savedRevision=publishedRevision.load();
			const bool savedInitialized=initialized.exchange(true);
			const bool savedOption=Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations;
			unsigned calls=0;pptCallbacks.nextPage=[&](const auto&, std::uint64_t){++calls;};
			publishedPpt={};publishedPpt.presentationVisible=publishedPpt.presentationActive=true;
			publishedPpt.currentPage=2;publishedPpt.totalPage=5;publishedPpt.layout.session=881;
			debugNavigationDelay={};
			{std::scoped_lock lock(inputSnapshotMutex);CommitInputPresentationLocked(0,WorkspaceMode::PptCompact,{},true,false,881);}
			Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations=false;
			InvokeDirection(0,true,WorkspaceMode::PptCompact);
			Check(calls==1&&!debugNavigationDelay.Pending(),"disabled delay dispatches immediately");
			Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations=true;
			const auto start=std::chrono::steady_clock::now();InvokeDirection(0,true,WorkspaceMode::PptCompact);
			const auto due=debugNavigationDelay.deadline;
			Check(calls==1&&due>=start+std::chrono::seconds(10),"click stages ten seconds before real business request");
			InvokeDirection(0,true,WorkspaceMode::PptCompact);
			Check(debugNavigationDelay.deadline==due,"second click does not stack or extend observation");
			const auto content=BuildPageContent(0,WorkspaceMode::PptCompact,publishedPpt,{});
			Check(content.navigationWaitingNext&&!content.interactive[2]&&!publishedPpt.navigationWaiting.waiting,
				"observation affects page surface only, not real navigation state");
			Check(DebugNavigationTick(due-std::chrono::milliseconds(1),0)==due&&calls==1,"no dispatch before deadline");
			(void)DebugNavigationTick(due,0);
			Check(calls==2&&!debugNavigationDelay.Pending(),"deadline dispatches once without restarting delay");
			InvokeDirection(0,true,WorkspaceMode::PptCompact);++publishedPpt.layout.session;
			(void)DebugNavigationTick(debugNavigationDelay.deadline,0);
			Check(calls==2&&!debugNavigationDelay.Pending(),"new PPT session cancels deferred click");
			InvokeDirection(0,true,WorkspaceMode::PptCompact);++debugNavigationDelay.workspaceEpoch;
			(void)DebugNavigationTick(debugNavigationDelay.deadline,0);
			Check(calls==2&&!debugNavigationDelay.Pending(),"a retired workspace rejects a delayed click");
			InvokeDirection(0,true,WorkspaceMode::PptCompact);++publishedPpt.currentPage;
			(void)DebugNavigationTick(debugNavigationDelay.deadline,0);
			Check(calls==2&&!debugNavigationDelay.Pending(),"external page change cancels deferred click");
			InvokeDirection(0,true,WorkspaceMode::PptCompact);++publishedPpt.currentPage;
			RetireStaleDebugNavigationLocked();--publishedPpt.currentPage;
			Check(!debugNavigationDelay.Pending(),"page departure and return cannot revive retired observation");
			InvokeDirection(0,true,WorkspaceMode::PptCompact);
			const auto hiddenDeadline=debugNavigationDelay.deadline;
			RetireDebugNavigationForSurface(0); // 模拟原生隐藏边沿，重现不恢复旧意图。
			(void)DebugNavigationTick(hiddenDeadline,0);
			Check(calls==2&&!debugNavigationDelay.Pending(),"hide then show before tick cannot revive delayed click");
			InvokeDirection(0,true,WorkspaceMode::PptCompact);
			initialized.store(false);(void)DebugNavigationTick(debugNavigationDelay.deadline,0);
			Check(calls==2&&!debugNavigationDelay.Pending(),"shutdown blocks already staged deadline dispatch");
			initialized.store(true);
			WhiteboardPages board;
			WhiteboardCallbacks pageActions;
			pageActions.nextPage = [&]{ ++calls; };
			board.Update(3, 4, false, 0, 0, false, 7);
			board.Invoke(0, NextWidget, pageActions);
			const RECT body{0, 0, 305, 80};
			const auto future = std::chrono::steady_clock::now() + std::chrono::seconds(11);
			(void)board.Prepare(0, body, 1, BarSizeMode::Large, future);
			Check(calls==3,"hosted whiteboard dispatches the delayed click for the same page generation");
			board.Invoke(0, NextWidget, pageActions);
			board.Update(3, 4, false, 0, 0, false, 8);
			(void)board.Prepare(0, body, 1, BarSizeMode::Large, future+std::chrono::seconds(11));
			Check(calls==3,"whiteboard re-entry retires old observation");
			// 插件界面服务：不经指针按下放映翻页与白板翻页。
			{
				Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations=false;
				int previous=0,views=0;
				pptCallbacks.previousPage=[&](const auto&,auto){++previous;};
				pptCallbacks.viewShow=[&]{++views;};
				publishedPpt.presentationActive=publishedPpt.presentationVisible=true;publishedPpt.whiteboardCovered=false;
				publishedPpt.recovery={};publishedPpt.currentPage=2;publishedPpt.totalPage=5;publishedPpt.endScreen=false;
				const auto shown=ReadPresentationButtons();
				Check(shown.active&&shown.previous&&shown.page&&shown.next&&!shown.endPage&&shown.currentPage==2&&shown.totalPage==5,"presentation buttons report the slide show");
				Check(PressPresentationButton(PresentationButton::Next)&&calls==4&&PressPresentationButton(PresentationButton::Previous)&&previous==1
					&&PressPresentationButton(PresentationButton::Page)&&views==1,"each presentation button reaches its own business callback once");
				publishedPpt.endScreen=true;
				Check(ReadPresentationButtons().endPage,"the end page is reported");
				// 画布恢复的各个阶段：插件读到的与界面灰显逐个一致，不能点的按下也不生效，页码在可重试时变成重试。
				{
					int retries=0;
					pptCallbacks.retryCanvas=[&](const auto&){++retries;};
					const auto expect=[&](PptRecovery::Kind kind,bool ordinary,bool retry,std::array<bool,3> allowed,const char* name)
					{
						publishedPpt.recovery={};
						publishedPpt.recovery.kind=kind;publishedPpt.recovery.ordinaryPreparation=ordinary;
						publishedPpt.recovery.retryAvailable=retry;publishedPpt.recovery.revision=7;
						publishedPpt.recovery.session=publishedPpt.recovery.targetRevision=1; // 重试要核对完整身份
						const auto read=ReadPresentationButtons();
						const auto shown=BuildPageContent(0,WorkspaceMode::PptCompact,publishedPpt,{}).interactive;
						const int beforeNext=calls,beforePrevious=previous,beforeRetry=retries;
						const bool next=PressPresentationButton(PresentationButton::Next),back=PressPresentationButton(PresentationButton::Previous);
						const bool page=PressPresentationButton(PresentationButton::Page);
						Check(read.previous==allowed[0]&&read.page==allowed[1]&&read.next==allowed[2]
							&&shown[0]==allowed[0]&&shown[1]==allowed[1]&&shown[2]==allowed[2]
							&&next==allowed[2]&&back==allowed[0]&&calls-beforeNext==int(allowed[2])&&previous-beforePrevious==int(allowed[0])
							&&page==allowed[1]&&retries-beforeRetry==int(allowed[1])&&views==1,name);
					};
					expect(PptRecovery::Kind::Recovering,true,false,{true,false,true},"ordinary preparation keeps page turning only");
					expect(PptRecovery::Kind::Recovering,false,false,{},"automatic recovery locks every button");
					expect(PptRecovery::Kind::ReadFailed,false,true,{false,true,false},"a retryable failure leaves the retry button");
					expect(PptRecovery::Kind::ReadFailed,false,false,{},"a final failure locks every button");
					publishedPpt.recovery={};
					pptCallbacks.viewShow={};
					Check(!PressPresentationButton(PresentationButton::Page),"a page button without a handler is not reported as pressed");
					pptCallbacks.viewShow=[&]{++views;};
					calls=4;
				}
				publishedPpt.whiteboardCovered=true;
				Check(!ReadPresentationButtons().next&&!PressPresentationButton(PresentationButton::Next)&&calls==4,"a covered slide show cannot be turned");
				publishedPpt.presentationActive=publishedPpt.presentationVisible=false;
				Check(!ReadPresentationButtons().active&&!PressPresentationButton(PresentationButton::Next)&&calls==4,"no slide show, no buttons");

				using namespace Inkeys::Plugin;
				WhiteboardPages pages;
				const auto flags=[&](const char* id,bool usable=true)->std::uint32_t
				{
					for(const auto& element:pages.PluginElements(usable).elements)if(element.id==id)return element.flags;
					return 0;
				};
				Check(pages.PluginElements(true).elements.empty(),"a closed whiteboard has no pager buttons");
				pages.Update(1,4,false,WhiteboardVisual::ThemeColors[1],2,false,9);
				Check(pages.PluginElements(true).elements.size()==15&&!(flags("pager.whiteboard/Previous")&UiElementEnabled)
					&&(flags("pager.whiteboard/Next")&UiElementEnabled)&&!(flags("pager.whiteboard/Next",false)&UiElementEnabled),"whiteboard pager follows the page and the scene");
				Check((flags("pager.whiteboard.background/Color2")&UiElementSelected)&&(flags("pager.whiteboard.background/Pattern3")&UiElementSelected)
					&&!(flags("pager.whiteboard.background/Color2")&UiElementVisible),"the current background is marked without opening the menu");
				WhiteboardCallbacks board;
				int next=0;std::uint32_t rgb=0;int pattern=-1;std::uint64_t themeGeneration=0;
				board.nextPage=[&]{++next;};
				board.changeTheme=[&](std::uint32_t color,int value,std::uint64_t generation,int){rgb=color;pattern=value;themeGeneration=generation;};
				Check(pages.InvokePlugin("pager.whiteboard/Next",board)&&next==1,"whiteboard next page");
				Check(pages.InvokePlugin("pager.whiteboard.background/Color5",board)&&rgb==WhiteboardVisual::ThemeColors[4]&&pattern==2&&themeGeneration==9,
					"a background colour keeps the pattern");
				Check(pages.InvokePlugin("pager.whiteboard.background/Pattern1",board)&&rgb==WhiteboardVisual::ThemeColors[1]&&pattern==0,"a pattern keeps the colour");
				Check(!(flags("pager.whiteboard.menu/Background")&UiElementEnabled)&&(flags("pager.whiteboard.menu/Close")&UiElementEnabled),"menu entries except the sub-menu work while it is closed");
				Check(pages.InvokePlugin("pager.whiteboard/More",board)&&pages.State().menu==1&&(flags("pager.whiteboard.menu/Close")&UiElementVisible)
					&&pages.InvokePlugin("pager.whiteboard.menu/Background",board)&&pages.State().menu==2&&(flags("pager.whiteboard.background/Color1")&UiElementVisible)
					&&pages.InvokePlugin("pager.whiteboard/More",board)&&pages.State().menu==0,"the menu opens, shows backgrounds and closes");
				pages.Update(1,4,true,0,0,false,9);
				Check(!(flags("pager.whiteboard/Next")&UiElementEnabled)&&!(flags("pager.whiteboard.menu/Close")&UiElementEnabled),"nothing is usable while pages switch");
				Check(!pages.InvokePlugin("pager.whiteboard/None",board),"unknown whiteboard button");
			}
			publishedPpt=savedPpt;debugNavigationDelay=savedDelay;
			pptCallbacks=savedCallbacks;publishedRevision.store(savedRevision);
			initialized.store(savedInitialized);
			Inkeys::config.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations=savedOption;
			{std::scoped_lock lock(inputSnapshotMutex);inputPresentations[0]=savedInput;}
		}
		constexpr std::array<std::uint32_t,6> expectedColors{0x123B32,0x172A46,0x000000,0xFFFFFF,0xE5E7EB,0xF5F1E6};
		Check(WhiteboardVisual::ThemeColors==expectedColors,"palette row order is green, navy, black then white, light gray, ivory");
		{
			PptState show;show.presentationActive=true;show.presentationVisible=true;show.currentPage=2;show.totalPage=5;
			WhiteboardState page;page.nextIsAdd=true;
			const auto normal=BuildPageContent(0,WorkspaceMode::PptCompact,show,page);
			show.layout.session=7;show.navigationWaiting={7,11,PptNavigationDirection::Next,true};
			const auto waiting=BuildPageContent(0,WorkspaceMode::PptCompact,show,page);
			auto preparing=show;preparing.pagePreparing=true;preparing.navigationWaiting={};
			const auto generic=BuildPageContent(0,WorkspaceMode::PptCompact,preparing,page);
			const auto genericBoard=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,preparing,page);
			auto pendingEnd=preparing;pendingEnd.currentPage=-1;
			pendingEnd.recovery=projectPreparation(pendingEnd);
			const auto waitingEnd=BuildPageContent(0,WorkspaceMode::PptCompact,pendingEnd,page);
			Check(generic.interactive[0]&&generic.interactive[2]&&waitingEnd.interactive[0]
				&&waitingEnd.nextIsEndShow&&waitingEnd.interactive[2]&&!waitingEnd.interactive[1]
				&&waitingEnd.statusSecondary==IW(I18nKey.UI.Bar.CanvasRecovery.Wait)
				&&pendingEnd.recovery.revision&&pendingEnd.recovery.kind==PptRecovery::Kind::Recovering
				&&ResolvePptDirectionAction(false,pendingEnd)==PptDirectionAction::PreviousPage,
				"routine Draw3 preparation keeps both end-screen directions live and the center locked");
			auto retrying=pendingEnd;retrying.recovery=projectPreparation(retrying,true);
			const auto retryContent=BuildPageContent(0,WorkspaceMode::PptCompact,retrying,page);
			Check(!retryContent.interactive[0]&&!retryContent.interactive[1]&&!retryContent.interactive[2]
				&&retryContent.statusSecondary==IW(I18nKey.UI.Bar.CanvasRecovery.Recovering),
				"automatic recovery keeps its locked presentation");
			Check(generic.navigationWaitingNext&&generic.navigationWaitingPrevious
				&&generic.currentPage==waiting.currentPage&&generic.totalPage==waiting.totalPage
				&&!genericBoard.navigationWaitingNext&&!genericBoard.navigationWaitingPrevious,
				"real page preparation supplies one shared badge while preserving old digits and whiteboard isolation");
			for(const int boundary:{0,1,2}){
				auto excluded=preparing;
				if(boundary==0)excluded.presentationVisible=false;
				if(boundary==1)excluded.presentationActive=false;
				if(boundary==2)excluded.recovery.kind=PptRecovery::Kind::ReadFailed;
				const auto content=BuildPageContent(0,WorkspaceMode::PptCompact,excluded,page);
				Check(!content.navigationWaitingNext&&!content.navigationWaitingPrevious,
					"hidden, exited and failed pages suppress generic preparation feedback");
				if(boundary==2)Check(content.kind==Inkeys::UI::Bar::BarPageContentKind::Status,
					"recovery keeps its existing status text and retry presentation");
			}
			show.currentPage=-1;const auto end=BuildPageContent(2,WorkspaceMode::PptCompact,show,page);
			const auto board=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,show,page);
			Check(waiting.navigationWaitingNext&&!waiting.navigationWaitingPrevious
				&&!board.navigationWaitingNext&&!board.navigationWaitingPrevious
				&&waiting.currentPage==normal.currentPage&&waiting.totalPage==normal.totalPage,
				"production PageContent maps session waits to three-dot feedback without changing page or whiteboard layout");
			auto projected=preparing;projected.currentPage=4;projected.totalPage=56;projected.targetRevision=0;
			projected.numericPageOverride=true;projected.displayedCurrentPage=3;projected.displayedTotalPage=56;
			projected.recovery.kind=PptRecovery::Kind::Recovering;
			const auto oldDigits=BuildPageContent(0,WorkspaceMode::PptCompact,projected,page);
Check(oldDigits.currentPage==L"3"&&oldDigits.totalPage==L"/56"&&oldDigits.statusPrimary.empty()
&&oldDigits.loadState==Inkeys::UI::Bar::BarPageLoadState::Loading&&oldDigits.statusSecondary==IW(I18nKey.UI.Bar.CanvasRecovery.Recovering)
&&!oldDigits.interactive[0]&&!oldDigits.interactive[1]&&!oldDigits.interactive[2]&&projected.currentPage==4&&projected.targetRevision==0,
"recovering keeps stable display digits separate from future control and acknowledgement identity, and gates the Recovering word");
			projected.recovery={};
			Check(BuildPageContent(0,WorkspaceMode::PptCompact,projected,page).currentPage==L"3",
				"a recovery clear before InkReady cannot reveal the future Pending page");
			projected.displayedCurrentPage=projected.displayedTotalPage=-1;
			const auto unknown=BuildPageContent(0,WorkspaceMode::PptCompact,projected,page);
			Check(unknown.currentPage==L"-"&&unknown.totalPage==L"/-","first preparation without a stable numeric cache shows unknown instead of future digits");
			Check(normal.nextLabel==IW(I18nKey.UI.Bar.MainButtons.WhiteboardNextLabel)
				&&end.nextLabel==IW(I18nKey.UI.Bar.MainButtons.EndPresentationLabel)
				&&board.nextLabel==IW(I18nKey.UI.Bar.MainButtons.WhiteboardAddPageLabel),
				"standard PPT Next/EndShow labels remain separate from whiteboard Add");
			show.currentPage=2;show.pagePreparing=true;show.recovery.kind=PptRecovery::Kind::Recovering;show.recovery.retryAvailable=true;
			page.switching=true;
			const auto recovery=BuildPageContent(0,WorkspaceMode::PptCompact,show,page);
			const auto loading=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,show,page);
Check(normal.kind==Inkeys::UI::Bar::BarPageContentKind::Numeric&&normal.loadState==Inkeys::UI::Bar::BarPageLoadState::None
&&board.kind==Inkeys::UI::Bar::BarPageContentKind::Numeric&&board.loadState==Inkeys::UI::Bar::BarPageLoadState::None
&&recovery.loadState==Inkeys::UI::Bar::BarPageLoadState::Loading&&recovery.statusSecondary==IW(I18nKey.UI.Bar.CanvasRecovery.Recovering)
&&recovery.navigationWaitingPrevious&&recovery.navigationWaitingNext&&!recovery.interactive[1],
"recovering progress is a locked loading state whose gated word is Recovering");
Check(loading.loadState==Inkeys::UI::Bar::BarPageLoadState::Loading&&loading.statusPrimary.empty()
&&loading.currentPage==std::to_wstring(page.currentPage)&&loading.totalPage==L"/"+std::to_wstring(page.totalPage)
&&loading.statusSecondary==IW(I18nKey.UI.Bar.CanvasRecovery.Wait),
"whiteboard switching keeps the current page and gates Wait into the total slot");
{
	// 页码槽状态表：翻页等待/恢复/可重试失败/终态失败。
	using Inkeys::UI::Bar::BarPageLoadState;const auto& Labels=I18nKey.UI.Bar.CanvasRecovery;
	auto base=show;base.recovery={};base.pagePreparing=false;base.navigationWaiting={7,11,PptNavigationDirection::Next,true};
	base.layout.session=7;
	const auto pptWait=BuildPageContent(0,WorkspaceMode::PptCompact,base,{});
	Check(pptWait.loadState==BarPageLoadState::Loading&&pptWait.statusPrimary.empty()&&pptWait.statusSecondary==IW(Labels.Wait),"PPT page-turn wait gates Wait into the total slot");
	struct Row{PptRecovery::Kind kind;const char* word;};
	for(const auto row:{Row{PptRecovery::Kind::Conflict,Labels.Conflict},Row{PptRecovery::Kind::ReadFailed,Labels.ReadFailed},
		Row{PptRecovery::Kind::PresentFailed,Labels.PresentFailed},Row{PptRecovery::Kind::Failed,Labels.Failed}}){
		auto failed=base;failed.recovery.kind=row.kind;failed.recovery.retryAvailable=true;
		const auto retry=BuildPageContent(0,WorkspaceMode::PptCompact,failed,{});
		Check(retry.loadState==BarPageLoadState::RetryableFailed&&retry.statusPrimary==IW(row.word)&&retry.statusSecondary==IW(Labels.Retry)
			&&!retry.interactive[0]&&retry.interactive[1]&&!retry.interactive[2],"retryable failure shows the reason and Retry, only the page button clickable");
		failed.recovery.retryAvailable=false;
		const auto final=BuildPageContent(0,WorkspaceMode::PptCompact,failed,{});
		Check(final.loadState==BarPageLoadState::FinalFailed&&final.statusPrimary.empty()&&final.statusSecondary==IW(row.word)
			&&final.currentPage==retry.currentPage&&!final.interactive[0]&&!final.interactive[1]&&!final.interactive[2],
			"final failure keeps the page number, shows the reason on the right and locks every page control");
	}
}
		}
		{
			Scene candidate;
			Check(candidate.ConfigureBackground({ .bounds = {0,0,100,80}, .visible = true }), "async snapshot scene initializes");
			Check(candidate.SetBounds({10,20,110,100}, 1), "async snapshot original geometry");
			const auto first = candidate.CapturePresentationCandidate();
			Check(candidate.IsPresentationCandidateCurrent(first), "unchanged pending pixels can be reused without redraw");
			const auto before = candidate.PresentedGeneration();
			Check(before == 0 && !candidate.HitTestBackground({30,30}), "candidate capture alone never publishes hits");
			Check(candidate.SetBounds({200,300,300,380}, 1), "later geometry updates the live candidate");
			Check(candidate.ConfigureBackground({ .bounds = {0,0,50,40}, .visible = true }), "later live hit bounds shrink");
			Check(!candidate.IsPresentationCandidateCurrent(first), "new visual work replaces pending pixels instead of freezing until ACK");
			Check(candidate.CommitPresentationCandidate(first), "matching ACK commits the captured immutable candidate");
			Check(candidate.PresentationToLogical({30,30}).has_value() && candidate.PresentedGeneration() == before + 1,
				"captured hit snapshot commits only after ACK");
			Check(candidate.HitTestBackground({90,70}), "ACK commits captured hit bounds instead of newer live geometry");
			Check(candidate.IsInvalidated(), "ACK never consumes damage created after the captured frame");
			// Q-D1：像素在提交成功时由管线受理；回执只确认命中，不再消费损伤。
			Check(acceptPagePlan(candidate, openPagePlan(candidate).revision) && !candidate.IsInvalidated(),
				"successful frame acceptance consumes the planned damage before any ACK");
			const auto second = candidate.CapturePresentationCandidate();
			const auto third = candidate.CapturePresentationCandidate();
			Check(!candidate.CommitPresentationCandidate(second), "superseded snapshot ACK is rejected");
			Check(candidate.CommitPresentationCandidate(third) && !candidate.IsInvalidated() && !candidate.HitTestBackground({90,70}), "latest matching ACK commits only its own hit bounds");
			Check(!candidate.CommitPresentationCandidate(third), "duplicate ACK cannot increment hit generation");
			// 计划打开（开帧）之后的同布局失效不属于本次计划：受理与随后的匹配回执都不能吞掉它。
			const auto fourthPlan = openPagePlan(candidate); candidate.Invalidate();
			const bool fourthAccepted = acceptPagePlan(candidate, fourthPlan.revision);
			const auto fourth = candidate.CapturePresentationCandidate();
			Check(fourthAccepted && candidate.CommitPresentationCandidate(fourth) && candidate.IsInvalidated(), "same-layout invalidation after the plan opened survives its acceptance and a matching ACK");
			const auto fifth = candidate.CapturePresentationCandidate(); candidate.CommitPresented();
			Check(!candidate.CommitPresentationCandidate(fifth), "ordinary successful commit retires outstanding captured snapshots");
		}
		const auto epoch=Inkeys::UI::RenderPipeline::GetDeviceEpoch();
		PptState ppt;ppt.presentationActive=true;ppt.presentationVisible=true;ppt.currentPage=7;ppt.totalPage=28;ppt.layout.showMiddlePair=true;
		WhiteboardState wb;wb.expandedLayoutTarget=wb.active=true;wb.currentPage=2;wb.totalPage=4;
		wb.previousEnabled=wb.previousInteractive=wb.nextEnabled=wb.nextInteractive=true;
		const auto origin=std::chrono::steady_clock::now()+1s;
		Check(ShouldReleasePageCapture(7,7)&&!ShouldReleasePageCapture(8,7)&&!ShouldReleasePageCapture(0,7),
			"retired release clears only the native capture it originally owned");
		for(const auto mode:{WorkspaceMode::PptCompact,WorkspaceMode::WhiteboardExpanded})
		for(std::size_t index=0;index<(mode==WorkspaceMode::PptCompact?4U:2U);++index)
		for(const int menu:{0,1,2})
		for(const float scale:{0.25F,1.0F,1.5F,2.0F}){
			if(menu&&(index!=0||mode!=WorkspaceMode::WhiteboardExpanded))continue;
			wb.menu=menu;Scene surface;auto framePpt=ppt;framePpt.uiScale=scale;
			if(mode==WorkspaceMode::WhiteboardExpanded)framePpt.presentationVisible=false;
			const auto content=BuildPageContent(index,mode,framePpt,wb);
			Check(surface.ConfigurePagination(content),"real button list and fixed properties configure");
			const double width=mode==WorkspaceMode::WhiteboardExpanded?(index==0?WhiteboardLeftWidthDip:WhiteboardWidthDip)
				:(index>=2?PptControlShortSideDip:PptControlLongSideDip);
			const double height=mode==WorkspaceMode::WhiteboardExpanded?WhiteboardHeightDip:(index>=2?PptControlLongSideDip:PptControlShortSideDip);
			const auto layout=ResolveSurfaceLayout(SurfaceFor(index),{0,0,1920,1080},1.75F,framePpt,
				mode==WorkspaceMode::WhiteboardExpanded?wb:WhiteboardState{});
			Check(layout.scale==scale&&layout.logicalBounds.right-layout.logicalBounds.left==static_cast<LONG>(std::lround(width*scale)),
				"real Scene uses the resolved global UI scale even for standalone whiteboard menus and themes");
			Check(surface.SetBounds({200,100,200+static_cast<LONG>(std::lround(width*scale)),100+static_cast<LONG>(std::lround(height*scale))},scale),"base geometry accepts effective scale");
			for(int frame=0;frame<=45;++frame){
				(void)surface.Advance(origin+frame*20ms);
				if(frame==0&&(mode==WorkspaceMode::PptCompact||index==1)){
					const auto firstBounds=surface.PresentationBounds();const UINT firstWidth=firstBounds.right-firstBounds.left;
					const UINT firstHeight=firstBounds.bottom-firstBounds.top;
					const HRESULT firstSetup=surface.EnsureDeviceResources(epoch,firstWidth,firstHeight);
					Check(SUCCEEDED(firstSetup),"initial hidden member frame owns a real target before any settling");
					if(SUCCEEDED(firstSetup)){auto* firstDc=surface.DeviceContext();auto& firstTarget=surface.Target();
						firstTarget.BeginFrame(firstDc,D2D1::RectF(0,0,static_cast<FLOAT>(firstWidth),static_cast<FLOAT>(firstHeight)));
						(void)surface.Render(firstDc,origin);firstTarget.FinishDrawCommands(firstDc);
						Check(SUCCEEDED(firstTarget.EndFrame(firstDc)),"initial hidden member renders at the first zero-dt clock sample");}
					const auto more=surface.Layout().buttons[4];
					Check(!more.visible&&!more.enabled&&more.contentOpacity==0,"initial PPT and right whiteboard frame never flash the stable hidden More");
				}
			}
			Check(!surface.AnimationActive(),"shared button and panel animations settle");
			const auto bounds=surface.PresentationBounds();
			const UINT w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
			const HRESULT setup=surface.EnsureDeviceResources(epoch,w+23,h+19);
			Check(SUCCEEDED(setup),"independent target owns device resources without a main Bar owner");if(FAILED(setup))continue;
			auto* dc=surface.DeviceContext();auto& frameTarget=surface.Target();
			frameTarget.BeginFrame(dc,D2D1::RectF(0,0,static_cast<FLOAT>(w),static_cast<FLOAT>(h)));
			(void)surface.Render(dc,origin+900ms);frameTarget.FinishDrawCommands(dc);
			Check(SUCCEEDED(frameTarget.EndFrame(dc)),"real shared draw transaction succeeds");
			surface.CommitPresented();
			Check(!surface.HitTestBackground({0,0}),"rounded transparent corner passes through");
			Check(surface.HitTestBackground({static_cast<LONG>(width*scale/2),static_cast<LONG>(height*scale/2)}),"rendered root and hit geometry agree");
			for(const auto& button:surface.Layout().buttons){if(!button.visible||!button.interactive||button.id==1)continue;
				const POINT point{(button.localPixels.left+button.localPixels.right)/2,(button.localPixels.top+button.localPixels.bottom)/2};
				Check(surface.HitTest(point)==button.id,"shared hit snapshot matches each rendered button");
			}
			if(mode==WorkspaceMode::PptCompact)for(const auto id:{PreviousWidget,PageWidget,NextWidget}){
				const auto rect=surface.Layout().buttons[id-1].localPixels;
				const auto dip=ResolvePptWidgetContracts(SurfaceFor(index))[id-1].bounds;
				// 命中矩形向外覆盖像素；0.25 倍下 17.5px 的正方形可覆盖 19px，不能比较浮点边长差。
				const RECT expected{static_cast<LONG>(std::floor(dip.left*scale)),static_cast<LONG>(std::floor(dip.top*scale)),
					static_cast<LONG>(std::ceil(dip.right*scale)),static_cast<LONG>(std::ceil(dip.bottom*scale))};
				const bool standard=dip.right-dip.left==ButtonTwoSideDip
					&&dip.bottom-dip.top==ButtonTwoSideDip&&EqualRect(&rect,&expected);
				if(!standard)std::fprintf(stderr,"[PageControlUI3] size index=%zu scale=%.3f id=%u "
					"actual=(%ld,%ld,%ld,%ld) expected=(%ld,%ld,%ld,%ld) dip=(%.2f,%.2f,%.2f,%.2f)\n",
					index,scale,static_cast<unsigned>(id),rect.left,rect.top,rect.right,rect.bottom,
					expected.left,expected.top,expected.right,expected.bottom,dip.left,dip.top,dip.right,dip.bottom);
				Check(standard,"production PPT Scene uses standard squares on all four surfaces");
				const POINT lower{(rect.left+rect.right)/2,rect.top+static_cast<LONG>(ButtonTwoSideDip*scale*0.8)};
				Check(surface.HitTest(lower)==id,"standard label region participates in the same committed button hit");
			}
			ComPtr<ID2D1Image> image;dc->GetTarget(&image);ComPtr<ID2D1Bitmap1> bitmap;
			Check(image&&SUCCEEDED(image.As(&bitmap)),"target supports pixel readback");if(!bitmap)continue;
			ComPtr<ID2D1Bitmap1> cpu;const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
				D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
			if(FAILED(dc->CreateBitmap(bitmap->GetPixelSize(),nullptr,0,&props,&cpu))||FAILED(cpu->CopyFromBitmap(nullptr,bitmap.Get(),nullptr))){Check(false,"readback copy succeeds");continue;}
			D2D1_MAPPED_RECT mapped{};if(FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped))){Check(false,"pixel map succeeds");continue;}
			const auto Pixel=[&](double x,double y){const LONG px=static_cast<LONG>(std::lround(x*scale))+200-bounds.left;
				const LONG py=static_cast<LONG>(std::lround(y*scale))+100-bounds.top;
				return mapped.bits+py*mapped.pitch+px*4;};
			const bool provePageMorph=mode==WorkspaceMode::PptCompact&&index==0&&scale==1;
			const auto pageSlot=ResolvePptWidgetContracts(SurfaceFor(index))[2].bounds;
			const auto PageSlotPixels=[&]{std::vector<BYTE> bytes;
				for(int y=static_cast<int>(pageSlot.top);y<pageSlot.bottom;++y)
					for(int x=static_cast<int>(pageSlot.left);x<pageSlot.right;++x){const auto* pixel=Pixel(x,y);bytes.insert(bytes.end(),pixel,pixel+4);}return bytes;};
			const bool proveContentSlots=mode==WorkspaceMode::PptCompact&&scale==1;
			const auto originalPagePixels=proveContentSlots?PageSlotPixels():std::vector<BYTE>{};
			if(scale>=1){
				const auto page=surface.Layout().buttons[2].localPixels;unsigned bright=0;
				for(LONG y=page.top+2;y<page.bottom-2;++y)for(LONG x=page.left+2;x<page.right-2;++x){
					const auto* pixel=mapped.bits+(y+100-bounds.top)*mapped.pitch+(x+200-bounds.left)*4;
					if(pixel[0]>120&&pixel[1]>120&&pixel[2]>120)++bright;}
				Check(bright>10,"current and total page text are actually drawn");
				if(mode==WorkspaceMode::PptCompact)for(const auto id:{PreviousWidget,PageWidget,NextWidget}){
					const auto rect=surface.Layout().buttons[id-1].localPixels;unsigned labelInk=0;
					for(LONG y=rect.top+static_cast<LONG>(ButtonTwoSideDip*scale*0.65);y<rect.bottom-2;++y)
						for(LONG x=rect.left+2;x<rect.right-2;++x){const auto* pixel=mapped.bits+(y+100-bounds.top)*mapped.pitch+(x+200-bounds.left)*4;
							if(pixel[0]>120&&pixel[1]>120&&pixel[2]>120)++labelInk;}
					Check(labelInk>3,"PPT arrows and page totals draw ink in the standard two by two label slot");
				}
				if(menu==2){const auto* white=Pixel(360,-181);Check(white[0]>230&&white[1]>230&&white[2]>230,"theme white square is filled");
					for(std::size_t color=0;color<WhiteboardVisual::ThemeColors.size();++color){
						const auto rgb=WhiteboardVisual::ThemeColors[color];const auto* swatch=Pixel(358+static_cast<double>(color%3)*75,-258+static_cast<double>(color/3)*75);
						Check(std::abs(int(swatch[2])-int((rgb>>16)&255))<3&&std::abs(int(swatch[1])-int((rgb>>8)&255))<3
							&&std::abs(int(swatch[0])-int(rgb&255))<3,"all six rendered swatches match the shared click palette in row order");
					}
					// 主题预览末行的 70 DIP 按钮贴着面板底部内边距，纹理以按钮中心为相位。
					const double middle = -BarLargeSizeMetrics.attachedGap - ButtonGapDip - ButtonTwoSideDip / 2;
					for(const double y:{middle-24,middle,middle+24})for(const double x:{436.0,460.0,484.0}){
						const auto* dot=Pixel(x,y);Check(dot[1]>70,"full button preview contains its centered three by three dots, including the label row");
					}
					for(const double y:{middle-24,middle,middle+24}){
						const auto* line=Pixel(505,y);Check(line[1]>70,"grid horizontal lines span the full preview width behind the label row");
						for(const double x:{511.0,535.0,559.0})Check(Pixel(x,y)[1]>70,"grid preview has nine centered intersections");
					}
					const auto* a=Pixel(436,middle);const auto* b=Pixel(484,middle);Check(std::abs(int(a[2])-int(b[2]))<3,"dot texture is symmetric about content center");
						const auto* green=Pixel(377,-231);Check(green[1]>160&&green[2]<60,"selection uses the original green SVG at double swatch size");
						const auto* fill=Pixel(356,-260);Check(std::abs(int(fill[2])-18)<3&&std::abs(int(fill[1])-59)<3,"selected swatch has no extra outer highlight");
				}
			}
			Check(mapped.bits[3]==0,"presentation margin remains transparent");cpu->Unmap();
			if(proveContentSlots){
				// 同布局翻页必须继续使用 PageTwoTwo；旧横排测宽会改变双行槽位的实际像素。
				auto changed=content;changed.currentPage=L"8";changed.totalPage=L"/29";
				surface.ConfigurePagination(changed);surface.ConfigurePagination(content);
				frameTarget.BeginFrame(dc,D2D1::RectF(0,0,static_cast<FLOAT>(w),static_cast<FLOAT>(h)));
				(void)surface.Render(dc,origin+900ms);frameTarget.FinishDrawCommands(dc);
				Check(SUCCEEDED(frameTarget.EndFrame(dc)),"PPT content-only roundtrip renders through shared standard buttons");
				if(SUCCEEDED(cpu->CopyFromBitmap(nullptr,bitmap.Get(),nullptr))&&SUCCEEDED(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped))){
					Check(PageSlotPixels()==originalPagePixels,"PPT page-number updates never restore compact horizontal slots");cpu->Unmap();
				}else Check(false,"updated standard page slots can be read back");
			}
			if(provePageMorph){
				auto matching=wb;matching.menu=0;matching.currentPage=ppt.currentPage;matching.totalPage=ppt.totalPage;
				surface.ConfigurePagination(BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,ppt,matching),LayoutTransitionDurationSeconds());
				(void)surface.Advance(origin+900ms);frameTarget.BeginFrame(dc,D2D1::RectF(0,0,static_cast<FLOAT>(w),static_cast<FLOAT>(h)));
				(void)surface.Render(dc,origin+900ms);frameTarget.FinishDrawCommands(dc);
				Check(SUCCEEDED(frameTarget.EndFrame(dc)),"page morph reversal frame draws through common renderer");
				if(SUCCEEDED(cpu->CopyFromBitmap(nullptr,bitmap.Get(),nullptr))&&SUCCEEDED(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped))){
					Check(PageSlotPixels()==originalPagePixels,"same-frame PPT to whiteboard retarget preserves both page text slots exactly");cpu->Unmap();
				}else Check(false,"page morph readback succeeds");
			}
			const auto before=surface.PresentedGeneration();
			if(mode==WorkspaceMode::WhiteboardExpanded&&index==0){
				auto changed=content;changed.menu=menu?0:2;surface.ConfigurePagination(changed);
				(void)surface.Advance(origin+920ms);
				Check(surface.PresentedGeneration()==before,"uncommitted candidate never replaces input snapshot");
				const auto midway=surface.PresentationBounds();changed.menu=menu;surface.ConfigurePagination(changed);
				(void)surface.Advance(origin+920ms);const auto reversed=surface.PresentationBounds();
				Check(EqualRect(&midway,&reversed),"same-frame reversal continues the current UI3 pose");
			}
			surface.ReleaseDeviceResources();Check(SUCCEEDED(surface.EnsureDeviceResources(epoch,w+23,h+19)),"device resources rebuild with stable button instances");
		}
		{
			// 真实 Scene/DWrite 验证数字即时、状态中点过渡和打断，不读取源码或复制动画公式。
			const bool savedAnimation=UiAnimationEnabled;
			const double savedSpeed=static_cast<double>(UiAnimationSpeedRate);
			UiAnimationEnabled=true;UiAnimationSpeedRate=1.0;
			struct PageTestPixels
			{
				UINT width=0,height=0;RECT bounds{};std::vector<BYTE> bytes;
				bool operator==(const PageTestPixels&) const = default;
			};
			RECT lastDrawDamage{};
			const auto drawScene=[&](Scene& scene,std::chrono::steady_clock::time_point now,bool full=true){
				PageTestPixels result;(void)scene.Advance(now);result.bounds=scene.PresentationBounds();
				result.width=result.bounds.right-result.bounds.left;result.height=result.bounds.bottom-result.bounds.top;
				if(FAILED(scene.EnsureDeviceResources(epoch,result.width,result.height))){Check(false,"page status test owns real D2D resources");return result;}
				auto* dc=scene.DeviceContext();auto& frameTarget=scene.Target();
				// 走表面帧管线：局部时只画管线给出的刷新范围，绘制成功后受理（与生产 PresentPageFrame 同序）。
				const auto plan=openPagePlan(scene);
				const auto damage=full?RECT{0,0,static_cast<LONG>(result.width),static_cast<LONG>(result.height)}:plan.present;
				lastDrawDamage=damage;
				frameTarget.BeginFrame(dc,D2D1::RectF(static_cast<FLOAT>(damage.left),static_cast<FLOAT>(damage.top),
					static_cast<FLOAT>(damage.right),static_cast<FLOAT>(damage.bottom)));
				WaitTrace::DrawStarted();
				(void)scene.Render(dc,now);WaitTrace::DrawFinished();frameTarget.FinishDrawCommands(dc);
				const bool ended=SUCCEEDED(frameTarget.EndFrame(dc));
				Check(ended,"page status test renders through the shared button transaction");
				if(ended)(void)acceptPagePlan(scene,plan.revision);else scene.Frame().Reject(plan.revision);
				ComPtr<ID2D1Image> image;dc->GetTarget(&image);ComPtr<ID2D1Bitmap1> bitmap,cpu;
				if(!image||FAILED(image.As(&bitmap))){Check(false,"page status target supports readback");return result;}
				const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
				if(FAILED(dc->CreateBitmap(bitmap->GetPixelSize(),nullptr,0,&props,&cpu))
					||FAILED(cpu->CopyFromBitmap(nullptr,bitmap.Get(),nullptr))){Check(false,"page status pixels copy for comparison");return result;}
				D2D1_MAPPED_RECT mapped{};if(FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped))){Check(false,"page status pixels map for comparison");return result;}
				result.bytes.resize(static_cast<std::size_t>(result.width)*result.height*4);
				for(UINT y=0;y<result.height;++y)std::copy_n(mapped.bits+y*mapped.pitch,result.width*4,
					result.bytes.data()+static_cast<std::size_t>(y)*result.width*4);
				cpu->Unmap();return result;
			};
			{
				// 读取真实 Scene/D2D 像素：根底板独立到30%，图标60%覆盖其上，而不是整层相乘。
				auto frame=ppt;frame.currentPage=3;frame.totalPage=9;
				Scene idle;idle.ConfigurePagination(BuildPageContent(0,WorkspaceMode::PptCompact,frame,{}));
				idle.SetBounds({0,0,240,80},1);idle.SetOpacity(1,0);
				const auto start=origin+18s;const auto normal=drawScene(idle,start);
				idle.SetIdleFade(true,0);const auto dimmed=drawScene(idle,start+20ms);
				const auto alphaAt=[&](const PageTestPixels& pixels,LONG x,LONG y){
					x-=pixels.bounds.left;y-=pixels.bounds.top;
					return x>=0&&y>=0&&static_cast<UINT>(x)<pixels.width&&static_cast<UINT>(y)<pixels.height
						&&!pixels.bytes.empty()?pixels.bytes[(static_cast<std::size_t>(y)*pixels.width+x)*4+3]:0;
				};
				const auto background=alphaAt(dimmed,12,40);
				int normalInk=0,idleInk=0;
				for(LONG y=20;y<60;++y)for(LONG x=20;x<220;++x){
					normalInk=(std::max)(normalInk,alphaAt(normal,x,y));idleInk=(std::max)(idleInk,alphaAt(dimmed,x,y));
				}
				Check(std::abs(background-77)<=2,"PPT idle root fill reaches absolute thirty percent alpha");
				Check(normalInk>=245&&idleInk>=180&&idleInk<=187,
					"sixty percent content composites over thirty percent fill without a second user-opacity multiply");
				idle.CommitPresented();Check(idle.HitTestBackground({120,40}),"a fully dimmed page retains its original hit region");
				idle.SetIdleFade(false,0);Check(drawScene(idle,start+40ms)==normal,"restoring idle leaves the original scene and user opacity intact");
				idle.SetIdleFade(true,.5);(void)drawScene(idle,start+60ms);
				const auto halfway=idle.Geometry().fillOpacity;
				idle.SetIdleFade(false,.15);(void)drawScene(idle,start+60ms);
				Check(std::abs(idle.Geometry().fillOpacity-halfway)<0.000001,"same-frame idle reversal preserves the current rendered fill");
				UiAnimationEnabled=false;idle.SetIdleFade(true,.5);(void)drawScene(idle,start+80ms);
				Check(std::abs(idle.Geometry().fillOpacity-.3)<0.000001,"animation disabled snaps idle channels to their exact targets");
				Inkeys::UI::Bar::BarSurfaceBackgroundSpec backgroundOnly;backgroundOnly.bounds={0,0,240,80};backgroundOnly.fillOpacity=.8;
				idle.ConfigureBackground(backgroundOnly);(void)drawScene(idle,start+100ms);
				Check(std::abs(idle.Geometry().fillOpacity-.8)<0.000001,"background-only reuse never inherits a pagination idle cap");
				UiAnimationEnabled=true;
			}
			const auto reference=[&](const PageContent& content,std::chrono::steady_clock::time_point now,LONG width=240){
				Scene scene;scene.ConfigurePagination(content);scene.SetBounds({0,0,width,80},1);scene.SetOpacity(1,0);
				return drawScene(scene,now);
			};
            {
                // 现有离屏控制器也要保留到期首帧dt0的视觉续帧，而非只验证Scene手工Tick。
                OffscreenSnapshot snapshot;snapshot.ppt=ppt;snapshot.ppt.presentationActive=true;snapshot.ppt.presentationVisible=true;
                snapshot.ppt.layout.session=77;snapshot.ppt.layout.showBottomPair=true;snapshot.ppt.layout.showMiddlePair=false;
                std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)> sink=[](const auto&){return TRUE;};
                auto callback=CreatePageControlOffscreenRenderCallback(0,[&]{return snapshot;},{0,0,240,80},1,sink);
                FrameContext context;context.epoch=epoch;context.frameTime=origin+22s;
                (void)callback(context);snapshot.ppt.navigationWaiting={77,1,PptNavigationDirection::Next,true};
                (void)callback(context);context.frameTime+=499ms;Check(callback(context)==FrameResult::Idle,"offscreen controller can idle before loading deadline");
                context.frameTime+=1ms;Check(callback(context)==FrameResult::Continue,"offscreen controller continues dt-zero entry at loading deadline");
                context.frameTime+=20ms;Check(callback(context)==FrameResult::Continue,"offscreen controller advances visible ring after threshold");
                snapshot.ppt.presentationVisible=false;snapshot.ppt.presentationActive=false;context.frameTime+=20ms;Check(callback(context)==FrameResult::Idle,"offscreen hidden controller retires the spinner");
            }
            {
                // UI3 自动脏区（V7）：悬停/按下/取消/离开逐帧推进，登记表局部脏区的保留画面必须等于整幅重画。
                auto frame=ppt;frame.currentPage=3;frame.layout.session=8;frame.navigationWaiting={};
                const auto content=BuildPageContent(0,WorkspaceMode::PptCompact,frame,{});
                const float scale=1.5F;
                const LONG width=static_cast<LONG>(std::lround(PptControlLongSideDip*scale)),height=static_cast<LONG>(std::lround(PptControlShortSideDip*scale));
                Scene partialScene,fullScene;
                for(auto* scene:{&partialScene,&fullScene}){scene->ConfigurePagination(content);scene->SetBounds({0,0,width,height},scale);scene->SetOpacity(1,0);}
                const auto begin=origin+40s;(void)drawScene(partialScene,begin);(void)drawScene(fullScene,begin);
                for(auto* scene:{&partialScene,&fullScene}){scene->CommitPresented();}
                const auto layout=partialScene.Layout();
                int stamp=1,checked=0;
                PageTestPixels previous=drawScene(fullScene,begin);
                for(auto* scene:{&partialScene,&fullScene}){scene->CommitPresented();}
                const auto step=[&](const auto& action,const char* label){
                    action(partialScene);action(fullScene);
                    int changedFrames=0,partialFrames=0;
                    for(int i=0;i<30;++i,++stamp){
                        const auto now=begin+stamp*20ms;
                        const auto partial=drawScene(partialScene,now,false);
                        const RECT partialDamage=lastDrawDamage;
                        const LONG area=(partialDamage.right-partialDamage.left)*(partialDamage.bottom-partialDamage.top);
                        const auto full=drawScene(fullScene,now);
                        Check(partial==full,label);++checked;
                        // 有像素变化的帧必须由严格局部的脏区完成（不能退回整幅）。
                        if(full.bytes!=previous.bytes){++changedFrames;if(area>0&&area<static_cast<LONG>(full.width*full.height))++partialFrames;
                            else std::fprintf(stderr,"[PageControlUI3] DEBUG %s frame=%d damage=%ld,%ld,%ld,%ld size=%ux%u\n",label,i,partialDamage.left,partialDamage.top,partialDamage.right,partialDamage.bottom,full.width,full.height);}
                        previous=full;
                        for(auto* scene:{&partialScene,&fullScene}){scene->CommitPresented();}
                    }
                    // 悬停与按下必有视觉变化；取消/离开可能已由前一步复原。
                    if(std::strstr(label,"hover")||std::strstr(label,"press"))Check(changedFrames>0,"page feedback step changes pixels");
                    // 按下/取消会触发字号修正（按压缩放改变文字设备尺寸），修正期间沿用原有整幅兜底；悬停/离开必须严格局部。
                    if(std::strstr(label,"hover")||std::strstr(label,"leave"))
                        Check(partialFrames==changedFrames,"page feedback pixels are delivered by strictly partial damage");
                };
                for(const auto& button:layout.buttons){
                    // 1 号是拖柄命中区，没有悬停/按压视觉。
                    if(!button.visible||!button.enabled||button.id<2)continue;
                    const POINT center{(button.localPixels.left+button.localPixels.right)/2,(button.localPixels.top+button.localPixels.bottom)/2};
                    step([&](Scene& scene){(void)scene.PointerMove(center);},"page hover partial damage equals full redraw");
                    step([&](Scene& scene){(void)scene.PointerDown(center);},"page press partial damage equals full redraw");
                    step([&](Scene& scene){(void)scene.CancelPointer();},"page cancel partial damage equals full redraw");
                    step([&](Scene& scene){(void)scene.PointerLeave();},"page leave partial damage equals full redraw");
                }
                Check(checked>0,"page feedback partial-damage check visits interactive buttons");
                {
                    // 订阅者光照（UI3 唯一实现）：点光横扫翻页按钮，局部累积必须等于整幅重画（面板内按钮的点光描边也要补画）。
                    const auto savedLight=Inkeys::UI::UI3::ReadSharedLighting().lighting;
                    Inkeys::UI::UI3::SurfaceSharedLighting light;light.edgeLightingEnabled=light.cursorVisible=true;
                    light.cursorIntensity=1;light.cursorRadiusPixels=30;light.cursorScreenX=-200;light.cursorScreenY=height/2.0;
                    Inkeys::UI::UI3::PublishSharedLighting(light);
                    for(auto* scene:{&partialScene,&fullScene})scene->SetSharedLightingSubscribed(true);
                    auto lastFull=drawScene(fullScene,begin+stamp*20ms);(void)drawScene(partialScene,begin+stamp*20ms);++stamp;
                    for(auto* scene:{&partialScene,&fullScene}){scene->CommitPresented();}
                    int lightFrames=0;
                    for(LONG x=-40;x<=width+40;x+=9,++stamp){
                        light.cursorScreenX=x;Inkeys::UI::UI3::PublishSharedLighting(light);
                        const auto now=begin+stamp*20ms;
                        const auto partial=drawScene(partialScene,now,false);const auto full=drawScene(fullScene,now);
                        Check(partial==full,"point light sweeping page buttons: partial damage equals full redraw");
                        if(full.bytes!=lastFull.bytes)++lightFrames;lastFull=full;
                        for(auto* scene:{&partialScene,&fullScene}){scene->CommitPresented();}
                    }
                    if(Inkeys::UI::Bar::GetBarEdgeLightingEnabled())Check(lightFrames>0,"point light sweep changes page pixels");
                    for(auto* scene:{&partialScene,&fullScene})scene->SetSharedLightingSubscribed(false);
                    Inkeys::UI::UI3::PublishSharedLighting(savedLight);
                }
                // 已确认 A、候选 B 上屏（管线已受理）等待回执时又回到 A：旧候选必须失效，B 的回执也不能清掉补画范围（V8）。
                const bool savedFeedbackAnimation=UiAnimationEnabled;UiAnimationEnabled=false;
                for(const auto& button:layout.buttons){
                    if(!button.visible||!button.enabled||button.id<2)continue;
                    const POINT center{(button.localPixels.left+button.localPixels.right)/2,(button.localPixels.top+button.localPixels.bottom)/2};
                    (void)partialScene.PointerMove(center);(void)drawScene(partialScene,begin+(stamp++)*20ms,false);
                    const auto pendingB=partialScene.CapturePresentationCandidate();
                    (void)partialScene.PointerLeave();(void)partialScene.Advance(begin+(stamp++)*20ms);
                    Check(!partialScene.IsPresentationCandidateCurrent(pendingB),"returning to the confirmed state invalidates the pending candidate");
                    Check(partialScene.CommitPresentationCandidate(pendingB)&&partialScene.IsInvalidated(),
                        "the stale candidate receipt keeps the repaint range");
                    break;
                }
                UiAnimationEnabled=savedFeedbackAnimation;
            }
            // 短等待无任何像素变化；长等待的“Wait+变浅+环”按500ms门控出现。四面/三倍率/两个方向共用真实Scene。
            for(std::size_t index=0;index<4;++index)for(const float scale:{1.0F,1.5F,2.0F})
            for(const auto direction:{PptNavigationDirection::Previous,PptNavigationDirection::Next}){
                auto frame=ppt;frame.currentPage=3;frame.layout.session=7;frame.navigationWaiting={};
                const auto normal=BuildPageContent(index,WorkspaceMode::PptCompact,frame,{});
                const LONG width=static_cast<LONG>(std::lround((index<2?PptControlLongSideDip:PptControlShortSideDip)*scale));
                const LONG height=static_cast<LONG>(std::lround((index<2?PptControlShortSideDip:PptControlLongSideDip)*scale));
                const auto begin=origin+25s;
                Scene partialScene,fullScene;
                for(auto* scene:{&partialScene,&fullScene}){scene->ConfigurePagination(normal);scene->SetBounds({0,0,width,height},scale);scene->SetOpacity(1,0);}
                const auto plain=drawScene(partialScene,begin);(void)drawScene(fullScene,begin);
                partialScene.CommitPresented();
                frame.navigationWaiting={7,11,direction,true};const auto loading=BuildPageContent(index,WorkspaceMode::PptCompact,frame,{});
                Check(loading.loadState==Inkeys::UI::Bar::BarPageLoadState::Loading&&loading.statusSecondary==IW(I18nKey.UI.Bar.CanvasRecovery.Wait)
                    &&loading.currentPage==normal.currentPage,"page-turn wait keeps the number and carries Wait for the gate");
                partialScene.ConfigurePagination(loading);fullScene.ConfigurePagination(loading);
                Check(drawScene(partialScene,begin,false)==plain,"ring delay begins without a pixel flash");(void)drawScene(fullScene,begin);
                Check(partialScene.LoadingIndicatorDeadline()==begin+500ms&&!partialScene.LoadingIndicatorAnimationActive(),"delay uses an absolute deadline and can idle");
                Check(drawScene(partialScene,begin+499ms)==plain,"loading shorter than 500ms changes no text, dim or ring pixel");
                (void)drawScene(fullScene,begin+499ms);(void)drawScene(partialScene,begin+500ms);(void)drawScene(fullScene,begin+500ms);
                Check(partialScene.LoadingIndicatorAnimationActive(),"threshold dt-zero frame keeps entering motion alive");
                PageTestPixels ring;
                for(int step=1;step<=40;++step){
                    const auto stamp=begin+500ms+step*20ms;
                    ring=drawScene(partialScene,stamp,false);Check(ring==drawScene(fullScene,stamp),"animated ring partial damage equals full redraw");
                    partialScene.CommitPresented();
                }
                const auto settled=begin+500ms+40*20ms;
                Check(ring!=plain&&!partialScene.AnimationActive()&&partialScene.LoadingIndicatorAnimationActive(),"ring renders and rotates without becoming layout or exit animation");
                const auto geometry=partialScene.Layout();const auto page=geometry.buttons[PageWidget-1].localPixels;
                // 终态失败同样变浅但没有环：作为“只有环/Wait文字不同”的参照。
                auto failedFrame=frame;failedFrame.navigationWaiting={};failedFrame.recovery.kind=PptRecovery::Kind::Failed;failedFrame.recovery.retryAvailable=false;
                Scene dimOnlyScene;dimOnlyScene.ConfigurePagination(BuildPageContent(index,WorkspaceMode::PptCompact,failedFrame,{}));
                dimOnlyScene.SetBounds({0,0,width,height},scale);dimOnlyScene.SetOpacity(1,0);(void)drawScene(dimOnlyScene,begin);
                PageTestPixels dimOnly;for(int step=1;step<=40;++step)dimOnly=drawScene(dimOnlyScene,begin+500ms+step*20ms);
                const auto region=[&](const PageTestPixels& pixels,RECT bounds,bool outside=false){
                    std::vector<BYTE> bytes;if(pixels.bytes.size()!=static_cast<std::size_t>(pixels.width)*pixels.height*4)return bytes;
                    for(UINT row=0;row<pixels.height;++row)for(UINT col=0;col<pixels.width;++col){
                        const LONG x=pixels.bounds.left+static_cast<LONG>(col),y=pixels.bounds.top+static_cast<LONG>(row);
                        const bool inside=x>=bounds.left&&x<bounds.right&&y>=bounds.top&&y<bounds.bottom;
                        if(inside==outside)continue;
                        const auto offset=(static_cast<std::size_t>(row)*pixels.width+col)*4;bytes.insert(bytes.end(),pixels.bytes.begin()+offset,pixels.bytes.begin()+offset+4);
                    }return bytes;
                };
                Check(region(ring,page,true)==region(dimOnly,page,true),"ring and Wait stay inside the page button; everything else matches the dim-only reference");
                Check(region(ring,page)!=region(dimOnly,page)&&region(ring,page)!=region(plain,page),"the page button itself carries the ring");
                // 页面待定时两个方向都能尝试，等待环不能令箭头看起来已被禁用。
                auto pendingFrame=frame;pendingFrame.navigationWaiting={};pendingFrame.pagePreparing=true;
                Scene pendingScene;pendingScene.ConfigurePagination(BuildPageContent(index,WorkspaceMode::PptCompact,pendingFrame,{}));
                pendingScene.SetBounds({0,0,width,height},scale);pendingScene.SetOpacity(1,0);(void)drawScene(pendingScene,begin);
                PageTestPixels pendingPixels;
                for(int step=1;step<=40;++step)pendingPixels=drawScene(pendingScene,begin+500ms+step*20ms);
                for(const auto id:{PreviousWidget,NextWidget}){
                    const auto arrow=geometry.buttons[id-1].localPixels;
                    Check(region(pendingPixels,arrow)==region(plain,arrow),"pending PPT arrows keep their enabled appearance");
                }
                for(const auto id:{PreviousWidget,NextWidget})Check(region(ring,geometry.buttons[id-1].localPixels)!=region(plain,geometry.buttons[id-1].localPixels)
                    &&region(ring,geometry.buttons[id-1].localPixels)==region(dimOnly,geometry.buttons[id-1].localPixels),"direction arrows dim like every other locked control but never get a ring");
                const auto rotated=drawScene(partialScene,settled+200ms);Check(rotated!=ring,"rotation changes actual foreground arc pixels");
                partialScene.ReleaseDeviceResources();const auto restored=drawScene(partialScene,settled+200ms);Check(restored==rotated,"device resource rebuild preserves waiting phase and arc pixels");
                // 真实Scene同帧看到false→true：新段重等500ms，旧环仍从当前值退场，不能冻结或沿用旧门槛。
                (void)drawScene(fullScene,settled+200ms);fullScene.ConfigurePagination(normal);fullScene.ConfigurePagination(loading);
                (void)drawScene(fullScene,settled+200ms);
                Check(fullScene.LoadingIndicatorDeadline()==settled+700ms&&fullScene.LoadingIndicatorAnimationActive(),
                    "same-frame restart starts a fresh 500ms gate while the old ring still fades out");
                for(int step=1;step<=10;++step)(void)drawScene(fullScene,settled+200ms+step*20ms,false);
                Check(!fullScene.LoadingIndicatorAnimationActive()&&fullScene.LoadingIndicatorDeadline()==settled+700ms,
                    "old ring fade completes while the restarted loading segment stays independently delayed");
                partialScene.ConfigurePagination(normal);const auto exitBegin=settled+400ms;(void)drawScene(partialScene,exitBegin);
                for(int step=1;step<=60;++step)(void)drawScene(partialScene,exitBegin+step*20ms,false);
                Check(drawScene(partialScene,exitBegin+1200ms)==plain&&!partialScene.LoadingIndicatorAnimationActive()&&!partialScene.AnimationActive(),
                    "exit restores the plain number, undimmed controls and becomes idle");
                // 同场未来控制页不得影响恢复中的已就绪数字；ready仍通过原mode/ACK链。
                const auto later=exitBegin+3s;
                frame.navigationWaiting={};frame.pagePreparing=true;frame.currentPage=4;frame.targetRevision=0;
                frame.numericPageOverride=true;frame.displayedCurrentPage=3;frame.displayedTotalPage=frame.totalPage;frame.recovery.kind=PptRecovery::Kind::Recovering;
                const auto preparing=BuildPageContent(index,WorkspaceMode::PptCompact,frame,{});
                Check(preparing.currentPage==normal.currentPage&&preparing.loadState==Inkeys::UI::Bar::BarPageLoadState::Loading
                    &&preparing.statusSecondary==IW(I18nKey.UI.Bar.CanvasRecovery.Recovering)&&!preparing.interactive[1],"recovering keeps stable digits, locks controls and gates the Recovering word");
                partialScene.ConfigurePagination(preparing);(void)drawScene(partialScene,later);
                const auto stablePreparing=drawScene(partialScene,later);
                frame.recovery={};partialScene.ConfigurePagination(BuildPageContent(index,WorkspaceMode::PptCompact,frame,{}));
                Check(drawScene(partialScene,later)==stablePreparing,"None before InkReady retains the stable numeric override");
                frame.pagePreparing=false;frame.numericPageOverride=false;
                const auto ready=BuildPageContent(index,WorkspaceMode::PptCompact,frame,{});
                partialScene.ConfigurePagination(ready);const auto readyPixels=drawScene(partialScene,later+100ms);
                Scene readyReference;readyReference.ConfigurePagination(ready);readyReference.SetBounds({0,0,width,height},scale);readyReference.SetOpacity(1,0);
                Check(readyPixels==drawScene(readyReference,later+100ms),"ready numbers replace stable display immediately without a loading-content transition");
                partialScene.SetLoadingIndicatorVisible(false);Check(partialScene.LoadingIndicatorDeadline()==std::chrono::steady_clock::time_point::max()&&!partialScene.LoadingIndicatorAnimationActive(),"hidden surface retires ring demand and deadline");
                // 禁动画仍等待500ms；静态环与Wait文字都只落在页码按钮内。
                UiAnimationEnabled=false;frame.navigationWaiting={};frame.pagePreparing=false;frame.numericPageOverride=false;frame.recovery={};
                frame.currentPage=frame.totalPage=index<2?9999:999;
                const auto maximum=BuildPageContent(index,WorkspaceMode::PptCompact,frame,{});
                Scene maxScene;maxScene.ConfigurePagination(maximum);maxScene.SetBounds({0,0,width,height},scale);maxScene.SetOpacity(1,0);
                const auto maxBegin=later+4s;
                const auto maxPlain=drawScene(maxScene,maxBegin);frame.pagePreparing=true;
                frame.recovery=projectPreparation(frame);
                maxScene.ConfigurePagination(BuildPageContent(index,WorkspaceMode::PptCompact,frame,{}));(void)drawScene(maxScene,maxBegin);
                Check(drawScene(maxScene,maxBegin+499ms)==maxPlain,"disabled animation never bypasses the loading threshold");
                const auto maxRing=drawScene(maxScene,maxBegin+500ms);
                auto maxFailedFrame=frame;maxFailedFrame.pagePreparing=false;maxFailedFrame.recovery={};maxFailedFrame.recovery.kind=PptRecovery::Kind::Failed;
                Scene maxDim;maxDim.ConfigurePagination(BuildPageContent(index,WorkspaceMode::PptCompact,maxFailedFrame,{}));maxDim.SetBounds({0,0,width,height},scale);maxDim.SetOpacity(1,0);
                (void)drawScene(maxDim,maxBegin);const auto maxDimOnly=drawScene(maxDim,maxBegin+500ms);
                Check(region(maxRing,page,true)==region(maxPlain,page,true)&&region(maxRing,page)!=region(maxPlain,page)
                    &&region(maxRing,page)!=region(maxDimOnly,page)&&!maxScene.LoadingIndicatorAnimationActive(),
                    "static waiting changes only page pixels at 500ms and differs from both ready and failure");
                for(const auto id:{PreviousWidget,NextWidget}){
                    const auto arrow=geometry.buttons[id-1].localPixels;
                    Check(region(maxRing,arrow)==region(maxPlain,arrow)&&region(maxRing,arrow)!=region(maxDimOnly,arrow),
                        "static waiting keeps both arrows enabled while a terminal failure dims them");
                }
                if(scale==2.0F){
                    const auto pixels=region(maxRing,page);
                    const auto containsColor=[&](COLORREF color){for(std::size_t i=0;i+3<pixels.size();i+=4)
                        if(pixels[i]==GetBValue(color)&&pixels[i+1]==GetGValue(color)&&pixels[i+2]==GetRValue(color)&&pixels[i+3]==255)return true;return false;};
                    Check(containsColor(GetThemeColor(ThemeColorEnum::IconPrimary)),"thin foreground uses the bright icon color with the shared renderer");
                }
                maxScene.ConfigurePagination(maximum);Check(drawScene(maxScene,maxBegin+500ms)==maxPlain,"disabled animation hides the ring immediately with clean pixels");
                UiAnimationEnabled=true;

            }

			const auto numeric=BuildPageContent(0,WorkspaceMode::PptCompact,ppt,{});
			auto next=numeric;next.currentPage=L"8";next.totalPage=L"/29";
			auto finalNumber=next;finalNumber.currentPage=L"9";finalNumber.totalPage=L"/30";
			auto cancelledNumber=finalNumber;cancelledNumber.currentPage=L"10";cancelledNumber.totalPage=L"/31";
			auto statusPpt=ppt;statusPpt.layout.session=7;statusPpt.recovery.kind=PptRecovery::Kind::ReadFailed;statusPpt.recovery.retryAvailable=true;
			const auto recovery=BuildPageContent(0,WorkspaceMode::PptCompact,statusPpt,{});
			statusPpt.recovery.kind=PptRecovery::Kind::Conflict;
			const auto interruptedRecovery=BuildPageContent(0,WorkspaceMode::PptCompact,statusPpt,{});
			Check(recovery.loadState==Inkeys::UI::Bar::BarPageLoadState::RetryableFailed&&interruptedRecovery.loadState==Inkeys::UI::Bar::BarPageLoadState::RetryableFailed,
				"status transition fixtures are retryable failures (no ring phase in the pixels)");
			Scene scene;scene.ConfigurePagination(numeric);scene.SetBounds({0,0,240,80},1);scene.SetOpacity(1,0);
			auto time=origin+30s;(void)drawScene(scene,time);
			scene.ConfigurePagination(next);const auto immediate=drawScene(scene,time);const auto nextReference=reference(next,time);
			Check(immediate==nextReference&&!scene.AnimationActive(),"ordinary numeric page updates replace both text slots immediately");
			WhiteboardState numericBoard=wb;numericBoard.switching=false;numericBoard.menu=0;
			const auto boardNumeric=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,ppt,numericBoard);
			auto boardNext=boardNumeric;boardNext.currentPage=L"3";boardNext.totalPage=L"/4";
			Scene boardScene;boardScene.ConfigurePagination(boardNumeric);boardScene.SetBounds({0,0,305,80},1);boardScene.SetOpacity(1,0);
			(void)drawScene(boardScene,time);boardScene.ConfigurePagination(boardNext);
			Check(drawScene(boardScene,time)==reference(boardNext,time,305)&&!boardScene.AnimationActive(),
				"ordinary whiteboard numeric updates also replace both shared text slots immediately");
			Scene initialStatus;initialStatus.ConfigurePagination(recovery);initialStatus.SetBounds({0,0,240,80},1);initialStatus.SetOpacity(1,0);
			Check(!initialStatus.AnimationActive(),"initial status Configure initializes both text slots without starting a content transition");
			// 状态文字只在500ms门控到点后才开始过渡：先让Scene记下截止，再越过截止。
			const auto enter=[&](Scene& target,const PageContent& content){
				target.ConfigurePagination(content);(void)drawScene(target,time);time+=500ms;(void)drawScene(target,time);
			};
			// 参照场景走同一门控并充分稳定；其余按钮的变浅过渡不影响页码按钮自身，因此只比页码按钮区域。
			const auto gatedReference=[&](const PageContent& content,std::chrono::steady_clock::time_point now,LONG width=240){
				Scene ref;ref.ConfigurePagination(content);ref.SetBounds({0,0,width,80},1);ref.SetOpacity(1,0);
				for(auto stamp=now-2s;stamp<now;stamp+=20ms)(void)drawScene(ref,stamp);
				return drawScene(ref,now);
			};
			const auto pageOnly=[&](Scene& target,const PageTestPixels& pixels){
				const auto rect=target.Layout().buttons[PageWidget-1].localPixels;std::vector<BYTE> bytes;
				if(pixels.bytes.size()!=static_cast<std::size_t>(pixels.width)*pixels.height*4)return bytes;
				for(LONG y=rect.top;y<rect.bottom;++y)for(LONG x=rect.left;x<rect.right;++x){
					const LONG px=x-pixels.bounds.left,py=y-pixels.bounds.top;
					if(px<0||py<0||static_cast<UINT>(px)>=pixels.width||static_cast<UINT>(py)>=pixels.height)continue;
					const auto offset=(static_cast<std::size_t>(py)*pixels.width+px)*4;bytes.insert(bytes.end(),pixels.bytes.begin()+offset,pixels.bytes.begin()+offset+4);
				}return bytes;
			};
			enter(scene,recovery);time+=20ms;(void)drawScene(scene,time);time+=20ms;
			const auto beforeMiddle=drawScene(scene,time);
			Check(pageOnly(scene,beforeMiddle)!=pageOnly(scene,gatedReference(recovery,time))&&scene.AnimationActive(),
				"status entry is still transitioning the outgoing slots before the shared midpoint");
			scene.ConfigurePagination(recovery);const auto duplicate=drawScene(scene,time);
			Check(duplicate==beforeMiddle&&scene.AnimationActive(),"an identical status target does not restart either content timeline");
			for(int frame=0;frame<11;++frame){time+=20ms;(void)drawScene(scene,time);}
			Check(scene.AnimationActive(),"status entry remains active after crossing the midpoint on the original timeline");
			scene.ConfigurePagination(finalNumber);(void)drawScene(scene,time);
			scene.ConfigurePagination(cancelledNumber);const auto cancelled=drawScene(scene,time);
			Check(pageOnly(scene,cancelled)==pageOnly(scene,gatedReference(cancelledNumber,time)),
				"the next numeric update immediately cancels an after-midpoint status exit without stale writes");
			enter(scene,recovery);time+=20ms;(void)drawScene(scene,time);time+=20ms;(void)drawScene(scene,time);
			scene.ConfigurePagination(interruptedRecovery);
			for(int frame=0;frame<30;++frame){time+=20ms;(void)drawScene(scene,time);}
			{
				const auto settledStatus=drawScene(scene,time);
				Check(pageOnly(scene,settledStatus)==pageOnly(scene,gatedReference(interruptedRecovery,time))&&!scene.AnimationActive(),
					"before-midpoint status-to-status interruption finishes on the replacement primary and secondary text");
			}
			scene.ConfigurePagination(finalNumber);
			for(int frame=0;frame<30;++frame){time+=20ms;(void)drawScene(scene,time);}
			{
				const auto settledNumber=drawScene(scene,time);
				Check(pageOnly(scene,settledNumber)==pageOnly(scene,gatedReference(finalNumber,time))&&!scene.AnimationActive(),
					"status exit uses the interruptible transition and settles on the correct final numeric slots");
			}
			enter(scene,recovery);
			for(int frame=0;frame<12;++frame){time+=20ms;(void)drawScene(scene,time);}
			Check(scene.AnimationActive(),"after-midpoint status content remains interruptible before the original transition finishes");
			scene.ConfigurePagination(interruptedRecovery);
			for(int frame=0;frame<30;++frame){time+=20ms;(void)drawScene(scene,time);}
			{
				const auto settledStatus=drawScene(scene,time);
				Check(pageOnly(scene,settledStatus)==pageOnly(scene,gatedReference(interruptedRecovery,time))&&!scene.AnimationActive(),
					"after-midpoint status-to-status interruption finishes without restoring the replaced primary or secondary text");
			}
			scene.ConfigurePagination(finalNumber);
			for(int frame=0;frame<30;++frame){time+=20ms;(void)drawScene(scene,time);}
			{
				const auto settledNumber=drawScene(scene,time);
				Check(pageOnly(scene,settledNumber)==pageOnly(scene,gatedReference(finalNumber,time))&&!scene.AnimationActive(),
					"the interrupted status can still exit to stable numeric content");
			}
			UiAnimationEnabled=false;scene.ConfigurePagination(recovery);(void)drawScene(scene,time);time+=500ms;
			const auto disabledEntry=drawScene(scene,time);
			Check(pageOnly(scene,disabledEntry)==pageOnly(scene,gatedReference(recovery,time)),"disabled animation enters a status with final pixels in the same frame as the gate");
			scene.ConfigurePagination(cancelledNumber);time+=20ms;
			const auto disabledExit=drawScene(scene,time);
			Check(pageOnly(scene,disabledExit)==pageOnly(scene,gatedReference(cancelledNumber,time)),"disabled animation exits a status to final numeric pixels in the same frame");
			UiAnimationEnabled=true;
			// 所有语言：每个状态词都放得进真实DWrite槽位；白板翻页等待保持页码并在右槽放Wait。
			for(const auto& locale:Inkeys::Localization::Locales){
				const wchar_t* language=locale.code;
				Check(I18n::load(1,L"JSON",language),"page status language loads from bundled resources");
				const auto& labels=I18nKey.UI.Bar.CanvasRecovery;
				WhiteboardState loadingState=wb;loadingState.switching=true;loadingState.menu=0;
				const auto loading=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,ppt,loadingState);
				Check(loading.loadState==Inkeys::UI::Bar::BarPageLoadState::Loading&&loading.statusPrimary.empty()
					&&loading.currentPage==std::to_wstring(loadingState.currentPage)&&loading.statusSecondary==IW(labels.Wait),
					"each language projects its localized Wait into the whiteboard total slot while keeping the page number");
				Scene localized;localized.ConfigurePagination(loading);localized.SetBounds({0,0,305,80},1);localized.SetOpacity(1,0);
				const auto metrics=Inkeys::UI::UI3::ResolveButtonVisualMetrics(Inkeys::UI::UI3::ButtonVisualLayoutKind::PageTwoTwo);
				// 右槽可能出现：Wait/Recovering/Retry/原因词；左槽只在可重试失败时出现原因词。数字页码另有宽度预算，不在此测。
				for(const char* key:{labels.Wait,labels.Recovering,labels.Retry,labels.Conflict,labels.ReadFailed,labels.PresentFailed,labels.Failed}){
					const auto secondary=localized.Renderer().MeasureText(IW(key),metrics.secondaryFontSizeDip,DWRITE_FONT_WEIGHT_NORMAL);
					Check(secondary.width>0&&secondary.width<=metrics.secondarySlotWidthDip+0.5F,(std::string("status word fits the secondary slot: ")+key+" / "+locale.codeUtf8).c_str());
				}
				// 左槽是大号页码字体，按钮主标签会按槽宽自动缩放；缩放后的字号不能小于名义字号的一半。
				for(const char* key:{labels.Conflict,labels.ReadFailed,labels.PresentFailed,labels.Failed}){
					const auto primary=localized.Renderer().MeasureText(IW(key),metrics.primaryFontSizeDip,DWRITE_FONT_WEIGHT_BOLD);
					Check(primary.width>0&&primary.width*0.5F<=metrics.primarySlotWidthDip,(std::string("failure reason stays readable after label fitting in the primary slot: ")+key+" / "+locale.codeUtf8).c_str());
				}
				if(std::wstring_view(language)!=L"zh-CN"&&std::wstring_view(language)!=L"zh-TW"&&std::wstring_view(language)!=L"en-US")continue;
				PageTestPixels pixels;for(int frame=0;frame<70;++frame){time+=20ms;pixels=drawScene(localized,time);}
				const auto page=localized.Layout().buttons[2].localPixels;std::array<unsigned,2> ink{};
				for(LONG y=page.top+6;y<page.bottom-6;++y)for(LONG x=page.left+6;x<page.right-6;++x){
					const LONG px=x-pixels.bounds.left,py=y-pixels.bounds.top;
					if(px<0||py<0||static_cast<UINT>(px)>=pixels.width||static_cast<UINT>(py)>=pixels.height)continue;
					const auto* pixel=pixels.bytes.data()+(static_cast<std::size_t>(py)*pixels.width+px)*4;
					if(pixel[0]>40&&pixel[1]>40&&pixel[2]>40)++ink[y<(page.top+page.bottom)/2?0:1];
				}
				Check(ink[0]>3&&ink[1]>3,"three-language number and Wait both draw final disabled-state pixels in their shared button slots");
			}
			Check(I18n::load(1,L"JSON",L"zh-CN"),"page status tests restore the default language");
			Scene pointerScene;pointerScene.ConfigurePagination(numeric);pointerScene.SetBounds({0,0,240,80},1);pointerScene.SetOpacity(1,0);
			time+=20ms;const auto pointerBaseline=drawScene(pointerScene,time);const POINT anchor{500,600};
			(void)pointerScene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Move,3,anchor);
			(void)pointerScene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Down,3,anchor);
			time+=20ms;Check(drawScene(pointerScene,time)!=pointerBaseline,"real shared press feedback changes the button pixels");
			(void)pointerScene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Up,3,anchor);
			(void)pointerScene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Move,3,anchor);
			PageTestPixels released;for(int frame=0;frame<30;++frame){time+=20ms;released=drawScene(pointerScene,time);}
			Check(released==pointerBaseline,"Up releases pressScale and a same-coordinate Move does not repaint hover");
			(void)pointerScene.ApplyPointer(Inkeys::UI::Bar::BarSurfacePointerEventKind::Move,3,POINT{501,600});
			time+=20ms;Check(drawScene(pointerScene,time)!=pointerBaseline,"real pointer movement restores shared hover pixels");
			(void)pointerScene.PointerLeave();for(int frame=0;frame<30;++frame){time+=20ms;(void)drawScene(pointerScene,time);}
			UiAnimationEnabled=savedAnimation;UiAnimationSpeedRate=savedSpeed;
		}
		{
			// 真实展开帧中检查前层按钮遮挡后层，不只验证静止时彼此分离的矩形。
			Scene surface;auto content=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,ppt,wb);content.menu=0;
			surface.ConfigurePagination(content);surface.SetBounds({0,0,305,80},1);(void)surface.Advance(origin);
			content.menu=2;surface.ConfigurePagination(content);unsigned rootOverlaps=0,menuOverlaps=0,tripleOverlaps=0;
			// 固定分页面板的独立圆角区域判据；不为测试导出 Bar 内部命中类型。
			const auto rootPanelContains=[](POINT point){
				if(point.x<0||point.x>=305||point.y<0||point.y>=80)return false;
				const LONG dx=point.x-(std::clamp)(point.x,8L,297L),dy=point.y-(std::clamp)(point.y,8L,72L);
				return dx*dx+dy*dy<=64;
			};
			for(int frame=1;frame<=45;++frame){
				const auto time=origin+frame*10ms;(void)surface.Advance(time);const auto bounds=surface.PresentationBounds();
				if(FAILED(surface.EnsureDeviceResources(epoch,bounds.right-bounds.left,bounds.bottom-bounds.top))){Check(false,"overlap frame resources");break;}
				auto* dc=surface.DeviceContext();auto& frameTarget=surface.Target();frameTarget.BeginFrame(dc,D2D1::RectF(0,0,
					static_cast<FLOAT>(bounds.right-bounds.left),static_cast<FLOAT>(bounds.bottom-bounds.top)));
				surface.Render(dc,time);frameTarget.FinishDrawCommands(dc);Check(SUCCEEDED(frameTarget.EndFrame(dc)),"overlapping panels draw through shared renderer");
				surface.CommitPresented();const auto layout=surface.Layout();
				for(const auto& front:layout.buttons){if(!front.visible||!front.interactive||front.id>8)continue;
					for(const auto& back:layout.buttons){if(!back.visible||back.id<(front.id<=5?6U:9U))continue;
						RECT overlap{};if(!IntersectRect(&overlap,&front.localPixels,&back.localPixels)||overlap.right-overlap.left<8||overlap.bottom-overlap.top<8)continue;
						const POINT point{(overlap.left+overlap.right)/2,(overlap.top+overlap.bottom)/2};
						// 菜单和主题重叠时，最前的分页栏仍可能覆盖二者；其空白处同样遮挡。
						if(front.id>5&&rootPanelContains(point)){
							const auto hit=surface.HitTest(point);const POINT presentation{point.x-bounds.left,point.y-bounds.top};
							const auto sample=surface.SamplePointer(presentation);
							Check(hit<=5&&sample.hit==hit&&sample.primaryBackground&&!sample.popupBackground
								&&surface.PointerMove(point).hover==hit,"pagination occludes both menu and theme during three-layer overlap");
							++tripleOverlaps;continue;
						}
						Check(surface.HitTest(point)==front.id,"front pagination/menu button wins animated overlap hit");
						const POINT presentation{point.x-bounds.left,point.y-bounds.top};
						Check(surface.SamplePointer(presentation).hit==front.id&&surface.PointerMove(point).hover==front.id,
							"sample and worker pointer entry use the same front-to-back hit order");
						if(front.id<=5)++rootOverlaps;else ++menuOverlaps;
					}
				}
			}
			Check(rootOverlaps>0&&menuOverlaps>0&&tripleOverlaps>0,"real opening motion exercises pagination-over-menu, menu-over-theme and three-layer overlaps");
		}
		// 字体自身启动/尾段走实际 PageControl 回调和呈现 continue，不依赖其他几何动画续帧。
		{
			const bool savedFont=Inkeys::config.Experimental.Inkeys3.UI3.AllowFractionalFontSize.load();
			const bool savedAnimation=UiAnimationEnabled;
			Inkeys::config.Experimental.Inkeys3.UI3.AllowFractionalFontSize=false;UiAnimationEnabled=true;
			OffscreenSnapshot fontSnapshot{ppt,wb};fontSnapshot.whiteboard.menu=0;
			unsigned fontSubmits=0;
			auto fontCallback=CreatePageControlOffscreenRenderCallback(0,[&]{return fontSnapshot;},{0,0,193,51},0.63F,
				[&](const UPDATELAYEREDWINDOWINFO& info){++fontSubmits;return info.hdcSrc?TRUE:FALSE;});
			FrameContext fontFrame;fontFrame.epoch=Inkeys::UI::RenderPipeline::GetDeviceEpoch();fontFrame.frameTime=origin+20s;
			bool baselineIdle=false;
			for(int tick=0;tick<90;++tick){fontFrame.frameTime+=16ms;if(fontCallback(fontFrame)==FrameResult::Idle){baselineIdle=true;break;}}
			Check(baselineIdle,"font-only callback baseline settles before the policy change");
			const unsigned before=fontSubmits;
			Inkeys::config.Experimental.Inkeys3.UI3.AllowFractionalFontSize=true;fontFrame.frameTime+=16ms;
			Check(fontCallback(fontFrame)==FrameResult::Continue,"font-only policy change schedules its continuous correction");
			bool idle=false;
			for(int tick=0;tick<90;++tick){fontFrame.frameTime+=16ms;if(fontCallback(fontFrame)==FrameResult::Idle){idle=true;break;}}
			Check(idle&&fontSubmits>before+2,"font-only PageControl tail submits multiple frames then returns idle");
			Inkeys::config.Experimental.Inkeys3.UI3.AllowFractionalFontSize=savedFont;UiAnimationEnabled=savedAnimation;
		}
		// 无 HWND 的故障注入走实际 GetDC/ReleaseDC/EndDraw 事务，不以数学动画冒充呈现。
		OffscreenSnapshot snapshot{ppt,wb};snapshot.whiteboard.menu=2;
		unsigned submitted=0;bool reject=true;
		auto callback=CreatePageControlOffscreenRenderCallback(0,[&]{return snapshot;},{0,0,305,80},1,
			[&](const UPDATELAYEREDWINDOWINFO& info){++submitted;Check(info.hdcSrc!=nullptr&&info.psize->cx>0,"headless sink receives real GetDC");return reject?FALSE:TRUE;});
		Inkeys::UI::RenderPipeline::FrameContext frame;frame.epoch=epoch;frame.frameTime=origin;
		Check(callback(frame)==FrameResult::Retry,"failed final sink keeps a pending transaction");
		reject=false;frame.frameTime+=20ms;Check(callback(frame)!=FrameResult::Retry&&submitted>=2,"successful retry uses production transaction");
		for(int i=0;i<45;++i){frame.frameTime+=20ms;(void)callback(frame);}
		const auto beforeIdentityOnly=submitted;++snapshot.ppt.targetRevision;reject=true;frame.frameTime+=20ms;
		Check(callback(frame)==FrameResult::Retry&&submitted==beforeIdentityOnly+1,
			"same-text business revision still waits for an actual successful presentation");
		reject=false;frame.frameTime+=20ms;Check(callback(frame)!=FrameResult::Retry,"identity-only presentation retries safely");
		{
			PptState standalone; // 正常菜单像素与交互基线属于独立白板，活动放映另用显式反例覆盖。
			SurfaceState state;auto content=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,standalone,wb);content.menu=0;
			state.scene.ConfigurePagination(content);state.scene.SetBounds({0,0,305,80},1);state.scene.SetOpacity(1,0);
			auto time=origin+2s;for(int i=0;i<=45;++i)(void)state.scene.Advance(time+i*20ms);time+=900ms;
			bool fail=false;RECT actualDirty{};SIZE actualViewport{};auto testEpoch=epoch;
			std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)> sink=[&](const auto& info){
				actualDirty=info.prcDirty?*info.prcDirty:RECT{0,0,info.psize->cx,info.psize->cy};actualViewport=*info.psize;return fail?FALSE:TRUE;};
			const auto present=[&](bool full){
				FrameContext context;context.epoch=testEpoch;context.frameTime=time;
				(void)state.scene.Advance(time);const auto bounds=state.scene.PresentationBounds();
				const SIZE size{bounds.right-bounds.left,bounds.bottom-bounds.top};
				state.backingCapacity={(std::max)(state.backingCapacity.cx,size.cx),(std::max)(state.backingCapacity.cy,size.cy)};
				const auto result=PresentPageFrame(0,state,nullptr,context,bounds,state.backingCapacity,full,false,state.scene.AnimationActive(),&sink);
				if(result.status==PresentStatus::Success&&result.pixelsSubmitted)state.scene.CommitPresented();
				return result;
			};
			struct TargetPixels {UINT width=0,height=0;std::vector<BYTE> bytes;};
			const auto readScenePixels=[&](ID2D1DeviceContext* dc){
				TargetPixels result;ComPtr<ID2D1Image> image;dc->GetTarget(&image);ComPtr<ID2D1Bitmap1> bitmap,cpu;
				if(!image||FAILED(image.As(&bitmap)))return result;
				const auto size=bitmap->GetPixelSize();const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
				if(FAILED(dc->CreateBitmap(size,nullptr,0,&props,&cpu))||FAILED(cpu->CopyFromBitmap(nullptr,bitmap.Get(),nullptr)))return result;
				D2D1_MAPPED_RECT mapped{};if(FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped)))return result;
				result.width=size.width;result.height=size.height;result.bytes.resize(static_cast<std::size_t>(size.width)*size.height*4);
				for(UINT y=0;y<size.height;++y)std::copy_n(mapped.bits+y*mapped.pitch,size.width*4,result.bytes.data()+static_cast<std::size_t>(y)*size.width*4);
				cpu->Unmap();return result;
			};
			const auto readPixels=[&]{return readScenePixels(state.frameTarget->DeviceContext());};
			Check(present(true).status==PresentStatus::Success,"initial real transaction commits");
			const auto committed=state.scene.PresentedGeneration();Check(state.scene.HitTest({265,40})==5,"committed More hit is available");
			content.menu=2;state.scene.ConfigurePagination(content);time+=20ms;(void)state.scene.Advance(time);
			const auto pose=state.scene.PresentationBounds();fail=true;
			Check(present(true).status==PresentStatus::Retry,"actual final-submit failure is reported");
			const auto afterFailure=state.scene.PresentationBounds();
			Check(state.scene.PresentedGeneration()==committed&&state.scene.HitTest({265,40})==5,"failed present preserves the committed generation and hit");
			Check(state.scene.IsInvalidated(),"failed present retains dirty work");
			Check(EqualRect(&pose,&afterFailure),"Render after Advance does not advance the same batch twice");
			hiddenTestBlockedResourceSurface.store(0,std::memory_order_release);time+=20ms;
			Check(present(true).resourcesFailed&&state.scene.PresentedGeneration()==committed,"resource failure also preserves committed input");
			hiddenTestBlockedResourceSurface.store(-1,std::memory_order_release);fail=false;time+=20ms;
			Check(present(true).status==PresentStatus::Success&&state.scene.PresentedGeneration()>committed,"successful retry publishes the new input frame");
			for(int i=1;i<=45;++i)(void)state.scene.Advance(time+i*20ms);time+=900ms;(void)present(true);
			const auto beforePage=readPixels();
			content.currentPage=L"3";state.scene.ConfigurePagination(content);state.scene.SetOpacity(1,0);
			const auto openBounds=state.scene.PresentationBounds();
			time+=20ms;Check(present(false).status==PresentStatus::Success,"open panel page update uses a real partial transaction");
			// 管线给出的实际提交范围（ULW prcDirty）只覆盖页码按钮。
			const auto pageDamage=actualDirty;
			Check(pageDamage.right-pageDamage.left<(openBounds.right-openBounds.left)/3
				&&pageDamage.bottom-pageDamage.top<(openBounds.bottom-openBounds.top)/2,
				"page-only update with both panels open keeps damage bounded to the page button");
			const auto afterPage=readPixels();std::size_t changedInside=0,changedOutside=0;
			if(beforePage.width==afterPage.width&&beforePage.height==afterPage.height&&beforePage.bytes.size()==afterPage.bytes.size()){
				for(UINT y=0;y<beforePage.height;++y)for(UINT x=0;x<beforePage.width;++x){
					const auto offset=(static_cast<std::size_t>(y)*beforePage.width+x)*4;
					if(!std::equal(beforePage.bytes.begin()+offset,beforePage.bytes.begin()+offset+4,afterPage.bytes.begin()+offset)){
						if(x>=static_cast<UINT>(actualDirty.left)&&x<static_cast<UINT>(actualDirty.right)&&y>=static_cast<UINT>(actualDirty.top)&&y<static_cast<UINT>(actualDirty.bottom))++changedInside;else ++changedOutside;
					}
				}
			}
			Check(changedInside>0&&changedOutside==0,"real partial page text pixels change while the open menu, theme and backing remainder stay intact");
			state.scene.ConfigurePagination(content);state.scene.SetOpacity(1,0);
			Check(!state.scene.IsInvalidated(),"identical content and settled opacity do not request another frame");
			{
				// 比较真实 SVG/文字像素，而不只断言菜单按钮的 enabled 标志。
				const auto rowPixels=[&]{
					const auto pixels=readPixels();const auto bounds=state.scene.PresentationBounds();
					const auto row=state.scene.Layout().buttons[6].localPixels;
					std::vector<BYTE> result;
					for(LONG y=row.top;y<row.bottom;++y)for(LONG x=row.left;x<row.right;++x){
						const LONG px=x-bounds.left,py=y-bounds.top;
						if(px<0||py<0||static_cast<UINT>(px)>=pixels.width||static_cast<UINT>(py)>=pixels.height)return std::vector<BYTE>{};
						const auto offset=(static_cast<std::size_t>(py)*pixels.width+px)*4;
						result.insert(result.end(),pixels.bytes.begin()+offset,pixels.bytes.begin()+offset+4);
					}
					return result;
				};
				const auto settle=[&]{for(int i=1;i<=60;++i)(void)state.scene.Advance(time+i*20ms);time+=1200ms;
					return present(true).status==PresentStatus::Success;};
				Check(state.scene.HitTest({265,-64})==7,"standalone whiteboard Minimize is available");
				const auto normal=rowPixels();
				Check(state.scene.PointerMove({265,-64}).hover==7&&state.scene.PointerDown({265,-64}).pressed==7,
					"enabled Minimize uses shared hover and press ownership");
				time+=20ms;(void)present(true);
				auto hiddenShow=ppt;hiddenShow.presentationVisible=false;hiddenShow.presentationActive=true;
				auto liveBoard=wb;liveBoard.menu=content.menu;
				const auto liveContent=BuildPageContent(0,WorkspaceMode::WhiteboardExpanded,hiddenShow,liveBoard);
				state.scene.ConfigurePagination(liveContent);
				Check(settle()&&state.scene.Layout().buttons[6].enabled&&state.scene.HitTest({265,-64})==7,
					"live PPT keeps whiteboard Minimize enabled and hittable");
				Check(state.scene.PointerUp({265,-64}).clicked==7,"starting PPT during a Minimize press preserves its click");
				(void)state.scene.PointerLeave();
				Check(settle()&&!normal.empty()&&rowPixels()==normal,"live PPT keeps the normal Minimize icon and text pixels");
				Check(state.scene.PointerMove({265,-64}).hover==7&&state.scene.PointerDown({265,-64}).pressed==7,
					"live PPT permits Minimize hover and press");
				state.scene.ConfigurePagination(content);
				Check(settle()&&state.scene.PointerUp({265,-64}).clicked==7,"ending PPT during a Minimize press preserves its click");
				(void)state.scene.PointerLeave();
				Check(settle()&&rowPixels()==normal,"Minimize settles to its original pixels after PPT ends");
			}
			const auto gapAlpha=[&](const TargetPixels& pixels){
				const auto bounds=state.scene.PresentationBounds();const LONG x=77-bounds.left,y=40-bounds.top;
				return x>=0&&y>=0&&static_cast<UINT>(x)<pixels.width&&static_cast<UINT>(y)<pixels.height
					?static_cast<unsigned>(pixels.bytes[(static_cast<std::size_t>(y)*pixels.width+x)*4+3]):0U;
			};
			const unsigned fullAlpha=gapAlpha(afterPage);
			state.scene.SetOpacity(0.5,0.3);time+=20ms;(void)present(false);
			state.scene.SetOpacity(0.5,0);Check(present(false).status==PresentStatus::Success,"zero-duration same-target opacity snap submits the current frame");
			const unsigned snappedAlpha=gapAlpha(readPixels());
			Check(fullAlpha>100&&std::abs(static_cast<int>(snappedAlpha*2)-static_cast<int>(fullAlpha))<=2,
				"explicit zero-duration opacity snap finishes an unsettled same-target animation");
			state.scene.SetOpacity(1,0);(void)present(false);
			const SIZE largeBacking=state.backingCapacity;
			content.menu=0;state.scene.ConfigurePagination(content);
			for(int i=1;i<=45;++i)(void)state.scene.Advance(time+i*20ms);time+=900ms;(void)present(true);
			Check(state.backingCapacity.cx==largeBacking.cx&&state.backingCapacity.cy==largeBacking.cy,"closing keeps only backing capacity");
			state.scene.PointerMove({40,40});time+=20ms;
			Check(present(false).status==PresentStatus::Success,"closed toolbar hover uses real partial transaction");
			Check(actualDirty.right-actualDirty.left<actualViewport.cx/2&&actualViewport.cy<largeBacking.cy,
				"closed hover clips work before drawing instead of clearing the high-water bitmap");
			const auto pagePixels=[&] {
				auto* dc=state.frameTarget->DeviceContext();ComPtr<ID2D1Image> image;dc->GetTarget(&image);ComPtr<ID2D1Bitmap1> bitmap,cpu;
				if(!image||FAILED(image.As(&bitmap)))return 0U;
				const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
				if(FAILED(dc->CreateBitmap(bitmap->GetPixelSize(),nullptr,0,&props,&cpu))||FAILED(cpu->CopyFromBitmap(nullptr,bitmap.Get(),nullptr)))return 0U;
				D2D1_MAPPED_RECT mapped{};if(FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped)))return 0U;
				const auto bounds=state.scene.PresentationBounds();unsigned count=0;
				for(int y=7;y<73;++y)for(int x=82;x<148;++x){const auto* p=mapped.bits+(y-bounds.top)*mapped.pitch+(x-bounds.left)*4;
					if(p[0]>120&&p[1]>120&&p[2]>120)++count;}
				cpu->Unmap();return count;
			};
			for(const bool epochChange:{false,true}){
				state.scene.PointerMove({190,40});time+=20ms;(void)state.scene.Advance(time);
				Check(state.scene.IsInvalidated()&&!state.scene.Frame().FullPending(),"rebuild starts with only partial hover damage");
				if(epochChange)++testEpoch.generation;else state.backingCapacity.cx+=23;
				Check(present(true).status==PresentStatus::Success&&pagePixels()>10,
					"new target or epoch redraws the entire viewport despite partial preexisting damage");
				state.scene.PointerLeave();time+=20ms;(void)present(false);
			}
			for(int i=1;i<=280;++i)(void)state.scene.Advance(time+i*20ms);time+=5600ms;
			{
				// 真实调度回调提供诊断 TLS；两次热态呈现继续使用同一 epoch、几何和高水位位图。
				Inkeys::UI::RenderPipeline::Scheduler scheduler;std::atomic_bool completed=false;
				bool transactionOk=false,reused=false,diagnosticsAvailable=false;
				const bool capture=scheduler.ConfigureRawCapture(16);
				const bool started=capture&&scheduler.Start([&](auto now){FrameContext context;context.epoch=testEpoch;context.frameTime=now;return context;});
				const bool registered=started&&scheduler.Register(Client::PptBottomLeft,[&](const FrameContext&){
					UiFrameLightingSnapshot light;light.edgeLightingEnabled=light.cursorLightVisible=true;
					light.cursorLight=D2D1::Point2F(40,40);light.cursorRadius=120;light.cursorIntensity=1;
			state.frameTarget->BoundRenderer()->SetFrameLightingSnapshot(light, Inkeys::UI::Bar::GetBarEdgeLightingEnabled());
					auto* diagnostics=Inkeys::UI::RenderPipeline::CurrentFrameDiagnostics();diagnosticsAvailable=diagnostics!=nullptr;
					transactionOk=true;
					for(int warm=0;warm<3;++warm){state.scene.Invalidate();transactionOk&=present(false).status==PresentStatus::Success;}
					auto* context=state.frameTarget->DeviceContext();auto* gdi=state.frameTarget->GdiInteropRenderTarget();
					const auto before=diagnostics?diagnostics->light:Inkeys::UI::RenderPipeline::LightingDiagnostics{};
					for(int sample=0;sample<2;++sample){state.scene.Invalidate();transactionOk&=present(false).status==PresentStatus::Success;}
					reused=diagnostics&&state.frameTarget->DeviceContext()==context&&state.frameTarget->GdiInteropRenderTarget()==gdi
						&&diagnostics->light.roundedParentCreate==before.roundedParentCreate
						&&diagnostics->light.geometryParentCreate==before.geometryParentCreate
						&&diagnostics->light.roundedParentHit>before.roundedParentHit;
					completed.store(true,std::memory_order_release);return FrameResult::Idle;
				});
				if(registered){const auto deadline=std::chrono::steady_clock::now()+5s;
					while(!completed.load(std::memory_order_acquire)&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(1ms);}
				scheduler.Stop();
				Check(registered&&completed.load(std::memory_order_acquire)&&transactionOk&&diagnosticsAvailable,
					"hot reuse probe executes real scheduled GetDC transactions with production diagnostics");
				Check(reused,"closed high-water target reuses context and rounded masks across repeated hot presentations");
			}
			state.scene.SuspendForIdle(time);const auto sleeping=state.scene.PresentationBounds();
			content.menu=2;state.scene.ConfigurePagination(content);time+=10s;(void)state.scene.Advance(time);
			const auto resumed=state.scene.PresentationBounds();Check(EqualRect(&sleeping,&resumed),"first frame after long idle resumes at zero UI3 dt");
			time+=20ms;(void)state.scene.Advance(time);const auto moving=state.scene.PresentationBounds();
			Check(!EqualRect(&resumed,&moving),"shared clock advances on the following batch");
			for(int i=1;i<=45;++i)(void)state.scene.Advance(time+i*20ms);time+=900ms;(void)present(true);
			const auto beforeExit=state.scene.Layout();
			const auto samePaginationMembers=[&](const auto& layout){
				if(layout.buttons.size()!=beforeExit.buttons.size())return false;
				for(std::size_t i=0;i<5;++i)if(!layout.buttons[i].identity||layout.buttons[i].identity!=beforeExit.buttons[i].identity)return false;
				return true;
			};
			auto compact=BuildPageContent(0,WorkspaceMode::PptCompact,ppt,{});state.scene.ConfigurePagination(compact,LayoutTransitionDurationSeconds());
			time+=20ms;(void)state.scene.Advance(time);const auto middle=state.scene.Layout();
			Check(middle.buttons[4].visible&&!middle.buttons[4].enabled,"outgoing More remains drawable while the new PPT layout cannot activate it");
			const auto& outgoingMore=middle.buttons[4];const auto& outgoingNext=middle.buttons[3];
			Check(samePaginationMembers(middle)&&outgoingMore.localPixels.right-outgoingMore.localPixels.left>=ButtonTwoSideDip
				&&outgoingMore.localPixels.bottom-outgoingMore.localPixels.top>=ButtonTwoSideDip
				&&outgoingMore.localPixels.left>=outgoingNext.localPixels.left&&outgoingMore.drawOrder<outgoingNext.drawOrder,
				"hidden More retains its list identity and standard size while retiring below Next instead of toward an empty origin");
			Check(outgoingMore.contentOpacity>0&&outgoingMore.contentOpacity<beforeExit.buttons[4].contentOpacity,
				"hidden More continues the shared content fade rather than disappearing on the workspace switch");
			Check(present(true).status==PresentStatus::Success&&state.scene.HitTest({265,40})!=5,"intermediate transition commits the matching non-actionable hit frame");
			unsigned retired=0;const auto retiredBounds=state.scene.PresentationBounds();
			for(const auto& button:middle.buttons)if(button.id>=6&&button.visible){
				++retired;Check(!button.enabled,"outgoing popup buttons remain visible but cannot activate under PPT");
				const POINT center{(button.localPixels.left+button.localPixels.right)/2,(button.localPixels.top+button.localPixels.bottom)/2};
				const auto sample=state.scene.SamplePointer({center.x-retiredBounds.left,center.y-retiredBounds.top});
				Check(sample.background&&sample.popupBackground&&!sample.primaryBackground&&!sample.hit,
					"committed retiring popup occlusion is distinct from the draggable root background");
				Check(ShouldAcceptPageControlClientHit(WorkspaceMode::WhiteboardExpanded,sample.background,false,false,sample.popupBackground),
					"visible retiring popup cannot pass a click through to whiteboard ink");
			}
			Check(retired>0,"real shared panel closing frame is exercised before retirement completes");
			const auto rootSample=state.scene.SamplePointer({77-retiredBounds.left,25-retiredBounds.top});
			Check(rootSample.background&&rootSample.primaryBackground&&!rootSample.popupBackground,
				"same committed frame identifies the original pagination root independently");
			const auto inFlight=state.scene.Layout();const auto inFlightBounds=state.scene.PresentationBounds();
			compact.currentPage=L"8";state.scene.ConfigurePagination(compact);
			compact.backgroundRgb=0xFFFFFF;compact.pattern=2;state.scene.ConfigurePagination(compact);
			const auto retained=state.scene.Layout();const auto retainedBounds=state.scene.PresentationBounds();
			bool sameGeometry=EqualRect(&inFlightBounds,&retainedBounds)!=FALSE;
			for(std::size_t i=0;i<inFlight.buttons.size();++i)sameGeometry&=EqualRect(&inFlight.buttons[i].localPixels,&retained.buttons[i].localPixels)!=FALSE;
			Check(sameGeometry,"page and unrelated theme updates preserve all current geometry during an in-flight workspace morph");
			Check(present(false).status==PresentStatus::Success,"content update during a morph uses the current shared render pose");
			// Cubic起步阶段小于一个像素，逐批推进后验证连续运动，避免把取整平台误判为动画停止。
			for(int i=0;i<5;++i){time+=20ms;(void)state.scene.Advance(time);}const auto continued=state.scene.Layout();
			Check(state.scene.AnimationActive()&&!EqualRect(&retained.buttons[1].localPixels,&continued.buttons[1].localPixels),"the original layout morph continues across following shared frames without snapping");
			Check(continued.buttons[4].localPixels.left<middle.buttons[4].localPixels.left
				&&continued.buttons[4].localPixels.left>=continued.buttons[3].localPixels.left
				&&continued.buttons[4].contentOpacity<outgoingMore.contentOpacity,"More moves only toward Next while its shared fade advances");
			// 反向切回必须续接同一实例的当前值，不能重新入场或瞬间恢复原位。
			auto expanded=content;expanded.menu=0;state.scene.ConfigurePagination(expanded,LayoutTransitionDurationSeconds());
			(void)state.scene.Advance(time);const auto reversedMore=state.scene.Layout();
			Check(samePaginationMembers(reversedMore)&&EqualRect(&continued.buttons[4].localPixels,&reversedMore.buttons[4].localPixels)
				&&continued.buttons[4].contentOpacity==reversedMore.buttons[4].contentOpacity,"same-frame More reversal preserves the current geometry and opacity");
			for(int i=1;i<=60;++i)(void)state.scene.Advance(time+i*20ms);time+=1200ms;
			Check(present(true).status==PresentStatus::Success,"reversed More returns through the production presentation transaction");
			const auto restoredMore=state.scene.Layout();
			Check(samePaginationMembers(restoredMore)&&EqualRect(&beforeExit.buttons[4].localPixels,&restoredMore.buttons[4].localPixels)
				&&restoredMore.buttons[4].contentOpacity==1&&restoredMore.buttons[4].drawOrder>restoredMore.buttons[3].drawOrder
				&&state.scene.HitTest({265,40})==5,"re-entered whiteboard restores More in the normal list order and hit frame");
			state.scene.ConfigurePagination(compact,LayoutTransitionDurationSeconds());
			for(int i=1;i<=60;++i)(void)state.scene.Advance(time+i*20ms);time+=1200ms;
			state.frameTarget->BoundRenderer()->SetFrameLightingSnapshot({}, Inkeys::UI::Bar::GetBarEdgeLightingEnabled());
			Check(present(true).status==PresentStatus::Success,"final More retirement commits real pixels");
			const auto retiredMore=state.scene.Layout();const auto& nextRect=retiredMore.buttons[3].localPixels;
			Check(samePaginationMembers(retiredMore)&&!retiredMore.buttons[4].visible&&!retiredMore.buttons[4].enabled
				&&retiredMore.buttons[4].contentOpacity==0&&EqualRect(&retiredMore.buttons[4].localPixels,&nextRect)
				&&!state.scene.AnimationActive()&&state.scene.HitTest({(nextRect.left+nextRect.right)/2,(nextRect.top+nextRect.bottom)/2})==4,
				"settled hidden More stays a full-size member at Next with zero opacity and no hit");
			// 与直接进入 PPT 的真实 Scene 像素对照，确认隐藏成员不会在 Next 槽内留下残影。
			Scene reference;reference.ConfigurePagination(compact);reference.SetBounds(state.scene.LogicalBounds(),1);reference.SetOpacity(1,0);
			for(int i=0;i<=60;++i)(void)reference.Advance(time+i*20ms);
			const auto referenceBounds=reference.PresentationBounds();const UINT referenceWidth=referenceBounds.right-referenceBounds.left;
			const UINT referenceHeight=referenceBounds.bottom-referenceBounds.top;
			const HRESULT referenceSetup=reference.EnsureDeviceResources(testEpoch,referenceWidth,referenceHeight);
			Check(SUCCEEDED(referenceSetup),"clean PPT reference owns an independent real target");
			if(SUCCEEDED(referenceSetup)){
				auto* dc=reference.DeviceContext();auto& renderer=reference.Renderer();auto& frameTarget=reference.Target();renderer.SetFrameLightingSnapshot({}, Inkeys::UI::Bar::GetBarEdgeLightingEnabled());
				frameTarget.BeginFrame(dc,D2D1::RectF(0,0,static_cast<FLOAT>(referenceWidth),static_cast<FLOAT>(referenceHeight)));
				(void)reference.Render(dc,time+1200ms);frameTarget.FinishDrawCommands(dc);
				Check(SUCCEEDED(frameTarget.EndFrame(dc)),"clean PPT reference renders through common UI3 drawing");
				const auto actual=readPixels(),expected=readScenePixels(reference.DeviceContext());const auto actualBounds=state.scene.PresentationBounds();
				bool samePixels=EqualRect(&actualBounds,&referenceBounds)&&!actual.bytes.empty()&&!expected.bytes.empty()
					&&actual.width>=referenceWidth&&actual.height>=referenceHeight&&expected.width>=referenceWidth&&expected.height>=referenceHeight;
				if(samePixels)for(UINT y=0;y<referenceHeight;++y)for(UINT x=0;x<referenceWidth*4;++x)
					if(actual.bytes[static_cast<std::size_t>(y)*actual.width*4+x]!=expected.bytes[static_cast<std::size_t>(y)*expected.width*4+x])samePixels=false;
				Check(samePixels,"retired More pixels match direct PPT with no residual icon or label");
			}
		}
		{
			Scene surface;surface.ConfigurePagination(BuildPageContent(0,WorkspaceMode::PptCompact,ppt,{}));surface.SetBounds({200,100,200+static_cast<LONG>(PptControlLongSideDip),100+static_cast<LONG>(PptControlShortSideDip)},1);
			for(int i=0;i<=45;++i)(void)surface.Advance(origin+20s+i*20ms);surface.CommitPresented();
			unsigned wakes=0;surface.SetHooks({{},[&]{++wakes;}});surface.SetSharedLightingSubscribed(true);
			Inkeys::UI::UI3::SurfaceSharedLighting light;light.edgeLightingEnabled=light.cursorVisible=true;light.cursorIntensity=1;light.cursorRadiusPixels=30;
			light.cursorScreenX=-10000;light.cursorScreenY=-10000;Inkeys::UI::UI3::PublishSharedLighting(light);wakes=0;
			light.cursorScreenX=-9990;Inkeys::UI::UI3::PublishSharedLighting(light);Check(wakes==0,"far cursor changes do not wake unrelated targets");
			light.cursorScreenX=205;light.cursorScreenY=120;Inkeys::UI::UI3::PublishSharedLighting(light);Check(wakes>0,"cursor entering a committed border wakes it");wakes=0;
			light.cursorScreenX=-9000;light.cursorScreenY=-9000;Inkeys::UI::UI3::PublishSharedLighting(light);Check(wakes>0,"cursor leaving wakes the previous lit border");wakes=0;
			light.cursorScreenX=-8990;Inkeys::UI::UI3::PublishSharedLighting(light);Check(wakes==0,"subsequent far cursor movement remains idle");
			{
				// 光照域：白板域的发布不唤醒桌面域订阅者，也不改变桌面域的读值。
				const auto desktopBefore=Inkeys::UI::UI3::ReadSharedLighting().revision;
				auto board=light;board.cursorScreenX=205;board.cursorScreenY=120;
				Inkeys::UI::UI3::PublishSharedLighting(board,Inkeys::UI::UI3::LightingDomain::Whiteboard);
				Check(wakes==0&&Inkeys::UI::UI3::ReadSharedLighting().revision==desktopBefore,"whiteboard lighting does not wake or change the desktop domain");
				Inkeys::UI::UI3::PublishSharedLighting({},Inkeys::UI::UI3::LightingDomain::Whiteboard);
			}
			{
				// 落笔抑制：落笔熄灭；不在表面上时进入表面才恢复；落笔时已在表面上须先离开再进入。
				Inkeys::UI::UI3::PointLightContactGate gate;
				bool ok=gate.Sample(false)&&gate.Sample(true);
				gate.ContactStarted(false);ok=ok&&!gate.Sample(false)&&gate.Sample(true)&&gate.Sample(false);
				gate.ContactStarted(true);ok=ok&&!gate.Sample(true)&&!gate.Sample(false)&&gate.Sample(true);
				Check(ok,"point light contact gate matches the desktop suspend rule");
			}
			light.primaryVisible=true;light.primaryScreenX=300;light.primaryScreenY=180;light.primaryRadiusPixels=80;
			light.cursorScreenX=240;light.cursorScreenY=150;Inkeys::UI::UI3::PublishSharedLighting(light);
			const auto sameFrame=origin+22s;(void)surface.Advance(sameFrame);
			surface.SetBounds({500,300,860,420},1.5F);const auto movedBounds=surface.PresentationBounds();
			const UINT movedWidth=movedBounds.right-movedBounds.left,movedHeight=movedBounds.bottom-movedBounds.top;
			const HRESULT movedSetup=surface.EnsureDeviceResources(epoch,movedWidth,movedHeight);
			Check(SUCCEEDED(movedSetup),"same-frame lighting move has an independent real target");
			if(SUCCEEDED(movedSetup)){
				auto* dc=surface.DeviceContext();auto& renderer=surface.Renderer();auto& frameTarget=surface.Target();
				frameTarget.BeginFrame(dc,D2D1::RectF(0,0,static_cast<FLOAT>(movedWidth),static_cast<FLOAT>(movedHeight)));
				(void)surface.Render(dc,sameFrame);frameTarget.FinishDrawCommands(dc);
				Check(SUCCEEDED(frameTarget.EndFrame(dc)),"Advance then SetBounds then Render share one clock sample");
				const auto mapped=renderer.SnapshotFrameLighting();
				Check(std::abs(mapped.primaryLight.x+movedBounds.left-light.primaryScreenX)<0.001
					&&std::abs(mapped.primaryLight.y+movedBounds.top-light.primaryScreenY)<0.001
					&&std::abs(mapped.cursorLight.x+movedBounds.left-light.cursorScreenX)<0.001
					&&std::abs(mapped.cursorLight.y+movedBounds.top-light.cursorScreenY)<0.001,
					"final same-frame origin and scale map primary and cursor light to their unchanged screen points");
			}
			surface.SetSharedLightingSubscribed(false);UiFrameLightingSnapshot manual;manual.primaryLight={12,34};manual.cursorLight={56,78};
			surface.Renderer().SetFrameLightingSnapshot(manual, Inkeys::UI::Bar::GetBarEdgeLightingEnabled());surface.SetBounds({700,400,940,480},1);(void)surface.Advance(sameFrame);
			const auto retainedLight=surface.Renderer().SnapshotFrameLighting();
			Check(retainedLight.primaryLight.x==12&&retainedLight.primaryLight.y==34&&retainedLight.cursorLight.x==56&&retainedLight.cursorLight.y==78,
				"unsubscribed offscreen lighting remains under the explicit renderer snapshot contract");
			// 与生产首次显示顺序一致：先推进、落定几何，再订阅，同一时刻直接绘制。
			surface.SetBounds({900,500,1200,600},1.25F);surface.SetSharedLightingSubscribed(true);
			const auto subscribedBounds=surface.PresentationBounds();
			const UINT subscribedWidth=subscribedBounds.right-subscribedBounds.left,subscribedHeight=subscribedBounds.bottom-subscribedBounds.top;
			const HRESULT subscribedSetup=surface.EnsureDeviceResources(epoch,subscribedWidth,subscribedHeight);
			Check(SUCCEEDED(subscribedSetup),"late same-frame subscription owns a real rendering target");
			if(SUCCEEDED(subscribedSetup)){
				auto* dc=surface.DeviceContext();auto& renderer=surface.Renderer();auto& frameTarget=surface.Target();
				frameTarget.BeginFrame(dc,D2D1::RectF(0,0,static_cast<FLOAT>(subscribedWidth),static_cast<FLOAT>(subscribedHeight)));
				(void)surface.Render(dc,sameFrame);frameTarget.FinishDrawCommands(dc);
				Check(SUCCEEDED(frameTarget.EndFrame(dc)),"late subscription renders without advancing the shared clock again");
				const auto mapped=renderer.SnapshotFrameLighting();
				Check(std::abs(mapped.primaryLight.x+subscribedBounds.left-light.primaryScreenX)<0.001
					&&std::abs(mapped.primaryLight.y+subscribedBounds.top-light.primaryScreenY)<0.001
					&&std::abs(mapped.cursorLight.x+subscribedBounds.left-light.cursorScreenX)<0.001
					&&std::abs(mapped.cursorLight.y+subscribedBounds.top-light.cursorScreenY)<0.001,
					"first subscribed render maps both lights immediately despite same-frame Advance deduplication");
			}
			surface.Reset();wakes=0;light.cursorScreenX=205;light.cursorScreenY=120;Inkeys::UI::UI3::PublishSharedLighting(light);
			Check(wakes==0,"reset removes the old target lighting subscription and hooks");
		}
		{
			// 真正的 native adapter：命中失败且 capture ticket 为 0，也必须退休租约；不创建窗口。
			auto& client=pointerClients[0];const auto savedContext=client.touchContext;
			const auto savedRoute=client.touchRoute;const auto savedGeneration=client.touchGeneration;
			const HWND identity=reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x7fff0001));
			RegisterNativeTouchInput(0,identity);
			const PointerInput::Touch::Identity route{identity,client.touchContext.registration,++client.touchContext.nextGeneration};
			client.touchContext.identity=route;client.touchContext.active=client.touchContext.preparing=true;
			PointerInput::Touch::Packet packet;packet.kind=PointerInput::Kind::Down;packet.origin=identity;
			packet.input.dwFlags=TOUCHEVENTF_DOWN|TOUCHEVENTF_PRIMARY;packet.input.dwID=1;
			packet.input.hSource=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(0x6));packet.messageTime=GetTickCount();packet.tick=GetTickCount64();
			Check(!DeliverTouch(&client,packet,route),"real native Touch adapter rejects an unpresented target before business Down");
			Check(client.touchRoute==route,"rejected adapter Down retains its identity for native rollback");
			PointerInput::Touch::Cancel(client.touchContext,route);
			PointerInput::MouseChannel following;
			const bool reclaimed=following.BeginTouch(1);
			Check(!client.touchContext.active&&!client.session.Active()&&reclaimed,
				"zero-capture rejected native Touch releases its lease for the following window");
			if(reclaimed)following.EndTouch(1);
			PointerInput::Touch::RetireTarget(identity);client.touchContext=savedContext;
			client.touchRoute=savedRoute;client.touchGeneration=savedGeneration;
		}
		{
			// 直接驱动与共享 worker 注册的同一个 handler/tick；不创建 HWND 或调用真实 PPT。
			const bool wasInitialized=initialized.load(std::memory_order_acquire);
			const auto oldPpt=publishedPpt;
			const auto oldInput=InputSnapshot(0);auto oldSurface=std::move(surfaces[0]);surfaces[0]=SurfaceState{};
			const auto oldPptCallbacks=pptCallbacks;
			const auto oldRevision=publishedRevision.load(std::memory_order_acquire);
			std::array<PptDragCommitTracker,2> oldDragTrackers;{std::scoped_lock lock(dragCommitMutex);oldDragTrackers=dragCommitTrackers;}
			unsigned pptNext=0,whiteboardNext=0;
			pptCallbacks.nextPage=[&](const auto&, std::uint64_t){++pptNext;};
			pptCallbacks.repeatPage=[&](bool next, std::uint64_t, const Business::PptSessionToken&, std::uint64_t) {
				if (next) ++pptNext;
			};
			publishedPpt=ppt;publishedPpt.layout.session=101;publishedPpt.longPressEnabled=true;
			{std::scoped_lock lock(inputSnapshotMutex);CommitInputPresentationLocked(0,WorkspaceMode::PptCompact,{},true,false,publishedPpt.layout.session);}
			initialized.store(true,std::memory_order_release);
			Inkeys::UI::UI3::SurfaceInputEvent event;event.message=WM_LBUTTONDOWN;event.hitButtonId=4;
			event.logicalPointValid=event.captureOwned=true;event.logicalPoint={140,20};
			event.semanticRevision=InputSnapshot(0).semanticRevision;
			InputRegistrationContext registration{0,inputLifecycle.load(std::memory_order_acquire)};
			void* const context=&registration;
			event.hitButtonId=0;event.logicalPoint={400,-60};event.backgroundHit=false;
			PageControlInputEvent(event,context);
			Check(!surfaces[0].dragPending&&!surfaces[0].dragging,"retiring popup background cannot begin PPT pair drag on the real worker handler");
			event.logicalPoint={50,20};event.backgroundHit=true;PageControlInputEvent(event,context);
			Check(surfaces[0].dragPending,"committed PPT root background still begins ordinary pair drag");
			event.message=WM_LBUTTONUP;PageControlInputEvent(event,context);
			event.message=WM_LBUTTONDOWN;event.hitButtonId=3;event.backgroundHit=false;PageControlInputEvent(event,context);
			Check(surfaces[0].dragPending,"explicit page button retains its PPT drag behavior");
			event.message=WM_CANCELMODE;PageControlInputEvent(event,context);
			event.message=WM_LBUTTONDOWN;event.hitButtonId=4;event.logicalPoint={140,20};
			PageControlInputEvent(event,context);Check(pptNext==1,"PPT pointer Down invokes its own workspace action");
			publishedPpt.currentPage=8;++publishedPpt.targetRevision;
			{std::scoped_lock lock(inputSnapshotMutex);CommitInputPresentationLocked(0,WorkspaceMode::PptCompact,{},true,false,publishedPpt.layout.session);}
			Check(InputSnapshot(0).semanticRevision==event.semanticRevision,"PPT page revisions preserve the session input identity");
			const auto repeatTime=surfaces[0].pressStarted+surfaces[0].repeatTiming.initialDelay;
			(void)PageControlInputTick(repeatTime,context);Check(pptNext==2,"PPT repeat survives normal page revisions");
			{
				const auto savedRecovery=publishedPpt.recovery;
				const auto savedPointerRevision=pointerClients[0].pressRevision;
				const auto savedNavigation=lastControlNavigation.load(std::memory_order_acquire);
				const auto savedActivity=idleFade[0].activity.load(std::memory_order_acquire);
				const auto savedExternalTurn=idleFade[0].consumedExternalTurn.load(std::memory_order_acquire);
				const auto savedPptNext=pptNext;
				const auto savedPressed=idleFade[0].pressed.load(std::memory_order_acquire);
				const auto savedHovered=idleFade[0].hovered.load(std::memory_order_acquire);
				PptDragCommitTracker savedDragTracker;
				{std::scoped_lock lock(dragCommitMutex);savedDragTracker=dragCommitTrackers[0];}
				auto savedSurface=std::move(surfaces[0]);
				auto& state=surfaces[0];
				state=SurfaceState{};
				InputPresentation savedPresentation;
				std::uint64_t savedSemanticCounter,savedPressCounter;
				{
					std::scoped_lock lock(inputSnapshotMutex);
					savedPresentation=inputPresentations[0];
					savedSemanticCounter=inputSemanticRevision;
					savedPressCounter=inputPressRevision;
				}
				const auto commitInput=[&]{
					std::scoped_lock lock(inputSnapshotMutex);
					CommitInputPresentationLocked(0,savedPresentation.mode,savedPresentation.budget,
						savedPresentation.visible,savedPresentation.locked,publishedPpt.layout.session,
						publishedPpt.layout.epoch,publishedPpt.recovery,savedPresentation.nativePublicationRevision,IsPptEndPage(publishedPpt));
				};
				// 复用离屏场景的配置与提交入口，所有事件从对应的已提交命中帧采样。
				const auto commitScene=[&](auto time){
					const auto content=BuildPageContent(0,WorkspaceMode::PptCompact,publishedPpt,{},BarSizeMode::Large);
					Check(state.scene.ConfigurePagination(content),"PPT recovery fixture configures pagination");
					(void)state.scene.Advance(time,true);
					state.scene.CommitPresented();
				};
				Check(state.scene.SetBounds({200,100,200+static_cast<LONG>(PptControlLongSideDip),
					100+static_cast<LONG>(PptControlShortSideDip)},1),"PPT recovery fixture sets surface bounds");
				commitScene(origin+2s);
				POINT nextPoint{},previousPoint{};
				const bool nextPointFound=state.scene.CommittedButtonPoint(NextWidget,nextPoint);
				const bool previousPointFound=state.scene.CommittedButtonPoint(PreviousWidget,previousPoint);
				Check(nextPointFound&&previousPointFound,"normal PPT frame has two enabled direction buttons");
				const auto sampleAt=[&](POINT screen){
					const auto bounds=state.scene.PresentationBounds();
					return state.scene.SamplePointer({screen.x-bounds.left,screen.y-bounds.top});
				};
				const auto normalHit=sampleAt(nextPoint);
				Check(normalHit.valid&&normalHit.hit==NextWidget,"normal PPT frame samples an eligible Next Down");
				auto queuedDown=event;
				queuedDown.hitButtonId=normalHit.hit;queuedDown.logicalPoint=normalHit.logical;
				queuedDown.logicalPointValid=normalHit.valid;queuedDown.screenPoint=nextPoint;
				queuedDown.presentedRevision=normalHit.revision;
				PageControlInputEvent(queuedDown,context);
				const auto pressStarted=state.pressStarted;
				const auto nextRepeat=pressStarted+state.repeatTiming.initialDelay;
				const auto pressedPptNext=pptNext;
				Check(pressedPptNext==savedPptNext+1&&state.pointerActive&&pressStarted.time_since_epoch().count()!=0,
					"normal sampled Down starts the long press and invokes Next");
				pointerClients[0].pressRevision=savedPresentation.pressRevision;
				const PptRecovery::State recovering{PptRecovery::Kind::Recovering,publishedPpt.layout.session,publishedPpt.targetRevision,1,false,true};
				publishedPpt.recovery=recovering;
				// 未提交新帧时，旧按压仍有效；真实故障拒绝新 Down，例行换页准备不拒绝（见后文 fresh Down）。
				Check(NativePointerCurrent(0),"PPT press survives live recovery before the frame commits");
				publishedPpt.recovery.ordinaryPreparation=false;
				PageControlInputEvent(queuedDown,context);
				Check(pptNext==pressedPptNext&&state.pressStarted==pressStarted,
					"new PPT Down is rejected when a real recovery starts before the frame commits");
				publishedPpt.recovery=recovering;
				commitScene(origin+3s);
				commitInput();
				const auto recoveringInput=InputSnapshot(0);
				Check(recoveringInput.semanticRevision!=queuedDown.semanticRevision
					&&recoveringInput.pressRevision==savedPresentation.pressRevision&&recoveringInput.pptRecovery==recovering
					&&!recoveringInput.nativePending&&recoveringInput.visible&&!recoveringInput.locked,
					"PPT recovery frame advances Down admission but preserves the accepted press revision");
				Check(NativePointerCurrent(0),"PPT press survives the committed page recovery frame");
				const auto inside=sampleAt(nextPoint);
				const auto outside=sampleAt(previousPoint);
				Check(inside.valid&&inside.hit==NextWidget&&inside.revision!=normalHit.revision
					&&state.scene.CommittedButtonContains(NextWidget,inside.logical),
					"ordinary preparation keeps Next clickable with its committed geometry");
				Check(outside.valid&&outside.hit==PreviousWidget&&!state.scene.CommittedButtonContains(NextWidget,outside.logical)
					&&state.scene.CommittedButtonContains(PreviousWidget,outside.logical),
					"ordinary preparation keeps Previous clickable outside Next geometry");
				auto move=queuedDown;
				move.message=WM_MOUSEMOVE;move.hitButtonId=inside.hit;move.touch=true;
				move.logicalPoint=inside.logical;move.logicalPointValid=inside.valid;move.presentedRevision=inside.revision;
				publishedPpt.recovery.kind=PptRecovery::Kind::Failed;
				Check(!NativePointerCurrent(0),"PPT press is invalidated by a canvas fault");
				publishedPpt.recovery=savedRecovery;
				Check(NativePointerCurrent(0),"PPT press remains current after page recovery clears");
				PageControlInputEvent(move,context);
				Check(state.pointerActive&&state.pressStarted==pressStarted,
					"queued Move inside Next keeps the long press after live recovery clears");
				(void)PageControlLongPressTick(nextRepeat,context);
				Check(pptNext==pressedPptNext+1,"PPT repeat continues after consuming the recovery frame Move");
				publishedPpt.recovery=recovering;
				(void)PageControlLongPressTick(state.lastRepeat+state.repeatTiming.repeatInterval,context);
				Check(pptNext==pressedPptNext+2&&state.pressStarted==pressStarted,
					"PPT repeat continues while live recovery is routine");
				move.logicalPoint=outside.logical;move.logicalPointValid=outside.valid;
				move.screenPoint=previousPoint;move.hitButtonId=outside.hit;move.presentedRevision=outside.revision;
				PageControlInputEvent(move,context);
				Check(state.pressStarted.time_since_epoch().count()==0,
					"Move outside Next stops the long press during recovery");
				auto cancel=queuedDown;cancel.message=WM_CANCELMODE;
				PageControlInputEvent(cancel,context);
				const auto beforeStaleDown=pptNext;
				PageControlInputEvent(queuedDown,context);
				Check(pptNext==beforeStaleDown&&!state.pointerActive&&state.pressStarted.time_since_epoch().count()==0,
					"queued normal-frame button Down cannot start a press on the committed recovery frame");
				POINT dragPoint{};
				const bool dragPointFound=state.scene.CommittedButtonPoint(DragWidget,dragPoint);
				const auto dragHit=sampleAt(dragPoint);
				Check(dragPointFound&&dragHit.valid&&dragHit.hit==DragWidget&&dragHit.revision==inside.revision,
					"committed PPT recovery frame still hits the drag handle");
				auto dragDown=queuedDown;
				dragDown.semanticRevision=recoveringInput.semanticRevision;dragDown.presentedRevision=dragHit.revision;
				dragDown.hitButtonId=dragHit.hit;dragDown.logicalPoint=dragHit.logical;
				dragDown.logicalPointValid=dragHit.valid;dragDown.screenPoint=dragPoint;
				const auto savedLayout=publishedPpt.layout;
				const auto savedPublication=publishedRevision.load();
				const auto savedDirect=directMoveRevision.load();
				const auto savedBudget=groupLayoutBudget;
				NativePairMove savedNativeMove;
				{std::scoped_lock lock(nativePairMoveMutex);savedNativeMove=nativePairMoves[0];}
				std::uint64_t savedHandOff;
				{
					std::scoped_lock lock(dragCommitMutex);
					savedHandOff=handedOffDragVersions[0];
					dragCommitTrackers[0]={};
				}
				const auto savedPositionCallback=pptCallbacks.commitPosition;
				pptCallbacks.commitPosition={};
				const bool savedMonitor=hiddenTestMonitorEnabled.exchange(true);
				const auto savedDpi=hiddenTestDpi.exchange(USER_DEFAULT_SCREEN_DPI);
				const auto savedUi=hiddenTestUiScale.exchange(1.5F);
				PageControlInputEvent(dragDown,context);
				{
					std::scoped_lock lock(dragCommitMutex);
					Check(state.pointerActive&&(state.dragPending||state.dragging)&&pptNext==beforeStaleDown
						&&state.pressedPptRecovery==recovering&&dragCommitTrackers[0].ownsLayout
						&&!dragCommitTrackers[0].released&&!dragCommitTrackers[0].pending,
						"current recovery-frame drag handle Down starts tracking before any displacement");
				}
				// 只清除实时恢复，模拟同一场次的 Up 先于清除帧提交到达。
				publishedPpt.recovery=savedRecovery;
				auto dragUp=dragDown;dragUp.message=WM_LBUTTONUP;
				dragUp.screenPoint.x+=120;dragUp.screenPoint.y-=70;
				PageControlInputEvent(dragUp,context);
				{
					std::scoped_lock lock(dragCommitMutex);
					const auto& released=dragCommitTrackers[0];
					Check(!state.pointerActive&&!state.dragPending&&!state.dragging&&pptNext==beforeStaleDown
						&&released.ownsLayout&&released.released&&released.pending&&released.persistencePending
						&&released.revision>savedDirect&&publishedPpt.layout.pairVersions[0]==released.revision
						&&!SameDragPairPosition(0,released.layout,savedLayout)&&publishedRevision.load()==savedPublication+1,
						"drag Up after recovery clears publishes the last displacement and requests position persistence");
					dragCommitTrackers[0]=savedDragTracker;
					handedOffDragVersions[0]=savedHandOff;
				}
				{std::scoped_lock lock(nativePairMoveMutex);nativePairMoves[0]=savedNativeMove;}
				publishedPpt.layout=savedLayout;
				publishedRevision.store(savedPublication);
				directMoveRevision.store(savedDirect);
				groupLayoutBudget=savedBudget;
				pptCallbacks.commitPosition=savedPositionCallback;
				hiddenTestMonitorEnabled.store(savedMonitor);
				hiddenTestDpi.store(savedDpi);
				hiddenTestUiScale.store(savedUi);
				commitScene(origin+4s);
				commitInput();
				const auto clearedInput=InputSnapshot(0);
				const auto clearedHit=sampleAt(nextPoint);
				Check(clearedInput.semanticRevision!=queuedDown.semanticRevision
					&&clearedInput.semanticRevision!=recoveringInput.semanticRevision
					&&clearedInput.pressRevision==savedPresentation.pressRevision&&clearedInput.pptRecovery==savedRecovery
					&&!clearedInput.nativePending&&clearedHit.valid&&clearedHit.hit==NextWidget&&clearedHit.revision!=inside.revision,
					"cleared PPT frame restores the Next hit and raw recovery but retires the old Down revision");
				PageControlInputEvent(queuedDown,context);
				Check(pptNext==beforeStaleDown&&!state.pointerActive&&state.pressStarted.time_since_epoch().count()==0,
					"queued normal-frame Down is rejected after both recovery commits");

				auto freshDown=queuedDown;
				freshDown.semanticRevision=clearedInput.semanticRevision;freshDown.presentedRevision=clearedHit.revision;
				freshDown.logicalPoint=clearedHit.logical;freshDown.logicalPointValid=clearedHit.valid;
				PageControlInputEvent(freshDown,context);
				Check(pptNext==beforeStaleDown+1&&state.pointerActive&&state.pressStarted.time_since_epoch().count()!=0,
					"fresh Next Down establishes an active press after recovery");
				PageControlInputEvent(cancel,context);
				publishedPpt.recovery=recovering;
				PageControlInputEvent(freshDown,context);
				Check(pptNext==beforeStaleDown+2&&state.pointerActive,
					"ordinary page preparation accepts a new Next Down before its frame commits");
				const auto faultRepeat=state.pressStarted+state.repeatTiming.initialDelay;
				const auto beforeFault=pptNext;
				publishedPpt.recovery=recovering;publishedPpt.recovery.ordinaryPreparation=false;
				(void)PageControlLongPressTick(faultRepeat,context);
				Check(pptNext==beforeFault&&state.pressStarted.time_since_epoch().count()==0,
					"actual recovery retry stops the next repeat before native pointer cancellation");
				publishedPpt.recovery=savedRecovery;
				PageControlInputEvent(cancel,context);

				// 使用已提交场景采样按下和抬起，核验准备中、就绪后及缺总数的结束图标。
				const auto beforeEnd=publishedPpt;
				const auto savedPrevious=pptCallbacks.previousPage;
				unsigned previousCalls=0;
				pptCallbacks.previousPage=[&](const auto&, std::uint64_t){++previousCalls;};
				const auto clickDirection=[&](bool next){
					const auto point=next?nextPoint:previousPoint;
					const auto hit=sampleAt(point);
					Check(hit.valid&&hit.hit==(next?NextWidget:PreviousWidget),"committed end-screen arrow is clickable");
					auto click=queuedDown;
					click.semanticRevision=InputSnapshot(0).semanticRevision;click.presentedRevision=hit.revision;
					click.hitButtonId=hit.hit;click.logicalPoint=hit.logical;click.logicalPointValid=hit.valid;click.screenPoint=point;
					const auto forward=pptNext,back=previousCalls;
					PageControlInputEvent(click,context);
					if(next){
						Check(state.pressStarted.time_since_epoch().count()==0,"end-screen icon starts no repeat timer");
						(void)PageControlLongPressTick(std::chrono::steady_clock::now()+5s,context);
					}
					click.message=WM_LBUTTONUP;PageControlInputEvent(click,context);
					Check(pptNext==forward+(next?1:0)&&previousCalls==back+(next?0:1),
						"end-screen click dispatches exactly one matching direction");
				};
				publishedPpt.currentPage=-1;publishedPpt.totalPage=7;publishedPpt.pagePreparing=true;
				publishedPpt.recovery=projectPreparation(publishedPpt);
				for(const auto stamp:{origin+5s,origin+5500ms,origin+6s,origin+7s}){
					if(stamp==origin+6s){publishedPpt.pagePreparing=false;publishedPpt.recovery={};}
					if(stamp==origin+7s){publishedPpt.totalPage=-1;publishedPpt.endScreen=true;}
					commitScene(stamp);commitInput();
					Check(InputSnapshot(0).endScreen&&BuildPageContent(0,WorkspaceMode::PptCompact,publishedPpt,{}).nextIsEndShow,
						"committed end-screen frame keeps the end icon with or without a total");
					clickDirection(false);clickDirection(true);
				}
				const auto oldEndRevision=InputSnapshot(0).semanticRevision;
				publishedPpt=beforeEnd;
				clickDirection(true); // 已回退，上一帧仍显示结束图标。
				commitScene(origin+8s);commitInput();
				Check(InputSnapshot(0).semanticRevision!=oldEndRevision,
					"a queued end-icon Down cannot start a new repeatable press on a normal frame");
				pptCallbacks.previousPage=savedPrevious;
				{
					std::scoped_lock lock(inputSnapshotMutex);
					inputPresentations[0]=savedPresentation;
					inputSemanticRevision=savedSemanticCounter;
					inputPressRevision=savedPressCounter;
				}
				state=std::move(savedSurface);
				idleFade[0].pressed.store(savedPressed,std::memory_order_release);
				idleFade[0].hovered.store(savedHovered,std::memory_order_release);
				pointerClients[0].pressRevision=savedPointerRevision;
				lastControlNavigation.store(savedNavigation,std::memory_order_release);
				idleFade[0].activity.store(savedActivity,std::memory_order_release);
				idleFade[0].consumedExternalTurn.store(savedExternalTurn,std::memory_order_release);
				pptNext=savedPptNext;
			}

			WhiteboardPages pages;
			WhiteboardCallbacks callbacks;
			callbacks.nextPage = [&]{ ++whiteboardNext; };
			pages.Update(2, 4, false, 0x123B32, 0, false, 7);
			pages.Invoke(0, MoreWidget, callbacks);
			publishedPpt.presentationVisible = false;
			(void)PageControlInputTick(repeatTime+100ms,context);
			Check(pptNext==2 && whiteboardNext==0 && pages.State().menu==1,
				"old PPT repeat neither advances hosted whiteboard nor dismisses its menu");
			pages.Invoke(0, 7, callbacks);
			Check(pages.State().menu==0, "Minimize dismisses the hosted menu during a live PPT session");
			std::vector<std::uint32_t> selectedColors;
			callbacks.changeTheme=[&](std::uint32_t rgb,int,std::uint64_t,int){selectedColors.push_back(rgb);};
			pages.Invoke(0, MoreWidget, callbacks);
			pages.Invoke(0, 8, callbacks);
			for(WidgetId id=9;id<=14;++id) pages.Invoke(0, id, callbacks);
			Check(selectedColors==std::vector<std::uint32_t>(expectedColors.begin(),expectedColors.end()),
				"six hosted color actions dispatch the RGB values of the rendered swatches");
			{std::scoped_lock lock(inputSnapshotMutex);CommitInputPresentationLocked(0,WorkspaceMode::Hidden,{},false,true,publishedPpt.layout.session);}
			PageControlInputEvent(event,context);
			Check(pptNext==2 && whiteboardNext==0, "queued PPT Down cannot enter the whiteboard host");
			pages.Update(3, 4, false, 0x123B32, 0, false, 8);
			pages.Invoke(0, NextWidget, callbacks, 7, 2);
			Check(whiteboardNext==0, "whiteboard Up cannot act on a different loaded page generation");
			pages.Invoke(1, NextWidget, callbacks, 8, 3);
			Check(whiteboardNext==1, "right hosted whiteboard page control advances its current page");
			pages.Update(4, 4, false, 0x123B32, 0, false, 9);
			pages.Invoke(1, NextWidget, callbacks, 8, 3);
			Check(whiteboardNext==1, "queued whiteboard click cannot act after another page commits");
			InputRegistrationContext retired{0,registration.generation-1};
			pages.Invoke(0, MoreWidget, callbacks);
			event.message=WM_LBUTTONDOWN;PageControlInputEvent(event,&retired);PageControlInputCancel({},&retired);
			Check(whiteboardNext==1&&pages.State().menu==1,"retired PPT lifecycle cannot cancel or act on the hosted menu");
			publishedPpt.presentationVisible = true;
			++publishedPpt.layout.session;
			{std::scoped_lock lock(inputSnapshotMutex);CommitInputPresentationLocked(0,WorkspaceMode::PptCompact,{},true,false,publishedPpt.layout.session);}
			event.semanticRevision=InputSnapshot(0).semanticRevision;++publishedPpt.layout.session;
			PageControlInputEvent(event,context);Check(pptNext==2,"queued Down is rejected when the live PPT session already changed");
			{std::scoped_lock lock(inputSnapshotMutex);CommitInputPresentationLocked(0,WorkspaceMode::PptCompact,{},true,false,publishedPpt.layout.session);}
			PageControlInputEvent(event,context);Check(pptNext==2,"queued Down is rejected after the replacement PPT frame commits");
			{
				// 笔按钮震动（12-10 C）：真实 worker handler 绑定的接收者按本事件凭据激活。产品 Host 未运行时发布被拒，
				// 这里核对激活时刻与作用域外通知；同接触重复发布由 ClickMailbox submitted 去重（draw3_haptic_tests 覆盖）。
				unsigned outerNotifications=0,previous=0,previews=0;
				Inkeys::UI::UI3::ActivationFeedbackScope outer({&outerNotifications,+[](void* count) noexcept{++*static_cast<unsigned*>(count);}});
				pptCallbacks.previousPage=[&](const auto&, std::uint64_t){++previous;};pptCallbacks.viewShow=[&]{++previews;};
				std::uint64_t repeatedPress = 0, endedPress = 0;
				pptCallbacks.repeatPage = [&](bool next, std::uint64_t pressId,
					const Business::PptSessionToken&, std::uint64_t) {
					if (!next) { ++previous; repeatedPress = pressId; }
				};
				pptCallbacks.endContinuousPress = [&](std::uint64_t pressId) { endedPress = pressId; };
				const auto pen=[]{auto source=std::make_shared<Inkeys::Drawing::Draw3::Haptics::ClickSource>();source->pointerId=7;source->downAt=GetTickCount64();return source;};
				event.message=WM_CANCELMODE;event.feedback={};PageControlInputEvent(event,context);
				event.semanticRevision=InputSnapshot(0).semanticRevision;event.backgroundHit=false;
				const auto direction=pen();
				event.message=WM_LBUTTONDOWN;event.hitButtonId=PreviousWidget;event.feedback=direction;PageControlInputEvent(event,context);
				const auto downActivated=direction->ActivatedAt();
				Check(previous==1&&downActivated!=0&&repeatedPress==0,
					"pen PPT direction Down turns the page once without starting the repeat");
				(void)PageControlInputTick(surfaces[0].pressStarted+surfaces[0].repeatTiming.initialDelay,context);
				Check(previous==2&&outerNotifications==0&&repeatedPress!=0&&endedPress==0,
					"PPT long-press repeat sends the press id without an activation notification");
				event.message=WM_LBUTTONUP;PageControlInputEvent(event,context);
				Check(direction->ActivatedAt()==downActivated&&outerNotifications==0&&endedPress==repeatedPress,
					"direction Up retires the dispatched press and keeps the Down activation");
				const auto page=pen();
				event.message=WM_LBUTTONDOWN;event.hitButtonId=PageWidget;event.feedback=page;PageControlInputEvent(event,context);
				Check(page->ActivatedAt()==0,"page button Down does not activate before its click");
				event.message=WM_LBUTTONUP;PageControlInputEvent(event,context);
				Check(previews==1&&page->ActivatedAt()!=0,"page button activates its pen credential at the Up click");
				const auto cancelled=pen();
				event.message=WM_LBUTTONDOWN;event.feedback=cancelled;PageControlInputEvent(event,context);
				event.message=WM_CANCELMODE;PageControlInputEvent(event,context);
				Check(previews==1&&cancelled->ActivatedAt()==0,"cancelled page button never activates");
				const auto missed=pen();
				event.message=WM_LBUTTONDOWN;event.hitButtonId=0;event.feedback=missed;PageControlInputEvent(event,context);
				event.message=WM_LBUTTONUP;PageControlInputEvent(event,context);
				Check(previews==1&&missed->ActivatedAt()==0,"disabled (unhit) button never activates");
				event.message=WM_LBUTTONDOWN;event.hitButtonId=PreviousWidget;event.feedback={};PageControlInputEvent(event,context);
				event.message=WM_LBUTTONUP;PageControlInputEvent(event,context);
				Check(previous==3&&outerNotifications==0,"mouse/finger direction press turns the page without a credential");
				event.feedback={};
			}
			publishedPpt=oldPpt;pptCallbacks=oldPptCallbacks;
			publishedRevision.store(oldRevision,std::memory_order_release);
			{std::scoped_lock lock(dragCommitMutex);dragCommitTrackers=oldDragTrackers;}
			initialized.store(wasInitialized,std::memory_order_release);
			{std::scoped_lock lock(inputSnapshotMutex);inputPresentations[0]=oldInput;surfaces[0]=std::move(oldSurface);}
		}
		if(!initialized.load(std::memory_order_acquire)){
			// 合并回归：真实共享按钮/输入 handler，窗口直移失败用离屏 fallback 验证。
			const auto saved=SnapshotForRender();const auto savedTrackers=dragCommitTrackers;
			const auto savedHandOff=handedOffDragVersions;const auto savedPageCommit=pageCommit;
			const auto savedDirect=directMoveRevision.load();const auto savedCallbacks=pptCallbacks;
			auto savedSurfaces=std::move(surfaces);surfaces={};const auto savedBudget=groupLayoutBudget;
			const auto savedSnap=middleSnap;MiddleSnapRequest savedRequest;
			{std::scoped_lock lock(middleSnapRequestMutex);savedRequest=middleSnapRequest;}
			std::array<InputPresentation,4> savedInput;{std::scoped_lock lock(inputSnapshotMutex);savedInput=inputPresentations;}
			const bool savedMonitor=hiddenTestMonitorEnabled.exchange(true);
			const auto savedDpi=hiddenTestDpi.exchange(USER_DEFAULT_SCREEN_DPI);
			const auto savedUi=hiddenTestUiScale.exchange(1.5F);
			const RECT monitor{-30000,-30000,-28080,-28920};const auto time=origin+2s;
			PptState baseline=ppt;baseline.layout.session=501;baseline.layout.epoch=601;
			baseline.uiScale=1.5F;baseline.layout.middlePairHeight=100.0F;
			unsigned previews=0;pptCallbacks={};pptCallbacks.viewShow=[&]{++previews;};
			auto Prepare=[&]{
				for(auto& state:surfaces)state=SurfaceState{};
				groupLayoutBudget={};middleSnap={};PublishMiddleSnapRequest({},false,{});
				dragCommitTrackers={};handedOffDragVersions={};pageCommit={};publishedPpt=baseline;
				publishedRevision.fetch_add(1);directMoveRevision.fetch_add(1);
				for(std::size_t index=0;index<surfaces.size();++index){
					const auto target=ResolveSurfaceLayout(SurfaceFor(index),monitor,1.0F,baseline,{});
					const char* failed=nullptr;
					for(int frame=0;frame<=60;++frame){
						const auto stamp=origin+frame*20ms;
						Check(ConfigureSurface(index,WorkspaceMode::PptCompact,baseline,{},monitor,target,
							publishedRevision.load(),stamp,false,failed),"merged drag fixture configures shared pagination");
						(void)surfaces[index].scene.Advance(stamp);
					}
					surfaces[index].scene.CommitPresented(true);
					std::scoped_lock lock(inputSnapshotMutex);
					CommitInputPresentationLocked(index,WorkspaceMode::PptCompact,{},true,false,
						baseline.layout.session,baseline.layout.epoch);
				}
			};
			auto Press=[&](std::size_t index,WidgetId id){
				const auto bounds=ResolvePptWidgetContracts(SurfaceFor(index))[id-1].bounds;
				const auto body=surfaces[index].scene.LogicalBounds();
				Inkeys::UI::UI3::SurfaceInputEvent event;event.message=WM_LBUTTONDOWN;event.captureTicket=7;
				event.captureOwned=event.logicalPointValid=true;event.hitButtonId=id;
				event.logicalPoint={static_cast<LONG>((bounds.left+bounds.right)/2),static_cast<LONG>((bounds.top+bounds.bottom)/2)};
				event.screenPoint={body.left+static_cast<LONG>(std::lround(event.logicalPoint.x*baseline.uiScale)),
					body.top+static_cast<LONG>(std::lround(event.logicalPoint.y*baseline.uiScale))};
				event.semanticRevision=InputSnapshot(index).semanticRevision;
				InputRegistrationContext registration{index,inputLifecycle.load()};
				PageControlInputEvent(event,&registration);return event;
			};
			const auto visibleBottomFromPixels=[](SurfaceState& state,const RECT& submitted,SIZE viewport)->std::optional<LONG>{
				auto* dc=state.frameTarget->DeviceContext();if(!dc)return std::nullopt;
				ComPtr<ID2D1Image> image;dc->GetTarget(&image);ComPtr<ID2D1Bitmap1> bitmap,cpu;
				if(!image||FAILED(image.As(&bitmap)))return std::nullopt;
				const auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
					D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
				if(FAILED(dc->CreateBitmap(bitmap->GetPixelSize(),nullptr,0,&props,&cpu))
					||FAILED(cpu->CopyFromBitmap(nullptr,bitmap.Get(),nullptr)))return std::nullopt;
				D2D1_MAPPED_RECT mapped{};if(FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped)))return std::nullopt;
				const auto body=state.scene.LogicalBounds();
				const LONG column=(body.left+body.right)/2-submitted.left;LONG last=-1;
				if(column>=0&&column<viewport.cx)for(LONG y=0;y<viewport.cy;++y)
					if(mapped.bits[static_cast<std::size_t>(y)*mapped.pitch+column*4+3])last=y;
				cpu->Unmap();return last>=0?std::optional<LONG>(submitted.top+last+1):std::nullopt;
			};
			{
				// 业务 revision 不变时仍通过真实 ConfigureSurface 更新四个分页 renderer。
				Prepare();
				const auto fixedRevision=publishedRevision.load();
				for(const auto& locale:Inkeys::Localization::Locales){
					Check(I18n::load(1,L"JSON",locale.code),"pagination hot locale loads");
					for(std::size_t index=0;index<surfaces.size();++index){
						auto& state=surfaces[index];const auto priorGeneration=state.scene.PresentedGeneration();
						const auto target=ResolveSurfaceLayout(SurfaceFor(index),monitor,1.0F,baseline,{});
						const char* failed=nullptr;
						Check(ConfigureSurface(index,WorkspaceMode::PptCompact,baseline,{},monitor,target,
							fixedRevision,time,false,failed),"production pagination config consumes language-only revision");
						Check(state.localeRevision==I18n::revision() && state.observedRevision==fixedRevision
							&& state.frameTarget->BoundRenderer()->GetFontFamily()==locale.fontFamily,
							"all pagination renderers switch family without business revision");
						Check(state.scene.IsInvalidated() && state.scene.PresentedGeneration()==priorGeneration,
							"locale change marks visual damage but does not commit input prematurely");
					}
				}
				Check(I18n::load(1,L"JSON",L"zh-CN"),"restore pagination test locale");
			}
			{
				// 按产品分步发布工作区事实，直接走 ConfigureSurface/Scene/PresentScene；只替换最终 HWND sink。
				Prepare();auto show=baseline;WhiteboardState board;bool minimized=false,blockResources=false;
				auto stamp=origin+3s;unsigned morphFrames=0,submittedFrames=0;bool sessionEntering=false;
				std::array<const void*,5> identities{};
				for(std::size_t i=0;i<identities.size();++i)identities[i]=surfaces[0].scene.Layout().buttons[i].identity;
				const auto publishShow=[&]{++show.publicationRevision;PublishPptState(show);};
				// 此段保留对共享 Scene 跨布局动画的离屏覆盖；输入是夹具局部快照。
				WhiteboardState lastBoard;
				const auto publishBoard=[&]{
					if (!AreWhiteboardStatesEquivalent(lastBoard, board)) { lastBoard=board; publishedRevision.fetch_add(1); }
				};
				const auto tick=[&](bool step=true){
					if(step)stamp+=20ms;
					auto snapshot=SnapshotForRender();const auto budget=GroupBudgetForFrame(snapshot,monitor,1,
						directMoveRevision.load(),epoch.generation,show.uiScale);
					const auto fitted=ResolveRuntimePageControlLayout(monitor,1,snapshot.ppt,budget.presentationOutsetDip,budget.bitmapLimit);
					for(std::size_t index=0;index<surfaces.size();++index){
						const auto mode=ResolveWorkspaceMode(SurfaceFor(index),fitted,lastBoard,minimized);
						auto target=ResolveSurfaceLayout(SurfaceFor(index),monitor,1,fitted,lastBoard);
						if(mode==WorkspaceMode::Hidden&&index>=2)target.logicalBounds=ResolveHiddenSurfaceBounds(SurfaceFor(index),monitor,target.logicalBounds);
						const char* failed=nullptr;
						Check(ConfigureSurface(index,mode,fitted,lastBoard,monitor,target,snapshot.revision,stamp,false,failed),
							"staged workspace publication configures the production surface");
						auto& state=surfaces[index];const auto geometry=state.scene.Geometry();const auto body=state.scene.LogicalBounds();
						if(index<2){
							Check(body.right-body.left==static_cast<LONG>(std::lround(geometry.bodyBounds.Width()*state.bounds.scale))
								&&body.bottom-body.top==static_cast<LONG>(std::lround(geometry.bodyBounds.Height()*state.bounds.scale)),
								"bottom adapter dimensions come from the same current Scene body instead of another width animation");
							if(show.presentationActive&&show.layout.showBottomPair&&!minimized&&!sessionEntering){
								Check(state.targetVisible&&geometry.opacity==1&&geometry.fillOpacity==BarMainBarFillOpacity,
									"shared live bottom never fades through a delayed visibility or workspace publication gap");
								if(index==0&&geometry.bodyBounds.Width()>240&&geometry.bodyBounds.Width()<305)++morphFrames;
							}
						}
						const bool active=state.bounds.active||state.scene.AnimationActive();
						if(!ShouldKeepPageControlWindowVisible(state.targetVisible,!state.targetVisible&&active))continue;
						const auto bounds=state.scene.PresentationBounds();const SIZE viewport{bounds.right-bounds.left,bounds.bottom-bounds.top};
						state.backingCapacity={(std::max)(state.backingCapacity.cx,viewport.cx),(std::max)(state.backingCapacity.cy,viewport.cy)};
						std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)> sink=[&](const auto& info){
							++submittedFrames;return info.hdcSrc&&info.psize->cx==viewport.cx&&info.psize->cy==viewport.cy
								&&info.pptDst->x==bounds.left&&info.pptDst->y==bounds.top;};
						FrameContext frame;frame.epoch=epoch;frame.frameTime=stamp;state.frameTarget->BoundRenderer()->SetFrameLightingSnapshot({}, Inkeys::UI::Bar::GetBarEdgeLightingEnabled());
						const auto result=PresentPageFrame(index,state,nullptr,frame,bounds,state.backingCapacity,true,false,active,&sink);
						if(blockResources&&index==0)Check(result.status==PresentStatus::Retry&&result.resourcesFailed,"resource failure keeps the staged workspace transaction pending");
						else{Check(result.status==PresentStatus::Success&&result.pixelsSubmitted,"staged workspace uses real D2D/GetDC/ReleaseDC/EndDraw presentation");
							if(result.status==PresentStatus::Success)state.scene.CommitPresented(!state.inputLocked);}
					}
				};
				const auto settle=[&]{for(int frame=0;frame<60;++frame)tick();};
				publishShow();tick();const auto initialGeometry=surfaces[0].scene.Geometry();
				show.presentationVisible=false;publishShow();for(int frame=0;frame<5;++frame)tick();
				Check(surfaces[0].configuredMode==WorkspaceMode::PptCompact&&VisiblePptMask(show)==3,
					"early PptInfo visibility suppression keeps the bottom pair and retires the middle pair");
				board.expandedLayoutTarget=true;publishBoard();tick();
				for(int frame=0;frame<5;++frame){publishShow();publishBoard();tick();}
				const auto midGeometry=surfaces[0].scene.Geometry();const auto midLayout=surfaces[0].scene.Layout();
				Check(midGeometry.bodyBounds.Width()>240&&midGeometry.bodyBounds.Width()<305
					&&midGeometry.layoutRevision==initialGeometry.layoutRevision+1&&midLayout.buttons[4].contentOpacity>0,
					"visible list background and More animate together without restarting for duplicate publications");
				const auto beforeReverse=midGeometry.bodyBounds;
				board.expandedLayoutTarget=false;board.active=true;publishBoard();tick(false);
				const auto reverse=surfaces[0].scene.Geometry();
				Check(reverse.bodyBounds.Width()==beforeReverse.Width()&&reverse.opacity==1,
					"reverse staged exit continues the current background width without an overall fade");
				board.expandedLayoutTarget=true;publishBoard();tick(false);settle();
				Check(surfaces[0].scene.Geometry().bodyBounds.Width()==305&&surfaces[1].scene.Geometry().bodyBounds.Width()==230,
					"shared visible lists settle to 305 and 230 DIP whiteboard bodies");
				const auto entered=surfaces[0].scene.Layout();
				for(std::size_t i=0;i<identities.size();++i)Check(entered.buttons[i].identity==identities[i],"real adapter preserves every pagination list member across workspace reversals");
				board.expandedLayoutTarget=false;publishBoard();tick();
				for(int frame=0;frame<5;++frame)tick();
				const auto exiting=surfaces[0].scene.Layout();
				Check(exiting.buttons[4].visible&&!exiting.buttons[4].enabled&&exiting.buttons[4].drawOrder<exiting.buttons[3].drawOrder
					&&exiting.buttons[4].contentOpacity>0&&exiting.buttons[4].contentOpacity<1,
					"production exit keeps More below Next while its own shared opacity fades");
				const auto committed=surfaces[0].scene.PresentedGeneration();
				blockResources=true;hiddenTestBlockedResourceSurface.store(0);tick();
				Check(surfaces[0].scene.PresentedGeneration()==committed,"failed layout presentation preserves the previous committed input frame");
				blockResources=false;hiddenTestBlockedResourceSurface.store(-1);tick();
				board.active=false;publishBoard();settle();
				const auto beforeVisible=surfaces[0].scene.LogicalBounds();show.presentationVisible=true;publishShow();settle();
				const auto afterVisible=surfaces[0].scene.LogicalBounds();
				Check(EqualRect(&beforeVisible,&afterVisible)&&VisiblePptMask(show)==15&&morphFrames>2&&submittedFrames>100,
					"late visible restoration keeps the fitted bottom geometry and restores only the middle hosts");
				std::array<ID2D1DeviceContext*,2> contexts{surfaces[0].frameTarget->DeviceContext(),surfaces[1].frameTarget->DeviceContext()};
				const auto settledRevision=surfaces[0].scene.Geometry().layoutRevision;
				for(int frame=0;frame<8;++frame){++show.currentPage;publishShow();tick();publishShow();tick();}
				Check(surfaces[0].scene.Geometry().layoutRevision==settledRevision&&surfaces[0].frameTarget->DeviceContext()==contexts[0]
					&&surfaces[1].frameTarget->DeviceContext()==contexts[1],"page-only and duplicate publications reuse layout and existing device contexts");
				settle();for(const auto& state:surfaces)Check(!ShouldContinuePageControlFrame(state.targetVisible,
					state.bounds.active||state.scene.AnimationActive(),state.bounds.active,state.scene.AnimationActive(),false)
					&&!state.scene.IsInvalidated(),"settled production surfaces return Idle without forced Continue or pending damage");
				show.layout.showBottomPair=false;publishShow();settle();
				Check(!surfaces[0].targetVisible&&!surfaces[1].targetVisible&&surfaces[0].scene.Geometry().opacity==0,
					"explicit PPT visibility setting still hides the shared bottom pair");
				show.presentationActive=false;show.presentationVisible=true;show.layout.showBottomPair=true;publishShow();settle();
				Check(!surfaces[0].targetVisible&&surfaces[0].scene.Geometry().opacity==0,"true session end wins over a stale visible publication");
				show.presentationVisible=false;publishShow();board.active=board.expandedLayoutTarget=true;publishBoard();settle();
				minimized=true;tick();settle();
				Check(!surfaces[0].targetVisible&&!surfaces[1].targetVisible&&surfaces[0].scene.Geometry().opacity==0,
					"standalone whiteboard minimization remains a real shared-host hide");
				minimized=false;tick();settle();board.active=board.expandedLayoutTarget=false;publishBoard();settle();
				Check(!surfaces[0].targetVisible&&!surfaces[0].scene.AnimationActive()&&surfaces[0].scene.Geometry().opacity==0,
					"closing standalone whiteboard completes its normal fade and retires without a live PPT session");
				// 进入/退出的整体透明度必须单调；淡出期间保留离场前的文字和正文尺寸，不能按退场后的状态重排。
				const auto monotonic=[&](bool rising,const char* why,const std::function<void(int)>& during={}){
					std::array<double,4> last{};std::array<double,4> width{};std::array<std::uint64_t,4> layout{};
					std::array<std::pair<std::wstring,std::wstring>,4> texts;std::array<bool,4> switching{};
					for(std::size_t i=0;i<surfaces.size();++i){const auto g=surfaces[i].scene.Geometry();last[i]=g.opacity;width[i]=g.bodyBounds.Width();layout[i]=g.layoutRevision;
						texts[i]={surfaces[i].configuredContent.currentPage,surfaces[i].configuredContent.totalPage};switching[i]=surfaces[i].configuredContent.switching;}
					bool ok=true,stable=true;for(int frame=0;frame<40;++frame){if(during)during(frame);tick();for(std::size_t i=0;i<surfaces.size();++i){
						const auto g=surfaces[i].scene.Geometry();const double value=g.opacity;
						if(rising?value+1e-9<last[i]:value>last[i]+1e-9){ok=false;std::fprintf(stderr,"[PageControlHidden] opacity surface=%zu frame=%d %.4f->%.4f\n",i,frame,last[i],value);}
						const auto& content=surfaces[i].configuredContent;
						if(!rising&&value>0&&(content.currentPage!=texts[i].first||content.totalPage!=texts[i].second||content.switching!=switching[i])){stable=false;
							std::fprintf(stderr,"[PageControlHidden] fading text changed surface=%zu frame=%d\n",i,frame);}
						if(!rising&&value>0&&(g.bodyBounds.Width()!=width[i]||g.layoutRevision!=layout[i])){stable=false;
							std::fprintf(stderr,"[PageControlHidden] fading content changed surface=%zu frame=%d width %.1f->%.1f layout %llu->%llu\n",
								i,frame,width[i],g.bodyBounds.Width(),static_cast<unsigned long long>(layout[i]),static_cast<unsigned long long>(g.layoutRevision));}
						last[i]=value;width[i]=g.bodyBounds.Width();layout[i]=g.layoutRevision;}}
					Check(ok,why);Check(stable,"fading-out page controls keep their last visible content and body size");};
				board.active=board.expandedLayoutTarget=true;board.currentPage=3;board.totalPage=12;publishBoard();
				monotonic(true,"standalone whiteboard entry fades in monotonically");
				// 退出时宿主随即发布保存中的页状态；淡出不能把它换成“加载中”。
				board.active=board.expandedLayoutTarget=false;publishBoard();
				monotonic(false,"standalone whiteboard exit fades out monotonically",[&](int frame){
					if(frame==2){board.switching=true;publishBoard();}if(frame==6){board.switching=false;board.currentPage=board.totalPage=0;publishBoard();}});
				board={};publishBoard();settle();
				show.presentationActive=show.presentationVisible=true;show.layout.showMiddlePair=true;show.currentPage=12;show.totalPage=120;publishShow();
				// 新场次从隐藏淡入是正常显示过程，不属于“共享底栏中途不淡化”的场景。
				sessionEntering=true;monotonic(true,"PPT show start fades all four controls in monotonically");sessionEntering=false;
				// 真实结束同时撤销页码；淡出中的数字不能变成“-/-”。
				show.presentationActive=show.presentationVisible=false;show.currentPage=show.totalPage=-1;publishShow();
				monotonic(false,"PPT show end fades all four controls out monotonically");
			}
			for(const UINT dpi:{96U,144U})for(const int taskbarThickness:{24,48,96})
			for(const float localScale:{1.0F,1.5F})for(const float savedOffset:{0.0F,37.0F}){
				Prepare();
				const auto uiScale=static_cast<float>(Inkeys::Display::ResolveUiScaleBase(dpi,taskbarThickness,0,0,
					Inkeys::Display::UiScaleBaseMode::TaskbarActual));
				hiddenTestDpi.store(dpi);hiddenTestUiScale.store(uiScale);
				const auto [layoutMonitor,dpiScale,globalScale]=LayoutMonitor();
				auto show=baseline;show.presentationActive=true;show.uiScale=globalScale;
				show.layout.showMiddlePair=false;show.layout.bottomPairScale=localScale;show.layout.bottomPairHeight=savedOffset;
				const auto originalLayout=show.layout;
				std::array<std::array<RECT,2>,2> pptArrows{};
				for(int stage=0;stage<3;++stage){
					WhiteboardState board;board.active=board.expandedLayoutTarget=stage==1;
					show.presentationVisible=stage!=1;
					const auto fitted=ResolveRuntimePageControlLayout(layoutMonitor,dpiScale,show);
					const auto revision=publishedRevision.fetch_add(1)+1;
					for(std::size_t index=0;index<2;++index){
						const auto target=ResolveSurfaceLayout(SurfaceFor(index),layoutMonitor,dpiScale,fitted,board);
						const char* failed=nullptr;
						for(int frame=0;frame<=60;++frame){
							const auto stamp=origin+2s+stage*2s+frame*20ms;
							Check(ConfigureSurface(index,target.mode,fitted,board,layoutMonitor,target,revision,stamp,false,failed),
								"PPT-whiteboard-PPT uses the real pagination adapter");
							(void)surfaces[index].scene.Advance(stamp);
							if(savedOffset==0&&localScale==1){
								const auto frameLayout=surfaces[index].scene.Layout();
								for(std::size_t arrow=0;arrow<2;++arrow){
									auto rect=frameLayout.buttons[(arrow==0?PreviousWidget:NextWidget)-1].localPixels;
									OffsetRect(&rect,frameLayout.logicalBounds.left,frameLayout.logicalBounds.top);
									if(stage==0&&frame==60)pptArrows[index][arrow]=rect;
									if(stage>0)Check(rect.top==pptArrows[index][arrow].top&&rect.bottom==pptArrows[index][arrow].bottom,
										"default PPT and whiteboard arrows keep their screen Y throughout the actual layout morph");
								}
							}
						}
						FrameContext context;context.epoch=epoch;context.frameTime=origin+2s+stage*2s+1200ms;
						auto& surfaceState=surfaces[index];const auto bounds=surfaceState.scene.PresentationBounds();
						const SIZE size{bounds.right-bounds.left,bounds.bottom-bounds.top};
						surfaceState.backingCapacity={(std::max)(surfaceState.backingCapacity.cx,size.cx),(std::max)(surfaceState.backingCapacity.cy,size.cy)};
						RECT submitted{};unsigned submissions=0;
						std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)> sink=[&](const auto& info){
							submitted={info.pptDst->x,info.pptDst->y,info.pptDst->x+info.psize->cx,info.pptDst->y+info.psize->cy};
							++submissions;return TRUE;};
						// 关闭光源扩散，只测量主体填充与共享描边；透明 backing/光晕不定义底距。
						surfaceState.frameTarget->BoundRenderer()->SetFrameLightingSnapshot({}, Inkeys::UI::Bar::GetBarEdgeLightingEnabled());
						const auto result=PresentPageFrame(index,surfaceState,nullptr,context,bounds,surfaceState.backingCapacity,true,false,
							surfaceState.scene.AnimationActive(),&sink);
						Check(result.status==PresentStatus::Success&&result.pixelsSubmitted&&submissions==1&&EqualRect(&submitted,&bounds),
							"each workspace handoff submits real D2D/GetDC pixels and its screen destination");
						if(result.status==PresentStatus::Success)surfaceState.scene.CommitPresented();
						const LONG expected=layoutMonitor.bottom-static_cast<LONG>(std::lround(5*dpiScale))
							-(stage==1?0:static_cast<LONG>(savedOffset));
						const auto paintedBottom=visibleBottomFromPixels(surfaceState,submitted,size);
						const bool atBottom=paintedBottom&&std::abs(*paintedBottom-expected)<=1;
						if(!atBottom)std::fprintf(stderr,"[PageControlUI3] visible-bottom index=%zu stage=%d dpi=%u taskbar=%d scale=%.3f local=%.1f offset=%.1f painted=%ld expected=%ld\n",
							index,stage,dpi,taskbarThickness,globalScale,localScale,savedOffset,paintedBottom.value_or(0),expected);
						Check(atBottom,"PPT and whiteboard actual fill/stroke pixels retain five screen DIP at every UI scale");
						Check(show.layout.bottomPairHeight==originalLayout.bottomPairHeight&&show.layout.bottomPairScale==originalLayout.bottomPairScale,
							"workspace handoff preserves saved PPT drag offset and local multiplier");
					}
				}
			}
			hiddenTestDpi.store(USER_DEFAULT_SCREEN_DPI);hiddenTestUiScale.store(baseline.uiScale);
			initialized.store(true,std::memory_order_release);
			{
				Prepare();
				std::array<LocalWheelRequest,64> savedWheels;std::array<std::size_t,3> savedQueue;
				{std::scoped_lock lock(localWheelMutex);savedWheels=localWheels;
					savedQueue={localWheelRead,localWheelWrite,localWheelCount};localWheelRead=localWheelWrite=localWheelCount=0;}
				const auto savedWheelGeneration=wheelInputGeneration.load();
				const auto savedAccumulator=localWheelAccumulator;const auto savedWheelSession=localWheelSession;localWheelSession=0;
				Business::PptSessionToken producer;producer.localSession=baseline.layout.session;producer.active=true;
				publishedPpt.currentPage=publishedPpt.totalPage=-1;
				Check(CanAcceptPptWheel(producer),"unknown page still accepts a current-session wheel");
				publishedPpt.endScreen=true;
				Check(CanAcceptPptWheel(producer),"end screen accepts wheel input without a page count");
				publishedPpt.whiteboardCovered=true;
				Check(!CanAcceptPptWheel(producer),"whiteboard cover still blocks end-screen wheel input");
				publishedPpt.whiteboardCovered=false;
				unsigned captures=0;EnqueueLocalWheel(120,[&]{++captures;return producer;});
				{std::scoped_lock lock(localWheelMutex);Check(localWheelCount==1
					&&localWheels[localWheelRead].session.localSession==producer.localSession
					&&localWheels[localWheelRead].generation==savedWheelGeneration,
					"native wheel queue retains the producer session and route generation");}
				++publishedPpt.layout.session;++producer.localSession;
				Inkeys::UI::UI3::SurfaceInputEvent wheel;wheel.message=WM_MOUSEWHEEL;
				InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(wheel,&registration);
				Check(captures==1&&localWheelCount==0&&localWheelSession==0,
					"worker discards the old-session wheel without recapturing the replacement show");
				Prepare();EnqueueLocalWheel(120,[&]{++captures;producer.localSession=baseline.layout.session;return producer;});
				wheelInputGeneration.fetch_add(1);DrainLocalWheel();
				Check(localWheelCount==0&&localWheelSession==0,"retired wheel generation is discarded before business dispatch");
				{std::scoped_lock lock(localWheelMutex);localWheels=savedWheels;localWheelRead=savedQueue[0];
					localWheelWrite=savedQueue[1];localWheelCount=savedQueue[2];}
				wheelInputGeneration.store(savedWheelGeneration);localWheelAccumulator=savedAccumulator;localWheelSession=savedWheelSession;
			}
			for(const std::size_t index:{0U,1U,2U,3U}){
				Prepare();auto event=Press(index,PageWidget);Check(surfaces[index].dragPending,"Page down remains a threshold candidate");
				event.message=WM_LBUTTONUP;event.screenPoint.x+=index%2==0?120:-120;event.screenPoint.y+=70;
				InputRegistrationContext registration{index,inputLifecycle.load()};PageControlInputEvent(event,&registration);
				const auto frame=SnapshotForRender();const auto pair=DragPairIndex(index);
				Check((pair==0?frame.ppt.layout.bottomPairWidth:frame.ppt.layout.middlePairWidth)==120.0F
					&&dragCommitTrackers[pair].pending&&dragCommitTrackers[pair].released&&previews==0,
					"Up alone publishes its final coordinate, retains released ownership and suppresses preview");
				Check(frame.ppt.layout.bottomPairScale==baseline.layout.bottomPairScale
					&&frame.ppt.layout.middlePairScale==baseline.layout.middlePairScale,
					"taskbar/global UI scale is never persisted into local control preferences");
				for(const auto surface:DragPair(pair)){
					auto fitted=frame.ppt;fitted.uiScale=baseline.uiScale;
					const auto target=ResolveSurfaceLayout(SurfaceFor(surface),monitor,1.0F,fitted,{});
					RetargetBounds(surfaces[surface].bounds,target.logicalBounds,target.scale,true,time);
					(void)CommitDragSurface(surface,fitted,false);
					Check(dragCommitTrackers[pair].pending,"intermediate geometry cannot acknowledge the pair");
					const char* failed=nullptr;
					Check(ConfigureSurface(surface,WorkspaceMode::PptCompact,fitted,{},monitor,target,frame.revision,
						time+16ms,true,failed)&&!surfaces[surface].bounds.active
						&&IsPptDragGeometryAtTarget(surfaces[surface].scene.LogicalBounds(),surfaces[surface].appliedSceneScale,
							target.logicalBounds,target.scale),"released position settles through real Scene without a second easing");
					(void)CommitDragSurface(surface,fitted,true);
				}
				Check(!dragCommitTrackers[pair].pending,"only two final Scene geometries complete the pair");
			}
			Prepare();auto event=Press(0,PageWidget);const auto pressed=InputSnapshot(0).semanticRevision;
			++publishedPpt.layout.epoch;
			{std::scoped_lock lock(inputSnapshotMutex);CommitInputPresentationLocked(0,WorkspaceMode::PptCompact,{},true,false,
				publishedPpt.layout.session,publishedPpt.layout.epoch);}
			event.message=WM_LBUTTONUP;event.screenPoint.x+=120;InputRegistrationContext registration{0,inputLifecycle.load()};
			PageControlInputEvent(event,&registration);
			Check(InputSnapshot(0).semanticRevision!=pressed&&publishedPpt.layout.bottomPairWidth==0.0F&&previews==0,
				"layout epoch change rejects old Up even within the same PPT session");
			baseline.layout.middlePairHeight=10.0F;Prepare();event=Press(2,DragWidget);const auto down=event.screenPoint;
			{
				std::scoped_lock lock(renderTransactionMutex);
				UpdateDragLocked(2,{down.x,down.y+1},[](const auto&,const auto&,std::uint64_t){return false;},time);
			}
			event.message=WM_LBUTTONUP;event.screenPoint.y+=1;registration.index=2;PageControlInputEvent(event,&registration);
			const auto snapped=SnapshotForRender();Check(middleSnap.active&&dragCommitTrackers[1].released,
				"center snap remains owned after Up when direct HWND movement is unavailable");
			auto snapFrame=snapped.ppt;snapFrame.uiScale=baseline.uiScale;
			const auto left=ResolveSurfaceLayout(Surface::MiddleLeft,monitor,1.0F,snapFrame,{});
			const auto right=ResolveSurfaceLayout(Surface::MiddleRight,monitor,1.0F,snapFrame,{});
			const auto later=ResolveMiddleSnapBounds(2,left,time+50ms);const auto earlier=ResolveMiddleSnapBounds(3,right,time+25ms);
			Check(later.top==earlier.top&&middleSnap.active,"both snap clients share monotonic sample time despite an older render batch");
			event.message=WM_CANCELMODE;PageControlInputEvent(event,&registration);
			Check(middleSnap.active&&dragCommitTrackers[1].pending,"old capture cancellation preserves released snap pending");
			for(const auto index:DragPair(1)){
				const auto target=ResolveSurfaceLayout(SurfaceFor(index),monitor,1.0F,snapFrame,{});const char* failed=nullptr;
				Check(ConfigureSurface(index,WorkspaceMode::PptCompact,snapFrame,{},monitor,target,snapped.revision,
					time+MiddleSnapDuration+1ms,true,failed),"released snap converges without another Move");
				(void)CommitDragSurface(index,snapFrame,IsPptDragGeometryAtTarget(surfaces[index].scene.LogicalBounds(),
					surfaces[index].appliedSceneScale,target.logicalBounds,target.scale));
			}
			Check(!middleSnap.active&&!dragCommitTrackers[1].pending,"both final snap clients complete the released transaction");
			std::array<RECT,2> windows{RECT{1,2,11,12},RECT{21,22,31,32}};const auto original=windows;
			std::vector<std::size_t> order;
			const bool moved=MovePairWindowsDirect(DragPair(1),std::array<RECT,2>{RECT{5,6,15,16},RECT{25,26,35,36}},1,
				[&](std::size_t item,RECT& value){value=windows[item];return true;},
				[&](std::size_t item,const RECT& value){order.push_back(item);if(item==1)return false;windows[item]=value;return true;});
			Check(!moved&&order==std::vector<std::size_t>{0,1,0}&&SameRect(windows[0],original[0]),
				"second window failure rolls the first window back before render retry");
			const auto releasePage=[&]{
				auto released=Press(0,PageWidget);released.message=WM_LBUTTONUP;
				InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(released,&registration);return released;
			};
			Prepare();(void)releasePage();
			Check(!surfaces[0].scene.PointerLeave().hoverChanged,"production Down-Up without Move leaves neither hover nor pressed feedback");
			Prepare();auto pointerEvent=releasePage();pointerEvent.message=WM_MOUSEMOVE;
			{InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(pointerEvent,&registration);}
			Check(!surfaces[0].scene.PointerLeave().hoverChanged,"production same-screen-coordinate Move remains suppressed after Up");
			Prepare();pointerEvent=releasePage();pointerEvent.message=WM_MOUSEMOVE;++pointerEvent.screenPoint.x;
			{InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(pointerEvent,&registration);}
			Check(surfaces[0].scene.PointerLeave().hoverChanged,"production real screen movement restores hover after Up");
			Prepare();pointerEvent=releasePage();pointerEvent.message=WM_MOUSELEAVE;
			{InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(pointerEvent,&registration);}
			pointerEvent.message=WM_MOUSEMOVE;
			{InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(pointerEvent,&registration);}
			Check(surfaces[0].scene.PointerLeave().hoverChanged,"production Leave resets the Up hover anchor");
			Prepare();pointerEvent=releasePage();pointerEvent.message=WM_CANCELMODE;
			{InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(pointerEvent,&registration);}
			pointerEvent.message=WM_MOUSEMOVE;
			{InputRegistrationContext registration{0,inputLifecycle.load()};PageControlInputEvent(pointerEvent,&registration);}
			Check(surfaces[0].scene.PointerLeave().hoverChanged,"production Cancel resets the Up hover anchor");
			initialized.store(false,std::memory_order_release);surfaces=std::move(savedSurfaces);groupLayoutBudget=savedBudget;
			middleSnap=savedSnap;{std::scoped_lock lock(middleSnapRequestMutex);middleSnapRequest=savedRequest;}
			{std::scoped_lock lock(inputSnapshotMutex);inputPresentations=savedInput;}
			publishedPpt=saved.ppt;publishedRevision.store(saved.revision);
			directMoveRevision.store(savedDirect);dragCommitTrackers=savedTrackers;handedOffDragVersions=savedHandOff;
			pageCommit=savedPageCommit;pptCallbacks=savedCallbacks;hiddenTestDpi.store(savedDpi);
			hiddenTestUiScale.store(savedUi);hiddenTestMonitorEnabled.store(savedMonitor);
		}
		std::fprintf(stderr,"[PageControlUI3] failures=%d\n",failures);return failures?1:0;
	}

	int RunHiddenWindowTransitionPerformance()
	{
		for (const auto client : Clients) Inkeys::UI::RenderPipeline::Unregister(client);
		auto& service = Inkeys::Window::GetService();
		service.SetCandidateDiagnosticsEnabled(true);
		const std::filesystem::path directory = L"TestResults/ui3-workspace-transition/native-pagecontrol-unlimited";
		std::filesystem::create_directories(directory);
		std::ofstream frames(directory / "frames.csv");
		std::ofstream summary(directory / "summary.csv");
		frames << "cycle,direction,frame,surface,result,total_ms,present_scene_ms,set_bounds_ms,visibility_ms,other_ms,batch_ms,unlimited_fps,native_committed,pixels_committed,native_revision,candidate_receipt_ms,successful_present_interval_ms,queue_depth,max_queue_depth,coalesced,stale,published,executed,bounds_changes,visibility_changes,promotes\n";
		summary << "cycle,direction,frames,duration_ms,work_ms,mean_unlimited_fps,incomplete,native_commits,pixel_commits\n";
		std::uint64_t publication = 1;
		auto PublishScene = [&](int scene)
		{
			PptState ppt;
			ppt.layout.session = 1;
			ppt.layout.epoch = 1;
			ppt.publicationRevision = publication;
			ppt.targetRevision = publication;
			ppt.presentationActive = scene == 1;
			ppt.presentationVisible = scene == 1;
			ppt.currentPage = 1;
			ppt.totalPage = 3;
			++publication;
			PublishPptState(ppt);
		};
		constexpr std::array<int, 6> scenes{ 1, 0, 2, 1, 2, 0 };
		constexpr std::array<const char*, 6> names{
			"DesktopToPpt", "PptToDesktop", "DesktopToWhiteboard",
			"WhiteboardToPpt", "PptToWhiteboard", "WhiteboardToDesktop" };
		int failures = 0;
		PublishScene(0);
		for (unsigned cycle = 0; cycle < 3; ++cycle)
		{
			for (std::size_t direction = 0; direction < scenes.size(); ++direction)
			{
				PublishScene(scenes[direction]);
				const auto transitionStarted = std::chrono::steady_clock::now();
				hiddenTestLastSuccessfulPresent = {};
				unsigned frame = 0, idleFrames = 0, batches = 0, nativeCommits = 0, pixelCommits = 0;
				double workMs = 0.0;
				bool incomplete = true;
				for (; frame < 200000; ++frame)
				{
					const auto batchStarted = std::chrono::steady_clock::now();
					const FrameContext context{ Inkeys::UI::RenderPipeline::GetDeviceEpoch(),
						Inkeys::UI::RenderPipeline::GetSharedAssets(), batchStarted };
					struct Record
					{
						FrameResult result = FrameResult::Idle;
						HiddenWindowPerformanceTiming timing;
						double totalMs = 0.0;
						Inkeys::Window::WindowCandidateDiagnostics native;
					};
					std::array<Record, Clients.size()> records;
					bool allIdle = true;
					for (std::size_t index = 0; index < Clients.size(); ++index)
					{
						hiddenWindowPerformanceTiming = &records[index].timing;
						const auto surfaceStarted = std::chrono::steady_clock::now();
						records[index].result = RenderSurface(index, context);
						records[index].totalMs = std::chrono::duration<double, std::milli>(
							std::chrono::steady_clock::now() - surfaceStarted).count();
						hiddenWindowPerformanceTiming = nullptr;
						records[index].native = service.CandidateDiagnostics();
						nativeCommits += records[index].timing.nativeCommitted ? 1 : 0;
						pixelCommits += records[index].timing.pixelsCommitted ? 1 : 0;
						allIdle &= records[index].result == FrameResult::Idle;
						if (records[index].result == FrameResult::DeviceLost) ++failures;
					}
					const double batchMs = std::chrono::duration<double, std::milli>(
						std::chrono::steady_clock::now() - batchStarted).count();
					++batches;
					workMs += batchMs;
					const double unlimitedFps = batchMs > 0.0 ? 1000.0 / batchMs : 0.0;
					for (std::size_t index = 0; index < records.size(); ++index)
					{
						const auto& record = records[index];
						const double otherMs = record.totalMs - record.timing.presentSceneMs
							- record.timing.setBoundsMs - record.timing.visibilityMs;
						frames << cycle << ',' << names[direction] << ',' << frame << ',' << index << ','
							<< static_cast<unsigned>(record.result) << ',' << record.totalMs << ','
							<< record.timing.presentSceneMs << ',' << record.timing.setBoundsMs << ','
							<< record.timing.visibilityMs << ',' << otherMs << ',' << batchMs << ',' << unlimitedFps << ','
							<< record.timing.nativeCommitted << ',' << record.timing.pixelsCommitted << ',' << record.timing.nativeRevision << ','
							<< record.timing.candidateReceiptMs << ',' << record.timing.successfulPresentIntervalMs << ','
							<< record.native.queueDepth << ',' << record.native.maxQueueDepth << ',' << record.native.coalesced << ','
							<< record.native.stale << ',' << record.native.published << ',' << record.native.executed << ','
							<< record.native.boundsChanges << ',' << record.native.visibilityChanges << ',' << record.native.promotes << '\n';
					}
					if (allIdle)
					{
						if (++idleFrames >= 2)
						{
							incomplete = false;
							break;
						}
					}
					else idleFrames = 0;
				}
				const double durationMs = std::chrono::duration<double, std::milli>(
					std::chrono::steady_clock::now() - transitionStarted).count();
				summary << cycle << ',' << names[direction] << ',' << batches << ',' << durationMs << ','
					<< workMs << ',' << (workMs > 0.0 ? batches * 1000.0 / workMs : 0.0) << ',' << incomplete << ',' << nativeCommits << ',' << pixelCommits << '\n';
				if (incomplete) ++failures;
				std::fprintf(stderr, "[PageControlPerf] cycle=%u %s frames=%u work=%.3fms meanFPS=%.2f incomplete=%d\n",
					cycle, names[direction], batches, workMs,
					workMs > 0.0 ? batches * 1000.0 / workMs : 0.0, incomplete);
			}
		}
		std::ofstream metadata(directory / "metadata.json");
		metadata << "{\"productionRenderSurface\":true,\"nativeUlw\":true,\"nativeWindowService\":true,"
			"\"offscreenCoordinates\":true,\"unlimitedPacing\":true,\"cycles\":3,\"dpi\":96,"
			"\"asyncNativeOwnership\":true,\"successfulPresentClock\":\"window-owner-completed-steady-clock\","
			"\"callbackCountIsNotPresentedFrames\":true,\"visibilityMsIsPublishCost\":true}\n";
		service.SetCandidateDiagnosticsEnabled(false);
		return failures;
	}

	// Invoke after hiddenTestMonitorEnabled=true, before Acquire(), only when transitionPerformance=false.
	int RunHiddenWindowCandidateContracts()
	{
		using namespace Inkeys::Window;
		int failures = 0;
		auto Check = [&](bool valid, const char* why, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(valid, why, where);
			if (!valid) { ++failures; std::fprintf(stderr, "[WindowCandidateNative] FAIL %s\n", why); }
		};
		auto& service = GetService();
		service.SetCandidateDiagnosticsEnabled(true);
		auto WaitFor = [&](auto&& predicate)
		{
			const auto deadline = std::chrono::steady_clock::now() + 5s;
			while (std::chrono::steady_clock::now() < deadline)
			{ if (predicate()) return true; std::this_thread::sleep_for(1ms); }
			return false;
		};
		auto Read = [&](std::size_t index)
		{
			std::optional<WindowSurfaceState> value;
			(void)WaitFor([&] { value = service.SurfaceSnapshot(Roles[index]); return value && value->known; });
			return value.value_or(WindowSurfaceState{});
		};
		auto Target = [&](std::size_t index)
		{
			const auto actual = Read(index);
			WindowCandidateTarget target;
			target.role = Roles[index]; target.hwnd = actual.hwnd; target.generation = actual.generation;
			target.bounds = actual.bounds; target.applyBounds = true;
			return target;
		};
		auto Submit = [&](const WindowCandidate& candidate)
		{
			std::uint64_t revision = 0;
			Check(WaitFor([&] { revision = service.PublishCandidate(candidate); return revision != 0; }), "publish accepted");
			std::optional<WindowCandidateReceipt> receipt;
			Check(WaitFor([&] { receipt = service.TryReadCandidateReceipt(candidate.targets[0].role, revision);
				return receipt && receipt->phase != CommandPhase::Queued && receipt->phase != CommandPhase::Executing; }), "native terminal receipt arrives");
			return receipt.value_or(WindowCandidateReceipt{});
		};
		const auto initialLeft = Read(0), initialRight = Read(1);
		WindowCandidate pair; pair.count = 2; pair.frameSerial = 700;
		pair.targets = { Target(0), Target(1) };
		OffsetRect(&pair.targets[0].bounds, 11, 7);
		OffsetRect(&pair.targets[1].bounds, 11, 7);
		hiddenTestBlockedBoundsSurface.store(1);
		const auto failed = Submit(pair);
		hiddenTestBlockedBoundsSurface.store(-1);
		Check(failed.phase == CommandPhase::Rejected && failed.completedMask == 0,
			"second-window failure rejects entire pair rather than acknowledging half");
		const auto rolledLeft = Read(0), rolledRight = Read(1);
		Check(EqualRect(&rolledLeft.bounds, &initialLeft.bounds) && EqualRect(&rolledRight.bounds, &initialRight.bounds),
			"second-window failure restores both real native rectangles");
		pair.frameSerial = 701;
		const auto committed = Submit(pair);
		Check(committed.phase == CommandPhase::Committed && committed.completedMask == 3,
			"retry succeeds only with both exact native members");
		const auto beforeRepeat = service.CandidateDiagnostics();
		const auto repeated = Submit(pair);
		const auto afterRepeat = service.CandidateDiagnostics();
		Check(repeated.phase == CommandPhase::Committed && beforeRepeat.boundsChanges == afterRepeat.boundsChanges,
			"repeated pair bounds are native no-op");

		WindowCandidate shown; shown.targets[0] = Target(0); shown.targets[0].applyBounds = false;
		shown.targets[0].visibility = WindowCandidateVisibility::Show;
		Check(Submit(shown).phase == CommandPhase::Committed, "show native target before stale hide test");
		const auto beforeShow = service.CandidateDiagnostics();
		Check(Submit(shown).phase == CommandPhase::Committed, "repeat show confirms native state");
		const auto afterShow = service.CandidateDiagnostics();
		Check(afterShow.visibilityChanges == beforeShow.visibilityChanges && afterShow.promotes == beforeShow.promotes,
			"ordinary repeat show neither writes visibility nor promotes");
		{
			// 不靠时序：已有回执时，重复的画布命令保留它，真正的显隐变化使它失效。
			const auto canvas = [&](DrawpadSurfaceVisibility visibility)
			{
				return service.SetClickThrough(WindowRole::DrawpadPresentation, true, {})
					&& service.SetClickThrough(WindowRole::Drawpad, false, {})
					&& service.SetDrawpadSurfaceVisibility(visibility);
			};
			Check(canvas(DrawpadSurfaceVisibility::Primary), "canvas enters draw mode");
			shown.targets[0] = Target(0); shown.targets[0].applyBounds = false; shown.targets[0].visibility = WindowCandidateVisibility::Show;
			const auto held = Submit(shown);
			Check(held.phase == CommandPhase::Committed && canvas(DrawpadSurfaceVisibility::Primary)
				&& service.CandidateCurrent(Roles[0], held.revision), "repeated canvas commands keep an unread pager receipt");
			Check(canvas(DrawpadSurfaceVisibility::Hidden) && !service.CandidateCurrent(Roles[0], held.revision),
				"a real canvas visibility change still retires the receipt");
		}
		WindowCandidate promoted; promoted.targets[0] = Target(3); promoted.targets[0].applyBounds = false;
		promoted.targets[0].visibility = WindowCandidateVisibility::Show; promoted.targets[0].promote = true;
		Check(Submit(promoted).phase == CommandPhase::Committed
			&& service.CandidateDiagnostics().promotes == afterShow.promotes + 1,
			"explicit promote owns group ordering");
		Check(Submit(shown).phase == CommandPhase::Committed
			&& GetWindow(service.Handle(Roles[3]), GW_HWNDPREV) == service.Handle(WindowRole::Bar),
			"ordinary show preserves the explicitly promoted sibling below Bar");
		WindowCandidate stale = shown; stale.targets[0].generation += 1;
		stale.targets[0].visibility = WindowCandidateVisibility::Hide;
		Check(Submit(stale).phase != CommandPhase::Committed && Read(0).visible,
			"old-generation safety hide cannot touch current native HWND");

		HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr), release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		hiddenTestOwnerEntered.store(entered); hiddenTestOwnerRelease.store(release);
		const bool posted = entered && release && PostMessageW(service.Handle(Roles[0]), HiddenTestOwnerGateMessage, 0, 0);
		const bool gated = posted && WaitForSingleObject(entered, 2000) == WAIT_OBJECT_0;
		Check(gated, "candidate cancellation gates the real owner");
		const auto executed = service.CandidateDiagnostics().executed;
		WindowCandidate cancelled; cancelled.targets[0] = Target(0); OffsetRect(&cancelled.targets[0].bounds, 100, 0);
		const auto cancelRevision = gated ? service.PublishCandidate(cancelled) : 0;
		if (cancelRevision) service.CancelCandidate(Roles[0], cancelRevision);
		Check(cancelRevision && !service.CandidateCurrent(Roles[0], cancelRevision), "queued cancel invalidates atomic candidate immediately");
		if (release) SetEvent(release);
		if (cancelRevision) Check(WaitFor([&] { return service.CandidateDiagnostics().executed > executed; }), "cancelled native work retires after owner resumes");
		const auto afterCancel = Read(0);
		Check(EqualRect(&afterCancel.bounds, &pair.targets[0].bounds), "cancelled queued bounds never execute");
		Check(service.Hide(Roles[0]) && service.Hide(Roles[3]) && service.SetBounds(Roles[0], initialLeft.bounds)
			&& service.SetBounds(Roles[1], initialRight.bounds), "restore fixture before production renderer starts");
		hiddenTestOwnerEntered.store(nullptr); hiddenTestOwnerRelease.store(nullptr);
		if (entered) CloseHandle(entered); if (release) CloseHandle(release);
		service.SetCandidateDiagnosticsEnabled(false);
		std::fprintf(stderr, "[WindowCandidateNative] failures=%d\n", failures);
		return failures;
	}

	int RunHiddenPageDirectMoveTests(const std::function<bool()>& gateOwner,
		const std::function<void()>& releaseOwner)
	{
		int failures=0;auto Check=[&](bool value,const char* why, std::source_location where = std::source_location::current()){ (void)Inkeys::Testing::Record(value, why, where); if(!value){++failures;std::fprintf(stderr,"[PageDirectNative] FAIL %s\n",why);}};
		auto& service=Inkeys::Window::GetService();
		auto Step=[&]{const FrameContext context{Inkeys::UI::RenderPipeline::GetDeviceEpoch(),Inkeys::UI::RenderPipeline::GetSharedAssets(),std::chrono::steady_clock::now()};
			for(std::size_t i=0;i<Clients.size();++i)(void)RenderSurface(i,context);};
		auto Until=[&](auto&& predicate){const auto end=std::chrono::steady_clock::now()+5s;
			while(std::chrono::steady_clock::now()<end){Step();if(predicate())return true;std::this_thread::sleep_for(1ms);}return predicate();};
		auto ppt=Snapshot();ppt.layout.bottomPairScale=1;ppt.layout.middlePairScale=1;ppt.layout.showBottomPair=true;ppt.layout.showMiddlePair=false;
		ppt.presentationActive=ppt.presentationVisible=true;++ppt.publicationRevision;PublishPptState(ppt);
		const bool pairReady = Until([&]{return !InputSnapshot(0).locked&&!InputSnapshot(0).nativePending&&!InputSnapshot(1).nativePending
			&&!nativeFrames[0].revision&&!nativeFrames[1].revision&&!surfaces[0].scene.AnimationActive()&&!surfaces[1].scene.AnimationActive();});
		Check(pairReady,"pair fixture reaches fully acknowledged interactive idle frame");
		if (!pairReady)
			for (const std::size_t index : {0u, 1u})
			{
				const auto input = InputSnapshot(index);
				auto& state = surfaces[index];
				std::fprintf(stderr,"[PageDirectNative] ready-detail surface=%zu visible=%d locked=%d native_pending=%d state_visible=%d state_locked=%d bounds=%d layout=%d animation=%d fonts=%d native_revision=%llu input_publication=%llu published=%llu mode=%u session=%llu\n",
					index,input.visible,input.locked,input.nativePending,state.targetVisible,state.inputLocked,state.bounds.active,
					state.scene.Geometry().layoutAnimating,state.scene.AnimationActive(),state.scene.FontAnimationsActive(),
					static_cast<unsigned long long>(nativeFrames[index].revision),static_cast<unsigned long long>(input.nativePublicationRevision),
					static_cast<unsigned long long>(publishedRevision.load()),static_cast<unsigned>(input.mode),static_cast<unsigned long long>(input.pptSession));
			}
		if (pairReady)
		{
			// 重放一个真实延迟到达的“过渡中仍锁定”候选，像素/几何与当前帧完全相同。
			// 这能稳定覆盖没有新像素时的锁元数据交接，不靠额外业务revision刷新或直接解锁。
			auto late = confirmedNativeFrames[0];
			late.inputLocked = true;
			late.pixels.pixelsSubmitted = false;
			late.candidate.frameSerial = ++nextNativeFrameSerial[0];
			late.sceneSerial = surfaces[0].scene.CapturePresentationCandidate();
			late.revision = service.PublishCandidate(late.candidate);
			Check(late.revision != 0, "late locked candidate enters the real native owner queue");
			nativeInputBarrier[0].store(true, std::memory_order_release);
			nativeFrames[0] = std::move(late);
			bool lateConsumed = false;
			const auto lateDeadline = std::chrono::steady_clock::now() + 5s;
			while (!lateConsumed && std::chrono::steady_clock::now() < lateDeadline)
			{
				const auto actual = service.SurfaceSnapshot(Roles[0]);
				const auto snapshot = SnapshotForRender();
				const auto [monitor, dpiScale, uiScale] = LayoutMonitor();
				const FrameContext context{Inkeys::UI::RenderPipeline::GetDeviceEpoch(),
					Inkeys::UI::RenderPipeline::GetSharedAssets(), std::chrono::steady_clock::now()};
				if (actual) lateConsumed = ConsumeNativeSurfaceReceipt(0, snapshot, context, *actual,
					monitor, dpiScale, uiScale, directMoveRevision.load(std::memory_order_acquire));
				if (!lateConsumed) std::this_thread::sleep_for(1ms);
			}
			Check(lateConsumed && InputSnapshot(0).locked && !surfaces[0].inputLocked
				&& !surfaces[0].scene.AnimationActive(), "real old-frame ACK preserves its locked metadata after visual settling");
			const bool lockGate = gateOwner && gateOwner();
			Check(lockGate, "lock-only reconciliation pauses the real native owner");
			Step();
			Check(nativeFrames[0].revision && !nativeFrames[0].inputLocked
				&& InputSnapshot(0).locked && InputSnapshot(0).nativePending,
				"lock-only change queues a new confirmation while old input remains barred");
			if (releaseOwner) releaseOwner();
			Check(Until([&] { return !InputSnapshot(0).locked && !InputSnapshot(0).nativePending
				&& !nativeFrames[0].revision; }), "only the matching real owner ACK reopens settled input");
		}
		for(const bool failSecond:{false,true})
		{
			const auto pairCommitsBefore = hiddenTestNativePairCommits;
			const auto initial=service.SurfaceSnapshot(Roles[0]);if(!initial||!initial->known){Check(false,"pair has known native baseline");break;}
			const auto page=surfaces[0].scene.Layout().buttons[PageWidget-1].localPixels;
			const POINT local{(page.left+page.right)/2,(page.top+page.bottom)/2};
			const auto outset=surfaces[0].scene.PresentationOutsetPixels();
			Inkeys::UI::UI3::SurfaceInputEvent event;event.window=initial->hwnd;event.message=WM_LBUTTONDOWN;
			event.logicalPointValid=true;event.logicalPoint=local;event.hitButtonId=PageWidget;event.backgroundHit=true;
			event.semanticRevision=InputSnapshot(0).semanticRevision;event.screenPoint={initial->bounds.left+local.x+outset,initial->bounds.top+local.y+outset};
			PageControlInputEvent(event,nullptr);
			Check(surfaces[0].pointerActive&&surfaces[0].dragPending,"real input handler admits Page drag session");
			const bool gated=gateOwner&&gateOwner();Check(gated,"pair move pauses real owner");
			event.message=WM_MOUSEMOVE;event.screenPoint.x+=45;event.screenPoint.y-=35;PageControlInputEvent(event,nullptr);
			event.message=WM_LBUTTONUP;event.screenPoint.x+=25;event.screenPoint.y-=20;PageControlInputEvent(event,nullptr);
			{std::scoped_lock lock(dragCommitMutex);Check(dragCommitTrackers[0].pending&&dragCommitTrackers[0].released,
				"Move plus final Up retains pair ownership before complete mask3 ACK");}
			const auto nativeRevision=nativePairMoves[0].nativeRevision;
			Check(nativeRevision!=0,"production input queued the latest two-window native candidate");
			if(failSecond)hiddenTestBlockedBoundsSurface.store(1);
			if(releaseOwner)releaseOwner();
			std::optional<Inkeys::Window::WindowCandidateReceipt> nativeReceipt;
			const auto nativeDeadline=std::chrono::steady_clock::now()+5s;
			while(!nativeReceipt&&std::chrono::steady_clock::now()<nativeDeadline){nativeReceipt=service.TryReadCandidateReceipt(Roles[0],nativeRevision);std::this_thread::sleep_for(1ms);}
			Check(nativeReceipt && (failSecond ? nativeReceipt->phase==Inkeys::Window::CommandPhase::Rejected&&nativeReceipt->completedMask==0
				: nativeReceipt->phase==Inkeys::Window::CommandPhase::Committed&&nativeReceipt->completedMask==3),
				"actual native pair terminal phase is verified before any fallback or replacement pixels");
			Check(Until([&]{std::scoped_lock lock(dragCommitMutex);return !dragCommitTrackers[0].pending;}),
				failSecond?"second-window failure rolls back then converges latest pair without another input":"latest pair converges after one Up without another input");
			hiddenTestBlockedBoundsSurface.store(-1);
			Check(hiddenTestNativePairCommits == pairCommitsBefore + (failSecond ? 0 : 1),
				"released pair consumes exactly one actual mask3 receipt; rejected pair cannot be counted through fallback");
			Check(Until([&]{return !InputSnapshot(0).nativePending&&!InputSnapshot(1).nativePending
				&&!nativeFrames[0].revision&&!nativeFrames[1].revision&&!surfaces[0].scene.AnimationActive()&&!surfaces[1].scene.AnimationActive();}),"pair new geometry opens input and returns idle only after its actual receipt");
			for(const std::size_t index:{0u,1u})
			{
				const auto native=service.SurfaceSnapshot(Roles[index]);const auto logical=CurrentBounds(surfaces[index].bounds);const auto padding=surfaces[index].scene.PresentationOutsetPixels();
				const RECT expected{logical.left-padding,logical.top-padding,logical.right+padding,logical.bottom+padding};
				Check(native&&native->known&&native->visible&&EqualRect(&native->bounds,&expected),"both pair HWNDs match the final successful logical geometry");
			}
		}
		std::fprintf(stderr,"[PageDirectNative] failures=%d\n",failures);return failures;
	}

	// Insert beside RunHiddenWindowCandidateContracts. Call before Acquire(), non-perf only.
	int RunHiddenWorkspaceWindowContracts()
	{
		using namespace Inkeys::Window;
		int failures = 0;
		auto Check = [&](bool value, const char* why, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(value, why, where);
			if (!value) { ++failures; std::fprintf(stderr, "[WorkspaceWindowNative] FAIL %s\n", why); }
		};
		auto WaitFor = [&](auto&& predicate)
		{
			const auto deadline = std::chrono::steady_clock::now() + 7s;
			while (std::chrono::steady_clock::now() < deadline)
			{ if (predicate()) return true; std::this_thread::sleep_for(1ms); }
			return predicate();
		};
		auto Terminal = [](CommandPhase phase) { return phase != CommandPhase::Queued && phase != CommandPhase::Executing; };
		auto& service = GetService();
		auto Read = [&](WindowRole role)
		{
			std::optional<WindowSurfaceState> value;
			Check(WaitFor([&] { value = service.SurfaceSnapshot(role); return value && value->known; }), "read known owner snapshot");
			return value.value_or(WindowSurfaceState{});
		};
		const auto originalLeft = Read(Roles[0]), originalRight = Read(Roles[1]), originalPresentation = Read(WindowRole::DrawpadPresentation);

		// 真正持有 UI 租约时 owner 只能保留最新 pair；不能回放旧位置或提前 ACK。
		service.SetCandidateDiagnosticsEnabled(true);
		const auto beforeMoves = service.CandidateDiagnostics();
		auto heldPair = service.TryAcquirePresentationLease(Roles[0], Roles[1]);
		Check(static_cast<bool>(heldPair), "UI acquires both pair roles before owner admission");
		WindowCandidate move; move.count = 2; move.frameSerial = 800;
		for (std::size_t i = 0; i < 2; ++i)
		{
			const auto& actual = i ? originalRight : originalLeft;
			auto& target = move.targets[i]; target.role = Roles[i]; target.hwnd = actual.hwnd;
			target.generation = actual.generation; target.bounds = actual.bounds;
			target.presentationRevision = heldPair.Revision(Roles[i]); target.requirePresentationMatch = true;
			OffsetRect(&target.bounds, 11, 7);
		}
		std::uint64_t firstMove = 0, lastMove = 0;
		Check(WaitFor([&] { firstMove = service.PublishCandidate(move); return firstMove != 0; }), "first pair intent admitted without waiting for lease");
		for (auto& target : move.targets) OffsetRect(&target.bounds, 23, 13);
		++move.frameSerial;
		Check(WaitFor([&] { lastMove = service.PublishCandidate(move); return lastMove != 0; }), "latest pair replaces waiting geometry");
		Check(!service.TryReadCandidateReceipt(Roles[0], lastMove) && !service.CandidateCurrent(Roles[0], firstMove),
			"lease-held pair never reports early success or keeps obsolete candidate current");
		heldPair.Reset();
		std::optional<WindowCandidateReceipt> moved;
		Check(WaitFor([&] { moved = service.TryReadCandidateReceipt(Roles[0], lastMove); return moved && Terminal(moved->phase); }), "lease release wakes owner to complete latest pair");
		Check(moved && moved->phase == CommandPhase::Committed && moved->completedMask == 3
			&& EqualRect(&moved->actual[0].bounds, &move.targets[0].bounds) && EqualRect(&moved->actual[1].bounds, &move.targets[1].bounds),
			"real pair receipt contains only latest requested native rectangles");
		Check(service.CandidateDiagnostics().boundsChanges == beforeMoves.boundsChanges + 2, "owner performs exactly one bounds write per pair member");
		Check(service.SetBounds(Roles[0], originalLeft.bounds) && service.SetBounds(Roles[1], originalRight.bounds), "restore pair geometry before rendering tests");
		service.SetCandidateDiagnosticsEnabled(false);

		const bool ownsDisplay = !Inkeys::Display::GetSnapshot();
		if (ownsDisplay && !Inkeys::Display::Initialize())
		{ Check(false, "real display snapshot initializes for native workspace policy"); return failures; }
		std::atomic_uint notifications = 0, unknownAtNotification = 0;
		service.SetWorkspaceProgressObserver([&]
		{
			for (const auto role : { WindowRole::Drawpad, WindowRole::DrawpadPresentation })
			{
				const auto actual = service.SurfaceSnapshot(role);
				// try-read 竞争可以返回空；返回值却不能仍是失效中的旧快照。
				if (actual && !actual->known) unknownAtNotification.fetch_add(1);
			}
			notifications.fetch_add(1);
		});
		WorkspaceWindowPolicy policy; policy.revision = 900; policy.whiteboard = false;
		policy.selectionMode = true; policy.hideDrawpad = true; // 全过程不显示画布，也不把屏外 HWND 搬到主屏。
		// 桌面策略已无背景表面租约，由现有分页窗口消息闸门确定性地停住 owner。
		HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr), release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		hiddenTestOwnerEntered.store(entered); hiddenTestOwnerRelease.store(release);
		const auto gateOwner = [&] {
			return entered && release && ResetEvent(entered) && ResetEvent(release)
				&& PostMessageW(service.Handle(Roles[0]), HiddenTestOwnerGateMessage, 0, 0)
				&& WaitForSingleObject(entered, 2000) == WAIT_OBJECT_0;
		};
		const auto releaseOwner = [&] { if (release) SetEvent(release); };
		Check(gateOwner(), "real overlay owner paused before async preparation");
		const auto notifiedBeforePrepare = notifications.load();
		auto prepare = service.RequestPrepareWorkspaceWindowPolicy(policy);
		Check(static_cast<bool>(prepare) && prepare.Phase() == CommandPhase::Queued && !prepare.Prepared() && !prepare.Current(),
			"async prepare admission exposes neither terminal state nor prepared payload");
		releaseOwner();
		Check(WaitFor([&] { return Terminal(prepare.Phase()); }), "async native preparation reaches terminal phase");
		const auto prepared = prepare.Prepared();
		Check(prepare.Phase() == CommandPhase::Committed && prepared && prepare.Current()
			&& prepared->policy.revision == policy.revision, "actual owner prepare yields exact current immutable payload");
		Check(WaitFor([&] { return notifications.load() > notifiedBeforePrepare; }), "prepare completion wakes registered coordinator observer");
		if (prepared)
		{
			Check(gateOwner(), "real overlay owner paused before native command admission");
			const auto notifiedBeforeComplete = notifications.load();
			auto complete = service.RequestCompleteWorkspaceWindowPolicy(policy, *prepared);
			Check(static_cast<bool>(complete) && complete.Phase() == CommandPhase::Queued && !complete.Current(), "async Complete is not native success at admission");
			releaseOwner();
			Check(WaitFor([&] { return Terminal(complete.Phase()); }), "async actual Complete finishes");
			Check(complete.Phase() == CommandPhase::Committed && complete.Current(), "matching real native policy completion is current");
			Check(WaitFor([&] { return notifications.load() > notifiedBeforeComplete; }), "Complete emits actual completion observer wake");
			for (const auto role : { WindowRole::Drawpad, WindowRole::DrawpadPresentation })
				Check(!Read(role).visible, "headless workspace fixture never reveals canvas or background");
			RECT changed = originalPresentation.bounds; OffsetRect(&changed, 3, 0);
			Check(service.SetBounds(WindowRole::DrawpadPresentation, changed), "later same-generation native geometry change succeeds");
			const auto actual = Read(WindowRole::DrawpadPresentation);
			Check(actual.hwnd == originalPresentation.hwnd && actual.generation == originalPresentation.generation
				&& EqualRect(&actual.bounds, &changed) && !complete.Current(), "same HWND/generation native change invalidates old workspace proof");
			Check(service.SetBounds(WindowRole::DrawpadPresentation, originalPresentation.bounds), "restore presentation geometry");
			++policy.revision;
			auto stale = *prepared; stale.policy = policy; ++stale.primary.generation;
			auto wrong = service.RequestCompleteWorkspaceWindowPolicy(policy, stale);
			Check(WaitFor([&] { return Terminal(wrong.Phase()); }) && wrong.Phase() != CommandPhase::Committed && !wrong.Current(),
				"wrong-generation prepared payload cannot complete native policy");
		}

		Check(gateOwner(), "real overlay owner paused before native command admission");
		const auto cancelledWake = notifications.load(); ++policy.revision;
		auto cancelled = service.RequestPrepareWorkspaceWindowPolicy(policy);
		Check(cancelled.Phase() == CommandPhase::Queued, "queued cancellation begins before native execution");
		cancelled.Cancel();
		Check(cancelled.Phase() == CommandPhase::Cancelled && !cancelled.Prepared() && !cancelled.Current(), "queued cancel never exposes a prepared success");
		releaseOwner();
		Check(WaitFor([&] { return notifications.load() > cancelledWake; }), "owner drains cancelled request and notifies without native success");

		// Guard 只在真实 CommandCompletion 已进入 Executing 后暂停；退出测试不会借用悬空栈。
		struct ExecutingGate
		{
			HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr), release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			std::atomic_bool ready = false, armed = true;
			WorkspaceWindowReceipt receipt;
			~ExecutingGate() { if (entered) CloseHandle(entered); if (release) CloseHandle(release); }
		};
		auto gate = std::make_shared<ExecutingGate>();
		Check(gateOwner(), "real overlay owner paused before native command admission"); ++policy.revision;
		gate->receipt = service.RequestPrepareWorkspaceWindowPolicy(policy, [gate]
		{
			if (gate->ready.load(std::memory_order_acquire) && gate->receipt.Phase() == CommandPhase::Executing && gate->armed.exchange(false))
			{ if (gate->entered) SetEvent(gate->entered); if (gate->release) (void)WaitForSingleObject(gate->release, 5000); }
			return true;
		});
		gate->ready.store(true, std::memory_order_release); releaseOwner();
		const bool executing = gate->entered && gate->release && WaitForSingleObject(gate->entered, 2000) == WAIT_OBJECT_0;
		Check(executing && gate->receipt.Phase() == CommandPhase::Executing, "real owner publishes Executing before guard blocks");
		gate->receipt.Cancel();
		Check(!executing || (gate->receipt.Phase() == CommandPhase::Executing && !gate->receipt.Prepared()), "cancelled in-flight owner is not prematurely retired or ready");
		if (gate->release) SetEvent(gate->release);
		Check(WaitFor([&] { return Terminal(gate->receipt.Phase()); }) && gate->receipt.Phase() != CommandPhase::Committed,
			"in-flight cancellation retires only after owner unwinds");
		service.SetWorkspaceProgressObserver({});
		Check(unknownAtNotification.load() == 0, "observer never receives terminal wake before owner snapshot publication");
		Check(service.Hide(WindowRole::DrawpadPresentation) && service.SetBounds(WindowRole::DrawpadPresentation, originalPresentation.bounds), "workspace fixture leaves presentation surface hidden and restored");
		hiddenTestOwnerEntered.store(nullptr); hiddenTestOwnerRelease.store(nullptr);
		if (entered) CloseHandle(entered); if (release) CloseHandle(release);
		if (ownsDisplay) Inkeys::Display::Shutdown();
		std::fprintf(stderr, "[WorkspaceWindowNative] failures=%d notifications=%u\n", failures, notifications.load());
		return failures;
	}

	int RunHiddenWindowTests()
	{
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		int failures = 0;
		auto Check = [&](bool valid, const char* why, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(valid, why, where);
			if (!valid)
			{
				++failures;
				std::fprintf(stderr, "[PageControlHidden] FAIL %s\n", why);
			}
		};

		const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(com)) return 2;
		const HRESULT initializedPipeline = Inkeys::UI::RenderPipeline::Initialize();
		if (FAILED(initializedPipeline)) { CoUninitialize(); return 3; }
		auto& service = Inkeys::Window::GetService();
		const std::wstring suffix = L".PageControl.Hidden."
			+ std::to_wstring(GetCurrentProcessId());
		auto Make = [&](WindowRole role, const wchar_t* name, WNDPROC proc)
		{
			Inkeys::Window::WindowSpec spec;
			spec.role = role;
			spec.className = std::wstring(L"Inkeys") + name + suffix;
			spec.title = L"Inkeys PageControl hidden test";
			spec.x = -30000;
			spec.y = -30000;
			spec.width = 64;
			spec.height = 64;
			spec.style = WS_POPUP | WS_CLIPCHILDREN;
			spec.exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
			spec.windowProc = proc;
			spec.visible = false;
			spec.bindMessages = false;
			return spec;
		};
		std::vector<Inkeys::Window::WindowSpec> specs;
		specs.push_back(Make(WindowRole::MagnifierHost, L"Magnifier", DefWindowProcW));
		specs.push_back(Make(WindowRole::DrawpadPresentation, L"Presentation", DefWindowProcW));
		specs.push_back(Make(WindowRole::Drawpad, L"Drawpad", DefWindowProcW));
		for (std::size_t index = 0; index < Roles.size(); ++index)
			specs.push_back(Make(Roles[index],
				index == 0 ? L"BottomLeft" : index == 1 ? L"BottomRight"
					: index == 2 ? L"MiddleLeft" : L"MiddleRight",
				PageControlWindowProc));
		specs.push_back(Make(WindowRole::Bar, L"Bar", DefWindowProcW));
		if (!service.Start(std::move(specs)))
		{
			Inkeys::UI::RenderPipeline::Shutdown();
			CoUninitialize();
			return 4;
		}
		hiddenTestMonitorEnabled.store(true, std::memory_order_release);
		const bool transitionPerformance = GetEnvironmentVariableW(
			L"INKEYS_PAGE_CONTROL_TRANSITION_PERF", nullptr, 0) != 0;
		if (!transitionPerformance)
		{
			failures += RunHiddenWindowCandidateContracts();
			failures += RunHiddenWorkspaceWindowContracts();
		}
		bool acquired = Acquire();
		Check(acquired, "four production render clients register");
		if (acquired && transitionPerformance)
		{
			failures += RunHiddenWindowTransitionPerformance();
		}
		else if (acquired)
		{
			std::atomic_int acknowledged = 0;
			SetPptCallbacks({ .pagePresented = [&](std::uint64_t,
				std::uint64_t, int, int, std::uint64_t) { acknowledged.fetch_add(1); } });
			auto WaitFor = [&](auto&& predicate)
			{
				const auto deadline = std::chrono::steady_clock::now() + 5s;
				while (std::chrono::steady_clock::now() < deadline)
				{
					if (predicate()) return true;
					std::this_thread::sleep_for(20ms);
				}
				return predicate();
			};
			auto VisibleMask = [&]
			{
				std::uint8_t mask = 0;
				for (std::size_t index = 0; index < Roles.size(); ++index)
					if (IsWindowVisible(service.Handle(Roles[index])))
						mask |= static_cast<std::uint8_t>(1U << index);
				return mask;
			};
			{
				HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
				HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
				hiddenTestOwnerEntered.store(entered); hiddenTestOwnerRelease.store(release);
				std::atomic_uint peerFrames = 0;
				const bool registered = Inkeys::UI::RenderPipeline::Register(Client::Settings,
					[&](const FrameContext&) { peerFrames.fetch_add(1); return FrameResult::Continue; });
				Check(registered, "owner-delay peer client registers");
				const bool posted = entered && release && PostMessageW(service.Handle(Roles[0]), HiddenTestOwnerGateMessage, 0, 0);
				Check(posted && WaitForSingleObject(entered, 2000) == WAIT_OBJECT_0, "real overlay owner enters deterministic delay gate");
				const auto peerBefore = peerFrames.load();
				const auto hitBefore = surfaces[0].scene.PresentedGeneration();
				// 新语义 Hidden 帧必须请求 native ACK，不能命中已确认的 idle 快路。
				PptState hidden; hidden.layout.epoch = 1; hidden.publicationRevision = 1;
				PublishPptState(hidden); RequestAll();
				std::this_thread::sleep_for(120ms);
				Check(peerFrames.load() >= peerBefore + 3, "delayed window owner cannot block other RenderPipeline clients");
				Check(surfaces[0].scene.PresentedGeneration() == hitBefore && acknowledged.load() == 0,
					"pending real owner ACK neither publishes hits nor confirms page UI-ready");
				// 先释放 gate 再注销/关闭，失败路径也不会等待自己挡住的 owner。
				if (release) SetEvent(release);
				if (registered) Inkeys::UI::RenderPipeline::Unregister(Client::Settings);
				Check(WaitFor([&] { return surfaces[0].scene.PresentedGeneration() > hitBefore; }), "owner release completes latest hidden receipt");
				hiddenTestOwnerEntered.store(nullptr); hiddenTestOwnerRelease.store(nullptr);
				if (entered) CloseHandle(entered); if (release) CloseHandle(release);
			}
			PptState ppt;
			ppt.layout.session = 1;
			ppt.layout.epoch = 1;
			ppt.publicationRevision = 1;
			ppt.targetRevision = 1;
			ppt.presentationActive = true;
			ppt.presentationVisible = true;
			ppt.currentPage = 1;
			ppt.totalPage = 3;
			ppt.layout.bottomPairScale = 3.0F;
			ppt.layout.middlePairScale = 3.0F;
			// 左窗 ULW 一直失败，右窗可先成功，但绝不能提前满足页码回执。
			hiddenTestBlockedUlwSurface.store(0, std::memory_order_release);
			PublishPptState(ppt);
			Check(WaitFor([&] { return VisibleMask() == 2; })
				&& acknowledged.load() == 0,
				"one-sided ULW failure leaves peer visible without page ack");
			hiddenTestBlockedUlwSurface.store(-1, std::memory_order_release);
			Check(WaitFor([&] { return VisibleMask() == 3
				&& acknowledged.load() == 1; }),
				"failed peer retries and completes without new pointer or publication");
			{
				// 隐藏后故意拒绝一侧 Show：像素已成功不等于 native 已完成。
				ppt.presentationActive = false; ppt.presentationVisible = false; ++ppt.publicationRevision;
				PublishPptState(ppt); Check(WaitFor([&] { return VisibleMask() == 0; }), "native-failure fixture first hides peers");
				const auto hiddenTargetsReleased = [&]
				{
					std::scoped_lock renderLock(renderTransactionMutex);
					for (auto& state : surfaces)
						if (state.frameTarget->PixelSize().width != 0 || state.frameTarget->DeviceContext()) return false;
					return true;
				};
				Check(WaitFor(hiddenTargetsReleased), "real Hide receipts retire all hidden PageControl targets");
				RequestAll();
				std::this_thread::sleep_for(60ms);
				Check(hiddenTargetsReleased(), "hidden control wakes do not rebuild retired backing");
				hiddenTestBlockedNativeSurface.store(0);
				const auto previousAck = acknowledged.load();
				ppt.presentationActive = true; ppt.presentationVisible = true; ++ppt.targetRevision; ++ppt.publicationRevision;
				PublishPptState(ppt);
				Check(WaitFor([&] { return VisibleMask() == 2; }) && acknowledged.load() == previousAck,
					"ULW success with native Show failure cannot acknowledge a partial pair");
				Check(InputSnapshot(0).nativePending, "native failure keeps fresh pointer and business admission closed");
				hiddenTestBlockedNativeSurface.store(-1);
				Check(WaitFor([&] { return VisibleMask() == 3 && acknowledged.load() == previousAck + 1; }),
					"native failure retry completes without another publication");
				// 后续既有断言以当前目标为起点，保持原单侧资源故障用例的计数。
				acknowledged.store(1);
			}
			{
				std::scoped_lock renderLock(renderTransactionMutex);
				surfaces[0].backingCapacity = { 1024, 1024 };
				surfaces[0].forceFullPresentation = true;
			}
			hiddenTestBlockedResourceSurface.store(0, std::memory_order_release);
			ppt.currentPage = 2;
			++ppt.targetRevision;
			++ppt.publicationRevision;
			PublishPptState(ppt);
			Check(WaitFor([&]
			{
				std::scoped_lock renderLock(renderTransactionMutex);
				return surfaces[0].backingCapacity.cx == 1
					&& surfaces[0].backingCapacity.cy == 1;
			}) && acknowledged.load() == 1,
				"resource failure drops only the failed side's stale backing high-water mark");
			hiddenTestBlockedResourceSurface.store(-1, std::memory_order_release);
			Check(WaitFor([&] { return VisibleMask() == 3
				&& acknowledged.load() == 2; }),
				"resource retry restores the current page without a new input event");
			{
				std::scoped_lock renderLock(renderTransactionMutex);
				Check(surfaces[0].committedBackingCapacity.cx < 1024
					&& surfaces[0].committedBackingCapacity.cy < 1024,
					"recovery allocation fits current presentation instead of stale capacity");
			}
			ppt.layout.showBottomPair = false;
			ppt.layout.showMiddlePair = true;
			++ppt.publicationRevision;
			PublishPptState(ppt);
			Check(WaitFor([&] { return VisibleMask() == 12; }),
				"side-only pair enters from legal offscreen starts and settles");

			constexpr RECT monitor{ -30000, -30000, -28080, -28920 };
			for (const UINT dpi : { 96U, 144U, 192U, 240U })
			{
				hiddenTestBudgetOverrideEnabled.store(dpi == 240U,
					std::memory_order_release);
				hiddenTestDpi.store(dpi, std::memory_order_release);
				ppt.layout.showBottomPair = true;
				ppt.layout.showMiddlePair = true;
				++ppt.publicationRevision;
				PublishPptState(ppt);
				// 测试 DPI 原子不是 Display 事件；显式走产品布局唤醒入口。
				NotifyLayoutChanged();
				const auto expectedRevision = publishedRevision.load(
					std::memory_order_acquire);
				const bool allSettled = WaitFor([&]
				{
					if (VisibleMask() != 15) return false;
					std::scoped_lock renderLock(renderTransactionMutex);
					const auto now = std::chrono::steady_clock::now();
					for (const auto& state : surfaces)
						if (state.observedRevision != expectedRevision
							|| state.bounds.active || state.scene.AnimationActive()
							|| state.scene.AnimationActive()
							|| !state.committedPresentationReady)
							return false;
					return true;
				});
				Check(allSettled, "all four ULW/HWND surfaces settle at large scale");
				if (!allSettled) continue;
				std::scoped_lock renderLock(renderTransactionMutex);
				const auto budget = groupLayoutBudget.budget;
				if (dpi == 240U)
					Check(budget.bitmapLimit == 512
						&& budget.presentationOutsetDip >= 35.0F,
						"different old peer budgets resolve once for the four real windows");
				const auto fitted = ResolveRuntimePageControlLayout(monitor,
					static_cast<float>(dpi) / 96.0F, ppt,
					budget.presentationOutsetDip, budget.bitmapLimit);
				for (std::size_t index = 0; index < Roles.size(); ++index)
				{
					const auto body = surfaces[index].scene.LogicalBounds();
					const auto expected = ResolveSurfaceLayout(SurfaceFor(index),
						monitor, static_cast<float>(dpi) / 96.0F, fitted, {});
					RECT actual{};
					const HWND hwnd = service.Handle(Roles[index]);
					const RECT expectedPresentation =
						surfaces[index].scene.PresentationBounds();
					Check(hwnd && GetWindowRect(hwnd, &actual)
						&& EqualRect(&actual, &expectedPresentation),
						"real PPT HWND matches successful Scene presentation bounds");
					const bool bodyInside = body.left >= monitor.left
						&& body.right <= monitor.right && body.top >= monitor.top
						&& body.bottom <= monitor.bottom;
					const bool bodyMatches = EqualRect(&body,
						&expected.logicalBounds) != FALSE;
					if (!bodyInside || !bodyMatches)
						std::fprintf(stderr, "[PageControlHidden] dpi=%u side=%s "
							"body=(%ld,%ld,%ld,%ld) expected=(%ld,%ld,%ld,%ld) "
							"inside=%d match=%d\n", dpi, SurfaceName(index),
							body.left, body.top, body.right, body.bottom,
							expected.logicalBounds.left, expected.logicalBounds.top,
							expected.logicalBounds.right, expected.logicalBounds.bottom,
							bodyInside ? 1 : 0, bodyMatches ? 1 : 0);
					Check(bodyInside && bodyMatches,
						"each final visible body is inside the offscreen target monitor");
					const POINT center{ (body.right - body.left) / 2,
						(body.bottom - body.top) / 2 };
					Check(surfaces[index].scene.HitTestBackground(center),
						"visible body keeps its input hit geometry");
					ComPtr<ID2D1Image> target;
					auto* context = surfaces[index].frameTarget->DeviceContext();
					if (context) context->GetTarget(&target);
					ComPtr<ID2D1Bitmap1> bitmap;
					if (!target || FAILED(target.As(&bitmap)))
					{ Check(false, "visible surface has a readable bitmap"); continue; }
					ComPtr<ID2D1Bitmap1> readable;
					const auto properties = D2D1::BitmapProperties1(
						D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
						bitmap->GetPixelFormat());
					if (FAILED(context->CreateBitmap(bitmap->GetPixelSize(),
						nullptr, 0, &properties, &readable))
						|| FAILED(readable->CopyFromBitmap(nullptr, bitmap.Get(), nullptr)))
					{ Check(false, "visible surface pixels copy back"); continue; }
					D2D1_MAPPED_RECT mapped{};
					if (FAILED(readable->Map(D2D1_MAP_OPTIONS_READ, &mapped)))
					{ Check(false, "visible surface pixels map"); continue; }
					const LONG outset = surfaces[index].scene.PresentationOutsetPixels();
					const LONG sampleX = center.x + outset;
					const LONG sampleY = center.y + outset;
					const auto pixelSize = bitmap->GetPixelSize();
					const bool sampleInside = sampleX >= 0 && sampleY >= 0
						&& static_cast<UINT>(sampleX) < pixelSize.width
						&& static_cast<UINT>(sampleY) < pixelSize.height;
					Check(sampleInside, "body readback sample fits backing bitmap");
					if (sampleInside)
						Check(mapped.bits[sampleY * mapped.pitch + sampleX * 4 + 3] > 16,
							"both sides carry nontransparent current body pixels");
					readable->Unmap();
				}
			}
			hiddenTestBudgetOverrideEnabled.store(false,
				std::memory_order_release);
			ppt.layout.bottomPairScale = ppt.layout.middlePairScale = 1.0F;
			++ppt.publicationRevision;
			PublishPptState(ppt);
			const auto smallerRevision = publishedRevision.load(
				std::memory_order_acquire);
			Check(WaitFor([&]
			{
				std::scoped_lock renderLock(renderTransactionMutex);
				for (const auto& state : surfaces)
					if (state.observedRevision != smallerRevision || state.bounds.active)
						return false;
				return true;
			}), "all four controls settle after large-to-small setting change");
			ppt.layout.bottomPairScale = ppt.layout.middlePairScale = 3.0F;
			++ppt.publicationRevision;
			PublishPptState(ppt);
			const auto largerRevision = publishedRevision.load(
				std::memory_order_acquire);
			Check(WaitFor([&]
			{
				std::scoped_lock renderLock(renderTransactionMutex);
				for (const auto& state : surfaces)
					if (state.observedRevision != largerRevision || state.bounds.active)
						return false;
				return true;
			}), "all four controls settle after small-to-large setting change");
			ppt.whiteboardCovered = true;
			ppt.presentationVisible = false;
			++ppt.publicationRevision;
			PublishPptState(ppt);
			Check(WaitFor([&] { return VisibleMask() == 0; }),
				"all four PPT windows retire while the independent whiteboard covers the show");
			ppt.whiteboardCovered = false;
			ppt.presentationVisible = true;
			++ppt.publicationRevision;
			PublishPptState(ppt);
			Check(WaitFor([&] { return VisibleMask() == 15; }),
				"PPT four-surface layout returns after whiteboard coverage");
			// 与性能 fixture 一样先排空四客户端，再串行驱动原生窗口夹具，避免第二个 D2D owner。
			for (const auto client : Clients) Inkeys::UI::RenderPipeline::Unregister(client);
			HANDLE backgroundEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			HANDLE backgroundRelease = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			hiddenTestOwnerEntered.store(backgroundEntered); hiddenTestOwnerRelease.store(backgroundRelease);
			const auto gateNativeOwner = [&] {
				if (!backgroundEntered || !backgroundRelease) return false;
				ResetEvent(backgroundEntered); ResetEvent(backgroundRelease);
				return PostMessageW(service.Handle(Roles[0]), HiddenTestOwnerGateMessage, 0, 0)
					&& WaitForSingleObject(backgroundEntered, 2000) == WAIT_OBJECT_0;
			};
			const auto releaseNativeOwner = [&] { if (backgroundRelease) SetEvent(backgroundRelease); };
			failures += RunHiddenPageDirectMoveTests(gateNativeOwner, releaseNativeOwner);
			failures += Inkeys::UI::Bar::RunBarNativeDirectMoveTests(gateNativeOwner, releaseNativeOwner);
			hiddenTestOwnerEntered.store(nullptr); hiddenTestOwnerRelease.store(nullptr);
			if (backgroundEntered) CloseHandle(backgroundEntered); if (backgroundRelease) CloseHandle(backgroundRelease);
			SetPptCallbacks({});
			Release();
		}
		hiddenTestBlockedUlwSurface.store(-1, std::memory_order_release);
		hiddenTestBlockedResourceSurface.store(-1, std::memory_order_release);
		hiddenTestBlockedNativeSurface.store(-1, std::memory_order_release);
		hiddenTestMonitorEnabled.store(false, std::memory_order_release);
		hiddenTestBudgetOverrideEnabled.store(false, std::memory_order_release);
		service.StopAndJoin();
		Inkeys::UI::RenderPipeline::Shutdown();
		CoUninitialize();
		std::fprintf(stderr, "[PageControlHidden] failures=%d\n", failures);
		return failures ? 1 : 0;
	}

#if INKEYS_TESTING
	// 画布显隐命令会作废全部窗口的在途候选。即使画布可见性没有变化，翻页栏换页后也必须很快重新接受点击。
	constexpr UINT InterferenceStallMessage = WM_APP + 0x3A1;
	LRESULT CALLBACK InterferenceDrawpadProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		// 模拟窗口线程正在处理耗时的画布消息。
		if (message == InterferenceStallMessage) { std::this_thread::sleep_for(std::chrono::milliseconds(wParam)); return 0; }
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}

	int RunHiddenPagerCanvasInterferenceTests()
	{
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		int failures = 0;
		auto Check = [&](bool valid, const char* why, std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(valid, why, where);
			if (!valid) { ++failures; std::fprintf(stderr, "[PagerInterference] FAIL %s\n", why); }
		};
		if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 2;
		if (FAILED(Inkeys::UI::RenderPipeline::Initialize())) { CoUninitialize(); return 3; }
		auto& service = Inkeys::Window::GetService();
		const std::wstring suffix = L".PagerInterference." + std::to_wstring(GetCurrentProcessId());
		auto Make = [&](WindowRole role, const wchar_t* name, WNDPROC proc)
		{
			Inkeys::Window::WindowSpec spec;
			spec.role = role;
			spec.className = std::wstring(L"Inkeys") + name + suffix;
			spec.title = L"Inkeys pager interference test";
			spec.x = spec.y = -30000;
			spec.width = spec.height = 64;
			spec.style = WS_POPUP | WS_CLIPCHILDREN;
			spec.exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
			spec.windowProc = proc;
			spec.visible = false;
			spec.bindMessages = false;
			return spec;
		};
		std::vector<Inkeys::Window::WindowSpec> specs;
		specs.push_back(Make(WindowRole::MagnifierHost, L"Magnifier", DefWindowProcW));
		specs.push_back(Make(WindowRole::DrawpadPresentation, L"Presentation", DefWindowProcW));
		specs.push_back(Make(WindowRole::Drawpad, L"Drawpad", InterferenceDrawpadProc));
		constexpr const wchar_t* names[]{ L"BottomLeft", L"BottomRight", L"MiddleLeft", L"MiddleRight" };
		for (std::size_t index = 0; index < Roles.size(); ++index)
			specs.push_back(Make(Roles[index], names[index], PageControlWindowProc));
		specs.push_back(Make(WindowRole::Bar, L"Bar", DefWindowProcW));
		if (!service.Start(std::move(specs))) { Inkeys::UI::RenderPipeline::Shutdown(); CoUninitialize(); return 4; }
		hiddenTestMonitorEnabled.store(true, std::memory_order_release);
		Inkeys::Testing::StartSessionLog();
		const bool acquired = Acquire();
		Check(acquired, "four production render clients register");
		if (acquired)
		{
			using Clock = std::chrono::steady_clock;
			const auto Open = [&]
			{
				for (const std::size_t index : { 0u, 1u })
				{
					const auto input = InputSnapshot(index);
					if (!input.visible || input.locked || input.nativePending) return false;
				}
				return true;
			};
			// 返回重新接受点击所用毫秒数；超过上限返回 -1。
			const auto WaitOpen = [&](std::chrono::milliseconds limit)
			{
				const auto begin = Clock::now();
				while (Clock::now() - begin < limit)
				{
					if (Open()) return std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
					std::this_thread::sleep_for(1ms);
				}
				return -1.0;
			};
			// 页码确认决定画布能否书写，与能否点击分开测。
			std::atomic_uint64_t acknowledged = 0;
			SetPptCallbacks({ .pagePresented = [&](std::uint64_t, std::uint64_t target, int, int, std::uint64_t) { acknowledged.store(target); } });
			const auto WaitAck = [&](std::uint64_t target, std::chrono::milliseconds limit)
			{
				const auto begin = Clock::now();
				while (Clock::now() - begin < limit)
				{
					if (acknowledged.load() == target) return std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
					std::this_thread::sleep_for(1ms);
				}
				return -1.0;
			};
			const auto HitNext = [&]
			{
				RECT next{}; LONG outset = 0;
				{
					std::scoped_lock renderLock(renderTransactionMutex); // 场景由渲染线程改写。
					next = surfaces[1].scene.Layout().buttons[NextWidget - 1].localPixels;
					outset = surfaces[1].scene.PresentationOutsetPixels();
				}
				RECT window{}; const HWND hwnd = service.Handle(Roles[1]); GetWindowRect(hwnd, &window);
				return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(window.left + outset + (next.left + next.right) / 2,
					window.top + outset + (next.top + next.bottom) / 2));
			};
			PptState ppt;
			ppt.layout.session = 1; ppt.layout.epoch = 1; ppt.layout.showBottomPair = true; ppt.layout.showMiddlePair = false;
			ppt.publicationRevision = 1; ppt.targetRevision = 1;
			ppt.presentationActive = true; ppt.presentationVisible = true;
			ppt.currentPage = 1; ppt.totalPage = 200;
			PublishPptState(ppt);
			Check(WaitOpen(5s) >= 0, "bottom pair becomes interactive");
			Check(service.SetDrawpadSurfaceVisibility(Inkeys::Window::DrawpadSurfaceVisibility::Primary), "canvas is visible in draw mode");

			std::atomic_int intervalUs = -1; // 负数表示不干扰。
			std::atomic_uint commands = 0;
			std::jthread interference([&](std::stop_token stop)
			{
				while (!stop.stop_requested())
				{
					const int wait = intervalUs.load(std::memory_order_acquire);
					if (wait < 0) { std::this_thread::sleep_for(1ms); continue; }
					// 与状态循环每轮提交的画布命令相同。
					(void)service.SetClickThrough(WindowRole::DrawpadPresentation, true, {});
					(void)service.SetClickThrough(WindowRole::Drawpad, false, {});
					(void)service.SetDrawpadSurfaceVisibility(Inkeys::Window::DrawpadSurfaceVisibility::Primary);
					commands.fetch_add(1);
					const auto until = Clock::now() + std::chrono::microseconds(wait);
					while (Clock::now() < until) std::this_thread::yield(); // 休眠会被系统计时粒度限制在约 64 Hz。
				}
			});
			if (Inkeys::Testing::TakeShard())
			for (const int interval : { -1, 100000, 33000, 16000, 8000, 4000, 2000 })
			{
				intervalUs.store(interval, std::memory_order_release);
				const auto rateBegin = Clock::now(); const auto commandBegin = commands.load();
				double worst = 0, total = 0, ackWorst = 0; int opened = 0, stuck = 0, closed = 0, ackMissing = 0;
				for (int turn = 0; turn < 12 && stuck < 2 && ackMissing < 2; ++turn)
				{
					++ppt.currentPage; ++ppt.targetRevision; ++ppt.publicationRevision;
					// 偶数轮只换页；奇数轮连布局身份一起换，必须等到真实回执才能重新开放。
					const bool contentOnly = turn % 2 == 0;
					if (!contentOnly) ++ppt.layout.epoch;
					PublishPptState(ppt);
					if (contentOnly)
					{
						for (const auto until = Clock::now() + 60ms; Clock::now() < until; std::this_thread::sleep_for(1ms))
							if (!Open()) { ++closed; break; }
					}
					else if (const double elapsed = WaitOpen(1000ms); elapsed >= 0) { ++opened; total += elapsed; worst = (std::max)(worst, elapsed); }
					else ++stuck;
					if (const double ack = WaitAck(ppt.targetRevision, 1000ms); ack >= 0) ackWorst = (std::max)(ackWorst, ack);
					else ++ackMissing;
				}
				const double seconds = std::chrono::duration<double>(Clock::now() - rateBegin).count();
				const double rate = (commands.load() - commandBegin) / seconds;
				intervalUs.store(-1, std::memory_order_release);
				const double recovery = WaitOpen(2s);
				std::fprintf(stderr, "[PagerInterference] interval_us=%d actual_hz=%.0f reopened=%d stuck=%d avg_ms=%.0f worst_ms=%.0f closed_by_page_turn=%d ack_missing=%d ack_worst_ms=%.0f recovery_ms=%.0f\n",
					interval, rate, opened, stuck, opened ? total / opened : -1.0, worst, closed, ackMissing, ackWorst, recovery);
				// 干扰没有达到会造成饿死的频率时，本轮证明不了什么。
				if (interval > 0 && interval <= 2000) Check(rate > 100, "interference reaches the starving rate");
				Check(closed == 0, "an ordinary page turn keeps pager input open");
				Check(ackMissing == 0 && ackWorst < 500, "page acknowledgement still reaches the canvas");
				if (interval < 0) Check(stuck == 0 && worst < 500, "page turns reopen pager input without interference");
				else Check(stuck == 0, "unchanged canvas visibility commands must not keep pager input closed");
				Check(recovery >= 0, "pager input reopens after interference stops");
			}
			// 窗口线程持续繁忙，翻页栏静止或带加载动画；不发画布命令。
			if (Inkeys::Testing::TakeShard())
				for (const bool preparing : { false, true })
					for (const unsigned stall : { 0u, 10u, 25u, 50u })
					{
						std::jthread busy([&](std::stop_token stop)
						{
							const HWND drawpad = service.Handle(WindowRole::Drawpad);
							while (stall && !stop.stop_requested()) (void)SendMessageW(drawpad, InterferenceStallMessage, stall, 0);
						});
						double worst = 0, total = 0; int opened = 0, stuck = 0;
						for (int turn = 0; turn < 8 && stuck < 2; ++turn)
						{
							++ppt.currentPage; ++ppt.targetRevision; ++ppt.publicationRevision;
							++ppt.layout.epoch; // 换布局身份才需要等待真实回执。
							ppt.pagePreparing = preparing;
							PublishPptState(ppt);
							const double elapsed = WaitOpen(1000ms);
							if (elapsed < 0) ++stuck;
							else { ++opened; total += elapsed; worst = (std::max)(worst, elapsed); }
						}
						busy.request_stop(); busy.join();
						const double recovery = WaitOpen(2s);
						std::fprintf(stderr, "[PagerInterference] owner_stall_ms=%u preparing=%d opened=%d stuck=%d avg_ms=%.0f worst_ms=%.0f recovery_ms=%.0f\n",
							stall, preparing ? 1 : 0, opened, stuck, opened ? total / opened : -1.0, worst, recovery);
						Check(stuck == 0, "a busy window thread must not keep pager input closed");
						Check(recovery >= 0, "pager input reopens after the window thread is free");
						ppt.pagePreparing = false;
					}
			// 屏障遗留为关闭且画面静止：期间点击被挡住而不是落到画布，并能自行重新开放。
			const auto idle = Clock::now() + 5s;
			const auto Settled = [&] { std::scoped_lock renderLock(renderTransactionMutex);
				return !nativeFrames[1].revision && !surfaces[1].scene.AnimationActive(); };
			while (!Settled() && Clock::now() < idle) std::this_thread::sleep_for(5ms);
			std::this_thread::sleep_for(100ms);
			nativeInputBarrier[1].store(true, std::memory_order_release);
			Check(!Open() && HitNext() == HTCLIENT, "a visible pager blocks clicks while it waits for confirmation");
			RequestAll();
			Check(WaitOpen(1000ms) >= 0, "an idle pager resubmits until its input reopens");
			{
				// 窗口线程停住超过 1 秒：点击保持关闭并留下诊断，放行后自行恢复。
				HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr), release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
				hiddenTestOwnerEntered.store(entered); hiddenTestOwnerRelease.store(release);
				Check(PostMessageW(service.Handle(Roles[0]), HiddenTestOwnerGateMessage, 0, 0)
					&& WaitForSingleObject(entered, 2000) == WAIT_OBJECT_0, "window thread is held");
				++ppt.layout.epoch; ++ppt.publicationRevision;
				PublishPptState(ppt);
				std::this_thread::sleep_for(1300ms);
				Check(!Open(), "a held window thread keeps a changed layout closed");
				SetEvent(release);
				Check(WaitOpen(2s) >= 0, "pager reopens once the window thread resumes");
				hiddenTestOwnerEntered.store(nullptr); hiddenTestOwnerRelease.store(nullptr);
				std::this_thread::sleep_for(200ms);
				CloseHandle(entered); CloseHandle(release);
			}
			ppt.layout.showBottomPair = false; ++ppt.publicationRevision;
			PublishPptState(ppt);
			const auto hidden = Clock::now() + 3s;
			while (IsWindowVisible(service.Handle(Roles[1])) && Clock::now() < hidden) std::this_thread::sleep_for(5ms);
			Check(!IsWindowVisible(service.Handle(Roles[1])) && HitNext() == HTTRANSPARENT, "a hidden pager never blocks the canvas");
			interference.request_stop(); interference.join();
			SetPptCallbacks({});
			Release();
		}
		hiddenTestMonitorEnabled.store(false, std::memory_order_release);
		service.StopAndJoin();
		Inkeys::UI::RenderPipeline::Shutdown();
		CoUninitialize();
		const auto log = Inkeys::Testing::StopSessionLog();
		const auto stalled = log.find("[PagerInput] result=stalled");
		Check(stalled != std::string::npos && log.find("[PagerInput] result=recovered", stalled) != std::string::npos,
			"a long wait leaves one stalled and one recovered log line");
		std::fprintf(stderr, "[PagerInterference] failures=%d\n", failures);
		return failures ? 1 : 0;
	}
#endif

	bool Acquire()
	{
		std::scoped_lock lifecycleLock(lifecycleMutex);
		const unsigned previous = referenceCount.load(std::memory_order_acquire);
		if (previous != 0)
		{
			referenceCount.store(previous + 1, std::memory_order_release);
			return true;
		}
		// Release 可由 HWND owner 发起异步排空；禁止新代复用仍被旧 worker 引用的对象。
		if(!inputContexts.empty()){
			if(!Inkeys::UI::UI3::DrainInteractionSurfaceCallbacks())return false;
			// 上一代异步清理可能尚未调度成功；排空后由新 Acquire 补齐，不能继承旧手势或资源。
			{std::unique_lock renderLock(renderTransactionMutex);std::scoped_lock inputLock(inputSnapshotMutex);
				inputPresentations={};LogSurfaceFrameTargets(false);for(auto& surface:surfaces)surface=SurfaceState{};groupLayoutBudget={};middleSnap={};}
			inputContexts.clear();
		}
		for(auto& deadline:loadingDeadlines)deadline.Publish(std::chrono::steady_clock::time_point::max());
		for(auto& deadline:idleDeadlines)deadline.Publish(std::chrono::steady_clock::time_point::max());
		initialized.store(true, std::memory_order_release);
		const auto lifecycle=inputLifecycle.fetch_add(1,std::memory_order_acq_rel)+1;
		for(std::size_t index=0;index<Roles.size();++index){
			const HWND hwnd=Inkeys::Window::GetService().Handle(Roles[index]);
			if(hwnd){
				auto context=std::make_unique<InputRegistrationContext>(InputRegistrationContext{index,lifecycle});
				Inkeys::UI::UI3::RegisterInteractionSurface(hwnd,lifecycle,PageControlInputEvent,PageControlInputTick,PageControlInputCancel,context.get());
				inputContexts.push_back(std::move(context));
			}
		}
		for (std::size_t index = 0; index < Clients.size(); ++index)
		{
			if (!Inkeys::UI::RenderPipeline::Register(Clients[index],
				[index](const FrameContext& context)
				{
					return RenderSurface(index, context);
				}))
			{
				for (std::size_t registered = 0; registered < index; ++registered)
					Inkeys::UI::RenderPipeline::Unregister(Clients[registered]);
				initialized.store(false, std::memory_order_release);
				for(const auto role:Roles)Inkeys::UI::UI3::UnregisterInteractionSurface(Inkeys::Window::GetService().Handle(role));
				(void)Inkeys::UI::UI3::DrainInteractionSurfaceCallbacks();
				return false;
			}
		}
		displaySubscription = Inkeys::Display::Subscribe(
			[](Inkeys::Display::SnapshotPtr)
			{
				if (initialized.load(std::memory_order_acquire)) RequestAll();
			});
		referenceCount.store(1, std::memory_order_release);
		LogSurfaceFrameTargets(true);
		RequestAll();
		return true;
	}

	static void ResetReleasedSurfaces(std::unique_lock<std::mutex>& lifecycleLock)
	{
		std::array<PptContinuousPress, 4> presses{};
		{
			std::unique_lock renderLock(renderTransactionMutex);
			std::scoped_lock inputLock(inputSnapshotMutex);
			inputPresentations = {};
			LogSurfaceFrameTargets(false);
			for (std::size_t i = 0; i < surfaces.size(); ++i)
			{
				presses[i] = surfaces[i].continuousPress;
				surfaces[i] = {};
			}
			groupLayoutBudget = {};
			middleSnap = {};
		}
		lifecycleLock.unlock();
		for (auto& press : presses) RetireContinuousPress(press, press.id);
	}

	void Release() noexcept
	{
		std::unique_lock lifecycleLock(lifecycleMutex);
		const unsigned count = referenceCount.load(std::memory_order_acquire);
		if (count == 0) return;
		if (count > 1)
		{
			referenceCount.store(count - 1, std::memory_order_release);
			return;
		}
		referenceCount.store(0, std::memory_order_release);
		initialized.store(false, std::memory_order_release);
		{ std::scoped_lock lock(snapshotMutex); debugNavigationDelay={}; }
		for(auto& deadline:loadingDeadlines)deadline.Publish(std::chrono::steady_clock::time_point::max());
		for(auto& deadline:idleDeadlines)deadline.Publish(std::chrono::steady_clock::time_point::max());
		for(const auto role:Roles)Inkeys::UI::UI3::UnregisterInteractionSurface(Inkeys::Window::GetService().Handle(role));
		wheelInputGeneration.fetch_add(1, std::memory_order_acq_rel);
		{
			std::scoped_lock lock(localWheelMutex);
			localWheelRead = localWheelWrite = localWheelCount = 0;
		}
		displaySubscription.Reset();
		for (const Client client : Clients)
			Inkeys::UI::RenderPipeline::Unregister(client);
		// 已运行回调也已排空，清掉它们最后一次可能发布的截止时间。
		for(auto& deadline:loadingDeadlines)deadline.Publish(std::chrono::steady_clock::time_point::max());
		for(auto& deadline:idleDeadlines)deadline.Publish(std::chrono::steady_clock::time_point::max());
		auto& service = Inkeys::Window::GetService();
		for (std::size_t pair = 0; pair < nativePairMoves.size(); ++pair) CancelNativePairMove(pair);
		for (std::size_t index = 0; index < Roles.size(); ++index)
		{
			CancelNativeSurfaceFrame(index);
			confirmedNativeFrames[index] = {};
			nativeInputBarrier[index].store(true, std::memory_order_release);
			if (service.Hide(Roles[index]))
			{
				{
					std::scoped_lock lock(snapshotMutex);
					pageCommit.FinishSurface(static_cast<std::uint8_t>(1U << index), false);
				}
				Inkeys::UI::Bar::PublishBorderCursorSurfaceBounds(
					static_cast<unsigned int>(index), {}, false);
			}
		}
		{
			std::scoped_lock dragLock(dragCommitMutex);
			dragCommitTrackers = {};
		}
		if (Inkeys::UI::UI3::DrainInteractionSurfaceCallbacks()) ResetReleasedSurfaces(lifecycleLock);
		else
		{
			// 窗口 owner 不能等待可能正在向它提交窗口效果的 worker。
			(void)QueueUserWorkItem([](void*) -> DWORD {
				std::unique_lock lock(lifecycleMutex);
				if (referenceCount.load(std::memory_order_acquire) == 0 &&
					Inkeys::UI::UI3::DrainInteractionSurfaceCallbacks()) ResetReleasedSurfaces(lock);
				return 0;
			}, nullptr, WT_EXECUTEDEFAULT);
		}
	}

	WNDPROC WindowProc() noexcept { return PageControlWindowProc; }

	void FlushPositionCommits()
	{
		// 保存边沿汇入已经成功提交但回调尚未运行的几何，不等待窗口或候选。
		for (std::size_t pair = 0; pair < dragCommitTrackers.size(); ++pair)
			FlushCommittedDrag(pair);
	}

	void SetPptCallbacks(PptCallbacks callbacks)
	{
		std::scoped_lock lock(callbackMutex);
		pptCallbacks = std::move(callbacks);
	}

	PptIdleFadeSnapshot ReadPptIdleFadeSnapshot() noexcept
	{
		std::scoped_lock lock(snapshotMutex);
		return {publishedPpt.layout.session,publishedPpt.idleFadeSeconds,
			publishedPpt.presentationActive&&publishedPpt.presentationVisible,publishedPpt.idleFadeMainBar};
	}

	void PublishPptState(const PptState& state) noexcept
	{
		PptState merged = state;
		// 只在独立白板交接时遮挡四窗；普通放映布局和场次发布之间仍保活底栏。
		merged.whiteboardCovered |= ::WhiteboardTransactionActive();
		bool changed = false, mainIdleChanged = false;
		{
			std::scoped_lock dragLock(dragCommitMutex);
			std::scoped_lock snapshotLock(snapshotMutex);
			auto waitFields=WaitingFields(merged,-1,publishedRevision.load(std::memory_order_relaxed));
			if(WaitTrace::Enabled()){
				waitFields.previousPublication=publishedPpt.publicationRevision;waitFields.previousRevision=waitFields.revision;
				if(!waitFields.epoch&&!(waitFields.flags&WaitTrace::Preparing)){waitFields.session=publishedPpt.navigationWaiting.session;waitFields.epoch=publishedPpt.navigationWaiting.epoch;
					waitFields.direction=static_cast<unsigned>(publishedPpt.navigationWaiting.direction);}
			}
			if (!MergePptPublication(publishedPpt, merged)) {
				WaitTrace::Capture(WaitTrace::Stage::Model,waitFields,WaitTrace::Result::MergeRejected);return;
			}
			if (merged.layout.session != publishedPpt.layout.session
				|| merged.layout.epoch != publishedPpt.layout.epoch)
			{
				dragCommitTrackers = {};
				handedOffDragVersions = {};
				directMoveRevision.fetch_add(1, std::memory_order_release);
			}
			PreserveOwnedDragLayouts(merged);
			{
				// 非控件发起的页码变化（翻页笔/键盘/滚轮/PPT内点击）立即淡化四个控件；新场次从不透明开始。
				const auto now = std::chrono::steady_clock::now();
				const std::chrono::steady_clock::time_point controlNavigation{ std::chrono::steady_clock::duration(
					lastControlNavigation.load(std::memory_order_acquire)) };
				if (IsPptExternalPageTurn(publishedPpt.layout.session, publishedPpt.currentPage,
					merged.layout.session, merged.currentPage, now - controlNavigation < PptControlNavigationGrace))
					externalTurnSerial.fetch_add(1, std::memory_order_acq_rel);
				else if (merged.layout.session != publishedPpt.layout.session)
					for (std::size_t index = 0; index < idleFade.size(); ++index) MarkIdleActivity(index, now);
			}
			mainIdleChanged = publishedPpt.layout.session != merged.layout.session
				|| publishedPpt.presentationActive != merged.presentationActive
				|| publishedPpt.presentationVisible != merged.presentationVisible
				|| publishedPpt.idleFadeSeconds != merged.idleFadeSeconds
				|| publishedPpt.idleFadeMainBar != merged.idleFadeMainBar;
			changed = !ArePptStatesEquivalent(publishedPpt, merged);
			bool changesInput = changed && !SamePptClickMeaning(publishedPpt, merged);
			publishedPpt = merged;
			const bool debugWaiting = debugNavigationDelay.Pending();
			RetireStaleDebugNavigationLocked();
			changesInput |= changed && debugWaiting && !debugNavigationDelay.Pending();
			if (changed) AdvancePublicationLocked(changesInput);
			if(changed)waitFields.flags|=WaitTrace::Changed;
			waitFields.revision=publishedRevision.load(std::memory_order_relaxed);
			WaitTrace::Capture(WaitTrace::Stage::Model,waitFields,changed?WaitTrace::Result::Accepted:WaitTrace::Result::Unchanged);
		}
		AcknowledgePage(merged, 0);
		if (changed) { RequestAll(); Inkeys::Plugin::GlobalUiCenter().MarkDirty(); }
		// 页码变化不唤醒/重置主栏闲置策略，只有相关配置或场景载荷变化才通知。
		if (mainIdleChanged) Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
	}

	static PresentationButtons ResolvePresentationButtons(const PptState& ppt, bool delayed) noexcept;
	PresentationButtons ReadPresentationButtons() noexcept
	{
		if (!initialized.load(std::memory_order_acquire)) return {};
		PptState ppt;
		bool delayed = false;
		{
			std::scoped_lock lock(snapshotMutex);
			ppt = publishedPpt;
			delayed = debugNavigationDelay.Matches(ppt, {}); // 调试用的延迟翻页等待期间，三个按钮都灰显
		}
		return ResolvePresentationButtons(ppt, delayed);
	}

	PresentationButtons ResolvePresentationButtons(const PptState& ppt, bool delayed) noexcept
	{
		PresentationButtons result;
		result.active = ppt.presentationActive;
		if (!ppt.presentationActive) return result;
		result.endPage = IsPptEndPage(ppt);
		result.currentPage = ppt.currentPage;
		result.totalPage = ppt.totalPage;
		for (std::size_t index = 0; index < surfaces.size(); ++index)
		{
			const auto input = InputSnapshot(index);
			result.visible |= input.visible && input.mode == WorkspaceMode::PptCompact;
		}
		// 用户可以在设置里隐藏翻页控件，放映本身仍可翻页。
		if (!ppt.presentationVisible || ppt.whiteboardCovered || ::WhiteboardSwitching() || delayed) return result;
		const auto interactive = ResolvePptRecoveryInteractive(ppt.recovery);
		result.previous = interactive[0];
		result.page = interactive[1];
		result.next = interactive[2];
		return result;
	}

	bool PressPresentationButton(PresentationButton button)
	{
		if (!initialized.load(std::memory_order_acquire)) return false;
		PptState ppt;
		bool delayed = false;
		{
			std::scoped_lock lock(snapshotMutex);
			ppt = publishedPpt;
			delayed = debugNavigationDelay.Matches(ppt, {});
		}
		// 能不能按与下面核对的场次取自同一份快照。
		const auto state = ResolvePresentationButtons(ppt, delayed);
		if (!(button == PresentationButton::Page ? state.page : button == PresentationButton::Next ? state.next : state.previous)) return false;
		if (button == PresentationButton::Page) return InvokePptPreview(ppt.recovery);
		// 与按下时相同：把这次操作钉在当前放映场次与工作区上，换场后不能生效。
		const auto token = Business::CapturePptInputSession();
		const auto workspace = PptNavigationWorkspaceEpoch();
		if (token.active && (token.localSession != ppt.layout.session || !Business::IsCurrentPptInputSession(token))) return false;
		decltype(PptCallbacks::nextPage) callback;
		{
			std::scoped_lock lock(callbackMutex);
			callback = button == PresentationButton::Next ? pptCallbacks.nextPage : pptCallbacks.previousPage;
		}
		if (!callback) return false;
		// 先登记控件发起的翻页，随后的页码发布不会被当成翻页笔或键盘翻页。
		lastControlNavigation.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_release);
		callback(token, workspace);
		return true;
	}

	bool CanAcceptPptWheel(const Business::PptSessionToken& session) noexcept
	{
		if (!initialized.load(std::memory_order_acquire) || !session.active) return false;
		const auto ppt = Snapshot();
		return ppt.presentationVisible && !ppt.whiteboardCovered && session.localSession != 0
			&& ppt.layout.session == session.localSession
			&& !::WhiteboardSwitching();
	}

	void ResetWheelInput() noexcept
	{
		// 仅 Bar owner 改累计器；原生线程只捕获原子代次和投递值。
		wheelInputGeneration.fetch_add(1, std::memory_order_acq_rel);
		globalWheelAccumulator.Reset();
		localWheelAccumulator.Reset();
		localWheelSession = 0;
	}

	void ConsumePptWheel(const Business::PptSessionToken& session,
		std::uint64_t routeGeneration, short delta) noexcept
	{
		if (!delta || !CanAcceptPptWheel(session)
			|| !Business::IsCurrentPptInputSession(session))
		{
			globalWheelAccumulator.Reset();
			return;
		}
		const auto ppt = Snapshot();
		if (ppt.layout.session != session.localSession || !ppt.presentationVisible
			|| ppt.whiteboardCovered || ::WhiteboardSwitching()) return;
		const int steps = globalWheelAccumulator.Consume(routeGeneration, delta);
		// 完整刻度立即尝试既有业务门禁；被节流拒绝的不排队等待以后补翻。
		for (int remaining = std::abs(steps); remaining > 0; --remaining)
			Business::QueuePptInputDirection(session, steps < 0);
	}

	void DrainLocalWheel() noexcept
	{
		for (unsigned batch = 0; batch < 16; ++batch)
		{
			LocalWheelRequest request;
			{
				std::scoped_lock lock(localWheelMutex);
				if (!localWheelCount) break;
				request = localWheels[localWheelRead];
				localWheelRead = (localWheelRead + 1) % localWheels.size();
				--localWheelCount;
			}
			if (request.generation != wheelInputGeneration.load(std::memory_order_acquire)
				|| !CanAcceptPptWheel(request.session)
				|| !Business::IsCurrentPptInputSession(request.session))
			{
				localWheelAccumulator.Reset();
				continue;
			}
			if (localWheelSession != request.session.localSession)
			{
				localWheelSession = request.session.localSession;
				localWheelAccumulator.Reset();
			}
			const auto ppt = Snapshot();
			if (!ppt.presentationVisible || ppt.layout.session != request.session.localSession
				|| ppt.whiteboardCovered || ::WhiteboardSwitching()) continue;
			const int steps = localWheelAccumulator.Consume(request.generation, request.delta);
			for (int remaining = std::abs(steps); remaining > 0; --remaining)
				Business::QueuePptInputDirection(request.session, steps < 0);
		}
	}

	void SetDebugEnabled(bool enabled) noexcept
	{
		if (debugEnabled.exchange(enabled, std::memory_order_acq_rel) == enabled)
			return;
		// 开关边界（整窗刷新、重新武装末帧锁存）由各窗表面帧管线在下一次分类时比较观察值处理，这里只唤醒。
		RequestAll();
	}

	void NotifyLayoutChanged() noexcept
	{
		// 设置页在语言提交后通知布局；同窗控件也需要从休眠中刷新本批文案。
		Bar::NotifyHostedBarInputsChanged();
		{
			std::scoped_lock lock(snapshotMutex);
			AdvancePublicationLocked(true);
		}
		RequestAll();
	}

	void CancelPointerCapture() noexcept
	{
		(void)Inkeys::Window::GetService().CancelPointerCapture();
		for(const auto role:Roles){
			Inkeys::UI::UI3::SurfaceInputEvent event;event.window=Inkeys::Window::GetService().Handle(role);
			event.generation=inputLifecycle.load(std::memory_order_acquire);event.message=WM_CANCELMODE;
			if(event.window)(void)Inkeys::UI::UI3::SubmitSurfaceInput(event);
		}
	}
}
