#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "../support/Record.h"
#include <cmath>
#include <mutex>

#include <iostream>
#include <string_view>
#include <thread>

import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Bar.WindowGeometry;

namespace
{
	using namespace Inkeys::UI::Bar;

	int failureCount = 0;

	void Check(bool condition, std::string_view name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		if (condition) return;
		++failureCount;
		std::cerr << "FAIL " << name << '\n';
	}

	void TestViewportPresentationTransactionDuringDrag()
	{
		std::mutex geometryMutex;
		bool boundsReady = true;
		RECT committedWindow{ 100, 900, 800, 1020 };
		RECT actualWindow = committedWindow;
		POINT presentedTranslation{ 17, -11 };
		const POINT monitorOrigin{ 100, 50 };
		const POINT capacityOrigin{ -200, 400 };
		BarBottomDockDragTracker dock;
		const BarBottomDockEnvironment environment{
			RECT{ 100, 50, 2020, 1130 }, RECT{ 100, 50, 2020, 1082 }, 1.0 };
		dock.Begin(BarBottomDockMode::Floating, 1000.0, 1040.0,
			1042.0, environment);
		auto TryDirectMove = [&](POINT desired)
			{
				bool moved = false;
				std::thread interaction([&]
					{
						std::unique_lock lock(geometryMutex, std::try_to_lock);
						if (!lock.owns_lock() || !boundsReady) return;
						actualWindow = TranslateBarWindowRect(committedWindow,
							ResolveBarDirectWindowMoveDelta(desired, presentedTranslation));
						committedWindow = actualWindow;
						presentedTranslation = desired;
						moved = true;
					});
				interaction.join();
				return moved;
			};
		int frame = 0;
		for (double pointerY : { 1022.0, 1045.0, 1065.0, 1022.0, 1010.0, 1042.0 })
		{
			const auto update = dock.Update(pointerY, pointerY + 40.0, environment);
			// 交替包络原点/尺寸，复现果冻与提示进入/离开造成的 HWND resize。
			const bool expanded = update.mode == BarBottomDockMode::BottomDocked;
			const RECT viewport = expanded ? RECT{ 80, 880, 830, 1075 }
				: RECT{ 100, 930, 800, 1050 };
			const POINT source{ viewport.left - capacityOrigin.x,
				viewport.top - capacityOrigin.y };
			const POINT frameTranslation{ 17 + frame * 3,
				static_cast<LONG>(std::lround(update.constrainedGripScreenY - 1042.0)) };
			const POINT nextTranslation{ frameTranslation.x + 2, frameTranslation.y + 3 };
			const RECT candidate = TranslateBarWindowRect(viewport,
				POINT{ monitorOrigin.x + frameTranslation.x,
					monitorOrigin.y + frameTranslation.y });
			const bool failAfterUlw = frame++ == 2;
			{
				BarWindowPresentationTransaction transaction(geometryMutex, boundsReady);
				actualWindow = candidate; // ULW 已改变窗口，EndDraw 尚未完成。
				transaction.WindowUpdated();
				Check(!TryDirectMove(nextTranslation)
					&& SameBarWindowRect(actualWindow, candidate),
					"drag cannot move a resized HWND using the previous committed origin");
				if (!failAfterUlw)
				{
					committedWindow = candidate;
					presentedTranslation = frameTranslation;
					transaction.Commit();
					Check(!TryDirectMove(nextTranslation),
						"snapshot publication remains locked until the entire transaction ends");
				}
			}
			if (failAfterUlw)
			{
				Check(!TryDirectMove(nextTranslation) && !boundsReady,
					"EndDraw failure after ULW gates direct moves until a complete retry");
				BarWindowPresentationTransaction retry(geometryMutex, boundsReady);
				actualWindow = candidate;
				retry.WindowUpdated();
				committedWindow = candidate;
				presentedTranslation = frameTranslation;
				retry.Commit();
			}
			Check(TryDirectMove(nextTranslation), "direct move resumes from successful resized geometry");
			const POINT content{ 300, 990 };
			const POINT actualPixel{ actualWindow.left + content.x - capacityOrigin.x - source.x,
				actualWindow.top + content.y - capacityOrigin.y - source.y };
			const POINT expectedPixel = BarLayoutToScreenPoint(content, monitorOrigin, nextTranslation);
			Check(actualPixel.x == expectedPixel.x && actualPixel.y == expectedPixel.y,
				"source, viewport and direct translation keep the same content screen position after resize");
		}
	}

