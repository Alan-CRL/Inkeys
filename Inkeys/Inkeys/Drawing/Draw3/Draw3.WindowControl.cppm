module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include "Draw3.TouchpadNavigation.h"
#include "Draw3.RtsStartup.h"
#include <windows.h>
#include "Draw3.Bridge.h"
#include "Draw3.HapticRequest.h"
#include "Draw3.Shortcut.h"
#include "Draw3.SpeedEraser.h"
#include "Draw3.MouseInput.h"

export module Inkeys.Drawing.Draw3.window_control;

import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.desktop_ink_snapshots;
import Inkeys.Drawing.Draw3.pen_cursor;
export import Inkeys.Drawing.Draw3.paged_ink_store;
export import Inkeys.Drawing.Draw3.canvas_command;

namespace Inkeys::Drawing::Draw3 { class TouchpadNavigationOwner; class TouchpadInteractionOwner; }

export namespace Inkeys::Drawing::Draw3
{
	struct CanvasPanDisplaySnapshot
	{
		SpeedEraser::DisplayScale display;
		SpeedEraser::DeviceMode mode = SpeedEraser::DeviceMode::Laptop;
	};

	// 无 HWND：关闭停止握手的原句柄后，独立通知仍可唤醒同一内核事件。
	int RunTouchpadOwnerNotificationProductionProbe() noexcept;
	int RunTouchpadIngressProductionProbe() noexcept;
	int RunCursorPresentationTakeoverProbe() noexcept;

	// 触觉轨迹自检专用：伪造 Pointer 查询结果。只应答保留区间内的 pointerId，其余落回系统 API；
	// 默认未安装（生产不变）。由测试在创建夹具窗口前安装、销毁后卸载。
	inline constexpr uint32_t kTestPointerIdBase = 0xF000u;
	struct PointerDetailsForTest
	{
		POINTER_INPUT_TYPE type = PT_PEN;
		bool penInfoKnown = true;
		uint32_t cursorId = 0;
		POINT screenPosition = {};
		bool primary = true;
		bool eraserHint = false;
		bool inContact = false;
		bool cancelled = false;
	};
	using PointerDetailsProviderForTest = bool (*)(void* context, uint32_t pointerId, PointerDetailsForTest& details) noexcept;
	void SetPointerDetailsProviderForTest(PointerDetailsProviderForTest provider, void* context) noexcept;
	// 表示当前选择或活动 contact 锁定的绘制工具。
	enum class DrawingTool
	{
		Pen = 0,
		HardPen = 1,
		Highlighter = 2,
		Eraser = 3,
		Laser = 4,
		SolidLine = 5,
		DashedLine = 6,
		OutlineRectangle = 7,
		FilledRectangle = 8,
		Shape = 9
	};

	// 橡皮宽度模式由窗口线程低频发布，绘制线程在物理批次首个 Down 锁定。
	enum class EraserWidthMode : uint32_t
	{
		Fixed,
		Speed
	};

	constexpr EraserWidthMode ToggleEraserWidthMode(EraserWidthMode mode) noexcept
	{
		return mode == EraserWidthMode::Fixed
			? EraserWidthMode::Speed : EraserWidthMode::Fixed;
	}
	// revision 每次真实切换递增；最低位同时编码当前模式，避免跨线程读取撕裂。
	constexpr EraserWidthMode EraserWidthModeForRevision(uint32_t revision) noexcept
	{
		return (revision & 1u) != 0u
			? EraserWidthMode::Speed : EraserWidthMode::Fixed;
	}
	static_assert(ToggleEraserWidthMode(EraserWidthMode::Fixed) == EraserWidthMode::Speed);
	static_assert(ToggleEraserWidthMode(EraserWidthMode::Speed) == EraserWidthMode::Fixed);
	static_assert(EraserWidthModeForRevision(0) == EraserWidthMode::Fixed);
	static_assert(EraserWidthModeForRevision(1) == EraserWidthMode::Speed);
	static_assert(EraserWidthModeForRevision(2) == EraserWidthMode::Fixed);

	constexpr bool IsShapeDrawingTool(DrawingTool tool) noexcept
	{
		return tool == DrawingTool::SolidLine || tool == DrawingTool::DashedLine ||
			tool == DrawingTool::OutlineRectangle || tool == DrawingTool::FilledRectangle ||
			tool == DrawingTool::Shape;
	}

	// 表示当前客户区尺寸。
	struct WindowSize
	{
		int width = 0;
		int height = 0;
	};

	struct ProductVisualStyle
	{
		uint32_t colorRgba = 0x000000FFu;
		double widthDip = 2.0;
		Inkeys::Business::PenWidth::Context penWidthContext;
		draw3::shapes::ToolSpec shapeTool;
		draw3::shapes::ShapeStyle shapeStyle;
		// 多屏 5：笔宽选择与族别（产品已知时），落笔时可按落笔屏的上下文重新解析预设宽度。
		Inkeys::Business::PenWidth::Selection penWidthSelection;
		Inkeys::Business::PenWidth::Family penWidthFamily = Inkeys::Business::PenWidth::Family::Brush;
		bool penWidthSelectionKnown = false;
	};

	// 多屏 5：跨屏画布窗口覆盖的每块屏的屏幕矩形与本屏标尺、笔宽上下文；落笔时按落点所在屏锁存。
	struct MonitorDrawingScale
	{
		RECT bounds{};
		SpeedEraser::DisplayScale scale;
		Inkeys::Business::PenWidth::Context penContext;
	};

	// 多屏 8：桌面画布窗口的显示布局（虚拟桌面物理像素）。保存时按屏拆分、读回与拓扑变化时按身份合并；
	// 单屏时也发布（一块屏），known 为 false 表示尚未取得可信快照。
	struct DesktopDisplayEntry
	{
		std::string identity;
		RECT bounds{};
		float scaleFactor = 1.0f; // 有效 DPI / 96
		bool primary = false;
	};
	struct DesktopDisplayLayout
	{
		bool known = false;
		uint64_t revision = 0;
		POINT origin{}; // 画布窗口客户区左上角
		std::vector<DesktopDisplayEntry> displays; // 与客户区相交的显示器
	};

