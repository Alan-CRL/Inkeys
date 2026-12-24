#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "../support/Record.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>
#include <thread>

#include <algorithm>
#include <atomic>

import Inkeys.UI.UI3.Animation;
import Inkeys.UI.UI3.DirtyRegion;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.MainLayoutPolicy;
import Inkeys.UI.Bar.WindowGeometry;
import Inkeys.UI.Bar.PresentDecision;
import Inkeys.UI.Bar.A2;

using namespace Inkeys::UI::UI3;

namespace
{
	int failureCount = 0;

	void Check(bool condition, std::string_view name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		if (condition) return;
		++failureCount;
		std::cerr << "FAIL " << name << '\n';
	}

	bool Near(double lhs, double rhs, double epsilon = 0.000001)
	{
		return std::abs(lhs - rhs) <= epsilon;
	}

	void TestBarInstancePolicies()
	{
		using namespace Inkeys::UI::Bar;
		const auto desktop = BarInstancePolicy::Desktop();
		const auto board = BarInstancePolicy::Whiteboard();
		const auto preview = BarInstancePolicy::Preview();
		Check(desktop.showMainButton && desktop.layoutMode == BarLayoutMode::Free && desktop.draggable && desktop.dockable
			&& desktop.actionsLive && !desktop.TrimForWhiteboard() && !desktop.TrimForWhiteboard(true),
			"desktop bar retains desktop trimming in every workspace");
		Check(!board.showMainButton && board.layoutMode == BarLayoutMode::FixedBottomCenter && !board.draggable && !board.dockable
			&& board.actionsLive && board.TrimForWhiteboard(), "whiteboard bar keeps fixed workspace trimming");
		Check(preview.showMainButton && preview.layoutMode == BarLayoutMode::Free && !preview.draggable && !preview.dockable
			&& !preview.actionsLive && !preview.TrimForWhiteboard(false) && preview.TrimForWhiteboard(true),
			"preview bar follows its page and suppresses product actions");
	}

	void TestStowGeometry()
	{
		using namespace Inkeys::UI::Bar;
		using Mode = BarBottomDockMode;
		Check(IsBarStowAvailable(true, true, false, Mode::BottomDocked, false)
			&& !IsBarStowAvailable(true, true, false, Mode::Floating, false)
			&& !IsBarStowAvailable(true, true, false, Mode::BottomDocked, true)
			&& !IsBarStowAvailable(true, false, false, Mode::BottomDocked, false)
			&& IsBarStowAvailable(true, false, true, Mode::Floating, true)
			&& !IsBarStowAvailable(false, true, false, Mode::BottomDocked, false)
			&& !IsBarStowAvailable(false, false, true, Mode::Floating, false),
			"stow is available only on an expanded docked bar or the whiteboard bar");
		Check(!ResolveBarStowTabTarget(true, false, true, false) && ResolveBarStowTabTarget(false, false, true, true)
			&& ResolveBarStowTabTarget(true, false, false, false) && !ResolveBarStowTabTarget(false, false, false, true)
			&& !ResolveBarStowTabTarget(false, true, true, true),
			"dragging latches the tab until release while folding still removes it");

		const RECT monitor{ 0, 0, 1920, 1080 };
		Check(Near(ResolveBarStowEdgeScreenY(monitor, 1032.0, 1.0), 1032.0)
			&& Near(ResolveBarStowEdgeScreenY(monitor, 1075.0, 1.0), 1080.0)
			&& Near(ResolveBarStowEdgeScreenY(monitor, 1070.0, 2.0), 1080.0)
			&& Near(ResolveBarStowEdgeScreenY(monitor, 1080.0, 1.0), 1080.0),
			"stow edge is the taskbar top, otherwise the screen bottom without the dock inset");
		Check(Near(ResolveBarStowOffsetPx(1000.0, 1032.0, 16.0, 24.0, 0.0), 0.0)
			&& Near(1000.0 + ResolveBarStowOffsetPx(1000.0, 1032.0, 16.0, 24.0, 1.0) - 24.0, 1032.0 + 16.0),
			"stow offset keeps the dock baseline and sinks the bar top below the edge");
		// 任务栏在收展中途移动端点：同一进度下位移只随端点连续变化。
		double previous = 0.0;
		bool continuous = true;
		for (int step = 0; step <= 40; ++step)
		{
			const double line = 1032.0 + step, center = line - 24.0;
			const double y = center + ResolveBarStowOffsetPx(center, line, 16.0, 24.0, 0.6);
			if (step) continuous &= Near(y - previous, 1.0);
			previous = y;
		}
		Check(continuous, "taskbar motion during a stow never jumps");

		for (const double layoutZoom : { 0.6, 1.0, 48.0 / 42.5, 2.0 })
		{
			BarStowTabInput input;
			input.unit = ResolveBarStowUnit(1.0, 1.0, layoutZoom);
			input.barLeftDip = 100.0; input.barTopDip = 500.0; input.barWidthDip = 380.0; input.barCornerDip = 8.0;
			input.mainLeftDip = 10.0; input.mainWidthDip = 80.0;
			input.growth = 1.0;
			const auto tab = ResolveBarStowTabGeometry(input);
			Check(tab.valid && Near(tab.widthDip * layoutZoom, BarStowTabWidthDip)
				&& Near(tab.heightDip * layoutZoom, BarStowTabHeightDip) && Near(tab.centerDip, 245.0),
				"tab keeps its screen size at every bar scale and centers on the button and bar");
			Check(tab.hitExtensionDip > 0.0 && tab.hitExtensionDip <= 5.0 + 32.5 / 4.0 + 0.000001
				&& tab.hitExtensionDip * layoutZoom <= BarStowTabHitExtensionDip + 0.000001,
				"hit extension is bounded in screen size and button intrusion");
			input.hasMainButton = false;
			Check(Near(ResolveBarStowTabGeometry(input).centerDip, 290.0), "whiteboard tab centers on the bar itself");
			input.stow = 1.0; input.sinkDip = 12.0; input.edgeDip = input.barTopDip - 12.0;
			const auto stowed = ResolveBarStowTabGeometry(input);
			Check(Near((stowed.heightDip - 12.0) * layoutZoom, BarStowTabVisibleDip) && Near(stowed.hitExtensionDip, 0.0),
				"stowed tab leaves exactly the visible height above the edge and no extended hit area");
			Check(Near(stowed.capRadiusDip * 2.0, stowed.widthDip) && stowed.widthDip < tab.widthDip && Near(stowed.capRadiusDip * layoutZoom, BarStowTabVisibleDip)
				&& Near(stowed.footLiftDip, 12.0), "stowed tab is a half circle whose foot stays on the clipping edge");
			// 收起途中：主栏上沿逐渐沉到收起线以下，圆角始终容得下，根部小弧不越过收起线。
			bool fits = true;
			for (int step = 0; step <= 100; ++step)
			{
				auto moving = input;
				moving.stow = step / 100.0;
				moving.barTopDip = 440.0 + 60.0 * moving.stow; moving.edgeDip = 488.0;
				const auto pose = ResolveBarStowTabGeometry(moving);
				fits &= pose.valid && pose.capRadiusDip <= pose.heightDip - pose.footLiftDip + 0.000001
					&& Near(pose.footLiftDip, (std::max)(0.0, moving.barTopDip - 488.0));
			}
			Check(fits, "the rounding tab always fits above its foot while stowing");
			input.growth = 0.0;
			Check(!ResolveBarStowTabGeometry(input).valid, "retracted tab has no geometry");
			input.growth = 1.0; input.barWidthDip = 40.0;
			Check(!ResolveBarStowTabGeometry(input).valid, "bar narrower than the tab does not host it");
		}
	}

	void TestFixedSurfaceWorldTargets()
	{
		using namespace Inkeys::UI::Bar;
		for (const double zoom : { 0.6, 1.0, 1.5, 2.0 })
			for (const double origin : { -1920.0, 0.0, 120.0 })
				for (const double translation : { -160.0, -80.0, 0.0, 40.0, 160.0 })
				{
					const double bottom = ResolveBarBottomDockWorldTargetDip(1856.0, origin, translation, zoom);
					const double farTargetDip = ResolveBarBottomDockWorldTargetDip(1984.0, origin, translation, zoom);
					Check(Near(origin + translation + bottom * zoom, 1856.0)
						&& Near(origin + translation + farTargetDip * zoom, 1984.0),
						"fixed-surface dock and far endpoints stay at world targets under continuous native movement");
					const double captureError = 17.0, farError = -11.0;
					Check(Near(origin + translation + (bottom + captureError) * zoom, 1856.0 + 17.0 * zoom)
						&& Near(origin + translation + (farTargetDip + farError) * zoom, 1984.0 - 11.0 * zoom),
						"world-relative spring errors do not absorb the native translation a second time");
					const double top = ResolveBarBottomDockWorldTargetDip(1654.0, origin, translation, zoom);
					const auto shape = ResolveBarBottomDockAnchoredVerticalMapping(100.0, 181.0, top, bottom, true);
					Check(Near(origin + translation + shape.mapping.visualTopDip * zoom, 1654.0)
						&& Near(origin + translation + shape.mapping.visualBottomDip * zoom, 1856.0),
						"fixed-surface bottom conversion preserves the independent top rather than solving a normalized grab");
				}
		const double nan = std::numeric_limits<double>::quiet_NaN();
		Check(!std::isfinite(ResolveBarBottomDockWorldTargetDip(nan, 0, 0, 1))
			&& !std::isfinite(ResolveBarBottomDockWorldTargetDip(10, nan, 0, 1))
			&& !std::isfinite(ResolveBarBottomDockWorldTargetDip(10, 0, nan, 1)),
			"non-finite world coordinates cannot become a valid fixed-surface endpoint");
		Check(Near(ResolveBarBottomDockWorldTargetDip(20, 3, 7, 0), 10.0),
			"world conversion retains the common invalid-zoom normalization contract");
	}

	void TestFixedSurfaceFramePresentation()
	{
		using namespace Inkeys::UI::Bar;
		const POINT frameTranslation{ 20, 30 }, latestTranslation{ 25, 35 }, presentedTranslation{ 22, 32 };
		const auto pinned = ResolveBarBottomDockFramePresentation(
			10, frameTranslation, 12, 12, 8, 10, latestTranslation, presentedTranslation, true);
		const auto ordinary = ResolveBarBottomDockFramePresentation(
			10, frameTranslation, 12, 12, 8, 10, latestTranslation, presentedTranslation);
		Check(!pinned.deferred && pinned.translation.x == frameTranslation.x
			&& pinned.translation.y == frameTranslation.y
			&& !ordinary.deferred && ordinary.translation.x == presentedTranslation.x
			&& ordinary.translation.y == presentedTranslation.y,
			"fixed world geometry pairs with its own frame translation while ordinary movement retains the old policy");
		for (const double zoom : { 0.6, 1.0, 2.0 })
		{
			const double bottom = ResolveBarBottomDockWorldTargetDip(1856.0, -200.0, frameTranslation.y, zoom);
			const double farTarget = ResolveBarBottomDockWorldTargetDip(1984.0, -1200.0, frameTranslation.x, zoom);
			Check(Near(-200.0 + pinned.translation.y + bottom * zoom, 1856.0)
				&& Near(-1200.0 + pinned.translation.x + farTarget * zoom, 1984.0),
				"a later ordinary pointer sample cannot displace already rasterized world targets");
		}
		Check(ResolveBarBottomDockFramePresentation(
			10, frameTranslation, 11, 11, 8, 10, latestTranslation, presentedTranslation, true).deferred
			&& ResolveBarBottomDockFramePresentation(
				10, frameTranslation, 10, 12, 8, 10, latestTranslation, presentedTranslation, true).deferred
			&& ResolveBarBottomDockFramePresentation(
				10, frameTranslation, 12, 12, 12, 10, latestTranslation, presentedTranslation, true).deferred,
			"fixed-frame pairing retains publishing and newer shape barrier rejection");
		const auto firstBarrier = ResolveBarBottomDockFramePresentation(
			10, frameTranslation, 12, 12, 10, 8, latestTranslation, presentedTranslation, true);
		Check(!firstBarrier.deferred && firstBarrier.translation.x == frameTranslation.x
			&& firstBarrier.translation.y == frameTranslation.y,
			"fixed-frame first barrier cannot be starved by subsequent ordinary input");
	}

	void TestFixedSurfaceHorizontalHandoff()
	{
		using namespace Inkeys::UI::Bar;
		for (const bool opensRight : { false, true })
			for (const double oldZoom : { 0.6, 1.0, 2.0 })
				for (const double nextZoom : { 0.8, 1.0, 1.5, 2.0 })
					for (const double inputShift : { -80.0, -2.0, 0.0, 40.0 })
					{
						const auto old = ResolveBarBottomDockHorizontalMapping(100.0, 400.0,
							opensRight, 35.0, -17.0);
						const double oldOrigin = -1200.0, oldTranslation = 37.0;
						const double oldMain = opensRight ? 60.0 : 440.0;
						const double oldGrip = oldOrigin + oldTranslation
							+ (oldMain + old.rigidGripTranslationXDip) * oldZoom;
						const double oldFar = oldOrigin + oldTranslation
							+ (opensRight ? old.visualRightDip : old.visualLeftDip) * oldZoom;
						const double nextOrigin = 240.0, nextTranslation = -80.0;
						const double nextMain = 300.0, nextFarTarget = opensRight ? 900.0 : 40.0;
						const auto next = ResolveBarBottomDockShiftedHorizontalShape(old,
							oldOrigin, oldTranslation, oldZoom, oldGrip,
							nextOrigin, nextTranslation, nextZoom, oldGrip + inputShift,
							nextMain, opensRight, nextFarTarget);
						Check(next.valid
							&& Near(nextOrigin + nextTranslation + (nextMain + next.gripOffsetDip) * nextZoom,
								oldGrip + inputShift)
							&& Near(nextOrigin + nextTranslation + (nextFarTarget + next.farErrorDip) * nextZoom,
								oldFar + inputShift),
							"deformed horizontal handoff preserves successful grip and far pixels across origin translation and zoom");
					}
		const auto held = ResolveBarBottomDockHorizontalMapping(140, 500, true, 0, -30);
		for (const double nextMain : { 100.0, 130.0 })
		{
			// 吸收布局或回归居中root都从同一成功图像交接，不再读取raw elastic。
			const auto release = ResolveBarBottomDockShiftedHorizontalShape(held,
				0, 60, 2, 260, 0, 0, 2, 260, nextMain, true, nextMain + 400);
			const auto mapped = ResolveBarBottomDockHorizontalMapping(nextMain + 40, nextMain + 400,
				true, release.gripOffsetDip, release.farErrorDip);
			Check(release.valid && Near((nextMain + mapped.rigidGripTranslationXDip) * 2, 260)
				&& Near(mapped.visualLeftDip * 2, 340) && Near(mapped.visualRightDip * 2, 1000),
				"release canonical-root and layout-absorb paths preserve the same successful world shape");
			if (nextMain == 130.0)
				Check(Near(release.gripOffsetDip, 0.0),
					"absorbed native movement is not applied again as raw release elastic");
			const auto retry = ResolveBarBottomDockShiftedHorizontalShape(held,
				0, 60, 2, 260, 0, 0, 2, 260, nextMain, true, nextMain + 400);
			Check(retry.valid && Near(retry.gripOffsetDip, release.gripOffsetDip)
				&& Near(retry.farErrorDip, release.farErrorDip),
				"horizontal release retry reuses the successful shape without accumulating compensation");
		}
		const double nan = std::numeric_limits<double>::quiet_NaN();
		Check(!ResolveBarBottomDockShiftedHorizontalShape(held, 0, 60, 2, nan,
			0, 0, 2, 260, 100, true, 500).valid
			&& !ResolveBarBottomDockShiftedHorizontalShape(held, 0, 60, 2, 260,
				0, 0, 0, 260, 100, true, 500).valid
			&& !ResolveBarBottomDockShiftedHorizontalShape(held, 0, 60, 2, 260,
				0, 0, 2, 260, 100, true, nan).valid,
			"invalid horizontal handoff inputs are rejected rather than publishing a mixed shape");
	}

