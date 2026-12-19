module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include <d2d1_1.h>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

export module Inkeys.UI.Bar:DrawAttribute;

import :Main;
import :State;
import :Layout;
import Inkeys.UI.Bar.PanelLayoutModel;

namespace Inkeys::UI::Bar
{
	using namespace UI3;
	// 实栏借用已有的部件表；预览持有独立的表和设备资源。
	struct DrawAttributeParts
	{
		using Shapes = ankerl::unordered_dense::map<BarUISetShapeEnum, std::shared_ptr<UiShapeClass>>;
		using Svgs = ankerl::unordered_dense::map<BarUISetSvgEnum, std::shared_ptr<UiSVGClass>>;
		using Words = ankerl::unordered_dense::map<BarUISetWordEnum, std::shared_ptr<UiWordClass>>;
		using Pngs = ankerl::unordered_dense::map<BarUISetPngEnum, std::shared_ptr<UiPNGClass>>;
		Shapes& shapes;
		Svgs& svgs;
		Words& words;
		Pngs& pngs;
	};

	struct DrawAttributeControl
	{
		UiValueClass* scale = nullptr;
		IdtAtomic<ButtonHoverStageEnum>* hover = nullptr;
		const IdtAtomic<bool>* pressed = nullptr;
		bool Pressed() const { return pressed && pressed->load(); }
	};
	enum class DrawAttributeControlId
	{
		ColorPickerEntry, Laser, Highlight, Brush, SoftPen, PenTypeExtension, ThicknessFine, ThicknessMedium, ThicknessCoarse, ThicknessAdjust, PenTypeFreeLine, Count
	};
	struct DrawAttributeFeedback
	{
		std::array<DrawAttributeControl, 11> swatches{};
		std::array<DrawAttributeControl, static_cast<std::size_t>(DrawAttributeControlId::Count)> controls{};
		const DrawAttributeControl& operator[](DrawAttributeControlId key) const
		{
			return controls[static_cast<std::size_t>(key)];
		}
	};

	struct DrawAttributeLimit
	{
		double drawCenter, mainHalf;
		bool opensRight;
	};
	struct DrawAttributePoint { double x, y; };
	struct DrawAttributeBox { double x, y, w, h; };
	struct DrawAttributeLayout
	{
		DrawAttributeBox panel{};
		std::array<DrawAttributePoint, 12> colorSlots{};
		std::array<double, 5> penY{};
		std::array<double, 4> thicknessX{};
		PanelListId thicknessList = PanelListId::DrawThicknessBrush;
		double scale = 1, thicknessY = 0, thicknessControlOffsetY = 0, dividerOffsetY = 0;
	};
	struct DrawAttributeTargetStyle
	{
		bool dark = true;
		std::optional<bool> penRowDark;
		std::function<COLORREF(ThemeColorEnum)> color;
	};
	struct DrawAttributeTargets
	{
		bool open = false, fold = false, below = false, first = false;
		bool menuBelow = false, menuOpen = false, adjustSelected = false;
		bool laser = false, presets = true, thicknessExchange = false;
		PenModeSelectEnum pen = PenModeSelectEnum::IdtPenSoftPen;
		COLORREF penColor = 0;
		double duration = 0, thicknessOpacity = 1;
		std::array<double, 3> presetDip{};
		std::array<bool, 3> presetSelected{};
		// 组件页预览为 false：笔型不显示展开三角与分割线，文字按没有展开入口排布；实栏取默认值。
		bool penTypeExtension = true;
		// 面板底板展开透明度：空为实栏的 95%；组件页预览传与预览主栏相同的默认填充。
		std::optional<double> surfaceOpacity;
	};
	struct DrawAttributeTiming
	{
		double duration, phase;
		bool continuePhase, syncValues, visibilityChanged, sideChanged;
		UiCurveSpecClass valueCurve, pctCurve;
	};
	struct DrawAttributeFineDialPaint
	{
		double progress = 0, recognition = 0, dwell = 0, selection = 0;
		bool rangeTransition = false, candidate = false, activationTransition = false, fineDialMode = false;
		double visualValue = 0, activationAnchor = 0;
		double oldOpacity = 0, newOpacity = 1;
		BarThicknessSliderRange oldRange{}, newRange{};
		std::function<BarThicknessSliderRange()> resolveRange;
		std::function<double()> resolveFallbackDip;
		std::function<double(double)> unitTravel;
		std::function<void(double)> publishVisualWidth;
	};
	struct DrawAttributePaint
	{
		PenModeSelectEnum pen = PenModeSelectEnum::IdtPenSoftPen;
		bool laser = false, adjustVisible = true, sliderLocked = false;
		COLORREF laserColor = 0;
		double lightMaterial = 0, zoom = 1;
		double morph = 0, shell = 0, shellTarget = 0, core = 0, outer = 0, whiteMix = 0;
		double slider = 0, trackOpacity = 0, trackAccent = 1, thicknessDip = 0;
		double numberProgress = 0;
		bool numberStable = true;
		std::array<double, 3> circlePx{}, numberDip{}, presetDip{};
		std::wstring_view thicknessFormat;
		DrawAttributeFineDialPaint dial;
		Ui3SvgProbe* probe = nullptr;
	};