	using SetExtendedStyleFlagsCallback = bool(*)(
		void* context, DWORD setMask, DWORD clearMask);

	struct ExternalWindowCallbacks
	{
		void* context = nullptr;
		SetExtendedStyleFlagsCallback setExtendedStyleFlags = nullptr;
	};

	// 画布范围邮箱的 Leave 时钟（与悬停样本同为 QPC 时间域，E2b）。
	inline std::int64_t QueryHapticLeaveQpc() noexcept
	{
		LARGE_INTEGER value{};
		QueryPerformanceCounter(&value);
		return value.QuadPart;
	}

	// 适配外部窗口消息、系统光标和跨线程瞬态光标请求。
	class WindowController : public DrawingCursorEventSink
	{
	public:
		~WindowController() override;
		// 产品路径只附着 Window Service 已创建的 HWND，不取得窗口生命周期所有权。
		bool AttachExternal(HWND window, ExternalWindowCallbacks callbacks = {});
		// 多屏 5：附属画布窗口（其他屏一对中的 Drawpad）的输入绑定。每个 HWND 一组生产者状态（WM_POINTER、鼠标兼容），
		// 产出的接触快照 target = 该序号（从 1 起），坐标为该窗口客户区物理像素；鼠标在落下窗口持有捕获，越界继续上报。
		// 只在 Host 的输入 owner 线程调用；Detach 取消该窗口未结束的接触。
		// 附属窗口必须与主窗口同属一个窗口 owner 线程（Window Service 的 overlay 线程），否则 Attach 返回 false。
		// 生产者跟随主窗口后端：主窗口已选 Pointer/鼠标兼容时 Attach 向该窗口 owner 投递启动（同线程直接执行）；
		// 之后主窗口的启停/排空成组带上全部附属窗口。Detach 等待 owner 停产握手（最多 5 秒），不得在持有产品调用锁时调用。
		// RTS 后端下附属窗口只处理光标与窗口卫生消息，接触由 Host 为该窗口另建的 RealTimeStylusInput 产生。
		bool AttachSecondaryWindow(HWND window, uint32_t target) noexcept;
		// 返回 true：该 HWND 未登记（从未附着/已解除/已销毁并清理），或其生产者已证明停产（接触终态、捕获释放）且路由已移除。
		// 返回 false：owner 未在 5 秒内确认，或在 owner 线程的输入回调内调用（停产已改投递）。此时路由保留为“已退休”
		// （拒收新 Down、不随主窗口重启），排队的 Stop 仍会完成清理并移除路由；调用方应保留绑定，稍后重调直到返回 true。
		bool DetachSecondaryWindow(HWND window) noexcept;
		// 附属 RTS 实例的光标事件接收者：只转发 Touch 生命周期（计数平衡），丢弃 Pen 光标样本与反馈
		// （样本坐标属于附属窗口客户区，主画布光标层不能直接使用）。生命周期与本对象相同。
		DrawingCursorEventSink* SecondaryRtsCursorSink() noexcept { return &secondaryRtsCursorSink_; }
		// 旧窗口 owner 在停产后串行交接；命令与存储回执仍属于同一 Host。
		bool RetargetExternal(HWND window);
		bool RequestExternalRetarget(HWND window);
		bool DrainExternalInput(bool* ownerAcknowledged = nullptr) noexcept;
		void DetachExternal() noexcept;
		LRESULT HandleExternalMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
#if defined(DRAW3_RTS_DIAGNOSTICS)
		// Debug 下启用有界 RTS 初始化与回调诊断。
		void SetRtsTraceEnabled(bool enabled) noexcept;
#endif
		// mode 启闭通过 HWND owner 同步确认；返回前旧鼠标 producer 已停止。
		bool SetMouseCompatibilityEnabled(bool enabled) noexcept;
		bool StartPointerInput() noexcept;
		bool StopPointerInput() noexcept;
		void CloseMouseInputAdmission() noexcept;
		// DM 仅由 HWND owner 调用，绘制线程只交换带 epoch 的累计位移。
		TouchpadAvailability StartTouchpadNavigation(TouchpadEntry entry) noexcept;
		// 窗口线程只读已上屏布局的不可变副本，不回调绘制线程对象。
		void SetControlNavigationHitTest(std::function<bool(POINT)> hitTest);
		bool ControlAllowsNavigation(POINT client) const;
		bool ControlAllowsTouchpadNavigation(HWND window) const;
		void SetTouchpadNavigationEnabled(bool enabled, bool inertiaAllowed) noexcept;
		void CancelTouchpadNavigation(std::int64_t takeoverQpc = 0) noexcept;
		void RequestTouchpadNavigationUpdate() noexcept;
		bool StopTouchpadNavigation() noexcept;
		std::uint64_t DrainTouchpadNavigation(std::vector<TouchpadNavigationSample>& samples);
		std::uint64_t TouchpadNavigationEpoch() const noexcept;
		bool TouchpadNavigationActive() const noexcept;
		bool TouchpadNavigationNeedsUpdate() const noexcept;
		bool TouchpadNavigationRunning() const noexcept;
		bool TouchpadNavigationRunningAt(std::int64_t qpc) const noexcept;
		std::int64_t TouchpadNavigationStartQpc() const noexcept;
		// 无 HWND 探针与真实 DM 回调共用同一有界发布通道。
		void PublishHiddenTestTouchpadNavigation(TouchpadNavigationPhase phase,
			double x, double y, std::int64_t qpc) noexcept;
		void PublishHiddenTestTouchpadInteraction(bool begin) noexcept;

