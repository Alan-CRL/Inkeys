module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.Performance.h"
#include <d3d11.h>
#include <d2d1_1.h>
#include <functional>
#include <dxgi1_2.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <windows.h>

#include "../../Helper/FailedCleanupDeadline.h"
#include "Draw3.CompositionClock.h"
#include "Draw3.HiddenWindowTest.h"
#include "Draw3.FrameOverlay.h"
#include "Draw3.EnvironmentTarget.h"
#include "Draw3.PresentationLayers.h"
#include "Draw3.PresentationFallbackReport.h"

export module Inkeys.Drawing.Draw3.transparent_presentation;

import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.Drawing.Draw3.renderer;
import Inkeys.Drawing.Draw3.environments;

export namespace Inkeys::Drawing::Draw3
{
	using Layers::LayerKind;
	using Layers::LayerTile;
	using Layers::LayerClock;
	using Layers::LayerSleepLatch;
	using Layers::LayerDebugFrames;
	using Layers::CommittedLayer;
	using Layers::PresentationLayer;
	using Layers::SubmitResult;
	using CursorTilePainter = std::function<bool(size_t)>;
	using LayerPainter = std::function<HRESULT(LayerKind, size_t, ID2D1DeviceContext*, std::uint64_t)>;
	int RunPresentationLayersTest();

	// 自动候选：Win8+ 为 DComp/ULW；Win7（低于 6.2）为 DComp/DwmBlurBehind/ULW。手选 DwmBlurBehind 同样可用。
	enum class TransparentPresentMode
	{
		UlwDirtyRect,
		DirectCompositionVisualTree,
		DwmBlurBehind,
		OpaqueHwndFlip,
		OpaqueWin7Sequential
	};

	inline constexpr TransparentPresentMode kPreferredTransparentPresentMode =
		TransparentPresentMode::DirectCompositionVisualTree;

	// ULW 主窗本身就是分层窗口，选择态改由它切换 WS_EX_TRANSPARENT 承担，不建辅助前置 presenter。
	inline constexpr bool PresentModeUsesAuxiliarySelection(TransparentPresentMode mode) noexcept
	{
		return mode == TransparentPresentMode::DwmBlurBehind || mode == TransparentPresentMode::DirectCompositionVisualTree;
	}

	enum class TransparentOutputTarget : std::uint8_t
	{
		PrimaryDrawpad,
		SelectionUlw,
	};

	// 主画布实际生效的呈现状态（不是偏好）：设备性能看板按它划分设置签名。只在绘制 owner 线程读取。
	struct TransparentPresentationEffectiveState
	{
		TransparentPresentMode mode = TransparentPresentMode::UlwDirtyRect;
		bool warpDevice = false;
		bool waitableWait = false;        // DComp 下真正在等帧延迟句柄（取不到句柄或已熔断为 false）
		bool ulwAsyncReadback = false;    // ULW 下异步读回实际开启（未熔断）
		bool ulwCompositionAlign = false; // 且 DWM 正在合成、对齐开关开启
		bool dcompCompositionAlign = false; // DComp 主画布启用合成时机对齐
		bool win7DwmCompositionAlign = false; // Win7dwm 主画布启用合成时机对齐
	};

	using SetWindowStyleCallback = bool(*)(
		void* context, HWND primary, DWORD setMask, DWORD clearMask);
	struct CanvasPresentationInfo
	{
		bool whiteboard = false;
		const char* primary = "尚未初始化";
		const char* auxiliary = "尚未初始化";
	};

	struct TransparentPresentationCallbacks
	{
		void* context = nullptr;
		SetWindowStyleCallback setExtendedStyleFlags = nullptr;
		// 绘制 owner 低频发布实际初始化结果，UI 只读取 Host 缓存。
		void* informationContext = nullptr;
		void (*informationChanged)(void*, const std::string&, CanvasPresentationInfo) noexcept = nullptr;
		void (*fallbackChanged)(void*, const PresentationFallbackReport&) noexcept = nullptr;
	};

