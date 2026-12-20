#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace Inkeys::Drawing::Draw3::CacheRetirement
{
	template<class Page>
	bool MarkPages(std::vector<Page>& pages, std::size_t capacity) noexcept
	{
		bool marked = false;
		for (auto& page : pages)
		{
			page.retiring = page.sliceCount > capacity;
			if (page.retiring) marked = true;
			else capacity -= page.sliceCount;
		}
		return marked;
	}

	// 分配从栈尾取槽。待回收页的空槽只用于判断整页是否可释放。
	template<class Page, class Slot>
	std::size_t PrepareFreeSlots(const std::vector<Page>& pages, std::vector<Slot>& slots)
	{
		const auto usable = std::partition(slots.begin(), slots.end(),
			[&](Slot slot) { return pages[slot.page].retiring; });
		return static_cast<std::size_t>(slots.end() - usable);
	}

	// 两池只在顶层事务之外调用。迁移目的槽须来自保留页，源地址归还空闲表。
	template<class Page, class Slot, class Select, class Copy, class Evict, class Release>
	bool Advance(std::vector<Page>& pages, std::vector<Slot>& slots, bool& retiring, std::size_t capacity,
		bool borrowed, Select select, Copy copy, Evict evict, Release release)
	{
		if (!retiring || borrowed) return false;
		const auto page = std::find_if(pages.begin(), pages.end(), [](const Page& p) { return p.retiring; });
		const auto index = static_cast<std::size_t>(page - pages.begin());
		const auto to = std::find_if(slots.begin(), slots.end(), [&](Slot s) { return !pages[s.page].retiring; });
		// 保留页的空槽留给最近使用的数据；没有目的槽时才按 LRU 淘汰。
		if (Slot* live = select(index, to != slots.end()))
		{
			if (to != slots.end())
			{
				copy(*live, *to);
				std::swap(*live, *to);
			}
			else
			{
				slots.push_back(*live);
				evict();
			}
		}
		else
		{
			release();
			std::erase_if(slots, [&](Slot s) { return s.page == index; });
			*page = {};
			retiring = MarkPages(pages, capacity);
		}
		return true;
	}
}
