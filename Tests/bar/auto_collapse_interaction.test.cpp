#include <iostream>
#include <optional>
#include "../support/Record.h"

import Inkeys.UI.Bar.AutoCollapse;

int RunAutoCollapseInteractionTests()
{
	using namespace Inkeys::UI::Bar;
	int failures = 0;
	auto check = [&](bool value, const char* label, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(value, label, where);
		if (!value) { ++failures; std::cerr << "[AutoCollapseInteraction] " << label << '\n'; }
	};
	{
		BarStowAutomation stow;
		stow.Sync(false);
		check(!stow.StowsOnStroke(1000), "startup never stows on a stroke");
		stow.Toggled(true, false, 1000);
		check(stow.WaitingForOutside() && !stow.PointerEnters(10, 10, true), "tab sliding away under the cursor is not an entry");
		check(!stow.PointerEnters(50, 50, false) && !stow.PointerEnters(50, 50, true), "tab sweeping over a parked cursor is not an entry");
		check(stow.PointerEnters(51, 50, true), "a single sample inside the half circle expands");
		stow.Toggled(false, true, 10000);
		check(!stow.LeaveDeadline(10000, true, true), "no countdown while the cursor stays");
		check(stow.LeaveDeadline(11000, true, false) == 14000u && stow.LeaveDeadline(13999, true, false) == 14000u, "three seconds outside");
		check(!stow.LeaveDeadline(13999, true, true) && stow.LeaveDeadline(14500, true, false) == 17500u, "returning restarts the countdown");
		check(!stow.LeaveDeadline(17500, false, false), "disabled option never counts down");
		check(stow.StowsOnStroke(70000) && !stow.StowsOnStroke(70001), "strokes stow within one minute of a hover expansion");
		check(!stow.StowsOnStroke(9999), "strokes accepted before the expansion are ignored");
		check(!stow.ConfirmByPress(10501), "late press is an ordinary click");
		stow.Toggled(true, false, 20000);
		stow.Toggled(false, true, 21000);
		check(stow.ConfirmByPress(21400) && !stow.LeaveDeadline(30000, true, false) && !stow.ConfirmByPress(21401),
			"pressing right after a hover expansion pins it like a click");
		check(stow.StowsOnStroke(81000), "a confirmed expansion still stows on strokes");
		stow.Sync(true); stow.Sync(false);
		check(!stow.StowsOnStroke(21500), "expansion by a scene change is not a user expansion");
	}
	OutsideCollapsePending pending;
	check(!pending.Take(1000, 1, true), "idle does not collapse");
	pending.Arm(1000, 1);
	check(!pending.Take(1099, 1, true), "outside click waits 100ms");
	check(pending.Take(1100, 1, true), "deadline collapses once");
	check(!pending.Take(1101, 1, true), "deadline is consumed");
	pending.Arm(2000, 2);
	pending.Cancel();
	check(!pending.Take(2200, 2, true), "own-window down cancels pending click");
	pending.Arm(3000, 3);
	check(!pending.Take(3200, 4, true), "mode dock workspace policy or input revision rejects old candidate");
	check(!pending.Take(3201, 3, true), "ABA does not revive cancelled candidate");
	pending.Arm(4000, 5);
	check(!pending.Take(4100, 5, false), "disabled policy cancels pending click");
	check(!pending.Take(4200, 5, true), "reenable does not replay old click");
	pending.Arm(5000, 6);
	pending.Arm(5050, 6);
	check(!pending.Take(5100, 6, true) && pending.Take(5150, 6, true),
		"new outside click replaces previous deadline");

	for (const int policy : { 0, 1, 2 })
	{
		DragCollapseGate gate;
		check(!gate.Take(policy, BarBottomDockMode::Floating, false), "down and click slop never trigger drag collapse");
		const bool bottom = gate.Take(policy, BarBottomDockMode::BottomDocked, true);
		check(bottom == (policy == 2), "centered/free bottom use same policy");
		const bool floating = gate.Take(policy, BarBottomDockMode::Floating, true);
		check(floating == (policy == 1), "non-bottom policy triggers after real detachment");
		check(!gate.Take(policy, BarBottomDockMode::Floating, true), "one drag never folds twice");
	}
	DragCollapseGate changedPolicy;
	check(!changedPolicy.Take(0, BarBottomDockMode::Floating, true)
		&& changedPolicy.Take(2, BarBottomDockMode::Floating, true),
		"policy change applies to subsequent actual drag input");
	return failures;
}

INKEYS_SUITE("auto-collapse-interaction", "[pure][bar]", RunAutoCollapseInteractionTests);
