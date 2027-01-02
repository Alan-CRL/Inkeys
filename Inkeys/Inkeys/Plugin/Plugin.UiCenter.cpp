module;

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module Inkeys.Plugin.UiCenter;

namespace Inkeys::Plugin
{
	void CompleteUiAction(UiAction& action, UiActionResult result) noexcept
	{
		auto complete = std::exchange(action.complete, {});
		if (!complete) return;
		try { complete(result); }
		catch (...) {}
	}

	std::optional<UiActionOwner> ResolveUiActionOwner(std::uint32_t environment, std::string_view element) noexcept
	{
		if (environment == UiEnvironmentDesktop) return UiActionOwner::Desktop;
		if (environment != UiEnvironmentWhiteboard) return std::nullopt;
		// 插件登记的主栏组件 ID 也可能以 pager. 开头，但其中不含斜杠；宿主自己的翻页按钮总是“列表/名称”。
		return element.starts_with("pager.whiteboard") && element.find('/') != std::string_view::npos
			? UiActionOwner::WhiteboardPager : UiActionOwner::Whiteboard;
	}

	void UiCenter::Activate()
	{
		if (active_.exchange(true, std::memory_order_acq_rel)) return;
		MarkDirty();
	}

	void UiCenter::MarkDirty() noexcept
	{
		if (!Active()) return;
		dirty_.fetch_add(1, std::memory_order_acq_rel);
		std::shared_ptr<const std::function<void()>> wake;
		{
			std::scoped_lock lock(actionMutex_);
			wake = sampleWake_;
		}
		if (wake) try { (*wake)(); } catch (...) {}
	}

	void UiCenter::Notify(std::uint32_t changes) const
	{
		if (!changes) return;
		std::shared_ptr<const std::function<void(std::uint32_t)>> listener;
		{
			std::scoped_lock lock(mutex_);
			listener = listener_;
		}
		if (listener) (*listener)(changes);
	}

	void UiCenter::RebuildWhiteboardLocked(std::uint32_t& changes)
	{
		UiElementSet merged = whiteboardBar_;
		merged.elements.insert(merged.elements.end(), whiteboardPager_.elements.begin(), whiteboardPager_.elements.end());
		merged.openPanels |= whiteboardPager_.openPanels;
		if (snapshot_.whiteboard && *snapshot_.whiteboard == merged) return;
		snapshot_.whiteboard = std::make_shared<const UiElementSet>(std::move(merged));
		changes |= UiChangeElements;
	}

	std::uint32_t UiCenter::Publish(UiSample sample)
	{
		std::uint32_t changes = 0;
		{
			std::scoped_lock lock(mutex_);
			const auto assign = [&](auto& current, auto&& next, std::uint32_t change)
			{
				if (current == next) return;
				current = std::forward<decltype(next)>(next);
				changes |= change;
			};
			// 第一次采样不算变化：插件此前读到的是“还没准备好”，这里把六类都报一遍，让它读到初值。
			const bool first = !std::exchange(snapshot_.ready, true);
			assign(snapshot_.scene, std::move(sample.scene), UiChangeScene);
			assign(snapshot_.tool, std::move(sample.tool), UiChangeTool);
			assign(snapshot_.presentation, std::move(sample.presentation), UiChangePresentation);
			if (sample.bar)
			{
				assign(snapshot_.bar, *std::move(sample.bar), UiChangeBar);
				// 主栏停稳之前其他状态可能早已就绪：第一次有了位置也要通知，即使它恰好等于默认值。
				if (!std::exchange(snapshot_.barReady, true)) changes |= UiChangeBar;
			}
			assign(snapshot_.appearance, std::move(sample.appearance), UiChangeAppearance);
			if (!snapshot_.desktop || *snapshot_.desktop != sample.desktop)
			{
				snapshot_.desktop = std::make_shared<const UiElementSet>(std::move(sample.desktop));
				changes |= UiChangeElements;
			}
			whiteboardBar_ = std::move(sample.whiteboard);
			RebuildWhiteboardLocked(changes);
			if (first) changes = UiChangeAll;
		}
		Notify(changes);
		return changes;
	}

	std::uint32_t UiCenter::PublishWhiteboardPager(UiElementSet pager)
	{
		std::uint32_t changes = 0;
		{
			std::scoped_lock lock(mutex_);
			if (whiteboardPager_ == pager) return 0;
			whiteboardPager_ = std::move(pager);
			RebuildWhiteboardLocked(changes);
			if (!snapshot_.ready) changes = 0; // 首次采样时一并报告
		}
		Notify(changes);
		return changes;
	}

	UiSnapshot UiCenter::Snapshot() const
	{
		std::scoped_lock lock(mutex_);
		return snapshot_;
	}

	std::optional<UiElement> UiCenter::Find(std::uint32_t environment, std::string_view id) const
	{
		std::shared_ptr<const UiElementSet> set;
		{
			std::scoped_lock lock(mutex_);
			set = environment == UiEnvironmentDesktop ? snapshot_.desktop
				: environment == UiEnvironmentWhiteboard ? snapshot_.whiteboard : nullptr;
		}
		if (!set) return std::nullopt;
		const auto found = std::find_if(set->elements.begin(), set->elements.end(), [&](const UiElement& element) { return element.id == id; });
		return found == set->elements.end() ? std::nullopt : std::optional(*found);
	}

