module;
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <d2d1_1helper.h>
#include <dwrite_1.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

module Inkeys.UI.Bar;
import :ContentInstance;
import :Main;
import :MainContent;
import :DrawAttribute;
import :Theme;
import :Layout;
import Inkeys.UI.Bar.PenPreviewMotion;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.UI.Bar.EraserAttributeMotion;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.Bar.MainLayoutPolicy;
import Inkeys.UI.Bar.A2;
import Inkeys.UI.UI3.FramePacing;
import Inkeys.UI.UI3.AnimationRange;
import Inkeys.UI.UI3.PanelMotion;
import Inkeys.UI.UI3.Material;
import Inkeys.Other.Config;

using namespace Inkeys::UI::UI3;
extern const double BarDrawAttributeSurfaceOpacity;
extern const double BarDrawAttributeCompactWidth;
extern const double BarDrawAttributeCompactScale;
extern const double BarDrawAttributeCompactHeight;
extern const double BarDrawAttributePenTypeLeft;
extern const double BarDrawAttributePenTypeExtensionDividerX;
extern const double BarButtonHoverFadeDur;
extern const double BarThicknessSliderThumbAnimationDur;
extern const double BarThicknessSliderThumbMorphExitOpacity;
extern const double BarThicknessFineDialTransitionDur;
extern const double BarThicknessSliderThumbCenterDiameter;
extern const double BarThicknessTooltipIconSize;
extern const double BarThicknessTooltipTitleFontSize;
extern const double BarThicknessTooltipBodyFontSize;
extern const double BarThicknessPreviewPopupAnimationDur;
extern const double BarThicknessPreviewPopupThumbGap;
extern const double BarThicknessPreviewPopupPadding;
extern const double BarThicknessPreviewNumberFontSize;
extern const double BarGeometryAttributeDividerCursorLightIntensity;
extern const double BarMorePanelGap;
extern const double BarMorePanelAnchorGap;
extern const double BarMorePanelPadding;
extern const double BarMorePanelCloseSideWidth;
extern const double BarMorePanelSeparatorGap;
extern const double BarMorePanelCompactScale;
extern const double BarMorePanelCompactWidth;
extern const double BarMorePanelCompactHeight;

namespace Inkeys::UI::Bar
{
	namespace
	{
		struct MoreGridSize { double width, height, gridHeight; };

		MoreGridSize MeasureMoreGrid(const BarButtonListLayout& packed, double moreGap)
		{
			const int subColumns = packed.subColumns, totalRows = packed.totalRows;
			const bool showDivider = packed.showDivider;
			constexpr double one = ButtonOneSideDip;
			double contentWidth = subColumns * one
				+ max(0, subColumns - 1) * moreGap;
			double gridHeight = totalRows * one
				+ max(0, totalRows - 1) * moreGap
				+ (showDivider ? BarMorePanelSeparatorGap : 0.0);
			double panelWidth = contentWidth + BarMorePanelPadding * 2.0
				+ BarMorePanelCloseSideWidth;
			double panelHeight = BarMorePanelPadding * 2.0 + gridHeight;
			return {panelWidth, panelHeight, gridHeight};
		}
	}

	namespace
	{
		UiAnimationAdvanceResultClass AdvanceMoreLayout(MoreLayoutMotion& layout,
			const BarButtonListLayout& packed, BarSizeMode sizeMode, bool visible,
			const UiAnimationAdvanceContextClass& tick)
		{
			const bool compact = sizeMode == BarSizeMode::Compact;
			const auto& metrics = ResolveBarSizeMetrics(sizeMode);
			const double gap = compact ? metrics.gap : BarMorePanelGap;
			const double step = ButtonOneSideDip + (compact ? metrics.gap : ButtonGapDip);
			const auto size = MeasureMoreGrid(packed, gap);
			const bool direct = !layout.initialized || !visible || !tick.animationEnabled;
			const UiCurveSpecClass curve{UiCurveEnum::EaseOutCubic, UiCurveEnum::EaseOutCubic, 0, false};
			UiAnimationAdvanceResultClass result;
			const auto update = [&](UiValueClass& value, double target, bool settle)
			{
				if (settle)
				{
					result.changed |= value.val != target;
					value.SetDirect(target);
					return;
				}
				UiSetLayoutPositionTarget(value, target, UiDefaultOperationDur, false, curve);
				if (UiHoldOnZeroDt(tick)) { result.active |= !value.IsSame(); return; }
				const auto advanced = UiAdvanceAnimation(value, tick);
				result.changed |= advanced.changed;
				result.active |= advanced.active;
			};
			update(layout.width, size.width, direct);
			update(layout.height, size.height, direct);
			const double explicitHeight = packed.explicitRows > 0
				? packed.explicitRows * ButtonOneSideDip + (packed.explicitRows - 1) * gap : 0.0;
			update(layout.dividerY, explicitHeight + (gap + BarMorePanelSeparatorGap) / 2.0, direct);
			update(layout.dividerOpacity, packed.showDivider ? 1.0 : 0.0, direct);
			std::unordered_set<BarButtonClass*> present;
			for (const auto& placement : packed.placements)
			{
				auto* button = placement.button.get();
				if (!button) continue;
				present.insert(button);
				auto& slot = layout.slots[button];
				const bool joining = slot.button.lock() != placement.button;
				if (joining)
				{
					slot.button = placement.button;
					slot.opacity.SetDirect(0.0);
				}
				// 先推进未缩放、未翻向的槽位，主栏移动或面板开合时仍可沿原轨迹补位。
				const double width = button->size == ButtonSizeEnum::oneTwo ? 10.0
					: placement.columnSpan == 2 ? ButtonTwoSideDip : ButtonOneSideDip;
				const double height = placement.rowSpan == 2 ? ButtonTwoSideDip : ButtonOneSideDip;
				update(slot.x, BarMorePanelPadding + placement.column * step + width / 2.0, direct || joining);
				update(slot.y, placement.row * step + height / 2.0
					+ (packed.showDivider && placement.forced ? BarMorePanelSeparatorGap : 0.0), direct || joining);
				update(slot.opacity, 1.0, direct);
			}
			std::erase_if(layout.slots, [&](const auto& entry) { return !present.contains(entry.first); });
			layout.initialized = true;
			return result;
		}

	}

	static void ApplyMoreLayout(MoreChrome chrome, BarButtonClass* moreButton, UiShapeClass& body,
		const BarButtonListLayout& packed, BarSizeMode sizeMode, const MoreLayoutMotion& layout,
		UiValueClass& progress, UiValueClass& opacity, bool open, bool side,
		double windowWidth, double windowHeight, double frameZoom, std::optional<MoreSideLimit> limit,
		bool dark, bool closePressed, IdtAtomic<ButtonHoverStageEnum>& closeHover, UIRendering& labelRenderer,
		std::optional<double> viewportMargin, std::optional<double> surfaceOpacity)
	{
		auto [panel, divider, close, closeSvg, pressScale, capacity, moreMotion] = chrome;
		const auto& sizeMetrics = ResolveBarSizeMetrics(sizeMode);
		const auto& placements = packed.placements;
		constexpr double one = ButtonOneSideDip;
		const bool compactMore = sizeMode == BarSizeMode::Compact;
		const double panelWidth = layout.width.val;
		const double panelHeight = layout.height.val;
		const double gridHeight = panelHeight - 2.0 * BarMorePanelPadding;
		double compactWidth = BarMorePanelCompactWidth;
		double compactHeight = BarMorePanelCompactHeight;
		double rawProgress = static_cast<double>(progress.val);
		double opacityProgress = clamp(
			static_cast<double>(opacity.val), 0.0, 1.0);
		bool settleHiddenButtonVisuals = !open
			&& progress.IsSame() && opacity.IsSame()
			&& rawProgress <= 0.000001;
		// 根面板从 More 按钮中心的紧凑态展开，和绘制属性/几何面板共享锚点语义。
		double scale = max(0.01, BarMorePanelCompactScale
			+ (1.0 - BarMorePanelCompactScale) * rawProgress);
		// 字号取整只看面板展开态，不追逐每帧 SetDirect 的当前尺寸，也不取收起端紧凑倍率：
		// 否则约 2px 的收起目标取整误差会以另一条曲线插值，造成展开到位后放大、收起时偏小。
		// 后续用户展开倍率落地时，scale 公式的展开端与此处同取该倍率。
		const double fontTargetScale = 1.0;
		double logicalWindowWidth = frameZoom > 0.0
			? static_cast<double>(windowWidth) / frameZoom : panelWidth;
		double logicalWindowHeight = frameZoom > 0.0
			? static_cast<double>(windowHeight) / frameZoom : panelHeight;
		double anchorX = moreButton
			? moreButton->button.inhX + moreButton->button.w.val / 2.0
			: logicalWindowWidth / 2.0;
		double anchorY = moreButton
			? moreButton->button.inhY + moreButton->button.h.val / 2.0
			: logicalWindowHeight / 2.0;
		const auto expandedCenter = [&](double width, double height)
		{
			// 非居中底栏：面板不越过主按钮外侧边，未越过时仍以 More 按钮居中；窗口夹取在其后。
			double expandedAnchorX = anchorX;
			if (limit)
				expandedAnchorX = ClampBarAttributePanelLeft(anchorX - width / 2.0, width,
					limit->left, limit->right, limit->side) + width / 2.0;
			double expandedCenterX = clamp(expandedAnchorX,
				BarMorePanelPadding + width / 2.0,
				max(BarMorePanelPadding + width / 2.0,
					logicalWindowWidth - BarMorePanelPadding - width / 2.0));
			double direction = side ? 1.0 : -1.0;
			// 大尺寸相对 More 按钮边缘留 12；小尺寸与其他属性窗一致，相对主栏边缘留同一间隙。
			double expandedCenterY = anchorY + direction * (compactMore
				? body.h.val / 2.0 + sizeMetrics.attachedGap + height / 2.0
				: (moreButton ? moreButton->button.h.val / 2.0 : 35.0)
					+ BarMorePanelAnchorGap + height / 2.0);
			expandedCenterY = clamp(expandedCenterY,
				BarMorePanelPadding + height / 2.0,
				max(BarMorePanelPadding + height / 2.0,
					logicalWindowHeight - BarMorePanelPadding - height / 2.0));
			return std::pair{expandedCenterX, expandedCenterY};
		};
		const auto [expandedCenterX, expandedCenterY] = expandedCenter(panelWidth, panelHeight);
		if (capacity) *capacity = {};
		if (moreMotion) *moreMotion = {};
		// SetDirect 只留下当前采样。透明首帧也从真实开合轨迹和网格目标求界。
		// 同帧撤回请求可能仍留有时长。进度恰好穿过目标时，用同段透明度区分仍在播放和已落定。
		const bool moving = !progress.IsSame() || (progress.dur > 0 && !opacity.IsSame());
		if ((capacity || moreMotion) && (moving
			|| (open && (layout.width.val != layout.width.tar || layout.height.val != layout.height.tar))))
		{
			const auto width = UiPredictRange(layout.width);
			const auto height = UiPredictRange(layout.height);
			if (moreMotion)
			{
				// 各轴展开尺寸越大，限位后的两边只向外移动。用最大尺寸重新求中心，避免在固定边补出空白。
				const auto [x, y] = expandedCenter(width.maximum, height.maximum);
				*moreMotion = UiPanelEnvelope({x - width.maximum/2, y - height.maximum/2,
					x + width.maximum/2, y + height.maximum/2}, anchorX, anchorY,
					compactWidth, compactHeight, UiPanelMotionRange(progress));
			}
			if (capacity)
			{
				const auto range = UiPanelReservationRange(progress);
				const double dx = width.maximum - width.minimum, dy = height.maximum - height.minimum;
				const auto bounds = UiPanelEnvelope({expandedCenterX - panelWidth/2, expandedCenterY - panelHeight/2,
					expandedCenterX + panelWidth/2, expandedCenterY + panelHeight/2}, anchorX, anchorY,
					compactWidth, compactHeight, range);
				// 网格变化时中心也会随贴边限位移动，按全段尺寸差覆盖两侧。
				const double peak = max(abs(range.minimum), abs(range.maximum));
				*capacity = {bounds.left - dx*peak, bounds.top - dy*peak,
					bounds.right + dx*peak, bounds.bottom + dy*peak};
			}
		}
		double panelCenterX = anchorX
			+ (expandedCenterX - anchorX) * rawProgress;
		double panelCenterY = anchorY
			+ (expandedCenterY - anchorY) * rawProgress;
		double displayWidth = max(1.0,
			compactWidth + (panelWidth - compactWidth) * rawProgress);
		double displayHeight = max(1.0,
			compactHeight + (panelHeight - compactHeight) * rawProgress);
		if (viewportMargin)
		{
			// Back 曲线可能越过终点，按本帧实际尺寸给预览阴影留足空间。
			const double left = *viewportMargin + displayWidth/2, top = *viewportMargin + displayHeight/2;
			panelCenterX = std::clamp(panelCenterX,left,(std::max)(left,logicalWindowWidth-left));
			panelCenterY = std::clamp(panelCenterY,top,(std::max)(top,logicalWindowHeight-top));
		}
		panel->x.SetDirect(panelCenterX);
		panel->y.SetDirect(panelCenterY);
		panel->w.SetDirect(displayWidth);
		panel->h.SetDirect(displayHeight);
		panel->rw->SetDirect(8.0 * scale);
		panel->rh->SetDirect(8.0 * scale);
		panel->ft->SetDirect(scale);
		panel->fill->SetDirect(GetThemeColor(ThemeColorEnum::Surface));
		panel->frame->SetDirect(GetThemeColor(ThemeColorEnum::SurfaceFrame));
		panel->pct.SetDirect(surfaceOpacity.value_or(BarDrawAttributeSurfaceOpacity) * opacityProgress);
		panel->framePct->SetDirect(0.18 * opacityProgress);
		panel->UpInh(UiInheritClass(
			panelCenterX - displayWidth / 2.0,
			panelCenterY - displayHeight / 2.0));
		// 子内容围绕完整面板中心统一缩放，避免紧凑态被非等比的根面板宽高拉偏。
		auto ScalePanelContentX = [&](double logicalX)
			{
				return panelCenterX + (logicalX - panelWidth / 2.0) * scale;
			};
		auto ScalePanelContentY = [&](double logicalY)
			{
				return panelCenterY + (logicalY - panelHeight / 2.0) * scale;
			};
		double panelCenterInMainBarX = moreButton
			? moreButton->button.x.val + panelCenterX - anchorX
			: panelCenterX
				- body.inhX;
		double panelCenterInMainBarY = moreButton
			? moreButton->button.y.val + panelCenterY - anchorY
			: panelCenterY
				- body.inhY;

		close->w.SetDirect(30.0 * scale);
		close->h.SetDirect(30.0 * scale);
		close->rw->SetDirect(4.0 * scale);
		close->rh->SetDirect(4.0 * scale);
		// X 位于按钮区域右侧窄栏的右上角，关闭时不增加面板高度。
		close->x.SetDirect(ScalePanelContentX(
			panelWidth - BarMorePanelCloseSideWidth / 2.0));
		close->y.SetDirect(ScalePanelContentY(
			BarMorePanelPadding + 15.0));
		// 图标透明度继续跟随面板进度，按钮入口只接管背景反馈。
		Inkeys::UI::UI3::RetargetFixedButtonVisual(dark,
			{*close, nullptr, nullptr, &pressScale, &closeHover},
			open, true, false, closePressed, UiDefaultOperationDur);
		close->UpInh(UiInheritClass(
			close->x.val - close->w.val / 2.0,
			close->y.val - close->h.val / 2.0));
		closeSvg->x.SetDirect(close->x.val);
		closeSvg->y.SetDirect(close->y.val);
		closeSvg->SetWH(18.0 * scale, 18.0 * scale);
		closeSvg->color1->SetDirect(GetThemeColor(ThemeColorEnum::IconPrimary));
		closeSvg->pct.SetDirect(opacityProgress);
		closeSvg->UpInh(UiInheritClass(
			closeSvg->x.val - closeSvg->w.val / 2.0,
			closeSvg->y.val - closeSvg->h.val / 2.0));

		const double dividerLogicalY = layout.dividerY.val;
		double dividerPhysicalY = side
			? gridHeight - dividerLogicalY : dividerLogicalY;
		// 分割线忽略 X 侧栏，直接延伸到面板两侧的等距内边距。
		divider->w.SetDirect(
			(panelWidth - BarMorePanelPadding * 2.0) * scale);
		divider->h.SetDirect(scale);
		divider->x.SetDirect(ScalePanelContentX(panelWidth / 2.0));
		divider->y.SetDirect(ScalePanelContentY(
			BarMorePanelPadding + dividerPhysicalY));
		divider->pct.SetDirect(0.30 * opacityProgress * layout.dividerOpacity.val);
		divider->UpInh(UiInheritClass(
			divider->x.val - divider->w.val / 2.0,
			divider->y.val - divider->h.val / 2.0));

		for (const auto& placement : placements)
		{
			BarButtonClass* button = placement.button.get();
			if (!button) continue;
			double width = (placement.columnSpan == 2 ? ButtonTwoSideDip : one);
			double height = (placement.rowSpan == 2 ? ButtonTwoSideDip : one);
			if (button->size == ButtonSizeEnum::oneTwo) width = 10.0;
			const auto& slot = layout.slots.at(button);
			const double logicalX = slot.x.val;
			const double logicalY = slot.y.val;
			const double localCenterY = BarMorePanelPadding + (side ? gridHeight - logicalY : logicalY);
			// 始终保存主栏局部坐标：收起后按钮缩在 More 入口下方，补位时不会从远端飘入。
			button->button.x.SetDirect(panelCenterInMainBarX
				+ (logicalX - panelWidth / 2.0) * scale);
			button->button.y.SetDirect(panelCenterInMainBarY
				+ (localCenterY - panelHeight / 2.0) * scale);
			if (button->size == ButtonSizeEnum::oneTwo)
			{
				button->button.w.SetDirect(width * scale);
				button->button.h.SetDirect(height * scale);
				button->icon.pct.SetDirect(0.0); button->name.pct.SetDirect(0.0);
				continue;
			}
			const auto kind = button->size == ButtonSizeEnum::oneOne
				? ButtonVisualLayoutKind::StandardOneOne
				: button->size == ButtonSizeEnum::twoOne
					? ButtonVisualLayoutKind::StandardTwoOne : ButtonVisualLayoutKind::StandardTwoTwo;
			const auto visualMetrics = ResolveButtonVisualMetrics(kind);
			const double labelSize = button->LabelFontSize(visualMetrics.primaryFontSizeDip);
			UI3::ConfigureButtonVisualTargets(*button, kind, UiDefaultOperationDur, scale, true,
				nullopt, fontTargetScale, labelSize, button->preset == BarButtonPresetEnum::Geometry
					&& visualMetrics.primarySlotWidthDip > 4 && labelSize > 0 ? &labelRenderer : nullptr);
			const bool enabled = button->state->state != WidgetState::Disable;
			const bool selected = button->state->state == WidgetState::Selected;
			UI3::RetargetButtonInteractionVisual(dark, *button, open,
				enabled, selected, UiDefaultOperationDur);
			if (settleHiddenButtonVisuals)
			{
				button->button.fill->SetDirect(GetThemeColor(selected
					? ThemeColorEnum::SelectedFill : ThemeColorEnum::PressedFill));
				const COLORREF color = GetThemeColor(selected
					? ThemeColorEnum::Accent : ThemeColorEnum::TextPrimary);
				const COLORREF iconColor = GetThemeColor(selected
					? ThemeColorEnum::Accent : ThemeColorEnum::IconPrimary);
				button->button.frame->SetDirect(color);
				if (button->icon.color1) button->icon.color1->SetDirect(iconColor);
				if (button->icon.color2) button->icon.color2->SetDirect(iconColor);
				button->name.color.SetDirect(color);
			}
			const double contentOpacity = opacityProgress * slot.opacity.val * (enabled ? 1.0 : GetThemeDisabledContentOpacity());
			button->icon.pct.SetDirect(contentOpacity);
			button->name.pct.SetDirect(button->size == ButtonSizeEnum::oneOne ? 0.0 : contentOpacity);
			button->lastDrawX = button->button.x.val;
			button->lastDrawY = button->button.y.val;
		}
	}

	UiAnimationAdvanceResultClass PositionContentMore(MoreChrome chrome, BarButtonClass* moreButton, UiShapeClass& body,
		const BarMoreButtonSnapshotClass& snapshot, BarSizeMode sizeMode, MoreLayoutMotion& layout,
		const UiAnimationAdvanceContextClass& tick, UiValueClass& progress, UiValueClass& opacity, bool open, bool side,
		double windowWidth, double windowHeight, double frameZoom, std::optional<MoreSideLimit> limit,
		bool dark, bool closePressed, IdtAtomic<ButtonHoverStageEnum>& closeHover, UIRendering& labelRenderer,
		std::optional<double> viewportMargin, std::optional<double> surfaceOpacity)
	{
		const auto packed = ResolveBarButtonListLayout(snapshot.explicitMore, BarButtonListLayoutKind::GroupedGrid,
			snapshot.forcedOverflow, sizeMode);
		const auto changed = AdvanceMoreLayout(layout, packed, sizeMode, open && progress.val > 0, tick);
		ApplyMoreLayout(chrome, moreButton, body, packed, sizeMode, layout, progress, opacity, open, side,
			windowWidth, windowHeight, frameZoom, limit, dark, closePressed, closeHover, labelRenderer,
			viewportMargin, surfaceOpacity);
		return changed;
	}

	void DrawContentBody(UIRendering& renderer, ID2D1DeviceContext* dc, Panel& panel, UiShapeClass& body,
		const std::vector<std::shared_ptr<BarButtonClass>>& buttons, const std::vector<BarMainButtonLayoutEntry>& layout,
		RECT* bounds, double idleFade, const D2D1_RECT_F* excludedFrame)
	{
		renderer.SetResidentIdleFade(idleFade);
		panel.BindFrame(body);
		const auto drawFrame = [&] { panel.DrawFrame(renderer, dc, UiInheritClass(body.inhX, body.inhY), bounds, true); };
		if (!excludedFrame) drawFrame();
		else
		{
			// 该区域稍后由调用方在浮层之上补画；这里画四块互不重叠的补集，投影和柔光不会叠两次。
			constexpr float outside = 65536.0F;
			const auto& r = *excludedFrame;
			for (const D2D1_RECT_F& clip : { D2D1::RectF(-outside, -outside, outside, r.top), D2D1::RectF(-outside, r.top, r.left, r.bottom),
				D2D1::RectF(r.right, r.top, outside, r.bottom), D2D1::RectF(-outside, r.bottom, outside, outside) })
			{
				dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
				drawFrame();
				dc->PopAxisAlignedClip();
			}
		}

		// 退场按钮先画，收拢时由仍可见的前驱覆盖，不改变列表与命中顺序。
		// 主栏图标/文字属于常驻内容，受用户内容透明度控制；选中底板等形状不受影响。
		renderer.SetResidentContentOpacity(renderer.ResidentContentOpacity());
		for (const bool visible : { false, true })
		{
			size_t layoutIndex = 0;
			for (const auto& button : buttons)
			{
				if (!button) continue;
				const bool frameVisible = layout.at(layoutIndex++).visible;
				if (frameVisible != visible) continue;
				const auto inherit = button->button.Inherit(UiInheritEnum::CenterFromTopLeft,
					body);
				DrawButtonVisual(renderer, dc, *button, inherit);
			}
		}
		renderer.SetResidentContentOpacity(1.0);
		renderer.SetResidentIdleFade(0);
	}

	void DrawContentMore(UIRendering& renderer, ID2D1DeviceContext* dc, Panel& panel, MoreChrome chrome,
		UiShapeClass& body, const BarMoreButtonSnapshotClass& buttons, RECT* bounds)
	{
		auto [morePanel, moreDivider, moreClose, moreCloseSvg, press, capacity, moreMotion] = chrome;
		panel.BindFrame(*morePanel);
		panel.DrawFrame(renderer, dc,
			UiInheritClass(morePanel->inhX, morePanel->inhY),
			bounds, true);
		if (moreDivider && moreDivider->pct.val > 0.000001)
			renderer.Shape(dc, *moreDivider,
				UiInheritClass(moreDivider->inhX,
					moreDivider->inhY));

		auto DrawMoreButton = [&](BarButtonClass* button)
			{
				if (!button || button->icon.pct.val <= 0.000001) return;
				UiInheritClass buttonInherit = button->button.Inherit(
					UiInheritEnum::CenterFromTopLeft,
					body);
				DrawButtonVisual(renderer, dc,
					*button, buttonInherit);
			};
		for (const shared_ptr<BarButtonClass>& button :
			buttons.explicitMore)
			DrawMoreButton(button.get());
		for (const shared_ptr<BarButtonClass>& button :
			buttons.forcedOverflow)
			DrawMoreButton(button.get());

		if (moreClose && moreCloseSvg)
			Inkeys::UI::UI3::DrawFixedButtonVisual(renderer, dc,
				{*moreClose, moreCloseSvg, nullptr, &press},
				{UiInheritClass(moreClose->inhX, moreClose->inhY),
					UiInheritClass(moreCloseSvg->inhX, moreCloseSvg->inhY), UiInheritClass(0.0, 0.0), std::nullopt});
	}

