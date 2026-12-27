#include <algorithm>
#include "../support/Record.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

import Inkeys.UI.Bar.RecallAttributeMotion;
import Inkeys.UI.Bar.RecallChrome;
import Inkeys.UI.UI3.Animation;
import Inkeys.UI.Bar.Metrics;

using namespace Inkeys::UI::UI3;

int RunRecallAttributeTests()
{
	using namespace Inkeys::UI::Bar;
	int failures = 0;
	auto expect = [&](bool value, const char* message, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(value, message, where);
		if (!value) { ++failures; std::cerr << "[RecallAttribute] " << message << '\n'; }
	};
	auto centerX = [](RecallAttributeRect r) { return (r.left + r.right) / 2; };
	auto centerY = [](RecallAttributeRect r) { return (r.top + r.bottom) / 2; };

	{
		RecallAttributeLayoutInput input;
		input.work = {0, 0, 1400, 900};
		input.main = {500, 420, 880, 500};
		input.anchor = {650, 425, 720, 495};
		input.below = true;
		const auto layout = ResolveRecallAttributeLayout(input);
		const double width = RecallAttributeStandardGapDip + ButtonTwoSideDip + RecallAttributeStandardGapDip;
		expect(std::abs(layout.panel.Width() - width) < 0.001, "single redo panel is 5+70+5 DIP wide");
		expect(std::abs(layout.panel.Height() - input.main.Height()) < 0.001, "panel height matches the main bar");
		expect(std::abs(layout.items[0].Width() - ButtonTwoSideDip) < 0.001
			&& std::abs(layout.items[0].Height() - ButtonTwoSideDip) < 0.001,
			"redo slot is the shared 70x70 button");
		expect(std::abs(centerX(layout.items[0]) - centerX(input.anchor)) < 0.001,
			"redo stays anchored to the recall entry");
		expect(std::abs(layout.panel.top - (input.main.bottom + BarMainButtonToMainBarGapDip)) < 0.001 && layout.below,
			"preferred side keeps the 10 DIP gap below the main bar");
		expect(std::abs(layout.items[0].left - (layout.panel.left + RecallAttributeStandardGapDip)) < 0.001,
			"redo keeps the standard 5 DIP inset");
	}
	{
		RecallAttributeLayoutInput input;
		input.work = {0, 0, 400, 200};
		input.main = {100, 110, 300, 190};
		input.anchor = {160, 120, 230, 190};
		input.below = true;
		const auto flipped = ResolveRecallAttributeLayout(input);
		expect(!flipped.below && flipped.panel.bottom <= input.main.top,
			"insufficient space below flips the panel above the main bar");
		input.lockPanelSide = true;
		const auto locked = ResolveRecallAttributeLayout(input);
		expect(locked.below, "drag and side-switch lock the presented side");
	}
	{
		RecallAttributeLayoutInput input;
		input.work = {0, 0, 50, 400};
		input.main = {0, 80, 50, 160};
		input.anchor = {-20, 85, 50, 155};
		input.below = true;
		const auto clipped = ResolveRecallAttributeLayout(input);
		expect(clipped.horizontalOverflow && clipped.panel.left >= input.work.left
			&& clipped.panel.right <= input.work.right,
			"narrow work area clips the shell without a compact layout");
	}
	expect(ResolveRecallAttributeRelease(0, 0, true, false) == 0, "redo release stays on the pressed slot");
	expect(ResolveRecallAttributeRelease(-1, 0, true, false) == -1, "opening release cannot trigger redo");
	expect(ResolveRecallAttributeRelease(0, 0, true, true) == -1
		&& ResolveRecallAttributeRelease(0, -1, false, false) == -1,
		"cancel and external release produce no redo");

	{
		RecallSurfaceMotion motion;
		UiAnimationAdvanceContextClass frame{1.0 / 60, 1, true, false};
		motion.Retarget(true, UiDefaultOperationDur);
		double openingPeak = 0;
		for (int i = 0; i < 24; ++i)
		{
			motion.Advance(frame);
			openingPeak = (std::max)(openingPeak, motion.Geometry());
			expect(motion.Opacity() >= 0 && motion.Opacity() <= 1, "alpha stays bounded during Back overshoot");
		}
		expect(openingPeak > 1.01 && motion.Geometry() == 1 && !motion.Active(),
			"opening uses the shared 0.4s Back curve and settles on the frame boundary");
		motion.Retarget(false, UiDefaultOperationDur);
		double closingPeak = 0;
		for (int i = 0; i < 24; ++i)
		{
			motion.Advance(frame);
			closingPeak = (std::max)(closingPeak, motion.Geometry());
			if (i < 8) expect(motion.Visible(), "EaseInBack close stays visible through the early rebound");
		}
		expect(closingPeak > 1.01 && !motion.Visible() && !motion.Active(),
			"closing rebounds then retires inside the same 0.4s batch");
		motion.Retarget(true, UiDefaultOperationDur);
		for (int i = 0; i < 7; ++i) motion.Advance(frame);
		const double before = motion.Geometry();
		motion.Retarget(false, UiDefaultOperationDur);
		motion.Advance({0, 1, true, false});
		expect(motion.Geometry() == before, "mid-animation reversal keeps the current pose");
		motion.Retarget(true, UiDefaultOperationDur);
		motion.Advance({0, 1, false, false});
		expect(motion.Geometry() == 1 && motion.Opacity() == 1 && !motion.Active(),
			"disabled animation settles immediately");
		UiTimelineClass parent;
		parent.Restart(UiDefaultOperationDur);
		parent.Advance(0.1, 1);
		motion.Retarget(false, 0);
		motion.Advance({0, 1, false, false});
		motion.Retarget(true, UiDefaultOperationDur, &parent);
		expect(std::abs(motion.Timeline().GetRemainingDuration() - 0.3) < 0.001,
			"popup joins the parent timeline during its first half");
		const RecallAttributeRect panel{200, 300, 280, 380};
		const RecallAttributeRect anchor{205, 390, 275, 460};
		const auto compact = ResolveRecallSurfacePose(panel, anchor, 0, 60);
		expect(std::abs(compact.Apply(panel).Width() - 60) < 0.001
			&& std::abs(centerX(compact.Apply(panel)) - centerX(anchor)) < 0.001,
			"closed popup compresses to the shared 60 DIP anchor");
		const auto overshoot = ResolveRecallSurfacePose(panel, anchor, openingPeak, 60);
		expect(overshoot.Apply(panel).Width() > panel.Width(),
			"dirty bounds follow the actual Back overshoot");
		std::cout << "[RecallMotion] openingPeak=" << openingPeak << " closingPeak=" << closingPeak << '\n';
	}
	{
		// 小尺寸：没有撤回弹窗，撤回与重做常驻主栏；精简选择态仍整体隐藏。
		RecallChromeState state;
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, false });
		state = ApplyRecallChromeCommandResult(state, false, state.availability, true);
		auto view = ResolveRecallChrome(state, false, true);
		expect(!view.popupOpen && view.mainUndoVisible && view.mainRedoVisible && view.undoEnabled && !view.redoEnabled
			&& !view.undoExpanded && !view.redoExpanded,
			"compact size keeps undo and redo on the bar without a popup");
		view = ResolveRecallChrome(state, true, true);
		expect(!view.popupOpen && !view.mainUndoVisible && !view.mainRedoVisible,
			"compact size hides both recall commands in the compact selection bar like the large size");
		expect(ResolveRecallChrome(state).popupOpen, "large size keeps the existing popup behaviour");
	}
	{
		static_assert(RecallChromeIdleSeconds == 3.0);
		for (bool redo : {false, true})
		for (bool undoAvailable : {false, true})
		for (bool redoAvailable : {false, true})
		{
			const RecallHistoryAvailability available{undoAvailable, redoAvailable};
			const auto clicked = ApplyRecallChromeCommandResult({}, redo, {true, true}, true);
			const auto yielded = ApplyRecallChromeEvent(clicked, RecallChromeEvent::YieldToPanel, available);
			const auto both = ResolveRecallChrome(yielded);
			expect(!both.popupOpen && both.mainUndoVisible && both.mainRedoVisible && !both.undoExpanded && !both.redoExpanded
				&& both.undoEnabled == undoAvailable && both.redoEnabled == redoAvailable,
				"panel takes the popup slot immediately and shows both half-height commands");
			expect(yielded.hold == RecallChromeHold::None && yielded.idleResetSerial > clicked.idleResetSerial
				&& RecallChromeNeedsIdleRestart(clicked, yielded) == !(undoAvailable && redoAvailable),
				"yield replaces the old deadline only when a resting transition remains");
			const auto selection = ResolveRecallChrome(yielded, true);
			expect(!selection.mainUndoVisible && !selection.mainRedoVisible && !selection.popupOpen,
				"empty selection still hides yielded buttons");
			const auto rejected = ApplyRecallChromeCommandResult(yielded, redo, available, false);
			const auto settled = ApplyRecallChromeEvent(rejected, RecallChromeEvent::IdleElapsed);
			expect(!ResolveRecallChrome(rejected).popupOpen && !ResolveRecallChrome(settled).popupOpen
				&& settled.layout == RecallChromeRestingLayout(available),
				"rejection and idle cannot resurrect the old popup");
			const auto suppressed = ApplyRecallChromeEvent(clicked, RecallChromeEvent::SuppressPopup);
			expect(ApplyRecallChromeEvent(suppressed, RecallChromeEvent::YieldToPanel, available).hold == clicked.hold,
				"drawing suppression retains the normal repeated-click protection");
		}
		RecallChromeState state;
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, false });
		auto view = ResolveRecallChrome(state);
		expect(view.undoExpanded && view.mainUndoVisible && !view.mainRedoVisible && !view.popupOpen
			&& view.undoEnabled && !view.redoEnabled, "only undo rests as a 2x2 undo");
		const auto rejected = ApplyRecallChromeCommandResult(state, true, state.availability, true);
		expect(rejected.hold == state.hold && rejected.idleResetSerial == state.idleResetSerial,
			"disabled commands do not open or restart the layout");
		const auto notAccepted = ApplyRecallChromeCommandResult(state, false, state.availability, false);
		expect(notAccepted.hold == state.hold && !notAccepted.settlePending,
			"a rejected publish leaves the UI untouched");

		state = ApplyRecallChromeCommandResult(state, false, state.availability, true);
		view = ResolveRecallChrome(state);
		expect(state.hold == RecallChromeHold::Undo && view.popupOpen && view.popupShowsRedo
			&& view.undoExpanded && !view.mainRedoVisible,
			"undo click keeps a 2x2 undo and puts redo in the popup");
		expect(RecallChromeIdleElapsed(state, 3.0) && !RecallChromeIdleElapsed(state, 2.99),
			"the pending layout waits a full 3 seconds");
		const auto beforeAvailability = state;
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, true });
		expect(!RecallChromeNeedsIdleRestart(beforeAvailability, state) && ResolveRecallChrome(state).undoExpanded,
			"availability changes color without restarting or changing a clicked layout");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		view = ResolveRecallChrome(state);
		expect(state.hold == RecallChromeHold::None && !state.settlePending && !view.popupOpen
			&& view.mainRedoVisible && view.mainUndoVisible && !view.undoExpanded && !view.redoExpanded,
			"after 3 seconds both commands rest as redo over undo");

		// 模拟真实末步顺序：点击前可用，Publish 后耗尽，互斥关闭再应用已接受的点击。
		const auto clickAvailability = state.availability;
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, false });
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Dismiss);
		state = ApplyRecallChromeCommandResult(state, true, clickAvailability, true);
		view = ResolveRecallChrome(state);
		expect(state.hold == RecallChromeHold::Redo && view.popupOpen && !view.popupShowsRedo
			&& view.redoExpanded && !view.mainUndoVisible && !view.redoEnabled && view.undoEnabled,
			"the last 2x1 redo still expands redo and opens undo even after asynchronous exhaustion");
		const auto beforePopupUndo = state;
		state = ApplyRecallChromeCommandResult(state, false, state.availability, true);
		view = ResolveRecallChrome(state);
		expect(RecallChromeNeedsIdleRestart(beforePopupUndo, state) && state.hold == RecallChromeHold::Redo
			&& view.redoExpanded && !view.popupShowsRedo && view.popupOpen,
			"popup undo keeps main redo and popup undo identities while restarting 3 seconds");
		const auto beforeRepeatedUndo = state;
		state = ApplyRecallChromeCommandResult(state, false, state.availability, true);
		expect(RecallChromeNeedsIdleRestart(beforeRepeatedUndo, state),
			"every accepted repeated command postpones the idle deadline");
		for (const auto event : { RecallChromeEvent::Dismiss, RecallChromeEvent::SuppressPopup,
			RecallChromeEvent::ReturnToDesktop })
		{
			const auto closed = ApplyRecallChromeEvent(state, event);
			const auto closedView = ResolveRecallChrome(closed);
			expect(!closedView.popupOpen && closedView.redoExpanded && closed.hold == RecallChromeHold::Redo
				&& closed.settlePending && !RecallChromeNeedsIdleRestart(state, closed),
				"close, drawing and workspace changes preserve the clicked deadline and identity");
			const auto reopened = ApplyRecallChromeCommandResult(closed, false, closed.availability, true);
			expect(reopened.hold == RecallChromeHold::Redo && ResolveRecallChrome(reopened).redoExpanded,
				"a suppressed popup cannot let its opposite command swap the main identity early");
		}
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, {});
		expect(!ResolveRecallChrome(state).redoEnabled && !ResolveRecallChrome(state).undoEnabled
			&& ResolveRecallChrome(state).redoExpanded, "both disabled colors keep the protected geometry");
		const auto grayClicked = ApplyRecallChromeCommandResult(state, true, state.availability, false);
		expect(RecallChromeNeedsIdleRestart(state, grayClicked) && grayClicked.hold == state.hold
			&& ResolveRecallChrome(grayClicked).redoExpanded,
			"clicking the exhausted command delays the existing protection without moving its identity");
		const auto grayClosed = ApplyRecallChromeEvent(grayClicked, RecallChromeEvent::Dismiss);
		const auto grayClosedClicked = ApplyRecallChromeCommandResult(grayClosed, true, grayClosed.availability, false);
		expect(RecallChromeNeedsIdleRestart(grayClosed, grayClosedClicked) && !ResolveRecallChrome(grayClosedClicked).popupOpen,
			"gray repeated clicks postpone a suppressed layout without reopening the popup");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		view = ResolveRecallChrome(state);
		expect(view.undoExpanded && !view.popupOpen && !view.undoEnabled && !view.redoEnabled,
			"exhaustion settles into a gray 2x2 undo only after idle");
	}
	{
		RecallChromeState state;
		const auto before = state;
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, true });
		expect(RecallChromeNeedsIdleRestart(before, state) && state.settlePending && state.hold == RecallChromeHold::None
			&& ResolveRecallChrome(state).undoExpanded,
			"availability without a click starts a pending timer and keeps the old geometry");
		const auto unchanged = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, true });
		expect(!RecallChromeNeedsIdleRestart(state, unchanged), "per-frame availability polling does not extend idle");
		const auto retargeted = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { false, true });
		expect(RecallChromeNeedsIdleRestart(state, retargeted) && ResolveRecallChrome(retargeted).undoExpanded,
			"a different unclicked pending target starts its own 3 second wait");
		const auto cancelled = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, false });
		expect(!cancelled.settlePending && ResolveRecallChrome(cancelled).undoExpanded,
			"returning to the displayed target cancels an unclicked pending change");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, false });
		expect(state.settlePending && ResolveRecallChrome(state).mainRedoVisible
			&& !ResolveRecallChrome(state).redoEnabled && !ResolveRecallChrome(state).undoExpanded,
			"redo exhaustion in idle 2x1 grays redo immediately and postpones 2x2 undo");
		const auto grayPendingClick = ApplyRecallChromeCommandResult(state, true, state.availability, false);
		expect(RecallChromeNeedsIdleRestart(state, grayPendingClick) && !ResolveRecallChrome(grayPendingClick).popupOpen,
			"gray clicks also delay an availability-only pending layout without opening a popup");
		const auto closed = ApplyRecallChromeEvent(state, RecallChromeEvent::Dismiss);
		expect(closed.settlePending && !RecallChromeNeedsIdleRestart(state, closed)
			&& !ResolveRecallChrome(closed).undoExpanded,
			"dismiss also preserves an availability-only pending timer");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		expect(ResolveRecallChrome(state).undoExpanded && !state.settlePending,
			"availability-only transitions settle on their timer");

		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { false, true });
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		expect(ResolveRecallChrome(state).redoExpanded && !ResolveRecallChrome(state).mainUndoVisible,
			"only redo rests as a 2x2 redo");
		state = ApplyRecallChromeCommandResult(state, true, state.availability, true);
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, true });
		const auto afterPopup = ApplyRecallChromeCommandResult(state, false, state.availability, true);
		expect(afterPopup.hold == RecallChromeHold::Redo && !ResolveRecallChrome(afterPopup).popupShowsRedo,
			"redo-only main and popup undo remain in place during opposite commands");

		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		state = ApplyRecallChromeCommandResult(state, false, state.availability, true);
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { false, true });
		const auto lastUndo = ApplyRecallChromeCommandResult(state, false, { true, true }, true);
		expect(ResolveRecallChrome(lastUndo).undoExpanded && !ResolveRecallChrome(lastUndo).undoEnabled,
			"last undo keeps its expanded feedback even if availability already changed");
		const auto popupRedo = ApplyRecallChromeCommandResult(lastUndo, true, lastUndo.availability, true);
		expect(popupRedo.hold == RecallChromeHold::Undo && ResolveRecallChrome(popupRedo).popupShowsRedo
			&& ResolveRecallChrome(popupRedo).undoExpanded,
			"popup redo is symmetric and never moves under a repeat click");
	}
	{
		RecallChromeState state;
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { false, true });
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		const auto checkHeldRedoColumn = [&](const char* message)
		{
			const auto view = ResolveRecallChrome(state);
			expect(view.mainRedoVisible && view.redoExpanded && !view.mainUndoVisible && !view.undoExpanded, message);
			// 生产网格中一枚 2×2 或上下两枚 2×1 均只占原来的 75 DIP 列。
			const unsigned halfColumns = (view.mainRedoVisible ? (view.redoExpanded ? 2u : 1u) : 0u)
				+ (view.mainUndoVisible ? (view.undoExpanded ? 2u : 1u) : 0u);
			expect(halfColumns == 2u, "the held redo group never adds a second main-bar column");
		};
		checkHeldRedoColumn("redo-only 2x2 starts in one main-bar column");
		for (bool clicked : {false, true})
		{
			auto draw = clicked ? ApplyRecallChromeCommandResult(state, true, state.availability, true) : state;
			draw = ApplyRecallChromeEvent(draw, RecallChromeEvent::SuppressPopup);
			draw = ApplyRecallChromeEvent(draw, RecallChromeEvent::Availability, {false, true});
			expect(ResolveRecallChrome(draw).redoExpanded && !ResolveRecallChrome(draw).popupOpen,
				"contact alone cannot invent an undo step");
			draw = ApplyRecallChromeEvent(draw, RecallChromeEvent::Availability, {true, false});
			const auto view = ResolveRecallChrome(draw);
			expect(view.undoExpanded && view.undoEnabled && !view.mainRedoVisible && !draw.settlePending,
				"a new stroke replaces redo immediately with enabled undo, even during protection");
			draw = ApplyRecallChromeCommandResult(draw, false, draw.availability, true);
			draw = ApplyRecallChromeEvent(draw, RecallChromeEvent::Availability, {false, true});
			expect(draw.settlePending && ResolveRecallChrome(draw).popupOpen,
				"the next undo starts a fresh protected interaction");
		}
		state = ApplyRecallChromeCommandResult(state, true, state.availability, true);
		checkHeldRedoColumn("clicking 2x2 redo keeps its main-bar visible set and sizes");
		expect(ResolveRecallChrome(state).popupOpen && !ResolveRecallChrome(state).popupShowsRedo,
			"the fixed redo column opens popup undo");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, true });
		checkHeldRedoColumn("restoring undo availability does not insert undo into the held main bar");
		state = ApplyRecallChromeCommandResult(state, false, state.availability, true);
		checkHeldRedoColumn("popup undo never changes main-bar column occupancy");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Dismiss);
		checkHeldRedoColumn("closing popup undo leaves the held redo column unchanged");
		state = ApplyRecallChromeCommandResult(state, true, state.availability, true);
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, false });
		checkHeldRedoColumn("the last redo and its asynchronous exhaustion keep one column");
		state = ApplyRecallChromeCommandResult(state, true, state.availability, false);
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::ReturnToDesktop);
		checkHeldRedoColumn("gray repeat clicks and workspace closing cannot add a temporary column");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::Availability, { true, true });
		expect(!RecallChromeIdleElapsed(state, 2.99) && RecallChromeIdleElapsed(state, 3.0),
			"the redo column retains its existing 3 second protection");
		state = ApplyRecallChromeEvent(state, RecallChromeEvent::IdleElapsed);
		const auto compact = ResolveRecallChrome(state);
		expect(compact.mainRedoVisible && compact.mainUndoVisible && !compact.redoExpanded && !compact.undoExpanded
			&& !compact.popupOpen, "after idle the same column legitimately becomes redo over undo");
	}
	{
		// 精简态覆盖视图而不是重置状态；计时前后及退回绘制均保留原布局规则。
		for(const RecallHistoryAvailability availability : { RecallHistoryAvailability{true,false},
			RecallHistoryAvailability{true,true}, RecallHistoryAvailability{false,true} })
		{
			RecallChromeState state;
			state=ApplyRecallChromeEvent(state,RecallChromeEvent::Availability,availability);
			state=ApplyRecallChromeEvent(state,RecallChromeEvent::IdleElapsed);
			for(const bool redo : { false,true })
			{
				auto held=ApplyRecallChromeCommandResult(state,redo,availability,true);
				held=ApplyRecallChromeEvent(held,RecallChromeEvent::Availability,{});
				for(const double elapsed : {0.0,2.99,3.0,5.0})
				{
					const auto unhidden=ResolveRecallChrome(held);
					const auto hidden=ResolveRecallChrome(held,true);
					expect(!hidden.mainUndoVisible && !hidden.mainRedoVisible && !hidden.popupOpen,
						"empty Selection hides protected and pending history before and after its timer");
					expect(hidden.undoExpanded==unhidden.undoExpanded && hidden.redoExpanded==unhidden.redoExpanded
						&& hidden.undoEnabled==unhidden.undoEnabled && hidden.redoEnabled==unhidden.redoEnabled,
						"compact projection keeps command availability and protected size identity");
					const auto restored=ResolveRecallChrome(held,false);
					expect(restored.mainUndoVisible==unhidden.mainUndoVisible
						&& restored.mainRedoVisible==unhidden.mainRedoVisible && restored.popupOpen==unhidden.popupOpen,
						"leaving empty Selection recovers the preserved history view");
					if(RecallChromeIdleElapsed(held,elapsed))
						held=ApplyRecallChromeEvent(held,RecallChromeEvent::IdleElapsed);
				}
			}
		}
	}
	{
		// 四类主栏按钮和历史弹窗共用透明度，用真实动画覆盖反向和重复目标收敛。
		UiPctClass opacity(1.0);
		const auto advance = [&] { return UiAdvanceAnimation(opacity, { 0.05, 1, true, false }); };
		const auto target = [&](bool enabled) { opacity.SetTar(enabled ? 1.0 : ButtonDisabledContentOpacity); };
		target(false);
		advance();
		expect(opacity.tar == ButtonDisabledContentOpacity && opacity.val < 1.0
			&& opacity.val > ButtonDisabledContentOpacity, "disabled animation has a real intermediate opacity");
		const auto middle = opacity.val.load();
		target(true);
		expect(opacity.val == middle && opacity.startV == middle && opacity.tar == 1.0,
			"re-enabling reverses opacity continuously from the displayed opacity");
		for (int frame = 0; frame < 10; ++frame) { target(true); advance(); }
		expect(opacity.val == 1.0 && opacity.IsSame(), "repeated enabled targets converge to full opacity");
		for (int frame = 0; frame < 10; ++frame) { target(false); advance(); }
		expect(opacity.val == ButtonDisabledContentOpacity && opacity.IsSame(),
			"repeated disabled targets converge to unified gray without animation resets");
	}

	{
		// Headless 不编译 D2D 面板，源级检查真实 Advance 没有绕过可测状态策略。
		namespace fs = std::filesystem;
		const fs::path relative = "Inkeys/Inkeys/UI/Bar/Bar.RecallAttribute.cpp";
		fs::path source = fs::path(__FILE__).parent_path().parent_path().parent_path() / relative;
		if (!fs::exists(source))
		{
			for (auto root = fs::current_path(); !root.empty(); root = root.parent_path())
			{
				if (fs::exists(root / relative)) { source = root / relative; break; }
				if (root == root.parent_path()) break;
			}
		}
		std::ifstream file(source, std::ios::binary);
		const std::string code((std::istreambuf_iterator<char>(file)), {});
		const auto begin = code.find("bool BarRecallAttributePanel::Advance(");
		const auto end = code.find("void BarRecallAttributePanel::Draw(", begin);
		expect(begin != std::string::npos && end != std::string::npos,
			"production Recall panel source is available for its wiring contract");
		if (begin != std::string::npos && end != std::string::npos)
		{
			const auto advance = code.substr(begin, end - begin);
			expect(advance.find("const RecallChromeView& chrome") != std::string::npos
				&& advance.find("owner.RecallChromeView()") == std::string::npos,
				"production panel consumes the frame chrome snapshot without rereading newer global history");
			expect(advance.find("chrome.redoExpanded ? BarButtonPresetEnum::Redo : BarButtonPresetEnum::Recall") != std::string::npos
				&& advance.find("!anchorVisible") != std::string::npos
				&& advance.find("anchor->button.Inherit(") != std::string::npos
				&& advance.find("currentInput.anchor = { anchor->button.inhX") != std::string::npos,
				"production panel tests visibility and positions geometry from the selected undo or redo anchor");
			expect(advance.find("recallPreset") == std::string::npos
				&& advance.find("chrome.popupOpen && !shouldClose") != std::string::npos,
				"hiding main undo during redo expansion cannot close popup undo");
			expect(advance.find("commandPreset = showsRedo ? BarButtonPresetEnum::Redo : BarButtonPresetEnum::Recall") != std::string::npos
				&& advance.find("iconResource = showsRedo ? L\"barRedo\" : L\"barRecall\"") != std::string::npos
				&& advance.find("label = showsRedo ? RedoButtonLabel() : UndoButtonLabel()") != std::string::npos
				&& advance.find("b.preset = commandPreset") != std::string::npos
				&& advance.find("b.icon.InitializationFromResource(L\"UI\", iconResource)") != std::string::npos
				&& advance.find("b.name.SetStringImmediate(label)") != std::string::npos,
				"popup command identity commits its matching SVG and label together without showing the previous action");
			auto compactAdvance = advance;
			std::erase_if(compactAdvance, [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
			expect(compactAdvance.find("RetargetButtonInteractionVisual(owner.barStyle.darkStyle,b,presented,commandEnabled,false") != std::string::npos
				&& advance.find("ResolveRecallCommandContentColor") == std::string::npos,
				"popup uses the same theme and disabled opacity as Clear and Freeze");
			// 内容推进已移入经过运行时测试的公共按钮函数，属性面板只负责传入当帧上下文。
			expect(compactAdvance.find("AdvanceButtonVisual(b,buttonFrame)") != std::string::npos
				&& compactAdvance.find("changed_|=advanced.changed;active_|=advanced.active") != std::string::npos,
				"production popup delegates content advancement and continued frames to the shared button runtime");
		}
		// 源级合同仅补充真实Bar回归：主栏派生唯一应用，业务事件不能再写有效属性。
		std::ifstream buttonFile(source.parent_path() / "Bar.Button.cpp", std::ios::binary);
		const std::string buttons((std::istreambuf_iterator<char>(buttonFile)), {});
		const auto projectionBegin = buttons.find("void BarButtonSetClass::ApplyMainPresentationLocked(");
		const auto projectionEnd = buttons.find("void BarButtonSetClass::UpdateDrawButtonStyle(", projectionBegin);
		expect(projectionBegin != std::string::npos && projectionEnd != std::string::npos,
			"production unified main-button projection is available");
		if (projectionBegin != std::string::npos && projectionEnd != std::string::npos)
		{
			const auto projection = buttons.substr(projectionBegin, projectionEnd - projectionBegin);
			expect(projection.find("button->size = size;") != std::string::npos
				&& projection.find("button->hide = hide;") != std::string::npos
				&& projection.find("owner_.RecallChromeView(compactSelection)") != std::string::npos,
				"final grids and visibility share the same compact Selection and history inputs");
		}
		const auto eventsBegin = buttons.find("void BarUISetClass::NoteRecallHistoryAvailability(");
		const auto eventsEnd = buttons.find("namespace Inkeys::UI::Bar", eventsBegin);
		expect(eventsBegin != std::string::npos && eventsEnd != std::string::npos
			&& buttons.substr(eventsBegin, eventsEnd-eventsBegin).find("->size =") == std::string::npos
			&& buttons.substr(eventsBegin, eventsEnd-eventsBegin).find("->hide =") == std::string::npos
			&& buttons.find("ApplyRecallChromeVisualsLocked") == std::string::npos,
			"history notifications and idle expiry only update business state, never main-button grids");
		const auto loadBegin = buttons.find("void BarButtonSetClass::Load()");
		const auto loadEnd = buttons.find("void BarButtonSetClass::ResetIconCaches()", loadBegin);
		expect(loadBegin != std::string::npos && loadEnd != std::string::npos
			&& buttons.substr(loadBegin, loadEnd - loadBegin).find("ApplyMainPresentationLocked(GetBarWorkspaceStateModeSnapshot(owner_.policy.TrimForWhiteboard()))") != std::string::npos,
			"component Load ends with the same final projection");
		std::ifstream renderFile(source.parent_path()/"Bar.RenderLoop.cpp",std::ios::binary);
		const std::string rendering((std::istreambuf_iterator<char>(renderFile)),{});
		// 主栏批次决策与目标写入已抽到共享分区 MainContent，真实主栏在原位置调用。
		std::ifstream contentFile(source.parent_path()/"Bar.MainContent.cpp",std::ios::binary);
		const std::string mainContent((std::istreambuf_iterator<char>(contentFile)),{});
		const auto frameBegin = rendering.find("BarRenderLoopCoordinator::RenderFrame(");
		const auto due = rendering.find("frame.recallIdleDismissed = owner_.AdvanceRecallChromeIdle(0.0)", frameBegin);
		const auto submit = rendering.find("SubmitTargetsAndLayout(state, frame)", frameBegin);
		const std::string batchPrefix = "Inkeys::UI::Bar::ResolveMainBarBatch(state.mainBarBatch, {";
		const auto batchCall = rendering.find(batchPrefix);
		// 批次调用的首个实参必须是本帧布局快照（跳过换行与缩进）。
		const auto batchArgs = batchCall == std::string::npos ? std::string::npos
			: rendering.find_first_not_of(" \t\r\n", batchCall + batchPrefix.size());
		expect(due != std::string::npos && due < submit
			&& rendering.find("owner_.AdvanceRecallChromeIdle(animationDtSeconds)") == std::string::npos
			&& batchArgs != std::string::npos
			&& rendering.compare(batchArgs, 33, "layoutSnapshot, layoutTotalWidth,") == 0
			&& mainContent.find("input.layout != state.layout.value()") != std::string::npos,
			"idle settlement precedes target scanning and equal-width geometry invalidates the main layout batch");
		expect(rendering.find("frame.recallChrome = owner_.RecallChromeView()") != std::string::npos
			&& rendering.find("frame.recallAnchorVisible = recallAnchor && recallAnchor->IsVisible()") != std::string::npos
			&& rendering.find("const auto& recallChrome = frame.recallChrome") != std::string::npos
			&& rendering.find("owner_.recallAttribute.Advance(owner_, frame.recallChrome, frame.recallAnchorVisible") != std::string::npos,
			"main colors and popup share the history and anchor gate captured by the frame projection");
		const auto submitBegin = rendering.find("void BarRenderLoopCoordinator::SubmitTargetsAndLayout(");
		const auto presentationLock = rendering.find("unique_lock presentationLock(", submitBegin);
		const auto presentationUnlock = rendering.find("presentationLock.unlock()", presentationLock);
		const auto closePicker = rendering.find("CloseColorPicker(true)", submitBegin);
		const auto closeSlider = rendering.find("CloseThicknessSlider(true)", submitBegin);
		expect(submitBegin != std::string::npos && presentationLock != std::string::npos
			&& presentationUnlock != std::string::npos && closePicker < presentationLock && closeSlider < presentationLock
			&& rendering.substr(presentationLock, presentationUnlock - presentationLock).find("CloseColorPicker(") == std::string::npos
			&& rendering.substr(presentationLock, presentationUnlock - presentationLock).find("CloseThicknessSlider(") == std::string::npos,
			"capture cancellation that synchronously calls the window owner stays outside the main presentation lock");
		expect(rendering.find("Inkeys::UI::Bar::ApplyMainBarButtonTargets(frame.mainButtons,")!=std::string::npos
			&& mainContent.find("AnchorHiddenBarButton(buttons, preset(hidden), preset(preferred),")!=std::string::npos
			&& mainContent.find("AnchorHiddenButton(BarButtonPresetEnum::Pierce, BarButtonPresetEnum::Freeze)")!=std::string::npos,
			"production main-bar layout advances the shared Pierce-to-Freeze hidden anchor");
		// 验证实际内容入口的提交/缓存链，防止目标正确但绘制仍消费旧 val。
		std::ifstream uiFile(source.parent_path().parent_path() / "UI3" / "UI3.Primitive.cpp", std::ios::binary);
		const std::string ui((std::istreambuf_iterator<char>(uiFile)), {});
		expect(!ui.empty(), "production SVG and Word source is available for its commit contract");
		const auto section = [&](const char* start, const char* next)
		{
			const auto first = ui.find(start);
			if (first == std::string::npos) return std::string{};
			const auto last = ui.find(next, first);
			return last == std::string::npos ? std::string{} : ui.substr(first, last - first);
		};
		const auto svgImmediate = section("void UiSVGClass::InitializationFromString(", "void UiSVGClass::InitializationFromResource(");
		const auto svgCommit = section("void UiSVGClass::ApplyContentDirect(", "bool UiSVGClass::CacheBitmap(");
		const auto wordImmediate = section("bool UiWordClass::SetStringImmediate(", "bool UiWordClass::AdvanceContentTransition(");
		expect(svgImmediate.find("CancelContentTransition()") != std::string::npos
			&& svgImmediate.find("ApplyContentDirect(valT)") != std::string::npos
			&& svgCommit.find("svg.Initialization(valT)") != std::string::npos
			&& svgCommit.find("ResetCache()") != std::string::npos,
			"production immediate SVG cancels stale keyframes, commits the rendered value and invalidates its old bitmap");
		expect(wordImmediate.find("ApplyImmediateContentUpdate(") != std::string::npos
			&& wordImmediate.find("content.Initialization(contentT)") != std::string::npos
			&& wordImmediate.find("transitionContent.Initialization(contentT)") != std::string::npos,
			"production immediate Word shares the tested transaction and commits both rendered and pending strings");
	}

	std::cout << "[RecallAttribute] failures=" << failures << '\n';
	return failures;
}

INKEYS_SUITE("recall-attribute", "[pure][bar]", RunRecallAttributeTests);