	void TestCoordinateRoundTrip()
	{
		constexpr RECT viewport{ 120, 240, 620, 640 };
		constexpr POINT client{ 15, 25 };
		constexpr POINT layout = BarClientToLayoutPoint(client, viewport);
		constexpr POINT roundTrip = BarLayoutToClientPoint(layout, viewport);
		Check(layout.x == 135 && layout.y == 265,
			"client point maps to stable layout coordinates");
		Check(roundTrip.x == client.x && roundTrip.y == client.y,
			"layout and client point mapping round trips");

		constexpr RECT layoutRect{ 140, 260, 200, 320 };
		constexpr RECT clientRect = BarLayoutToClientRect(layoutRect, viewport);
		constexpr RECT surfaceRect = BarLayoutToSurfaceRect(
			layoutRect, POINT{ 100, 200 });
		Check(SameBarWindowRect(clientRect, RECT{ 20, 20, 80, 80 }),
			"layout damage maps into viewport-local coordinates");
		Check(SameBarWindowRect(surfaceRect, RECT{ 40, 60, 100, 120 }),
			"layout damage maps into capacity-surface coordinates");

		constexpr POINT negativeMonitorOrigin{ -1920, -200 };
		constexpr POINT screenPoint{ -1800, -50 };
		constexpr POINT monitorLayout = BarScreenToLayoutPoint(
			screenPoint, negativeMonitorOrigin);
		constexpr POINT screenRoundTrip = BarLayoutToScreenPoint(
			monitorLayout, negativeMonitorOrigin);
		Check(monitorLayout.x == 120 && monitorLayout.y == 150,
			"negative monitor origin maps into monitor-local layout coordinates");
		Check(screenRoundTrip.x == screenPoint.x
			&& screenRoundTrip.y == screenPoint.y,
			"screen and layout point mapping round trips");
	}

	void TestAnimationEnvelopeUsesSegmentDelta()
	{
		const auto monotonic = ResolveBarWindowSegmentRange(
			1000.0, 1100.0, 0.0, 1.0);
		Check(monotonic.minimum == 1000.0 && monotonic.maximum == 1100.0,
			"monotonic animation reserves only its real endpoints");

		const auto rebound = ResolveBarWindowSegmentRange(
			1000.0, 1100.0, 0.0, 1.05);
		Check(rebound.minimum == 1000.0 && rebound.maximum == 1105.0,
			"Back overshoot applies to segment delta instead of absolute position");

		const auto stable = ResolveBarWindowAnimationRange(
			1100.0, 1000.0, 1100.0, false, 0.0,
			{ 0.0, 1.05 }, { 0.0, 1.0 });
		Check(stable.minimum == 1100.0 && stable.maximum == 1100.0,
			"settled values ignore historical animation segments");

		const auto keyframes = ResolveBarWindowAnimationRange(
			1020.0, 1000.0, 1080.0, true, 1050.0,
			{ 0.0, 1.0 }, { 0.0, 1.1 });
		Check(keyframes.minimum == 1000.0 && keyframes.maximum == 1083.0,
			"keyframe animation merges each segment's own overshoot");

		const RECT envelope = ResolveBarWindowAnimatedRect(
			{ 500.0, 520.0 }, { 300.0, 310.0 },
			{ 80.0, 100.0 }, { 60.0, 70.0 }, 1.0, 8);
		Check(SameBarWindowRect(envelope, RECT{ 442, 257, 578, 353 }),
			"animated root bounds include maximum size and real visual outset");
	}