	void DrawContentHint(UIRendering& renderer, ID2D1DeviceContext* dc, const BarHoverHintRect& r,
		const std::wstring& text, double frameZoom, double light, std::optional<UiShapeClass>& shape,
		FormatCache& cache, IDWriteFontCollection* fonts)
	{
		// 提示按传入的系统 DIP 倍率绘制，与宿主帧缩放（主栏/预览缩放）无关：
		// 临时切换渲染器的形状缩放与字号取整目标，绘制后恢复，避免污染宿主后续内容。
		const double hostZoom = renderer.GetFrameZoom(), hostFontTargetZoom = renderer.GetFontTargetZoom();
		renderer.SetFrameZoom(frameZoom);
		renderer.SetFontTargetZoom(frameZoom);
		const double radius = BarHoverHintCornerRadiusDip;
		auto& surface = shape.emplace(0.0, 0.0, (r.right - r.left) / frameZoom, (r.bottom - r.top) / frameZoom,
			radius, radius, ButtonFrameThicknessDip,
			renderer.FrameThemeColor(ThemeColorEnum::Surface), renderer.FrameThemeColor(ThemeColorEnum::SurfaceFrame));
		surface.enable.Initialization(true);
		surface.pct.Initialization(BarMainBarFillOpacity);
		surface.framePct = UiPctClass(renderer.FrameSurfaceOpacity(BarMainBarFrameOpacity));
		surface.themeSurface = true;
		surface.lightMaterial = light;
		renderer.Shape(dc, surface, UiInheritClass(r.left / frameZoom, r.top / frameZoom));
		IDWriteTextFormat* hintFormat = cache.GetFormat(
			renderer.GetFontFamily(), renderer.ResolveFontSize(dc,
				Inkeys::UI::Bar::BarHoverHintFontSizeDip * frameZoom, Inkeys::UI::Bar::BarHoverHintFontSizeDip),
			fonts, DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, renderer.GetTextLocale(),
			DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
		if (auto hintBrush = renderer.GetFrameSolidColorBrush(dc,
			renderer.FrameThemeColor(ThemeColorEnum::TextPrimary), 1.0); hintBrush && hintFormat)
			(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(dc), dc)->DrawTextW(
				text.c_str(), static_cast<UINT32>(text.size()), hintFormat,
				D2D1::RectF(static_cast<FLOAT>(r.left), static_cast<FLOAT>(r.top),
					static_cast<FLOAT>(r.right), static_cast<FLOAT>(r.bottom)),
				hintBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
		renderer.SetFrameZoom(hostZoom);
		renderer.SetFontTargetZoom(hostFontTargetZoom);
	}

	namespace
	{
		using ButtonPtr = std::shared_ptr<BarButtonClass>;
		bool Contains(D2D1_RECT_F r, D2D1_POINT_2F p)
		{
			return p.x >= r.left && p.x <= r.right && p.y >= r.top && p.y <= r.bottom;
		}
		bool IsPanelHit(PreviewHitKind kind)
		{
			return kind == PreviewHitKind::PanelItem || kind == PreviewHitKind::PanelSurface
				|| kind == PreviewHitKind::PanelControl;
		}
		BarButtonPresetEnum PanelPreset(PreviewPanel panel)
		{
			switch (panel)
			{
			case PreviewPanel::Draw: return BarButtonPresetEnum::Draw;
			case PreviewPanel::Geometry: return BarButtonPresetEnum::Geometry;
			case PreviewPanel::Eraser: return BarButtonPresetEnum::Eraser;
			default: return BarButtonPresetEnum::Select;
			}
		}
		bool SamePosition(Position a, Position b) { return a.segment == b.segment && a.index == b.index; }
		ButtonPtr Clone(const BarButtonClass& prototype)
		{
			auto b = std::make_shared<BarButtonClass>(prototype);
			b->state = &b->localState;
			b->clickFunc = {};
			b->hoverStage = ButtonHoverStageEnum::None;
			b->pressScale.SetDirect(1);
			return b;
		}
		void RetargetPressScale(UiValueClass& scale, bool pressed)
		{
			scale.SetTar(pressed ? ButtonPressScale : 1.0, UiDefaultOperationDur, std::nullopt, false,
				pressed ? ButtonPressCurve() : ButtonReleaseCurve());
		}
		// 组件页预览展开面板（绘制/橡皮/形状属性与 More）的底板透明度：与预览主栏的默认填充相同
		// （Dark 0.80 / Light 0.92）；实栏弹出面板仍为 95%（桌面上需要更高可读性）。
		// 测试与实栏逐像素对照时换回实栏值，只比内容，不比这一处有意的差异（见 PreviewTestAccess::MatchDesktopPanelSurface）。
		std::optional<double> panelSurfaceOpacityForTest;
		double PreviewPanelSurfaceOpacity()
		{
			return panelSurfaceOpacityForTest.value_or(ThemeMaterial::DefaultResidentFillOpacity(GetThemeLightWeight()));
		}
		// 预览按钮的对账操作集：与 UI3::ButtonHoverOps 相同，另按按下位重设按压倍率（原 Press/ReleasePress 的直接写法）。
		struct PreviewButtonHoverOps
		{
			BarButtonClass& button;
			bool Enter() const noexcept { return UI3::StartButtonHoverVisual(button); }
			bool Leave(UI3::HoverLeave mode) const noexcept { return UI3::ApplyHoverLeave(button, mode); }
			void Press(bool pressed) const
			{
				UI3::SetButtonPressedVisual(button, pressed);
				RetargetPressScale(button.pressScale, pressed);
			}
		};
		D2D1_RECT_F Pixels(const UiShapeClass& shape, double scale)
		{
			return D2D1::RectF(static_cast<float>(shape.inhX * scale), static_cast<float>(shape.inhY * scale),
				static_cast<float>((shape.inhX + shape.w.val) * scale), static_cast<float>((shape.inhY + shape.h.val) * scale));
		}

		EraserAttributeRect EraserRect(D2D1_RECT_F r, double scale = 1)
		{
			return {r.left / scale, r.top / scale, r.right / scale, r.bottom / scale};
		}
		D2D1_RECT_F Pixels(EraserAttributeRect r, double scale)
		{
			return D2D1::RectF(float(r.left * scale), float(r.top * scale), float(r.right * scale), float(r.bottom * scale));
		}
		// 预览面板横向限位（实栏不使用）：面板不宽于主栏时左右端夹在主栏两端内，否则以主栏中心居中。
		// 返回把面板从 left 平移到限位位置的偏移。
		double PreviewPanelShift(double left, double width, double barLeft, double barRight)
		{
			if (width >= barRight - barLeft) return (barLeft + barRight - width) / 2 - left;
			return std::clamp(left, barLeft, barRight - width) - left;
		}
		// 预览面板纵向不设限（向上越界由相机预留与宿主越界绘制承担）。
		constexpr double PreviewPanelUnbounded = 1.0e6;
		// 面板插入线：line 为零宽/零高的线段，area 为该线在本列表中的候选带（所在行或所在列）。
		// 宿主在指针所在的候选带里沿线的法向取最近一条，即“偏向哪侧插哪侧”，面板内不再有互换。
		void PushPanelGap(std::vector<PreviewPanelGap>& gaps, PanelListId list, std::size_t index,
			EraserAttributeRect line, EraserAttributeRect area, EraserAttributeRect clip, double zoom)
		{
			area = IntersectEraserRect(area, clip);
			if (area.Width() <= 0 || area.Height() <= 0) return;
			gaps.push_back({{list, index}, D2D1::Point2F(float(line.left * zoom), float(line.top * zoom)),
				D2D1::Point2F(float(line.right * zoom), float(line.bottom * zoom)), Pixels(area, zoom)});
		}
		// 收拢后的可见位置 j 换回抓起前的插入下标（j 越过抓起项时补回其占位）。
		std::size_t PanelGapIndex(std::size_t j, std::optional<std::size_t> lifted)
		{
			return lifted && j > *lifted ? j + 1 : j;
		}
		// 单行（竖线）或单列（vertical：横线）列表，相邻项中缝为插入线，两端各外扩半格。
		// 有抓起项时其余项收拢、末端空出一格（面板尺寸不变）：候选带末端延伸到空格外沿再加半个间距，悬停在空位上即插到末尾。
		void BuildPanelLineGaps(std::vector<PreviewPanelGap>& gaps, PanelListId list, const std::vector<EraserAttributeRect>& slots,
			std::optional<std::size_t> lifted, bool vertical, double gap, EraserAttributeRect clip, double zoom)
		{
			if (slots.empty()) return;
			const auto& first = slots.front();
			const auto& last = slots.back();
			double low = vertical ? first.left : first.top, high = vertical ? first.right : first.bottom;
			for (const auto& slot : slots)
			{
				low = (std::min)(low, vertical ? slot.left : slot.top);
				high = (std::max)(high, vertical ? slot.right : slot.bottom);
			}
			const double half = ((vertical ? first.Height() : first.Width()) + gap) / 2;
			const double tail = lifted ? (vertical ? last.Height() : last.Width()) + gap * 1.5 : half;
			const auto area = vertical ? EraserAttributeRect{low, first.top - half, high, last.bottom + tail}
				: EraserAttributeRect{first.left - half, low, last.right + tail, high};
			for (std::size_t j = 0; j <= slots.size(); ++j)
			{
				const double at = vertical
					? (j == 0 ? first.top - gap / 2 : j == slots.size() ? last.bottom + gap / 2 : (slots[j - 1].bottom + slots[j].top) / 2)
					: (j == 0 ? first.left - gap / 2 : j == slots.size() ? last.right + gap / 2 : (slots[j - 1].right + slots[j].left) / 2);
				PushPanelGap(gaps, list, PanelGapIndex(j, lifted), vertical ? EraserAttributeRect{low, at, high, at}
					: EraserAttributeRect{at, low, at, high}, area, clip, zoom);
			}
		}
		// 行优先多行网格（绘制颜色、形状分类）：每条线只占所在行；换行处上一行行尾与下一行行首各有一条同下标的线。
		void BuildPanelGridGaps(std::vector<PreviewPanelGap>& gaps, PanelListId list, const std::vector<EraserAttributeRect>& slots,
			std::optional<std::size_t> lifted, std::size_t columns, double gap, EraserAttributeRect clip, double zoom)
		{
			if (slots.empty() || columns == 0) return;
			const std::size_t count = slots.size();
			const double half = (slots.front().Width() + gap) / 2;
			double left = slots.front().left, right = slots.front().right;
			for (const auto& slot : slots)
			{
				left = (std::min)(left, slot.left);
				right = (std::max)(right, slot.right);
			}
			const auto push = [&](std::size_t j, std::size_t row, double x)
			{
				const auto& r = slots[row];
				PushPanelGap(gaps, list, PanelGapIndex(j, lifted), {x, r.top, x, r.bottom},
					{left - half, r.top - gap / 2, right + half, r.bottom + gap / 2}, clip, zoom);
			};
			for (std::size_t j = 0; j < count; ++j)
			{
				push(j, j, slots[j].left - gap / 2);
				if (j > 0 && j % columns == 0) push(j, j - 1, slots[j - 1].right + gap / 2);
			}
			push(count, count - 1, slots[count - 1].right + gap / 2);
		}
		struct PreviewDrawPanel
		{
			using Shape = BarUISetShapeEnum;
			using Svg = BarUISetSvgEnum;
			using Word = BarUISetWordEnum;
			using Control = DrawAttributeControlId;
			enum class Action : std::size_t { Curve = 100, Extension, Menu, Annotation, Overflow, CloseHelp };
			using Help = PreviewDrawHelp;
			struct Button
			{
				UiValueClass scale{1};
				IdtAtomic<ButtonHoverStageEnum> hover = ButtonHoverStageEnum::None;
				IdtAtomic<bool> pressed = false;
				DrawAttributeControl View() { return {&scale, &hover, &pressed}; }
			};
			struct ToolMotion
			{
				UiValueClass morph{0}, shell{0}, core{0}, outer{0}, whiteMix{0}, width{0};
				UiValueClass number{0}, normalized{0};
				std::array<UiValueClass, 3> circle;
				BarLaserPreviewPhase laserPhase = BarLaserPreviewPhase::NonLaserStable;
				double targetWidthPx = 0;

			} tool;
			DrawAttributeParts::Shapes shapes;
			DrawAttributeParts::Svgs svgs;
			DrawAttributeParts::Words words;
			DrawAttributeParts::Pngs pngs;
			std::array<Button, 11> swatches;
			std::array<Button, static_cast<std::size_t>(Control::Count)> buttons;
			std::array<UiValueClass, 3> extension;
			Panel surface{"PreviewDrawAttribute"};
			BarPenPreviewRenderer renderer;
			DrawAttributePaint paint;
			DrawAttributeTargetStyle style{true, {}, [](ThemeColorEnum role) { return GetThemeColor(role); }};
			UiValueClass menu{0}, slider{0}, track{0}, thumbOpacity{0}, thumbScale{0.75};
			UiValueClass widthPopup{0}, numberInside{0}, overflow{0};
			struct HelpVisual
			{
				Help kind;
				Panel panel;
				UiValueClass progress{0}, closeScale{1};
				DrawAttributeHelpSize size;
				std::wstring title;
				bool closeVisible = false;
			};
			HelpVisual annotationHelp{Help::Annotation, Panel{"PreviewDrawAnnotationHelp"}};
			HelpVisual overflowHelp{Help::Overflow, Panel{"PreviewDrawOverflowHelp"}};
			Help shownHelp = Help::None;
			DrawAttributeWidthPopupGeometry widthPopupGeometry;
			D2D1_SIZE_F measuredWidthSize{};
			std::wstring measuredWidth;
			UiTimelineClass timeline;
			UiInheritClass origin{0.0, 0.0};
			D2D1_RECT_F lastBody{}, lastAnchor{};
			std::optional<PanelLayoutValues> order;
			std::optional<Shape> lifted, pressed, hovered;
			UI3::HoverTargetReconciler<int> hoverVisual{-1}; // 已施加悬停的面板项（Shape 序号，-1 为无）
			// 抓起项的列表身份；放下或回位后由 joining 在新槽直接出现并播放加入动画。
			std::optional<PanelItemRef> liftedRef;
			std::optional<Shape> joining;
			std::vector<PreviewHit> itemHits;
			PenModeSelectEnum menuPen = PenModeSelectEnum::IdtPenSoftPen;
			PanelListId thicknessList = PanelListId::DrawThicknessBrush;
			std::wstring thicknessFormat;
			bool initialized = false, wasOpen = false, wasBelow = false, menuBelow = false;
			bool menuWasOpen = false, sliderLocked = false, overflowHint = false, changingSide = false, priming = false;
			std::uint64_t language = 0;

			DrawAttributeParts Parts() { return {shapes, svgs, words, pngs}; }
			DrawAttributeFeedback Feedback()
			{
				DrawAttributeFeedback view;
				for (std::size_t i = 0; i < swatches.size(); ++i) view.swatches[i] = swatches[i].View();
				for (std::size_t i = 0; i < buttons.size(); ++i) view.controls[i] = buttons[i].View();
				return view;
			}
			// UI3 自动脏区：与实栏同一登记入口的采样来源（部件、反馈与绘制输入均取本面板，与 hooks.draw/drawOverlay 同源）。
			// 预览没有保持提示、拖动标志与拨盘相位，这些输入保留默认值；没有取色器，不登记。
			DrawAttributeVisualSource VisualSource()
			{
				DrawAttributeVisualSource source{Parts(), Feedback()};
				source.extension = &extension;
				source.color = [this](ThemeColorEnum role) { return style.color(role); };
				source.origin = [this]() -> std::optional<UiInheritClass>
				{
					if (!initialized) return std::nullopt;
					return origin;
				};
				source.read = [this](DrawAttributeVisualInput& in)
				{
					in.paint = paint;
					in.sliderNormalized = tool.normalized.val;
					in.numberInside = numberInside.val;
					in.sliderCenterDiameter = BarThicknessSliderThumbCenterDiameter;
					in.thumbOpacity = thumbOpacity.val;
					in.thumbScale = thumbScale.val;
					in.popup = widthPopupGeometry;
					in.popupProgress = widthPopup.val;
					in.popupTarget = widthPopup.tar;
				};
				source.hidden = [this] { return lifted; };
				source.help = {{{&annotationHelp.closeScale, &annotationHelp.progress}, {&overflowHelp.closeScale, &overflowHelp.progress}}};
				return source;
			}
			static PenModeSelectEnum Pen(PenToolSelectionEnum tool)
			{
				switch (tool)
				{
				case PenToolSelectionEnum::HardPen: return PenModeSelectEnum::IdtPenHardPen;
				case PenToolSelectionEnum::Highlighter: return PenModeSelectEnum::IdtPenHighlighter1;
				default: return PenModeSelectEnum::IdtPenSoftPen;
				}
			}
			static std::size_t FamilyIndex(PenToolSelectionEnum tool)
			{
				return tool == PenToolSelectionEnum::Laser ? 2 : tool == PenToolSelectionEnum::Highlighter ? 1 : 0;
			}
			// 槽 11 为调色盘入口：预览不展开颜色选择，选中时以主题强调色作为自定义色显示。
			static COLORREF SwatchColor(std::size_t index)
			{
				return index >= 11 ? GetThemeColor(ThemeColorEnum::Accent) : GetPresetColor(static_cast<BarThemePresetColorEnum>(index));
			}
			static COLORREF SandboxColor(const PreviewPanelSandbox& sandbox)
			{
				return SwatchColor(sandbox.drawColors[FamilyIndex(sandbox.pen)]);
			}
			static Shape Swatch(std::size_t i) { return static_cast<Shape>(static_cast<int>(Shape::DrawAttributeBar_ColorSelect1) + i); }
			static Shape SwatchFeedback(std::size_t i) { return static_cast<Shape>(static_cast<int>(Shape::DrawAttributeBar_ColorSelect1Feedback) + i); }
			static constexpr std::array penShapes{Shape::DrawAttributeBar_Brush2, Shape::DrawAttributeBar_Laser,
				Shape::DrawAttributeBar_Highlight1, Shape::DrawAttributeBar_Brush1, Shape::DrawAttributeBar_SoftPen};
			static constexpr std::array widthShapes{Shape::DrawAttributeBar_ThicknessFine, Shape::DrawAttributeBar_ThicknessMedium,
				Shape::DrawAttributeBar_ThicknessCoarse, Shape::DrawAttributeBar_ThicknessAdjust};
			static constexpr std::array toolKeys{PenToolSelectionEnum::Laser, PenToolSelectionEnum::Highlighter,
				PenToolSelectionEnum::HardPen, PenToolSelectionEnum::SoftPen};
			static constexpr std::array buttonShapes{Shape::DrawAttributeBar_ColorSelect12, Shape::DrawAttributeBar_Laser,
				Shape::DrawAttributeBar_Highlight1, Shape::DrawAttributeBar_Brush1, Shape::DrawAttributeBar_SoftPen,
				Shape::DrawAttributeBar_PenTypeExtensionHit, Shape::DrawAttributeBar_ThicknessFine,
				Shape::DrawAttributeBar_ThicknessMedium, Shape::DrawAttributeBar_ThicknessCoarse, Shape::DrawAttributeBar_ThicknessAdjust,
				Shape::DrawAttributeBar_PenTypeMenuFreeLine};

			static std::span<const std::string> List(const std::optional<PanelLayoutValues>& values, PanelListId id)
			{
				static const auto defaults = []
				{
					PanelLayoutValues v;
					for (std::size_t i = 0; i < v.lists.size(); ++i) v.lists[i] = DefaultList(static_cast<PanelListId>(i));
					return v;
				}();
				return values ? (*values)[id] : defaults[id];
			}

			std::optional<Shape> ItemAt(PanelItemRef ref) const
			{
				if (ref.list != PanelListId::DrawColors && ref.list != PanelListId::DrawPenTypes && ref.list != thicknessList) return {};
				const auto items = List(order, ref.list);
				if (ref.index >= items.size()) return {};
				const auto& key = items[ref.index];
				if (ref.list == PanelListId::DrawColors)
				{
					const auto& ids = DrawColorKeys();
					const auto it = std::find(ids.begin(), ids.end(), key);
					if (it != ids.end()) return Swatch(it - ids.begin());
				}
				if (ref.list == PanelListId::DrawPenTypes)
				{
					const auto ids = List({}, PanelListId::DrawPenTypes);
					const auto it = std::find(ids.begin(), ids.end(), key);
					if (it != ids.end()) return penShapes[it - ids.begin()];
				}
				if (ref.list == thicknessList)
				{
					const auto ids = List({}, PanelListId::DrawThicknessBrush);
					const auto it = std::find(ids.begin(), ids.end(), key);
					if (it != ids.end()) return widthShapes[it - ids.begin()];
				}
				return {};
			}

			static std::optional<Shape> HitShape(const PreviewHit& hit)
			{
				if (hit.kind == PreviewHitKind::PanelItem) return static_cast<Shape>(hit.panelControl);
				if (hit.kind != PreviewHitKind::PanelControl) return {};
				switch (static_cast<Action>(hit.panelControl))
				{
				case Action::Extension: return Shape::DrawAttributeBar_PenTypeExtensionHit;
				case Action::Menu: return Shape::DrawAttributeBar_PenTypeMenuFreeLine;
				default: return {};
				}
			}

			Button* ControlFor(Shape shape)
			{
				if (shape >= Swatch(0) && shape < Swatch(11))
					return &swatches[static_cast<int>(shape) - static_cast<int>(Swatch(0))];
				const auto i = std::find(buttonShapes.begin(), buttonShapes.end(), shape);
				return i == buttonShapes.end() ? nullptr : &buttons[i - buttonShapes.begin()];
			}
			UiShapeClass& FeedbackShape(Shape shape)
			{
				if (shape >= Swatch(0) && shape <= Swatch(11))
					shape = SwatchFeedback(static_cast<int>(shape) - static_cast<int>(Swatch(0)));
				return *shapes.at(shape);
			}

			void Init(const PreviewInputs& input)
			{
				if (initialized)
				{
					if (language == input.typography.revision) return;
					// 语言变化只更换文字内容，保留当前面板与移项动画。
					UpdateDrawAttributeLabels(Parts());
					measuredWidth.clear();
					annotationHelp.title.clear();
					overflowHelp.title.clear();
				}
				else
				{
					InitializeDrawAttribute(Parts(), style, GetPresetColor(BarThemePresetColorEnum::ColorSelect6));
					auto& panel = *shapes.at(Shape::DrawAttributeBar);
					panel.pct.SetDirect(0);
					panel.framePct->SetDirect(0);
					panel.themeSurface = true;
					shapes.at(Shape::DrawAttributeBar_PenTypeMenu)->themeSurface = true;
					shapes.at(Shape::DrawAttributeBar_ThicknessPreviewPopupSurface)->themeSurface = true;
					for (const auto key : {Shape::DrawAttributeBar_ThicknessAnnotationPopup,
						Shape::DrawAttributeBar_ThicknessOverflowPopup})
						shapes.at(key)->themeSurface = true;
					initialized = true;
				}
				language = input.typography.revision;
				thicknessFormat = IW(I18nKey.UI.Bar.DrawAttributes.ThicknessFormat);
			}

			static D2D1_POINT_2F RectCenter(D2D1_RECT_F rect)
			{
				return D2D1::Point2F((rect.left + rect.right) / 2.0F, (rect.top + rect.bottom) / 2.0F);
			}

			bool MenuVisible() const
			{
				return shapes.at(Shape::DrawAttributeBar_PenTypeMenu)->pct.val > 0.000001;
			}

			bool HasExitVisuals() const
			{
				return initialized && (wasOpen || shapes.at(Shape::DrawAttributeBar)->pct.val > 0.000001
					|| menu.val > 0.000001 || widthPopupGeometry.valid
					|| annotationHelp.progress.val > 0.000001 || overflowHelp.progress.val > 0.000001);
			}

			// 预览面板的横向偏移（相对锚点居中位置），绘制面板固定宽度，展开目标与包络共用。
			static double PanelShift(D2D1_RECT_F anchor, D2D1_RECT_F body)
			{
				const double anchorX = (anchor.left + anchor.right) / 2.0;
				return PreviewPanelShift(anchorX - BarDrawAttributeExpandedWidth / 2.0, BarDrawAttributeExpandedWidth, body.left, body.right);
			}

			// 相机静态包络：向上、展开目标，含回弹峰值与阴影；与当前是否展开无关。
			std::optional<D2D1_RECT_F> Extent(const PreviewPanelLayoutContext& context) const
			{
				if (!context.anchor) return {};
				const double shadow = ThemeMaterial::SurfaceShadowOutsetDip + RenderingAttribute::dirtyAntialiasPadding;
				const auto& metrics = ResolveBarSizeMetrics(context.inputs.sizeMode);
				const auto pen = Pen(context.sandbox.pen);
				const bool laser = context.sandbox.pen == PenToolSelectionEnum::Laser;
				const auto g = ResolveDrawAttributeLayout(context.layout ? &*context.layout : nullptr,
					pen, laser, true, false, metrics.barHeight, metrics.attachedGap);
				const auto anchor = RectCenter(*context.anchor);
				const double cx = anchor.x - (context.body.left + context.body.right) / 2.0;
				const double ay = anchor.y - context.body.top;
				const double dx = PanelShift(*context.anchor, context.body);
				// 宽高从紧凑态分别插值、中心从锚点移到面板；取展开目标与“峰值处反向一次”两端（反向时退场回弹会从该进度继续外扩）。
				const double panelX = cx + dx, panelY = ay + g.panel.y;
				const auto e = UiPanelEnvelope({panelX - g.panel.w / 2, panelY - g.panel.h / 2, panelX + g.panel.w / 2, panelY + g.panel.h / 2},
					cx, ay, BarDrawAttributeCompactWidth, BarDrawAttributeCompactHeight, {1.0, UiPanelReversalPeak()});
				return D2D1::RectF(float(e.left - shadow), float(e.top - shadow), float(e.right + shadow), float(e.bottom + shadow));
			}

			void AdvanceTool(const PreviewPanelSandbox& sandbox, const Business::PenWidth::Context& context,
				double duration, bool initialize, bool& changed, const UiAnimationAdvanceContextClass& tick)
			{
				using namespace Business::PenWidth;
				const auto slot = FamilyIndex(sandbox.pen);
				const auto family = static_cast<Family>(slot);
				const auto resolve = [&](std::size_t i)
				{
					return Resolve({Source::Preset, static_cast<Preset>(i), 3.0}, family, context);
				};
				const auto metrics = resolve(sandbox.thickness[slot]);
				const double targetWidth = metrics.appliedCanvasWidthPx;
				tool.targetWidthPx = targetWidth;
				const double normalMorph = family == Family::Highlighter ? 1.0 : 0.0;
				const bool laser = family == Family::Laser;
				const auto advance = [&](UiValueClass& value)
				{
					const auto result = UiAdvanceAnimation(value, tick);
					changed |= result.changed || result.active;
				};
				const auto target = [&](UiValueClass& value, double scalar)
				{
					if (initialize) value.SetDirect(scalar);
					else value.SetTar(scalar, duration);
				};
				if (initialize)
				{
					target(tool.morph, normalMorph);
					target(tool.whiteMix, laser ? 1.0 : 0.0);
					target(tool.core, laser ? targetWidth / 3.0 : targetWidth);
					target(tool.outer, targetWidth);
					target(tool.shell, laser ? 1.0 : 0.0);
					tool.laserPhase = laser ? BarLaserPreviewPhase::LaserStable : BarLaserPreviewPhase::NonLaserStable;
				}
				else
				{
					const auto at = [](UiValueClass& value, double scalar)
					{
						return value.IsSame() && std::abs(value.val - scalar) <= 0.000001;
					};
					tool.laserPhase = ResolveBarLaserPreviewPhase(tool.laserPhase, laser,
						at(tool.core, targetWidth / 3.0) && at(tool.outer, targetWidth)
							&& at(tool.morph, 0.0) && at(tool.whiteMix, 1.0),
						at(tool.core, targetWidth) && at(tool.morph, normalMorph) && at(tool.whiteMix, 0.0),
						at(tool.shell, 0.0), at(tool.shell, 1.0));
					const auto policy = ResolveBarLaserPreviewTargetPolicy(tool.laserPhase);
					if (policy.core != BarLaserPreviewSemanticTarget::Hold)
					{
						const bool laserCore = policy.core == BarLaserPreviewSemanticTarget::Laser;
						target(tool.core, laserCore ? targetWidth / 3.0 : targetWidth);
						target(tool.morph, laserCore ? 0.0 : normalMorph);
						target(tool.whiteMix, laserCore ? 1.0 : 0.0);
					}
					if (policy.outer != BarLaserPreviewSemanticTarget::Hold) target(tool.outer, targetWidth);
					target(tool.shell, policy.shellExpanded ? 1.0 : 0.0);
				}
				target(tool.width, metrics.resolvedWidthDip);
				const auto kind = ResolveBarThicknessPresetVisualKind(ResolveBarThicknessPreviewVisualKind(Pen(sandbox.pen), laser));
				for (std::size_t i = 0; i < paint.presetDip.size(); ++i)
				{
					const auto preset = resolve(i);
					paint.presetDip[i] = laser ? static_cast<float>(preset.resolvedWidthDip) : preset.resolvedWidthDip;
					if (kind == BarThicknessPresetVisualKind::Number) paint.numberDip[i] = preset.resolvedWidthDip;
					else target(tool.circle[i], preset.appliedCanvasWidthPx);
					advance(tool.circle[i]);
					paint.circlePx[i] = tool.circle[i].val;
				}
				target(tool.number, kind == BarThicknessPresetVisualKind::Number ? 1.0 : 0.0);
				StateModeClass sandboxMode;
				sandboxMode.Pen.ModeSelect = Pen(sandbox.pen);
				sandboxMode.penWidthContext = context;
				sandboxMode.StateModeSelect = StateModeSelectEnum::IdtPen;
				sandboxMode.Pen.Brush1.widthSelection.preset = static_cast<Preset>(sandbox.thickness[0]);
				sandboxMode.Pen.Highlighter1.widthSelection.preset = static_cast<Preset>(sandbox.thickness[1]);
				const auto range = GetBarThicknessSliderRange(Pen(sandbox.pen), 1.0, sandboxMode);
				if (range.supported && range.max > range.min)
					target(tool.normalized, std::clamp((metrics.resolvedWidthDip - range.min) / (range.max - range.min), 0.0, 1.0));
				for (auto* value : {&tool.morph, &tool.whiteMix, &tool.core, &tool.outer, &tool.shell,
					&tool.width, &tool.number, &tool.normalized}) advance(*value);
				paint.morph = tool.morph.val;
				paint.whiteMix = tool.whiteMix.val;
				paint.core = tool.core.val;
				paint.outer = tool.outer.val;
				paint.shell = tool.shell.val;
				paint.shellTarget = tool.shell.tar;
				paint.thicknessDip = tool.width.val;
				paint.numberProgress = tool.number.val;
				paint.numberStable = tool.number.IsSame();
			}


			void BuildHits(std::vector<PreviewHit>& hits, std::vector<PreviewPanelGap>& gaps)
			{
				const double zoom = paint.zoom;
				auto& panel = *shapes.at(Shape::DrawAttributeBar);
				const auto bounds = ToRect(panel);
				const auto add = [&](PreviewHitKind kind, EraserAttributeRect rect, std::size_t control = 0,
					std::optional<PanelItemRef> ref = {}, bool overlay = false)
				{
					if (rect.Width() > 0 && rect.Height() > 0)
						hits.push_back({kind, {}, Pixels(rect, zoom), ref, control, {}, overlay});
				};
				add(PreviewHitKind::PanelSurface, bounds);
				const double reach = BarDrawAttributeGap * panel.w.val / BarDrawAttributeExpandedWidth;
				for (const auto list : {PanelListId::DrawColors, PanelListId::DrawPenTypes, thicknessList})
				{
					// 插入线只用收拢后的可见项（抓起项已移到末尾隐藏）；下标仍报告抓起前的模型下标。
					std::vector<EraserAttributeRect> slots;
					const auto count = List(order, list).size();
					slots.reserve(count);
					for (std::size_t i = 0; i < count; ++i)
					{
						const PanelItemRef ref{list, i};
						const auto shape = ItemAt(ref);
						if (!shape || shape == lifted) continue;
						const auto rect = ToRect(*shapes.at(*shape));
						slots.push_back(rect);
						add(PreviewHitKind::PanelItem, IntersectEraserRect(rect, bounds), static_cast<std::size_t>(*shape), ref);
					}
					const auto liftedIndex = liftedRef && liftedRef->list == list ? std::optional(liftedRef->index) : std::nullopt;
					// 颜色为两行行优先网格（列数与 ResolveDrawAttributeLayout 同式），其余为单行/单列。
					if (list == PanelListId::DrawColors)
						BuildPanelGridGaps(gaps, list, slots, liftedIndex, (count + 1) / 2, reach, bounds, zoom);
					else BuildPanelLineGaps(gaps, list, slots, liftedIndex, list == PanelListId::DrawPenTypes, reach, bounds, zoom);
				}
				// 预览不提供粗细滑条、溢出/批注帮助与笔型展开菜单：这些区域只作面板底板。
				itemHits = hits;
			}

			static EraserAttributeRect ToRect(const UiShapeClass& shape)
			{
				return {shape.inhX, shape.inhY, shape.inhX + shape.w.val, shape.inhY + shape.h.val};
			}

			void PrepareHelp(HelpVisual& help, PenModeSelectEnum pen, UIRendering& measure, double duration)
			{
				const bool annotation = help.kind == Help::Annotation;
				const auto titleKind = ResolveBarAnnotationPopupTitle(ResolveBarThicknessPreviewVisualKind(pen, false));
				const std::wstring title = annotation
					? IW(titleKind == BarAnnotationPopupTitleKind::FixedThicknessUnsupported
						? I18nKey.UI.Bar.DrawAttributes.AnnotationFixedUnsupportedTitle
						: I18nKey.UI.Bar.DrawAttributes.AnnotationUnavailableTitle)
					: IW(I18nKey.UI.Bar.DrawAttributes.ThicknessOverflowTitle);
				const auto parts = GetDrawAttributeHelpParts(Parts(), annotation);
				if (title != help.title || help.size.width == 0)
				{
					const std::wstring body = annotation ? IW(I18nKey.UI.Bar.DrawAttributes.AnnotationDescription)
						: IW(I18nKey.UI.Bar.DrawAttributes.ThicknessOverflowBody);
					help.title = title;
					const auto titleSize = measure.MeasureText(title, BarThicknessTooltipTitleFontSize, DWRITE_FONT_WEIGHT_SEMI_BOLD);
					const auto bodySize = measure.MeasureText(body, BarThicknessTooltipBodyFontSize, DWRITE_FONT_WEIGHT_NORMAL);
					help.size = ResolveDrawAttributeHelpSize(titleSize, bodySize);
					parts.title->content.SetVal(title);
					parts.title->content.SetTar(title);
					parts.body->content.SetVal(body);
					parts.body->content.SetTar(body);
				}
				parts.title->color.SetTar(style.color(ThemeColorEnum::TextPrimary), duration);
				parts.body->color.SetTar(MixUiColor(style.color(ThemeColorEnum::TextPrimary),
					style.color(ThemeColorEnum::Surface), 0.45), duration);
				parts.closeSvg->color1.value().SetTar(style.color(ThemeColorEnum::IconPrimary), duration);
				parts.popup->fill.value().SetTar(style.color(ThemeColorEnum::Surface), duration);
				parts.popup->frame.value().SetTar(style.color(ThemeColorEnum::SurfaceFrame), duration);
			}

			void UpdateHover(const PreviewInputs& input, bool open)
			{
				std::optional<Shape> next;
				if (open && input.pointer && input.mouse && !input.editing && !pressed && !lifted)
				{
					for (auto i = itemHits.rbegin(); i != itemHits.rend(); ++i)
					{
						if (!Contains(i->rect, *input.pointer)) continue;
						next = HitShape(*i);
						break;
					}
				}
				// hovered 是请求目标；视觉由 B 的列表对账对象经部件操作集施加（先离开旧项、再进入新项）。
				struct Ops
				{
					PreviewDrawPanel& panel;
					void Apply(int key, bool enter) const
					{
						const auto shapeKey = static_cast<Shape>(key);
						if (auto* button = panel.ControlFor(shapeKey))
						{
							auto& shape = panel.FeedbackShape(shapeKey);
							const UI3::PartsHoverOps ops{{&shape.pct, &shape.fill.value(), &button->hover}};
							if (enter) ops.Enter(); else ops.Leave(UI3::HoverLeave::Fade);
						}
					}
					void Enter(int key) const { Apply(key, true); }
					void Leave(int key) const { Apply(key, false); }
				};
				hovered = next;
				hoverVisual.Reconcile(hovered ? static_cast<int>(*hovered) : -1, Ops{*this});
			}

			bool Advance(bool open, const PreviewPanelLayoutContext& context, const PreviewFrame& frame,
				const UiAnimationAdvanceContextClass& tick, UIRendering& measure, std::vector<PreviewHit>& hits, std::vector<PreviewPanelGap>& gaps)
			{
				// 部件首轮推进会直接落到目标（图元默认 forceReplace）。首次展开先在同一帧内以收起态推进一遍，
				// 让面板从绘制按钮处的紧凑态展开，而不是第一帧就整幅出现。
				open = open && context.anchor.has_value();
				if (open && !initialized && !priming)
				{
					std::vector<PreviewHit> primeHits;
					std::vector<PreviewPanelGap> primeGaps;
					priming = true;
					Advance(false, context, frame, tick, measure, primeHits, primeGaps);
					priming = false;
				}
				if (!open && !priming && !HasExitVisuals() && !timeline.IsActive()) return false;
				const bool first = !initialized;
				paint.lightMaterial = GetThemeLightWeight();
				style.dark = paint.lightMaterial < 0.5;
				Init(context.inputs);
				const auto& sandbox = context.sandbox;
				UpdateAnchor(context, open);
				auto& panel = *shapes.at(Shape::DrawAttributeBar);
				const auto& metrics = ResolveBarSizeMetrics(context.inputs.sizeMode);
				// 预览面板固定向上展开。
				const bool below = false;
				const bool sideChanged = open && wasOpen && below != wasBelow;
				const bool visibilityChanged = wasOpen != open;
				const double defaultDuration = UiDefaultOperationDur.load();
				if (sideChanged || visibilityChanged) timeline.Restart(defaultDuration);
				if (sideChanged) changingSide = true;
				const bool inBatch = timeline.IsActive();
				const double duration = inBatch ? timeline.GetRemainingDuration() : defaultDuration;
				const double phase = timeline.GetProgress();
				const auto valueCurve = inBatch ? (open ? UiCurveEnum::EaseOutBack : UiCurveEnum::EaseInBack)
					: UiCurveEnum::EaseInOutCubic;
				const auto pctCurve = inBatch && !open ? UiCurveEnum::EaseInSine : UiCurveEnum::EaseOutSine;
				const DrawAttributeTiming timing{duration, phase, inBatch && phase > 0, inBatch,
					visibilityChanged, sideChanged, {valueCurve, valueCurve, phase, inBatch && phase > 0},
					{pctCurve, pctCurve, phase, inBatch && phase > 0}};
				bool changed = visibilityChanged || sideChanged || first || order != context.layout;
				order = context.layout;
				const auto pen = Pen(sandbox.pen);
				const bool laser = sandbox.pen == PenToolSelectionEnum::Laser;
				// 预览不提供笔型展开入口（不显示三角与分割线，拖动笔型时也不会在原位残留），随之没有笔型菜单。
				const bool extensionVisible = false;
				const bool menuOpen = extensionVisible && sandbox.drawMenuOpen;
				const bool adjustSelected = open && sandbox.drawSlider && !laser;
				if (menuOpen && (!menuWasOpen || pen != menuPen || below != menuBelow))
				{
					menuPen = pen;
					menuBelow = below;
				}
				menuWasOpen = menuOpen;
				auto popupCurve = menuOpen ? UiCurveEnum::EaseOutBack : UiCurveEnum::EaseInBack;
				menu.SetTar(menuOpen ? 1.0 : 0.0, defaultDuration, std::nullopt, false,
					{popupCurve, popupCurve, 0.0, false});
				const bool thumbVisible = adjustSelected && (slider.val >= 0.999999 || !tick.animationEnabled);
				auto thumbCurve = thumbVisible ? UiCurveEnum::EaseOutCubic : UiCurveEnum::EaseInCubic;
				auto thumbSizeCurve = thumbVisible ? UiCurveEnum::EaseOutBack : UiCurveEnum::EaseInBack;
				thumbOpacity.SetTar(thumbVisible ? 1.0 : 0.0, BarThicknessSliderThumbAnimationDur, std::nullopt, false,
					{thumbCurve, thumbCurve, 0.0, false});
				thumbScale.SetTar(thumbVisible ? 1.0 : 0.75, BarThicknessSliderThumbAnimationDur, std::nullopt, false,
					{thumbSizeCurve, thumbSizeCurve, 0.0, false});
				widthPopup.SetTar(thumbVisible ? 1.0 : 0.0, BarThicknessPreviewPopupAnimationDur, std::nullopt, false,
					{thumbSizeCurve, thumbSizeCurve, 0.0, false});
				const bool holdSlider = !adjustSelected && thumbOpacity.val > BarThicknessSliderThumbMorphExitOpacity
					&& slider.val > 0.000001;
				const UiCurveSpecClass sliderCurve{UiCurveEnum::EaseInOutCubic, UiCurveEnum::EaseInOutCubic, 0.0, false};
				slider.SetTar(adjustSelected || holdSlider ? 1.0 : 0.0, defaultDuration, std::nullopt, false, sliderCurve);
				track.SetTar(adjustSelected || holdSlider ? 1.0 : 0.0, BarThicknessFineDialTransitionDur, std::nullopt, false, sliderCurve);
				if (adjustSelected) sliderLocked = true;
				else if (slider.IsSame() && slider.val <= 0.000001 && thumbOpacity.IsSame()) sliderLocked = false;

				const auto advance = [&](auto& value)
				{
					const auto result = UiAdvanceAnimation(value, tick);
					changed |= result.changed || result.active;
				};
				for (auto* value : {&menu, &slider, &track, &thumbOpacity, &thumbScale, &widthPopup}) advance(*value);
				AdvanceTool(sandbox, context.inputs.drawPenContext, defaultDuration, first || (!wasOpen && open), changed, tick);
				overflowHint = open && tool.targetWidthPx > DrawAttributePreviewCapacity(frame.scale) + 0.001
					&& (!adjustSelected || overflowHint);
				const auto badgeCurve = overflowHint ? UiCurveEnum::EaseOutBack : UiCurveEnum::EaseInCubic;
				overflow.SetTar(overflowHint ? 1.0 : 0.0, duration, std::nullopt, false, {badgeCurve, badgeCurve, 0, false});
				advance(overflow);
				svgs.at(Svg::DrawAttributeBar_ThicknessOverflowInfo)->color1.value().SetTar(style.color(ThemeColorEnum::IconPrimary), duration);
				PrepareHelp(annotationHelp, menuPen, measure, duration);
				PrepareHelp(overflowHelp, menuPen, measure, duration);
				paint.pen = pen;
				paint.laser = laser;
				paint.adjustVisible = !laser;
				paint.sliderLocked = sliderLocked;
				paint.laserColor = SwatchColor(sandbox.drawColors[2]);
				paint.slider = slider.val;
				paint.trackOpacity = track.val;
				paint.thicknessFormat = thicknessFormat;
				paint.zoom = frame.scale;

				DrawAttributeTargets targets;
				targets.open = open;
				targets.below = below;
				targets.first = first;
				targets.menuBelow = menuOpen || menu.val > 0.000001 ? menuBelow : below;
				targets.menuOpen = menuOpen;
				targets.adjustSelected = adjustSelected;
				targets.laser = laser;
				targets.pen = pen;
				targets.penColor = SandboxColor(sandbox);
				targets.duration = duration;
				targets.presetDip = paint.presetDip;
				targets.presetSelected[sandbox.thickness[FamilyIndex(sandbox.pen)]] = true;
				targets.penTypeExtension = false;
				targets.surfaceOpacity = PreviewPanelSurfaceOpacity();
				// 抓起期间把抓起项移到本列表末尾（隐藏），其余项按新槽收拢，与主栏预览抓起一致。
				auto layoutOrder = order;
				if (layoutOrder && liftedRef)
				{
					auto& list = (*layoutOrder)[liftedRef->list];
					if (liftedRef->index < list.size())
						std::rotate(list.begin() + liftedRef->index, list.begin() + liftedRef->index + 1, list.end());
				}
				auto geometry = ResolveDrawAttributeLayout(layoutOrder ? &*layoutOrder : nullptr, pen, laser, open,
					below, metrics.barHeight, metrics.attachedGap);
				// 预览面板左右端不超过主栏两端（宽于主栏时以主栏居中）；收起目标仍回到绘制按钮处。
				if (open) geometry.panel.x = PanelShift(lastAnchor, context.body);
				thicknessList = geometry.thicknessList;
				const auto feedback = Feedback();
				const auto pickerPressed = [&] { return feedback[Control::ColorPickerEntry].Pressed(); };
				UpdateHover(context.inputs, open);
				SubmitDrawAttributeTargets(Parts(), feedback, style, geometry, targets, extension, pickerPressed);
				SubmitDrawAttributeMenuColors(Parts(), style, duration);
				SubmitDrawAttributeMenuRow(Parts(), feedback, style.dark, menuOpen);
				SubmitDrawAttributeSwatchTargets(Parts(), feedback, style, open, duration, pickerPressed);
				// 实栏的溢出徽标是普通色块，跟随主题设色，不使用面板材质。
				auto& overflowBadge = *shapes.at(Shape::DrawAttributeBar_ThicknessOverflowBadge);
				overflowBadge.fill->SetTar(style.color(ThemeColorEnum::Surface), duration);
				overflowBadge.frame->SetTar(style.color(ThemeColorEnum::SurfaceFrame), duration);
				SyncDrawAttributeTargets(Parts(), timing, style);
				if (joining)
				{
					// 放下项不从隐藏槽移过去：位置直接落到新槽，再从零缩放加入（同主栏预览放回的加入动画）。
					const auto snap = [](auto& part) { for (auto* value : {&part.x, &part.y, &part.w, &part.h}) value->SetDirect(value->tar); };
					snap(*shapes.at(*joining));
					const auto width = std::find(widthShapes.begin(), widthShapes.end() - 1, *joining);
					if (width != widthShapes.end() - 1)
						snap(*words.at(std::array{Word::DrawAttributeBar_ThicknessFineNumber, Word::DrawAttributeBar_ThicknessMediumNumber,
							Word::DrawAttributeBar_ThicknessCoarseNumber}[width - widthShapes.begin()]));
					if (auto* button = ControlFor(*joining))
					{
						button->scale.SetDirect(0);
						RetargetPressScale(button->scale, false);
					}
					joining.reset();
					changed = true;
				}

				ButtonAnimationContext animation;
				animation.dtSeconds = tick.dtSeconds;
				animation.speedRate = tick.speedRate;
				animation.animationEnabled = tick.animationEnabled;
				animation.forceReplace = tick.forceReplace;
				const auto mark = [&](ButtonAnimationResult result) { changed |= result.changed || result.active; };
				for (const auto& [key, shape] : shapes)
				{
					shape->lightMaterial = paint.lightMaterial;
					// 与实栏一致，材质从深色基底解析，主题亮度由 lightMaterial 提供。
					if (shape->themeSurface)
					{
						shape->fill->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface));
						shape->frame->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::SurfaceFrame));
					}
					mark(AdvanceShapeVisual(*shape, animation));
				}
				for (const auto& [key, svg] : svgs) mark(AdvanceSvgVisual(*svg, animation));
				for (const auto& [key, word] : words) mark(AdvanceWordVisual(*word, animation));
				for (const auto& [key, png] : pngs)
				{
					for (auto* value : {&png->x, &png->y, &png->w, &png->h, &png->angle}) advance(*value);
					advance(png->pct);
					advance(png->enable);
				}
				for (auto& value : extension) advance(value);
				for (auto& button : swatches) advance(button.scale);
				for (auto& button : buttons) advance(button.scale);
				const auto update = [&](Shape key, bool visible, bool allowed)
				{
					auto& shape = FeedbackShape(key);
					auto& stage = ControlFor(key)->hover;
					const bool idle = stage == ButtonHoverStageEnum::None;
					const bool updated = UpdateButtonHoverVisual(shape.pct, &shape.fill.value(), stage,
						visible, allowed, BarButtonHoverFadeDur);
					// 不可见或不许悬停时该函数恒返回 true；阶段本来就是 None 时没有任何变化，不计活动，
					// 否则隐藏行（如笔型菜单关闭时的自由线）让静止的预览每帧空转。
					changed |= updated && ((visible && allowed) || !idle);
				};
				for (std::size_t i = 0; i <= 11; ++i) update(Swatch(i), open, !ControlFor(Swatch(i))->pressed);
				for (std::size_t i = 1; i < buttonShapes.size(); ++i)
				{
					const auto key = buttonShapes[i];
					const bool visible = key == Shape::DrawAttributeBar_PenTypeExtensionHit ? extensionVisible
						: key == Shape::DrawAttributeBar_PenTypeMenuFreeLine ? menuOpen
						: open && (key != Shape::DrawAttributeBar_ThicknessAdjust || !laser);
					update(key, visible, !ControlFor(key)->pressed);
				}
				timeline.Advance(tick.dtSeconds, tick.speedRate);
				if (!tick.animationEnabled) timeline.Advance(defaultDuration + 1, 1);
				if (!timeline.IsActive()) changingSide = false;

				// 面板以克隆绘制按钮为中心；在呈现前更新全套继承坐标供命中和拖拽读取。
				origin = UiInheritClass(UiInheritEnum::Center, panel.x.val, panel.y.val, panel.w.val, panel.h.val,
					lastAnchor.left, lastAnchor.top, lastAnchor.right - lastAnchor.left, lastAnchor.bottom - lastAnchor.top);
				panel.UpInh(origin);
				for (const auto& [key, shape] : shapes)
					if (key != Shape::DrawAttributeBar) shape->Inherit(UiInheritEnum::TopLeft, panel);
				for (std::size_t i = 0; i <= 11; ++i) CopyFeedback(SwatchFeedback(i), *shapes.at(Swatch(i)));
				auto& region = *shapes.at(Shape::DrawAttributeBar_ThicknessSelect);
				auto& adjust = *shapes.at(Shape::DrawAttributeBar_ThicknessAdjust);
				const auto preview = CalculateBarThicknessPreviewGeometry(panel, region,
					region.Inherit(UiInheritEnum::TopLeft, panel), adjust, adjust.Inherit(UiInheritEnum::TopLeft, panel));
				SubmitDrawAttributeAdjustAngle(Parts(), preview.previewSide, below, adjustSelected, first || !open);
				advance(svgs.at(Svg::DrawAttributeBar_ThicknessAdjust)->angle);
				const double opacity = std::clamp(static_cast<double>(words.at(Word::DrawAttributeBar_ThicknessDisplay)->pct.val), 0.0, 1.0);
				PositionDrawAttributeThumb(Parts(), preview, sliderLocked, tool.normalized.val, thumbScale.val, thumbOpacity.val, opacity);
				widthPopupGeometry = DeriveDrawAttributeWidthPopup(Parts(), preview,
					{paint.zoom, frame.bounds.right, frame.bounds.bottom, widthPopup.val, 0.0, paint.thicknessDip,
					 Business::PenWidth::SystemScale(context.inputs.drawPenContext), paint.lightMaterial, false, thumbVisible, {}, 0},
					measure, measuredWidth, measuredWidthSize, numberInside, advance);
				DeriveDrawAttributeOverflowBadge(Parts(), preview, opacity, overflow.val, overflowHint);
				CopyFeedback(Shape::DrawAttributeBar_ThicknessOverflowInfoFeedback,
					*shapes.at(Shape::DrawAttributeBar_ThicknessOverflowBadge));
				const auto [x, y] = DeriveDrawAttributeExtension(Parts(), style, pen, preview.panelScale, extensionVisible,
					extension, opacity, paint.lightMaterial);
				const double expanded = std::clamp((preview.panelScale - BarDrawAttributeCompactScale)
					/ (1.0 - BarDrawAttributeCompactScale), 0.0, 1.0);
				const auto menuAnchor = DrawAttributePenShape(Parts(), menuPen);
				DeriveDrawAttributeMenu(Parts(), style, menuAnchor.get(), x, y, preview.panelScale, menuBelow,
					(std::max)(0.0, static_cast<double>(menu.val)) * expanded, opacity, menuOpen, 1.0);
				auto& info = *svgs.at(Svg::DrawAttributeBar_ThicknessAnnotationInfo);
				CopyFeedback(Shape::DrawAttributeBar_ThicknessAnnotationInfoFeedback, info,
					4.0 * info.w.val / BarThicknessTooltipIconSize);
				// 帮助浮窗只使用预览的触发器、动画值和文本实例。
				const auto requestedHelp = sandbox.drawHelp;
				const bool helpEligible = open && (requestedHelp == Help::Annotation ? menuOpen
					: requestedHelp == Help::Overflow && overflowHint);
				shownHelp = helpEligible ? requestedHelp : Help::None;
				for (auto* help : {&overflowHelp, &annotationHelp})
				{
					const bool visible = shownHelp == help->kind;
					const auto curve = visible ? UiCurveEnum::EaseOutBack : UiCurveEnum::EaseInCubic;
					help->progress.SetTar(visible ? 1.0 : 0.0, defaultDuration, std::nullopt, false, {curve, curve, 0, false});
					advance(help->progress);
					if (visible) help->closeVisible = true;
					else if (help->progress.val <= 0.000001) help->closeVisible = false;
					const bool annotation = help->kind == Help::Annotation;
					const auto anchor = annotation ? D2D1::Point2F(float(info.inhX + info.w.val / 2), float(info.inhY + info.h.val / 2))
						: RectCenter(Pixels(*shapes.at(Shape::DrawAttributeBar_ThicknessOverflowBadge), 1));
					const auto layout = ResolveDrawAttributeHelpLayout(anchor.x, anchor.y, help->size,
						help->progress.val, expanded, annotation ? (menuBelow ? 1.0 : -1.0) : preview.previewSide, preview.panelScale);
					ApplyDrawAttributeHelpLayout(GetDrawAttributeHelpParts(Parts(), annotation), layout, panel, help->closeVisible);
				}
				if (open) BuildHits(hits, gaps);
				else itemHits.clear();
				wasOpen = open;
				wasBelow = below;
				return changed || timeline.IsActive();
			}

