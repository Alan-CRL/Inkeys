#pragma once

#include "Draw3.Bridge.h"
#include "Draw3.CanvasFrameView.h"
#include "Draw3.EnvironmentTarget.h"
#include "Draw3.EnvironmentTransaction.h"
#include "Draw3.Recovery.h"
#include "Draw3.HapticRequest.h"
#include "Draw3.Shortcut.h"
#include "Draw3.MouseInput.h"
#include "Draw3.RtsStartup.h"
#include "Draw3.CanvasPanSettings.h"
#include "Draw3.SpeedEraser.h"
#include "Draw3.PalmEraser.h"
#include "Draw3.PenDiagnostics.h"
#include "Draw3.DevicePerformanceModel.h"
#include "Draw3.PresentationFallbackReport.h"
#include "../../Helper/FailedCleanupDeadline.h"

#include <windows.h>
#include <atomic>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <stop_token>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <vector>

struct IDXGIAdapter;

namespace Inkeys::Drawing::Draw3
{
	struct ShapeFocusTestProbe;
	struct WhiteboardControlsTestProbe;
	namespace Detail
	{
		// Host 与无窗口测试共用真实 revision 发布/等待实现，不以测试专用 helper 代替唤醒链。
		class HostRuntimeRevisionSignal
		{
		public:
			void Reset() noexcept
			{
				revision_.store(0, std::memory_order_release);
			}
			void Publish() noexcept
			{
				{
					// 与 waiter 建立 mutex 握手，避免谓词检查后、进入等待前丢失通知。
					std::scoped_lock lock(mutex_);
					if (revision_.fetch_add(1, std::memory_order_acq_rel) ==
						(std::numeric_limits<std::uint64_t>::max)())
						revision_.store(1, std::memory_order_release);
				}
				condition_.notify_all();
			}
			bool PublishPageChange(
				std::size_t previousPage, std::size_t previousCount,
				std::size_t currentPage, std::size_t currentCount) noexcept
			{
				if (previousPage == currentPage && previousCount == currentCount)
					return false;
				Publish();
				return true;
			}
			[[nodiscard]] std::uint64_t Revision() const noexcept
			{
				return revision_.load(std::memory_order_acquire);
			}
			bool WaitForChange(std::uint64_t revision,
				std::uint32_t timeoutMilliseconds,
				const std::atomic_bool& running, bool waitWhileStopped = false) const noexcept
			{
				std::unique_lock lock(mutex_);
				return condition_.wait_for(lock,
					std::chrono::milliseconds(timeoutMilliseconds),
					[this, revision, &running, waitWhileStopped]
					{
						return Revision() != revision
							|| (!waitWhileStopped && !running.load(std::memory_order_acquire));
					});
			}
			void NotifyAll() const noexcept
			{
				{
					// 停止状态由外部原子发布；这里同步 waiter 的检查/休眠边界。
					std::scoped_lock lock(mutex_);
				}
				condition_.notify_all();
			}

		private:
			std::atomic<std::uint64_t> revision_ = 0;
			mutable std::mutex mutex_;
			mutable std::condition_variable condition_;
		};

		class HostDrawingActivityState
		{
		public:
			using Callback = void (*)(void*, bool) noexcept;

			void Reset() noexcept
			{
				active_.store(false, std::memory_order_release);
			}
			bool Publish(bool active, void* context, Callback callback) noexcept
			{
				if (active_.exchange(active, std::memory_order_acq_rel) == active)
					return false;
				if (callback) callback(context, active);
				return true;
			}
			bool EndIfActive(void* context, Callback callback) noexcept
			{
				return Publish(false, context, callback);
			}
			[[nodiscard]] bool Active() const noexcept
			{
				return active_.load(std::memory_order_acquire);
			}

		private:
			std::atomic_bool active_ = false;
		};

		struct HostAcceptedStrokeContext
		{
			bool running = false;
			Bridge::Workspace desiredWorkspace = Bridge::Workspace::Desktop;
			std::optional<Bridge::PresentationReadyIdentity> desiredPresentation;
			bool commandScenePending = false;
			bool admissionBlocked = false;
		};

