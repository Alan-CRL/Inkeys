#pragma once

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// 插件窗口的登记表：挂接（跟随 Inkeys 窗口的层级）与定格排除，两张表互不相关。
// 这里只管登记与归属，不发消息、不调整层级、不写日志；窗口操作由 Ops 提供，便于单独测试。
namespace Inkeys::Window::Detail
{
	// 挂接点位。Bar、Canvas 固定挂在主栏、画布上；Drawing 与设置窗口一致，随场景自动切换。
	enum class ExternalAnchor : std::uint8_t { Bar, Canvas, Drawing };

	enum class ExternalState : std::uint8_t
	{
		Active = 1, // 已挂到目标窗口
		Free,       // Drawing 点位当前不需要挂接
		Suspended,  // 暂时解除：目标窗口不存在，或本窗口没有响应；会自动恢复
		Ended,      // 已解除，或窗口已销毁
	};

	enum class ExternalResult : std::uint8_t { Ok, InvalidWindow, AlreadyAttached, LimitReached, NotFound, Stopped };

	// 每个插件的数量上限，挂接与定格排除各自计算。
	inline constexpr std::size_t ExternalWindowLimit = 16;

	// 解除之后仍需处理的窗口：dropTopmost 为真时要取消置顶（挂接前它不是置顶窗口）。
	struct ExternalRelease
	{
		HWND hwnd = nullptr;
		std::uintptr_t tag = 0; // 动窗口之前再核对一次，期间句柄可能已分配给别的窗口
		bool dropTopmost = false;
	};

	// 一个登记项的快照，供探测、层级调整与日志使用。
	struct ExternalEntryView
	{
		std::uint64_t token = 0;
		std::string plugin;
		HWND hwnd = nullptr;
		DWORD thread = 0;
		ExternalAnchor anchor = ExternalAnchor::Bar;
		HWND owner = nullptr;       // 当前挂着的 Inkeys 窗口，空为没有挂接
		bool unresponsive = false;
		bool inOverlay = false;     // 挂在主栏或画布上，随覆盖层置顶
		bool settled = false;       // 当前归属已经调整过层级
	};

	// Ops 需要提供：
	//   std::uintptr_t EnsureTag(HWND)   给窗口打上（或取回）本次登记的标记，失败返回 0
	//   std::uintptr_t Tag(HWND)         窗口不存在或没有标记时返回 0
	//   DWORD Thread(HWND)、HWND Owner(HWND)、bool Topmost(HWND)
	//   bool SetOwner(HWND, HWND)        改 owner 并确认生效；不得等待窗口所在线程
	//   DWORD SplitInput(HWND, HWND)     拆开两个窗口所在线程的输入队列，归属不变；本来就没连着也算成功，返回 0
	template <class Ops>
	class ExternalWindowRegistry
	{
	public:
		explicit ExternalWindowRegistry(Ops ops = {}) : ops_(std::move(ops)) {}

		// ---- 目标窗口 ----

		// 主栏、画布建好之后登记，等待中的窗口随即挂上。
		void PublishBar(HWND hwnd) { std::scoped_lock lock(mutex_); bar_ = hwnd; ApplyAll(); }
		void PublishCanvas(HWND hwnd) { std::scoped_lock lock(mutex_); canvas_ = hwnd; ApplyAll(); }
		// 设置窗口的实际 owner。Drawing 点位只跟随它，不另行判断场景。
		void PublishSettingOwner(HWND owner)
		{
			std::scoped_lock lock(mutex_);
			if (settingOwner_ == owner) return;
			settingOwner_ = owner;
			ApplyAll();
		}
		// Inkeys 窗口销毁之前调用：解除挂在它上面的窗口，并且不再把别的窗口挂上去。
		void Retire(HWND target)
		{
			if (!target) return;
			std::scoped_lock lock(mutex_);
			if (bar_ == target) bar_ = nullptr;
			if (canvas_ == target) canvas_ = nullptr;
			if (settingOwner_ == target) settingOwner_ = nullptr;
			ApplyAll();
		}

		// ---- 挂接 ----

		// 调用方负责先确认 hwnd 是本进程的顶层窗口。
		[[nodiscard]] ExternalResult Attach(std::string_view plugin, HWND hwnd, ExternalAnchor anchor, std::uint64_t& token)
		{
			token = 0;
			std::scoped_lock lock(mutex_);
			PruneLocked();
			std::size_t count = 0;
			for (const Entry& entry : entries_)
			{
				if (entry.hwnd == hwnd) return ExternalResult::AlreadyAttached;
				if (entry.plugin == plugin) ++count;
			}
			if (count >= ExternalWindowLimit) return ExternalResult::LimitReached;
			const std::uintptr_t tag = ops_.EnsureTag(hwnd);
			const DWORD thread = ops_.Thread(hwnd);
			if (!tag || !thread) return ExternalResult::InvalidWindow;
			Entry entry;
			entry.token = ++nextToken_;
			entry.plugin = plugin;
			entry.hwnd = hwnd;
			entry.tag = tag;
			entry.thread = thread;
			entry.anchor = anchor;
			// 原 owner 若本来就是 Inkeys 的窗口，解除时不能再挂回去：那时它可能已经销毁。
			const HWND original = ops_.Owner(hwnd);
			entry.originalOwner = original && (original == bar_ || original == canvas_ || original == settingOwner_) ? nullptr : original;
			entry.originalTopmost = ops_.Topmost(hwnd);
			entries_.push_back(std::move(entry));
			Apply(entries_.back());
			token = entries_.back().token;
			return ExternalResult::Ok;
		}