		// 返回窗口句柄。
		HWND Handle() const;
		// 返回当前客户区尺寸。
		WindowSize Size() const;
		// 在 D3D 资源重建成功后提交新的逻辑尺寸。
		void CommitSize(int width, int height);
		// 按真实按键发布顺序消费低频画布命令。
		bool TryDequeueCanvasCommand(CanvasCommand& command);
		// 控制 marker 边界只读查询；不弹出队列，也不触碰 HWND。
		bool HasPendingCanvasCommand() noexcept;
		// 消费一次窗口缩放请求并返回目标尺寸。
		bool ConsumeResizeRequest(WindowSize& size);
		// 消费一次全画布呈现请求。
		bool ConsumeFullPresentRequest();
		// 消费一次 DWM 合成状态变化请求。
		bool ConsumeCompositionChangedRequest();
		// 消费一次合并的瞬态光标重绘请求。
		bool ConsumeDrawingCursorRenderRequest();
		// 供产品光标偏好变更发布一次重绘请求，不直接访问 HWND 或 GPU。
		void RequestDrawingCursorRender() noexcept;
		// 同上，但只发不打断帧节拍的唤醒；接触中光标位置变化由帧循环按画布帧率合并。
		void RequestDrawingCursorRenderPaced() noexcept;
		// 性能选项：开启后鼠标按下期间的移动恢复为逐移动打断帧节拍（窗口线程即时读取）。
		void SetUnthrottledMouseMoveWhileDrawing(bool enabled) noexcept;
		// 请求下一帧执行全画布呈现。
		void RequestFullPresent();
		// 关联非拥有的输入协调器，使窗口控制请求能唤醒空闲绘制线程。
		void SetInputCoordinator(ContactInputCoordinator* coordinator);
		// 更新窗口过程对透明 GPU 合成模式的判断。
		void SetGpuTransparentComposition(bool enabled);
		// 返回当前绘制工具。
		DrawingTool ActiveTool() const;
		void SetActiveTool(DrawingTool tool) noexcept;
		// 选择模式与穿透样式解耦；绘制线程据此管理高精度计时器。
		bool SelectionMode() const noexcept;
		void SetSelectionMode(bool enabled) noexcept;
		// 平移模式由选择位与已确认工作区派生；工作区确认回调前发布，不等待下一绘制帧。
		bool CanvasPanMode() const noexcept;
		void SetCanvasPanWorkspace(bool whiteboard) noexcept;
		bool AutoSaveEnabled() const noexcept;
		void SetAutoSaveEnabled(bool enabled) noexcept;
		// 绘制线程每次操作读一次，不缓存（运行中切换即时生效）。
		bool CrashRecoverInkEnabled() const noexcept;
		void SetCrashRecoverInkEnabled(bool enabled) noexcept;
		// 形状纠正与直线拉直两个用户开关；绘制线程在采集、仲裁与落地前读快照，不缓存（运行中切换即时生效）。
		bool ShapeCorrectionEnabled() const noexcept;
		bool LineStraighteningEnabled() const noexcept;
		// 两个开关一次原子发布；任一值变化时版本加一，并唤醒绘制线程。
		void SetRecognitionSwitches(bool shapeCorrection, bool lineStraightening) noexcept;
		// 开关值与单调版本合成的快照：位 0 是形状纠正，位 1 是直线拉直，其余位是版本。
		// 关了又开即使落在同一帧，版本也不同。
		static constexpr std::uint64_t kShapeCorrectionBit = 1u;
		static constexpr std::uint64_t kLineStraighteningBit = 2u;
		std::uint64_t RecognitionSwitchSnapshot() const noexcept;
		// 后台识别优先级（0 低、1 标准，越界按低）：不并入开关快照，切换不作废识别，只影响之后的任务与暂停判定。
		int RecognitionPriorityLevel() const noexcept;
		void SetRecognitionPriorityLevel(int level) noexcept;
		// 停留纠正开关：与上面两个开关完全独立，不并入开关快照（切换不作废抬笔识别）；绘制线程每次停留判定前读取。
		bool DwellCorrectionEnabled() const noexcept;
		void SetDwellCorrectionEnabled(bool enabled) noexcept;
		// Presentation 保持 click-through/不激活；白板绘制面由生命周期事务显式开放激活。
		void SetActivationAllowed(bool enabled) noexcept;
		// 返回当前橡皮宽度模式；活动批次仍使用其 Down 时锁定值。
		EraserWidthMode ActiveEraserWidthMode() const noexcept;
		// 返回每次 C 切换都变化的模式 revision，供绘制线程淘汰陈旧 Hover OC。
		uint32_t ActiveEraserWidthModeRevision() const noexcept;
		void SetEraserWidthMode(EraserWidthMode mode) noexcept;
		void SetEraserInputs(const SpeedEraser::InputSettings& settings);
		SpeedEraser::InputSettings EraserInputsSnapshot() const;
		void SetEraserToolPolicy(SpeedEraser::EraserToolPolicy policy) noexcept { eraserToolPolicy_.store(policy); }
		SpeedEraser::EraserToolPolicy EraserToolPolicySnapshot() const noexcept { return eraserToolPolicy_.load(); }
		// 独立实验开关仅在批次 Down 锁存，不让它使 Mouse/Pen 的 Hover 标尺失效。
		void SetTouchContactAreaAssistance(bool enabled) noexcept { touchContactAreaAssistance_.store(enabled); }
		bool TouchContactAreaAssistance() const noexcept { return touchContactAreaAssistance_.load(); }
		uint64_t MouseCanvasExitRevision() const noexcept { return mouseCanvasExitRevision_.load(); }
		void SetEraserDiagnosticsEnabled(bool enabled) noexcept { eraserDiagnosticsEnabled_.store(enabled); }
		bool EraserDiagnosticsEnabled() const noexcept { return eraserDiagnosticsEnabled_.load(); }
		void SetSpeedEraserDisplayScale(const SpeedEraser::DisplayScale& scale);
		SpeedEraser::DisplayScale SpeedEraserDisplayScaleSnapshot() const;
		// 多屏 5：画布窗口只覆盖一块屏时为空（沿用 SpeedEraserDisplayScale 与产品笔宽上下文）。
		void SetMonitorDrawingScales(std::vector<MonitorDrawingScale> scales);
		std::vector<MonitorDrawingScale> MonitorDrawingScalesSnapshot() const;
		// 多屏 8：只在布局变化时由 Host 发布（revision 递增）；绘制线程按需取快照。
		void SetDesktopDisplayLayout(DesktopDisplayLayout layout);
		DesktopDisplayLayout DesktopDisplayLayoutSnapshot() const;
		void SetProductPenWidthSelection(const Inkeys::Business::PenWidth::Selection& selection,
			Inkeys::Business::PenWidth::Family family, bool known) noexcept;
		void SetSpeedEraserDeviceMode(SpeedEraser::DeviceMode mode);
		SpeedEraser::DeviceMode SpeedEraserDeviceModeSnapshot() const;
		// 同一锁截面的事实快照；不拼接两次独立读取，也不携带橡皮响应配置。
		CanvasPanDisplaySnapshot CanvasPanDisplayContextSnapshot() const;
		// 宽度和显示上下文同锁发布，实际绘制仍由绘制线程消费。
		void SetProductVisualStyle(uint32_t colorRgba, double widthDip,
			const Inkeys::Business::PenWidth::Context& context = {},
			const draw3::shapes::ToolSpec& shapeTool = {},
			const draw3::shapes::ShapeStyle& shapeStyle = {}) noexcept;
		ProductVisualStyle ProductVisualStyleSnapshot() const noexcept;
		void EnqueueCanvasCommand(CanvasCommand command);
		// 单个预留终态槽不分配；占用时调用者保留 payload，消费后唤醒继续交付。
		// 槽空时移动回执，槽满时由 Host 留待下次唤醒。
		bool TryEnqueueDesktopCompletion(std::optional<DesktopInkCompletion>& completion) noexcept;
		std::optional<DesktopInkCompletion> TakeDesktopCompletionForExit() noexcept;
		bool TryEnqueuePresentationCompletion(std::optional<PresentationPagedCompletion>& completion) noexcept;
		// 退出保存已封闭业务，绘制线程直接结算槽中的终态。
		std::optional<PresentationPagedCompletion> TakePresentationCompletionForExit() noexcept;
		void RequestExit() noexcept;
		// 配置基础工具的应用内瞬态光标外观；Shape 统一复用 Pen 外观。
		bool ConfigureDrawingCursor(DrawingTool tool,
			const DrawingCursorAppearance& appearance);
		DrawingCursorAppearance CursorAppearanceForTool(DrawingTool tool) const noexcept;
		// 控制普通绘制工具下鼠标使用系统箭头或应用光标；Eraser/Laser 不受影响。
		void SetMouseUsesSystemCursor(bool enabled) noexcept;
		bool GetMouseUsesSystemCursor() const noexcept;
		// 开启后，来源为“驱动注入的鼠标”的消息按数位板处理（非 Windows Ink 数位板）。
		void SetInjectedMouseAsTablet(bool enabled) noexcept;
		// 活动 Pen/Mouse contact 锁定有效工具；没有主指针 contact 时恢复批次选择。
		void SetActiveDrawingCursorTool(DrawingTool tool) noexcept;
		void ClearActiveDrawingCursorTool() noexcept;
		DrawingTool EffectiveDrawingCursorTool() const noexcept;
		// 返回当前视觉归属；Touch 只暂时覆盖，不写入持久 Pen/Mouse owner。
		DrawingCursorPointerAuthority CursorOwner() const noexcept;
		CursorPresentation QueryCursorPresentation(Bridge::Workspace workspace, bool mouseDragging,
			bool includeControls = false) const noexcept;
		// 控件登记范围（与导航拦截同一份已上屏命中）：悬停按当前位置，按下后锁定起点结果到抬起。
		bool PointerOnControls(const DrawingCursorSample& sample, bool pen) const noexcept;
		bool PrimaryPointerOnControls() const noexcept;
		void QueueSystemCursorRefresh() noexcept;
		bool ReadPenCursorSample(DrawingCursorSample& sample, bool* suppressed = nullptr) const noexcept;
		// 可信悬停样本（触觉悬停层，E2b）：只含 RTS 空中包与 Pointer 后端已核验 cursorId 的空中样本。
		bool ReadTrustedPenHover(DrawingCursorSample& sample) const noexcept { return trustedPenHover_.Read(sample); }
		// 绘制线程请求：下一次可信悬停样本发布时唤醒一次（即使坐标未变）。seenSequence 为本段读到的样本序号：
		// 置标志后（seq_cst 栅栏）复查通道，期间已有新样本发布则立即唤醒，与发布方“发布 → 栅栏 → 交换标志”配对，不丢唤醒。
		void RequestTrustedHoverWake(std::uint64_t seenSequence) noexcept
		{
			trustedHoverWake_.store(true, std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_seq_cst);
			DrawingCursorSample latest;
			if (trustedPenHover_.Read(latest) && latest.sequence > seenSequence &&
				trustedHoverWake_.exchange(false, std::memory_order_acq_rel)) RequestControlWake();
		}
		bool ReadMouseCursorSample(DrawingCursorSample& sample) const noexcept;
		// 仅由Host隐藏注入门调用；复用正常光标发布，不安装真实鼠标离窗跟踪。
		void PublishHiddenTestMouseCursor(const DrawingCursorSample& sample) noexcept;
		// 无 HWND 探针复用离窗/取消共用的清理操作；不模拟 USER32 消息派发。
		void ClearHiddenTestMouseCursor() noexcept;
		// 绘制线程发布直接跟手平移状态，窗口线程据此抑制 Pen 接触反馈。
		void SetTouchPanActive(bool active) noexcept;
		bool TouchPanActive() const noexcept;
		// 活动平移观察到 Pen contact 时立即锁存抑制并清除旧光标/触觉状态。
		void SuppressPenContactForTouchPan() noexcept;
		bool PenContactSuppressedForTouchPan() const noexcept;
		void NotifyTouchContactBegin() noexcept override;
		void NotifyCanvasContactDown() noexcept override
		{
			// 输入生产者只发撤下通知；分页的可变状态由 Draw3 线程处理。
			if (watchCanvasContactDown_.exchange(false))
			{
				canvasContactDownPending_.store(true);
				if (auto* input = inputCoordinator_.load()) input->PublishLayerWake();
			}
		}
		void WatchCanvasContactDown(bool watch) noexcept { watchCanvasContactDown_.store(watch); }
		bool ConsumeCanvasContactDown() noexcept { return canvasContactDownPending_.exchange(false); }
		void NotifyTouchContactEnd() noexcept override;
		void PublishPenCursorSample(const DrawingCursorSample& sample) noexcept override;
		void ClearPenCursorSample() noexcept override;
		void NotifyPenFeedbackContact(const PenFeedbackContact& contact) noexcept override;
		void PublishPenCursorSampleForContact(const DrawingCursorSample& sample,
			uint64_t token) noexcept override;
		void ClearPenCursorSampleForContact(uint64_t token) noexcept override;
		uint64_t NavigationPenFeedbackToken(uint32_t tabletContextId, uint32_t cursorId,
			uint64_t sourceGeneration, int64_t downQpc) const noexcept;
		void SetNavigationPenFeedbackEpoch(uint64_t navigationEpoch) noexcept;
		void ApplyNavigationPenDecision(uint64_t token, uint64_t panKey,
			uint64_t handleGeneration, uint64_t navigationEpoch, bool accepted) noexcept;
		// 消费最近一次 Pointer 消息中的 pointerId 和笔尾提示；仅用于触觉预启动。
		bool ConsumeHapticPointer(Haptics::CanvasPointerRequest& request);
		bool ConsumeHapticPointerLeave();
		std::int64_t HapticPointerLeaveQpc() const noexcept { return hapticPointers_.LeaveQpc(); }
		std::uint64_t HapticPointerRevision() const noexcept { return hapticPointers_.Revision(); }
		void ResetHapticPointer() noexcept { hapticPointers_.Reset(); }
		// 门禁关闭重置与恢复补登记（实机 12-11，绘制线程）：关闭时保留悬停范围为候选，恢复时仅对同一窗口重建一次。
		void ResetHapticPointerForGate() noexcept { hapticPointers_.ResetForGate(); }
		int RearmHapticPointer(std::uintptr_t window) noexcept { return hapticPointers_.Rearm(window); }
		bool BeginHapticContact(uint32_t cursor, uint32_t contact, uint64_t generation, bool trusted, bool anotherPen, const char** reason, uint32_t context, uint64_t sourceGeneration) noexcept
		{ return hapticPointers_.Begin(cursor, contact, generation, trusted, anotherPen, reason, context, sourceGeneration); }
		bool EndHapticContact(uint32_t contact, uint64_t generation, bool cancelled, uint32_t context) noexcept
		{ return hapticPointers_.End(contact, generation, cancelled, context); }
		bool HapticSurfaceVisible() const noexcept { return hapticSurfaceVisible_.load(std::memory_order_acquire); }
		// 白板控件按钮凭据的笔范围表：窗口线程写、绘制线程只读查询（内部短锁）。
		const Haptics::ButtonPenRange& ButtonPens() const noexcept { return buttonPens_; }
		// 当前接触来源后端是否为 WM_POINTER（Pointer 与 RTS/鼠标兼容互斥，启停经 owner 握手）；绘制线程据此决定 pointerId 核对。
		bool PointerBackendSelected() const noexcept { return pointerStartRequested_.load(std::memory_order_acquire); }
		// 返回主循环是否应该退出。
		bool ExitRequested() const;