		// Host 与无窗口测试共享逻辑场景准入；不把延后的 Present 回执当作 CPU 场景。
		class HostAcceptedStrokeState
		{
		public:
			void BeginHost() noexcept
			{
				std::scoped_lock lock(mutex_);
				if (++hostGeneration_ == 0) ++hostGeneration_;
				scene_ = {};
			}
			void PublishScene(const Bridge::AcceptedStrokeBegin& scene) noexcept
			{
				std::scoped_lock lock(mutex_);
				scene_ = scene;
			}
			void Stamp(Bridge::AcceptedStrokeBegin& accepted) const noexcept
			{
				std::scoped_lock lock(mutex_);
				accepted.hostGeneration = hostGeneration_;
			}
			[[nodiscard]] std::uint64_t HostGeneration() const noexcept
			{
				std::scoped_lock lock(mutex_);
				return hostGeneration_;
			}
			[[nodiscard]] bool IsCurrent(const Bridge::AcceptedStrokeBegin& accepted,
				const HostAcceptedStrokeContext& current) const noexcept
			{
				std::scoped_lock lock(mutex_);
				if (!current.running || current.commandScenePending ||
					accepted.kind == Bridge::CompletedStrokeKind::None ||
					accepted.hostGeneration == 0 || accepted.hostGeneration != hostGeneration_ ||
					accepted.sceneGeneration == 0 || accepted.sceneGeneration != scene_.sceneGeneration ||
					accepted.workspace != scene_.workspace || accepted.pageIndex != scene_.pageIndex ||
					accepted.presentation != scene_.presentation ||
					accepted.workspace != current.desiredWorkspace) return false;
				return accepted.workspace != Bridge::Workspace::Presentation ||
					(accepted.presentation && !current.admissionBlocked &&
						accepted.presentation == current.desiredPresentation);
			}

		private:
			mutable std::mutex mutex_;
			std::uint64_t hostGeneration_ = 0;
			Bridge::AcceptedStrokeBegin scene_;
		};
	}

	// 隐藏窗口验收使用的 mailbox 消息；默认不会开启，产品输入仍由唯一选定后端生产。
	inline constexpr UINT kDraw3HiddenTestContactMessage = WM_APP + 0x3D3u;
	inline constexpr WPARAM kHiddenTestMouseFlag = 0x100u;
	inline constexpr WPARAM kHiddenTestRightMouseFlag = 0x1000u;
	inline constexpr WPARAM kHiddenTestPenTailFlag = 0x2000u;
	inline constexpr WPARAM kHiddenTestTouchFlag = 0x200u;
	inline constexpr WPARAM kHiddenTestIntegratedPenFlag = 0x400u;
	inline constexpr WPARAM kHiddenTestExternalPenFlag = 0x800u;
	inline constexpr WPARAM kHiddenTestNoPressureFlag = 0x4000u;
	inline constexpr WPARAM kHiddenTestDelayedUpFlag = 0x8000u;
	enum class HiddenTestContactPhase : std::uint32_t
	{
		Down = 0,
		Move = 1,
		Up = 2,
		Cancelled = 3,
		Hover = 4,
	};

	struct HostStyleCallbacks
	{
		void* context = nullptr;
		bool (*setExtendedStyleFlags)(void*, HWND, DWORD, DWORD) = nullptr;
	};

	// 只复制拒绝快照；控制台输出由产品调用方退出生命周期闸门后执行。
	struct HostHapticClickDiagnostics
	{
		const char* rejection = nullptr;
		Haptics::Context context;
	};

	struct HostRuntimeCallbacks
	{
		void* context = nullptr;
		void (*drawingActivityChanged)(void*, bool) noexcept = nullptr;
		// 同步发布当前画布目标；产品层在返回前更新 DIP 状态及其 bridge。
		void (*penWidthContextChanged)(void*,
			const Inkeys::Business::PenWidth::Context&) noexcept = nullptr;
		void (*acceptedStrokeBegan)(void*, const Bridge::AcceptedStrokeBegin&) noexcept = nullptr;
		void (*whiteboardThemeEdited)(void*, WhiteboardTheme) noexcept = nullptr;
	};

	enum class HostPresentationMode : std::uint8_t
	{
		Automatic,
		UlwDirtyRect,
		DirectCompositionVisualTree,
		DwmBlurBehind,
		OpaqueComposition,
		OpaqueHwndFlip,
		OpaqueWin7Sequential,
	};

	// 实际后端为 ULW 时由主窗承担选择态；初始化前（Automatic）沿用辅助窗语义。
	constexpr bool HostModeUsesAuxiliarySelection(HostPresentationMode mode) noexcept
	{
		return mode == HostPresentationMode::Automatic || mode == HostPresentationMode::DirectCompositionVisualTree ||
			mode == HostPresentationMode::DwmBlurBehind;
	}

	enum class HostOutputTarget : std::uint8_t
	{
		PrimaryDrawpad,
		SelectionUlw,
	};

	// 显示后的请求独占回执；相同输出版本再次显示也要重新确认。
	struct ShownFrameKey
	{
		std::uint64_t hostGeneration, productRevision, modeRevision, workspaceRevision;
		Bridge::Workspace workspace;
		std::optional<Bridge::PresentationReadyIdentity> page;
		std::size_t pageIndex;
		HostPresentationMode mode;
		HostOutputTarget target;
		std::uint64_t outputRevision, contentRevision, resizeCount, recoveryRevision;
		int width, height;
		std::uint64_t primaryGeneration, auxiliaryGeneration;
		HWND outputWindow = nullptr;
		bool operator==(const ShownFrameKey&) const = default;
	};