	DrawAttributeLayout ResolveDrawAttributeLayout(const PanelLayoutValues*, PenModeSelectEnum,
		bool laser, bool open, bool below, double bodyHeight, double attachedGap,
		std::optional<DrawAttributeLimit> limit = {});
	void UpdateDrawAttributeLabels(DrawAttributeParts);
	void InitializeDrawAttribute(DrawAttributeParts, const DrawAttributeTargetStyle&, COLORREF initialPenColor,
		const std::function<void()>& initializePickerLabels = {});
	void SubmitDrawAttributeTargets(DrawAttributeParts, const DrawAttributeFeedback&,
		const DrawAttributeTargetStyle&, const DrawAttributeLayout&, const DrawAttributeTargets&,
		std::array<UiValueClass, 3>& extensionProgress, const std::function<bool()>& customPressed);
	void SubmitDrawAttributeMenuColors(DrawAttributeParts, const DrawAttributeTargetStyle&, double duration);
	void SubmitDrawAttributeMenuRow(DrawAttributeParts, const DrawAttributeFeedback&, bool dark, bool open);
	void SubmitDrawAttributeSwatchTargets(DrawAttributeParts, const DrawAttributeFeedback&,
		const DrawAttributeTargetStyle&, bool open, double duration, const std::function<bool()>& customPressed);
	void SyncDrawAttributeTargets(DrawAttributeParts, const DrawAttributeTiming&, const DrawAttributeTargetStyle&);
	void DrawAttributeFeedbackButton(UIRendering&, ID2D1DeviceContext*, const ButtonVisualParts&,
		const ButtonVisualInheritance&, double contentOpacity, const FixedButtonDrawOptions&);
	double ResolveDrawAttributeSliderCenterY(bool positionLocked, const BarThicknessPreviewGeometry&);
	void DrawAttributeVisuals(DrawAttributeParts, const DrawAttributeFeedback&, const DrawAttributeTargetStyle&,
		const DrawAttributePaint&, const std::array<UiValueClass, 3>& extensionProgress,
		Panel&, BarPenPreviewRenderer&, UIRendering&, ID2D1DeviceContext*, const UiInheritClass&, RECT*,
		std::optional<BarUISetShapeEnum> hidden = {}, std::optional<BarUISetShapeEnum> onlyItem = {});
	std::shared_ptr<UiShapeClass> DrawAttributePenShape(DrawAttributeParts, PenModeSelectEnum);
	DrawAttributePoint DeriveDrawAttributeExtension(DrawAttributeParts, const DrawAttributeTargetStyle&,
		PenModeSelectEnum, double scale, bool interactive, const std::array<UiValueClass, 3>&,
		double contentOpacity, double lightMaterial);
	void PositionDrawAttributeThumb(DrawAttributeParts, const BarThicknessPreviewGeometry&,
		bool locked, double normalized, double scale, double opacity, double contentOpacity);
	void SubmitDrawAttributeAdjustAngle(DrawAttributeParts, double previewSide, bool below, bool expanded, bool immediate);

	double DrawAttributePreviewCapacity(double zoom);
	void DeriveDrawAttributeOverflowBadge(DrawAttributeParts, const BarThicknessPreviewGeometry&,
		double contentOpacity, double progress, bool interactive);
	void DrawAttributeOverflowBadge(DrawAttributeParts, UIRendering&, ID2D1DeviceContext*, UiValueClass* press = nullptr);
	struct DrawAttributeWidthPopupInput
	{
		double zoom, windowWidth, windowHeight, scale, fineDialProgress, widthDip, systemScale, lightMaterial;
		bool exitLatched, targetVisible;
		D2D1_POINT_2F exitCenter;
		double retargetProgress;
	};
	struct DrawAttributeWidthPopupGeometry
	{
		D2D1_RECT_F numberRect{};
		D2D1_POINT_2F pivot{}, center{};
		double scale = 0;
		bool valid = false;
	};
	DrawAttributeWidthPopupGeometry DeriveDrawAttributeWidthPopup(DrawAttributeParts, const BarThicknessPreviewGeometry&,
		const DrawAttributeWidthPopupInput&, UIRendering& measure, std::wstring& measuredText, D2D1_SIZE_F& measuredSize,
		UiValueClass& insideProgress, const std::function<void(UiValueClass&)>& advanceInside);
	void DrawAttributeWidthPopup(DrawAttributeParts, const DrawAttributeWidthPopupGeometry&,
		double targetScale, double duration, double zoom, UIRendering&, ID2D1DeviceContext*, RECT* bounds);

