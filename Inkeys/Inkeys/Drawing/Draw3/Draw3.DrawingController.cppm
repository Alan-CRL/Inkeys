module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <atomic>
#include <compare>
#include <cstddef>
#include <d3d11.h>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <windows.h>
#include "Draw3.Bridge.h"
#include "Draw3.HiddenWindowTest.h"
#include "Draw3.EnvironmentTransaction.h"
#include "Draw3.EnvironmentTarget.h"
#include "Draw3.DeviceJournal.h"
#include <functional>
#include "Draw3.Recovery.h"
#include "Draw3.HapticRequest.h"
#include "Draw3.Shortcut.h"
#include "Draw3.SpeedEraser.h"
#include "Draw3.EraserCursor.h"
#include "Draw3.FrameOverlay.h"
#include "Draw3.CanvasFrameView.h"
#include "Draw3.PalmEraser.h"
#include "Draw3.PenDiagnostics.h"
#include "Draw3.CanvasPanSettings.h"
#include "Draw3.DevicePerformanceLedger.h"

export module Inkeys.Drawing.Draw3.drawing_controller;

import Inkeys.Drawing.Draw3.desktop_ink_snapshots;
import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.environments;
import Inkeys.Drawing.Draw3.haptic_feedback;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;
import Inkeys.Drawing.Draw3.ink_history_gpu;
import Inkeys.Drawing.Draw3.ink_prediction;
import Inkeys.Drawing.Draw3.paged_ink_store;
import Inkeys.Drawing.Draw3.renderer;
import Inkeys.Drawing.Draw3.runtime_metrics;
import Inkeys.Drawing.Draw3.transparent_presentation;
import Inkeys.Drawing.Draw3.window_control;

namespace Inkeys::Drawing::Draw3
{
	struct DrawingControllerMetricsState;
	class HapticArbiter; // 绘制线程触觉仲裁器（定义在 Draw3.HapticArbiter.inl，唯一持有触觉后端）
}

