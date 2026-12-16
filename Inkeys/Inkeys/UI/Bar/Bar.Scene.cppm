module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d2d1_1.h>
#include <windows.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "../../Drawing/Draw3/Draw3.ShapeInteraction.h"

export module Inkeys.UI.Bar:Scene;
export import Inkeys.UI.Bar.Metrics;
export import Inkeys.UI.Bar.SurfaceLayout;
import Inkeys.UI.UI3;
import Inkeys.UI.RenderPipeline;
import Inkeys.UI.Bar.PresentDecision;

using namespace Inkeys::UI::UI3;

export namespace Inkeys::UI::Bar
{
	struct BarSurfaceBackgroundSpec
	{
		BarSurfaceDipRect bounds{};
		COLORREF fill = RGB(0, 0, 0), frame = RGB(0, 0, 0);
		bool useThemeColors = true;
		double cornerRadiusDip = 0, frameThicknessDip = 0;
		double fillOpacity = 1, frameOpacity = 0;
		bool visible = true;
		std::function<void(ID2D1DeviceContext*, D2D1_RECT_F)> drawContent;
		// 相对背景左上角的 DIP 包络及动画声明；省略时保持既有保守绘制，调用方负责脏区。
		std::optional<Inkeys::UI::UI3::ContentExtent> contentExtent;
	};

	using BarSurfaceButtonId = std::uint32_t;
	inline constexpr BarSurfaceButtonId BarSurfaceNoButton = 0;
	enum class BarPageContentKind : std::uint8_t { Numeric, Status };
	// 与 PageLoadState 数值一致；None 以外的状态都先经过同一个 500ms 门控才显示文字/变浅/环。
	enum class BarPageLoadState : std::uint8_t { None, Loading, RetryableFailed, FinalFailed };
	struct BarPageSurfaceContent
	{
		BarPageContentKind kind = BarPageContentKind::Numeric;
		BarPageLoadState loadState = BarPageLoadState::None;
		unsigned surface = 0;
		std::uint64_t loadingSession = 0;
		bool whiteboard = false, switching = false;
		// 小尺寸档位：箭头/加页/更多 1×1、页码 2×1（竖向 1×2），外框短边 42.5，不显示按钮文字与状态词。
		bool compact = false;
		bool nextIsAdd = false, nextIsEndShow = false, unsaved = false;
		bool navigationWaitingPrevious = false, navigationWaitingNext = false;
		int menu = 0;
		std::array<bool, 3> enabled{ true, true, true };
		std::array<bool, 3> interactive{ true, true, true };
		// currentPage/totalPage 恒为常态页码；statusPrimary/statusSecondary 是门控到点后替换它们的状态文字，空串表示不替换该槽。
		std::wstring currentPage, totalPage, statusPrimary, statusSecondary;
		std::wstring previousLabel, nextLabel, moreLabel, unsavedLabel;
		std::array<std::wstring, 3> actionLabels;
		std::array<std::wstring, 3> patternLabels;
		std::array<std::wstring, 2> sectionLabels;
		std::uint32_t backgroundRgb = 0x123B32;
		int pattern = 0;
	};

	struct BarSurfaceButtonLayout
	{
		BarSurfaceButtonId id = 0;
		RECT localPixels{};
		bool visible = false, enabled = false, interactive = false;
		const void* identity = nullptr;
		unsigned drawOrder = 0;
		double contentOpacity = 0;
	};
	struct BarPageSurfaceLayout
	{
		RECT logicalBounds{}, presentationBounds{};
		float dpiScale = 1;
		std::vector<BarSurfaceButtonLayout> buttons;
	};
	struct BarPageSurfaceGeometry
	{
		BarSurfaceDipRect bodyBounds{};
		double opacity = 1, fillOpacity = 1;
		std::uint64_t layoutRevision = 0;
		bool layoutAnimating = false;
	};
	struct BarSurfacePointerResult
	{
		BarSurfaceButtonId hover = 0, pressed = 0, clicked = 0;
		bool hoverChanged = false, pressedChanged = false, consumed = false;
	};
	enum class BarSurfacePointerEventKind { Move, Down, Up, Leave, Cancel };
	struct BarSurfaceInputSample
	{
		POINT logical{};
		BarSurfaceButtonId hit = 0;
		bool valid = false, background = false, primaryBackground = false, popupBackground = false;
		std::uint64_t revision = 0;
	};
	struct BarSurfaceRenderResult
	{
		bool rendered = false, animationActive = false;
	};
	struct BarSurfaceHooks
	{
		std::function<void()> invalidate, wake;
	};