	UiActionResult UiCenter::Submit(UiActionOwner owner, UiAction action)
	{
		const auto index = static_cast<std::size_t>(owner);
		if (index >= owners_.size()) return UiActionResult::NotFound;
		std::shared_lock waking(wakeMutex_);
		std::shared_ptr<const std::function<void()>> wake;
		{
			std::scoped_lock lock(actionMutex_);
			auto& target = owners_[index];
			// 与 RemovePlugin 用同一把锁：停止的一方先置 revoked 再清队列，这里要么排在清理之前，要么看到标志。
			if (!target.open || (action.revoked && action.revoked->load(std::memory_order_acquire))) return UiActionResult::Ended;
			std::size_t pending = 0;
			for (const auto& entry : owners_)
				pending += static_cast<std::size_t>(std::count_if(entry.queue.begin(), entry.queue.end(),
					[&](const UiAction& item) { return item.pluginId == action.pluginId; }));
			if (pending >= MaxUiActionsPerPlugin) return UiActionResult::LimitReached;
			action.submitted = std::chrono::steady_clock::now();
			target.queue.push_back(std::move(action));
			counts_[index].store(static_cast<std::uint32_t>(target.queue.size()), std::memory_order_release);
			wake = target.wake;
		}
		if (wake) try { (*wake)(); } catch (...) {}
		return UiActionResult::Ok;
	}

	bool UiCenter::HasActions(UiActionOwner owner) const noexcept
	{
		return counts_[static_cast<std::size_t>(owner)].load(std::memory_order_acquire) != 0;
	}

	std::optional<UiAction> UiCenter::Take(UiActionOwner owner, std::chrono::steady_clock::time_point now)
	{
		if (!HasActions(owner)) return std::nullopt;
		(void)Expire(owner, now);
		const auto index = static_cast<std::size_t>(owner);
		std::vector<UiAction> dropped; // 提交者已停止的，锁外析构
		std::scoped_lock lock(actionMutex_);
		auto& queue = owners_[index].queue;
		std::optional<UiAction> action;
		while (!action && !queue.empty())
		{
			auto& front = queue.front();
			if (front.revoked && front.revoked->load(std::memory_order_acquire)) dropped.push_back(std::move(front));
			else action = std::move(front);
			queue.pop_front();
		}
		counts_[index].store(static_cast<std::uint32_t>(queue.size()), std::memory_order_release);
		return action;
	}

	void UiCenter::WakeOwner(UiActionOwner owner) noexcept
	{
		if (!HasActions(owner)) return;
		std::shared_lock waking(wakeMutex_);
		std::shared_ptr<const std::function<void()>> wake;
		{
			std::scoped_lock lock(actionMutex_);
			wake = owners_[static_cast<std::size_t>(owner)].wake;
		}
		if (wake) try { (*wake)(); } catch (...) {}
	}

	std::chrono::steady_clock::time_point UiCenter::Expire(UiActionOwner owner, std::chrono::steady_clock::time_point now)
	{
		auto next = std::chrono::steady_clock::time_point::max();
		if (!HasActions(owner)) return next;
		const auto index = static_cast<std::size_t>(owner);
		std::vector<UiAction> expired;
		{
			std::scoped_lock lock(actionMutex_);
			auto& queue = owners_[index].queue;
			while (!queue.empty() && now - queue.front().submitted >= UiActionTimeout)
			{
				expired.push_back(std::move(queue.front()));
				queue.pop_front();
			}
			counts_[index].store(static_cast<std::uint32_t>(queue.size()), std::memory_order_release);
			if (!queue.empty()) next = queue.front().submitted + UiActionTimeout;
		}
		for (auto& action : expired) CompleteUiAction(action, UiActionResult::Busy);
		return next;
	}

	void UiCenter::OpenOwner(UiActionOwner owner, std::function<void()> wake)
	{
		std::scoped_lock lock(actionMutex_);
		auto& target = owners_[static_cast<std::size_t>(owner)];
		target.open = true;
		target.wake = wake ? std::make_shared<const std::function<void()>>(std::move(wake)) : nullptr;
	}

	void UiCenter::CloseOwner(UiActionOwner owner)
	{
		const auto index = static_cast<std::size_t>(owner);
		std::deque<UiAction> ended;
		{
			std::scoped_lock lock(actionMutex_);
			auto& target = owners_[index];
			target.open = false;
			target.wake.reset();
			ended.swap(target.queue);
			counts_[index].store(0, std::memory_order_release);
		}
		{ std::unique_lock settled(wakeMutex_); }
		for (auto& action : ended) CompleteUiAction(action, UiActionResult::Ended);
	}

	std::size_t UiCenter::RemovePlugin(std::string_view pluginId)
	{
		// 取出后在锁外析构：回调里持有的对象可能带自己的析构逻辑。
		std::vector<UiAction> removed;
		{
			std::scoped_lock lock(actionMutex_);
			for (std::size_t index = 0; index < owners_.size(); ++index)
			{
				auto& queue = owners_[index].queue;
				for (auto it = queue.begin(); it != queue.end();)
				{
					if (it->pluginId != pluginId) { ++it; continue; }
					removed.push_back(std::move(*it));
					it = queue.erase(it);
				}
				counts_[index].store(static_cast<std::uint32_t>(queue.size()), std::memory_order_release);
			}
		}
		return removed.size();
	}

	void UiCenter::SetChangeListener(std::function<void(std::uint32_t)> listener)
	{
		std::scoped_lock lock(mutex_);
		listener_ = listener ? std::make_shared<const std::function<void(std::uint32_t)>>(std::move(listener)) : nullptr;
	}

	void UiCenter::SetSampleWake(std::function<void()> wake)
	{
		std::scoped_lock lock(actionMutex_);
		sampleWake_ = wake ? std::make_shared<const std::function<void()>>(std::move(wake)) : nullptr;
	}

	UiCenter& GlobalUiCenter() noexcept
	{
		static UiCenter* const center = new UiCenter;
		return *center;
	}
}
