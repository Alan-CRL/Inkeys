#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <crtdbg.h>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <optional>

import Inkeys.UI.UI3.Animation;
import Inkeys.UI.UI3.AnimationRange;
import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.PenPreviewMotion;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.I18nFormat;

using namespace Inkeys::UI::UI3;

int RunWakeSignalTests();
int RunPresentDecisionTests();
int RunSurfaceTests();
int RunMessageTests();
int RunUi3InputTests();
int RunUi3GestureTests();
int RunUi3ProgressTests();
int RunDragSessionTests();
int RunBarLayoutModelTests();
int RunPluginTests();
int RunPanelLayoutModelTests();
int RunUi3ListLayoutTests();
int RunUi3PanelStackTests();
int RunWindowTests();
int RunWindowCommandCompletionTests();
int RunCanvasPolicyTests();
int RunWindowExitVisibilityTests();
int RunMessageBoxTests(bool runWindowTests);
int RunMessageBoxVisualTests(const char* outputDirectory);
int RunMessageBoxFirstFrameChildTest();
int RunDirtyRegionTests();
int RunVisualDirtyTests();
int RunWindowGeometryTests();
int RunFramePacingTests(bool benchmark);
int RunDraw3ContactInputBenchmarks();
int RunUpdateSecurityTests();
int RunToggleClickCoalescerTests();
int RunRenderSchedulerTests();
int RunStartupProgressTests();
int RunStartupPreviewStateTests();
int RunConfigMetadataTests();
int RunBarPresentationAlphaTests();
int RunBarThemeTests();
int RunBarLogoTests();
int RunBarLogoProfileExport(const char* outputPath);
int RunBarThemePaletteExport(const char* outputPath);
int RunUi3HarnessDisabledTests();
int RunSettingSessionStateTests();
int RunSettingEraserDemoTests();
int RunSettingDesignTests(bool copyOnly = false, bool eraserOnly = false, bool attentionOnly = false, bool generalOnly = false, bool fontPagesOnly = false);
int RunPptUiTests();
int RunPptSessionTests();
int RunPageControlTests();
int RunWhiteboardUiTests();
int RunFreezeStateTests();
int RunMagnifierCoordinatorTests();
int RunDisplayTests();
int RunDisplayProbe();
int RunBarDisplayTransitionTests();
int RunBarBottomDockTests();
int RunDraw3HapticTests();
int RunDraw3BridgeTests();
int RunDraw3ContactInputTests();
int RunDraw3ShapeRecognitionTests();
int RunDraw3ShapeRecognitionLogTests();
int RunDraw3ShapeRecognitionReplay(const char* logPath, const char* outputPath);
int RunDraw3RtsStartupTests();
int RunDraw3MouseInputTests();
int RunSpeedEraserTests();
int RunPalmEraserTests();
int RunCanvasDebugTests();
int RunDraw3DirtyRegionTests();
int RunDraw3SpatialIndexTests();
int RunDraw3EnvironmentTests();
int RunDraw3DeviceJournalTests();
int RunDraw3UInkDisplaySplitTests();
int RunDraw3CrossMonitorSplitTests();
int RunDraw3CanvasPanTests();
int RunDraw3FrameLatencyGateTests();
int RunDraw3UlwReadbackPacingTests();
int RunDraw3CompositionClockTests();
int RunDraw3DevicePerformanceTests();
int RunPenWidthTests();
int RunEraserAttributeTests();
int RunRecallAttributeTests();
int RunPresentationDescriptorTests();
int RunUiPointerTests();
int RunSettingPointerInputTests();
int RunAutoCollapseTests();
int RunKeyboardShortcutConfigTests();
int RunDesktopShortcutConfigTests();
int RunKeyboardShortcutInputTests();
int RunAutoCollapseInteractionTests();
int RunMouseHookTransportTests();
int RunStatusIndicatorTests();
int RunFatalWatchdogTests();

namespace
{
	int failureCount = 0;
	volatile double benchmarkSink = 0.0;

	void Check(bool condition, std::string_view name)
	{
		if (condition) return;
		++failureCount;
		std::cerr << "FAIL " << name << '\n';
	}

	bool Near(double lhs, double rhs, double epsilon = 0.000001)
	{
		return std::abs(lhs - rhs) <= epsilon;
	}

	void TestPredictRange()
	{
		// 静止值只贡献当前值；在途段按起点→目标乘曲线极值，回弹段可越过目标。
		UiValueClass settled(40.0);
		const auto still = UiPredictRange(settled);
		Check(still.minimum == 40.0 && still.maximum == 40.0, "settled value predicts only its current value");
		UiValueClass moving(0.0);
		moving.SetTar(100.0, 0.4);
		const auto curve = UiGetCurveExtrema(moving.activeCurve);
		const auto range = UiPredictRange(moving);
		Check(Near(range.minimum, (std::min)(0.0, 100.0 * curve.minimum)) && Near(range.maximum, 100.0 * curve.maximum) &&
			range.maximum >= 100.0, "moving value predicts the full segment including curve overshoot");
		UiValueClass keyed(0.0);
		keyed.SetTar(60.0, 0.4, 120.0);
		const auto keyRange = UiPredictRange(keyed);
		Check(keyed.hasMiddleV && keyRange.maximum >= 120.0 && keyRange.minimum <= 0.0,
			"middle keyframe contributes both segments");
	}

	void TestFontPixelSizes()
	{
		using Inkeys::UI::UI3::Detail::ResolveFontCorrectionTarget;
		Check(Near(ResolveFontCorrectionTarget(7.8,false)*7.8,7.0),
			"48 DIP target truncates 7.8px without rounding to 8px");
		for(const double target:{0.1,0.9,1.0,7.8,13.0,48.25})
		{
			const double c=ResolveFontCorrectionTarget(target,false);
			Check(c>=0.0 && c<=1.0 && Near(target*c,std::floor(target)),"target coefficient never enlarges stationary text");
			Check(ResolveFontCorrectionTarget(target,true)==1.0,"allow preference keeps original target");
		}
		for(const double invalid:{0.0,-1.0,std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity()})
			Check(ResolveFontCorrectionTarget(invalid,false)==0.0,"invalid font target is rejected");

		UiValueClass raw(13.0);
		UiFontCorrectionClass c;
		std::uint64_t serial=1;
		const auto sample=[&](double dt,bool allow=false){
			const UiAnimationAdvanceContextClass frame{dt,1.0,true,false};
			if(!raw.IsSame())(void)UiAdvanceAnimation(raw,frame);
			return static_cast<double>(raw.val)*0.6*c.Resolve(raw.tar*0.6,allow,serial++,frame,0.4);
		};
		Check(Near(sample(0),7.0),"font correction starts at the projected stationary endpoint");
		raw.SetTar(15.0,0.4);
		double previous=7.0;int fractional=0;
		for(int tick=0;tick<100;++tick)
		{
			const double pixel=sample(0.005);
			fractional+=std::abs(pixel-std::round(pixel))>0.00001;
			Check(std::abs(pixel-previous)<0.1,"font size trajectory stays continuous through its final frame");
			previous=pixel;
		}
		Check(fractional>30 && Near(previous,9.0) && !c.Active() && raw.tar==15.0,
			"intermediate font sizes stay fractional and converge without changing raw target");
		Check(Near(sample(0),previous),"first idle font frame has no additional floor jump");
		raw.SetTar(13.0,0.4);for(int tick=0;tick<30;++tick)(void)sample(0.004);
		const double before=static_cast<double>(raw.val)*0.6*c.Current();
		raw.SetTar(11.7,0.4);
		Check(Near(sample(0),before),"mid-animation retarget preserves the current visible font at zero dt");
		const auto sameSerial=serial++;
		const UiAnimationAdvanceContextClass frame{0.01,1.0,true,false};
		const double first=c.Resolve(11.7*0.6,false,sameSerial,frame,0.4);
		Check(c.Resolve(11.7*0.6,false,sameSerial,frame,0.4)==first,"same-frame duplicate text draw never advances twice");
		for(int tick=0;tick<160;++tick){raw.SetTar(11.7,0.4);(void)sample(0.005);}
		Check(Near(static_cast<double>(raw.val)*0.6*c.Current(),7.0)&&!c.Active(),
			"repeated nominal targets do not restart correction or source animation");
		raw.SetTar(13.0,0.4,12.0,true);
		(void)c.Resolve(7.8,false,serial++,{0,1,true,false},0.4);
		Check(raw.hasMiddleV&&raw.middleV==12.0&&raw.tar==13.0,"font correction preserves raw two-segment animation metadata");
		const double kept=c.Current();
		Check(c.Resolve(0.0,false,serial++,{0,1,true,false},0.4)==kept,
			"zero geometry exit preserves coefficient instead of forcing an extra collapse");
		(void)c.Resolve(7.8,false,serial++,{0,1,false,false},0.4);
		Check(Near(c.Current()*7.8,7.0)&&!c.Active(),"disabled animations directly land on the same projected target");
		(void)c.Resolve(7.8,true,serial++,{0,1,true,false},0.4);
		Check(Near(c.Current()*7.8,7.0)&&c.Active(),"enabling fractional fonts retargets from the current coefficient");
		c.ForceNext();(void)c.Resolve(7.8,true,serial++,{0,1,true,false},0.4);
		Check(c.Current()==1.0&&!c.Active(),"force replacement directly restores the allowed target");
	}

	void TestLocalizedFormatFallbacks()
	{
		using Inkeys::UI::Bar::Detail::FormatFrameRateText;
		using Inkeys::UI::Bar::Detail::FormatThicknessText;

		Check(FormatThicknessText(L"Size {}", 42) == L"Size 42",
			"localized thickness format");
		Check(FormatThicknessText(L"Size {", 42) == L"42",
			"localized thickness malformed fallback");
		using Inkeys::UI::Bar::Detail::FormatWidthDipNumber;
		using Inkeys::UI::Bar::Detail::FormatWidthDipText;
		using Inkeys::UI::Bar::Detail::StepFineDialDip;
		Check(FormatWidthDipText(L"Size {}", 3.0) == L"Size 3",
			"exact integer width label without unit");
		Check(FormatWidthDipNumber(1.9393939393939394) == L"2",
			"fractional classroom width label rounds for display");
		Check(FormatWidthDipNumber(4.5) == L"5"
			&& FormatWidthDipNumber(4.49) == L"4",
			"width display rounds positive half upward");
		Check(FormatWidthDipNumber(65535.999) == L"65536",
			"large fractional width label rounds safely");
		Check(FormatWidthDipNumber(0.36) == L"1",
			"sub-one width label never displays zero");
		Check(FormatWidthDipNumber(std::numeric_limits<double>::quiet_NaN()) == L"1"
			&& FormatWidthDipNumber(std::numeric_limits<double>::infinity()) == L"1"
			&& FormatWidthDipNumber(-1.0) == L"1",
			"invalid width label uses safe display fallback");
		Check(FormatWidthDipText(L"broken {", 1.9393939393939394) == L"2",
			"malformed width translation retains integer without unit");
		const double fineOrigin = 1.9393939393939394;
		// 轮盘起点先落到 0.1 DIP 网格，再按 0.1 步进；半步按绝对值向上，正反对称。
		Check(Near(StepFineDialDip(fineOrigin, fineOrigin, 0.1, 30.0), 1.9),
			"FineDial entering fractional value snaps origin to 0.1 DIP");
		Check(Near(StepFineDialDip(1.9, 1.96, 0.1, 30.0), 2.0)
			&& Near(StepFineDialDip(1.9, 1.84, 0.1, 30.0), 1.8)
			&& Near(StepFineDialDip(1.9, 1.95, 0.1, 30.0), 2.0)
			&& Near(StepFineDialDip(1.9, 1.85, 0.1, 30.0), 1.8)
			&& Near(StepFineDialDip(1.9, 1.94, 0.1, 30.0), 1.9)
			&& Near(StepFineDialDip(1.9, 1.86, 0.1, 30.0), 1.9)
			&& Near(StepFineDialDip(1.9, 2.9, 0.1, 30.0), 2.9),
			"FineDial steps by 0.1 DIP in both directions");
		using Inkeys::UI::Bar::Detail::FormatWidthDipDecimal;
		using Inkeys::UI::Bar::Detail::FormatWidthDipDecimalText;
		Check(FormatWidthDipDecimal(12.8) == L"12.8" && FormatWidthDipDecimal(16.0) == L"16"
			&& FormatWidthDipDecimal(1.9393939393939394) == L"1.9"
			&& FormatWidthDipDecimal(0.04) == L"0.1"
			&& FormatWidthDipDecimalText(L"Size {}", 4.8) == L"Size 4.8",
			"thickness reading shows one decimal and drops trailing .0");
		Check(FormatFrameRateText(L"{:.1f}/{:.1f}", 60.0, 120.0,
			L"Unavailable") == L"60.0/120.0",
			"localized frame rate format");
		Check(FormatFrameRateText(L"{:.1f}/{:.1f", 60.0, 120.0,
			L"Unavailable") == L"Unavailable",
			"localized frame rate malformed fallback");
	}