	enum class ShownFrameStatus { Pending, Confirmed, Failed };
	struct ShownFrameRequest
	{
		explicit ShownFrameRequest(const ShownFrameKey& expected) : key(expected) {}
		const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
		const ShownFrameKey key;
		std::atomic<ShownFrameStatus> status{ ShownFrameStatus::Pending };
	};

	enum class HostStartupStage : std::uint8_t
	{
		WindowAttached,
		GraphicsReady,
		PresenterReady,
		InputReady,
		ControllerReady,
		FirstFrameCommitted,
	};

	// 隔离回归夹具观察桌面 worker；回调上下文须保活至 Host::Stop 返回。
	struct HostDesktopInkSnapshotsTestHook
	{
		void (*beforeSave)(void*) = nullptr;
		void* context = nullptr;
		void (*afterSave)(void*, const std::wstring& publishedPath) noexcept = nullptr;
	};

	enum class RecoveryPromptResult : std::uint8_t
	{
		Accepted,
		Declined,
		Unavailable,
	};

	struct HostStartOptions
	{
		HostPresentationMode requiredPresentationMode = HostPresentationMode::Automatic;
		// 仅 --draw3-hidden-test 开启合成 mailbox contact 注入，正式产品保持关闭。
		bool enableHiddenTestContactInjection = false;
		// Debug 命令行可显式开启 RTS 数据路径；不与其他控制台开关联动。
		bool enableRtsTrace = false;
		// legacy-compatible HWND 重启后禁止再次选择 DComp。
		bool allowDirectComposition = true;
		HostPresentationMode preferredPresentationMode = HostPresentationMode::Automatic;
		PresentationFallbackReport previousAttempt;
		// 产品需要页码提交确认；独立 Host 无 PageControl 时可显式省略。
		bool requirePresentationUiReady = false;
		// 空路径关闭持久化 worker；产品固定传入 <程序根目录>/Inkeys/Save/Ink。
		std::wstring autoSaveRoot;
		// 崩溃重启后自动恢复墨迹（C1.6b）：启动时的开关值，决定是否建立崩溃恢复会话记录；运行中切换经 ProductState 发布。
		bool crashRecoverInk = false;
		// 恢复线程同步询问，scene 0 桌面、1 白板。lastWriteFileTime 为 FILETIME，回调为空时直接恢复。
		// 只有明确拒绝才结算；无法显示或取消时返回 Unavailable。
		RecoveryPromptResult (*recoveryPrompt)(void* context, int scene, std::uint64_t lastWriteFileTime,
			std::stop_token cancellation) = nullptr;
		void* recoveryPromptContext = nullptr;
		// 静默重启档的崩溃拉起（-CrashTry 且“静默重启”）：不弹窗，直接按“是”处理。
		bool recoverySkipPrompt = false;
		// 崩溃场景是白板且已恢复：请求进入白板（由主线程走现有准入与交接）。
		void (*recoveryEnterWhiteboard)(void* context) = nullptr;
		// 恢复的墨迹在当前画面上可见（桌面装入、PPT 当前页有接管的墨迹）：请求切到绘制。可能在绘制线程上调用，只能置标志。
		void (*recoveryEnterDrawing)(void* context) = nullptr;
		// 设备性能统计文件；空路径 = 只在内存记录（测试/夹具）。产品传入 <程序根目录>/Inkeys/Memory/device-performance.json。
		std::wstring devicePerformancePath;
		WhiteboardTheme whiteboardDefaultTheme;
		void* startupContext = nullptr;
		void (*startupMilestone)(void*, HostStartupStage) noexcept = nullptr;
		bool enableEraserDiagnostics = false; // 默认关闭；仅发布有界快照，不逐点写日志。
		std::optional<SpeedEraser::DisplayScale> hiddenTestDisplayScale;
		// 只在已知启动失败后激活；按值保活，不借用 Main 的局部 scope。
		Shutdown::FailedCleanupSignal failedCleanup;
		// 仅验真 hidden fixture 借用；事件保留到真实 owner join 或进程死亡。
		HANDLE successfulPresentReachedEvent = nullptr;
		HANDLE continueSuccessfulPresentEvent = nullptr;
		// 显式诊断只在本次 run 创建会话；越界容量仅关闭指标，不阻止产品启动。
		bool enableRuntimeMetrics = false;
		std::size_t runtimeMetricsMaximumSamples = 32768;
		// 启动时按值捕获；呈现回退与设备丢失后的恢复沿用本代偏好。
		bool enableHardwareAcceleration = true;
		// 硬件设备创建失败时是否回退 WARP；产品各硬件档均为 true（2026-12-14 起），测试可关闭。
		bool allowWarpFallback = true;
		// 硬件加速可用时的适配器偏好：0 自动 / 1 优先核显 / 2 优先独显（GraphicsAdapterPreference）。
		std::uint8_t adapterPreference = 0;
		bool enableZhaoxinCompatibility = true;
		// “硬件加速（兼容一）”：实际为硬件设备时不看厂商，强制使用兆芯兼容上传。
		bool forceCompatibleUpload = false;
		// DComp waitable 交换链是否在帧开头等待帧延迟句柄；关闭时保留标志但不等待。
		bool enableWaitableWait = true;
		// ULW 主画布异步读回（最多领先一帧、提交不超过刷新率）；关闭 = 同步读回。
		bool enableUlwAsyncReadback = true;
		// 异步读回时对齐 DWM 合成时机提交；无界面配置键，用于实机开/关对照。
		bool enableUlwCompositionAlign = true;
		bool enableDcompCompositionAlign = true;
		// Win7dwm 主画布按 DWM 合成时序微调帧相位，使帧完成贴近合成截止。
		bool enableWin7DwmCompositionAlign = true;
		int frameRate = 120; // 仅在启动时选择画布模型参数组。
		InputPreference inputPreference = InputPreference::Automatic;
		bool largeScreenTouchMode = false;
		bool enableUlwMultiStepCommit = true;
		// 只由显式隐藏自检启用，写入工作线程可在这里等待故障夹具放行。
		void* presentationStoreTestContext = nullptr;
		void (*beforePresentationStoreWriteForTest)(void*) = nullptr;
		HostDesktopInkSnapshotsTestHook desktopInkSnapshotsTestHook;
		std::atomic<uint64_t>* hiddenTestEditorHitGeneration = nullptr;
		ShapeFocusTestProbe* hiddenTestShapeFocus = nullptr;
		WhiteboardControlsTestProbe* hiddenTestControls = nullptr;
		bool hiddenTestFailWhiteboardComposition = false;
		Bridge::CacheBudget (*startupCacheBudget)(IDXGIAdapter*, bool warp, bool win7) = nullptr;
	};