export namespace Inkeys::Drawing::Draw3
{
	// 无 HWND：验证生产 DIP 转换、光标及 Down 样式锁存，保留连续浮点宽度。
	int RunPenWidthProductionProbe() noexcept;
	// 显式无窗口诊断入口：用生产 Laser 烘干路径验证真实 WARP Map 失败。
	int RunLaserRasterFailureProductionProbe(InkRenderer& renderer,
		ID3D11Buffer* unwritableInkBuffer) noexcept;
	// 无 HWND：验证桌面退出捕获及临时根上的保存与跨 Clear 冷恢复。
	int RunParkedDesktopExitAutoSaveTest() noexcept;
	// 无 HWND、无磁盘：生产 PPT 快照构造验证活动/停放槽的 retained 身份。
	int RunParkedPresentationRetainedSaveTest() noexcept;
	// 无 HWND、无磁盘：生产 PPT 加载 materialize/安装/再保存的 retained 身份。
	int RunPresentationLoadedRetainedInstallTest() noexcept;
	// 无 HWND、无磁盘：PPT 冷加载期间新旧 SlideID 拓扑双向投影。
	int RunPendingPresentationTopologyLoadTest() noexcept;
	// 无 HWND 策略红测：旧 page-index 与新 Stable 绝不能自动按 ordinal 共用槽。
	int RunFallbackStableControllerIsolationProbe() noexcept;
	// 无 HWND：通过 Run 共用的 PPT CPU 槽切换事务验证 fallback/Stable 双轨隔离。
	int RunFallbackStableControllerLaneProbe() noexcept;
	// 无 HWND：PPT Current Load 一次瞬态失败后的同目标有界重试。
	int RunPresentationCurrentLoadRetryProbe() noexcept;
	// 无 HWND：复用 Run 的 ingress 批次函数验证命令屏障前后不吞新 Down。
	int RunDraw3ControlFenceProductionProbe() noexcept;
	int RunCanvasPanFeelProductionProbe() noexcept;
	// 无 HWND：复用生产手掌转换、邻域准入与接续身份接缝。
	int RunPalmEraserProductionProbe() noexcept;
	// 无 HWND、无磁盘：真实 Coordinator/CPU history 验证 Run 共用内容 proof 接缝。
	int RunDraw3ContentProofProductionProbe() noexcept;
	int RunWhiteboardStorageProductionTest() noexcept;
	int RunWhiteboardLoadBenchmark(unsigned rounds) noexcept;
	// 借用分层自检的已初始化 ULW，验证真实编辑提供者的退场与路由。
	bool RunSleepingShapeEditorWithdrawalTest(TransparentPresentationController& presenter,
		const std::shared_ptr<const ShapeUiSnapshot>& snapshot);
	// 借用分层自检的已初始化呈现器：大图形编辑层只有一块纹理、每次更新只光栅化一块。
	bool RunShapeEditorSingleTileTest(TransparentPresentationController& presenter,
		const std::shared_ptr<const ShapeUiSnapshot>& snapshot);
	// 无窗口：参数图形、复合历史、旧图形身份及白板冷恢复。
	int RunShapeDocumentProductionTest() noexcept;
	int RunShapeEditorNativeInputTests() noexcept;
	// 无窗口 WARP：合成节点构建提速前后逐字节 A/B（C2a S2）。
	int RunHistoryRasterEquivalenceTest() noexcept;
	// 无窗口 WARP：低分辨率概览近似与失效规则（C2a S4）。
	int RunPageOverviewValidationTest() noexcept;
	// 无窗口 WARP：瓦片就绪表与写前补齐的组合像素验证（C2a S5）。
	int RunTileReadinessCombinationTest() noexcept;
	// 无窗口 WARP：整数平移后的 L2、透明条带与部分瓦片写保护。
	int RunPanShiftTest() noexcept;
	int RunPanScrollTest(bool withSwapChain) noexcept;
	int RunWhiteboardWindowTest() noexcept;
	// 离屏冷翻页性能基准（C2a S6）：概览构建、首帧限时补块与逐块补完的 CPU/GPU 耗时。
	int RunColdFlipGpuBenchmark(unsigned rounds) noexcept;
	// C2a S3：PagedInkStore 载入后准备回调（worker 线程调用）。预先物化冷页的笔画、足迹、合成树与空间索引，
	// 绘制线程安装时直接接管；白板与 PPT 服务共用。
	std::shared_ptr<void> PrepareLoadedCanvasPage(void* context,
		const draw3::uink::Draw3UInkCanvasSnapshot& snapshot) noexcept;
	int RunWhiteboardThemePreferenceProductionTest(WhiteboardTheme) noexcept;

	enum class DesktopSnapshotTrigger : std::uint8_t { Clear, Exit };

	struct EnvironmentDrawState
	{
		Retarget::FrameIdentity frame;
		const Bridge::PresentationTarget* page;
		bool contactsSettled, sceneReady, rasterFailed, scenePreparationFailed;
		InkHistoryGpuCache& historyCache;
		EnvironmentDiagnostics::Scene diagnosticScene;
		std::function<bool(bool)> setControlsFrozen;
	};

	// 隐藏窗口夹具只提供下一帧的输入；平移规划、脏区收敛和提交均走实际绘制循环。
	struct CursorLayerFrameProbe
	{
		LONG viewportDeltaX = 0;
		RECT canvasDirty{};
		double clockMs = 0.0;
		// 最近一次平移规划中作为“不可滚动内容”传入的光标类叠加物面积；DComp 下应为 0。
		std::uint64_t panOverlayPixels = 0;
		FrameLatencyWaitState latencyWait = FrameLatencyWaitState::NotApplicable;
		std::function<void(bool)> idleWait;
		std::function<void(const CommittedLayer&, std::uint64_t, bool)> observe;
	};

