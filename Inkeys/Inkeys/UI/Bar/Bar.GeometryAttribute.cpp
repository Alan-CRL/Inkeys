module;
#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <d2d1_1helper.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cstdint>
#include <d2d1_1.h>
#include <utility>
#include <chrono>

module Inkeys.UI.Bar;
import :Main;
import :Layout;
import :Theme;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.UI3.AnimationRange;
import Inkeys.UI.UI3.Material;
import Inkeys.UI.UI3.FrameRing;
import Inkeys.UI.UI3.LoadingIndicator;
import Inkeys.UI.UI3.Progress;

using namespace Inkeys::UI::UI3;

using namespace Inkeys::UI::Bar;
using namespace draw3::shapes;
extern const double BarUiDividerRadius;
extern const double BarUiDividerCursorLightIntensity;
extern const double BarDrawAttributeSurfaceOpacity;

namespace
{
	constexpr int CategoryCount = GeometryCategoryCount, CircleCenter = GeometryCircleCenter, CircleBox = GeometryCircleBox;
	constexpr int SidesBegin = GeometrySidesBegin, AuxBegin = GeometryAuxBegin, StyleBegin = GeometryStyleBegin, PatternBegin = GeometryPatternBegin;
	constexpr int SegmentBegin = GeometrySegmentBegin;
	constexpr int SegmentEnd = GeometrySegmentEnd, ColorButton = GeometryColorButton, SwatchBegin = GeometrySwatchBegin, CustomColor = GeometryCustomColor;
	// 调色层与形状编辑浮条一致：250×75 底板，按组件页顺序排 6 列两行（中心距 35、色块 30）。
	constexpr int PaletteClose = GeometryPaletteClose;
	constexpr double PaletteWidth = GeometryPaletteWidth, PaletteHeight = GeometryPaletteHeight, PaletteSwatchSide = 30;
	constexpr bool PaletteItem(int item) noexcept { return item >= SwatchBegin && item <= CustomColor; }
	struct GeometryPage
	{
		std::string_view key;
		ShapeToolbarCategory category;
		PanelListId list;
	};
	constexpr GeometryPage GeometryPages[] = {
		{"Regular", ShapeToolbarCategory::Regular, PanelListId::GeometryRegular},
		{"Solid", ShapeToolbarCategory::Solid, PanelListId::GeometrySolid},
		{"CoordinateFunction", ShapeToolbarCategory::CoordinateFunction, PanelListId::GeometryCoordinateFunction},
	};
	PanelListId GeometryPressList(int item)
	{
		if (item >= 0 && item < CategoryCount)
			return GeometryPages[static_cast<int>(ShapeCategoryCatalog()[item].category)].list;
		return item >= SegmentBegin && item < SegmentEnd ? PanelListId::GeometryPages : PanelListId::Count;
	}
	// 配置与目录使用同一份 ASCII key，按钮下标继续保留目录身份。
	constexpr std::string_view GeometryCategoryKeys[] = {
#define INKEYS_SHAPE_CATEGORY(page, key, resource, label, fallback, preset) key,
#include "Bar.ShapeCategoryCatalog.inc"
#undef INKEYS_SHAPE_CATEGORY
	};
	constexpr std::array<Auxiliary,3> AuxiliaryBits{Auxiliary::Center,Auxiliary::Foci,Auxiliary::Diagonals};
	constexpr int ThicknessBegin = GeometryThicknessBegin, ThicknessCount = GeometryThicknessCount, CloseButton = GeometryCloseButton;
	// 长按固定：0.2s 后出现进度环，再 0.8s 走满（合计 1s，比颜色面板“保持”更短）；移动阈值沿用粗细预览的触摸阈值。
	constexpr auto HoldRingDelay = std::chrono::milliseconds(200), HoldCommitDelay = std::chrono::milliseconds(1000);
	constexpr double HoldMoveSlopDip = 5.0;
	// -1/-2/-3为属性list内部的三枚分隔项，不占用户控件/命中索引；颜色块固定在最左（面板左下角）。
	constexpr std::array<int,13> AttributeItems{ColorButton,-3,StyleBegin,StyleBegin+1,-1,
		PatternBegin,PatternBegin+1,PatternBegin+2,PatternBegin+3,-2,ThicknessBegin,ThicknessBegin+1,ThicknessBegin+2};
	// 分隔项在属性list中的位置（按 -1/-2/-3 的顺序）。
	constexpr std::size_t AttributeDividerMember(std::size_t divider) noexcept
	{
		for (std::size_t index = 0; index < AttributeItems.size(); ++index)
			if (AttributeItems[index] == -static_cast<int>(divider) - 1) return index;
		return 0;
	}
	EraserAttributeRect Intersection(EraserAttributeRect a, EraserAttributeRect b)
	{
		const EraserAttributeRect result{(std::max)(a.left,b.left),(std::max)(a.top,b.top),(std::min)(a.right,b.right),(std::min)(a.bottom,b.bottom)};
		return result.Width() > 0 && result.Height() > 0 ? result : EraserAttributeRect{};
	}
	bool Contains(EraserAttributeRect r, double x, double y)
	{ return r.Width() > 0 && r.Height() > 0 && x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
	D2D1_RECT_F PixelRect(EraserAttributeRect r, double zoom)
	{
		return D2D1::RectF(static_cast<float>(r.left * zoom), static_cast<float>(r.top * zoom),
			static_cast<float>(r.right * zoom), static_cast<float>(r.bottom * zoom));
	}
	RECT IntegerRect(EraserAttributeRect r, double zoom, int padding = 0)
	{
		if (r.Width() <= 0 || r.Height() <= 0) return {};
		return { static_cast<LONG>(floor(r.left * zoom)) - padding,
			static_cast<LONG>(floor(r.top * zoom)) - padding,
			static_cast<LONG>(ceil(r.right * zoom)) + padding,
			static_cast<LONG>(ceil(r.bottom * zoom)) + padding };
	}
	void Place(UiShapeClass& shape, EraserAttributeRect r)
	{
		shape.x.SetDirect(r.left); shape.y.SetDirect(r.top);
		shape.w.SetDirect(r.Width()); shape.h.SetDirect(r.Height());
		shape.UpInh(UiInheritClass(r.left, r.top));
	}
	bool OpenPreset(PresetKind kind) noexcept { return !GetToolCapabilities(kind).fill; }
	bool HasButtonOpacity(const BarButtonClass& button)
	{
		return button.icon.pct.val > 0.000001 || button.name.pct.val > 0.000001 || button.button.pct.val > 0.000001
			|| (button.button.frameLightPct && button.button.frameLightPct->val > 0.000001);
	}
	wstring ItemLabel(int item)
	{
		const auto& t = I18nKey.UI.Bar.GeometryAttributes;
		if (item >= 0 && item < CategoryCount) return ShapeCategoryLabel(item);
		if (item == CircleCenter) return I18n::getWOr(t.CircleCenterLabel, L"圆心绘制");
		if (item == CircleBox) return I18n::getWOr(t.CircleBoundsLabel, L"外接绘制");
		if (item >= SidesBegin && item < AuxBegin) return std::to_wstring(item - SidesBegin + 3);
		if (item >= AuxBegin && item < GeometryTriangleModeBegin) return ShapeAuxiliaryLabel(AuxiliaryBits[item-AuxBegin]);
		if (item >= GeometryTriangleModeBegin && item < GeometryTrapezoidMode) return ShapePlanarConstraintLabel(static_cast<PlanarConstraint>(item-GeometryTriangleModeBegin));
		if (item == GeometryTrapezoidMode) return ShapePlanarConstraintLabel(PlanarConstraint::Isosceles);
		if (item >= SegmentBegin && item < SegmentEnd)
			return I18n::getWOr(std::array<const char*,3>{"UI/Bar/GeometryAttributes/CategoryRegularLabel",
				"UI/Bar/GeometryAttributes/CategorySolidLabel","UI/Bar/GeometryAttributes/CategoryCoordinateFunctionLabel"}[item - SegmentBegin],
				std::array<const wchar_t*,3>{L"常规",L"立体",L"坐标与函数"}[item - SegmentBegin]);
		return {};
	}
	wstring ItemResource(int item)
	{
		if (item >= 0 && item < CategoryCount) return ShapeCategoryCatalog()[item].resource;
		if (item == CircleCenter) return L"barShapeCircleCenter";
		if (item == CircleBox) return L"barShapeCircleBounds";
		if (item >= StyleBegin && item < PatternBegin)
			return std::array<const wchar_t*, 3>{L"barShapeOutline", L"barShapeFill", L"barShapeOutlineFill"}[item - StyleBegin];
		if (item >= PatternBegin && item < ThicknessBegin)
			return std::array<const wchar_t*, 4>{L"barShapeSolid", L"barShapeDashed", L"barShapeDotted", L"barShapeDashDot"}[item - PatternBegin];
		if (item >= AuxBegin && item < GeometryTriangleModeBegin)
			return std::array<const wchar_t*,3>{L"barShapeAuxCenter",L"barShapeAuxFoci",L"barShapeAuxDiagonals"}[item - AuxBegin];
		if (item >= GeometryTriangleModeBegin && item < GeometryTrapezoidMode) return L"barShapeTriangle";
		if (item == GeometryTrapezoidMode) return L"barShapeTrapezoid";
		if (item == CloseButton || item == PaletteClose) return L"barCloseSmall";
		// 预设色块与“自定义”只在选中时显示对勾（同浮条调色层）。
		if (PaletteItem(item)) return L"colorSelect";
		return {};
	}
}

namespace Inkeys::UI::Bar
{
	wstring ShapeAuxiliaryLabel(Auxiliary auxiliary, PresetKind preset)
	{
		const auto& t = I18nKey.UI.Bar.GeometryAttributes;
		if (auxiliary == Auxiliary::Center && preset == PresetKind::Circle) return I18n::getWOr("UI/Bar/GeometryAttributes/AuxCircleCenterLabel",L"圆心");
		if (auxiliary == Auxiliary::Center) return I18n::getWOr(t.AuxCenterLabel, L"中心");
		if (auxiliary == Auxiliary::Foci) return I18n::getWOr(t.AuxFociLabel, L"焦点");
		if (auxiliary == Auxiliary::Diagonals) return I18n::getWOr(t.AuxDiagonalsLabel, L"对角线");
		return {};
	}
	wstring ShapePlanarConstraintLabel(PlanarConstraint constraint)
	{
		const auto& t = I18nKey.UI.Bar.GeometryAttributes;
		if (constraint == PlanarConstraint::Isosceles) return I18n::getWOr(t.ConstraintIsoscelesLabel, L"等腰");
		if (constraint == PlanarConstraint::Equilateral) return I18n::getWOr(t.ConstraintEquilateralLabel, L"等边");
		return I18n::getWOr(t.ConstraintFreeLabel, L"自由");
	}
	const std::array<ShapeCategoryDescriptor, GeometryCategoryCount>& ShapeCategoryCatalog()
	{
		const auto& t = I18nKey.UI.Bar.GeometryAttributes;
		static const std::array<ShapeCategoryDescriptor, GeometryCategoryCount> catalog{{
#define INKEYS_SHAPE_CATEGORY(page, key, resource, label, fallback, preset) {L##key, resource, label, fallback, preset, ShapeToolbarCategory::page},
#include "Bar.ShapeCategoryCatalog.inc"
#undef INKEYS_SHAPE_CATEGORY
		}};
		return catalog;
	}
	wstring ShapeCategoryLabel(size_t index)
	{
		const auto& catalog = ShapeCategoryCatalog();
		return index < catalog.size() ? I18n::getWOr(catalog[index].labelKey, catalog[index].fallbackLabel) : wstring{};
	}
	wstring ShapeToolIconResource(const ToolSpec& tool, std::optional<unsigned> carouselSides)
	{
		switch (tool.preset)
		{
		case PresetKind::Line: return L"barShapeStraightLine";
		case PresetKind::Arrow: return L"barShapeArrow";
		case PresetKind::Rectangle: return L"barShapeRectangle";
		case PresetKind::RoundedRectangle: return L"barShapeRoundedRectangle";
		case PresetKind::Circle: return tool.creationMode == CreationMode::Drag ? L"barShapeCircleBounds" : L"barShapeCircleCenter";
		case PresetKind::Ellipse: return L"barShapeEllipse";
		case PresetKind::Triangle: return L"barShapeTriangle";
		case PresetKind::Parallelogram: return L"barShapeParallelogram";
		case PresetKind::Rhombus: return L"barShapeRhombus";
		case PresetKind::Trapezoid: return L"barShapeTrapezoid";
		case PresetKind::RegularPolygon:
			return L"barShapePolygon" + std::to_wstring((std::clamp)(carouselSides.value_or(tool.sides), kMinRegularSides, kMaxRegularSides));
		default:
			for (const auto& category : ShapeCategoryCatalog()) if (category.preset == tool.preset) return category.resource;
			return L"barGeometry";
		}
	}
	wstring ShapeToolLabel(PresetKind preset)
	{
		const auto& t = I18nKey.UI.Bar.GeometryAttributes;
		switch (preset)
		{
		case PresetKind::Line: return I18n::getWOr(t.StraightLineLabel, L"直线");
		case PresetKind::Arrow: return I18n::getWOr(t.ArrowLabel, L"箭头");
		case PresetKind::Rectangle: return I18n::getWOr(t.RectangleLabel, L"矩形");
		case PresetKind::RoundedRectangle: return I18n::getWOr(t.RoundedRectangleLabel, L"圆角矩形");
		case PresetKind::Circle: return I18n::getWOr(t.CircleLabel, L"圆");
		case PresetKind::Ellipse: return I18n::getWOr(t.EllipseLabel, L"椭圆");
		case PresetKind::Triangle: return I18n::getWOr(t.TriangleLabel, L"三角形");
		case PresetKind::Parallelogram: return I18n::getWOr(t.ParallelogramLabel, L"平行四边形");
		case PresetKind::Rhombus: return I18n::getWOr(t.RhombusLabel, L"菱形");
		case PresetKind::Trapezoid: return I18n::getWOr(t.TrapezoidLabel, L"梯形");
		case PresetKind::RegularPolygon: return I18n::getWOr(t.RegularPolygonLabel, L"正多边形");
		default:
			for (size_t i = 0; i < ShapeCategoryCatalog().size(); ++i) if (ShapeCategoryCatalog()[i].preset == preset) return ShapeCategoryLabel(i);
			return {};
		}
	}
}

void GeometryAttributeVisuals::Initialize()
{
	if (initialized_) return;
	panel_.BindFrame(surface_);
	surface_.Initialization(0, 0, 0, 0, BarMainBarCornerRadiusDip, BarMainBarCornerRadiusDip,
		ButtonFrameThicknessDip, GetThemeColor(ThemeColorEnum::Surface), GetThemeColor(ThemeColorEnum::SurfaceFrame));
	surface_.enable.Initialization(true); surface_.pct.SetDirect(BarDrawAttributeSurfaceOpacity);
	surface_.framePct.emplace(BarMainBarFrameOpacity); surface_.frameLightPct.emplace(BarMainBarFrameOpacity);
	surface_.frameRendering = UiFrameRenderingEnum::PointLight;
	surface_.frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
	for (int i = 0; i < static_cast<int>(buttons_.size()); ++i)
	{
		buttons_[i] = std::make_shared<BarButtonClass>();
		auto& b = *buttons_[i]; b.hide = false; b.size = i < CategoryCount ? ButtonSizeEnum::twoTwo : ButtonSizeEnum::oneOne;
		b.button.Initialization(0, 0, 0, 0, ButtonCornerRadiusDip, ButtonCornerRadiusDip,
			ButtonFrameThicknessDip, GetThemeColor(ThemeColorEnum::PressedFill), GetThemeColor(ThemeColorEnum::SurfaceFrame));
		b.button.enable.Initialization(true); b.button.pct.SetDirect(0);
		b.button.framePct.emplace(0); b.button.frameLightPct.emplace(0);
		b.button.frameRendering = UiFrameRenderingEnum::PointLight; b.button.framePrimaryLightEnabled = false;
		b.button.frameLightColor = UiFrameLightColorEnum::Frame;
		b.button.frameCursorLightIntensityScale = PaletteItem(static_cast<int>(i)) ? 0.50 : ButtonCursorLightIntensity;
		b.name.Initialization(0, 0, 70, 25, ItemLabel(i), ButtonTwoTwoLabelFontSizeDip, GetThemeColor(ThemeColorEnum::TextPrimary));
		b.name.enable.Initialization(true); b.name.pct.SetDirect(1);
		b.icon.Initialization(0, 0, GetThemeColor(ThemeColorEnum::TextPrimary), GetThemeColor(ThemeColorEnum::TextPrimary));
		const auto resource = ItemResource(i);
		b.icon.enable.Initialization(!resource.empty()); b.icon.pct.SetDirect(1);
		if (!resource.empty()) b.icon.InitializationFromResource(L"UI", resource);
		resourceTargets_[i] = resource; labelTargets_[i] = ItemLabel(i);
		b.icon.SetWH(i < CategoryCount ? 28 : 20, i < CategoryCount ? 28 : 20);
		b.icon.w.SetDirect(b.icon.w.tar); b.icon.h.SetDirect(b.icon.h.tar);
		// 可选择的图形类别挂大头针角标，显隐由固定状态驱动。
		if (i < CategoryCount && ShapeCategoryCatalog()[i].preset) { b.badge.emplace(); InitializeButtonBadge(*b.badge); }
	}
	// 图形自己持有类别list，使用独立六列策略与共享标准按钮；固定成员只打包一次。
	categoryList_.Replace(std::vector<std::shared_ptr<BarButtonClass>>(buttons_.begin(), buttons_.begin() + CategoryCount));
	// 分类目标首次打开时由当前工具决定，退场按钮不参与下一分类装箱。
	for (auto& d : dividers_)
	{
		d.Initialization(0, 0, 1, 1, BarUiDividerRadius, BarUiDividerRadius, ButtonFrameThicknessDip,
			GetThemeColor(ThemeColorEnum::SurfaceFrame), GetThemeColor(ThemeColorEnum::SurfaceFrame));
		d.enable.Initialization(true); d.pct.SetDirect(0.30); d.framePct.emplace(0); d.frameLightPct.emplace(1);
		d.frameRendering = UiFrameRenderingEnum::PointLight; d.framePrimaryLightEnabled = false;
		d.frameCursorLightIntensityScale = BarUiDividerCursorLightIntensity;
	}
	std::vector<std::shared_ptr<BarButtonClass>> attributes; attributes.reserve(AttributeItems.size());
	for (const int item : AttributeItems)
	{
		if (item >= 0) { attributes.push_back(buttons_[item]); continue; }
		auto& divider = attributeDividers_[-item - 1]; divider = std::make_shared<BarButtonClass>();
		divider->preset = BarButtonPresetEnum::Divider; divider->size = ButtonSizeEnum::oneTwo; divider->hide = false;
		divider->button.Initialization(0, 0, 1, ButtonOneSideDip - 4, BarUiDividerRadius, BarUiDividerRadius,
			ButtonFrameThicknessDip, GetThemeColor(ThemeColorEnum::SurfaceFrame), GetThemeColor(ThemeColorEnum::SurfaceFrame));
		divider->button.enable.Initialization(true); divider->button.pct.SetDirect(0.30);
		divider->button.framePct.emplace(0); divider->button.frameLightPct.emplace(1);
		divider->button.frameRendering = UiFrameRenderingEnum::PointLight; divider->button.framePrimaryLightEnabled = false;
		divider->button.frameCursorLightIntensityScale = BarUiDividerCursorLightIntensity;
		divider->icon.enable.Initialization(false); divider->name.enable.Initialization(false);
		attributes.push_back(divider);
	}
	// 下方属性有自己的单行list；分隔项与按钮一同参与显隐打包，退出载荷由共享透明度保留。
	attributeList_.Replace(std::move(attributes));
	attributeLayout_ = ResolveBarButtonListLayout(attributeList_.Snapshot(), BarButtonListLayoutKind::SingleRow);
	attributeMaxWidth_ = attributeLayout_.width;
	for (auto* part : {&scrollRail_, &scrollThumb_})
	{
		part->Initialization(0, 0, 1, 1, 3, 3, 0, GetThemeColor(ThemeColorEnum::TextPrimary), GetThemeColor(ThemeColorEnum::TextPrimary));
		part->enable.Initialization(true); part->pct.SetDirect(part == &scrollRail_ ? 0.08 : 0.35);
	}
	auxiliaryHintSurface_.Initialization(0, 0, 0, 0, ButtonCornerRadiusDip, ButtonCornerRadiusDip,
		ButtonFrameThicknessDip, GetThemeColor(ThemeColorEnum::Surface), GetThemeColor(ThemeColorEnum::SurfaceFrame));
	auxiliaryHintSurface_.enable.Initialization(true); auxiliaryHintSurface_.pct.SetDirect(BarDrawAttributeSurfaceOpacity);
	auxiliaryHint_.Initialization(0, 0, 0, 0, L"", 12, GetThemeColor(ThemeColorEnum::TextPrimary));
	auxiliaryHint_.enable.Initialization(true); auxiliaryHint_.pct.SetDirect(1);
	// 调色层底板沿用属性窗材质（圆角 8，同浮条调色层）；“自定义”色轮与浮条同一资源。
	paletteSurface_.Initialization(0, 0, 0, 0, 8, 8, ButtonFrameThicknessDip,
		GetThemeColor(ThemeColorEnum::Surface), GetThemeColor(ThemeColorEnum::SurfaceFrame));
	paletteSurface_.enable.Initialization(true); paletteSurface_.pct.SetDirect(BarDrawAttributeSurfaceOpacity);
	paletteSurface_.framePct.emplace(BarMainBarFrameOpacity); paletteSurface_.frameLightPct.emplace(BarMainBarFrameOpacity);
	paletteSurface_.frameRendering = UiFrameRenderingEnum::PointLight;
	paletteSurface_.frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
	colorWheel_.Initialization(0, 0);
	colorWheel_.InitializationFromResource(L"PNG", L"colorCustom");
	colorWheel_.SetWH(PaletteSwatchSide, PaletteSwatchSide);
	colorWheel_.w.SetDirect(PaletteSwatchSide); colorWheel_.h.SetDirect(PaletteSwatchSide);
	colorWheel_.enable.Initialization(true); colorWheel_.pct.SetDirect(1);
	initialized_ = true;
}

void BarGeometryAttributePanel::UpdateCarousel(bool enabled, std::chrono::steady_clock::time_point now)
{
	bool wake = false;
	{
		std::lock_guard lock(carouselMutex_);
		carouselEnabled_ = enabled;
		if (!enabled)
		{
			wake = carouselArmed_; carouselArmed_ = carouselWakeRequested_ = false; carouselDeadline_ = {};
		}
		else if (!carouselArmed_)
		{
			carouselDeadline_ = now + GeometryCarouselInterval;
			carouselArmed_ = true; carouselWakeRequested_ = false; wake = true;
		}
	}
	if (wake) WakeInteractionWorker();
}
void BarGeometryAttributePanel::StopCarousel() noexcept { UpdateCarousel(false, {}); }
std::chrono::steady_clock::time_point BarGeometryAttributePanel::ConsumeCarouselWake(
	std::chrono::steady_clock::time_point now, bool& due)
{
	std::lock_guard lock(carouselMutex_); due = false;
	if (!carouselEnabled_ || !carouselArmed_ || carouselWakeRequested_) return UiNoDeadline;
	if (now < carouselDeadline_) return carouselDeadline_;
	// 输入 owner 只请求一帧，图标与下个期限仍由 render owner 推进。
	carouselWakeRequested_ = true; due = true; return UiNoDeadline;
}
bool BarGeometryAttributePanel::CancelHold()
{
	std::lock_guard lock(holdMutex_);
	// 已提交的长按保持消费标记，随后的 Up 不能再触发短按。
	if (holdItem_ < 0 || holdCommitted_) return false;
	holdItem_ = -1; holdRingWake_ = false; return true;
}
std::chrono::steady_clock::time_point BarGeometryAttributePanel::ConsumeHoldWake(
	BarUISetClass& owner, std::chrono::steady_clock::time_point now)
{
	int item = -1;
	bool requestRing = false;
	auto next = UiNoDeadline;
	{
		std::lock_guard lock(holdMutex_);
		if (holdItem_ < 0 || holdCommitted_) return UiNoDeadline;
		const auto sample = holdProgress_.Sample(now);
		if (!sample.visible) return sample.nextWake.value_or(UiNoDeadline);
		if (!sample.due)
		{
			// 只唤醒一次，之后由 render owner 连续推进进度环。
			requestRing = !holdRingWake_; holdRingWake_ = true; next = sample.nextWake.value_or(UiNoDeadline);
		}
		else { holdCommitted_ = true; item = holdItem_; }
	}
	if (item < 0) { if (requestRing) owner.UpdateRendering(false); return next; }
	if (!owner.CanExecuteInputAction("geometry-hold")) return UiNoDeadline;
	const auto preset = ShapeCategoryCatalog()[item].preset;
	bool activated = false;
	{
		// 与成功帧发布、列表提交互斥，校验后到固定动作之间不能换序。
		std::scoped_lock lock(presentationMutex_, owner.barButtonSet.layoutCommitMutex);
		std::lock_guard holdLock(holdMutex_);
		if (holdItem_ != item || !holdCommitted_) return UiNoDeadline;
		if (!PressOrderIsCurrent(owner.barButtonSet, item)) pressCancelled_ = true;
		if (!pressCancelled_ && preset && owner.barState.geometryAttribute
			&& ShapeCategoryCatalog()[item].category == presented_.category
			&& categoryRequest_ == static_cast<int>(presented_.category))
		{
			activated = true;
			// 保留按下时 revision 守卫；直线重复长按无状态差异，但仍推进一次 revision。
			const bool current = StateModeTransitionRevision() == pressRevision_;
			const bool changed = ToggleShapeToolPinIfRevision(*preset, pressRevision_);
			// 仅被接受时进度环定格满格；被拒则按退出时序淡出。
			holdAccepted_ = changed || (current && StateModeTransitionRevision() == pressRevision_ + 1);
		}
	}
	// 长按固定成功即动作执行，锁外激活反馈；固定是否被接受不影响反馈。
	if (activated) Inkeys::UI::UI3::NotifyActivation();
	owner.UpdateRendering();
	return UiNoDeadline;
}

namespace
{
	struct GeometryRowMetrics
	{
		bool circle, polygon, triangle, rightSolid, trapezoid, hasAuxiliary, parameterDivider, showStyle, showStroke;
		Auxiliary supportedAuxiliary;
		int sidesCount;
		double gap, headerHeight, fixedHeight, targetWidth, parameterHeight;
		double fixedConstructionWidth, separationWidth, auxiliaryWidth, constraintWidth;
	};