	// 只供显式 hidden caller 读取 worker 事实，不加到普通帧/RuntimeSnapshot 热路。
	struct HostHiddenPersistenceSnapshot
	{
		std::uint64_t desktopAccepted = 0, desktopCommitted = 0;
		std::uint64_t desktopFailed = 0, desktopPending = 0;
		std::uint64_t presentationAccepted = 0, presentationCommitted = 0;
		std::uint64_t presentationLoaded = 0, presentationFailed = 0;
		std::uint64_t presentationEmptyLane = 0; // 已确认空清单的成功加载，是 presentationLoaded 的子集。
		std::uint64_t presentationMerged = 0, presentationCanceled = 0;
		std::uint64_t presentationOutstanding = 0, presentationUnmatchedTerminals = 0;
		std::uint64_t presentationLanePageFailures = 0;
	};

	// GPU owner 按值采集；adapter 描述只在启动和释放前复制，快照不持有 COM 对象。
	struct HostRuntimeMetricsMetadata
	{
		bool graphicsAvailable = false;
		bool adapterAvailable = false;
		std::uint32_t driverType = 0;
		std::uint32_t featureLevel = 0;
		HostPresentationMode presentationMode = HostPresentationMode::Automatic;
		HostOutputTarget outputTarget = HostOutputTarget::PrimaryDrawpad;
		std::uint64_t outputRevision = 0;
		std::int64_t qpcFrequency = 0;
		std::array<wchar_t, 128> adapterDescription{};
	};

	// 进度只用于等待；Session 只能由绘制 owner 或真 join 后的生命周期 owner 读取。
	struct HostRuntimeMetricsSnapshot
	{
		bool enabled = false, unavailable = false, joined = false, sealed = false;
		bool startupFailed = false, runFailed = false, exportUnavailable = false;
		std::uint64_t runSerial = 0;
		std::uint64_t contactSeen = 0, confirmed = 0, pending = 0;
		std::uint64_t invalid = 0, contactDropped = 0, pendingOverflow = 0;
		std::uint64_t frameSerial = 0, presentAttempts = 0;
		std::uint64_t allocatedBytes = 0, payloadByteUpperBound = 0, effectiveSamples = 0;
		HostRuntimeMetricsMetadata metadata;
	};

