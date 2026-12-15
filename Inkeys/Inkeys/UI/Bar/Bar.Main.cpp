module;

#include "../../../IdtMain.h"

#include "../../../IdtConfiguration.h"
#include "../../../IdtI18n.h"
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <dwrite_1.h>
#include "../../../IdtDraw.h"
#include "../../Business/LegacyDrawState.hpp"
#include "../../Business/PenToolState.hpp"
#include "../../../IdtState.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Window/Window.Legacy.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <cmath>
#include <optional>
#include <bit>
#include <limits>

#pragma comment(lib, "dxguid.lib")

#include <atomic>
#include <cstdint>

module Inkeys.UI.Bar;
import :Main;
import Inkeys.UI.UI3;
import :Layout;
import :Zoom;
import :Theme;

import Inkeys.UI.UI3.FramePacing;
import Inkeys.UI.RenderPipeline;
import Inkeys.Display;
import Inkeys.UI.Bar.DisplayTransition;
import Inkeys.Window;

import <ranges>;

import Inkeys.Conv.Color;
import Inkeys.Other.Inputs;
import Inkeys.Conv.Text;
import Inkeys.Other.Config;
import Inkeys.UI.UI3.PresentationProbe;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.MainLayoutPolicy;
import Inkeys.UI.Bar.PresentDecision;
import Inkeys.UI.Bar.A2;

using namespace Inkeys::UI::UI3;

bool Inkeys::UI::Bar::GetBarEdgeLightingEnabled() noexcept
{
	return BarUiEdgeLightingEnabled;
}

bool Inkeys::UI::Bar::GetBarCursorLightingEnabled() noexcept
{
	return UiAnimationEnabled && BarUiEdgeLightingEnabled && BarUiDynamicEdgeLightingEnabled;
}

// 产品语言只经服务传入，保留先读版本再取同一语言快照的顺序。
UIRenderingServices MakeBarLocalizedTypographyServices()
{
	UIRenderingServices services;
	services.localizedTypographyRevision = [] { return I18n::revision(); };
	services.localizedTypography = []
	{
		LocalizedTypography typography;
		typography.revision = I18n::revision();
		const auto& locale = I18n::locale();
		typography.fontFamily = locale.fontFamily;
		typography.textLocale = locale.code;
		return typography;
	};
	return services;
}

// 回调只捕获 owner；成员在主栏构造完成后才会被读取。
UIRenderingServices MakeMainBarRenderingServices(BarUISetClass* owner)
{
	if (!owner) return {};
	auto services = MakeBarLocalizedTypographyServices();
	services.typography = [owner] { return owner->barMedia.formatCache.get(); };
	services.resetDeviceCaches = [owner]
	{
		for (const auto& [key, svg] : owner->svgMap) if (svg) svg->ResetCache();
		for (const auto& [key, png] : owner->pngMap) if (png) png->ResetCache();
		owner->barButtonSet.ResetIconCaches();
		owner->penPreviewRendering.ResetDeviceCaches();
		owner->colorPicker.ResetDeviceCaches();
	};
	return services;
}

bool BarUISetClass::PrepareFrameLighting(double animationDtSeconds, POINT layoutScreenOrigin,
	const UiFrameLightingInput& input)
{
	// 光照阶段只有 UI3 一份实现；共享发布仍由调用方紧随其后。
	return AdvanceSurfaceLighting(lightingStateMachine, spec, animationDtSeconds, layoutScreenOrigin, input);
}

BarUiMainLightingInput ReadMainBarLightingInput(BarUISetClass* owner)
{
	if (!owner) return {};
	BarUiMainLightingInput input;
	const auto mainIt = owner->superellipseMap.find(BarUISetSuperellipseEnum::MainButton);
	const auto barIt = owner->shapeMap.find(BarUISetShapeEnum::MainBar);
	if (mainIt != owner->superellipseMap.end() && mainIt->second)
	{
		const auto& main = *mainIt->second;
		input.anchors[0] = D2D1::Point2F(static_cast<FLOAT>(main.x.val),
			static_cast<FLOAT>(main.y.val + main.h.val / 2.0));
		// 白板主栏没有主按钮（只保留隐藏的布局锚点）：主光只落在当前工具按钮上，不借隐藏主按钮。
		input.anchorAvailable[0] = owner->policy.showMainButton;
		if (barIt != owner->shapeMap.end() && barIt->second)
		{
			const auto& bar = *barIt->second;
			ResolveMainBarToolLightAnchors(input, main.x.val + bar.x.val - bar.w.val / 2.0,
				main.y.val + bar.y.val - bar.h.val / 2.0, [owner](BarButtonPresetEnum preset)
				{ return static_cast<const BarButtonClass*>(owner->barButtonSet.preset[static_cast<int>(preset)]); });
		}
	}
	{
		std::lock_guard lock(owner->borderCursorLightMutex);
		input.cursorScreenPoint = owner->borderCursorLightScreenPoint;
		input.cursorSerial = owner->borderCursorLightSerial;
		input.cursorAvailable = owner->borderCursorInputAvailable && owner->borderCursorLightReady;
	}
	return input;
}

void ResolveMainBarToolLightAnchors(BarUiMainLightingInput& input, double barLeft, double barTop,
	const std::function<const BarButtonClass*(BarButtonPresetEnum)>& button)
{
	constexpr BarButtonPresetEnum presets[] = {BarButtonPresetEnum::Select,
		BarButtonPresetEnum::Draw, BarButtonPresetEnum::Eraser,
		BarButtonPresetEnum::Geometry, BarButtonPresetEnum::Pierce};
	for (size_t index = 0; index < std::size(presets); ++index)
		if (const auto* found = button(presets[index]))
		{
			input.anchors[index + 1] = D2D1::Point2F(
				static_cast<FLOAT>(barLeft + found->button.x.val),
				static_cast<FLOAT>(barTop + found->button.y.val + found->button.h.val / 2.0));
			input.anchorAvailable[index + 1] = true;
		}
}

