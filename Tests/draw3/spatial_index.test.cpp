#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <string>
#include "../support/Record.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <random>
#include <set>
#include <vector>
#include <windows.h>

import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;

namespace
{
	using namespace Inkeys::Drawing::Draw3;

	struct Checks
	{
		int failures = 0;

		void operator()(bool condition, const char* name, int caseIndex = -1,
			std::source_location where = std::source_location::current())
		{
			(void)Inkeys::Testing::Record(condition, caseIndex < 0 ? std::string(name) : std::string(name) + " (case " + std::to_string(caseIndex) + ")", where);
			if (condition) return;
			++failures;
			std::cerr << "FAIL " << name;
			if (caseIndex >= 0) std::cerr << " (case " << caseIndex << ')';
			std::cerr << '\n';
		}
	};

	InkStroke Pen(float x0, float y0, float x1, float y1, float width = 4.0f)
	{
		return InkStroke({}, { { x0, y0, width }, { x1, y1, width } });
	}

	std::optional<RenderItemId> Append(CanvasRuntimeHistory& history, size_t strokeIndex, const InkStroke& stroke)
	{
		auto footprint = BuildStrokeTileFootprint(stroke);
		if (!footprint) return std::nullopt;
		return history.AppendStroke(strokeIndex, std::move(*footprint));
	}

	std::vector<uint32_t> Indices(const std::vector<RenderItemId>& ids)
	{
		std::vector<uint32_t> result;
		for (const RenderItemId id : ids) result.push_back(id.index);
		return result;
	}

	// 暴力参照：足迹 256 瓦片与查询区域覆盖的瓦片相交即为候选。
	std::vector<uint32_t> BruteForce(const CanvasRuntimeHistory& history, InkPixelBounds region, bool visibleOnly)
	{
		const auto tileFloor = [](float value) { return static_cast<int32_t>(std::floor(value / 256.0f)); };
		const int32_t firstX = tileFloor(region.left), lastX = tileFloor(std::nextafter(region.right, region.left));
		const int32_t firstY = tileFloor(region.top), lastY = tileFloor(std::nextafter(region.bottom, region.top));
		std::vector<uint32_t> result;
		const std::vector<uint32_t> redo = history.RedoIndices();
		for (const RenderItemState& item : history.Items())
		{
			if (visibleOnly && !item.visible) continue;
			// All 只附带待重做项，被丢弃的 redo 分支不返回。
			if (!item.visible && std::find(redo.begin(), redo.end(), item.id.index) == redo.end()) continue;
			const bool hit = item.boundsLimitedToViewport || std::any_of(item.compositionTiles.begin(),
				item.compositionTiles.end(), [&](SignedTileCoordinate tile)
				{
					return tile.x >= firstX && tile.x <= lastX && tile.y >= firstY && tile.y <= lastY;
				});
			if (hit) result.push_back(item.id.index);
		}
		return result;
	}
}