	// 原子快照仅用于无窗口验收和故障诊断，不暴露 Renderer/Document 所有权。
	struct HostRuntimeSnapshot
	{
		EnvironmentTarget environmentTarget;
		bool running = false;
		std::uint64_t hostGeneration = 0;
		std::uint64_t appliedProductRevision = 0;
		Bridge::Tool appliedTool = Bridge::Tool::Pen;
		bool firstFrameReady = false;
		bool lastPresentSucceeded = false;
		HostPresentationMode presentationMode = HostPresentationMode::Automatic;
		HostInputMode inputMode = HostInputMode::Disabled;
		InputPreference inputPreference = InputPreference::Automatic;
		bool largeScreenForcedRts = false;
		InputPreference resolvedInputBackend = InputPreference::Automatic;
		InputFallback inputFallback = InputFallback::None;
		bool touchpadGestureAvailable = false;
		TouchpadAvailability touchpadGestureAvailability = TouchpadAvailability::BackendDisabled;
		std::uint64_t presentCount = 0;
		std::uint64_t successfulPresentCount = 0;
		std::uint64_t partialPresentCount = 0;
		std::uint64_t resizeCount = 0;
		std::uint64_t clearCommandCount = 0;
		std::uint64_t undoCommandCount = 0;
		std::uint64_t redoCommandCount = 0;
		std::uint64_t nextPageCommandCount = 0;
		std::uint64_t previousPageCommandCount = 0;
		std::uint64_t inputDownPublished = 0;
		std::uint64_t inputMovePublished = 0;
		std::uint64_t inputTerminalPublished = 0;
		std::uint64_t inputRecycled = 0;
		std::uint64_t ulwDirtyRectPresentCount = 0;
		std::uint64_t ulwPremultipliedAlphaFailureCount = 0;
		bool ulwTransparentFullFrameVerified = false;
		int committedWidth = 0;
		int committedHeight = 0;
		std::size_t currentPageIndex = 0;
		std::size_t pageCount = 0;
		bool currentPageHasContent = false;
		bool laserVisible = false;
		// 激光主体还在（不含只剩飘散粒子的阶段）；主栏据此保持完整，窗口显隐仍看 laserVisible。
		bool laserHoldsBar = false;
		Bridge::WhiteboardStyleToken whiteboardStyle;
		WhiteboardTheme whiteboardTheme;
		std::uint64_t whiteboardGeneration = 0;
		bool whiteboardLoadPending = false;
		bool whiteboardUnsaved = false;
		bool canUndo = false;
		bool canRedo = false;
		std::uint64_t contentRevision = 0;
		Bridge::CompletedStrokeKind completedStrokeKind =
			Bridge::CompletedStrokeKind::None;
		bool selectionMode = true;
		Bridge::Workspace workspace = Bridge::Workspace::Desktop;
		// C3c：控制器此刻正在绘制的画布内容身份（不含 HWND）与其修订，属“内容已应用”；切工作区/翻页时由绘制线程更新。
		// workspace 在 Present 返回成功后才发布，两者可能短暂不一致。修订为 0 表示本次运行尚未发布。
		CanvasContentIdentity activeCanvas;
		std::uint64_t canvasViewRevision = 0;
		std::optional<Bridge::PresentationReadyIdentity> presentationReady;
		std::optional<Bridge::PresentationReadyIdentity> presentationUiReady;
		std::optional<Bridge::PresentationReadyIdentity> presentationSuspended;
		bool commandScenePending = false;
		bool consumerFatal = false;
		CanvasRecoveryState recovery;
		bool presentationInputReady = false;
		HostOutputTarget requestedOutputTarget = HostOutputTarget::PrimaryDrawpad;
		std::uint64_t requestedOutputRevision = 0;
		HostOutputTarget readyOutputTarget = HostOutputTarget::PrimaryDrawpad;
		std::uint64_t readyOutputRevision = 0;
		std::uint64_t presentedContentRevision = 0;
		bool auxiliaryFullFrameClean = false;
		// 辅助 staging+DIB 的名义像素载荷，0 表示 owner 已归还读回资源。
		std::uint64_t auxiliaryReadbackPayloadBytes = 0;
		std::uint64_t runtimeRevision = 0;
		RECT lastDirtyRect{};
		SpeedEraser::Diagnostics eraser;
		PenRuntimeDiagnostics pen;
		bool touchContactAreaAssistanceEnabled = false;
		HostRuntimeMetricsSnapshot runtimeMetrics;
	};

#if defined(INKEYS_ENABLE_UI3_PRESENTATION_HARNESS) && INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
	// 无窗口生产回归：PPT 终态保留、FIFO 屏障与代际清理。
	int RunPresentationCompletionDeliveryTest() noexcept;
#endif

	// 无窗口生产接缝：真实 Host 准入与 contact 生命周期，不启动设备或附着 HWND。
	int RunHostWorkspaceTransitionInputProductionProbe() noexcept;
	int RunLaserParticleOptionsProductionTest() noexcept;

