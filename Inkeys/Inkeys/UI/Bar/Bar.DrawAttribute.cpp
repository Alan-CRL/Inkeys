module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <dwrite_1.h>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

module Inkeys.UI.Bar;
import :DrawAttribute;
import :Main;
import :MainContent;
import :Layout;
import :Theme;
import Inkeys.Conv.Color;
import Inkeys.UI.Bar.I18nFormat;
import Inkeys.UI.Bar.MainLayoutPolicy;
import Inkeys.UI.Bar.PenPreviewMotion;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.UI.UI3.Material;
import Inkeys.UI.UI3.PresentationProbe;

using namespace Inkeys::UI::UI3;
extern const double BarThicknessPreviewPopupThumbGap;
extern const double BarThicknessPreviewPopupPadding;
extern const double BarThicknessPreviewNumberInset;
extern const double BarThicknessPreviewNumberGap;
extern const double BarThicknessPreviewNumberAnimationDur;
extern const double BarThicknessPreviewAvoidGap;
extern const double BarThicknessFineDialPopupPanelGapDip;
extern const double BarThicknessTooltipIconSize;
extern const double BarThicknessTooltipHitPadding;
extern const double BarThicknessTooltipFrameOpacity;
extern const double BarThicknessTooltipFillOpacity;
extern const double BarDrawAttributePenTypeMenuCheckInset;
extern const double BarDrawAttributePenTypeMenuCheckAreaWidth;
extern const double BarColorSwatchFrameOpacity;
extern const double BarDrawAttributeCompactHeight;
extern const double BarDrawAttributeCompactScale;
extern const double BarDrawAttributeCompactWidth;
extern const double BarDrawAttributeExpandedHeight;
extern const double BarDrawAttributePenTypeButtonHeight;
extern const double BarDrawAttributePenTypeButtonWidth;
extern const double BarDrawAttributePenTypeExtensionDividerX;
extern const double BarDrawAttributePenTypeExtensionWidth;
extern const double BarDrawAttributePenTypeLeft;
extern const double BarDrawAttributePenTypeMenuCheckSize;
extern const double BarDrawAttributePenTypeMenuHeight;
extern const double BarDrawAttributePenTypeMenuPadding;
extern const double BarDrawAttributePenTypeMenuRowHeight;
extern const double BarDrawAttributeSurfaceOpacity;
extern const double BarDrawAttributeThicknessAdjustX;
extern const double BarDrawAttributeThicknessContentInset;
extern const double BarDrawAttributeThicknessControlHeight;
extern const double BarDrawAttributeThicknessDividerWidth;
extern const double BarDrawAttributeThicknessHeight;
extern const double BarDrawAttributeThicknessPresetStartX;
extern const double BarThicknessFineDialActivationPreviewBaseOpacity;
extern const double BarThicknessFineDialDepthLiftDip;
extern const double BarThicknessFineDialEdgeFadeStart;
extern const double BarThicknessFineDialMajorTickLengthDip;
extern const double BarThicknessFineDialSelectorHeightDip;
extern const double BarThicknessFineDialSelectorWidthDip;
extern const double BarThicknessFineDialThetaLimit;
extern const double BarThicknessFineDialTickLengthDip;
extern const double BarThicknessPreviewNumberFontSize;
extern const double BarThicknessSliderTrackHeight;
extern const double BarThicknessTooltipBadgeHeight;
extern const double BarThicknessTooltipBodyFontSize;
extern const double BarThicknessTooltipCloseButtonSize;
extern const double BarThicknessTooltipTitleFontSize;
extern const double BarThicknessTooltipPadding;
extern const double BarThicknessTooltipCloseReserve;
extern const double BarThicknessTooltipLineGap;
extern const double BarThicknessTooltipPopupGap;
extern const double BarUiDividerCursorLightIntensity;
extern const double BarUiDividerRadius;

namespace
{
	constexpr double BarColorSwatchCursorLightIntensity = 0.50;
	// 0.1 DIP 一格，可见窗口约 40～50 格，留出余量。
	constexpr int BarThicknessFineDialVisibleTickLimit = 128;
}

namespace Inkeys::UI::Bar
{

	DrawAttributeLayout ResolveDrawAttributeLayout(const PanelLayoutValues* values, PenModeSelectEnum pen,
		bool laser, bool open, bool below, double bodyHeight, double attachedGap,
		std::optional<DrawAttributeLimit> limit)
	{
		// 颜色按身份表定位槽位（与默认顺序无关）；笔型、粗细的默认列表即身份。
		static const auto& colors = DrawColorKeys();
		static const auto pens = DefaultList(PanelListId::DrawPenTypes);
		static const auto widths = DefaultList(PanelListId::DrawThicknessBrush);
		// 未提供面板顺序时按默认顺序排布（颜色的默认顺序与身份顺序不同，不能直接取身份下标）。
		static const auto defaults = []
		{
			PanelLayoutValues v;
			for (std::size_t i = 0; i < v.lists.size(); ++i) v.lists[i] = DefaultList(static_cast<PanelListId>(i));
			return v;
		}();
		const auto& source = values ? *values : defaults;
		const auto slotOf = [&](PanelListId list, const auto& ids, std::size_t id)
		{
			const auto& order = source[list];
			return static_cast<std::size_t>(std::find(order.begin(), order.end(), ids[id]) - order.begin());
		};

		DrawAttributeLayout layout;
		layout.scale = open ? 1.0 : BarDrawAttributeCompactScale;
		layout.panel.w = open ? BarDrawAttributeExpandedWidth : BarDrawAttributeCompactWidth;
		layout.panel.h = open ? BarDrawAttributeExpandedHeight : BarDrawAttributeCompactHeight;
		if (open)
		{
			const double y = bodyHeight / 2.0 + layout.panel.h / 2.0 + attachedGap;
			layout.panel.y = below ? y : -y;
			if (limit)
			{
				const double half = BarDrawAttributeExpandedWidth / 2.0;
				layout.panel.x = ClampBarAttributePanelLeft(limit->drawCenter - half,
					BarDrawAttributeExpandedWidth, -limit->mainHalf, limit->mainHalf, limit->opensRight)
					+ half - limit->drawCenter;
			}
		}
		const double colorTopY = below ? 5.0 : 115.0;
		const double colorBottomY = below ? 40.0 : 150.0;
		// 两行行优先：先排满上行，再排下行。
		const std::size_t colorColumns = (layout.colorSlots.size() + 1) / 2;
		for (std::size_t i = 0; i < layout.colorSlots.size(); ++i)
		{
			const auto slot = slotOf(PanelListId::DrawColors, colors, i);
			layout.colorSlots[i] = {5.0 + 35.0 * (slot % colorColumns), slot < colorColumns ? colorTopY : colorBottomY};
		}
		for (std::size_t i = 0; i < layout.penY.size(); ++i)
			layout.penY[i] = 5.0 + 35.0 * slotOf(PanelListId::DrawPenTypes, pens, i);
		layout.thicknessList = laser ? PanelListId::DrawThicknessLaser
			: pen == PenModeSelectEnum::IdtPenHighlighter1 ? PanelListId::DrawThicknessHighlighter
				: PanelListId::DrawThicknessBrush;
		const double step = BarDrawAttributeThicknessControlHeight + BarDrawAttributeGap;
		for (std::size_t i = 0; i < layout.thicknessX.size(); ++i)
			layout.thicknessX[i] = laser && i == 3 ? BarDrawAttributeThicknessAdjustX
				: BarDrawAttributeThicknessPresetStartX + (laser ? step : 0.0)
					+ slotOf(layout.thicknessList, widths, i) * step;
		layout.thicknessY = below ? 75.0 : 5.0;
		layout.dividerOffsetY = below ? 0.0 : BarDrawAttributeThicknessHeight - BarUiDividerWidth;
		layout.thicknessControlOffsetY = below ? BarUiDividerWidth + BarDrawAttributeGap
			: layout.dividerOffsetY - BarDrawAttributeGap - BarDrawAttributeThicknessControlHeight;
		return layout;
	}

	void UpdateDrawAttributeLabels(DrawAttributeParts parts)
	{
		const auto set = [&](BarUISetWordEnum key, const std::wstring& label)
		{
			auto& word = *parts.words.at(key);
			word.content.SetVal(label);
			word.content.SetTar(label);
		};
		set(BarUISetWordEnum::DrawAttributeBar_Brush2, IW(I18nKey.UI.Bar.DrawAttributes.BrushLabel));
		set(BarUISetWordEnum::DrawAttributeBar_Laser, IW(I18nKey.UI.Bar.DrawAttributes.LaserLabel));
		set(BarUISetWordEnum::DrawAttributeBar_Highlight1, IW(I18nKey.UI.Bar.DrawAttributes.HighlighterLabel));
		set(BarUISetWordEnum::DrawAttributeBar_Brush1, IW(I18nKey.UI.Bar.DrawAttributes.HardPenLabel));
		set(BarUISetWordEnum::DrawAttributeBar_SoftPen, IW(I18nKey.UI.Bar.DrawAttributes.SoftPenLabel));
		set(BarUISetWordEnum::DrawAttributeBar_PenTypeMenuFreeLine, IW(I18nKey.UI.Bar.DrawAttributes.FreeLineLabel));
		set(BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationLabel, IW(I18nKey.UI.Bar.DrawAttributes.AnnotationLineLabel));
	}