		[[nodiscard]] ExternalResult SetAnchor(std::uint64_t token, ExternalAnchor anchor)
		{
			std::scoped_lock lock(mutex_);
			PruneLocked();
			Entry* entry = Find(token);
			if (!entry) return ExternalResult::NotFound;
			// 点位没变也重新排一次：用户点过插件窗口之后，它可能已经不在这个点位该在的位置。
			entry->anchor = anchor;
			entry->settled = false;
			Apply(*entry);
			return ExternalResult::Ok;
		}

		[[nodiscard]] ExternalState State(std::uint64_t token)
		{
			std::scoped_lock lock(mutex_);
			PruneLocked();
			const Entry* entry = Find(token);
			if (!entry) return ExternalState::Ended;
			if (entry->owner) return ExternalState::Active;
			if (entry->anchor == ExternalAnchor::Drawing && !entry->unresponsive && !settingOwner_) return ExternalState::Free;
			return ExternalState::Suspended;
		}

		// 解除并恢复原来的 owner。返回的窗口仍要由调用方恢复置顶标志。
		[[nodiscard]] std::optional<ExternalRelease> Detach(std::uint64_t token)
		{
			std::scoped_lock lock(mutex_);
			for (auto entry = entries_.begin(); entry != entries_.end(); ++entry)
			{
				if (entry->token != token) continue;
				const auto released = Release(*entry);
				entries_.erase(entry);
				return released;
			}
			return std::nullopt;
		}

		[[nodiscard]] std::vector<ExternalRelease> DetachPlugin(std::string_view plugin)
		{
			return DetachIf([plugin](const Entry& entry) { return entry.plugin == plugin; });
		}
		[[nodiscard]] std::vector<ExternalRelease> DetachAll()
		{
			return DetachIf([](const Entry&) { return true; });
		}

		// ---- 维护 ----

		[[nodiscard]] bool Empty() const { std::scoped_lock lock(mutex_); return entries_.empty(); }

		// 清掉已销毁的窗口，并把归属被外部改动过的窗口重新挂好。
		[[nodiscard]] std::vector<ExternalEntryView> Refresh()
		{
			std::scoped_lock lock(mutex_);
			PruneLocked();
			std::vector<ExternalEntryView> views;
			views.reserve(entries_.size());
			for (Entry& entry : entries_)
			{
				Apply(entry);
				views.push_back({ entry.token, entry.plugin, entry.hwnd, entry.thread, entry.anchor, entry.owner,
					entry.unresponsive, entry.owner && (entry.owner == bar_ || entry.owner == canvas_), entry.settled });
			}
			return views;
		}

		// 记录探测结果：无响应的立即解除，恢复响应的重新挂上。返回状态是否变化。
		[[nodiscard]] bool SetResponsive(std::uint64_t token, bool responsive)
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = Find(token);
			if (!entry || !Alive(*entry) || entry->unresponsive == !responsive) return false;
			entry->unresponsive = !responsive;
			Apply(*entry);
			return true;
		}

		// 层级已按 owner 调整完毕；期间归属变过则不算数。
		void MarkSettled(std::uint64_t token, HWND owner)
		{
			std::scoped_lock lock(mutex_);
			if (Entry* entry = Find(token); entry && entry->owner == owner) entry->settled = true;
		}

		// 最近一次拆输入队列失败的错误码，取出后清零。锁内不写日志，由持有者取走再写。
		[[nodiscard]] DWORD TakeSplitError() { std::scoped_lock lock(mutex_); return std::exchange(splitError_, DWORD{ 0 }); }

		// 掉出了该在的位置，需要重新整理。
		void MarkUnsettled(std::uint64_t token)
		{
			std::scoped_lock lock(mutex_);
			if (Entry* entry = Find(token)) entry->settled = false;
		}

		// ---- 定格排除 ----