	struct PageSurfaceHitLayout;

	// 翻页场景报给表面帧管线的本帧推进事实（只报事实，分类只在管线里做）。
	struct BarPageFrameFacts
	{
		bool advanced = false;      // 宿主推进、场景动画、加载环或成员登记表/跟踪器有待呈现变化
		bool progressOnly = false;  // 推进了但登记表确认像素未变（背景模式未登记，恒为假）
		bool lighting = false;      // 订阅光照本帧有局部损伤（已并入跟踪器）
	};

	// 这里只保留分页的数据适配；按钮、输入、动画和渲染事务由主栏公共函数执行。
	// More/Theme 是两个固定属性面板，不是可递归的 UI 节点图。
	class BarPageSurface
	{
	public:
		BarPageSurface();
		// 呈现能力随场景声明（PPT 窗口 ULW 声明保活像素，白板翻页块声明自画调试框）；Reset 时保留。
		explicit BarPageSurface(Inkeys::UI::UI3::SurfacePresenterCaps caps);
		~BarPageSurface();
		BarPageSurface(const BarPageSurface&) = delete;
		BarPageSurface& operator=(const BarPageSurface&) = delete;
		BarPageSurface(BarPageSurface&&) noexcept;
		BarPageSurface& operator=(BarPageSurface&&) noexcept;
		bool ConfigurePagination(const BarPageSurfaceContent&, double durationSeconds = 0);
		bool ConfigureBackground(const BarSurfaceBackgroundSpec&);
		bool SetBounds(RECT, float) noexcept;
		void SetFontTargetScale(double) noexcept;
		void SetOpacity(double, double durationSeconds = 0.2) noexcept;
		void SetIdleFade(bool dimmed, double durationSeconds) noexcept;
		void SetHooks(BarSurfaceHooks);
		void SetSharedLightingSubscribed(bool) noexcept;
		// 订阅的光照域（默认桌面）；已订阅时切换域会改订新域并立即刷新。
		void SetSharedLightingDomain(LightingDomain) noexcept;
		void Reset() noexcept;
		// 帧目标由宿主持有并驱动（Ensure、帧事务）；场景只把内部绘制器绑定上去，传 nullptr 解绑。
		// 一个帧目标同一时刻只绑定一个场景；帧目标须先于场景析构（声明在场景之后）或先解绑。
		void BindFrameTarget(FrameTarget*);
		// 宿主在 Ensure 帧目标之前调用：所绑定帧目标的设备代次将变化时，先清场景自有的设备资源。
		void PrepareDeviceGeneration(unsigned long long generation) noexcept;
		// 设备缓存重置：按固定先后清场景自有设备资源并丢弃所绑定的帧目标，随后整窗失效。
		void ReleaseDeviceResources() noexcept;
		void Invalidate() noexcept;
		// 管线定义：跟踪器有待呈现损伤、有未提交的整块请求，或最近一次准备的登记表候选未确认且有像素损伤。
		[[nodiscard]] bool IsInvalidated() const noexcept;
		// 表面帧管线（ui3-layers.md §7.1）：跟踪器、需求决策与管线在场景内，Reset 后地址变化——每帧重新取，不缓存。
		[[nodiscard]] Inkeys::UI::UI3::SurfaceFramePipeline& Frame() noexcept;
		[[nodiscard]] BarPresentDecision& PresentDecision() noexcept;
		// 每帧在 Classify 之前调用一次：登记字号修正（翻页修正按未登记处理）并取走本帧推进事实。
		[[nodiscard]] BarPageFrameFacts TakeFrameFacts(bool hostAdvanced, bool settleAnimations = false) noexcept;
		// 开帧：表面范围为整个 presentation 客户区，并入本帧登记表候选（受理时只确认这份候选）。
		// 返回本帧登记表候选是否有像素损伤（ResolvePresent 的 registryHasDamage）。
		bool BeginFramePlan(bool rootReplaced = false);
		// 本次计划的业务损伤是否解析为整块（图层块据此给整块或局部损伤）。
		[[nodiscard]] bool ResolvedFullDamage() const noexcept;
		[[nodiscard]] BarPageSurfaceLayout Layout() const;
		[[nodiscard]] BarPageSurfaceGeometry Geometry() const noexcept;
		void VisitLabelsForTest(const std::function<void(const std::wstring&, RECT)>&) const;
		[[nodiscard]] RECT LogicalBounds() const noexcept;
		[[nodiscard]] RECT PresentationBounds() const noexcept;
		[[nodiscard]] LONG PresentationOutsetPixels() const noexcept;
		// 输入仅查询上次成功提交的快照，候选帧失败不能提前移动命中区域。只提交命中与面板，像素由表面帧管线受理。
		void CommitPresented(bool inputEnabled = true) noexcept;
		// 渲染线程冻结当前候选，随批次持有到受理或作废。释放候选不会改变输入。
		[[nodiscard]] std::shared_ptr<const PageSurfaceHitLayout> FreezeHitLayout();
		// 同一分页实例的已受理版本单调递增。调用线程仅在发布命中时持有输入锁。
		void WithdrawHitLayout() noexcept;
		// 目标导航回调跨线程持有上屏几何，不能读取随后推进的候选场景。
		std::function<bool(POINT)> CommittedScreenHit() const;
		POINT CommittedLogicalOrigin() const noexcept;
		bool CommittedButtonPoint(BarSurfaceButtonId, POINT& screen) const noexcept;
		[[nodiscard]] bool CommittedButtonContains(BarSurfaceButtonId id, POINT logical) const noexcept;
		void AcceptHitLayout(const PageSurfaceHitLayout&) noexcept;
		// 图层批次受理（白板翻页块）：命中与面板几何落到同一版；像素已在光栅成功时由表面帧管线受理。
		void AcceptBatchHitLayout(const PageSurfaceHitLayout&) noexcept;
		// 固定候选快照只保留最新帧；异步原生回执不能确认后来推进的命中。
		[[nodiscard]] std::uint64_t CapturePresentationCandidate() noexcept;
		[[nodiscard]] bool IsPresentationCandidateCurrent(std::uint64_t serial) const noexcept;
		// 窗口回执只确认命中与面板；像素已在提交成功时由表面帧管线受理（PPT 翻页 Q-D1）。
		[[nodiscard]] bool CommitPresentationCandidate(std::uint64_t serial,
			bool inputEnabled = true) noexcept;
		[[nodiscard]] std::uint64_t PresentedGeneration() const noexcept;
		[[nodiscard]] std::optional<POINT> PresentationToLogical(POINT) const noexcept;
		[[nodiscard]] bool HitTestBackground(POINT) const noexcept;
		[[nodiscard]] BarSurfaceButtonId HitTest(POINT) const noexcept;
		[[nodiscard]] BarSurfaceButtonId HitTestPresentation(POINT) const noexcept;
		[[nodiscard]] BarSurfaceInputSample SamplePointer(POINT) const noexcept;
		BarSurfacePointerResult ApplyPointer(BarSurfacePointerEventKind,BarSurfaceButtonId,
			std::optional<POINT> screenPoint = std::nullopt) noexcept;
		BarSurfacePointerResult PointerMove(POINT) noexcept;
		BarSurfacePointerResult PointerLeave() noexcept;
		BarSurfacePointerResult PointerDown(POINT) noexcept;
		BarSurfacePointerResult PointerUp(POINT, bool invokeCallback = false) noexcept;
		BarSurfacePointerResult CancelPointer() noexcept;
		[[nodiscard]] bool Advance(std::chrono::steady_clock::time_point, bool settleAnimations = false) noexcept;
		void SuspendForIdle(std::chrono::steady_clock::time_point) noexcept;
		[[nodiscard]] bool AnimationActive() const noexcept;
		// 仅字号修正动画；宿主在本帧 Render 之后据此决定是否续帧。
		[[nodiscard]] bool FontAnimationsActive() const noexcept;
		[[nodiscard]] bool PopupAnimationActive() const noexcept;
		void SetLoadingIndicatorVisible(bool) noexcept;
		[[nodiscard]] bool LoadingIndicatorAnimationActive(bool settleAnimations = false) const noexcept;
		[[nodiscard]] std::chrono::steady_clock::time_point LoadingIndicatorDeadline() const noexcept;
		BarSurfaceRenderResult Render(ID2D1DeviceContext*, std::chrono::steady_clock::time_point, bool settleAnimations = false);
	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};
	// 当前对象编辑场景：窗口/输入适配不拥有按钮、动画或文档。
	struct ShapeEditorHit
	{
		bool occupied = false;
		std::uint32_t handle = 0, button = 0;
		bool body = false;
		Inkeys::Drawing::Draw3::ShapeUiIdentity identity;
	};
	bool SubmitShapeUiIntent(const Inkeys::Drawing::Draw3::ShapeUiAction&) noexcept;
	std::chrono::steady_clock::time_point RetryShapeUiIntents(std::chrono::steady_clock::time_point) noexcept;
	void ClearShapeUiIntents() noexcept;
	int RunShapeEditorOffscreenTest();
	// 仅供迁移像素基线使用：0 工具栏、1 色板、2 边数、3/4 亮/暗色系取色器。走生产图层路径整块光栅后读回，
	// 以 ULW 参数形态（32 位预乘 DIB，pptDst 为块屏幕原点）交给捕获端。
	HRESULT RenderShapeEditorGoldenScene(unsigned layer,
		const std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)>& present);
	// 编辑器一帧的管线计划（屏幕像素）。pixels 为假时计划已在 PlanFrame 内受理（本帧不光栅）；
	// hitChanged 表示这份无像素计划的命中几何与已提交不同，宿主须让块提交一次以提交命中。
	struct ShapeEditorFramePlan
	{
		RECT present{};
		bool full = false, pixels = false, hitChanged = false;
		std::uint64_t revision = 0;
	};
	class ShapeEditorSurface
	{
	public:
		// 唯一呈现路径为 Draw3 ShapeEditor 图层块（DrawLayerTile）。
		ShapeEditorSurface();
		~ShapeEditorSurface();
		void Configure(std::shared_ptr<const Inkeys::Drawing::Draw3::ShapeUiSnapshot>, RECT workArea, RECT barBounds);
		// 编辑器所在环境的光照域：桌面或白板（白板窗口内取白板主栏发布的光源）。
		void SetLightingDomain(LightingDomain) noexcept;
		bool Advance(std::chrono::steady_clock::time_point);
		bool Visible() const noexcept;
		bool AnimationActive() const noexcept;
		RECT Bounds() const noexcept;
		// 帧目标与帧事务由宿主持有并驱动；场景只把内部绘制器绑定上去，传 nullptr 解绑。
		// 帧目标须先于场景析构或先解绑；场景析构不访问帧目标。
		void BindFrameTarget(FrameTarget*);
		// 宿主在 Ensure 帧目标之前调用：设备代次变化时先清场景自有的设备资源。
		void PrepareDeviceGeneration(unsigned long long generation);
		// 内容绘制：宿主已开始帧事务，传入所绑定帧目标的设备上下文。
		void Draw(ID2D1DeviceContext*);
		void NotifyLayerDrawEnded(HRESULT result);
		HRESULT DrawLayerTile(ID2D1DeviceContext*, unsigned long long generation, RECT tileScreen);
		std::function<bool(POINT)> CommittedHitTest(POINT clientOrigin) const;
		// 层表受理后提交命中、面板与取色器几何（像素已在光栅成功时由 NotifyLayerDrawEnded 确认）。
		void CommitPresented(bool inputEnabled = true);
		// 帧管线（ui3-layers §7.1）：Advance 之后开本帧计划；surfaceScreen 为本块屏幕范围，
		// blockMoved 为块坐标变化（画布原点、块范围），本帧整块。
		ShapeEditorFramePlan PlanFrame(RECT surfaceScreen, bool blockMoved);
		// 管线仍有出帧需求（未受理的变化、整块重试）。
		bool NeedsPresent() const noexcept;
		ShapeEditorHit Hit(POINT screen) const;
		bool PreservePointerTrajectory(POINT down) const;
		bool Pointer(UINT message, POINT screen, bool captureOwned = true, std::uint64_t expectedPresentation = 0, short wheelDelta = 0);
		bool Contact(UINT message, POINT screen, std::uint64_t source, std::uint32_t contactId,
			bool touch, bool pen, double seconds, bool captureOwned, std::uint64_t presentedRevision);
		std::chrono::steady_clock::time_point TickPrediction(std::chrono::steady_clock::time_point);
		std::chrono::steady_clock::time_point TickToolbarIdle(std::chrono::steady_clock::time_point);
		std::uint64_t PresentedGeneration() const;
		void CancelPointer();
		// 设备缓存重置：先丢弃所绑定的帧目标，再清场景自有设备资源。
		void ReleaseDeviceResources();
		// 离屏测试与生产输入共用同一动作出口；不改业务状态。
		void SetActionSink(std::function<void(const Inkeys::Drawing::Draw3::ShapeUiAction&)>);
		friend int RunShapeEditorOffscreenTest();
		friend HRESULT RenderShapeEditorGoldenScene(unsigned layer,
			const std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)>& present);
	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};

}