	void TestEffectiveInputCaptureAndNormalizedGrab()
	{
		using namespace Inkeys::UI::Bar;
		constexpr double zoom = 2.0, baseBottom = 912.0, baseTop = baseBottom - 81.0;
		constexpr double oldBaseBottom = 1773.0 / zoom, oldBaseTop = oldBaseBottom - 81.0;
		const auto old = ResolveBarBottomDockRecoveringVerticalMapping(
			oldBaseTop, oldBaseBottom, 0.0, 0.0);
		const double nextTopScreenY = old.visualTopDip * zoom + 47.0;
		const auto shifted = ResolveBarBottomDockShiftedShape(old,
			0.0, 0.0, zoom, 0.0, 0.0, zoom, nextTopScreenY);
		Check(shifted.valid && Near(shifted.bottomDip * zoom, 1820.0),
			"manual capture shifts the successful floating bottom by the effective 47 px input");
		const double elastic = shifted.topDip - baseTop;
		const double capture = shifted.bottomDip - baseBottom;
		Check(Near(elastic, -2.0) && Near(capture, -2.0),
			"historical rigid equal-base vector yields e=c=-2 without hard-coded constants");
		const auto anchored = ResolveBarBottomDockAnchoredVerticalMapping(
			baseTop, baseBottom, shifted.topDip, shifted.bottomDip, true);
		Check(Near(anchored.mapping.visualTopDip * zoom, nextTopScreenY)
			&& Near(anchored.mapping.visualBottomDip * zoom, 1820.0),
			"first manual capture preserves both successful endpoints after the actual input shift");

		BarBottomDockSpringState legacy;
		(void)SeedBarBottomDockCaptureBottom(legacy, BarBottomDockMode::Floating,
			BarBottomDockMode::BottomDocked, 1773.0, 1824.0, zoom, true);
		Check(Near(legacy.positionDip, -25.5)
			&& Near(1824.0 + legacy.positionDip * zoom, 1773.0),
			"legacy absolute-bottom seed remains the historical negative witness");

		for (const double ratio : { 0.0, 33.0 / 81.0, 38.0 / 81.0, 0.5, 1.0 })
		{
			const auto deformed = ResolveBarBottomDockRecoveringVerticalMapping(
				200.0, 281.0, -14.0, 23.0, true, true);
			const double root = 240.0;
			const double logical = root + (ratio - 0.5) * 81.0;
			const double pointer = -240.0 + deformed.MapY(logical) * 1.5 - 13.0;
			const auto anchor = ResolveBarBottomDockGrabAnchor(deformed,
				root, 81.0, pointer, -240.0, -13.0, 1.5);
			Check(anchor.valid && Near(anchor.normalizedY, ratio),
				"Down uses the last successful MapY/UnmapY and actual button height");
			const double desiredTopScreenY = -240.0 + deformed.visualTopDip * 1.5 - 13.0 + 37.0;
			const auto moved = ResolveBarBottomDockShiftedShape(deformed,
				-240.0, -13.0, 1.5, 120.0, 71.0, 0.75, desiredTopScreenY);
			const double expectedTop = (deformed.visualTopDip * 1.5 - 253.0 + 37.0 - 191.0) / 0.75;
			const double expectedBottom = (deformed.visualBottomDip * 1.5 - 253.0 + 37.0 - 191.0) / 0.75;
			Check(moved.valid && Near(moved.topDip, expectedTop)
				&& Near(moved.bottomDip, expectedBottom),
				"general capture handoff preserves deformed endpoints across origin zoom and translation");
			for (const bool docked : { false, true })
			{
				const auto handoff = ResolveBarBottomDockAnchoredVerticalMapping(
					300.0, 381.0, moved.topDip, moved.bottomDip, docked);
				Check(Near(handoff.mapping.visualTopDip, moved.topDip)
					&& Near(handoff.mapping.visualBottomDip, moved.bottomDip),
					"composed handoff restores both endpoints independently of the Down grab ratio");
			}
		}
		// 底端恢复不得反推顶边；同一成功形状在浮动时只改变形状偏移的含义。
		const auto capturing = ResolveBarBottomDockAnchoredVerticalMapping(
			300.0, 381.0, 310.0, 420.0, true);
		const auto captured = ResolveBarBottomDockAnchoredVerticalMapping(
			300.0, 381.0, 310.0, 430.0, true);
		Check(Near(capturing.mapping.visualTopDip, 310.0)
			&& Near(captured.mapping.visualTopDip, 310.0)
			&& Near(capturing.mapping.visualBottomDip, 420.0)
			&& Near(captured.mapping.visualBottomDip, 430.0)
			&& Near(captured.shapeOffsetDip, 49.0) && !captured.constrained,
			"docked bottom recovery keeps the independent top endpoint fixed");
		const auto floating = ResolveBarBottomDockAnchoredVerticalMapping(
			300.0, 381.0, 310.0, 430.0, false);
		Check(Near(floating.mapping.visualTopDip, 310.0)
			&& Near(floating.mapping.visualBottomDip, 430.0)
			&& Near(floating.shapeOffsetDip, 39.0) && !floating.constrained,
			"floating handoff preserves the top and stores a recoverable height offset");
		const auto collapsed = ResolveBarBottomDockAnchoredVerticalMapping(
			300.0, 381.0, 410.0, 390.0, false);
		Check(collapsed.constrained && Near(collapsed.mapping.visualTopDip, 410.0)
			&& Near(collapsed.mapping.visualBottomDip - collapsed.mapping.visualTopDip,
				81.0 * 0.000001),
			"negative height is constrained without moving the desired top endpoint");
	}

	void TestDirectWindowMovePresentationBarrier()
	{
		using namespace Inkeys::UI::Bar;
		Check(!ShouldDeferBarDirectWindowMove(0, 12, 12, 12, 10, 10),
			"stable tuple with all barriers presented allows direct window movement");
		Check(ShouldDeferBarDirectWindowMove(12, 12, 12, 12, 10, 10),
			"local awaited serial still blocks direct window movement");
		Check(ShouldDeferBarDirectWindowMove(0, 12, 12, 12, 12, 10),
			"global deferred barrier blocks direct movement even when local awaited is zero");
		Check(ShouldDeferBarDirectWindowMove(0, 12, 10, 10, 10, 10),
			"a newer global deferred serial must belong to the current tuple");
		Check(ShouldDeferBarDirectWindowMove(0, 12, 11, 11, 10, 10)
			&& ShouldDeferBarDirectWindowMove(0, 12, 12, 14, 10, 10)
			&& ShouldDeferBarDirectWindowMove(0, 12, 12, 12, 14, 10),
			"in-flight odd serial stale candidates and mismatched tuples cannot move old pixels");
	}

	void TestDetachSeedFromSuccessfulShape()
	{
		using namespace Inkeys::UI::Bar;
		for (const double oldZoom : { 1.0, 1.5 })
			for (const double nextZoom : { 0.6, 1.0, 2.0 })
				for (const double elastic : { -20.0, 17.0 })
					for (const double capture : { -8.0, 45.0 })
					{
						const auto old = ResolveBarBottomDockVerticalMapping(10.0, 91.0, elastic, capture, true);
						const auto oldY = [&](double y) { return -240.0 + y * oldZoom - 13.0; };
						const double nextTop = 430.0, nextBottom = 513.0;
						const auto nextY = [&](double y) { return 120.0 + y * nextZoom + 71.0; };
						BarBottomDockSpringState spring{ 999.0, -700.0 }, bottom{ -999.0, 800.0 };
						const auto seed = [&]
						{
							return SeedBarBottomDockDetach(spring, bottom, BarBottomDockMode::BottomDocked,
								BarBottomDockMode::Floating, oldY(old.baseTopDip), oldY(old.visualTopDip),
								oldY(old.visualBottomDip), nextY(nextTop), nextY(nextBottom), nextZoom, true);
						};
						Check(seed(), "detach seeds only the successful Docked to Floating handoff");
						const double seededElastic = spring.positionDip, seededBottom = bottom.positionDip;
						const auto mapped = ResolveBarBottomDockRecoveringVerticalMapping(
							nextTop, nextBottom, spring.positionDip, bottom.positionDip, true, true);
						const double normalMove = nextY(nextTop) - oldY(old.visualTopDip);
						Check(Near(nextY(mapped.visualTopDip), oldY(old.visualTopDip) + normalMove)
							&& Near(nextY(mapped.visualBottomDip), oldY(old.visualBottomDip) + normalMove),
							"detach preserves both screen endpoints after the normal pointer translation");
						// 失败候选的积分和速度污染不能成为下一次重试的基线。
						(void)AdvanceBarBottomDockSpring(spring, 0.0, 1.0 / 60.0, true, true);
						(void)AdvanceBarBottomDockSpring(bottom, 0.0, 1.0 / 60.0, true, true);
						Check(seed() && Near(spring.positionDip, seededElastic) && Near(bottom.positionDip, seededBottom)
							&& spring.velocityDipPerSecond == 0.0 && bottom.velocityDipPerSecond == 0.0,
							"failed detach candidates re-seed the exact successful shape including offsets beyond 24 DIP");
						for (unsigned frame = 0; frame < 360; ++frame)
						{
							(void)AdvanceBarBottomDockSpring(spring, 0.0, 1.0 / 60.0, true, true);
							(void)AdvanceBarBottomDockSpring(bottom, 0.0, 1.0 / 60.0, true, true);
						}
						Check(spring.positionDip == 0.0 && bottom.positionDip == 0.0,
							"detach uses the existing bounded spring to settle without widening the input threshold");
					}
		BarBottomDockSpringState spring{ 9.0, 1.0 }, bottom{ 8.0, 2.0 };
		Check(!SeedBarBottomDockDetach(spring, bottom, BarBottomDockMode::Floating, BarBottomDockMode::Floating,
			0, 0, 80, 0, 80, 1, true) && spring.positionDip == 9.0 && bottom.positionDip == 8.0,
			"ordinary Floating frames do not consume a detach seed");
		Check(SeedBarBottomDockDetach(spring, bottom, BarBottomDockMode::BottomDocked, BarBottomDockMode::Floating,
			0, -20, 80, 0, 80, 1, false) && spring.positionDip == 0 && bottom.positionDip == 0,
			"animation-disabled detach keeps the existing immediate completion semantics");
	}

	void TestFontTargetUsesResolvedGrip()
	{
		using namespace Inkeys::UI::Bar;
		for (const double zoom : { 0.6, 1.0, 1.5, 2.0 })
		{
			// 输入仍保存重基准前 5DIP；render owner 已按实际屏幕抓手解析出 6DIP。
			const double resolvedOffset = ResolveBarBottomDockElasticOffsetForScreenGrip(
				1000.0 + 6.0 * zoom, 1000.0, zoom);
			const auto held = ResolveBarBottomDockVerticalMapping(0.0, 80.0, resolvedOffset);
			const double targetScale = ResolveBarBottomDockFontTargetScale(held, true);
			const double targetPixels = 13.0 * zoom * targetScale;
			const double coefficient = Inkeys::UI::UI3::Detail::ResolveFontCorrectionTarget(targetPixels, false);
			Check(Near(targetScale, held.scaleY)
				&& Near(13.0 * zoom * held.scaleY * coefficient, std::floor(targetPixels)),
				"held font target shares the render owner's resolved physical grip");
			const auto stale = ResolveBarBottomDockVerticalMapping(0.0, 80.0, 5.0);
			const double staleCoefficient = Inkeys::UI::UI3::Detail::ResolveFontCorrectionTarget(13.0 * zoom * stale.scaleY, false);
			Check(!Near(13.0 * zoom * held.scaleY * staleCoefficient, std::floor(targetPixels)),
				"stale input offset is a distinct fractional-font regression witness");
			const auto captureMoving = ResolveBarBottomDockVerticalMapping(0.0, 80.0, resolvedOffset, 9.0, true);
			Check(Near(ResolveBarBottomDockFontTargetScale(captureMoving, true), targetScale)
				&& ResolveBarBottomDockFontTargetScale(captureMoving, false) == 1.0,
				"font target excludes the capture spring sample and restores unit scale on release");
		}
	}