UiFrameLightingInput ResolveMainBarFrameLightingInput(const MainBarLightingTool& tool,
	bool edgeLighting, bool dynamicEdgeLighting, const std::function<BarUiMainLightingInput()>& readInput)
{
	const int drawingMode = static_cast<int>(tool.mode);
	// 激光只在 Pen 模式下激活：颜色源按软笔、颜色取激光色；Shape 取独立的图形颜色，不借已记忆的画笔色。
	const bool laser = Inkeys::Business::IsLaserToolActive(
		tool.mode == StateModeSelectEnum::IdtPen, tool.laserActive);
	const int penMode = static_cast<int>(laser ? PenModeSelectEnum::IdtPenSoftPen : tool.penMode);
	const COLORREF brush1Color = laser ? tool.laserColor
		: tool.mode == StateModeSelectEnum::IdtShape ? tool.shapeColor : tool.brush1Color;
	const COLORREF highlighterColor = tool.highlighterColor;
	UiFrameLightingInput result;
	result.initialAccentColor = (penMode
		== static_cast<int>(PenModeSelectEnum::IdtPenHighlighter1)
		? highlighterColor : brush1Color) & 0x00FFFFFF;
	// 与原读取顺序一致：先检查总开关，关闭时不读取按钮和加锁光标快照。
	result.edgeLightingEnabled = edgeLighting;
	result.dynamicEdgeLightingEnabled = result.edgeLightingEnabled && dynamicEdgeLighting;
	if (!result.edgeLightingEnabled) return result;
	const auto input = readInput ? readInput() : BarUiMainLightingInput{};
	result.accentColor = result.initialAccentColor;
	if (drawingMode == static_cast<int>(StateModeSelectEnum::IdtShape))
		result.accentColor = brush1Color & 0x00FFFFFF;
	BarBorderPrimaryAnchorEnum desiredPrimaryAnchor = BarBorderPrimaryAnchorEnum::MainButton;
	switch (static_cast<StateModeSelectEnum>(drawingMode))
	{
	case StateModeSelectEnum::IdtPen: desiredPrimaryAnchor = BarBorderPrimaryAnchorEnum::Draw; break;
	case StateModeSelectEnum::IdtEraser: desiredPrimaryAnchor = BarBorderPrimaryAnchorEnum::Eraser; break;
	case StateModeSelectEnum::IdtShape: desiredPrimaryAnchor = BarBorderPrimaryAnchorEnum::Geometry; break;
	case StateModeSelectEnum::IdtSelection: desiredPrimaryAnchor = BarBorderPrimaryAnchorEnum::Select; break;
	case StateModeSelectEnum::IdtClickThrough: desiredPrimaryAnchor = BarBorderPrimaryAnchorEnum::Pierce; break;
	default: break;
	}
	result.primaryAnchorId = static_cast<int>(desiredPrimaryAnchor);
	size_t anchor = static_cast<size_t>(desiredPrimaryAnchor);
	if (!input.anchorAvailable[anchor]) anchor = 0;
	if (input.anchorAvailable[anchor])
	{
		result.primaryAnchor = input.anchors[anchor];
		result.primaryAnchorAvailable = true;
	}
	result.usesAccentColor = drawingMode == static_cast<int>(StateModeSelectEnum::IdtPen)
		|| drawingMode == static_cast<int>(StateModeSelectEnum::IdtShape);
	result.cursorSerial = input.cursorSerial;
	result.cursorAvailable = input.cursorAvailable;
	result.cursorScreenPoint = input.cursorScreenPoint;
	result.modeId = drawingMode;
	result.colorSourceId = drawingMode == static_cast<int>(StateModeSelectEnum::IdtShape)
		? static_cast<int>(PenModeSelectEnum::IdtPenSoftPen) : penMode;
	result.colorSourceCarriesHistory = result.colorSourceId
		== static_cast<int>(PenModeSelectEnum::IdtPenHighlighter1);
	result.takeOverAccentColor = drawingMode == static_cast<int>(StateModeSelectEnum::IdtShape);
	result.historyResetSourceId = static_cast<int>(PenModeSelectEnum::IdtPenSoftPen);
	return result;
}

UiFrameLightingInput ResolveMainBarFrameLightingInput(BarUISetClass* owner, const MainBarLightingTool& tool)
{
	return ResolveMainBarFrameLightingInput(tool, BarUiEdgeLightingEnabled, BarUiDynamicEdgeLightingEnabled,
		[owner] { return owner && owner->mainLightingInput ? owner->mainLightingInput() : BarUiMainLightingInput{}; });
}

UiFrameLightingInput ResolveMainBarFrameLightingInput(BarUISetClass* owner,
	int drawingMode, int penMode, COLORREF brush1Color, COLORREF highlighterColor)
{
	MainBarLightingTool tool;
	tool.mode = static_cast<StateModeSelectEnum>(drawingMode);
	tool.penMode = static_cast<PenModeSelectEnum>(penMode);
	tool.brush1Color = tool.shapeColor = brush1Color;
	tool.highlighterColor = highlighterColor;
	return ResolveMainBarFrameLightingInput(owner, tool);
}

// Interaction 实现单元独占窗口消息状态；协调器仅通过窄接口读取或投递。
bool ReadColorPickerEntryPressed(BarUISetClass&);
void RequestBarBorderCursorSuspend();

namespace
{
	// 离屏测试不调用主栏初始化，静态订阅保持这些路径原有的主题唤醒。
	struct ThemeChangeRegistration
	{
		ThemeChangeListenerToken token = AddThemeChangeListener([]
		{
			Inkeys::Drawing::Draw3::RequestShapeEditorRefresh();
		});

