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

	// 绘制颜色的身份：第 i 项对应色块 ColorSelect(i+1)，末项为调色盘入口。只表示身份，与默认顺序（DefaultList）无关。
	inline const PanelList& DrawColorKeys()
	{
		static const PanelList keys{"Color1", "Color2", "Color3", "Color4", "Color5", "Color6",
			"Color7", "Color8", "Color9", "Color10", "Color11", "Custom"};
		return keys;
	}

	inline PanelList DefaultList(PanelListId id)
	{
		switch (id)
		{
		case PanelListId::DrawColors:
			// 颜色按行优先排列（先排满上排）：默认上排 Color1、3、5、7、9、11，下排 Color2、4、6、8、10、Custom，
			// 与原列优先排列下的默认外观一致。
			return {"Color1", "Color3", "Color5", "Color7", "Color9", "Color11",
				"Color2", "Color4", "Color6", "Color8", "Color10", "Custom"};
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

	// 位置按保存顺序解析，返回值仍按 ColorSelect 身份索引，Custom 同样参与重排。
	inline std::array<unsigned, 12> ResolveDrawColorSlots(const PanelList* colors)
	{
		static const auto defaults = DefaultList(PanelListId::DrawColors);
		const auto& order = colors ? *colors : defaults;
		const auto& keys = DrawColorKeys();
		std::array<unsigned, 12> slots{};
		for (std::size_t id = 0; id < slots.size(); ++id)
			slots[id] = static_cast<unsigned>(std::find(order.begin(), order.end(), keys[id]) - order.begin());
		return slots;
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