	void TestHorizontalCapturePresentedSequence()
	{
		using namespace Inkeys::UI::Bar;
		for (bool opensRight : { true, false })
			for (double zoom : { 1.0, 1.5, 1.875 })
				for (double width : { 200.0, 560.0 })
				{
					const BarBottomDockEnvironment environment{
						RECT{ 100, 50, 2020, 1130 }, RECT{ 100, 50, 2020, 1082 }, zoom };
					const double monitorCenter = ResolveBarBottomDockMonitorCenterScreenX(environment.monitorBounds);
					const double bodyToMain = (opensRight ? 1.0 : -1.0) * (width / 2.0 + 10.0) * zoom;
					const double baseMain = monitorCenter - 60.0 * zoom - bodyToMain - 37.0;
					const double baseLeft = baseMain / zoom + (opensRight ? 50.0 : -50.0 - width);
					const double baseRight = baseLeft + width;
					const double baseFar = opensRight ? baseRight : baseLeft;
					BarBottomDockCenterDragTracker tracker;
					tracker.Begin(BarBottomDockCenterMode::Free, monitorCenter - 60.0 * zoom,
						true, true, environment);
					BarBottomDockCenterMode presentedMode = BarBottomDockCenterMode::Free;
					LONG presentedTranslation = 37;
					double presentedFar = baseFar;
					BarBottomDockSpringState farSpring;
					int sampleIndex = 0;
					bool recapturedDuringRecovery = false;
					constexpr int recoveryFrameCounts[]{ 180, 4, 1 };
					for (double offset : { -45.0, -40.0, -39.0, -25.0, 0.0, 25.0, 39.0, 41.0, 39.0, -41.0, -39.0 })
					{
						const double rawBody = monitorCenter + offset * zoom;
						const double rawMain = rawBody - bodyToMain;
						const auto update = tracker.Update(rawBody, true, true, environment);
						const LONG translation = static_cast<LONG>(std::lround(
							update.constrainedCenterScreenX - bodyToMain - baseMain));
						const bool centered = update.mode == BarBottomDockCenterMode::Centered;
						const double grip = centered ? (rawMain - baseMain - translation) / zoom : 0.0;
						const bool transition = update.mode != presentedMode;
						const double previousFarScreen = presentedFar * zoom + presentedTranslation;
						if (transition)
						{
							recapturedDuringRecovery |= centered
								&& std::abs(farSpring.positionDip) > BarBottomDockSettleDistanceDip;
							farSpring = { ResolveBarBottomDockRebasedFarEdgeOffsetDip(
								presentedFar, presentedTranslation, translation, baseFar, zoom), 0.0 };
						}
						const auto mapping = ResolveBarBottomDockHorizontalMapping(
							baseLeft, baseRight, opensRight, grip, farSpring.positionDip);
						const double currentFar = opensRight ? mapping.visualRightDip : mapping.visualLeftDip;
						Check(std::abs(baseMain + translation + mapping.rigidGripTranslationXDip * zoom - rawMain) <= 0.5,
							"capturing between 24 and 40 DIP, crossing and detaching preserve the held main button");
						if (transition)
							Check(Near(currentFar * zoom + translation, previousFarScreen),
								"capture, detach and recapture seed the far edge from exactly the last presented pixels");
						const double nearBase = opensRight ? baseLeft : baseRight;
						Check(Near(mapping.MapX(nearBase), nearBase + grip)
							&& Near(mapping.UnmapX(mapping.MapX(baseLeft + width / 3.0)), baseLeft + width / 3.0),
							"near edge shares rigid grip motion and body hit mapping round trips");
						const RECT baseBounds{ static_cast<LONG>(std::floor(baseLeft * zoom)), 900,
							static_cast<LONG>(std::ceil(baseRight * zoom)), 1000 };
						const auto envelope = ResolveBarBottomDockCapacityEnvelope(baseBounds, zoom,
							std::max({ BarBottomDockCenterThresholdDip, std::abs(grip), std::abs(farSpring.positionDip) }));
						Check(envelope.left <= mapping.visualLeftDip * zoom
							&& envelope.right >= mapping.visualRightDip * zoom,
							"horizontal capacity includes exact grip and recovery seed at every scale");
						// 很短的下一帧应连续衰减，不能把 39/41 DIP 的真实像素瞬间截到 24。
						const double initialFarOffset = farSpring.positionDip;
						(void)AdvanceBarBottomDockSpring(farSpring, 0.0, 0.0001, true, true);
						Check(std::abs(farSpring.positionDip - initialFarOffset) < 0.1,
							"far edge recovery has no first-frame clamp at the old visual limit");
						// 交错完整恢复与仅 1～4 帧的快速反向，重捕获必须接住仍在运动的远端。
						const int recoveryFrames = recoveryFrameCounts[sampleIndex++ % 3];
						for (int frame = 0; frame < recoveryFrames; ++frame)
							(void)AdvanceBarBottomDockSpring(farSpring, 0.0, 1.0 / 60.0, true, true);
						if (recoveryFrames == 180)
							Check(Near(farSpring.positionDip, 0.0), "far edge still settles with the original spring timing");
						presentedMode = update.mode;
						presentedTranslation = translation;
						const auto presentedMapping = ResolveBarBottomDockHorizontalMapping(
							baseLeft, baseRight, opensRight, grip, farSpring.positionDip);
						presentedFar = opensRight ? presentedMapping.visualRightDip : presentedMapping.visualLeftDip;
					}
					Check(recapturedDuringRecovery, "sequence recaptures before the preceding far-edge recovery settles");
					for (int frame = 0; frame < 180; ++frame)
						(void)AdvanceBarBottomDockSpring(farSpring, 0.0, 1.0 / 60.0, true, true);
					Check(Near(farSpring.positionDip, 0.0), "rapid recapture recovery still converges");
				}
	}

	void TestOldFloatingFrameCannotAcknowledgeCapture()
	{
		using namespace Inkeys::UI::Bar;
		for (bool frameWasDragging : { true, false })
		{
			std::atomic<unsigned long long> serial{ 100 }, deferred{ 0 };
			unsigned long long presentedSerial = 100, frameSerial = 100;
			POINT actualTranslation{}, desiredTranslation{};
			BarBottomDockMode presentedMode = BarBottomDockMode::Floating;
			const auto floatingMapping = ResolveBarBottomDockRecoveringVerticalMapping(900.0, 980.0, 0.0);
			// 旧帧已消费 Floating；捕获在它绘制/归位阶段之前夹入。
			BeginBarBottomDockTransition(serial);
			desiredTranslation = { 0, 20 };
			const auto captureSerial = FinishBarBottomDockTransition(serial, deferred, true);
			Check(captureSerial == 102, "capture publishes geometry and deferred barrier together");
			if (TryBeginBarBottomDockFrameTransition(serial, frameSerial, frameWasDragging))
				frameSerial = FinishBarBottomDockTransition(serial, deferred, true);
			const auto staleFrame = ResolveBarBottomDockFramePresentation(frameSerial, {},
				serial.load(), serial.load(), deferred.load(), presentedSerial,
				desiredTranslation, actualTranslation);
			Check(frameSerial == 100 && serial.load() == 102 && staleFrame.deferred,
				"old floating or pre-press frame cannot promote itself past a newer capture");
			if (!staleFrame.deferred) presentedSerial = frameSerial;

			// 下一次只有 X 多一像素；错误确认会把旧的正常高度位图整张向下直移 20。
			BeginBarBottomDockTransition(serial);
			desiredTranslation.x = 1;
			FinishBarBottomDockTransition(serial, deferred, false);
			if (presentedSerial >= deferred.load())
				actualTranslation = desiredTranslation;
			Check(actualTranslation.y == 0,
				"tiny X motion cannot carry an undeformed floating bitmap down to the dock target");
			const double legacyTopScreen = floatingMapping.visualTopDip + desiredTranslation.y;
			Check(legacyTopScreen == 920.0, "regression setup reproduces the former whole-bar drop");

			// 生产种子入口只消费成功像素；第一个失败候选不算已经捕获。
			BarBottomDockSpringState bottomSpring;
			Check(SeedBarBottomDockCaptureBottom(bottomSpring, presentedMode,
				BarBottomDockMode::BottomDocked, 980.0, 1000.0, 1.0, true),
				"first capture candidate seeds from the successfully presented floating bottom");
			(void)AdvanceBarBottomDockSpring(bottomSpring, 0.0, 0.032, true);
			Check(SeedBarBottomDockCaptureBottom(bottomSpring, presentedMode,
				BarBottomDockMode::BottomDocked, 980.0, 1000.0, 1.0, true)
				&& Near(bottomSpring.positionDip, -20.0),
				"skipped or failed capture cannot consume the successful-pixel seed");
			const double gripOffset = ResolveBarBottomDockElasticOffsetForScreenGrip(
				940.0, 940.0 + desiredTranslation.y, 1.0);
			auto captureMapping = ResolveBarBottomDockVerticalMapping(
				900.0, 980.0, gripOffset, bottomSpring.positionDip);
			const auto captureFrame = ResolveBarBottomDockFramePresentation(serial.load(), desiredTranslation,
				serial.load(), serial.load(), deferred.load(), presentedSerial,
				desiredTranslation, actualTranslation);
			Check(!captureFrame.deferred
				&& Near(captureMapping.visualTopDip + captureFrame.translation.y, 900.0)
				&& Near(captureMapping.visualBottomDip + captureFrame.translation.y, 980.0),
				"first successful dock bitmap keeps the grip and bottom pixels while changing HWND placement");
			presentedMode = BarBottomDockMode::BottomDocked;
			presentedSerial = serial.load();
			actualTranslation = captureFrame.translation;
			Check(!SeedBarBottomDockCaptureBottom(bottomSpring, presentedMode,
				BarBottomDockMode::BottomDocked, 980.0, 1000.0, 1.0, true),
				"next held frame continues the committed capture instead of reseeding it");
			(void)AdvanceBarBottomDockSpring(bottomSpring, 0.0, 1.0 / 60.0, true);
			captureMapping = ResolveBarBottomDockVerticalMapping(900.0, 980.0, gripOffset, bottomSpring.positionDip);
			Check(Near(captureMapping.visualTopDip + actualTranslation.y, 900.0)
				&& captureMapping.visualBottomDip + actualTranslation.y > 980.0
				&& captureMapping.visualBottomDip + actualTranslation.y < 1000.0,
				"following frame keeps the pointer grip and springs only the bottom toward dock");
		}
	}

	void TestCaptureBottomUsesSuccessfulRecoveryPixels()
	{
		using namespace Inkeys::UI::Bar;
		for (double previousZoom : { 1.0, 1.5 })
			for (double nextZoom : { 1.0, 1.875 })
			{
				const auto previous = ResolveBarBottomDockRecoveringVerticalMapping(800.0, 880.0, -14.0, -4.0);
				const double oldBottomScreen = 50.0 + previous.visualBottomDip * previousZoom - 7.0;
				const double nextOrigin = -120.0, nextTranslation = 17.0;
				const double nextBottomScreen = oldBottomScreen + 30.0 * nextZoom;
				const double baseBottom = (nextBottomScreen - nextOrigin - nextTranslation) / nextZoom;
				BarBottomDockSpringState spring{ 0.0, 100.0 };
				Check(SeedBarBottomDockCaptureBottom(spring, BarBottomDockMode::Floating,
					BarBottomDockMode::BottomDocked, oldBottomScreen, nextBottomScreen, nextZoom, true)
					&& Near(spring.positionDip, -30.0),
					"capture seed includes prior recovery, origins, zooms and translations without clipping successful pixels");
				const auto captured = ResolveBarBottomDockVerticalMapping(
					baseBottom - 80.0, baseBottom, -20.0, spring.positionDip, true);
				Check(Near(captured.visualBottomDip * nextZoom + nextOrigin + nextTranslation, oldBottomScreen),
					"first capture preserves actual old bottom rather than replacing it with current grip offset");
				const auto recovering = ResolveBarBottomDockRecoveringVerticalMapping(
					baseBottom - 80.0, baseBottom, 14.0, spring.positionDip, true);
				Check(Near(recovering.visualBottomDip, baseBottom - 44.0),
					"floating recovery preserves the exact capture-bottom term with ordinary bounded grip physics");
				const RECT baseBounds{ 100, 400, 700, 600 };
				const auto envelope = ResolveBarBottomDockCapacityEnvelope(baseBounds, nextZoom,
					BarBottomDockCenterThresholdDip, BarBottomDockVisualLimitDip + std::abs(spring.positionDip));
				Check(envelope.top <= baseBounds.top - 44.0 * nextZoom,
					"vertical capacity covers capture seed plus floating recovery excursion");
				(void)AdvanceBarBottomDockSpring(spring, 0.0, 0.0001, true, true);
				Check(spring.positionDip < -29.9,
					"capture-bottom spring decays continuously instead of clamping its first active frame to 24");
				for (int i = 0; i < 180; ++i)
					(void)AdvanceBarBottomDockSpring(spring, 0.0, 1.0 / 60.0, true, true);
				Check(Near(spring.positionDip, 0.0), "capture-bottom exception still settles with unchanged force parameters");
				(void)SeedBarBottomDockCaptureBottom(spring, BarBottomDockMode::Floating,
					BarBottomDockMode::BottomDocked, oldBottomScreen, nextBottomScreen, nextZoom, false);
				Check(Near(spring.positionDip, 0.0), "animation-disabled capture still applies the immediate dock geometry");
			}
	}

	void TestBottomDockPublicationWriterOwnership()
	{
		using namespace Inkeys::UI::Bar;
		std::atomic<unsigned long long> serial{ 0 }, deferred{ 0 };
		Check(TryBeginBarBottomDockFrameTransition(serial, 0, false)
			&& serial.load() == 1, "idle frame can claim exactly the state it consumed");
		Check(!TryBeginBarBottomDockFrameTransition(serial, 0, false)
			&& serial.load() == 1, "second publisher cannot turn an in-flight odd serial even");
		FinishBarBottomDockTransition(serial, deferred, true);
		Check(!TryBeginBarBottomDockFrameTransition(serial, 2, true)
			&& serial.load() == 2, "held tracker owns phase even when render serial is current");
		std::atomic<int> first{ 0 }, second{ 0 };
		std::atomic<bool> doneA{ false }, doneB{ false }, acceptedPublished{ false };
		auto Publish = [&](int sign, std::atomic<bool>& done)
			{
				for (int i = 1; i <= 200; ++i)
				{
					BeginBarBottomDockTransition(serial);
					first.store(sign * i, std::memory_order_relaxed);
					second.store(-sign * i, std::memory_order_relaxed);
					FinishBarBottomDockTransition(serial, deferred, i % 2 == 0);
					// 首个稳定发布等待读端确认，避免线程调度跳过整个并发采样窗口。
					if (i == 1)
						while (!acceptedPublished.load(std::memory_order_acquire))
							std::this_thread::yield();
					if ((i & 7) == 0) std::this_thread::yield();
				}
				done.store(true);
			};
		std::thread a([&] { Publish(1, doneA); });
		std::thread b([&] { Publish(-1, doneB); });
		bool completeTuples = true;
		unsigned int mixedPairCount = 0, futureBarrierCount = 0, acceptedSamples = 0;
		struct FailedSnapshot
		{
			unsigned long long before = 0, after = 0, barrier = 0;
			int x = 0, y = 0;
		};
		FailedSnapshot firstFailure{};
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while ((!doneA.load() || !doneB.load())
			&& std::chrono::steady_clock::now() < deadline)
		{
			const auto before = serial.load(std::memory_order_acquire);
			if ((before & 1ULL) != 0) continue;
			const int x = first.load(std::memory_order_relaxed), y = second.load(std::memory_order_relaxed);
			const auto barrier = deferred.load(std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_acquire);
			const auto after = serial.load(std::memory_order_acquire);
			if (after == before)
			{
				if (before > 2)
				{
					++acceptedSamples;
					acceptedPublished.store(true, std::memory_order_release);
				}
				const bool paired = x + y == 0;
				const bool stableBarrier = barrier <= before && (barrier & 1ULL) == 0;
				if (!paired) ++mixedPairCount;
				if (!stableBarrier) ++futureBarrierCount;
				if (completeTuples && (!paired || !stableBarrier))
					firstFailure = { before, after, barrier, x, y };
				completeTuples &= paired && stableBarrier;
			}
		}
		const bool deadlineExpired = !doneA.load() || !doneB.load();
		acceptedPublished.store(true, std::memory_order_release);
		a.join();
		b.join();
		const auto finalSerial = serial.load();
		if (!completeTuples || acceptedSamples == 0 || deadlineExpired
			|| finalSerial != 802)
			std::cerr << "[BottomDockPublish] mixed_pairs=" << mixedPairCount
				<< " future_barriers=" << futureBarrierCount
				<< " accepted_samples=" << acceptedSamples
				<< " deadline_expired=" << deadlineExpired
				<< " final_serial=" << finalSerial
				<< " first={before=" << firstFailure.before
				<< ",after=" << firstFailure.after
				<< ",x=" << firstFailure.x << ",y=" << firstFailure.y
				<< ",barrier=" << firstFailure.barrier << "}\n";
		Check(completeTuples && finalSerial == 802,
			"competing input and external publishers expose only complete paired tuples and barriers");
		Check(acceptedSamples > 0,
			"competing publishers produce at least one verified published snapshot");
		Check(!deadlineExpired, "competing publisher test completes before its deadline");
		Check(!TryBeginBarBottomDockFrameTransition(serial, 2, false),
			"stale release or automatic-center frame cannot overwrite a newer fold or display tuple");
	}

