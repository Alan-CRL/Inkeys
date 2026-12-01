#include <d2d1.h>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

import Inkeys.UI.UI3.DragSession;
import Inkeys.Other.Config;
import Inkeys.UI.Bar.PanelLayoutModel;
#include "../Inkeys/Inkeys/UI/Setting/Setting.ComponentEditor.h"

int RunDragSessionTests()
{
	using namespace Inkeys::UI::UI3;
	using Result = DragSession::ReleaseResult;
	int failures = 0;
	auto check = [&](bool ok, const char *name) {
		if (!ok)
		{
			std::cerr << "FAIL drag session " << name << '\n';
			++failures;
		}
	};
	for (auto kind : {DragPointerKind::Mouse, DragPointerKind::Touch, DragPointerKind::Pen})
	{
		DragSession drag;
		const float threshold = kind == DragPointerKind::Mouse ? 8.f : 20.f;
		drag.Press(1, kind, {0, 0}, {7}, 2);
		drag.Press(2, kind, {5, 6}, {9}, 2);
		check(!drag.Move(2, {100, 0}) && drag.Point().x == 0 && drag.Payload().token == 7 &&
				  drag.Release(2, {100, 0}) == Result::None,
			  "other contact");
		check(!drag.Move(1, {threshold - 1, 0}) && drag.Release(1, {threshold - 1, 0}) == Result::Click, "click");
		drag.Press(1, kind, {0, 0}, {7}, 2);
		check(drag.Move(1, {threshold, 0}) && !drag.Move(1, {threshold + 1, 0}) &&
				  drag.Release(1, {threshold, 0}) == Result::Drop,
			  "threshold");
		drag.BeginDragging(2, kind, {3, 4}, {9});
		check(drag.Phase() == DragPhase::Dragging && drag.Origin().y == 4 && drag.PointerId() == 2, "external");
		drag.Cancel();
		check(drag.Release(2, {3, 4}) == Result::None && drag.Phase() == DragPhase::Idle, "cancel");
	}
	using namespace Inkeys;
	using namespace Inkeys::UI::Bar;
	using namespace Inkeys::UI::Setting::ComponentEditor;
	auto model = Reset();
	BarLayoutCatalog catalog;
	const std::string component = BarComponentId::Explorer;
	catalog[component] = {Segment::B1, BarButtonSizeKind::TwoTwo, true, true};
	catalog[BarButtonId::UserDivider] = {Segment::A1, BarButtonSizeKind::OneTwo, true, true};
	check(ResolveDrop(model, Position{Segment::A1, 0}, catalog, false, false, false, {{Segment::B1, 0}}).action ==
			  DropAction::NotAllowed,
		  "fixed zone");
	check(ResolveDrop(model, std::string_view(component), catalog, false, false, false, {{Segment::A1, 0}}).action ==
			  DropAction::CancelAdd,
		  "component zone");
	auto allowed = ResolveDrop(model, std::string_view(BarButtonId::UserDivider), catalog, false, false, false,
							   {{Segment::More, 0}, {Segment::A1, 0}});
	auto divided = allowed.gap ? Insert(model, BarButtonId::UserDivider, *allowed.gap, catalog) : std::nullopt;
	check(divided && (*divided)[Segment::A1].front().Id == BarButtonId::UserDivider, "first allowed gap");
	// 空 B1 的插入缝和 More 的命中有重叠，More 拒绝后仍应考虑 B1 的缝。
	const auto dividerAtMoreEdge = ResolveDrop(model, std::string_view(BarButtonId::UserDivider),
		catalog, false, false, true, {{Segment::B1, 0}});
	check(dividerAtMoreEdge.action == DropAction::Insert && dividerAtMoreEdge.gap
		&& dividerAtMoreEdge.gap->segment == Segment::B1 && dividerAtMoreEdge.gap->index == 0,
		"divider at More edge");
	const auto fixedAtMoreEdge = ResolveDrop(model, Position{Segment::A2, 0},
		catalog, false, false, true, {{Segment::A2, 1}});
	check(fixedAtMoreEdge.action == DropAction::NotAllowed && !fixedAtMoreEdge.gap, "fixed A2 at More edge");
	const auto dividerAtA2Edge = ResolveDrop(model, std::string_view(BarButtonId::UserDivider),
		catalog, false, false, true, {{Segment::A2, 0}});
	check(dividerAtA2Edge.action == DropAction::CancelAdd && !dividerAtA2Edge.gap, "divider needs B1 at More edge");
	check(divided && ResolveDrop(*divided, Position{Segment::A1, 0}, catalog, false, false, true, {{Segment::B1, 0}}).action
		== DropAction::Insert, "existing divider at More edge");
	auto store = ResolveDrop(model, std::string_view(component), catalog, false, false, true, {});
	auto stored = store.gap ? Insert(model, component, *store.gap, catalog) : std::nullopt;
	check(store.action == DropAction::Store && stored && (*stored)[Segment::More].back().Id == component,
		  "append to more");
	const auto before = model;
	auto cancel = ResolveDrop(model, std::string_view(component), catalog, true, false, false, {});
	check(cancel.action == DropAction::CancelAdd && !cancel.gap && before == model, "discard external");
	check(ResolveDrop(model, Position{Segment::More, 0}, catalog, true, false, false, {}).action == DropAction::NotAllowed,
		  "retain settings");
	const auto loaded = stored ? Insert(*stored, component, {Segment::B1, 0}, catalog) : std::nullopt;
	if (loaded)
	{
		const Position item{Segment::B1, 0}, fixed{Segment::A1, 0}, fixedA2{Segment::A2, 0};
		const Position setting{Segment::More, 0}, storedItem{Segment::More, 1};
		auto resolve = [&](const ItemSource& source, bool trash, bool outside, bool more,
			const std::vector<Position>& gaps) { return ResolveDrop(*loaded, source, catalog, trash, outside, more, gaps); };
		check(resolve(storedItem, false, false, false, {{Segment::B1, 1}}).action == DropAction::Insert,
			"removable main gap");
		check(resolve(item, false, false, true, {{Segment::B1, 1}}).action == DropAction::Store,
			"removable More priority");
		const auto trashDrop = resolve(item, true, false, true, {{Segment::B1, 1}});
		check(trashDrop.action == DropAction::Delete && !trashDrop.gap, "removable trash priority");
		const auto outside = resolve(storedItem, false, true, false, {});
		check(outside.action == DropAction::Delete && !outside.gap, "removable outside preview");
		check(resolve(item, false, false, false, {{Segment::A2, 0}}).action == DropAction::Invalid,
			"removable invalid inside preview");
		check(resolve(fixed, false, false, false, {{Segment::A1, 1}}).action == DropAction::Insert,
			"fixed original region");
		check(resolve(fixedA2, true, false, false, {{Segment::A2, 1}}).action == DropAction::NotAllowed,
			"fixed A2 over trash");
		check(resolve(fixed, false, true, false, {}).action == DropAction::NotAllowed, "fixed outside preview");
		check(resolve(setting, false, false, false, {{Segment::A1, 0}}).action == DropAction::NotAllowed,
			"settings invalid region");
		check(resolve(setting, false, false, false, {{Segment::B1, 0}}).action == DropAction::Insert,
			"settings from More to B1");
		check(resolve(std::string_view(component), false, false, false, {{Segment::B1, 1}}).action == DropAction::Insert,
			"library main gap");
		check(resolve(std::string_view(component), false, true, true, {{Segment::B1, 1}}).action == DropAction::CancelAdd,
			"library outside preview");
		// 指针压在条目上：预览项合法则交换，否则沿用原判定；库项就近插入到合法缝。
		auto over = [&](const ItemSource& source, Position target, const std::vector<Position>& nearGaps = {})
		{ return ResolveDrop(*loaded, source, catalog, false, false, false, {}, target, nearGaps); };
		const auto swapped = over(item, storedItem);
		const auto swapModel = swapped.gap ? Swap(*loaded, item, *swapped.gap, catalog) : std::nullopt;
		check(swapped.action == DropAction::Swap && swapModel
			&& (*swapModel)[Segment::B1][0].Id == (*loaded)[Segment::More][1].Id
			&& (*swapModel)[Segment::More][1].Id == (*loaded)[Segment::B1][0].Id, "swap B1 with More item");
		check(over(fixed, {Segment::A1, 1}).action == DropAction::Swap, "swap fixed items within A1");
		check(over(fixed, item).action == DropAction::NotAllowed, "fixed cannot swap into B1");
		check(over(setting, item).action == DropAction::Swap, "settings swaps with a component");
		check(!Swap(*loaded, item, item, catalog), "swap needs two items");
		const auto nearInsert = over(std::string_view(component), item, {{Segment::A2, 0}, {Segment::B1, 1}});
		check(nearInsert.action == DropAction::Insert && nearInsert.gap && nearInsert.gap->segment == Segment::B1
			&& nearInsert.gap->index == 1, "library over item inserts at nearest legal gap");
		check(over(std::string_view(component), fixed, {{Segment::A1, 0}}).action == DropAction::CancelAdd,
			"library over item without legal gap");
	}
	else check(false, "drop fixture has a component in each region");

	PanelLayoutValues panelValues;
	const auto shapes = PanelListId::GeometryRegular;
	const auto otherPage = PanelListId::GeometrySolid;
	panelValues[shapes] = DefaultList(shapes);
	panelValues[otherPage] = DefaultList(otherPage);
	const auto panelBefore = panelValues;
	const PanelItemRef panelSource{shapes, 1}, panelItem{shapes, 2}, foreignItem{otherPage, 1};
	const PanelItemRef panelEnd{shapes, panelValues[shapes].size()};
	const PanelItemRef invalidGap{shapes, panelEnd.index + 1};
	const auto inserted = ResolvePanelDrop(panelValues, panelSource, false, false, {panelEnd}, panelItem);
	check(inserted.action == DropAction::Insert && inserted.gap && *inserted.gap == panelEnd,
		"panel end gap takes precedence over same-list item");
	const auto originalGap = ResolvePanelDrop(panelValues, panelSource, false, false, {panelSource});
	check(originalGap.action == DropAction::Insert && originalGap.gap && *originalGap.gap == panelSource,
		"panel origin gap keeps insert feedback");
	const auto panelSwap = ResolvePanelDrop(panelValues, panelSource, false, false, {}, panelItem);
	check(panelSwap.action == DropAction::Swap && panelSwap.gap && *panelSwap.gap == panelItem,
		"panel swaps over another item from the same list");
	const auto notAllowed = [](const PanelDropTarget& drop)
	{
		return drop.action == DropAction::NotAllowed && !drop.gap;
	};
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, true, false, {panelEnd}, panelItem)),
		"panel trash takes precedence");
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, false, true, {panelEnd}, panelItem)),
		"panel outside preview takes precedence");
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, false, false, {})),
		"panel surface or main bar has no panel target");
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, false, false, {foreignItem})),
		"panel cannot insert in another shape page");
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, false, false, {panelEnd}, foreignItem)),
		"panel cannot drop over another shape page even when a same-list gap overlaps");
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, false, false, {invalidGap})),
		"panel gap index beyond list end");
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, false, false, {}, panelEnd)),
		"panel end is a gap and cannot be a swap item");
	check(notAllowed(ResolvePanelDrop(panelValues, panelSource, false, false, {}, panelSource)),
		"panel cannot swap an item with itself");
	check(notAllowed(ResolvePanelDrop(panelValues, panelEnd, false, false, {panelEnd})),
		"panel source index at list end");
	check(notAllowed(ResolvePanelDrop(panelValues, {PanelListId::Count, 0}, false, false, {panelEnd})),
		"panel invalid source list");
	check(panelValues == panelBefore, "panel resolution preserves the layout snapshot");

	const auto actions = PanelListId::EraserActions;
	panelValues[actions] = {"Automatic", "Clear", "Divider", "Palm"};
	auto& compactActions = panelValues[actions];
	const PanelItemRef palm{actions, 3}, firstAction{actions, 0};
	const auto compactInsert = ResolvePanelDrop(panelValues, palm, false, false, {firstAction});
	check(compactInsert.action == DropAction::Insert && compactInsert.gap
		&& ApplyPanelDropOrder(compactActions, palm, *compactInsert.gap, compactInsert.action, true)
		&& compactActions == PanelList{"Palm", "Clear", "Automatic", "Divider"},
		"compact insert preserves Clear between visible slots");
	const PanelItemRef lastAction{actions, 2}, firstGap{actions, 0};
	const auto edgeInsert = ResolvePanelDrop(panelValues, lastAction, false, false, {firstGap});
	check(edgeInsert.action == DropAction::Insert && edgeInsert.gap
		&& ApplyPanelDropOrder(compactActions, lastAction, *edgeInsert.gap, edgeInsert.action, true)
		&& compactActions == PanelList{"Automatic", "Clear", "Palm", "Divider"},
		"compact insert also preserves the omitted edge divider slot");

	const auto capsule = TrashBounds({0, 0, 400, 240}, 154, 170, 36);
	check(capsule.left == 115 && capsule.right == 285 && capsule.top == 179 && capsule.bottom == 215,
		"trash centered in lower reserve");
	const auto narrow = TrashBounds({0, 0, 90, 150}, 130, 170, 36);
	check(narrow.left == 0 && narrow.right == 90 && narrow.top == 130 && narrow.bottom == 150,
		"trash fits narrow preview");
	return failures;
}