		[[nodiscard]] ExternalResult SetFreezeExcluded(std::string_view plugin, HWND hwnd, bool excluded)
		{
			std::scoped_lock lock(mutex_);
			std::erase_if(freeze_, [this](const Freeze& item) { return ops_.Tag(item.hwnd) != item.tag; });
			std::size_t count = 0;
			for (auto item = freeze_.begin(); item != freeze_.end(); ++item)
			{
				if (item->plugin != plugin) continue;
				++count;
				if (item->hwnd != hwnd) continue;
				if (!excluded) freeze_.erase(item);
				return ExternalResult::Ok;
			}
			if (!excluded) return ExternalResult::Ok;
			if (count >= ExternalWindowLimit) return ExternalResult::LimitReached;
			const std::uintptr_t tag = ops_.EnsureTag(hwnd);
			if (!tag) return ExternalResult::InvalidWindow;
			freeze_.push_back({ std::string(plugin), hwnd, tag });
			return ExternalResult::Ok;
		}
		void RemoveFreezePlugin(std::string_view plugin)
		{
			std::scoped_lock lock(mutex_);
			std::erase_if(freeze_, [plugin](const Freeze& item) { return item.plugin == plugin; });
		}
		// 多个插件登记同一个窗口时会重复出现，由排除列表统一去重。
		[[nodiscard]] std::vector<HWND> FreezeWindows()
		{
			std::scoped_lock lock(mutex_);
			std::erase_if(freeze_, [this](const Freeze& item) { return ops_.Tag(item.hwnd) != item.tag; });
			std::vector<HWND> windows;
			windows.reserve(freeze_.size());
			for (const Freeze& item : freeze_) windows.push_back(item.hwnd);
			return windows;
		}

	private:
		struct Entry
		{
			std::uint64_t token = 0;
			std::string plugin;
			HWND hwnd = nullptr;
			std::uintptr_t tag = 0;
			DWORD thread = 0;
			ExternalAnchor anchor = ExternalAnchor::Bar;
			HWND originalOwner = nullptr;
			bool originalTopmost = false;
			HWND owner = nullptr;
			bool unresponsive = false;
			bool settled = false;
			bool touched = false; // 挂上过；没挂上过的窗口解除时不动它的置顶标志
		};
		struct Freeze
		{
			std::string plugin;
			HWND hwnd = nullptr;
			std::uintptr_t tag = 0;
		};

		// 句柄可能被系统重新分配给别的窗口，所以要连标记一起核对。
		[[nodiscard]] bool Alive(const Entry& entry) { return ops_.Tag(entry.hwnd) == entry.tag; }
		void PruneLocked() { std::erase_if(entries_, [this](const Entry& entry) { return !Alive(entry); }); }
		[[nodiscard]] Entry* Find(std::uint64_t token)
		{
			const auto entry = std::find_if(entries_.begin(), entries_.end(), [token](const Entry& item) { return item.token == token; });
			return entry == entries_.end() ? nullptr : &*entry;
		}
		[[nodiscard]] HWND Target(const Entry& entry) const noexcept
		{
			if (entry.unresponsive) return nullptr;
			switch (entry.anchor)
			{
			case ExternalAnchor::Bar: return bar_;
			case ExternalAnchor::Canvas: return canvas_;
			default: return settingOwner_;
			}
		}
		void Apply(Entry& entry)
		{
			if (!Alive(entry)) return;
			const HWND target = Target(entry);
			const HWND wanted = target ? target : entry.originalOwner;
			if (entry.owner != target) entry.settled = false;
			const bool relink = ops_.Owner(entry.hwnd) != wanted;
			if (relink && !ops_.SetOwner(entry.hwnd, wanted))
			{
				// 原 owner 可能已经不在了：解除必须成功，退到没有 owner。
				if (target || !ops_.SetOwner(entry.hwnd, nullptr)) { entry.owner = nullptr; entry.settled = false; return; }
				entry.originalOwner = nullptr;
			}
			// 系统会把 owner 与 owned 窗口的线程连到同一条输入队列，鼠标消息互相等待，拖动明显卡顿，所以每次挂上都要拆开。
			// 首次挂接、恢复响应、目标重建、场景切换都经过这里。
			if (target && (relink || entry.owner != target))
				if (const DWORD error = ops_.SplitInput(entry.hwnd, target)) splitError_ = error;
			entry.owner = target;
			if (target) entry.touched = true;
		}
		void ApplyAll() { for (Entry& entry : entries_) Apply(entry); }
		[[nodiscard]] ExternalRelease Release(Entry& entry)
		{
			if (!Alive(entry)) return {};
			if (ops_.Owner(entry.hwnd) != entry.originalOwner && !ops_.SetOwner(entry.hwnd, entry.originalOwner))
				(void)ops_.SetOwner(entry.hwnd, nullptr);
			return { entry.hwnd, entry.tag, entry.touched && !entry.originalTopmost };
		}
		template <class Match>
		[[nodiscard]] std::vector<ExternalRelease> DetachIf(Match&& match)
		{
			std::scoped_lock lock(mutex_);
			std::vector<ExternalRelease> released;
			for (Entry& entry : entries_)
				if (match(entry)) if (const auto item = Release(entry); item.hwnd) released.push_back(item);
			std::erase_if(entries_, match);
			return released;
		}

		mutable std::mutex mutex_;
		Ops ops_;
		HWND bar_ = nullptr;
		HWND canvas_ = nullptr;
		HWND settingOwner_ = nullptr;
		std::uint64_t nextToken_ = 0;
		DWORD splitError_ = 0;
		std::vector<Entry> entries_;
		std::vector<Freeze> freeze_;
	};
}