	void TestThicknessPreviewInteractionEnvelope()
	{
		Check(ResolveBarThicknessPreviewReservationMode(
			true, true, false, false, false)
				== BarThicknessPreviewReservationMode::Interaction,
			"active gesture reserves the full thickness interaction domain");
		Check(ResolveBarThicknessPreviewReservationMode(
			true, false, true, false, false)
				== BarThicknessPreviewReservationMode::Target,
			"visible popup reserves a known programmatic thickness target");
		Check(ResolveBarThicknessPreviewReservationMode(
			false, false, true, true, true)
				== BarThicknessPreviewReservationMode::None,
			"hidden popup does not expand for thickness-only animation");

		const RECT maximumPopup = ResolveBarThicknessPreviewEnvelope({
			500.0, 420.0, 490.0, 330.0,
			100.0, 24.0, 18.0, 8.0, 5.0,
			1.05, 2.0, 10 });
		Check(SameBarWindowRect(
			maximumPopup, RECT{ 816, 519, 1142, 783 }),
			"maximum thickness popup reserves outside-number and Back envelope");

		constexpr RECT layoutBounds{ 0, 0, 1920, 1080 };
		BarWindowViewportController controller;
		auto pressed = controller.Resolve(
			RECT{ 700, 500, 1000, 700 }, maximumPopup,
			layoutBounds, 2, false);
		controller.Commit(pressed.viewport);
		auto dragged = controller.Resolve(
			RECT{ 720, 510, 1080, 740 }, maximumPopup,
			layoutBounds, 2, false);
		Check(!dragged.changed
			&& SameBarWindowRect(dragged.viewport, pressed.viewport),
			"maximum thickness reservation prevents per-value viewport resize");
	}

	void TestViewportResizeKeepsLayoutInputStable()
	{
		constexpr POINT monitorOrigin{ -1920, -200 };
		constexpr POINT screenPoint{ -1320, 360 };
		constexpr RECT oldViewport{ 480, 420, 980, 720 };
		constexpr RECT expandedViewport{ 300, 160, 1100, 720 };
		constexpr POINT layout = BarScreenToLayoutPoint(
			screenPoint, monitorOrigin);
		constexpr POINT oldClient = BarLayoutToClientPoint(layout, oldViewport);
		constexpr POINT expandedClient = BarLayoutToClientPoint(
			layout, expandedViewport);
		Check(oldClient.x != expandedClient.x || oldClient.y != expandedClient.y,
			"client coordinates change when the dynamic viewport expands");
		Check(BarClientToLayoutPoint(oldClient, oldViewport).x == layout.x
			&& BarClientToLayoutPoint(oldClient, oldViewport).y == layout.y
			&& BarClientToLayoutPoint(expandedClient, expandedViewport).x == layout.x
			&& BarClientToLayoutPoint(expandedClient, expandedViewport).y == layout.y,
			"screen-derived layout input remains stable across viewport resize");

		constexpr POINT directTranslation{ 180, -40 };
		constexpr POINT translatedLayout = BarScreenToLayoutPoint(
			screenPoint, monitorOrigin, directTranslation);
		constexpr POINT translatedRoundTrip = BarLayoutToScreenPoint(
			translatedLayout, monitorOrigin, directTranslation);
		Check(translatedLayout.x == layout.x - directTranslation.x
			&& translatedLayout.y == layout.y - directTranslation.y,
			"unabsorbed direct-window movement preserves layout hit coordinates");
		Check(translatedRoundTrip.x == screenPoint.x
			&& translatedRoundTrip.y == screenPoint.y,
			"screen and layout mapping includes unabsorbed direct translation both ways");
		constexpr POINT followUpDelta = ResolveBarDirectWindowMoveDelta(
			POINT{ 260, 20 }, directTranslation);
		Check(followUpDelta.x == 80 && followUpDelta.y == 60,
			"rapid drag appends only the translation not already presented");
		constexpr POINT afterAbsorb =
			ResolveBarDirectWindowTranslationAfterAbsorb(
				POINT{ 180, -40 }, POINT{ 260, 20 });
		Check(afterAbsorb.x == -80 && afterAbsorb.y == -60,
			"layout absorption retains the HWND offset until the next ULW commit");
	}