	void TestSharedBarButtonRuntime()
	{
		using namespace Inkeys::UI::Bar;
		const auto oneOne = ResolveButtonVisualMetrics(
			ButtonVisualLayoutKind::StandardOneOne);
		const auto twoOne = ResolveButtonVisualMetrics(
			ButtonVisualLayoutKind::StandardTwoOne);
		const auto twoTwo = ResolveButtonVisualMetrics(
			ButtonVisualLayoutKind::StandardTwoTwo);
		Check(Near(oneOne.buttonWidthDip, ButtonOneSideDip)
			&& Near(oneOne.buttonHeightDip, ButtonOneSideDip)
			&& Near(oneOne.iconSizeDip, 20.0)
			&& Near(oneOne.iconOffsetXDip, 0.0)
			&& Near(oneOne.iconOffsetYDip, 0.0),
			"shared oneOne metrics match Main Bar");
		Check(Near(twoOne.buttonWidthDip, ButtonTwoSideDip)
			&& Near(twoOne.buttonHeightDip, ButtonOneSideDip)
			&& Near(twoOne.iconSizeDip, 18.0)
			&& Near(twoOne.iconOffsetXDip, -21.0)
			&& Near(twoOne.primaryOffsetXDip, 11.5),
			"shared twoOne metrics match Main Bar");
		Check(Near(twoTwo.buttonWidthDip, ButtonTwoSideDip)
			&& Near(twoTwo.buttonHeightDip, ButtonTwoSideDip)
			&& Near(twoTwo.iconSizeDip, ButtonTwoTwoIconSizeDip)
			&& Near(twoTwo.iconOffsetYDip, ButtonTwoTwoIconOffsetYDip)
			&& Near(twoTwo.primaryOffsetYDip, ButtonTwoTwoLabelOffsetYDip),
			"shared twoTwo metrics match Main Bar");
	}

