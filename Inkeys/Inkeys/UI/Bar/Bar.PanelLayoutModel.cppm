module;

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

export module Inkeys.UI.Bar.PanelLayoutModel;

export namespace Inkeys::UI::Bar
{
	enum class PanelListId
	{
		DrawColors, DrawPenTypes, DrawThicknessBrush, DrawThicknessHighlighter, DrawThicknessLaser,
		GeometryPages, GeometryRegular, GeometrySolid, GeometryCoordinateFunction,
		EraserSizes, EraserActions, Count
	};

	struct PanelItemRef
	{
		PanelListId list;
		std::size_t index;
		constexpr bool operator==(const PanelItemRef& other) const
		{
			return list == other.list && index == other.index;
		}
	};

	using PanelList = std::vector<std::string>;
	struct PanelLayoutValues
	{
		std::array<PanelList, static_cast<std::size_t>(PanelListId::Count)> lists;
		PanelList& operator[](PanelListId id) { return lists.at(static_cast<std::size_t>(id)); }
		const PanelList& operator[](PanelListId id) const { return lists.at(static_cast<std::size_t>(id)); }
		bool operator==(const PanelLayoutValues& other) const
		{
			for (std::size_t i = 0; i < lists.size(); ++i)
				if (lists[i] != other.lists[i]) return false;
			return true;
		}
	};

	inline PanelList DefaultList(PanelListId id)
	{
		switch (id)
		{
		case PanelListId::DrawColors:
			return {"Color1", "Color2", "Color3", "Color4", "Color5", "Color6",
				"Color7", "Color8", "Color9", "Color10", "Color11", "Custom"};
		case PanelListId::DrawPenTypes: return {"Brush", "Laser", "Highlighter", "HardPen", "SoftPen"};
		case PanelListId::DrawThicknessBrush:
		case PanelListId::DrawThicknessHighlighter: return {"Fine", "Medium", "Coarse", "Adjust"};
		case PanelListId::DrawThicknessLaser: return {"Fine", "Medium", "Coarse"};
		case PanelListId::GeometryPages: return {"Regular", "Solid", "CoordinateFunction"};
		case PanelListId::GeometryRegular:
		case PanelListId::GeometrySolid:
		case PanelListId::GeometryCoordinateFunction:
		{
			PanelList keys;
#define INKEYS_SHAPE_CATEGORY(page, key, resource, label, fallback, preset) if (id == PanelListId::Geometry##page) keys.emplace_back(key);
#include "Bar.ShapeCategoryCatalog.inc"
#undef INKEYS_SHAPE_CATEGORY
			return keys;
		}
		case PanelListId::EraserSizes: return {"Small", "Medium", "Large"};
		case PanelListId::EraserActions: return {"Clear", "Automatic", "Palm"};
		case PanelListId::Count: break;
		}
		return {};
	}

	struct PanelListNormalization { PanelList list; bool changed; };

	inline PanelListNormalization Normalize(PanelListId id, PanelList values)
	{
		auto defaults = DefaultList(id);
		// 橡皮动作列表已移除可移动分割线：旧配置去掉 Divider 后保留其余顺序（视为有改动，随后写回）。
		bool stripped = false;
		if (id == PanelListId::EraserActions)
		{
			const auto end = std::remove(values.begin(), values.end(), std::string("Divider"));
			stripped = end != values.end();
			values.erase(end, values.end());
		}
		// 逐表验证完整排列；跨页 key 与任何未知项一样使本表恢复默认。
		if (std::is_permutation(values.begin(), values.end(), defaults.begin(), defaults.end()))
			return { std::move(values), stripped };
		return { std::move(defaults), true };
	}

	// to 为移动完成后的下标；越界时保留原顺序。
	inline bool Move(PanelList& list, std::size_t from, std::size_t to)
	{
		if (from >= list.size() || to >= list.size() || from == to) return false;
		if (from < to) std::rotate(list.begin() + from, list.begin() + from + 1, list.begin() + to + 1);
		else std::rotate(list.begin() + to, list.begin() + from, list.begin() + from + 1);
		return true;
	}

	// 仅交换同一列表内的两个有效位置，保留其他成员的原位置。
	inline bool Swap(PanelList& list, std::size_t a, std::size_t b)
	{
		if (a >= list.size() || b >= list.size() || a == b) return false;
		std::swap(list[a], list[b]);
		return true;
	}

	inline constexpr bool CanPlaceOnMainBar(PanelListId) { return false; }
}
