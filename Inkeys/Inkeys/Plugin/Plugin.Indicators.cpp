module;

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module Inkeys.Plugin.Indicators;

namespace Inkeys::Plugin
{
	namespace
	{
		// 插件的键与内置指示器的固定键分开（见 Bar.StatusIndicatorModel 的 StatusIndicatorSources）。
		constexpr std::uint64_t KeyBase = 0x504C000000000000ULL;

		// 文字是不可信输入：控制字符换成空格，超长的截掉（不把一对代理项截成两半）。
		void Sanitize(std::wstring& text)
		{
			if (text.size() > MaxIndicatorTextLength)
			{
				text.resize(MaxIndicatorTextLength);
				if (text.back() >= 0xD800 && text.back() <= 0xDBFF) text.pop_back();
			}
			for (wchar_t& c : text)
				if (c < 0x20 || c == 0x7F) c = L' ';
		}
	}

	IndicatorCatalog::Entry* IndicatorCatalog::Find(std::uint64_t key) noexcept
	{
		const auto found = std::find_if(entries_.begin(), entries_.end(), [key](const Entry& entry) { return entry.key == key; });
		return found == entries_.end() ? nullptr : &*found;
	}

	void IndicatorCatalog::Publish(Calls& calls, const Entry& entry)
	{
		calls.push_back([key = entry.key, icon = entry.icon, color = entry.color, text = entry.text](const IndicatorDisplay& display)
			{ if (display.publish) display.publish(key, icon, color, text); });
	}

	void IndicatorCatalog::PublishCurrent(Calls& calls, const Entry& entry)
	{
		Publish(calls, entry);
		if (entry.progress >= 0.0)
			calls.push_back([key = entry.key, progress = entry.progress](const IndicatorDisplay& display)
				{ if (display.progress) display.progress(key, progress); });
	}

	void IndicatorCatalog::Retire(Calls& calls, const Entry& entry)
	{
		calls.push_back([key = entry.key](const IndicatorDisplay& display) { if (display.retire) display.retire(key); });
	}

	void IndicatorCatalog::Run(const Calls& calls)
	{
		if (calls.empty()) return;
		IndicatorDisplay display;
		{
			std::scoped_lock lock(mutex_);
			display = display_;
		}
		for (const auto& call : calls) call(display);
	}

	void IndicatorCatalog::SetDisplay(IndicatorDisplay display)
	{
		std::scoped_lock order(order_);
		Calls calls;
		{
			std::scoped_lock lock(mutex_);
			display_ = display;
			// 插件的启动回调早于主栏：接上显示时补发已经要求显示的。
			for (const Entry& entry : entries_)
				if (entry.shown && !disabled_.contains(entry.info.id)) PublishCurrent(calls, entry);
		}
		Run(calls);
	}

	IndicatorResult IndicatorCatalog::Register(std::string_view pluginId, std::string_view localId, std::wstring title,
		std::uint32_t icon, std::uint64_t* key)
	{
		Sanitize(title);
		if (!key || pluginId.empty() || localId.empty() || title.empty() || icon >= IndicatorIconCount) return IndicatorResult::InvalidArgument;
		std::scoped_lock lock(mutex_);
		Entry entry;
		entry.info.pluginId = std::string(pluginId);
		entry.info.id = entry.info.pluginId + "." + std::string(localId);
		std::size_t owned = 0;
		for (const Entry& existing : entries_)
		{
			if (existing.info.id == entry.info.id) return IndicatorResult::AlreadyExists;
			owned += existing.info.pluginId == pluginId;
		}
		if (owned >= MaxIndicatorsPerPlugin) return IndicatorResult::LimitReached;
		entry.info.title = std::move(title);
		entry.icon = icon;
		entry.key = KeyBase | ++nextKey_;
		*key = entry.key;
		entries_.push_back(std::move(entry));
		revision_.fetch_add(1, std::memory_order_acq_rel);
		return IndicatorResult::Ok;
	}

	IndicatorResult IndicatorCatalog::Remove(std::uint64_t key)
	{
		std::scoped_lock order(order_);
		Calls calls;
		{
			std::scoped_lock lock(mutex_);
			const auto* entry = Find(key);
			if (!entry) return IndicatorResult::NotFound;
			if (entry->shown && !disabled_.contains(entry->info.id)) Retire(calls, *entry);
			std::erase_if(entries_, [key](const Entry& item) { return item.key == key; });
			revision_.fetch_add(1, std::memory_order_acq_rel);
		}
		Run(calls);
		return IndicatorResult::Ok;
	}

	std::size_t IndicatorCatalog::RemovePlugin(std::string_view pluginId)
	{
		std::scoped_lock order(order_);
		Calls calls;
		std::size_t removed = 0;
		{
			std::scoped_lock lock(mutex_);
			for (const Entry& entry : entries_)
				if (entry.info.pluginId == pluginId && entry.shown && !disabled_.contains(entry.info.id)) Retire(calls, entry);
			removed = std::erase_if(entries_, [&](const Entry& entry) { return entry.info.pluginId == pluginId; });
			if (removed) revision_.fetch_add(1, std::memory_order_acq_rel);
		}
		Run(calls);
		return removed;
	}