	// 设置预览：三个页签中最大的分类网格尺寸（宽、高），使切换页签时面板尺寸不变。
	std::pair<double, double> GeometryPreviewGridSize(const GeometryAttributeVisualInput& input)
	{
		static const auto cell = []
		{
			auto transparent = std::make_shared<BarButtonClass>();
			transparent->hide = false;
			return transparent;
		}();
		double width = 0, height = 0;
		for (const auto& page : GeometryPages)
		{
			const auto count = input.order ? (*input.order)[page.list].size() : DefaultList(page.list).size();
			const auto grid = ResolveBarButtonListLayout(std::vector(count, cell), BarButtonListLayoutKind::GeometryGrid, {}, input.sizeMode);
			width = (std::max)(width, grid.width);
			height = (std::max)(height, grid.height);
		}
		return {width, height};
	}

	std::wstring GeometryConstraintLabel(int item, const ToolSpec& tool, bool rightSolid)
	{
		if(item>=AuxBegin && item<GeometryTriangleModeBegin) return ShapeAuxiliaryLabel(AuxiliaryBits[item-AuxBegin],tool.preset);
		return item == GeometryTrapezoidMode && rightSolid ? I18n::getWOr(tool.preset == PresetKind::Prism ? "UI/Bar/GeometryAttributes/RightPrismLabel" : "UI/Bar/GeometryAttributes/RightPyramidLabel", tool.preset == PresetKind::Prism ? L"正棱柱" : L"正棱锥") : ItemLabel(item);
	}

	GeometryRowMetrics ResolveGeometryRows(const GeometryAttributeVisualInput& input,
		const BarButtonListLayout& categoryGrid, double attributeMaxWidth,
		const std::array<double, 10>& optionTextWidths, UIRendering& renderer)
	{
		const auto& tool = input.tool;
		// 设置预览不显示参数行与样式行（两者同时隐藏只出现在预览中）。
		const bool preview = input.editorPreview;
		const bool toolInCategory = input.toolInCategory && !preview;
		const bool showStyle = !preview && !OpenPreset(tool.preset);
		const bool showStroke = !preview && (!showStyle || input.fillMode != draw3::shapes::FillMode::Fill);
		const auto supportedAuxiliary = SupportedAuxiliary(tool.preset);
		const bool circle = toolInCategory && tool.preset == PresetKind::Circle, polygon = toolInCategory && GetToolCapabilities(tool.preset).regularSides;
		const bool triangle = toolInCategory && tool.preset == PresetKind::Triangle, rightSolid = toolInCategory && (tool.preset == PresetKind::Prism || tool.preset == PresetKind::Pyramid), trapezoid = toolInCategory && (tool.preset == PresetKind::Trapezoid || rightSolid);
		const bool hasAuxiliary = toolInCategory && showStroke && supportedAuxiliary != Auxiliary::None;
		double auxiliaryWidth = 0;
		unsigned auxiliaryCount = 0;
		for (int i = 0; i < 3; ++i) if ((supportedAuxiliary & AuxiliaryBits[i]) != Auxiliary::None)
		{
			if (hasAuxiliary)
			{
				auxiliaryWidth += optionTextWidths[i] + 44 + (auxiliaryCount ? ButtonGapDip : 0);
				++auxiliaryCount;
			}
		}
		const double g = ButtonGapDip;
		double constraintWidth = 0;
		auto measureConstraint = [&](int item)
		{
			// 0–2辅助，3–5分类分段，6–9约束，测字缓存不能交叉覆盖。
			const int index = item-GeometryTriangleModeBegin+6;
			return optionTextWidths[index]+44;
		};
		if (triangle) for (int item = GeometryTriangleModeBegin; item < GeometryTrapezoidMode; ++item)
			constraintWidth += measureConstraint(item)+(item == GeometryTriangleModeBegin ? 0 : g);
		else if (trapezoid) constraintWidth = measureConstraint(GeometryTrapezoidMode);
		// 固定属性/参数保持原尺寸；有限空间只收缩类别视口，先比较主栏两侧真实可用高度。
		// 与主栏的间隙随界面尺寸（大 10 / 小 5），与其他属性窗一致。
		const double buttonSide = ButtonOneSideDip, gap = ResolveBarSizeMetrics(input.sizeMode).attachedGap;
		const bool hasConstraint = triangle || trapezoid;
		const bool parameterDivider = hasAuxiliary && (circle || polygon || hasConstraint);
		const double separationWidth = parameterDivider ? 1 + g * 2 : 0;
		const int sidesCount = rightSolid ? 6 : GeometrySidesCount;
		const double circleMinWidth = circle ? 2*(44+(std::max)(renderer.MeasureText(ItemLabel(CircleCenter),12).width,renderer.MeasureText(ItemLabel(CircleBox),12).width))+g : 0;
		const double fixedConstructionWidth = circle ? circleMinWidth : polygon ? buttonSide * sidesCount + g * (sidesCount-1) + (rightSolid ? constraintWidth + g : 0) : constraintWidth;
		const double parameterWidth = circle || polygon || hasConstraint || hasAuxiliary ? fixedConstructionWidth + auxiliaryWidth + separationWidth + g * 2 : 0;
		const double gridWidth = preview ? GeometryPreviewGridSize(input).first : categoryGrid.width;
		const double targetWidth = (std::max)({gridWidth + g * 2, attributeMaxWidth, parameterWidth});
		const double parameterHeight = circle || polygon || hasConstraint || hasAuxiliary ? buttonSide + g * 2 + 1 : 0;
		const double headerHeight = buttonSide + g;
		// 预览无样式行：网格下只留一个间隙。
		const double fixedHeight = preview ? headerHeight + g * 2 : headerHeight + g * 4 + 1 + buttonSide;
		return {circle, polygon, triangle, rightSolid, trapezoid, hasAuxiliary, parameterDivider, showStyle, showStroke,
			supportedAuxiliary, sidesCount, gap, headerHeight, fixedHeight, targetWidth, parameterHeight,
			fixedConstructionWidth, separationWidth, auxiliaryWidth, constraintWidth};
	}

	EraserAttributeRect PositionGeometryPanel(const GeometryAttributeVisualInput& input, bool below, double width, double height)
	{
		const double gap = ResolveBarSizeMetrics(input.sizeMode).attachedGap;
		double left = EraserRectCenterX(input.anchor) - width / 2;
		if (!input.centered)
		{
			const double mainHalf = ResolveBarSizeMetrics(input.sizeMode).mainButtonSide / 2;
			left = ClampBarAttributePanelLeft(left, width, input.rootX - mainHalf, input.rootX + mainHalf, input.mainSide);
		}
		const double top = below ? input.main.bottom + gap : input.main.top - height - gap;
		if (width <= input.work.Width()) left = (std::clamp)(left, input.work.left, input.work.right - width);
		return {left, top, left + width, top + height};
	}

	int GeometryPadding(double scale, double zoom)
	{
		return static_cast<int>(ceil((ButtonFrameThicknessDip * scale + RenderingAttribute::pointLightDiffuseExtraWidth) * zoom))
			+ RenderingAttribute::dirtyAntialiasPadding;
	}

	bool GeometryPanelBelow(const GeometryAttributeVisualInput& input, double fullHeight)
	{
		const double gap = ResolveBarSizeMetrics(input.sizeMode).attachedGap;
		const auto& main = input.main;
		const auto& work = input.work;
		const double aboveSpace = (std::max)(0.0, (std::min)(main.top - gap, work.bottom) - work.top);
		const double belowSpace = (std::max)(0.0, work.bottom - (std::max)(main.bottom + gap, work.top));
		bool below = input.below;
		if (!input.lockSide && fullHeight > (below ? belowSpace : aboveSpace) && (below ? aboveSpace : belowSpace) > (below ? belowSpace : aboveSpace)) below = !below;
		return below;
	}

	constexpr double GeometryCompactWidth = 60;

	UiRectD GeometryAttributeSlot(UiRectD panel, double offset)
	{
		const double x = panel.left + offset - ButtonOneSideDip / 2;
		const double y = panel.bottom - ButtonGapDip - ButtonOneSideDip;
		return {x, y, x + ButtonOneSideDip, y + ButtonOneSideDip};
	}

	UiRectD GeometryPaletteRect(UiRectD color)
	{
		const double left = EraserRectCenterX(color) - PaletteWidth / 2;
		const double bottom = color.top - ButtonGapDip;
		return {left, bottom - PaletteHeight, left + PaletteWidth, bottom};
	}

	UiRectD GeometryHull(UiRectD a, UiRectD b)
	{
		return {(std::min)(a.left, b.left), (std::min)(a.top, b.top),
			(std::max)(a.right, b.right), (std::max)(a.bottom, b.bottom)};
	}

	// 固定布局时，合成后的各边可写成 a + b·父倍率 + c·父倍率·子倍率。
	// 等宽或等高的分界线上倍率乘积固定，极值只在分界与进度区间四边的交点或超限角点。
	UiRectD OversizedPaletteBounds(UiRectD rect, UiSurfacePose start, UiSurfacePose end,
		UiSurfacePose childStart, UiSurfacePose childEnd, double limit)
	{
		const auto a = UiComposeSurfacePose(start, childStart), b = UiComposeSurfacePose(start, childEnd);
		const auto c = UiComposeSurfacePose(end, childStart), d = UiComposeSurfacePose(end, childEnd);
		auto bounds = d.Apply(rect);
		const auto edge = [&](UiSurfacePose from, UiSurfacePose to)
		{
			if (to.scale < limit) return;
			if (from.scale < limit)
			{
				const double t = (limit - from.scale) / (to.scale - from.scale);
				from = {limit, std::lerp(from.x, to.x, t), std::lerp(from.y, to.y, t)};
			}
			bounds = GeometryHull(bounds, from.Apply(rect));
		};
		edge(a, b); edge(a, c); edge(b, d); edge(c, d);
		return bounds;
	}

	// 合成后的调色层按轴贴边。尺寸跨过工作区时，过大的一段不夹取，等大时覆盖整轴。
	UiRectD FitGeometryPalette(UiRectD raw, UiRectD work, double minScale, double maxScale)
	{
		const auto fit = [](double& low, double& high, double first, double last, double smallest, double largest)
		{
			constexpr double epsilon = 1e-6; // 与 UiFitSurfacePose 的超宽判断一致。
			if (smallest > last - first + epsilon) return;
			if (largest > last - first + epsilon)
			{
				low = (std::min)(low, first - epsilon);
				high = (std::max)(high, last + epsilon);
				return;
			}
			low = (std::clamp)(low, first, (std::max)(first, last - largest));
			high = (std::clamp)(high, first + largest, (std::max)(first + largest, last));
			// 贴边后再次应用缩放和平移时可能跨过整数像素，保留浮点尾差。
			if (low == first) low -= epsilon;
			if (high >= last) high += epsilon;
		};
		fit(raw.left, raw.right, work.left, work.right, PaletteWidth * minScale, PaletteWidth * maxScale);
		fit(raw.top, raw.bottom, work.top, work.bottom, PaletteHeight * minScale, PaletteHeight * maxScale);
		return raw;
	}