		~ThemeChangeRegistration()
		{
			RemoveThemeChangeListener(token);
		}
	} themeChangeRegistration;

	std::atomic_bool contentStateUpdatesReady = false;
	std::atomic_bool pptPresentationActive = false;
	// 几何只使用渲染线程已接管的场景；语义发布不能提前改变在途帧的 dock 线。
	std::atomic_bool pptDockSceneActive = false;
	std::atomic<HWND> pptPresentationWindow = nullptr;
	std::atomic<HMONITOR> pptSceneMonitor = nullptr;
	// 多屏 3：桌面主栏所在屏的身份；空表示“跟随主屏”（启动、位于主屏或原屏已移除），句柄可能随拓扑变化失效。
	std::mutex sceneMonitorIdentityMutex;
	std::wstring sceneMonitorIdentity;
	std::mutex pptSceneMutex;
	Inkeys::UI::Bar::BarPptSceneState pptSceneState;
	std::mutex pptBusinessFocusMutex;
	std::function<void()> pptBusinessFocusCallback;
	Inkeys::UI::Bar::BarA2CallbackDispatcher endShowDispatcher;
	std::atomic_uint64_t autoCollapseSceneRevision{ 1 };
	std::atomic_bool whiteboardActive = false;
	std::atomic<WorkspaceScene> committedChromeScene = WorkspaceScene::Desktop;
}
extern constexpr double BarButtonHoverFadeDur = ButtonHoverFadeDurationSeconds;
// Rendering 与 topology 共享同一组 module-linkage 常量，拆分后不复制数值。
extern constexpr double BarDrawAttributeExpandedHeight = 185.0;
extern constexpr double BarDrawAttributeCompactWidth = 60.0;
extern constexpr double BarDrawAttributeCompactScale =
	BarDrawAttributeCompactWidth / BarDrawAttributeExpandedWidth;
extern constexpr double BarDrawAttributeCompactHeight =
	BarDrawAttributeExpandedHeight * BarDrawAttributeCompactScale;
extern constexpr double BarDrawAttributeThicknessHeight = 105.0;
extern constexpr double BarDrawAttributeThicknessControlHeight = 30.0;
extern constexpr double BarDrawAttributeSurfaceOpacity = 0.95;
extern constexpr double BarDrawAttributeThicknessContentInset =
	BarDrawAttributeGap * 2.0;
// 几何属性与绘制属性共用同一组分割线参数，保证光影和圆角一致。
extern constexpr double BarUiDividerRadius = 0.5;
extern constexpr double BarUiDividerCursorLightIntensity = 0.30;
extern constexpr double BarDrawAttributePenTypeButtonWidth = 115.0;
extern constexpr double BarDrawAttributePenTypeButtonHeight = 30.0;
extern constexpr double BarDrawAttributePenTypeLeft =
	BarDrawAttributeExpandedWidth - BarDrawAttributeGap
	- BarDrawAttributePenTypeButtonWidth;
extern constexpr double BarDrawAttributeThicknessDividerLeft =
	BarDrawAttributeGap;
extern constexpr double BarDrawAttributeThicknessDividerRight =
	BarDrawAttributePenTypeLeft - BarDrawAttributeGap;
extern constexpr double BarDrawAttributeThicknessDividerWidth =
	BarDrawAttributeThicknessDividerRight
	- BarDrawAttributeThicknessDividerLeft;
extern constexpr double BarDrawAttributeThicknessAdjustX =
	BarDrawAttributeThicknessDividerRight
	- BarDrawAttributeThicknessControlHeight;
extern constexpr double BarDrawAttributeThicknessPresetStartX =
	BarDrawAttributeThicknessAdjustX
	- (BarDrawAttributeThicknessControlHeight + BarDrawAttributeGap) * 3.0;
extern constexpr double BarDrawAttributePenTypeExtensionDividerX = 85.0;
extern constexpr double BarDrawAttributePenTypeExtensionWidth =
	BarDrawAttributePenTypeButtonWidth
	- BarDrawAttributePenTypeExtensionDividerX;
extern constexpr double BarDrawAttributePenTypeMenuRowHeight = 30.0;
extern constexpr double BarDrawAttributePenTypeMenuPadding = 5.0;
extern constexpr double BarDrawAttributePenTypeMenuCheckAreaWidth = 26.0;
extern constexpr double BarDrawAttributePenTypeMenuCheckSize = 12.0;
extern constexpr double BarDrawAttributePenTypeMenuCheckInset =
	(BarDrawAttributePenTypeMenuCheckAreaWidth
		- BarDrawAttributePenTypeMenuCheckSize) / 2.0;
extern constexpr double BarDrawAttributePenTypeMenuHeight =
	BarDrawAttributePenTypeMenuPadding * 2.0
	+ BarDrawAttributePenTypeMenuRowHeight * 2.0;
extern constexpr double BarGeometryAttributeExpandedWidth = 335.0;
extern constexpr double BarGeometryAttributeExpandedHeight = 100.0;
extern constexpr double BarGeometryAttributeCompactWidth = 60.0;
extern constexpr double BarGeometryAttributeCompactScale =
	BarGeometryAttributeCompactWidth / BarGeometryAttributeExpandedWidth;
extern constexpr double BarGeometryAttributeCompactHeight =
	BarGeometryAttributeExpandedHeight * BarGeometryAttributeCompactScale;
extern constexpr double BarGeometryAttributeGap = 5.0;
extern constexpr double BarGeometryAttributeThicknessButtonSize = 30.0;
extern constexpr double BarGeometryAttributeDividerCursorLightIntensity =
	BarUiDividerCursorLightIntensity;