int RunDraw3SpatialIndexTests()
{
	Checks check;
	{
		CanvasRuntimeHistory history;
		const auto a = Append(history, 0, Pen(10, 10, 60, 60));          // 瓦片 (0,0)
		const auto b = Append(history, 1, Pen(300, 20, 340, 40));        // 瓦片 (1,0)
		const auto c = Append(history, 2, Pen(-200, -30, -150, -10));    // 瓦片 (-1,-1)
		const auto d = Append(history, 3, Pen(20, 20, 600, 40));         // 跨 (0,0)–(2,0)
		check(a && b && c && d, "fixture strokes append");
		check(Indices(history.QueryItems({ 0, 0, 256, 256 })) == std::vector<uint32_t>{ 0, 3 },
			"query returns intersecting items in layer order");
		check(Indices(history.QueryItems({ 260, 0, 270, 10 })) == std::vector<uint32_t>{ 1, 3 },
			"query on second tile");
		check(Indices(history.QueryItems({ -300, -300, -1, -1 })) == std::vector<uint32_t>{ 2 },
			"negative coordinates");
		check(history.QueryItems({ 4000, 4000, 4100, 4100 }).empty(), "disjoint region is empty");
		check(history.QueryItems({ 10, 10, 10, 20 }).empty(), "empty region is rejected");

		check(history.UndoLastVisible().has_value(), "undo newest");
		check(Indices(history.QueryItems({ 0, 0, 256, 256 })) == std::vector<uint32_t>{ 0 },
			"visible-only query drops undone item");
		check(Indices(history.QueryItems({ 0, 0, 256, 256 }, SpatialQueryVisibility::All)) ==
			std::vector<uint32_t>{ 0, 3 }, "all query keeps undone item");
		check(history.RedoLastUndone(*d), "redo newest");
		check(Indices(history.QueryItems({ 0, 0, 256, 256 })) == std::vector<uint32_t>{ 0, 3 },
			"redo restores visibility");

		// 撤回后追加：被丢弃的 redo 分支保留为隐藏项，不出现在可见查询中。
		check(history.UndoLastVisible().has_value(), "undo before branch");
		const auto e = Append(history, 4, Pen(30, 30, 50, 50));
		check(e && history.RedoDepth() == 0, "append discards redo branch");
		check(Indices(history.QueryItems({ 0, 0, 256, 256 })) == std::vector<uint32_t>{ 0, 4 },
			"discarded redo branch stays hidden");
		check(Indices(history.QueryItems({ 0, 0, 256, 256 }, SpatialQueryVisibility::All)) == std::vector<uint32_t>{ 0, 4 },
			"all query drops the discarded redo branch");

		// 值语义：副本独立维护索引（候选副本、Clear 区间保存都依赖这一点）。
		CanvasRuntimeHistory copy = history;
		auto moved = BuildStrokeTileFootprint(Pen(700, 700, 720, 720));
		check(moved && copy.UpdateItemGeometry(*a, std::move(*moved)), "move item in copy");
		check(Indices(copy.QueryItems({ 0, 0, 256, 256 })) == std::vector<uint32_t>{ 4 },
			"moved item leaves old tile");
		check(Indices(copy.QueryItems({ 512, 512, 768, 768 })) == std::vector<uint32_t>{ 0 },
			"moved item enters new tile");
		check(Indices(history.QueryItems({ 0, 0, 256, 256 })) == std::vector<uint32_t>{ 0, 4 },
			"original history index unaffected by copy");
		auto back = BuildStrokeTileFootprint(Pen(10, 10, 60, 60));
		check(back && copy.UpdateItemGeometry(*a, std::move(*back)), "move item back");
		check(Indices(copy.QueryItems({ 0, 0, 256, 256 })) == std::vector<uint32_t>{ 0, 4 },
			"geometry update keeps layer order");
	}
	{
		// 极端坐标：足迹退化为当时可见区，查询时总是候选。
		CanvasRuntimeHistory history;
		const InkStroke extreme({}, { { 3.0e38f, 3.0e38f, 3.0e38f }, { -3.0e38f, -3.0e38f, 3.0e38f } });
		auto footprint = BuildStrokeTileFootprint(extreme, InkPixelBounds{ 0, 0, 800, 600 });
		check(footprint && footprint->boundsLimitedToViewport, "extreme stroke footprint is viewport-limited");
		const auto item = footprint ? history.AppendStroke(0, std::move(*footprint)) : std::nullopt;
		check(item.has_value(), "append extreme stroke");
		check(Indices(history.QueryItems({ 5000, 5000, 5010, 5010 })) == std::vector<uint32_t>{ 0 },
			"viewport-limited item is always a candidate");
	}
	{
		// 随机交叉核对。
		std::mt19937 random(2028);
		std::uniform_real_distribution<float> coordinate(-1500.0f, 1500.0f);
		std::uniform_real_distribution<float> extent(1.0f, 900.0f);
		CanvasRuntimeHistory history;
		for (size_t index = 0; index < 300; ++index)
		{
			const float x = coordinate(random), y = coordinate(random);
			const auto appended = Append(history, index, Pen(x, y, x + extent(random) - 450.0f, y + extent(random) - 450.0f,
				2.0f + static_cast<float>(index % 40)));
			check(appended.has_value(), "random append", static_cast<int>(index));
			if (index % 7 == 3) (void)history.UndoLastVisible();
			if (index % 11 == 5) if (const auto redo = history.LastRedoItem()) (void)history.RedoLastUndone(*redo);
		}
		for (int query = 0; query < 200; ++query)
		{
			const float x = coordinate(random), y = coordinate(random);
			const InkPixelBounds region{ x, y, x + extent(random), y + extent(random) };
			check(Indices(history.QueryItems(region)) == BruteForce(history, region, true),
				"random visible query matches brute force", query);
			check(Indices(history.QueryItems(region, SpatialQueryVisibility::All)) == BruteForce(history, region, false),
				"random all query matches brute force", query);
		}
	}
	{
		// 全局 generation：同样内容的两棵树、以及副本分叉后各自追加，都不会发出重复的 generation。
		CanvasRuntimeHistory first, second;
		check(Append(first, 0, Pen(10, 10, 20, 20)) && Append(second, 0, Pen(10, 10, 20, 20)), "twin trees");
		const auto root = first.CompositionTree().RootNode();
		const SignedTileCoordinate tile{ 0, 0 };
		check(root && first.CompositionTree().TileGeneration(*root, tile) !=
			second.CompositionTree().TileGeneration(*root, tile), "fresh trees never share generations");
		CanvasRuntimeHistory candidate = first;
		check(Append(candidate, 1, Pen(30, 30, 40, 40)) && Append(first, 1, Pen(30, 30, 40, 40)), "diverging copies");
		const auto candidateRoot = candidate.CompositionTree().RootNode();
		const auto firstRoot = first.CompositionTree().RootNode();
		check(candidateRoot && firstRoot && candidate.CompositionTree().TileGeneration(*candidateRoot, tile) !=
			first.CompositionTree().TileGeneration(*firstRoot, tile), "candidate copy never reuses generations");
	}
	if (check.failures == 0) std::cout << "draw3 spatial index tests passed\n";
	return check.failures;
}

INKEYS_SUITE("spatial-index", "[pure][draw3]", RunDraw3SpatialIndexTests);
