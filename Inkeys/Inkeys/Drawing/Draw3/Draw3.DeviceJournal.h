#pragma once

// 多屏 4：页级多设备画布的纯逻辑（不依赖 Win32 / D3D，可无窗口测试）。
// - PageDeviceJournal：页内跨屏操作的撤回顺序与分组；各屏自身运行态的 journal 记录本屏的实际项，
//   本表只决定撤回/重做时按什么顺序处理哪些屏。
// - DeviceKeyTable：显示器身份 ↔ 设备键（值 0 预留给“首个登记的屏”，单屏与旧文件沿用默认设备键）。
// - SwitchDeviceState：把某设备的状态换到“当前”位置、其余设备的状态进暂存，供每页运行态按屏切换。

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Inkeys::Drawing::Draw3
{
	struct PageDeviceJournalEntry
	{
		// 本操作涉及的屏（按提交顺序，每屏恰好对应本屏 journal 中的一个操作）。
		std::vector<std::uint64_t> devices;
		// 页级清空：覆盖当时页内全部屏（含不在场屏）。
		bool clear = false;
		bool operator==(const PageDeviceJournalEntry&) const = default;
	};

	class PageDeviceJournal
	{
	public:
		// 新操作丢弃重做分支后追加；设备列表为空的条目无意义，直接忽略。
		void Record(std::vector<std::uint64_t> devices, bool clear = false)
		{
			if (devices.empty()) return;
			entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(cursor_), entries_.end());
			entries_.push_back({ std::move(devices), clear });
			cursor_ = entries_.size();
		}
		// 撤回目标：最后一个已提交条目；撤回时按其设备列表逆序逐屏处理，全部成功后再 CommitUndo。
		[[nodiscard]] const PageDeviceJournalEntry* PeekUndo() const noexcept
		{
			return cursor_ > floor_ ? &entries_[cursor_ - 1] : nullptr;
		}
		void CommitUndo() noexcept { if (cursor_ > floor_) --cursor_; }
		// 重做目标：游标后的第一个条目；按设备列表正序逐屏重做。
		[[nodiscard]] const PageDeviceJournalEntry* PeekRedo() const noexcept
		{
			return cursor_ < entries_.size() ? &entries_[cursor_] : nullptr;
		}
		void CommitRedo() noexcept { if (cursor_ < entries_.size()) ++cursor_; }
		// 冷读或清空恢复后的不可撤下限：当前游标之前的条目不再撤回。
		void SetFloorAtCursor() noexcept { floor_ = cursor_; }
		void DiscardRedo() { entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(cursor_), entries_.end()); }
		void Reset() noexcept { entries_.clear(); cursor_ = floor_ = 0; }
		[[nodiscard]] std::size_t Cursor() const noexcept { return cursor_; }
		[[nodiscard]] std::size_t Floor() const noexcept { return floor_; }
		[[nodiscard]] std::size_t Size() const noexcept { return entries_.size(); }
		[[nodiscard]] bool Empty() const noexcept { return entries_.empty(); }

	private:
		std::vector<PageDeviceJournalEntry> entries_;
		std::size_t cursor_ = 0;
		std::size_t floor_ = 0;
	};

	class DeviceKeyTable
	{
	public:
		struct Entry
		{
			std::uint64_t key = 0;
			std::wstring identity;
		};
		// 已登记返回原键，否则分配下一个键（首个登记的身份得到 0，与单屏默认设备键一致）。
		std::uint64_t Ensure(std::wstring_view identity)
		{
			if (const auto key = Find(identity)) return *key;
			const std::uint64_t key = entries_.empty() ? 0 : entries_.back().key + 1;
			entries_.push_back({ key, std::wstring(identity) });
			return key;
		}
		[[nodiscard]] std::optional<std::uint64_t> Find(std::wstring_view identity) const
		{
			const auto it = std::find_if(entries_.begin(), entries_.end(),
				[identity](const Entry& entry) { return entry.identity == identity; });
			return it == entries_.end() ? std::nullopt : std::optional<std::uint64_t>(it->key);
		}
		[[nodiscard]] const std::wstring* Identity(std::uint64_t key) const noexcept
		{
			for (const auto& entry : entries_) if (entry.key == key) return &entry.identity;
			return nullptr;
		}
		// 读回文件时按文件中的设备表重建（键保持文件内的值，后续新屏在其后分配）。
		void Restore(std::vector<Entry> entries)
		{
			std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
			entries_ = std::move(entries);
		}
		[[nodiscard]] const std::vector<Entry>& Entries() const noexcept { return entries_; }
		void Clear() noexcept { entries_.clear(); }

	private:
		std::vector<Entry> entries_;
	};

	// 当前状态 active（属于 activeDevice）与暂存 stash（其他设备）之间切换到 target：
	// 原当前状态进暂存，target 的暂存状态（没有则用 makeEmpty() 新建）换到当前位置。返回是否发生切换。
	template<class State, class MakeEmpty>
	bool SwitchDeviceState(State& active, std::uint64_t& activeDevice,
		std::vector<std::pair<std::uint64_t, State>>& stash, std::uint64_t target, MakeEmpty&& makeEmpty)
	{
		if (activeDevice == target) return false;
		const auto it = std::find_if(stash.begin(), stash.end(),
			[target](const auto& entry) { return entry.first == target; });
		State incoming = it != stash.end() ? std::move(it->second) : makeEmpty();
		if (it != stash.end()) stash.erase(it);
		stash.emplace_back(activeDevice, std::move(active));
		active = std::move(incoming);
		activeDevice = target;
		return true;
	}
}