	// 产品生命周期外壳：只附着 Window Service HWND，独立持有 Draw3 设备和 RTS。
	// 设置页与启动时发布的粒子相关偏好；总开关只管三项飘散/行进效果，点击光波独立。
	struct CanvasParticleOptions
	{
		bool enabled = false;
		bool windRightUp = false; // false 向左上，true 向右上
		bool laserTrail = true;
		bool laserDissolve = true;
		bool clearDissolve = true;
		bool laserClickWave = true;
		uint32_t limit = 1;
	};

	struct EnvironmentInkPixelsForTest
	{
		UINT width = 0, height = 0;
		std::vector<std::uint32_t> pixels;
	};

	struct EnvironmentSwitchStatus
	{
		std::uint64_t id = 0, sequence = 0;
		Retarget::Step step = Retarget::Step::Idle;
		Retarget::Confirmation confirmation = Retarget::Confirmation::Pending;
		Retarget::Rollback rollback = Retarget::Rollback::None;
		Bridge::Workspace destination = Bridge::Workspace::Desktop;
		EnvironmentTarget target{};
		bool inputAdmissionBlocked = false;
		unsigned previousSessions = 0;
		bool retirementPending = false;
		Retarget::FrameIdentity frame;
		EnvironmentGpuTransition gpu;
		EnvironmentTarget previousTarget;
		std::optional<std::uint64_t> previousInkHashForTest, firstFullInkHashForTest;
		std::optional<Targets::WhiteboardRoute> whiteboardRoute; // 候选建链的结果随事务回执保留到回滚结束。
		std::shared_ptr<const EnvironmentInkPixelsForTest> previousPixels, firstFullPixels;
		Retarget::FrameContent firstFullContent;
	};

	struct EnvironmentSwitchRequest
	{
		std::uint64_t id = 0;
		Bridge::Workspace destination = Bridge::Workspace::Desktop;
		std::shared_ptr<const Bridge::PresentationTarget> presentation;
		std::shared_ptr<const void> windowSnapshot;
		// 绘制线程无锁通知。窗口操作须派给窗口 owner；回滚 C 才携带原始快照。
		std::function<void(const EnvironmentSwitchStatus&, std::shared_ptr<const void>)> changed;
		bool captureInkPixelsForTest = false;
	};

	// 多屏 5：一块非主宿主屏的画布窗口对（附属目标）。identity 为显示器身份（`Inkeys.Display`，UInk 设备匹配用），
	// bounds 为该屏的虚拟桌面物理像素矩形。桌面：target = {Desktop, Drawpad, DrawpadPresentation, TransparentOverlay}；
	// 白板（多屏 6）：target = {Whiteboard, 副屏白板窗口, nullptr, OpaqueWindow}。Host 只在主会话处于同一工作区与目标种类时
	// 为其建会话（桌面沿用主会话后端，白板按窗口样式选路）；绘制线程只让与当前工作区一致的目标参与绘制。
	struct SecondaryCanvasTarget
	{
		std::wstring identity;
		EnvironmentTarget target;
		RECT bounds{};
	};

	class Host
	{
	public:
		Host();
		~Host();
		Host(const Host&) = delete;
		Host& operator=(const Host&) = delete;