	void TestBatchExpansionAndIdleShrink()
	{
		constexpr RECT layoutBounds{ 0, 0, 1920, 1080 };
		BarWindowViewportController controller;
		auto initial = controller.Resolve(
			RECT{ 800, 400, 900, 500 }, RECT{ 780, 380, 1200, 720 },
			layoutBounds, 4, false);
		Check(initial.changed
			&& SameBarWindowRect(initial.viewport, RECT{ 776, 376, 1204, 724 }),
			"batch begins with one predicted expansion");
		controller.Commit(initial.viewport);

		auto interior = controller.Resolve(
			RECT{ 810, 410, 930, 520 }, RECT{ 800, 400, 1100, 680 },
			layoutBounds, 4, false);
		Check(!interior.changed
			&& SameBarWindowRect(interior.viewport, initial.viewport),
			"animation frames inside the reservation do not resize");

		auto redirect = controller.Resolve(
			RECT{ 810, 410, 930, 520 }, RECT{ 700, 350, 1100, 680 },
			layoutBounds, 4, false);
		Check(redirect.changed
			&& SameBarWindowRect(redirect.viewport, RECT{ 696, 346, 1204, 724 }),
			"redirect expands only the newly exceeded side");
		controller.Commit(redirect.viewport);

		auto settled = controller.Resolve(
			RECT{ 820, 420, 920, 520 }, RECT{ 0, 0, 1920, 1080 },
			layoutBounds, 4, true);
		Check(settled.changed
			&& SameBarWindowRect(settled.viewport, RECT{ 816, 416, 924, 524 }),
			"idle frame shrinks once to current content");
		controller.Commit(settled.viewport);

		auto hover = controller.Resolve(
			RECT{ 820, 420, 920, 520 }, RECT{}, layoutBounds, 4, false);
		Check(!hover.changed && SameBarWindowRect(hover.viewport, settled.viewport),
			"ordinary hover inside settled content does not reserve full capacity");

		auto moved = controller.Resolve(
			RECT{ 900, 480, 1000, 580 }, RECT{}, layoutBounds, 4, false,
			POINT{ 80, 60 });
		Check(moved.viewport.right - moved.viewport.left
				== settled.viewport.right - settled.viewport.left
			&& moved.viewport.bottom - moved.viewport.top
				== settled.viewport.bottom - settled.viewport.top,
			"whole-Bar drag translates the reservation without resizing");
	}

	void TestBottomDockDragDefersViewportSettle()
	{
		constexpr RECT layoutBounds{ 0, 0, 1920, 1080 };
		BarWindowViewportController controller;
		auto reserved = controller.Resolve(
			RECT{ 820, 420, 920, 520 }, RECT{ 760, 360, 1000, 580 },
			layoutBounds, 4, false);
		controller.Commit(reserved.viewport);

		const bool pausedSettle = ShouldSettleBarWindowViewport(true, true);
		auto paused = controller.Resolve(
			RECT{ 820, 420, 920, 520 }, RECT{}, layoutBounds, 4, pausedSettle);
		Check(!pausedSettle && !paused.changed
			&& SameBarWindowRect(paused.viewport, reserved.viewport),
			"paused bottom-dock drag keeps the reserved HWND size");

		const bool releasedSettle = ShouldSettleBarWindowViewport(true, false);
		auto released = controller.Resolve(
			RECT{ 820, 420, 920, 520 }, RECT{}, layoutBounds, 4, releasedSettle);
		Check(releasedSettle && released.changed
			&& SameBarWindowRect(released.viewport, RECT{ 816, 416, 924, 524 }),
			"bottom-dock release permits one final viewport resize");
	}

	void TestLayoutClipping()
	{
		constexpr RECT layoutBounds{ 0, 0, 1000, 800 };
		BarWindowViewportController controller;
		auto clipped = controller.Resolve(
			RECT{ -20, -10, 80, 90 }, RECT{ -50, -40, 1100, 900 },
			layoutBounds, 8, false);
		Check(SameBarWindowRect(clipped.viewport, layoutBounds),
			"capacity and viewport never escape monitor-local layout bounds");
	}