	struct TransparentPresentationOptions
	{
		// 严格模式不会回退到其他 presenter；产品偏好单独参与选路。
		bool requireMode = false;
		TransparentPresentMode requiredMode = kPreferredTransparentPresentMode;
		// Window Service 重建 legacy-compatible HWND 后跳过 DComp，避免再次固化窗口样式。
		bool allowDirectComposition = true;
		std::optional<TransparentPresentMode> preferredMode;
		PresentationFallbackReport previousAttempt;
		// startup 专用；运行期 Recover/Resize/Present 不激活这个 scope。
		Shutdown::FailedCleanupSignal failedCleanup;
		// 与 Host 启动快照一致，运行中改设置不影响设备恢复。
		bool enableHardwareAcceleration = true;
		bool allowWarpFallback = true;
		GraphicsAdapterPreference adapterPreference = GraphicsAdapterPreference::Automatic;
		bool enableZhaoxinCompatibility = true;
		// 兼容一：实际为硬件设备时不看厂商，强制使用兼容上传。
		bool forceCompatibleUpload = false;
		// 仅对取得帧延迟句柄的 DComp waitable 交换链生效；关闭时保留标志但不等待。
		bool enableWaitableWait = true;
		// ULW 主画布异步读回（最多领先一帧）、提交不超过刷新率；关闭 = 同步读回、不节流、不对齐。
		bool enableUlwAsyncReadback = true;
		// 异步读回开启且 DWM 合成时，ULW 提交对齐合成时机；无界面配置键，用于实机开/关对照。
		bool enableUlwCompositionAlign = true;
		bool enableDcompCompositionAlign = true;
		// Win7dwm 主画布按 DWM 合成时序微调帧相位，使帧完成贴近合成截止。
		bool enableWin7DwmCompositionAlign = true;
		// 仅隐藏窗口测试：ULW 下仍建辅助 presenter，用无 DComp 的 WARP 环境覆盖 DComp/Win7Dwm 共用的辅助读回生命周期。
		bool initializeAuxiliaryForUlw = false;
		bool failWhiteboardHwndFlip = false; // 仅自检注入普通候选建链失败。
		bool failWhiteboardComposition = false; // 白板自检的创建故障注入。
		bool forceWhiteboardSequential = false;
		bool preferWhiteboardComposition = false;
	};

	// ULW 异步读回在帧开头/空闲前的完成结果：阻塞 Map 计入等待而非工作耗时。
	struct UlwFrameReport
	{
		double waitedMs = 0.0;
		// 完成失败已安排恢复：调用方请求整帧并在下一帧走恢复流程。
		bool failed = false;
		double committedPlaceholderPct = 0.0;
	};

	enum class FrameLatencyWaitState : std::uint8_t
	{
		NotApplicable,
		AlreadyHeld,
		Signaled,
		TimedOut,
		Tripped,
	};

	struct FrameLatencyWaitReport
	{
		FrameLatencyWaitState state = FrameLatencyWaitState::NotApplicable;
		double waitedMs = 0.0;
		// 本次等待是否真的超时；等待失败导致的熔断不算超时。
		bool timedOut = false;
		// waitedMs 中的纯显示节拍等待：开始等待时上一帧 GPU 工作已完成，等的只是 DWM 消费/垂直同步。
		// 设备性能统计无限制渲染帧率时扣除；上一帧 GPU 仍在执行时整段等待都算等 GPU，不计入。
		double pacingWaitMs = 0.0;
	};

	// DXGI 使用当前帧的目标矩形；脏区与目标相交时，脏区优先。
	struct DCompScrollRect
	{
		RECT destination{};
		POINT offset{};
		bool retryFull = false;
	};

	// 参数失败后的第二次提交只能发生在完整底图与叠加物都重画成功之后。
	template<class Submit, class Recompose>
	bool SubmitWithScrollRetry(DCompScrollRect* scroll, Submit submit, Recompose recompose)
	{
		if (submit(scroll)) return true;
		return scroll && scroll->retryFull && recompose() && submit(nullptr);
	}