		// 状态/窗口线程发布，绘制线程推进；回复必须原样携带查询或通知取得的阶段与序号。
		bool BeginEnvironmentSwitch(EnvironmentSwitchRequest request);
		bool ReplyEnvironmentSwitch(const EnvironmentSwitchStatus& expected, bool succeeded);
		bool UpdateEnvironmentPresentation(std::uint64_t id, std::shared_ptr<const Bridge::PresentationTarget> page);
		EnvironmentSwitchStatus QueryEnvironmentSwitch() const;
		std::optional<EnvironmentTarget> TakeWhiteboardRecreationRequest() noexcept;
		void InjectWhiteboardRuntimeFailureForTest(bool alsoFailCandidate) noexcept;
		void ServiceInputOwnerRequests(std::chrono::milliseconds timeout, bool (*closing)() = nullptr);
		Targets::WhiteboardRoute InitialWhiteboardRoute() const noexcept;
		bool RegisterEnvironmentTarget(const EnvironmentTarget& target) noexcept;
		bool UnregisterEnvironmentTarget(const EnvironmentTarget& target) noexcept;
		// 多屏 5：整体替换附属画布目标集合（见 SecondaryCanvasTarget）；任意线程调用，绘制线程在边界接管。
		bool SetSecondaryCanvasTargets(std::vector<SecondaryCanvasTarget> targets) noexcept;
		// 多屏：发布版本（每次成功的 SetSecondaryCanvasTargets 递增，发布后立即读取即为本次版本）与已生效版本
		// （绘制线程已接管该次发布、撤下的目标会话都已释放，不再引用其窗口；Host 未运行时等于发布版本）。
		// 产品销毁撤下的附属窗口前，应等已生效版本 ≥ 撤下它的那次发布版本。
		std::uint64_t SecondaryCanvasTargetsPublishedRevision() const noexcept;
		std::uint64_t SecondaryCanvasTargetsAppliedRevision() const noexcept;
		// 多屏 5：附属画布首帧呈现（true）/会话退休（false）通知，绘制线程调用；传空清除，返回时不再有在途调用。
		// generation 为发布时该副屏 Drawpad 的窗口代次（EnvironmentTarget::generation），供产品排除句柄复用后的迟到通知。
		void SetSecondaryCanvasPresentedCallback(std::function<void(HWND drawpad, std::uint64_t generation, bool presented)> callback) noexcept;
		bool Start(const EnvironmentTarget& desktopTarget,
			HostStyleCallbacks styleCallbacks = {},
			HostStartOptions options = {},
			HostRuntimeCallbacks runtimeCallbacks = {});
		void Stop() noexcept;
		// 生命周期 owner 可在 Start 前或 Stop 前调用；与 Start 串行。
		void CancelInkRecoveryPrompts() noexcept;
		// 串行 Start/Stop owner 在真 join 后调用；caller 提供新私有绝对路径，旧报告读完再 Start。
		bool WriteRuntimeMetrics(const wchar_t* absoluteOutputPath) const noexcept;
		bool Running() const noexcept;
		// 绘制线程独立控制目标准入。排空若仍有旧终态待消费，按旧场景继续消费后重试。
		bool SetTargetInputAdmissionBlocked(bool blocked) noexcept;
		bool DrainRetiringTargetInput() noexcept;
		// 停启由 Host::Start 的输入 owner 串行执行；停止未获证明时不得换窗。
		bool StopTargetInputOnOwner() noexcept;
		// 旧 HWND owner 调用。完成后新窗可接收控制消息，接触准入仍关闭。
		bool RetargetInputWindow(HWND primary);
		bool StartTargetInputOnOwner();
		bool FirstFrameReady() const noexcept;
		CursorPresentation QueryCursorPresentation(bool mouseDragging) const noexcept;
		const Bridge::EnvironmentSceneChannel& SceneFacts() const noexcept;
		HostRuntimeSnapshot RuntimeSnapshot() const noexcept;
		// 只复制初始化/恢复边界发布的文本，不在设置线程访问图形或 RTS 对象。
		std::string CanvasInformation(PresentationFallbackReport* fallback = nullptr) const;
		PresentationFallbackReport CanvasFallbackReport() const;
		bool RetryCanvasRecovery(const CanvasRecoveryState& expected,
			const std::function<bool()>& stillDesired = {}) noexcept;
		// 异步 UI 起笔通知只验证场景/生命周期；短笔结束后同场景仍有效。
		bool IsAcceptedStrokeCurrent(const Bridge::AcceptedStrokeBegin& accepted) const noexcept;
		// Caller 仅在成功 Start 后且不并行下一 Start 时读取；未启用 hidden 则 nullopt。
		std::optional<HostHiddenPersistenceSnapshot> HiddenPersistenceSnapshot() const noexcept;
		// 保存期望值并唤醒绘制线程，启动前设置也保留到下一次 Start。
		void WakeShapeEditor() noexcept;
		void SetInterruptedStrokeReconnectEnabled(bool enabled) noexcept;
		// 断触接续适用的设备：触摸 / 笔尾（橡皮端）；只在总开关开启时生效，默认两者都开。
		void SetInterruptedStrokeReconnectDevices(bool touch, bool penTail) noexcept;
		void SetGeneralDrawingOptions(bool multiTouchEnabled, int predictionMode) noexcept;
		void SetLiveTaperOptions(bool enabled, bool mouse, bool touch, bool pen) noexcept;
		// 多指绘图按工具的子项（激光笔由 SetLaserOptions 发布）；只在通用多指总开关开启时生效。
		void SetMultiTouchToolOptions(bool pen, bool highlighter, bool eraser, bool shape) noexcept;
		void SetCanvasPanInertiaOptions(CanvasPanInertiaOptions options) noexcept;
		void SetLaserOptions(bool multiTouchEnabled, const CanvasParticleOptions& particles) noexcept;
		void SetPalmEraserOptions(const PalmEraser::Settings& options);
		PalmEraser::Settings PalmEraserOptions() const;
		void SetUlwMultiStepCommitEnabled(bool enabled) noexcept;
		// 画布调试：enabled 为设置开关，visual 为可视化模式；绘制 owner 应用，关闭时无额外开销。
		void SetCanvasDebugOptions(bool enabled, bool visual) noexcept;
		bool CanvasDebugEnabled() const noexcept;
		bool CanvasDebugVisual() const noexcept;
		// 调试页“模拟绘制致命错误”：绘制循环下一轮抛出异常并停止（只用于测试崩溃恢复）。
		void InjectDebugFatalForTest() noexcept;
		// 设备性能看板：报告版本与 knownRevision 相同返回 false 且不复制（设置页每帧调用）。
		bool DevicePerformanceSnapshot(std::uint64_t knownRevision, DevicePerformance::Report& out) const;
		// 关闭后绘制线程不累加、不移交，也就不写盘；已有数据保留。启动前设置也保留到 Start。
		void SetDevicePerformanceRecording(bool enabled) noexcept;
		// 清空统计并删除文件。
		void ClearDevicePerformance() noexcept;
		// 临时开发策略在既有显示配置发布路径应用，活动批次不换代。
		void SetEraserDevelopmentOptions(const SpeedEraser::DevelopmentOptions& options);
		SpeedEraser::DevelopmentOptions EraserDevelopmentOptions() const;
		SpeedEraser::DisplayScale EraserDisplayScaleSnapshot() const;
		bool HiddenTestControlHit(POINT client) const noexcept;
		void SetHiddenTestContactArea(const SpeedEraser::ContactAreaSample& sample);
		// 内容 revision 变化或超时后返回；用于产品状态线程即时响应绘制线程更新。
		bool WaitForContentRevision(std::uint64_t revision,
			std::uint32_t timeoutMilliseconds) const noexcept;
		bool WaitForRuntimeRevision(std::uint64_t revision,
			std::uint32_t timeoutMilliseconds, bool waitWhileStopped = false) const noexcept;
		// 只推进通知版本，不写 Frame/UI-ready；原生/背景完成复用同一个无丢醒握手。
		void NotifyWorkspaceProgress() noexcept;
		// 仅在 Window Service 已成功隐藏辅助窗且场景仍匹配后发布；绘制 owner 再校验回收。
		void RequestShownFrame(std::shared_ptr<ShownFrameRequest> request);
		void AcknowledgeAuxiliarySurfaceHidden(const HostRuntimeSnapshot& expected) noexcept;
		LRESULT ForwardMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