	struct DrawAttributeHelpSize
	{
		double width = 0, height = 0, titleHeight = 0, bodyHeight = 0;
	};
	struct DrawAttributeHelpLayout
	{
		double anchorX, anchorY, targetLeft, targetTop;
		DrawAttributeHelpSize size;
		double progress, opacity;
	};
	struct DrawAttributeHelpParts
	{
		UiShapeClass* popup;
		UiWordClass* title;
		UiWordClass* body;
		UiShapeClass* closeHit;
		UiSVGClass* closeSvg;
	};
	DrawAttributeHelpParts GetDrawAttributeHelpParts(DrawAttributeParts, bool annotation);
	DrawAttributeHelpSize ResolveDrawAttributeHelpSize(D2D1_SIZE_F title, D2D1_SIZE_F body);
	DrawAttributeHelpLayout ResolveDrawAttributeHelpLayout(double anchorX, double anchorY,
		DrawAttributeHelpSize, double progress, double expandedProgress, double outwardDirection,
		double panelScale, std::optional<DrawAttributePoint> windowSize = {});
	DrawAttributeBox DrawAttributeHelpBounds(const DrawAttributeHelpLayout&);
	void ApplyDrawAttributeHelpLayout(DrawAttributeHelpParts, const DrawAttributeHelpLayout&,
		UiShapeClass& panel, bool closeVisible);
	void DrawAttributeHelp(DrawAttributeHelpParts, Panel&, UiShapeClass& panel, const UiShapeClass& anchorBadge,
		UiValueClass& closePressScale, const UiValueClass& popupProgress, double frameZoom,
		UIRendering&, ID2D1DeviceContext*, RECT* bounds);

	DrawAttributeBox ResolveDrawAttributeMenuLayout(double triggerX, double triggerY, double scale,
		bool below, double progress);
	DrawAttributePoint ResolveDrawAttributeAnnotationCenter(const DrawAttributeBox& box, double panelScale, double progress);
	void DeriveDrawAttributeMenu(DrawAttributeParts, const DrawAttributeTargetStyle&, const UiShapeClass* anchor,
		double triggerX, double triggerY, double panelScale, bool below, double progress,
		double contentOpacity, bool interactive, double fontTargetScale);
	void DrawAttributeSliderThumb(DrawAttributeParts, const DrawAttributeTargetStyle&,
		UIRendering&, ID2D1DeviceContext*, double zoom, double light, double accentOpacity,
		double centerDiameter, double scale);

	void DrawAttributeMenu(DrawAttributeParts, const DrawAttributeFeedback&,
		UIRendering&, ID2D1DeviceContext*, RECT* bounds, UiValueClass* annotationPress = nullptr);

	// ---- UI3 自动脏区：绘制属性登记共享入口（桌面主栏与组件页预览共用） ----
	// 采样时由宿主填写：paint 与 DrawAttributeVisuals 的绘制输入同一结构（只读数值字段，回调与 probe 不参与）；
	// 其余为粗细区绘制仍读取的交互输入、粗细预览弹窗（同 DrawAttributeWidthPopup 的输入）与拇指。
	struct DrawAttributeVisualInput
	{
		DrawAttributePaint paint;
		double sliderNormalized = 0, numberInside = 0, sliderCenterDiameter = 0;
		double thumbOpacity = 0, thumbScale = 1;
		double holdExchange = 0, holdGroupScale = 1, holdRingLockOpacity = 0, holdTextMix = 0, holdProgress = 0;
		int rangePhase = 0, viewMode = 0;
		bool sliderDragging = false, sliderPressed = false, sliderHoldLocked = false, sliderHoldHint = false;
		bool fineDialDragging = false, fineDialPhysics = false, previewDragging = false, previewOverflow = false;
		DrawAttributeWidthPopupGeometry popup;
		double popupProgress = 0, popupTarget = 0;
	};
	struct DrawAttributeVisualHelp
	{
		const UiValueClass* press = nullptr;
		const UiValueClass* progress = nullptr;
	};
	struct DrawAttributeVisualSource
	{
		DrawAttributeParts parts;
		DrawAttributeFeedback feedback;
		const std::array<UiValueClass, 3>* extension = nullptr;
		std::function<COLORREF(ThemeColorEnum)> color;
		// 面板左上（DrawAttributeVisuals 的 panelOrigin）；空表示面板不可用，整组不画。
		std::function<std::optional<UiInheritClass>()> origin;
		std::function<void(DrawAttributeVisualInput&)> read;
		// 同 DrawAttributeVisuals 的 hidden（预览抓起项）；桌面不设。
		std::function<std::optional<BarUISetShapeEnum>()> hidden;
		// [0] 标注帮助浮窗，[1] 溢出帮助浮窗。
		std::array<DrawAttributeVisualHelp, 2> help{};
		// [0] 标注信息按钮，[1] 溢出信息角标的按压缩放；空为不缩放（预览）。
		std::array<const UiValueClass*, 2> infoPress{};
	};
	// 登记面板组与全部成员（不含取色器，宿主自行登记）。
	void RegisterDrawAttributeVisuals(Inkeys::UI::UI3::VisualDirtyRegistry&,
		const DrawAttributeVisualSource&, const BarPanelVisualContext&);
}