extern constexpr double BarThicknessSliderTrackHeight = 4.0;
extern constexpr double BarThicknessSliderThumbCenterDiameter = 12.0;
extern constexpr double BarThicknessSliderThumbHoverCenterDiameter = 14.0;
extern constexpr double BarThicknessSliderThumbPressedCenterDiameter = 10.0;
extern constexpr double BarThicknessSliderThumbAnimationDur = 0.28;
	extern constexpr double BarThicknessSliderPressAnimationDur = 0.12;
	extern constexpr double BarThicknessPreviewPopupAnimationDur = 0.40;
	extern constexpr double BarThicknessPreviewNumberAnimationDur = 0.18;
	extern constexpr double BarThicknessPreviewPopupPadding = 8.0;
	extern constexpr double BarThicknessPreviewPopupThumbGap = 10.0;
	extern constexpr double BarThicknessPreviewAvoidGap = 5.0;
	extern constexpr double BarThicknessPreviewNumberGap = 5.0;
	extern constexpr double BarThicknessPreviewNumberInset = 5.0;
	extern constexpr double BarThicknessPreviewNumberFontSize = 13.0;
	// FineDial 激活区沿 Preview 展开方向排列，数值均为未缩放 DIP。
	extern constexpr double BarThicknessFineDialActivationPreviewBaseOpacity = 0.5;
	extern constexpr double BarThicknessFineDialActivationPreviewEnterDur = 0.18;
	extern constexpr double BarThicknessFineDialActivationPreviewFadeOutDur = 0.30;
	extern constexpr double BarThicknessFineDialSelectionTransitionDur = 0.18;
	extern constexpr double BarThicknessFineDialPopupPanelGapDip = 8.0;
	extern constexpr double BarThicknessFineDialTransitionDur = 0.28;
	extern constexpr double BarThicknessFineDialThetaLimit = 1.20;
	extern constexpr double BarThicknessFineDialDepthLiftDip = 4.0;
	extern constexpr double BarThicknessFineDialEdgeFadeStart = 0.68;
	extern constexpr double BarThicknessFineDialTickLengthDip = 7.0;
	extern constexpr double BarThicknessFineDialMajorTickLengthDip = 12.0;
	extern constexpr double BarThicknessFineDialSelectorWidthDip = 7.0;
	extern constexpr double BarThicknessFineDialSelectorHeightDip = 5.0;
	extern constexpr double BarThicknessSliderThumbMorphExitOpacity = 0.04;
	// 拖动改值后静止 0.5s 出提示，再 1.5s（合计 2.0s）进度走满并锁定粗细。
	extern constexpr double BarThicknessHoldHintAnimDur = 0.18;
	extern constexpr double BarThicknessHoldExchangeAnimDur = 0.12;
	// 圆环相对文字行高为 3/5，并比默认 5px 间隙更贴近文字。
	extern constexpr double BarThicknessHoldRingSizeScale = 3.0 / 5.0;
	extern constexpr double BarThicknessHoldRingTextGap = 2.0;
	extern constexpr double BarThicknessTooltipBadgeHeight = 24.0;
extern constexpr double BarThicknessTooltipIconSize = 14.0;
	extern constexpr double BarThicknessTooltipCloseButtonSize = 20.0;
extern constexpr double BarThicknessTooltipHitPadding = 2.0;
extern constexpr double BarThicknessTooltipPadding = 8.0;
extern constexpr double BarThicknessTooltipCloseReserve = 25.0;
extern constexpr double BarThicknessTooltipTitleFontSize = 12.0;
extern constexpr double BarThicknessTooltipBodyFontSize = 10.0;
extern constexpr double BarThicknessTooltipLineGap = 3.0;
extern constexpr double BarThicknessTooltipPopupGap =
	BarDrawAttributeThicknessContentInset;
extern constexpr double BarThicknessTooltipFillOpacity =
	BarDrawAttributeSurfaceOpacity;
extern constexpr double BarThicknessTooltipFrameOpacity = 0.18;
extern constexpr double BarColorSwatchFrameOpacity = 0.18;
// 取色器面板自身的尺寸与内部布局归 UI3 的取色器组件；这里只保留主栏摆放它用的间距与收拢比例。
extern constexpr double BarColorPickerPanelGap = BarDrawAttributeGap;
extern constexpr double BarColorPickerCompactScale = BarDrawAttributeCompactScale;
extern constexpr double BarColorPickerCompactWidth =
	ColorPickerPanelWidth * BarColorPickerCompactScale;
extern constexpr double BarColorPickerCompactHeight =
	ColorPickerPanelHeight * BarColorPickerCompactScale;
extern constexpr double BarMorePanelGap = 5.0;
// 主栏与浮层之间留出更明显的净空；网格单元仍沿用标准 5 DIP 间距。
extern constexpr double BarMorePanelAnchorGap = 12.0;
extern constexpr double BarMorePanelPadding = 5.0;
// 关闭按钮放在网格右侧的窄栏，不再占用面板顶部高度。
extern constexpr double BarMorePanelCloseSideWidth = 35.0;
extern constexpr double BarMorePanelSeparatorGap = 10.0;
extern constexpr double BarMorePanelCompactScale = 0.16;
extern constexpr double BarMorePanelCompactWidth = 60.0;
extern constexpr double BarMorePanelCompactHeight = 30.0;
// ====================
// 媒体

// 媒体操控类
void BarMediaClass::LoadFormat()
{
	formatCache = make_unique<FormatCache>(
		Inkeys::UI::RenderPipeline::DWriteFactory().Get());
}

// ====================
// 界面