	private:
		bool BindExternalWindow(HWND window, bool retarget);
		bool SendMouseOwnerOperation(WPARAM operation) noexcept;
		LRESULT HandleWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
		struct PointerDevice
		{
			HANDLE handle = nullptr;
			SpeedEraser::InputSource source;
			RECT deviceRect{}, displayRect{};
			// 触摸宽高（HID page 0x0D usage 0x48/0x49）按公式 E 换算：满量程 = 整块显示矩形；竖屏时原生宽对应屏幕竖直。
			POINTER_DEVICE_PROPERTY contactUsages[2]{}; // [0] 宽、[1] 高
			double contactScaleW = 0, contactScaleH = 0;
			bool contactAreaE = false, contactPortrait = false;
			bool stale = false; // WM_DISPLAYCHANGE 后待重新描述
		};
		struct PointerContact
		{
			UINT32 pointerId = 0;
			HANDLE device = nullptr;
			InputDeviceType type = InputDeviceType::Touch;
			ContactSnapshot last;
			uint64_t performanceCount = 0, penToken = 0;
			int64_t downQpc = 0;
		};
		// 多屏 5：附属画布窗口的生产者状态（定义见下方）；以下 secondary 参数为空时作用于主窗口。
		struct SecondaryWindowInput;
		PointerDevice& PointerDeviceFor(HANDLE handle, InputDeviceType type);
		void DescribePointerContactArea(PointerDevice& item, const POINTER_DEVICE_INFO& info);
		void FinishPointerContact(std::size_t index, ContactPhase phase, int64_t qpc,
			uint64_t performance = 0, UINT32 mask = 0, bool windowCancel = false,
			SecondaryWindowInput* secondary = nullptr) noexcept;
		// windowCleanup：窗口消息（取消模式 / 销毁 / 关闭）导致的整体取消，终态标记为窗口级（E3）。
		void CancelPointerContacts(HANDLE device = nullptr, bool windowCleanup = false,
			SecondaryWindowInput* secondary = nullptr) noexcept;
		bool HandlePointerContact(HWND window, UINT message, UINT32 id, bool cancelled,
			const POINTER_PEN_INFO* pen, const POINTER_TOUCH_INFO* touch, UINT32 cursorId, int64_t qpc,
			SecondaryWindowInput* secondary = nullptr);
		bool pointerInputSelected_ = false; // 仅 HWND owner 在鼠标启停屏障中切换。
		std::uint32_t pointerFeedbackSuppressed_ = 0; // 已关闭的系统反馈项位掩码，仅 HWND owner 改写。
		std::atomic_bool pointerStartRequested_ = false;
		std::vector<PointerDevice> pointerDevices_;
		std::vector<PointerContact> pointerContacts_;
		uint32_t nextPointerContext_ = 0;
		UINT32 pointerPenRangeId_ = 0; // 迟到的旧笔终态不能清除新笔的悬停和触觉。
		uint64_t nextPointerToken_ = uint64_t{1} << 63; // 与 RTS 从 1 起分配的反馈凭据分开。

