module;

#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include <d2d1_1.h>
#include <dwrite_1.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <variant>
#include <string>

export module Inkeys.UI.Bar:ContentInstance;
import Inkeys.UI.UI3;
import Inkeys.UI.UI3.PanelMotion;
import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.UI.Bar.PanelLayoutModel;
import :Button;
import :State;

export namespace Inkeys::UI::Bar
{
	struct PreviewInputs
	{
		std::chrono::steady_clock::time_point time;
		double width = 0, height = 0, targetHeight = 64;
		// 悬停/跟随提示的 DIP→目标像素倍率（宿主的系统 DPI 缩放）；0 表示沿用预览缩放。
		double hintScale = 0;
		BarSizeMode sizeMode = BarSizeMode::Large;
		int iconOrder = 2;
		bool presentation = false, whiteboardEnabled = true, freezeAvailable = true;
		bool settingsVisible = true, mouse = true, editing = false;
		bool edgeLighting = true, dynamicLighting = true, fractionalFont = false;
		// 指针、可用宽高和命中几何均用目标局部像素。
		std::optional<D2D1_POINT_2F> pointer;
		std::uint64_t pointerSerial = 0;
		UI3::LocalizedTypography typography;
		IDWriteFactory* writeFactory = nullptr;
		IDWriteFontCollection* fonts = nullptr;
		// 预览块上沿到宿主可视区上沿（标题栏下沿）的像素：属性面板可越出预览块向上覆盖这段区域。
		// 纹理高度为 overflowTop + height，预览块从纹理的 overflowTop 处开始（frame.bounds.top）。
		double overflowTop = 0;
		// 贴底宿主提供从裁剪上沿到固定底边的空间，预览按本帧块高求越界区。
		std::optional<double> bottomAnchoredHeight;
		// 宿主仅发布笔宽上下文；笔型、颜色和档位由预览独立维护。
		Business::PenWidth::Context drawPenContext;
		bool whiteboard = false;
	};
	enum class PreviewPanel { None, Draw, Geometry, Eraser };
	enum class PreviewHitKind { Empty, Item, UserDivider, Boundary, Companion, More, Panel, Close,
		PanelItem, PanelSurface, PanelControl };
	struct PreviewHit
	{
		PreviewHitKind kind = PreviewHitKind::Empty;
		std::optional<Position> position;
		D2D1_RECT_F rect{};
		std::optional<PanelItemRef> panelItem;
		std::size_t panelControl = 0;
		std::function<bool(D2D1_POINT_2F)> contains;
		bool panelOverlay = false;
		bool dragOnly = false;
	};
	struct PreviewGap
	{
		Position position;
		D2D1_POINT_2F start, end;
		D2D1_RECT_F area;
	};
	struct PreviewPanelGap
	{
		// 使用抓起前的列表下标，包括当前尺寸下隐藏的项。
		PanelItemRef position;
		D2D1_POINT_2F start, end;
		D2D1_RECT_F area;
	};
	struct PreviewGeometry
	{
		std::uint64_t frameId = 0, revision = 0;
		D2D1_RECT_F body{};
		std::vector<PreviewHit> items;
		std::vector<PreviewGap> gaps;
		float dividerReach = 0;
		std::vector<PreviewHit> panelItems;
		std::vector<PreviewPanelGap> panelGaps;
		bool panelBehindBody = false;
	};
	struct PreviewFrame
	{
		std::uint64_t frameId = 0, revision = 0;
		double scale = 1;
		D2D1_SIZE_F extent{};
		D2D1_RECT_F bounds{};
		bool active = false;
		std::optional<std::chrono::steady_clock::time_point> hintDeadline, panelDeadline;
	};
	// 预览一帧的管线计划（纹理像素，ui3-layers §7.1）：raster 为假时本帧不光栅；Complete 必须对每份计划调用一次
	// （空计划也要调用：发布命中几何、推进登记表与跟踪器）。frameId 为开计划时的推进帧。
	struct PreviewPlan
	{
		std::uint64_t frameId = 0, revision = 0;
		bool raster = false;
		RECT damage{};
	};
	enum class PreviewDrawHelp { None, Annotation, Overflow };
	struct PreviewShapeSandbox
	{
		draw3::shapes::PresetKind preset = draw3::shapes::PresetKind::Line;
		PanelListId page = PanelListId::GeometryRegular;
		draw3::shapes::CreationMode circleMode = draw3::shapes::CreationMode::CenterRadius;
		draw3::shapes::FillMode fill = draw3::shapes::FillMode::Outline;
		std::array<draw3::shapes::LinePattern, 2> patterns{};
		std::array<draw3::shapes::PlanarConstraint, 2> constraints{};
		std::array<unsigned, 3> sides{6, 6, 6};
		std::array<bool, 2> rightSolid{};
		draw3::shapes::Auxiliary auxiliary = draw3::shapes::Auxiliary::None;
		draw3::shapes::Auxiliary auxiliaryChoices = draw3::shapes::Auxiliary::None;
		std::size_t thickness = 1;
	};
	struct PreviewPanelSandbox
	{
		PenToolSelectionEnum pen = PenToolSelectionEnum::SoftPen;
		std::array<std::size_t, 3> drawColors{5, 10, 5};
		// 图形颜色（色块序号，同 drawColors）：只供 Shape 模式的主栏光照取色；5 即 ColorSelect6 = RGB(255,16,0)，与桌面默认图形色一致。
		std::size_t shapeColor = 5;
		bool drawSlider = false, drawMenuOpen = false;
		PreviewDrawHelp drawHelp = PreviewDrawHelp::None;
		// 软/硬笔、荧光笔、激光笔按各自预设槽保存。
		std::array<std::size_t, 3> thickness{1, 1, 1};
		PreviewShapeSandbox shape;
		std::size_t eraserSize = 1;
		// 沙盒创建时的光标样式，布局与绘制共用。
		Drawing::Draw3::EraserShape eraserShape = Drawing::Draw3::EraserShape::Circle;
		Drawing::Draw3::EraserCursorPattern eraserPattern = Drawing::Draw3::EraserCursorPattern::Grips;
		Drawing::Draw3::EraserCursorTheme eraserTheme = Drawing::Draw3::EraserCursorTheme::Light;
		bool eraserAutomatic = true, eraserPalm = false, sensitivityMenuOpen = false;
		int eraserSensitivity = 1;
	};
	struct PreviewPanelLayoutContext
	{
		const PreviewInputs& inputs;
		const std::optional<PanelLayoutValues>& layout;
		const PreviewPanelSandbox& sandbox;
		D2D1_RECT_F body;
		std::optional<D2D1_RECT_F> anchor;
		// 相机静态包络：只按“向上、展开目标”求，忽略当前视觉、退场与子浮层，与是否展开无关。
		bool target = false;
	};
	struct PreviewPanelHooks
	{
		// 回调不可重入，只能捕获实例自持的状态；参数引用只在本次调用期间有效。
		// 实例先清按压状态再调用 release；回调如需 ClosePanel，应推迟到回调返回后。
		// 以主栏顶部中心为原点，返回展开目标（含回弹和阴影）的 DIP 包络；相机只用它确定固定缩放与上方预留。
		std::function<std::optional<D2D1_RECT_F>(bool open, const PreviewPanelLayoutContext&)> extent;
		// advance 的矩形使用预览局部 DIP；每帧推进开合，两组几何输出均为目标像素。
		// 命中按逆序扫描，先提交底板再提交控件；缝隙按优先级排列。
		std::function<bool(bool open, const PreviewPanelLayoutContext&, const PreviewFrame&,
			const UI3::UiAnimationAdvanceContextClass&, UI3::UIRendering&,
			std::vector<PreviewHit>&, std::vector<PreviewPanelGap>&)> advance;
		// 关闭时也调用 draw，由面板自行完成退场。
		std::function<HRESULT(UI3::UIRendering&, ID2D1DeviceContext*)> draw;
		std::function<bool(const PreviewHit&)> press;
		std::function<void()> release;
		std::function<bool(const PreviewHit&, PreviewPanelSandbox&)> activate;
		std::function<bool(PanelItemRef)> lift;
		std::function<void(PanelItemRef source, const PanelLayoutValues&, PanelItemRef target, bool swap)> place;
		std::function<void()> cancelLift;
		std::function<HRESULT(UI3::FrameTarget&, PanelItemRef, D2D1_POINT_2F)> drawGhost;
		// Suspend 或渲染目标丢弃时释放设备资源；可能连续调用，应可重复执行。
		std::function<void()> discardDeviceCaches;
		bool drawBeforeBody = false;
		// 分层覆盖物（如笔型扩展菜单）在主栏之后绘制。
		std::function<HRESULT(UI3::UIRendering&, ID2D1DeviceContext*)> drawOverlay;
	};
	class BarContentInstance
	{
	public:
		BarContentInstance();
		~BarContentInstance();
		void SetLayout(const BarLayoutModel& model, std::uint64_t revision);
		bool Lift(Position source, std::uint64_t revision);
		// originalGap 使用删除前的下标，revision 是宿主开始编辑时取得的版本。
		bool Place(const BarLayoutModel& accepted, Position originalGap, std::uint64_t revision);
		// 抓起项与 target 交换：accepted 须等于 Swap(当前模型, 抓起位置, target)。
		bool PlaceSwap(const BarLayoutModel& accepted, Position target, std::uint64_t revision);
		void CancelLift();
		void SetMoreExpanded(bool expanded);
		// 离开组件页时收起 More：开合进度与透明度直接落到收起终点，回到本页首帧不播放收起动画。
		void CollapseMore();
		void SetPanelLayout(const std::optional<PanelLayoutValues>& layout, std::uint64_t revision);
		void SetPanelHooks(PreviewPanel panel, PreviewPanelHooks hooks);
		PreviewPanel OpenPanel() const;
		void ClosePanel();
		bool LiftPanelItem(PanelItemRef source, std::uint64_t revision);
		void PlacePanelItem(const PanelLayoutValues& accepted, PanelItemRef target, bool swap, std::uint64_t revision);
		// 沙盒工具模式（默认绘制）：只影响预览自身的投影与按钮样式，与真实主栏状态独立。
		void SetToolMode(StateModeSelectEnum mode);
		StateModeSelectEnum ToolMode() const;
		bool MoreExpanded() const;
		// 设置侧输入适配：按下即呈现与真实主栏相同的按压视觉；ReleasePress 只清视觉；
		// Activate 只在宿主确认同一实例、同一版本的点击后调用，执行沙盒动作（工具模式、More/X、属性面板开合）。
		bool Press(const PreviewHit& hit);
		// X 捕获期间只切换按压视觉，由宿主按抬起位置决定是否关闭。
		bool SetClosePressed(bool pressed);
		void ReleasePress();
		bool Activate(const PreviewHit& hit);
		void Suspend();
		// 清空相机“只增不减”的宽度与上方预留，下一帧按当前布局直接重算（宿主在进入组件页时调用）。
		void ResetCamera();
		PreviewFrame Advance(const PreviewInputs& inputs);
		UI3::UIRendering& Renderer();
		UI3::FrameTarget& Target();
		static UI3::LocalizedTypography CurrentTypography();
		// 浮层与预览共用同代上下文；point 是浮层纹理内的像素坐标。
		HRESULT DrawFollowingHint(UI3::FrameTarget& target, D2D1_POINT_2F point, const std::wstring& hint, double offsetDip);
		HRESULT DrawGhost(UI3::FrameTarget& target, const std::variant<Position,std::string>& source,
			D2D1_POINT_2F point, const std::wstring& hint, std::optional<COLORREF> dangerOutline);
		HRESULT DrawGhost(UI3::FrameTarget& target, PanelItemRef source, D2D1_POINT_2F point, const std::wstring& hint);
		// 宿主负责 Begin/End，按 Plan 给出的损伤裁剪；绘制当前全状态（含管线给出的调试框）。
		HRESULT Draw(UI3::FrameTarget& target, const PreviewFrame& frame);
		// 表面帧管线（ui3-layers §7.1，预览纹理为局部更新的呈现）：Advance 之后开本帧计划。
		// structuralChange 为样式等无视觉键登记的变化，textureReplaced 为纹理新建（开帧前报告，本帧整块）。
		PreviewPlan Plan(bool structuralChange, bool textureReplaced);
		// 提交结果：成功先完成需求再受理并发布命中几何（空计划同样发布）；失败拒收、下一帧整块。
		void Complete(const PreviewPlan& plan, bool succeeded);
		// 管线仍有出帧需求（失败重试、开帧之后的整块请求、调试末帧）：宿主据此唤醒。
		bool NeedsPresent() const;
		const PreviewGeometry& Geometry() const;
		PreviewHit HitTest(D2D1_POINT_2F point, bool includeDragOnly = false) const;
		bool ShouldDismissPanelOnPress(bool overPreview, D2D1_POINT_2F point) const;
		std::vector<PreviewPanelGap> PanelGaps(D2D1_POINT_2F point) const;
		std::vector<PreviewGap> InsertionGaps(D2D1_POINT_2F point) const;
		// segment 内全部插入缝（不限命中区域），按到 point 的距离排序。
		std::vector<PreviewGap> NearestGaps(D2D1_POINT_2F point, Segment segment) const;
	private:
		friend struct PreviewTestAccess;
		struct State;
		std::unique_ptr<State> state_;
	};
}
namespace Inkeys::UI::Bar
{
	using namespace UI3;
	struct PreviewTestAccess
	{
		static BarUISetClass& Owner(BarContentInstance& instance);
		static D2D1_RECT_F HintBounds(const BarContentInstance& instance);
		static const PreviewGeometry& PendingGeometry(const BarContentInstance& instance);
		static D2D1_RECT_F EraserFixedDividerBounds(const BarContentInstance& instance);
		static std::vector<D2D1_RECT_F> EraserDrawnBounds(const BarContentInstance& instance);
		static std::vector<D2D1_RECT_F> DrawPanelDrawnBounds(const BarContentInstance& instance);
		static std::optional<D2D1_RECT_F> GeometryDrawnBounds(const BarContentInstance&);
		static PreviewShapeSandbox GeometrySandbox(const BarContentInstance&);
		static std::wstring GeometryIcon(const BarContentInstance&, int item);
		static D2D1_RECT_F GeometryItemBounds(const BarContentInstance&, int item);
		static double GeometryItemScale(const BarContentInstance&, int item);
		static std::wstring ShownHint(const BarContentInstance&);
		static void ShowGeometryBadge(BarContentInstance& instance);
		static void AlignMainButtonPixelPhase(BarContentInstance& instance, BarButtonPresetEnum preset, D2D1_POINT_2F reference);
		static void AlignDrawPanelPixelPhase(BarContentInstance&, D2D1_POINT_2F reference);
		static bool DrawSliderOpen(const BarContentInstance&);
		// 笔型展开入口（三角与分割线）三个笔族进度的最大值；组件页预览恒为 0。
		static double DrawExtensionProgress(const BarContentInstance&);
		static std::array<COLORREF, 3> DrawMenuColors(const BarContentInstance&);
		static PreviewHit DrawHelpControl(const BarContentInstance&, bool annotation, bool close = false);
		static double PressTarget(const BarContentInstance& instance, const PreviewHit& hit);
		static double PressScale(const BarContentInstance& instance, const PreviewHit& hit);
		struct CollapseSample { double x, targetX, opacity; };
		static std::optional<CollapseSample> SampleCollapse(const BarContentInstance& instance, BarButtonPresetEnum preset);
		static bool IsCollapsedTo(const BarContentInstance& instance, BarButtonPresetEnum hidden, BarButtonPresetEnum anchor);
		// More 开合进度与透明度的较大者（0 为完全收起）。
		static double MoreProgress(const BarContentInstance& instance);
		// 与实栏逐像素对照时让预览展开面板底板取实栏的 95%（预览默认与主栏默认填充相同）；false 恢复默认。
		static void MatchDesktopPanelSurface(bool enabled);
		// 绘制、橡皮与形状面板底板当前（实际绘制）透明度。
		static std::array<double, 3> PanelSurfaceOpacities(const BarContentInstance& instance);
		static bool OwnsInactiveActions(const BarContentInstance& instance);
		static std::vector<double> ButtonState(const BarContentInstance& instance);
		static std::wstring ButtonLabel(const BarContentInstance& instance, BarButtonPresetEnum preset);
		// 布局某个位置上的按钮副本：栏内文字、状态、是否有图标；该位置没有按钮时为空。
		struct ItemSample { std::wstring label; WidgetState state = WidgetState::None; bool icon = false; };
		static std::optional<ItemSample> SampleItem(const BarContentInstance& instance, Position position);
	};
	struct MoreChrome
	{
		UiShapeClass *panel, *divider, *close;
		UiSVGClass* closeSvg;
		UiValueClass& pressScale;
		// 同一布局分别提供位图容量与当前段窗口轨迹，预览可省略。
		UI3::UiRectD* capacity = nullptr;
		UI3::UiRectD* moreMotion = nullptr;
	};
	struct MoreLayoutMotion
	{
		struct Slot
		{
			std::weak_ptr<BarButtonClass> button;
			UiValueClass x, y, opacity;
		};
		std::unordered_map<BarButtonClass*, Slot> slots;
		UiValueClass width, height, dividerY, dividerOpacity;
		bool initialized = false;
	};
	struct MoreSideLimit { double left, right; bool side; };
	// surfaceOpacity：面板底板展开透明度，空为实栏的 95%；组件页预览传与预览主栏相同的默认填充。
	UI3::UiAnimationAdvanceResultClass PositionContentMore(MoreChrome chrome, BarButtonClass* moreButton, UiShapeClass& body,
		const BarMoreButtonSnapshotClass& snapshot, BarSizeMode sizeMode, MoreLayoutMotion& layout,
		const UI3::UiAnimationAdvanceContextClass& tick,
		UiValueClass& progress, UiValueClass& opacity, bool open, bool side,
		double windowWidth, double windowHeight, double frameZoom, std::optional<MoreSideLimit> limit,
		bool dark, bool closePressed, IdtAtomic<ButtonHoverStageEnum>& closeHover, UIRendering& labelRenderer, std::optional<double> viewportMargin = {},
		std::optional<double> surfaceOpacity = {});
	void DrawContentBody(UIRendering& renderer, ID2D1DeviceContext* dc, Panel& panel, UiShapeClass& body,
		const std::vector<std::shared_ptr<BarButtonClass>>& buttons, const std::vector<BarMainButtonLayoutEntry>& layout,
		RECT* bounds, double idleFade, const D2D1_RECT_F* excludedFrame = nullptr);
	void DrawContentMore(UIRendering& renderer, ID2D1DeviceContext* dc, Panel& panel, MoreChrome chrome,
		UiShapeClass& body, const BarMoreButtonSnapshotClass& buttons, RECT* bounds);
	// UI3 自动脏区：主栏内容（主栏组、More 组、主栏底、More 底/分割线/关闭键、主栏与 More 按钮）的成员登记共享入口，
	// 桌面主栏与组件页预览共用。部件在采样时经回调读取（返回空即本帧不画）；宿主专用读数（底栏映射、PPT 闲置淡化、
	// 常驻内容透明度等）经 mainState/moreState 写入组状态，不在共享入口里判断宿主。
	struct MainContentVisualSource
	{
		std::function<double()> zoom;
		std::function<RECT(const RECT&)> mapBody, mapRigid;
		std::function<void(VisualStateWriter&)> mainState, moreState;
		std::function<UiShapeClass*()> body, morePanel, moreDivider, moreClose;
		std::function<UiSVGClass*()> moreCloseSvg;
		UiValueClass* closePressScale = nullptr;
	};
	// 登记状态：组标识与按钮按「地址 + 所在区域」懒登记的标识、本帧存活集合（采样只读存活按钮，按钮销毁后不会悬空读取）。
	struct MainContentVisualState
	{
		VisualGroupId mainGroup{}, moreGroup{};
		std::unordered_map<const void*, VisualId> mainButtons, moreButtons;
		std::unordered_set<const void*> mainLive, moreLive;
	};
	// mainExtras 在主栏底之后、More 成员之前调用，供宿主登记独有成员（桌面：主按钮、Logo、背景提示），保持登记顺序。
	void RegisterMainContentVisuals(VisualDirtyRegistry& registry, const MainContentVisualSource& source,
		MainContentVisualState& visuals, const std::function<void(VisualGroupId main)>& mainExtras = {});
	// 每帧调用：同步主栏 / More 按钮本帧继承位置（与绘制同算法），更新存活集合、懒登记新按钮并注销退休按钮。
	void PrepareMainContentButtonVisuals(VisualDirtyRegistry& registry, const MainContentVisualSource& source,
		MainContentVisualState& visuals, const std::vector<std::shared_ptr<BarButtonClass>>& mainButtons,
		const BarMoreButtonSnapshotClass& moreButtons);
	void DrawContentHint(UIRendering& renderer, ID2D1DeviceContext* dc, const BarHoverHintRect& r,
		const std::wstring& text, double frameZoom, double light, std::optional<UiShapeClass>& shape,
		FormatCache& cache, IDWriteFontCollection* fonts);
}