	struct DrawingControllerRuntimeObserver
	{
		void* context = nullptr;
		void (*presented)(void*, bool, RECT, bool,
			TransparentPresentObservation, Retarget::FrameContent) = nullptr;
		void (*resized)(void*, int, int) = nullptr;
		void (*commandProcessed)(void*, CanvasCommandType,
			std::size_t, std::size_t) = nullptr;
		void (*documentReady)(void*, std::size_t, std::size_t) = nullptr;
		void (*currentPageContentChanged)(void*, bool, std::uint64_t) = nullptr;
		void (*strokeCompleted)(void*, Bridge::CompletedStrokeKind) = nullptr;
		void (*workspaceChanged)(void*, Bridge::Workspace, std::size_t, std::size_t,
			const Bridge::PresentationReadyIdentity*) = nullptr;
		void (*controlWake)(void*, ControlWakeKind) = nullptr;
		bool (*desktopAutoSaveRequested)(void*, DesktopSnapshotTrigger, DesktopInkSaveRequest) = nullptr;
		bool (*desktopLoadRequested)(void*, DesktopInkLoadRequest) = nullptr;
		// 存储由 Host 持有，借用在本次 Run 内有效。
		PagedInkStore* (*presentationStoreRequested)(void*, const Bridge::PresentationTarget&) noexcept = nullptr;
		void (*presentationDrain)(void*, void*, void (*)(void*, PresentationPagedCompletion&&)) = nullptr;
		void (*drawingActivityChanged)(void*, bool) = nullptr;
		void (*eraserDiagnostics)(void*, const SpeedEraser::Diagnostics&) = nullptr;
		void (*penDiagnostics)(void*, const PenRuntimeDiagnostics&) = nullptr;
		void (*runtimeMetricsPhaseProgress)(void*, const RuntimeMetricsPhaseProgress&) noexcept = nullptr;
		void (*historyAvailabilityChanged)(void*, bool, bool) = nullptr;
		void (*whiteboardExitSaved)(void*, bool) = nullptr;
		void (*whiteboardChanged)(void*, WhiteboardTheme, std::uint64_t, bool, bool, std::size_t, std::size_t, bool, std::uint64_t) = nullptr;
		std::wstring whiteboardRoot;
		void (*acceptedStrokeBegan)(void*, const Bridge::AcceptedStrokeBegin&) noexcept = nullptr;
		void (*acceptedStrokeSceneChanged)(void*, const Bridge::AcceptedStrokeBegin&) noexcept = nullptr;
		void (*shortcutContextChanged)(void*, Shortcuts::Context) noexcept = nullptr;
		Shortcuts::Result (*shortcutCommandAllowed)(void*, const Shortcuts::Request&,
			const Shortcuts::Context&) noexcept = nullptr;
		void (*shortcutCompleted)(void*, std::uint64_t, Shortcuts::Result) noexcept = nullptr;
		WhiteboardTheme whiteboardDefaultTheme;
		void (*whiteboardThemeEdited)(void*, WhiteboardTheme) noexcept = nullptr;
		void (*recoveryChanged)(void*, const CanvasRecoveryState&) noexcept = nullptr;
		bool (*recoveryRetryAllowed)(void*, std::uint64_t) noexcept = nullptr;
		// C3c：绘制线程在发布点采样当前画布内容身份，与上次不同才调用；revision 从 1 起递增，回绕时跳过 0。
		void (*canvasViewChanged)(void*, const CanvasContentIdentity&, std::uint64_t) noexcept = nullptr;
		// 第二个参数：激光主体是否还在（主栏据此决定是否保持完整）。
		void (*laserVisibilityChanged)(void*, bool, bool) = nullptr;
		// C1.6b 崩溃恢复会话（Host 持有，可空）：白板存储的写前登记钩子，语义同 PagedInkStoreOptions 的同名字段。
		void* whiteboardRecoveryContext = nullptr;
		void* desktopRecoveryContext = nullptr; // 桌面活动区间文件用，钩子同上
		bool (*registerRecoveryFile)(void*, const std::wstring&) noexcept = nullptr;
		bool (*registerRecoveryPending)(void*, const std::wstring&, std::uint64_t, std::uint8_t) noexcept = nullptr;
		bool (*clearRecoveryPending)(void*, const std::wstring&) noexcept = nullptr;
		bool (*clearRecoveryFile)(void*, std::uint64_t) noexcept = nullptr; // 桌面 Clear 换文件时清掉会话里的活动区间条目
		// 绘制线程在切场景、白板翻页时调用：只写原子量，不加锁、不等待。pageGuid 为 16 字节，可空。
		void (*recoverySceneChanged)(void*, Bridge::Workspace, const std::uint8_t*, std::size_t) noexcept = nullptr;
		void* recoveryContext = nullptr;
		// 崩溃恢复的桌面区间装入：绘制线程空闲时取走待装入的快照（只读原子量后才加锁），装入后回报结果。
		// 第三个参数：上一区间（desktop\ 下最近一次 Clear 的快照，可空），装入后作为跨 Clear 撤回点。
		// 第四个参数（多屏 8）：同页其他设备（副屏）的画布。
		// 第五个参数：文件头登记的显示器设备（含本次不在场的屏），装入前先登记，副屏画布才能写回本进程文件。
		bool (*takeDesktopRecovery)(void*, draw3::uink::Draw3UInkCanvasSnapshot&,
			std::optional<draw3::uink::Draw3UInkCanvasSnapshot>&, std::vector<draw3::uink::Draw3UInkCanvasSnapshot>&,
			std::vector<draw3::uink::Draw3UInkDisplayDevice>&) noexcept = nullptr;
		void (*desktopRecoveryInstalled)(void*, bool) noexcept = nullptr;
		// 多屏 8：每页带同页其他设备（副屏）的画布。
		bool (*takeWhiteboardRecovery)(void*, std::vector<PagedInkRecoveredPage>&, std::size_t&,
			std::vector<draw3::uink::Draw3UInkDisplayDevice>&) noexcept = nullptr;
		void (*whiteboardRecoveryInstalled)(void*, bool) noexcept = nullptr;
		// 装入成功后的落盘结果（scene 0 桌面、1 白板）：装入的墨迹已由本进程确认写盘才报 true，恢复方据此结算旧记录。
		// 文件失败报 false（保持未结算）。只报一次。
		void (*recoveryDurable)(void*, std::uint8_t scene, bool durable) noexcept = nullptr;
		// 恢复的墨迹在当前画面上可见（桌面装入了墨迹、PPT 接管后当前页有墨迹）：请求切到绘制。只写标志，不等待。
		void (*recoveryInkVisible)(void*) noexcept = nullptr;
		// 环境事务在帧边界执行；借用的保存与重画动作只在本次调用内有效。
		const std::atomic_bool* environmentPending = nullptr;
		const std::atomic_uint64_t* whiteboardControlsRegistration = nullptr;
		void (*requestWhiteboardRecreation)(void*, const EnvironmentTarget&) = nullptr;
		std::atomic_bool* injectWhiteboardFailure = nullptr;
		const std::atomic_bool* environmentStopping = nullptr;
		bool (*environmentPump)(void*, const EnvironmentDrawState&,
			const std::function<void()>&, const std::function<bool()>&,
			const std::function<void(std::uint64_t, Bridge::Workspace)>&, double&) = nullptr;
		void (*environmentSceneChanged)(void*, const Bridge::EnvironmentSceneFacts&) noexcept = nullptr;
		// 隐藏验收在绘制线程读取同一帧的合成计数以及 Commit 已受理的块。
		CursorLayerFrameProbe* cursorLayerFrame = nullptr;
		uint64_t (*inputTransactionId)(void*) noexcept = nullptr;
		std::atomic<uint64_t>* hiddenTestEditorHitGeneration = nullptr;
		ShapeFocusTestProbe* hiddenTestShapeFocus = nullptr;
		// 仅基准在绘制线程帧尾读取两池水位与可见瓦片就绪状态。
		void (*cacheBudgetFrame)(void*, const InkHistoryGpuResidency&, std::uint64_t, bool) = nullptr;
		WhiteboardControlsTestProbe* hiddenTestControls = nullptr;
		void (*cacheBudgetApplied)(void*, Bridge::AppliedCacheBudget) noexcept = nullptr;
		// 仅触觉轨迹自检安装；生产为空。
		Haptics::ITraceSink* hapticTrace = nullptr;
	};

