module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.SpeedEraser.h"
#include "Draw3.EraserCursor.h"
#include "Draw3.Bridge.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include <windows.h>

export module Inkeys.Drawing.Draw3.pen_cursor;

export namespace Inkeys::Drawing::Draw3
{
	enum class DrawingCursorShape : uint32_t
	{
		Circle,
		Rectangle,
		EraserGripCircle,
		PenIcon,
		Arrow,
		EraserSprite
	};

	// 系统箭头按其像素尺寸上传，热点坐标取自 Win32 光标。
	struct SystemArrowRaster
	{
		SIZE size{};
		POINT hotspot{};
		std::vector<uint32_t> bgra;
	};

	// 描述应用内瞬态光标外观；颜色分量使用 [0,1]，尺寸使用画布像素。
	struct DrawingCursorAppearance
	{
		DrawingCursorShape shape = DrawingCursorShape::Circle;
		float width = 0.0f;
		float height = 0.0f;
		float red = 0.0f;
		float green = 0.0f;
		float blue = 0.0f;
		float opacity = 1.0f;
		float fillAlpha = 0.5f;
		float outlineWidth = 0.5f;
		// 仅高亮样式使用：最外圈纯黑边的物理像素宽度，向内占用原轮廓。
		float outerOutlineWidth = 0.0f;
		float outlineRed = 184.0f / 255.0f;
		float outlineGreen = 184.0f / 255.0f;
		float outlineBlue = 184.0f / 255.0f;
		// -1 沿用整体 opacity；显式值只控制边缘，不改变半透明工具填充。
		float outlineOpacity = -1.0f;
		// 图形中心相对输入热点的偏移；笔形左上尖端仍精确对应原 sample。
		float centerOffsetX = 0.0f;
		float centerOffsetY = 0.0f;
		// 精灵配方与动态尺寸分开；移动和档内缩放不触发烘焙。
		EraserCursorAppearance eraserCursor = {};
		float eraserBaseShortSide = 0.0f;
		float eraserDpiScale = 1.0f;
		std::shared_ptr<const SystemArrowRaster> systemArrow;
	};

	// 仅表示持久 cursor owner；Touch 只可作为事件类型，不得长期接管 owner。
	enum class DrawingCursorPointerAuthority : uint32_t
	{
		Unknown,
		Pen,
		Mouse,
		Touch
	};

	CursorPresentation ResolveCursorPresentation(Bridge::Workspace workspace, bool selectionMode,
		DrawingCursorPointerAuthority owner, bool mouseDragging, bool pointerOnControls = false,
		bool hideSystemDrawingCursor = true) noexcept;

	// RTS 或窗口线程发布的单个指针最新状态。
	struct DrawingCursorSample
	{
		float x = 0.0f;
		float y = 0.0f;
		int64_t qpc = 0;
		bool valid = false;
		bool inverted = false;
		bool inContact = false;
		uint64_t sequence = 0;
		SpeedEraser::InputSource source;
	};

	// 为跨线程 Pen/Mouse 更新提供单写者门闩和一致快照。
	class DrawingCursorSampleMailbox
	{
	public:
		DrawingCursorSampleMailbox() noexcept = default;
		DrawingCursorSampleMailbox(const DrawingCursorSampleMailbox&) = delete;
		DrawingCursorSampleMailbox& operator=(const DrawingCursorSampleMailbox&) = delete;

		// 发布最新样本；返回 true 表示可见几何或状态发生变化。
		bool Publish(DrawingCursorSample sample) noexcept;
		bool Clear() noexcept;
		bool Read(DrawingCursorSample& sample) const noexcept;