		Haptics::Context HapticContext() const noexcept;
		void SetHapticPreferences(bool drawingEnabled, bool buttonsEnabled) noexcept;
		bool PublishHapticClick(const Haptics::Click& source,
			HostHapticClickDiagnostics* diagnostics = nullptr) noexcept;
		Bridge::StateBridge& ProductBridge() noexcept;
		void PublishCacheBudget(Bridge::CacheBudget budget) noexcept;
		Bridge::AppliedCacheBudget CurrentCacheBudget() const noexcept;
		void PublishState(const Bridge::ProductState& state) noexcept;
		bool SetWorkspaceTransitionPending(std::uint64_t epoch, bool pending,
			std::uint64_t expectedHostGeneration) noexcept;
		Bridge::CommandResult PublishCommand(Bridge::CommandType command) noexcept;
		Bridge::CommandResult PublishShapeAction(const ShapeUiAction&) noexcept;
		Bridge::CommandResult PublishWhiteboardTheme(WhiteboardTheme theme, std::uint64_t generation, std::size_t page) noexcept;
		Shortcuts::Context ShortcutContext() const noexcept;
		std::uint64_t PublishShortcutCommand(Bridge::CommandType type,
			const Shortcuts::Scope& expected, std::uint64_t leaseId,
			std::optional<std::uint64_t> expectedContentRevision = std::nullopt) noexcept;
		bool TakeShortcutCompletion(std::uint64_t id, Shortcuts::Completion& result) noexcept;
		void RetireShortcutRequest(std::uint64_t id) noexcept;
		std::uint64_t AcquireShortcutLease(const Shortcuts::Context& expected,
			bool requireContentRevision) noexcept;
		void ReleaseShortcutLease(std::uint64_t id) noexcept;
		// 生命周期事务控制 Drawpad 是否允许本次鼠标输入激活窗口。
		void SetActivationAllowed(bool enabled) noexcept;
		bool PublishPresentationUiReady(
			const Bridge::PresentationReadyIdentity& identity) noexcept;
		bool SetPresentationInputSuspended(
			const Bridge::PresentationReadyIdentity& expected, bool suspended) noexcept;

	private:
		friend int RunHostWorkspaceTransitionInputProductionProbe() noexcept;
		friend int RunEnvironmentRetargetTest() noexcept;
		friend int RunWhiteboardWindowRollbackATest() noexcept;
		friend int RunDisabledRecoveryCrashChildTest(bool crash) noexcept;
		void SetEnvironmentLoadHookForTest(std::function<void()> hook);
		void QueueEnvironmentCommandsForTest();
		bool BeginEnvironmentSwitchForTest(EnvironmentSwitchRequest request, Retarget::Step failure);
		friend int RunLaserParticleOptionsProductionTest() noexcept;
		bool PublishHiddenTestContact(WPARAM phase, LPARAM position) noexcept;

		struct Impl;
		std::unique_ptr<Impl> impl_;
	};
}