Inkeys::UI::UI3::Ui3FiniteSignature BarUISetClass::ReadFiniteSignature(
	const StateModeVersionedSnapshot& tool)
{
	using namespace Inkeys::UI::Bar;
	Ui3FiniteSignature signature;
	const auto& attribute = barState.drawAttributeBar;
	const bool auxClosed = !attribute.penTypeMenuOpen && !attribute.colorPickerOpen
		&& attribute.thicknessViewMode == ThicknessViewMode::Preview
		&& !attribute.thicknessSliderHover && !attribute.thicknessSliderPinned
		&& !attribute.thicknessSliderPressed && !attribute.thicknessSliderDragging
		&& !attribute.thicknessPreviewDragging && !attribute.thicknessSliderCapture
		&& !attribute.thicknessFineDialDragging && !attribute.thicknessFineDialPhysicsActive
		&& !attribute.thicknessFineDialCandidateActive && !attribute.thicknessFineDialRangeTransitionActive
		&& !attribute.thicknessFineDialActivationPreviewActive && !attribute.thicknessFineDialActivationDwellActive
		&& !attribute.thicknessSliderHoldHintActive && !attribute.thicknessSliderHoldLocked
		&& !attribute.thicknessAnnotationHover && !attribute.thicknessAnnotationHoverGrace
		&& !attribute.thicknessAnnotationPinned && !attribute.thicknessOverflowHover
		&& !attribute.thicknessOverflowHoverGrace && !attribute.thicknessOverflowPinned
		&& !colorPicker.colorPickerPointerPressed && !attribute.colorPickerPointerCapture
		&& !colorPicker.colorPickerHoldHintActive && !colorPicker.colorPickerHoldLocked;
	signature.flags = (barState.fold ? 1u : 0u) | (barState.drawAttribute ? 2u : 0u)
		| (barState.geometryAttribute ? 4u : 0u) | (barState.moreExpanded ? 8u : 0u)
		| (barState.eraserAttribute ? 16u : 0u) | (barState.eraserSensitivityOpen ? 32u : 0u)
		| (auxClosed ? 64u : 0u);
	// 空闲签名位记录两项布局配置，不改变既有测试DTO尺寸。
	signature.flags |= BarMainLayoutSignatureFlags(NormalizeBarIconOrder(Inkeys::config.UI.Bar.IconOrder.load()),
		NormalizeBarExpandDirectionAdjustment(Inkeys::config.UI.Bar.ExpandDirectionAdjustment.load()));
	signature.validMask = 1;
	// 宽/色/工具版本来自同一快照，不用独立getter拼接不同代状态。
	signature.stateMode = static_cast<std::uint32_t>(tool.state.StateModeSelect);
	signature.penMode = static_cast<std::uint32_t>(tool.state.Pen.ModeSelect);
	signature.penColorRgb = GetPenColor(tool.state) & 0x00FFFFFFu;
	const float width = GetPenWidth(tool.state);
	signature.penWidthBits = std::bit_cast<std::uint32_t>(width);
	signature.toolRevision = tool.revision;
	if (tool.state.StateModeSelect == StateModeSelectEnum::IdtPen && !tool.state.laserActive
		&& isfinite(width) && width > 0.0f) signature.validMask |= 2;
	signature.mainSide = barState.widgetPosition.mainBar ? 1u : 0u;
	signature.primarySide = barState.widgetPosition.primaryBar ? 1u : 0u;
	signature.validMask |= 4;
	signature.thicknessView = static_cast<std::uint32_t>(attribute.thicknessViewMode.load());
	signature.validMask |= 8;
	signature.darkStyle = barStyle.darkStyle ? 1u : 0u;
	signature.validMask |= 16;
	double uiBaseScale = 0.0;
	// 环境只做一次非阻塞读取；锁忙/未知display不填零冒充有效mask。
	{
		unique_lock displayLock(pendingDisplayPublishMutex, std::try_to_lock);
		if (displayLock)
		{
			const auto serial = pendingDisplaySerial.load(std::memory_order_acquire);
			const auto dpi = pendingDisplayDpi.load(std::memory_order_relaxed);
			if (serial != 0 && (serial & 1ULL) == 0 && dpi != 0)
			{
				signature.displaySerial = serial;
				signature.dpi = dpi;
				uiBaseScale = pendingDisplayUiBaseScale.load(std::memory_order_relaxed);
				signature.validMask |= 32 | 64;
			}
		}
	}
	// wire 保留原字段名，倍率含 UI 基准/DPI 校正；Source 的 DPI×倍率仍还原真实 UI scale。
	const double configZoom = uiBaseScale * USER_DEFAULT_SCREEN_DPI
		/ (signature.dpi ? signature.dpi : USER_DEFAULT_SCREEN_DPI) * barStyle.configZoom;
	signature.configZoomBits = std::bit_cast<std::uint64_t>(configZoom);
	if (isfinite(configZoom) && configZoom > 0.0) signature.validMask |= 128;
	if (Inkeys::UI::Bar::WhiteboardActive() || Inkeys::UI::Bar::PptPresentationActive()) signature.validMask = 0;
	return signature;
}

std::atomic_uint64_t hostedBarInputsRevision{1};

namespace { std::mutex residentOpacityMutex; }

void BarUISetClass::SyncHostedStyle() noexcept
{
	// 桌面停放期间仍发布目标，白板在自己的批次内把同一组值用于全部控件。
	const auto& shared = DesktopBarInstance().barStyle;
	const int size = shared.requestedSizeMode.load();
	barStyle.appliedSizeMode = size;
	barStyle.requestedSizeMode = size;
	barStyle.requestedDarkStyle = shared.requestedDarkStyle.load();
	std::lock_guard lock(residentOpacityMutex);
	barStyle.requestedBackgroundOpacity = shared.requestedBackgroundOpacity.load();
	barStyle.requestedContentOpacity = shared.requestedContentOpacity.load();
}