	void TestInvalidatedFinalCandidateRetainsPresentationDemand()
	{
		using namespace Inkeys::UI::Bar;
		const RECT window{ 0, 0, 800, 600 };
		const RECT previous{ 100, 100, 400, 200 };
		const RECT finalBounds{ 150, 100, 350, 200 };
		DirtyRegionTracker dirty;
		dirty.BeginFrame(window);
		dirty.Observe(1, previous);
		dirty.CommitPresented();
		BarPresentDecision present(previous);
		Check(!present.ShouldPresent(), "regression starts from idle with no pending presentation demand");

		// 最后一帧几何已推进完毕，但新输入淘汰了候选；下一帧不再有动画变化。
		dirty.BeginFrame(window);
		dirty.MarkChanged(1);
		dirty.Observe(1, finalBounds);
		dirty.RetainForRetry(true);
		present.RequireVisualRetry();
		present.AddDemand({ false, false, false });
		Check(present.ShouldPresent() && present.NeedsInteractivePass() && present.NeedsFullDirty()
			&& SameBarWindowRect(dirty.ResolveDamage(false), window),
			"invalidated last animation candidate still presents when the next frame has no new activity");
		Check(!present.HasFailureBackoff() && SameBarWindowRect(present.LastPresentedBounds(), previous),
			"candidate invalidation retains the successful snapshot without manufacturing a failure");
		const auto skipped = present.CompleteAttempt(BarPresentAttemptResult::CosmeticLeaseSkipped());
		const auto failed = present.CompleteAttempt(BarPresentAttemptResult::Acquired(
			S_OK, TRUE, S_OK, E_FAIL, finalBounds));
		Check(!skipped.IsCommitted() && !failed.IsCommitted() && present.ShouldPresent()
			&& present.NeedsFullDirty() && SameBarWindowRect(present.LastPresentedBounds(), previous),
			"deferred and failed retry retain the unpresented final candidate until success");
		present.AddDemand({ false, true, true });
		present.RequireVisualRetry();
		Check(present.HasPendingLighting() && present.HasPendingRenderOnce(),
			"visual invalidation retry preserves independent lighting and alpha-only demand");
		const auto committed = present.CompleteAttempt(BarPresentAttemptResult::Acquired(
			S_OK, TRUE, S_OK, S_OK, finalBounds));
		if (committed.IsCommitted()) dirty.CommitPresented();
		Check(committed.IsCommitted() && !present.ShouldPresent() && !present.NeedsFullDirty()
			&& !dirty.HasPendingDamage() && SameBarWindowRect(present.LastPresentedBounds(), finalBounds),
			"only a successful final frame clears retained demand and damage");
	}

	void TestFirstCapturePresentationAcrossNewSamples()
	{
		using namespace Inkeys::UI::Bar;
		for (bool opensRight : { true, false })
			for (double zoom : { 1.0, 1.5, 1.875 })
			{
				const POINT origin{ 100, 50 };
				const POINT previousTranslation{ 13, -7 };
				const POINT captureTranslation{
					previousTranslation.x - static_cast<LONG>(std::lround((opensRight ? 39.0 : -39.0) * zoom)),
					previousTranslation.y - static_cast<LONG>(std::lround(16.0 * zoom)) };
				const double gripX = (previousTranslation.x - captureTranslation.x) / zoom;
				const double gripY = (previousTranslation.y - captureTranslation.y) / zoom;
				const double mainX = 400.0;
				const double mainY = 500.0;
				const double left = mainX + (opensRight ? 50.0 : -250.0);
				const double right = left + 200.0;
				const double baseFarEdge = opensRight ? right : left;
				const double captureFar = ResolveBarBottomDockRebasedFarEdgeOffsetDip(
					baseFarEdge, previousTranslation.x, captureTranslation.x, baseFarEdge, zoom);
				const auto horizontal = ResolveBarBottomDockHorizontalMapping(
					left, right, opensRight, gripX, captureFar);
				const auto vertical = ResolveBarBottomDockVerticalMapping(
					mainY - 40.5, mainY + 40.5, gripY, gripY);
				// 首次捕获等待 ULW 时，普通采样仍可连续推进 serial，但不改变此屏障。
				for (unsigned long long serial : { 2ULL, 4ULL, 12ULL, 40ULL })
				{
					const auto decision = ResolveBarBottomDockFramePresentation(
						2, captureTranslation, serial, serial, 2, 0,
						captureTranslation, previousTranslation);
					Check(!decision.deferred, "ordinary samples cannot starve the first capture presentation");
					const double screenX = origin.x + (mainX + horizontal.rigidGripTranslationXDip) * zoom
						+ decision.translation.x;
					const double screenY = origin.y + vertical.MapY(mainY) * zoom + decision.translation.y;
					Check(Near(screenX, origin.x + mainX * zoom + previousTranslation.x)
						&& Near(screenY, origin.y + mainY * zoom + previousTranslation.y),
						"first capture bitmap and destination preserve both held screen coordinates when serial advances");
				}
				const POINT staleFallback = ResolveBarBottomDockFrameTranslation(
					2, 4, 4, captureTranslation, previousTranslation);
				Check(std::abs(horizontal.rigidGripTranslationXDip * zoom + staleFallback.x
					- previousTranslation.x) > 24.0 * zoom
					&& std::abs(vertical.MapY(mainY) * zoom + staleFallback.y
						- mainY * zoom - previousTranslation.y) > 10.0 * zoom,
					"old stale-destination fallback reproduces the X/Y capture jump");

				BarPresentDecision present;
				present.AddDemand({ true, false, false });
				const auto failed = present.CompleteAttempt(BarPresentAttemptResult::Acquired(
					S_OK, TRUE, S_OK, E_FAIL, {}));
				const auto retry = ResolveBarBottomDockFramePresentation(
					4, captureTranslation, 6, 6, 2, 0, captureTranslation, previousTranslation);
				Check(!failed.IsCommitted() && present.ShouldPresent() && present.NeedsFullDirty()
					&& !retry.deferred && retry.translation.x == captureTranslation.x
					&& retry.translation.y == captureTranslation.y,
					"failed first capture retains its barrier and retries with matching bitmap translation");
				Check(present.CompleteAttempt(BarPresentAttemptResult::Acquired(
					S_OK, TRUE, S_OK, S_OK, {})).IsCommitted(), "retry establishes the first capture snapshot");

				const auto next = ResolveBarBottomDockFramePresentation(
					6, captureTranslation, 6, 6, 2, 4, captureTranslation, captureTranslation);
				const auto nextHorizontal = ResolveBarBottomDockHorizontalMapping(
					left, right, opensRight, gripX + 2.0 / zoom, captureFar);
				const auto nextVertical = ResolveBarBottomDockVerticalMapping(
					mainY - 40.5, mainY + 40.5, gripY + 2.0 / zoom, gripY);
				Check(!next.deferred
					&& Near((mainX + nextHorizontal.rigidGripTranslationXDip) * zoom + next.translation.x,
						mainX * zoom + previousTranslation.x + 2.0)
					&& Near(nextVertical.MapY(mainY - 40.5) * zoom + next.translation.y,
						(mainY - 40.5) * zoom + previousTranslation.y + 2.0),
					"next current sample follows the new pointer without an extra capture offset");
				const POINT movedTranslation{ captureTranslation.x + 3, captureTranslation.y + 5 };
				const auto staleMove = ResolveBarBottomDockFramePresentation(
					6, captureTranslation, 8, 8, 2, 4, movedTranslation, movedTranslation);
				Check(!staleMove.deferred && staleMove.translation.x == movedTranslation.x
					&& staleMove.translation.y == movedTranslation.y,
					"stale ordinary frame preserves a direct move after capture is presented");
				present.AddDemand({ true, false, false });
				const auto obsolete = ResolveBarBottomDockFramePresentation(
					6, captureTranslation, 8, 8, 8, 4, movedTranslation, captureTranslation);
				if (obsolete.deferred) present.RequireFullDirtyRetry();
				Check(obsolete.deferred && present.ShouldPresent() && present.NeedsFullDirty()
					&& !present.HasFailureBackoff(),
					"new shape/display barrier skips obsolete ULW without consuming demand or reporting failure");
				Check(ResolveBarBottomDockFramePresentation(
					6, captureTranslation, 7, 7, 8, 4, movedTranslation, captureTranslation).deferred
					&& ResolveBarBottomDockFramePresentation(
						6, captureTranslation, 6, 8, 8, 4, movedTranslation, captureTranslation).deferred,
					"publishing or changing transition tuple cannot submit mixed barrier state");
			}
	}

	void TestMainToolbarLayoutPolicy()
	{
		using namespace Inkeys::UI::Bar;
		const bool mirrors[4][2]{{true,false},{false,true},{false,false},{true,true}};
		for (int order = 0; order < 4; ++order)
			for (int side = 0; side < 2; ++side)
			{
				const auto policy = NormalizeBarIconOrder(order);
				Check(MirrorBarMainIconsX(policy, side != 0) == mirrors[order][side],
					"four icon orders preserve their physical horizontal order on both expansion sides");
				const double first = ResolveBarMainIconX(40.0, 380.0, policy, side != 0);
				const double last = ResolveBarMainIconX(340.0, 380.0, policy, side != 0);
				Check((first < last) != mirrors[order][side], "only horizontal coordinates are mirrored");
			}
		Check(NormalizeBarIconOrder(-1) == BarIconOrder::FollowMainButton
			&& NormalizeBarIconOrder(4) == BarIconOrder::FollowMainButton
			&& NormalizeBarExpandDirectionAdjustment(-1) == BarExpandDirectionAdjustment::WhenSpaceInsufficient,
			"invalid internal layout settings normalize to defaults");
		for (double origin : {-1920.0, 0.0, 1920.0})
			for (double zoom : {0.6, 1.0, 1.5, 2.0})
			{
				BarMainExpansionInput input{origin, origin + 1000.0 * zoom,
					origin + 500.0 * zoom, zoom, 40.0, 10.0, 300.0, 0.5, 0.5};
				Check(ResolveBarMainExpansionSide(input, true) && !ResolveBarMainExpansionSide(input, false),
					"both sides fit retains current direction across monitors and zoom");
				BarMainExpansionCache cache;
				input.mainCenterScreenX = origin + 800.0 * zoom;
				bool side = cache.Resolve(input, true);
				Check(!side, "only the opposite side fits flips once");
				for (int frame = 0; frame < 180; ++frame)
				{
					side = cache.Resolve(input, side);
					Check(!side, "same stable geometry cannot repeatedly flip during animation");
				}
				input.mainCenterScreenX = origin + 400.0 * zoom;
				Check(!cache.Resolve(input, side), "crossing the centerline with enough room keeps the chosen side");
				input.layoutWidthDip = 700.0;
				input.mainCenterScreenX = origin + 500.0 * zoom;
				Check(ResolveBarMainExpansionSide(input,true) && !ResolveBarMainExpansionSide(input,false),
					"neither side fits retains either selected direction without translating the root");
				input.mainCenterScreenX = origin + 200.0 * zoom;
				input.layoutWidthDip = 300.0;
				Check(cache.Resolve(input,false), "real position change can flip back when only right fits");
				input.directionLocked = true;
				Check(!ResolveBarMainExpansionSide(input,false), "centered and whiteboard direction locks win over space policy");
				input.adjustment = BarExpandDirectionAdjustment::Centerline;
				Check(!ResolveBarMainExpansionSide(input,false), "direction lock also wins over centerline policy");
				input.directionLocked = false;
				Check(ResolveBarMainExpansionSide(input,false), "explicit centerline option retains legacy classification");
			}
		Check(!LockCenteredBarExpansion(true, true, BarExpandDirectionAdjustment::WhenSpaceInsufficient)
			&& LockCenteredBarExpansion(true, false, BarExpandDirectionAdjustment::WhenSpaceInsufficient)
			&& LockCenteredBarExpansion(true, true, BarExpandDirectionAdjustment::Centerline),
			"centered whiteboard space policy uses screen edges while other direction locks remain");
		BarMainExpansionInput edge{0.0,1000.0,600.0,1.0,40.0,10.0,349.5,0.5,0.5};
		Check(ResolveBarMainExpansionSide(edge,true), "pixel-aligned exact target envelope fits");
		edge.layoutWidthDip += 0.01;
		Check(!ResolveBarMainExpansionSide(edge,true), "subpixel overflow rounds outward and switches to the fitting side");
		edge.monitorRight = edge.monitorLeft;
		Check(ResolveBarMainExpansionSide(edge,true), "invalid monitor bounds preserve the selected side");
		edge.monitorRight = 1000.0; edge.zoom = std::numeric_limits<double>::quiet_NaN();
		Check(ResolveBarMainExpansionSide(edge,true), "invalid scale cannot trigger a direction change");
	}

	bool RectEquals(const RECT& value, const RECT& expected)
	{
		return value.left == expected.left && value.top == expected.top
			&& value.right == expected.right && value.bottom == expected.bottom;
	}
}