	// 多屏 8：由桌面画布窗口的显示布局构造保存/读回用的 DesktopInkDisplayLayout（显示器 GUID 按身份确定），
	// 附带隐藏页；布局未知时为空。Host 的崩溃恢复读上一区间留档时也用它。
	std::shared_ptr<const DesktopInkDisplayLayout> MakeDesktopInkDisplayLayout(const DesktopDisplayLayout& display,
		const std::vector<DesktopInkHiddenDisplay>& hidden) noexcept;

	// 多屏 5：附属画布目标（其他屏的一对窗口）在绘制循环中的绑定，由 Host 在绘制线程发布。
	// session 与 surfaces 归 Host 所有，指针在下一次发布前有效；ordinal 对应输入的 ContactSnapshot::target。
	struct SecondaryTargetBinding
	{
		std::uint32_t ordinal = 0;
		std::wstring identity;
		RECT bounds{};
		HWND window = nullptr;
		TransparentPresentationController* session = nullptr;
		InkRenderer::SurfaceGroup* surfaces = nullptr;
		std::uint64_t generation = 0; // 会话（重）建立的代次；变化时该目标须整页重绘
		// 该代次首帧呈现成功后通知产品（BlurBehind 等后端须收到通知才显示窗口）；Host 持有、绘制线程调用。
		void (*presented)(void* context, HWND window, std::uint64_t windowGeneration, bool presented) noexcept = nullptr;
		void* presentedContext = nullptr;
		std::uint64_t windowGeneration = 0; // 产品发布时该窗口的代次，随通知原样带回
		Bridge::Workspace workspace = Bridge::Workspace::Desktop; // 多屏 6：目标所属工作区（桌面画布或白板窗口），只在同一工作区参与绘制
	};