	RECT GeometryEnvelope(const GeometryAttributeVisualInput& input, bool below, UiScalarRange widths,
		UiScalarRange heights, UiScalarRange progress, UiScalarRange colorX, const std::optional<UiScalarRange>& palette)
	{
		RECT bounds{};
		UiRectD paletteBounds{};
		double minScale = 0, maxScale = 0, paddingScale = 0;
		const auto addLayout = [&](double narrow, double wide, double height)
		{
			const auto panel = PositionGeometryPanel(input, below, wide, height);
			// 同一限位分支内，窄面板始终落在宽面板内，中心最多偏移宽差的一半。
			// 宽度同时影响紧凑倍率，分开取两端以覆盖布局和开合错峰。
			const double delta = wide - narrow;
			const auto addScale = [&](double compact)
			{
				const auto pose = [&](double p) { return UiResolveSurfacePose(panel, input.anchor, p, compact); };
				const auto start = pose(progress.minimum), end = pose(progress.maximum);
				const double drift = delta * (std::max)(std::abs(progress.minimum - start.scale),
					std::abs(progress.maximum - end.scale)) / 2;
				// x' = (1-p)·锚点 + (p-scale)·面板中心 + scale·x。
				auto shell = UiSurfaceEnvelope(panel, input.anchor, compact, progress);
				if (start.scale == .001) shell = GeometryHull(shell, start.Apply(panel));
				shell.left -= drift; shell.right += drift;
				const int padding = GeometryPadding(end.scale, input.zoom);
				RenderingAttribute::UnionRectInPlace(bounds, IntegerRect(shell, input.zoom, padding));
				if (!palette) return;

				// 色块在属性行最左。先取调色层本地包络，再分别套用父级两端，等价于父子进度四角组合。
				const auto color = GeometryAttributeSlot(panel, colorX.minimum);
				const auto rect = GeometryPaletteRect(color);
				auto local = UiSurfaceEnvelope(rect, color, GeometryCompactWidth, *palette);
				const auto childStart = UiResolveSurfacePose(rect, color, palette->minimum, GeometryCompactWidth);
				const auto childEnd = UiResolveSurfacePose(rect, color, palette->maximum, GeometryCompactWidth);
				if (childStart.scale == .001) local = GeometryHull(local, childStart.Apply(rect));
				local.right += colorX.maximum - colorX.minimum + delta;
				auto world = GeometryHull(start.Apply(local), end.Apply(local));
				if (start.scale == .001)
				{
					const double c = pose(0).scale;
					if (c < 1) world = GeometryHull(world, pose((.001 - c) / (1 - c)).Apply(local));
				}
				world.left -= drift; world.right += drift;
				const double smallest = start.scale * childStart.scale;
				const double largest = end.scale * childEnd.scale;
				// 只保留超限姿态的原始越界部分。布局变化或触及倍率下限时仍沿用保守包络。
				if (widths.minimum == widths.maximum && heights.minimum == heights.maximum
					&& colorX.minimum == colorX.maximum && start.scale > .001 && childStart.scale > .001)
				{
					const double xLimit = input.work.Width() / PaletteWidth, yLimit = input.work.Height() / PaletteHeight;
					if (smallest <= xLimit && largest > xLimit)
					{
						const auto excess = OversizedPaletteBounds(rect, start, end, childStart, childEnd, xLimit);
						world.left = excess.left; world.right = excess.right;
					}
					if (smallest <= yLimit && largest > yLimit)
					{
						const auto excess = OversizedPaletteBounds(rect, start, end, childStart, childEnd, yLimit);
						world.top = excess.top; world.bottom = excess.bottom;
					}
				}
				paletteBounds = maxScale > 0 ? GeometryHull(paletteBounds, world) : world;
				minScale = maxScale > 0 ? (std::min)(minScale, smallest) : smallest;
				maxScale = (std::max)(maxScale, largest);
				paddingScale = (std::max)(paddingScale, end.scale);
			};
			addScale(GeometryCompactWidth);
			if (delta > 0) addScale(GeometryCompactWidth * wide / narrow);
		};
		const auto addHeight = [&](double height)
		{
			// 面板过宽时不再夹取，跨越阈值要同时覆盖贴边与未夹取两支。
			const double workWidth = input.work.Width();
			if (widths.minimum <= workWidth && widths.maximum > workWidth)
			{
				addLayout(widths.minimum, workWidth, height);
				addLayout(workWidth, widths.maximum, height);
			}
			else addLayout(widths.minimum, widths.maximum, height);
		};
		addHeight(heights.minimum);
		if (heights.maximum != heights.minimum) addHeight(heights.maximum);
		if (palette)
		{
			const auto fitted = FitGeometryPalette(paletteBounds, input.work, minScale, maxScale);
			RenderingAttribute::UnionRectInPlace(bounds, IntegerRect(fitted, input.zoom, GeometryPadding(paddingScale, input.zoom)));
		}
		return bounds;
	}

	struct GeometryGridCell
	{
		double x = 0, y = 0, width = 0, height = 0;
	};

	struct GeometryAttributeLayout
	{
		std::array<EraserAttributeRect, GeometryControlCount> slots{};
		std::array<EraserAttributeRect, 3> lines{};
		EraserAttributeRect panel, categoryClip, categoryPaintClip, parameterClip, scrollTrack, scrollThumb;
		double attributeTop = 0, parameterOpacity = 0;
		// 调色层（未施加面板姿态）：属性行上方、左缘对齐面板内缘。
		EraserAttributeRect palette;
	};

	// 中间帧和静态目标使用同一套排列公式；输入为已采样的动画位置和测字结果。
	GeometryAttributeLayout ResolveGeometryAttributeLayout(EraserAttributeRect panel, const GeometryRowMetrics& rows,
		double width, double viewport, double scrollMaximum, double offset, double contentHeight, const EraserSurfacePose& pose,
		const std::array<GeometryGridCell, GeometryCategoryCount>& grid,
		const std::array<EraserAttributeRect, GeometryCategoryCount>& categoryAnchors,
		const std::array<EraserAttributeRect, GeometryStyleBegin - GeometryCircleCenter>& parameterAnchors,
		const std::array<UiValueClass, GeometrySegmentCount>& tabSlots, const std::array<UiValueClass, AttributeItems.size()>& attributeSlots,
		const std::array<double, 10>& optionTextWidths, const PanelLayoutValues* order)
	{
		GeometryAttributeLayout result;
		auto& [slots, lines, posedPanel, categoryClip, categoryPaintClip, parameterClip, scrollTrack, scrollThumb, attributeTop, parameterOpacity, palette] = result;
		const auto& [circle, polygon, triangle, rightSolid, trapezoid, hasAuxiliary, parameterDivider, showStyle, showStroke,
			supportedAuxiliary, sidesCount, gap, headerHeight, fixedHeight, targetWidth, parameterHeight,
			fixedConstructionWidth, separationWidth, auxiliaryWidth, constraintWidth] = rows;
		const double g = ButtonGapDip, buttonSide = ButtonOneSideDip;
		const double left = panel.left, top = panel.top;
		const double baseHeight = viewport + fixedHeight;
		posedPanel = pose.Apply(panel);
		const double gridTop = top + g + headerHeight;
		categoryClip = pose.Apply({left+g,gridTop,left+width-g,gridTop+viewport});
		categoryPaintClip = pose.Apply({left,gridTop-g,left+width,gridTop+viewport+g});
		if (scrollMaximum > 0.000001)
		{
			const EraserAttributeRect track{left+width-g-buttonSide,gridTop,left+width-g,gridTop+viewport};
			const double thumbHeight = (std::min)(track.Height(),(std::max)(24.0,track.Height()*viewport/contentHeight));
			const double thumbTop = track.top + (track.Height()-thumbHeight)*offset/scrollMaximum;
			scrollTrack = pose.Apply(track);
			scrollThumb = pose.Apply({EraserRectCenterX(track)-3,thumbTop,EraserRectCenterX(track)+3,thumbTop+thumbHeight});
		}
		// 网格按目录身份取样，退场项保留上次真实锚点。
		const double gridLeft = left + g;
		for (std::size_t i = 0; i < grid.size(); ++i)
		{
			const auto& cell = grid[i];
			if (cell.width <= 0) { slots[i] = categoryAnchors[i]; continue; }
			const double x = gridLeft + cell.x - cell.width / 2, y = gridTop + cell.y - cell.height / 2 - offset;
			slots[i] = {x, y, x + cell.width, y + cell.height};
		}
		// 顶栏（类别分段 + 关闭）始终铺满面板内宽，不随本类图形数量收窄。
		const double headerRight = left + width - g;
		slots[CloseButton] = {headerRight - buttonSide, top + g, headerRight, top + g + buttonSide};
		const double segmentWidth = (width - g * 2 - buttonSide - g * 4) / GeometrySegmentCount;
		for (int tab = 0; tab < GeometrySegmentCount; ++tab)
		{
			const double x = left + g + tabSlots[tab].val * (segmentWidth + g);
			slots[SegmentBegin + tab] = {x, top + g, x + segmentWidth, top + g + buttonSide};
		}
		double y = gridTop + viewport + g;
		// 参数行与样式行都不显示（仅设置预览）时，网格下方没有分割线。
		if (showStyle || showStroke) lines[0] = {left + g, y, left + width - g, y + 1};
		y += 1 + g;
		const double parameterTop = y;
		// 参数退出时保留真实矩形，避免构造方式变少后生成负宽或零坐标退场。
		for (int i = CircleCenter; i < StyleBegin; ++i) slots[i] = parameterAnchors[i-CircleCenter];
		const double constructionWidth = circle ? width - g * 2 - auxiliaryWidth - separationWidth : fixedConstructionWidth;
		const double parameterLeft = left + (width - constructionWidth - auxiliaryWidth - separationWidth) / 2;
		const double circleWidth = (constructionWidth-g) / 2;
		if (circle) for (int i = 0; i < 2; ++i) slots[CircleCenter+i] = {parameterLeft+i*(circleWidth+g),y,
			parameterLeft+i*(circleWidth+g)+circleWidth,y+buttonSide};
		if (polygon) for (int i = 0; i < sidesCount; ++i) { const double x = parameterLeft + (rightSolid ? constraintWidth + g : 0) + i*(buttonSide+g); slots[SidesBegin+i] = {x,y,x+buttonSide,y+buttonSide}; }
		double constraintLeft = parameterLeft;
		for (int item = GeometryTriangleModeBegin; item <= GeometryTrapezoidMode; ++item) if ((triangle && item < GeometryTrapezoidMode) || (trapezoid && item == GeometryTrapezoidMode))
		{
			const double itemWidth = optionTextWidths[item-GeometryTriangleModeBegin+6]+44;
			slots[item] = {constraintLeft,y,constraintLeft+itemWidth,y+buttonSide}; constraintLeft += itemWidth+g;
		}
		if (parameterDivider) lines[2] = {parameterLeft+constructionWidth+g,y+2,parameterLeft+constructionWidth+g+1,y+buttonSide-2};
		double auxiliaryLeft = parameterLeft + constructionWidth + separationWidth;
		for (int i = 0; i < 3; ++i) if (hasAuxiliary && (supportedAuxiliary & AuxiliaryBits[i]) != Auxiliary::None)
		{
			const double itemWidth = optionTextWidths[i]+44;
			slots[AuxBegin+i] = {auxiliaryLeft,y,auxiliaryLeft+itemWidth,y+buttonSide};
			auxiliaryLeft += itemWidth+g;
		}
		attributeTop = panel.bottom - g - buttonSide;
		const double parameterSpace = (std::clamp)(panel.Height() - baseHeight, 0.0, ButtonOneSideDip + g * 2 + 1);
		parameterOpacity = parameterSpace / (ButtonOneSideDip + g * 2 + 1);
		if (parameterSpace > 0.000001)
		{
			lines[1] = {left + g, attributeTop - g - 1, left + width - g, attributeTop - g};
			if (lines[1].bottom > parameterTop) parameterClip = pose.Apply({left + g, parameterTop, left + width - g, lines[1].bottom});
		}
		for (size_t index = 0; index < AttributeItems.size(); ++index)
		{
			if (const int item = AttributeItems[index]; item >= 0)
				slots[item] = GeometryAttributeSlot(panel, attributeSlots[index].val);
		}
		// 调色层浮在属性行上方，覆盖网格；色块排布与浮条调色层相同。
		palette = GeometryPaletteRect(slots[ColorButton]);
		const auto paletteSlot = [&](double x, double y)
		{
			const double half = PaletteSwatchSide / 2;
			return EraserAttributeRect{palette.left + x - half, palette.top + y - half, palette.left + x + half, palette.top + y + half};
		};
		const auto colorSlots = ResolveDrawColorSlots(order ? &(*order)[PanelListId::DrawColors] : nullptr);
		for (int id = 0; id <= GeometrySwatchCount; ++id)
		{
			const auto slot = colorSlots[id];
			slots[SwatchBegin + id] = paletteSlot(20 + (slot % 6) * 35, 20 + (slot / 6) * 35);
		}
		slots[PaletteClose] = paletteSlot(PaletteWidth - 20, 20);
		return result;
	}
}

PanelListId Inkeys::UI::Bar::GeometryCategoryList(ShapeToolbarCategory category)
{
	return GeometryPages[static_cast<int>(category)].list;
}

int Inkeys::UI::Bar::GeometryItemForKey(PanelListId list, std::string_view key)
{
	if (list == PanelListId::GeometryPages)
	{
		const auto page = std::find_if(std::begin(GeometryPages), std::end(GeometryPages),
			[&](const GeometryPage& entry) { return entry.key == key; });
		return page == std::end(GeometryPages) ? -1 : SegmentBegin + static_cast<int>(page - std::begin(GeometryPages));
	}
	const auto shape = std::find(std::begin(GeometryCategoryKeys), std::end(GeometryCategoryKeys), key);
	if (shape == std::end(GeometryCategoryKeys)) return -1;
	const int i = static_cast<int>(shape - std::begin(GeometryCategoryKeys));
	return GeometryPressList(i) == list ? i : -1;
}

bool BarGeometryAttributePanel::Advance(BarUISetClass& owner, const StateModeClass& state,
	double dt, double speed, double zoom, RECT workArea, POINT origin, double rigidX, double rigidY,
	const UiTimelineClass* parentTimeline, bool dragPlacementLocked, std::chrono::steady_clock::time_point frameTime, bool settleAnimations)
{
	capacityBounds_ = {}; motionBounds_ = {};
	Initialize(); changed_ = false; active_ = false;
	const bool shouldClose = owner.barState.fold || state.StateModeSelect != StateModeSelectEnum::IdtShape
		|| owner.barState.drawAttribute || owner.barState.eraserAttribute || owner.barState.recallAttribute || owner.barState.moreExpanded;
	if (shouldClose) Close(owner);
	const bool open = owner.barState.geometryAttribute && !shouldClose;
	// 面板以任何方式收起（含换档等直接清标志的路径）都连带收起调色层，重新打开不带回旧浮层。
	if (!open) paletteOpen_ = false;
	const bool opening = open && !requestedOpen_; requestedOpen_ = open;
	panel_.SetExternalState(open, motion_.Geometry(), motion_.Opacity());
	// 完全隐藏后不再推进子按钮、测字或安排轮播；其它Bar动画无需为此面板付出遍历成本。
	if (!open && !motion_.Visible() && !motion_.Active())
	{
		StopCarousel(); changed_ = frame_.visible; frame_.visible = frame_.acceptsInput = false; hadOpen_ = false;
		UpdatePanelFrame(open);
		return changed_;
	}
	const auto anchor = owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Geometry)];
	const auto root = owner.superellipseMap[BarUISetSuperellipseEnum::MainButton];
	const auto main = owner.shapeMap[BarUISetShapeEnum::MainBar];
	if (!anchor || !root || !main) { StopCarousel(); frame_.visible = false; UpdatePanelFrame(open); return false; }
	root->UpInh(UiInheritClass(root->x.val - root->w.val / 2, root->y.val - root->h.val / 2));
	main->Inherit(UiInheritEnum::Center, *root); anchor->button.Inherit(UiInheritEnum::CenterFromTopLeft, *main);
	EraserAttributeRect trigger{anchor->button.inhX, anchor->button.inhY,
		anchor->button.inhX + anchor->button.w.val, anchor->button.inhY + anchor->button.h.val};
	const EraserAttributeRect work{(workArea.left - origin.x) / zoom - rigidX, (workArea.top - origin.y) / zoom - rigidY,
		(workArea.right - origin.x) / zoom - rigidX, (workArea.bottom - origin.y) / zoom - rigidY};
	const auto tool = GetShapeToolSpec(state);
	// 先按旧请求判断参数归属，开场仍跟随当前工具所属页。
	const bool toolInCategory = std::any_of(ShapeCategoryCatalog().begin(),ShapeCategoryCatalog().end(),[&](const auto& entry) { return entry.preset == tool.preset && (opening || static_cast<int>(entry.category) == categoryRequest_.load()); });
	if (opening)
	{
		categoryRequest_ = static_cast<int>(ShapeToolbarCategory::Regular);
		for (const auto& entry : ShapeCategoryCatalog()) if (entry.preset == tool.preset) categoryRequest_ = static_cast<int>(entry.category);
	}
	const auto requestedCategory = static_cast<ShapeToolbarCategory>(categoryRequest_.load());
	// 已提交列表均为完整排列，复用目录按钮和按身份索引的动画值。
	std::optional<PanelLayoutValues> snapshot;
	PanelLayoutRevisions orderRevisions{};
	{
		std::lock_guard lock(owner.barButtonSet.layoutCommitMutex);
		snapshot = owner.barButtonSet.committedPanelLayout;
		orderRevisions = owner.barButtonSet.panelLayoutRevisions;
	}
	if (orderRevisions != frame_.orderRevisions)
	{
		// 页签按身份切页；仅其顺序变化时，当前页的网格顺序不变。
		std::lock_guard lock(presentationMutex_);
		const auto list = GeometryPressList(pressed_);
		if (list != PanelListId::Count && pressOrderRevision_ != orderRevisions[static_cast<size_t>(list)])
		{
			pressCancelled_ = true;
			std::lock_guard holdLock(holdMutex_);
			ResetHoldLocked();
		}
	}

	GeometryAttributeVisualInput input;
	input.anchor = trigger;
	input.main = {main->inhX, main->inhY, main->inhX + main->w.val, main->inhY + main->h.val};
	input.work = work;
	input.order = snapshot ? &*snapshot : nullptr;
	input.orderRevisions = orderRevisions;
	input.tool = tool;
	input.circleMode = state.Shape.circleMode;
	input.fillMode = GetShapeFillMode(state);
	input.pattern = GetShapeStyle(state).linePattern;
	input.auxiliary = GetShapeAuxiliary(state);
	input.category = requestedCategory;
	input.sizeMode = NormalizeBarSizeMode(owner.barStyle.appliedSizeMode.load(std::memory_order_acquire));
	input.zoom = zoom;
	input.rootX = root->x.val;
	input.open = open;
	input.opening = opening;
	input.below = owner.barState.widgetPosition.primaryBar;
	input.freezePosition = dragPlacementLocked;
	input.centered = owner.IsCenteredBottomDock();
	input.mainSide = owner.barState.widgetPosition.mainBar;
	input.dark = owner.barStyle.darkStyle;
	input.pinned = IsShapeToolPinned(state);
	input.toolInCategory = toolInCategory;
	// 形状模式取统一笔色（Brush1，软笔/硬笔共用）；调色层开合由输入 worker 写入。
	input.penColor = GetPenColor(state) & 0x00FFFFFF;
	input.paletteOpen = paletteOpen_;
	for (int i = 0; i < GeometryThicknessCount; ++i)
	{
		input.thicknessSelected[i] = IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen, i, owner.barStyle.dpiZoom, state);
		input.thicknessWidths[i] = GetBarThicknessPresetMetrics(PenModeSelectEnum::IdtPenSoftPen, i, state).appliedCanvasWidthPx;
	}
	const auto context = UiAnimationAdvanceContextClass::ForFrame(dt, speed, settleAnimations);
	const auto sampleFeedback = [&]
	{
		unsigned carouselSides;
		{
			std::lock_guard lock(carouselMutex_);
			if (carouselEnabled_ && carouselArmed_ && frameTime >= carouselDeadline_)
			{
				carouselSides_ = carouselSides_ == kMaxRegularSides ? kMinRegularSides : carouselSides_ + 1;
				carouselArmed_ = carouselWakeRequested_ = false;
			}
			carouselSides = carouselSides_;
		}
		bool ringVisible = false;
		{
			std::lock_guard lock(holdMutex_);
			const bool holding = holdItem_ >= 0 && !holdCommitted_;
			const auto sample = holdProgress_.Sample(frameTime);
			if (holding && (sample.visible || holdRingWake_))
			{
				ringItem_ = holdItem_; ringProgress_ = sample.progress; ringVisible = true;
			}
			else if (holdCommitted_ && holdAccepted_ && holdItem_ >= 0 && ringItem_ == holdItem_) ringProgress_ = 1.0;
			// 业务期限只由 worker 消费；render 仅按原有帧 dt 推进三次曲线透明度。
			const auto feedback = holdProgress_.AdvanceFeedback(frameTime, ringVisible, ringVisible, false,
				{dt, context.speedRate, context.animationEnabled});
			ringOpacity_ = feedback.visibility; changed_ |= feedback.changed; active_ |= feedback.active;
		}
		if (ringVisible && !ringShown_)
		{
			// 新一次长按的进度环：清除上次绘制失败并重建路径缓存，同一次长按内不反复重试。
			ringFailed_ = false; ring_.Reset();
		}
		ringShown_ = ringVisible;
		// 进度环沿用页码加载环的淡入淡出；中止或完成后淡出，不旋转。
		if (ringVisible) { active_ = true; changed_ = true; }
		else if (ringOpacity_ <= 0.000001) ringItem_ = -1;
		return carouselSides;
	};
	AdvanceVisuals(input, owner.spec, input.dark, context, parentTimeline, scrollRequest_, hovered_, pressed_, pressCancelled_, scrollDragging_,
		[&] { scrollRequest_ = 0; ResetPointerFeedback(); }, sampleFeedback);
	UpdatePanelFrame(open);
	// 只读取真实布局已推进的段。透明首帧也要预约，稳定后的悬停、轮播和滚动不影响范围。
	static_assert(AttributeItems.front() == ColorButton);
	const bool palette = paletteMotion_.Visible();
	if (!dragPlacementLocked && motion_.Visible() && (motion_.Active() || sideSwitch_ || !width_.IsSame()
		|| !height_.IsSame() || (palette && (paletteMotion_.Active() || !attributeX_.front().IsSame()))))
	{
		const auto widths = UiPredictRange(width_), heights = UiPredictRange(height_);
		const auto colorX = UiPredictRange(attributeX_.front());
		const auto predict = [&](UiScalarRange parent, UiScalarRange child, UiScalarRange openingRange)
		{
			const auto layer = palette ? std::optional{child} : std::nullopt;
			auto bounds = GeometryEnvelope(input, previousBelow_, widths, heights, parent, colorX, layer);
			if (sideSwitch_ && open)
			{
				const bool targetBelow = GeometryPanelBelow(input, height_.tar);
				RenderingAttribute::UnionRectInPlace(bounds, GeometryEnvelope(input, targetBelow, widths, heights, openingRange, colorX, layer));
			}
			return bounds;
		};
		motionBounds_ = predict(motion_.MotionRange(), paletteMotion_.MotionRange(), UiPanelOpenProgressRange());
		capacityBounds_ = predict(motion_.ReservationRange(), paletteMotion_.ReservationRange(),
			{UiPanelBounceProgressRange().minimum, UiPanelReversalPeak()});
	}
	UpdateCarousel(open && frame_.acceptsInput && rowsAcceptInput_
		&& frame_.categoriesAcceptInput && category_ == ShapeToolbarCategory::Regular && context.animationEnabled
		&& tool.preset != PresetKind::RegularPolygon && pressed_ < 0, frameTime);
	if (!context.animationEnabled) layoutTimeline_.Restart(0); else layoutTimeline_.Advance(dt,speed);
	return changed_ || active_;
}