	struct DCompPresentDiagnostics
	{
		bool scrolled;
		UINT dirtyCount;
		std::uint64_t dirtyArea;
		// 输入为当前合成帧的占比；ULW 返回实际完成的读回批次的占比。
		double placeholderPct = 0.0;
	};

	struct DCompScrollReceipt
	{
		std::uint64_t surfaceGeneration = 0;
		std::uint64_t sequence = 0;
		bool valid = false;

		void RecreateSurface() noexcept { ++surfaceGeneration; valid = false; }
		void Presented(HRESULT result) noexcept
		{
			valid = result == S_OK;
			if (valid) ++sequence;
		}
	};

	struct TransparentPresentObservation
	{
		bool ulw = false;
		bool usedDirtyRect = false;
		// 主画布 ULW 记录最近成功批次的调用数；整帧记为一个区域，交换链未调用 Present1 时记为零。
		UINT dirtyRectCount = 0;
		RECT dirtyBounds = {};
		bool premultipliedAlphaValid = true;
		bool updatedRegionAllZeroAlpha = false;
		bool fullFrameAllZeroAlpha = false;
		TransparentOutputTarget outputTarget =
			TransparentOutputTarget::PrimaryDrawpad;
		std::uint64_t outputRevision = 0;
		std::uint64_t presentedContentRevision = 0;
	};

	// 返回透明呈现模式的日志名称。
	const char* TransparentPresentModeName(TransparentPresentMode mode);
	// 返回启动创建窗口前是否应预置 DComp 扩展样式。
	bool ShouldPreconfigureNoRedirectionBitmap();
	Targets::WhiteboardRoute ProbeWhiteboardRoute(GraphicsDeviceResources& graphics);
	bool IsWin7DwmAvailable() noexcept;
	// 只测生产 ULW 的 CPU 脏区拷贝与 alpha 检查，不创建窗口或 GPU 资源。
	int RunUlwDirtyCopyBenchmark() noexcept;
	// 双槽异步读回自测：WARP 设备 + 从不显示的分层窗，对照异步与同步 presenter 的 DIB（流水、节流、Resize 丢弃）。
	int RunUlwPipelineSelfTest() noexcept;

	struct ScrollComparisonFrame
	{
		std::vector<std::uint32_t> pixels;
		std::vector<RECT> dirty;
		RECT scrollRect{};
		POINT offset{};
		bool full = false;
		bool fail = false;
	};
	bool CheckDCompScrollReceiptRules(IDXGISwapChain1* chain = nullptr) noexcept;
	// 隐藏 DComp 双链自检，输入与离屏对照共用逐帧 BGRA8 参照图和实际提交区域。
	bool RunDCompScrollComparison(ID3D11Device* device, ID3D11DeviceContext* context,
		UINT width, UINT height, std::span<const ScrollComparisonFrame> frames);

	// 统一管理交换链、透明模式初始化、回退、缩放和呈现。
	class TransparentPresentationController
	{
	public:
		TransparentPresentationController();
		void SetPerformanceSession(PerformanceSession* session) noexcept;
		~TransparentPresentationController();
		TransparentPresentationController(TransparentPresentationController&&) noexcept;
		TransparentPresentationController& operator=(TransparentPresentationController&&) noexcept;
		TransparentPresentationController(const TransparentPresentationController&) = delete;
		TransparentPresentationController& operator=(const TransparentPresentationController&) = delete;