	// 协调窗口请求、三层画布和多 contact 实时绘制循环。
	// 多指绘图按工具的子项位；激光笔仍由 SetLaserMultiTouchDrawingEnabled 控制。
	inline constexpr uint32_t kMultiTouchToolPen = 1u, kMultiTouchToolHighlighter = 2u,
		kMultiTouchToolEraser = 4u, kMultiTouchToolShape = 8u, kMultiTouchToolsAll = 15u;

	class DrawingController
	{
	public:
		DrawingController(ContactInputCoordinator& input, WindowController& window, InkRenderer& renderer,
			std::shared_ptr<TargetPresentationSessions> sessions, StrokeModelConfiguration configuration,
			DrawingControllerRuntimeObserver observer = {},
			RuntimeMetricsSession* metrics = nullptr, IHapticBackend* haptics = nullptr,
			Haptics::ClickMailbox* hapticClicks = nullptr,
			DevicePerformanceLedger* devicePerformance = nullptr);
		~DrawingController();
		// 成组更新设备宽度设置；新设置只影响之后开始的普通笔笔画。
		bool SetInputWidthModeSettings(InputWidthModeSettings settings) noexcept;
		InputWidthModeSettings GetInputWidthModeSettings() const noexcept;
		// 通用偏好成组发布，仅由之后开始的独立笔画锁存。
		void SetCanvasPanInertiaOptions(CanvasPanInertiaOptions options) noexcept;
		// 多屏 5：只在绘制线程调用（Host 的 PumpBridgeState），下一帧边界生效。
		void SetSecondaryTargets(std::vector<SecondaryTargetBinding> targets);
		// 多屏 6：按当前工作区筛出参与绘制的附属目标（绘制循环每圈开头调用，工作区变化时重筛）。
		void SyncSecondaryWorkspace(Bridge::Workspace workspace);
		// Host 有待推进的附属目标工作（挂起释放、初始化重试）：绘制循环空闲时按固定间隔醒来。
		void SetSecondaryHostRetryPending(bool pending) noexcept { secondaryHostRetryPending_ = pending; }
		void SetLiveTaperOptions(LiveTaperOptions options) noexcept;
		void SetGeneralDrawingOptions(bool multiTouchEnabled, InkPredictionMode predictionMode) noexcept;
		// 控制倒转 Pen 是否在画笔/荧光笔下临时作为橡皮；只影响之后开始的笔画。
		void SetInvertedPenEraserEnabled(bool enabled) noexcept;
		// 由 Host 绘制 owner 应用；每个新独立触点再锁存。
		void SetPalmEraserOptions(const PalmEraser::Settings& options) noexcept;
		// 阶段 C 从配置桥接此入口；只影响之后的新笔划。
		void SetEraserShape(EraserShape shape) noexcept;
		// Host 绘制 owner 接入阶段 C；形状只影响新 Down，纹样/明暗即时更新。
		void SetEraserCursorAppearance(EraserCursorAppearance appearance) noexcept;
		// 画布调试：enabled 为设置开关，visual 为可视化模式（visual 仅在 enabled 时生效）。
		// 可视化模式下新 contact 不建笔、不擦除、不触发手掌橡皮、不写历史，只登记为调试探测接触。
		void SetCanvasDebugOptions(bool enabled, bool visual) noexcept;
		// 整体输入通路（与 HostInputMode 数值一致：0 不可用，1 RTS 扩展，2 RTS 基础 X/Y，3 Win32 鼠标，4 WM_POINTER），仅用于调试板显示。
		void SetCanvasDebugInputMode(uint8_t mode) noexcept;
		bool GetCanvasDebugEnabled() const noexcept;
		bool GetCanvasDebugVisual() const noexcept;
		bool GetInvertedPenEraserEnabled() const noexcept;
		void SetDrawingHapticsEnabled(bool enabled) noexcept { drawingHapticsEnabled_ = enabled; }
		// 即时控制 Touch 断触修正；关闭时已有候选会立即按正常 Up 收尾。
		void SetInterruptedStrokeReconnectEnabled(bool enabled) noexcept;
		bool GetInterruptedStrokeReconnectEnabled() const noexcept;
		// bit0 触摸，bit1 笔尾；总开关关闭时无效。
		void SetInterruptedStrokeReconnectDevices(uint32_t mask) noexcept;
		// 即时控制普通 Pen/Highlighter 落笔时是否继续显示应用内光标。
		void SetDrawingCursorDuringContactEnabled(bool enabled) noexcept;
		bool GetDrawingCursorDuringContactEnabled() const noexcept;
		// 控制 Ink 设备光标是否使用旧的半透明外观；默认使用不透明外观。
		void SetTranslucentInkCursorEnabled(bool enabled) noexcept;
		bool GetTranslucentInkCursorEnabled() const noexcept;
		// 控制普通绘制工具下鼠标使用系统箭头或不透明应用光标；不影响 Eraser/Laser。
		void SetMouseUsesSystemCursor(bool enabled) noexcept;
		bool GetMouseUsesSystemCursor() const noexcept;
		// 由产品 Host 在绘制 owner 同步；首次调用启用独立的鼠标/笔类型。
		void SetCursorSettings(const CursorSettings& settings) noexcept;
		// 发布偏好，绘制线程在 Inactive 边界锁存本组粒子开关。
		void SetLaserParticleOptions(uint32_t requested) noexcept;
		uint32_t GetLaserParticleOptions() const noexcept;
		// 控制激光笔是否接受同时按下的多根 Touch；只影响之后开始的 contact。
		void SetLaserMultiTouchDrawingEnabled(bool enabled) noexcept;
		// 多指绘图按工具的子项（kMultiTouchTool* 位）；只影响之后开始的 contact，总开关仍在通用偏好。
		void SetMultiTouchToolOptions(uint32_t tools) noexcept;
		bool GetLaserMultiTouchDrawingEnabled() const noexcept;
		// 设置最后一根激光笔抬起后的满亮留存秒数；只接受有限非负值。
		bool SetLaserHoldDurationSeconds(double seconds) noexcept;
		double GetLaserHoldDurationSeconds() const noexcept;
		// 运行时调整热前像和合成树预算；0 表示关闭对应缓存。
		void SetCacheBudget(Bridge::CacheBudget budget);
		// 单池入口仅用于基准与测试。
		void SetUndoCachePolicy(UndoCachePolicy policy);
		UndoCachePolicy GetUndoCachePolicy() const;
		void SetCompositionCachePolicy(CompositionCachePolicy policy);
		CompositionCachePolicy GetCompositionCachePolicy() const;
		// 清空 L0/L1/L2 和 backbuffer，并立即全量呈现。
		void ClearCanvas();
		// 合成并呈现完整画布。
		void PresentFullCanvas();
		// 在绘制线程处理延迟的窗口缩放请求。
		bool ProcessPendingResize(bool presentAfterResize);
		// 运行 RTS 多 contact 绘制循环；完全空闲时阻塞在零自旋信号量。
		void Run();
	private:
		bool CompositeLayersToBackBuffer(RECT dirty, bool orderLiveOverStable = false);
		// placeholder 非空时在放入 L2 之后、叠加 L1/L0 之前绘制低分辨率概览占位（C2a S6）。
		bool CompositeLayersToBackBuffer(std::span<const RECT> dirty, bool orderLiveOverStable = false,
			const OverviewPlaceholderRequest* placeholder = nullptr);
		bool CompositeFinalRegions(std::span<const RECT> rects, bool orderLiveOverStable,
			const OverviewPlaceholderRequest* placeholder);
		// 背景来源按给定视口和脏区垫在已解析的墨迹之下；当前来源为白板点阵/网格。
		// dirty 必须是刚由 L2 重新拷贝的矩形（under 混合不幂等）。
		bool PresentFrame(std::span<const RECT> dirtyRects, bool presentFull, int64_t* presentReturnQpc = nullptr,
			DCompScrollRect* scroll = nullptr, DCompPresentDiagnostics* diagnostics = nullptr,
			const FrameOverlaySet* overlays = nullptr, Retarget::FrameContent content = {});