bool GeometryAttributeVisuals::AdvanceVisuals(const GeometryAttributeVisualInput& input, UIRendering& renderer, bool buttonDark,
	const UiAnimationAdvanceContextClass& context, const UiTimelineClass* parentTimeline,
	const IdtAtomic<double>& scrollRequest, const IdtAtomic<int>& hovered, const IdtAtomic<int>& pressed,
	const IdtAtomic<bool>& pressCancelled, const IdtAtomic<bool>& scrollDragging, const std::function<void()>& resetCategory,
	const std::function<unsigned()>& sampleFeedback, int lifted, int joining)
{
	const auto& trigger = input.anchor;
	const auto& work = input.work;
	const auto& tool = input.tool;
	const auto requestedCategory = input.category;
	const auto sizeMode = input.sizeMode;
	const auto open = input.open, opening = input.opening;
	const auto dt = context.dtSeconds, speed = context.speedRate;
	const auto zoom = input.zoom;
	const bool compactSize = sizeMode == BarSizeMode::Compact;
	const bool categoryChanged = !hadOpen_ || category_ != requestedCategory || categoryLayoutSizeMode_ != sizeMode;
	const bool toolInCategory = input.toolInCategory;
	const auto supportedAuxiliary = SupportedAuxiliary(tool.preset);
	const auto auxiliary = input.auxiliary;
	const bool triangle = toolInCategory && tool.preset == PresetKind::Triangle;
	const bool rightSolid = toolInCategory && (tool.preset == PresetKind::Prism || tool.preset == PresetKind::Pyramid);
	const bool trapezoid = toolInCategory && (tool.preset == PresetKind::Trapezoid || rightSolid);
	const auto constraintLabel = [&](int item) { return GeometryConstraintLabel(item, tool, rightSolid); };
	const double disabledOpacity = ThemeMaterial::DisabledContentOpacity(input.dark ? 0.0 : 1.0);
	bool categoryOrderChanged = false;
	if (input.order && (!categoryOrderSnapshot_ || *input.order != *categoryOrderSnapshot_))
	{
		std::vector<std::shared_ptr<BarButtonClass>> ordered;
		ordered.reserve(CategoryCount);
		size_t slot = 0;
		for (const auto& pageKey : (*input.order)[PanelListId::GeometryPages])
		{
			const auto page = std::find_if(std::begin(GeometryPages), std::end(GeometryPages),
				[&](const GeometryPage& entry) { return entry.key == std::string_view(pageKey); });
			const int tab = static_cast<int>(page - std::begin(GeometryPages));
			categoryOrderChanged |= categoryPageOrder_[slot] != tab;
			categoryPageOrder_[slot++] = tab;
			for (const auto& key : (*input.order)[page->list])
			{
				const auto shape = std::find(std::begin(GeometryCategoryKeys), std::end(GeometryCategoryKeys), std::string_view(key));
				ordered.push_back(buttons_[shape - std::begin(GeometryCategoryKeys)]);
			}
		}
		if (ordered != categoryList_.Snapshot())
		{
			categoryList_.Replace(std::move(ordered));
			categoryOrderChanged = true;
		}
		categoryOrderSnapshot_ = *input.order;
	}
	if (categoryChanged)
	{
		category_ = requestedCategory; scroll_.SetDirect(0); if (resetCategory) resetCategory();
	}
	if (categoryChanged || categoryOrderChanged)
	{
		for (int i = 0; i < CategoryCount; ++i) buttons_[i]->hide = ShapeCategoryCatalog()[i].category != category_;
		categoryLayout_ = ResolveBarButtonListLayout(categoryList_.Snapshot(), BarButtonListLayoutKind::GeometryGrid, {}, sizeMode);
		categoryLayoutSizeMode_ = sizeMode;
	}

	const auto standard = ResolveButtonVisualMetrics(ButtonVisualLayoutKind::StandardTwoTwo);
	const bool typographyChanged = measuredFontFamily_ != renderer.GetFontFamily() || measuredLocale_ != renderer.GetTextLocale()
		|| measuredDeviceGeneration_ != renderer.GetDeviceGeneration();
	for (int i = 0; i < 3; ++i) if ((supportedAuxiliary & AuxiliaryBits[i]) != Auxiliary::None)
	{
		if (typographyChanged || optionTextWidths_[i] == 0 || labelTargets_[AuxBegin+i] != constraintLabel(AuxBegin+i))
			optionTextWidths_[i] = ceil(renderer.MeasureText(constraintLabel(AuxBegin+i),12).width);

	}
	auto measureConstraint = [&](int item)
	{
		// 0–2辅助，3–5分类分段，6–9约束，测字缓存不能交叉覆盖。
		const int index = item-GeometryTriangleModeBegin+6;
		if (typographyChanged || optionTextWidths_[index] == 0 || labelTargets_[item] != constraintLabel(item)) optionTextWidths_[index] = ceil(renderer.MeasureText(constraintLabel(item),12).width);
	};
	if (triangle) for (int item = GeometryTriangleModeBegin; item < GeometryTrapezoidMode; ++item)
		measureConstraint(item);
	else if (trapezoid) measureConstraint(GeometryTrapezoidMode);

	const auto rows = ResolveGeometryRows(input, categoryLayout_, attributeMaxWidth_, optionTextWidths_, renderer);
	const bool circle = rows.circle, polygon = rows.polygon, hasAuxiliary = rows.hasAuxiliary;
	const bool showStyle = rows.showStyle, showStroke = rows.showStroke;
	const double fixedHeight = rows.fixedHeight;
	const double targetWidth = rows.targetWidth, parameterHeight = rows.parameterHeight;
	const int sidesCount = rows.sidesCount;
	const double buttonSide = ButtonOneSideDip;
	bool below = GeometryPanelBelow(input, categoryLayout_.height + fixedHeight + parameterHeight);
	if (input.freezePosition && hadOpen_) below = previousBelow_;
	// 不足一整行才沿用极小工作区fit；正常分类保留标准文字和属性尺寸。
	// 屏幕不足只换向，不压缩内容；设置预览固定为三个页签中最大的网格高度。
	const double targetViewport = input.editorPreview ? GeometryPreviewGridSize(input).second : categoryLayout_.height;
	const double targetHeight = targetViewport + fixedHeight + parameterHeight;
	const bool initializeLayout = !hadOpen_;
	if (initializeLayout) { width_.SetDirect(targetWidth); height_.SetDirect(targetHeight); viewportHeight_.SetDirect(targetViewport); }
	const bool layoutChanged = categoryChanged || categoryOrderChanged || width_.tar != targetWidth || height_.tar != targetHeight || viewportHeight_.tar != targetViewport;
	if (layoutChanged && !initializeLayout)
	{
		if (parentTimeline && parentTimeline->CanJoin()) layoutTimeline_ = *parentTimeline;
		else if (!layoutTimeline_.CanJoin()) layoutTimeline_.Restart(0.4);
	}
	const double layoutDuration = layoutTimeline_.IsActive() ? layoutTimeline_.GetRemainingDuration() : 0.4;
	const double layoutPhase = layoutTimeline_.IsActive() ? layoutTimeline_.GetProgress() : 0.0;
	const UiCurveSpecClass layoutCurve{UiCurveEnum::EaseInOutCubic,UiCurveEnum::EaseInOutCubic,layoutPhase,layoutPhase > 0};
	if (!initializeLayout)
	{
		width_.SetTar(targetWidth, layoutDuration, std::nullopt, layoutChanged, layoutCurve);
		height_.SetTar(targetHeight, layoutDuration, std::nullopt, layoutChanged, layoutCurve);
		viewportHeight_.SetTar(targetViewport, layoutDuration, std::nullopt, layoutChanged, layoutCurve);
	}
	for (auto* value : {&width_, &height_, &viewportHeight_})
	{
		if (UiHoldOnZeroDt(context) && !value->IsSame()) { active_ = true; continue; }
		const auto result = UiAdvanceAnimation(*value, context); changed_ |= result.changed; active_ |= result.active;
	}
	if (open && hadOpen_ && below != previousBelow_ && !input.freezePosition) sideSwitch_ = true;
	if (!hadOpen_ || !open) previousBelow_ = below;
	// 换边不接续父批次（无父时间线），收拢与展开各占默认时长一半；与橡皮、撤回共用同一份时长计算。
	const auto switchDurations = UiResolveSideSwitchDurations(static_cast<double>(UiDefaultOperationDur), nullptr, 0, 0);
	changed_ |= motion_.Retarget(open && !sideSwitch_, sideSwitch_ ? switchDurations.collapse : static_cast<double>(UiDefaultOperationDur),
		sideSwitch_ ? nullptr : parentTimeline);
	changed_ |= motion_.Advance(context);
	if (sideSwitch_ && !motion_.Visible())
	{
		previousBelow_ = below; sideSwitch_ = false;
		changed_ |= motion_.Retarget(open, switchDurations.expand);
		if (!context.animationEnabled) changed_ |= motion_.Advance(context);
	}
	active_ |= motion_.Active(); hadOpen_ = open || motion_.Visible();
	const double width = (std::max)(1.0, static_cast<double>(width_.val));
	const double height = (std::max)(1.0, static_cast<double>(height_.val));
	auto panel = PositionGeometryPanel(input, previousBelow_, width, height);
	if (input.freezePosition && open && previousPanel_.Width() > 0)
	{
		const auto moved = OffsetEraserRect(previousPanel_, EraserRectCenterX(trigger) - EraserRectCenterX(previousAnchor_),
			EraserRectCenterY(trigger) - EraserRectCenterY(previousAnchor_));
		// 拖栏只冻结跟随位置/展开侧，视口的同帧尺寸仍须一致，避免工作区变更后复用旧高。
		panel = {moved.left,moved.top,moved.left+width,moved.top+height};
	}
	previousPanel_ = panel; previousAnchor_ = trigger;
	auto pf = UiResolvePanelFrame(motion_, panel, trigger, GeometryCompactWidth);
	const double fontTargetScale = pf.expandedPose.scale;
	const double viewport = (std::clamp)(static_cast<double>(viewportHeight_.val), 1.0, (std::max)(1.0,height - fixedHeight));
	const double scrollMaximum = (std::max)(0.0, categoryLayout_.height - viewport);
	const double requestedScroll = (std::clamp)(scrollRequest.load(), 0.0, scrollMaximum);
	if (initializeLayout) scroll_.SetDirect(requestedScroll);
	else scroll_.SetTar(requestedScroll, UiDefaultOperationDur, std::nullopt, false,
		{UiCurveEnum::EaseOutCubic,UiCurveEnum::EaseOutCubic,0,false});
	if (UiHoldOnZeroDt(context) && !scroll_.IsSame()) active_ = true;
	else { const auto advanced = UiAdvanceAnimation(scroll_,context); changed_ |= advanced.changed; active_ |= advanced.active; }
	const double offset = (std::clamp)(static_cast<double>(scroll_.val),0.0,scrollMaximum);
	GeometryAttributePresentation next; next.zoom = zoom; next.pose = pf.pose; next.workArea = work;
	next.opacity = pf.opacity; next.visible = pf.visible; next.tool = tool; next.below = previousBelow_; next.category = category_;
	next.orderRevisions = input.orderRevisions;
	next.acceptsInput = open && !sideSwitch_ && !motion_.Active() && width_.IsSame() && height_.IsSame() && viewportHeight_.IsSame();
	next.categoriesAcceptInput = next.acceptsInput && scroll_.IsSame() && !scrollDragging;
	next.scrollOffset = offset; next.scrollMaximum = scrollMaximum; next.categoryViewportHeight = viewport; next.categoryContentHeight = categoryLayout_.height;
	const double left = panel.left;
	std::array<GeometryGridCell, GeometryCategoryCount> grid{};
	for (const auto& item : categoryLayout_.placements)
	{
		const auto found = std::find(buttons_.begin(),buttons_.begin()+CategoryCount,item.button);
		if (found == buttons_.begin()+CategoryCount) continue;
		const size_t index = static_cast<size_t>(found-buttons_.begin());
		auto& x = categoryX_[index]; auto& y = categoryY_[index];
		// 新分类从自己的目标位置淡入，不从未初始化的零坐标飞入；组件页放下项同样直接落在新槽。
		if (categoryChanged || static_cast<int>(index) == joining) { x.SetDirect(item.x); y.SetDirect(item.y); }
		else { x.SetTar(item.x,layoutDuration); y.SetTar(item.y,layoutDuration); }
		for (auto* value : {&x,&y})
		{
			if (UiHoldOnZeroDt(context) && !value->IsSame()) active_ = true;
			else { const auto result = UiAdvanceAnimation(*value,context); changed_ |= result.changed; active_ |= result.active; }
		}
		grid[index] = {x.val, y.val, item.width, item.height};
	}
	for (int i = 0; i < GeometrySegmentCount; ++i)
	{
		const int tab = categoryPageOrder_[i];
		auto& position = categoryTabSlots_[tab];
		if (initializeLayout || SegmentBegin + tab == joining) position.SetDirect(i);
		else position.SetTar(i, layoutDuration);
		if (UiHoldOnZeroDt(context) && !position.IsSame()) active_ = true;
		else
		{
			const auto result = UiAdvanceAnimation(position, context);
			changed_ |= result.changed; active_ |= result.active;
		}
	}
	// 与编辑栏使用同一开合时间线，回弹过程中只显示色块，落定后再受理选色。
	const bool showColor = !input.editorPreview;
	const bool paletteShown = showColor && open && input.paletteOpen;
	// 颜色调色层与绘制属性取色窗共用 .4 秒开合节奏，关闭由面板动效使用 EaseInBack 回弹。
	changed_ |= paletteMotion_.Retarget(paletteShown, .4);
	changed_ |= paletteMotion_.Advance(context);
	active_ |= paletteMotion_.Active();
	changed_ |= penColor_ != input.penColor; penColor_ = input.penColor;
	const bool paletteInput = paletteShown && !paletteMotion_.Active();
	const std::uint32_t visibility = (showStyle ? 1u : 0u) | (showStroke ? 2u : 0u) | (showColor ? 4u : 0u);
	if (initializeLayout || visibility != attributeVisibility_)
	{
		for (int item = StyleBegin; item < CloseButton; ++item) buttons_[item]->hide = item < PatternBegin ? !showStyle : !showStroke;
		buttons_[ColorButton]->hide = !showColor;
		attributeDividers_[0]->hide = !(showStyle && showStroke); attributeDividers_[1]->hide = !showStroke;
		attributeDividers_[2]->hide = !(showColor && (showStyle || showStroke));
		attributeLayout_ = ResolveBarButtonListLayout(attributeList_.Snapshot(), BarButtonListLayoutKind::SingleRow);
		attributeVisibility_ = visibility;
	}
	bool attributesAcceptInput = true, parametersAcceptInput = true, categoriesAcceptInput = true;
	for (size_t index = 0; index < AttributeItems.size(); ++index)
	{
		const auto& placement = attributeLayout_.placements[index]; auto& position = attributeX_[index];
		if (initializeLayout) position.SetDirect(placement.x);
		else position.SetTar(placement.x, UiDefaultOperationDur);
		if (UiHoldOnZeroDt(context) && !position.IsSame()) active_ = true;
		else { const auto advanced = UiAdvanceAnimation(position, context); changed_ |= advanced.changed; active_ |= advanced.active; }
		attributesAcceptInput &= position.IsSame();
	}

	const auto layout = ResolveGeometryAttributeLayout(panel, rows, width, viewport, scrollMaximum, offset, categoryLayout_.height,
		pf.pose, grid, categoryAnchors_, parameterAnchors_, categoryTabSlots_, attributeX_, optionTextWidths_, input.order);
	const auto& [slots, lines, posedPanel, categoryClip, categoryPaintClip, parameterClip, scrollTrack, scrollThumb, attributeTop, parameterOpacity, paletteRect] = layout;
	// 色面、图标和命中共用从颜色按钮展开的姿态，允许跨出属性面板，仅在工作区边缘贴边。
	const auto paletteFrame = UiResolvePanelFrame(paletteMotion_, paletteRect, slots[ColorButton], GeometryCompactWidth);
	const auto palettePose = UiFitSurfacePose(UiComposeSurfacePose(pf.pose, paletteFrame.pose), paletteRect, work);
	std::copy_n(slots.begin(), CategoryCount, categoryAnchors_.begin());
	next.panel = posedPanel;
	next.categoryClip = categoryClip; next.categoryPaintClip = categoryPaintClip; next.parameterClip = parameterClip;
	next.scrollTrack = scrollTrack; next.scrollThumb = scrollThumb; parameterOpacity_ = parameterOpacity;
	for (int i = CircleCenter; i < StyleBegin; ++i) parameterAnchors_[i-CircleCenter] = slots[i];
	const int requestedHover = !next.categoriesAcceptInput && hovered < CategoryCount ? -1 : hovered.load();
	struct HoverOps
	{
		GeometryAttributeVisuals& panel;
		void Enter(int i) const { StartButtonHoverVisual(*panel.buttons_[i]); }
		void Leave(int i) const { StopButtonHoverVisual(*panel.buttons_[i], false); }
	};
	if (hoverVisual_.Reconcile(requestedHover, HoverOps{*this})) changed_ = true;

	const unsigned carouselSides = sampleFeedback ? sampleFeedback() : 3;
	const bool shapePinned = input.pinned;
	for (int i = 0; i < static_cast<int>(buttons_.size()); ++i)
	{
		auto& b = *buttons_[i];
		const bool segment = i >= SegmentBegin && i < SegmentEnd, auxiliaryOption = i >= AuxBegin && i < GeometryTriangleModeBegin;
		const bool paletteItem = PaletteItem(i);
		const bool inPalette = paletteItem || i == PaletteClose;
		const bool constraintOption = i >= GeometryTriangleModeBegin && i <= GeometryTrapezoidMode;
		const bool wanted = (i < CategoryCount && ShapeCategoryCatalog()[i].category == category_ && b.userVisible) || i == CloseButton || segment
			|| ((i == CircleCenter || i == CircleBox) && circle) || (i >= SidesBegin && i < SidesBegin+sidesCount && polygon)
			|| (auxiliaryOption && hasAuxiliary && (supportedAuxiliary & AuxiliaryBits[i-AuxBegin]) != Auxiliary::None)
			|| (constraintOption && ((triangle && i < GeometryTrapezoidMode) || (trapezoid && i == GeometryTrapezoidMode)))
			|| (i >= StyleBegin && i < StyleBegin+2 && showStyle) || (i >= PatternBegin && i < CloseButton && showStroke)
			|| (i == ColorButton && showColor) || (inPalette && paletteFrame.visible);
		const bool available = i >= CategoryCount || ShapeCategoryCatalog()[i].preset.has_value();
		const auto shapeFillMode = input.fillMode;
		const bool selected = i < CategoryCount ? available && tool.preset == *ShapeCategoryCatalog()[i].preset
			: i == CircleCenter ? tool.creationMode == CreationMode::CenterRadius
			: i == CircleBox ? tool.creationMode == CreationMode::Drag
			: i >= SidesBegin && i < AuxBegin ? tool.sides == static_cast<unsigned>(i - SidesBegin + 3)
			: auxiliaryOption ? (auxiliary & AuxiliaryBits[i-AuxBegin]) != Auxiliary::None
			: constraintOption && rightSolid ? tool.rightSolid : constraintOption ? tool.constraint == (i == GeometryTrapezoidMode ? PlanarConstraint::Isosceles : static_cast<PlanarConstraint>(i-GeometryTriangleModeBegin))
			: segment ? GeometryPages[i-SegmentBegin].category == category_
			: i >= StyleBegin && i < PatternBegin ? static_cast<int>(shapeFillMode) == i - StyleBegin
				|| (shapeFillMode == draw3::shapes::FillMode::OutlineAndFill && i < StyleBegin+2)
			: i >= PatternBegin && i < ThicknessBegin ? static_cast<int>(input.pattern) == i - PatternBegin
			: i >= ThicknessBegin && i < ThicknessBegin + ThicknessCount ? input.thicknessSelected[i - ThicknessBegin]
			// 颜色块在调色层打开时为选中态；预设色与当前笔色相同即选中，非预设色归“自定义”（同浮条）。
			: i == ColorButton ? paletteShown
			: i >= SwatchBegin && i < CustomColor ? input.penColor == (GetPresetColor(static_cast<BarThemePresetColorEnum>(i - SwatchBegin)) & 0x00FFFFFF)
			: i == CustomColor ? !IsBarPresetColor(input.penColor) : false;
		wstring resource = ItemResource(i), label = constraintLabel(i);
		if (i == GeometryTrapezoidMode && rightSolid) resource = tool.preset == PresetKind::Prism ? L"barShapePrism" : L"barShapePyramid";
		next.accessibleNames[i] = label;
		if (i < CategoryCount && available)
		{
			auto itemTool = tool; itemTool.preset = *ShapeCategoryCatalog()[i].preset;
			if (itemTool.preset == PresetKind::Circle) itemTool.creationMode = input.circleMode;
			resource = ShapeToolIconResource(itemTool, itemTool.preset == PresetKind::RegularPolygon && tool.preset != PresetKind::RegularPolygon ? std::optional<unsigned>(carouselSides) : std::nullopt);
		}
		if (i >= ThicknessBegin && i < ThicknessBegin + ThicknessCount)
		{
			thicknessPreviewWidths_[i - ThicknessBegin] = input.thicknessWidths[i - ThicknessBegin];
		}
		if (typographyChanged || labelTargets_[i] != label || (i < CategoryCount && categoryFontSizes_[i] == 0)
			|| (i >= CircleCenter && i <= CircleBox && circleTextWidths_[i - CircleCenter] == 0)
			|| (auxiliaryOption && optionTextWidths_[i-AuxBegin] == 0) || (constraintOption && optionTextWidths_[i-GeometryTriangleModeBegin+6] == 0)
			|| (segment && optionTextWidths_[i-SegmentBegin+3] == 0))
		{
			// 测字会创建DWrite layout，只在文本、字体或设备代次变化时执行。
			if (i < CategoryCount)
			{
				const double measured = renderer.MeasureText(label, standard.primaryFontSizeDip, DWRITE_FONT_WEIGHT_BOLD).width;
				categoryFontSizes_[i] = measured > standard.primarySlotWidthDip - 4
					? standard.primaryFontSizeDip * (standard.primarySlotWidthDip - 4) / measured : standard.primaryFontSizeDip;
			}
			else if (i == CircleCenter || i == CircleBox)
				circleTextWidths_[i - CircleCenter] = ceil(renderer.MeasureText(label, 12).width) + 4;
			else if (auxiliaryOption || constraintOption || segment) optionTextWidths_[auxiliaryOption ? i-AuxBegin : constraintOption ? i-GeometryTriangleModeBegin+6 : i-SegmentBegin+3] = ceil(renderer.MeasureText(label,12).width);
		}
		if (resourceTargets_[i] != resource || labelTargets_[i] != label)
		{
			// 同一资源不重复读取/解码；只有真实语义切换才进入共享内容转换。
			changed_ |= b.TransitionContent(resource, label, opening || initializeLayout || !b.name.pct.val);
			resourceTargets_[i] = resource; labelTargets_[i] = label;
		}
		b.state->state = !available ? WidgetState::Disable : selected ? WidgetState::Selected : WidgetState::None;
		SetButtonPressedVisual(b, available && wanted && pressed == i && !pressCancelled);
		if (segment && layoutChanged)
		{
			// 先提交同批目标，公共交互配置的幂等SetTar不会改写持续时间和相位。
			b.name.color.SetTar(GetThemeColor(selected ? ThemeColorEnum::Accent : ThemeColorEnum::TextPrimary),layoutDuration,layoutCurve);
			b.button.frame->SetTar(GetThemeColor(selected ? ThemeColorEnum::Accent : ThemeColorEnum::SurfaceFrame),layoutDuration,layoutCurve);
			b.button.fill->SetTar(GetThemeColor(selected ? ThemeColorEnum::SelectedFill : ThemeColorEnum::PressedFill),layoutDuration,layoutCurve);
			b.button.pct.SetTar(selected ? ThemeMaterial::SelectedFillOpacity(input.dark ? 0.0 : 1.0) : 0.0,layoutDuration,std::nullopt,true,layoutCurve);
			b.button.frameLightPct->SetTar(selected ? 1.0 : 0.0,layoutDuration,std::nullopt,true,layoutCurve);
		}
		Inkeys::UI::UI3::RetargetButtonInteractionVisual(buttonDark, b, wanted && pf.visible, available, selected && !paletteItem, segment ? layoutDuration : ButtonHoverTransitionDuration,
			paletteItem ? std::optional<COLORREF>(GetThemeColor(ThemeColorEnum::TextPrimary)) : std::nullopt, paletteItem ? selected : true,
			std::nullopt,segment ? std::optional<COLORREF>(GetThemeColor(selected ? ThemeColorEnum::Accent : ThemeColorEnum::SurfaceFrame)) : std::nullopt);
		if (i < CategoryCount || segment)
		{
			const double contentOpacity = wanted ? (available ? 1.0 : disabledOpacity) : 0.0;
			// 目录显隐及分段选中态加入同一个0.4秒布局批次。
			b.icon.pct.SetTar(contentOpacity,layoutDuration,std::nullopt,layoutChanged,layoutCurve);
			b.name.pct.SetTar(contentOpacity,layoutDuration,std::nullopt,layoutChanged,layoutCurve);
		}
		if (initializeLayout)
		{
			const double opacity = wanted ? (available ? 1.0 : disabledOpacity) : 0;
			b.icon.pct.SetDirect(opacity); b.name.pct.SetDirect(opacity);
			if (!wanted) { b.button.pct.SetDirect(0); b.button.frameLightPct->SetDirect(0); }
		}
		const auto& itemPose = inPalette ? palettePose : pf.pose;
		const double scale = itemPose.scale;
		const bool category = i < CategoryCount, circleOption = i == CircleCenter || i == CircleBox;
		if (category)
		{
			// 小尺寸类别按钮为 1×1 仅图标，名称交给悬停提示。
			ConfigureButtonVisualTargets(renderer, b, compactSize ? ButtonVisualLayoutKind::StandardOneOne
				: ButtonVisualLayoutKind::StandardTwoTwo, UiDefaultOperationDur, scale, true);
			b.name.size.SetDirect(categoryFontSizes_[i] * scale);
			b.name.fontTargetSize = categoryFontSizes_[i]*fontTargetScale;
		}
		else
		{
			const bool labeledOption = circleOption || auxiliaryOption || constraintOption;
			const double textWidth = circleOption ? circleTextWidths_[i - CircleCenter] : segment ? slots[i].Width()-4
				: auxiliaryOption ? optionTextWidths_[i-AuxBegin] : constraintOption ? optionTextWidths_[i-GeometryTriangleModeBegin+6] : buttonSide;
			b.button.rw->SetDirect(ButtonCornerRadiusDip * scale); b.button.rh->SetDirect(ButtonCornerRadiusDip * scale);
			b.button.ft->SetDirect(ButtonFrameThicknessDip * scale);
			b.icon.x.SetDirect(labeledOption ? -(textWidth + 4) * scale / 2 : 0); b.icon.y.SetDirect(0);
			b.icon.SetWH(20 * scale, 20 * scale); b.icon.w.SetDirect(b.icon.w.tar); b.icon.h.SetDirect(b.icon.h.tar);
			if (i == PaletteClose)
			{
				b.icon.SetWH(18 * scale, 18 * scale);
				b.icon.w.SetDirect(b.icon.w.tar); b.icon.h.SetDirect(b.icon.h.tar);
			}
			if (paletteItem)
			{
				// 色块对勾 15 DIP 居中；“自定义”的对勾偏到右下，不遮住核心色。
				b.icon.SetWH(15 * scale, 15 * scale); b.icon.w.SetDirect(b.icon.w.tar); b.icon.h.SetDirect(b.icon.h.tar);
				if (i == CustomColor) { b.icon.x.SetDirect(7.5 * scale); b.icon.y.SetDirect(7.5 * scale); }
				const double radius = (i == CustomColor ? 15 : 4) * scale;
				b.button.rw->SetDirect(radius); b.button.rh->SetDirect(radius);
			}
			b.name.x.SetDirect(labeledOption ? 12 * scale : 0); b.name.y.SetDirect(0);
			b.name.w.SetDirect(textWidth * scale); b.name.h.SetDirect(buttonSide * scale);
			const double measured = segment ? optionTextWidths_[i-SegmentBegin+3] : auxiliaryOption ? optionTextWidths_[i-AuxBegin] : constraintOption ? optionTextWidths_[i-GeometryTriangleModeBegin+6] : 0;
			const double fontSize = measured > textWidth ? 12 * textWidth / measured : 12;
			b.name.size.SetDirect(fontSize * scale);
			b.name.fontTargetSize = fontSize*fontTargetScale;
		}
		// contentScale归共享SVG转换独占；面板姿态只改标准布局尺寸，不覆盖换图动画。
		// 小尺寸类别按钮只显示图标：关闭文字而不改写透明度，命中门禁照常落定。
		b.name.enable.Initialization(!label.empty() && !(compactSize && category)); b.icon.enable.Initialization(!resource.empty());
		if (b.badge)
		{
			// 直线/箭头常驻；其它图形仅在当前选择被长按固定时显示。
			const auto entry = ShapeCategoryCatalog()[i].preset;
			b.badge->shown = entry && (IsAlwaysPinnedShapePreset(*entry) || (shapePinned && tool.preset == *entry));
			b.badge->scale = pf.pose.scale;
			if (initializeLayout) { b.badge->progress.SetDirect(b.badge->shown ? 1.0 : 0.0); b.badge->angle.SetDirect(b.badge->shown ? 0.0 : 45.0); }
		}
		// 退出中的控件继续按同一帧时钟推进，不能以业务hidden强制落定共享透明度。
		const ButtonAnimationContext buttonContext{dt, speed, context.animationEnabled, false,
			(wanted || HasButtonOpacity(b)) && pf.visible, available && wanted && (!selected || paletteItem)};
		// 色块沿用绘制属性的鼠标追光，亮度随色面显隐，独立于悬停底板和选中对勾。
		if (paletteItem)
		{
			b.button.frame->SetDirect(GetThemeColor(ThemeColorEnum::SwatchFrame));
			b.button.frameLightPct->SetDirect(b.name.pct.tar);
		}
		const auto result = AdvanceButtonVisual(b, buttonContext); changed_ |= result.changed; active_ |= result.active;
		if ((i >= StyleBegin && i < CloseButton) || i == ColorButton) attributesAcceptInput &= b.icon.pct.IsSame() && b.name.pct.IsSame();
		else if (i >= CircleCenter && i < StyleBegin) parametersAcceptInput &= b.icon.pct.IsSame() && b.name.pct.IsSame();
		else if (category) categoriesAcceptInput &= b.icon.pct.IsSame() && b.name.pct.IsSame()
			&& (!wanted || (categoryX_[i].IsSame() && categoryY_[i].IsSame()));
		const bool drawn = wanted || HasButtonOpacity(b); b.hide = !drawn;
		next.items[i] = drawn ? itemPose.Apply(slots[i]) : EraserAttributeRect{};
		Place(b.button, next.items[i]);
		next.hits[i] = ResolveButtonHitSnapshot(b, UiInheritClass(b.button.inhX, b.button.inhY));
		// 自定义色轮的圆形反馈仍沿用色块原有热区。
		if (i == CustomColor) next.hits[i].radiusX = next.hits[i].radiusY = 4 * scale;
		next.hits[i].visible = next.visible && drawn;
		next.hits[i].enabled = i != lifted && next.hits[i].enabled && next.acceptsInput && available && wanted && (b.icon.pct.val > 0.01 || b.name.pct.val > 0.01);
		if (i < CategoryCount)
		{
			const auto clipped = Intersection(next.items[i],next.categoryClip);
			next.hits[i].visible &= clipped.Width() > 0 && clipped.Height() > 0;
			next.hits[i].boundsDip = PixelRect(clipped,1);
			next.hits[i].enabled &= next.categoriesAcceptInput && next.hits[i].visible;
		}
	}
	// 辅助开关让不同工具共用同高参数行；面板尺寸不变也须等待两行内容一起落定。
	rowsAcceptInput_ = attributesAcceptInput && parametersAcceptInput;
	for (int item = CircleCenter; item < CloseButton; ++item) next.hits[item].enabled &= rowsAcceptInput_;
	next.hits[ColorButton].enabled &= rowsAcceptInput_;
	// 调色层完全展开后才受理色块；淡入淡出期间不提交颜色。
	for (int item = SwatchBegin; item <= PaletteClose; ++item) next.hits[item].enabled &= paletteInput;
	// 稳定类别仍可重定向行动画，但分类自身移动或淡入退场时不能提交工具。
	next.categoriesAcceptInput &= categoriesAcceptInput;
	for (int item = 0; item < CategoryCount; ++item) next.hits[item].enabled &= next.categoriesAcceptInput;
	for (int item = SegmentBegin; item < SegmentEnd; ++item)
		next.hits[item].enabled &= buttons_[item]->icon.pct.IsSame() && buttons_[item]->name.pct.IsSame()
			&& categoryTabSlots_[item - SegmentBegin].IsSame();
	for (size_t index = 0; index < attributeDividers_.size(); ++index)
	{
		auto& divider = *attributeDividers_[index];
		const bool wanted = index == 0 ? showStyle && showStroke : index == 1 ? showStroke : showColor && (showStyle || showStroke);
		const size_t member = AttributeDividerMember(index); const auto& placement = attributeLayout_.placements[member];
		divider.button.pct.SetTar(wanted ? 0.30 : 0, ButtonHoverTransitionDuration);
		divider.button.frameLightPct->SetTar(wanted ? 1 : 0, ButtonHoverTransitionDuration);
		if (initializeLayout) { divider.button.pct.SetDirect(wanted ? 0.30 : 0); divider.button.frameLightPct->SetDirect(wanted ? 1 : 0); }
		divider.button.fill->SetDirect(GetThemeColor(ThemeColorEnum::SurfaceFrame)); divider.button.frame->SetDirect(GetThemeColor(ThemeColorEnum::SurfaceFrame));
		const auto result = AdvanceButtonVisual(divider, {dt, speed, context.animationEnabled, false, pf.visible, false});
		changed_ |= result.changed; active_ |= result.active;
		divider.hide = !wanted && divider.button.pct.val <= 0.000001 && divider.button.frameLightPct->val <= 0.000001;
		const double x = left + attributeX_[member].val - placement.width / 2;
		Place(divider.button, pf.pose.Apply({x, attributeTop + (buttonSide - placement.height) / 2, x + placement.width,
			attributeTop + (buttonSide + placement.height) / 2}));
		divider.button.rw->SetDirect(BarUiDividerRadius * pf.pose.scale); divider.button.rh->SetDirect(BarUiDividerRadius * pf.pose.scale);
		divider.button.ft->SetDirect(ButtonFrameThicknessDip * pf.pose.scale);
	}
	auxiliaryHintVisible_ = false; // 常驻说明不再重复弹出提示。
	measuredFontFamily_ = renderer.GetFontFamily(); measuredLocale_ = renderer.GetTextLocale();
	measuredDeviceGeneration_ = renderer.GetDeviceGeneration();
	Place(surface_, next.panel); const double scale = pf.pose.scale;
	surface_.rw->SetDirect(BarMainBarCornerRadiusDip * scale); surface_.rh->SetDirect(BarMainBarCornerRadiusDip * scale);
	surface_.ft->SetDirect(ButtonFrameThicknessDip * scale);
	changed_ |= surface_.fill->val != GetThemeColor(ThemeColorEnum::Surface);
	surface_.fill->SetDirect(GetThemeColor(ThemeColorEnum::Surface)); surface_.frame->SetDirect(GetThemeColor(ThemeColorEnum::SurfaceFrame));
	next.paletteVisible = next.visible && paletteFrame.visible;
	next.palette = next.paletteVisible ? palettePose.Apply(paletteRect) : EraserAttributeRect{};
	Place(paletteSurface_, next.palette); paletteSurface_.enable.Initialization(next.paletteVisible);
	paletteSurface_.rw->SetDirect(8 * palettePose.scale); paletteSurface_.rh->SetDirect(8 * palettePose.scale);
	paletteSurface_.ft->SetDirect(ButtonFrameThicknessDip * palettePose.scale);
	paletteSurface_.fill->SetDirect(GetThemeColor(ThemeColorEnum::Surface)); paletteSurface_.frame->SetDirect(GetThemeColor(ThemeColorEnum::SurfaceFrame));
	colorWheel_.SetWH(PaletteSwatchSide * palettePose.scale, PaletteSwatchSide * palettePose.scale);
	colorWheel_.w.SetDirect(colorWheel_.w.tar); colorWheel_.h.SetDirect(colorWheel_.h.tar);
	for (size_t i = 0; i < lines.size(); ++i)
	{
		auto& d = dividers_[i]; const bool shown = lines[i].Width() > 0;
		Place(d, shown ? pf.pose.Apply(lines[i]) : EraserAttributeRect{}); d.enable.Initialization(shown);
		d.ft->SetDirect(ButtonFrameThicknessDip * scale); d.rw->SetDirect(BarUiDividerRadius * scale); d.rh->SetDirect(BarUiDividerRadius * scale);
		d.fill->SetDirect(GetThemeColor(ThemeColorEnum::SurfaceFrame)); d.frame->SetDirect(GetThemeColor(ThemeColorEnum::SurfaceFrame));
	}
	const bool scrollShown = next.scrollTrack.Height() > 0;
	const EraserAttributeRect rail{EraserRectCenterX(next.scrollTrack)-2*scale,next.scrollTrack.top,
		EraserRectCenterX(next.scrollTrack)+2*scale,next.scrollTrack.bottom};
	Place(scrollRail_,scrollShown ? rail : EraserAttributeRect{}); Place(scrollThumb_,next.scrollThumb);
	for (auto* part : {&scrollRail_,&scrollThumb_})
	{
		part->enable.Initialization(scrollShown); part->fill->SetDirect(GetThemeColor(ThemeColorEnum::TextPrimary));
		part->rw->SetDirect(3*scale); part->rh->SetDirect(3*scale);
	}
	// 工作区事实也随成功呈现换代；上侧轨道即使未移动，旧滚动捕获仍须失效。
	changed_ |= frame_.workArea != next.workArea || frame_.scrollThumb != next.scrollThumb || frame_.categoryClip != next.categoryClip || frame_.categoriesAcceptInput != next.categoriesAcceptInput;
	const auto gridList = static_cast<size_t>(GeometryPages[static_cast<int>(category_)].list);
	const auto pagesList = static_cast<size_t>(PanelListId::GeometryPages);
	changed_ |= frame_.category != next.category || frame_.orderRevisions[gridList] != next.orderRevisions[gridList]
		|| frame_.orderRevisions[pagesList] != next.orderRevisions[pagesList];
	changed_ |= frame_.panel != next.panel || frame_.items != next.items || frame_.opacity != next.opacity || frame_.visible != next.visible || frame_.zoom != next.zoom;
	changed_ |= frame_.palette != next.palette || frame_.paletteVisible != next.paletteVisible;
	if (next.items[CustomColor].Width() > 0) lastCustomColor_ = next.items[CustomColor];
	frame_ = next;
	return changed_ || active_;
}

