#include <algorithm>
#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

import Inkeys.UI.Bar.PanelLayoutModel;

int RunPanelLayoutModelTests()
{
	using namespace Inkeys::UI::Bar;
	int failures = 0;
	const auto expect = [&](bool ok, const char* message)
	{
		if (!ok) { ++failures; std::cerr << "[PanelLayout] " << message << '\n'; }
	};
	const std::size_t counts[]{12, 5, 4, 4, 3, 3, 17, 6, 12, 3, 4};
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
	expect(Move(actions, 0, 3) && actions == PanelList{"Divider", "Automatic", "Palm", "Clear"},
		"move to the last index");
	expect(Move(actions, 3, 0) && actions == DefaultList(PanelListId::EraserActions), "move back to the first index");
	const auto original = actions;
	expect(!Move(actions, actions.size(), 0) && !Move(actions, 0, actions.size())
		&& !Move(actions, 1, 1) && actions == original, "invalid and same-index moves preserve order");

	// 交换两个可见动作时，跳过的动作仍留在原下标。
	expect(Swap(actions, 1, 3) && actions == PanelList{"Clear", "Palm", "Automatic", "Divider"},
		"swap preserves intervening and leading entries");
	expect(Swap(actions, 3, 1) && actions == original, "swap restores original order");
	PanelList empty;
	expect(!Swap(actions, actions.size(), 0) && !Swap(actions, 0, actions.size())
		&& !Swap(actions, 1, 1) && actions == original && !Swap(empty, 0, 0),
		"invalid and same-index swaps preserve order");
	return failures;
}