	void TestBarThicknessVisualTransitions()
	{
		constexpr std::array<double, 5> progressSamples{
			0.0, 0.25, 0.5, 0.75, 1.0 };
		double previousCurve = 1.0;
		double previousHighlighter = 0.0;
		for (double progress : progressSamples)
		{
			auto sample = ResolveBarThicknessPreviewMorph(progress);
			Check(sample.curveProgress <= previousCurve + 0.000001,
				"thickness preview curve changes continuously");
			Check(sample.highlighterProgress
				>= previousHighlighter - 0.000001,
				"thickness preview corners change continuously");
			previousCurve = sample.curveProgress;
			previousHighlighter = sample.highlighterProgress;
		}
		auto laserStart = ResolveBarThicknessPreviewMorph(0.0);
		auto highlighterEnd = ResolveBarThicknessPreviewMorph(1.0);
		Check(Near(laserStart.curveProgress, 1.0)
			&& Near(laserStart.highlighterProgress, 0.0)
			&& Near(highlighterEnd.curveProgress, 0.0)
			&& Near(highlighterEnd.highlighterProgress, 1.0),
			"laser and highlighter geometry use exact endpoints");

		// 实际推进并中途反向，验证 SetTar 从当前帧值续接而不是跳回端点。
		UiValueClass previewMorph(1.0);
		previewMorph.SetTar(0.0, 1.0);
		UiAdvanceAnimation(previewMorph,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		double reverseAnchor = previewMorph.val;
		Check(reverseAnchor > 0.0 && reverseAnchor < 1.0,
			"laser highlighter transition reaches an intermediate frame");
		Check(previewMorph.SetTar(1.0, 1.0)
			&& Near(previewMorph.startV, reverseAnchor)
			&& Near(previewMorph.val, reverseAnchor),
			"laser highlighter reversal captures the current geometry");
		UiAdvanceAnimation(previewMorph,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(previewMorph.val > reverseAnchor && previewMorph.val < 1.0,
			"laser highlighter reversal advances toward the new endpoint");

		UiValueClass laserCoreWhiteMix(0.0);
		laserCoreWhiteMix.SetTar(1.0, 1.0);
		UiAdvanceAnimation(laserCoreWhiteMix,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		double whiteReverseAnchor = laserCoreWhiteMix.val;
		constexpr COLORREF highlighterColor = RGB(80, 180, 120);
		constexpr COLORREF laserCoreColor = RGB(255, 255, 255);
		COLORREF enteringColor = MixUiColor(
			highlighterColor, laserCoreColor, whiteReverseAnchor);
		Check(enteringColor != highlighterColor && enteringColor != laserCoreColor,
			"laser core color has an intermediate white blend");
		laserCoreWhiteMix.SetTar(0.0, 1.0);
		Check(Near(laserCoreWhiteMix.startV, whiteReverseAnchor)
			&& Near(laserCoreWhiteMix.val, whiteReverseAnchor),
			"laser core color reversal preserves the current blend");
		UiAdvanceAnimation(laserCoreWhiteMix,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(laserCoreWhiteMix.val < whiteReverseAnchor
			&& laserCoreWhiteMix.val > 0.0,
			"laser core color reversal resumes toward highlighter");

		auto circleStart = ResolveBarThicknessPresetOpacity(0.0);
		auto contentGap = ResolveBarThicknessPresetOpacity(0.5);
		auto numberEnd = ResolveBarThicknessPresetOpacity(1.0);
		Check(Near(circleStart.circleOpacity, 1.0)
			&& Near(circleStart.numberOpacity, 0.0)
			&& Near(contentGap.circleOpacity, 0.0)
			&& Near(contentGap.numberOpacity, 0.0)
			&& Near(numberEnd.circleOpacity, 0.0)
			&& Near(numberEnd.numberOpacity, 1.0),
			"preset content retires outgoing before revealing incoming");
		Check(!BarThicknessPresetRetargetsCircle(
			BarThicknessPresetVisualKind::Number),
			"circle to number freezes outgoing circle diameter");
		Check(!BarThicknessPresetRetargetsNumber(
			BarThicknessPresetVisualKind::Number,
			BarThicknessPresetVisualKind::Circle),
			"number to circle freezes outgoing number value");
		Check(BarThicknessPresetRetargetsCircle(
			BarThicknessPresetVisualKind::Circle),
			"circle to circle permits diameter morph");
		BarThicknessPresetVisualKind currentPresetKind =
			BarThicknessPresetVisualKind::Circle;
		double lockedCircleDiameter = 6.0;
		int lockedNumberValue = 50;
		auto RetargetPreset = [&](BarThicknessPresetVisualKind targetKind,
			double targetCircleDiameter, int targetNumberValue)
		{
			if (targetKind != currentPresetKind)
			{
				if (BarThicknessPresetRetargetsNumber(
					currentPresetKind, targetKind))
					lockedNumberValue = targetNumberValue;
				currentPresetKind = targetKind;
			}
			if (BarThicknessPresetRetargetsCircle(currentPresetKind))
				lockedCircleDiameter = targetCircleDiameter;
		};
		RetargetPreset(BarThicknessPresetVisualKind::Number, 70.0, 70);
		Check(Near(lockedCircleDiameter, 6.0) && lockedNumberValue == 70,
			"circle to number freezes the circle and latches incoming text");
		RetargetPreset(BarThicknessPresetVisualKind::Circle, 3.0, 3);
		Check(Near(lockedCircleDiameter, 3.0) && lockedNumberValue == 70,
			"number to circle freezes outgoing text and retargets the circle");

		UiValueClass circleDiameter(3.0);
		circleDiameter.SetTar(6.0, 1.0);
		UiAdvanceAnimation(circleDiameter,
			UiAnimationAdvanceContextClass{ 0.5, 1.0, true, false });
		Check(Near(circleDiameter.val, 4.5),
			"pen to laser circle diameter has an intermediate value");

		UiValueClass presetNumberProgress(0.0);
		presetNumberProgress.SetTar(1.0, 1.0);
		UiAdvanceAnimation(presetNumberProgress,
			UiAnimationAdvanceContextClass{ 0.75, 1.0, true, false });
		double presetReverseAnchor = presetNumberProgress.val;
		presetNumberProgress.SetTar(0.0, 1.0);
		Check(Near(presetNumberProgress.startV, presetReverseAnchor)
			&& Near(presetNumberProgress.val, presetReverseAnchor),
			"number circle reversal preserves current opacity progress");
		UiAdvanceAnimation(presetNumberProgress,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(presetNumberProgress.val < presetReverseAnchor,
			"number circle reversal advances without endpoint flash");
		Check(ResolveBarThicknessPresetVisualKind(
			BarThicknessPreviewVisualKind::SoftPen)
				== BarThicknessPresetVisualKind::Circle
			&& ResolveBarThicknessPresetVisualKind(
				BarThicknessPreviewVisualKind::HardPen)
				== BarThicknessPresetVisualKind::Circle
			&& ResolveBarThicknessPresetVisualKind(
				BarThicknessPreviewVisualKind::Highlighter)
				== BarThicknessPresetVisualKind::Number
			&& ResolveBarThicknessPresetVisualKind(
				BarThicknessPreviewVisualKind::Laser)
				== BarThicknessPresetVisualKind::Circle,
			"draw attribute initializes the correct preset semantic for every tool");
		UiValueClass initializedHighlighterProgress(
			ResolveBarThicknessPresetVisualKind(
				BarThicknessPreviewVisualKind::Highlighter)
				== BarThicknessPresetVisualKind::Number ? 1.0 : 0.0);
		Check(initializedHighlighterProgress.IsSame()
			&& Near(initializedHighlighterProgress.val, 1.0),
			"highlighter initializes directly in the stable number state");

		Check(BarPenTypeSupportsExtension(
			BarThicknessPreviewVisualKind::SoftPen)
			&& BarPenTypeSupportsExtension(
				BarThicknessPreviewVisualKind::HardPen)
			&& BarPenTypeSupportsExtension(
				BarThicknessPreviewVisualKind::Highlighter)
			&& !BarPenTypeSupportsExtension(
				BarThicknessPreviewVisualKind::Laser)
			&& !BarPenTypeSupportsExtension(
				BarThicknessPreviewVisualKind::Unsupported),
			"pen type extension eligibility matches all four tools");
		auto anchor = ResolveBarPenTypeExtensionAnchor(42.5, 73.25, 18.0);
		Check(Near(anchor.x, 60.5) && Near(anchor.y, 73.25),
			"extension anchor follows selected button current geometry");
		UiValueClass extensionProgress(1.0);
		extensionProgress.SetTar(0.0, 1.0);
		UiAdvanceAnimation(extensionProgress,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		auto fadingExtension = ResolveBarPenTypeExtensionPresentation(
			false, extensionProgress.val, 0.8);
		Check(!fadingExtension.interactive
			&& fadingExtension.opacity > 0.0
			&& fadingExtension.opacity < 0.8,
			"extension disables hit immediately while its visual fades");
		UiColorClass selectedButtonColor(RGB(40, 40, 40));
		selectedButtonColor.SetTar(RGB(0, 180, 190), 1.0);
		UiAdvanceAnimation(selectedButtonColor,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		COLORREF extensionColor = ResolveBarPenTypeExtensionColor(
			selectedButtonColor.val);
		Check(extensionColor == static_cast<COLORREF>(selectedButtonColor.val)
			&& extensionColor != RGB(0, 180, 190),
			"extension color follows button animation instead of jumping to accent");

		auto softSlot = ResolveBarPenTypeExtensionSlot(
			BarThicknessPreviewVisualKind::SoftPen);
		auto hardSlot = ResolveBarPenTypeExtensionSlot(
			BarThicknessPreviewVisualKind::HardPen);
		auto highlighterSlot = ResolveBarPenTypeExtensionSlot(
			BarThicknessPreviewVisualKind::Highlighter);
		Check(softSlot && hardSlot && highlighterSlot
			&& *softSlot != *hardSlot && *softSlot != *highlighterSlot
			&& *hardSlot != *highlighterSlot
			&& !ResolveBarPenTypeExtensionSlot(
				BarThicknessPreviewVisualKind::Laser),
			"every supported pen owns an independent extension slot");
		UiValueClass oldExtension(1.0);
		UiValueClass newExtension(0.0);
		oldExtension.SetTar(0.0, 0.4);
		newExtension.SetTar(1.0, 0.4);
		UiAdvanceAnimation(oldExtension,
			UiAnimationAdvanceContextClass{ 0.2, 1.0, true, false });
		UiAdvanceAnimation(newExtension,
			UiAnimationAdvanceContextClass{ 0.2, 1.0, true, false });
		Check(oldExtension.val > 0.0 && oldExtension.val < 1.0
			&& newExtension.val > 0.0 && newExtension.val < 1.0,
			"old and new pen extension visuals cross fade together");
		Check(ResolveBarAnnotationPopupTitle(
			BarThicknessPreviewVisualKind::SoftPen)
				== BarAnnotationPopupTitleKind::FixedThicknessUnsupported
			&& ResolveBarAnnotationPopupTitle(
				BarThicknessPreviewVisualKind::HardPen)
				== BarAnnotationPopupTitleKind::Unavailable
			&& ResolveBarAnnotationPopupTitle(
				BarThicknessPreviewVisualKind::Highlighter)
				== BarAnnotationPopupTitleKind::Unavailable,
			"annotation popup title follows its latched pen anchor");

		auto phase = BarLaserPreviewPhase::NonLaserStable;
		phase = ResolveBarLaserPreviewPhase(
			phase, true, false, true, true, false);
		Check(phase == BarLaserPreviewPhase::EnteringCore,
			"laser entry starts with the core phase");
		phase = ResolveBarLaserPreviewPhase(
			phase, true, false, false, true, false);
		Check(phase == BarLaserPreviewPhase::EnteringCore,
			"laser shell waits for the core endpoint");
		phase = ResolveBarLaserPreviewPhase(
			phase, true, true, false, true, false);
		Check(phase == BarLaserPreviewPhase::EnteringShell,
			"laser shell starts after the core endpoint");
		phase = ResolveBarLaserPreviewPhase(
			phase, true, true, false, false, true);
		Check(phase == BarLaserPreviewPhase::LaserStable,
			"laser entry reaches its stable phase");
		phase = ResolveBarLaserPreviewPhase(
			phase, false, true, false, false, true);
		Check(phase == BarLaserPreviewPhase::LeavingShell,
			"laser exit retires the shell first");
		phase = ResolveBarLaserPreviewPhase(
			phase, false, true, false, true, false);
		Check(phase == BarLaserPreviewPhase::LeavingCore,
			"laser core changes only after the shell is hidden");
		phase = ResolveBarLaserPreviewPhase(
			phase, false, false, true, true, false);
		Check(phase == BarLaserPreviewPhase::NonLaserStable,
			"laser exit reaches the non-laser endpoint");

		phase = BarLaserPreviewPhase::EnteringShell;
		phase = ResolveBarLaserPreviewPhase(
			phase, false, true, false, false, false);
		Check(phase == BarLaserPreviewPhase::LeavingShell,
			"shell reversal continues from its current value");
		phase = ResolveBarLaserPreviewPhase(
			phase, true, true, false, false, false);
		Check(phase == BarLaserPreviewPhase::EnteringShell,
			"shell can reverse back toward laser without resetting");
		phase = BarLaserPreviewPhase::LeavingCore;
		phase = ResolveBarLaserPreviewPhase(
			phase, true, false, false, true, false);
		Check(phase == BarLaserPreviewPhase::EnteringCore,
			"core reversal continues from its current semantic values");

		const auto enteringCorePolicy = ResolveBarLaserPreviewTargetPolicy(
			BarLaserPreviewPhase::EnteringCore);
		const auto enteringShellPolicy = ResolveBarLaserPreviewTargetPolicy(
			BarLaserPreviewPhase::EnteringShell);
		const auto leavingShellPolicy = ResolveBarLaserPreviewTargetPolicy(
			BarLaserPreviewPhase::LeavingShell);
		const auto leavingCorePolicy = ResolveBarLaserPreviewTargetPolicy(
			BarLaserPreviewPhase::LeavingCore);
		Check(enteringCorePolicy.core
				== BarLaserPreviewSemanticTarget::Laser
			&& enteringCorePolicy.outer
				== BarLaserPreviewSemanticTarget::Laser
			&& !enteringCorePolicy.shellExpanded,
			"entering core targets laser semantics while shell stays hidden");
		Check(enteringShellPolicy.core
				== BarLaserPreviewSemanticTarget::Hold
			&& enteringShellPolicy.outer
				== BarLaserPreviewSemanticTarget::Hold
			&& enteringShellPolicy.shellExpanded,
			"entering shell keeps the latched laser endpoints");
		Check(leavingShellPolicy.core
				== BarLaserPreviewSemanticTarget::Hold
			&& leavingShellPolicy.outer
				== BarLaserPreviewSemanticTarget::Hold
			&& !leavingShellPolicy.shellExpanded,
			"leaving shell changes only the shell target");
		Check(leavingCorePolicy.core
				== BarLaserPreviewSemanticTarget::NonLaser
			&& leavingCorePolicy.outer
				== BarLaserPreviewSemanticTarget::NonLaser
			&& !leavingCorePolicy.shellExpanded,
			"leaving core finally targets non-laser semantics");

		double lockedCoreTarget = 2.0;
		double lockedOuterTarget = 6.0;
		double lockedMorphTarget = 0.0;
		double lockedWhiteTarget = 1.0;
		const double newNonLaserThickness = 18.0;
		auto ApplySemanticPolicy = [&](BarLaserPreviewTargetPolicy policy)
		{
			if (policy.core == BarLaserPreviewSemanticTarget::NonLaser)
			{
				lockedCoreTarget = newNonLaserThickness;
				lockedMorphTarget = 1.0;
				lockedWhiteTarget = 0.0;
			}
			if (policy.outer == BarLaserPreviewSemanticTarget::NonLaser)
				lockedOuterTarget = newNonLaserThickness;
		};
		ApplySemanticPolicy(leavingShellPolicy);
		Check(Near(lockedCoreTarget, 2.0)
			&& Near(lockedOuterTarget, 6.0)
			&& Near(lockedMorphTarget, 0.0)
			&& Near(lockedWhiteTarget, 1.0),
			"leaving shell preserves every latched laser target");
		ApplySemanticPolicy(leavingCorePolicy);
		Check(Near(lockedCoreTarget, newNonLaserThickness)
			&& Near(lockedOuterTarget, newNonLaserThickness)
			&& Near(lockedMorphTarget, 1.0)
			&& Near(lockedWhiteTarget, 0.0),
			"leaving core releases all semantics toward the new pen");

		Check(Near(ResolveBarLaserPreviewEnvelopeThickness(2.0, 6.0, 0.5),
			4.0)
			&& Near(ResolveBarLaserPreviewEnvelopeThickness(6.0, 2.0, 0.5),
				6.0),
			"laser preview envelope contains both core and current shell widths");

		constexpr double previewLeft = 10.0;
		constexpr double previewRight = 110.0;
		auto ResolveRoundedLayerCenters = [&](double layerThickness,
			const BarLaserPreviewLayerGeometry& geometry)
			{
				return std::pair{
					previewLeft + geometry.horizontalInset + layerThickness / 2.0,
					previewRight - geometry.horizontalInset - layerThickness / 2.0,
				};
			};
		const auto laserCoreLayer = ResolveBarLaserPreviewLayerGeometry(
			2.0, 6.0, 0.0, 2.0);
		const auto laserCoreCenters = ResolveRoundedLayerCenters(
			2.0, laserCoreLayer);
		bool shellCentersStayAligned = true;
		for (double shellProgress : { 0.0, 0.5, 1.0 })
		{
			double shellThickness = 2.0 + (6.0 - 2.0) * shellProgress;
			auto shellLayer = ResolveBarLaserPreviewLayerGeometry(
				shellThickness, 6.0, 0.0, 2.0);
			auto shellCenters = ResolveRoundedLayerCenters(
				shellThickness, shellLayer);
			shellCentersStayAligned = shellCentersStayAligned
				&& Near(shellCenters.first, laserCoreCenters.first)
				&& Near(shellCenters.second, laserCoreCenters.second);
		}
		Check(shellCentersStayAligned
			&& Near(laserCoreCenters.first, previewLeft + 3.0)
			&& Near(laserCoreCenters.second, previewRight - 3.0),
			"laser core and shell share cap centers throughout shell reveal");

		auto ResolveCenterSpan = [&](double animatedOuterDiameter)
			{
				auto geometry = ResolveBarLaserPreviewLayerGeometry(
					2.0, animatedOuterDiameter, 0.0, 2.0);
				return (previewRight - previewLeft) - geometry.endpointDiameter;
			};
		UiValueClass thinPenEndpoint(3.0);
		thinPenEndpoint.SetTar(6.0, 0.4);
		double thinStartSpan = ResolveCenterSpan(thinPenEndpoint.val);
		UiAdvanceAnimation(thinPenEndpoint,
			UiAnimationAdvanceContextClass{ 0.2, 1.0, true, false });
		double thinMiddleSpan = ResolveCenterSpan(thinPenEndpoint.val);
		UiAdvanceAnimation(thinPenEndpoint,
			UiAnimationAdvanceContextClass{ 0.2, 1.0, true, false });
		double thinEndSpan = ResolveCenterSpan(thinPenEndpoint.val);
		Check(thinStartSpan > thinMiddleSpan && thinMiddleSpan > thinEndSpan
			&& Near(thinEndSpan, previewRight - previewLeft - 6.0),
			"thin pen entry continuously narrows the laser core center span");
		UiValueClass thickPenEndpoint(12.0);
		thickPenEndpoint.SetTar(6.0, 0.4);
		double thickStartSpan = ResolveCenterSpan(thickPenEndpoint.val);
		UiAdvanceAnimation(thickPenEndpoint,
			UiAnimationAdvanceContextClass{ 0.2, 1.0, true, false });
		double thickMiddleSpan = ResolveCenterSpan(thickPenEndpoint.val);
		UiAdvanceAnimation(thickPenEndpoint,
			UiAnimationAdvanceContextClass{ 0.2, 1.0, true, false });
		double thickEndSpan = ResolveCenterSpan(thickPenEndpoint.val);
		Check(thickStartSpan < thickMiddleSpan && thickMiddleSpan < thickEndSpan
			&& Near(thickEndSpan, previewRight - previewLeft - 6.0),
			"thick pen entry continuously widens the laser core center span");

		double reverseStartDiameter = thinPenEndpoint.val;
		thinPenEndpoint.SetTar(3.0, 0.4);
		Check(Near(thinPenEndpoint.val, reverseStartDiameter),
			"laser endpoint reverse preserves the handoff frame");
		UiAdvanceAnimation(thinPenEndpoint,
			UiAnimationAdvanceContextClass{ 0.2, 1.0, true, false });
		Check(ResolveCenterSpan(thinPenEndpoint.val)
			> ResolveCenterSpan(reverseStartDiameter),
			"laser endpoint reverse continues from the current span");

		auto sliderMiddleCoreLayer = ResolveBarLaserPreviewLayerGeometry(
			2.0, 6.0, 0.5, 2.0);
		auto sliderMiddleShellLayer = ResolveBarLaserPreviewLayerGeometry(
			4.0, 6.0, 0.5, 2.0);
		auto sliderTrackLayer = ResolveBarLaserPreviewLayerGeometry(
			2.0, 6.0, 1.0, 2.0);
		auto sliderMiddleCoreCenters = ResolveRoundedLayerCenters(
			2.0, sliderMiddleCoreLayer);
		auto sliderMiddleShellCenters = ResolveRoundedLayerCenters(
			4.0, sliderMiddleShellLayer);
		Check(Near(sliderMiddleCoreLayer.endpointDiameter, 4.0)
			&& Near(sliderMiddleCoreLayer.horizontalInset, 1.0)
			&& Near(sliderMiddleShellLayer.endpointDiameter, 4.0)
			&& Near(sliderMiddleShellLayer.horizontalInset, 0.0)
			&& Near(sliderMiddleCoreCenters.first, sliderMiddleShellCenters.first)
			&& Near(sliderMiddleCoreCenters.second, sliderMiddleShellCenters.second)
			&& Near(sliderTrackLayer.endpointDiameter, 2.0)
			&& Near(sliderTrackLayer.horizontalInset, 0.0),
			"slider morph keeps layer centers aligned while moving to the track");
	}

	double ApplyLegacyPowCurve(UiCurveEnum curve, double progress)
	{
		constexpr double back = 1.1;
		progress = std::clamp(progress, 0.0, 1.0);
		switch (curve)
		{
		case UiCurveEnum::EaseOutCubic:
			return 1.0 - std::pow(1.0 - progress, 3.0);
		case UiCurveEnum::EaseInOutCubic:
			return progress < 0.5
				? 4.0 * progress * progress * progress
				: 1.0 - std::pow(-2.0 * progress + 2.0, 3.0) / 2.0;
		case UiCurveEnum::EaseOutBack:
			return 1.0 + (back + 1.0) * std::pow(progress - 1.0, 3.0)
				+ back * std::pow(progress - 1.0, 2.0);
		case UiCurveEnum::EaseInOutBack:
		{
			double c2 = back * 1.525;
			return progress < 0.5
				? std::pow(2.0 * progress, 2.0)
					* ((c2 + 1.0) * 2.0 * progress - c2) / 2.0
				: (std::pow(2.0 * progress - 2.0, 2.0)
					* ((c2 + 1.0) * (progress * 2.0 - 2.0) + c2) + 2.0) / 2.0;
		}
		default: return progress;
		}
	}

	void TestCurvesAndTimelines()
	{
		struct CurveSample
		{
			UiCurveEnum curve;
			double progress;
			double expected;
			std::string_view name;
		};
		constexpr std::array curveSamples{
			CurveSample{ UiCurveEnum::Linear, 0.25, 0.25, "linear quarter" },
			CurveSample{ UiCurveEnum::EaseInSine, 0.5, 0.2928932188134524,
				"sine in midpoint" },
			CurveSample{ UiCurveEnum::EaseOutSine, 0.5, 0.7071067811865476,
				"sine out midpoint" },
			CurveSample{ UiCurveEnum::EaseInOutSine, 0.5, 0.5,
				"sine in-out midpoint" },
			CurveSample{ UiCurveEnum::EaseInCubic, 0.5, 0.125,
				"cubic in midpoint" },
			CurveSample{ UiCurveEnum::EaseOutCubic, 0.5, 0.875,
				"cubic out midpoint" },
			CurveSample{ UiCurveEnum::EaseInOutCubic, 0.25, 0.0625,
				"cubic in-out quarter" },
			CurveSample{ UiCurveEnum::EaseInBack, 0.5, -0.0125,
				"back in undershoot" },
			CurveSample{ UiCurveEnum::EaseOutBack, 0.5, 1.0125,
				"back out overshoot" },
			CurveSample{ UiCurveEnum::EaseInOutBack, 0.25, -0.04234375,
				"back in-out undershoot" },
		};
		for (const auto& sample : curveSamples)
		{
			Check(Near(UiApplyCurve(sample.curve, sample.progress), sample.expected),
				sample.name);
		}

		struct LegacyCurveCase
		{
			UiCurveEnum curve;
			std::string_view name;
		};
		constexpr std::array legacyCurveCases{
			LegacyCurveCase{ UiCurveEnum::EaseOutCubic,
				"optimized cubic out matches legacy pow" },
			LegacyCurveCase{ UiCurveEnum::EaseInOutCubic,
				"optimized cubic in-out matches legacy pow" },
			LegacyCurveCase{ UiCurveEnum::EaseOutBack,
				"optimized back out matches legacy pow" },
			LegacyCurveCase{ UiCurveEnum::EaseInOutBack,
				"optimized back in-out matches legacy pow" },
		};
		constexpr double legacyCurveEpsilon = 1.0e-12;
		for (const auto& legacyCase : legacyCurveCases)
		{
			// 冻结旧公式并逐点比对，确保展开乘法不改变曲线视觉语义。
			bool matchesLegacy = true;
			for (int point = 0; point <= 1000; ++point)
			{
				double progress = static_cast<double>(point) / 1000.0;
				if (Near(UiApplyCurve(legacyCase.curve, progress),
					ApplyLegacyPowCurve(legacyCase.curve, progress),
					legacyCurveEpsilon)) continue;
				matchesLegacy = false;
				break;
			}
			Check(matchesLegacy, legacyCase.name);
		}

		constexpr std::array curves{
			UiCurveEnum::Linear,
			UiCurveEnum::EaseInSine,
			UiCurveEnum::EaseOutSine,
			UiCurveEnum::EaseInOutSine,
			UiCurveEnum::EaseInCubic,
			UiCurveEnum::EaseOutCubic,
			UiCurveEnum::EaseInOutCubic,
			UiCurveEnum::EaseInBack,
			UiCurveEnum::EaseOutBack,
			UiCurveEnum::EaseInOutBack,
		};
		for (auto curve : curves)
		{
			Check(Near(UiApplyCurve(curve, 0.0), 0.0), "curve starts at zero");
			Check(Near(UiApplyCurve(curve, 1.0), 1.0), "curve ends at one");
			Check(Near(UiApplyCurveRange(curve, 0.35, 0.35), 0.0),
				"curve range starts at zero");
			Check(Near(UiApplyCurveRange(curve, 0.35, 1.0), 1.0),
				"curve range ends at one");
		}
		Check(Near(UiApplyCurve(UiCurveEnum::EaseOutBack, -1.0), 0.0),
			"curve clamps negative progress");
		Check(Near(UiApplyCurve(UiCurveEnum::EaseInBack, 2.0), 1.0),
			"curve clamps progress above one");

		// 续接区间必须从当前相位重新归一化，Back 则从剩余段重建回弹。
		Check(Near(UiApplyCurveRange(
			UiCurveEnum::Linear, 0.25, 0.625), 0.5),
			"linear range continuation midpoint");
		Check(Near(UiApplyCurveRange(
			UiCurveEnum::EaseInCubic, 0.25, 0.625), 0.23214285714285715),
			"cubic range continuation midpoint");
		Check(Near(UiApplyCurveRange(
			UiCurveEnum::EaseOutBack, 0.25, 0.625), 1.0125),
			"back range continuation rebuilds remaining segment");

		UiTimelineClass timeline;
		timeline.Restart(2.0);
		timeline.Advance(1.0, 1.0);
		Check(Near(timeline.GetProgress(), 0.5), "timeline reaches midpoint");
		Check(Near(timeline.GetRemainingDuration(), 1.0), "timeline remaining duration");
		Check(timeline.CanJoin(), "timeline joins at exact midpoint");
		timeline.Advance(0.001, 1.0);
		Check(!timeline.CanJoin(), "timeline rejects after midpoint");

		UiKeyframeTimelineClass keyframe;
		keyframe.Start(1.0, 0.5);
		auto first = keyframe.Advance(0.6, 1.0);
		Check(first.reachedKeyframe && Near(first.progress, 0.5),
			"keyframe crossing reports midpoint once");
		auto second = keyframe.Advance(0.1, 1.0);
		Check(!second.reachedKeyframe, "keyframe is not reported twice");
		auto final = keyframe.Advance(1.0, 1.0);
		Check(final.finished && !keyframe.IsActive(), "keyframe timeline finishes");

		// 内容切换依赖同一时间轴：跨中点时替换一次，前后帧都不能重复替换。
		std::wstring content = L"old";
		const std::wstring pendingContent = L"new";
		int contentReplacementCount = 0;
		auto ApplyContentKeyframe = [&](const UiKeyframeTimelineResultClass& result)
			{
				if (!result.reachedKeyframe) return;
				content = pendingContent;
				++contentReplacementCount;
			};
		UiKeyframeTimelineClass contentTransition;
		contentTransition.Start(1.0, 0.5);
		ApplyContentKeyframe(contentTransition.Advance(0.2, 1.0));
		Check(content == L"old" && contentReplacementCount == 0,
			"content remains old before transition keyframe");
		auto contentCrossing = contentTransition.Advance(0.4, 1.0);
		ApplyContentKeyframe(contentCrossing);
		Check(Near(contentCrossing.progress, 0.5) && content == L"new"
			&& contentReplacementCount == 1,
			"content changes exactly at transition keyframe");
		ApplyContentKeyframe(contentTransition.Advance(0.1, 1.0));
		ApplyContentKeyframe(contentTransition.Advance(1.0, 1.0));
		Check(contentReplacementCount == 1,
			"content transition does not apply target twice");

		UiKeyframeTimelineClass immediateContentTransition;
		immediateContentTransition.Start(0.0, 0.5);
		auto immediate = immediateContentTransition.Advance(0.01, 1.0);
		Check(immediate.reachedKeyframe && immediate.finished,
			"zero-duration content transition applies immediately");
		UiKeyframeTimelineClass disabledContentTransition;
		disabledContentTransition.Start(1.0, 0.5);
		const auto idleContent = disabledContentTransition.Advance(0.0, 1.0e12);
		Check(!idleContent.finished && disabledContentTransition.IsActive(),
			"zero-time idle frame preserves enabled content transition");
		const bool previousAnimationEnabled = UiAnimationEnabled;
		UiAnimationEnabled = false;
		const auto disabledContent = disabledContentTransition.Advance(0.0, 1.0e12);
		UiAnimationEnabled = previousAnimationEnabled;
		Check(disabledContent.reachedKeyframe && disabledContent.finished
			&& Near(disabledContent.progress, 1.0)
			&& !disabledContentTransition.IsActive(),
			"disabled content transition commits its keyframe on the idle wake");
	}

	void TestCenteredHiddenButtonRejoinsLayoutBatch()
	{
		using namespace Inkeys::UI::Bar;
		for (bool opensRight : { true, false })
			for (double zoom : { 1.0, 1.5 })
				for (double initialWidth : { 400.0, 560.0 })
				{
					UiValueClass hiddenX(190.0);
					hiddenX.SetTar(115.0, 0.4);
					UiAdvanceAnimation(hiddenX, { 0.1, 1.0, true, false });
					const double childStart = hiddenX.val;
					const double finalWidth = initialWidth - (childStart - 115.0) * 2.0;
					const double side = opensRight ? 1.0 : -1.0;
					UiValueClass barWidth(initialWidth);
					UiValueClass barX(side * (50.0 + initialWidth / 2.0));
					const auto startRoot = ResolveBarBottomDockCenteredRootPlacement(
						960.0, 81.0, barX.val, barWidth.val + 1.0);
					const double startScreen = (startRoot.mainCenterDip + barX.val
						- barWidth.val / 2.0 + childStart) * zoom;
					const UiCurveSpecClass curve{
						UiCurveEnum::EaseOutCubic, UiCurveEnum::EaseOutCubic, 0.0, false };
					barWidth.SetTar(finalWidth, 0.4, std::nullopt, false, curve);
					barX.SetTar(side * (50.0 + finalWidth / 2.0), 0.4, std::nullopt, false, curve);
					// 来源锚点仍是 115；旧 SetTar 的同目标早退会留下另一条局部时间线。
					Check(UiSetLayoutPositionTarget(hiddenX, 115.0, 0.4, true, curve),
						"new layout batch rejoins a hidden child already travelling to the same anchor");
					for (int frame = 0; frame < 30; ++frame)
					{
						Check(!UiSetLayoutPositionTarget(hiddenX, 115.0, 0.4, false, curve),
							"ordinary centered frames do not restart hidden-child animation");
						UiAdvanceAnimation(hiddenX, { 1.0 / 60.0, 1.0, true, false });
						UiAdvanceAnimation(barX, { 1.0 / 60.0, 1.0, true, false });
						UiAdvanceAnimation(barWidth, { 1.0 / 60.0, 1.0, true, false });
						const auto root = ResolveBarBottomDockCenteredRootPlacement(
							960.0, 81.0, barX.val, barWidth.val + 1.0);
						const double screen = (root.mainCenterDip + barX.val
							- barWidth.val / 2.0 + hiddenX.val) * zoom;
						Check(Near(screen, startScreen),
							"cancelling child and centered-root displacements never produce a horizontal bob");
						Check(Near((root.bodyLeftDip + root.bodyRightDip) / 2.0, 960.0),
							"hidden child retarget keeps the visible union exactly centered");
					}
				}
	}

	void TestColorSwatchThicknessFollowsPanelScale()
	{
		// 使用真实动画模块验证单一最终目标；RenderLoop 的目标来源另做静态审查。
		constexpr double expandedWidth = 370.0;
		constexpr double compactWidth = 60.0;
		constexpr std::array<double, 6> unevenSteps{ 0.008, 0.029, 0.05, 0.011, 0.022, 0.017 };
		for (bool initiallyOpen : { true, false })
			for (bool reverseMidway : { false, true })
				for (bool uneven : { false, true })
				{
					UiValueClass panelWidth(initiallyOpen ? expandedWidth : compactWidth);
					UiValueClass thickness(panelWidth.val / expandedWidth);
					UiTimelineClass timeline;
					timeline.Restart(0.4);
					bool opening = !initiallyOpen;
					for (int frame = 0; frame < 90; ++frame)
					{
						if (reverseMidway && frame == 8)
						{
							opening = !opening;
							timeline.Restart(0.4);
						}
						const double targetWidth = opening ? expandedWidth : compactWidth;
						const auto curve = opening
							? UiCurveEnum::EaseOutBack : UiCurveEnum::EaseInBack;
						const double phase = timeline.GetProgress();
						const UiCurveSpecClass curveSpec{ curve, curve, phase, phase > 0.0 };
						const double remaining = timeline.GetRemainingDuration();
						// 同目标重复提交不重启，改变目标时从当前比例续接同一批次。
						panelWidth.SetTar(targetWidth, remaining, std::nullopt, false, curveSpec);
						thickness.SetTar(targetWidth / expandedWidth,
							remaining, std::nullopt, false, curveSpec);
						const double dt = uneven ? unevenSteps[frame % unevenSteps.size()] : 1.0 / 60.0;
						const UiAnimationAdvanceContextClass context{ dt, 1.0, true, false };
						if (!panelWidth.IsSame()) UiAdvanceAnimation(panelWidth, context);
						if (!thickness.IsSame()) UiAdvanceAnimation(thickness, context);
						timeline.Advance(dt, 1.0);
						Check(Near(thickness.val / (panelWidth.val / expandedWidth), 1.0),
							"single swatch thickness target preserves panel scale through back easing and reversal");
					}
					Check(panelWidth.IsSame() && thickness.IsSame() && !timeline.IsActive(),
						"swatch and panel settle together without sustaining hidden animation");
				}
	}

	void TestTargetsAndAdvancement()
	{
		TestCenteredHiddenButtonRejoinsLayoutBatch();
		UiValueClass value(0.0);
		Check(value.SetTar(10.0, 1.0), "new value target starts animation");
		Check(!value.SetTar(10.0, 1.0), "same value target is a no-op");
		UiAnimationAdvanceContextClass context{ 0.25, 1.0, true, false };
		auto first = UiAdvanceAnimation(value, context);
		Check(first.changed && first.active, "value advances and remains active");
		double interruptedAt = value.val;
		Check(value.SetTar(20.0, 1.0), "interruption accepts a new target");
		Check(Near(value.startV, interruptedAt), "interruption captures current visual value");
		Check(value.SetTar(20.0, 1.0, std::nullopt, true),
			"force restart accepts the same target");

		// 模拟 Draw 到 Selection：主栏自身只推进 x/w，根节点每帧由联合边界反推。
		UiValueClass centeredCollapseX(250.0);
		UiValueClass centeredCollapseWidth(400.0);
		const UiCurveSpecClass centeredCollapseCurve{
			UiCurveEnum::EaseOutCubic,
			UiCurveEnum::EaseOutCubic,
			0.0,
			false,
		};
		bool collapseWidthMonotonic = true;
		bool centeredBodyInvariant = true;
		double previousCollapseWidth = centeredCollapseWidth.val;
		double previousRootCenter = 0.0;
		bool rootMovedWithCollapse = false;
		centeredCollapseX.SetTar(
			150.0, 0.4, std::nullopt, false, centeredCollapseCurve);
		centeredCollapseWidth.SetTar(
			200.0, 0.4, std::nullopt, false, centeredCollapseCurve);
		for (int frame = 0; frame < 30; ++frame)
		{
			UiAdvanceAnimation(centeredCollapseX,
				UiAnimationAdvanceContextClass{
					1.0 / 60.0, 1.0, true, false });
			UiAdvanceAnimation(centeredCollapseWidth,
				UiAnimationAdvanceContextClass{
					1.0 / 60.0, 1.0, true, false });
			const auto placement =
				Inkeys::UI::Bar::ResolveBarBottomDockCenteredRootPlacement(
					960.0, 80.0, centeredCollapseX.val,
					centeredCollapseWidth.val);
			collapseWidthMonotonic &= centeredCollapseWidth.val
				<= previousCollapseWidth + 0.000001;
			centeredBodyInvariant &= placement.valid
				&& Near((placement.bodyLeftDip + placement.bodyRightDip)
					/ 2.0, 960.0);
			if (frame > 0)
				rootMovedWithCollapse |= placement.mainCenterDip
					> previousRootCenter + 0.000001;
			previousCollapseWidth = centeredCollapseWidth.val;
			previousRootCenter = placement.mainCenterDip;
		}
		Check(collapseWidthMonotonic && centeredBodyInvariant
			&& rootMovedWithCollapse && centeredCollapseX.IsSame()
			&& centeredCollapseWidth.IsSame()
			&& Near(centeredCollapseX.val, 150.0)
			&& Near(centeredCollapseWidth.val, 200.0)
			&& Near(previousRootCenter, 855.0),
			"centered Draw to Selection collapse keeps every presented union centered");

		UiValueClass middle(0.0);
		middle.SetTar(1.0, 1.0, 0.8);
		auto midpoint = UiAdvanceAnimation(
			middle, UiAnimationAdvanceContextClass{ 0.5, 1.0, true, false });
		Check(midpoint.changed && midpoint.active && Near(middle.val, 0.8),
			"middle keyframe uses the exact half-time value");
		auto finished = UiAdvanceAnimation(
			middle, UiAnimationAdvanceContextClass{ 0.5, 1.0, true, false });
		Check(finished.changed && !finished.active && Near(middle.val, 1.0),
			"final value is changed but no longer active");

		UiColorClass quantized(RGB(0, 0, 0));
		quantized.SetTar(RGB(1, 0, 0), 1.0);
		auto quantizedFrame = UiAdvanceAnimation(
			quantized, UiAnimationAdvanceContextClass{ 0.0001, 1.0, true, false });
		Check(!quantizedFrame.changed && quantizedFrame.active,
			"quantized color remains scheduled when the pixel value is unchanged");

		// 休眠后的首帧 dt 为零，数值、颜色和透明度都不能瞬间落到目标。
		UiValueClass idleValue(0.0);
		idleValue.SetTar(10.0, 1.0);
		auto idleValueFrame = UiAdvanceAnimation(idleValue,
			UiAnimationAdvanceContextClass{ 0.0, 1.0, true, false });
		Check(!idleValueFrame.changed && idleValueFrame.active
			&& Near(idleValue.val, 0.0) && Near(idleValue.progress, 0.0),
			"zero-time wake preserves the pending value animation");
		UiColorClass idleColor(RGB(0, 0, 0));
		idleColor.SetTar(RGB(255, 255, 255), 1.0);
		auto idleColorFrame = UiAdvanceAnimation(idleColor,
			UiAnimationAdvanceContextClass{ 0.0, 1.0, true, false });
		Check(!idleColorFrame.changed && idleColorFrame.active
			&& idleColor.val == RGB(0, 0, 0) && Near(idleColor.progress, 0.0),
			"zero-time wake preserves the pending color animation");
		UiPctClass idlePct(0.0);
		idlePct.SetTar(1.0, 1.0);
		auto idlePctFrame = UiAdvanceAnimation(idlePct,
			UiAnimationAdvanceContextClass{ 0.0, 1.0, true, false });
		Check(!idlePctFrame.changed && idlePctFrame.active
			&& Near(idlePct.val, 0.0) && Near(idlePct.progress, 0.0),
			"zero-time wake preserves the pending opacity animation");
		UiAdvanceAnimation(idleValue,
			UiAnimationAdvanceContextClass{ 0.5, 1.0, true, false });
		UiAdvanceAnimation(idleColor,
			UiAnimationAdvanceContextClass{ 0.5, 1.0, true, false });
		UiAdvanceAnimation(idlePct,
			UiAnimationAdvanceContextClass{ 0.5, 1.0, true, false });
		Check(Near(idleValue.val, 5.0) && idleColor.val == RGB(128, 128, 128)
			&& Near(idlePct.val, 0.7071067811865476),
			"animations resume their original trajectory after the zero-time wake");
		UiValueClass disabledIdleValue(0.0);
		disabledIdleValue.SetTar(10.0, 1.0);
		UiColorClass disabledIdleColor(RGB(0, 0, 0));
		disabledIdleColor.SetTar(RGB(255, 255, 255), 1.0);
		UiPctClass disabledIdlePct(0.0);
		disabledIdlePct.SetTar(1.0, 1.0);
		const UiAnimationAdvanceContextClass disabledIdleContext{ 0.0,
			1.0e12, false, false };
		Check(!UiAdvanceAnimation(disabledIdleValue, disabledIdleContext).active
			&& !UiAdvanceAnimation(disabledIdleColor, disabledIdleContext).active
			&& !UiAdvanceAnimation(disabledIdlePct, disabledIdleContext).active
			&& Near(disabledIdleValue.val, 10.0)
			&& disabledIdleColor.val == RGB(255, 255, 255)
			&& Near(disabledIdlePct.val, 1.0),
			"animation-disabled targets replace immediately even on an idle wake");

		UiColorClass disabledHover(RGB(0, 0, 0));
		disabledHover.animateWhenDisabled = true;
		disabledHover.SetTar(RGB(255, 255, 255), 1.0);
		auto disabledFrame = UiAdvanceAnimation(disabledHover,
			UiAnimationAdvanceContextClass{ 0.25, 1.0e12, false, false });
		Check(disabledFrame.active,
			"animateWhenDisabled uses real-time speed instead of the finish multiplier");

		UiPctClass pct(0.5);
		pct.SetTar(2.0, 0.0);
		auto pctResult = UiAdvanceAnimation(
			pct, UiAnimationAdvanceContextClass{ 0.01, 1.0, true, false });
		Check(pctResult.changed && !pctResult.active && Near(pct.val, 1.0),
			"opacity clamps and finishes invalid target range");

		UiValueClass finiteValue(3.0);
		const double infinity = std::numeric_limits<double>::infinity();
		const double quietNaN = std::numeric_limits<double>::quiet_NaN();
		Check(!finiteValue.SetTar(infinity, 1.0)
			&& Near(finiteValue.tar, 3.0),
			"value rejects a non-finite target without changing the transaction");
		Check(!finiteValue.SetTar(4.0, 1.0, quietNaN)
			&& Near(finiteValue.tar, 3.0),
			"value rejects a non-finite middle keyframe");
		finiteValue.SetDirect(quietNaN);
		Check(Near(finiteValue.val, 3.0) && Near(finiteValue.tar, 3.0),
			"direct value ignores non-finite input");
		// 模拟旧版本已经写入的异常目标，完成路径必须恢复有限状态。
		finiteValue.tar = infinity;
		auto recoveredValue = UiAdvanceAnimation(
			finiteValue, UiAnimationAdvanceContextClass{ 0.01, 1.0, true, false });
		Check(!recoveredValue.active && std::isfinite(static_cast<double>(finiteValue.val))
			&& std::isfinite(static_cast<double>(finiteValue.tar))
			&& Near(finiteValue.val, 3.0),
			"value completion recovers a legacy non-finite target");

		// 两段曲线分别覆盖进入和回弹，且跨中点帧精确落在 middleV。
		UiValueClass customValue(0.0);
		const UiCurveSpecClass valueCurve{
			UiCurveEnum::EaseInCubic,
			UiCurveEnum::EaseOutBack,
			0.0,
			false,
		};
		customValue.SetTar(10.0, 1.0, 8.0, true, valueCurve);
		UiAdvanceAnimation(customValue,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(Near(customValue.val, 1.0), "custom value first curve quarter");
		UiAdvanceAnimation(customValue,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(Near(customValue.val, 8.0), "custom value exact middle keyframe");
		UiAdvanceAnimation(customValue,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(Near(customValue.val, 10.025), "custom value second curve overshoots");
		auto customValueFinal = UiAdvanceAnimation(customValue,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(customValueFinal.changed && !customValueFinal.active
			&& Near(customValue.val, 10.0),
			"custom value settles on final target");

		UiPctClass customPct(0.0);
		const UiCurveSpecClass pctCurve{
			UiCurveEnum::EaseInSine,
			UiCurveEnum::EaseOutSine,
			0.0,
			false,
		};
		customPct.SetTar(1.0, 1.0, 0.4, true, pctCurve);
		UiAdvanceAnimation(customPct,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(Near(customPct.val, 0.117157287525381),
			"custom opacity first curve quarter");
		UiAdvanceAnimation(customPct,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(Near(customPct.val, 0.4), "custom opacity exact middle keyframe");
		UiAdvanceAnimation(customPct,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(Near(customPct.val, 0.824264068711929),
			"custom opacity second curve quarter");
		auto customPctFinal = UiAdvanceAnimation(customPct,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(customPctFinal.changed && !customPctFinal.active
			&& Near(customPct.val, 1.0),
			"custom opacity settles on final target");

		UiTimelineClass continuedTimeline;
		continuedTimeline.Restart(1.0);
		continuedTimeline.Advance(0.25, 1.0);
		UiValueClass continuedValue(2.0);
		const UiCurveSpecClass continuedCurve{
			UiCurveEnum::EaseInOutCubic,
			UiCurveEnum::EaseInOutCubic,
			continuedTimeline.GetProgress(),
			true,
		};
		continuedValue.SetTar(10.0, continuedTimeline.GetRemainingDuration(),
			std::nullopt, true, continuedCurve);
		UiAdvanceAnimation(continuedValue,
			UiAnimationAdvanceContextClass{ 0.375, 1.0, true, false });
		Check(Near(continuedValue.val, 8.2),
			"continued value preserves remaining cubic curve range");
		auto continuedValueFinal = UiAdvanceAnimation(continuedValue,
			UiAnimationAdvanceContextClass{ 0.375, 1.0, true, false });
		Check(!continuedValueFinal.active && Near(continuedValue.val, 10.0),
			"continued value shares original finish time");

		UiValueClass postKeyframeValue(15.0);
		const UiCurveSpecClass postKeyframeCurve{
			UiCurveEnum::EaseInCubic,
			UiCurveEnum::EaseOutBack,
			0.75,
			true,
		};
		postKeyframeValue.SetTar(20.0, 0.25, 12.0, true, postKeyframeCurve);
		Check(!static_cast<bool>(postKeyframeValue.hasMiddleV)
			&& static_cast<UiCurveEnum>(postKeyframeValue.activeCurve)
				== UiCurveEnum::EaseOutBack
			&& Near(postKeyframeValue.timelineStartProgress, 0.5),
			"continued value after keyframe enters second segment directly");

		UiColorClass continuedColor(RGB(10, 20, 30));
		const UiCurveSpecClass colorCurve{
			UiCurveEnum::EaseInOutSine,
			UiCurveEnum::EaseInOutSine,
			0.5,
			true,
		};
		continuedColor.SetTar(RGB(210, 120, 80), 0.5, colorCurve);
		UiAdvanceAnimation(continuedColor,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(static_cast<COLORREF>(continuedColor.val) == RGB(151, 91, 65),
			"continued color uses remaining sine range");
		auto continuedColorFinal = UiAdvanceAnimation(continuedColor,
			UiAnimationAdvanceContextClass{ 0.25, 1.0, true, false });
		Check(!continuedColorFinal.active
			&& static_cast<COLORREF>(continuedColor.val) == RGB(210, 120, 80),
			"continued color reaches exact target");
		Check(MixUiColor(RGB(1, 3, 5), RGB(2, 4, 6), 0.5) == RGB(2, 4, 6),
			"color mixing rounds channels consistently");
	}

	void TestKeyframeTimelineTransactions()
	{
		static_assert(std::is_copy_constructible_v<UiKeyframeTimelineClass>);
		static_assert(std::is_copy_assignable_v<UiKeyframeTimelineClass>);
		static_assert(std::is_move_constructible_v<UiKeyframeTimelineClass>);
		static_assert(std::is_move_assignable_v<UiKeyframeTimelineClass>);

		UiKeyframeTimelineClass generationTimeline;
		uint64_t startGeneration = generationTimeline.Start(1.0, 0.5);
		auto generationAdvance = generationTimeline.Advance(0.25, 1.0);
		Check(generationAdvance.generation == startGeneration,
			"timeline advance returns the start generation");
		uint64_t cancelGeneration = generationTimeline.Cancel();
		Check(cancelGeneration != startGeneration && !generationTimeline.IsActive(),
			"timeline cancel advances generation and deactivates");
		bool oldGenerationCurrent = generationTimeline.Transaction(
			[&](UiKeyframeTimelineClass::LockedView& timeline)
			{
				return timeline.IsCurrentGeneration(startGeneration);
			});
		Check(!oldGenerationCurrent, "cancel rejects the prior generation");

		UiKeyframeTimelineClass immediateTimeline;
		immediateTimeline.Start(1.0, 0.5);
		std::wstring currentImmediate = L"old";
		std::wstring targetImmediate = L"old";
		std::wstring pendingImmediate = L"stale";
		double immediateScale = 0.8;
		double immediateOpacity = 0.4;
		const bool immediateChanged = ApplyImmediateContentUpdate(
			immediateTimeline,
			[&]
			{
				return currentImmediate != L"fresh"
					|| targetImmediate != L"fresh";
			},
			[&]
			{
				currentImmediate = targetImmediate = pendingImmediate = L"fresh";
				immediateScale = 1.0;
				immediateOpacity = 1.0;
			});
		const auto cancelledAdvance = immediateTimeline.Advance(1.0, 1.0);
		Check(immediateChanged && !immediateTimeline.IsActive()
			&& !cancelledAdvance.reachedKeyframe
			&& currentImmediate == L"fresh" && targetImmediate == L"fresh"
			&& pendingImmediate == L"fresh" && Near(immediateScale, 1.0)
			&& Near(immediateOpacity, 1.0),
			"immediate content cancels stale keyframe without a late rewrite");
		Check(ShouldKeepContentVisibleForExit(true, true, true, true)
			&& !ShouldKeepContentVisibleForExit(false, true, true, true),
			"only animated empty content remains visible for its exit transition");

		std::wstring requestedTarget = L"old";
		uint64_t requestedGeneration = 0;
		auto TransitionTo = [&](const std::wstring& target)
			{
				return generationTimeline.Transaction(
					[&](UiKeyframeTimelineClass::LockedView& timeline)
					{
						if (timeline.IsActive() && requestedTarget == target)
							return false;
						requestedTarget = target;
						requestedGeneration = timeline.Start(1.0, 0.5);
						return true;
					});
			};
		Check(TransitionTo(L"new"), "transaction publishes a new content target");
		uint64_t firstRequestedGeneration = requestedGeneration;
		Check(!TransitionTo(L"new")
			&& requestedGeneration == firstRequestedGeneration,
			"same content target is a generation-preserving no-op");

		struct TransitionPayload
		{
			int target = 0;
			int committedTarget = 0;
			uint64_t generation = 0;
		};
		UiKeyframeTimelineClass concurrentTimeline;
		TransitionPayload payload;
		concurrentTimeline.Transaction(
			[&](UiKeyframeTimelineClass::LockedView& timeline)
			{
				payload.target = 1;
				payload.generation = timeline.Start(1.0, 0.5);
			});

		std::atomic<bool> snapshotReady = false;
		std::atomic<bool> newTargetPublished = false;
		std::atomic<bool> coherentSnapshot = false;
		std::atomic<bool> staleCommitAccepted = false;
		std::thread renderThread([&]()
			{
				struct RenderSnapshot
				{
					UiKeyframeTimelineResultClass result;
					int target = 0;
					uint64_t payloadGeneration = 0;
				};
				RenderSnapshot snapshot = concurrentTimeline.Transaction(
					[&](UiKeyframeTimelineClass::LockedView& timeline)
					{
						return RenderSnapshot{
							timeline.Advance(0.6, 1.0),
							payload.target,
							payload.generation,
						};
					});
				coherentSnapshot.store(
					snapshot.result.generation == snapshot.payloadGeneration
					&& snapshot.target == 1
					&& snapshot.result.reachedKeyframe
					&& Near(snapshot.result.progress, 0.5),
					std::memory_order_release);
				snapshotReady.store(true, std::memory_order_release);
				while (!newTargetPublished.load(std::memory_order_acquire))
					YieldProcessor();

				bool committed = concurrentTimeline.Transaction(
					[&](UiKeyframeTimelineClass::LockedView& timeline)
					{
						if (!timeline.IsCurrentGeneration(snapshot.result.generation))
							return false;
						payload.committedTarget = snapshot.target;
						timeline.Cancel();
						return true;
					});
				staleCommitAccepted.store(committed, std::memory_order_release);
			});

		while (!snapshotReady.load(std::memory_order_acquire)) YieldProcessor();
		concurrentTimeline.Transaction(
			[&](UiKeyframeTimelineClass::LockedView& timeline)
			{
				payload.target = 2;
				payload.generation = timeline.Start(1.0, 0.5);
			});
		newTargetPublished.store(true, std::memory_order_release);
		renderThread.join();

		bool newTransactionIntact = concurrentTimeline.Transaction(
			[&](UiKeyframeTimelineClass::LockedView& timeline)
			{
				return timeline.IsActive()
					&& timeline.IsCurrentGeneration(payload.generation)
					&& payload.target == 2 && payload.committedTarget == 0;
			});
		Check(coherentSnapshot.load(std::memory_order_acquire),
			"timeline and content payload snapshot as one transaction");
		Check(!staleCommitAccepted.load(std::memory_order_acquire)
			&& newTransactionIntact,
			"old advance cannot commit across a newer start generation");

		UiKeyframeTimelineClass sourceTimeline;
		sourceTimeline.Start(2.0, 0.5);
		auto sourceAdvance = sourceTimeline.Advance(0.5, 1.0);
		UiKeyframeTimelineClass copiedTimeline(sourceTimeline);
		auto copiedAdvance = copiedTimeline.Advance(0.0, 1.0);
		bool sourceTokenAcceptedByCopy = copiedTimeline.Transaction(
			[&](UiKeyframeTimelineClass::LockedView& timeline)
			{
				return timeline.IsCurrentGeneration(sourceAdvance.generation);
			});
		Check(copiedTimeline.IsActive() && Near(copiedAdvance.progress, 0.25)
			&& !sourceTokenAcceptedByCopy,
			"timeline copy preserves state with an independent generation");

		uint64_t copiedGeneration = copiedAdvance.generation;
		UiKeyframeTimelineClass movedTimeline(std::move(copiedTimeline));
		auto movedAdvance = movedTimeline.Advance(0.0, 1.0);
		bool copiedTokenAcceptedByMove = movedTimeline.Transaction(
			[&](UiKeyframeTimelineClass::LockedView& timeline)
			{
				return timeline.IsCurrentGeneration(copiedGeneration);
			});
		Check(movedTimeline.IsActive() && Near(movedAdvance.progress, 0.25)
			&& !copiedTokenAcceptedByMove,
			"timeline move preserves state with an independent generation");

		UiKeyframeTimelineClass copyAssignedTimeline;
		copyAssignedTimeline = sourceTimeline;
		UiKeyframeTimelineClass moveAssignedTimeline;
		moveAssignedTimeline = std::move(movedTimeline);
		Check(copyAssignedTimeline.IsActive() && moveAssignedTimeline.IsActive()
			&& Near(copyAssignedTimeline.Advance(0.0, 1.0).progress, 0.25)
			&& Near(moveAssignedTimeline.Advance(0.0, 1.0).progress, 0.25),
			"timeline copy and move assignment preserve active progress");
	}

	void TestConcurrentAnimationPublication()
	{
		constexpr int iterations = 20000;
		const UiAnimationAdvanceContextClass context{
			0.000000001, 1.0, true, false };

		auto RunStress = [&](auto& animation, auto reset, auto publish,
			std::string_view name)
			{
				std::atomic<bool> start = false;
				std::atomic<bool> done = false;
				std::atomic<int> publicationPhase = 0;
				std::atomic<int> tornCompletionCount = 0;
				std::thread producer([&]()
					{
						while (!start.load(std::memory_order_acquire)) YieldProcessor();
						for (int index = 0; index < iterations; ++index)
						{
							reset(animation);
							publicationPhase.store(1, std::memory_order_release);
							publish(animation, index);
							publicationPhase.store(0, std::memory_order_release);
						}
						done.store(true, std::memory_order_release);
					});

				int advanceCount = 0;
				start.store(true, std::memory_order_release);
				while (!done.load(std::memory_order_acquire))
				{
					auto result = UiAdvanceAnimation(animation, context);
					++advanceCount;
					// 发布中的请求始终带正时长；changed + inactive 表示读到了拆开的字段代次。
					if (publicationPhase.load(std::memory_order_acquire) == 1
						&& result.changed && !result.active)
						tornCompletionCount.fetch_add(1, std::memory_order_relaxed);
				}
				producer.join();
				Check(advanceCount > 0, std::string(name) + " stress advanced");
				Check(tornCompletionCount.load(std::memory_order_relaxed) == 0,
					std::string(name) + " publishes one coherent transaction");
			};

		UiValueClass value(0.0);
		RunStress(value,
			[](auto& item) { item.SetDirect(0.0); },
			[](auto& item, int index)
			{
				item.SetTar(index % 2 == 0 ? 1.0 : -1.0,
					10.0, std::nullopt, true);
			},
			"value");

		UiPctClass pct(0.5);
		RunStress(pct,
			[](auto& item) { item.SetDirect(0.5); },
			[](auto& item, int index)
			{
				item.SetTar(index % 2 == 0 ? 0.1 : 0.9,
					10.0, std::nullopt, true);
			},
			"pct");

		UiColorClass color(RGB(0, 0, 0));
		RunStress(color,
			[](auto& item) { item.SetDirect(RGB(0, 0, 0)); },
			[](auto& item, int index)
			{
				item.SetTar(index % 2 == 0
					? RGB(255, 64, 32) : RGB(32, 128, 255), 10.0);
			},
			"color");
	}

	struct BenchmarkResult
	{
		double medianNanoseconds = 0.0;
		double p95Nanoseconds = 0.0;
		double noisePercent = 0.0;
		std::uint64_t medianCycles = 0;
	};

	template <typename Operation>
	BenchmarkResult Measure(std::uint64_t iterations, Operation&& operation)
	{
		constexpr int warmupRuns = 3;
		constexpr int measuredRuns = 11;
		LARGE_INTEGER frequency{};
		QueryPerformanceFrequency(&frequency);
		std::vector<double> elapsed;
		std::vector<std::uint64_t> cycles;
		elapsed.reserve(measuredRuns);
		cycles.reserve(measuredRuns);

		for (int run = -warmupRuns; run < measuredRuns; ++run)
		{
			ULONG64 cycleStart = 0;
			ULONG64 cycleEnd = 0;
			LARGE_INTEGER start{};
			LARGE_INTEGER end{};
			QueryThreadCycleTime(GetCurrentThread(), &cycleStart);
			QueryPerformanceCounter(&start);
			double sink = 0.0;
			for (std::uint64_t i = 0; i < iterations; ++i) sink += operation(i);
			QueryPerformanceCounter(&end);
			QueryThreadCycleTime(GetCurrentThread(), &cycleEnd);
			benchmarkSink = sink;
			if (run < 0) continue;
			elapsed.push_back(
				static_cast<double>(end.QuadPart - start.QuadPart) * 1.0e9
				/ static_cast<double>(frequency.QuadPart) / static_cast<double>(iterations));
			cycles.push_back((cycleEnd - cycleStart) / iterations);
		}

		std::sort(elapsed.begin(), elapsed.end());
		std::sort(cycles.begin(), cycles.end());
		double median = elapsed[elapsed.size() / 2];
		double p95 = elapsed[static_cast<std::size_t>(
			std::ceil(static_cast<double>(elapsed.size()) * 0.95)) - 1];
		double noise = median > 0.0
			? (elapsed.back() - elapsed.front()) * 100.0 / median : 0.0;
		return { median, p95, noise, cycles[cycles.size() / 2] };
	}

	void PrintBenchmark(std::string_view name, std::uint64_t iterations,
		const BenchmarkResult& result)
	{
		std::cout << "BENCH " << name
			<< " iterations=" << iterations
			<< " median_ns=" << result.medianNanoseconds
			<< " p95_ns=" << result.p95Nanoseconds
			<< " noise_pct=" << result.noisePercent
			<< " median_thread_cycles=" << result.medianCycles << '\n';
	}

	void RunBenchmarks()
	{
		struct CurveBenchmarkCase
		{
			std::string_view name;
			UiCurveEnum curve;
		};
		constexpr std::array curveBenchmarks{
			CurveBenchmarkCase{ "curve_linear", UiCurveEnum::Linear },
			CurveBenchmarkCase{ "curve_ease_in_sine", UiCurveEnum::EaseInSine },
			CurveBenchmarkCase{ "curve_ease_out_sine", UiCurveEnum::EaseOutSine },
			CurveBenchmarkCase{ "curve_ease_in_out_sine", UiCurveEnum::EaseInOutSine },
			CurveBenchmarkCase{ "curve_ease_in_cubic", UiCurveEnum::EaseInCubic },
			CurveBenchmarkCase{ "curve_ease_out_cubic", UiCurveEnum::EaseOutCubic },
			CurveBenchmarkCase{ "curve_ease_in_out_cubic", UiCurveEnum::EaseInOutCubic },
			CurveBenchmarkCase{ "curve_ease_in_back", UiCurveEnum::EaseInBack },
			CurveBenchmarkCase{ "curve_ease_out_back", UiCurveEnum::EaseOutBack },
			CurveBenchmarkCase{ "curve_ease_in_out_back", UiCurveEnum::EaseInOutBack },
		};
		constexpr std::uint64_t curveIterations = 100000;
		for (const auto& benchmark : curveBenchmarks)
		{
			PrintBenchmark(benchmark.name, curveIterations, Measure(curveIterations,
				[curve = benchmark.curve](std::uint64_t i)
				{
					return UiApplyCurve(curve,
						static_cast<double>(i % 1000) / 999.0);
				}));
		}
		PrintBenchmark("curve_range_cubic", curveIterations, Measure(curveIterations,
			[](std::uint64_t i)
			{
				double progress = 0.25
					+ 0.75 * static_cast<double>(i % 1000) / 999.0;
				return UiApplyCurveRange(
					UiCurveEnum::EaseInOutCubic, 0.25, progress);
			}));
		PrintBenchmark("curve_range_back", curveIterations, Measure(curveIterations,
			[](std::uint64_t i)
			{
				double progress = 0.25
					+ 0.75 * static_cast<double>(i % 1000) / 999.0;
				return UiApplyCurveRange(
					UiCurveEnum::EaseOutBack, 0.25, progress);
			}));

		constexpr std::uint64_t iterations = 20000;

		UiValueClass noOp(1.0);
		PrintBenchmark("same_target_noop", iterations, Measure(iterations,
			[&](std::uint64_t) { return noOp.SetTar(1.0, 0.4) ? 1.0 : 0.0; }));

		std::array<UiValueClass, 57> inactive{};
		for (auto& value : inactive) value.SetDirect(1.0);
		PrintBenchmark("inactive_value_scan_57", iterations, Measure(iterations,
			[&](std::uint64_t)
			{
				double active = 0.0;
				for (auto& value : inactive) active += value.IsSame() ? 0.0 : 1.0;
				return active;
			}));

		std::array<UiValueClass, 57> oneActive{};
		for (auto& value : oneActive) value.SetDirect(0.0);
		oneActive[28].SetTar(1.0, 1.0);
		PrintBenchmark("one_active_value_scan_57", iterations, Measure(iterations,
			[&](std::uint64_t)
			{
				double changed = 0.0;
				for (auto& value : oneActive)
				{
					if (value.IsSame()) continue;
					auto result = UiAdvanceAnimation(value,
						UiAnimationAdvanceContextClass{ 1.0 / 60000.0, 1.0, true, false });
					changed += result.changed || result.active ? 1.0 : 0.0;
				}
				if (oneActive[28].IsSame())
				{
					double nextTarget = oneActive[28].tar < 0.5 ? 1.0 : 0.0;
					oneActive[28].SetTar(nextTarget, 1.0);
				}
				return changed;
			}));

		UiValueClass benchmarkValue(0.0);
		const UiCurveSpecClass benchmarkValueCurve{
			UiCurveEnum::EaseInCubic,
			UiCurveEnum::EaseOutBack,
			0.0,
			false,
		};
		PrintBenchmark("value_custom_keyframe_advance", iterations, Measure(iterations,
			[&](std::uint64_t i)
			{
				if (i == 0 || benchmarkValue.IsSame())
				{
					benchmarkValue.SetDirect(0.0);
					benchmarkValue.SetTar(
						10.0, 1.0, 8.0, true, benchmarkValueCurve);
				}
				auto result = UiAdvanceAnimation(benchmarkValue,
					UiAnimationAdvanceContextClass{
						1.0 / 10000.0, 1.0, true, false });
				return static_cast<double>(benchmarkValue.val)
					+ (result.active ? 1.0 : 0.0);
			}));

		UiPctClass benchmarkPct(0.0);
		const UiCurveSpecClass benchmarkPctCurve{
			UiCurveEnum::EaseInSine,
			UiCurveEnum::EaseOutSine,
			0.0,
			false,
		};
		PrintBenchmark("pct_custom_keyframe_advance", iterations, Measure(iterations,
			[&](std::uint64_t i)
			{
				if (i == 0 || benchmarkPct.IsSame())
				{
					benchmarkPct.SetDirect(0.0);
					benchmarkPct.SetTar(
						1.0, 1.0, 0.4, true, benchmarkPctCurve);
				}
				auto result = UiAdvanceAnimation(benchmarkPct,
					UiAnimationAdvanceContextClass{
						1.0 / 10000.0, 1.0, true, false });
				return static_cast<double>(benchmarkPct.val)
					+ (result.active ? 1.0 : 0.0);
			}));

		UiColorClass benchmarkColor(RGB(10, 20, 30));
		const UiCurveSpecClass benchmarkColorCurve{
			UiCurveEnum::EaseInOutSine,
			UiCurveEnum::EaseInOutSine,
			0.5,
			true,
		};
		PrintBenchmark("color_continued_advance", iterations, Measure(iterations,
			[&](std::uint64_t i)
			{
				if (i == 0 || benchmarkColor.IsSame())
				{
					benchmarkColor.SetDirect(RGB(10, 20, 30));
					benchmarkColor.SetTar(
						RGB(210, 120, 80), 0.5, benchmarkColorCurve);
				}
				auto result = UiAdvanceAnimation(benchmarkColor,
					UiAnimationAdvanceContextClass{
						1.0 / 20000.0, 1.0, true, false });
				return static_cast<double>(static_cast<COLORREF>(benchmarkColor.val))
					+ (result.active ? 1.0 : 0.0);
			}));

		UiKeyframeTimelineClass benchmarkContentTimeline;
		benchmarkContentTimeline.Start(1.0, 0.5);
		PrintBenchmark("content_transition_timeline_advance", iterations,
			Measure(iterations,
				[&](std::uint64_t i)
				{
					if (i == 0 || !benchmarkContentTimeline.IsActive())
						benchmarkContentTimeline.Start(1.0, 0.5);
					auto result = benchmarkContentTimeline.Advance(
						1.0 / 10000.0, 1.0);
					return result.progress + (result.reachedKeyframe ? 1.0 : 0.0);
				}));
	}
}

int RunSettingFontBenchmarkTests();

int main(int argc, char** argv)
{
	// 日志落盘用例会启动进程内唯一的日志服务，只在这个专项入口里运行。
	if (argc == 2 && std::string_view(argv[1]) == "--shape-recognition-only")
		return RunDraw3ShapeRecognitionTests() + RunDraw3ShapeRecognitionLogTests();
	// 调门槛用：把产品日志里的识别数据集按当前识别器重跑一遍。
	if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "--shape-recognition-replay")
		return RunDraw3ShapeRecognitionReplay(argv[2], argc == 4 ? argv[3] : nullptr);
	// 主栏/分页与设置窗口的 Pointer 路由均为无窗口测试，可单独复跑。
	if (argc == 2 && std::string_view(argv[1]) == "--ui-pointer-only")
		return RunUiPointerTests() + RunSettingPointerInputTests();
	if (argc == 2 && std::string_view(argv[1]) == "--page-control-only")
		return RunPageControlTests();
	// 教学安全模式看门狗判定与原子状态，纯值测试。
	if (argc == 2 && std::string_view(argv[1]) == "--fatal-watchdog-only")
		return RunFatalWatchdogTests() == 0 ? 0 : 1;
	// 视觉脏区登记表是纯数据测试，迭代时单独运行。
	if (argc == 2 && std::string_view(argv[1]) == "--visual-dirty-only")
		return RunVisualDirtyTests();
	// PPT解析与诊断协议均为纯值/无窗口测试，可独立定位请求时序。
	if (argc == 2 && std::string_view(argv[1]) == "--ppt-session-only")
		return RunPptSessionTests();
	// 窗口契约可单独复跑，避免定位 USER32 交错时重复耗时的算法矩阵。
	if (argc == 2 && std::string_view(argv[1]) == "--window-contract-only")
		return RunWindowTests();
	if (argc == 2 && std::string_view(argv[1]) == "--display-probe")
		return RunDisplayProbe();
	if ((argc == 2 && std::string_view(argv[1]) == "--setting-font-benchmark-only")
		|| (argc == 3 && std::string_view(argv[2]) == "--setting-font-benchmark-only"))
		return RunSettingFontBenchmarkTests();
	bool benchmark = false;
	bool penWidthOnly = false;
	bool startupPreviewOnly = false;
	bool settingHomeOnly = false;
	bool settingCopyOnly = false;
	bool settingAttentionOnly = false;
	bool settingGeneralOnly = false;
	bool desktopShortcutOnly = false;
	bool pluginOnly = false;
	bool settingFontPagesOnly = false;
	bool settingEraserOnly = false;
	bool palmEraserOnly = false;
	bool canvasDebugOnly = false;
	bool draw3DirtyRegionOnly = false;
	bool draw3SpatialIndexOnly = false;
	bool canvasPanOnly = false;
	bool displayOnly = false;
	bool barDisplayTransitionOnly = false;
	bool deviceJournalOnly = false;
	bool crossMonitorSplitOnly = false;
	bool frameLatencyGateOnly = false;
	bool ulwReadbackPacingOnly = false;
	bool compositionClockOnly = false;
	bool devicePerformanceOnly = false;
	bool settingEraserDemoOnly = false;
	bool draw3ContactBenchmark = false;
	bool runWindowTests = true;
	bool exitVisibilityGateOnly = false;
	bool messageBoxFirstFrameChild = false;
	const char* messageBoxVisualOutput = nullptr;
	const char* barThemePaletteOutput = nullptr;
	const char* barLogoProfileOutput = nullptr;
	for (int index = 1; index < argc; ++index)
	{
		const std::string_view argument(argv[index]);
		benchmark |= argument == "--benchmark";
		penWidthOnly |= argument == "--pen-width-only";
		startupPreviewOnly |= argument == "--startup-preview-only";
		settingHomeOnly |= argument == "--setting-home-only";
		settingCopyOnly |= argument == "--setting-copy-only";
		settingAttentionOnly |= argument == "--setting-attention-only";
		settingGeneralOnly |= argument == "--setting-general-only";
		desktopShortcutOnly |= argument == "--desktop-shortcut-only";
		pluginOnly |= argument == "--plugin-only";
		settingFontPagesOnly |= argument == "--setting-font-pages-only";
		settingEraserOnly |= argument == "--setting-eraser-only";
		palmEraserOnly |= argument == "--palm-eraser-only";
		canvasDebugOnly |= argument == "--canvas-debug-only";
		draw3DirtyRegionOnly |= argument == "--draw3-dirty-region-only";
		draw3SpatialIndexOnly |= argument == "--draw3-spatial-index-only";
		canvasPanOnly |= argument == "--canvas-pan-only";
		displayOnly |= argument == "--display-only";
		barDisplayTransitionOnly |= argument == "--bar-display-transition-only";
		deviceJournalOnly |= argument == "--draw3-device-journal-only";
		crossMonitorSplitOnly |= argument == "--draw3-cross-monitor-split-only";
		frameLatencyGateOnly |= argument == "--frame-latency-gate-only";
		ulwReadbackPacingOnly |= argument == "--ulw-readback-pacing-only";
		compositionClockOnly |= argument == "--composition-clock-only";
		devicePerformanceOnly |= argument == "--device-performance-only";
		settingEraserDemoOnly |= argument == "--setting-eraser-demo-only";
		draw3ContactBenchmark |= argument == "--draw3-contact-benchmark";
		messageBoxFirstFrameChild |= argument == "--message-box-first-frame-child";
		// 受限 CI 可只执行完全不创建 HWND 的测试集。
		runWindowTests &= argument != "--no-window";
		exitVisibilityGateOnly |= argument == "--exit-visibility-gate-test";
		if (argument == "--message-box-visual-test" && index + 1 < argc)
			messageBoxVisualOutput = argv[++index];
		if (argument == "--bar-logo-profile-output" && index + 1 < argc)
			barLogoProfileOutput = argv[++index];
		if (argument == "--bar-theme-palette-output" && index + 1 < argc)
			barThemePaletteOutput = argv[++index];
	}
	if (barLogoProfileOutput)
		return RunBarLogoProfileExport(barLogoProfileOutput);
	if (barThemePaletteOutput)
		return RunBarThemePaletteExport(barThemePaletteOutput);
	if (penWidthOnly) return RunPenWidthTests();
	if (messageBoxFirstFrameChild)
		return RunMessageBoxFirstFrameChildTest();
	if (messageBoxVisualOutput)
		return RunMessageBoxVisualTests(messageBoxVisualOutput);
	if (draw3ContactBenchmark)
		return RunDraw3ContactInputBenchmarks();
	if (exitVisibilityGateOnly)
		return RunWindowExitVisibilityTests();

	if (!runWindowTests)
	{
		// 无窗口模式下第三方断言也只写 stderr，不弹出 CRT 或系统错误对话框。
		SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		_set_error_mode(_OUT_TO_STDERR);
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#ifdef _DEBUG
		for (const int report : { _CRT_WARN, _CRT_ERROR, _CRT_ASSERT })
		{
			_CrtSetReportMode(report, _CRTDBG_MODE_FILE);
			_CrtSetReportFile(report, _CRTDBG_FILE_STDERR);
		}
#endif
	}

	// 专项入口仍先应用 --no-window 的系统/CRT 错误对话框屏障。
	if (startupPreviewOnly)
	{
		const int failures = RunStartupProgressTests() + RunStartupPreviewStateTests();
		std::cout << "[StartupPreviewOnly] failures=" << failures << '\n';
		return failures == 0 ? 0 : 1;
	}
	if (palmEraserOnly) return RunPalmEraserTests() == 0 ? 0 : 1;
	if (canvasDebugOnly) return RunCanvasDebugTests() == 0 ? 0 : 1;
	if (draw3DirtyRegionOnly) return RunDraw3DirtyRegionTests() == 0 ? 0 : 1;
	if (draw3SpatialIndexOnly) return RunDraw3SpatialIndexTests() == 0 ? 0 : 1;
	if (canvasPanOnly) return RunDraw3CanvasPanTests() == 0 ? 0 : 1;
	if (displayOnly) return RunDisplayTests() == 0 ? 0 : 1;
	if (barDisplayTransitionOnly) return RunBarDisplayTransitionTests() == 0 ? 0 : 1;
	if (deviceJournalOnly) return RunDraw3DeviceJournalTests() + RunDraw3UInkDisplaySplitTests() == 0 ? 0 : 1;
	if (crossMonitorSplitOnly) return RunDraw3CrossMonitorSplitTests() == 0 ? 0 : 1;
	if (frameLatencyGateOnly) return RunDraw3FrameLatencyGateTests() == 0 ? 0 : 1;
	if (ulwReadbackPacingOnly) return RunDraw3UlwReadbackPacingTests() == 0 ? 0 : 1;
	if (compositionClockOnly) return RunDraw3CompositionClockTests() == 0 ? 0 : 1;
	if (devicePerformanceOnly) return RunDraw3DevicePerformanceTests() == 0 ? 0 : 1;
	if (settingEraserDemoOnly)
	{
		const int settings = RunSettingDesignTests(false, true), demo = RunSettingEraserDemoTests();
		std::cout << "[SettingEraserDemo] settings=" << settings << " demo=" << demo << '\n';
		return settings + demo == 0 ? 0 : 1;
	}
	if (settingEraserOnly)
	{
		const int settings = RunSettingDesignTests(false, true);
		const int speed = RunSpeedEraserTests(), attributes = RunEraserAttributeTests();
		const int palm = RunPalmEraserTests();
		std::cout << "[SettingEraser] settings=" << settings << " speed=" << speed << " attributes=" << attributes << " palm=" << palm << '\n';
		return settings + speed + attributes + palm == 0 ? 0 : 1;
	}
	if (settingFontPagesOnly) return RunSettingDesignTests(false,false,false,false,true)==0 ? 0 : 1;
	// 快捷方式专项只运行配置和实际设置控件，避免引入其他功能的可视化输出。
	if (desktopShortcutOnly) return RunDesktopShortcutConfigTests() + RunSettingDesignTests(false,false,false,true) == 0 ? 0 : 1;
	// 插件专项只跑清单、目录表与故障守卫的纯逻辑用例。
	if (pluginOnly) return RunPluginTests() == 0 ? 0 : 1;
	if (settingGeneralOnly) return RunSettingDesignTests(false,false,false,true)==0 ? 0 : 1;
	if (settingAttentionOnly) return RunSettingDesignTests(false,false,true)==0 ? 0 : 1;
	if (settingCopyOnly) return RunSettingDesignTests(true)==0 ? 0 : 1;
	if (settingHomeOnly) return RunSettingDesignTests()==0 ? 0 : 1;

	TestCurvesAndTimelines();
	TestLocalizedFormatFallbacks();
	TestPredictRange();
	TestFontPixelSizes();
	TestSharedBarButtonRuntime();
	TestBarThicknessVisualTransitions();
	TestColorSwatchThicknessFollowsPanelScale();
	TestTargetsAndAdvancement();
	TestKeyframeTimelineTransactions();
	TestConcurrentAnimationPublication();
	failureCount += RunWakeSignalTests();
	failureCount += RunPresentDecisionTests();
	failureCount += RunSurfaceTests();
	failureCount += RunMessageTests();
	failureCount += RunUi3InputTests();
	failureCount += RunUi3GestureTests();
	failureCount += RunUi3ProgressTests();
	failureCount += RunDragSessionTests();
	failureCount += RunBarLayoutModelTests();
	failureCount += RunPluginTests();
	failureCount += RunPanelLayoutModelTests();
	failureCount += RunUi3ListLayoutTests();
	failureCount += RunUi3PanelStackTests();
	failureCount += RunMessageBoxTests(runWindowTests);
	failureCount += RunWindowCommandCompletionTests();
	failureCount += RunCanvasPolicyTests();
	if (runWindowTests) failureCount += RunWindowTests();
	failureCount += RunDirtyRegionTests();
	failureCount += RunVisualDirtyTests();
	failureCount += RunWindowGeometryTests();
	failureCount += RunFramePacingTests(benchmark);
	failureCount += RunToggleClickCoalescerTests();
	failureCount += RunRenderSchedulerTests();
	failureCount += RunStartupProgressTests();
	failureCount += RunStartupPreviewStateTests();
	failureCount += RunConfigMetadataTests();
	failureCount += RunBarPresentationAlphaTests();
	failureCount += RunBarThemeTests();
	failureCount += RunBarLogoTests();
	failureCount += RunUi3HarnessDisabledTests();
	failureCount += RunSettingSessionStateTests();
	failureCount += RunSettingDesignTests();
	failureCount += RunSettingEraserDemoTests();
	failureCount += RunPptUiTests();
	failureCount += RunPptSessionTests();
	failureCount += RunPageControlTests();
	failureCount += RunWhiteboardUiTests();
	failureCount += RunFreezeStateTests();
	failureCount += RunMagnifierCoordinatorTests();
	failureCount += RunDisplayTests();
	failureCount += RunBarDisplayTransitionTests();
	failureCount += RunBarBottomDockTests();
	failureCount += RunDraw3HapticTests();
	failureCount += RunDraw3BridgeTests();
	failureCount += RunDraw3ContactInputTests();
	failureCount += RunDraw3ShapeRecognitionTests();
	failureCount += RunDraw3RtsStartupTests();
	failureCount += RunDraw3MouseInputTests();
	failureCount += RunUpdateSecurityTests();
	failureCount += RunSpeedEraserTests();
	failureCount += RunPalmEraserTests();
	failureCount += RunCanvasDebugTests();
	failureCount += RunDraw3DirtyRegionTests();
	failureCount += RunDraw3SpatialIndexTests();
	failureCount += RunDraw3EnvironmentTests();
	failureCount += RunDraw3DeviceJournalTests();
	failureCount += RunDraw3UInkDisplaySplitTests();
	failureCount += RunDraw3CrossMonitorSplitTests();
	failureCount += RunDraw3CanvasPanTests();
	failureCount += RunDraw3FrameLatencyGateTests();
	failureCount += RunDraw3UlwReadbackPacingTests();
	failureCount += RunDraw3CompositionClockTests();
	failureCount += RunDraw3DevicePerformanceTests();
	failureCount += RunPenWidthTests();
	failureCount += RunEraserAttributeTests();
	failureCount += RunRecallAttributeTests();
	failureCount += RunPresentationDescriptorTests();
	failureCount += RunUiPointerTests();
	failureCount += RunSettingPointerInputTests();
	failureCount += RunAutoCollapseTests();
	failureCount += RunKeyboardShortcutConfigTests();
	failureCount += RunDesktopShortcutConfigTests();
	failureCount += RunKeyboardShortcutInputTests();
	failureCount += RunAutoCollapseInteractionTests();
	failureCount += RunMouseHookTransportTests();
	failureCount += RunStatusIndicatorTests();
	failureCount += RunFatalWatchdogTests();
	if (benchmark) RunBenchmarks();

	if (failureCount != 0)
	{
		std::cerr << "FAILED count=" << failureCount << '\n';
		return 1;
	}
	std::cout << "PASS animation correctness" << '\n';
	return 0;
}