	void InitializeDrawAttribute(DrawAttributeParts parts, const DrawAttributeTargetStyle& style, COLORREF initialPenColor,
		const std::function<void()>& initializePickerLabels)
	{
		// 初值就是绘制按钮中心处的等比紧凑态，避免首轮展开从旧 60×60 几何起步。
		auto shape = make_shared<UiShapeClass>(
			0.0, 0.0,
			BarDrawAttributeCompactWidth, BarDrawAttributeCompactHeight,
			8.0 * BarDrawAttributeCompactScale,
			8.0 * BarDrawAttributeCompactScale,
			BarDrawAttributeCompactScale,
			style.color(ThemeColorEnum::Surface),
			style.color(ThemeColorEnum::SurfaceFrame));
		shape->pct.Initialization(
			BarDrawAttributeSurfaceOpacity);
		shape->framePct = UiPctClass(0.18);
		shape->frameRendering = UiFrameRenderingEnum::PointLight;
		shape->frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
		shape->w.mod = UiValueModeEnum::Variable;
		shape->h.mod = UiValueModeEnum::Variable;
		shape->enable.Initialization(true);
		parts.shapes[BarUISetShapeEnum::DrawAttributeBar] = shape;

		// Color 区域
		{
			// Color 1
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect1), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect1] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect1] = svg;
			}
			// Color 2
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect2), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect2] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect2] = svg;
			}
			// Color 3
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect3), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect3] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect3] = svg;
			}
			// Color 4
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect4), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect4] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect4] = svg;
			}
			// Color 5
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect5), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect5] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect5] = svg;
			}
			// Color 6
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect6), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect6] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect6] = svg;
			}
			// Color 7
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect7), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect7] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect7] = svg;
			}
			// Color 8
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect8), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect8] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect8] = svg;
			}
			// Color 9
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect9), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect9] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect9] = svg;
			}
			// Color 10
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect10), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect10] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect10] = svg;
			}
			// Color 11
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0, GetPresetColor(BarThemePresetColorEnum::ColorSelect11), style.color(ThemeColorEnum::SwatchFrame));
				shape->enable.Initialization(true);
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect11] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
				svg->InitializationFromResource(L"UI", L"colorSelect");
				svg->SetWH(15.0, 15.0);
				svg->enable.Initialization(true);
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ColorSelect11] = svg;
			}
			// Color 12 承担命中和圆形点光边框，内容由独立 SVG/色芯控件继承它的动画几何。
			{
				auto shape = make_shared<UiShapeClass>(
					0.0, 0.0, 30.0, 30.0, 15.0, 15.0, 1.0,
					nullopt, style.color(ThemeColorEnum::SwatchFrame));
				shape->pct.Initialization(0.0);
				shape->framePct = UiPctClass(0.0);
				shape->frameLightPct = UiPctClass(0.0);
				shape->enable.Initialization(true);
				parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12] = shape;

				auto inner = make_shared<UiShapeClass>(
					9.0, 9.0, 12.0, 12.0, 6.0, 6.0, 1.0,
					initialPenColor & 0x00FFFFFF,
					style.color(ThemeColorEnum::SwatchFrame));
				inner->pct.Initialization(0.0);
				inner->framePct = UiPctClass(0.0);
				inner->enable.Initialization(true);
				parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Inner] = inner;

				auto wheel = make_shared<UiPNGClass>(0.0, 0.0);
				wheel->InitializationFromResource(L"PNG", L"colorCustom");
				wheel->SetWH(30.0, 30.0);
				wheel->pct.Initialization(0.0);
				wheel->enable.Initialization(true);
				parts.pngs[
					BarUISetPngEnum::DrawAttributeBar_ColorSelect12Wheel] = wheel;

				// 右下角徽标与预设色完全复用同一个绿勾 SVG。
				auto check = make_shared<UiSVGClass>(
					15.0, 15.0, nullopt, nullopt);
				check->InitializationFromResource(L"UI", L"colorSelect");
				check->SetWH(15.0, 15.0);
				check->pct.Initialization(0.0);
				check->enable.Initialization(true);
				parts.svgs[
					BarUISetSvgEnum::DrawAttributeBar_ColorSelect12Check] = check;

			}
			for (int i = static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1);
				i <= static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect12); i++)
			{
				// 颜色块沿用普通边框色与点光参数，但保持 Frame 策略，禁止画笔染色。
				auto shape = parts.shapes[static_cast<BarUISetShapeEnum>(i)];
				shape->frameRendering = UiFrameRenderingEnum::PointLight;
				shape->framePct = UiPctClass(0.0);
				shape->framePrimaryLightEnabled = false;
				shape->frameCursorLightIntensityScale = BarColorSwatchCursorLightIntensity;
				// 18% 只控制基础灰边；色块仅由鼠标追光随填充进度完整显现。
				shape->frameLightOpacitySource = UiFrameLightOpacitySourceEnum::ObjectPct;
			}

				if (initializePickerLabels) initializePickerLabels();
			// 反馈层只承载标准按钮状态，原色块/外框仍保留自己的配色与点光。
			for (int i = static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1Feedback);
				i <= static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoFeedback); ++i)
			{
				auto feedback = make_shared<UiShapeClass>(0.0, 0.0, 30.0, 30.0,
					4.0, 4.0, 1.0, style.color(ThemeColorEnum::PressedFill), nullopt);
				feedback->pct.Initialization(0.0);
				feedback->enable.Initialization(true);
				parts.shapes[static_cast<BarUISetShapeEnum>(i)] = feedback;
			}

		}
		// 画笔样式区域
		{
			auto InitializePenTypeButton = [&](BarUISetShapeEnum shapeType,
				BarUISetSvgEnum svgType, BarUISetWordEnum wordType,
				const wchar_t* resourceName, const wstring& text)
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0, 115.0, 30.0,
					4.0, 4.0, 1.0, style.color(ThemeColorEnum::PressedFill), nullopt);
				shape->enable.Initialization(true);
				parts.shapes[shapeType] = shape;

				auto svg = make_shared<UiSVGClass>(0.0, 0.0, style.color(ThemeColorEnum::IconPrimary), nullopt);
				svg->InitializationFromResource(L"UI", resourceName);
				svg->SetWH(18.0, 18.0);
				svg->enable.Initialization(true);
				parts.svgs[svgType] = svg;

				auto word = make_shared<UiWordClass>(0.0, 0.0, 80.0, 30.0,
					text, 12.0, style.color(ThemeColorEnum::TextPrimary));
				word->enable.Initialization(true);
				parts.words[wordType] = word;
			};
		// 从上到下固定为刷子、激光笔、荧光笔、硬笔、软笔。
				// barBrush1=硬笔，barBrush2=软笔；刷子使用独立 barPaintBrush。
				InitializePenTypeButton(BarUISetShapeEnum::DrawAttributeBar_Brush2,
					BarUISetSvgEnum::DrawAttributeBar_Brush2,
					BarUISetWordEnum::DrawAttributeBar_Brush2,
					L"barPaintBrush", IW(I18nKey.UI.Bar.DrawAttributes.BrushLabel));
				InitializePenTypeButton(BarUISetShapeEnum::DrawAttributeBar_Laser,
					BarUISetSvgEnum::DrawAttributeBar_Laser,
					BarUISetWordEnum::DrawAttributeBar_Laser,
					L"barLaser", IW(I18nKey.UI.Bar.DrawAttributes.LaserLabel));
				InitializePenTypeButton(BarUISetShapeEnum::DrawAttributeBar_Highlight1,
					BarUISetSvgEnum::DrawAttributeBar_Highlight1,
					BarUISetWordEnum::DrawAttributeBar_Highlight1,
					L"barHighlighter1", IW(I18nKey.UI.Bar.DrawAttributes.HighlighterLabel));
				InitializePenTypeButton(BarUISetShapeEnum::DrawAttributeBar_Brush1,
					BarUISetSvgEnum::DrawAttributeBar_Brush1,
					BarUISetWordEnum::DrawAttributeBar_Brush1,
					L"barBrush1", IW(I18nKey.UI.Bar.DrawAttributes.HardPenLabel));
				InitializePenTypeButton(BarUISetShapeEnum::DrawAttributeBar_SoftPen,
					BarUISetSvgEnum::DrawAttributeBar_SoftPen,
					BarUISetWordEnum::DrawAttributeBar_SoftPen,
					L"barBrush2", IW(I18nKey.UI.Bar.DrawAttributes.SoftPenLabel));
			}
		// 粗细调节区域
		{
			auto shape = make_shared<UiShapeClass>(0.0, 0.0,
				240.0, BarDrawAttributeThicknessHeight,
				4.0, 4.0, 1.0,
				nullopt,
				style.color(ThemeColorEnum::SurfaceFrame));
			shape->pct.Initialization(0.0);
			shape->framePct = UiPctClass(0.0);
			shape->frameLightPct = UiPctClass(0.0);
			shape->enable.Initialization(true);
			parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect] = shape;

			// 与几何选择窗口共用 1 DIP / 0.5 DIP / 第三光参数。
			auto divider = make_shared<UiShapeClass>(
				0.0, 0.0, BarUiDividerWidth, BarUiDividerWidth,
				BarUiDividerRadius, BarUiDividerRadius, 1.0,
				style.color(ThemeColorEnum::SurfaceFrame),
				style.color(ThemeColorEnum::SurfaceFrame));
			divider->pct.Initialization(0.0);
			divider->framePct = UiPctClass(0.0);
			divider->frameLightPct = UiPctClass(0.0);
			divider->frameRendering = UiFrameRenderingEnum::PointLight;
			divider->frameLightColor = UiFrameLightColorEnum::Frame;
			divider->framePrimaryLightEnabled = false;
			divider->frameCursorLightIntensityScale =
				BarUiDividerCursorLightIntensity;
			divider->enable.Initialization(true);
			parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_ThicknessDivider] = divider;

			auto extensionHit = make_shared<UiShapeClass>(
				0.0, 0.0, BarDrawAttributePenTypeExtensionWidth,
				BarDrawAttributePenTypeButtonHeight, 4.0, 4.0, 1.0,
				style.color(ThemeColorEnum::PressedFill), nullopt);
			extensionHit->pct.Initialization(0.0);
			extensionHit->enable.Initialization(true);
			parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit] = extensionHit;

			auto extensionDivider = make_shared<UiShapeClass>(
				0.0, 0.0, BarUiDividerWidth, 20.0,
				BarUiDividerRadius, BarUiDividerRadius, 1.0,
				style.color(ThemeColorEnum::Accent),
				style.color(ThemeColorEnum::Accent));
			extensionDivider->pct.Initialization(0.0);
			extensionDivider->framePct = UiPctClass(0.0);
			extensionDivider->frameLightPct = UiPctClass(0.0);
			extensionDivider->frameRendering = UiFrameRenderingEnum::PointLight;
			extensionDivider->frameLightColor = UiFrameLightColorEnum::Frame;
			extensionDivider->framePrimaryLightEnabled = false;
			extensionDivider->frameCursorLightIntensityScale =
				BarUiDividerCursorLightIntensity;
			extensionDivider->enable.Initialization(true);
			parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionDivider] = extensionDivider;

			auto word = make_shared<UiWordClass>(0.0, 0.0,
				90.0, 30.0, L"", 13.0,
				style.color(ThemeColorEnum::TextPrimary));
			word->enable.Initialization(true);
			parts.words[BarUISetWordEnum::DrawAttributeBar_ThicknessDisplay] = word;

			auto InitializeThicknessButton = [&](BarUISetShapeEnum shapeType)
				{
					auto button = make_shared<UiShapeClass>(
						0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0,
						style.color(ThemeColorEnum::PressedFill),
						style.color(ThemeColorEnum::TextPrimary));
					button->pct.Initialization(0.0);
					button->framePct = UiPctClass(0.0);
					button->frameLightPct = UiPctClass(0.0);
					button->frameRendering =
						UiFrameRenderingEnum::PointLight;
					button->framePrimaryLightEnabled = false;
					button->frameCursorLightIntensityScale =
						ButtonCursorLightIntensity;
					button->frameLightCursorLightIntensityScale =
						ButtonLightCursorLightIntensity;
					button->enable.Initialization(true);
					parts.shapes[shapeType] = button;
				};
			InitializeThicknessButton(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessFine);
			InitializeThicknessButton(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessMedium);
			InitializeThicknessButton(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse);
			InitializeThicknessButton(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust);
			auto InitializeThicknessSliderShape =
				[&](BarUISetShapeEnum shapeType)
				{
					auto sliderShape =
						make_shared<UiShapeClass>(
							0.0, 0.0, 1.0, 1.0,
							nullopt, nullopt, nullopt,
							nullopt, nullopt);
					sliderShape->pct.Initialization(0.0);
					sliderShape->enable.Initialization(true);
					parts.shapes[shapeType] =
						sliderShape;
				};
			InitializeThicknessSliderShape(
				BarUISetShapeEnum::
					DrawAttributeBar_ThicknessSliderHit);
			InitializeThicknessSliderShape(
				BarUISetShapeEnum::
					DrawAttributeBar_ThicknessSliderThumb);
			auto thicknessPreviewCircle =
				make_shared<UiShapeClass>(
					0.0, 0.0, 1.0, 1.0,
					0.5, 0.5, nullopt,
					RGB(255, 255, 255), nullopt);
			thicknessPreviewCircle->pct.Initialization(0.0);
			thicknessPreviewCircle->enable.Initialization(true);
			parts.shapes[
				BarUISetShapeEnum::
					DrawAttributeBar_ThicknessPreviewPopupCircle] =
				thicknessPreviewCircle;
			auto adjustSvg = make_shared<UiSVGClass>(
				0.0, 0.0,
				style.color(ThemeColorEnum::IconPrimary), nullopt);
			adjustSvg->InitializationFromResource(
				L"UI", L"barThicknessAdjust");
			adjustSvg->SetWH(18.0, 18.0);
			adjustSvg->pct.Initialization(0.0);
			adjustSvg->enable.Initialization(true);
			parts.svgs[
				BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust] =
				adjustSvg;

			const BarUISetWordEnum numberWords[] =
			{
				BarUISetWordEnum::DrawAttributeBar_ThicknessFineNumber,
				BarUISetWordEnum::DrawAttributeBar_ThicknessMediumNumber,
				BarUISetWordEnum::DrawAttributeBar_ThicknessCoarseNumber,
			};
			for (auto wordType : numberWords)
			{
				auto numberWord = make_shared<UiWordClass>(
					0.0, 0.0, 30.0, 30.0, L"", 10.0,
					style.color(ThemeColorEnum::TextPrimary));
				numberWord->pct.Initialization(0.0);
				numberWord->enable.Initialization(true);
				parts.words[wordType] = numberWord;
			}

			auto InitializeTooltipSurface =
				[&](BarUISetShapeEnum shapeType, double width, double height)
				{
					auto surface = make_shared<UiShapeClass>(
						0.0, 0.0, width, height, 4.0, 4.0, 1.0,
						style.color(ThemeColorEnum::Surface),
						style.color(ThemeColorEnum::SurfaceFrame));
					surface->pct.Initialization(0.0);
					surface->framePct = UiPctClass(0.0);
					surface->frameLightPct = UiPctClass(0.0);
					surface->frameRendering =
						UiFrameRenderingEnum::PointLight;
					surface->frameLightColor =
						UiFrameLightColorEnum::Frame;
					surface->framePrimaryLightEnabled = false;
					surface->frameCursorLightIntensityScale =
						ButtonCursorLightIntensity;
					surface->enable.Initialization(true);
					parts.shapes[shapeType] = surface;
				};
			auto InitializeTooltipHit =
				[&](BarUISetShapeEnum shapeType, double size)
				{
					auto hit = make_shared<UiShapeClass>(
						0.0, 0.0, size, size, nullopt, nullopt,
						nullopt, nullopt, nullopt);
					hit->pct.Initialization(0.0);
					hit->enable.Initialization(true);
					parts.shapes[shapeType] = hit;
				};
			auto InitializeTooltipCloseButton =
				[&](BarUISetShapeEnum shapeType)
				{
					auto button = make_shared<UiShapeClass>(
						0.0, 0.0,
						BarThicknessTooltipCloseButtonSize,
						BarThicknessTooltipCloseButtonSize,
						4.0, 4.0, nullopt,
						style.color(
							ThemeColorEnum::PressedFill),
						nullopt);
					button->pct.Initialization(0.0);
					button->enable.Initialization(true);
					parts.shapes[shapeType] = button;
				};

			InitializeTooltipHit(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationInfoHit,
				14.0);
			InitializeTooltipSurface(
				BarUISetShapeEnum::
					DrawAttributeBar_ThicknessPreviewPopupSurface,
				1.0, 1.0);
			InitializeTooltipSurface(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowBadge,
				24.0, 24.0);
			InitializeTooltipHit(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoHit,
				14.0);
			InitializeTooltipSurface(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopup,
				1.0, 1.0);
			InitializeTooltipCloseButton(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopupCloseHit);
			InitializeTooltipSurface(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopup,
				1.0, 1.0);
			InitializeTooltipCloseButton(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopupCloseHit);
			InitializeTooltipSurface(
				BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu,
				BarDrawAttributePenTypeButtonWidth,
				BarDrawAttributePenTypeMenuHeight);
			InitializeTooltipHit(
				BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine,
				BarDrawAttributePenTypeButtonWidth
				- BarDrawAttributePenTypeMenuPadding * 2.0);
			InitializeTooltipHit(
				BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuAnnotationLine,
				BarDrawAttributePenTypeButtonWidth
				- BarDrawAttributePenTypeMenuPadding * 2.0);

			// 菜单行复用普通按钮的 PressedFill 视觉，禁用行只保留阻挡命中。
			for (auto rowType : {
				BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine,
				BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuAnnotationLine })
			{
				auto row = parts.shapes[rowType];
				row->fill = UiColorClass(
					style.color(ThemeColorEnum::PressedFill));
				row->rw = UiValueClass(4.0);
				row->rh = UiValueClass(4.0);
				row->ft = UiValueClass(1.0);
				row->pct.Initialization(0.0);
			}

			auto menuFreeWord = make_shared<UiWordClass>(
				0.0, 0.0, 80.0, BarDrawAttributePenTypeMenuRowHeight,
				IW(I18nKey.UI.Bar.DrawAttributes.FreeLineLabel), 12.0,
				style.color(ThemeColorEnum::TextPrimary));
			menuFreeWord->pct.Initialization(0.0);
			menuFreeWord->enable.Initialization(true);
			parts.words[
				BarUISetWordEnum::DrawAttributeBar_PenTypeMenuFreeLine] = menuFreeWord;

			auto extensionArrow = make_shared<UiSVGClass>(
				0.0, 0.0, style.color(ThemeColorEnum::Accent), nullopt);
			extensionArrow->InitializationFromResource(L"UI", L"barThicknessAdjust");
			extensionArrow->SetWH(18.0, 18.0);
			extensionArrow->pct.Initialization(0.0);
			extensionArrow->enable.Initialization(true);
			parts.svgs[
				BarUISetSvgEnum::DrawAttributeBar_PenTypeExtensionArrow] = extensionArrow;

			auto menuCheck = make_shared<UiSVGClass>(
				0.0, 0.0, style.color(ThemeColorEnum::Accent), nullopt);
			menuCheck->InitializationFromResource(
				L"UI", L"fluentCheckmark12Filled");
			// SVG 外层为 128px；控件按 12x12 viewBox 的 optical size 显式布局。
			menuCheck->SetWH(
				BarDrawAttributePenTypeMenuCheckSize,
				BarDrawAttributePenTypeMenuCheckSize);
			menuCheck->pct.Initialization(0.0);
			menuCheck->enable.Initialization(true);
			parts.svgs[
				BarUISetSvgEnum::DrawAttributeBar_PenTypeMenuCheck] = menuCheck;

				auto annotationLabel = make_shared<UiWordClass>(
					0.0, 0.0, 80.0, 24.0,
					IW(I18nKey.UI.Bar.DrawAttributes.AnnotationLineLabel), 13.0,
					RGB(200, 200, 200));
				annotationLabel->pct.Initialization(0.0);
				annotationLabel->enable.Initialization(true);
				parts.words[
					BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationLabel] =
					annotationLabel;

				auto holdLockLabel = make_shared<UiWordClass>(
					0.0, 0.0, 120.0, 24.0,
					IW(I18nKey.UI.Bar.DrawAttributes.HoldThicknessLabel), 13.0,
					RGB(200, 200, 200));
				holdLockLabel->pct.Initialization(0.0);
				holdLockLabel->enable.Initialization(true);
				parts.words[
					BarUISetWordEnum::DrawAttributeBar_ThicknessHoldLockLabel] =
					holdLockLabel;

				auto thicknessPreviewNumber = make_shared<UiWordClass>(
					0.0, 0.0, 30.0, 20.0, L"0",
					BarThicknessPreviewNumberFontSize,
					style.color(ThemeColorEnum::TextPrimary));
				thicknessPreviewNumber->pct.Initialization(0.0);
				thicknessPreviewNumber->enable.Initialization(true);
				parts.words[
					BarUISetWordEnum::
						DrawAttributeBar_ThicknessPreviewPopupNumber] =
					thicknessPreviewNumber;

				COLORREF popupBodyColor = MixUiColor(
					style.color(ThemeColorEnum::TextPrimary),
					style.color(ThemeColorEnum::Surface), 0.45);
			auto InitializeTooltipWord =
				[&](BarUISetWordEnum wordType, const wstring& text,
					double size, COLORREF color)
				{
					auto word = make_shared<UiWordClass>(
						0.0, 0.0, 1.0, 1.0, text, size, color);
					word->pct.Initialization(0.0);
					word->enable.Initialization(true);
					parts.words[wordType] = word;
				};
			InitializeTooltipWord(
				BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationPopupText,
				IW(I18nKey.UI.Bar.DrawAttributes.AnnotationUnavailableTitle),
				BarThicknessTooltipTitleFontSize,
				style.color(ThemeColorEnum::TextPrimary));
			InitializeTooltipWord(
				BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationPopupBody,
				IW(I18nKey.UI.Bar.DrawAttributes.AnnotationDescription),
				BarThicknessTooltipBodyFontSize, popupBodyColor);
			InitializeTooltipWord(
				BarUISetWordEnum::DrawAttributeBar_ThicknessOverflowPopupText,
				IW(I18nKey.UI.Bar.DrawAttributes.ThicknessOverflowTitle),
				BarThicknessTooltipTitleFontSize,
				style.color(ThemeColorEnum::TextPrimary));
			InitializeTooltipWord(
				BarUISetWordEnum::DrawAttributeBar_ThicknessOverflowPopupBody,
				IW(I18nKey.UI.Bar.DrawAttributes.ThicknessOverflowBody),
				BarThicknessTooltipBodyFontSize, popupBodyColor);

			auto InitializeTooltipSvg =
				[&](BarUISetSvgEnum svgType, const wchar_t* resourceName,
					COLORREF color, double size)
				{
					auto svg = make_shared<UiSVGClass>(
						0.0, 0.0, color, nullopt);
					svg->InitializationFromResource(L"UI", resourceName);
					svg->SetWH(size, size);
					svg->pct.Initialization(0.0);
					svg->enable.Initialization(true);
					parts.svgs[svgType] = svg;
				};
			InitializeTooltipSvg(
				BarUISetSvgEnum::DrawAttributeBar_ThicknessAnnotationInfo,
				L"barQuestion", style.dark ? RGB(200, 200, 200)
					: style.color(ThemeColorEnum::IconPrimary), 14.0);
			InitializeTooltipSvg(
				BarUISetSvgEnum::DrawAttributeBar_ThicknessOverflowInfo,
				L"barInfo", style.color(ThemeColorEnum::IconPrimary), 14.0);
			InitializeTooltipSvg(
				BarUISetSvgEnum::DrawAttributeBar_ThicknessAnnotationPopupClose,
				L"barCloseSmall",
				style.color(ThemeColorEnum::TextPrimary), 14.0);
			InitializeTooltipSvg(
				BarUISetSvgEnum::DrawAttributeBar_ThicknessOverflowPopupClose,
				L"barCloseSmall",
				style.color(ThemeColorEnum::TextPrimary), 14.0);
		}
	}

	void SubmitDrawAttributeTargets(DrawAttributeParts parts, const DrawAttributeFeedback& feedback,
		const DrawAttributeTargetStyle& style, const DrawAttributeLayout& geometry,
		const DrawAttributeTargets& in, std::array<UiValueClass, 3>& extensionProgress,
		const std::function<bool()>& customPressed)
	{
		const double drawAttributeLayoutScale = geometry.scale;
		// 字号取整目标只取展开态倍率：收起端紧凑倍率不参与取整，开合全程文字与面板等比。
		// 后续用户展开倍率落地时与展开态几何同取该倍率。
		constexpr double drawAttributeFontTargetScale = 1.0;
		auto drawAttributeBar =
			parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		if (!in.open)
		{
			// 收起面板保持与展开面板相同宽高比，并居中藏在绘制按钮下方。
			drawAttributeBar->x.SetTar(0.0);
			drawAttributeBar->y.SetTar(0.0);
			drawAttributeBar->w.SetTar(geometry.panel.w);
			drawAttributeBar->h.SetTar(geometry.panel.h);

			drawAttributeBar->pct.SetTar(0.0);
			drawAttributeBar->framePct.value().SetTar(0.0);
		}
		else
		{
			drawAttributeBar->w.SetTar(geometry.panel.w);
			drawAttributeBar->h.SetTar(geometry.panel.h);

			// 面板以绘制按钮为中心；非居中底栏时不越过主按钮外侧边（相对主按钮中心按目标布局计算，避免随动画抖动）。
			drawAttributeBar->x.SetTar(geometry.panel.x);
				drawAttributeBar->y.SetTar(geometry.panel.y);

				drawAttributeBar->pct.SetTar(
				in.surfaceOpacity.value_or(BarDrawAttributeSurfaceOpacity));
			drawAttributeBar->framePct.value().SetTar(0.18);
		}
		drawAttributeBar->rw.value().SetTar(8.0 * drawAttributeLayoutScale);
		drawAttributeBar->rh.value().SetTar(8.0 * drawAttributeLayoutScale);
		drawAttributeBar->ft.value().SetTar(drawAttributeLayoutScale);
		drawAttributeBar->fill.value().SetTar(style.color(ThemeColorEnum::Surface));
		drawAttributeBar->frame.value().SetTar(style.color(ThemeColorEnum::SurfaceFrame));

		// Color 区域
		{
			// 上下布局直接提交最终坐标，避免同一帧多次 SetTar 重启动画。
			auto PositionSwatch = [&](UiShapeClass& swatch, size_t id)
				{
					const auto slot = geometry.colorSlots[id];
					swatch.x.SetTar(slot.x * drawAttributeLayoutScale);
					swatch.y.SetTar(slot.y * drawAttributeLayoutScale);
				};
				for (size_t i = 0; i < geometry.colorSlots.size() - 1; ++i)
			{
				const auto swatchKey = static_cast<BarUISetShapeEnum>(
					static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + i);
				const auto checkKey = static_cast<BarUISetSvgEnum>(
					static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ColorSelect1) + i);
				const auto& swatch = parts.shapes[swatchKey];
				PositionSwatch(*swatch, i);
				swatch->pct.SetTar(in.open ? 1.0 : 0.0);
				const bool selected = in.open && Inkeys::Color::CompereColorRef(
					in.penColor, swatch->fill.value().tar);
				parts.svgs[checkKey]->pct.SetTar(selected ? 1.0 : 0.0);
			}
			// Color 12：圆盘始终存在，色芯和右下角绿勾只在自定义色模式中淡入。
			{
				auto customSwatch = parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12];
				auto customInner = parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Inner];
				auto customWheel = parts.pngs[
					BarUISetPngEnum::DrawAttributeBar_ColorSelect12Wheel];
				auto customCheck = parts.svgs[
					BarUISetSvgEnum::DrawAttributeBar_ColorSelect12Check];
				COLORREF currentColor = in.penColor & 0x00FFFFFF;
				bool customSelected = !IsBarPresetColor(currentColor);
				bool customIsPressed = customPressed()
					&& in.open;

				PositionSwatch(*customSwatch, geometry.colorSlots.size() - 1);
				if (!in.open)
				{
					customSwatch->pct.SetTar(0.0);
					customWheel->pct.SetTar(0.0);
					customInner->pct.SetTar(0.0);
					customCheck->pct.SetTar(0.0);
				}
				else
				{
					customSwatch->pct.SetTar(1.0);
					customWheel->pct.SetTar(1.0);
					customInner->pct.SetTar(customSelected ? 1.0 : 0.0,
						in.duration);
					customCheck->pct.SetTar(customSelected ? 1.0 : 0.0,
						in.duration);
				}
				double customScale = drawAttributeLayoutScale;
				// 色盘铺满入口，随后绘制的 1 DIP 外框覆盖其边缘，避免出现内圈空隙。
				customWheel->x.SetTar(0.0);
				customWheel->y.SetTar(0.0);
				// 色芯尺寸改为 20×20 后，(30-20)/2=5 保持居中。
				customInner->x.SetTar(5.0 * customScale);
				customInner->y.SetTar(5.0 * customScale);
				customCheck->x.SetTar(15.0 * customScale);
				customCheck->y.SetTar(15.0 * customScale);
				// 色芯只动画透明度，拖动色板时纯色必须即时跟手。
				customInner->fill->SetDirect(currentColor);
				customInner->frame->SetTar(
					style.color(ThemeColorEnum::SwatchFrame), in.duration);
				customInner->framePct->SetTar(customSelected
					&& in.open ? BarColorSwatchFrameOpacity : 0.0);
				customSwatch->framePct->SetTar(
					in.open ? BarColorSwatchFrameOpacity : 0.0);
				if (customSwatch->frameLightPct.has_value())
					customSwatch->frameLightPct->SetTar(
						in.open
							? (customIsPressed
								? ButtonPressedLightOpacity : 1.0)
							: 0.0);
				if (customSwatch->frame.has_value())
					customSwatch->frame->SetTar(
						style.color(ThemeColorEnum::SwatchFrame), in.duration);
			}

		}
		// 画笔样式区域
		{
			auto SetDrawAttributeSvgColor = [&](BarUISetSvgEnum type, COLORREF color)
				{
					auto& svgColor = parts.svgs[type]->color1.value();
					// 属性栏隐藏时预先完成设色，再次展开不会出现黑色到主题色的过程。
					if (in.first || !in.open) svgColor.SetDirect(color);
					else svgColor.SetTar(color);
				};
			struct PenTypeButtonLayout
			{
				BarUISetShapeEnum shape;
				BarUISetSvgEnum svg;
				BarUISetWordEnum word;
				bool enabled;
				bool selected;
				bool pressed;
				IdtAtomic<ButtonHoverStageEnum>* hoverStage;
				UiValueClass* pressScale;
			};
			const PenTypeButtonLayout penTypeButtons[] =
			{
				{ BarUISetShapeEnum::DrawAttributeBar_Brush2,
					BarUISetSvgEnum::DrawAttributeBar_Brush2,
					BarUISetWordEnum::DrawAttributeBar_Brush2,
					false, false, false, nullptr, nullptr },
				{ BarUISetShapeEnum::DrawAttributeBar_Laser,
					BarUISetSvgEnum::DrawAttributeBar_Laser,
					BarUISetWordEnum::DrawAttributeBar_Laser,
					true, in.laser,
					feedback[DrawAttributeControlId::Laser].Pressed(),
					feedback[DrawAttributeControlId::Laser].hover,
					feedback[DrawAttributeControlId::Laser].scale },
				{ BarUISetShapeEnum::DrawAttributeBar_Highlight1,
					BarUISetSvgEnum::DrawAttributeBar_Highlight1,
					BarUISetWordEnum::DrawAttributeBar_Highlight1,
					true,
					!in.laser && in.pen == PenModeSelectEnum::IdtPenHighlighter1,
					feedback[DrawAttributeControlId::Highlight].Pressed(),
					feedback[DrawAttributeControlId::Highlight].hover, feedback[DrawAttributeControlId::Highlight].scale },
				{ BarUISetShapeEnum::DrawAttributeBar_Brush1,
					BarUISetSvgEnum::DrawAttributeBar_Brush1,
					BarUISetWordEnum::DrawAttributeBar_Brush1,
					true,
					!in.laser && in.pen == PenModeSelectEnum::IdtPenHardPen,
					feedback[DrawAttributeControlId::Brush].Pressed(),
					feedback[DrawAttributeControlId::Brush].hover, feedback[DrawAttributeControlId::Brush].scale },
				{ BarUISetShapeEnum::DrawAttributeBar_SoftPen,
					BarUISetSvgEnum::DrawAttributeBar_SoftPen,
					BarUISetWordEnum::DrawAttributeBar_SoftPen,
					true,
					!in.laser && in.pen == PenModeSelectEnum::IdtPenSoftPen,
					feedback[DrawAttributeControlId::SoftPen].Pressed(),
					feedback[DrawAttributeControlId::SoftPen].hover, feedback[DrawAttributeControlId::SoftPen].scale },
			};
			for (size_t i = 0; i < geometry.penY.size(); ++i)
			{
				const auto& button = penTypeButtons[i];
				auto shape = parts.shapes[button.shape];
				auto svg = parts.svgs[button.svg];
				auto word = parts.words[button.word];
				double layoutScale = drawAttributeLayoutScale;

				bool buttonShowsExtension = in.penTypeExtension
					&& button.selected
					&& !in.laser
					&& PenModeSupportsAnnotationLine(
						in.pen);
				shape->x.SetTar(BarDrawAttributePenTypeLeft * layoutScale);
				shape->y.SetTar(geometry.penY[i] * layoutScale);
				shape->w.SetTar(BarDrawAttributePenTypeButtonWidth * layoutScale);
				shape->h.SetTar(BarDrawAttributePenTypeButtonHeight * layoutScale);
				shape->rw.value().SetTar(4.0 * layoutScale);
				shape->rh.value().SetTar(4.0 * layoutScale);
				shape->ft.value().SetTar(layoutScale);
				svg->x.SetTar(6.0 * layoutScale);
				svg->y.SetTar(0.0);
				svg->SetWH(18.0 * layoutScale, 18.0 * layoutScale);
				word->x.SetTar(30.0 * layoutScale);
				word->y.SetTar(0.0);
				word->w.SetTar((buttonShowsExtension
					? BarDrawAttributePenTypeExtensionDividerX - 35.0
					: BarDrawAttributePenTypeButtonWidth - 35.0)
					* layoutScale);
				word->h.SetTar(BarDrawAttributePenTypeButtonHeight * layoutScale);
				word->size.SetTar(12.0 * layoutScale);
				word->fontTargetSize = 12.0 * drawAttributeFontTargetScale;
				// 浅色禁用态从正文向表面混合，深色保留原中性灰。
				const COLORREF contentColor=button.enabled
					?style.color(button.selected?ThemeColorEnum::Accent:ThemeColorEnum::TextPrimary)
					:(style.dark?RGB(200,200,200)
						:static_cast<COLORREF>(ThemeMaterial::MixColor(
							style.color(ThemeColorEnum::TextPrimary),
							style.color(ThemeColorEnum::Surface),0.45)));
				Inkeys::UI::UI3::RetargetFixedButtonVisual(style.penRowDark.value_or(style.dark), {*shape,svg.get(),word.get(),
					button.pressScale,button.hoverStage},in.open,
					button.enabled,button.selected,button.pressed,UiDefaultOperationDur,contentColor);
				SetDrawAttributeSvgColor(button.svg,button.enabled
					?style.color(button.selected?ThemeColorEnum::Accent:ThemeColorEnum::IconPrimary)
					:contentColor);

		}

			bool extensionVisible = in.penTypeExtension && in.open && !in.fold
			&& !in.laser
			&& PenModeSupportsAnnotationLine(in.pen);
		auto selectedExtensionSlot = ResolveBarPenTypeExtensionSlot(
			ResolveBarThicknessPreviewVisualKind(
				in.pen, false));
		for (size_t slot = 0;
			slot < extensionProgress.size(); ++slot)
		{
			double target = extensionVisible && selectedExtensionSlot
				&& slot == static_cast<size_t>(*selectedExtensionSlot)
				? 1.0 : 0.0;
			if (in.first)
				extensionProgress[slot]
					.SetDirect(target);
			else extensionProgress[slot]
				.SetTar(target, in.duration);
		}
		auto extensionHit = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit];
			Inkeys::UI::UI3::RetargetFixedButtonVisual(style.dark,
				{*extensionHit, nullptr, nullptr, feedback[DrawAttributeControlId::PenTypeExtension].scale,
					feedback[DrawAttributeControlId::PenTypeExtension].hover},
				extensionVisible, true, false, feedback[DrawAttributeControlId::PenTypeExtension].Pressed(),
				UiDefaultOperationDur);

			auto extensionArrow = parts.svgs[
				BarUISetSvgEnum::DrawAttributeBar_PenTypeExtensionArrow];
			bool arrowOpenBelow = in.menuBelow;
				double extensionCollapsedAngle = arrowOpenBelow ? 180.0 : 0.0;
			double extensionTargetAngle =
				in.menuOpen
					? 180.0 - extensionCollapsedAngle
					: extensionCollapsedAngle;
			if (in.first)
				extensionArrow->angle.SetDirect(extensionTargetAngle);
			else extensionArrow->angle.SetTar(
				extensionTargetAngle, in.duration);
		}
		// 粗细调节区域
		{
			double layoutScale = drawAttributeLayoutScale;
			const double thicknessY = geometry.thicknessY;
				const double thicknessDividerOffsetY = geometry.dividerOffsetY;
				const double thicknessControlOffsetY = geometry.thicknessControlOffsetY;
				auto thicknessRegion =
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect];
			thicknessRegion->x.SetTar(
				BarDrawAttributeGap * layoutScale);
			thicknessRegion->y.SetTar(thicknessY * layoutScale);
			thicknessRegion->w.SetTar(240.0 * layoutScale);
			thicknessRegion->h.SetTar(
				BarDrawAttributeThicknessHeight * layoutScale);
			thicknessRegion->rw.value().SetTar(4.0 * layoutScale);
			thicknessRegion->rh.value().SetTar(4.0 * layoutScale);
			thicknessRegion->ft.value().SetTar(layoutScale);
			// 旧外框只保留为布局/裁剪几何，不再绘制或参与第三光。
			thicknessRegion->pct.SetTar(0.0);
			thicknessRegion->framePct.value().SetTar(0.0);
			thicknessRegion->frameLightPct.value().SetTar(0.0);
			thicknessRegion->frame.value().SetTar(
				style.color(ThemeColorEnum::SurfaceFrame), in.duration);

			auto thicknessDivider = parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_ThicknessDivider];
			thicknessDivider->x.SetTar(BarDrawAttributeGap * layoutScale);
			thicknessDivider->y.SetTar(
				(thicknessY + thicknessDividerOffsetY) * layoutScale);
			thicknessDivider->w.SetTar(
				BarDrawAttributeThicknessDividerWidth * layoutScale);
			thicknessDivider->h.SetTar(BarUiDividerWidth * layoutScale);
			thicknessDivider->rw->SetTar(BarUiDividerRadius * layoutScale);
			thicknessDivider->rh->SetTar(BarUiDividerRadius * layoutScale);
			thicknessDivider->ft->SetTar(layoutScale);
			thicknessDivider->fill->SetTar(
				style.color(ThemeColorEnum::Divider));
			thicknessDivider->frame->SetTar(
				style.color(ThemeColorEnum::Divider));
			thicknessDivider->pct.SetTar(in.open ? 0.30 : 0.0);
			thicknessDivider->framePct->SetTar(0.0);
			thicknessDivider->frameLightPct->SetTar(
				in.open ? 1.0 : 0.0);

			auto thicknessDisplay =
				parts.words[BarUISetWordEnum::DrawAttributeBar_ThicknessDisplay];
			thicknessDisplay->x.SetTar(
				(BarDrawAttributeGap
					+ BarDrawAttributeThicknessContentInset)
				* layoutScale);
			thicknessDisplay->y.SetTar(
				(thicknessY + thicknessControlOffsetY) * layoutScale);
			thicknessDisplay->w.SetTar(90.0 * layoutScale);
			thicknessDisplay->h.SetTar(30.0 * layoutScale);
			thicknessDisplay->size.SetTar(13.0 * layoutScale);
			thicknessDisplay->fontTargetSize = 13.0 * drawAttributeFontTargetScale;
			thicknessDisplay->pct.SetTar(in.open ? 1.0 : 0.0);
			thicknessDisplay->color.SetTar(
				style.color(ThemeColorEnum::TextPrimary));

					const double thicknessControlOpacity = in.thicknessOpacity;
				const bool thicknessControlsExchangeDirect = in.thicknessExchange;
				const bool thicknessPresetMode = in.presets;
				// 预设身份由 Layout 统一判定；激光与普通笔使用各自的 canonical unit。
				auto ConfigureThicknessButton = [&](BarUISetShapeEnum shapeType,
					shared_ptr<UiWordClass> numberWord, double x, bool visible,
					bool selected, bool pressed,
					IdtAtomic<ButtonHoverStageEnum>& hoverStage,
					UiValueClass& pressScale)
					{
					auto shape = parts.shapes[shapeType];
					shape->x.SetTar(x * layoutScale);
					shape->y.SetTar(
						(thicknessY + thicknessControlOffsetY) * layoutScale);
					shape->w.SetTar(
						BarDrawAttributeThicknessControlHeight * layoutScale);
					shape->h.SetTar(
						BarDrawAttributeThicknessControlHeight * layoutScale);
					shape->rw.value().SetTar(4.0 * layoutScale);
					shape->rh.value().SetTar(4.0 * layoutScale);
					// 显式保留原边缘光颜色；选中底本来就与标准按钮一致。
					const COLORREF frameColor = selected
						? style.color(ThemeColorEnum::Accent)
						: style.color(style.dark
							? ThemeColorEnum::EdgeLight : ThemeColorEnum::IconPrimary);
					Inkeys::UI::UI3::RetargetFixedButtonVisual(style.dark,
						{*shape, nullptr, nullptr, &pressScale,
							thicknessControlsExchangeDirect ? nullptr : &hoverStage},
						visible, true, selected, pressed, UiDefaultOperationDur,
						std::nullopt, true, std::nullopt, frameColor);

					// 保持提示接管时只缩放标准反馈目标的透明度，不改变两阶段交换状态。
					if (thicknessControlsExchangeDirect)
					{
						shape->pct.SetDirect(shape->pct.tar * thicknessControlOpacity);
						shape->frameLightPct->SetDirect(shape->frameLightPct->tar * thicknessControlOpacity);
						if (numberWord) numberWord->pct.SetDirect(visible ? thicknessControlOpacity : 0.0);
					}
					else if (numberWord) numberWord->pct.SetTar(visible ? 1.0 : 0.0);

					if (numberWord)
					{
						numberWord->x.SetTar(x * layoutScale);
						numberWord->y.SetTar(
							(thicknessY + thicknessControlOffsetY) * layoutScale);
						numberWord->w.SetTar(
							BarDrawAttributeThicknessControlHeight * layoutScale);
						numberWord->h.SetTar(
							BarDrawAttributeThicknessControlHeight * layoutScale);
						numberWord->size.SetTar(10.0 * layoutScale);
						numberWord->fontTargetSize = 10.0 * drawAttributeFontTargetScale;
					}

				};

			const BarUISetShapeEnum presetShapes[] =
			{
				BarUISetShapeEnum::DrawAttributeBar_ThicknessFine,
				BarUISetShapeEnum::DrawAttributeBar_ThicknessMedium,
				BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse,
			};
			const BarUISetWordEnum presetWords[] =
			{
				BarUISetWordEnum::DrawAttributeBar_ThicknessFineNumber,
				BarUISetWordEnum::DrawAttributeBar_ThicknessMediumNumber,
				BarUISetWordEnum::DrawAttributeBar_ThicknessCoarseNumber,
			};
			IdtAtomic<ButtonHoverStageEnum>* presetHoverStages[] =
			{
				feedback[DrawAttributeControlId::ThicknessFine].hover,
				feedback[DrawAttributeControlId::ThicknessMedium].hover,
				feedback[DrawAttributeControlId::ThicknessCoarse].hover,
			};
			UiValueClass* presetPressScales[] =
			{
				feedback[DrawAttributeControlId::ThicknessFine].scale,
				feedback[DrawAttributeControlId::ThicknessMedium].scale,
				feedback[DrawAttributeControlId::ThicknessCoarse].scale,
			};
			for (size_t i = 0; i < 3; ++i)
				{
						auto numberWord = parts.words[presetWords[i]];
					wstring numberText = Inkeys::UI::Bar::Detail::FormatWidthDipNumber(
					in.presetDip[i]);
					numberWord->content.SetTar(numberText);
					ConfigureThicknessButton(presetShapes[i], numberWord,
						geometry.thicknessX[i],
						in.open && thicknessPresetMode,
						in.presetSelected[i], feedback.controls[static_cast<std::size_t>(DrawAttributeControlId::ThicknessFine) + i].Pressed(),
						*presetHoverStages[i], *presetPressScales[i]);
				}
				bool adjustVisible = in.open
					&& thicknessPresetMode && !in.laser;
			ConfigureThicknessButton(
				BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust, nullptr,
				geometry.thicknessX[3],
				adjustVisible,
				in.adjustSelected,
				feedback[DrawAttributeControlId::ThicknessAdjust].Pressed(),
				*feedback[DrawAttributeControlId::ThicknessAdjust].hover,
				*feedback[DrawAttributeControlId::ThicknessAdjust].scale);
			auto thicknessAdjustSvg =
				parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust];
			thicknessAdjustSvg->x.SetTar(0.0);
			thicknessAdjustSvg->y.SetTar(0.0);
			thicknessAdjustSvg->w.SetTar(18.0 * layoutScale);
			thicknessAdjustSvg->h.SetTar(18.0 * layoutScale);
			if (thicknessControlsExchangeDirect)
				thicknessAdjustSvg->pct.SetDirect(
					adjustVisible ? thicknessControlOpacity : 0.0);
			else thicknessAdjustSvg->pct.SetTar(
				adjustVisible ? 1.0 : 0.0);
			auto& thicknessAdjustColor =
				thicknessAdjustSvg->color1.value();
					// 三角按下仍保留选中态基色，按压反馈由背景和光影透明度表达。
					COLORREF thicknessAdjustTargetColor =
						in.adjustSelected
							? style.color(ThemeColorEnum::Accent)
							: style.color(ThemeColorEnum::IconPrimary);
			if (in.first || !in.open)
				thicknessAdjustColor.SetDirect(thicknessAdjustTargetColor);
			else thicknessAdjustColor.SetTar(thicknessAdjustTargetColor);
			}
	}

	void SubmitDrawAttributeMenuColors(DrawAttributeParts parts, const DrawAttributeTargetStyle& style, double duration)
	{
		parts.words[BarUISetWordEnum::DrawAttributeBar_PenTypeMenuFreeLine]->color.SetTar(
			style.color(ThemeColorEnum::TextPrimary), duration);
		parts.svgs[BarUISetSvgEnum::DrawAttributeBar_PenTypeMenuCheck]->color1.value().SetTar(
			style.color(ThemeColorEnum::Accent), duration);
		parts.svgs[BarUISetSvgEnum::DrawAttributeBar_ThicknessAnnotationInfo]->color1.value().SetTar(
			style.dark ? RGB(200, 200, 200) : style.color(ThemeColorEnum::IconPrimary), duration);
	}

	void SubmitDrawAttributeMenuRow(DrawAttributeParts parts, const DrawAttributeFeedback& feedback, bool dark, bool open)
	{
		auto freeLineRow = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine];
		// 选中仍只用原来的勾表示，不引入选中底色。
		Inkeys::UI::UI3::RetargetFixedButtonVisual(dark,
			{*freeLineRow, nullptr, nullptr, feedback[DrawAttributeControlId::PenTypeFreeLine].scale,
				feedback[DrawAttributeControlId::PenTypeFreeLine].hover},
			open, true, false,
			feedback[DrawAttributeControlId::PenTypeFreeLine].Pressed(), UiDefaultOperationDur);
		parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuAnnotationLine]
			->pct.SetTar(0.0);
	}

	void SubmitDrawAttributeSwatchTargets(DrawAttributeParts parts, const DrawAttributeFeedback& feedback,
		const DrawAttributeTargetStyle& style, bool open, double duration, const std::function<bool()>& customPressed)
	{
		const double drawAttributeLayoutScale = open ? 1.0 : BarDrawAttributeCompactScale;
		const auto CompactDrawAttributeSize = [](double size) { return size * BarDrawAttributeCompactScale; };
		// 颜色块在收起状态保留缩小后的相对排布，展开时同时恢复坐标和尺寸。
		for (int i = static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1);
			i <= static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect11); i++)
		{
			auto shape = parts.shapes[static_cast<BarUISetShapeEnum>(i)];
			double size = open ? 30.0 : CompactDrawAttributeSize(30.0);
			shape->w.SetTar(size);
			shape->h.SetTar(size);
			shape->rw.value().SetTar(4.0 * drawAttributeLayoutScale);
			shape->rh.value().SetTar(4.0 * drawAttributeLayoutScale);
			// 描边只在此提交最终缩放目标，避免选中态分支每帧重启动画。
			shape->ft.value().SetTar(drawAttributeLayoutScale);
			// 填充先显现，灰边只随同一批次淡入到 18%；边框色逐帧跟随主题，运行时换色不残留旧色。
			shape->framePct.value().SetTar(
				open ? BarColorSwatchFrameOpacity : 0.0);
			if (shape->frame.has_value())
				shape->frame->SetTar(style.color(ThemeColorEnum::SwatchFrame), duration);

			auto svg = parts.svgs[static_cast<BarUISetSvgEnum>(
				static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ColorSelect1)
				+ i - static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1))];
			double svgSize = open ? 15.0 : CompactDrawAttributeSize(15.0);
			svg->w.SetTar(svgSize);
			svg->h.SetTar(svgSize);
		}
		{
			double customScale = open
				? 1.0 : BarDrawAttributeCompactScale;
			auto customSwatch = parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_ColorSelect12];
			customSwatch->w.SetTar(30.0 * customScale);
			customSwatch->h.SetTar(30.0 * customScale);
			customSwatch->rw->SetTar(15.0 * customScale);
			customSwatch->rh->SetTar(15.0 * customScale);
			customSwatch->ft->SetTar(customScale);

			auto customInner = parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Inner];
			// 色芯为外面彩色圆盘的 2/3 大（30×30 → 20×20）。
			customInner->w.SetTar(20.0 * customScale);
			customInner->h.SetTar(20.0 * customScale);
			customInner->rw->SetTar(10.0 * customScale);
			customInner->rh->SetTar(10.0 * customScale);
			customInner->ft->SetTar(customScale);

			auto customWheel = parts.pngs[
				BarUISetPngEnum::DrawAttributeBar_ColorSelect12Wheel];
			customWheel->w.SetTar(30.0 * customScale);
			customWheel->h.SetTar(30.0 * customScale);
			auto customCheck = parts.svgs[
				BarUISetSvgEnum::DrawAttributeBar_ColorSelect12Check];
			customCheck->w.SetTar(15.0 * customScale);
			customCheck->h.SetTar(15.0 * customScale);
		}

		// 内容色与选中勾不交给 Retarget，反馈层独立接收标准按压/悬停状态。
		for (size_t i = 0; i < feedback.swatches.size(); ++i)
		{
			auto feedbackShape = parts.shapes[static_cast<BarUISetShapeEnum>(
				static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1Feedback) + i)];
			auto& visual = feedback.swatches[i];
			Inkeys::UI::UI3::RetargetFixedButtonVisual(style.dark,
				{*feedbackShape, nullptr, nullptr, visual.scale, visual.hover},
				open, true, false, visual.Pressed(), UiDefaultOperationDur);
		}
		Inkeys::UI::UI3::RetargetFixedButtonVisual(style.dark,
			{*parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Feedback], nullptr, nullptr,
				feedback[DrawAttributeControlId::ColorPickerEntry].scale, feedback[DrawAttributeControlId::ColorPickerEntry].hover},
			open, true, false, customPressed(), UiDefaultOperationDur);
	}

	void SyncDrawAttributeTargets(DrawAttributeParts parts, const DrawAttributeTiming& timing, const DrawAttributeTargetStyle& style)
	{
		const auto drawAttributeBar = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		const double operationDur = timing.duration;
		const auto& syncedValueCurve = timing.valueCurve;
		const auto& syncedPctCurve = timing.pctCurve;
		const UiCurveSpecClass drawAttributeKeyframeValueCurve{UiCurveEnum::EaseInCubic,
			UiCurveEnum::EaseOutBack, timing.phase, timing.continuePhase};
		const UiCurveSpecClass drawAttributeKeyframePctCurve{UiCurveEnum::EaseOutSine,
			UiCurveEnum::EaseOutSine, timing.phase, timing.continuePhase};
		const auto CompactDrawAttributeSize = [](double size) { return size * BarDrawAttributeCompactScale; };
		const auto CompactDrawAttributeX = CompactDrawAttributeSize;
		const auto CompactDrawAttributeY = CompactDrawAttributeSize;
		const auto SyncValueDuration = [&](UiValueClass& value)
		{
			Inkeys::UI::Bar::SyncValueDuration(value, operationDur, timing.syncValues, syncedValueCurve);
		};
		const auto SyncPctDuration = [&](UiPctClass& pct)
		{
			Inkeys::UI::Bar::SyncPctDuration(pct, operationDur, syncedPctCurve);
		};
		// 展开、收起时，属性栏及全部内部控件共用同一个完成时刻。
		for (int i = static_cast<int>(BarUISetShapeEnum::DrawAttributeBar);
			i <= static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust); i++)
		{
			auto obj = parts.shapes[static_cast<BarUISetShapeEnum>(i)];
			if (!obj) continue;
			SyncValueDuration(obj->x);
			SyncValueDuration(obj->y);
			SyncValueDuration(obj->w);
			SyncValueDuration(obj->h);
			if (obj->rw.has_value()) SyncValueDuration(obj->rw.value());
			if (obj->rh.has_value()) SyncValueDuration(obj->rh.value());
			if (obj->ft.has_value()) SyncValueDuration(obj->ft.value());
			SyncPctDuration(obj->pct);
			if (obj->framePct.has_value()) SyncPctDuration(obj->framePct.value());
			if (obj->frameLightPct.has_value()) SyncPctDuration(obj->frameLightPct.value());
		}
		for (int i = static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ColorSelect1);
			i <= static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust); i++)
		{
			auto obj = parts.svgs[static_cast<BarUISetSvgEnum>(i)];
			if (!obj) continue;
			SyncValueDuration(obj->x);
			SyncValueDuration(obj->y);
			SyncValueDuration(obj->w);
			SyncValueDuration(obj->h);
			SyncPctDuration(obj->pct);
		}
		{
			auto obj = parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Inner];
			SyncValueDuration(obj->x);
			SyncValueDuration(obj->y);
			SyncValueDuration(obj->w);
			SyncValueDuration(obj->h);
			SyncValueDuration(obj->rw.value());
			SyncValueDuration(obj->rh.value());
			SyncValueDuration(obj->ft.value());
			SyncPctDuration(obj->pct);
			SyncPctDuration(obj->framePct.value());
			auto png = parts.pngs[
				BarUISetPngEnum::DrawAttributeBar_ColorSelect12Wheel];
			SyncValueDuration(png->x);
			SyncValueDuration(png->y);
			SyncValueDuration(png->w);
			SyncValueDuration(png->h);
			SyncValueDuration(png->angle);
			SyncPctDuration(png->pct);
			auto svg = parts.svgs[
				BarUISetSvgEnum::DrawAttributeBar_ColorSelect12Check];
			SyncValueDuration(svg->x);
			SyncValueDuration(svg->y);
			SyncValueDuration(svg->w);
			SyncValueDuration(svg->h);
			SyncValueDuration(svg->angle);
			SyncPctDuration(svg->pct);
		}
		for (int i = static_cast<int>(BarUISetWordEnum::DrawAttributeBar_Brush1);
			i <= static_cast<int>(BarUISetWordEnum::DrawAttributeBar_ThicknessCoarseNumber); i++)
		{
			auto obj = parts.words[static_cast<BarUISetWordEnum>(i)];
			if (!obj) continue;
			SyncValueDuration(obj->x);
			SyncValueDuration(obj->y);
			SyncValueDuration(obj->w);
			SyncValueDuration(obj->h);
			SyncValueDuration(obj->size);
			SyncPctDuration(obj->pct);
		}

		if (timing.visibilityChanged)
		{
			// 每次展开或收起都从当前值重建，所有子控件共用本批次的同一结束时刻。
			for (int i = static_cast<int>(BarUISetShapeEnum::DrawAttributeBar);
				i <= static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust); i++)
			{
				auto obj = parts.shapes[static_cast<BarUISetShapeEnum>(i)];
				if (!obj) continue;
				obj->x.SetTar(obj->x.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur, nullopt, true, syncedValueCurve);
				if (obj->rw.has_value()) obj->rw.value().SetTar(obj->rw.value().tar, operationDur, nullopt, true, syncedValueCurve);
				if (obj->rh.has_value()) obj->rh.value().SetTar(obj->rh.value().tar, operationDur, nullopt, true, syncedValueCurve);
				if (obj->ft.has_value()) obj->ft.value().SetTar(obj->ft.value().tar, operationDur, nullopt, true, syncedValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, nullopt, true, syncedPctCurve);
				if (obj->framePct.has_value())
					obj->framePct.value().SetTar(obj->framePct.value().tar, operationDur, nullopt, true, syncedPctCurve);
				if (obj->frameLightPct.has_value())
					obj->frameLightPct.value().SetTar(obj->frameLightPct.value().tar, operationDur, nullopt, true, syncedPctCurve);
			}
			for (int i = static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ColorSelect1);
				i <= static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust); i++)
			{
				auto obj = parts.svgs[static_cast<BarUISetSvgEnum>(i)];
				if (!obj) continue;
				obj->x.SetTar(obj->x.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, nullopt, true, syncedPctCurve);
			}
			{
				auto obj = parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Inner];
				obj->x.SetTar(obj->x.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->rw->SetTar(obj->rw->tar, operationDur, nullopt, true, syncedValueCurve);
				obj->rh->SetTar(obj->rh->tar, operationDur, nullopt, true, syncedValueCurve);
				obj->ft->SetTar(obj->ft->tar, operationDur, nullopt, true, syncedValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, nullopt, true, syncedPctCurve);
				obj->framePct->SetTar(obj->framePct->tar, operationDur,
					nullopt, true, syncedPctCurve);
				auto png = parts.pngs[
					BarUISetPngEnum::DrawAttributeBar_ColorSelect12Wheel];
				png->x.SetTar(png->x.tar, operationDur, nullopt, true, syncedValueCurve);
				png->y.SetTar(png->y.tar, operationDur, nullopt, true, syncedValueCurve);
				png->w.SetTar(png->w.tar, operationDur, nullopt, true, syncedValueCurve);
				png->h.SetTar(png->h.tar, operationDur, nullopt, true, syncedValueCurve);
				png->angle.SetTar(png->angle.tar, operationDur, nullopt, true, syncedValueCurve);
				png->pct.SetTar(png->pct.tar, operationDur, nullopt, true, syncedPctCurve);
				auto svg = parts.svgs[
					BarUISetSvgEnum::DrawAttributeBar_ColorSelect12Check];
				svg->x.SetTar(svg->x.tar, operationDur, nullopt, true, syncedValueCurve);
				svg->y.SetTar(svg->y.tar, operationDur, nullopt, true, syncedValueCurve);
				svg->w.SetTar(svg->w.tar, operationDur, nullopt, true, syncedValueCurve);
				svg->h.SetTar(svg->h.tar, operationDur, nullopt, true, syncedValueCurve);
				svg->angle.SetTar(svg->angle.tar, operationDur, nullopt, true, syncedValueCurve);
				svg->pct.SetTar(svg->pct.tar, operationDur, nullopt, true, syncedPctCurve);
			}
			for (int i = static_cast<int>(BarUISetWordEnum::DrawAttributeBar_Brush1);
				i <= static_cast<int>(BarUISetWordEnum::DrawAttributeBar_ThicknessCoarseNumber); i++)
			{
				auto obj = parts.words[static_cast<BarUISetWordEnum>(i)];
				if (!obj) continue;
				obj->x.SetTar(obj->x.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->size.SetTar(obj->size.tar, operationDur, nullopt, true, syncedValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, nullopt, true, syncedPctCurve);
			}
		}

		if (timing.sideChanged)
		{
			// 所有隐藏几何都约束在 60×30 面板中心，不读取仍在动画中的 val。
			drawAttributeBar->x.SetTar(
				drawAttributeBar->x.tar, operationDur, 0.0, true, drawAttributeKeyframeValueCurve);
			drawAttributeBar->y.SetTar(
				drawAttributeBar->y.tar, operationDur, 0.0, true, drawAttributeKeyframeValueCurve);
			drawAttributeBar->w.SetTar(
				drawAttributeBar->w.tar, operationDur, BarDrawAttributeCompactWidth, true,
				drawAttributeKeyframeValueCurve);
			drawAttributeBar->h.SetTar(
				drawAttributeBar->h.tar, operationDur, BarDrawAttributeCompactHeight, true,
				drawAttributeKeyframeValueCurve);
			drawAttributeBar->rw.value().SetTar(
				drawAttributeBar->rw.value().tar, operationDur,
				CompactDrawAttributeSize(drawAttributeBar->rw.value().tar),
				true, drawAttributeKeyframeValueCurve);
			drawAttributeBar->rh.value().SetTar(
				drawAttributeBar->rh.value().tar, operationDur,
				CompactDrawAttributeSize(drawAttributeBar->rh.value().tar),
				true, drawAttributeKeyframeValueCurve);
			drawAttributeBar->ft.value().SetTar(
				drawAttributeBar->ft.value().tar, operationDur,
				CompactDrawAttributeSize(drawAttributeBar->ft.value().tar),
				true, drawAttributeKeyframeValueCurve);
			drawAttributeBar->pct.SetTar(
				drawAttributeBar->pct.tar, operationDur, 0.0, true, drawAttributeKeyframePctCurve);
			drawAttributeBar->framePct.value().SetTar(
				drawAttributeBar->framePct.value().tar, operationDur, 0.0, true,
				drawAttributeKeyframePctCurve);

			for (int i = static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1);
				i <= static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust); i++)
			{
				auto obj = parts.shapes[static_cast<BarUISetShapeEnum>(i)];
				if (!obj) continue;
				double middleW = max(1.0, CompactDrawAttributeSize(obj->w.tar));
				double middleH = max(1.0, CompactDrawAttributeSize(obj->h.tar));
				// 根面板负责对齐绘制按钮；子控件保留完整布局的等比微缩坐标。
				double middleX = CompactDrawAttributeX(obj->x.tar);
				double middleY = CompactDrawAttributeY(obj->y.tar);
				obj->x.SetTar(obj->x.tar, operationDur, middleX, true, drawAttributeKeyframeValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur, middleY, true, drawAttributeKeyframeValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur, middleW, true, drawAttributeKeyframeValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur, middleH, true, drawAttributeKeyframeValueCurve);
				if (obj->rw.has_value())
					obj->rw.value().SetTar(obj->rw.value().tar, operationDur,
						CompactDrawAttributeSize(obj->rw.value().tar), true,
						drawAttributeKeyframeValueCurve);
				if (obj->rh.has_value())
					obj->rh.value().SetTar(obj->rh.value().tar, operationDur,
						CompactDrawAttributeSize(obj->rh.value().tar), true,
						drawAttributeKeyframeValueCurve);
				if (obj->ft.has_value())
					obj->ft.value().SetTar(obj->ft.value().tar, operationDur,
						CompactDrawAttributeSize(obj->ft.value().tar), true,
						drawAttributeKeyframeValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, 0.0, true, drawAttributeKeyframePctCurve);
				if (obj->framePct.has_value())
					obj->framePct.value().SetTar(obj->framePct.value().tar, operationDur, 0.0, true,
						drawAttributeKeyframePctCurve);
				if (obj->frameLightPct.has_value())
					obj->frameLightPct.value().SetTar(obj->frameLightPct.value().tar, operationDur, 0.0, true,
						drawAttributeKeyframePctCurve);
			}
			for (int i = static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ColorSelect1);
				i <= static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust); i++)
			{
				auto obj = parts.svgs[static_cast<BarUISetSvgEnum>(i)];
				if (!obj) continue;
				obj->x.SetTar(obj->x.tar, operationDur,
					CompactDrawAttributeX(obj->x.tar), true, drawAttributeKeyframeValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur,
					CompactDrawAttributeY(obj->y.tar), true, drawAttributeKeyframeValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur,
					max(1.0, CompactDrawAttributeSize(obj->w.tar)), true, drawAttributeKeyframeValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur,
					max(1.0, CompactDrawAttributeSize(obj->h.tar)), true, drawAttributeKeyframeValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, 0.0, true, drawAttributeKeyframePctCurve);
			}
			{
				auto obj = parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Inner];
				obj->x.SetTar(obj->x.tar, operationDur,
					obj->x.tar * BarDrawAttributeCompactScale,
					true, drawAttributeKeyframeValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur,
					obj->y.tar * BarDrawAttributeCompactScale,
					true, drawAttributeKeyframeValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur,
					max(1.0, obj->w.tar * BarDrawAttributeCompactScale),
					true, drawAttributeKeyframeValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur,
					max(1.0, obj->h.tar * BarDrawAttributeCompactScale),
					true, drawAttributeKeyframeValueCurve);
				obj->rw->SetTar(obj->rw->tar, operationDur,
					obj->rw->tar * BarDrawAttributeCompactScale,
					true, drawAttributeKeyframeValueCurve);
				obj->rh->SetTar(obj->rh->tar, operationDur,
					obj->rh->tar * BarDrawAttributeCompactScale,
					true, drawAttributeKeyframeValueCurve);
				obj->ft->SetTar(obj->ft->tar, operationDur,
					obj->ft->tar * BarDrawAttributeCompactScale,
					true, drawAttributeKeyframeValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, 0.0,
					true, drawAttributeKeyframePctCurve);
				obj->framePct->SetTar(obj->framePct->tar, operationDur, 0.0,
					true, drawAttributeKeyframePctCurve);
				auto SetCustomContentKeyframe = [&](auto& content)
					{
						content->x.SetTar(content->x.tar, operationDur,
							content->x.tar * BarDrawAttributeCompactScale,
							true, drawAttributeKeyframeValueCurve);
						content->y.SetTar(content->y.tar, operationDur,
							content->y.tar * BarDrawAttributeCompactScale,
							true, drawAttributeKeyframeValueCurve);
						content->w.SetTar(content->w.tar, operationDur,
							max(1.0, content->w.tar * BarDrawAttributeCompactScale),
							true, drawAttributeKeyframeValueCurve);
						content->h.SetTar(content->h.tar, operationDur,
							max(1.0, content->h.tar * BarDrawAttributeCompactScale),
							true, drawAttributeKeyframeValueCurve);
						content->pct.SetTar(content->pct.tar, operationDur, 0.0,
							true, drawAttributeKeyframePctCurve);
					};
				SetCustomContentKeyframe(parts.pngs[
					BarUISetPngEnum::DrawAttributeBar_ColorSelect12Wheel]);
				SetCustomContentKeyframe(parts.svgs[
					BarUISetSvgEnum::DrawAttributeBar_ColorSelect12Check]);
			}
			for (int i = static_cast<int>(BarUISetWordEnum::DrawAttributeBar_Brush1);
				i <= static_cast<int>(BarUISetWordEnum::DrawAttributeBar_ThicknessCoarseNumber); i++)
			{
				auto obj = parts.words[static_cast<BarUISetWordEnum>(i)];
				if (!obj) continue;
				obj->x.SetTar(obj->x.tar, operationDur,
					CompactDrawAttributeX(obj->x.tar), true, drawAttributeKeyframeValueCurve);
				obj->y.SetTar(obj->y.tar, operationDur,
					CompactDrawAttributeY(obj->y.tar), true, drawAttributeKeyframeValueCurve);
				obj->w.SetTar(obj->w.tar, operationDur,
					max(1.0, CompactDrawAttributeSize(obj->w.tar)), true, drawAttributeKeyframeValueCurve);
				obj->h.SetTar(obj->h.tar, operationDur,
					max(1.0, CompactDrawAttributeSize(obj->h.tar)), true, drawAttributeKeyframeValueCurve);
				obj->size.SetTar(obj->size.tar, operationDur,
					max(1.0, CompactDrawAttributeSize(obj->size.tar)), true, drawAttributeKeyframeValueCurve);
				obj->pct.SetTar(obj->pct.tar, operationDur, 0.0, true, drawAttributeKeyframePctCurve);
			}
			parts.words[BarUISetWordEnum::DrawAttributeBar_ThicknessDisplay]->color.SetTar(
				style.color(ThemeColorEnum::TextPrimary), operationDur);
		}
	}

	void DrawAttributeFeedbackButton(UIRendering& contentRenderer, ID2D1DeviceContext* barDeviceContext,
		const ButtonVisualParts& parts, const ButtonVisualInheritance& inherit,
		double contentOpacity, const FixedButtonDrawOptions& options)
	{
		// 只给新增反馈层乘原内容显隐；不重定向动画，也不重复乘自绘内容透明度。
		const double opacity = parts.background.pct.val;
		parts.background.pct.val = opacity * std::clamp(contentOpacity, 0.0, 1.0);
		DrawFixedButtonVisual(contentRenderer, barDeviceContext, parts, inherit,
			DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true, options);
		parts.background.pct.val = opacity;
	}

	double ResolveDrawAttributeSliderCenterY(bool positionLocked, const BarThicknessPreviewGeometry& geometry)
	{
		double centerY = geometry.sliderCenterY;
		if (!positionLocked) return centerY;

		// Slider 会话统一使用 Position B，并始终避开当前侧的 Overflow Hint。
		double halfThumb = BarThicknessSliderThumbDiameter
			* geometry.panelScale / 2.0;
		double positionB = centerY
			- geometry.previewSide
				* (BarThicknessTooltipBadgeHeight + BarDrawAttributeGap)
				* geometry.panelScale;
		return clamp(positionB,
			geometry.previewTop + halfThumb,
			geometry.previewBottom - halfThumb);
	}

	void DrawAttributeVisuals(DrawAttributeParts parts, const DrawAttributeFeedback& feedback,
		const DrawAttributeTargetStyle& style, const DrawAttributePaint& paint,
		const std::array<UiValueClass, 3>& extensionProgress, Panel& panelFrame, BarPenPreviewRenderer& penPreview,
		UIRendering& contentRenderer, ID2D1DeviceContext* barDeviceContext, const UiInheritClass& panelOrigin,
		RECT* bounds, std::optional<BarUISetShapeEnum> hidden, std::optional<BarUISetShapeEnum> onlyItem)
	{
		using enum UiInheritEnum;
		const auto DrawItem = [&](BarUISetShapeEnum key) { return key != hidden && (!onlyItem || key == *onlyItem); };
		auto obj = BarUISetShapeEnum::DrawAttributeBar;
		auto drawAttributePanel = parts.shapes[obj];
		double panelGeometryScale = drawAttributePanel->w.val
			/ BarDrawAttributeExpandedWidth;
		if (!isfinite(panelGeometryScale)
			|| panelGeometryScale <= 0.000001)
			panelGeometryScale = 1.0;
		// 等比收拢时复用完整尺寸的柔光遮罩，第三光源亮度全程连续。
		contentRenderer.SetFrameDiffuseMaskGeometryScale(
			1.0 / panelGeometryScale);
		if (!onlyItem)
		{
			panelFrame.BindFrame(*parts.shapes[obj]);
			panelFrame.DrawFrame(contentRenderer, barDeviceContext, panelOrigin, bounds, true);
		}
		// Color 区域
		{
			for (size_t i = 0; i < feedback.swatches.size(); ++i)
			{
				const auto key = static_cast<BarUISetShapeEnum>(static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1) + i);
				if (!DrawItem(key)) continue;
				auto swatch = parts.shapes[key];
				auto check = parts.svgs[static_cast<BarUISetSvgEnum>(
					static_cast<int>(BarUISetSvgEnum::DrawAttributeBar_ColorSelect1) + i)];
				auto feedbackShape = parts.shapes[static_cast<BarUISetShapeEnum>(
					static_cast<int>(BarUISetShapeEnum::DrawAttributeBar_ColorSelect1Feedback) + i)];
				FixedButtonDrawOptions options;
				options.underlay = [&](UIRendering& renderer, ID2D1DeviceContext* dc,
					const ButtonVisualParts&, const ButtonVisualInheritance&)
				{
					bool rendered = renderer.Shape(dc, *swatch, swatch->Inherit(TopLeft, *drawAttributePanel));
					return renderer.Svg(dc, *check, check->Inherit(Center, *swatch)) || rendered;
				};
				DrawAttributeFeedbackButton(contentRenderer, barDeviceContext, {*feedbackShape, nullptr, nullptr, feedback.swatches[i].scale},
					{feedbackShape->Inherit(TopLeft, *drawAttributePanel), UiInheritClass(0.0, 0.0),
						UiInheritClass(0.0, 0.0), std::nullopt}, swatch->pct.val, options);
			}
			// Color 12：圆盘、色芯和绿勾都继承入口的当前几何，换边时不直接跳到目标方向。
			if (DrawItem(BarUISetShapeEnum::DrawAttributeBar_ColorSelect12))
			{
				auto customSwatch = parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_ColorSelect12];
				UiInheritClass customInherit = customSwatch->Inherit(
					TopLeft, *parts.shapes[
						BarUISetShapeEnum::DrawAttributeBar]);
				auto feedbackShape = parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Feedback];
				FixedButtonDrawOptions options;
				options.underlay = [&](UIRendering& renderer, ID2D1DeviceContext* dc,
					const ButtonVisualParts&, const ButtonVisualInheritance&)
				{
					auto customWheel = parts.pngs[
						BarUISetPngEnum::DrawAttributeBar_ColorSelect12Wheel];
					renderer.Png(dc, *customWheel,
						customWheel->Inherit(TopLeft, *customSwatch));
					// 外框后绘制，用与其他色块一致的 1 DIP 边框压住色盘边缘。
					renderer.Shape(dc, *customSwatch,
						customInherit);
					auto customInner = parts.shapes[
						BarUISetShapeEnum::DrawAttributeBar_ColorSelect12Inner];
					renderer.Shape(dc, *customInner,
						customInner->Inherit(TopLeft, *customSwatch));
					auto customCheck = parts.svgs[
						BarUISetSvgEnum::DrawAttributeBar_ColorSelect12Check];
					renderer.Svg(dc, *customCheck,
						customCheck->Inherit(TopLeft, *customSwatch));
					return true;
				};
				DrawAttributeFeedbackButton(contentRenderer, barDeviceContext, {*feedbackShape, nullptr, nullptr, feedback[DrawAttributeControlId::ColorPickerEntry].scale},
					{feedbackShape->Inherit(TopLeft, *drawAttributePanel), UiInheritClass(0.0, 0.0),
						UiInheritClass(0.0, 0.0), std::nullopt}, customSwatch->pct.val, options);
			}
		}
		// 画笔样式区域
		{
			struct PenTypeButtonRender
			{
				BarUISetShapeEnum shape;
				BarUISetSvgEnum svg;
				BarUISetWordEnum word;
				UiValueClass* pressScale;
			};
			const PenTypeButtonRender penTypeButtons[] =
			{
				{ BarUISetShapeEnum::DrawAttributeBar_Brush2,
					BarUISetSvgEnum::DrawAttributeBar_Brush2,
					BarUISetWordEnum::DrawAttributeBar_Brush2, nullptr },
				{ BarUISetShapeEnum::DrawAttributeBar_Laser,
					BarUISetSvgEnum::DrawAttributeBar_Laser,
					BarUISetWordEnum::DrawAttributeBar_Laser,
					feedback[DrawAttributeControlId::Laser].scale },
				{ BarUISetShapeEnum::DrawAttributeBar_Highlight1,
					BarUISetSvgEnum::DrawAttributeBar_Highlight1,
					BarUISetWordEnum::DrawAttributeBar_Highlight1,
					feedback[DrawAttributeControlId::Highlight].scale },
				{ BarUISetShapeEnum::DrawAttributeBar_Brush1,
					BarUISetSvgEnum::DrawAttributeBar_Brush1,
					BarUISetWordEnum::DrawAttributeBar_Brush1,
					feedback[DrawAttributeControlId::Brush].scale },
				{ BarUISetShapeEnum::DrawAttributeBar_SoftPen,
					BarUISetSvgEnum::DrawAttributeBar_SoftPen,
					BarUISetWordEnum::DrawAttributeBar_SoftPen,
					feedback[DrawAttributeControlId::SoftPen].scale },
		};
		auto panel = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar];
		for(const auto& button:penTypeButtons)
		{
				if (!DrawItem(button.shape)) continue;
			auto shape=parts.shapes[button.shape];
			auto icon=parts.svgs[button.svg];auto word=parts.words[button.word];
			Inkeys::UI::UI3::ButtonVisualInheritance inherit{
				shape->Inherit(TopLeft,*panel),icon->Inherit(Left,*shape),
				word->Inherit(TopLeft,*shape),std::nullopt};
			Inkeys::UI::UI3::DrawFixedButtonVisual(contentRenderer,barDeviceContext,
				{*shape,icon.get(),word.get(),button.pressScale},inherit);
		}

		if (!onlyItem)
			{
			// 选中且具备能力的笔型在右侧显示独立扩展入口。
		auto extensionHit = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit];
		auto extensionDivider = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionDivider];
		auto extensionArrow = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_PenTypeExtensionArrow];
		DrawFixedButtonVisual(contentRenderer, barDeviceContext,
			{*extensionHit, nullptr, nullptr, feedback[DrawAttributeControlId::PenTypeExtension].scale},
			{extensionHit->Inherit(TopLeft, *panel), UiInheritClass(0.0, 0.0),
				UiInheritClass(0.0, 0.0), std::nullopt});

		struct ExtensionVisual
		{
			PenModeSelectEnum mode;
			BarUISetShapeEnum shape;
			BarUISetWordEnum word;
			BarPenTypeExtensionSlot slot;
		};
		const ExtensionVisual extensionVisuals[] =
		{
			{ PenModeSelectEnum::IdtPenSoftPen,
				BarUISetShapeEnum::DrawAttributeBar_SoftPen,
				BarUISetWordEnum::DrawAttributeBar_SoftPen,
				BarPenTypeExtensionSlot::SoftPen },
			{ PenModeSelectEnum::IdtPenHardPen,
				BarUISetShapeEnum::DrawAttributeBar_Brush1,
				BarUISetWordEnum::DrawAttributeBar_Brush1,
				BarPenTypeExtensionSlot::HardPen },
			{ PenModeSelectEnum::IdtPenHighlighter1,
				BarUISetShapeEnum::DrawAttributeBar_Highlight1,
				BarUISetWordEnum::DrawAttributeBar_Highlight1,
				BarPenTypeExtensionSlot::Highlighter },
		};
		for (const auto& visual : extensionVisuals)
		{
			double progress = clamp(static_cast<double>(
				extensionProgress[
					static_cast<size_t>(visual.slot)].val), 0.0, 1.0);
			if (progress <= 0.000001) continue;
			auto anchorShape = parts.shapes[visual.shape];
			double opacity = progress * clamp(static_cast<double>(
				parts.words[visual.word]->pct.val), 0.0, 1.0);
			double visualX = anchorShape->x.val
				+ BarDrawAttributePenTypeExtensionDividerX * panelGeometryScale;
			double visualY = anchorShape->y.val;
			double visualWidth = BarDrawAttributePenTypeExtensionWidth
				* panelGeometryScale;
			double visualHeight = BarDrawAttributePenTypeButtonHeight
				* panelGeometryScale;
			extensionDivider->x.SetDirect(visualX);
			extensionDivider->y.SetDirect(visualY
				+ BarDrawAttributeGap * panelGeometryScale);
			extensionDivider->w.SetDirect(
				BarUiDividerWidth * panelGeometryScale);
			extensionDivider->h.SetDirect(max(0.0, visualHeight
				- BarDrawAttributeGap * 2.0 * panelGeometryScale));
			extensionDivider->pct.SetDirect(0.30 * opacity);
			extensionDivider->frameLightPct->SetDirect(opacity);
			extensionArrow->x.SetDirect(visualX
				+ (visualWidth - 18.0 * panelGeometryScale) / 2.0);
			extensionArrow->y.SetDirect(visualY
				+ (visualHeight - 18.0 * panelGeometryScale) / 2.0);
			extensionArrow->w.SetDirect(18.0 * panelGeometryScale);
			extensionArrow->h.SetDirect(18.0 * panelGeometryScale);
			extensionArrow->pct.SetDirect(opacity);
			COLORREF color = anchorShape->frame.has_value()
				? static_cast<COLORREF>(anchorShape->frame->val)
				: style.color(ThemeColorEnum::TextPrimary);
			const COLORREF dividerColor = static_cast<COLORREF>(
				ThemeMaterial::MixColor(color,
					ThemeMaterial::LightColor(
						ThemeMaterial::ColorRole::Divider),
					ThemeMaterial::ClampWeight(
						paint.lightMaterial)));
			extensionArrow->color1->SetDirect(color);
			extensionDivider->fill->SetDirect(dividerColor);
			extensionDivider->frame->SetDirect(dividerColor);
			bool currentVisual = visual.mode == paint.pen
				&& !paint.laser;
			FixedButtonDrawOptions options;
			options.drawBackground = false;
			options.content = [&](UIRendering& renderer, ID2D1DeviceContext* dc,
				const ButtonVisualParts&, const ButtonVisualInheritance&)
			{
				return renderer.Svg(dc, *extensionArrow, extensionArrow->Inherit(TopLeft, *panel));
			};
			// 退场箭头不缩放；当前箭头仍以它自己的笔型锚点中心按压。
			UiInheritClass pressOrigin(panel->inhX + visualX
				+ (visualWidth - extensionHit->w.val) / 2.0,
				panel->inhY + visualY + (visualHeight - extensionHit->h.val) / 2.0);
			DrawFixedButtonVisual(contentRenderer, barDeviceContext,
				{*extensionHit, nullptr, nullptr, currentVisual ? feedback[DrawAttributeControlId::PenTypeExtension].scale : nullptr},
				{pressOrigin, UiInheritClass(0.0, 0.0), UiInheritClass(0.0, 0.0), std::nullopt},
				DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true, options);
			// 分割线始终保持锚点，不继承按压缩放。
			contentRenderer.Shape(barDeviceContext, *extensionDivider,
				extensionDivider->Inherit(TopLeft, *panel));
		}
						}
		}
		// 粗细调节区域
		{
			auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
			auto thicknessRegion =
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect];
			auto thicknessDisplay =
				parts.words[BarUISetWordEnum::DrawAttributeBar_ThicknessDisplay];
			auto thicknessAdjust =
				parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust];
			UiInheritClass thicknessRegionInherit =
				thicknessRegion->Inherit(TopLeft, *panel);
			if (!onlyItem) contentRenderer.Shape(barDeviceContext, *thicknessRegion,
				thicknessRegionInherit);
			auto thicknessDivider = parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_ThicknessDivider];
			if (!onlyItem) contentRenderer.Shape(barDeviceContext, *thicknessDivider,
				thicknessDivider->Inherit(TopLeft, *panel));
			UiInheritClass thicknessDisplayInherit =
				thicknessDisplay->Inherit(TopLeft, *panel);
			UiInheritClass thicknessAdjustInherit =
				thicknessAdjust->Inherit(TopLeft, *panel);
			auto previewGeometry =
				CalculateBarThicknessPreviewGeometry(
					*panel, *thicknessRegion,
					thicknessRegionInherit,
					*thicknessAdjust,
					thicknessAdjustInherit);
			double panelAnimationScale =
				previewGeometry.panelScale;

			double contentOpacity = thicknessDisplay->pct.val;
			FLOAT uiZoom = static_cast<FLOAT>(paint.zoom);
			COLORREF contentColor = thicknessDisplay->color.val;
			if (!onlyItem && contentOpacity > 0.000001 && uiZoom > 0.0f
				&& previewGeometry.valid)
			{
				double previewMorph = clamp(static_cast<double>(
					paint.morph), 0.0, 1.0);
				bool laserShellVisible =
					paint.shell > 0.001
					|| paint.shellTarget > 0.001;
				// 彩色外壳退场与 semantic morph 解耦，不再持有互斥的 Laser session 分支。
				bool laserPreviewActive = paint.laser
					|| laserShellVisible;
				double laserShellProgress = clamp(static_cast<double>(
					paint.shell), 0.0, 1.0);
				FLOAT laserCorePreviewThickness = max(0.0f,
					static_cast<FLOAT>(paint.core));
				FLOAT laserOuterPreviewThickness = max(0.0f,
					static_cast<FLOAT>(paint.outer));
				// 包络取芯宽与当前壳宽的较大值，但语义芯仍只用自身宽度绘制。
				FLOAT requestedThickness = static_cast<FLOAT>(
					ResolveBarLaserPreviewEnvelopeThickness(
						laserCorePreviewThickness,
						laserOuterPreviewThickness,
						laserShellProgress) * panelAnimationScale);
				FLOAT requestedCoreThickness = laserCorePreviewThickness
					* static_cast<FLOAT>(panelAnimationScale);
				double previewAreaHeight =
					previewGeometry.previewBottom
						- previewGeometry.previewTop;
				FLOAT maxPreviewThickness = max(1.0f,
					static_cast<FLOAT>(
						previewAreaHeight * uiZoom));
				FLOAT normalPreviewEnvelopeThickness =
					min(requestedThickness, maxPreviewThickness);
				FLOAT normalPreviewThickness =
					min(requestedCoreThickness, maxPreviewThickness);
				double sliderProgress = clamp(
					static_cast<double>(
						paint.slider),
					0.0, 1.0);
				double sliderTrackOpacity = clamp(
					static_cast<double>(
						paint.trackOpacity),
					0.0, 1.0);
				double baseThicknessOpacity = contentOpacity
					* ((1.0 - sliderProgress)
						+ sliderProgress * sliderTrackOpacity);
				FLOAT trackThickness = min(
					maxPreviewThickness,
					static_cast<FLOAT>(
						BarThicknessSliderTrackHeight
						* panelAnimationScale * uiZoom));
				FLOAT previewThickness = static_cast<FLOAT>(
					normalPreviewThickness
					+ (trackThickness
						- normalPreviewThickness)
						* sliderProgress);
				FLOAT previewEnvelopeThickness = static_cast<FLOAT>(
					normalPreviewEnvelopeThickness
					+ (trackThickness
						- normalPreviewEnvelopeThickness)
						* sliderProgress);
				FLOAT normalEndpointDiameter = min(
					laserOuterPreviewThickness
						* static_cast<FLOAT>(panelAnimationScale),
					maxPreviewThickness);
				const auto previewLayerGeometry =
					ResolveBarLaserPreviewLayerGeometry(
						previewThickness, normalEndpointDiameter,
						sliderProgress, trackThickness);
				FLOAT previewEndpointDiameter = static_cast<FLOAT>(
					previewLayerGeometry.endpointDiameter);
				// Preview 使用完整左右边界，进入 Slider 时再平滑收进内容内边距。
				FLOAT left = static_cast<FLOAT>((
					previewGeometry.previewLeft
					+ (previewGeometry.trackLeft
						- previewGeometry.previewLeft) * sliderProgress)
					* uiZoom);
				FLOAT right = static_cast<FLOAT>((
					previewGeometry.previewRight
					+ (previewGeometry.trackRight
						- previewGeometry.previewRight) * sliderProgress)
					* uiZoom);
				double previewSide =
					previewGeometry.previewSide;
				const auto previewMorphSample =
					ResolveBarThicknessPreviewMorph(previewMorph);
				double hardCurveProgress =
					previewMorphSample.curveProgress;
				double highlighterProgress =
					previewMorphSample.highlighterProgress;
				double panelExpandedProgress = clamp(
					(panelAnimationScale
						- BarDrawAttributeCompactScale)
					/ (1.0 - BarDrawAttributeCompactScale),
					0.0, 1.0);
				FLOAT availableAmplitude = max(0.0F,
					(maxPreviewThickness - previewEnvelopeThickness)
						/ 2.0F);
				FLOAT amplitude = min(
					maxPreviewThickness * 0.34F,
					availableAmplitude)
					* static_cast<FLOAT>(
						hardCurveProgress
						* panelExpandedProgress
						* (1.0 - sliderProgress));
				FLOAT curveDirection =
					static_cast<FLOAT>(-previewSide);
					double sliderCenterY =
					ResolveDrawAttributeSliderCenterY(paint.sliderLocked, previewGeometry);
					FLOAT centerY = static_cast<FLOAT>(
						(previewGeometry.previewCenterY
							+ (sliderCenterY
								- previewGeometry.previewCenterY)
								* sliderProgress) * uiZoom);
				D2D1_RECT_F previewRect = D2D1::RectF(left,
					centerY - previewThickness / 2.0f, right,
					centerY + previewThickness / 2.0f);
				COLORREF trackColor = MixUiColor(
					style.color(
						ThemeColorEnum::Surface),
					style.color(
						ThemeColorEnum::Accent),
					paint.trackAccent);
				COLORREF previewColor = MixUiColor(
					MixUiColor(contentColor, RGB(255, 255, 255),
						paint.whiteMix),
					trackColor,
					sliderProgress);
				// semantic 芯层始终独立存在，白色与笔色在同一条曲线上连续插值。
				double semanticOpacity = baseThicknessOpacity;
				D2D1_RECT_F previewClip = D2D1::RectF(
					static_cast<FLOAT>(
						previewGeometry.previewLeft * uiZoom),
					static_cast<FLOAT>(
						previewGeometry.previewTop * uiZoom),
					static_cast<FLOAT>(
						previewGeometry.previewRight * uiZoom),
					static_cast<FLOAT>(
						previewGeometry.previewBottom * uiZoom));
				bool previewClipPushed =
					previewClip.right > previewClip.left
					&& previewClip.bottom > previewClip.top;
				if (previewClipPushed)
				{
					barDeviceContext->PushAxisAlignedClip(
						previewClip,
						D2D1_ANTIALIAS_MODE_ALIASED);
					if (paint.probe)
					{
						D2D1_MATRIX_3X2_F matrix; barDeviceContext->GetTransform(&matrix);
						const float rect[4]{ previewClip.left, previewClip.top, previewClip.right, previewClip.bottom };
						const float transform[6]{ matrix._11, matrix._12, matrix._21, matrix._22, matrix._31, matrix._32 };
						std::uint32_t rectBits[4], transformBits[6];
						for (unsigned i = 0; i < 4; ++i) rectBits[i] = std::bit_cast<std::uint32_t>(rect[i]);
						for (unsigned i = 0; i < 6; ++i) transformBits[i] = std::bit_cast<std::uint32_t>(transform[i]);
						Inkeys::UI::UI3::ObserveUi3SvgClipPush(barDeviceContext, rectBits, transformBits);
					}
				}

				// 彩色外壳先画，芯层后画；进度为 0 时外壳与芯等宽而被完全遮住。
				auto DrawLaserOverlay = [&]()
				{
					if (!laserPreviewActive || laserShellProgress <= 0.000001)
						return;
					FLOAT outerWidth = max(0.1F, static_cast<FLOAT>(
						paint.outer
						* panelAnimationScale));
					FLOAT coreWidth = max(0.1F, static_cast<FLOAT>(
						paint.core
						* panelAnimationScale));
					FLOAT normalShellWidth = coreWidth
						+ (outerWidth - coreWidth)
							* static_cast<FLOAT>(laserShellProgress);
					FLOAT shellWidth = static_cast<FLOAT>(normalShellWidth
						+ (trackThickness - normalShellWidth)
							* sliderProgress);
					auto DrawLayer = [&](COLORREF color, FLOAT width,
						double opacity)
					{
						auto brush = contentRenderer.GetFrameSolidColorBrush(
							barDeviceContext, color,
							baseThicknessOpacity * opacity);
						if (!brush || width <= 0.0F) return;
						D2D1_RECT_F layerRect = D2D1::RectF(
							previewRect.left, centerY - width / 2.0F,
							previewRect.right, centerY + width / 2.0F);
						const auto layerGeometry =
							ResolveBarLaserPreviewLayerGeometry(
								width, normalEndpointDiameter,
								sliderProgress, trackThickness);
						FLOAT horizontalInset = static_cast<FLOAT>(
							layerGeometry.horizontalInset);
						layerRect.left = min(layerRect.right,
							layerRect.left + horizontalInset);
						layerRect.right = max(layerRect.left,
							layerRect.right - horizontalInset);
						if (previewMorph > 0.5)
						{
							FLOAT roundRadius = width / 2.0F
								* static_cast<FLOAT>(1.0 - highlighterProgress);
							roundRadius = static_cast<FLOAT>(roundRadius
								+ (width / 2.0F - roundRadius) * sliderProgress);
							D2D1_ROUNDED_RECT roundedLayer{
								layerRect, roundRadius, roundRadius };
							(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->FillRoundedRectangle(
								&roundedLayer, brush);
							return;
						}
						FLOAT startX = min(layerRect.right,
							previewRect.left
								+ previewEndpointDiameter / 2.0F);
						FLOAT endX = max(startX,
							previewRect.right
								- previewEndpointDiameter / 2.0F);
						FLOAT span = max(0.0F, endX - startX);
						auto strokeStyle = penPreview.GetThicknessPreviewStrokeStyle(contentRenderer, barDeviceContext);
						D2D1_MATRIX_3X2_F originalTransform{};
						barDeviceContext->GetTransform(&originalTransform);
						if (span <= 0.001F || !strokeStyle)
						{
							D2D1_ROUNDED_RECT fallback{
								layerRect, width / 2.0F, width / 2.0F };
							(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->FillRoundedRectangle(&fallback, brush);
						}
						else
						{
							auto path = penPreview.GetThicknessPreviewPath(contentRenderer, barDeviceContext);
							if (path)
							{
								D2D1_MATRIX_3X2_F unitTransform =
									D2D1::Matrix3x2F::Scale(
										span, amplitude * curveDirection)
									* D2D1::Matrix3x2F::Translation(startX, centerY);
								barDeviceContext->SetTransform(
									unitTransform * originalTransform);
								(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawGeometry(
									path, brush, width, strokeStyle);
							}
						}
						barDeviceContext->SetTransform(originalTransform);
					};
					DrawLayer(paint.laserColor, shellWidth, 1.0);
				};
				DrawLaserOverlay();
				// 帧内 solid brush 会复用并改色；外壳画完后必须重新设为芯层颜色。
				ID2D1SolidColorBrush* solidBrush =
					contentRenderer.GetFrameSolidColorBrush(
						barDeviceContext, previewColor,
						semanticOpacity);
				if (previewMorph <= 0.5 && solidBrush
					&& previewThickness > 0.0F)
				{
					FLOAT startX = min(previewRect.right,
						previewRect.left
							+ previewEndpointDiameter / 2.0F);
					FLOAT endX = max(startX,
						previewRect.right
							- previewEndpointDiameter / 2.0F);
					FLOAT span = max(0.0F, endX - startX);
					FLOAT signedAmplitude = curveDirection * amplitude;
					D2D1_MATRIX_3X2_F originalTransform{};
					barDeviceContext->GetTransform(&originalTransform);
					auto DrawFallback = [&]()
					{
						D2D1_RECT_F fallbackRect = previewRect;
						FLOAT horizontalInset = static_cast<FLOAT>(
							previewLayerGeometry.horizontalInset);
						fallbackRect.left = min(fallbackRect.right,
							fallbackRect.left + horizontalInset);
						fallbackRect.right = max(fallbackRect.left,
							fallbackRect.right - horizontalInset);
						D2D1_ROUNDED_RECT fallback{
							fallbackRect, previewThickness / 2.0F,
							previewThickness / 2.0F };
						(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->FillRoundedRectangle(
							&fallback, solidBrush);
					};
					if (span <= 0.001F)
					{
						// 可用长度退化时保留原圆头胶囊，避免奇异矩阵。
						DrawFallback();
					}
					else
					{
						auto strokeStyle =
							penPreview.GetThicknessPreviewStrokeStyle(contentRenderer, barDeviceContext);
						if (abs(signedAmplitude) <= 0.001F && strokeStyle)
							(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawLine(
								D2D1::Point2F(startX, centerY),
								D2D1::Point2F(endX, centerY),
								solidBrush, previewThickness, strokeStyle);
						else
						{
							auto path = penPreview.GetThicknessPreviewPath(contentRenderer, barDeviceContext);
							if (path && strokeStyle)
							{
								D2D1_MATRIX_3X2_F unitTransform =
									D2D1::Matrix3x2F::Scale(
										span, signedAmplitude)
									* D2D1::Matrix3x2F::Translation(
										startX, centerY);
								barDeviceContext->SetTransform(
									unitTransform * originalTransform);
								(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawGeometry(
									path, solidBrush, previewThickness,
									strokeStyle);
							}
							else DrawFallback();
						}
					}
					// clip 出栈前无条件恢复调用方 transform。
					barDeviceContext->SetTransform(originalTransform);
				}
				else if (previewThickness > 0.0F)
				{
					D2D1_RECT_F semanticRect = previewRect;
					FLOAT horizontalInset = static_cast<FLOAT>(
						previewLayerGeometry.horizontalInset);
					semanticRect.left = min(semanticRect.right,
						semanticRect.left + horizontalInset);
					semanticRect.right = max(semanticRect.left,
						semanticRect.right - horizontalInset);
					FLOAT normalPreviewRadius =
						previewThickness / 2.0F
						* static_cast<FLOAT>(
							1.0 - highlighterProgress);
					FLOAT previewRadius = static_cast<FLOAT>(
						normalPreviewRadius
						+ (previewThickness / 2.0F
							- normalPreviewRadius)
							* sliderProgress);
					D2D1_ROUNDED_RECT roundedPreview{
						semanticRect,
						previewRadius, previewRadius };
					FLOAT normalLeftOpacity = static_cast<FLOAT>(
						1.0 - 0.65 * highlighterProgress);
					FLOAT leftOpacity = static_cast<FLOAT>(
						normalLeftOpacity
						+ (1.0F - normalLeftOpacity)
							* sliderProgress);
					ID2D1LinearGradientBrush* gradientBrush =
						penPreview.GetThicknessPreviewGradientBrush(
							barDeviceContext, previewColor,
						D2D1::Point2F(
							semanticRect.left, centerY),
						D2D1::Point2F(
							semanticRect.right, centerY),
							leftOpacity,
							static_cast<FLOAT>(semanticOpacity));
					ID2D1Brush* previewBrush =
						gradientBrush
						? static_cast<ID2D1Brush*>(gradientBrush)
						: static_cast<ID2D1Brush*>(solidBrush);
					if (previewBrush)
					{
						(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->FillRoundedRectangle(
							&roundedPreview, previewBrush);
					}
				}
				if (previewClipPushed)
					(Inkeys::UI::UI3::ObserveUi3SvgClipPop(barDeviceContext), barDeviceContext)->PopAxisAlignedClip();

				// Dial 不可见时在这里直接跳过投影、tick 和文字缓存查询。
				double activationPreviewOpacity = clamp(
					BarThicknessFineDialActivationPreviewBaseOpacity
						* static_cast<double>(
							paint.dial.recognition)
					+ (1.0 - BarThicknessFineDialActivationPreviewBaseOpacity)
						* static_cast<double>(
							paint.dial.dwell),
					0.0, 1.0);
				double fineDialOpacity = clamp(max(
					static_cast<double>(
						paint.dial.progress),
					activationPreviewOpacity),
					0.0, 1.0)
					* contentOpacity * panelExpandedProgress;
				if (fineDialOpacity > 0.000001)
				{
				auto logicalRange = paint.dial.resolveRange();
				bool rangeTransitionActive =
					paint.dial.rangeTransition;
				BarThicknessSliderRange renderRange = logicalRange;
				if (rangeTransitionActive)
				{
					renderRange.min = min(
						paint.dial.oldRange.min,
						paint.dial.newRange.min);
					renderRange.max = max(
						paint.dial.oldRange.max,
						paint.dial.newRange.max);
					renderRange.supported = true;
				}
				auto fineGeometry =
						CalculateBarThicknessFineDialGeometry(
							previewGeometry, sliderCenterY,
							panel->inhY, panel->inhY + panel->h.val);
				double rangeSpan = static_cast<double>(
					renderRange.max - renderRange.min);
					double trackTravelLogical = max(0.0,
						previewGeometry.trackRight
							- previewGeometry.trackLeft
							- BarThicknessSliderThumbDiameter
								* panelAnimationScale);
					double unitTravelLogical =
						paint.dial.unitTravel(trackTravelLogical);
					double availableHalfWidth = max(0.0,
						fineGeometry.availableHalfWidth
							- 6.0 * panelAnimationScale);
					double radius = availableHalfWidth
						/ sin(BarThicknessFineDialThetaLimit);
					double angularStep = radius > 0.000001
						? unitTravelLogical / radius : 0.0;
				if (logicalRange.supported && renderRange.supported
					&& rangeSpan > 0.0
						&& fineGeometry.valid && radius > 0.000001
						&& angularStep > 0.000001)
				{
					// 本帧锁存值（登记表准备时写入），与脏区采样一致。
					bool candidateActive = paint.dial.candidate;
					double liveVisualValue = paint.dial.visualValue;
					// 发布程序化动画的当帧视觉值，后续抓取可从当前角度接管；
					// 交互线程可能在准备之后开始抓取，发布前再确认实时标志，不覆盖其写入。
					if (!candidateActive && isfinite(liveVisualValue) && paint.dial.publishVisualWidth)
									paint.dial.publishVisualWidth(liveVisualValue);
					if (!isfinite(liveVisualValue))
						liveVisualValue = clamp(
							paint.dial.resolveFallbackDip(),
							static_cast<double>(logicalRange.min),
							static_cast<double>(logicalRange.max));
					double visualValue = liveVisualValue;
					double previewAnchor =
						paint.dial.activationAnchor;
					if (paint.dial.activationTransition
						&& isfinite(previewAnchor) && previewAnchor > 0.0)
					{
						// 正式层从固定预览锚点接管 live value，激活边界不滚动或跳格。
						double formalProgress = clamp(static_cast<double>(
							paint.dial.progress), 0.0, 1.0);
						visualValue = previewAnchor
							+ (liveVisualValue - previewAnchor) * formalProgress;
					}
						double visibleValueRadius =
							BarThicknessFineDialThetaLimit / angularStep;
					// 刻度以 0.1 DIP 为单位（整数个十分位）编号，避免浮点循环累积误差。
					const auto toTenth = [](double dip, bool up)
					{
						const double scaled = std::round(dip * 1.0e6) / 1.0e5;
						return static_cast<int>(up ? ceil(scaled) : floor(scaled));
					};
					int firstTick = max(toTenth(renderRange.min, true),
							toTenth(visualValue - visibleValueRadius, true));
					int lastTick = min(toTenth(renderRange.max, false),
							toTenth(visualValue + visibleValueRadius, false));
						if (lastTick - firstTick + 1
							> BarThicknessFineDialVisibleTickLimit)
						{
							int centerTick = static_cast<int>(
								lround(visualValue * 10.0));
						firstTick = max(toTenth(renderRange.min, true),
								centerTick
									- BarThicknessFineDialVisibleTickLimit / 2);
						lastTick = min(toTenth(renderRange.max, false),
								firstTick
									+ BarThicknessFineDialVisibleTickLimit - 1);
						firstTick = max(toTenth(renderRange.min, true),
								lastTick
									- BarThicknessFineDialVisibleTickLimit + 1);
						}

						double dialCenterX = fineGeometry.centerX;
						double dialCenterY = fineGeometry.centerY;
						if (paint.dial.activationTransition)
						{
							double recognitionCenterY =
								(static_cast<double>(fineGeometry.clickZone.top)
									+ fineGeometry.clickZone.bottom) / 2.0;
							double geometryProgress = clamp(static_cast<double>(
								paint.dial.progress),
								0.0, 1.0);
							dialCenterY = recognitionCenterY
								+ (fineGeometry.centerY - recognitionCenterY)
									* geometryProgress;
						}
						double outwardDirection =
							fineGeometry.outwardDirection;
					double selectionProgress = clamp(
						static_cast<double>(
							paint.dial.selection),
						0.0, 1.0);
					if (paint.dial.activationTransition
						&& !paint.dial.fineDialMode)
						selectionProgress = 0.0;
						COLORREF tickColor = MixUiColor(
							style.color(ThemeColorEnum::TextPrimary),
							style.color(ThemeColorEnum::Surface), 0.52);
						COLORREF centerColor = style.color(ThemeColorEnum::TextPrimary);

						// 两条固定分段 envelope 只暗示圆柱外缘，不引入 effect 或逐帧资源。
						if (auto envelopeBrush =
							contentRenderer.GetFrameSolidColorBrush(
								barDeviceContext, tickColor,
								fineDialOpacity * 0.12))
						{
							constexpr int envelopeSegments = 12;
							D2D1_POINT_2F previousTop{};
							D2D1_POINT_2F previousBottom{};
							for (int segment = 0;
								segment <= envelopeSegments; ++segment)
							{
								double theta = -BarThicknessFineDialThetaLimit
									+ BarThicknessFineDialThetaLimit * 2.0
										* static_cast<double>(segment)
										/ envelopeSegments;
								double depth = max(0.0, cos(theta));
								double x = dialCenterX
									+ radius * sin(theta);
								double y = dialCenterY - outwardDirection
									* (1.0 - depth)
									* BarThicknessFineDialDepthLiftDip
									* panelAnimationScale;
								double halfEnvelope =
									(BarThicknessFineDialMajorTickLengthDip / 2.0
										+ 2.0) * panelAnimationScale
									* (0.70 + 0.30 * depth);
								D2D1_POINT_2F nextTop = D2D1::Point2F(
									static_cast<FLOAT>(x * uiZoom),
									static_cast<FLOAT>((y - halfEnvelope)
										* uiZoom));
								D2D1_POINT_2F nextBottom = D2D1::Point2F(
									static_cast<FLOAT>(x * uiZoom),
									static_cast<FLOAT>((y + halfEnvelope)
										* uiZoom));
								if (segment > 0)
								{
									(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawLine(
										previousTop, nextTop,
										envelopeBrush, max(0.5F, 0.7F * uiZoom));
									(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawLine(
										previousBottom, nextBottom,
										envelopeBrush, max(0.5F, 0.7F * uiZoom));
								}
								previousTop = nextTop;
								previousBottom = nextBottom;
							}
						}

						struct FineDialLabelCandidate
						{
							IDWriteTextLayout* layout = nullptr;
							D2D1_POINT_2F origin{};
							double opacity = 0.0;
						};
						array<FineDialLabelCandidate,
							BarThicknessFineDialVisibleTickLimit>
							labelCandidates{};
						size_t labelCandidateCount = 0;
						for (int tick = firstTick; tick <= lastTick; ++tick)
						{
							double rangeMembershipOpacity = 1.0;
							bool oldRangeMember = false;
							bool newRangeMember = false;
							if (rangeTransitionActive)
							{
								oldRangeMember = tick
									>= toTenth(paint.dial.oldRange.min, true)
									&& tick <= toTenth(paint.dial.oldRange.max, false);
								newRangeMember = tick
									>= toTenth(paint.dial.newRange.min, true)
									&& tick <= toTenth(paint.dial.newRange.max, false);
								rangeMembershipOpacity = max(
									oldRangeMember
										? static_cast<double>(
											paint.dial.oldOpacity)
										: 0.0,
									newRangeMember
										? static_cast<double>(
											paint.dial.newOpacity)
										: 0.0);
								if (rangeMembershipOpacity <= 0.000001)
									continue;
							}
							double theta = (static_cast<double>(tick) / 10.0
								- visualValue) * angularStep;
							if (abs(theta) > BarThicknessFineDialThetaLimit)
								continue;
							double depth = max(0.0, cos(theta));
							double tickX = dialCenterX
								+ radius * sin(theta);
							double edgeRatio = availableHalfWidth > 0.0
								? abs(tickX - dialCenterX)
									/ availableHalfWidth : 1.0;
							double fadeT = clamp(
								(edgeRatio
									- BarThicknessFineDialEdgeFadeStart)
								/ (1.0
									- BarThicknessFineDialEdgeFadeStart),
								0.0, 1.0);
							double edgeFade = 1.0
								- fadeT * fadeT * (3.0 - 2.0 * fadeT);
							double tickOpacity = fineDialOpacity * edgeFade
								* (0.30 + 0.70 * depth);
							tickOpacity *= rangeMembershipOpacity;
							// tick 为十分位编号；端点按同一换算比较，避免浮点误差。
								const auto sameTenth = [&](double dip) { return toTenth(dip, false) == tick && toTenth(dip, true) == tick; };
								bool logicalEndpoint = sameTenth(logicalRange.min)
								|| sameTenth(logicalRange.max);
							bool retiringEndpoint = rangeTransitionActive
								&& oldRangeMember
								&& (sameTenth(paint.dial.oldRange.min)
									|| sameTenth(paint.dial.oldRange.max));
							bool endpoint = logicalEndpoint || retiringEndpoint;
							// 整数 DIP 为长刻度并标数字，0.5 为中刻度，其余 0.1 为短刻度。
								bool integerTick = tick % 10 == 0;
								bool major = integerTick || endpoint;
							// 预激活统一为短刻度，正式层再引入 major 长度和线宽。
							double majorProgress = major ? selectionProgress
									: tick % 5 == 0 ? selectionProgress * 0.5 : 0.0;
							double tickLength = (BarThicknessFineDialTickLengthDip
								+ (BarThicknessFineDialMajorTickLengthDip
									- BarThicknessFineDialTickLengthDip)
									* majorProgress)
								* panelAnimationScale
								* (0.72 + 0.28 * depth);
							double tickCenterY = dialCenterY - outwardDirection
								* (1.0 - depth)
								* BarThicknessFineDialDepthLiftDip
								* panelAnimationScale;
							if (auto tickBrush =
								contentRenderer.GetFrameSolidColorBrush(
									barDeviceContext, tickColor,
									tickOpacity))
								(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawLine(
									D2D1::Point2F(
										static_cast<FLOAT>(tickX * uiZoom),
										static_cast<FLOAT>((tickCenterY
											- tickLength / 2.0) * uiZoom)),
									D2D1::Point2F(
										static_cast<FLOAT>(tickX * uiZoom),
										static_cast<FLOAT>((tickCenterY
											+ tickLength / 2.0) * uiZoom)),
									tickBrush,
									max(0.7F, static_cast<FLOAT>(
										(1.0 + 0.4 * majorProgress)
										* panelAnimationScale * uiZoom)));

							if (integerTick && tickOpacity > 0.000001
								&& selectionProgress > 0.000001)
							{
								auto* label = penPreview.GetThicknessFineDialLabelLayout(
									contentRenderer, tick / 10, uiZoom, barDeviceContext);
								if (label && label->layout
									&& labelCandidateCount
										< labelCandidates.size())
								{
									double labelCenterY = tickCenterY
										- outwardDirection
											* (tickLength / 2.0
												+ 3.0 * panelAnimationScale
												+ label->size.height
													/ (2.0 * uiZoom));
									auto& candidate =
										labelCandidates[labelCandidateCount++];
									candidate.layout = label->layout.Get();
									candidate.origin = D2D1::Point2F(
										static_cast<FLOAT>(tickX * uiZoom
											- label->layoutWidth / 2.0F),
										static_cast<FLOAT>(labelCenterY * uiZoom
											- label->size.height / 2.0F));
									candidate.opacity = tickOpacity * 0.92
										* selectionProgress;
								}
							}
						}

						// 所有可见整数刻度都绘制数字，避免投影移动时交错淘汰数字。
						for (size_t index = 0;
							index < labelCandidateCount; ++index)
						{
							const auto& candidate = labelCandidates[index];
							if (!candidate.layout
								|| candidate.opacity <= 0.000001)
								continue;
							if (auto labelBrush = contentRenderer.GetFrameSolidColorBrush(
								barDeviceContext, tickColor,
								candidate.opacity))
							{
								(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawTextLayout(
									candidate.origin, candidate.layout,
									labelBrush,
									D2D1_DRAW_TEXT_OPTIONS_CLIP);
							}
						}

						if (selectionProgress > 0.000001)
						{
							if (auto centerBrush =
								contentRenderer.GetFrameSolidColorBrush(
									barDeviceContext, centerColor,
									fineDialOpacity * selectionProgress))
							{
								double centerLength =
								(BarThicknessFineDialMajorTickLengthDip + 3.0)
								* panelAnimationScale;
							(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->DrawLine(
								D2D1::Point2F(
									static_cast<FLOAT>(dialCenterX * uiZoom),
									static_cast<FLOAT>((dialCenterY
										- centerLength / 2.0) * uiZoom)),
								D2D1::Point2F(
									static_cast<FLOAT>(dialCenterX * uiZoom),
									static_cast<FLOAT>((dialCenterY
										+ centerLength / 2.0) * uiZoom)),
								centerBrush, max(1.0F,
									static_cast<FLOAT>(1.6
										* panelAnimationScale * uiZoom)));

								if (auto selector =
								penPreview.GetThicknessFineDialSelectorGeometry(contentRenderer, barDeviceContext))
							{
								D2D1_MATRIX_3X2_F originalTransform;
								barDeviceContext->GetTransform(
									&originalTransform);
								FLOAT selectorIntroScale = static_cast<FLOAT>(
									0.86 + 0.14 * selectionProgress);
								FLOAT selectorWidth = static_cast<FLOAT>(
									BarThicknessFineDialSelectorWidthDip
									* panelAnimationScale * uiZoom)
									* selectorIntroScale;
								FLOAT selectorHeight = static_cast<FLOAT>(
									BarThicknessFineDialSelectorHeightDip
									* panelAnimationScale * uiZoom)
									* selectorIntroScale;
								FLOAT selectorGap = static_cast<FLOAT>(
									(centerLength / 2.0 + 2.0
										* panelAnimationScale) * uiZoom);
								FLOAT centerXPixel = static_cast<FLOAT>(
									dialCenterX * uiZoom);
								FLOAT centerYPixel = static_cast<FLOAT>(
									dialCenterY * uiZoom);
								barDeviceContext->SetTransform(
									D2D1::Matrix3x2F::Scale(
										selectorWidth, selectorHeight)
									* D2D1::Matrix3x2F::Translation(
										centerXPixel,
										centerYPixel - selectorGap
											- selectorHeight)
									* originalTransform);
								(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->FillGeometry(
									selector, centerBrush);
								barDeviceContext->SetTransform(
									D2D1::Matrix3x2F::Scale(
										selectorWidth, -selectorHeight)
									* D2D1::Matrix3x2F::Translation(
										centerXPixel,
										centerYPixel + selectorGap
											+ selectorHeight)
									* originalTransform);
								(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(barDeviceContext), barDeviceContext)->FillGeometry(
									selector, centerBrush);
								barDeviceContext->SetTransform(
									originalTransform);
								}
							}
						}
					}
				}
			}

			struct ThicknessButtonRender
			{
				BarUISetShapeEnum shape;
				BarUISetWordEnum numberWord;
				UiValueClass* pressScale;
				int presetIndex;
			};
			const ThicknessButtonRender thicknessButtons[] =
			{
				{ BarUISetShapeEnum::DrawAttributeBar_ThicknessFine,
					BarUISetWordEnum::DrawAttributeBar_ThicknessFineNumber,
					feedback[DrawAttributeControlId::ThicknessFine].scale, 0 },
				{ BarUISetShapeEnum::DrawAttributeBar_ThicknessMedium,
					BarUISetWordEnum::DrawAttributeBar_ThicknessMediumNumber,
					feedback[DrawAttributeControlId::ThicknessMedium].scale, 1 },
				{ BarUISetShapeEnum::DrawAttributeBar_ThicknessCoarse,
					BarUISetWordEnum::DrawAttributeBar_ThicknessCoarseNumber,
					feedback[DrawAttributeControlId::ThicknessCoarse].scale, 2 },
				{ BarUISetShapeEnum::DrawAttributeBar_ThicknessAdjust,
					BarUISetWordEnum::DrawAttributeBar_ThicknessDisplay,
					feedback[DrawAttributeControlId::ThicknessAdjust].scale, -1 },
			};
			double displayedThickness = paint.thicknessDip;
			for (const auto& button : thicknessButtons)
			{
					if (!DrawItem(button.shape)) continue;
				auto shape = parts.shapes[button.shape];
					UiInheritClass shapeInherit =
						shape->Inherit(TopLeft, *panel);
		bool presetButton = button.presetIndex >= 0;
					auto numberWord = presetButton
						? parts.words[button.numberWord] : nullptr;
						bool adjustVisible =
		paint.adjustVisible;
				double presetNumberProgress = clamp(static_cast<double>(
					paint.numberProgress),
					0.0, 1.0);
				// 数字和圆形共用一条交叉进度；数字内容由状态侧锁存。
				bool presetVisualTransition = presetButton
					&& !paint.numberStable;
				double buttonOpacity = presetButton
					? static_cast<double>(numberWord->pct.val)
					: (adjustVisible ? contentOpacity : 0.0);
				// 圆点读取 Shape 的当前边框色，跟随图标色到青色的已有颜色动画。
				COLORREF buttonColor = shape->frame.value().val;

				FixedButtonDrawOptions options;
				options.content = [&](UIRendering& renderer, ID2D1DeviceContext* dc,
					const ButtonVisualParts&, const ButtonVisualInheritance&)
				{
				if (!presetButton)
				{
					auto adjustSvg = parts.svgs[
						BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust];
					renderer.Svg(dc, *adjustSvg,
						adjustSvg->Inherit(Center, *shape));
				}
					else
					{
						// 数字可能只作为圆点透明度来源，也要刷新继承坐标供 dirty 计算使用。
						UiInheritClass numberInherit =
							numberWord->Inherit(TopLeft, *panel);
					// 两阶段交接：先完整收起旧视觉，再淡入新视觉，避免闪出半透明新内容。
				const auto presetOpacity =
					ResolveBarThicknessPresetOpacity(
						presetNumberProgress);
				double numberOpacity = buttonOpacity
						* presetOpacity.numberOpacity;
				double circleOpacity = buttonOpacity
						* presetOpacity.circleOpacity;
						numberWord->contentPct = numberOpacity;
						double lockedNumberDip =
							paint.numberDip[
								button.presetIndex];
						double circlePx = (std::max)(0.0, static_cast<double>(
							paint.circlePx[button.presetIndex]));
						if (numberOpacity > 0.000001)
						{
							// 淡出期间继续使用旧内容，避免先跳成新笔型数字。
							if (numberWord)
							{
								wstring numberText = Inkeys::UI::Bar::Detail::FormatWidthDipNumber(lockedNumberDip);
								numberWord->content.SetVal(numberText);
								numberWord->content.SetTar(numberText);
								numberWord->color.SetDirect(buttonColor);
								renderer.Word(dc, *numberWord,
									numberInherit,
									DWRITE_FONT_WEIGHT_BOLD,
									DWRITE_TEXT_ALIGNMENT_CENTER);
							}
						}
						if (circleOpacity > 0.000001)
						{
							ID2D1SolidColorBrush* buttonBrush =
								renderer.GetFrameSolidColorBrush(
									dc, buttonColor,
									circleOpacity);
							if (buttonBrush && uiZoom > 0.0f)
							{
								FLOAT centerX = static_cast<FLOAT>(
									(shapeInherit.x + shape->w.val / 2.0) * uiZoom);
								FLOAT centerY = static_cast<FLOAT>(
									(shapeInherit.y + shape->h.val / 2.0) * uiZoom);
								FLOAT innerDiameter = (std::max)(1.0f,
									static_cast<FLOAT>((std::min)(
										shape->w.val, shape->h.val) * uiZoom)
										- 8.0f * uiZoom);
								FLOAT diameter = (std::min)(
										static_cast<FLOAT>(circlePx
											* panelAnimationScale), innerDiameter);
								D2D1_ELLIPSE ellipse = D2D1::Ellipse(
									D2D1::Point2F(centerX, centerY),
									diameter / 2.0f, diameter / 2.0f);
								(Inkeys::UI::UI3::ObserveUi3SvgUnknownWrite(dc), dc)->FillEllipse(
									&ellipse, buttonBrush);
										if (!presetVisualTransition
											&& static_cast<FLOAT>(circlePx
											* panelAnimationScale) > innerDiameter)
										{
											// 填满时用黑白高对比数字展示四舍五入粗细。
											wstring numberText = Inkeys::UI::Bar::Detail::FormatWidthDipNumber(
												paint.presetDip[button.presetIndex]);
									numberWord->content.SetVal(numberText);
									numberWord->content.SetTar(numberText);
									numberWord->color.SetDirect(
										GetBarReadableTextColor(buttonColor));
									renderer.Word(dc, *numberWord,
										numberInherit,
										DWRITE_FONT_WEIGHT_BOLD,
										DWRITE_TEXT_ALIGNMENT_CENTER);
								}
							}
						}
					}
					return true;
				};
				DrawFixedButtonVisual(contentRenderer, barDeviceContext,
					{*shape, nullptr, nullptr, button.pressScale},
					{shapeInherit, UiInheritClass(0.0, 0.0), UiInheritClass(0.0, 0.0), std::nullopt},
					DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true, options);
			}

			wstring thicknessText =
				Inkeys::UI::Bar::Detail::FormatWidthDipDecimalText(
				paint.thicknessFormat,
				displayedThickness);
			thicknessDisplay->content.SetVal(thicknessText);
			thicknessDisplay->content.SetTar(thicknessText);
			if (!onlyItem) contentRenderer.Word(barDeviceContext, *thicknessDisplay,
				thicknessDisplayInherit,
				DWRITE_FONT_WEIGHT_NORMAL,
				DWRITE_TEXT_ALIGNMENT_LEADING);
		}
		contentRenderer.SetFrameDiffuseMaskGeometryScale(1.0);
	}

	std::shared_ptr<UiShapeClass> DrawAttributePenShape(DrawAttributeParts parts, PenModeSelectEnum mode)
	{
		if (mode == PenModeSelectEnum::IdtPenHighlighter1)
			return parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_Highlight1];
		if (mode == PenModeSelectEnum::IdtPenSoftPen)
			return parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_SoftPen];
		if (mode == PenModeSelectEnum::IdtPenHardPen)
			return parts.shapes[
				BarUISetShapeEnum::DrawAttributeBar_Brush1];
		return nullptr;
	}
	DrawAttributePoint DeriveDrawAttributeExtension(DrawAttributeParts parts, const DrawAttributeTargetStyle& style,
		PenModeSelectEnum pen, double panelScale, bool interactive, const std::array<UiValueClass, 3>& extensionProgress,
		double contentOpacity, double lightMaterial)
	{
		auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		auto currentExtensionSlot = ResolveBarPenTypeExtensionSlot(
			ResolveBarThicknessPreviewVisualKind(
				pen, false));
		double currentExtensionProgress = currentExtensionSlot
			? static_cast<double>(extensionProgress[
				static_cast<size_t>(*currentExtensionSlot)].val)
			: 0.0;
		const auto extensionPresentation =
			ResolveBarPenTypeExtensionPresentation(
				interactive,
				currentExtensionProgress,
				contentOpacity);
		shared_ptr<UiShapeClass> selectedPenTypeShape =
			DrawAttributePenShape(parts, pen);
		const auto extensionAnchor = ResolveBarPenTypeExtensionAnchor(
			selectedPenTypeShape
				? static_cast<double>(selectedPenTypeShape->x.val)
				: BarDrawAttributePenTypeLeft * panelScale,
			selectedPenTypeShape
				? static_cast<double>(selectedPenTypeShape->y.val) : 0.0,
			BarDrawAttributePenTypeExtensionDividerX * panelScale);
		double triggerX = extensionAnchor.x;
		double triggerY = extensionAnchor.y;
		double triggerWidth = BarDrawAttributePenTypeExtensionWidth * panelScale;
		double triggerHeight = BarDrawAttributePenTypeButtonHeight * panelScale;
		auto extensionHit = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionHit];
		auto extensionDivider = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeExtensionDivider];
		auto extensionArrow = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_PenTypeExtensionArrow];
		auto SetLocalGeometry = [&](const shared_ptr<UiShapeClass>& shape,
			double x, double y, double width, double height)
		{
			shape->x.SetDirect(x);
			shape->y.SetDirect(y);
			shape->w.SetDirect(max(0.0, width));
			shape->h.SetDirect(max(0.0, height));
			if (shape->rw.has_value()) shape->rw->SetDirect(4.0 * panelScale);
			if (shape->rh.has_value()) shape->rh->SetDirect(4.0 * panelScale);
			if (shape->ft.has_value()) shape->ft->SetDirect(panelScale);
		};
		SetLocalGeometry(extensionHit, triggerX, triggerY,
			extensionPresentation.interactive ? triggerWidth : 0.0,
			extensionPresentation.interactive ? triggerHeight : 0.0);
		extensionHit->Inherit(UiInheritEnum::TopLeft, *panel);
		SetLocalGeometry(extensionDivider, triggerX, triggerY + BarDrawAttributeGap * panelScale,
			BarUiDividerWidth * panelScale,
			max(0.0, triggerHeight - BarDrawAttributeGap * 2.0 * panelScale));
		extensionDivider->rw->SetDirect(BarUiDividerRadius * panelScale);
		extensionDivider->rh->SetDirect(BarUiDividerRadius * panelScale);
		extensionDivider->Inherit(UiInheritEnum::TopLeft, *panel);
		extensionArrow->x.SetDirect(
			triggerX + (triggerWidth - 18.0 * panelScale) / 2.0);
		extensionArrow->y.SetDirect(
		triggerY + (triggerHeight - 18.0 * panelScale) / 2.0);
		extensionArrow->w.SetDirect(18.0 * panelScale);
		extensionArrow->h.SetDirect(18.0 * panelScale);
		extensionArrow->pct.SetDirect(extensionPresentation.opacity);
		extensionDivider->pct.SetDirect(0.30 * extensionPresentation.opacity);
		extensionDivider->frameLightPct->SetDirect(
			extensionPresentation.opacity);
		COLORREF extensionColor = ResolveBarPenTypeExtensionColor(
			selectedPenTypeShape && selectedPenTypeShape->frame.has_value()
				? static_cast<COLORREF>(selectedPenTypeShape->frame->val)
				: style.color(ThemeColorEnum::TextPrimary));
		const COLORREF extensionDividerColor = static_cast<COLORREF>(
			ThemeMaterial::MixColor(extensionColor,
				ThemeMaterial::LightColor(
					ThemeMaterial::ColorRole::Divider), lightMaterial));
		extensionArrow->color1.value().SetDirect(extensionColor);
		extensionDivider->fill->SetDirect(extensionDividerColor);
		extensionDivider->frame->SetDirect(extensionDividerColor);
		extensionArrow->Inherit(UiInheritEnum::TopLeft, *panel);

		return {triggerX, triggerY};
	}

	void PositionDrawAttributeThumb(DrawAttributeParts parts, const BarThicknessPreviewGeometry& previewGeometry,
		bool locked, double normalized, double scale, double opacity, double contentOpacity)
	{
		auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		const double panelScale = previewGeometry.panelScale;
		const double previewAreaHeight = max(0.0, previewGeometry.previewBottom - previewGeometry.previewTop);
		auto sliderHit = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderHit];
		auto sliderThumb = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderThumb];
		if (previewGeometry.valid)
		{
			// 命中框只覆盖预览区，明确排除粗细文字与按钮控制行。
			sliderHit->x.SetDirect(
				previewGeometry.previewLeft - panel->inhX);
			sliderHit->y.SetDirect(
				previewGeometry.previewTop - panel->inhY);
			sliderHit->w.SetDirect(
				previewGeometry.previewRight
					- previewGeometry.previewLeft);
			sliderHit->h.SetDirect(previewAreaHeight);
			sliderHit->pct.SetDirect(0.0);
			sliderHit->Inherit(UiInheritEnum::TopLeft, *panel);

		double baseThumbDiameter =
					BarThicknessSliderThumbDiameter * panelScale;
				double thumbTravel = max(0.0,
					previewGeometry.trackRight
						- previewGeometry.trackLeft
						- baseThumbDiameter);
				// 使用独立归一化动画值，笔形切换与快捷粗细都会平滑移动圆点。
				double thumbNormalized = clamp(
					normalized,
					0.0, 1.0);
				double thumbCenterX =
					previewGeometry.trackLeft
					+ baseThumbDiameter / 2.0
					+ thumbTravel * thumbNormalized;
			double thumbScale = max(0.0, scale);
			double thumbDiameter =
				baseThumbDiameter * thumbScale;
			sliderThumb->x.SetDirect(
				thumbCenterX - thumbDiameter / 2.0
					- panel->inhX);
			sliderThumb->y.SetDirect(
				ResolveDrawAttributeSliderCenterY(locked, previewGeometry)
					- thumbDiameter / 2.0 - panel->inhY);
			sliderThumb->w.SetDirect(thumbDiameter);
			sliderThumb->h.SetDirect(thumbDiameter);
			sliderThumb->pct.SetDirect(clamp(
				opacity
					* contentOpacity, 0.0, 1.0));
			sliderThumb->Inherit(
				UiInheritEnum::TopLeft, *panel);
		}
		else
		{
			sliderHit->w.SetDirect(0.0);
			sliderHit->h.SetDirect(0.0);
			sliderHit->pct.SetDirect(0.0);
			sliderThumb->w.SetDirect(0.0);
			sliderThumb->h.SetDirect(0.0);
			sliderThumb->pct.SetDirect(0.0);
		}
	}

	void SubmitDrawAttributeAdjustAngle(DrawAttributeParts parts, double previewSide, bool below, bool expanded, bool immediate)
	{
		auto thicknessAdjustArrow = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_ThicknessAdjust];
		bool thicknessOpensBelow = previewSide > 0.000001
			|| (abs(previewSide) <= 0.000001
				&& below);
		double thicknessCollapsedAngle = thicknessOpensBelow ? 180.0 : 0.0;
		double thicknessTargetAngle =
			expanded
				? 180.0 - thicknessCollapsedAngle
				: thicknessCollapsedAngle;
		if (immediate)
			thicknessAdjustArrow->angle.SetDirect(thicknessTargetAngle);
		else thicknessAdjustArrow->angle.SetTar(
			thicknessTargetAngle, UiDefaultOperationDur);
	}

	double DrawAttributePreviewCapacity(double zoom)
	{
		return (BarDrawAttributeThicknessHeight - BarDrawAttributeThicknessControlHeight
			- BarUiDividerWidth - BarDrawAttributeGap * 2.0) * max(0.0, zoom);
	}

	void DeriveDrawAttributeOverflowBadge(DrawAttributeParts parts, const BarThicknessPreviewGeometry& preview,
		double contentOpacity, double progress, bool overflowInteractive)
	{
		const auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		const auto region = parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessSelect];
		const auto panelScale = preview.panelScale;
		const auto previewSide = preview.previewSide;
		const auto previewTop = preview.previewTop;
		const auto previewAreaHeight = max(0.0, preview.previewBottom - previewTop);
		auto SetSurfaceDerived = [&](const shared_ptr<UiShapeClass>& shape,
			double x, double y, double width, double height, double opacity)
			{
				shape->x.SetDirect(x);
				shape->y.SetDirect(y);
				shape->w.SetDirect(max(0.0, width));
				shape->h.SetDirect(max(0.0, height));
				if (shape->rw.has_value())
					shape->rw->SetDirect(4.0 * panelScale);
				if (shape->rh.has_value())
					shape->rh->SetDirect(4.0 * panelScale);
				if (shape->ft.has_value())
					shape->ft->SetDirect(panelScale);
				shape->pct.SetDirect(
					BarThicknessTooltipFillOpacity * opacity);
				if (shape->framePct.has_value())
					shape->framePct->SetDirect(
						BarThicknessTooltipFrameOpacity * opacity);
				if (shape->frameLightPct.has_value())
					shape->frameLightPct->SetDirect(opacity);
			};
		auto SetHitDerived = [&](const shared_ptr<UiShapeClass>& shape,
			double x, double y, double size, bool clearVisual = true)
			{
				shape->x.SetDirect(x);
				shape->y.SetDirect(y);
				shape->w.SetDirect(max(0.0, size));
				shape->h.SetDirect(max(0.0, size));
				if (clearVisual) shape->pct.SetDirect(0.0);
			};
		double badgeLowerProgress =
			clamp((previewSide + 1.0) / 2.0, 0.0, 1.0);
		double badgeHeight = BarThicknessTooltipBadgeHeight * panelScale;
		double badgeTopAtUpperEdge = previewTop
			+ BarDrawAttributeGap * panelScale;
		double badgeTopAtLowerEdge = previewTop + previewAreaHeight
			- (BarDrawAttributeGap * panelScale + badgeHeight);
		double badgeTop = badgeTopAtUpperEdge
			+ (badgeTopAtLowerEdge - badgeTopAtUpperEdge)
				* badgeLowerProgress;

		double badgeMargin =
		BarDrawAttributeThicknessContentInset * panelScale;
		double overflowOpacity = contentOpacity
			* clamp(progress, 0.0, 1.0);
		double overflowBadgeW =
			BarThicknessTooltipBadgeHeight * panelScale;
		double overflowBadgeX = region->x.val + region->w.val
			- badgeMargin - overflowBadgeW;
		double overflowBadgeY = badgeTop - panel->inhY;
		auto overflowBadge = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowBadge];
		SetSurfaceDerived(overflowBadge,
			overflowBadgeX, overflowBadgeY,
			overflowBadgeW, overflowBadgeW, overflowOpacity);
		overflowBadge->Inherit(UiInheritEnum::TopLeft, *panel);

		double overflowInfoX = overflowBadgeX
			+ (BarThicknessTooltipBadgeHeight
				- BarThicknessTooltipIconSize) / 2.0 * panelScale;
		double overflowInfoY = overflowBadgeY
			+ (BarThicknessTooltipBadgeHeight
				- BarThicknessTooltipIconSize) / 2.0 * panelScale;
		auto overflowInfo = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_ThicknessOverflowInfo];
		overflowInfo->x.SetDirect(overflowInfoX);
		overflowInfo->y.SetDirect(overflowInfoY);
		overflowInfo->w.SetDirect(
			BarThicknessTooltipIconSize * panelScale);
		overflowInfo->h.SetDirect(
			BarThicknessTooltipIconSize * panelScale);
		overflowInfo->pct.SetDirect(overflowOpacity);
		auto overflowInfoHit = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoHit];
		double overflowTooltipHitPadding =
			BarThicknessTooltipHitPadding * panelScale;
		SetHitDerived(overflowInfoHit,
			overflowInfoX - overflowTooltipHitPadding,
			overflowInfoY - overflowTooltipHitPadding,
			(BarThicknessTooltipIconSize
				+ BarThicknessTooltipHitPadding * 2.0) * panelScale);
		// Slider 目标建立后立即撤销命中，视觉仍按现有曲线完成退场。
		if (!overflowInteractive || overflowOpacity <= 0.000001)
		{
			overflowInfoHit->x.SetDirect(overflowInfoX
				+ BarThicknessTooltipIconSize * panelScale / 2.0);
			overflowInfoHit->y.SetDirect(overflowInfoY
				+ BarThicknessTooltipIconSize * panelScale / 2.0);
			overflowInfoHit->w.SetDirect(0.0);
			overflowInfoHit->h.SetDirect(0.0);
		}
		overflowInfoHit->Inherit(UiInheritEnum::TopLeft, *panel);
	}

	void DrawAttributeOverflowBadge(DrawAttributeParts parts, UIRendering& contentRenderer,
		ID2D1DeviceContext* barDeviceContext, UiValueClass* press)
	{
		using enum UiInheritEnum;
		const auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		auto overflowBadge = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowBadge];
		auto overflowInfo = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_ThicknessOverflowInfo];
		auto overflowFeedback = parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowInfoFeedback];
		FixedButtonDrawOptions overflowOptions;
		overflowOptions.underlay = [&](UIRendering& renderer, ID2D1DeviceContext* dc,
			const ButtonVisualParts&, const ButtonVisualInheritance&)
		{
			return renderer.Shape(dc, *overflowBadge, overflowBadge->Inherit(TopLeft, *panel));
		};
		DrawAttributeFeedbackButton(contentRenderer, barDeviceContext, {*overflowFeedback, overflowInfo.get(), nullptr, press},
			{overflowFeedback->Inherit(TopLeft, *panel), overflowInfo->Inherit(TopLeft, *panel),
				UiInheritClass(0.0, 0.0), std::nullopt}, overflowInfo->pct.val, overflowOptions);
	}

	DrawAttributeWidthPopupGeometry DeriveDrawAttributeWidthPopup(DrawAttributeParts parts,
		const BarThicknessPreviewGeometry& previewGeometry, const DrawAttributeWidthPopupInput& in,
		UIRendering& measure, std::wstring& measuredText, D2D1_SIZE_F& measuredSize,
		UiValueClass& insideProgress, const std::function<void(UiValueClass&)>& advanceInside)
	{
		DrawAttributeWidthPopupGeometry geometry;
		const auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		const auto sliderThumb = parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderThumb];
		const double panelScale = previewGeometry.panelScale;
		double popupScale = max(0.0, static_cast<double>(
			in.scale));
		double fineDialProgress = clamp(static_cast<double>(
			in.fineDialProgress), 0.0, 1.0);
		auto popupSurface = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupSurface];
		auto popupCircle = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupCircle];
		auto popupNumber = parts.words[
			BarUISetWordEnum::DrawAttributeBar_ThicknessPreviewPopupNumber];
		if (previewGeometry.valid && popupScale > 0.000001
			&& sliderThumb->w.val > 0.0 && sliderThumb->h.val > 0.0)
		{
			const auto previewTextDip = Inkeys::UI::Bar::Detail::FormatWidthDipDecimal(
				in.widthDip);
			// 整数未变化时复用 DWrite 测量，稳定帧不重复创建 TextLayout。
			if (previewTextDip != measuredText)
			{
				measuredText =
					previewTextDip;
				measuredSize = measure.MeasureText(
					measuredText,
					BarThicknessPreviewNumberFontSize,
					DWRITE_FONT_WEIGHT_BOLD);
			}
			const wstring& previewText =
				measuredText;
			const D2D1_SIZE_F& previewTextSize =
				measuredSize;
			double textWidth = max(1.0,
				static_cast<double>(previewTextSize.width));
			double textHeight = max(1.0,
				static_cast<double>(previewTextSize.height));
			double circleDiameter = max(0.0,
				static_cast<double>(in.widthDip)
					* in.systemScale
					/ max(0.000001,
						static_cast<double>(in.zoom)));
			bool numberFitsInside = circleDiameter
				>= max(textWidth, textHeight)
					+ BarThicknessPreviewNumberInset * 2.0;
			insideProgress.SetTar(
				numberFitsInside ? 1.0 : 0.0,
				BarThicknessPreviewNumberAnimationDur);
			if (!insideProgress.IsSame())
				advanceInside(insideProgress);
			double numberInsideProgress = clamp(static_cast<double>(
				insideProgress.val),
				0.0, 1.0);
			double contentHeight = max(circleDiameter, textHeight);
			double circleTop = (contentHeight - circleDiameter) / 2.0;
			double outsideNumberCenterX = circleDiameter
				+ BarThicknessPreviewNumberGap + textWidth / 2.0;
			double insideNumberCenterX = circleDiameter / 2.0;
			double numberCenterX = outsideNumberCenterX
				+ (insideNumberCenterX - outsideNumberCenterX)
					* numberInsideProgress;
			double numberLeft = numberCenterX - textWidth / 2.0;
			double contentLeft = min(0.0, numberLeft);
			double contentRight = max(circleDiameter,
				numberLeft + textWidth);
			double popupWidth = contentRight - contentLeft
				+ BarThicknessPreviewPopupPadding * 2.0;
			double popupHeight = contentHeight
				+ BarThicknessPreviewPopupPadding * 2.0;

			UiInheritClass thumbInherit = sliderThumb->Inherit(
				UiInheritEnum::TopLeft, *panel);
			double anchorX = thumbInherit.x + sliderThumb->w.val / 2.0;
			double anchorY = thumbInherit.y + sliderThumb->h.val / 2.0;
			double thumbRadius = min(
				sliderThumb->w.val, sliderThumb->h.val) / 2.0;
			// 浮窗贴着 Thumb 外侧留 10 DIP，可与属性面板局部重叠。
			double sliderTargetCenterY = anchorY + previewGeometry.previewSide
				* (thumbRadius + BarThicknessPreviewPopupThumbGap
					+ popupHeight / 2.0);

			// Slider 端继续使用既有 pen-type safe bound；FineDial 端不读取该边界。
			double sliderTargetCenterX = anchorX;
			if (fineDialProgress < 0.999999)
			{
				double penTypeSafeRight = numeric_limits<double>::infinity();
				auto IncludePenTypeLeft = [&](const auto& widget)
					{
						if (!widget || widget->w.val <= 0.0
							|| widget->h.val <= 0.0)
							return;
						UiInheritClass inherit = widget->Inherit(
							UiInheritEnum::TopLeft, *panel);
						penTypeSafeRight = min(penTypeSafeRight,
							static_cast<double>(inherit.x)
								- BarThicknessPreviewAvoidGap);
					};
				IncludePenTypeLeft(parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_Brush1]);
				IncludePenTypeLeft(parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_Highlight1]);
				IncludePenTypeLeft(parts.shapes[
					BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu]);
				if (!isfinite(penTypeSafeRight))
					penTypeSafeRight = panel->inhX
						+ BarDrawAttributePenTypeLeft * panelScale
						- BarThicknessPreviewAvoidGap;
				sliderTargetCenterX = min(anchorX,
					penTypeSafeRight - popupWidth / 2.0);
				double safePopupScale = max(0.000001, popupScale);
				double maxRenderedCenterX = anchorX
					+ (penTypeSafeRight - anchorX) / safePopupScale
					- popupWidth / 2.0;
				sliderTargetCenterX = min(
					sliderTargetCenterX, maxRenderedCenterX);
			}

			double fineTargetCenterX =
				(previewGeometry.trackLeft + previewGeometry.trackRight) / 2.0;
			// 以连续 previewSide 穿过换边中点，避免 Popup 在上下端点间跳跃。
			double panelCenterY = panel->inhY + panel->h.val / 2.0;
			double fineTargetCenterY = panelCenterY
				+ previewGeometry.previewSide
					* (panel->h.val / 2.0
						+ BarThicknessFineDialPopupPanelGapDip * panelScale
						+ popupHeight / 2.0);
			double targetCenterX = sliderTargetCenterX
				+ (fineTargetCenterX - sliderTargetCenterX)
					* fineDialProgress;
			double targetCenterY = sliderTargetCenterY
				+ (fineTargetCenterY - sliderTargetCenterY)
					* fineDialProgress;
			// FineDial 端仅保留窗口边界保护，外侧间隙不再受笔型区域挤压。
			double logicalWindowWidth = static_cast<double>(in.windowWidth)
				/ max(0.000001, static_cast<double>(in.zoom));
			double logicalWindowHeight = static_cast<double>(in.windowHeight)
				/ max(0.000001, static_cast<double>(in.zoom));
			targetCenterX = clamp(targetCenterX,
				popupWidth / 2.0,
				max(popupWidth / 2.0,
					logicalWindowWidth - popupWidth / 2.0));
			targetCenterY = clamp(targetCenterY,
				popupHeight / 2.0,
				max(popupHeight / 2.0,
					logicalWindowHeight - popupHeight / 2.0));
			double popupPivotX = anchorX;
			double popupPivotY = anchorY;
			if (in.exitLatched)
			{
				popupPivotX = in.exitCenter.x;
				popupPivotY = in.exitCenter.y;
				double retargetProgress =
					in.targetVisible
					? clamp(static_cast<double>(
						in.retargetProgress),
						0.0, 1.0)
					: 0.0;
				// 退出固定完整 Popup 中心；快速反转再从该中心连续移向新目标。
				targetCenterX = popupPivotX
					+ (targetCenterX - popupPivotX) * retargetProgress;
				targetCenterY = popupPivotY
					+ (targetCenterY - popupPivotY) * retargetProgress;
			}
			double targetLeft = targetCenterX - popupWidth / 2.0;
			double targetRight = targetCenterX + popupWidth / 2.0;
			double targetTop = targetCenterY - popupHeight / 2.0;
			double targetBottom = targetCenterY + popupHeight / 2.0;
			double animatedLeft = popupPivotX
				+ (targetLeft - popupPivotX) * popupScale;
			double animatedTop = popupPivotY
				+ (targetTop - popupPivotY) * popupScale;
			double animatedRight = popupPivotX
				+ (targetRight - popupPivotX) * popupScale;
			double animatedBottom = popupPivotY
				+ (targetBottom - popupPivotY) * popupScale;
			double popupOpacity = clamp(popupScale, 0.0, 1.0);

			popupSurface->x.SetDirect(animatedLeft - panel->inhX);
			popupSurface->y.SetDirect(animatedTop - panel->inhY);
			popupSurface->w.SetDirect(max(0.0, animatedRight - animatedLeft));
			popupSurface->h.SetDirect(max(0.0, animatedBottom - animatedTop));
			popupSurface->rw->SetDirect(4.0 * popupScale);
			popupSurface->rh->SetDirect(4.0 * popupScale);
			popupSurface->ft->SetDirect(popupScale);
			popupSurface->fill->SetDirect(
				GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface));
			popupSurface->frame->SetDirect(
				GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::SurfaceFrame));
			popupSurface->pct.SetDirect(
				BarDrawAttributeSurfaceOpacity * popupOpacity);
			popupSurface->framePct->SetDirect(
				BarThicknessTooltipFrameOpacity * popupOpacity);
			popupSurface->frameLightPct->SetDirect(popupOpacity);
			popupSurface->Inherit(UiInheritEnum::TopLeft, *panel);

			double circleTargetLeft = targetLeft
				+ BarThicknessPreviewPopupPadding - contentLeft;
			double circleTargetTop = targetTop
				+ BarThicknessPreviewPopupPadding + circleTop;
			double circleAnimatedLeft = popupPivotX
				+ (circleTargetLeft - popupPivotX) * popupScale;
			double circleAnimatedTop = popupPivotY
				+ (circleTargetTop - popupPivotY) * popupScale;
			popupCircle->x.SetDirect(circleAnimatedLeft - panel->inhX);
			popupCircle->y.SetDirect(circleAnimatedTop - panel->inhY);
			popupCircle->w.SetDirect(circleDiameter * popupScale);
			popupCircle->h.SetDirect(circleDiameter * popupScale);
			popupCircle->rw->SetDirect(circleDiameter * popupScale / 2.0);
			popupCircle->rh->SetDirect(circleDiameter * popupScale / 2.0);
			// 粗细圆点跟随主栏图标角色，并沿主题材质权重连续换色。
			const double lightWeight = ThemeMaterial::ClampWeight(
				in.lightMaterial);
			const COLORREF popupCircleColor = MixUiColor(
				GetThemeColor(ThemeModeEnum::Dark,
					ThemeColorEnum::IconPrimary),
				GetThemeColor(ThemeModeEnum::Light,
					ThemeColorEnum::IconPrimary),
				lightWeight);
			popupCircle->fill->SetDirect(popupCircleColor);
			popupCircle->pct.SetDirect(popupOpacity);
			popupCircle->Inherit(UiInheritEnum::TopLeft, *panel);

			double numberTargetLeft = targetLeft
				+ BarThicknessPreviewPopupPadding
				+ numberLeft - contentLeft;
			double numberTargetTop = targetTop
				+ BarThicknessPreviewPopupPadding
				+ (contentHeight - textHeight) / 2.0;
			popupNumber->w.SetDirect(textWidth);
			popupNumber->h.SetDirect(textHeight);
			popupNumber->size.SetDirect(
				BarThicknessPreviewNumberFontSize);
			popupNumber->content.SetVal(previewText);
			popupNumber->content.SetTar(previewText);
			// 数字的内外颜色都用同一材质权重插值，避免过渡中突然翻转黑白。
			const COLORREF popupNumberOutsideColor = MixUiColor(
				GetThemeColor(ThemeModeEnum::Dark,
					ThemeColorEnum::TextPrimary),
				GetThemeColor(ThemeModeEnum::Light,
					ThemeColorEnum::TextPrimary),
				lightWeight);
			const COLORREF popupNumberInsideColor = MixUiColor(
				GetBarReadableTextColor(GetThemeColor(ThemeModeEnum::Dark,
					ThemeColorEnum::IconPrimary)),
				GetBarReadableTextColor(GetThemeColor(ThemeModeEnum::Light,
					ThemeColorEnum::IconPrimary)),
				lightWeight);
			popupNumber->color.SetDirect(MixUiColor(
				popupNumberOutsideColor, popupNumberInsideColor,
				numberInsideProgress));
			popupNumber->pct.SetDirect(popupOpacity);

			geometry.numberRect = D2D1::RectF(
				static_cast<FLOAT>(numberTargetLeft),
				static_cast<FLOAT>(numberTargetTop),
				static_cast<FLOAT>(numberTargetLeft + textWidth),
				static_cast<FLOAT>(numberTargetTop + textHeight));
			geometry.pivot = D2D1::Point2F(
				static_cast<FLOAT>(popupPivotX),
				static_cast<FLOAT>(popupPivotY));
			geometry.scale = popupScale;
			geometry.valid = true;
			geometry.center = D2D1::Point2F(
				static_cast<FLOAT>((animatedLeft + animatedRight) / 2.0),
				static_cast<FLOAT>((animatedTop + animatedBottom) / 2.0));

		}
		else
		{

			popupSurface->pct.SetDirect(0.0);
			popupSurface->framePct->SetDirect(0.0);
			popupSurface->frameLightPct->SetDirect(0.0);
			popupSurface->w.SetDirect(0.0);
			popupSurface->h.SetDirect(0.0);
			popupCircle->pct.SetDirect(0.0);
			popupCircle->w.SetDirect(0.0);
			popupCircle->h.SetDirect(0.0);
			popupNumber->pct.SetDirect(0.0);
		}
		return geometry;
	}

	void DrawAttributeWidthPopup(DrawAttributeParts parts, const DrawAttributeWidthPopupGeometry& geometry,
		double targetScale, double duration, double zoom, UIRendering& contentRenderer,
		ID2D1DeviceContext* barDeviceContext, RECT* bounds)
	{
		using enum UiInheritEnum;
		const auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		auto popupSurface = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupSurface];
		auto popupCircle = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupCircle];
		auto popupNumber = parts.words[
			BarUISetWordEnum::DrawAttributeBar_ThicknessPreviewPopupNumber];
		if (geometry.valid)
		{
			double popupScale = max(0.000001,
				geometry.scale);
			// 以完整 Surface 几何归一 PointLight mask，回弹期间第三光亮度保持连续。
			contentRenderer.SetFrameDiffuseMaskGeometryScale(1.0 / popupScale);
			contentRenderer.Shape(barDeviceContext, *popupSurface,
				popupSurface->Inherit(TopLeft, *panel), bounds, false);
			contentRenderer.SetFrameDiffuseMaskGeometryScale(1.0);
			contentRenderer.Shape(barDeviceContext, *popupCircle,
				popupCircle->Inherit(TopLeft, *panel), bounds, false);

			D2D1_MATRIX_3X2_F originalTransform;
			barDeviceContext->GetTransform(&originalTransform);
			barDeviceContext->SetTransform(
				D2D1::Matrix3x2F::Scale(
					static_cast<FLOAT>(popupScale),
					static_cast<FLOAT>(popupScale),
					D2D1::Point2F(
						geometry.pivot.x
							* static_cast<FLOAT>(zoom),
						geometry.pivot.y
							* static_cast<FLOAT>(zoom)))
				* originalTransform);
			UIRendering::FontTargetScope fontPopup(contentRenderer,targetScale,
				duration);
			// 数字保持原始整体变换轨迹，字号修正只追随其静止目标。
			contentRenderer.Word(barDeviceContext, *popupNumber,
				UiInheritClass(
					geometry.numberRect.left,
					geometry.numberRect.top),
				DWRITE_FONT_WEIGHT_BOLD,
				DWRITE_TEXT_ALIGNMENT_CENTER);
			barDeviceContext->SetTransform(originalTransform);
		}
	}

	DrawAttributeHelpParts GetDrawAttributeHelpParts(DrawAttributeParts parts, bool annotation)
	{
		return {
			parts.shapes[annotation ? BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopup
				: BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopup].get(),
			parts.words[annotation ? BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationPopupText
				: BarUISetWordEnum::DrawAttributeBar_ThicknessOverflowPopupText].get(),
			parts.words[annotation ? BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationPopupBody
				: BarUISetWordEnum::DrawAttributeBar_ThicknessOverflowPopupBody].get(),
			parts.shapes[annotation ? BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopupCloseHit
				: BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopupCloseHit].get(),
			parts.svgs[annotation ? BarUISetSvgEnum::DrawAttributeBar_ThicknessAnnotationPopupClose
				: BarUISetSvgEnum::DrawAttributeBar_ThicknessOverflowPopupClose].get()};
	}

	DrawAttributeHelpSize ResolveDrawAttributeHelpSize(D2D1_SIZE_F titleSize, D2D1_SIZE_F bodySize)
	{
		return {std::ceil((std::max)(titleSize.width, bodySize.width)) + BarThicknessTooltipPadding * 2.0 + BarThicknessTooltipCloseReserve,
			std::ceil(titleSize.height + BarThicknessTooltipLineGap + bodySize.height) + BarThicknessTooltipPadding * 2.0,
			titleSize.height, bodySize.height};
	}

	DrawAttributeHelpLayout ResolveDrawAttributeHelpLayout(double anchorX, double anchorY, DrawAttributeHelpSize size,
		double progress, double expandedProgress, double outwardDirection,
		double panelScale, std::optional<DrawAttributePoint> windowSize)
	{
		const double scale = (std::max)(0.0, progress) * expandedProgress;
		double targetLeft = anchorX - size.width / 2.0;
		// 浮窗完整落在徽标外侧，再按实栏的工作区夹取。
		const double targetCenterY = anchorY + outwardDirection
			* (BarThicknessTooltipBadgeHeight / 2.0 * panelScale + BarThicknessTooltipPopupGap + size.height / 2.0);
		double targetTop = targetCenterY - size.height / 2.0;
		if (windowSize)
		{
			targetLeft = std::clamp(targetLeft, BarDrawAttributeGap, (std::max)(BarDrawAttributeGap, windowSize->x - BarDrawAttributeGap - size.width));
			targetTop = std::clamp(targetTop, BarDrawAttributeGap, (std::max)(BarDrawAttributeGap, windowSize->y - BarDrawAttributeGap - size.height));
		}
		return {anchorX, anchorY, targetLeft, targetTop, size, scale, std::clamp(scale, 0.0, 1.0)};
	}

	DrawAttributeBox DrawAttributeHelpBounds(const DrawAttributeHelpLayout& layout)
	{
		const double scale = (std::max)(0.0, layout.progress);
		return {layout.anchorX + (layout.targetLeft - layout.anchorX) * scale,
			layout.anchorY + (layout.targetTop - layout.anchorY) * scale,
			layout.size.width * scale, layout.size.height * scale};
	}

	void ApplyDrawAttributeHelpLayout(DrawAttributeHelpParts parts, const DrawAttributeHelpLayout& layout,
		UiShapeClass& panel, bool closeVisible)
	{
		double scale = (std::max)(0.0, layout.progress);
		const auto [absoluteX, absoluteY, width, height] = DrawAttributeHelpBounds(layout);
		double localX = absoluteX - panel.inhX;
		double localY = absoluteY - panel.inhY;
		auto popup = parts.popup;
		popup->x.SetDirect(localX);
		popup->y.SetDirect(localY);
		popup->w.SetDirect((std::max)(0.0, width));
		popup->h.SetDirect((std::max)(0.0, height));
		popup->pct.SetDirect(BarThicknessTooltipFillOpacity * layout.opacity);
		if (popup->framePct) popup->framePct->SetDirect(BarThicknessTooltipFrameOpacity * layout.opacity);
		if (popup->frameLightPct) popup->frameLightPct->SetDirect(layout.opacity);
		// 浮窗从叹号弹性展开时，圆角和边框也按自身比例等比生长。
		if (popup->rw.has_value())
			popup->rw->SetDirect(4.0 * scale);
		if (popup->rh.has_value())
			popup->rh->SetDirect(4.0 * scale);
		if (popup->ft.has_value())
			popup->ft->SetDirect(scale);
		popup->Inherit(UiInheritEnum::TopLeft, panel);

		double padding =
			BarThicknessTooltipPadding * scale;
		double contentWidth = (std::max)(0.0,
			width - (BarThicknessTooltipPadding * 2.0
				+ BarThicknessTooltipCloseReserve) * scale);
		auto title = parts.title;
		title->x.SetDirect(localX + padding);
		title->y.SetDirect(localY + padding);
		title->w.SetDirect(contentWidth);
		title->h.SetDirect(layout.size.titleHeight * scale);
		title->size.SetDirect(
			BarThicknessTooltipTitleFontSize * scale);
		title->pct.SetDirect(layout.opacity);
		title->Inherit(UiInheritEnum::TopLeft, panel);

		auto body = parts.body;
		body->x.SetDirect(localX + padding);
		body->y.SetDirect(localY + padding
			+ (layout.size.titleHeight
				+ BarThicknessTooltipLineGap) * scale);
		body->w.SetDirect(contentWidth);
		body->h.SetDirect(layout.size.bodyHeight * scale);
		body->size.SetDirect(
			BarThicknessTooltipBodyFontSize * scale);
		body->pct.SetDirect(layout.opacity);
		body->Inherit(UiInheritEnum::TopLeft, panel);

		double closeButtonSize = BarThicknessTooltipCloseButtonSize * scale;
		double closeIconSize = BarThicknessTooltipIconSize * scale;
		double closeX =
			localX + width - padding - closeButtonSize;
		double closeY = localY + padding;
		auto closeHit = parts.closeHit;
		closeHit->x.SetDirect(closeX);
		closeHit->y.SetDirect(closeY);
		closeHit->w.SetDirect((std::max)(0.0, closeButtonSize));
		closeHit->h.SetDirect((std::max)(0.0, closeButtonSize));
		if (closeHit->rw.has_value())
			closeHit->rw->SetDirect(4.0 * scale);
		if (closeHit->rh.has_value())
			closeHit->rh->SetDirect(4.0 * scale);
		closeHit->Inherit(UiInheritEnum::TopLeft, panel);
		auto closeSvg = parts.closeSvg;
		closeSvg->x.SetDirect(closeX
			+ (closeButtonSize - closeIconSize) / 2.0);
		closeSvg->y.SetDirect(closeY
			+ (closeButtonSize - closeIconSize) / 2.0);
		closeSvg->w.SetDirect(closeIconSize);
		closeSvg->h.SetDirect(closeIconSize);
		closeSvg->pct.SetDirect(
			closeVisible ? layout.opacity : 0.0);
		closeSvg->Inherit(UiInheritEnum::TopLeft, panel);
	}

	void DrawAttributeHelp(DrawAttributeHelpParts parts, Panel& tooltipPanel, UiShapeClass& panel,
		const UiShapeClass& anchorBadge, UiValueClass& closePressScale, const UiValueClass& popupProgress,
		double frameZoom, UIRendering& contentRenderer, ID2D1DeviceContext* barDeviceContext, RECT* bounds)
	{
		auto popup = parts.popup;
		auto popupTitle = parts.title;
		auto popupBody = parts.body;
		auto closeHit = parts.closeHit;
		auto closeSvg = parts.closeSvg;
		UiInheritClass popupInherit =
			popup->Inherit(UiInheritEnum::TopLeft, panel);
		double popupGeometryScale = popup->rw.has_value()
			? popup->rw->val / 4.0 : 1.0;
		if (!isfinite(popupGeometryScale)
			|| popupGeometryScale <= 0.000001)
			popupGeometryScale = 1.0;
		contentRenderer.SetFrameDiffuseMaskGeometryScale(
			1.0 / popupGeometryScale);
		tooltipPanel.BindFrame(*popup);
		tooltipPanel.DrawFrame(contentRenderer, barDeviceContext,
			popupInherit, bounds, false);
		contentRenderer.SetFrameDiffuseMaskGeometryScale(1.0);

		UiInheritClass titleInherit =
			popupTitle->Inherit(UiInheritEnum::TopLeft, panel);
		UiInheritClass bodyInherit =
			popupBody->Inherit(UiInheritEnum::TopLeft, panel);
		UiInheritClass closeHitInherit =
			closeHit->Inherit(UiInheritEnum::TopLeft, panel);
		UiInheritClass closeInherit =
			closeSvg->Inherit(UiInheritEnum::TopLeft, panel);
		if (popup->pct.val <= 0.0
			|| popupGeometryScale <= 0.000001)
			return;

		double anchorX = anchorBadge.inhX
			+ anchorBadge.w.val / 2.0;
		double anchorY = anchorBadge.inhY
			+ anchorBadge.h.val / 2.0;
		auto UnscaleCoordinate =
			[&](double value, double anchor)
			{
				return anchor
					+ (value - anchor) / popupGeometryScale;
			};

		double titleW = popupTitle->w.val;
		double titleH = popupTitle->h.val;
		double titleSize = popupTitle->size.val;
		double bodyW = popupBody->w.val;
		double bodyH = popupBody->h.val;
		double bodySize = popupBody->size.val;
		double closeHitW = closeHit->w.val;
		double closeHitH = closeHit->h.val;
		double closeHitRw = closeHit->rw.has_value()
			? static_cast<double>(closeHit->rw->val) : 0.0;
		double closeHitRh = closeHit->rh.has_value()
			? static_cast<double>(closeHit->rh->val) : 0.0;
		double closeW = closeSvg->w.val;
		double closeH = closeSvg->h.val;
		popupTitle->w.SetDirect(titleW / popupGeometryScale);
		popupTitle->h.SetDirect(titleH / popupGeometryScale);
		popupTitle->size.SetDirect(
			BarThicknessTooltipTitleFontSize);
		popupBody->w.SetDirect(bodyW / popupGeometryScale);
		popupBody->h.SetDirect(bodyH / popupGeometryScale);
		popupBody->size.SetDirect(
			BarThicknessTooltipBodyFontSize);
		closeHit->w.SetDirect(closeHitW / popupGeometryScale);
		closeHit->h.SetDirect(closeHitH / popupGeometryScale);
		if (closeHit->rw.has_value())
			closeHit->rw->SetDirect(
				closeHitRw / popupGeometryScale);
		if (closeHit->rh.has_value())
			closeHit->rh->SetDirect(
				closeHitRh / popupGeometryScale);
		closeSvg->w.SetDirect(closeW / popupGeometryScale);
		closeSvg->h.SetDirect(closeH / popupGeometryScale);

		D2D1_MATRIX_3X2_F originalTransform;
		barDeviceContext->GetTransform(&originalTransform);
		barDeviceContext->SetTransform(
			D2D1::Matrix3x2F::Scale(
				static_cast<FLOAT>(popupGeometryScale),
				static_cast<FLOAT>(popupGeometryScale),
				D2D1::Point2F(
					static_cast<FLOAT>(anchorX * frameZoom),
					static_cast<FLOAT>(anchorY * frameZoom)))
			* originalTransform);
		UIRendering::FontTargetScope fontPopup(contentRenderer,popupProgress.tar,popupProgress.dur);
		// 原始几何继续整体缩放，文字只把源进度的静止目标交给修正动画。
		popupTitle->fontTargetSize=BarThicknessTooltipTitleFontSize;
		popupBody->fontTargetSize=BarThicknessTooltipBodyFontSize;
		contentRenderer.Word(barDeviceContext, *popupTitle,
			UiInheritClass(
				UnscaleCoordinate(titleInherit.x, anchorX),
				UnscaleCoordinate(titleInherit.y, anchorY)),
			DWRITE_FONT_WEIGHT_SEMI_BOLD,
			DWRITE_TEXT_ALIGNMENT_LEADING);
		contentRenderer.Word(barDeviceContext, *popupBody,
			UiInheritClass(
				UnscaleCoordinate(bodyInherit.x, anchorX),
				UnscaleCoordinate(bodyInherit.y, anchorY)),
			DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_TEXT_ALIGNMENT_LEADING);
		double unscaledCloseX =
			UnscaleCoordinate(closeHitInherit.x, anchorX);
		double unscaledCloseY =
			UnscaleCoordinate(closeHitInherit.y, anchorY);
		Inkeys::UI::UI3::DrawFixedButtonVisual(contentRenderer, barDeviceContext,
			{*closeHit, closeSvg, nullptr, &closePressScale},
			{UiInheritClass(unscaledCloseX, unscaledCloseY),
				UiInheritClass(UnscaleCoordinate(closeInherit.x, anchorX),
					UnscaleCoordinate(closeInherit.y, anchorY)), UiInheritClass(0.0, 0.0), std::nullopt});
		barDeviceContext->SetTransform(originalTransform);

		popupTitle->w.SetDirect(titleW);
		popupTitle->h.SetDirect(titleH);
		popupTitle->size.SetDirect(titleSize);
		popupBody->w.SetDirect(bodyW);
		popupBody->h.SetDirect(bodyH);
		popupBody->size.SetDirect(bodySize);
		closeHit->w.SetDirect(closeHitW);
		closeHit->h.SetDirect(closeHitH);
		if (closeHit->rw.has_value())
			closeHit->rw->SetDirect(closeHitRw);
		if (closeHit->rh.has_value())
			closeHit->rh->SetDirect(closeHitRh);
		closeSvg->w.SetDirect(closeW);
		closeSvg->h.SetDirect(closeH);
	}

	DrawAttributeBox ResolveDrawAttributeMenuLayout(double menuTriggerX, double menuTriggerY,
		double panelScale, bool menuOpenBelow, double menuProgress)
	{
		const double triggerWidth = BarDrawAttributePenTypeExtensionWidth * panelScale;
		const double triggerHeight = BarDrawAttributePenTypeButtonHeight * panelScale;
		double menuWidth = BarDrawAttributePenTypeButtonWidth * panelScale;
		double menuHeight = BarDrawAttributePenTypeMenuHeight * panelScale;
		double menuTargetLeft = menuTriggerX + triggerWidth - menuWidth;
		double menuAnchorX = menuTriggerX + triggerWidth / 2.0;
		double menuAnchorY = menuTriggerY + triggerHeight / 2.0;
		double menuTargetCenterY = menuOpenBelow
			? menuTriggerY + triggerHeight + BarDrawAttributeGap * panelScale
				+ menuHeight / 2.0
			: menuTriggerY - BarDrawAttributeGap * panelScale
				- menuHeight / 2.0;
		double menuCenterX = menuAnchorX
			+ (menuTargetLeft + menuWidth / 2.0 - menuAnchorX)
				* menuProgress;
		double menuCenterY = menuAnchorY
			+ (menuTargetCenterY - menuAnchorY) * menuProgress;
		double menuDrawWidth = menuWidth * menuProgress;
		double menuDrawHeight = menuHeight * menuProgress;
		double menuLeft = menuCenterX - menuDrawWidth / 2.0;
		double menuTop = menuCenterY - menuDrawHeight / 2.0;
		return {menuLeft, menuTop, menuDrawWidth, menuDrawHeight};
	}

	DrawAttributePoint ResolveDrawAttributeAnnotationCenter(const DrawAttributeBox& box, double panelScale, double progress)
	{
		const double padding = BarDrawAttributePenTypeMenuPadding * panelScale * progress;
		const double row = BarDrawAttributePenTypeMenuRowHeight * panelScale * progress;
		return {box.x + box.w - padding - (BarThicknessTooltipIconSize + 4.0 * panelScale) * progress
			+ BarThicknessTooltipIconSize * panelScale * progress / 2.0, box.y + padding + 1.5 * row};
	}

	void DeriveDrawAttributeMenu(DrawAttributeParts parts, const DrawAttributeTargetStyle& style,
		const UiShapeClass* anchor, double triggerX, double triggerY, double panelScale,
		bool menuOpenBelow, double progress, double contentOpacity, bool interactive, double fontPanelTargetScale)
	{
		auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		auto SetLocalGeometry = [&](const shared_ptr<UiShapeClass>& shape,
			double x, double y, double width, double height)
		{
			shape->x.SetDirect(x);
			shape->y.SetDirect(y);
			shape->w.SetDirect(max(0.0, width));
			shape->h.SetDirect(max(0.0, height));
			if (shape->rw.has_value()) shape->rw->SetDirect(4.0 * panelScale);
			if (shape->rh.has_value()) shape->rh->SetDirect(4.0 * panelScale);
			if (shape->ft.has_value()) shape->ft->SetDirect(panelScale);
		};
		double menuTriggerX = anchor
			? anchor->x.val
				+ BarDrawAttributePenTypeExtensionDividerX * panelScale
			: triggerX;
			double menuTriggerY = anchor
			? static_cast<double>(anchor->y.val) : triggerY;
		// 保留 Back 的上溢出，只对透明度做单独裁剪，避免吞掉回弹。
		const double menuProgress = progress;
		double menuOpacity = clamp(menuProgress, 0.0, 1.0);
		const auto box = ResolveDrawAttributeMenuLayout(menuTriggerX, menuTriggerY, panelScale, menuOpenBelow, menuProgress);
		const auto [menuLeft, menuTop, menuDrawWidth, menuDrawHeight] = box;

		auto SetSurfaceDerived = [&](const shared_ptr<UiShapeClass>& shape,
			double x, double y, double width, double height, double opacity)
			{
				shape->x.SetDirect(x);
				shape->y.SetDirect(y);
				shape->w.SetDirect(max(0.0, width));
				shape->h.SetDirect(max(0.0, height));
				if (shape->rw.has_value())
					shape->rw->SetDirect(4.0 * panelScale);
				if (shape->rh.has_value())
					shape->rh->SetDirect(4.0 * panelScale);
				if (shape->ft.has_value())
					shape->ft->SetDirect(panelScale);
				shape->pct.SetDirect(
					BarThicknessTooltipFillOpacity * opacity);
				if (shape->framePct.has_value())
					shape->framePct->SetDirect(
						BarThicknessTooltipFrameOpacity * opacity);
				if (shape->frameLightPct.has_value())
					shape->frameLightPct->SetDirect(opacity);
			};
		auto SetHitDerived = [&](const shared_ptr<UiShapeClass>& shape,
			double x, double y, double size, bool clearVisual = true)
			{
				shape->x.SetDirect(x);
				shape->y.SetDirect(y);
				shape->w.SetDirect(max(0.0, size));
				shape->h.SetDirect(max(0.0, size));
				if (clearVisual) shape->pct.SetDirect(0.0);
			};

		bool menuVisualVisible = menuProgress > 0.000001;
		bool menuInteractive = interactive && menuVisualVisible;
		auto menuSurface = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu];
		SetSurfaceDerived(menuSurface, menuLeft, menuTop,
			menuDrawWidth, menuDrawHeight,
			menuVisualVisible ? contentOpacity * menuOpacity : 0.0);
		if (menuSurface->rw.has_value())
			menuSurface->rw->SetDirect(4.0 * panelScale * menuProgress);
		if (menuSurface->rh.has_value())
			menuSurface->rh->SetDirect(4.0 * panelScale * menuProgress);
		if (menuSurface->ft.has_value())
			menuSurface->ft->SetDirect(panelScale * menuProgress);
		menuSurface->Inherit(UiInheritEnum::TopLeft, *panel);
		double menuPadding = BarDrawAttributePenTypeMenuPadding * panelScale
			* menuProgress;
		double menuRowHeight = BarDrawAttributePenTypeMenuRowHeight * panelScale
			* menuProgress;
		double menuRowWidth = max(0.0, menuDrawWidth - menuPadding * 2.0);
		auto freeLineRow = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine];
		auto annotationRow = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuAnnotationLine];
		SetLocalGeometry(freeLineRow, menuLeft + menuPadding,
			menuTop + menuPadding, menuRowWidth, menuRowHeight);
		SetLocalGeometry(annotationRow, menuLeft + menuPadding,
			menuTop + menuPadding + menuRowHeight, menuRowWidth, menuRowHeight);
		freeLineRow->Inherit(UiInheritEnum::TopLeft, *panel);
		annotationRow->Inherit(UiInheritEnum::TopLeft, *panel);
		if (!menuVisualVisible)
		{
			freeLineRow->w.SetDirect(0.0);
			freeLineRow->h.SetDirect(0.0);
			annotationRow->w.SetDirect(0.0);
			annotationRow->h.SetDirect(0.0);
		}
		auto menuFreeWord = parts.words[
			BarUISetWordEnum::DrawAttributeBar_PenTypeMenuFreeLine];
		menuFreeWord->x.SetDirect(menuLeft + menuPadding
			+ BarDrawAttributePenTypeMenuCheckAreaWidth
				* panelScale * menuProgress);
		menuFreeWord->y.SetDirect(menuTop + menuPadding);
		menuFreeWord->w.SetDirect(max(0.0, menuRowWidth
			- (BarDrawAttributePenTypeMenuCheckAreaWidth + 4.0)
				* panelScale));
		menuFreeWord->h.SetDirect(menuRowHeight);
		menuFreeWord->size.SetDirect(12.0 * panelScale);
		menuFreeWord->fontTargetSize=12.0*fontPanelTargetScale;
		menuFreeWord->pct.SetDirect(menuVisualVisible ? contentOpacity * menuOpacity : 0.0);
		menuFreeWord->Inherit(UiInheritEnum::TopLeft, *panel);
		auto menuCheck = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_PenTypeMenuCheck];
		menuCheck->x.SetDirect(menuLeft + menuPadding
			+ BarDrawAttributePenTypeMenuCheckInset
				* panelScale * menuProgress);
		menuCheck->y.SetDirect(menuTop + menuPadding
			+ (menuRowHeight - BarDrawAttributePenTypeMenuCheckSize
				* panelScale * menuProgress) / 2.0);
		menuCheck->w.SetDirect(BarDrawAttributePenTypeMenuCheckSize
			* panelScale * menuProgress);
		menuCheck->h.SetDirect(BarDrawAttributePenTypeMenuCheckSize
			* panelScale * menuProgress);
		menuCheck->pct.SetDirect(menuVisualVisible ? contentOpacity * menuOpacity : 0.0);
		menuCheck->Inherit(UiInheritEnum::TopLeft, *panel);

		// 标注线行禁用，但问号仍复用原帮助入口和原浮窗状态。
		double annotationOpacity = menuVisualVisible
			? contentOpacity * menuOpacity : 0.0;
		auto annotationLabel = parts.words[
			BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationLabel];
		annotationLabel->x.SetDirect(
			// 两行共用固定 Checkmark 保留位，文字始终从同一列左对齐。
			menuLeft + menuPadding
			+ BarDrawAttributePenTypeMenuCheckAreaWidth
				* panelScale * menuProgress);
		annotationLabel->y.SetDirect(
			menuTop + menuPadding + menuRowHeight);
		annotationLabel->w.SetDirect(max(0.0,
			menuRowWidth - (12.0 + 4.0 + BarThicknessTooltipIconSize)
				* panelScale * menuProgress));
		annotationLabel->h.SetDirect(menuRowHeight);
		annotationLabel->size.SetDirect(13.0 * panelScale);
		annotationLabel->fontTargetSize=13.0*fontPanelTargetScale;
		annotationLabel->pct.SetDirect(annotationOpacity);
		annotationLabel->color.SetDirect(style.dark ? RGB(160, 160, 160)
			: MixUiColor(style.color(ThemeColorEnum::TextPrimary),
				style.color(ThemeColorEnum::Surface), 0.35));
		annotationLabel->Inherit(UiInheritEnum::TopLeft, *panel);

		const auto infoCenter = ResolveDrawAttributeAnnotationCenter(box, panelScale, menuProgress);
		const double infoRadius = BarThicknessTooltipIconSize * panelScale * menuProgress / 2.0;
		const double annotationInfoX = infoCenter.x - infoRadius;
		const double annotationInfoY = infoCenter.y - infoRadius;
		auto annotationInfo = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_ThicknessAnnotationInfo];
		annotationInfo->x.SetDirect(annotationInfoX);
		annotationInfo->y.SetDirect(annotationInfoY);
		annotationInfo->w.SetDirect(
			BarThicknessTooltipIconSize * panelScale * menuProgress);
		annotationInfo->h.SetDirect(
			BarThicknessTooltipIconSize * panelScale * menuProgress);
		annotationInfo->pct.SetDirect(annotationOpacity);
		annotationInfo->Inherit(UiInheritEnum::TopLeft, *panel);
		auto annotationInfoHit = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationInfoHit];
			double tooltipHitPadding =
				BarThicknessTooltipHitPadding * panelScale * menuProgress;
			SetHitDerived(annotationInfoHit,
				annotationInfoX - tooltipHitPadding,
				annotationInfoY - tooltipHitPadding,
				(BarThicknessTooltipIconSize
					+ BarThicknessTooltipHitPadding * 2.0)
					* panelScale * menuProgress);
			if (!menuInteractive)
			{
				annotationInfoHit->x.SetDirect(annotationInfoX
					+ BarThicknessTooltipIconSize * panelScale
						* menuProgress / 2.0);
				annotationInfoHit->y.SetDirect(annotationInfoY
					+ BarThicknessTooltipIconSize * panelScale
						* menuProgress / 2.0);
				annotationInfoHit->w.SetDirect(0.0);
				annotationInfoHit->h.SetDirect(0.0);
			}
			annotationInfoHit->Inherit(UiInheritEnum::TopLeft, *panel);
	}

	void DrawAttributeSliderThumb(DrawAttributeParts parts, const DrawAttributeTargetStyle& style,
		UIRendering& contentRenderer, ID2D1DeviceContext* barDeviceContext, double zoom, double light,
		double accentOpacity, double centerDiameter, double scale)
	{
		using enum UiInheritEnum;
		auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		auto sliderThumb = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_ThicknessSliderThumb];
		double thumbOpacity = clamp(
			static_cast<double>(sliderThumb->pct.val), 0.0, 1.0);
		if (thumbOpacity > 0.000001
			&& sliderThumb->w.val > 0.0 && sliderThumb->h.val > 0.0)
		{
			UiInheritClass thumbInherit = sliderThumb->Inherit(
				TopLeft, *panel);
			FLOAT uiZoom = static_cast<FLOAT>(zoom);
			double panelAnimationScale = panel->w.val
				/ BarDrawAttributeExpandedWidth;
			FLOAT thumbDiameter = static_cast<FLOAT>(min(
				sliderThumb->w.val, sliderThumb->h.val) * uiZoom);
			D2D1_POINT_2F thumbCenter = D2D1::Point2F(
				static_cast<FLOAT>((thumbInherit.x
					+ sliderThumb->w.val / 2.0) * uiZoom),
				static_cast<FLOAT>((thumbInherit.y
					+ sliderThumb->h.val / 2.0) * uiZoom));
			// 动画状态仍由主栏持有；显式传入旧公式依赖的表面色和动画描边厚度。
			SliderThumbStyle thumbStyle;
			thumbStyle.centerPx = thumbCenter;
			thumbStyle.outerDiameterPx = thumbDiameter;
			thumbStyle.frameThicknessPx = static_cast<FLOAT>(panelAnimationScale * uiZoom);
			thumbStyle.surfaceColor = panel->fill.has_value()
				? static_cast<COLORREF>(panel->fill.value().val)
				: style.color(ThemeColorEnum::Surface);
			thumbStyle.accentColor = style.color(ThemeColorEnum::Accent);
			thumbStyle.accentOpacity = clamp(static_cast<double>(
				accentOpacity), 0.0, 1.0);
			thumbStyle.lightWeight = ThemeMaterial::ClampWeight(light);
			thumbStyle.opacity = thumbOpacity;
			thumbStyle.centerDiameterPx = static_cast<FLOAT>(
				centerDiameter)
				* static_cast<FLOAT>(panelAnimationScale * max(0.0,
					static_cast<double>(scale))) * uiZoom;
			DrawSliderThumb(contentRenderer, barDeviceContext, thumbStyle);
		}
	}

	void DrawAttributeMenu(DrawAttributeParts parts, const DrawAttributeFeedback& feedback,
		UIRendering& contentRenderer, ID2D1DeviceContext* barDeviceContext, RECT* bounds, UiValueClass* annotationPress)
	{
		using enum UiInheritEnum;
		auto panel = parts.shapes[BarUISetShapeEnum::DrawAttributeBar];
		auto penTypeMenu = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu];
		double menuGeometryScale = penTypeMenu->rw.has_value()
			? penTypeMenu->rw->val / 4.0 : 1.0;
		if (!isfinite(menuGeometryScale)
			|| menuGeometryScale <= 0.000001)
			menuGeometryScale = 1.0;
		contentRenderer.SetFrameDiffuseMaskGeometryScale(
			1.0 / menuGeometryScale);
		contentRenderer.Shape(barDeviceContext, *penTypeMenu,
			penTypeMenu->Inherit(TopLeft, *panel), bounds, false);
		contentRenderer.SetFrameDiffuseMaskGeometryScale(1.0);

		auto freeLineRow = parts.shapes[
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenuFreeLine];
		auto freeLineWord = parts.words[
			BarUISetWordEnum::DrawAttributeBar_PenTypeMenuFreeLine];
		auto menuCheck = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_PenTypeMenuCheck];
		// 保持原文字裁排；勾与文字仍在同一按压变换内。
		Inkeys::UI::UI3::DrawFixedButtonVisual(contentRenderer, barDeviceContext,
			{*freeLineRow, menuCheck.get(), freeLineWord.get(),
				feedback[DrawAttributeControlId::PenTypeFreeLine].scale},
			{freeLineRow->Inherit(TopLeft, *panel), menuCheck->Inherit(TopLeft, *panel),
				freeLineWord->Inherit(TopLeft, *panel), std::nullopt},
			DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, false);

		auto annotationLabel = parts.words[
			BarUISetWordEnum::DrawAttributeBar_ThicknessAnnotationLabel];
		contentRenderer.Word(barDeviceContext, *annotationLabel,
			annotationLabel->Inherit(TopLeft, *panel),
			DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_TEXT_ALIGNMENT_LEADING);
		auto annotationInfo = parts.svgs[
			BarUISetSvgEnum::DrawAttributeBar_ThicknessAnnotationInfo];
		auto annotationFeedback = parts.shapes[BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationInfoFeedback];
		DrawAttributeFeedbackButton(contentRenderer, barDeviceContext, {*annotationFeedback, annotationInfo.get(), nullptr, annotationPress},
			{annotationFeedback->Inherit(TopLeft, *panel), annotationInfo->Inherit(TopLeft, *panel),
				UiInheritClass(0.0, 0.0), std::nullopt}, annotationInfo->pct.val, {});
	}
}