	void TestCapacityFallbackExpansion()
	{
		constexpr RECT layoutBounds{ 0, 0, 1920, 1080 };
		auto unchanged = ResolveBarWindowCapacity(
			SIZE{ 600, 400 }, POINT{ 960, 540 },
			RECT{ 800, 480, 1100, 620 }, layoutBounds, 2);
		Check(!unchanged.sizeChanged
			&& unchanged.size.cx == 600 && unchanged.size.cy == 400,
			"content inside predicted capacity reuses the target size");
		Check(unchanged.origin.x == 660 && unchanged.origin.y == 340,
			"capacity remains anchored around the main button");

		auto expanded = ResolveBarWindowCapacity(
			SIZE{ 400, 240 }, POINT{ 500, 400 },
			RECT{ 450, 350, 820, 470 }, layoutBounds, 2);
		RECT expandedBounds{
			expanded.origin.x, expanded.origin.y,
			expanded.origin.x + expanded.size.cx,
			expanded.origin.y + expanded.size.cy };
		Check(expanded.sizeChanged && expanded.size.cx >= 644,
			"content escape expands target once around the anchor");
		Check(ContainsBarWindowRect(expandedBounds,
			RECT{ 448, 348, 822, 472 }),
			"expanded capacity contains padded visible content");

		auto edge = ResolveBarWindowCapacity(
			SIZE{ 100, 100 }, POINT{ 20, 20 },
			RECT{ 0, 0, 90, 80 }, layoutBounds, 2);
		RECT edgeBounds{
			edge.origin.x, edge.origin.y,
			edge.origin.x + edge.size.cx,
			edge.origin.y + edge.size.cy };
		Check(ContainsBarWindowRect(edgeBounds, RECT{ 0, 0, 92, 82 }),
			"capacity source remains valid for content near a monitor edge");
	}

	void TestPredictedViewportExpandsCapacity()
	{
		constexpr RECT layout{ 0, 0, 1920, 1080 }, content{ 900, 900, 1080, 1010 };
		constexpr RECT predicted{ 600, 650, 1350, 1045 };
		constexpr POINT anchor{ 960, 980 };
		BarWindowViewportController controller;
		const auto viewport = controller.Resolve(content, predicted, layout, 2, false).viewport;
		const auto oldOrder = ResolveBarWindowCapacity(SIZE{ 400, 240 }, anchor, content, layout, 2);
		const RECT oldBounds{ oldOrder.origin.x, oldOrder.origin.y,
			oldOrder.origin.x + oldOrder.size.cx, oldOrder.origin.y + oldOrder.size.cy };
		Check(!ContainsBarWindowRect(oldBounds, viewport),
			"fixture reproduces capacity-before-prediction escaping the real source bitmap");
		const auto capacity = ResolveBarWindowCapacity(SIZE{ 400, 240 }, anchor, content, layout, 2, viewport);
		const POINT source{ viewport.left - capacity.origin.x, viewport.top - capacity.origin.y };
		Check(capacity.sizeChanged && IsBarWindowSourceContained(source,
			SIZE{ viewport.right - viewport.left, viewport.bottom - viewport.top }, capacity.size),
			"capacity includes the full predicted viewport before computing the source");
		const auto stable = ResolveBarWindowCapacity(capacity.size, anchor, content, layout, 2, viewport);
		Check(!stable.sizeChanged && stable.origin.x == capacity.origin.x && stable.origin.y == capacity.origin.y,
			"repeating the same prediction does not rebuild or grow capacity");
		controller.Commit(viewport);
		const auto settled = controller.Resolve(content, RECT{}, layout, 2, true).viewport;
		const auto idle = ResolveBarWindowCapacity(capacity.size, anchor, content, layout, 2, settled);
		Check(!idle.sizeChanged && settled.right - settled.left < viewport.right - viewport.left,
			"idle tightens the HWND once while retaining the existing target high-water mark");
		Check(IsBarWindowSourceContained(POINT{ 2, 3 }, SIZE{ 8, 7 }, SIZE{ 10, 10 })
			&& !IsBarWindowSourceContained(POINT{ -1, 0 }, SIZE{ 10, 10 }, SIZE{ 10, 10 })
			&& !IsBarWindowSourceContained(POINT{ 0, 0 }, SIZE{ 0, 10 }, SIZE{ 10, 10 })
			&& !IsBarWindowSourceContained(POINT{ 3, 0 }, SIZE{ 8, 10 }, SIZE{ 10, 10 })
			&& !IsBarWindowSourceContained(POINT{ LONG_MAX, 0 }, SIZE{ 2, 1 }, SIZE{ LONG_MAX, 10 }),
			"final source guard rejects negative, empty, oversized and overflowing tuples");
	}