void BarUISetClass::UpdateRendering(bool updateState)
{
	// 停放期间保留桌面实例的交互几何，回到桌面/PPT 时再投影当前共享工具。
	if (policy.workspaceTrim == Inkeys::UI::Bar::BarWorkspaceTrim::Workspace && whiteboardActive.load(std::memory_order_acquire))
	{
		Inkeys::UI::Bar::NotifyHostedBarInputsChanged();
		return;
	}
	// 历史/绘制回调的false请求只唤醒，不能等待可能回入其owner的状态锁。
	if (updateState)
	{
		lock_guard<mutex> lock(updateRenderingMutex);
		// 按钮、面板归位和粗细文字使用同一工具代次，再统一发布渲染请求。
		const auto stateMode = (policy.TrimForWhiteboard() || Inkeys::UI::UI3::CurrentUi3FiniteMutation()) ? GetStateModeSnapshot() : GetCommittedStateModeSnapshot();
		barButtonSet.StateUpdate(stateMode);
		// 仅在画笔模式刷新粗细文字，收起过程中保留最后一次有效显示。
		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtPen)
			barState.ThicknessDisplayUpdate(GetPenWidthMetrics(stateMode).resolvedWidthDip);
	}

	if (Inkeys::UI::UI3::CurrentUi3FiniteMutation())
	{
		const auto tool = GetStateModeVersionedSnapshot();
		const auto signature = ReadFiniteSignature(tool);
		// 规范化已结束；包括UpdateRendering(false)，仍在原Notify/Request之前封口。
		Inkeys::UI::UI3::FinishCurrentUi3FiniteAtRenderRequest(signature);
	}

	// 通知计算并渲染
	frameSignals.wait.Notify();
	if (specTarget.Kind() == FrameTargetKind::GdiCompatibleBitmap) Inkeys::UI::RenderPipeline::Request(
		Inkeys::UI::RenderPipeline::Client::Bar);
}

Inkeys::Drawing::Draw3::Bridge::EnvironmentSceneSnapshot BarUISetClass::ReadSceneFacts() const noexcept
{
	using namespace Inkeys::Drawing::Draw3;
	using Inkeys::UI::Bar::BarWorkspaceTrim;
	if (policy.workspaceTrim == BarWorkspaceTrim::Page) return {};
	const auto& source = testSceneFactsSource ? *testSceneFactsSource : ProductSceneFacts();
	const bool whiteboard = policy.workspaceTrim == BarWorkspaceTrim::Whiteboard;
	auto scene = source.Read(whiteboard ? Bridge::SceneEnvironment::Whiteboard : Bridge::SceneEnvironment::Desktop);
	if (!scene.revision)
	{
		const auto flags = testContentFlags.load(std::memory_order_acquire);
		scene.facts.hasContent = (flags & 1u) != 0;
		scene.facts.laserHoldsBar = (flags & 2u) != 0;
	}
	return scene;
}

Inkeys::UI::Bar::BarLogPrefix BarUISetClass::LogPrefix() const noexcept
{
	using namespace Inkeys::UI::Bar;
	if (policy.workspaceTrim == BarWorkspaceTrim::Page)
		return FormatBarLogPrefix(policy.workspaceTrim, std::nullopt);
	return FormatBarLogPrefix(policy.workspaceTrim, ReadSceneFacts().facts.workspace);
}

void BarUISetClass::SetTestSceneContent(bool hasContent, bool laserHoldsBar) noexcept
{
	testContentFlags.store((hasContent ? 1u : 0u) | (laserHoldsBar ? 2u : 0u), std::memory_order_release);
}

void BarUISetClass::RefreshSceneFacts(bool updateState)
{
	const auto scene = ReadSceneFacts();
	const auto facts = Inkeys::Drawing::Draw3::Bridge::ControlFactsFor(scene);
	const auto flags = (facts.hasContent ? 1u : 0u) | (facts.laserHoldsBar ? 2u : 0u)
		| (facts.canUndo ? 4u : 0u) | (facts.canRedo ? 8u : 0u);
	const auto changed = sceneControlFlags.exchange(flags, std::memory_order_acq_rel) ^ flags;
	// 同页内容编辑也递增场景修订；这里只按影响按钮的值变化请求一帧。
	const bool updateContent = updateState && (changed & 3u) != 0;
	if (updateContent || (changed & 12u) != 0) UpdateRendering(updateContent);
}

// 桌面宿主保持原定义位置及静态生存期。
namespace { BarUISetClass desktopBar; }
BarUISetClass& DesktopBarInstance() noexcept
{
	return desktopBar;
}

// ====================
// 环境

// 初始化