EraserAttributeRect GeometryAttributeVisuals::ExpandedPanel(const GeometryAttributeVisualInput& input, UIRendering& renderer,
	std::uint64_t typographyRevision)
{
	Initialize();
	const auto page = GeometryCategoryList(input.category);
	const auto count = input.order ? (*input.order)[page].size() : DefaultList(page).size();
	const ExpandedMetrics key{input.category, input.sizeMode, input.tool.preset, input.fillMode,
		input.toolInCategory, count, typographyRevision, renderer.GetDeviceGeneration()};
	// 相机每帧重新定位，但只在目标布局或测字环境变化时重算尺寸。
	if (expandedMetrics_ != key)
	{
		// 这里只测量完整网格。动画中的按钮显隐和当前页的身份映射由视觉推进维护。
		static const auto cell = []
		{
			auto transparent = std::make_shared<BarButtonClass>();
			transparent->hide = false;
			return transparent;
		}();
		const auto grid = ResolveBarButtonListLayout(std::vector(count, cell), BarButtonListLayoutKind::GeometryGrid, {}, input.sizeMode);
		std::array<double, 10> widths{};
		const bool rightSolid = input.tool.preset == PresetKind::Prism || input.tool.preset == PresetKind::Pyramid;
		if (input.toolInCategory)
		{
			const auto supported = SupportedAuxiliary(input.tool.preset);
			for (int i = 0; i < 3; ++i)
				if ((supported & AuxiliaryBits[i]) != Auxiliary::None)
					widths[i] = ceil(renderer.MeasureText(GeometryConstraintLabel(AuxBegin + i, input.tool, rightSolid), 12).width);
			const int first = input.tool.preset == PresetKind::Triangle ? GeometryTriangleModeBegin : GeometryTrapezoidMode;
			const int last = first == GeometryTriangleModeBegin ? GeometryTrapezoidMode
				: rightSolid || input.tool.preset == PresetKind::Trapezoid ? GeometryTrapezoidMode + 1 : first;
			for (int item = first; item < last; ++item)
				widths[item - GeometryTriangleModeBegin + 6] = ceil(renderer.MeasureText(GeometryConstraintLabel(item, input.tool, rightSolid), 12).width);
		}
		const auto rows = ResolveGeometryRows(input, grid, attributeMaxWidth_, widths, renderer);
		expandedWidth_ = rows.targetWidth;
		expandedHeight_ = (input.editorPreview ? GeometryPreviewGridSize(input).second : grid.height) + rows.fixedHeight + rows.parameterHeight;
		expandedMetrics_ = key;
	}
	return PositionGeometryPanel(input, input.below, expandedWidth_, expandedHeight_);
}