		ContactInputCoordinator& input_;
		WindowController& window_;
		InkRenderer& renderer_;
		std::shared_ptr<TargetPresentationSessions> sessions_;
		TransparentPresentationController& presentation_;
		std::vector<SecondaryTargetBinding> secondaryTargets_; // 多屏 5：绘制线程；只含当前工作区的目标（见 SyncSecondaryWorkspace）
		std::vector<SecondaryTargetBinding> allSecondaryTargets_; // 多屏 6：Host 发布的全部目标（桌面画布与白板窗口）
		Bridge::Workspace secondaryWorkspace_ = Bridge::Workspace::Desktop;
		bool secondaryHostRetryPending_ = false; // 多屏 5：绘制线程
		// 多屏 5：显示器身份 → 设备键（主目标恒为默认设备键 0，附属目标按身份分配、同一身份始终同一设备画布），
		// 以及每个附属设备最近一次的显示器描述（留档登记 Display 设备用，屏暂时不在场时沿用）。
		// 多屏：设备键按显示器 GUID 登记（表内身份为 "guid:<十六进制>"），运行中绑定的屏与文件读回的设备画布
		// 因此得到同一个键；显示器身份 → 键另有缓存，供每帧查找（不分配）。
		DeviceKeyTable secondaryDeviceKeys_;
		std::map<std::uint64_t, draw3::uink::Draw3UInkDisplayDevice> secondaryDeviceDescriptors_;
		std::map<std::wstring, std::uint64_t> secondaryIdentityKeys_;
		DeviceKey DeviceForSecondary(const SecondaryTargetBinding& binding);
		std::optional<std::uint64_t> FindSecondaryDeviceKey(const std::wstring& identity) const noexcept;
		// 文件读回的设备（可能本次尚未出现）：按 GUID 取得设备键；descriptor 非空时记下其描述（不覆盖已在场屏的描述）。
		std::uint64_t EnsureSecondaryDeviceForGuid(const draw3::uink::UInkGuid& guid,
			const draw3::uink::Draw3UInkDisplayDevice* descriptor = nullptr);
		// 多屏 5：当前处理的画布目标尺寸。附属目标作用域内为其资源组尺寸，否则为主窗口客户区（与以前一致）。
		std::optional<WindowSize> targetSizeOverride_;
		std::optional<float> targetDpiScale_; // 多屏 6：附属目标作用域内该屏的 DPI 倍率（白板背景图案间距按屏）
		WindowSize TargetSize() const noexcept { return targetSizeOverride_ ? *targetSizeOverride_ : window_.Size(); }
		StrokeModelConfiguration configuration_;
		DrawingControllerRuntimeObserver observer_;
		InputWidthModeSettingsState inputWidthModeSettings_;
		// 位0/1为多指/尾修正，位2..3为预测模式；默认开/开/Kalman。
		std::atomic<uint32_t> generalDrawingOptions_ = 11;
		LiveTaperOptions liveTaperOptions_; // 绘制 owner 更新，新笔 Down 锁存。
		std::atomic<uint32_t> canvasPanInertiaOptions_ = CanvasPanInertiaOptions{}.Encode();
		PalmEraser::Settings palmEraserOptions_;
		std::atomic<EraserShape> eraserShape_ = EraserShape::Circle;
		EraserCursorAppearance eraserCursorAppearance_ = {}; // 仅绘制 owner 访问。
		// 位0=画布调试开关，位1=可视化模式；关闭时绘制线程只多一次原子读取。
		std::atomic<uint32_t> canvasDebugOptions_ = 0;
		std::atomic<uint8_t> canvasDebugInputMode_ = 0;
		std::atomic<bool> invertedPenEraserEnabled_ = true;
		std::atomic<bool> interruptedStrokeReconnectEnabled_ = true;
		std::atomic<uint32_t> interruptedStrokeReconnectDevices_ = 3;
		std::atomic<bool> drawingCursorDuringContactEnabled_ = false;
		std::atomic<bool> translucentInkCursorEnabled_ = false;
		// 低位保存设备样式与产品策略，高位保存四种样式的独立百分比。
		std::atomic<uint64_t> cursorSettings_ = 0;
		std::atomic<uint32_t> laserParticleOptions_ = 0;
		std::atomic<bool> laserMultiTouchDrawingEnabled_ = false;
		std::atomic<uint32_t> multiTouchTools_ = kMultiTouchToolsAll;
		std::atomic<double> laserHoldDurationSeconds_ = 1.0;
		mutable std::mutex historyCachePolicyMutex_;
		UndoCachePolicy undoCachePolicy_ = {};
		CompositionCachePolicy compositionCachePolicy_ = {};
		std::atomic<uint64_t> historyCachePolicyGeneration_ = 1;
		DrawingEnvironments environments_;
		std::uint64_t lastBoundViewRevision_ = 0;
		const CanvasView& RefreshCanvasBinding(float dpiScale);
		RuntimeMetricsSession* metrics_ = nullptr;
		std::unique_ptr<DrawingControllerMetricsState> metricsState_;
		bool metricsUnavailable_ = false;
		bool drawingHapticsEnabled_ = true; // 仅绘制 owner 读写。
		std::unique_ptr<HapticArbiter> hapticArbiter_; // 唯一持有触觉后端；DrawingController 不直接调用后端（G1）
		Haptics::ClickMailbox* hapticClicks_ = nullptr;
		// 触觉轨迹自检接缝（取自 observer_.hapticTrace）；为空时触觉时钟即 GetTickCount64。
		Haptics::ITraceSink* trace_ = nullptr;
		std::uint64_t hapticNow() const noexcept { return trace_ ? trace_->Now() : GetTickCount64(); }
		// 设备性能账本（Host 持有，生命周期长于本对象）；为空时不统计。
		DevicePerformanceLedger* devicePerformance_ = nullptr;
		double lastPresentDurationMs_ = 0.0;
		// 本帧在帧延迟句柄上的等待耗时：计入帧预算，但不算工作耗时，也不算 Present 耗时。
		double frameLatencyWaitMs_ = 0.0;
		// 其中的纯显示节拍等待（上一帧 GPU 已完成时的 waitable 等待）：设备性能与画布调试的无限制渲染帧率扣除它。
		double framePacingWaitMs_ = 0.0;
		bool lastPresentSucceeded_ = false;
		bool graphicsRecoveryPending_ = false;
		std::uint64_t currentContentRevision_ = 0;
		// 白板背景纹理的帧状态（仅绘制线程）：Run() 每轮在合成前同步，值取当前页主题。
	};
}