namespace Inkeys::UI::Bar
{
	void SetAnimationOptions(bool enable, double speedRate)
	{
		speedRate = isfinite(speedRate) ? clamp(speedRate, 0.1, 5.0) : 1.0;
		// 使用足够大的有限倍率统一完成普通动画、批次和 SVG 关键帧，不能用 0 让时间轴停住。
		UiAnimationEnabled = enable;
		UiAnimationSpeedRate = enable ? speedRate : 1.0e12;
		if (!enable) RequestBarBorderCursorSuspend();
		desktopBar.UpdateRendering(false);
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::PptPageMask());
	}

	void SetEdgeLightingOptions(bool enable, bool dynamic)
	{
		BarUiEdgeLightingEnabled = enable;
		BarUiDynamicEdgeLightingEnabled = dynamic;
		// 关闭任一级动态光门禁时，统一交给 Bar 窗口线程注销 Raw Input。
		if (!enable || !dynamic) RequestBarBorderCursorSuspend();
		desktopBar.UpdateRendering(false);
	}

	void NotifyHostedBarInputsChanged() noexcept
	{
		hostedBarInputsRevision.fetch_add(1, std::memory_order_release);
		WakeInteractionWorker();
	}

	void NotifyPluginBarComponentsChanged() noexcept
	{
		// 运行在发起修改的线程上（插件工作线程或宿主线程）：只做唤醒，不读写主栏状态。
		// 白板主栏：交互 worker 下一次轮询时同步并发布新快照，渲染图随快照同步。
		NotifyHostedBarInputsChanged();
		// 桌面主栏：不走 UpdateRendering——停放在白板后面时也要出一帧，帧首先同步注册表再早退，
		// 这样在白板里打开设置，组件库加入新组件时布局目录里已经有它。
		desktopBar.frameSignals.wait.Notify();
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
		// 设置的组件页：组件库列表与预览实例。
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Settings);
	}

	void NotifyPluginPolicyChanged() noexcept
	{
		// 运行在发起修改的线程上（插件工作线程或宿主线程）：只做唤醒，不读写主栏状态。
		// 白板主栏：交互 worker 经共享修订号重新投影并发布快照；桌面主栏：下一帧比较策略修订号后整块重画。
		NotifyHostedBarInputsChanged();
		desktopBar.frameSignals.wait.Notify();
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
	}

	static void PublishStyleChange() noexcept
	{
		// 独立宿主也可能已经登记，而桌面环境尚未停放。
		NotifyHostedBarInputsChanged();
		if (!whiteboardActive.load(std::memory_order_acquire)) desktopBar.UpdateRendering(false);
	}

	void SetThemeMode(int themeMode) noexcept
	{
		const bool darkStyle = Inkeys::ThemeModeUsesDarkStyle(themeMode);
		// 设置线程只发布主题目标，实际材质动画仍由串行渲染线程推进。
		if (desktopBar.barStyle.requestedDarkStyle.exchange(
			darkStyle, std::memory_order_acq_rel) != darkStyle)
			PublishStyleChange();
	}

	void SetSizeMode(int sizeMode) noexcept
	{
		const int normalized = static_cast<int>(NormalizeBarSizeMode(sizeMode));
		// 与主题一致：设置线程只发布目标，几何重建由渲染线程在帧首完成。
		if (desktopBar.barStyle.requestedSizeMode.exchange(
			normalized, std::memory_order_acq_rel) != normalized)
			PublishStyleChange();
	}

	BarSizeMode AppliedSizeMode() noexcept
	{
		return desktopBar.AppliedSizeMode();
	}

	void SetResidentOpacity(int backgroundPercent, int contentPercent) noexcept
	{
		{
			// 一次设置同时发布两个百分比，交互线程只能复制变更前或变更后的整组值。
			std::lock_guard lock(residentOpacityMutex);
			const bool backgroundChanged = desktopBar.barStyle.requestedBackgroundOpacity.exchange(
				backgroundPercent, std::memory_order_acq_rel) != backgroundPercent;
			const bool contentChanged = desktopBar.barStyle.requestedContentOpacity.exchange(
				contentPercent, std::memory_order_acq_rel) != contentPercent;
			if (!backgroundChanged && !contentChanged) return;
		}
		// 主栏帧首应用目标值；分页表面复用同一份已应用值，需要单独唤醒。
		PublishStyleChange();
		Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::PptPageMask());
		Inkeys::Drawing::Draw3::RequestShapeEditorRefresh();
	}

	void SetDebugOptions(bool enable, bool showFrameRate)
	{
		BarUiDebugModeEnabled = enable;
		BarUiDebugFrameRateEnabled = showFrameRate;
		// 渲染线程会比较新旧选项，只在需要时清除 FPS 文字或红框。
		desktopBar.UpdateRendering(false);
		Inkeys::UI::RenderPipeline::Request(
			Inkeys::UI::RenderPipeline::WhiteboardMask());
	}

	bool DebugModeEnabled() noexcept
	{
		return BarUiDebugModeEnabled;
	}

	void SetCurrentPageHasContent(bool hasContent, bool laserVisible) noexcept
	{
		desktopBar.SetTestSceneContent(hasContent, laserVisible);
		RefreshDesktopSceneFacts();
	}

	void RefreshDesktopSceneFacts()
	{
		desktopBar.RefreshSceneFacts(contentStateUpdatesReady.load(std::memory_order_acquire));
	}

	void RefreshToolState() noexcept
	{
		// 设置切模式即使未改变墨迹或工具，也必须重新计算按钮；早期 CLI 尚未建好预设。
		desktopBar.UpdateRendering(contentStateUpdatesReady.load(std::memory_order_acquire));
	}

	void SetPptPresentationActive(bool active) noexcept
	{
		if (pptPresentationActive.exchange(active, std::memory_order_acq_rel)
			== active) return;
		if (contentStateUpdatesReady.load(std::memory_order_acquire))
			desktopBar.UpdateRendering();
	}

	bool PptPresentationActive() noexcept
	{
		return pptPresentationActive.load(std::memory_order_acquire);
	}

	std::uint64_t AutoCollapseSceneRevision() noexcept
	{
		return autoCollapseSceneRevision.load(std::memory_order_acquire);
	}

	void PublishPptSession(std::uint64_t session, bool active, HWND showWindow) noexcept
	{
		bool changed = false;
		bool windowChanged = false;
		{
			std::scoped_lock lock(pptSceneMutex);
			// 先发布完整载荷，再开放场景边沿；渲染线程不能读到旧窗口或旧 dock 条件。
			windowChanged = pptPresentationWindow.exchange(active ? showWindow : nullptr,
				std::memory_order_acq_rel) != (active ? showWindow : nullptr);
			changed = pptPresentationActive.exchange(active, std::memory_order_acq_rel) != active;
			changed = pptSceneState.Publish(session, active) || changed;
		}
		// COM 这里只发布后台事实，稳定 chrome/桌面基线由协调 Commit 的通知更新。
		// 同场窗口锚变化只刷新布局，不重放场次进入和位置恢复。
		if (changed || windowChanged)
		{
			desktopBar.UpdateRendering(
				contentStateUpdatesReady.load(std::memory_order_acquire));
		}
	}
	std::optional<bool> ConsumePptSceneTransition() noexcept
	{
		std::scoped_lock lock(pptSceneMutex);
		const auto transition = pptSceneState.Take();
		if (transition.has_value())
			pptDockSceneActive.store(pptSceneState.active, std::memory_order_release);
		return transition;
	}
	HWND PptPresentationWindow() noexcept
	{
		return pptPresentationWindow.load(std::memory_order_acquire);
	}
	HMONITOR PptSceneMonitor() noexcept
	{
		return pptSceneMonitor.load(std::memory_order_acquire);
	}
	void UpdateSceneMonitor(HMONITOR monitor) noexcept
	{
		const auto snapshot = Inkeys::Display::GetSnapshot();
		const auto* info = snapshot && monitor ? snapshot->Find(monitor) : nullptr;
		// 落在主屏（或无法识别）记为跟随主屏：主屏变化时主栏随新主屏，满足“仍在原主屏则迁到新主屏”。
		const bool followPrimary = !info || info->primary;
		try
		{
			// 句柄与身份在同一把锁下成对写入，解析方不会读到两次更新拼出的组合。
			std::scoped_lock lock(sceneMonitorIdentityMutex);
			if (followPrimary) sceneMonitorIdentity.clear();
			else sceneMonitorIdentity = info->identity;
			pptSceneMonitor.store(followPrimary ? nullptr : monitor, std::memory_order_release);
		}
		catch (...) {}
		desktopBar.PublishDisplaySnapshot(snapshot);
	}
	const Inkeys::Display::MonitorInfo* ResolveSceneMonitor(const Inkeys::Display::Snapshot& snapshot) noexcept
	{
		try
		{
			std::scoped_lock lock(sceneMonitorIdentityMutex);
			const HMONITOR handle = pptSceneMonitor.load(std::memory_order_acquire);
			const auto resolved = ResolveBarSceneMonitor(snapshot, handle, sceneMonitorIdentity);
			if (!resolved.followPrimary)
			{
				if (resolved.handle != handle) pptSceneMonitor.store(resolved.handle, std::memory_order_release);
				return resolved.monitor;
			}
			// 所在屏已移除，或所在屏已成为主屏：改为跟随主屏，之后主屏变化时随新主屏迁移。
			pptSceneMonitor.store(nullptr, std::memory_order_release);
			sceneMonitorIdentity.clear();
			return resolved.monitor;
		}
		catch (...) { return snapshot.Primary(); }
	}
	void UpdatePptSceneMonitor(HWND window) noexcept
	{
		UpdateSceneMonitor(window && IsWindow(window)
			? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) : nullptr);
	}
	double SceneBottomDockInsetDip(bool folded) noexcept
	{
		const auto workspace = GetWorkspaceSceneSnapshot();
		const auto desktopScene = workspace.committed == WorkspaceScene::Whiteboard
			? committedChromeScene.load(std::memory_order_acquire) : workspace.committed;
		return ResolveBarWorkspaceBottomInsetDip(folded, false, desktopScene == WorkspaceScene::Presentation, false);
	}
	bool PptBusinessFocusAllowed() noexcept
	{
		return PptPresentationActive() && !GetWorkspaceSceneSnapshot().pending && !WhiteboardActive()
			&& !desktopBar.barState.drawAttributeBar.colorPickerOpen
			&& !desktopBar.barState.eraserAttribute;
	}
	void SetBusinessFocusCallback(std::function<void()> callback)
	{
		std::scoped_lock lock(pptBusinessFocusMutex);
		pptBusinessFocusCallback = std::move(callback);
	}
	void NotifyPptBusinessAction()
	{
		if (!PptBusinessFocusAllowed()) return;
		std::function<void()> callback;
		{
			std::scoped_lock lock(pptBusinessFocusMutex);
			callback = pptBusinessFocusCallback;
		}
		if (callback) callback();
	}
	void SetEndShowRequestCallback(std::function<void(std::uint64_t)> callback)
	{
		endShowDispatcher.SetStamped(std::move(callback));
	}
	void CompleteEndShowRequest(std::uint64_t request) noexcept
	{
		endShowDispatcher.Complete(request);
	}

	void SetEndShowCallback(std::function<void()> callback)
	{
		endShowDispatcher.Set(std::move(callback));
	}

	void RequestEndShow()
	{
		// 回调只投递原 PPT 业务队列，不能在 Bar 输入线程持锁执行。
		(void)endShowDispatcher.Dispatch();
	}

	void CompleteEndShowRequest() noexcept
	{
		endShowDispatcher.Complete();
	}

	void SetWhiteboardActive(bool active) noexcept
	{
		const auto scene = GetWorkspaceSceneSnapshot().committed;
		active = scene == WorkspaceScene::Whiteboard;
		whiteboardActive.store(active, std::memory_order_release);
		if (active) return; // 白板提交不改变桌面栏上一次生效的场景。
		const bool changed = committedChromeScene.exchange(scene, std::memory_order_acq_rel) != scene;
		if (changed)
		{
			autoCollapseSceneRevision.fetch_add(1, std::memory_order_acq_rel);
			desktopBar.SettleRecallChromeForWorkspace();
		}
		if (changed || contentStateUpdatesReady.load(std::memory_order_acquire)) desktopBar.UpdateRendering();
	}

	void CollapseAuxiliaryPanels(bool cancelCapture) noexcept
	{
		desktopBar.CollapseAuxiliaryPanels(cancelCapture);
	}

	bool WhiteboardActive() noexcept
	{
		return GetWorkspaceSceneSnapshot().committed == WorkspaceScene::Whiteboard;
	}

	bool HideWhiteboardSnapIndicator() noexcept
	{
		// 白板沿用真实拖动的资格门禁；程序入场/恢复不会建立吸附提示资格。
		return false;
	}

	void SetContentStateUpdatesReady(bool ready) noexcept
	{
		contentStateUpdatesReady.store(ready, std::memory_order_release);
		// 初始化窗口内可能已收到内容变化，再做一次完整状态同步。
		if (ready) desktopBar.UpdateRendering();
	}


}