		PresentationTarget& SceneTarget() noexcept;
		void SetLayerPainter(LayerPainter painter, std::function<void(HRESULT)> shapeDrawEnded = {});
		void UpdateLayerDiagnostics(bool enabled, double nowMs);
		void ReportWhiteboardPacing(double nowMs, bool flush = false) noexcept;
		void RejectNextControlsCommitForTest() noexcept;
		void SetControlsCaptureForTest(WhiteboardControlsTestProbe* probe) noexcept;
		void SetControlsPainter(LayerPainter painter, std::function<bool(PresentationLayer&)> beginBatch = {},
			std::function<void(size_t, HRESULT)> drawEnded = {}, std::function<void()> rejectBatch = {});
		void SetCursorTilePainter(CursorTilePainter painter);
		void UpdateLayerSleepFrames(bool debugEnabled, bool cursorDue = true, bool editorDue = true, bool controlsDue = true) noexcept;
		bool HasPendingLayerFinalFrame() const noexcept;
		bool DCompLayerChanges() const noexcept;
		const CommittedLayer& CommittedLayerTiles(LayerKind kind) const noexcept;
		// 每轮先处理手动画布的生命周期；fullFrame 置位时必须完整绘制后才能提交上层。
		bool PrepareManualCanvas(bool selection, bool& fullFrame);
		std::optional<double> CleanCanvasReleaseWait(std::uint64_t now) const noexcept;
		bool ManualLayerChanges() const noexcept;
		// 画布绘制共用同一入口。按当前目标直接写交换链、ULW 离屏纹理或 cleanCanvas。
		template<class Draw>
		bool DrawCanvas(bool fullFrame, Draw&& draw)
		{
			if (!SwapManualCanvasTarget()) return draw();
			struct RestoreTarget
			{
				TransparentPresentationController& owner;
				~RestoreTarget() { owner.SwapManualCanvasTarget(); }
			} restore{*this};
			const bool drawn = draw();
			if (!drawn || fullFrame) RecordManualCanvasDraw(drawn);
			return drawn;
		}
		void PrepareLayerWork(double deadlineMs, double canvasReserveMs, bool canvasFrame, bool deferControls = false);
		void PrepareOverdueLayerWork();
		SubmitResult SubmitWhiteboardControls();
		bool HasPreparedLayerWork(LayerKind kind) const noexcept;
		void CancelPreparedLayerWork(LayerKind kind) noexcept;
		SubmitResult SubmitLayers();
		std::uint64_t LayerCommitCount() const noexcept;
		const EnvironmentTarget& Target() const noexcept;
		bool ReleaseSession(bool releaseRenderer, bool preserveDeviceResources = false) noexcept;
		std::uint64_t SurfacePayloadBytes() const noexcept;
		bool RebindRenderer(UINT width, UINT height);
		// 事务要求本次完整 ULW 帧实际提交；在其间也由事务异步取得 DWM 证据。
		void SetEnvironmentHandoff(bool active) noexcept;
		bool LastEnvironmentFullFrameSubmitted() const noexcept;
		bool LastEnvironmentFrameOccluded() const noexcept;
		// 按目标和首选模式创建会话，renderer 始终由绘制线程共享。
		bool Initialize(const EnvironmentTarget& target,
			GraphicsDeviceResources& graphics, InkRenderer& renderer,
			UINT width, UINT height, TransparentPresentationCallbacks callbacks = {},
			TransparentPresentationOptions options = {}, bool preserveDeviceResources = false);
		// 只记录绘制线程请求；目标首个完整帧成功前不会改变窗口可见性。
		std::uint64_t SetOutputTarget(TransparentOutputTarget target) noexcept;
		TransparentOutputTarget RequestedOutputTarget() const noexcept;
		std::uint64_t RequestedOutputRevision() const noexcept;
		// 通知当前 presenter 窗口尺寸已经改变。
		bool Resize(UINT width, UINT height);
		// 释放交换链和透明 presenter，但不触碰外部 HWND 生命周期。
		void Shutdown() noexcept;
		// 呈现指定脏矩形或整张画布。
		bool Present(RECT dirty, bool presentFull,
			std::uint64_t contentRevision = 0);
		// 交换链脏矩形必须覆盖本帧已合成的像素；超过 16 个时调用方须已合成外接矩形。
		bool Present(std::span<const RECT> dirtyRects, bool presentFull,
			std::uint64_t contentRevision = 0, DCompScrollRect* scroll = nullptr,
			DCompPresentDiagnostics* diagnostics = nullptr,
			const FrameOverlaySet* overlays = nullptr, bool deferLayerRetry = false);
		bool CanPresentScroll() const noexcept;
		DCompScrollReceipt ScrollReceipt() const noexcept;
		// 帧开头、消费输入之前调用：DComp waitable 交换链未持有令牌时做一次有界等待。
		// 超时不是错误，本帧照常呈现；返回 Tripped 时已安排恢复（重建为不带 waitable 标志的交换链）。
		FrameLatencyWaitReport PrepareFrameLatency(double targetFrameMs, bool countsTowardTrip);
		// 取走帧循环外 Present 前补等的结果，供调用方从 Present 耗时中扣除并记入指标。
		// ULW 异步读回在 Present 内的阻塞 Map（背压与即时完成）也经此计入等待。
		FrameLatencyWaitReport ConsumePresentLatencyWait() noexcept;
		// 主画布 ULW 的多步提交开关；绘制线程在拷贝入队时为整批锁存。
		void SetUlwMultiStepCommitEnabled(bool enabled) noexcept;
		// C1 帧开头（恢复/Resize 之后、读输入之前）：主画布 ULW 异步读回时探测上一帧是否就绪（不等待）。
		// 其余模式立即返回。
		UlwFrameReport BeginUlwFrame(double frameStartMs, double targetFrameMs);
		// 固定帧截止等待前（帧尾）：被节流累计的脏区到点时拷出提交（纹理已含本帧最新内容）。其余模式立即返回。
		UlwFrameReport ServiceUlwBeforeFrameWait();
		// 本帧光栅失败（最终纹理可能被部分覆写）：丢弃被节流累计的脏区并要求下一次整帧读回，
		// 之后任何收尾（输出切换、熔断、空闲前）都不会读回失败纹理。已冻结在槽里的提交不受影响。
		void DiscardUlwAccumulated() noexcept;
		// C3 进入空闲等待前：阻塞完成待完成读回并拷出累计脏区，保证停笔后最后一帧上屏。
		// textureValid=false（本帧光栅失败，最终纹理可能被部分覆写）时只完成已冻结的提交，累计脏区留给重建后的整帧。
		UlwFrameReport CompleteUlwBeforeIdle(bool textureValid = true);
		// 连续绘制帧尾：当前呈现后端根据合成时钟建议的下帧起点调整量（毫秒，正=多等）。
		std::optional<double> ManualLayerDeadlineMs(double startMs, double expectedMs) noexcept;
		double FramePhaseAdjustMs(double frameStartMs, double intervalMs, double workMs);
		// 在 DWM 合成状态变化后刷新玻璃效果。
		bool RefreshAfterCompositionChanged();
		bool D2DAvailable() const noexcept;
		HRESULT DrawD2DToTexture(ID3D11Texture2D* target,
			const std::function<HRESULT(ID2D1DeviceContext*, std::uint64_t)>& draw);
		// Resize 等外部图形操作失败后，记录当前设备状态并安排恢复。
		void MarkRuntimeFailure(HRESULT result = E_FAIL) noexcept;
		// 返回是否需要在绘制线程重建设备或降级透明后端。
		bool RecoveryPending() const noexcept;
		// 在原 HWND 上执行恢复；设备仍有效时只尝试当前模式之后的回退项。
		bool RecoverFromRuntimeFailure(const std::function<void()>& beforeRebuild = {});
		HRESULT LastFailure() const noexcept;
		// 返回当前生效的透明呈现模式。
		TransparentPresentMode ActiveMode() const;
		Targets::WhiteboardRoute WhiteboardRouteResult() const noexcept;
		// 主画布实际生效的呈现状态，与选择模式输出目标无关。
		TransparentPresentationEffectiveState EffectiveState() const noexcept;
		// 返回绘制线程上一次呈现的区域数和 ULW alpha 观测。
		TransparentPresentObservation LastPresentObservation() const;
		// 上一次 Present 收到的本帧叠加物摘要（只读诊断）。现有后端照旧提交已画好叠加物的 backbuffer；
		// 第三步的独立表面后端从 overlays 参数取范围与种类。
		FrameOverlaySummary LastFrameOverlaySummary() const noexcept;
		// 仅诊断；上一次呈现确实调用 Present1 且返回 S_OK，输出交接也未失败。
		bool LastPresentWasSwapChainSuccess() const noexcept;
		bool ConfirmShownFrame(TransparentOutputTarget target, std::uint64_t outputRevision,
			std::uint64_t contentRevision) noexcept;
		// 绘制 owner 的名义像素载荷，仅用于生命周期观测，不等同进程/驱动驻留字节。
		std::uint64_t AuxiliaryReadbackPayloadBytes() const noexcept;
		// 仅提升已有辅助视觉帧；资源缺失本身不能制造空闲 Present。
		bool AuxiliaryReadbackNeedsFullPresent() const noexcept;
		// 仅在 Window Service 隐藏回执通过 Host 代际校验后，由绘制 owner 回收读回像素。
		bool ReleaseAuxiliaryReadbackResources(TransparentOutputTarget target,
			std::uint64_t outputRevision, std::uint64_t contentRevision) noexcept;
		// 返回当前模式是否通过 GPU/DWM 读取 backbuffer alpha。
		bool IsGpuTransparentComposition() const;
		// 返回当前交换链供渲染器缩放使用；ULW 模式不建交换链，返回空（最终目标是独立纹理）。
		IDXGISwapChain1* SwapChain() const;
		// 单调递增的真实提交次数：DComp 实际调用且成功的 Present1，ULW 主画布/辅助输出成功的提交批次
		// （节流合并跳过的帧不算）。调用方比较一轮帧循环前后的差值判断本轮是否真正提交。
		std::uint64_t CommittedPresentCount() const noexcept;
		// 最近一次真正提交完成的时刻（QPC 毫秒）：DComp Present1 返回、ULW UpdateLayeredWindow 返回；从未提交为 0。
		double LastCommittedPresentMs() const noexcept;
		// 当前 DWM 合成时序（垂直同步时刻与刷新周期，周期保留小数），约每 250 ms 重读一次，动态刷新率下随实际周期变化；
		// DWM 未合成或读取失败时 valid=false。
		CompositionTimingSample SampleDisplayTiming(double nowMs) noexcept;
		// 仅诊断；当前输出窗口的刷新率，无法读取时返回 0。
		double DiagnosticDisplayRefreshHz(double nowMs) noexcept;

	private:
		void PrepareWorkUnit(LayerKind kind, double deadlineMs, double reserveMs, bool guarantee);
		using CanvasLayerSubmit = std::function<bool(const std::function<void()>& commitLayers)>;
		SubmitResult SubmitDCompLayers(const CanvasLayerSubmit& presentCanvas);
		void RecordManualCanvasDraw(bool drawn) noexcept;
		bool SwapManualCanvasTarget() noexcept;
		bool PresentOutput(std::span<const RECT> dirty, bool full, std::uint64_t revision,
			DCompScrollRect* scroll, DCompPresentDiagnostics* diagnostics, const FrameOverlaySet* overlays, bool atomicLayers,
			const std::function<void()>& commitLayers = {}, bool canvasFrame = true);
		SubmitResult PresentManual(std::span<const RECT> dirty, bool full, std::uint64_t revision,
			DCompPresentDiagnostics* diagnostics, const FrameOverlaySet* overlays, bool committedOnly = false);
		friend int RunPresentationLayersTest();
		friend bool CheckDCompScrollReceiptRules(IDXGISwapChain1* chain) noexcept;
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};

	using TargetPresentationSessions = Targets::PresentationSessions<TransparentPresentationController>;
}