	private:
		SpeedEraser::InputSource LoadInputSource() const noexcept;
		void StoreInputSource(const SpeedEraser::InputSource& source) noexcept;
		std::atomic<uint32_t> source_kind_ = 0;
		std::atomic<uint32_t> source_recognition_ = 0;
		std::atomic<uint32_t> source_contextId_ = 0;
		std::atomic<uint32_t> source_cursorId_ = 0;
		std::atomic<uint64_t> source_generation_ = 0;
		std::atomic<uintptr_t> source_mappedMonitor_ = 0;
		std::atomic<int32_t> source_mappedLeft_ = 0;
		std::atomic<int32_t> source_mappedTop_ = 0;
		std::atomic<int32_t> source_mappedWidth_ = 0;
		std::atomic<int32_t> source_mappedHeight_ = 0;
		std::atomic_flag writerLatch_ = ATOMIC_FLAG_INIT;
		std::atomic<uint64_t> sequence_ = 0;
		std::atomic<float> x_ = 0.0f;
		std::atomic<float> y_ = 0.0f;
		std::atomic<int64_t> qpc_ = 0;
		std::atomic<uint32_t> valid_ = 0;
		std::atomic<uint32_t> inverted_ = 0;
		std::atomic<uint32_t> inContact_ = 0;
	};

	// 绘制线程解析后的单枚瞬态光标；不进入 L0/L1/L2 的持久状态。
	struct DrawingCursorVisual
	{
		bool visible = false;
		float x = 0.0f;
		float y = 0.0f;
		DrawingCursorAppearance appearance = {};
	};

	// 仅供有界输入诊断记录应用光标最终可见性，不参与光标策略。
	enum class DrawingCursorDiagnosticVisualReason : uint32_t
	{
		None,
		NoSample,
		TouchAuthority,
		MouseUsesSystemCursor,
		PenContactDisabled,
		InvalidAppearance,
		LaserContact,
		VisiblePen,
		VisibleMouse,
		VisibleEraser,
		VisibleLaser
	};

	struct DrawingCursorDiagnosticVisualState
	{
		bool known = false;
		bool visible = false;
		bool laser = false;
		bool penSampleValid = false;
		bool penSampleInContact = false;
		bool penSampleInverted = false;
		bool mouseSampleValid = false;
		bool mouseSampleInContact = false;
		DrawingCursorPointerAuthority pointerAuthority =
			DrawingCursorPointerAuthority::Unknown;
		DrawingCursorDiagnosticVisualReason reason =
			DrawingCursorDiagnosticVisualReason::None;
	};

	// 每个真实 RTS Down 独立凭据；不与设备代次或 WM_POINTER pointerId 混用。
	enum class PenFeedbackPhase : uint8_t { Down, Up, Cancelled };
	struct PenFeedbackContact
	{
		uint64_t token = 0;
		uint32_t tabletContextId = 0, cursorId = 0;
		uint64_t sourceGeneration = 0;
		int64_t downQpc = 0;
		PenFeedbackPhase phase = PenFeedbackPhase::Down;
	};

	// RTS 通过窄接口发布完整 Pen 光标样本，避免输入模块依赖窗口实现。
	class DrawingCursorEventSink
	{
	public:
		virtual ~DrawingCursorEventSink() = default;
		virtual void NotifyCanvasContactDown() noexcept {}
		// RTS 确认 Touch 接触开始后，使上一设备留下的 Mouse Hover 失效。
		virtual void NotifyTouchContactBegin() noexcept = 0;
		// RTS Touch 的 Up/Cancel 维护生命周期并刷新当前隐藏策略，不把 Touch 设为持久 owner。
		virtual void NotifyTouchContactEnd() noexcept = 0;
		virtual void PublishPenCursorSample(const DrawingCursorSample& sample) noexcept = 0;
		virtual void ClearPenCursorSample() noexcept = 0;
		// 旧 sink 默认沿用 latest 语义；窗口实现可按真实 token 隔离笔划反馈。
		virtual void NotifyPenFeedbackContact(const PenFeedbackContact&) noexcept {}
		virtual void PublishPenCursorSampleForContact(const DrawingCursorSample& sample,
			uint64_t) noexcept { PublishPenCursorSample(sample); }
		virtual void ClearPenCursorSampleForContact(uint64_t) noexcept { ClearPenCursorSample(); }
	};