int RunBarBottomDockTests()
{
	TestBarInstancePolicies();
	TestStowGeometry();
	TestFixedSurfaceWorldTargets();
	TestFixedSurfaceFramePresentation();
	TestFixedSurfaceHorizontalHandoff();
	TestEffectiveInputCaptureAndNormalizedGrab();
	TestDirectWindowMovePresentationBarrier();
	TestDetachSeedFromSuccessfulShape();
	using namespace Inkeys::UI::Bar;
	{
		int restored = 0, requests = 0, cancels = 0;
		bool requested = true;
		const auto restore = [&] { ++restored; return false; };
		const auto request = [&](bool active) { ++requests; requested = active; };
		const auto cancel = [&](std::uint64_t) { ++cancels; };
		DispatchBarWhiteboardButtonAction(false, requested, true, 0, restore, request, cancel);
		Check(restored == 1 && requests == 0 && requested,
			"minimized whiteboard restores the current workspace and never falls back on restore failure");
		// 桌面栏的白板按钮只进入/恢复：白板已请求时再按不退出（双击第二击没有反向语义）。
		DispatchBarWhiteboardButtonAction(false, requested, false, 0, restore, request, cancel);
		Check(restored == 1 && requests == 0 && requested,
			"desktop whiteboard button never closes a requested whiteboard");
		DispatchBarWhiteboardButtonAction(true, requested, false, 0, restore, request, cancel);
		Check(restored == 1 && requests == 1 && !requested,
			"whiteboard bar button keeps its close action");
		// 白板栏的按钮只退出：退出已请求后再按不重新进入。
		DispatchBarWhiteboardButtonAction(true, requested, false, 0, restore, request, cancel);
		Check(restored == 1 && requests == 1 && !requested,
			"whiteboard bar button never reopens after exit was requested");
		DispatchBarWhiteboardButtonAction(false, requested, false, 0, restore, request, cancel);
		Check(restored == 1 && requests == 2 && requested && cancels == 0,
			"inactive whiteboard keeps the desktop open action");
	}
	// 新桌面线与场景 inset 共享生产策略，输入捕获也必须使用相同线。
	const RECT taskbarMonitor{ -1920, -200, 0, 880 };
	const RECT staleBottomWork{ -1920, -200, 0, 832 };
	for (double zoom : { .5, 1.0, 1.875, 3.0 })
	{
		for (double desktopLine : { 832.0, 872.0, 880.0 })
		{
			Check(ResolveBarBottomDockLine(taskbarMonitor, staleBottomWork, 0.0, 1.5, desktopLine)
				== desktopLine, "normalized desktop line overrides stale work area");
			Check(ResolveBarBottomDockLine(taskbarMonitor, staleBottomWork, 5.0, 1.5, desktopLine)
				== 872.0, "PPT and whiteboard retain real-DPI 5 DIP scene priority");
			const double center = ResolveBarBottomDockCenterScreenY(desktopLine, 80.0, 1.0, zoom);
			Check(ResolveBarVisibleBorderBottomScreen(center, 80.0, 1.0, zoom) == desktopLine,
				"visible stroke docks independently of UI scale and monitor origin");
			BarBottomDockDragTracker tracker;
			const BarBottomDockEnvironment env{ taskbarMonitor, staleBottomWork, zoom, 0.0, 1.5, desktopLine };
			tracker.Begin(BarBottomDockMode::Floating, desktopLine - 100.0 * zoom,
				desktopLine - 60.0 * zoom, center, env);
			const auto capture = tracker.Update(center, desktopLine, env);
			Check(capture.captured && capture.dockLineScreenY == desktopLine,
				"drag capture consumes the normalized taskbar line from its presented environment");
		}
	}
	for (double zoom : { .5, 1.0, 3.0 })
	{
		const double finalCenter = ResolveBarBottomDockCenterScreenY(832.0, 80.0, 1.0, zoom);
		for (double direction : { -1.0, 1.0 })
		{
			const POINT directTranslation{ 11, 7 };
			const double presentedCenter = finalCenter + direction * 40.0 * zoom + directTranslation.y;
			const double grabOffset = 7.0 * zoom;
			const double pointer = presentedCenter + grabOffset + 4.0 * zoom;
			const double bottom = presentedCenter + 44.5 * zoom;
			const BarBottomDockEnvironment env{ taskbarMonitor, staleBottomWork, zoom, 0.0, 1.5, 832.0 };
			BarBottomDockDragTracker tracker;
			// 终点相距超过脱离阈值，实际已显示位置仍须支持零位移接管。
			tracker.Begin(BarBottomDockMode::BottomDocked, pointer, bottom,
				presentedCenter + grabOffset, env);
			const auto frozen = tracker.Update(pointer, bottom, env);
			Check(frozen.mode == BarBottomDockMode::BottomDocked && !frozen.detached
				&& !frozen.modeChanged && std::abs(frozen.elasticOffsetDip - 4.0) < .000001,
				"grabbing taskbar animation at its presented midpoint does not detach without pointer motion");
			const auto moved = tracker.Update(pointer + 2.0 * zoom, bottom + 2.0 * zoom, env);
			Check(!moved.detached && std::abs(moved.elasticOffsetDip - 6.0) < .000001,
				"mid-animation grab tracks actual pointer displacement rather than final dock distance");
			const BarBottomDockEnvironment changedEnv{ taskbarMonitor, staleBottomWork, zoom, 0.0, 1.5, 872.0 };
			const double currentPointer = pointer + 2.0 * zoom;
			// 新环境已经上屏，但自动移动仍让位于手势；只根据已显示基线重建抓取偏移。
			const double rebaseGrabOffset = currentPointer - (presentedCenter + 6.0 * zoom);
			tracker.RebaseDockGrip(presentedCenter + rebaseGrabOffset, bottom + 2.0 * zoom);
			const auto rebased = tracker.Update(currentPointer, bottom + 2.0 * zoom, changedEnv);
			Check(!rebased.detached && !rebased.modeChanged
				&& std::abs(rebased.elasticOffsetDip - 6.0) < .000001,
				"new taskbar environment during held drag keeps displayed base and elastic displacement");
		}
	}
	TestMainToolbarLayoutPolicy();
	TestFontTargetUsesResolvedGrip();
	TestHorizontalCapturePresentedSequence();
	TestFirstCapturePresentationAcrossNewSamples();
	TestOldFloatingFrameCannotAcknowledgeCapture();
	TestBottomDockPublicationWriterOwnership();
	TestInvalidatedFinalCandidateRetainsPresentationDemand();
	TestCaptureBottomUsesSuccessfulRecoveryPixels();
	const RECT monitor{ 100, 50, 2020, 1130 };
	Check(ResolveBarBottomDockLine(monitor, RECT{ 100, 50, 2020, 1082 }) == 1082.0,
		"bottom taskbar uses work-area bottom");
	Check(ResolveBarBottomDockLine(monitor, monitor) == 1130.0,
		"no or auto-hidden taskbar uses monitor bottom");
	Check(ResolveBarBottomDockLine(monitor, RECT{ 148, 50, 2020, 1130 }) == 1130.0,
		"side taskbar does not move dock line");
	Check(ResolveBarBottomDockLine(monitor, RECT{ 100, 98, 2020, 1130 }) == 1130.0,
		"top taskbar does not move dock line");
	Check(ResolveBarBottomDockLine(monitor, RECT{}) == 1130.0,
		"invalid work area falls back to monitor bottom");
	Check(ResolveBarBottomDockLine(
		monitor, RECT{ 99, 50, 2020, 1082 }) == 1130.0,
		"work area outside monitor left falls back");
	Check(ResolveBarBottomDockLine(
		monitor, RECT{ 100, 49, 2020, 1082 }) == 1130.0,
		"work area outside monitor top falls back");
		Check(ResolveBarBottomDockLine(
			monitor, RECT{ 100, 50, 2021, 1082 }) == 1130.0,
			"work area outside monitor right falls back");
		Check(ResolveBarBottomDockLine(
			monitor, RECT{ 100, 50, 2020, 1082 }, 5.0, 1.0) == 1125.0,
			"whiteboard inset uses monitor bottom minus five DIP");
		Check(ResolveBarBottomDockLine(
			monitor, RECT{ 100, 50, 2020, 1082 }, 5.0, 1.5) == 1122.0,
			"whiteboard inset converts DIP with monitor DPI only");
		Check(Near(ResolveBarBottomDockInsetPixels(5.0, 1.0), 5.0)
			&& Near(ResolveBarBottomDockInsetPixels(5.0, 1.5), 8.0),
			"five DIP inset matches page-bar physical margin");

	for (const double dpi : { 1.0, 1.5, 2.0 })
		for (const LONG taskbarHeight : { 24L, 96L })
			for (const double zoom : { 0.3, 0.9, 1.8 })
			{
				BarPptSceneState show;
				BarWorkspaceSceneState workspace;
				(void)show.Publish(1, true);
				(void)show.Take();
				Check(workspace.Update(false, show.active) == BarWorkspaceTransition::Enter
					&& workspace.Update(true, show.active) == BarWorkspaceTransition::Switch
					&& !show.Take()
					&& workspace.Update(false, show.active) == BarWorkspaceTransition::Switch,
					"whiteboard return keeps the live PPT dock scene without replaying a session edge");
				const RECT work{ monitor.left, monitor.top, monitor.right, monitor.bottom - taskbarHeight };
				const double line = ResolveBarBottomDockLine(monitor, work,
					ResolveBarWorkspaceBottomInsetDip(false, false, show.active, false), dpi, work.bottom);
				const double center = ResolveBarBottomDockCenterScreenY(line, 80, 1, zoom);
				Check(Near(ResolveBarVisibleBorderBottomScreen(center, 80, 1, zoom),
					monitor.bottom - std::round(5 * dpi)),
					"PPT main bar returns below the taskbar dock line at five screen DIP for every UI scale");
			}

	for (double zoom : { 1.0, 1.5, 1.875 })
	{
		const double center = ResolveBarBottomDockCenterScreenY(
			1082.0, 80.0, 1.0, zoom);
		Check(Near(ResolveBarVisibleBorderBottomScreen(
			center, 80.0, 1.0, zoom), 1082.0),
			"visible stroke bottom aligns exactly at every zoom");
	}
	Check(Near(ResolveBarBottomDockInteractionZoom(96, 1.0), 1.0)
		&& Near(ResolveBarBottomDockInteractionZoom(144, 1.0), 1.5)
		&& Near(ResolveBarBottomDockInteractionZoom(144, 1.25), 1.875),
		"pending DPI and config zoom are combined exactly once");
	Check(Near(ResolveBarBottomDockInteractionZoom(0, 0.0), 1.0),
		"invalid interaction zoom inputs use the stable fallback");
	const double oldRigidGripScreenY = 1000.0 + 15.0 * 1.0;
	const double rebasedElasticDip =
		ResolveBarBottomDockElasticOffsetForScreenGrip(
			oldRigidGripScreenY, 980.0, 1.5);
	Check(Near(980.0 + rebasedElasticDip * 1.5,
		oldRigidGripScreenY),
		"DPI and work-area changes preserve the absolute rigid drag grip");
	Check(Near(ResolveBarBottomDockElasticOffsetForScreenGrip(
		std::numeric_limits<double>::quiet_NaN(), 980.0, 1.5), 0.0)
		&& Near(ResolveBarBottomDockElasticOffsetForScreenGrip(
			1000.0, std::numeric_limits<double>::quiet_NaN(), 1.5),
			BarBottomDockVisualLimitDip)
		&& Near(ResolveBarBottomDockElasticOffsetForScreenGrip(
			std::numeric_limits<double>::quiet_NaN(),
			std::numeric_limits<double>::quiet_NaN(), 1.5), 0.0),
		"non-finite physical grip inputs use finite fallbacks");
	Check(ShouldAllowBarBottomDockClick(
		false, false, false, 4.0, 2.5, 1.0)
		&& !ShouldAllowBarBottomDockClick(
			false, true, false, 0.0, 0.0, 1.0)
		&& !ShouldAllowBarBottomDockClick(
			false, false, true, 0.0, 0.0, 1.0),
		"cancelled and mode-changing elastic gestures never trigger clicks");

	const double centeredMainX = ResolveBarBottomDockInitialMainCenterScreenX(
		RECT{ 0, 0, 1000, 600 }, -40.5, 359.5, 40.5, 1.0);
	Check(Near(centeredMainX, 340.5),
		"expanded body centers while main button remains on the left");
	Check(Near(ClampBarBottomDockMainCenterScreenX(
		-100.0, RECT{ 0, 0, 1000, 600 }, 40.5, 1.5), 60.75),
		"horizontal clamp only keeps main button visible");
	Check(Near(ClampBarBottomDockMainCenterScreenX(
		800.0, RECT{ 0, 0, 1000, 600 }, 40.0, 1.0), 800.0)
		&& Near(ClampBarBottomDockMainCenterScreenX(
			100.0, RECT{ 0, 0, 1000, 600 }, 40.0, 1.0), 100.0)
		&& Near(ClampBarBottomDockMainCenterScreenX(
			650.0, RECT{ 0, 0, 1000, 600 }, 40.0, 1.0), 650.0),
		"horizontal reversal remains exact and independent");
	for (double initialZoom : { 1.0, 1.5, 1.875 })
	{
		const RECT edgeMonitor{ -1200, -100, 800, 1000 };
		const double logicalGrabX = 17.0, logicalGrabY = -13.0;
		double zoom = initialZoom;
		double grabX = logicalGrabX * zoom, grabY = logicalGrabY * zoom;
		for (double targetZoom : { initialZoom, initialZoom, 2.0, 0.75, initialZoom })
		{
			// 呈现可能仍停在限位处；只用生产缩放策略保持原逻辑抓点。
			for (double edgePointerX : { -10000.0, 10000.0 })
			{
				const double clampedCenter = ClampBarBottomDockMainCenterScreenX(
					edgePointerX - grabX, edgeMonitor, 40.0, zoom);
				Check(std::abs(edgePointerX - clampedCenter - grabX) > 1000.0,
					"large edge excursion separates cursor from constrained visual grip");
				const double unchangedGrab = ScaleBarDragGrabOffsetForZoom(grabX, zoom, zoom);
				Check(unchangedGrab == grabX,
					"repeated display serial at same zoom cannot regrab constrained presentation");
			}
			grabX = ScaleBarDragGrabOffsetForZoom(grabX, zoom, targetZoom);
			grabY = ScaleBarDragGrabOffsetForZoom(grabY, zoom, targetZoom);
			zoom = targetZoom;
			Check(Near(grabX / zoom, logicalGrabX) && Near(grabY / zoom, logicalGrabY),
				"real presented zoom preserves both original logical grab coordinates");
			for (double center : { -800.0, -100.0, 500.0 })
			{
				const double returnedPointer = center + logicalGrabX * zoom;
				Check(Near(ClampBarBottomDockMainCenterScreenX(
					returnedPointer - grabX, edgeMonitor, 40.0, zoom), center),
					"return from large edge excursion restores original grabbed point after zoom");
			}
		}
	}
	Check(ResolveBarMainBarRightSide(500.0, 1000.0)
		&& ResolveBarMainBarRightSide(499.99, 1000.0)
		&& !ResolveBarMainBarRightSide(500.01, 1000.0),
		"main bar reverses only after crossing the horizontal center line");
	Check(!ResolveBarBottomDockPositionMainBarSide(
			BarBottomDockCenterMode::Centered, 100.0, 1000.0, false)
		&& ResolveBarBottomDockPositionMainBarSide(
			BarBottomDockCenterMode::Centered, 900.0, 1000.0, true)
		&& ResolveBarBottomDockPositionMainBarSide(
			BarBottomDockCenterMode::Free, 900.0, 0.0, true)
		&& !ResolveBarBottomDockPositionMainBarSide(
			BarBottomDockCenterMode::Free, 100.0,
			std::numeric_limits<double>::quiet_NaN(), false)
		&& ResolveBarBottomDockPositionMainBarSide(
			BarBottomDockCenterMode::Free, 900.0,
			std::numeric_limits<double>::infinity(), true)
		&& ResolveBarBottomDockPositionMainBarSide(
			BarBottomDockCenterMode::Free, 100.0, 1000.0, false)
		&& !ResolveBarBottomDockPositionMainBarSide(
			BarBottomDockCenterMode::Free, 900.0, 1000.0, true),
		"centered and invalid-width position updates preserve the current layout side");
	const BarBottomDockFeedbackGeometry dockMainButtonBounds{
		-40.0, 608.0, 40.0, 688.0 };
	const BarBottomDockFeedbackGeometry dockMainBarBounds{
		-40.0, 608.0, 320.0, 688.0 };
	const auto dockIndicator = ResolveBarBottomDockIndicatorGeometry(
		dockMainButtonBounds, dockMainBarBounds, 52.0, 14.0, 608.0);
	Check(Near(dockIndicator.leftDip, 106.0)
		&& Near(dockIndicator.topDip, 593.0)
		&& Near(dockIndicator.rightDip, 174.0)
		&& Near(dockIndicator.bottomDip, 623.0),
		"dock indicator uses equal text padding and centers on main bar top");
	const auto separatedDockIndicator = ResolveBarBottomDockIndicatorGeometry(
		dockMainButtonBounds, dockMainBarBounds, 52.0, 14.0, 608.0, 5.0);
	Check(Near(separatedDockIndicator.leftDip, 106.0)
		&& Near(separatedDockIndicator.topDip, 573.0)
		&& Near(separatedDockIndicator.bottomDip, 603.0),
		"compact dock indicator sits above the main bar with the attached-panel gap");
	const auto normalizedDockIndicator = ResolveBarBottomDockIndicatorGeometry(
		BarBottomDockFeedbackGeometry{
			std::numeric_limits<double>::quiet_NaN(), 30.0, -20.0, 10.0 },
		BarBottomDockFeedbackGeometry{ 40.0, 60.0, 10.0, 20.0 },
		52.0, 14.0, std::numeric_limits<double>::quiet_NaN());
	Check(Near(normalizedDockIndicator.leftDip, -24.0)
		&& Near(normalizedDockIndicator.topDip, 5.0)
		&& Near(normalizedDockIndicator.rightDip, 44.0)
		&& Near(normalizedDockIndicator.bottomDip, 35.0),
		"dock indicator normalizes non-finite and reversed visible bounds");
	for (double zoom : { 1.0, 1.5 })
	{
		const double centerPx = (dockIndicator.leftDip
			+ dockIndicator.rightDip) * zoom / 2.0;
		const double topPx = dockIndicator.topDip * zoom;
		const double widthPx = (dockIndicator.rightDip
			- dockIndicator.leftDip) * zoom;
		const double heightPx = (dockIndicator.bottomDip
			- dockIndicator.topDip) * zoom;
		Check(Near(centerPx, 140.0 * zoom)
			&& Near(topPx, 593.0 * zoom)
			&& Near(widthPx, 68.0 * zoom)
			&& Near(heightPx, 30.0 * zoom),
			"dock indicator center top width and height scale exactly once");
	}
	const auto actualWiderIndicator = ResolveBarBottomDockIndicatorGeometry(
		dockMainButtonBounds, dockMainBarBounds, 120.0, 14.0, 608.0);
	Check(Near(actualWiderIndicator.rightDip - actualWiderIndicator.leftDip,
		136.0), "dock indicator expands only for the current language text");
	const auto invalidMetricsIndicator = ResolveBarBottomDockIndicatorGeometry(
		dockMainButtonBounds, dockMainBarBounds,
		std::numeric_limits<double>::quiet_NaN(), -1.0, 608.0);
	const auto tallTextIndicator = ResolveBarBottomDockIndicatorGeometry(
		dockMainButtonBounds, dockMainBarBounds, 52.0, 42.0, 608.0);
	Check(Near(invalidMetricsIndicator.rightDip
		- invalidMetricsIndicator.leftDip, 30.0)
		&& Near(tallTextIndicator.rightDip - tallTextIndicator.leftDip, 52.0),
		"dock indicator clamps invalid metrics and never uses negative padding");
	const auto scaledIndicator = ResolveBarBottomDockIndicatorScaledGeometry(
		dockIndicator, 1.1);
	const auto hiddenIndicator = ResolveBarBottomDockIndicatorScaledGeometry(
		dockIndicator, std::numeric_limits<double>::quiet_NaN());
	Check(Near(scaledIndicator.leftDip, 102.6)
		&& Near(scaledIndicator.topDip, 591.5)
		&& Near(scaledIndicator.rightDip, 177.4)
		&& Near(scaledIndicator.bottomDip, 624.5)
		&& Near(hiddenIndicator.leftDip, 140.0)
		&& Near(hiddenIndicator.topDip, 608.0)
		&& Near(hiddenIndicator.rightDip, 140.0)
		&& Near(hiddenIndicator.bottomDip, 608.0),
		"dock indicator scales equally around its center and hides at zero");
	const RECT indicatorVisualEnvelope =
		ResolveBarBottomDockIndicatorVisualEnvelope(
			dockIndicator, 1.1, 1.0, 6.0, 1.5, 3);
	const RECT indicatorBackPeakEnvelope =
		ResolveBarBottomDockIndicatorVisualEnvelope(
			dockIndicator, 1.2, 1.0, 6.0, 1.5, 3);
	Check(RectEquals(indicatorVisualEnvelope, RECT{ 139, 873, 281, 951 })
		&& RectEquals(indicatorBackPeakEnvelope,
			RECT{ 134, 871, 286, 953 })
		&& indicatorBackPeakEnvelope.top < indicatorVisualEnvelope.top,
		"indicator envelope covers Back overshoot stroke Gaussian and AA top edge");
	Check(RectEquals(ResolveBarBottomDockIndicatorVisualEnvelope(
		dockIndicator, std::numeric_limits<double>::quiet_NaN(),
		1.0, 6.0, 1.5, 3), RECT{}),
		"invalid indicator scale produces no visual envelope");
	const auto pulledVerticalMapping = ResolveBarBottomDockVerticalMapping(
		608.0, 688.0, -20.0);
	const auto pulledDockIndicator = ResolveBarBottomDockIndicatorGeometry(
		dockMainButtonBounds, dockMainBarBounds, 52.0, 14.0,
		pulledVerticalMapping.MapY(dockMainBarBounds.topDip));
	const RECT pulledIndicatorEnvelope =
		ResolveBarBottomDockIndicatorVisualEnvelope(
			pulledDockIndicator, 1.0, 1.0, 6.0, 1.0, 3);
	const RECT stableIndicatorEnvelope =
		ResolveBarBottomDockIndicatorVisualEnvelope(
			dockIndicator, 1.0, 1.0, 6.0, 1.0, 3);
	DirtyRegionTracker indicatorDirtyTracker;
	constexpr std::uint64_t indicatorDirtyKey = 1;
	const RECT indicatorWindow{ 0, 0, 1920, 1080 };
	indicatorDirtyTracker.BeginFrame(indicatorWindow);
	indicatorDirtyTracker.Observe(indicatorDirtyKey, stableIndicatorEnvelope);
	indicatorDirtyTracker.CommitPresented();
	indicatorDirtyTracker.BeginFrame(indicatorWindow);
	indicatorDirtyTracker.MarkChanged(indicatorDirtyKey);
	indicatorDirtyTracker.Observe(indicatorDirtyKey, pulledIndicatorEnvelope);
	const RECT pulledIndicatorDamage =
		indicatorDirtyTracker.ResolveDamage(false);
	Check(pulledIndicatorEnvelope.top < stableIndicatorEnvelope.top
		&& pulledIndicatorDamage.top <= pulledIndicatorEnvelope.top
		&& pulledIndicatorDamage.bottom >= stableIndicatorEnvelope.bottom,
		"vertical dock jelly damages old and new indicator light envelopes");
	Check(IsBarBottomDockIndicatorHit(true, RECT{ 106, 593, 174, 623 }, 106, 593)
		&& !IsBarBottomDockIndicatorHit(
			true, RECT{ 106, 593, 174, 623 }, 174, 610)
		&& !IsBarBottomDockIndicatorHit(
			false, RECT{ 106, 593, 174, 623 }, 120, 610),
		"indicator hit test follows visible half-open presented bounds");
	Check(ResolveBarBottomDockIndicatorTarget(
		BarBottomDockMode::BottomDocked, true, true)
		&& !ResolveBarBottomDockIndicatorTarget(
			BarBottomDockMode::BottomDocked, false, true)
		&& !ResolveBarBottomDockIndicatorTarget(
			BarBottomDockMode::Floating, true, true)
		&& !ResolveBarBottomDockIndicatorTarget(
			BarBottomDockMode::BottomDocked, true, false)
		&& !ResolveBarBottomDockIndicatorTarget(
			BarBottomDockMode::BottomDocked, true, true, false),
		"dock indicator additionally requires a gesture eligibility latch");
	const auto floatingEntry =
		ResolveBarBottomDockIndicatorGestureEligibility(
			false, true, false, true, true);
	const auto centeredOriginDetach =
		ResolveBarBottomDockIndicatorGestureEligibility(
			false, false, true, true, true);
	const auto sameGestureRecapture =
		ResolveBarBottomDockIndicatorGestureEligibility(
			centeredOriginDetach.gestureActive, false, true, true, true);
	const auto sameGestureUnchanged =
		ResolveBarBottomDockIndicatorGestureEligibility(
			sameGestureRecapture.gestureActive, false, false, true, true);
	const auto leftBottomDock =
		ResolveBarBottomDockIndicatorGestureEligibility(
			sameGestureRecapture.gestureActive, false, false, false, true);
	const auto foldedGesture =
		ResolveBarBottomDockIndicatorGestureEligibility(
			true, false, false, true, false);
	const auto unchangedBottomGesture =
		ResolveBarBottomDockIndicatorGestureEligibility(
			false, false, false, true, true);
	Check(floatingEntry.gestureActive && floatingEntry.eligible
		&& centeredOriginDetach.gestureActive && centeredOriginDetach.eligible
		&& sameGestureRecapture.gestureActive && sameGestureRecapture.eligible
		&& sameGestureUnchanged.gestureActive && sameGestureUnchanged.eligible
		&& !leftBottomDock.gestureActive && !leftBottomDock.eligible
		&& !foldedGesture.gestureActive && !foldedGesture.eligible
		&& !unchangedBottomGesture.gestureActive
		&& !unchangedBottomGesture.eligible,
		"indicator latches on bottom entry or either center-mode transition only");
	Check(ResolveBarBottomDockFeedbackAction(false, true)
		== BarBottomDockFeedbackAction::FadeIn
		&& ResolveBarBottomDockFeedbackAction(true, false)
			== BarBottomDockFeedbackAction::FadeOut
		&& ResolveBarBottomDockFeedbackAction(true, true)
			== BarBottomDockFeedbackAction::None,
		"feedback animations reverse from their current visibility target");
	Check(ResolveBarBottomDockIndicatorContentAction(48.0, 96.0, false)
		== BarBottomDockIndicatorContentAction::ExpandFrame
		&& ResolveBarBottomDockIndicatorContentAction(96.0, 48.0, false)
			== BarBottomDockIndicatorContentAction::SwapText
		&& ResolveBarBottomDockIndicatorContentAction(96.0, 48.0, true)
			== BarBottomDockIndicatorContentAction::ShrinkFrame
		&& ResolveBarBottomDockIndicatorContentAction(48.0, 48.0, true)
			== BarBottomDockIndicatorContentAction::None,
		"indicator expands before swapping wider text and shrinks only after swap");

	BarBottomDockEnvironment environment{
		RECT{ 0, 0, 1920, 1080 }, RECT{ 0, 0, 1920, 1032 }, 1.5 };
	BarBottomDockDragTracker tracker;
	tracker.Begin(BarBottomDockMode::Floating,
		951.0, 1002.0, 981.0, environment);
	auto capturedAbove = tracker.Update(966.0, 1017.0, environment);
	Check(capturedAbove.captured
		&& capturedAbove.mode == BarBottomDockMode::BottomDocked
		&& capturedAbove.phase == BarBottomDockPhase::Capturing
		&& Near(capturedAbove.elasticOffsetDip, -10.0),
		"approach from above captures with stretch offset");
	auto draggingAfterCapture = tracker.Update(966.0, 1017.0, environment);
	Check(draggingAfterCapture.phase == BarBottomDockPhase::Dragging,
		"capturing advances to dragging on the next sample");
	auto exactDetachThreshold = tracker.Update(
		capturedAbove.stableGripScreenY + 30.0, 1047.0, environment);
	Check(!exactDetachThreshold.detached
		&& exactDetachThreshold.mode == BarBottomDockMode::BottomDocked,
		"exact twenty DIP remains docked");
	auto detached = tracker.Update(
		capturedAbove.stableGripScreenY + 30.01, 1047.01, environment);
	Check(detached.detached
		&& detached.mode == BarBottomDockMode::Floating
		&& detached.phase == BarBottomDockPhase::Detaching,
		"more than twenty DIP detaches");
	BarBottomDockDragTracker zoomRebasedTracker;
	zoomRebasedTracker.Begin(BarBottomDockMode::BottomDocked,
		1000.0, 1032.0, 1000.0,
		BarBottomDockEnvironment{ environment.monitorBounds,
			environment.workArea, 1.0 });
	zoomRebasedTracker.RebaseDockGrip(1000.0, 1032.0);
	auto zoomExactThreshold = zoomRebasedTracker.Update(
		1030.0, 1062.0, environment);
	Check(!zoomExactThreshold.detached
		&& zoomExactThreshold.mode == BarBottomDockMode::BottomDocked,
		"zoom rebase keeps the exact twenty DIP detach boundary");

	BarBottomDockDragTracker exactCaptureTracker;
	exactCaptureTracker.Begin(BarBottomDockMode::Floating,
		900.0, 1001.0, 981.0, environment);
	auto exactCapture = exactCaptureTracker.Update(901.0, 1002.0, environment);
	Check(exactCapture.captured
		&& Near(exactCapture.elasticOffsetDip, -20.0),
		"exact twenty DIP captures and zoom is applied once");
	BarBottomDockDragTracker outsideCaptureTracker;
	outsideCaptureTracker.Begin(BarBottomDockMode::Floating,
		900.0, 1000.0, 981.0, environment);
	auto outsideCapture = outsideCaptureTracker.Update(
		900.99, 1000.99, environment);
	Check(!outsideCapture.captured
		&& outsideCapture.mode == BarBottomDockMode::Floating,
		"outside the capture band remains floating");

	tracker.Begin(BarBottomDockMode::Floating,
		1042.0, 1062.0, 1012.0, environment);
	auto capturedBelow = tracker.Update(1032.0, 1052.0, environment);
	Check(capturedBelow.captured && capturedBelow.elasticOffsetDip > 0.0,
		"approach from below captures with compression offset");

	tracker.Begin(BarBottomDockMode::Floating,
		950.0, 980.0, 1000.0, environment);
	auto fastCross = tracker.Update(1035.0, 1065.0, environment);
	Check(fastCross.captured && fastCross.detached
		&& fastCross.mode == BarBottomDockMode::Floating
		&& fastCross.phase == BarBottomDockPhase::Detaching
		&& Near(fastCross.elasticOffsetDip, BarBottomDockThresholdDip),
		"fast segment consumes capture and detach without a docked stall");
	auto fastCrossRecovery = tracker.Update(1036.0, 1066.0, environment);
	Check(fastCrossRecovery.phase == BarBottomDockPhase::Recovering
		&& !fastCrossRecovery.modeChanged,
		"detaching advances to recovering on the next absolute sample");
	tracker.Begin(BarBottomDockMode::Floating,
		1080.0, 1080.0, 1000.0, environment);
	auto fastReverseCross = tracker.Update(950.0, 950.0, environment);
	Check(fastReverseCross.captured && fastReverseCross.detached
		&& fastReverseCross.mode == BarBottomDockMode::Floating
		&& Near(fastReverseCross.elasticOffsetDip,
			-BarBottomDockThresholdDip),
		"fast reverse segment consumes both thresholds symmetrically");

	BarBottomDockCenterDragTracker centerTracker;
	centerTracker.Begin(BarBottomDockCenterMode::Free, 880.0,
		true, true, environment);
	auto exactCenterCapture = centerTracker.Update(1020.0,
		true, true, environment);
	Check(exactCenterCapture.captured
		&& exactCenterCapture.mode == BarBottomDockCenterMode::Centered
		&& Near(exactCenterCapture.constrainedCenterScreenX, 960.0)
		&& Near(exactCenterCapture.elasticOffsetDip, 40.0),
		"horizontal center capture includes the exact forty DIP boundary");
	auto exactCenterDetach = centerTracker.Update(1020.0,
		true, true, environment);
	Check(!exactCenterDetach.detached
		&& exactCenterDetach.mode == BarBottomDockCenterMode::Centered,
		"horizontal center remains captured at the inclusive boundary");
	auto outsideCenterDetach = centerTracker.Update(1020.01,
		true, true, environment);
	Check(outsideCenterDetach.detached
		&& outsideCenterDetach.mode == BarBottomDockCenterMode::Free,
		"horizontal center detaches strictly outside forty DIP");
	centerTracker.Begin(BarBottomDockCenterMode::Free, 880.0,
		true, true, environment);
	const auto stableCapture = centerTracker.Update(950.0,
		true, true, environment);
	const auto repeatedInside = centerTracker.Update(950.0,
		true, true, environment);
	const auto pushedInside = centerTracker.Update(970.0,
		true, true, environment);
	const auto stableDetach = centerTracker.Update(1021.0,
		true, true, environment);
	const auto stableRecapture = centerTracker.Update(1019.0,
		true, true, environment);
	Check(stableCapture.mode == BarBottomDockCenterMode::Centered
		&& repeatedInside.mode == BarBottomDockCenterMode::Centered
		&& !repeatedInside.modeChanged
		&& pushedInside.mode == BarBottomDockCenterMode::Centered
		&& stableDetach.mode == BarBottomDockCenterMode::Free
		&& stableRecapture.mode == BarBottomDockCenterMode::Centered,
		"raw pointer samples do not oscillate after a presented barrier");
	BarBottomDockCenterDragTracker foldedCenterTracker;
	foldedCenterTracker.Begin(BarBottomDockCenterMode::Free, 960.0,
		true, false, environment);
	const auto foldedCenter = foldedCenterTracker.Update(960.0,
		true, false, environment);
	Check(foldedCenter.mode == BarBottomDockCenterMode::Free
		&& !foldedCenter.captured
		&& !ShouldCaptureBarBottomDockCenter(
			true, false, 960.0, environment.monitorBounds, environment.zoom),
		"folded main bar cannot enter centered mode");
	Check(ShouldCaptureBarBottomDockCenter(
		true, true, 900.0, environment.monitorBounds, environment.zoom)
		&& ShouldCaptureBarBottomDockCenter(
			true, true, 960.0, environment.monitorBounds, environment.zoom)
		&& ShouldCaptureBarBottomDockCenter(
		true, true, 1020.0, environment.monitorBounds, environment.zoom)
		&& !ShouldCaptureBarBottomDockCenter(
			true, true, 899.99, environment.monitorBounds, environment.zoom)
		&& !ShouldCaptureBarBottomDockCenter(
			true, true, 1020.01, environment.monitorBounds, environment.zoom)
		&& !ShouldCaptureBarBottomDockCenter(
			false, true, 960.0, environment.monitorBounds, environment.zoom),
		"horizontal capture uses the forty DIP monitor-center band and dock gate");

	const auto stretched = ResolveBarBottomDockVerticalMapping(0.0, 80.0, -20.0);
	Check(Near(stretched.visualTopDip, -20.0) && Near(stretched.scaleY, 1.25)
		&& Near(stretched.rigidGripYDip, 20.0)
		&& Near(stretched.MapY(40.0), 30.0)
		&& Near(stretched.UnmapY(30.0), 40.0),
		"upward grip stretches body while rigid grip follows full delta");
	const auto compressed = ResolveBarBottomDockVerticalMapping(0.0, 80.0, 20.0);
	Check(Near(compressed.visualTopDip, 20.0) && Near(compressed.scaleY, 0.75)
		&& Near(compressed.rigidOverlayTranslationYDip, 20.0),
		"downward grip compresses body and translates rigid overlays");
	const auto captureAboveStart = ResolveBarBottomDockVerticalMapping(
		0.0, 80.0, -12.0, -12.0);
	const auto captureAboveProgress = ResolveBarBottomDockVerticalMapping(
		0.0, 80.0, -12.0, -6.0);
	Check(Near(captureAboveStart.visualTopDip, -12.0)
		&& Near(captureAboveStart.visualBottomDip, 68.0)
		&& Near(captureAboveStart.scaleY, 1.0)
		&& Near(captureAboveProgress.visualTopDip, -12.0)
		&& Near(captureAboveProgress.visualBottomDip, 74.0),
		"capture from above keeps the first frame continuous then animates the bottom edge");
	const auto captureBelowStart = ResolveBarBottomDockVerticalMapping(
		0.0, 80.0, 12.0, 12.0);
	const auto captureBelowProgress = ResolveBarBottomDockVerticalMapping(
		0.0, 80.0, 12.0, 6.0);
	Check(Near(captureBelowStart.visualTopDip, 12.0)
		&& Near(captureBelowStart.visualBottomDip, 92.0)
		&& Near(captureBelowStart.scaleY, 1.0)
		&& Near(captureBelowProgress.visualTopDip, 12.0)
		&& Near(captureBelowProgress.visualBottomDip, 86.0),
		"capture from below keeps the first frame continuous then compresses toward dock");
	const auto detachedDown = ResolveBarBottomDockRecoveringVerticalMapping(
		20.0, 100.0, 20.0);
	Check(Near(detachedDown.visualTopDip, 20.0)
		&& Near(detachedDown.visualBottomDip, 80.0)
		&& Near(detachedDown.scaleY, 0.75)
		&& Near(detachedDown.rigidOverlayTranslationYDip, 0.0),
		"downward detach preserves the compressed frame while the window moves");
	const auto detachedUp = ResolveBarBottomDockRecoveringVerticalMapping(
		-20.0, 60.0, -20.0);
	Check(Near(detachedUp.visualTopDip, -20.0)
		&& Near(detachedUp.visualBottomDip, 80.0)
		&& Near(detachedUp.scaleY, 1.25),
		"upward detach preserves the stretched frame while the window moves");
	const auto rightExpandedStretch = ResolveBarBottomDockHorizontalMapping(
		180.0, 500.0, true, -20.0);
	const auto rightExpandedCompress = ResolveBarBottomDockHorizontalMapping(
		180.0, 500.0, true, 20.0);
	const auto leftExpandedStretch = ResolveBarBottomDockHorizontalMapping(
		100.0, 420.0, false, 20.0);
	Check(Near(rightExpandedStretch.visualLeftDip, 160.0)
		&& Near(rightExpandedStretch.visualRightDip, 500.0)
		&& Near(rightExpandedCompress.visualLeftDip, 200.0)
		&& Near(rightExpandedCompress.visualRightDip, 500.0)
		&& Near(leftExpandedStretch.visualLeftDip, 100.0)
		&& Near(leftExpandedStretch.visualRightDip, 440.0)
		&& Near(rightExpandedStretch.rigidGripTranslationXDip, -20.0),
		"horizontal jelly moves the near edge with the rigid grip and fixes the far edge");
	Check(ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			false, false, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			false, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			false, false, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Free,
			BarBottomDockPhase::Stable, false, true,
			false, false, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Capturing, false, true,
			false, false, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, true, true,
			false, false, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, false,
			false, false, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			true, false, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			false, true, false, false)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			false, false, true, false),
		"only a stable idle centered bottom dock derives the root position");
	Check(ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			false, false, true, true)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			false, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			false, false, true, true)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Free,
			BarBottomDockPhase::Stable, false, true,
			false, false, true, true)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Capturing, false, true,
			false, false, true, true)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, true, true,
			false, false, true, true)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, false,
			false, false, true, true)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			true, false, true, true)
		&& !ShouldDeriveBarBottomDockCenteredRoot(
			true, BarBottomDockCenterMode::Centered,
			BarBottomDockPhase::Stable, false, true,
			false, true, true, true),
		"workspace placement derives only X under the same full centered ownership gate");
	const auto centeredRight = ResolveBarBottomDockCenteredRootPlacement(
		960.0, 80.0, 250.0, 400.0);
	const auto centeredLeft = ResolveBarBottomDockCenteredRootPlacement(
		960.0, 80.0, -250.0, 400.0);
	const auto centeredStroke = ResolveBarBottomDockCenteredRootPlacement(
		960.0, 82.0, 251.0, 402.0);
	const auto invalidCenteredRoot = ResolveBarBottomDockCenteredRootPlacement(
		960.0, 0.0, 250.0, 400.0);
	const auto centeredRootRange = ResolveBarBottomDockCenteredRootRange(
		960.0, 82.0, 82.0, 150.0, 251.0, 202.0, 402.0);
	const auto invalidCenteredRootRange = ResolveBarBottomDockCenteredRootRange(
		960.0, 82.0, 82.0, 251.0, 150.0, 202.0, 402.0);
	Check(centeredRight.valid && Near(centeredRight.mainCenterDip, 755.0)
		&& Near(centeredRight.bodyLeftDip, 715.0)
		&& Near(centeredRight.bodyRightDip, 1205.0)
		&& Near((centeredRight.bodyLeftDip + centeredRight.bodyRightDip)
			/ 2.0, 960.0)
		&& centeredLeft.valid && Near(centeredLeft.mainCenterDip, 1165.0)
		&& Near(centeredLeft.bodyLeftDip, 715.0)
		&& Near(centeredLeft.bodyRightDip, 1205.0),
		"centered root preserves the visible union center on either side");
	Check(centeredStroke.valid
		&& Near(centeredStroke.mainCenterDip, 754.5)
		&& Near((centeredStroke.bodyLeftDip + centeredStroke.bodyRightDip)
			/ 2.0, 960.0)
		&& !invalidCenteredRoot.valid,
		"centered root includes visible strokes and rejects invalid geometry");
	Check(centeredRootRange.valid
		&& Near(centeredRootRange.minimumDip, 754.5)
		&& Near(centeredRootRange.maximumDip, 860.0)
		&& centeredStroke.mainCenterDip >= centeredRootRange.minimumDip
		&& centeredStroke.mainCenterDip <= centeredRootRange.maximumDip
		&& !invalidCenteredRootRange.valid,
		"centered root range conservatively reserves the full animated parent travel");
	{
		// 同相展开（实机：主栏 564→789 DIP，向右展开）：根节点反向移动，主栏中心不动。
		// 独立区间相加会让主栏中心横跨约 225 DIP，同姿态求值应为单点。
		const BarBottomDockCenteredPoseTrack button{ 82.0, 82.0 };
		const BarBottomDockCenteredPoseTrack offset{ 41.0 + 282.0 + 10.0, 41.0 + 394.5 + 10.0 };
		const BarBottomDockCenteredPoseTrack width{ 564.0, 789.0 };
		const auto pose = ResolveBarBottomDockCenteredPoseRange(960.0, button, offset, width, width, 0.0, 1.0);
		const auto independent = ResolveBarBottomDockCenteredRootRange(960.0, 82.0, 82.0,
			offset.start, offset.target, width.start, width.target);
		Check(pose.valid && Near(pose.rootMinimumDip, 560.5) && Near(pose.rootMaximumDip, 673.0)
			&& Near(pose.barCenterMinimumDip, 1006.0) && Near(pose.barCenterMaximumDip, 1006.0)
			&& Near(pose.barLeftMinimumDip, 611.5) && Near(pose.barLeftMaximumDip, 724.0)
			&& independent.valid
			&& (independent.maximumDip + offset.target) - (independent.minimumDip + offset.start) > 200.0,
			"centered same-phase pose range keeps the bar center fixed instead of adding correlated extrema");
		// 偏移穿过主按钮两侧（左右缘 min/max 切换）且带过冲：区间极值必须等于逐点采样极值。
		const BarBottomDockCenteredPoseTrack crossing{ 300.0, -300.0 };
		const BarBottomDockCenteredPoseTrack fixedWidth{ 400.0, 400.0 };
		const auto kinked = ResolveBarBottomDockCenteredPoseRange(960.0, button, crossing, fixedWidth, fixedWidth, -0.1, 1.1);
		double rootMin = 1e9, rootMax = -1e9, centerMin = 1e9, centerMax = -1e9, leftMin = 1e9, leftMax = -1e9;
		for (int index = 0; index <= 1200; ++index)
		{
			const double f = -0.1 + 1.2 * index / 1200.0;
			const auto at = ResolveBarBottomDockCenteredRootPlacement(960.0, 82.0, crossing.At(f), 400.0);
			const double center = at.mainCenterDip + crossing.At(f);
			rootMin = (std::min)(rootMin, at.mainCenterDip); rootMax = (std::max)(rootMax, at.mainCenterDip);
			centerMin = (std::min)(centerMin, center); centerMax = (std::max)(centerMax, center);
			leftMin = (std::min)(leftMin, center - 200.0); leftMax = (std::max)(leftMax, center - 200.0);
		}
		Check(kinked.valid && Near(kinked.rootMinimumDip, rootMin) && Near(kinked.rootMaximumDip, rootMax)
			&& Near(kinked.barCenterMinimumDip, centerMin) && Near(kinked.barCenterMaximumDip, centerMax)
			&& Near(kinked.barLeftMinimumDip, leftMin) && Near(kinked.barLeftMaximumDip, leftMax)
			&& !ResolveBarBottomDockCenteredPoseRange(960.0, button, crossing, fixedWidth, fixedWidth, 1.0, 0.0).valid,
			"centered pose range includes min/max switch points and rejects an inverted progress range");
	}
	bool continuousWorkspaceGeometry = ShouldDeriveBarBottomDockCenteredRoot(
		true, BarBottomDockCenterMode::Centered, BarBottomDockPhase::Stable,
		false, true, false, false, true, true);
	for (int index = 0; index <= 32; ++index)
	{
		const double stroke = static_cast<double>(index % 3);
		const double buttonWidth = 80.0 + stroke;
		const double barWidth = 120.0 + static_cast<double>(index) * 12.5;
		const double offset = 50.0 + barWidth / 2.0;
		const double monitorCenter = index % 2 ? 960.0 : -960.0;
		const auto right = ResolveBarBottomDockCenteredRootPlacement(
			monitorCenter, buttonWidth, offset, barWidth);
		const auto left = ResolveBarBottomDockCenteredRootPlacement(
			monitorCenter, buttonWidth, -offset, barWidth);
		const auto range = ResolveBarBottomDockCenteredRootRange(
			monitorCenter, buttonWidth, buttonWidth, -offset, offset,
			barWidth, barWidth);
		continuousWorkspaceGeometry &= right.valid && left.valid && range.valid
			&& Near((right.bodyLeftDip + right.bodyRightDip) / 2.0, monitorCenter)
			&& Near((left.bodyLeftDip + left.bodyRightDip) / 2.0, monitorCenter)
			&& right.mainCenterDip >= range.minimumDip
			&& right.mainCenterDip <= range.maximumDip
			&& left.mainCenterDip >= range.minimumDip
			&& left.mainCenterDip <= range.maximumDip;
	}
	Check(continuousWorkspaceGeometry
		&& !ResolveBarBottomDockCenteredRootPlacement(960.0, 80.0,
			std::numeric_limits<double>::infinity(), 400.0).valid
		&& !ResolveBarBottomDockCenteredRootRange(960.0, 80.0, 80.0,
			250.0, 250.0, -1.0, 400.0).valid,
		"shared workspace gate keeps actual root and viewport range centered over continuous widths");
	Check(ResolveBarBottomDockInitialMainBarSide(false, false)
		&& ResolveBarBottomDockInitialMainBarSide(false, true)
		&& !ResolveBarBottomDockInitialMainBarSide(true, false)
		&& ResolveBarBottomDockInitialMainBarSide(true, true),
		"desktop initial placement opens right while whiteboard preserves its side");
	const auto horizontalCaptureStart = ResolveBarBottomDockHorizontalMapping(
		180.0, 500.0, true, -20.0, -20.0);
	const double detachedFarOffset = ResolveBarBottomDockRebasedFarEdgeOffsetDip(
		rightExpandedCompress.visualRightDip, 0.0, 20.0, 500.0, 1.0);
	const auto horizontalDetachStart =
		ResolveBarBottomDockRecoveringHorizontalMapping(
			180.0, 500.0, true, detachedFarOffset);
	Check(Near(horizontalCaptureStart.visualLeftDip, 160.0)
		&& Near(horizontalCaptureStart.visualRightDip, 480.0)
		&& Near(horizontalCaptureStart.rigidGripTranslationXDip, -20.0)
		&& Near(horizontalDetachStart.visualLeftDip + 20.0,
			rightExpandedCompress.visualLeftDip)
		&& Near(horizontalDetachStart.visualRightDip + 20.0,
			rightExpandedCompress.visualRightDip),
		"horizontal capture and detach preserve the previous screen-space pixels");

	const RECT logicalBody{ 10, 0, 110, 80 };
	Check(RectEquals(TransformBarBottomDockBodyRect(
		logicalBody, compressed, 1.5), RECT{ 10, 30, 110, 90 }),
		"body dirty bounds use the same endpoint mapping as drawing");
	Check(RectEquals(TransformBarBottomDockBodyRect(
		RECT{ 15, 0, 165, 120 },
		ResolveBarBottomDockHorizontalMapping(10.0, 110.0, true, 20.0),
		compressed, 1.5), RECT{ 45, 30, 165, 120 }),
		"two-axis dirty bounds use the same composed mapping as drawing");
	Check(RectEquals(TransformBarBottomDockGripRect(
		logicalBody,
		ResolveBarBottomDockHorizontalMapping(10.0, 110.0, true, 20.0),
		compressed, 1.5), RECT{ 40, 30, 140, 90 }),
		"main grip keeps its horizontal size while composing vertical jelly");
	Check(RectEquals(TransformBarBottomDockGripRect(
		RECT{}, ResolveBarBottomDockHorizontalMapping(10.0, 110.0, true, 0.25),
		ResolveBarBottomDockVerticalMapping(0.0, 80.0, 0.25), 2.0), RECT{}),
		"empty grip bounds stay empty under fractional two-axis mapping");
	Check(Near(UnmapBarBottomDockGripPixelX(
		90.0, ResolveBarBottomDockHorizontalMapping(
			10.0, 110.0, true, 20.0), 1.5), 60.0),
		"main grip hit testing removes only the rigid horizontal translation");
	Check(RectEquals(TranslateBarBottomDockRigidRect(
		logicalBody, 20.0, 1.5), RECT{ 10, 30, 110, 110 }),
		"rigid panel dirty bounds only translate");
	Check(RectEquals(TranslateBarBottomDockRigidRect(
		logicalBody, -20.0, 20.0, 1.5), RECT{ -20, 30, 80, 110 }),
		"rigid panel dirty bounds compose horizontal and vertical translation");
	Check(RectEquals(ResolveBarBottomDockVisualEnvelope(
		RECT{ 10, 20, 110, 120 }, 1.5), RECT{ -26, -16, 146, 156 }),
		"elastic capacity reserves the full two-axis twenty-four DIP envelope once");
	Check(RectEquals(ResolveBarBottomDockCapacityEnvelope(
		RECT{ 10, 50, 110, 150 }, 1.5),
		RECT{ -26, 14, 146, 186 }),
		"capacity envelope is derived from the untransformed baseline");
	Check(ShouldKeepBarBottomDockedAfterBlockedDownwardRelease(
		true, 1040.0, 1039.25, 1039.0)
		&& !ShouldKeepBarBottomDockedAfterBlockedDownwardRelease(
			true, 1040.0, 1039.25, 1000.0)
		&& !ShouldKeepBarBottomDockedAfterBlockedDownwardRelease(
			false, 1040.0, 1039.25, 1039.0),
		"downward release re-docks only when the visible constraint blocks it");
	const POINT latestTranslation{ 30, 40 };
	const POINT presentedTranslation{ 17, 23 };
	const POINT currentFrameTranslation = ResolveBarBottomDockFrameTranslation(
		4, 4, 4, latestTranslation, presentedTranslation);
	Check(currentFrameTranslation.x == 30 && currentFrameTranslation.y == 40,
		"current transition frame may consume the latest drag translation");
	const POINT staleFrameTranslation = ResolveBarBottomDockFrameTranslation(
		4, 6, 6, latestTranslation, presentedTranslation);
	const POINT publishingFrameTranslation = ResolveBarBottomDockFrameTranslation(
		4, 5, 5, latestTranslation, presentedTranslation);
	Check(staleFrameTranslation.x == 17 && staleFrameTranslation.y == 23
		&& publishingFrameTranslation.x == 17
		&& publishingFrameTranslation.y == 23,
		"stale or in-flight transition frames retain the actual HWND translation");
	Check(ShouldDeferBarBottomDockReleaseHandoff(false, true, true)
		&& !ShouldDeferBarBottomDockReleaseHandoff(true, true, true)
		&& !ShouldDeferBarBottomDockReleaseHandoff(false, false, true)
		&& !ShouldDeferBarBottomDockReleaseHandoff(false, true, false),
		"release waits only while pending direct translation still owns the window");
	const double mappedHorizontalSample = MapBarBottomDockBodyPixelX(
		315.0, rightExpandedStretch, 1.5);
	const double mappedSample = MapBarBottomDockBodyPixelY(
		67.5, stretched, 1.5);
	Check(Near(UnmapBarBottomDockBodyPixelX(
			mappedHorizontalSample, rightExpandedStretch, 1.5), 315.0)
		&& Near(UnmapBarBottomDockBodyPixelY(
			mappedSample, stretched, 1.5), 67.5),
		"body hit testing inverts both non-identity drawing axes");
	const BarBottomDockHorizontalMapping hitHorizontal{
		10.0, 110.0, 30.0, 90.0, 0.6, 12.0, -8.0 };
	const BarBottomDockVerticalMapping hitVertical{
		20.0, 100.0, 35.0, 95.0, 0.75, 0.0, 6.0 };
	const auto rigidHit = ResolveBarBottomDockRigidHitTestPoint(
		180.0, 150.0, hitHorizontal, hitVertical, 1.5);
	const auto bodyHit = ResolveBarBottomDockBodyHitTestPointFromRigid(
		rigidHit.logicalX, rigidHit.logicalY,
		hitHorizontal, hitVertical, 1.5);
	const auto gripHit = ResolveBarBottomDockGripHitTestPointFromRigid(
		rigidHit.logicalX, rigidHit.logicalY,
		hitHorizontal, hitVertical, 1.5);
	Check(Near(rigidHit.logicalX, 192.0)
		&& Near(rigidHit.logicalY, 141.0)
		&& Near(bodyHit.visualX, 180.0)
		&& Near(bodyHit.visualY, 150.0)
		&& Near(bodyHit.logicalX,
			UnmapBarBottomDockBodyPixelX(180.0, hitHorizontal, 1.5))
		&& Near(bodyHit.logicalY,
			UnmapBarBottomDockBodyPixelY(150.0, hitVertical, 1.5))
		&& Near(gripHit.logicalX,
			UnmapBarBottomDockGripPixelX(180.0, hitHorizontal, 1.5))
		&& Near(gripHit.logicalY, bodyHit.logicalY),
		"combined body and grip hit tests map both axes from one tuple");
	const auto bodyLight = ResolveBarBottomDockBodyLocalLight(
		240.0, mappedSample, 90.0, stretched, 1.5);
	Check(Near(MapBarBottomDockBodyPixelY(
		bodyLight.centerY, stretched, 1.5), mappedSample)
		&& Near(bodyLight.centerX, 240.0)
		&& Near(bodyLight.radiusY * stretched.scaleY, 90.0),
		"body cursor light inverse mapping preserves its visual center and radius");
	const auto rigidLight = ResolveBarBottomDockRigidLocalLight(
		240.0, 315.0, 90.0, -20.0, 20.0, 1.5);
	Check(Near(rigidLight.centerY + 20.0 * 1.5, 315.0)
		&& Near(rigidLight.centerX - 20.0 * 1.5, 240.0)
		&& Near(rigidLight.radiusX, 90.0)
		&& Near(rigidLight.radiusY, 90.0),
		"rigid cursor light inverse translation preserves screen geometry");

	auto CheckDetachContinuity = [&](double offsetDip,
		double captureBottomOffsetDip, std::string_view name)
		{
			const double zoom = 1.5;
			const auto dockedMapping = ResolveBarBottomDockVerticalMapping(
				100.0, 180.0, offsetDip, captureBottomOffsetDip);
			const auto recoveryMapping =
				ResolveBarBottomDockRecoveringVerticalMapping(
					100.0, 180.0, offsetDip, captureBottomOffsetDip);
			const double windowShiftPx = offsetDip * zoom;
			const double dockedTopPx = dockedMapping.visualTopDip * zoom;
			const double dockedBottomPx = dockedMapping.visualBottomDip * zoom;
			const double recoveryTopPx = recoveryMapping.visualTopDip * zoom
				+ windowShiftPx;
			const double recoveryBottomPx = recoveryMapping.visualBottomDip * zoom
				+ windowShiftPx;
			const double dockedGripPx = dockedMapping.rigidGripYDip * zoom;
			const double recoveryGripPx = recoveryMapping.rigidGripYDip * zoom
				+ windowShiftPx;
			Check(Near(dockedTopPx, recoveryTopPx)
				&& Near(dockedBottomPx, recoveryBottomPx)
				&& Near(dockedGripPx, recoveryGripPx), name);
		};
	CheckDetachContinuity(20.0, 0.0,
		"downward detach preserves body and rigid grip in screen space");
	CheckDetachContinuity(-20.0, 0.0,
		"upward detach preserves body and rigid grip in screen space");
	CheckDetachContinuity(-12.0, -6.0,
		"detach during capture preserves the animated bottom edge");

	BarBottomDockSpringState spring{ 20.0, 0.0 };
	bool sawOvershoot = false;
	bool active = true;
	for (int frame = 0; frame < 240 && active; ++frame)
	{
		const auto result = AdvanceBarBottomDockSpring(
			spring, 0.0, 1.0 / 60.0, true);
		active = result.active;
		sawOvershoot |= result.positionDip < 0.0;
	}
	Check(sawOvershoot, "underdamped spring has a gentle overshoot");
	Check(!active && Near(spring.positionDip, 0.0)
		&& Near(spring.velocityDipPerSecond, 0.0),
		"spring settles and stops requesting frames");
	BarBottomDockSpringState captureBottomSpring{ -12.0, 0.0 };
	const auto captureBottomFirstFrame = AdvanceBarBottomDockSpring(
		captureBottomSpring, 0.0, 1.0 / 60.0, true);
	Check(captureBottomFirstFrame.active
		&& captureBottomFirstFrame.positionDip > -12.0
		&& captureBottomFirstFrame.positionDip < 0.0,
		"captured bottom edge advances over time instead of snapping to dock");
	BarBottomDockSpringState disabledSpring{ -15.0, 100.0 };
	const auto disabled = AdvanceBarBottomDockSpring(
		disabledSpring, 0.0, 0.016, false);
	Check(!disabled.active && Near(disabled.positionDip, 0.0),
		"disabled animations settle immediately");
	BarBottomDockSpringState clampedDt{ 20.0, -15.0 };
	BarBottomDockSpringState exactDt = clampedDt;
	(void)AdvanceBarBottomDockSpring(clampedDt, 0.0, 0.5, true);
	(void)AdvanceBarBottomDockSpring(
		exactDt, 0.0, BarBottomDockSpringMaxDtSeconds, true);
	Check(Near(clampedDt.positionDip, exactDt.positionDip)
		&& Near(clampedDt.velocityDipPerSecond,
			exactDt.velocityDipPerSecond),
		"spring clamps queued frame time to thirty-two milliseconds");

	return failureCount;
}

INKEYS_SUITE("bottom-dock", "[pure][bar]", RunBarBottomDockTests);