void GeometryAttributeVisuals::ResetVisualDeviceCaches()
{
	for (auto& b : buttons_) if (b) { b->icon.ResetCache(); if (b->badge) b->badge->svg.ResetCache(); }
	ring_.Reset(); ringFailed_ = false;
	expandedMetrics_.reset();
}

void GeometryAttributeVisuals::DrawVisualItem(UIRendering& renderer, ID2D1DeviceContext* context, int item)
{
	auto& button = *buttons_[item];
	ButtonDrawOptions options;
	options.primaryWeight = item < CategoryCount ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
	DrawButtonVisual(renderer, context, button, UiInheritClass(button.button.inhX, button.button.inhY), options);
}

void GeometryAttributeVisuals::DrawVisuals(UIRendering& renderer, ID2D1DeviceContext* context, const IdtAtomic<int>& pressed, int lifted)
{
	if (!initialized_ || !frame_.visible) return;
	if (deviceGeneration_ != renderer.GetDeviceGeneration())
	{
		ResetVisualDeviceCaches(); deviceGeneration_ = renderer.GetDeviceGeneration();
	}
	renderer.PushPanelOpacity(context, PixelRect(frame_.panel, frame_.zoom), panel_.Opacity());
	renderer.SetFrameDiffuseMaskGeometryScale(1 / frame_.pose.scale);
	panel_.DrawFrame(renderer, context, UiInheritClass(surface_.inhX, surface_.inhY), nullptr, false, PixelRect(frame_.panel, frame_.zoom));
	for (size_t i = 0; i < dividers_.size(); ++i)
		if (i == 0 && dividers_[i].enable.val) renderer.Shape(context, dividers_[i], UiInheritClass(dividers_[i].inhX, dividers_[i].inhY));
	auto drawButton = [&](size_t i)
	{
		auto& b = *buttons_[i]; if (static_cast<int>(i) == lifted || !b.IsVisible()) return;
		ButtonDrawOptions options; options.primaryWeight = i < CategoryCount ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL;
		if (static_cast<int>(i) == ColorButton || PaletteItem(static_cast<int>(i)))
		{
			// 调色层先画色面，再画共享按钮反馈，最后由按钮绘制选中对勾。
			options.drawIcon = PaletteItem(static_cast<int>(i));
			auto drawColor = [&, i](UIRendering& r, ID2D1DeviceContext* dc, ButtonClass& button, const ButtonVisualInheritance& inh)
			{
				const float z = static_cast<float>(frame_.zoom);
				const float scale = static_cast<float>(static_cast<int>(i) == ColorButton ? frame_.pose.scale : frame_.palette.Width() / PaletteWidth);
				const float cx = static_cast<float>((inh.button.x + button.button.w.val / 2) * z);
				const float cy = static_cast<float>((inh.button.y + button.button.h.val / 2) * z);
				const float content = static_cast<float>(button.name.pct.val);
				const COLORREF frameColor = GetThemeColor(ThemeColorEnum::SwatchFrame);
				const auto rounded = [&](float half, COLORREF color)
				{
					const float radius = 4 * scale * z;
					const auto rect = D2D1::RoundedRect(D2D1::RectF(cx - half, cy - half, cx + half, cy + half), radius, radius);
					// 共享画刷逐次消费，先填充再取描边画刷。
					if (auto* fill = r.ContentSolidBrush(color & 0x00FFFFFF, content)) dc->FillRoundedRectangle(rect, fill);
					if (auto* frame = r.ContentSolidBrush(frameColor, .18f * content)) dc->DrawRoundedRectangle(rect, frame, z);
				};
				if (static_cast<int>(i) == ColorButton) { rounded(10 * scale * z, penColor_); return true; }
				if (static_cast<int>(i) == CustomColor)
				{
					// 色轮 + 描边圆环 + 当前笔色核心圆（同浮条“自定义”）。
					r.Png(dc, colorWheel_, UiInheritClass(inh.button.x, inh.button.y));
					const D2D1_ELLIPSE ring{{cx, cy}, 15 * scale * z, 15 * scale * z}, core{{cx, cy}, 10 * scale * z, 10 * scale * z};
					if (auto* frame = r.ContentSolidBrush(frameColor, .18f * content)) dc->DrawEllipse(ring, frame, z);
					if (auto* fill = r.ContentSolidBrush(penColor_, content)) dc->FillEllipse(core, fill);
					if (auto* frame = r.ContentSolidBrush(frameColor, .18f * content)) dc->DrawEllipse(core, frame, z);
				}
				else rounded(static_cast<float>(PaletteSwatchSide / 2) * scale * z, GetPresetColor(static_cast<BarThemePresetColorEnum>(static_cast<int>(i) - SwatchBegin)));
				return true;
			};
			if (options.drawIcon) options.underlay = drawColor;
			else options.content = drawColor;
		}
		if (i >= ThicknessBegin && i < ThicknessBegin + ThicknessCount)
		{
			// 沿用原几何面板的斜向圆头粗细预览；仅保留三档，不叠加数字或精调入口。
			options.content = [&](UIRendering& r, ID2D1DeviceContext* dc, ButtonClass& button, const ButtonVisualInheritance& inh)
			{
				auto* brush = r.ContentSolidBrush(static_cast<COLORREF>(button.name.color.val),
					static_cast<float>(button.name.pct.val * (pressed == static_cast<int>(i) ? 0.70 : 1.0)));
				if (!brush) return false;
				const float z = static_cast<float>(frame_.zoom), scale = static_cast<float>(frame_.pose.scale);
				const float cx = static_cast<float>((inh.button.x + button.button.w.val / 2) * z);
				const float cy = static_cast<float>((inh.button.y + button.button.h.val / 2) * z);
				const float diameter = (std::max)(1.0f, static_cast<float>((std::min)(button.button.w.val, button.button.h.val) * z - 8 * scale * z));
				const float width = (std::min)(diameter, (std::max)(1.0f, static_cast<float>(thicknessPreviewWidths_[i - ThicknessBegin] * scale)));
				// 单次胶囊填充保持半透明按下态一致，避免线身与端点圆重叠加深；还原外层共享按压变换。
				D2D1_MATRIX_3X2_F original; dc->GetTransform(&original);
				dc->SetTransform(D2D1::Matrix3x2F::Rotation(-45, D2D1::Point2F(cx, cy)) * original);
				dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - diameter / 2, cy - width / 2,
					cx + diameter / 2, cy + width / 2), width / 2, width / 2), brush);
				dc->SetTransform(original);
				return true;
			};
		}
		if (static_cast<int>(i) == ringItem_ && i < CategoryCount && !ringFailed_ && ringProgress_ > 0 && ringOpacity_ > 0.000001)
		{
			// 长按进度环：与页码加载环同款路径与描边，从顶边中点顺时针走 0→100%。
			options.content = [&](UIRendering& r, ID2D1DeviceContext* dc, ButtonClass& button, const ButtonVisualInheritance& inh)
			{
				const float scale = static_cast<float>(frame_.pose.scale);
				const float corner = button.button.rw ? static_cast<float>(button.button.rw->val) : static_cast<float>(ButtonCornerRadiusDip) * scale;
				if (!ring_.Draw(dc, inh.button.x, inh.button.y, button.button.w.val, button.button.h.val, corner,
					static_cast<float>(ButtonFrameThicknessDip), scale, static_cast<float>(r.GetFrameZoom()), {0.0, ringProgress_, true},
					r.FrameThemeColor(ThemeColorEnum::IconPrimary), static_cast<float>(ringOpacity_))) ringFailed_ = true;
				return true;
			};
		}
		DrawButtonVisual(renderer, context, b, UiInheritClass(b.button.inhX, b.button.inhY), options);
	};
	context->PushAxisAlignedClip(PixelRect(frame_.categoryPaintClip, frame_.zoom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
	for (size_t i = 0; i < CircleCenter; ++i)
		if (Intersection(frame_.items[i],frame_.categoryClip).Width() > 0) drawButton(i);
	context->PopAxisAlignedClip();
	if (scrollRail_.enable.val)
	{
		renderer.Shape(context,scrollRail_,UiInheritClass(scrollRail_.inhX,scrollRail_.inhY));
		renderer.Shape(context,scrollThumb_,UiInheritClass(scrollThumb_.inhX,scrollThumb_.inhY));
	}
	drawButton(CloseButton);
	for (int i = 0; i < GeometrySegmentCount; ++i) drawButton(SegmentBegin+i);
	for (size_t index = 0; index < AttributeItems.size(); ++index)
	{
		const int item = AttributeItems[index];
		if (item >= 0) drawButton(item);
		else
		{
			auto& divider = *attributeDividers_[-item - 1];
			if (divider.IsVisible()) DrawButtonVisual(renderer, context, divider, UiInheritClass(divider.button.inhX, divider.button.inhY));
		}
	}
	if (parameterOpacity_ > 0.000001 && frame_.parameterClip.Height() > 0)
	{
		renderer.PushPanelOpacity(context, PixelRect(frame_.parameterClip, frame_.zoom), parameterOpacity_);
		context->PushAxisAlignedClip(PixelRect(frame_.parameterClip, frame_.zoom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
		for (size_t i = CircleCenter; i < StyleBegin; ++i) drawButton(i);
		for (int i : {1,2}) { auto& divider = dividers_[i]; if (divider.enable.val) renderer.Shape(context,divider,UiInheritClass(divider.inhX,divider.inhY)); }
		context->PopAxisAlignedClip(); context->PopLayer();
	}
	context->PopAxisAlignedClip(); context->PopLayer();
	if (frame_.paletteVisible && frame_.palette.Width() > 0)
	{
		renderer.SetFrameDiffuseMaskGeometryScale(PaletteWidth / frame_.palette.Width());
		renderer.PushPanelOpacity(context, PixelRect(frame_.palette, frame_.zoom), panel_.Opacity() * paletteMotion_.Opacity());
		renderer.Shape(context, paletteSurface_, UiInheritClass(paletteSurface_.inhX, paletteSurface_.inhY));
		for (int i = SwatchBegin; i <= PaletteClose; ++i) drawButton(static_cast<size_t>(i));
		renderer.SetFrameDiffuseMaskGeometryScale(1 / frame_.pose.scale);
		context->PopLayer();
	}
	if (auxiliaryHintVisible_)
	{
		renderer.PushPanelOpacity(context, PixelRect(frame_.panel, frame_.zoom), panel_.Opacity());
		renderer.Shape(context,auxiliaryHintSurface_,UiInheritClass(auxiliaryHintSurface_.inhX,auxiliaryHintSurface_.inhY));
		renderer.Word(context,auxiliaryHint_,UiInheritClass(auxiliaryHintSurface_.inhX,auxiliaryHintSurface_.inhY),DWRITE_FONT_WEIGHT_NORMAL);
		context->PopLayer();
	}
	renderer.SetFrameDiffuseMaskGeometryScale(1);
}

void BarGeometryAttributePanel::Draw(UIRendering& renderer, ID2D1DeviceContext* context)
{
	DrawVisuals(renderer, context, pressed_);
}

void GeometryAttributeVisuals::PrepareVisuals()
{
	if (!initialized_ || !frame_.visible) return;
	for (auto& button : buttons_)
		if (button && button->IsVisible())
			(void)PrepareButtonVisualInheritance(*button, UiInheritClass(button->button.inhX, button->button.inhY));
	for (auto& divider : attributeDividers_)
		if (divider && divider->IsVisible())
			(void)PrepareButtonVisualInheritance(*divider, UiInheritClass(divider->button.inhX, divider->button.inhY));
}

bool BarGeometryAttributePanel::RegisterVisuals(VisualDirtyRegistry& registry, const BarPanelVisualContext& context)
{
	return GeometryAttributeVisuals::RegisterVisuals(registry, context, pressed_);
}

// 实栏与组件页预览共用的成员登记：pressed 与 DrawVisuals 的按下项同源；drag 为预览拖放状态（实栏不传）。
bool GeometryAttributeVisuals::RegisterVisuals(VisualDirtyRegistry& registry, const BarPanelVisualContext& context,
	const IdtAtomic<int>& pressed, const GeometryVisualDragState& drag)
{
	if (!initialized_) return false;
	const VisualSamplerContext sampler{context.zoom, context.map, {}};
	const IdtAtomic<int>* pressedState = &pressed;
	const auto writeRect = [](VisualStateWriter& out, const EraserAttributeRect& r)
		{ out.Real(r.left); out.Real(r.top); out.Real(r.right); out.Real(r.bottom); };
	// 绘制作用域：面板整体（透明度层 + 裁剪）→ 类别区（裁剪）与参数行区（透明度层 + 裁剪）。
	const auto panel = registry.AddGroup([this, writeRect, context](VisualGroupSample& out)
		{
			out.visible = initialized_ && frame_.visible; if (!out.visible) return;
			if (context.mappingState) context.mappingState(out.state);
			out.state.Real(panel_.Opacity()); writeRect(out.state, frame_.panel); out.state.Real(frame_.pose.scale);
		});
	const auto category = registry.AddGroup([this, writeRect](VisualGroupSample& out)
		{ writeRect(out.state, frame_.categoryClip); }, panel);
	const auto parameter = registry.AddGroup([this, writeRect](VisualGroupSample& out)
		{
			out.visible = parameterOpacity_ > 0.000001 && frame_.parameterClip.Height() > 0; if (!out.visible) return;
			out.state.Real(parameterOpacity_); writeRect(out.state, frame_.parameterClip);
		}, panel);
	enum class Clip { None, Category, Parameter };
	// 按钮：与 Draw 相同的可见条件；裁剪区内的按钮包络与裁剪矩形求交。粗细三档的自绘胶囊与类别长按环作为附加状态。
	const auto addButton = [&](VisualGroupId group, std::shared_ptr<BarButtonClass> button, int index, Clip clip)
		{
			if (!button) return;
			VisualSamplerContext buttonContext = sampler;
			buttonContext.extra = [this, index, pressedState](VisualStateWriter& out)
				{
					if (index >= ThicknessBegin && index < ThicknessBegin + ThicknessCount)
					{
						out.Real(thicknessPreviewWidths_[index - ThicknessBegin]);
						out.Bool(*pressedState == index); out.Real(frame_.pose.scale);
					}
					if (index >= 0 && index < CategoryCount)
					{
						const bool ring = index == ringItem_ && ringProgress_ > 0 && ringOpacity_ > 0.000001;
						out.Bool(ring);
						// 长按环直接读取主题色，主题切换须体现在采样中。
						if (ring) { out.Real(ringProgress_); out.Real(ringOpacity_); out.Real(frame_.pose.scale); out.Color(GetThemeColor(ThemeColorEnum::IconPrimary)); }
						out.BeginVolatile(); out.Bool(ringFailed_); out.EndVolatile();
					}
				};
			auto inner = MakeButtonVisualSampler(*button, std::move(buttonContext));
			(void)registry.Add(group, [this, button, index, clip, context, pressedState, drag, inner = std::move(inner)](VisualSample& out)
				{
					if (!button->IsVisible()) return;
					// 预览拖放：抓起项不画（DrawVisuals 跳过 lifted；附加分割线 index 为 -1，不受影响）。
					if (index >= 0 && drag.lifted && drag.lifted() == index) return;
					if (clip == Clip::Category && Intersection(frame_.items[index], frame_.categoryClip).Width() <= 0) return;
					inner(out);
					// 粗细三档的斜向胶囊经扩展内容绘制，未选中且无悬停时底板、图标、文字都可能不可见而胶囊仍可见：
					// 只要胶囊会被画出（name.pct > 0），就以按钮底板几何单独贡献可见性与包络，并采样胶囊输入。
					if (index >= ThicknessBegin && index < ThicknessBegin + ThicknessCount && button->name.pct.val > 0.0)
					{
						const double zoom = context.zoom ? context.zoom() : 1.0;
						RECT capsule = RenderingAttribute::GetWeigetRect(button->button, zoom);
						Inkeys::UI::UI3::Detail::GrowForPress(capsule, button->pressScale.val);
						if (context.map) capsule = context.map(capsule);
						if (!out.visible) { out.visible = true; out.bounds = capsule; out.state.Real(zoom); }
						else RenderingAttribute::UnionRectInPlace(out.bounds, capsule);
						out.state.Color(button->name.color.val); out.state.Real(button->name.pct.val);
						out.state.Real(button->pressScale.val); WriteVisualState(out.state, button->button);
						out.state.Real(thicknessPreviewWidths_[index - ThicknessBegin]);
						out.state.Bool(*pressedState == index); out.state.Real(frame_.pose.scale);
					}
					// 颜色块与调色层色块全部自绘：底板、图标、文字都可能不可见而色块仍可见，按按钮几何单独贡献可见性与包络。
					if ((index == ColorButton || PaletteItem(index)) && button->name.pct.val > 0.0)
					{
						const double zoom = context.zoom ? context.zoom() : 1.0;
						RECT swatch = RenderingAttribute::GetWeigetRect(button->button, zoom);
						Inkeys::UI::UI3::Detail::GrowForPress(swatch, button->pressScale.val);
						InflateRect(&swatch, 1, 1);
						if (context.map) swatch = context.map(swatch);
						if (!out.visible) { out.visible = true; out.bounds = swatch; out.state.Real(zoom); }
						else RenderingAttribute::UnionRectInPlace(out.bounds, swatch);
						out.state.Real(button->name.pct.val); out.state.Real(button->pressScale.val); WriteVisualState(out.state, button->button);
						if (index == ColorButton || index == CustomColor) out.state.Color(penColor_);
						if (index == CustomColor) WriteVisualState(out.state, colorWheel_);
						out.state.Real(frame_.pose.scale);
					}
					if (!out.visible || clip == Clip::None) return;
					const double zoom = context.zoom ? context.zoom() : 1.0;
					RECT clipRect = IntegerRect(clip == Clip::Category ? frame_.categoryPaintClip : frame_.parameterClip, zoom, 1);
					if (context.map) clipRect = context.map(clipRect);
					RECT bounds{ (std::max)(out.bounds.left, clipRect.left), (std::max)(out.bounds.top, clipRect.top),
						(std::min)(out.bounds.right, clipRect.right), (std::min)(out.bounds.bottom, clipRect.bottom) };
					out.visible = bounds.right > bounds.left && bounds.bottom > bounds.top;
					out.bounds = out.visible ? bounds : RECT{};
				}, "geometry.button" + std::to_string(index));
		};
	(void)registry.Add(panel, MakeVisualSampler(surface_, sampler));
	(void)registry.Add(panel, MakeVisualSampler(dividers_[0], sampler));
	(void)registry.Add(panel, MakeVisualSampler(scrollRail_, sampler));
	(void)registry.Add(panel, [this, context](VisualSample& out)
		{
			// 滑块只在滚动轨道显示时绘制。
			if (!scrollRail_.enable.val || !IsVisuallyDrawn(scrollThumb_)) return;
			const double zoom = context.zoom ? context.zoom() : 1.0;
			out.visible = true;
			out.bounds = RenderingAttribute::GetWeigetRect(scrollThumb_, zoom);
			if (context.map) out.bounds = context.map(out.bounds);
			out.state.Real(zoom); WriteVisualState(out.state, scrollThumb_);
		});
	for (int i = 0; i < CircleCenter; ++i) addButton(category, buttons_[i], i, Clip::Category);
	addButton(panel, buttons_[CloseButton], CloseButton, Clip::None);
	for (int i = 0; i < GeometrySegmentCount; ++i) addButton(panel, buttons_[SegmentBegin + i], SegmentBegin + i, Clip::None);
	for (const int item : AttributeItems)
		if (item >= 0) addButton(panel, buttons_[item], item, Clip::None);
		else addButton(panel, attributeDividers_[-item - 1], -1, Clip::None);
	for (int i = CircleCenter; i < StyleBegin; ++i) addButton(parameter, buttons_[i], i, Clip::Parameter);
	for (int i : {1, 2}) (void)registry.Add(parameter, MakeVisualSampler(dividers_[i], sampler));
	// 调色层：与 DrawVisuals 同一透明度层，底板与色块随开合重绘。
	const auto palette = registry.AddGroup([this, writeRect](VisualGroupSample& out)
		{
			out.visible = frame_.paletteVisible && frame_.palette.Width() > 0; if (!out.visible) return;
			out.state.Real(paletteMotion_.Opacity()); writeRect(out.state, frame_.palette);
		}, panel);
	(void)registry.Add(palette, MakeVisualSampler(paletteSurface_, sampler));
	for (int i = SwatchBegin; i <= PaletteClose; ++i) addButton(palette, buttons_[i], i, Clip::None);
	(void)registry.Add(panel, [this, context](VisualSample& out)
		{
			if (!auxiliaryHintVisible_) return;
			const double zoom = context.zoom ? context.zoom() : 1.0;
			RECT bounds{}; bool visible = false;
			if (IsVisuallyDrawn(auxiliaryHintSurface_)) { visible = true; RenderingAttribute::UnionRectInPlace(bounds, RenderingAttribute::GetWeigetRect(auxiliaryHintSurface_, zoom)); }
			if (IsVisuallyDrawn(auxiliaryHint_)) { visible = true; RenderingAttribute::UnionRectInPlace(bounds, RenderingAttribute::GetWeigetRect(auxiliaryHint_, zoom)); }
			out.visible = visible; if (!visible) return;
			out.bounds = context.map ? context.map(bounds) : bounds;
			out.state.Real(zoom); WriteVisualState(out.state, auxiliaryHintSurface_); WriteVisualState(out.state, auxiliaryHint_);
		});
	return true;
}

PanelRegion GeometryAttributePresentation::HitRegion() const
{
	const double radius = BarMainBarCornerRadiusDip * pose.scale;
	return {{panel.left, panel.top, panel.right, panel.bottom}, radius, radius,
		PanelHitGeometry::RoundedWithPixelTolerance, zoom};
}

void BarGeometryAttributePanel::UpdatePanelFrame(bool open)
{
	panel_.SetExternalState(open, motion_.Geometry(), frame_.opacity);
	const int padding = GeometryPadding(frame_.pose.scale, frame_.zoom);
	RECT bounds = IntegerRect(frame_.panel, frame_.zoom, padding);
	if (frame_.paletteVisible) RenderingAttribute::UnionRectInPlace(bounds, IntegerRect(frame_.palette, frame_.zoom, padding));
	panel_.SetCandidate(bounds, frame_.HitRegion(), frame_.visible);
}
RECT BarGeometryAttributePanel::Bounds() const { return panel_.CandidateBounds(); }
RECT BarGeometryAttributePanel::CapacityBounds() const noexcept { return capacityBounds_; }
RECT BarGeometryAttributePanel::MotionBounds() const noexcept { return motionBounds_; }
void BarGeometryAttributePanel::CommitPresented() { std::lock_guard lock(presentationMutex_); presented_ = frame_; panel_.CommitPresented(); }
GeometryAttributePresentation BarGeometryAttributePanel::PresentationSnapshot() const { std::lock_guard lock(presentationMutex_); return presented_; }
std::array<RECT,2> BarGeometryAttributePanel::PresentedRegions() const
{
	std::lock_guard lock(presentationMutex_);
	return {panel_.PresentedInteractionBounds(), presented_.paletteVisible ? IntegerRect(presented_.palette, presented_.zoom, 0) : RECT{}};
}
void BarGeometryAttributePanel::Close(BarUISetClass& owner)
{
	owner.barState.geometryAttribute = false; ResetPointerFeedback(); scrollRequest_ = 0; StopCarousel();
	// 调色层随面板收起；形状来源的取色器由渲染侧可用条件（形状面板已关）统一收尾。
	paletteOpen_ = false;
}
std::optional<EraserAttributeRect> BarGeometryAttributePanel::CustomColorAnchor() const
{
	if (lastCustomColor_.Width() <= 0) return std::nullopt;
	return lastCustomColor_;
}
bool BarGeometryAttributePanel::ResetPointerFeedback()
{
	bool holding = false;
	{
		// 取消或捕获丢失即中止长按，包括已提交后的续包；不选中也不固定。
		std::lock_guard lock(holdMutex_);
		holding = holdItem_ >= 0; ResetHoldLocked();
	}
	const bool changed = hovered_ >= 0 || pressed_ >= 0 || scrollDragging_ || holding;
	hovered_ = -1; pressed_ = -1; scrollDragging_ = false; pressCancelled_ = true; return changed;
}
// 调用方持有面板呈现锁和布局提交锁，确保两份代次在动作期间都不会改变。
bool BarGeometryAttributePanel::PressOrderIsCurrent(const BarButtonSetClass& buttons, int item) const
{
	const auto list = GeometryPressList(item);
	if (list == PanelListId::Count) return true;
	const auto index = static_cast<size_t>(list);
	return pressOrderRevision_ == presented_.orderRevisions[index]
		&& pressOrderRevision_ == buttons.panelLayoutRevisions[index];
}
bool BarGeometryAttributePanel::Execute(BarUISetClass& owner, int item, std::uint64_t revision, ShapeToolbarCategory category, bool* accepted)
{
	if (item < 0 || item >= GeometryControlCount || StateModeTransitionRevision() != revision) return false;
	if (item < CategoryCount)
	{
		const auto preset = ShapeCategoryCatalog()[item].preset;
		if (!preset || ShapeCategoryCatalog()[item].category != category || categoryRequest_ != static_cast<int>(category)) return false;
		SetShapeToolPresetIfRevision(*preset, revision);
	}
	else if (item == CircleCenter || item == CircleBox) SetShapeCircleModeIfRevision(item == CircleCenter ? CreationMode::CenterRadius : CreationMode::Drag, revision);
	else if (item >= SidesBegin && item < AuxBegin) SetShapePolygonSidesIfRevision(item - SidesBegin + 3, revision);
	else if (item >= AuxBegin && item < GeometryTriangleModeBegin)
	{
		const auto current = GetStateModeVersionedSnapshot();
		if (current.revision != revision) return false;
		const auto bit = AuxiliaryBits[item-AuxBegin];
		SetShapeAuxiliaryIfRevision(bit,(GetShapeAuxiliary(current.state) & bit) == Auxiliary::None,revision);
	}
	else if (item >= GeometryTriangleModeBegin && item <= GeometryTrapezoidMode)
	{
		const auto current = GetStateModeVersionedSnapshot(); if (current.revision != revision) return false;
		const auto tool = GetShapeToolSpec(current.state);
		if (item == GeometryTrapezoidMode && (tool.preset == PresetKind::Prism || tool.preset == PresetKind::Pyramid)) SetShapeRightSolidIfRevision(!tool.rightSolid,revision);
		else SetShapePlanarConstraintIfRevision(item == GeometryTrapezoidMode ? (tool.constraint == PlanarConstraint::Isosceles ? PlanarConstraint::Free : PlanarConstraint::Isosceles) : static_cast<PlanarConstraint>(item-GeometryTriangleModeBegin),revision);
	}
	else if (item >= SegmentBegin && item < SegmentEnd)
	{
		categoryRequest_ = static_cast<int>(GeometryPages[item-SegmentBegin].category); scrollRequest_ = 0; ResetPointerFeedback(); StopCarousel();
	}
	else if (item == ColorButton)
	{
		// 再次点击颜色块收起调色层，连带收起其打开的取色器。
		const bool opening = !paletteOpen_.load(); paletteOpen_ = opening;
		if (!opening && owner.barState.drawAttributeBar.colorPickerOpen && owner.barState.drawAttributeBar.colorPickerForGeometry)
			owner.ToggleGeometryColorPicker(presented_.below);
	}
	// 预设色写统一笔色（软笔、硬笔与之后的形状共用），不改已画形状；调色层保持打开，同浮条。
	else if (item >= SwatchBegin && item < CustomColor)
	{
		// 写笔色不会推进工具切换版本，直接以带版本校验的写入结果判定是否接受。
		const bool applied = ApplyBarPenColorIfRevision(owner, GetPresetColor(static_cast<BarThemePresetColorEnum>(item - SwatchBegin)), revision);
		if (accepted) *accepted = applied;
		return true;
	}
	else if (item == CustomColor) owner.ToggleGeometryColorPicker(presented_.below);
	else if (item == PaletteClose) paletteOpen_ = false;
	else if (item >= StyleBegin && item < PatternBegin) SetShapeFillModeIfRevision(static_cast<draw3::shapes::FillMode>(item - StyleBegin), revision);
	else if (item >= PatternBegin && item < ThicknessBegin) SetShapeLinePatternIfRevision(static_cast<LinePattern>(item - PatternBegin), revision);
	else if (item >= ThicknessBegin && item < ThicknessBegin + ThicknessCount) ApplyBarThicknessPresetIfRevision(owner, item - ThicknessBegin, revision);
	else if (item == CloseButton) Close(owner);
	// 其余工具选项即使重复选择也推进 revision，不能把面板消费消息当作按钮成功。
	if (accepted) *accepted = item == CloseButton || item == PaletteClose || (item >= SegmentBegin && item < SegmentEnd) || item == ColorButton || item == CustomColor
		|| StateModeTransitionRevision() == revision + 1;
	return true;
}
namespace
{
	// 插件看到的按钮 ID：列表与键。图形的键就是目录里的 key，面板各页各成一个列表。
	std::pair<std::string_view, std::string> GeometryPluginKey(int item)
	{
		constexpr std::array<std::string_view, 3> pages{ "Regular", "Solid", "CoordinateFunction" };
		constexpr std::array<std::string_view, 3> pageLists{ "geometry.regular", "geometry.solid", "geometry.coordinateFunction" };
		constexpr std::array<std::string_view, 3> auxiliaries{ "AuxiliaryCenter", "AuxiliaryFoci", "AuxiliaryDiagonals" };
		constexpr std::array<std::string_view, 3> constraints{ "TriangleFree", "TriangleIsosceles", "TriangleEquilateral" };
		constexpr std::array<std::string_view, 3> styles{ "Outline", "Fill", "OutlineFill" };
		constexpr std::array<std::string_view, 4> patterns{ "Solid", "Dashed", "Dotted", "DashDot" };
		constexpr std::array<std::string_view, 3> widths{ "Fine", "Medium", "Coarse" };
		static_assert(static_cast<int>(PlanarConstraint::Free) == 0 && static_cast<int>(PlanarConstraint::Isosceles) == 1
			&& static_cast<int>(PlanarConstraint::Equilateral) == 2);
		if (item < CategoryCount) return { pageLists[static_cast<int>(ShapeCategoryCatalog()[item].category)], std::string(GeometryCategoryKeys[item]) };
		if (item == CircleCenter) return { "geometry.options", "CircleCenter" };
		if (item == CircleBox) return { "geometry.options", "CircleBounds" };
		if (item < AuxBegin) return { "geometry.options", "Sides" + std::to_string(item - SidesBegin + 3) };
		if (item < GeometryTriangleModeBegin) return { "geometry.options", std::string(auxiliaries[item - AuxBegin]) };
		if (item < GeometryTrapezoidMode) return { "geometry.options", std::string(constraints[item - GeometryTriangleModeBegin]) };
		if (item == GeometryTrapezoidMode) return { "geometry.options", "Regularize" };
		if (item < PatternBegin) return { "geometry.styles", std::string(styles[item - StyleBegin]) };
		if (item < ThicknessBegin) return { "geometry.patterns", std::string(patterns[item - PatternBegin]) };
		if (item < CloseButton) return { "geometry.thickness", std::string(widths[item - ThicknessBegin]) };
		if (item == CloseButton) return { "geometry", "Close" };
		if (item < SegmentEnd) return { "geometry.pages", std::string(pages[item - SegmentBegin]) };
		if (item == ColorButton) return { "geometry.palette", "Open" };
		if (item < CustomColor) return { "geometry.palette", "Color" + std::to_string(item - SwatchBegin + 1) };
		if (item == CustomColor) return { "geometry.palette", "Custom" };
		return { "geometry.palette", "Close" };
	}
	int GeometryItemForPluginId(std::string_view id)
	{
		for (int item = 0; item < GeometryControlCount; ++item)
		{
			const auto [list, key] = GeometryPluginKey(item);
			if (id.size() == list.size() + 1 + key.size() && id.starts_with(list) && id[list.size()] == '/' && id.ends_with(key)) return item;
		}
		return -1;
	}
}
void BarGeometryAttributePanel::AppendPluginElements(BarUISetClass& owner, const StateModeClass& state, bool shapeTool, bool usable,
	Inkeys::Plugin::UiElementSet& set) const
{
	const bool open = owner.barState.geometryAttribute && shapeTool && !owner.barState.fold;
	const bool palette = open && paletteOpen_;
	if (open) set.openPanels |= Inkeys::Plugin::UiPanelGeometry;
	const auto tool = GetShapeToolSpec(state);
	const auto fill = GetShapeFillMode(state);
	const auto auxiliary = GetShapeAuxiliary(state);
	const auto pattern = GetShapeStyle(state).linePattern;
	const auto page = static_cast<ShapeToolbarCategory>(categoryRequest_.load());
	const COLORREF color = GetPenColor(state) & 0x00FFFFFF;
	// 参数行、样式行随当前图形出现，条件与 ResolveGeometryRows 相同。
	const bool circle = tool.preset == PresetKind::Circle, polygon = GetToolCapabilities(tool.preset).regularSides;
	const bool triangle = tool.preset == PresetKind::Triangle;
	const bool rightSolid = tool.preset == PresetKind::Prism || tool.preset == PresetKind::Pyramid;
	const bool trapezoid = tool.preset == PresetKind::Trapezoid || rightSolid;
	const bool showStyle = !OpenPreset(tool.preset), showStroke = !showStyle || fill != draw3::shapes::FillMode::Fill;
	const int sidesCount = rightSolid ? 6 : GeometrySidesCount;
	// 参数行只在正显示当前图形所在的那一页时出现。
	bool toolInPage = false;
	for (const auto& category : ShapeCategoryCatalog()) toolInPage |= category.preset == tool.preset && category.category == page;
	const auto add = [&](int item)
	{
		bool visible = open, enabled = usable && shapeTool, selected = false;
		std::uint32_t extra = Inkeys::Plugin::UiElementFixed;
		if (item < CategoryCount)
		{
			const auto& category = ShapeCategoryCatalog()[item];
			visible &= category.category == page;
			enabled &= category.preset.has_value(); // 还没有实现的图形显示为灰色
			selected = category.preset == tool.preset;
			if (category.preset && !IsAlwaysPinnedShapePreset(*category.preset)) extra |= Inkeys::Plugin::UiElementLongPress;
		}
		else if (item < StyleBegin)
		{
			const bool auxiliaryOption = item >= AuxBegin && item < GeometryTriangleModeBegin;
			const bool available = item == CircleCenter || item == CircleBox ? circle
				: item < AuxBegin ? polygon && item - SidesBegin < sidesCount
				: auxiliaryOption ? showStroke && (SupportedAuxiliary(tool.preset) & AuxiliaryBits[item - AuxBegin]) != Auxiliary::None
				: item < GeometryTrapezoidMode ? triangle : trapezoid;
			visible &= available && toolInPage;
			enabled &= available;
			selected = available && (item == CircleCenter ? tool.creationMode == CreationMode::CenterRadius
				: item == CircleBox ? tool.creationMode == CreationMode::Drag
				: item < AuxBegin ? tool.sides == static_cast<unsigned>(item - SidesBegin + 3)
				: auxiliaryOption ? (auxiliary & AuxiliaryBits[item - AuxBegin]) != Auxiliary::None
				: item == GeometryTrapezoidMode ? (rightSolid ? tool.rightSolid : tool.constraint == PlanarConstraint::Isosceles)
				: tool.constraint == static_cast<PlanarConstraint>(item - GeometryTriangleModeBegin));
		}
		else if (item < PatternBegin)
		{
			// 面板上只有描边与填充两个按钮，第三种样式没有按钮。
			if (item >= StyleBegin + 2) return;
			visible &= showStyle; enabled &= showStyle;
			selected = showStyle && (static_cast<int>(fill) == item - StyleBegin || fill == draw3::shapes::FillMode::OutlineAndFill);
		}
		else if (item < CloseButton)
		{
			visible &= showStroke; enabled &= showStroke;
			selected = item < ThicknessBegin ? static_cast<int>(pattern) == item - PatternBegin
				: IsBarThicknessPresetSelected(PenModeSelectEnum::IdtPenSoftPen, item - ThicknessBegin, owner.barStyle.dpiZoom, state);
		}
		// 其余只用来切页、开合下一层或关闭，要求所在的层已经展开；调色层里的预设色除外。
		else if (item >= SwatchBegin && item < CustomColor)
		{
			visible = palette;
			selected = color == (GetPresetColor(static_cast<BarThemePresetColorEnum>(item - SwatchBegin)) & 0x00FFFFFF);
		}
		else if (item == CustomColor || item == PaletteClose)
		{
			visible = palette; enabled &= palette;
			selected = item == CustomColor && !IsBarPresetColor(color);
		}
		else
		{
			enabled &= open;
			selected = item == ColorButton ? palette : item != CloseButton && GeometryPages[item - SegmentBegin].category == page;
		}
		const auto [list, key] = GeometryPluginKey(item);
		AddPluginElement(set, list, key, GeometryConstraintLabel(item, tool, rightSolid), visible, enabled, selected, extra);
	};
	// 图形与页签按用户排好的顺序，其余按面板上的顺序。
	const auto order = owner.barButtonSet.ReadPanelLayout();
	const auto& layout = order ? *order : Inkeys::config.GetPanelLayout();
	for (const auto& pageKey : layout[PanelListId::GeometryPages])
		for (int tab = 0; tab < GeometrySegmentCount; ++tab)
			if (GeometryPages[tab].key == std::string_view(pageKey)) add(SegmentBegin + tab);
	for (const auto& entry : GeometryPages)
		for (const auto& key : layout[entry.list])
			if (const int item = GeometryItemForKey(entry.list, key); item >= 0) add(item);
	for (int item = CategoryCount; item < SegmentBegin; ++item) add(item);
	for (int item = SegmentEnd; item < GeometryControlCount; ++item) add(item);
}
bool BarGeometryAttributePanel::ExecutePlugin(BarUISetClass& owner, std::string_view id, bool longPress)
{
	const int item = GeometryItemForPluginId(id);
	if (item < 0 || !owner.CanExecuteInputAction("geometry-plugin")) return false;
	const auto revision = StateModeTransitionRevision();
	if (longPress)
	{
		const auto preset = item < CategoryCount ? ShapeCategoryCatalog()[item].preset : std::nullopt;
		if (!preset) return false;
		const bool changed = ToggleShapeToolPinIfRevision(*preset, revision);
		owner.UpdateRendering();
		return changed || StateModeTransitionRevision() == revision + 1;
	}
	// 图形不要求停在它所在的那一页，直接选用；其他按钮与指针走同一个入口。
	bool accepted = false;
	if (item < CategoryCount)
	{
		const auto preset = ShapeCategoryCatalog()[item].preset;
		accepted = preset && (SetShapeToolPresetIfRevision(*preset, revision) || StateModeTransitionRevision() == revision + 1);
	}
	else
	{
		std::scoped_lock lock(presentationMutex_, owner.barButtonSet.layoutCommitMutex);
		(void)Execute(owner, item, revision, presented_.category, &accepted);
	}
	owner.UpdateRendering();
	return accepted;
}
bool BarGeometryAttributePanel::Pointer(BarUISetClass& owner, const ExMessage& message, bool cancelled, bool contactPointer, bool* accepted)
{
	if (accepted) *accepted = false;
	if (cancelled) { const bool owned = ResetPointerFeedback(); if (owned) owner.UpdateRendering(false); return owned; }
	GeometryAttributePresentation f; PanelFrame panelFrame;
	{ std::lock_guard lock(presentationMutex_); f = presented_; panelFrame = panel_.Presented(); }
	if (!f.visible && pressed_ < 0 && !scrollDragging_) return false;
	const double x = message.x / f.zoom, y = message.y / f.zoom;
	const bool inPalette = f.paletteVisible && Contains(f.palette, x, y);
	const bool inside = inPalette || owner.PanelOwnsPoint(BarPanelId::GeometryAttribute, panelFrame, message.x, message.y);
	const auto currentState = GetStateModeVersionedSnapshot();
	const bool ownsTool = owner.barState.geometryAttribute && currentState.state.StateModeSelect == StateModeSelectEnum::IdtShape;
	if (scrollDragging_)
	{
		// 捕获丢失、业务切换、工作区/倍率变化都结束旧拖动；旧轨道不可解释新的指针坐标。
		const bool valid = ownsTool && f.visible && f.acceptsInput && currentState.revision == scrollRevision_
			&& f.workArea == scrollGesture_.workArea && f.scrollTrack == scrollGesture_.scrollTrack && f.scrollMaximum == scrollGesture_.scrollMaximum
			&& f.zoom == scrollGesture_.zoom && f.pose.scale == scrollGesture_.pose.scale;
		if (!valid) { ResetPointerFeedback(); owner.UpdateRendering(false); return true; }
		if (message.message == WM_MOUSEMOVE || message.message == WM_LBUTTONUP)
		{
			const double travel = scrollGesture_.scrollTrack.Height() - scrollGesture_.scrollThumb.Height();
			if (travel > 0) scrollRequest_ = (std::clamp)(scrollDragOffset_ + (y-scrollDragY_)*f.scrollMaximum/travel,0.0,f.scrollMaximum);
			if (message.message == WM_LBUTTONUP) scrollDragging_ = false;
			owner.UpdateRendering(false); return true;
		}
		return true;
	}
	// 形状来源的取色器浮在面板之上：落在取色器内的指针交给取色器阶段，面板不受理也不显示悬停。
	const bool geometryPicker = owner.barState.drawAttributeBar.colorPickerOpen && owner.barState.drawAttributeBar.colorPickerForGeometry;
	if (geometryPicker && pressed_ < 0 && owner.IsPresentedPanelAt(BarPanelId::ColorPicker, message.x, message.y))
	{
		if (hovered_ >= 0) { hovered_ = -1; owner.UpdateRendering(false); }
		return false;
	}
	// 调色层打开时只受理层内色块；层外控件不穿透到层下（层下的网格与属性行此时不可点）。
	if (message.message == WM_MOUSEWHEEL)
	{
		if (ownsTool && f.acceptsInput && f.scrollMaximum > 0 && (Contains(f.categoryClip,x,y) || Contains(f.scrollTrack,x,y)))
		{
			// 同一worker连续滚轮累积目标，不依赖尚未呈现的动画位置；先撤销可能的按钮按下。
			ResetPointerFeedback(); StopCarousel();
			scrollRequest_ = (std::clamp)((std::clamp)(scrollRequest_.load(),0.0,f.scrollMaximum)
				- static_cast<double>(message.wheel)/WHEEL_DELTA*(categoryLayoutSizeMode_ == BarSizeMode::Compact
					? ButtonOneSideDip + ResolveBarSizeMetrics(BarSizeMode::Compact).gap : ButtonTwoSideDip+ButtonGapDip),0.0,f.scrollMaximum);
			owner.UpdateRendering(false);
		}
		return inside;
	}
	// 取色器或调色层打开时，按下（含滚动轨）先只收起最上一层，不触发下层控件（同浮条）；
	// 面板外按下收起后照常交给主栏等后续阶段（与绘制属性取色器的外按规则一致）。
	if ((message.message == WM_LBUTTONDOWN || message.message == WM_LBUTTONDBLCLK)
		&& (geometryPicker || (paletteOpen_ && !inPalette && !(inside && HitTestButton(f.hits[ColorButton], x, y)))))
	{
		if (geometryPicker) owner.ToggleGeometryColorPicker(f.below);
		else paletteOpen_ = false;
		(void)ResetPointerFeedback(); owner.UpdateRendering(false);
		return inside;
	}
	if ((message.message == WM_LBUTTONDOWN || message.message == WM_LBUTTONDBLCLK)
		&& ownsTool && f.acceptsInput && Contains(f.scrollTrack,x,y))
	{
		ResetPointerFeedback(); StopCarousel(); scrollDragging_ = true;
		scrollGesture_ = f; scrollRevision_ = currentState.revision; scrollDragY_ = y; scrollDragOffset_ = f.scrollOffset;
		if (!Contains(f.scrollThumb,x,y))
		{
			const double travel = f.scrollTrack.Height()-f.scrollThumb.Height();
			if (travel > 0) scrollDragOffset_ = (std::clamp)((y-f.scrollTrack.top-f.scrollThumb.Height()/2)*f.scrollMaximum/travel,0.0,f.scrollMaximum);
			scrollRequest_ = scrollDragOffset_;
		}
		owner.UpdateRendering(false); return true;
	}
	const bool scrollPending = abs((std::clamp)(scrollRequest_.load(),0.0,f.scrollMaximum)-f.scrollOffset) > 0.000001;
	// 禁用行仍占据已呈现区域，不能让瞄准退场属性的点击穿透到重叠类别。
	bool blockedByRow = false;
	if (inside && !inPalette) for (int item = CircleCenter; item < CloseButton; ++item)
	{
		const auto rect = item < StyleBegin ? Intersection(f.items[item],f.parameterClip) : f.items[item];
		blockedByRow |= f.hits[item].visible && !f.hits[item].enabled && Contains(rect,x,y);
	}
	int hit = -1;
	if (inside && !blockedByRow && f.acceptsInput && categoryRequest_ == static_cast<int>(f.category)) for (size_t i = 0; i < f.hits.size(); ++i)
		if ((PaletteItem(static_cast<int>(i)) || i == PaletteClose) == inPalette && !(i < CategoryCount && scrollPending) && HitTestButton(f.hits[i],x,y)) { hit = static_cast<int>(i); break; }
	if (message.message == WM_MOUSEMOVE)
	{
		if (pressed_ >= 0 && hit != pressed_) pressCancelled_ = true;
		// 移出按钮或超出移动阈值即中止长按；短按仍按原规则判定。
		bool cancelHold = pressed_ >= 0 && hit != pressed_;
		{
			std::lock_guard lock(holdMutex_);
			const double slop = HoldMoveSlopDip * f.zoom;
			cancelHold |= holdItem_ >= 0 && (abs(message.x - holdOrigin_.x) > slop || abs(message.y - holdOrigin_.y) > slop);
			// 进度环已出现后中止：本次按下整体作废，抬起不能退化成短按选中。
			if (cancelHold && holdItem_ >= 0 && !holdCommitted_ && holdProgress_.Sample(std::chrono::steady_clock::now()).visible) pressCancelled_ = true;
		}
		if (cancelHold && CancelHold()) owner.UpdateRendering(false);
		const int hover = pressed_ >= 0 ? -1 : hit;
		if (hovered_ != hover || pressed_ >= 0) { hovered_ = hover; owner.UpdateRendering(false); }
		return inside || pressed_ >= 0;
	}
	if (message.message == WM_LBUTTONDOWN || message.message == WM_LBUTTONDBLCLK)
	{
		const auto state = GetStateModeVersionedSnapshot();
		{
			std::lock_guard lock(presentationMutex_);
			const int item = owner.barState.geometryAttribute && state.state.StateModeSelect == StateModeSelectEnum::IdtShape ? hit : -1;
			pressed_ = item;
			pressRevision_ = state.revision; pressCancelled_ = false; hovered_ = -1;
			const auto list = GeometryPressList(item);
			if (list != PanelListId::Count) pressOrderRevision_ = f.orderRevisions[static_cast<size_t>(list)];
			// 只有可选择的图形类别参与长按固定，期限由交互 owner 的 ConsumeHoldWake 推进。
			std::lock_guard holdLock(holdMutex_);
			ResetHoldLocked();
			holdItem_ = item >= 0 && item < CategoryCount && ShapeCategoryCatalog()[item].preset ? item : -1;
			HoldProgressConfig config;
			config.delay = HoldRingDelay; config.duration = HoldCommitDelay - HoldRingDelay;
			config.curve = HoldProgressCurve::EaseInOutCubic;
			holdProgress_.Start(std::chrono::steady_clock::now(), config); ++holdSerial_; holdOrigin_ = {message.x, message.y};
		}
		if (pressed_ >= 0) StopCarousel();
		owner.UpdateRendering(false);
		return inside;
	}
	if (message.message == WM_LBUTTONUP)
	{
		// Up 可能先于到期唤醒被处理：已到提交期限则先按长按提交。
		const bool actionCurrent = owner.CanExecuteInputAction("geometry-release");
		if (actionCurrent) (void)ConsumeHoldWake(owner, std::chrono::steady_clock::now());
		int pressed;
		bool executed = false, activated = false;
		{
			std::scoped_lock lock(presentationMutex_, owner.barButtonSet.layoutCommitMutex);
			pressed = pressed_; pressed_ = -1;
			bool holdConsumed;
			{
				// 完成后的抬起不再触发短按；进度环出现后未满即抬起视为中止。
				std::lock_guard holdLock(holdMutex_);
				holdConsumed = holdCommitted_ || (holdItem_ >= 0 && holdProgress_.Sample(std::chrono::steady_clock::now()).visible);
				ResetHoldLocked();
			}
			if (actionCurrent && !holdConsumed && pressed >= 0 && hit == pressed && !pressCancelled_ && owner.barState.geometryAttribute
				&& PressOrderIsCurrent(owner.barButtonSet, pressed))
			{
				activated = true;
				executed = Execute(owner, pressed, pressRevision_, presented_.category, accepted);
			}
		}
		// 认定短按点击即激活反馈（锁外通知）；Execute 的业务结果不影响反馈。
		if (activated) Inkeys::UI::UI3::NotifyActivation();
		// 接触输入和鼠标都等待新的 Move 恢复悬停，释放回弹不被 hover 抢占。
		hovered_ = -1;
		if (pressed >= 0) owner.UpdateRendering(executed);
		return inside || pressed >= 0;
	}
	return inside;
}
// 小尺寸悬停提示：取渲染线程已应用的悬停按钮名称；分割线与颜色块不提示。
std::wstring BarGeometryAttributePanel::HoverHintText() const
{
	const int appliedHover = hoverVisual_.Applied();
	if (!motion_.Visible() || appliedHover < 0 || appliedHover >= static_cast<int>(buttons_.size())) return {};
	const auto& button = buttons_[appliedHover];
	if (!button || !button->IsVisible() || button->preset == BarButtonPresetEnum::Divider) return {};
	auto text = button->name.content.GetTar();
	return text.starts_with(L"__color") ? std::wstring{} : text;
}