			void UpdateAnchor(const PreviewPanelLayoutContext& context, bool open)
			{
				if (open && context.anchor) lastAnchor = *context.anchor;
				else
				{
					const double dx = RectCenter(context.body).x - RectCenter(lastBody).x;
					const double dy = context.body.top - lastBody.top;
					lastAnchor.left += float(dx); lastAnchor.right += float(dx);
					lastAnchor.top += float(dy); lastAnchor.bottom += float(dy);
				}
				lastBody = context.body;
			}

			void CopyFeedback(Shape key, const auto& source, double radius)
			{
				auto& shape = *shapes.at(key);
				shape.x.SetDirect(source.x.val); shape.y.SetDirect(source.y.val);
				shape.w.SetDirect(source.w.val); shape.h.SetDirect(source.h.val);
				shape.rw->SetDirect(radius); shape.rh->SetDirect(radius);
				shape.ft->SetDirect(source.w.val / 30.0);
			}

			void CopyFeedback(Shape key, const UiShapeClass& source)
			{
				CopyFeedback(key, source, source.rw->val);
				auto& shape = *shapes.at(key);
				shape.rh->SetDirect(source.rh->val);
				shape.ft->SetDirect(source.ft->val);
			}

			// 预览只保留选择类点击：颜色（含调色盘入口）、笔型、粗细三档。小三角、笔型展开菜单、
			// 粗细滑条与帮助浮窗在预览中无交互（小三角仍可拖动排序）。
			bool Activate(const PreviewHit& hit, PreviewPanelSandbox& sandbox)
			{
				const auto key = HitShape(hit);
				if (!key) return false;
				const auto family = FamilyIndex(sandbox.pen);
				if (*key >= Swatch(0) && *key <= Swatch(11))
				{
					const auto index = static_cast<std::size_t>(static_cast<int>(*key) - static_cast<int>(Swatch(0)));
					return std::exchange(sandbox.drawColors[family], index) != index;
				}
				if (*key == penShapes.front()) return false;
				const auto pen = std::find(penShapes.begin() + 1, penShapes.end(), *key);
				if (pen != penShapes.end())
				{
					const auto next = toolKeys[pen - penShapes.begin() - 1];
					if (next == sandbox.pen) return false;
					sandbox.pen = next;
					return true;
				}
				const auto width = std::find(widthShapes.begin(), widthShapes.end() - 1, *key);
				if (width != widthShapes.end() - 1)
				{
					const auto index = static_cast<std::size_t>(width - widthShapes.begin());
					return std::exchange(sandbox.thickness[family], index) != index;
				}
				return false;
			}