	bool IsValidDrawingCursorAppearance(const DrawingCursorAppearance& appearance) noexcept;
	// 依据 pointer authority、Pen/Mouse 状态和当前工具解析唯一主光标。
	DrawingCursorVisual ResolvePrimaryDrawingCursorVisual(
		const DrawingCursorSample& penSample,
		const DrawingCursorSample& mouseSample,
		DrawingCursorPointerAuthority pointerAuthority,
		const DrawingCursorAppearance& selectedAppearance,
		const DrawingCursorAppearance& eraserAppearance,
		bool selectedToolIsEraser,
		bool drawingCursorDuringContactEnabled,
		bool translucentInkCursorEnabled = false,
		bool mouseUsesSystemCursor = true,
		const CursorSettings* productSettings = nullptr,
		bool penIconAllowed = false, float dpiScale = 1.0f) noexcept;
	// Laser 的 Pen/Mouse Hover 都显示发光点，Contact 笔尖由活动 contact 独立生成。
	DrawingCursorVisual ResolveLaserDrawingCursorVisual(
		const DrawingCursorSample& penSample,
		const DrawingCursorSample& mouseSample,
		DrawingCursorPointerAuthority pointerAuthority,
		const DrawingCursorAppearance& laserAppearance) noexcept;
	// 决定当前 HWND 客户区应使用系统箭头还是隐藏系统光标。
	bool ShouldHideSystemDrawingCursor(DrawingCursorPointerAuthority pointerAuthority,
		bool selectedToolIsEraser, bool selectedToolIsLaser,
		bool penSampleValid, bool mouseSampleValid,
		bool mouseUsesSystemCursor = true, bool touchPanActive = false,
		bool realMouseTakeoverDuringTouchPan = false,
		bool mouseSampleIsTablet = false, bool canvasPanMode = false) noexcept;
	// Touch 仅暂时接管视觉；真实 Mouse 接管活动 Pan 时仍保持优先。
	DrawingCursorPointerAuthority ResolveDrawingCursorVisualAuthority(
		DrawingCursorPointerAuthority persistentOwner, bool touchCursorSuppressed,
		bool touchPanActive, bool realMouseTakeoverDuringTouchPan) noexcept;
	// Touch Pointer 只更新 diagnostics；只有 Pen/真实 Mouse 可改变持久 owner。
	DrawingCursorPointerAuthority ResolveDrawingCursorOwnerForPointerEvent(
		DrawingCursorPointerAuthority currentOwner,
		DrawingCursorPointerAuthority pointerEventType,
		bool touchPanActive = false,
		bool realMouseTakeoverDuringTouchPan = false) noexcept;
	DrawingCursorPointerAuthority ResolveDrawingCursorOwnerAfterTouchPan(
		bool realMouseTakeoverDuringTouchPan,
		bool penSampleValid, bool mouseSampleValid) noexcept;
	// Touch 开始接触时作废陈旧 Mouse Hover；之后真实鼠标消息仍可重新发布并接管。
	bool ShouldClearMouseCursorSampleForPointerEvent(
		DrawingCursorPointerAuthority pointerEventType,
		bool beginsContact) noexcept;
	// Pointer API 可区分 promoted 消息时，真实鼠标必须立即接管陈旧 Pen authority。
	bool ShouldIgnoreMouseCursorMessage(bool promotedPointerMessage,
		bool pointerApiAvailable, bool penSampleValid,
		bool touchBarrierKnown = false, uint32_t mouseMessageTick = 0,
		uint32_t touchBarrierTick = 0,
		INPUT_MESSAGE_DEVICE_TYPE inputSource = IMDT_UNAVAILABLE) noexcept;
	// 来源缺失且停在最后 Touch 位置的合成 Move 不能冒充真实鼠标接管。
	bool ShouldIgnoreUnattributedTouchMouseMove(bool touchSuppressed,
		INPUT_MESSAGE_DEVICE_TYPE inputSource, bool touchPositionKnown,
		int touchX, int touchY, int mouseX, int mouseY) noexcept;
	// 窗口和测试共用完整来源过滤入口，调用方不能再按按键位绕过其中某一条规则。
	struct MouseCursorMessageFilterInput
	{
		UINT message = WM_MOUSEMOVE;
		bool buttonDown = false;
		bool promotedPointerMessage = false;
		bool pointerApiAvailable = false;
		bool penSampleValid = false;
		bool touchBarrierKnown = false;
		uint32_t messageTick = 0;
		uint32_t touchBarrierTick = 0;
		INPUT_MESSAGE_DEVICE_TYPE inputSource = IMDT_UNAVAILABLE;
		bool sourceQuerySucceeded = false;
		INPUT_MESSAGE_ORIGIN_ID origin = IMO_UNAVAILABLE;
		bool touchSuppressed = false;
		bool touchPositionKnown = false;
		int touchX = 0, touchY = 0;
		int mouseX = 0, mouseY = 0;
		// Pen 清样本后仍保留归属，系统 Move 不能借此恢复旧 Mouse Hover。
		DrawingCursorPointerAuthority pointerAuthority = DrawingCursorPointerAuthority::Unknown;
	};
	struct MouseCursorMessageFilterResult
	{
		const char* rejectionReason = nullptr; // nullptr 表示通过此层过滤，继续既有 Pen 接触等检查。
		bool sourceRejected = false;
		bool systemRejected = false;
		bool positionRejected = false;
		bool buttonBypass = false;
	};
	MouseCursorMessageFilterResult FilterMouseCursorMessage(
		const MouseCursorMessageFilterInput& input) noexcept;
	// 部分 Pen 驱动缺失 promoted 标记；活动平移中以新鲜且同位置的 Pen 样本识别兼容 Mouse contact。
	bool ShouldTreatMouseContactAsPenCompatibilityMessage(bool touchPanActive,
		bool penSampleValid, bool mouseInContact, float positionDeltaX, float positionDeltaY,
		double sampleAgeSeconds) noexcept;
	// Pen/Touch 终态后的兼容 Mouse ButtonUp 不能重新生成应用内 Hover。
	bool ShouldSuppressMouseButtonUpCursorSample(
		DrawingCursorPointerAuthority pointerAuthority) noexcept;
	// Touch 跟手期间按下的 Pen 必须连同光标和触觉一起抑制到终态。
	bool ShouldSuppressPenFeedbackForTouchPan(bool touchPanActive,
		bool suppressionLatched, bool penPointer, bool inContact) noexcept;
	// 与 --rts-trace 共用开关；快照忽略坐标，只在应用光标状态变化时输出。
	void ConfigureDrawingCursorTrace(bool enabled) noexcept;
	bool ReadDrawingCursorDiagnosticVisualState(
		DrawingCursorDiagnosticVisualState& state) noexcept;
	const char* DrawingCursorDiagnosticVisualReasonName(
		DrawingCursorDiagnosticVisualReason reason) noexcept;
	// Touch 橡皮接触始终生成不透明 visual；Hover 不调用该函数。
	DrawingCursorVisual MakeTouchEraserDrawingCursorVisual(float x, float y,
		const DrawingCursorAppearance& eraserAppearance) noexcept;
	// 触摸接触点的软/硬笔光标；None 不生成 visual，由调用方逐接触调用，抬起后随 runtime 消失。
	DrawingCursorVisual MakeTouchPenDrawingCursorVisual(float x, float y,
		const DrawingCursorAppearance& penAppearance, CursorStyle style,
		float dpiScale = 1.0f, const CursorSettings* productSettings = nullptr) noexcept;
	// 计算包含 1px AA 和 shader quad padding 的画布内脏区。
	RECT DrawingCursorVisualBounds(const DrawingCursorVisual& visual,
		int canvasWidth, int canvasHeight) noexcept;
	bool AreDrawingCursorVisualsEquivalent(
		const DrawingCursorVisual& left, const DrawingCursorVisual& right) noexcept;
}