		void CancelMouseInput(HWND window, bool captureLost = false) noexcept;
		void ReleaseMouseCapture(HWND window) noexcept;
		void HandleCompatibilityMouse(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
		void RequestControlWake();
		void QueueCanvasCommand(CanvasCommand command);
		void RestoreTabletInputProperty(HWND window) noexcept;
		void SetDrawingCursorOwner(DrawingCursorPointerAuthority owner) noexcept;
		void SetTouchCursorSuppressed(bool suppressed) noexcept;
		void SetPenContactSuppressedForTouchPan(bool suppressed, bool updateRts = true) noexcept;
		void SetPointerPenContactSuppressed(bool suppressed) noexcept;
		void FinishPenCursorClear(bool changed) noexcept;
		void PublishPenCursorSampleImpl(const DrawingCursorSample& sample,
			uint64_t token, bool fromRts, uint32_t pointerContactId = 0, bool trustedPointer = false) noexcept;
		void NotifyTouchContactBegin(bool trackActiveContact,
			uint32_t touchBarrierTick) noexcept;
		void PublishMouseCursorSample(const DrawingCursorSample& sample, bool testInjected = false) noexcept;
		void ClearMouseCursorSample() noexcept;
		bool ShouldIgnoreMouseCursorMessage(bool promotedPointerMessage,
			bool penSampleValid, bool touchBarrierKnown,
			uint32_t mouseMessageTick, uint32_t touchBarrierTick,
			INPUT_MESSAGE_DEVICE_TYPE inputSource) const noexcept;
		void ApplyWindowCursor(const char* trigger, bool forceDiagnostic = false) noexcept;
		bool ControlHit(const DrawingCursorSample& sample) const noexcept;
		void RecordMouseCursorDiagnosticState(uint64_t eventId, const char* phase) const noexcept;
#if defined(DRAW3_RTS_DIAGNOSTICS)
		void TraceCursorState(const char* eventName, uint32_t pointerId,
			POINTER_INPUT_TYPE pointerType, bool pointerTypeKnown,
			bool forceLifecycle = false) noexcept;
		void TraceTouchMouseMessage(UINT message, uint32_t messageTick,
			uint32_t touchBarrierTick, bool touchBarrierKnown,
			ULONG_PTR extraInfo, bool promotedPointerMessage,
			int x, int y, uint32_t activeTouchContactCount,
			bool accepted, const char* reason) noexcept;
#endif

		Detail::MouseInputState<ContactInputCoordinator, ContactSnapshot,
			InputDeviceType, ContactPhase> mouseInput_;

		// 多屏 5：附属画布窗口的生产者状态。标注“owner”的字段只在窗口 owner 线程（与主窗口同一线程）读写；
		// Attach/Detach 在 Host 输入 owner 线程创建/退休，经 owner 消息握手交接。
		struct SecondaryWindowInput
		{
			HWND window = nullptr;
			uint32_t target = 0;
			std::vector<PointerContact> pointerContacts; // owner
			Detail::MouseInputState<ContactInputCoordinator, ContactSnapshot,
				InputDeviceType, ContactPhase> mouseInput; // owner（CloseAdmission 可跨线程）
			DWORD mouseStartTick = 0; // owner
			std::uint32_t pointerFeedbackSuppressed = 0; // owner
			bool pointerSelected = false, compatibilitySelected = false; // owner
			std::atomic_bool retired = false; // Detach 后不再随主窗口启动
			std::atomic_bool producersIdle = true; // owner 写：未启动或已证明停产（无活动接触、未持捕获）
			std::atomic_bool destroying = false; // owner 在 WM_DESTROY 开头置位：此后发往该窗口的消息可能被丢弃
			std::atomic<HANDLE> previousTabletProperty = nullptr;
			std::atomic_bool tabletPropertyInstalled = false;
			// owner 握手：每个请求带进程内单调的序号（消息 lParam），回执按 (序号 << 1 | 成功) 只增不减地发布。
			// 序号不大于 baseSequence 的消息属于同一 HWND 先前的状态，一律忽略，不能停掉重新附着的新生产者。
			std::uintptr_t baseSequence = 0;
			HANDLE ownerEvents[3] = {};
			std::atomic<std::uint64_t> ownerAcks[3] = {};
			SecondaryWindowInput() = default;
			SecondaryWindowInput(const SecondaryWindowInput&) = delete;
			SecondaryWindowInput& operator=(const SecondaryWindowInput&) = delete;
			~SecondaryWindowInput()
			{
				for (HANDLE& event : ownerEvents)
					if (event) CloseHandle(event);
			}
		};
		// 附属 RTS 实例的事件转发：Touch 生命周期作用于全局光标抑制与计数，Pen 光标样本丢弃。
		class SecondaryRtsSinkAdapter final : public DrawingCursorEventSink
		{
		public:
			explicit SecondaryRtsSinkAdapter(WindowController& owner) noexcept : owner_(owner) {}
			void NotifyTouchContactBegin() noexcept override;
			void NotifyTouchContactEnd() noexcept override;
			void PublishPenCursorSample(const DrawingCursorSample&) noexcept override {}
			void ClearPenCursorSample() noexcept override {}
		private:
			WindowController& owner_;
		};
		LRESULT HandleSecondaryWindowMessage(SecondaryWindowInput& state, HWND window,
			UINT message, WPARAM wParam, LPARAM lParam);
		// operation 取 Detail::kMouseInputStart/Stop/Drain；Start 只在主窗口已选 Pointer/鼠标兼容时启动生产者。
		bool SyncSecondaryInput(SecondaryWindowInput& state, WPARAM operation) noexcept;
		// 主窗口 owner 操作成组带上全部附属窗口；返回 false 表示某个附属窗口未能证明停产或排空。
		bool SyncSecondaryInputs(WPARAM operation) noexcept;
		// Confirmed/Rejected 来自 owner 回执；WindowGone 表示窗口已销毁（其 WM_DESTROY 未经本对象时由调用方补发终态）。
		Detail::OwnerAckResult SendSecondaryOwnerOperation(SecondaryWindowInput& state, WPARAM operation) noexcept;
		void HandleSecondaryCompatibilityMouse(SecondaryWindowInput& state, HWND window,
			UINT message, WPARAM wParam, LPARAM lParam);
		void CancelSecondaryMouse(SecondaryWindowInput& state, bool captureLost) noexcept;
		void ReleaseSecondaryCapture(SecondaryWindowInput& state) noexcept;
		void RestoreSecondaryTabletProperty(SecondaryWindowInput& state) noexcept;
		Detail::WindowTargetRegistry<SecondaryWindowInput> secondaryWindows_;
		SecondaryRtsSinkAdapter secondaryRtsCursorSink_{ *this };
		std::atomic_bool mouseCompatibilitySelected_ = false;
		std::atomic_bool mouseOwnerStopped_ = true;
		std::atomic_bool mouseStartAllowed_ = false;
		HANDLE mouseOwnerControlEvents_[3] = {};
		std::atomic_bool mouseOwnerControlSucceeded_[3] = {};
		bool releasingMouseCapture_ = false; // owner 主动释放已终态捕获时，不取消刚排队的 Up。
		unsigned mouseDispatchDepth_ = 0; // 仅 owner；直接停止不能等待自己的外层输入回调。
		DWORD mouseStartTick_ = 0; // 仅 owner 读写，拒绝模式就绪前已经排队的 Down。
		std::atomic<std::shared_ptr<const std::function<bool(POINT)>>> controlNavigationHitTest_;
		std::shared_ptr<Detail::TouchpadNavigationBridge> touchpadNavigationBridge_ =
			std::make_shared<Detail::TouchpadNavigationBridge>();
		// 以下 COM holder 只由 owner 创建/清理，Host 必须取得 Stop 确认后才能销毁本对象。
		std::shared_ptr<TouchpadNavigationOwner> touchpadNavigationOwner_;
		std::shared_ptr<TouchpadInteractionOwner> touchpadInteractionOwner_;
		std::atomic<TouchpadEntry> touchpadEntry_ = TouchpadEntry::None;
		std::atomic_bool touchpadNavigationAllowed_ = true;
		std::atomic_bool touchpadNavigationEnabled_ = false;
		std::atomic_bool touchpadNavigationInertia_ = true;
		std::atomic_bool touchpadNavigationPosted_ = false;
		std::atomic_bool touchpadNavigationOwnerStopped_ = true;
		HANDLE touchpadNavigationStoppedEvent_ = nullptr;
		std::atomic<UINT_PTR> touchpadNavigationIdentity_ = 0;
		unsigned touchpadDeferredOperation_ = 0;
		bool touchpadStopCompletionPending_ = false, touchpadStopSucceeded_ = false;
		void FinishTouchpadNavigationDispatch(HWND window) noexcept;
		unsigned touchpadDispatchDepth_ = 0; // 仅 owner，避免在 COM 嵌套回调中提前确认停止。
		std::atomic<HWND> window_ = nullptr;
		// 外部 HWND 的消息来自 Window Service 线程，绘制线程也会读取该状态。
		std::mutex retargetMutex_;
		HWND retargetDestination_ = nullptr;
		UINT_PTR retargetSequence_ = 0;
		bool retargetSucceeded_ = false;
		std::atomic<bool> externalWindow_ = false;
		std::atomic<HANDLE> previousTabletInputProperty_ = nullptr;
		std::atomic<bool> tabletInputPropertyInstalled_ = false;
		WindowSize size_ = {};
		std::mutex canvasCommandMutex_;
		std::deque<CanvasCommand> canvasCommands_;
		std::optional<DesktopInkCompletion> desktopCompletion_;
		std::size_t commandsBeforeDesktopCompletion_ = 0;
		bool desktopCompletionFirst_ = false;
		std::optional<PresentationPagedCompletion> presentationCompletion_;
		std::size_t commandsBeforePresentationCompletion_ = 0;
		std::atomic<bool> resizeRequested_ = false;
		std::atomic<bool> fullPresentRequested_ = false;
		std::atomic<bool> compositionChangedRequested_ = false;
		std::atomic<bool> drawingCursorRenderRequested_ = false;
		std::atomic<bool> unthrottledMouseMoveWhileDrawing_ = false;
		std::atomic<bool> exitRequested_ = false;
		std::atomic<bool> gpuTransparentComposition_ = false;
		std::atomic<int> pendingResizeWidth_ = 0;
		std::atomic<int> pendingResizeHeight_ = 0;
		void RequestHapticPointerLeave() noexcept;
		Haptics::CanvasPointerMailbox hapticPointers_{ &QueryHapticLeaveQpc };
		Haptics::ButtonPenRange buttonPens_; // 与画布范围分开，不受 Pan/抑制门禁与 ResetHapticPointer 影响。
		// 仅窗口线程在诊断启用时更新；重复拒绝的 Update 不逐帧输出。
		struct HapticIngressDiagnostic
		{
			bool known = false;
			uint32_t pointerId = 0, state = 0;
			uint64_t revision = 0;
			const char* reason = "none";
		};
		std::array<HapticIngressDiagnostic, 8> hapticIngressDiagnostics_{};
		uint64_t hapticIngressUpdatesOmitted_ = 0;
		std::atomic_bool hapticSurfaceVisible_ = false;
		std::atomic<bool> touchPanActive_ = false;
		std::atomic<bool> realMouseTakeoverDuringTouchPan_ = false;
		std::atomic<bool> penContactSuppressedForTouchPan_ = false;
		std::atomic<bool> pointerPenContactSuppressed_ = false;
		// 只在 lifecycle/裁决与样本入口短暂持锁，不持锁调用窗口/触觉。
		struct PenFeedbackState
		{
			PenFeedbackContact contact;
			uint64_t panKey = 0, handleGeneration = 0;
			bool terminal = false, decided = false, suppressed = false;
		};
		mutable std::mutex penFeedbackMutex_;
		std::vector<PenFeedbackState> penFeedbackContacts_;
		uint64_t penFeedbackNavigationEpoch_ = 0;
		int64_t penFeedbackRetiredDownQpc_ = 0;
		uint64_t penCursorFeedbackToken_ = 0;
		bool penCursorFromRts_ = false;
		bool penRtsFeedbackSuppressed_ = false;
		std::atomic<bool> penCompatibilityMouseContactSuppressed_ = false;
		// 高 32 位为有效标志，低 32 位保存 Windows uptime tick，保证跨线程一致快照。
		std::atomic<uint64_t> latestTouchInputBarrierTick_ = 0;
		std::atomic<uint32_t> activeTouchContactCount_ = 0;
		// 仅 Drawpad 窗口线程读写；用于识别抬指后原位的来源未知 MouseMove。
		bool lastTouchMousePositionKnown_ = false;
		int lastTouchMouseX_ = 0;
		int lastTouchMouseY_ = 0;
		// 以下字段只补充取证，不参与光标接管判断。兼容 Mouse 无完整 pointerId 时记 0。
		uint32_t lastTouchMouseDiagnosticTick_ = 0;
		uint32_t lastTouchMouseDiagnosticPointerId_ = 0;
		uint32_t lastTouchMouseDiagnosticPrimary_ = 0; // 0 未知、1 非主触点、2 主触点。
		bool lastTouchMouseDiagnosticFromPointer_ = false;
		uint64_t cursorMouseDiagnosticEvent_ = 0;
		std::atomic<DrawingTool> activeTool_ = DrawingTool::Pen;
		Detail::MouseSelectionModeState mouseSelectionMode_;
		std::atomic<bool> autoSaveEnabled_ = false;
		std::atomic<bool> crashRecoverInk_ = false;
		std::atomic<std::uint64_t> recognitionSwitchSnapshot_ = kShapeCorrectionBit | kLineStraighteningBit;
		std::atomic<int> recognitionPriorityLevel_ = 0;
		std::atomic<bool> dwellCorrection_ = true;
		std::atomic<bool> activationAllowed_ = false;
		std::atomic<uint32_t> eraserWidthModeRevision_ = 0;
		// 完整标尺在同一个锁内复制，不能拼接跨 generation 的独立原子字段。
		std::atomic<bool> touchContactAreaAssistance_ = false;
		std::atomic<bool> eraserDiagnosticsEnabled_ = false;
		mutable std::mutex speedEraserConfigMutex_;
		SpeedEraser::DisplayScale speedEraserDisplayScale_;
		std::vector<MonitorDrawingScale> monitorDrawingScales_;
		DesktopDisplayLayout desktopDisplayLayout_;
		SpeedEraser::InputSettings eraserInputs_;
		std::atomic<SpeedEraser::EraserToolPolicy> eraserToolPolicy_ = SpeedEraser::EraserToolPolicy::ByEntry;
		SpeedEraser::DeviceMode speedEraserDeviceMode_ = SpeedEraser::DeviceMode::Laptop;
		// 产品颜色按 0xRRGGBBAA 保存，默认使用不透明黑色。
		mutable std::mutex productVisualStyleMutex_;
		ProductVisualStyle productVisualStyle_;
		std::atomic<int32_t> activeDrawingCursorTool_ = -1;
		std::atomic<DrawingCursorPointerAuthority> cursorOwner_ =
			DrawingCursorPointerAuthority::Unknown;
		// Touch Up 后继续抑制旧主光标，直到真实 Mouse/Pen 输入接管。
		std::atomic<bool> touchCursorSuppressed_ = false;
		std::atomic<bool> systemCursorRefreshPosted_ = false;
		std::atomic<bool> mouseUsesSystemCursor_ = true;
		// 接触起点是否在控件上；只在样本进入接触时写入，接触期间据此保持光标归属。
		std::atomic<bool> mouseContactOnControls_ = false;
		std::atomic<bool> penContactOnControls_ = false;
		std::atomic<bool> injectedMouseAsTablet_ = false;
		// 最近一次带来源的 Pen 样本，仅用于补全无来源的 Pointer 路径样本。
		DrawingCursorSampleMailbox lastKnownPenSource_;
#if defined(DRAW3_RTS_DIAGNOSTICS)
		std::atomic<bool> cursorTraceEnabled_ = false;
		std::mutex cursorTraceMutex_;
		uint64_t lastCursorTraceStateKey_ = 0;
		bool lastCursorTraceStateKnown_ = false;
		uint64_t lastSystemCursorDecisionKey_ = 0;
		bool lastSystemCursorDecisionKnown_ = false;
		std::atomic<uint32_t> lastCursorTracePointerId_ = 0;
		std::atomic<uint32_t> lastCursorTracePointerType_ = PT_POINTER;
		std::atomic<bool> lastCursorTracePointerTypeKnown_ = false;
#endif
		std::atomic<ContactInputCoordinator*> inputCoordinator_ = nullptr;
		std::atomic_bool watchCanvasContactDown_{false}, canvasContactDownPending_{false};
		DrawingCursorSampleMailbox penCursorSample_;
		// 沿用身份（lastKnownPenSource_）的样本不写入，不能覆盖可信样本；只在窗口替换 / 销毁时清空（E2b）。
		DrawingCursorSampleMailbox trustedPenHover_;
		std::atomic_bool trustedHoverWake_ = false;
		DrawingCursorSampleMailbox mouseCursorSample_;
		DrawingCursorAppearance penCursorAppearance_ = {};
		DrawingCursorAppearance highlighterCursorAppearance_ = {};
		DrawingCursorAppearance eraserCursorAppearance_ = {};
		DrawingCursorAppearance laserCursorAppearance_ = {};
		HCURSOR defaultCursor_ = nullptr;
		// 仅窗口线程使用，避免相同系统光标决策反复刷控制台。
		uint64_t lastCursorSystemDiagnosticKey_ = 0;
		uint64_t lastCursorSystemDiagnosticTick_ = 0;
		HWND lastCursorSystemDiagnosticHit_ = nullptr;
		bool lastCursorSystemDiagnosticApplied_ = false;
		bool cursorSystemDiagnosticKnown_ = false;
		std::atomic<uint32_t> suppressedPenPointerId_ = 0;
		bool trackingMouseLeave_ = false;
		std::atomic<uint64_t> mouseCanvasExitRevision_ = 0;
	};
}