			void RestoreLift()
			{
				if (!lifted) return;
				// 放下与取消都在（新/原）槽位加入，下一帧按当时的列表顺序定位。
				joining = lifted;
				lifted.reset();
				liftedRef.reset();
			}
			PreviewPanelHooks Hooks()
			{
				PreviewPanelHooks hooks;
				hooks.drawBeforeBody = true;
				hooks.extent = [this](bool, const auto& context) { return Extent(context); };
				hooks.advance = [this](bool open, const auto& context, const auto& frame, const auto& tick,
					auto& measure, auto& hits, auto& gaps) { return Advance(open, context, frame, tick, measure, hits, gaps); };
				hooks.draw = [this](UIRendering& render, ID2D1DeviceContext* dc)
				{
					if (initialized && shapes.at(Shape::DrawAttributeBar)->pct.val > 0.000001)
						DrawAttributeVisuals(Parts(), Feedback(), style, paint, extension, surface, renderer,
							render, dc, origin, nullptr, lifted);
					return S_OK;
				};
				hooks.drawOverlay = [this](UIRendering& render, ID2D1DeviceContext* dc)
				{
					if (!initialized) return S_OK;
					if (overflow.val > 0.000001) DrawAttributeOverflowBadge(Parts(), render, dc);
					if (MenuVisible()) DrawAttributeMenu(Parts(), Feedback(), render, dc, nullptr);
					for (auto* help : {&overflowHelp, &annotationHelp})
					{
						const bool annotation = help->kind == Help::Annotation;
						const auto parts = GetDrawAttributeHelpParts(Parts(), annotation);
						if (parts.popup->pct.val <= 0.000001) continue;
						DrawAttributeHelp(parts, help->panel, *shapes.at(Shape::DrawAttributeBar),
							*shapes.at(annotation ? Shape::DrawAttributeBar_ThicknessAnnotationInfoHit : Shape::DrawAttributeBar_ThicknessOverflowBadge),
							help->closeScale, help->progress, paint.zoom, render, dc, nullptr);
					}
					DrawAttributeWidthPopup(Parts(), widthPopupGeometry, widthPopup.tar, widthPopup.dur, paint.zoom,
						render, dc, nullptr);
					if (thumbOpacity.val > 0.000001)
						DrawAttributeSliderThumb(Parts(), style, render, dc, paint.zoom, paint.lightMaterial,
							paint.trackAccent, BarThicknessSliderThumbCenterDiameter, thumbScale.val);
					return S_OK;
				};
				hooks.press = [this](const PreviewHit& hit)
				{
					pressed = HitShape(hit);
					if (pressed)
						if (auto* button = ControlFor(*pressed)) button->pressed = true;
					return hit.kind == PreviewHitKind::PanelItem || hit.kind == PreviewHitKind::PanelControl;
				};
				hooks.release = [this]
				{
					if (pressed)
						if (auto* button = ControlFor(*pressed)) button->pressed = false;
					pressed.reset();
				};
				hooks.activate = [this](const auto& hit, auto& sandbox) { return Activate(hit, sandbox); };
				hooks.lift = [this](PanelItemRef ref)
				{
					lifted = ItemAt(ref);
					if (lifted) liftedRef = ref;
					return lifted.has_value();
				};
				hooks.place = [this](PanelItemRef source, const PanelLayoutValues&, PanelItemRef, bool)
				{
					if (lifted && lifted == ItemAt(source)) RestoreLift();
				};
				hooks.cancelLift = [this] { RestoreLift(); };
				hooks.discardDeviceCaches = [this]
				{
					for (const auto& [key, svg] : svgs) svg->ResetCache();
					for (const auto& [key, png] : pngs) png->ResetCache();
					renderer.ResetDeviceCaches();
					renderer.ResetTypographyCaches();
				};
				hooks.drawGhost = [this](FrameTarget& target, PanelItemRef ref, D2D1_POINT_2F point)
				{
					auto* render = target.BoundRenderer();
					auto* dc = target.DeviceContext();
					if (!render || !dc || !lifted || lifted != ItemAt(ref)) return E_INVALIDARG;
					const auto rect = Pixels(*shapes.at(*lifted), paint.zoom);
					const auto center = RectCenter(rect);
					D2D1_MATRIX_3X2_F original{};
					dc->GetTransform(&original);
					dc->SetTransform(D2D1::Matrix3x2F::Translation(point.x - center.x, point.y - center.y) * original);
					const auto shape = shapes.at(*lifted);
					auto backing = *shapes.at(Shape::DrawAttributeBar);
					backing.w.SetDirect(shape->w.val + 2 * ButtonGapDip);
					backing.h.SetDirect(shape->h.val + 2 * ButtonGapDip);
					render->Shape(dc, backing, UiInheritClass(shape->inhX - ButtonGapDip, shape->inhY - ButtonGapDip));
					DrawAttributeVisuals(Parts(), Feedback(), style, paint, extension, surface, renderer,
						*render, dc, origin, nullptr, {}, lifted);
					dc->SetTransform(original);
					return S_OK;
				};
				return hooks;
			}
		};

		struct PreviewGeometryPanel : GeometryAttributeVisuals
		{
			using Preset = draw3::shapes::PresetKind;
			using Category = ShapeToolbarCategory;
			static constexpr int ScrollControl = GeometryControlCount;
			static constexpr double CompactWidth = 60;
			std::optional<std::chrono::steady_clock::time_point> carouselDeadline;
			unsigned carouselSides = draw3::shapes::kMinRegularSides;
			EraserAttributeRect lastMain, lastAnchor;
			const PanelLayoutValues defaults = []
			{
				PanelLayoutValues values;
				for (const auto list : {PanelListId::GeometryPages, PanelListId::GeometryRegular,
					PanelListId::GeometrySolid, PanelListId::GeometryCoordinateFunction})
					values[list] = DefaultList(list);
				return values;
			}();
			const PanelLayoutValues* order = &defaults;
			IdtAtomic<int> pressed = -1, hovered = -1;
			IdtAtomic<double> scroll = 0;
			IdtAtomic<bool> pressCancelled = false, scrollDragging = false;
			int lifted = -1, joining = -1;
			// 抓起时的完整顺序：命中与下标仍按它解析，布局则用把抓起项移到末尾的副本收拢。
			std::optional<PanelItemRef> liftedRef;
			std::optional<PanelLayoutValues> liftSource, liftOrder;

			static Category Page(PanelListId list)
			{
				switch (list)
				{
				case PanelListId::GeometrySolid: return Category::Solid;
				case PanelListId::GeometryCoordinateFunction: return Category::CoordinateFunction;
				default: return Category::Regular;
				}
			}

			static Category Page(Preset preset)
			{
				for (const auto& entry : ShapeCategoryCatalog())
					if (entry.preset == preset) return entry.category;
				return Category::Regular;
			}

			static std::size_t SidesIndex(Preset preset)
			{
				return preset == Preset::Prism ? 1 : preset == Preset::Pyramid ? 2 : 0;
			}

			static std::size_t PatternIndex(Preset preset)
			{
				return preset != Preset::Line && preset != Preset::Arrow && preset != Preset::Polyline && preset != Preset::Arc;
			}

			static draw3::shapes::ToolSpec Tool(const PreviewShapeSandbox& shape)
			{
				using namespace draw3::shapes;
				ToolSpec tool;
				tool.preset = shape.preset;
				const auto sides = SidesIndex(tool.preset);
				tool.sides = shape.sides[sides];
				tool.rightSolid = sides != 0 && shape.rightSolid[sides - 1];
				if (tool.preset == Preset::Triangle || tool.preset == Preset::Trapezoid)
					tool.constraint = shape.constraints[tool.preset == Preset::Trapezoid];
				tool.creationMode = tool.preset == Preset::Circle ? shape.circleMode
					: tool.preset == Preset::Triangle && tool.constraint == PlanarConstraint::Equilateral
						? CreationMode::CenterRadius : DefaultCreationMode(tool.preset);
				return tool;
			}

			static draw3::shapes::Auxiliary Auxiliary(const PreviewShapeSandbox& shape)
			{
				using namespace draw3::shapes;
				const auto choices = static_cast<unsigned>(shape.auxiliaryChoices);
				const auto bits = (static_cast<unsigned>(DefaultAuxiliary(shape.preset)) & ~choices)
					| (static_cast<unsigned>(shape.auxiliary) & choices);
				return static_cast<draw3::shapes::Auxiliary>(bits) & SupportedAuxiliary(shape.preset);
			}

			GeometryAttributeVisualInput Input(const PreviewPanelLayoutContext& context, bool opening) const
			{
				using namespace draw3::shapes;
				const auto& shape = context.sandbox.shape;
				GeometryAttributeVisualInput input;
				input.main = EraserRect(context.body);
				if (context.anchor) input.anchor = EraserRect(*context.anchor);
				input.order = context.layout ? &*context.layout : &defaults;
				input.sizeMode = context.inputs.sizeMode;
				// 预览面板固定向上展开。
				input.below = false;
				input.lockSide = true;
				input.editorPreview = true;
				input.dark = GetThemeLightWeight() < 0.5;
				input.tool = Tool(shape);
				input.category = opening ? Page(shape.preset) : Page(shape.page);
				input.toolInCategory = Page(shape.preset) == input.category;
				input.circleMode = shape.circleMode;
				input.fillMode = GetToolCapabilities(shape.preset).fill ? shape.fill : draw3::shapes::FillMode::Outline;
				input.pattern = shape.patterns[PatternIndex(shape.preset)];
				input.auxiliary = Auxiliary(shape);
				input.pinned = IsAlwaysPinnedShapePreset(shape.preset);
				return input;
			}

			// 横向工作区为主栏两端；面板宽于主栏时以主栏中心对称扩到面板宽度，面板随之居中。纵向不设限。
			void ApplyWork(GeometryAttributeVisualInput& input, const PreviewPanelLayoutContext& context, UIRendering& renderer)
			{
				input.work = {-PreviewPanelUnbounded, -PreviewPanelUnbounded, PreviewPanelUnbounded, PreviewPanelUnbounded};
				const double width = ExpandedPanel(input, renderer, context.inputs.typography.revision).Width();
				const double center = (context.body.left + context.body.right) / 2.0;
				const double half = (std::max)((context.body.right - context.body.left) / 2.0, width / 2.0);
				input.work = {center - half, -PreviewPanelUnbounded, center + half, PreviewPanelUnbounded};
			}

			// 相机静态包络：向上、展开目标，含回弹峰值与阴影；与当前是否展开无关。
			std::optional<D2D1_RECT_F> Extent(const PreviewPanelLayoutContext& context, UIRendering& renderer)
			{
				if (!context.anchor) return {};
				auto input = Input(context, true);
				ApplyWork(input, context, renderer);
				const auto target = ExpandedPanel(input, renderer, context.inputs.typography.revision);
				const auto extent = UiSurfaceEnvelope(target, input.anchor, CompactWidth, UiPanelBounceProgressRange());
				const double shadow = ThemeMaterial::SurfaceShadowOutsetDip + RenderingAttribute::dirtyAntialiasPadding;
				return Pixels({extent.left - shadow, extent.top - shadow, extent.right + shadow, extent.bottom + shadow}, 1);
			}

			int ItemAt(PanelItemRef ref) const
			{
				if (ref.list != PanelListId::GeometryPages && ref.list != GeometryCategoryList(frame_.category)) return -1;
				const auto& keys = (*order)[ref.list];
				return ref.index < keys.size() ? GeometryItemForKey(ref.list, keys[ref.index]) : -1;
			}

			void BuildItems(BarSizeMode size, std::vector<PreviewHit>& items, std::vector<PreviewPanelGap>& gaps)
			{
				const auto& f = frame_;
				if (!f.visible) return;
				const auto surface = f.HitRegion();
				const auto onSurface = [surface](D2D1_POINT_2F point) { return surface.Contains(point.x, point.y); };
				// 谓词随帧复制，输入只读取最近确认的形状与裁剪。
				items.push_back({PreviewHitKind::PanelSurface, {}, Pixels(f.panel, f.zoom), {}, 0, onSurface});
				const auto add = [&](PreviewHitKind kind, EraserAttributeRect r, int item,
					std::optional<PanelItemRef> ref = {}, bool dragOnly = false)
				{
					if (r.Width() <= 0 || r.Height() <= 0) return;
					auto hit = item < GeometryControlCount ? f.hits[item] : ButtonHitSnapshot{};
					if (dragOnly) hit.enabled = true;
					items.push_back({kind, {}, Pixels(r, f.zoom), ref, static_cast<std::size_t>(item),
						[onSurface, hit, zoom = f.zoom, item](D2D1_POINT_2F point)
						{
							return onSurface(point) && (item == ScrollControl || HitTestButton(hit, point.x / zoom, point.y / zoom));
						}, false, dragOnly});
				};
				const auto grid = GeometryCategoryList(f.category);
				for (const auto list : {PanelListId::GeometryPages, grid})
				{
					const auto& keys = (*order)[list];
					const bool tabs = list == PanelListId::GeometryPages;
					const auto clip = tabs ? f.panel : f.categoryClip;
					const double reach = ButtonGapDip * f.pose.scale;
					const std::size_t columns = tabs ? keys.size() : size == BarSizeMode::Compact ? 12 : 6;
					// 插入线按收拢后的未裁剪槽位生成（滚出可见区的线由候选带裁掉），下标报告抓起前的模型下标。
					std::vector<EraserAttributeRect> slots;
					for (std::size_t index = 0; index < keys.size(); ++index)
					{
						const int item = ItemAt({list, index});
						if (item < 0) continue;
						if (item != lifted) slots.push_back(f.items[item]);
						const auto rect = IntersectEraserRect(f.items[item], clip);
						if (rect.Width() <= 0) continue;
						// 禁用占位项仅提供拖放身份，普通命中仍归面板底板。
						const bool placeholder = item < GeometryCategoryCount && !ShapeCategoryCatalog()[item].preset
							&& f.categoriesAcceptInput && f.hits[item].visible;
						if (item != lifted && (f.hits[item].enabled || placeholder))
							add(PreviewHitKind::PanelItem, rect, item, PanelItemRef{list, index}, placeholder);
					}
					if (!f.acceptsInput || (!tabs && !f.categoriesAcceptInput)) continue;
					const auto liftedIndex = liftedRef && liftedRef->list == list ? std::optional(liftedRef->index) : std::nullopt;
					if (tabs) BuildPanelLineGaps(gaps, list, slots, liftedIndex, false, reach, f.panel, f.zoom);
					else BuildPanelGridGaps(gaps, list, slots, liftedIndex, columns, reach, f.categoryPaintClip, f.zoom);
				}
				// 预览不显示参数行与样式行；分类区固定为最大网格，没有滚动条。只保留标题栏的关闭按钮。
				if (lifted < 0 && f.hits[GeometryCloseButton].enabled)
					add(PreviewHitKind::PanelControl, IntersectEraserRect(f.items[GeometryCloseButton], f.panel), GeometryCloseButton);
			}

			bool Advance(bool open, const PreviewPanelLayoutContext& context, const PreviewFrame& frame,
				const UiAnimationAdvanceContextClass& tick, UIRendering& renderer,
				std::vector<PreviewHit>& hits, std::vector<PreviewPanelGap>& gaps)
			{
				open &= context.anchor.has_value();
				if (!open) carouselDeadline.reset();
				if (!open && !motion_.Visible() && !motion_.Active()) { requestedOpen_ = hadOpen_ = false; return false; }
				Initialize();
				surface_.pct.SetDirect(PreviewPanelSurfaceOpacity());
				changed_ = active_ = false;
				auto input = Input(context, open && !requestedOpen_);
				input.open = open;
				input.opening = open && !requestedOpen_;
				if (liftedRef && liftSource)
				{
					liftOrder = *liftSource;
					auto& list = (*liftOrder)[liftedRef->list];
					if (liftedRef->index < list.size())
						std::rotate(list.begin() + liftedRef->index, list.begin() + liftedRef->index + 1, list.end());
					input.order = &*liftOrder;
				}
				if (!open)
				{
					input.category = category_;
					input.toolInCategory = Page(input.tool.preset) == category_;
					input.below = previousBelow_;
					input.anchor = OffsetEraserRect(lastAnchor, EraserRectCenterX(input.main) - EraserRectCenterX(lastMain),
						input.main.top - lastMain.top);
				}
				// 抓取来源的索引继续使用本次呈现的布局副本。
				ApplyWork(input, context, renderer);
				input.zoom = frame.scale;
				StateModeClass thicknessState;
				thicknessState.penWidthContext = context.inputs.drawPenContext;
				for (int i = 0; i < GeometryThicknessCount; ++i)
				{
					input.thicknessWidths[i] = GetBarThicknessPresetMetrics(PenModeSelectEnum::IdtPenSoftPen, i, thicknessState).appliedCanvasWidthPx;
					input.thicknessSelected[i] = static_cast<std::size_t>(i) == context.sandbox.shape.thickness;
				}
				if (!tick.animationEnabled || pressed >= 0 || lifted >= 0 || input.category != Category::Regular
					|| input.tool.preset == Preset::RegularPolygon) carouselDeadline.reset();
				// 预览几何沿用动画中的主题权重，按钮配色仍取桌面已应用的深浅档。
				// 放下或回位项从零缩放加入（与绘制、橡皮面板和主栏预览同一写法）：本次推进按非按下态把目标设回 1。
				if (joining >= 0) buttons_[joining]->pressScale.SetDirect(0);
				AdvanceVisuals(input, renderer, DesktopBarInstance().barStyle.darkStyle, tick, nullptr, scroll, hovered, pressed, pressCancelled, scrollDragging,
					[this] { scroll = 0; pressed = -1; hovered = -1; },
					[&]
					{
						// 预览按自己的帧时间推进，复用同一图标切换，不唤醒实栏交互线程。
						if (carouselDeadline && context.inputs.time >= *carouselDeadline)
						{
							carouselSides = carouselSides == draw3::shapes::kMaxRegularSides
								? draw3::shapes::kMinRegularSides : carouselSides + 1;
							carouselDeadline.reset();
						}
						return carouselSides;
					}, lifted, joining);
				if (joining >= 0)
				{
					// 放下或回位项的位置已在推进中直接落到新槽（不从末尾的隐藏槽移过去），之后只走加入的缩放动画。
					joining = -1;
					active_ = true;
				}
				panel_.SetExternalState(open, motion_.Geometry(), frame_.opacity);
				if (open && frame_.acceptsInput && rowsAcceptInput_ && frame_.categoriesAcceptInput
					&& input.category == Category::Regular && tick.animationEnabled && input.tool.preset != Preset::RegularPolygon
					&& pressed < 0 && lifted < 0)
				{
					if (!carouselDeadline) carouselDeadline = context.inputs.time + GeometryCarouselInterval;
				}
				else carouselDeadline.reset();
				if (!tick.animationEnabled) layoutTimeline_.Restart(0);
				else layoutTimeline_.Advance(tick.dtSeconds, tick.speedRate);
				requestedOpen_ = open;
				lastMain = input.main;
				lastAnchor = input.anchor;
				order = liftedRef && liftSource ? &*liftSource : categoryOrderSnapshot_ ? &*categoryOrderSnapshot_ : &defaults;
				PrepareVisuals();
				if (open) BuildItems(input.sizeMode, hits, gaps);
				return changed_ || active_;
			}

			// 预览只保留分类选中与页签切换；参数行与样式行不显示。
			bool Activate(const PreviewHit& hit, PreviewPanelSandbox& sandbox)
			{
				auto& shape = sandbox.shape;
				const int item = static_cast<int>(hit.panelControl);
				const auto set = [](auto& value, auto next)
				{
					if (value == next) return false;
					value = next;
					return true;
				};
				if (item < GeometryCategoryCount)
				{
					const auto preset = ShapeCategoryCatalog()[item].preset;
					return preset && set(shape.preset, *preset);
				}
				if (item >= GeometrySegmentBegin && item < GeometrySegmentEnd)
					return set(shape.page, GeometryCategoryList(static_cast<Category>(item - GeometrySegmentBegin)));
				return false;
			}

			void RestoreLift()
			{
				if (lifted < 0) return;
				// 放下与取消都在（新/原）槽位加入，下一次推进直接落槽并从零缩放。
				joining = std::exchange(lifted, -1);
				liftedRef.reset();
			}

			PreviewPanelHooks Hooks(UIRendering& renderer)
			{
				PreviewPanelHooks hooks;
				hooks.drawBeforeBody = true;
				hooks.extent = [this, &renderer](bool, const auto& ctx) { return Extent(ctx, renderer); };
				hooks.advance = [this](bool open, const auto& ctx, const auto& frame, const auto& tick,
					auto& measure, auto& hits, auto& gaps) { return Advance(open, ctx, frame, tick, measure, hits, gaps); };
				hooks.draw = [this](auto& render, auto* dc)
				{
					DrawVisuals(render, dc, pressed, lifted);
					return S_OK;
				};
				hooks.press = [this](const PreviewHit& hit)
				{
					if (hit.kind == PreviewHitKind::PanelSurface || hit.panelControl >= GeometryControlCount) return false;
					const auto item = static_cast<int>(hit.panelControl);
					if (item < GeometryCategoryCount && !ShapeCategoryCatalog()[item].preset) return false;
					carouselDeadline.reset();
					pressed = item;
					return true;
				};
				hooks.release = [this] { pressed = -1; };
				hooks.activate = [this](const auto& hit, auto& sandbox) { return Activate(hit, sandbox); };
				hooks.lift = [this](PanelItemRef ref)
				{
					lifted = ItemAt(ref);
					if (lifted < 0) return false;
					liftedRef = ref;
					liftSource = *order;
					order = &*liftSource;
					return true;
				};
				hooks.place = [this](PanelItemRef source, const PanelLayoutValues&, PanelItemRef, bool)
				{
					if (ItemAt(source) == lifted) RestoreLift();
				};
				hooks.cancelLift = [this] { RestoreLift(); };
				hooks.discardDeviceCaches = [this] { ResetVisualDeviceCaches(); };
				hooks.drawGhost = [this](FrameTarget& target, PanelItemRef ref, D2D1_POINT_2F point)
				{
					auto* render = target.BoundRenderer();
					auto* dc = target.DeviceContext();
					if (!render || !dc || lifted < 0 || ItemAt(ref) != lifted) return E_INVALIDARG;
					const auto rect = frame_.items[lifted];
					const auto center = Pixels(rect, frame_.zoom);
					D2D1_MATRIX_3X2_F original{};
					dc->GetTransform(&original);
					dc->SetTransform(D2D1::Matrix3x2F::Translation(point.x - (center.left + center.right) / 2,
						point.y - (center.top + center.bottom) / 2) * original);
					auto backing = surface_;
					backing.w.SetDirect(rect.Width() + 2 * ButtonGapDip);
					backing.h.SetDirect(rect.Height() + 2 * ButtonGapDip);
					render->Shape(dc, backing, UiInheritClass(rect.left - ButtonGapDip, rect.top - ButtonGapDip));
					DrawVisualItem(*render, dc, lifted);
					dc->SetTransform(original);
					return S_OK;
				};
				return hooks;
			}

			std::optional<D2D1_RECT_F> DrawnBounds() const
			{
				if (!frame_.visible) return {};
				const auto r = frame_.panel;
				const double shadow = ThemeMaterial::SurfaceShadowOutsetDip + RenderingAttribute::dirtyAntialiasPadding;
				return Pixels({r.left - shadow, r.top - shadow, r.right + shadow, r.bottom + shadow}, frame_.zoom);
			}

			std::wstring Icon(int item) const { return resourceTargets_[item]; }
			// 测试用：本帧呈现的条目矩形（纹理像素），不受命中门禁影响，布局动画中也可读。
			D2D1_RECT_F ItemBounds(int item) const { return Pixels(frame_.items[item], frame_.zoom); }
			// 测试用：条目按压倍率（放下加入时从 0 起）。
			double ItemScale(int item) const { return buttons_[item]->pressScale.val; }
			double SurfaceOpacity() const { return surface_.pct.val; }

			// UI3 自动脏区：与实栏同一登记入口，按下项与抓起项在采样时读取；加入的缩放随按压倍率写入状态。
			bool RegisterPreviewVisuals(VisualDirtyRegistry& registry, const BarPanelVisualContext& context)
			{
				return RegisterVisuals(registry, context, pressed, {[this] { return lifted; }});
			}
			void PreparePreviewVisuals() { PrepareVisuals(); }
		};

		struct PreviewEraserPanel
		{
			using Item = EraserAttributeItem;
			EraserVisualParts parts;
			EraserVisualMotion motion;
			EraserAttributePresentation presented;
			EraserAttributeLayoutInput lastInput;
			std::optional<Item> lifted;
			int pressed = -1;

			// 预览面板固定向上；横向用 shiftX 把面板限位在主栏两端内（宽于主栏时以主栏居中），工作区不设限。
			static EraserAttributeLayoutInput Input(const PreviewPanelLayoutContext& context, double zoom)
			{
				EraserAttributeLayoutInput input;
				input.main = EraserRect(context.body);
				input.anchor = EraserRect(*context.anchor);
				input.work = {-PreviewPanelUnbounded, -PreviewPanelUnbounded, PreviewPanelUnbounded, PreviewPanelUnbounded};
				input.zoom = zoom;
				input.dpiScale = context.inputs.hintScale > 0 ? context.inputs.hintScale : 1;
				input.shape = context.sandbox.eraserShape;
				input.below = false;
				input.lockPanelSide = true;
				input.sizeMode = context.inputs.sizeMode;
				if (context.layout) SetEraserLayoutOrder(input, *context.layout);
				const auto panel = ResolveEraserAttributeLayout(input).panel;
				input.shiftX = PreviewPanelShift(panel.left, panel.Width(), input.main.left, input.main.right);
				return input;
			}
			// 相机静态包络：向上、展开目标，含回弹峰值与阴影；与当前是否展开无关。
			std::optional<D2D1_RECT_F> Extent(const PreviewPanelLayoutContext& context) const
			{
				if (!context.anchor) return {};
				const double zoom = context.inputs.targetHeight / ResolveBarSizeMetrics(context.inputs.sizeMode).barHeight;
				const auto layout = ResolveEraserAttributeLayout(Input(context, zoom));
				const auto extent = UiSurfaceEnvelope(layout.panel, layout.anchor, BarDrawAttributeCompactWidth, UiPanelBounceProgressRange());
				const double shadow = ThemeMaterial::SurfaceShadowOutsetDip + RenderingAttribute::dirtyAntialiasPadding;
				return Pixels(EraserAttributeRect{extent.left - shadow, extent.top - shadow,
					extent.right + shadow, extent.bottom + shadow}, 1);
			}

			EraserAttributeRect ItemRect(Item item) const
			{
				const auto& g = parts.frame_.geometry;
				if (item == Item::Automatic) return g.automatic;
				return g.items[static_cast<int>(item)];
			}
			// 放下或回位项不从抓起时的旧位置移过去：换序起点里它的几何直接取目标槽，其余项照常补位；
			// 按钮类项再从零缩放加入（与主栏预览放回的加入动画一致）。
			void JoinAt(Item item)
			{
				const auto target = ResolveEraserAttributeLayout(lastInput);
				auto& start = motion.reorderStart_;
				const int index = static_cast<int>(item);
				if (index >= 1 && index <= 3)
				{
					start.items[index] = target.items[index];
					start.previews[index - 1] = target.previews[index - 1];
					start.previewClips[index - 1] = target.previewClips[index - 1];
					return;
				}
				if (item == Item::Automatic)
				{
					start.automatic = target.automatic;
					start.automaticDivider = target.automaticDivider;
					start.menu = target.menu;
					start.menuTitle = target.menuTitle;
					for (int i : {4, 5, 6, 7, 8, 9}) start.items[i] = target.items[i];
				}
				else
				{
					start.items[index] = target.items[index];
					if (item == Item::Palm) start.palm = target.palm;
				}
				auto& scale = parts.buttons_[item == Item::Automatic ? 4 : index].pressScale;
				scale.SetDirect(0);
				RetargetPressScale(scale, false);
			}
			std::optional<Item> ItemAt(PanelItemRef ref) const
			{
				if (ref.list == PanelListId::EraserSizes && ref.index < lastInput.sizes.size())
					return static_cast<Item>(lastInput.sizes[ref.index] + 1);
				if (ref.list == PanelListId::EraserActions && ref.index < lastInput.actions.size())
					return lastInput.actions[ref.index];
				return {};
			}
			void BuildItems(std::vector<PreviewHit>& items, std::vector<PreviewPanelGap>& gaps)
			{
				const auto& f = parts.frame_;
				if (!f.panelVisible) return;
				const auto& g = f.geometry;
				const auto add = [&](PreviewHitKind kind, EraserAttributeRect r, std::optional<PanelItemRef> ref = {}, int control = 0)
				{
					if (r.Width() > 0 && r.Height() > 0)
						items.push_back({kind, {}, Pixels(r, f.zoom), ref, static_cast<std::size_t>(control)});
				};
				add(PreviewHitKind::PanelSurface, g.panel);
				// 排序超过一帧时保留拖放几何，普通点击等到新顺序落定。
				if (!motion.reorderProgress_.IsSame() && !lifted) return;
				for (auto list : {PanelListId::EraserSizes, PanelListId::EraserActions})
				{
					std::vector<std::pair<PanelItemRef, EraserAttributeRect>> row;
					const bool sizes = list == PanelListId::EraserSizes;
					const std::size_t count = sizes ? lastInput.sizes.size() : lastInput.actions.size();
					for (std::size_t i = 0; i < count; ++i)
					{
						const PanelItemRef ref{list, i};
						const auto item = *ItemAt(ref);
						if ((g.compact && item == Item::Clear) || lifted == item) continue;
						auto rect = IntersectEraserRect(ItemRect(item), g.panel);
						if (rect.Width() <= 0 || rect.Height() <= 0) continue;
						// 自动粗细连同小箭头整块作为抓起区（预览中箭头无交互）。
						row.emplace_back(ref, rect);
						const int control = static_cast<int>(item);
						add(PreviewHitKind::PanelItem, rect, ref, control);
						if (sizes)
						{
							const auto shape = g.shape;
							const auto circle = g.previews[control - 1];
							items.back().contains = [circle, shape, corner = g.previewCornerRadius,
								reach = ButtonGapDip * f.panelPose.scale, zoom = f.zoom](D2D1_POINT_2F point)
							{
								return EraserAttributePreviewContains(circle, shape, corner, reach, point.x / zoom, point.y / zoom);
							};
						}
					}
					if (row.empty()) continue;
					const double reach = ButtonGapDip * f.panelPose.scale;
					const auto& first = row.front();
					const auto& last = row.back();
					const double outerLeft = sizes ? g.panel.left : g.dividers[g.fixedDividerIndex].right;
					// 整组（不越过固定分割线）为所有插入线的共同候选带，宿主按水平距离取最近线；中间缝从相邻项的边缘取中点。
					EraserAttributeRect band{first.second.left - reach, first.second.top, last.second.right + reach, first.second.bottom};
					for (const auto& [ref, rect] : row)
					{
						band.top = (std::min)(band.top, rect.top);
						band.bottom = (std::max)(band.bottom, rect.bottom);
					}
					const auto& fixedDivider = g.dividers[g.fixedDividerIndex];
					if (fixedDivider.Width() > 0)
					{
						if (fixedDivider.right <= EraserRectCenterX(first.second)) band.left = (std::max)(band.left, fixedDivider.right);
						if (fixedDivider.left >= EraserRectCenterX(last.second)) band.right = (std::min)(band.right, fixedDivider.left);
					}
					band = IntersectEraserRect(band, g.panel);
					const auto gap = [&](std::size_t index, double x, EraserAttributeRect line)
					{
						line = IntersectEraserRect(line, g.panel);
						if (line.Width() <= 0 || band.Width() <= 0 || band.Height() <= 0) return;
						gaps.push_back({{list, index}, {float(x * f.zoom), float(line.top * f.zoom)},
							{float(x * f.zoom), float(line.bottom * f.zoom)}, Pixels(band, f.zoom)});
					};
					gap(first.first.index, first.second.left - reach / 2,
						{(std::max)(outerLeft, first.second.left - reach), first.second.top, first.second.left, first.second.bottom});
					for (std::size_t i = 1; i < row.size(); ++i)
					{
						const auto& [ref, next] = row[i];
						const auto previous = row[i - 1].second;
						gap(ref.index, (previous.right + next.left) / 2,
							{previous.right, (std::min)(previous.top, next.top), next.left, (std::max)(previous.bottom, next.bottom)});
					}
					gap(last.first.index + 1, last.second.right + reach / 2,
						{last.second.right, last.second.top, last.second.right + reach, last.second.bottom});
				}
			}

			bool Advance(bool open, const PreviewPanelLayoutContext& context, const PreviewFrame& frame,
				const UiAnimationAdvanceContextClass& tick,
				std::vector<PreviewHit>& items, std::vector<PreviewPanelGap>& gaps)
			{
				if (open && !context.anchor) open = false;
				if (!open && !motion.panelMotion_.Visible() && !motion.menuMotion_.Visible()) return false;
				auto input = open ? Input(context, frame.scale) : lastInput;
				if (!open)
				{
					// 退场沿用已呈现侧、锚点与横向平移。
					input.main = EraserRect(context.body);
					input.anchor = OffsetEraserRect(lastInput.anchor,
						EraserRectCenterX(input.main) - EraserRectCenterX(lastInput.main), input.main.top - lastInput.main.top);
					input.below = motion.previousBelow_;
					input.zoom = frame.scale;
				}
				// 预览不提供灵敏度菜单。
				const bool menuOpen = false;
				const auto style = ReadEraserVisualStyle(GetThemeLightWeight() < 0.5);
				ConfigureEraserVisuals(parts, style);
				parts.surface_.pct.SetDirect(PreviewPanelSurfaceOpacity());
				bool changed = false, active = false;
				const bool changingSide = input.below != motion.previousBelow_;
				if (!changingSide && open && parts.frame_.panelVisible &&
					(input.actions != lastInput.actions || input.sizes != lastInput.sizes))
				{
					pressed = -1;
					BeginEraserReorder(motion);
				}
				const bool switching = AdvanceEraserMotion(motion, open, menuOpen, input.below, false, tick, nullptr, changed, active);
				input.below = motion.previousBelow_;
				input.lockPanelSide = true;
				input.lockedMenuSide = motion.menuSide_;
				if (switching) { input.sizes = lastInput.sizes; input.actions = lastInput.actions; }
				lastInput = input;
				AdvanceEraserOrder(motion, input, switching, tick, changed, active, lifted);
				if (menuOpen && motion.menuSide_ < 0) motion.menuSide_ = motion.layout_.menuBelow ? 1 : 0;
				int hovered = -1;
				if (open && !lifted && pressed < 0 && context.inputs.mouse && context.inputs.pointer && motion.reorderProgress_.IsSame())
				{
					const auto p = *context.inputs.pointer;
					const auto& old = presented;
					const auto& g = old.geometry;
					const double x = p.x / old.zoom, y = p.y / old.zoom;
					const bool menu = old.menuVisible && g.menu.Contains(x, y);
					if (menu || g.panel.Contains(x, y))
						for (int i = 0; i < 11; ++i)
						{
							if ((i >= 6 && i <= 9) != menu || !g.items[i].Contains(x, y)) continue;
							if (i >= 1 && i <= 3 && !EraserAttributePreviewContains(g.previews[i - 1],g.shape,
								g.previewCornerRadius,ButtonGapDip * old.panelPose.scale,x,y)) continue;
							// 小箭头在预览中无交互，悬停归自动粗细按钮。
							hovered = i == 5 ? 4 : i;
							break;
						}
				}
				using Inkeys::Drawing::Draw3::SpeedEraser::BaseSizePresets;
				const EraserVisualSelection selection{context.sandbox.eraserPattern, context.sandbox.eraserTheme,
					context.sandbox.eraserAutomatic, context.sandbox.eraserPalm,
					static_cast<int>(BaseSizePresets[context.sandbox.eraserSize]), context.sandbox.eraserSensitivity, hovered, pressed};
				AdvanceEraserVisuals(parts, motion, input, frame.scale, open, menuOpen, selection, style, tick, changed, active);
				PrepareEraserVisuals(parts);
				if (open) BuildItems(items, gaps);
				return changed || active;
			}
			bool Activate(const PreviewHit& hit, PreviewPanelSandbox& sandbox)
			{
				const int item = static_cast<int>(hit.panelControl);
				if (item >= 1 && item <= 3)
				{
					const auto size = static_cast<std::size_t>(item - 1);
					const bool changed = sandbox.eraserSize != size;
					sandbox.eraserSize = size;
					return changed;
				}
				if (item == 4) { sandbox.eraserAutomatic = !sandbox.eraserAutomatic; return true; }
				if (item == 10) { sandbox.eraserPalm = !sandbox.eraserPalm; return true; }
				return false; // 清空在沙盒中不执行业务动作；预览不提供灵敏度菜单。
			}
			PreviewPanelHooks Hooks()
			{
				PreviewPanelHooks hooks;
				// 实栏在主栏之前绘制橡皮面板，主栏覆盖开合中的重叠部分。
				hooks.drawBeforeBody = true;
				hooks.extent = [this](bool, const auto& context) { return Extent(context); };
				hooks.advance = [this](bool open, const auto& context, const auto& frame, const auto& tick,
					auto&, auto& items, auto& gaps) { return Advance(open, context, frame, tick, items, gaps); };
				hooks.draw = [this](auto& render, auto* dc)
				{
					DrawEraserVisuals(parts, render, dc, lifted);
					return S_OK;
				};
				hooks.press = [this](const PreviewHit& hit)
				{
					if (hit.kind == PreviewHitKind::PanelSurface) return false;
					pressed = static_cast<int>(hit.panelControl);
					return true;
				};
				hooks.release = [this] { pressed = -1; };
				hooks.activate = [this](const auto& hit, auto& sandbox) { return Activate(hit, sandbox); };
				hooks.lift = [this](PanelItemRef ref)
				{
					const auto item = ItemAt(ref);
					if (!item || (parts.frame_.geometry.compact && *item == Item::Clear) || ItemRect(*item).Width() <= 0)
						return false;
					lifted = item;
					BeginEraserReorder(motion);
					return true;
				};
				auto restore = [this]
				{
					if (!lifted) return;
					const auto item = *std::exchange(lifted, std::nullopt);
					BeginEraserReorder(motion);
					JoinAt(item);
				};
				hooks.place = [this](PanelItemRef source, const PanelLayoutValues& accepted, PanelItemRef, bool)
				{
					if (!lifted || ItemAt(source) != lifted) return;
					const auto item = *std::exchange(lifted, std::nullopt);
					// 宿主已应用落点和移动方式；记录接受的顺序，下一帧沿用本次起点。
					SetEraserLayoutOrder(lastInput, accepted);
					BeginEraserReorder(motion);
					JoinAt(item);
				};
				hooks.cancelLift = restore;
				hooks.discardDeviceCaches = [this] { ResetEraserVisualDeviceCaches(parts); };
				hooks.drawGhost = [this](FrameTarget& target, PanelItemRef source, D2D1_POINT_2F point)
				{
					auto* dc = target.DeviceContext();
					auto* renderer = target.BoundRenderer();
					if (!renderer || !lifted || lifted != ItemAt(source)) return E_INVALIDARG;
					const auto rect = ItemRect(*lifted);
					const auto zoom = parts.frame_.zoom;
					const auto x = float(EraserRectCenterX(rect) * zoom), y = float(EraserRectCenterY(rect) * zoom);
					D2D1_MATRIX_3X2_F original{};
					dc->GetTransform(&original);
					dc->SetTransform(D2D1::Matrix3x2F::Translation(point.x - x, point.y - y) * original);
					auto background = parts.surface_;
					background.w.SetDirect(rect.Width() + 2 * ButtonGapDip);
					background.h.SetDirect(rect.Height() + 2 * ButtonGapDip);
					renderer->Shape(dc, background, UiInheritClass(rect.left - ButtonGapDip, rect.top - ButtonGapDip));
					DrawEraserItem(parts, *renderer, dc, *lifted);
					dc->SetTransform(original);
					return S_OK;
				};
				return hooks;
			}
		};
	}

	struct BarContentInstance::State
	{
		BarLayoutModel model;
		std::uint64_t revision = 0, serial = 0, drawn = 0;
		std::optional<Position> lifted;
		std::optional<PanelItemRef> liftedPanelItem;
		PreviewPanel pressedPanel = PreviewPanel::None;
		PreviewPanelSandbox panelSandbox;
		std::optional<PanelLayoutValues> panelLayout;
		PreviewEraserPanel eraserPanel;
		PreviewDrawPanel drawPanel;
		PreviewGeometryPanel geometryPanel;
		std::array<PreviewPanelHooks, 3> panelHooks;
		bool initialized = false, styleDirty = false;
		// 抓起期间锁住相机适配宽度（抓起前的目标宽），避免窄宿主里底板越缩、按钮越大。
		double editWidth = 0, targetWidth = 0;
		// 沙盒状态：默认绘制模式（软笔）；样式键变化时才重新解析按钮内容。
		StateModeSelectEnum mode = StateModeSelectEnum::IdtPen;
		std::optional<long long> styleKey;
		std::array<std::vector<ButtonPtr>, 4> entries;
		std::unordered_map<std::string, ButtonPtr> singletons;
		ButtonPtr boundary[2], more, redo, pierce, ghost;
		std::string ghostId;
		// main 与真实主栏 buttonList 同序且保留隐藏实例；visible 与 main 逐项对应。
		std::vector<ButtonPtr> main;
		std::vector<BarMainButtonLayoutEntry> visible;
		std::unordered_map<BarButtonClass*, PreviewHit> identities;
		BarMoreButtonSnapshotClass panelButtons;
		Microsoft::WRL::ComPtr<ID2D1DrawingStateBlock1> drawingState;
		UiShapeClass body, panel, divider, close;
		UiSVGClass closeSvg;
		UiValueClass progress{0}, opacity{0}, press{1};
		MoreLayoutMotion moreLayout;
		// 相机只读目标布局：缩放与主栏上方预留随目标变化平滑过渡，从不读取动画中的宽度或 More 进度。
		UiValueClass cameraZoom{1}, cameraTop{0}, cameraBottom{0};
		// 相机按主栏模型累积内容宽度与上方预留（DIP），临时抓起时保留已测得的尺寸。
		double cameraWidth = 0, cameraTopReserve = 0;
		std::optional<BarSizeMode> cameraSize;
		bool cameraSnap = false;
		// 面板项放下或回位后、下一次推进之前为真：加入从零缩放起步，这一帧必须推进（挂起也不把时钟置为闲置）。
		bool panelJoinPending = false;
		MainBarBatchState batch;
		RecallChromeView recall;

		FrameAnimationClock clock;
		PreviewGeometry pending, presented;
		PreviewInputs inputs;
		PreviewFrame frame;
		std::optional<UiShapeClass> hintShape;
		BarHoverHintRect hintRect;
		MainBarHoverState hint;
		MainBarHoverSource hintSource;
		std::uint64_t hintSerial = 0;
		ButtonPtr hovered;
		// 按压中的实例（或 X）；松开后悬停暂停到下一次指针移动，与真实主栏一致。
		ButtonPtr pressed;
		std::optional<std::uint64_t> hoverSuppressedSerial;
		// ---- 表面帧管线（F，ui3-layers.md §7.1）：出帧需求、损伤、受理与重试只走 UI3 管线；预览纹理是局部更新的呈现。
		// 声明顺序即构造顺序：跟踪器、决策先于管线（管线引用它们，State 在堆上地址稳定）。
		// 能力取默认：不需要保活像素；调试框由本表面按管线给出的范围描边。坐标均为纹理像素。
		DirtyRegionTracker tracker;
		SurfacePresentDecision decision;
		SurfaceFramePipeline pipeline{tracker, decision};
		static constexpr DirtyVisualKey MembersDirtyKey = 1;  // 登记表有损伤时的分类键（只作标记，不观察）
		static constexpr DirtyVisualKey PrimaryLightKey = 2, CursorLightKey = 3, HoverHintKey = 4;
		// 成员登记表：主栏内容、绘制/形状/橡皮面板都用与实栏同一套共享入口登记。
		VisualDirtyRegistry visuals;
		MainContentVisualState mainVisuals;
		bool mainVisualsRegistered = false;
		std::array<bool, 3> panelVisualsRegistered{};  // 绘制、形状、橡皮
		VisualAttempt preparedAttempt;  // 最近一次准备的登记表候选：开帧时并入，受理时只确认它
		double visualZoom = 1;          // 采样缩放（本帧预览缩放；纹理像素 = DIP × 缩放，映射为恒等）
		bool advanceFact = false, lightingFact = false;  // 自上次开计划以来的推进与光照事实（多次推进取或）
		RECT hintBounds{};              // 悬停提示（含阴影）的纹理像素范围
		// 本次计划的调试框（Draw 按它描边）：debugFrame 为红/绿框，debugFinal 为末帧（绿），debugSurface 为纹理范围，
		// debugShown 为设置页实际贴出的范围（蓝框按它描边；调试关闭时清空）。
		bool debugEnabled = false, debugFinal = false;
		DebugFrameRect debugFrame{};
		RECT debugFrameBounds{}, debugSurface{}, debugShown{};
		// 编辑器只持有拖放、相机与沙盒；绘制器、面板、光照和 More 开合属于主栏实例。
		BarUISetClass owner;
		State() : owner(BarInstancePolicy::Preview(), UIRenderingServices{
			[this] { return owner.barMedia.formatCache.get(); }, [this] { ResetCaches(); },
			[this] { return inputs.typography.revision; }, [this] { return inputs.typography; } })
		{
			// 组件页预览不跟随“栏目背景/内容透明度”设置：常驻表面与内容固定按主题默认值显示。
			owner.spec.SetExternalResidentBackgroundOpacity(Inkeys::ResidentBackgroundOpacityThemeDefault / 100.0);
			owner.spec.SetExternalResidentContentOpacity(Inkeys::ResidentContentOpacityDefault / 100.0);
			body.Initialization(0,0,80,80,8,8,ButtonFrameThicknessDip,GetThemeColor(ThemeColorEnum::Surface),GetThemeColor(ThemeColorEnum::SurfaceFrame));
			panel = body;
			for (auto* shape : {&body,&panel})
			{
				shape->enable.Initialization(true);
				shape->frameRendering = UiFrameRenderingEnum::PointLight;
				shape->frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
				shape->themeSurface = true;
				shape->framePct = UiPctClass(BarMainBarFrameOpacity);
			}
			body.pct.SetDirect(BarMainBarFillOpacity);
			body.residentSurface = true;
			body.lightFillOpacityScale = ThemeMaterial::LightResidentSurfaceOpacityScale;
			divider.Initialization(0,0,1,1,0.5,0.5,1,GetThemeColor(ThemeColorEnum::SurfaceFrame),nullopt);
			close.Initialization(0,0,30,30,4,4,1,GetThemeColor(ThemeColorEnum::PressedFill),nullopt);
			close.framePct = UiPctClass(0);
			divider.enable.Initialization(true);
			close.enable.Initialization(true);
			closeSvg.Initialization(0,0,GetThemeColor(ThemeColorEnum::IconPrimary),nullopt);
			closeSvg.InitializationFromResource(L"UI", L"barCloseSmall");
			closeSvg.enable.Initialization(true);
		}

		PreviewPanel OpenPanel() const
		{
			if (owner.barState.drawAttribute) return PreviewPanel::Draw;
			if (owner.barState.geometryAttribute) return PreviewPanel::Geometry;
			if (owner.barState.eraserAttribute) return PreviewPanel::Eraser;
			return PreviewPanel::None;
		}
		void SelectPanel(PreviewPanel panel)
		{
			owner.barState.drawAttribute = panel == PreviewPanel::Draw;
			owner.barState.geometryAttribute = panel == PreviewPanel::Geometry;
			owner.barState.eraserAttribute = panel == PreviewPanel::Eraser;
		}
		MoreChrome Chrome() { return {&panel,&divider,&close,&closeSvg,press}; }
		// 悬停/按压对账（规范 §7）：输入只写各按钮的请求字与 X 的按下状态，推进时在这里施加视觉。
		// 预览的输入与推进在设置页渲染线程同一调用栈，推进开头对账即同帧生效。遍历全部持有的按钮：
		// 移出布局期间写入的请求（如松开后的 Press(false)）也在本帧施加，重复对账是幂等的。
		void ReconcileHoverPress()
		{
			const auto reconcile = [](const ButtonPtr& b)
			{
				if (b) b->hoverPressApplied.Reconcile(b->hoverPressRequest, PreviewButtonHoverOps{*b});
			};
			for (const auto& zone : entries) for (const auto& b : zone) reconcile(b);
			for (const auto& [id, b] : singletons) reconcile(b);
			for (const auto* b : {&boundary[0], &boundary[1], &more, &redo, &pierce}) reconcile(*b);
			// More 的 X 只有按下：按压倍率由 moreClosePress 派生（同实栏固定控件）。
			RetargetPressScale(press, owner.barState.moreClosePress);
		}
		void ResetPanelCaches()
		{
			for (auto& hooks : panelHooks)
				if (hooks.discardDeviceCaches) hooks.discardDeviceCaches();
		}
		void ResetCaches()
		{
			ResetPanelCaches();
			drawingState.Reset();
			if (owner.barMedia.formatCache) owner.barMedia.formatCache->CleanAll();
			auto reset = [](const ButtonPtr& b)
			{
				if (!b) return;
				b->icon.ResetCache();
				b->pngIcon.ResetCache();
				if (b->badge) b->badge->svg.ResetCache();
			};
			for (auto& zone : entries) for (auto& b : zone) reset(b);
			for (const auto& entry : singletons) reset(entry.second);
			for (auto& b : {boundary[0],boundary[1],more,redo,pierce}) reset(b);
			reset(ghost);
			closeSvg.ResetCache();
		}
		// 插件组件目录同步后注册项有变的 ID（新注册或刚注销）：下一次 Rebuild 给它们换新副本，随后清空。
		std::unordered_set<std::string> refreshIds;
		// 未知按钮：布局里有条目、却没有注册项的扩展组件（插件停用、卸载、没加载或出错）。只有组件页预览
		// 给它画一个占位按钮，好让用户移动或删除；真实主栏不渲染它。注册项出现后占位换成真按钮。
		ButtonPtr unknownPrototype;
		bool IsUnknownId(const std::string& id) const
		{
			return IsExtensionBarButtonId(id) && !owner.barButtonSet.IsRegistered(id);
		}
		bool IsUnknownButton(const BarButtonClass& button) const
		{
			return button.preset == BarButtonPresetEnum::None && IsUnknownId(button.id);
		}
		ButtonPtr MakeUnknown(const std::string& id)
		{
			if (!unknownPrototype)
			{
				auto prototype = std::make_shared<BarButtonClass>();
				prototype->size = ButtonSizeEnum::twoTwo;
				prototype->baseSize = ButtonSizeEnum::twoTwo;
				prototype->hide = false;
				prototype->only = false;
				prototype->name.Initialization(0.0, 0.0, 0.0, 0.0, IW(I18nKey.UI.Bar.Components.UnknownLabel), 0.0);
				prototype->name.enable.Initialization(true);
				prototype->button.Initialization(0.0, 0.0, 0.0, 0.0, 4.0, 4.0, nullopt, GetThemeColor(ThemeColorEnum::Surface), nullopt);
				prototype->button.enable.Initialization(true);
				prototype->icon.Initialization(0.0, 0.0, GetThemeColor(ThemeColorEnum::IconPrimary), nullopt);
				prototype->icon.InitializationFromResource(L"UI", L"barQuestion");
				prototype->icon.enable.Initialization(true);
				unknownPrototype = std::move(prototype);
			}
			auto button = Clone(*unknownPrototype);
			button->id = id;
			return button;
		}
		// 未知按钮的提示：“未知组件”加完整 ID，用户据此认出是哪个插件的。ID 来自配置文件，只保留可见的 ASCII。
		std::wstring UnknownHint(const std::string& id) const
		{
			std::wstring wide;
			for (const char c : id.substr(0, 96)) wide.push_back(c >= 0x20 && c < 0x7F ? static_cast<wchar_t>(c) : L'?');
			const std::wstring format = IW(I18nKey.SettingsUI.Component.UnknownHint);
			try { return std::vformat(format, std::make_wformat_args(wide)); }
			catch (const std::format_error&) { return wide; }
		}
		void PreparePrototypes()
		{
			ghost.reset();
			if (!owner.barButtonSet.GetMoreButton())
			{
				owner.barButtonSet.PresetInitialization();
				owner.barButtonSet.RegisterBuiltInComponents();
				// 首次进入组件页时插件组件多半已经在目录里。预览不执行动作，点击由注册入口清掉。
				(void)owner.barButtonSet.SyncPluginComponents();
			}
			else owner.barButtonSet.RefreshLocalizedText();
			if (unknownPrototype) unknownPrototype->name.SetStringImmediate(IW(I18nKey.UI.Bar.Components.UnknownLabel));
			auto refresh = [](ButtonPtr& slot, const BarButtonClass* prototype)
			{
				if (!prototype) return;
				if (slot) slot->name.SetStringImmediate(prototype->name.content.GetTar());
				else slot = Clone(*prototype);
			};
			const auto* line = owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Divider)];
			for (auto& b : boundary) refresh(b,line);
			refresh(redo,owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Redo)]);
			refresh(pierce,owner.barButtonSet.preset[static_cast<int>(BarButtonPresetEnum::Pierce)]);
			refresh(more,owner.barButtonSet.GetMoreButton());
			// 原型刷新后按当前语言与沙盒状态重新解析样式。
			styleKey.reset();
		}
		// 与真实主栏 Update*ButtonStyle 共用解析；沙盒没有画布内容、白板与放映，绘制为软笔。
		void ApplyStyle(BarButtonClass& b, bool immediate, bool separate)
		{
			std::optional<MainBarContentStyle> style;
			switch (b.preset.load())
			{
			case BarButtonPresetEnum::Select:
				style = ResolveSelectStyle(false, separate, mode == StateModeSelectEnum::IdtSelection);
				break;
			case BarButtonPresetEnum::Draw:
				style = ResolveDrawStyle(mode == StateModeSelectEnum::IdtPen, false, false, false);
				break;
			case BarButtonPresetEnum::Eraser:
				style = ResolveEraserStyle(mode == StateModeSelectEnum::IdtEraser);
				break;
			case BarButtonPresetEnum::Geometry:
			{
				const bool selected = mode == StateModeSelectEnum::IdtShape;
				style = ResolveGeometryStyle(selected, selected && IsAlwaysPinnedShapePreset(panelSandbox.shape.preset),
					PreviewGeometryPanel::Tool(panelSandbox.shape));
				if (b.badge) b.badge->shown = style->badge;
				break;
			}
			case BarButtonPresetEnum::Whiteboard: style = ResolveWhiteboardStyle(false, false, false); break;
			case BarButtonPresetEnum::Pierce: style = ResolvePierceStyle(); break;
			default: break;
			}
			if (style) b.TransitionContent(style->icon, style->LocalizedLabel(I18n::getW, ShapeToolLabel), immediate);
			// TransitionContent 的 immediate 只管文字，图标总会淡出淡入；克隆自原型的新按钮与首帧须直接换图标，
			// 否则首次进入组件页时选中按钮（如绘制）的图标会闪一下。
			if (style && immediate && b.iconKind == ButtonIconKindEnum::Svg && !style->icon.empty())
				b.icon.InitializationFromResource(L"UI", style->icon);
		}
		long long StyleKey(bool separate) const
		{
			const auto tool = PreviewGeometryPanel::Tool(panelSandbox.shape);
			return static_cast<long long>(mode) + 16LL * static_cast<int>(tool.preset)
				+ 4096LL * static_cast<int>(tool.creationMode) + 65536LL * static_cast<int>(tool.sides)
				+ (separate ? 1LL << 40 : 0) + (IsAlwaysPinnedShapePreset(tool.preset) ? 1LL << 41 : 0);
		}
		void RefreshLabel(const std::string& id, BarButtonClass& button) const
		{
			BarButtonRegistrationClass registration;
			if (owner.barButtonSet.TryGetRegistration(id, registration) && registration.button)
				button.name.SetStringImmediate(registration.button->name.content.GetTar());
			else if (unknownPrototype && IsUnknownButton(button))
				button.name.SetStringImmediate(unknownPrototype->name.content.GetTar());
		}
		ButtonPtr Create(const BarButtonClass& prototype)
		{
			auto button = Clone(prototype);
			ApplyStyle(*button, true, GetSelectAndClickThroughMode() == 1);
			return button;
		}
		ButtonPtr Make(const std::string& id, bool forLayout = false)
		{
			BarButtonRegistrationClass registration;
			if (!owner.barButtonSet.TryGetRegistration(id, registration) || !registration.button)
				return IsUnknownId(id) ? MakeUnknown(id) : ButtonPtr{};
			if (!forLayout || registration.allowMultiple) return Create(*registration.button);
			auto& button = singletons[id];
			if (!button) button = Create(*registration.button);
			return button;
		}
		// 抓起项移出列表后再放回：换成新克隆，与从组件库添加一样在目标位置出现并播放加入动画，
		// 不从旧位置飞来；单例同步替换，保证后续 Rebuild 复用的是同一个新实例。
		ButtonPtr Fresh(const std::string& id)
		{
			BarButtonRegistrationClass registration;
			if (!owner.barButtonSet.TryGetRegistration(id, registration) || !registration.button)
				return IsUnknownId(id) ? MakeUnknown(id) : ButtonPtr{};
			auto button = Create(*registration.button);
			if (!registration.allowMultiple) singletons[id] = button;
			// 伴随项（撤回的重做、定格的穿透）随主项一起移出列表，放回时一并换新。
			const auto companion = [&](ButtonPtr& slot, BarButtonPresetEnum preset)
			{
				if (const auto* prototype = owner.barButtonSet.preset[static_cast<int>(preset)]) slot = Clone(*prototype);
			};
			if (inputs.sizeMode == BarSizeMode::Large && button->preset == BarButtonPresetEnum::Recall)
				companion(redo, BarButtonPresetEnum::Redo);
			if (button->preset == BarButtonPresetEnum::Freeze) companion(pierce, BarButtonPresetEnum::Pierce);
			styleDirty = true;
			return button;
		}
		bool HasVisibleMoreItems(const BarLayoutModel& layout) const
		{
			const auto& items = layout[Segment::More];
			const auto& buttons = entries[static_cast<size_t>(Segment::More)];
			for (size_t i = 0; i < items.size(); ++i)
				if (buttons[i] && items[i].Visible) return true;
			return false;
		}
		void ClearHint()
		{
			// 布局替换后，静止指针不能沿用旧实例的提示；下次移动再登记。
			hint = {};
			hintSource = {};
			hintSerial = inputs.pointerSerial;
		}
		void Rebuild(const BarLayoutModel& next)
		{
			if (!owner.barButtonSet.GetMoreButton()) PreparePrototypes();
			for (size_t zone = 0; zone < entries.size(); ++zone)
			{
				const auto& previous = model.segments[zone];
				const auto& items = next.segments[zone];
				std::unordered_map<std::string, std::vector<size_t>> oldGroups, newGroups;
				std::vector<ButtonPtr> ordered(items.size());
				for (size_t index = 0; index < entries[zone].size(); ++index)
					oldGroups[previous[index].Id].push_back(index);
				for (size_t index = 0; index < items.size(); ++index)
				{
					const auto& id = items[index].Id;
					BarButtonRegistrationClass registration;
					if (!owner.barButtonSet.TryGetRegistration(id, registration) || !registration.button)
					{
						// 未知按钮与可多份的组件一样按位置成组复用；Make 给出占位按钮。其余没有注册项的条目照旧留空。
						if (IsUnknownId(id)) newGroups[id].push_back(index);
						continue;
					}
					if (registration.allowMultiple) newGroups[id].push_back(index);
					else ordered[index] = Make(id, true);
				}
				for (const auto& [id, group] : newGroups)
				{
					const auto old = oldGroups.find(id);
					// 与实栏一致：同段单份可换位置；多份只有位置和可见性均对应才复用。
					// 刚换过注册的插件组件不复用旧副本：它们克隆自上一次注册的原型。
					const bool reuse = old != oldGroups.end() && !refreshIds.contains(id) && old->second.size() == group.size()
						&& (group.size() == 1 || std::equal(group.begin(), group.end(), old->second.begin(),
							[&](size_t current, size_t prior) { return current == prior && items[current].Visible == previous[prior].Visible; }));
					for (size_t index = 0; index < group.size(); ++index)
					{
						auto& slot = ordered[group[index]];
						if (reuse) slot = entries[zone][old->second[index]];
						// 旧位置原本是空的（例如条目刚从“没有按钮”变成未知按钮）时同样新建。
						if (!slot) slot = Make(id, true);
					}
				}
				entries[zone] = std::move(ordered);
			}
			if (!HasVisibleMoreItems(next)) owner.barState.moreExpanded = false;
			// 新加入或重新启用的按钮须使用当前沙盒样式，不取离开布局前的样式。
			styleDirty = true;
			refreshIds.clear();
		}
		void ResetCameraEnvelope()
		{
			// 重算内容尺寸，保留相机的动画值和时钟，从当前姿态过渡到新目标。
			cameraWidth = cameraTopReserve = 0;
		}
		void Invalidate()
		{
			drawn = 0;
			frame.frameId = 0;
			presented = {};
		}
		BarButtonClass* Preset(BarButtonPresetEnum id) const
		{
			for (const auto& b : main)
				if (b && b->preset == id) return b.get();
			return nullptr;
		}
		// 命中项映射回按钮实例（主栏与 More 面板）；只有可交互的按钮返回实例。
		ButtonPtr ButtonAt(const PreviewHit& hit) const
		{
			if (hit.kind == PreviewHitKind::More) return more;
			if (hit.kind != PreviewHitKind::Item && hit.kind != PreviewHitKind::Companion) return {};
			if (hit.position && hit.position->segment == Segment::More && !owner.barState.moreExpanded) return {};
			for (const auto* list : {&main, &panelButtons.explicitMore})
				for (const auto& b : *list)
				{
					const auto found = identities.find(b.get());
					if (found == identities.end() || found->second.kind != hit.kind || !b->IsVisible()) continue;
					if (found->second.position && hit.position && SamePosition(*found->second.position, *hit.position)) return b;
				}
			return {};
		}
		// 与真实主栏 Load 同序；仅大尺寸在撤回前插入 Redo 伴随项。
		void Project()
		{
			main.clear(); visible.clear(); panelButtons.explicitMore.clear(); identities.clear();
			const bool compact = inputs.sizeMode == BarSizeMode::Compact;
			const bool selection = mode == StateModeSelectEnum::IdtSelection;
			const bool separate = GetSelectAndClickThroughMode() == 1;
			const bool whiteboard = owner.policy.TrimForWhiteboard(inputs.whiteboard);
			const auto a2 = ResolveBarA2Projection(inputs.presentation, whiteboard, inputs.whiteboardEnabled, separate, selection, inputs.freezeAvailable);
			recall = ResolveRecallChrome({}, selection, compact);
			const MainBarPresentationInput presentation{ mode, whiteboard, false, inputs.whiteboardEnabled,
				inputs.freezeAvailable, false, false, false, inputs.settingsVisible, owner.barState.moreExpanded, compact, a2, recall };
			if (const auto key = StyleKey(separate); styleDirty || styleKey != key)
			{
				const bool immediate = !initialized || !styleKey;
				for (auto& zone : entries) for (auto& b : zone) if (b) ApplyStyle(*b, immediate, separate);
				if (pierce) ApplyStyle(*pierce, immediate, separate);
				styleKey = key;
				styleDirty = false;
			}
			auto apply = [&](const ButtonPtr& b)
			{
				auto [size, hide, state] = ResolveMainBarPresentation(b->preset.load(), b->baseSize.load(), presentation);
				b->size = size;
				b->userVisible = true;
				b->hide = hide;
				// 与实栏的状态写入口一致：插件组件的禁用、选中取自目录。未知按钮没有功能，按禁用的样子画。
				if (b->preset.load() == BarButtonPresetEnum::None)
				{
					if (const auto plugin = owner.barButtonSet.PluginComponentState(b->id)) state = *plugin;
					else if (IsUnknownId(b->id)) state = WidgetState::Disable;
				}
				b->state->state = state;
			};
			auto append = [&](const ButtonPtr& b, PreviewHitKind kind, std::optional<Position> pos)
			{
				if (!b) return;
				apply(b);
				identities.emplace(b.get(), PreviewHit{kind,pos});
				if (pos && pos->segment == Segment::More) panelButtons.explicitMore.push_back(b);
				else { main.push_back(b); visible.push_back({b.get(),b->size.load(),b->IsVisible()}); }
			};
			auto appendZone = [&](Segment zone)
			{
				auto& buttons = entries[static_cast<size_t>(zone)];
				for (size_t i = 0; i < buttons.size(); ++i)
				{
					const Position pos{zone,i};
					const auto& b = buttons[i];
					// 与真实主栏一致：用户隐藏的条目不进入运行时列表。
					if (!b || !model[zone][i].Visible) continue;
					b->baseSize = BarButtonSetClass::ToRuntimeSize(model[zone][i].Size);
					// 抓起项（及其伴随项）直接移出运行时列表，其余按钮靠布局动画补位，不做隐藏收拢。
					if (lifted && SamePosition(*lifted,pos)) continue;
					const auto key = b->preset.load();
					if (!compact && key == BarButtonPresetEnum::Recall) append(redo, PreviewHitKind::Companion, pos);
					if (key == BarButtonPresetEnum::Freeze) append(pierce, PreviewHitKind::Companion, pos);
					append(b, key == BarButtonPresetEnum::Divider ? PreviewHitKind::UserDivider : PreviewHitKind::Item, pos);
				}
			};
			appendZone(Segment::A1);
			append(boundary[0], PreviewHitKind::Boundary, {});
			appendZone(Segment::B1);
			append(more, PreviewHitKind::More, {});
			append(boundary[1], PreviewHitKind::Boundary, {});
			appendZone(Segment::A2);
			appendZone(Segment::More);
		}
		PreviewPanelHooks* Hooks(PreviewPanel panel)
		{
			const auto index = static_cast<std::size_t>(panel);
			return index > 0 && index <= panelHooks.size() ? &panelHooks[index - 1] : nullptr;
		}
		// 管线第 1 步（ui3-layers §7.1）：各共享入口懒登记一次 → 同步本帧按钮继承 → 准备登记表候选，有成员损伤时标记分类键。
		// 采样上下文：缩放取本帧预览缩放，映射为恒等（预览绘制坐标即纹理像素，主栏底的继承已含 overflowTop）。
		void PrepareVisualMembers()
		{
			visualZoom = frame.scale;
			BarPanelVisualContext context;
			context.zoom = [this] { return visualZoom; };
			context.map = [](const RECT& bounds) { return bounds; };
			context.mappingState = [this](VisualStateWriter& out) { out.Real(visualZoom); };
			if (!panelVisualsRegistered[0] && drawPanel.initialized)
			{
				RegisterDrawAttributeVisuals(visuals, drawPanel.VisualSource(), context);
				panelVisualsRegistered[0] = true;
			}
			if (!panelVisualsRegistered[1]) panelVisualsRegistered[1] = geometryPanel.RegisterPreviewVisuals(visuals, context);
			if (!panelVisualsRegistered[2])
				panelVisualsRegistered[2] = RegisterEraserVisuals(eraserPanel.parts, visuals, context, [this] { return eraserPanel.lifted; });
			MainContentVisualSource source;
			source.zoom = context.zoom;
			source.mapBody = source.mapRigid = context.map;
			source.mainState = source.moreState = context.mappingState;
			source.body = [this] { return &body; };
			source.morePanel = [this] { return &panel; };
			source.moreDivider = [this] { return &divider; };
			source.moreClose = [this] { return &close; };
			source.moreCloseSvg = [this] { return &closeSvg; };
			source.closePressScale = &press;
			if (!mainVisualsRegistered)
			{
				RegisterMainContentVisuals(visuals, source, mainVisuals);
				mainVisualsRegistered = true;
			}
			PrepareMainContentButtonVisuals(visuals, source, mainVisuals, main, panelButtons);
			geometryPanel.PreparePreviewVisuals();
			PrepareEraserVisuals(eraserPanel.parts);
			// 登记表采样文字时记下本字号帧序号，字号修正是否已交给登记表据此判断（同桌面）。
			const UiFontCorrectionClass::RegistryFrameScope fontRegistryFrame(owner.spec.FontFrameSerial());
			preparedAttempt = visuals.Prepare();
			if (preparedAttempt.HasDamage()) tracker.MarkChanged(MembersDirtyKey);
		}
		void BuildGeometry();
	};

	D2D1_RECT_F PreviewTestAccess::HintBounds(const BarContentInstance& instance)
	{
		if (!instance.state_->hint.shown) return {};
		const auto& r = instance.state_->hintRect;
		return D2D1::RectF(float(r.left),float(r.top),float(r.right),float(r.bottom));
	}
	const PreviewGeometry& PreviewTestAccess::PendingGeometry(const BarContentInstance& instance)
	{
		return instance.state_->pending;
	}
	D2D1_RECT_F PreviewTestAccess::EraserFixedDividerBounds(const BarContentInstance& instance)
	{
		const auto& frame = instance.state_->eraserPanel.presented;
		return Pixels(frame.geometry.dividers[frame.geometry.fixedDividerIndex], frame.zoom);
	}
	std::vector<D2D1_RECT_F> PreviewTestAccess::EraserDrawnBounds(const BarContentInstance& instance)
	{
		const auto& frame = instance.state_->eraserPanel.parts.frame_;
		std::vector<D2D1_RECT_F> bounds;
		const double shadow = ThemeMaterial::SurfaceShadowOutsetDip + RenderingAttribute::dirtyAntialiasPadding;
		const auto add = [&](EraserAttributeRect r)
		{
			bounds.push_back(Pixels(EraserAttributeRect{r.left - shadow, r.top - shadow, r.right + shadow, r.bottom + shadow},
				frame.zoom));
		};
		if (frame.panelVisible) add(frame.geometry.panel);
		if (frame.panelVisible && frame.menuVisible) add(frame.geometry.menu);
		return bounds;
	}
	std::vector<D2D1_RECT_F> PreviewTestAccess::DrawPanelDrawnBounds(const BarContentInstance& instance)
	{
		const auto& panel = instance.state_->drawPanel;
		std::vector<D2D1_RECT_F> bounds;
		if (!panel.initialized) return bounds;
		using Shape = PreviewDrawPanel::Shape;
		const double shadow = ThemeMaterial::SurfaceShadowOutsetDip + RenderingAttribute::dirtyAntialiasPadding;
		for (const auto key : {Shape::DrawAttributeBar, Shape::DrawAttributeBar_PenTypeMenu,
			Shape::DrawAttributeBar_ThicknessPreviewPopupSurface, Shape::DrawAttributeBar_ThicknessAnnotationPopup,
			Shape::DrawAttributeBar_ThicknessOverflowPopup})
		{
			const auto& surface = *panel.shapes.at(key);
			if (surface.pct.val <= 0.000001) continue;
			const auto rect = PreviewDrawPanel::ToRect(surface);
			bounds.push_back(Pixels(EraserAttributeRect{rect.left - shadow, rect.top - shadow, rect.right + shadow, rect.bottom + shadow},
				panel.paint.zoom));
		}
		return bounds;
	}
	void PreviewTestAccess::ShowGeometryBadge(BarContentInstance& instance)
	{
		for (const auto& b : instance.state_->main)
			if (b->preset == BarButtonPresetEnum::Geometry && b->badge) b->badge->shown = true;
	}
	void PreviewTestAccess::AlignMainButtonPixelPhase(BarContentInstance& instance, BarButtonPresetEnum preset, D2D1_POINT_2F reference)
	{
		auto& state = *instance.state_;
		const auto* button = state.Preset(preset);
		if (!button) return;
		const auto phase = [](double coordinate) { return coordinate - std::floor(coordinate); };
		const auto zoom = state.frame.scale;
		const double deltaX = (phase(reference.x) - phase(button->button.inhX * zoom)) / zoom;
		const double deltaY = (phase(reference.y) - phase(button->button.inhY * zoom)) / zoom;
		state.body.UpInh(UiInheritClass(state.body.inhX + deltaX, state.body.inhY + deltaY));
		state.BuildGeometry();
	}
	void PreviewTestAccess::AlignDrawPanelPixelPhase(BarContentInstance& instance, D2D1_POINT_2F reference)
	{
		AlignMainButtonPixelPhase(instance, BarButtonPresetEnum::Draw, reference);
		auto& state = *instance.state_;
		auto* draw = state.Preset(BarButtonPresetEnum::Draw);
		if (!draw || state.OpenPanel() != PreviewPanel::Draw) return;
		state.pending.panelItems.clear();
		state.pending.panelGaps.clear();
		state.drawPanel.Advance(true, {state.inputs, state.panelLayout, state.panelSandbox, Pixels(state.body, 1),
			Pixels(draw->button, 1)}, state.frame, {0, 1, false, true}, state.owner.spec, state.pending.panelItems, state.pending.panelGaps);
		state.pending.panelBehindBody = true;
	}

	std::array<COLORREF, 3> PreviewTestAccess::DrawMenuColors(const BarContentInstance& instance)
	{
		const auto& draw = instance.state_->drawPanel;
		return {draw.words.at(PreviewDrawPanel::Word::DrawAttributeBar_PenTypeMenuFreeLine)->color.val,
			draw.svgs.at(PreviewDrawPanel::Svg::DrawAttributeBar_PenTypeMenuCheck)->color1.value().val,
			draw.svgs.at(PreviewDrawPanel::Svg::DrawAttributeBar_ThicknessAnnotationInfo)->color1.value().val};
	}
	PreviewHit PreviewTestAccess::DrawHelpControl(const BarContentInstance& instance, bool annotation, bool close)
	{
		using Shape = PreviewDrawPanel::Shape;
		const auto& draw = instance.state_->drawPanel;
		const auto key = close
			? (annotation ? Shape::DrawAttributeBar_ThicknessAnnotationPopupCloseHit : Shape::DrawAttributeBar_ThicknessOverflowPopupCloseHit)
			: (annotation ? Shape::DrawAttributeBar_ThicknessAnnotationInfoHit : Shape::DrawAttributeBar_ThicknessOverflowInfoHit);
		const auto rect = Pixels(*draw.shapes.at(key), draw.paint.zoom);
		const auto hit = instance.HitTest(PreviewDrawPanel::RectCenter(rect));
		return hit.kind == PreviewHitKind::PanelControl ? hit : PreviewHit{};
	}
	bool PreviewTestAccess::DrawSliderOpen(const BarContentInstance& instance)
	{
		return instance.state_->panelSandbox.drawSlider;
	}
	double PreviewTestAccess::DrawExtensionProgress(const BarContentInstance& instance)
	{
		double progress = 0;
		for (const auto& value : instance.state_->drawPanel.extension) progress = (std::max)(progress, static_cast<double>(value.val));
		return progress;
	}

	double PreviewTestAccess::PressTarget(const BarContentInstance& instance, const PreviewHit& hit)
	{
		// 输入只写请求（规范 §7），按压倍率在下一次推进开头对账时才重定目标：这里读请求派生的目标。
		const auto& state = *instance.state_;
		if (hit.kind == PreviewHitKind::Close) return state.owner.barState.moreClosePress ? ButtonPressScale : 1.0;
		const auto button = state.ButtonAt(hit);
		return button ? (button->hoverPressRequest.Read().pressed ? ButtonPressScale : 1.0) : 0.0;
	}
	double PreviewTestAccess::PressScale(const BarContentInstance& instance, const PreviewHit& hit)
	{
		const auto& state = *instance.state_;
		if (hit.kind == PreviewHitKind::Close) return state.press.val;
		const auto button = state.ButtonAt(hit);
		return button ? static_cast<double>(button->pressScale.val) : 0.0;
	}
	std::optional<PreviewTestAccess::CollapseSample> PreviewTestAccess::SampleCollapse(
		const BarContentInstance& instance, BarButtonPresetEnum preset)
	{
		const auto* button = instance.state_->Preset(preset);
		if (!button) return std::nullopt;
		return CollapseSample{button->button.x.val, button->button.x.tar, button->icon.pct.val};
	}
	double PreviewTestAccess::MoreProgress(const BarContentInstance& instance)
	{
		const auto& s = *instance.state_;
		return (std::max)(static_cast<double>(s.progress.val), static_cast<double>(s.opacity.val));
	}
	void PreviewTestAccess::MatchDesktopPanelSurface(bool enabled)
	{
		panelSurfaceOpacityForTest = enabled ? std::optional<double>(BarDrawAttributeSurfaceOpacity) : std::nullopt;
	}
	std::array<double, 3> PreviewTestAccess::PanelSurfaceOpacities(const BarContentInstance& instance)
	{
		const auto& s = *instance.state_;
		using Shape = PreviewDrawPanel::Shape;
		return {s.drawPanel.initialized ? static_cast<double>(s.drawPanel.shapes.at(Shape::DrawAttributeBar)->pct.val) : 0.0,
			static_cast<double>(s.eraserPanel.parts.surface_.pct.val), s.geometryPanel.SurfaceOpacity()};
	}
	bool PreviewTestAccess::IsCollapsedTo(const BarContentInstance& instance, BarButtonPresetEnum hidden, BarButtonPresetEnum anchor)
	{
		const auto* button = instance.state_->Preset(hidden);
		const auto* target = instance.state_->Preset(anchor);
		return button && target && !button->IsVisible() && target->IsVisible()
			&& std::abs(button->button.x.val - target->button.x.val) < 0.001
			&& std::abs(button->button.y.val - target->button.y.val) < 0.001
			&& button->icon.pct.val == 0.0 && button->name.pct.val == 0.0;
	}
	std::optional<D2D1_RECT_F> PreviewTestAccess::GeometryDrawnBounds(const BarContentInstance& instance)
	{
		return instance.state_->geometryPanel.DrawnBounds();
	}
	PreviewShapeSandbox PreviewTestAccess::GeometrySandbox(const BarContentInstance& instance)
	{
		return instance.state_->panelSandbox.shape;
	}
	std::wstring PreviewTestAccess::GeometryIcon(const BarContentInstance& instance, int item)
	{
		return instance.state_->geometryPanel.Icon(item);
	}
	D2D1_RECT_F PreviewTestAccess::GeometryItemBounds(const BarContentInstance& instance, int item)
	{
		return instance.state_->geometryPanel.ItemBounds(item);
	}
	double PreviewTestAccess::GeometryItemScale(const BarContentInstance& instance, int item)
	{
		return instance.state_->geometryPanel.ItemScale(item);
	}
	std::wstring PreviewTestAccess::ShownHint(const BarContentInstance& instance)
	{
		const auto& hint = instance.state_->hint;
		return hint.shown ? hint.text : std::wstring{};
	}
	bool PreviewTestAccess::OwnsInactiveActions(const BarContentInstance& instance)
	{
		const auto& s = *instance.state_;
		std::unordered_set<const BarButtonClass*> seen;
		auto owned = [&](const ButtonPtr& b)
		{
			return !b || (!b->clickFunc && b->state == &b->localState && seen.insert(b.get()).second);
		};
		for (const auto& segment : s.entries)
			for (const auto& b : segment)
				if (!owned(b)) return false;
		return owned(s.more) && owned(s.redo) && owned(s.boundary[0]) && owned(s.boundary[1]);
	}
	std::vector<double> PreviewTestAccess::ButtonState(const BarContentInstance& instance)
	{
		const auto& s = *instance.state_;
		std::vector<double> values;
		for (const auto& b : s.main)
		{
			values.push_back(b->button.x.val);
			values.push_back(b->button.pct.val);
			values.push_back(b->pressScale.val);
			values.push_back(static_cast<int>(b->hoverStage.load()));
		}
		return values;
	}
	std::wstring PreviewTestAccess::ButtonLabel(const BarContentInstance& instance, BarButtonPresetEnum preset)
	{
		const auto* button = instance.state_->Preset(preset);
		return button ? button->name.content.GetTar() : std::wstring{};
	}
	std::optional<PreviewTestAccess::ItemSample> PreviewTestAccess::SampleItem(const BarContentInstance& instance, Position position)
	{
		const auto& entries = instance.state_->entries;
		const auto zone = static_cast<std::size_t>(position.segment);
		if (zone >= entries.size() || position.index >= entries[zone].size() || !entries[zone][position.index]) return std::nullopt;
		const auto& button = *entries[zone][position.index];
		return ItemSample{ button.name.content.GetTar(), button.state->state.load(), button.icon.rW > 0.0 && button.icon.rH > 0.0 };
	}

	BarContentInstance::BarContentInstance() : state_(std::make_unique<State>())
	{
		state_->panelSandbox.eraserPalm = Inkeys::ConfigDetail::GetDefaultLargeScreenDevice();
		SetPanelHooks(PreviewPanel::Eraser, state_->eraserPanel.Hooks());
		SetPanelHooks(PreviewPanel::Draw, state_->drawPanel.Hooks());
		SetPanelHooks(PreviewPanel::Geometry, state_->geometryPanel.Hooks(state_->owner.spec));
	}
	BarContentInstance::~BarContentInstance() = default;
	BarUISetClass& PreviewTestAccess::Owner(BarContentInstance& instance) { return instance.state_->owner; }
	void BarContentInstance::SetLayout(const BarLayoutModel& model, std::uint64_t revision)
	{
		auto& s = *state_;
		const bool modelChanged = !(s.model == model);
		const bool changed = !s.owner.barButtonSet.GetMoreButton() || modelChanged;
		if (!changed && revision == s.revision) return;
		ReleasePress();
		if (s.liftedPanelItem) CancelLift();
		if (changed)
		{
			s.Rebuild(model);
			s.model = model;
			if (modelChanged) s.ResetCameraEnvelope();
			// 移至 More、隐藏或删除锚点，都会结束主栏属性面板。
			if (s.OpenPanel() != PreviewPanel::None)
			{
				bool found = false;
				const auto preset = PanelPreset(s.OpenPanel());
				for (auto zone : {Segment::A1, Segment::B1, Segment::A2})
				{
					const auto& buttons = s.entries[static_cast<std::size_t>(zone)];
					for (std::size_t i = 0; i < buttons.size(); ++i)
						if (s.model[zone][i].Visible && buttons[i] && buttons[i]->preset == preset) found = true;
				}
				if (!found) ClosePanel();
			}
			s.editWidth = 0;
			s.lifted.reset();
		}
		if (revision != s.revision) s.lifted.reset();
		s.revision = revision;
		s.ClearHint();
		s.Invalidate();
	}
	bool BarContentInstance::Lift(Position pos, std::uint64_t revision)
	{
		auto& s = *state_;
		if (s.lifted || s.liftedPanelItem || revision != s.revision || static_cast<size_t>(pos.segment) >= s.entries.size()
			|| pos.index >= s.model[pos.segment].size()) return false;
		if (std::none_of(s.presented.items.begin(),s.presented.items.end(),[&](const PreviewHit& item)
			{ return item.position && SamePosition(*item.position,pos); })) return false;
		// 越过拖动阈值：先让按压回弹，再抓起（隐藏并收拢）。
		ReleasePress();
		const auto& button = s.entries[static_cast<std::size_t>(pos.segment)][pos.index];
		if (s.OpenPanel() != PreviewPanel::None && button && button->preset == PanelPreset(s.OpenPanel()))
			ClosePanel();
		s.editWidth = s.targetWidth;
		s.lifted = pos;
		s.Invalidate();
		return true;
	}
	void BarContentInstance::CancelLift()
	{
		auto& s = *state_;
		if (s.liftedPanelItem)
		{
			s.liftedPanelItem.reset();
			if (auto* hooks = s.Hooks(s.OpenPanel()); hooks && hooks->cancelLift) hooks->cancelLift();
			// 回位项从零缩放加入：闲置后首帧 dt 为 0 时倍率停在 0，按钮绘制会把 0 当作原尺寸闪一帧，下一帧须照常推进。
			s.clock.Rebase(s.inputs.time);
			s.panelJoinPending = true;
			s.Invalidate();
		}
		if (!s.lifted) return;
		// 回位同样换新克隆，在原位置播放加入动画（抓起期间它不在列表中）。
		if (auto& slot = s.entries[static_cast<size_t>(s.lifted->segment)][s.lifted->index])
			if (auto fresh = s.Fresh(s.model[s.lifted->segment][s.lifted->index].Id)) slot = std::move(fresh);
		s.lifted.reset();
		s.ClearHint();
		s.Invalidate();
	}
	bool BarContentInstance::Place(const BarLayoutModel& accepted, Position gap, std::uint64_t revision)
	{
		auto& s = *state_;
		if (!s.owner.barButtonSet.GetMoreButton() || revision != s.revision || static_cast<size_t>(gap.segment) >= s.entries.size()
			|| gap.index > s.model[gap.segment].size()) return false;
		auto catalog = s.owner.barButtonSet.GetLayoutCatalog();
		auto& target = s.entries[static_cast<size_t>(gap.segment)];
		ButtonPtr placed;
		if (s.lifted)
		{
			const Position from = *s.lifted;
			const auto expected = Move(s.model,from,gap,catalog);
			if (!expected || !(*expected == accepted)) return false;
			auto& source = s.entries[static_cast<size_t>(from.segment)];
			placed = s.Fresh(s.model[from.segment][from.index].Id);
			if (!placed) placed = source[from.index];
			source.erase(source.begin() + from.index);
			// C1 返回删除前的缝；向右移动要抵消源项一次。
			if (gap.segment == from.segment && gap.index > from.index) --gap.index;
		}
		else
		{
			if (gap.index >= accepted[gap.segment].size()) return false;
			const auto& id = accepted[gap.segment][gap.index].Id;
			const auto expected = Insert(s.model,id,gap,catalog);
			if (!expected || !(*expected == accepted)) return false;
			placed = s.Make(id, true);
			s.styleDirty = true;
		}
		target.insert(target.begin() + gap.index,placed);
		if (!(s.model == accepted)) s.ResetCameraEnvelope();
		s.model = accepted;
		s.lifted.reset();
		if (!s.HasVisibleMoreItems(s.model)) s.owner.barState.moreExpanded = false;
		s.ClearHint();
		s.Invalidate();
		return true;
	}
	bool BarContentInstance::PlaceSwap(const BarLayoutModel& accepted, Position target, std::uint64_t revision)
	{
		auto& s = *state_;
		if (!s.owner.barButtonSet.GetMoreButton() || !s.lifted || revision != s.revision) return false;
		const Position from = *s.lifted;
		const auto expected = Swap(s.model,from,target,s.owner.barButtonSet.GetLayoutCatalog());
		if (!expected || !(*expected == accepted)) return false;
		auto& source = s.entries[static_cast<size_t>(from.segment)][from.index];
		auto& other = s.entries[static_cast<size_t>(target.segment)][target.index];
		// 直接交换列表位置：对方沿用原实例靠布局动画移过去，抓起项换新克隆在新位置出现。
		auto fresh = s.Fresh(s.model[from.segment][from.index].Id);
		std::swap(source, other);
		if (fresh) other = std::move(fresh);
		if (!(s.model == accepted)) s.ResetCameraEnvelope();
		s.model = accepted;
		s.lifted.reset();
		if (!s.HasVisibleMoreItems(s.model)) s.owner.barState.moreExpanded = false;
		s.ClearHint();
		s.Invalidate();
		return true;
	}
	void BarContentInstance::SetMoreExpanded(bool value)
	{
		if (state_->owner.barState.moreExpanded == value || (value && !state_->HasVisibleMoreItems(state_->model))) return;
		if (value) ClosePanel();
		state_->owner.barState.moreExpanded = value;
		state_->Invalidate();
	}
	void BarContentInstance::CollapseMore()
	{
		auto& s = *state_;
		if (!s.owner.barState.moreExpanded && s.progress.val <= 0 && s.opacity.val <= 0) return;
		s.owner.barState.moreExpanded = false;
		// 与 ApplyMainBarMoreTargets 的收起目标相同，直接落定：页外不推进，回到本页时不应补播收起动画。
		s.progress.SetDirect(0);
		s.opacity.SetDirect(0);
		s.Invalidate();
	}
	void BarContentInstance::SetPanelLayout(const std::optional<PanelLayoutValues>& layout, std::uint64_t revision)
	{
		auto& s = *state_;
		if (s.panelLayout == layout && s.revision == revision) return;
		ReleasePress();
		CancelLift();
		s.panelLayout = layout;
		s.revision = revision;
		s.ClearHint();
		s.Invalidate();
	}
	void BarContentInstance::SetPanelHooks(PreviewPanel panel, PreviewPanelHooks hooks)
	{
		auto& s = *state_;
		if (auto* entry = s.Hooks(panel))
		{
			if (panel == s.OpenPanel())
			{
				ReleasePress();
				CancelLift();
			}
			*entry = std::move(hooks);
			s.Invalidate();
			// 换钩子即换绘制实现（无视觉键登记）：下一帧整块并要求出帧；构造时也由此保证首帧整块。
			s.pipeline.RequireFull();
		}
	}
	PreviewPanel BarContentInstance::OpenPanel() const { return state_->OpenPanel(); }
	void BarContentInstance::ClosePanel()
	{
		auto& s = *state_;
		if (s.OpenPanel() == PreviewPanel::None) return;
		if (s.pressedPanel != PreviewPanel::None) ReleasePress();
		if (s.liftedPanelItem) CancelLift();
		if (s.OpenPanel() == PreviewPanel::Geometry) s.geometryPanel.carouselDeadline.reset();
		if (s.OpenPanel() == PreviewPanel::Eraser) s.panelSandbox.sensitivityMenuOpen = false;
		if (s.OpenPanel() == PreviewPanel::Draw)
		{
			s.panelSandbox.drawMenuOpen = s.panelSandbox.drawSlider = false;
			s.panelSandbox.drawHelp = PreviewDrawHelp::None;
		}
		s.SelectPanel(PreviewPanel::None);
		s.Invalidate();
	}
	bool BarContentInstance::LiftPanelItem(PanelItemRef source, std::uint64_t revision)
	{
		auto& s = *state_;
		auto* hooks = s.Hooks(s.OpenPanel());
		if (s.lifted || s.liftedPanelItem || s.revision != revision || !s.panelLayout || !hooks || !hooks->lift
			|| std::none_of(s.presented.panelItems.begin(), s.presented.panelItems.end(), [&](const PreviewHit& hit) {
				return hit.kind == PreviewHitKind::PanelItem && hit.panelItem == source;
			})) return false;
		ReleasePress();
		if (!hooks->lift(source)) return false;
		s.liftedPanelItem = source;
		s.Invalidate();
		return true;
	}
	void BarContentInstance::PlacePanelItem(const PanelLayoutValues& accepted, PanelItemRef target,
		bool swap, std::uint64_t revision)
	{
		auto& s = *state_;
		if (!s.liftedPanelItem || revision != s.revision) return;
		if (auto* hooks = s.Hooks(s.OpenPanel()); hooks && hooks->place)
			hooks->place(*s.liftedPanelItem, accepted, target, swap);
		// 放下项从零缩放加入：拖住不动时预览已闲置，下一帧 dt 须为正（见 CancelLift）。
		s.clock.Rebase(s.inputs.time);
		s.panelJoinPending = true;
		s.panelLayout = accepted;
		s.liftedPanelItem.reset();
		s.Invalidate();
	}
	void BarContentInstance::SetToolMode(StateModeSelectEnum mode)
	{
		if (state_->mode == mode) return;
		ClosePanel();
		state_->mode = mode;
		state_->Invalidate();
	}
	StateModeSelectEnum BarContentInstance::ToolMode() const { return state_->mode; }
	bool BarContentInstance::MoreExpanded() const { return state_->owner.barState.moreExpanded; }
	bool BarContentInstance::Press(const PreviewHit& hit)
	{
		auto& s = *state_;
		ReleasePress();
		if (hit.kind == PreviewHitKind::Close && s.owner.barState.moreExpanded && s.panelButtons.HasButtons())
			SetClosePressed(true);
		else if (auto b = s.ButtonAt(hit))
		{
			// 与真实主栏按下一致：保留当前底色交给按压态续接，不清零（否则选中底/悬停底瞬间消失，表现为闪黑）。
			// 只写请求（离开与按下一次写入），视觉在下一次推进开头对账。
			b->hoverPressRequest.LeaveAndPress(UI3::HoverLeave::PressContinue, true);
			s.pressed = std::move(b);
		}
		else if (IsPanelHit(hit.kind))
		{
			auto* hooks = s.Hooks(s.OpenPanel());
			if (!hooks || !hooks->press || !hooks->press(hit)) return false;
			s.pressedPanel = s.OpenPanel();
		}
		else return false;
		if (s.hovered && s.hovered != s.pressed) s.hovered->hoverPressRequest.Leave(UI3::HoverLeave::Immediate);
		s.hovered.reset();
		// 按下不是“未按键的鼠标移动”：作废提示来源，抬起后须重新移动才计时。
		s.hintSource = {};
		return true;
	}
	bool BarContentInstance::SetClosePressed(bool pressed)
	{
		auto& s = *state_;
		if (pressed == s.owner.barState.moreClosePress) return false;
		// 只写状态；按压倍率在推进开头由对账派生。
		s.owner.barState.moreClosePress = pressed;
		return true;
	}
	void BarContentInstance::ReleasePress()
	{
		auto& s = *state_;
		if (!s.pressed && !s.owner.barState.moreClosePress && s.pressedPanel == PreviewPanel::None) return;
		auto* hooks = s.Hooks(std::exchange(s.pressedPanel, PreviewPanel::None));
		if (s.pressed)
		{
			s.pressed->hoverPressRequest.Press(false);
			s.pressed.reset();
		}
		SetClosePressed(false);
		s.hoverSuppressedSerial = s.inputs.pointerSerial;
		if (hooks && hooks->release) hooks->release();
	}
	bool BarContentInstance::Activate(const PreviewHit& hit)
	{
		if (hit.dragOnly) return false;
		auto& s = *state_;
		const bool wasExpanded = s.owner.barState.moreExpanded;
		const auto wasMode = s.mode;
		const auto wasPanel = s.OpenPanel();
		bool panelChanged = false;
		if (hit.kind == PreviewHitKind::Close) s.owner.barState.moreExpanded = false;
		else if (hit.kind == PreviewHitKind::More)
		{
			if (!s.HasVisibleMoreItems(s.model)) return false;
			SetMoreExpanded(!s.owner.barState.moreExpanded);
			return true;
		}
		else if (IsPanelHit(hit.kind))
		{
			if (auto* hooks = s.Hooks(s.OpenPanel()); hooks && hooks->activate && hit.kind != PreviewHitKind::PanelSurface)
				{
				if (s.OpenPanel() == PreviewPanel::Geometry && hit.kind == PreviewHitKind::PanelControl
					&& hit.panelControl == GeometryCloseButton) ClosePanel();
				else panelChanged = hooks->activate(hit, s.panelSandbox);
			}
		}
		else if (auto b = s.ButtonAt(hit))
		{
			// More 面板项：预览不执行功能，也不收起 More（便于连续拖入多个控件；只由 More 入口、X、打开属性面板与离页收起）。
			if (!hit.position || hit.position->segment != Segment::More)
			{
				auto panel = PreviewPanel::None;
				switch (b->preset.load())
				{
				case BarButtonPresetEnum::Select: s.mode = StateModeSelectEnum::IdtSelection; break;
				case BarButtonPresetEnum::Draw: s.mode = StateModeSelectEnum::IdtPen; panel = PreviewPanel::Draw; break;
				case BarButtonPresetEnum::Eraser: s.mode = StateModeSelectEnum::IdtEraser; panel = PreviewPanel::Eraser; break;
				case BarButtonPresetEnum::Geometry: s.mode = StateModeSelectEnum::IdtShape; panel = PreviewPanel::Geometry; break;
				default: break;
				}
				// 首次点击只选工具；再次点击同一工具才切换属性面板。
				if (wasMode != s.mode || (panel != PreviewPanel::None && panel == wasPanel))
					ClosePanel();
				else if (panel != PreviewPanel::None)
				{
					s.SelectPanel(panel);
					if (panel == PreviewPanel::Geometry)
						s.panelSandbox.shape.page = GeometryCategoryList(PreviewGeometryPanel::Page(s.panelSandbox.shape.preset));
					s.owner.barState.moreExpanded = false;
				}
			}
		}
		const bool changed = panelChanged || wasExpanded != s.owner.barState.moreExpanded || wasMode != s.mode || wasPanel != s.OpenPanel();
		if (changed) s.Invalidate();
		return changed;
	}
	void BarContentInstance::Suspend()
	{
		auto& s = *state_;
		s.geometryPanel.carouselDeadline.reset();
		ReleasePress();
		s.ResetPanelCaches();
		s.lifted.reset();
		if (s.liftedPanelItem) CancelLift();
		// 有待加入的面板项（本次挂起或之前的宿主取消刚回位，如同页重建设备）时不置闲置：恢复后首帧须推进，
		// 否则加入倍率停在 0、被按原尺寸画出一帧；首帧 dt 仍受 50 ms 上限约束。
		if (!s.panelJoinPending) s.clock.SuspendForIdle(s.inputs.time);
		// 只写请求；下一次推进开头对账施加。
		if (s.hovered) s.hovered->hoverPressRequest.Leave(UI3::HoverLeave::Immediate);
		s.hovered.reset();
		s.ClearHint();
		s.Invalidate();
		// 挂起会清面板设备缓存并撤下命中几何：恢复后的第一帧整块重画（不靠视觉键）。
		s.pipeline.RequireFull();
	}
	void BarContentInstance::ResetCamera()
	{
		auto& s = *state_;
		s.ResetCameraEnvelope();
		s.cameraSnap = true;
		s.Invalidate();
		s.pipeline.RequireFull();
	}
	UIRendering& BarContentInstance::Renderer() { return state_->owner.spec; }
	FrameTarget& BarContentInstance::Target() { return state_->owner.specTarget; }

	HRESULT PreviewSink::Paint(ID2D1DeviceContext* dc, ID2D1Bitmap1* bitmap, std::uint64_t generation,
		const RECT& block, const RECT& damage, const std::function<HRESULT()>& paint, bool& discardPending)
	{
		if (const HRESULT hr = Attach(dc, generation, block); FAILED(hr)) return hr;
		dc->SetTarget(bitmap);
		dc->SetDpi(96, 96);
		dc->BeginDraw();
		// 局部更新：只清空损伤区再重画（纹理跨帧保留其余像素）。清空区不与预览 extent 求交，
		// 退出 extent 的旧像素当帧就被擦除，之后 extent 变大也不会露出残影。
		const auto area = D2D1::RectF(float(damage.left - block.left), float(damage.top - block.top),
			float(damage.right - block.left), float(damage.bottom - block.top));
		dc->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_ALIASED);
		dc->Clear(D2D1::ColorF(0, 0.f));
		dc->PopAxisAlignedClip();
		FrameTransaction transaction(target_, area);
		const HRESULT commands = paint();
		Submit(transaction);
		const HRESULT hr = dc->EndDraw();
		Ended(hr);
		dc->SetTarget(nullptr);
		// ImGui 的本帧绘制列表仍可能持有纹理，推迟到下一帧再丢弃。
		if (hr == D2DERR_RECREATE_TARGET) discardPending = true;
		return FAILED(commands) ? commands : hr;
	}
	const PreviewGeometry& BarContentInstance::Geometry() const { return state_->presented; }

	void BarContentInstance::State::BuildGeometry()
	{
		pending = {frame.frameId, revision, Pixels(body, frame.scale)};
		pending.dividerReach = static_cast<float>(ButtonGapDip * frame.scale / 2);
		auto add = [&](const ButtonPtr& b)
		{
			b->button.Inherit(UiInheritEnum::CenterFromTopLeft,body);
			// 隐藏实例（投影隐藏、抓起项）仍在列表里做收拢与淡出，但不参与命中与插入缝。
			if (!b->IsVisible()) return;
			auto hit = identities.at(b.get());
			hit.rect = Pixels(b->button,frame.scale);
			pending.items.push_back(hit);
		};
		if (owner.barState.moreExpanded && panelButtons.HasButtons() && panel.pct.val > 0.000001)
		{
			pending.items.push_back({PreviewHitKind::Panel,{},Pixels(panel,frame.scale)});
			for (auto& b : panelButtons.explicitMore) add(b);
			pending.items.push_back({PreviewHitKind::Close,{},Pixels(close,frame.scale)});
		}
		for (auto& b : main) add(b);
		const float reach = static_cast<float>(frame.scale * ButtonOneSideDip / 2);
		for (auto zone : {Segment::A1, Segment::B1, Segment::More, Segment::A2})
		{
			std::vector<PreviewHit> items;
			for (const auto& h : pending.items)
				if (h.position && h.position->segment == zone && h.kind != PreviewHitKind::Companion)
					items.push_back(h);
			const bool rtl = inputs.iconOrder == 3 && zone != Segment::More;
			// 两个可见项间可能隔着隐藏项；原位放下应保留整个模型的次序。
			size_t leftGap = 0;
			auto originalGap = [&](size_t rightGap) {
				return lifted && lifted->segment == zone && leftGap <= lifted->index && lifted->index <= rightGap
					? lifted->index : rightGap;
			};
			auto vertical = [&](size_t index, float x, D2D1_RECT_F row)
			{
				index = originalGap(index);
				pending.gaps.push_back({{zone,index},{x,row.top},{x,row.bottom},
					{x-reach,row.top,x+reach,row.bottom}});
			};
			if (items.empty())
			{
				if (zone == Segment::B1 || zone == Segment::More)
				{
					auto r = Pixels(more->button,frame.scale);
					vertical(lifted && lifted->segment == zone ? lifted->index : zone == Segment::More ? model[zone].size() : 0,zone == Segment::More ? (r.left+r.right)/2 : rtl ? r.right : r.left,r);
					if (zone == Segment::B1)
					{
						// 空 B1 锚在 More 的边缘。只让缝隙伸入按钮半个间距，More 中心仍是纯收纳区。
						auto& area = pending.gaps.back().area;
						if (rtl) area.left = r.right - pending.dividerReach;
						else area.right = r.left + pending.dividerReach;
					}
				}
				continue;
			}
			for (size_t i = 0; i < items.size(); ++i)
			{
				const auto& hit = items[i];
				const auto r = hit.rect;
				if (i == 0) vertical(hit.position->index,rtl ? r.right : r.left,r);
				leftGap = hit.position->index + 1;
				if (i + 1 == items.size())
				{
					vertical(model[zone].size(),rtl ? r.left : r.right,r);
					continue;
				}
				const auto& next = items[i+1];
				const auto q = next.rect;
				const bool stacked = (std::min)(r.right,q.right) > (std::max)(r.left,q.left)
					&& (r.bottom <= q.top || q.bottom <= r.top);
				// 主栏双行流只画竖线：同列上下叠放时，线在下格（新项将落入的格子）外侧，只占一行高；
				// 跨列时两侧都只有一行高才画一行高（取后一项所在行），任一侧为两行高则画满高。More 网格保持原规则。
				if (stacked && zone != Segment::More)
				{
					const auto& lower = r.top < q.top ? q : r;
					vertical(next.position->index,rtl ? lower.right + pending.dividerReach : lower.left - pending.dividerReach,lower);
				}
				else if (stacked)
				{
					const float y = r.top < q.top ? (r.bottom+q.top)/2 : (q.bottom+r.top)/2;
					const float l = (std::max)(r.left,q.left), h = (std::min)(r.right,q.right);
					auto gap = *next.position;
					gap.index = originalGap(gap.index);
					pending.gaps.push_back({gap,{l,y},{h,y},{l,y-reach,h,y+reach}});
				}
				else if (zone == Segment::More && q.left < r.left)
				{
					vertical(next.position->index,r.right,r);
					vertical(next.position->index,q.left,q);
				}
				else
				{
					const float twoRow = static_cast<float>(frame.scale * (ButtonOneSideDip + ButtonTwoSideDip) / 2);
					auto row = q;
					if (r.bottom - r.top > twoRow || q.bottom - q.top > twoRow)
					{
						row.top = (std::min)(r.top,q.top);
						row.bottom = (std::max)(r.bottom,q.bottom);
					}
					vertical(next.position->index,rtl ? (r.left+q.right)/2 : (r.right+q.left)/2,row);
				}
			}
		}
	}

	static PreviewHit HitGeometry(const PreviewGeometry& g, D2D1_POINT_2F p, bool includeDragOnly = false)
	{
		const bool panelInFront = !g.panelBehindBody || !Contains(g.body, p);
		for (auto it = g.panelItems.rbegin(); it != g.panelItems.rend(); ++it)
			if ((panelInFront || it->panelOverlay) && (includeDragOnly || !it->dragOnly)
				&& Contains(it->rect,p) && (!it->contains || it->contains(p))) return *it;
		for (auto it = g.items.rbegin(); it != g.items.rend(); ++it)
		{
			const bool inPanel = it->kind == PreviewHitKind::Panel || it->kind == PreviewHitKind::Close
				|| (it->position && it->position->segment == Segment::More);
			if (inPanel && Contains(g.body,p)) continue;
			if (Contains(it->rect,p)) return *it;
		}
		// 先保留实体的直接命中，再将一像素的用户线扩到左右间距中点。
		for (const auto& item : g.items)
		{
			if (item.kind != PreviewHitKind::UserDivider) continue;
			auto area = item.rect;
			const float extra = g.dividerReach;
			area.left -= extra;
			area.right += extra;
			if (Contains(area,p)) return item;
		}
		return {};
	}
	PreviewHit BarContentInstance::HitTest(D2D1_POINT_2F point, bool includeDragOnly) const
	{
		return HitGeometry(Geometry(), point, includeDragOnly);
	}
	bool BarContentInstance::ShouldDismissPanelOnPress(bool overPreview, D2D1_POINT_2F point) const
	{
		const auto& s = *state_;
		if (!overPreview || s.OpenPanel() == PreviewPanel::None || !Geometry().frameId) return false;
		const auto hit = HitTest(point);
		if (IsPanelHit(hit.kind)) return false;
		const auto button = s.ButtonAt(hit);
		return !button || button->preset.load() != PanelPreset(s.OpenPanel());
	}
	std::vector<PreviewPanelGap> BarContentInstance::PanelGaps(D2D1_POINT_2F point) const
	{
		std::vector<PreviewPanelGap> result;
		if (HitTest(point).panelOverlay) return result;
		for (const auto& gap : Geometry().panelGaps)
			if (Contains(gap.area, point)) result.push_back(gap);
		// 候选带覆盖整行/整列，按指针到插入线的法向距离取最近：竖线比 x，横线比 y。
		const auto distance = [point](const PreviewPanelGap& gap)
		{
			return gap.start.x == gap.end.x ? std::abs(point.x - gap.start.x) : std::abs(point.y - gap.start.y);
		};
		std::stable_sort(result.begin(), result.end(), [&](const auto& a, const auto& b) { return distance(a) < distance(b); });
		return result;
	}
	std::vector<PreviewGap> BarContentInstance::InsertionGaps(D2D1_POINT_2F p) const
	{
		std::vector<PreviewGap> result;
		const auto hit = HitTest(p);
		if (IsPanelHit(hit.kind)) return result;
		for (const auto& gap : Geometry().gaps)
		{
			if (!Contains(gap.area,p)) continue;
			if (gap.position.segment == Segment::More && Contains(Geometry().body,p)
				&& hit.kind != PreviewHitKind::More) continue;
			result.push_back(gap);
		}
		auto distance = [&](const PreviewGap& gap)
		{
			return std::hypot(p.x - std::clamp(p.x,gap.start.x,gap.end.x),
				p.y - std::clamp(p.y,gap.start.y,gap.end.y));
		};
		std::stable_sort(result.begin(),result.end(),[&](const auto& a,const auto& b)
		{
			const auto da = distance(a), db = distance(b);
			if (da != db) return da < db;
			const bool sameA = hit.position && a.position.segment == hit.position->segment;
			const bool sameB = hit.position && b.position.segment == hit.position->segment;
			if (sameA != sameB) return sameA;
			return a.position.index < b.position.index;
		});
		return result;
	}
	std::vector<PreviewGap> BarContentInstance::NearestGaps(D2D1_POINT_2F p, Segment segment) const
	{
		std::vector<PreviewGap> result;
		for (const auto& gap : Geometry().gaps)
			if (gap.position.segment == segment) result.push_back(gap);
		auto distance = [&](const PreviewGap& gap)
		{
			return std::hypot(p.x - std::clamp(p.x,gap.start.x,gap.end.x),
				p.y - std::clamp(p.y,gap.start.y,gap.end.y));
		};
		std::stable_sort(result.begin(),result.end(),[&](const auto& a,const auto& b) { return distance(a) < distance(b); });
		return result;
	}

	PreviewFrame BarContentInstance::Advance(const PreviewInputs& inputs)
	{
		auto& s = *state_;
		const bool languageChanged = s.initialized && inputs.typography.revision != s.inputs.typography.revision;
		if (!s.owner.barButtonSet.GetMoreButton()) s.Rebuild(s.model);
		else if (languageChanged)
		{
			s.PreparePrototypes();
			// 新语言只更新原型文字，保留正在拖动的 occurrence 与其在途动画。
			for (size_t z = 0; z < s.entries.size(); ++z)
				for (size_t i = 0; i < s.entries[z].size(); ++i)
					if (auto& b = s.entries[z][i])
						s.RefreshLabel(s.model.segments[z][i].Id, *b);
			for (auto& [id, button] : s.singletons) s.RefreshLabel(id, *button);
		}
		// 插件组件目录：没有变化时只比较两个修订号。预览自己持有按钮副本，增删的组件在布局里有条目时按当前布局重建，
		// 只改了文字时把原型的文字同步到副本（与语言切换同一做法）；禁用与选中由 Project 每帧从目录取。
		if (const auto plugin = s.owner.barButtonSet.SyncPluginComponents(); plugin.AffectsLayout(s.model))
		{
			ReleasePress();
			// 新注册的换成真按钮，刚注销的换成占位按钮，位置都不变。
			s.refreshIds.insert(plugin.registered.begin(), plugin.registered.end());
			s.refreshIds.insert(plugin.removed.begin(), plugin.removed.end());
			s.Rebuild(s.model);
			s.ClearHint();
		}
		else if (plugin.state)
		{
			for (size_t z = 0; z < s.entries.size(); ++z)
				for (size_t i = 0; i < s.entries[z].size(); ++i)
					if (auto& b = s.entries[z][i])
						s.RefreshLabel(s.model.segments[z][i].Id, *b);
		}
		if (!s.owner.barMedia.formatCache || inputs.writeFactory != s.inputs.writeFactory || inputs.fonts != s.inputs.fonts || languageChanged)
			s.owner.barMedia.formatCache = std::make_unique<FormatCache>(inputs.writeFactory);
		else s.owner.barMedia.formatCache->Clean();
		s.inputs = inputs;
		s.drawn = 0;
		s.frame = {};
		if (!(inputs.width > 0 && inputs.height > 0 && inputs.targetHeight > 0))
		{
			Suspend();
			return s.frame;
		}
		// 推进开头对账：施加输入（按下、松开、挂起）写入的悬停/按压请求。
		s.ReconcileHoverPress();
		s.Project();
		if (s.OpenPanel() != PreviewPanel::None)
		{
			const auto* anchor = s.Preset(PanelPreset(s.OpenPanel()));
			if (!anchor || !anchor->IsVisible()) ClosePanel();
		}
		auto& frame = s.frame;
		frame.frameId = ++s.serial;
		frame.revision = s.revision;
		const bool compact = inputs.sizeMode == BarSizeMode::Compact;
		const auto& metrics = ResolveBarSizeMetrics(inputs.sizeMode);
		const auto packed = ResolveBarButtonListLayout(s.main,BarButtonListLayoutKind::Main,{},inputs.sizeMode);
		const auto order = inputs.iconOrder == 3 ? BarIconOrder::RightToLeft : BarIconOrder::LeftToRight;
		const double dt = s.clock.Tick(inputs.time);
		s.panelJoinPending = false;
		const bool animate = UiAnimationEnabled && s.initialized;
		const double rate = UiAnimationSpeedRate;
		const UiAnimationAdvanceContextClass tick{dt,rate,animate,!animate};
		ButtonAnimationContext motion;
		motion.dtSeconds = dt; motion.speedRate = rate;
		motion.animationEnabled = animate; motion.forceReplace = !animate;
		const double light = GetThemeLightWeight();
		const bool dark = light < 0.5;
		s.body.lightMaterial = s.panel.lightMaterial = light;
		const bool open = s.owner.barState.moreExpanded && s.panelButtons.HasButtons();
		if (!s.initialized) s.owner.spec.ConfigureLocalizedTypography();
		else s.owner.spec.RefreshLocalizedTypography();

		// 相机按当前主栏布局适配，面板、More 和子浮层的开合沿用静态包络。
		// 内容宽度取主栏目标宽、More 包络与三个面板展开目标包络的最大值，上方预留取 More 预留与面板越界补足。
		const double shadow = ThemeMaterial::SurfaceShadowOutsetDip + RenderingAttribute::dirtyAntialiasPadding;
		const auto moreGrid = ResolveBarButtonListLayout(s.panelButtons.explicitMore,BarButtonListLayoutKind::GroupedGrid,{},inputs.sizeMode);
		const auto moreSize = MeasureMoreGrid(moreGrid,compact ? metrics.gap : BarMorePanelGap);
		const auto moreLayoutActivity = AdvanceMoreLayout(s.moreLayout, moreGrid, inputs.sizeMode,
			open && s.progress.val > 0, tick);
		const double oneRow = BarMorePanelPadding * 2 + ButtonOneSideDip;
		const UiScalarRange moreProgress{1.0, UiPanelOpenProgressRange().maximum};
		// 与 PositionContentMore 同一套展开几何：中心离 More 锚点 D·p，宽高由紧凑态分别插值到面板尺寸；锚点为主栏中心。
		auto moreEnvelope = [&](double panelWidth, double panelHeight)
		{
			const double anchorHalf = compact ? metrics.barHeight / 2 + metrics.attachedGap
				: (s.more && s.more->size == ButtonSizeEnum::twoTwo ? ButtonTwoSideDip : ButtonOneSideDip) / 2 + BarMorePanelAnchorGap;
			const double panelY = -(anchorHalf + panelHeight / 2);
			return UiPanelEnvelope({-panelWidth / 2, panelY - panelHeight / 2, panelWidth / 2, panelY + panelHeight / 2},
				0, 0, BarMorePanelCompactWidth, BarMorePanelCompactHeight, moreProgress);
		};
		auto reserveFor = [&](double panelHeight)
		{
			return (std::max)(0.0, -moreEnvelope(BarMorePanelCompactWidth, panelHeight).top - metrics.barHeight / 2) + shadow;
		};
		if (s.cameraSize != inputs.sizeMode)
		{
			s.cameraSize = inputs.sizeMode;
			s.ResetCameraEnvelope();
		}
		const double moreReserve = reserveFor((std::max)(oneRow, s.panelButtons.HasButtons() ? moreSize.height : 0.0));
		const double bottomReserve = reserveFor(oneRow);
		if (!s.lifted) s.editWidth = 0;
		s.targetWidth = packed.width;
		const double moreWidth = moreEnvelope(moreSize.width, moreSize.height).Width() + 2 * shadow;
		const double mainEnvelope = (std::max)(packed.width, s.editWidth) + 2 * shadow;
		double envelope = s.panelButtons.HasButtons() ? (std::max)(mainEnvelope, moreWidth) : mainEnvelope;
		// 三个面板按“向上、展开目标、主栏目标位置”求静态包络，与是否展开无关；工具不在主栏时不计入。
		double panelTop = 0;
		const auto targetBody = D2D1::RectF(float(-packed.width / 2), 0, float(packed.width / 2), float(metrics.barHeight));
		for (std::size_t i = 0; i < s.panelHooks.size(); ++i)
		{
			const auto& hooks = s.panelHooks[i];
			if (!hooks.extent) continue;
			const auto preset = PanelPreset(static_cast<PreviewPanel>(i + 1));
			for (const auto& placement : packed.placements)
			{
				if (placement.button->preset.load() != preset || !placement.button->IsVisible()) continue;
				// 相机先于按钮推进，锚点使用与主栏布局相同的目标位置。
				const auto x = ResolveBarMainIconX(placement.x, packed.width, order, true) - packed.width / 2;
				const auto y = placement.y;
				const auto anchor = D2D1::RectF(float(x - placement.width / 2), float(y - placement.height / 2),
					float(x + placement.width / 2), float(y + placement.height / 2));
				if (const auto extent = hooks.extent(true, {inputs, s.panelLayout, s.panelSandbox, targetBody, anchor, true}))
				{
					envelope = (std::max)(envelope, 2.0 * (std::max)(-extent->left, extent->right));
					panelTop = (std::max)(panelTop, -double(extent->top));
				}
				break;
			}
		}
		s.cameraWidth = (std::max)(s.cameraWidth, envelope);
		const double widthZoom = (std::min)(inputs.targetHeight / metrics.barHeight, inputs.width / s.cameraWidth);
		// 面板可越出预览块、覆盖上方 overflowTop 像素；仍放不下（会碰到标题栏）时才加高上方预留。
		const double availableAboveBody = inputs.bottomAnchoredHeight
			? (std::max)(0.0, *inputs.bottomAnchoredHeight / widthZoom - metrics.barHeight - bottomReserve)
			: moreReserve + (std::max)(0.0, inputs.overflowTop) / widthZoom;
		const double topNeed = moreReserve + (std::max)(0.0, panelTop - availableAboveBody);
		s.cameraTopReserve = (std::max)(s.cameraTopReserve, topNeed);
		const double topTarget = s.cameraTopReserve;
		const double targetExtent = topTarget + metrics.barHeight + bottomReserve;
		const double zoomTarget = (std::min)(widthZoom, inputs.height / targetExtent);
		// 在屏幕像素中插值主栏上沿；与缩放同曲线时，已有面板的相对点也沿直线移动。
		const double topPixels = topTarget * zoomTarget;
		const double bottomPixels = bottomReserve * zoomTarget;
		if (animate && !s.cameraSnap)
		{
			const UiCurveSpecClass cameraCurve{UiCurveEnum::EaseOutCubic,UiCurveEnum::EaseOutCubic,0,false};
			s.cameraZoom.SetTar(zoomTarget,UiDefaultOperationDur,nullopt,false,cameraCurve);
			s.cameraTop.SetTar(topPixels,UiDefaultOperationDur,nullopt,false,cameraCurve);
			s.cameraBottom.SetTar(bottomPixels,UiDefaultOperationDur,nullopt,false,cameraCurve);
		}
		else
		{
			s.cameraZoom.SetDirect(zoomTarget);
			s.cameraTop.SetDirect(topPixels);
			s.cameraBottom.SetDirect(bottomPixels);
		}
		s.cameraSnap = false;
		frame.active = moreLayoutActivity.changed || moreLayoutActivity.active;
		for (auto* value : {&s.cameraZoom, &s.cameraTop, &s.cameraBottom})
		{
			if (UiHoldOnZeroDt(tick)) { frame.active |= !value->IsSame(); continue; }
			const auto camera = UiAdvanceAnimation(*value, tick);
			frame.active |= camera.changed || camera.active;
		}
		const double currentMoreHeight = s.panelButtons.HasButtons() ? static_cast<double>(s.moreLayout.height.val) : oneRow;
		const double currentMoreReserve = reserveFor((std::max)(oneRow, currentMoreHeight));
		double zoom = s.cameraZoom.val;
		// 目标包络用于设置相机终点，当前帧的限幅使用正在过渡的网格。
		if (s.panelButtons.HasButtons())
		{
			const auto currentWidth = moreEnvelope(s.moreLayout.width.val, currentMoreHeight).Width() + 2 * shadow;
			zoom = (std::min)(zoom, inputs.width / currentWidth);
		}
		// 上下预留和主栏高度必须用同一倍率压入可见块，贴底时主栏不随上方预留的变化而跳动。
		const double cameraScale = s.cameraZoom.val;
		const double topReserve = (std::max)(currentMoreReserve, s.cameraTop.val / cameraScale);
		const double lowerReserve = (std::max)(bottomReserve, s.cameraBottom.val / cameraScale);
		const double visibleExtent = topReserve + metrics.barHeight + lowerReserve;
		zoom = (std::min)(zoom, inputs.height / visibleExtent);
		frame.scale = zoom;
		const double topInBlock = topReserve * zoom;
		const double extentPixelsTarget = visibleExtent * zoom;
		const double cappedHeight = (std::min)(std::ceil(extentPixelsTarget), inputs.height);
		float extentPixels = static_cast<float>(cappedHeight);
		if (extentPixels > cappedHeight) extentPixels = std::nextafter(extentPixels, 0.0f);
		// 预览块从纹理的 overflowTop 处开始；其上方只供属性面板越界绘制。
		const double overflowTop = (std::max)(0.0, inputs.bottomAnchoredHeight
			? std::floor(*inputs.bottomAnchoredHeight - extentPixels) : inputs.overflowTop);
		s.owner.spec.UpdateFontRenderingPolicy(inputs.fractionalFont);
		s.owner.spec.SetFrameZoom(zoom);
		// 字号需求与桌面同一入口：BeginFontFrame 之前读取登记表覆盖与未覆盖的修正，交给管线分类。
		const bool fontPending = s.owner.spec.FontAnimationsActive();
		const bool fontUncovered = s.owner.spec.UncoveredFontAnimationsActive();
		frame.active |= fontPending;
		s.owner.spec.BeginFontFrame(inputs.time,tick,zoomTarget);
		s.pipeline.ObserveFont(fontPending, fontUncovered);
		s.owner.spec.SetFontTargetScale(1.0);

		// 与真实主栏同一编排：批次决策 → 按钮目标（含隐藏锚定）→ 底板目标；预览无主按钮、无折叠、无换边，底板居中。
		const auto batch = ResolveMainBarBatch(s.batch, {s.visible, packed.width, UiDefaultOperationDur, order,
			false, false, false, false});
		const MainBarThemeColor themeColor = [](ThemeColorEnum role) { return GetThemeColor(role); };
		ApplyMainBarButtonTargets(s.main, [&](BarButtonPresetEnum id) { return s.Preset(id); }, packed, batch,
			{false, true, s.mode == StateModeSelectEnum::IdtShape, !s.initialized, dark, metrics.barHeight / 2,
				UiDefaultOperationDur, order, s.recall, ButtonPressCurve(), ButtonReleaseCurve(), themeColor}, s.owner.spec);
		ApplyMainBarBodyTargets(s.body, batch, {packed.width, metrics.barHeight, std::nullopt, metrics,
			false, true, animate, UiDefaultOperationDur, themeColor});
		frame.active |= AdvanceShapeVisual(s.body,motion).active;
		s.body.UpInh(UiInheritClass(inputs.width / zoom / 2 + s.body.x.val - s.body.w.val / 2, (overflowTop + topInBlock) / zoom));
		auto advanceButton = [&](BarButtonClass& b, bool moreItem)
		{
			b.button.lightMaterial = light;
			ButtonAnimationContext context = motion;
			context.visible = b.IsVisible() && (!moreItem || open);
			context.hoverAllowed = b.state->state != WidgetState::Disable && b.state->state != WidgetState::Selected;
			frame.active |= Bar::AdvanceButtonVisual(b,context).active;
		};
		for (const auto& b : s.main)
		{
			advanceButton(*b,false);
			b->button.Inherit(UiInheritEnum::CenterFromTopLeft,s.body);
		}
		// 禁用动画时，先同步进度再定位，避免重复准备同一时刻的画面时补画上一帧。
		ApplyMainBarMoreTargets(s.progress,s.opacity,open,UiDefaultOperationDur);
		auto advanceMore = [&]
		{
			for (auto* value : {&s.progress, &s.opacity})
			{
				const auto result = UiAdvanceAnimation(*value,tick);
				frame.active |= result.changed || result.active;
			}
		};
		if (!animate) advanceMore();
		ApplyMoreLayout(s.Chrome(), s.more.get(), s.body, moreGrid, inputs.sizeMode, s.moreLayout, s.progress, s.opacity,
			open,false,inputs.width,overflowTop + extentPixels,zoom,{},dark,s.owner.barState.moreClosePress,s.owner.moreCloseHoverStage,s.owner.spec,shadow,
			PreviewPanelSurfaceOpacity());
		if (animate) advanceMore();
		frame.active |= UiAdvanceAnimation(s.press,tick).active;
		for (auto& b : s.panelButtons.explicitMore) advanceButton(*b,true);
		frame.active |= AdvanceShapeVisual(s.close,motion).active;
		frame.active |= AdvanceSvgVisual(s.closeSvg,motion).active;
		// 定位函数写的是宽高目标；推进后再按本帧尺寸居中，避免第一次画 X 时沿用上一帧尺寸。
		s.closeSvg.UpInh(UiInheritClass(s.closeSvg.x.val - s.closeSvg.w.val / 2.0,
			s.closeSvg.y.val - s.closeSvg.h.val / 2.0));
		// 批次时间轴与实栏一样在推进末尾前进，提示门禁读取推进后的状态。
		s.batch.timeline.Advance(dt,rate);
		frame.active |= s.batch.timeline.IsActive();

		// 预览块上沿位于纹理的 overflowTop 处（宿主原点）；提示、More 与面板开合不改变裁框。
		frame.bounds = D2D1::RectF(0, static_cast<float>(overflowTop), static_cast<float>(inputs.width),
			static_cast<float>(overflowTop + extentPixels));
		frame.extent = D2D1::SizeF(frame.bounds.right-frame.bounds.left,frame.bounds.bottom-frame.bounds.top);
		s.BuildGeometry();
		if (s.hoverSuppressedSerial && *s.hoverSuppressedSerial != inputs.pointerSerial) s.hoverSuppressedSerial.reset();
		const bool canHover = inputs.pointer && inputs.mouse && !inputs.editing && !s.lifted && !s.liftedPanelItem
			&& !s.pressed && !s.owner.barState.moreClosePress && s.pressedPanel == PreviewPanel::None && !s.hoverSuppressedSerial;
		const auto panelHover = canHover && s.OpenPanel() == PreviewPanel::Geometry ? HitTest(*inputs.pointer) : PreviewHit{};
		const int geometryHover = (panelHover.kind == PreviewHitKind::PanelItem || panelHover.kind == PreviewHitKind::PanelControl)
			&& panelHover.panelControl < GeometryControlCount ? static_cast<int>(panelHover.panelControl) : -1;
		s.geometryPanel.hovered = geometryHover;
		for (std::size_t i = 0; i < s.panelHooks.size(); ++i)
		{
			auto& hooks = s.panelHooks[i];
			if (!hooks.advance) continue;
			const auto panel = static_cast<PreviewPanel>(i + 1);
			const bool isOpen = panel == s.OpenPanel();
			const auto* button = s.Preset(PanelPreset(panel));
			std::optional<D2D1_RECT_F> anchor;
			if (button && button->IsVisible()) anchor = Pixels(button->button, 1);
			std::vector<PreviewHit> items;
			std::vector<PreviewPanelGap> gaps;
			frame.active |= hooks.advance(isOpen, {inputs, s.panelLayout, s.panelSandbox, Pixels(s.body, 1), anchor},
				frame, tick, s.owner.spec, items, gaps);
			if (isOpen)
			{
				s.pending.panelItems = std::move(items);
				s.pending.panelGaps = std::move(gaps);
				s.pending.panelBehindBody = hooks.drawBeforeBody;
			}
		}
		frame.panelDeadline = s.geometryPanel.carouselDeadline;
		ButtonPtr hovered;
		if (canHover)
			hovered = s.ButtonAt(HitGeometry(s.pending,*inputs.pointer));
		if (s.hovered != hovered)
		{
			// 悬停目标只写请求（旧目标淡出离开、新目标进入），随即对账：与原直接调用同一时刻生效。
			if (s.hovered) s.hovered->hoverPressRequest.Leave(UI3::HoverLeave::Fade);
			if (hovered) hovered->hoverPressRequest.Enter();
			s.hovered = hovered;
			s.ReconcileHoverPress();
			frame.active = true;
		}
		// 提示来源只随新的指针移动登记（与真实主栏输入线程一致）；门禁与延时由共享层判定，只在小尺寸显示。
		if (inputs.pointerSerial != s.hintSerial)
		{
			s.hintSerial = inputs.pointerSerial;
			s.hintSource.mouse = canHover;
			s.hintSource.screen = inputs.pointer ? POINT{std::lround(inputs.pointer->x), std::lround(inputs.pointer->y)} : POINT{};
			s.hintSource.main = hovered;
			const auto identity = hovered ? s.identities.find(hovered.get()) : s.identities.end();
			s.hintSource.more = identity != s.identities.end() && identity->second.position
				&& identity->second.position->segment == Segment::More;
		}
		if (!canHover) s.hintSource = {};
		// 未知按钮在大尺寸档也给提示：栏内只有“未知”二字，完整 ID 只能从提示里看到。
		const bool unknownHint = s.hintSource.main && s.IsUnknownButton(*s.hintSource.main);
		const auto hint = UpdateMainBarHoverHint(s.hint, s.hintSource, {unknownHint ? BarSizeMode::Compact : inputs.sizeMode, false,
			!canHover, s.batch.timeline.IsActive(), false, !s.progress.IsSame() || !s.opacity.IsSame(),
			[] { return true; }, [geometryHover] {
				return geometryHover >= 0 && geometryHover < GeometryCategoryCount ? ShapeCategoryLabel(geometryHover) : std::wstring{};
			}, [open] { return open; }, inputs.time,
			[&s](const BarButtonClass& button) { return s.owner.barButtonSet.PluginComponentTitle(button.id); },
			[&s](const BarButtonClass& button) { return s.IsUnknownButton(button) ? s.UnknownHint(button.id) : std::wstring{}; }});
		frame.active |= hint.changed;
		frame.hintDeadline = hint.deadline;
		RECT hintBounds{};
		if (s.hint.shown)
		{
			// 提示按宿主系统 DIP 缩放（未提供时沿用预览缩放），留边同样按提示自身阴影换算。
			const double hintScale = inputs.hintScale > 0 ? inputs.hintScale : zoom;
			const LONG inset = static_cast<LONG>(std::ceil(shadow * hintScale));
			s.hintRect = PositionMainBarHoverHint(s.owner.spec, s.hint.text, hintScale, s.hintSource.screen, POINT{},
				RECT{inset, static_cast<LONG>(overflowTop) + inset, static_cast<LONG>(inputs.width) - inset,
					static_cast<LONG>(frame.bounds.bottom) - inset}, inputs.width, frame.bounds.bottom);
			hintBounds = ResolveMainBarHoverHintBounds(s.hintRect, hintScale);
		}
		// 提示是视觉键（同桌面 HoverHint 键）：显隐或范围变化时登记旧 ∪ 新。
		if (hint.changed || !EqualRect(&hintBounds, &s.hintBounds))
		{
			s.hintBounds = hintBounds;
			s.tracker.MarkChanged(State::HoverHintKey);
			s.advanceFact = true;
		}
		// 光照规则只有主栏共享入口一份：预览以沙盒工具值调用（Q-F1 选 1），不另写主光锚点与笔色光规则。
		const auto& sandbox = s.panelSandbox;
		MainBarLightingTool tool;
		tool.mode = s.mode;
		tool.penMode = PreviewDrawPanel::Pen(sandbox.pen);
		tool.laserActive = sandbox.pen == PenToolSelectionEnum::Laser;
		tool.brush1Color = PreviewDrawPanel::SwatchColor(sandbox.drawColors[0]);
		tool.highlighterColor = PreviewDrawPanel::SwatchColor(sandbox.drawColors[1]);
		tool.laserColor = PreviewDrawPanel::SwatchColor(sandbox.drawColors[2]);
		tool.shapeColor = PreviewDrawPanel::SwatchColor(sandbox.shapeColor);
		const auto lights = ResolveMainBarFrameLightingInput(tool, inputs.edgeLighting, inputs.dynamicLighting, [&]
		{
			// 预览没有主按钮（同白板，0 号锚点不可用）：锚点按预览实际可见的工具按钮、以同一公式供值；
			// 光标光来源由宿主指针覆盖（预览接受触摸与笔）。
			BarUiMainLightingInput input;
			ResolveMainBarToolLightAnchors(input, s.body.inhX, s.body.inhY, [&](BarButtonPresetEnum id) -> const BarButtonClass*
			{
				const auto* button = s.Preset(id);
				return button && button->IsVisible() ? button : nullptr;
			});
			input.cursorAvailable = inputs.pointer.has_value();
			input.cursorScreenPoint = inputs.pointer.value_or(D2D1_POINT_2F{});
			input.cursorSerial = inputs.pointerSerial;
			return input;
		});
		// 推进事实（多次推进未开计划时取或）：光照另作事实，不计入推进。
		s.advanceFact = s.advanceFact || frame.active;
		// 光照阶段与主栏同一份实现（spec 的帧缩放已在上面设为 zoom）；变化的光源由管线登记视觉键。
		if (AdvanceSurfaceLighting(s.owner.lightingStateMachine, s.owner.spec, dt, {}, lights))
		{
			frame.active = true;
			s.lightingFact = true;
			s.pipeline.MarkLighting(s.owner.lightingStateMachine.DidFramePrimaryLightChange(),
				s.owner.lightingStateMachine.DidFrameCursorLightChange(), State::PrimaryLightKey, State::CursorLightKey);
		}
		s.initialized = true;
		if (!frame.active) s.clock.SuspendForIdle(inputs.time);
		return frame;
	}
	HRESULT BarContentInstance::Draw(FrameTarget& target, const PreviewFrame& frame)
	{
		auto& s = *state_;
		auto* dc = target.DeviceContext();
		s.drawn = 0;
		if (!frame.frameId || frame.frameId != s.frame.frameId || !dc || target.BoundRenderer() != &s.owner.spec
			|| dc != s.owner.spec.GetDeviceContext()) return E_INVALIDARG;
		if (!s.drawingState)
		{
			Microsoft::WRL::ComPtr<ID2D1Factory> factory;
			Microsoft::WRL::ComPtr<ID2D1Factory1> factory1;
			dc->GetFactory(&factory);
			auto hr = factory.As(&factory1);
			if (FAILED(hr)) return hr;
			hr = factory1->CreateDrawingStateBlock(nullptr,nullptr,&s.drawingState);
			if (FAILED(hr)) return hr;
		}
		// 宿主可能使用非 96 DPI 或带变换的外部 context，返回时恢复其绘图状态。
		struct Restore
		{
			ID2D1DeviceContext* dc;
			ID2D1DrawingStateBlock1* block;
			float dpiX, dpiY;
			~Restore() { dc->RestoreDrawingState(block); dc->SetDpi(dpiX,dpiY); }
		} restore{dc,s.drawingState.Get()};
		dc->GetDpi(&restore.dpiX,&restore.dpiY);
		dc->SaveDrawingState(restore.block);
		dc->SetDpi(96,96);
		dc->SetUnitMode(D2D1_UNIT_MODE_DIPS);
		dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
		dc->SetTransform(D2D1::Matrix3x2F::Identity());
		for (auto& hooks : s.panelHooks)
			if (hooks.drawBeforeBody && hooks.draw)
				if (const auto hr = hooks.draw(s.owner.spec, dc); FAILED(hr)) return hr;
		if (s.panel.pct.val > 0.000001)
			DrawContentMore(s.owner.spec,dc,s.owner.morePanel,s.Chrome(),s.body,s.panelButtons,nullptr);
		DrawContentBody(s.owner.spec,dc,s.owner.mainPanel,s.body,s.main,s.visible,nullptr,0);
		auto* openHooks = s.Hooks(s.OpenPanel());
		for (auto& hooks : s.panelHooks)
			if (&hooks != openHooks && !hooks.drawBeforeBody && hooks.draw)
				if (const auto hr = hooks.draw(s.owner.spec, dc); FAILED(hr)) return hr;
		if (openHooks && !openHooks->drawBeforeBody && openHooks->draw)
			if (const auto hr = openHooks->draw(s.owner.spec, dc); FAILED(hr)) return hr;
		for (auto& hooks : s.panelHooks)
			if (hooks.drawOverlay)
				if (const auto hr = hooks.drawOverlay(s.owner.spec, dc); FAILED(hr)) return hr;
		if (s.hint.shown)
			DrawContentHint(s.owner.spec,dc,s.hintRect,s.hint.text,
				s.inputs.hintScale > 0 ? s.inputs.hintScale : s.frame.scale,s.body.lightMaterial,
				s.hintShape,*s.owner.barMedia.formatCache,s.inputs.fonts);
		// 调试框（ui3-layers §2.2）：范围与时机只由本次计划给出，这里只描边——红/绿框为本帧刷新范围，蓝框为纹理边界。
		if (s.debugEnabled)
		{
			StrokeDebugFrames(dc, s.owner.spec.GetFrameSolidColorBrush(dc, ResolveDebugFrameColor(s.debugFinal), 1.0),
				s.debugFrame, nullptr, {});
			StrokeDebugFrames(dc, nullptr, {}, s.owner.spec.GetFrameSolidColorBrush(dc, DebugTextureBoundaryColor, 1.0),
				ResolveDebugBoundaryRect(s.debugShown));
		}

		s.drawn = frame.frameId;
		return S_OK;
	}
	LocalizedTypography BarContentInstance::CurrentTypography()
	{
		return MakeBarLocalizedTypographyServices().localizedTypography();
	}
	HRESULT BarContentInstance::DrawGhost(FrameTarget& target, const std::variant<Position,std::string>& source,
		D2D1_POINT_2F point, const std::wstring& hint, std::optional<COLORREF> dangerOutline)
	{
		auto& s = *state_;
		auto* dc = target.DeviceContext();
		if (!dc || dc != s.owner.spec.GetDeviceContext() || !s.initialized) return E_INVALIDARG;
		const auto* pos = std::get_if<Position>(&source);
		if (pos && (size_t(pos->segment)>=s.entries.size() || pos->index>=s.entries[size_t(pos->segment)].size())) return E_INVALIDARG;
		const std::string& id = pos ? s.model[pos->segment][pos->index].Id : std::get<std::string>(source);
		if (!s.ghost || s.ghostId != id)
		{
			s.ghost = s.Make(id);
			s.ghostId = id;
		}
		if (!s.ghost) return E_INVALIDARG;
		auto& button = *s.ghost;
		if (pos)
		{
			const auto& original = s.entries[size_t(pos->segment)][pos->index];
			if (!original) return E_INVALIDARG;
			button.size = original->size.load();
			button.state->state = original->state->state;
		}
		else
		{
			const auto size = BarButtonSetClass::ToRuntimeSize(DefaultSizeForBarButtonId(id));
			button.size = s.inputs.sizeMode == BarSizeMode::Compact && size != ButtonSizeEnum::oneTwo ? ButtonSizeEnum::oneOne : size;
			button.state->state = WidgetState::None;
		}
		const double zoom = s.frame.scale;
		const auto kind = button.size == ButtonSizeEnum::oneOne ? ButtonVisualLayoutKind::StandardOneOne :
			button.size == ButtonSizeEnum::twoOne ? ButtonVisualLayoutKind::StandardTwoOne : ButtonVisualLayoutKind::StandardTwoTwo;
		if (button.preset == BarButtonPresetEnum::Divider)
		{
			button.button.w.SetDirect(1);
			button.button.h.SetDirect(s.inputs.sizeMode == BarSizeMode::Compact ? 28.5 : 50);
			button.button.fill->SetDirect(GetThemeColor(ThemeColorEnum::Divider));
		}
		else
		{
			// 幽灵按主栏上未悬停、未按下的样子绘制：清掉悬停/按压态，底色不透明度沿用状态目标（未选中 0，选中半透明）。
			button.hoverStage = ButtonHoverStageEnum::None;
			button.state->emph = WidgetEmphasize::None;
			UI3::ConfigureButtonVisualTargets(button,kind,0,1,true,nullopt,nullopt,
				button.LabelFontSize(ResolveButtonVisualMetrics(kind).primaryFontSizeDip),&s.owner.spec);
			UI3::RetargetButtonInteractionVisual(GetThemeLightWeight()<0.5,button,true,true,button.state->state==WidgetState::Selected,0);
			if (button.size == ButtonSizeEnum::oneOne) button.name.pct.SetDirect(0);
		}
		(void)Bar::AdvanceButtonVisual(button,{0,1,false,true});
		const double ghostZoom = zoom * 1.05;
		const double x = point.x / ghostZoom - button.button.w.val / 2;
		const double y = point.y / ghostZoom - button.button.h.val / 2;
		// 使用已推进的主栏材质参数（含主题、半径、边框及阴影），仅改几何。
		auto background = s.body;
		background.w.SetDirect(button.button.w.val + 2 * ButtonGapDip);
		background.h.SetDirect(button.button.h.val + 2 * ButtonGapDip);
		background.UpInh(UiInheritClass(x - ButtonGapDip, y - ButtonGapDip));

		s.owner.spec.SetFrameZoom(ghostZoom);
		button.button.lightMaterial = background.lightMaterial;
		button.button.themeSurface = button.preset != BarButtonPresetEnum::Divider;
		if (dangerOutline)
		{
			// 底板、阴影和按钮先合成，再整体降低透明度；描边和跟随浮窗保持清晰。
			const auto pixels = target.PixelSize();
			dc->PushLayer(D2D1::LayerParameters1(D2D1::RectF(0, 0, float(pixels.width), float(pixels.height)),
				nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), 0.45f, nullptr,
				D2D1_LAYER_OPTIONS1_NONE), nullptr);
		}
		s.owner.spec.Shape(dc, background, UiInheritClass(background.inhX, background.inhY));
		DrawButtonVisual(s.owner.spec, dc, button, UiInheritClass(x, y));
		if (dangerOutline)
		{
			dc->PopLayer();
			const auto rect = Pixels(background, ghostZoom);
			const float rx = static_cast<float>(background.rw->val * ghostZoom);
			const float ry = static_cast<float>(background.rh->val * ghostZoom);
			if (auto* brush = s.owner.spec.ContentSolidBrush(*dangerOutline))
				dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, rx, ry), brush, static_cast<float>(ghostZoom));
		}
		s.owner.spec.SetFrameZoom(zoom);
		// 提示与悬停提示同距同方位地贴近指针，与跟手按钮叠加（提示后绘制，位于上层）。
		return DrawFollowingHint(target, point, hint, BarHoverHintCursorOffsetDip);
	}
	HRESULT BarContentInstance::DrawGhost(FrameTarget& target, PanelItemRef source,
		D2D1_POINT_2F point, const std::wstring& hint)
	{
		auto& s = *state_;
		auto* hooks = s.Hooks(s.OpenPanel());
		auto* dc = target.DeviceContext();
		if (!dc || dc != s.owner.spec.GetDeviceContext() || !s.initialized
			|| s.liftedPanelItem != source || !hooks || !hooks->drawGhost) return E_INVALIDARG;
		const auto hr = hooks->drawGhost(target, source, point);
		if (FAILED(hr)) return hr;
		return DrawFollowingHint(target, point, hint, BarHoverHintCursorOffsetDip);
	}
	HRESULT BarContentInstance::DrawFollowingHint(FrameTarget& target, D2D1_POINT_2F point, const std::wstring& hint, double offsetDip)
	{
		auto& s = *state_;
		auto* dc = target.DeviceContext();
		if (!dc || dc != s.owner.spec.GetDeviceContext() || !s.initialized) return E_INVALIDARG;
		// 尺寸、偏移与圆角按宿主系统 DIP 缩放，不随预览（主栏）缩放。
		const double zoom = s.inputs.hintScale > 0 ? s.inputs.hintScale : s.frame.scale;
		if (!hint.empty())
		{
			const auto size = s.owner.spec.MeasureText(hint,BarHoverHintFontSizeDip);
			const auto pixels = target.PixelSize();
			const auto rect = ResolveBarHoverHintRect(point.x,point.y,
				(std::ceil(size.width)+2*BarHoverHintPaddingXDip)*zoom,(std::ceil(size.height)+2*BarHoverHintPaddingYDip)*zoom,
				offsetDip*zoom,{0,0,double(pixels.width),double(pixels.height)});
			DrawContentHint(s.owner.spec,dc,rect,hint,zoom,GetThemeLightWeight(),s.hintShape,*s.owner.barMedia.formatCache,s.inputs.fonts);
		}
		return S_OK;
	}
	PreviewPlan BarContentInstance::Plan(bool structuralChange, bool textureReplaced)
	{
		auto& s = *state_;
		PreviewPlan plan;
		plan.frameId = s.frame.frameId;
		s.debugEnabled = false;
		if (!plan.frameId) return plan;
		const bool debug = BarUiDebugModeEnabled.load();
		// 表面范围即纹理（宽 × 越界区 + 预览高，与宿主建纹理同一算式）。
		const RECT surface{0, 0, static_cast<LONG>(s.inputs.width), static_cast<LONG>(std::ceil(s.inputs.bottomAnchoredHeight.value_or(s.inputs.overflowTop + s.inputs.height)))};
		// 设置页只贴出纹理上沿到预览块底（相机高度可小于纹理预留高度）：调试框按贴出范围描边，否则底边落在贴图外。
		// 贴出范围变化时整块一帧，擦掉蓝框在旧位置的残线。底边向下取整：预览高度可带半像素，向上取整会让描边越出贴图。
		const RECT shown = IntersectDirtyRect(surface,
			RECT{0, 0, static_cast<LONG>(s.inputs.width), static_cast<LONG>(std::floor(s.frame.bounds.bottom))});
		const bool shownChanged = debug && !EqualRect(&shown, &s.debugShown);
		// 无视觉键登记的变化（样式、纹理新建）交给管线：整块并要求出帧（§7.1 第 1 步）。
		if (structuralChange || textureReplaced || shownChanged) s.pipeline.RequireFull();
		s.PrepareVisualMembers();
		const bool registryDamage = s.preparedAttempt.HasDamage();
		const bool lighting = std::exchange(s.lightingFact, false);
		s.pipeline.ResetKeepAlive();
		// 推进而登记表、光照都无损伤才算只推进（预览可见成员都经共享入口登记，提示与光照另有视觉键）。
		(void)s.pipeline.Classify({std::exchange(s.advanceFact, false) || registryDamage, false, lighting, false,
			!registryDamage && !lighting, debug, false});
		if (!debug) s.debugShown = {};
		if (!s.decision.ShouldPresent()) return plan;
		s.pipeline.BeginDamage(surface, &s.visuals, &s.preparedAttempt, false, textureReplaced);
		// 观察段：光照影响圆与悬停提示（跟踪器给出已提交 ∪ 本帧）。
		const auto& lights = s.owner.lightingStateMachine;
		if (s.tracker.ShouldObserve(State::PrimaryLightKey)) s.tracker.Observe(State::PrimaryLightKey, lights.GetFramePrimaryLightDamageBounds());
		if (s.tracker.ShouldObserve(State::CursorLightKey)) s.tracker.Observe(State::CursorLightKey, lights.GetFrameCursorLightDamageBounds());
		if (s.tracker.ShouldObserve(State::HoverHintKey)) s.tracker.Observe(State::HoverHintKey, s.hintBounds);
		const RECT business = s.pipeline.ResolveBusiness();
		const auto resolved = s.pipeline.ResolvePresent({business, surface, false, false, false, registryDamage, debug});
		const auto overlay = s.pipeline.ResolveDebugPresent({resolved.present, resolved.business, surface, {}, false, false, debug,
			resolved.debugFinalIdleFrame});
		plan.revision = resolved.revision;
		plan.damage = overlay.present;
		plan.raster = !DirtyRegionTracker::IsEmpty(overlay.present);
		s.debugEnabled = debug;
		s.debugFinal = resolved.debugFinalIdleFrame;
		// 红/绿框再按贴出范围裁一次；记录的框范围取并集，下一帧擦除覆盖实际画过的像素。
		s.debugFrame = ResolveDebugFrameRect(overlay.frame.bounds, shown);
		s.debugFrameBounds = overlay.frameBounds;
		if (debug) DirtyRegionTracker::UnionInPlace(s.debugFrameBounds, s.debugFrame.bounds);
		s.debugSurface = surface;
		if (debug) s.debugShown = shown;
		return plan;
	}
	void BarContentInstance::Complete(const PreviewPlan& plan, bool succeeded)
	{
		auto& s = *state_;
		// 像素已对应本帧：光栅成功（Draw 画完本帧），或本帧无需光栅（纹理像素与候选一致）。
		const bool presented = succeeded && plan.frameId && plan.frameId == s.frame.frameId
			&& (!plan.raster || s.drawn == plan.frameId);
		if (plan.revision)
		{
			SurfacePresentOutcome outcome;
			outcome.acquired = true;
			outcome.complete = presented;
			outcome.presentedBounds = s.debugSurface;
			if (presented)
			{
				// §7.1：先完成提交，再受理（受理对出帧需求做最后决定）。
				(void)s.decision.CompleteAttempt(outcome);
				(void)s.pipeline.Accept(plan.revision, {s.debugEnabled, {}, s.debugFrameBounds, s.debugEnabled ? s.debugSurface : RECT{}});
			}
			else
			{
				s.pipeline.Reject(plan.revision);
				(void)s.decision.CompleteAttempt(outcome);
			}
		}
		// 命中几何只在像素确认后发布（空计划同样发布，只改命中不改像素的帧也不会落后）。
		if (presented)
		{
			s.presented = s.pending;
			s.eraserPanel.presented = s.eraserPanel.parts.frame_;
		}
		if (plan.frameId && plan.frameId == s.drawn) s.drawn = 0;
	}
	bool BarContentInstance::NeedsPresent() const { return state_->decision.ShouldPresent(); }

}