	void TestFixedDragSurfaceEnvelopeAndCommit()
	{
		const RECT current{ 100, 200, 300, 400 };
		const RECT predicted{ 80, 180, 340, 430 };
		const RECT presented{ -20, 170, 310, 460 };
		const RECT envelope = ResolveBarFixedDragEnvelope(current, predicted, presented,
			2.0, 2.0 * BarBottomDockCenterThresholdDip,
			BarBottomDockThresholdDip + BarBottomDockVisualLimitDip, 2);
		Check(SameBarWindowRect(envelope, RECT{ -182, 80, 502, 550 }),
			"fixed drag envelope covers current, prediction, successful seed and independent axis margins");
		Check(ContainsBarWindowRect(envelope, current) && ContainsBarWindowRect(envelope, presented),
			"fixed envelope preserves already visible deformed content outside the screen");
		Check(IsBarWindowRectEmpty(ResolveBarFixedDragEnvelope({}, {}, {}, 2.0, 80.0, 44.0))
			&& IsBarWindowRectEmpty(ResolveBarFixedDragEnvelope(current, {}, {}, 0.0, 80.0, 44.0))
			&& IsBarWindowRectEmpty(ResolveBarFixedDragEnvelope(current, {}, {}, 2.0, -1.0, 44.0))
			&& IsBarWindowRectEmpty(ResolveBarFixedDragEnvelope(
				RECT{ LONG_MIN, 0, 10, 10 }, {}, {}, 2.0, 80.0, 44.0)),
			"invalid or unrepresentable fixed envelopes fail without clipping their required bounds");

		BarFixedDragSurface surface;
		// 计算/绘制候选本身不提交；首次 prepare 失败时仍没有冻结状态。
		Check(!surface.Matches(1, 2, 2.0) && IsBarWindowRectEmpty(surface.Viewport()),
			"preparing a fixed envelope cannot publish a surface before presentation succeeds");
		Check(!surface.Freeze(1, 2, 2.0, envelope, POINT{ 0, 0 }, SIZE{ 900, 800 })
			&& !surface.Matches(1, 2, 2.0),
			"negative ULW source is rejected rather than clamped during a failed prepare");
		const RECT viewport{ -160, -80, 1460, 1180 };
		const POINT capacityOrigin{ -256, -128 };
		const SIZE capacitySize{ 1800, 1400 };
		Check(surface.Freeze(1, 2, 2.0, viewport, capacityOrigin, capacitySize)
			&& surface.Matches(1, 2, 2.0),
			"successful fixed surface can cross monitor edges with a negative capacity origin");
		Check(surface.Source().x == 96 && surface.Source().y == 48
			&& IsBarWindowSourceContained(surface.Source(), SIZE{ 1620, 1260 }, surface.CapacitySize()),
			"offscreen fixed storage still maps to a valid nonnegative ULW bitmap source");

		bool stable = true;
		for (unsigned frame = 0; frame < 10000; ++frame)
		{
			const LONG shift = frame % 2 ? 50 : -50;
			const RECT laterRequest{ -500 + shift, -400, 3000 + shift, 2300 };
			stable = surface.Freeze(1, 2, 2.0, laterRequest, POINT{ -600, -500 }, SIZE{ 4000, 3000 })
				&& surface.Matches(1, 2, 2.0) && SameBarWindowRect(surface.Viewport(), viewport)
				&& surface.CapacityOrigin().x == capacityOrigin.x && surface.CapacityOrigin().y == capacityOrigin.y
				&& surface.CapacitySize().cx == capacitySize.cx && surface.CapacitySize().cy == capacitySize.cy
				&& surface.Source().x == 96 && surface.Source().y == 48 && stable;
		}
		Check(stable, "repeated requests cannot grow or drift an already committed gesture surface");
		Check(!surface.Matches(2, 2, 2.0) && !surface.Matches(1, 4, 2.0)
			&& !surface.Matches(1, 2, 1.5),
			"new gestures, display generations and zoom require a fresh surface preparation");
		Check(!surface.Freeze(2, 2, 2.0, viewport, capacityOrigin, SIZE{ 100, 100 })
			&& surface.Matches(1, 2, 2.0) && SameBarWindowRect(surface.Viewport(), viewport),
			"failed replacement cannot retire the prior successful gesture surface");
		surface.Reset();
		Check(!surface.Matches(1, 2, 2.0) && IsBarWindowRectEmpty(surface.Viewport())
			&& surface.Freeze(2, 4, 1.5, RECT{ 20, 30, 120, 130 }, POINT{ 0, 0 }, SIZE{ 200, 200 })
			&& surface.Matches(2, 4, 1.5),
			"successful release resets the fixed surface before a different gesture commits");
	}