	IndicatorResult IndicatorCatalog::Show(std::uint64_t key, std::wstring text, std::uint32_t color)
	{
		Sanitize(text);
		if (text.empty()) return IndicatorResult::InvalidArgument;
		std::scoped_lock order(order_);
		Calls calls;
		bool blocked = false;
		{
			std::scoped_lock lock(mutex_);
			auto* entry = Find(key);
			if (!entry) return IndicatorResult::NotFound;
			// 上限按插件要求显示的算，被用户关掉的也占名额：用户随时可能重新打开。
			if (!entry->shown && static_cast<std::size_t>(std::count_if(entries_.begin(), entries_.end(),
				[](const Entry& item) { return item.shown; })) >= MaxIndicatorsShown) return IndicatorResult::LimitReached;
			entry->shown = true;
			entry->text = std::move(text);
			entry->color = 0xFF000000u | (color & 0x00FFFFFFu);
			const bool disabled = disabled_.contains(entry->info.id);
			if (!disabled) Publish(calls, *entry);
			blocked = disabled || !master_;
		}
		Run(calls);
		return blocked ? IndicatorResult::Blocked : IndicatorResult::Ok;
	}

	IndicatorResult IndicatorCatalog::SetProgress(std::uint64_t key, double progress)
	{
		if (std::isnan(progress)) return IndicatorResult::InvalidArgument;
		progress = progress < 0.0 ? -1.0 : (std::min)(progress, 1.0);
		std::scoped_lock order(order_);
		Calls calls;
		{
			std::scoped_lock lock(mutex_);
			auto* entry = Find(key);
			if (!entry) return IndicatorResult::NotFound;
			if (!entry->shown) return IndicatorResult::NotShown;
			entry->progress = progress;
			if (!disabled_.contains(entry->info.id))
				calls.push_back([key, progress](const IndicatorDisplay& display) { if (display.progress) display.progress(key, progress); });
		}
		Run(calls);
		return IndicatorResult::Ok;
	}

	IndicatorResult IndicatorCatalog::Hide(std::uint64_t key)
	{
		std::scoped_lock order(order_);
		Calls calls;
		{
			std::scoped_lock lock(mutex_);
			auto* entry = Find(key);
			if (!entry) return IndicatorResult::NotFound;
			if (!entry->shown) return IndicatorResult::NotShown;
			entry->shown = false;
			entry->progress = -1.0;
			if (!disabled_.contains(entry->info.id)) Retire(calls, *entry);
		}
		Run(calls);
		return IndicatorResult::Ok;
	}

	bool IndicatorCatalog::Allowed(std::uint64_t key) const
	{
		std::scoped_lock lock(mutex_);
		const auto found = std::find_if(entries_.begin(), entries_.end(), [key](const Entry& entry) { return entry.key == key; });
		return found != entries_.end() && master_ && !disabled_.contains(found->info.id);
	}

	void IndicatorCatalog::SetMasterEnabled(bool enabled)
	{
		std::scoped_lock lock(mutex_);
		master_ = enabled;
	}

	void IndicatorCatalog::SetDisabledIds(std::set<std::string> ids)
	{
		std::scoped_lock order(order_);
		Calls calls;
		{
			std::scoped_lock lock(mutex_);
			for (const Entry& entry : entries_)
			{
				const bool before = disabled_.contains(entry.info.id), after = ids.contains(entry.info.id);
				if (!entry.shown || before == after) continue;
				if (after) Retire(calls, entry);
				else PublishCurrent(calls, entry);
			}
			disabled_ = std::move(ids);
			revision_.fetch_add(1, std::memory_order_acq_rel);
		}
		Run(calls);
	}

	void IndicatorCatalog::SetEnabled(const std::string& id, bool enabled)
	{
		auto ids = DisabledIds();
		if (enabled ? ids.erase(id) == 0 : !ids.insert(id).second) return;
		SetDisabledIds(std::move(ids));
	}

	std::set<std::string> IndicatorCatalog::DisabledIds() const
	{
		std::scoped_lock lock(mutex_);
		return disabled_;
	}

	std::vector<IndicatorInfo> IndicatorCatalog::Snapshot() const
	{
		std::vector<IndicatorInfo> result;
		{
			std::scoped_lock lock(mutex_);
			for (const Entry& entry : entries_)
			{
				result.push_back(entry.info);
				result.back().enabled = !disabled_.contains(entry.info.id);
			}
		}
		std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.pluginId < b.pluginId; });
		return result;
	}

	IndicatorCatalog& GlobalIndicators() noexcept
	{
		static IndicatorCatalog* const catalog = new IndicatorCatalog;
		return *catalog;
	}
}
