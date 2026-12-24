#include <algorithm>
#include "../support/Record.h"
#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

import Inkeys.UI.Bar.PanelLayoutModel;

int RunPanelLayoutModelTests()
{
	using namespace Inkeys::UI::Bar;
	int failures = 0;
	const auto expect = [&](bool ok, const char* message, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(ok, message, where);
		if (!ok) { ++failures; std::cerr << "[PanelLayout] " << message << '\n'; }
	};
	const std::size_t counts[]{12, 5, 4, 4, 3, 3, 17, 6, 12, 3, 3};
	static_assert(sizeof(counts) / sizeof(counts[0]) == static_cast<std::size_t>(PanelListId::Count));
	for (std::size_t i = 0; i < static_cast<std::size_t>(PanelListId::Count); ++i)
	{
		const auto id = static_cast<PanelListId>(i);
		const auto defaults = DefaultList(id);
		expect(defaults.size() == counts[i], "default list length");
		if (defaults.size() < 2) continue;
		auto reordered = defaults;
		std::reverse(reordered.begin(), reordered.end());
		const auto valid = Normalize(id, reordered);
		expect(!valid.changed && valid.list == reordered, "valid permutation preserves order");
		auto missing = defaults;
		missing.pop_back();
		auto duplicate = defaults;
		duplicate.back() = duplicate.front();
		auto unknown = defaults;
		unknown.back() = "Unknown";
		for (const auto* invalid : {&missing, &duplicate, &unknown})
		{
			const auto repaired = Normalize(id, *invalid);
			expect(repaired.changed && repaired.list == defaults, "invalid list resets to defaults");
		}
		expect(!CanPlaceOnMainBar(id), "panel item keys cannot be placed on the main bar");
	}
	auto wrongPage = DefaultList(PanelListId::GeometryRegular);
	wrongPage.front() = DefaultList(PanelListId::GeometrySolid).front();
	const auto repaired = Normalize(PanelListId::GeometryRegular, wrongPage);
	expect(repaired.changed && repaired.list == DefaultList(PanelListId::GeometryRegular),
		"a shape from another page resets the receiving list");

	auto actions = DefaultList(PanelListId::EraserActions);
	expect(actions == PanelList{"Clear", "Automatic", "Palm"}, "eraser actions no longer contain the movable divider");
	// 旧配置中的可移动分割线去掉后保留其余顺序，并标记为有改动。
	const auto legacy = Normalize(PanelListId::EraserActions, {"Palm", "Divider", "Clear", "Automatic"});
	expect(legacy.changed && legacy.list == PanelList{"Palm", "Clear", "Automatic"},
		"legacy divider is stripped while the remaining order is kept");
	expect(!Normalize(PanelListId::EraserActions, {"Palm", "Clear", "Automatic"}).changed, "current eraser actions stay unchanged");
	expect(Move(actions, 0, 2) && actions == PanelList{"Automatic", "Palm", "Clear"},
		"move to the last index");
	expect(Move(actions, 2, 0) && actions == DefaultList(PanelListId::EraserActions), "move back to the first index");
	const auto original = actions;
	expect(!Move(actions, actions.size(), 0) && !Move(actions, 0, actions.size())
		&& !Move(actions, 1, 1) && actions == original, "invalid and same-index moves preserve order");

	// 交换两个可见动作时，跳过的动作仍留在原下标。
	expect(Swap(actions, 0, 2) && actions == PanelList{"Palm", "Automatic", "Clear"},
		"swap preserves intervening entries");
	expect(Swap(actions, 2, 0) && actions == original, "swap restores original order");
	PanelList empty;
	expect(!Swap(actions, actions.size(), 0) && !Swap(actions, 0, actions.size())
		&& !Swap(actions, 1, 1) && actions == original && !Swap(empty, 0, 0),
		"invalid and same-index swaps preserve order");
	return failures;
}

INKEYS_SUITE("panel-layout-model", "[pure][bar]", RunPanelLayoutModelTests);