	void TestReservedEnvelopeStaysInsideCapacity()
	{
		constexpr RECT layoutBounds{ 0, 0, 1920, 1080 };
		constexpr POINT capacityOrigin{ 640, 320 };
		constexpr SIZE capacitySize{ 640, 440 };
		constexpr LONG padding = 2;
		const RECT capacityBounds{
			capacityOrigin.x, capacityOrigin.y,
			capacityOrigin.x + capacitySize.cx,
			capacityOrigin.y + capacitySize.cy };
		const RECT reservedEnvelope = DeflateBarWindowRect(
			capacityBounds, padding);

		BarWindowViewportController controller;
		const auto decision = controller.Resolve(
			RECT{ 900, 500, 1020, 580 }, reservedEnvelope,
			layoutBounds, padding, false);
		const POINT source{
			decision.viewport.left - capacityOrigin.x,
			decision.viewport.top - capacityOrigin.y };
		Check(ContainsBarWindowRect(capacityBounds, decision.viewport),
			"reserved viewport remains inside the allocated target capacity");
		Check(source.x >= 0 && source.y >= 0
			&& source.x + decision.viewport.right - decision.viewport.left
				<= capacitySize.cx
			&& source.y + decision.viewport.bottom - decision.viewport.top
				<= capacitySize.cy,
			"ULW source offset and size stay inside the target bitmap");
	}
}

int RunWindowGeometryTests()
{
	const POINT origin{ -1920, -200 };
	const RECT oversized{ 100, 900, 700, 1200 };
	Check(IsBarWindowRectEmpty(ClipBarViewportForTaskbarEdge(
		RECT{ 100, 1100, 700, 1200 }, origin, POINT{}, 880, true)),
		"entirely excluded viewport is empty so renderer can wait for a new environment without ULW retry");
	for (LONG dy : { -31L, 0L, 20L, 57L })
	{
		const POINT translation{ 17, dy };
		const RECT clipped = ClipBarViewportForTaskbarEdge(oversized, origin, translation, 880, true);
		const RECT screen = TranslateBarWindowRect(clipped, POINT{ origin.x + translation.x, origin.y + translation.y });
		Check(screen.bottom == 879 && clipped.left == oversized.left && clipped.top == oversized.top,
			"final viewport protects exactly one physical row including direct translation");
		Check(IsBarWindowAboveTaskbarEdge(screen, 880, true)
			&& !IsBarWindowAboveTaskbarEdge(TranslateBarWindowRect(screen, POINT{ 0, 1 }), 880, true),
			"safe direct move is allowed but crossing the protected row requires ULW crop");
		Check(SameBarWindowRect(ClipBarViewportForTaskbarEdge(oversized, origin, translation, 880, false), oversized),
			"PPT and ordinary taskbars preserve the previous Bar viewport");
		const RECT safe = ClipBarViewportForTaskbarEdge(RECT{ 10, 20, 50, 30 }, origin, translation, 880, true);
		Check(SameBarWindowRect(safe, RECT{ 10, 20, 50, 30 }), "already safe viewport does not resize");
	}
	TestViewportPresentationTransactionDuringDrag();
	TestCoordinateRoundTrip();
	TestAnimationEnvelopeUsesSegmentDelta();
	TestThicknessPreviewInteractionEnvelope();
	TestViewportResizeKeepsLayoutInputStable();
	TestBatchExpansionAndIdleShrink();
	TestBottomDockDragDefersViewportSettle();
	TestLayoutClipping();
	TestCapacityFallbackExpansion();
	TestPredictedViewportExpandsCapacity();
	TestFixedDragSurfaceEnvelopeAndCommit();
	TestReservedEnvelopeStaysInsideCapacity();
	return failureCount;
}

INKEYS_SUITE("window-geometry", "[pure][platform]", RunWindowGeometryTests);
