#pragma once

#include <windows.h>

#include <algorithm>
#include <chrono>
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
		Suspended,  // 暂时解除：目标窗口不存在、正在换到目标所在的窗口层，或本窗口没有响应；会自动恢复
		Ended,      // 已解除，或窗口已销毁
	};

	enum class ExternalResult : std::uint8_t { Ok, InvalidWindow, AlreadyAttached, LimitReached, NotFound, Stopped };

	// 每个插件的数量上限，挂接与定格排除各自计算。
	inline constexpr std::size_t ExternalWindowLimit = 16;

	// 请窗口所在线程切换置顶。由持有登记表的一方在锁外提交。
	struct ExternalLayerRequest
	{
		HWND hwnd = nullptr;
		std::uintptr_t tag = 0; // 动窗口之前再核对一次，期间句柄可能已分配给别的窗口
		bool topmost = false;
	};

	// 改挂持续失败与恢复各报告一次；error 为 0 表示已恢复。
	struct ExternalLinkReport
	{
		std::string plugin;
		HWND hwnd = nullptr;
		ExternalAnchor anchor = ExternalAnchor::Bar;
		DWORD error = 0;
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
		bool waiting = false;       // 正在换层，或有目标但还没挂上：此时不参与排位
		std::uint64_t revision = 0; // 每次需要重新排位时加一，排完时核对，免得旧的结果盖掉新的要求
		bool mayDrift = false;      // 先后提交过方向相反的换层请求，可能还有迟到的，排好之后也要核对置顶
	};

	// Ops 需要提供：
	//   std::uintptr_t EnsureTag(HWND)   给本进程的窗口打上（或取回）本次登记的标记，失败返回 0
	//   std::uintptr_t Tag(HWND)         窗口不存在或没有标记时返回 0
	//   DWORD Thread(HWND)、HWND Owner(HWND)、bool Topmost(HWND)
	//   DWORD SetOwner(HWND, HWND)       改 owner 并确认生效，成功返回 0；不得等待窗口所在线程
	//   DWORD SplitInput(HWND, HWND)     拆开两个窗口所在线程的输入队列，归属不变；本来就没连着也算成功，返回 0
	//
	// 换层：开启超级置顶时，置顶窗口在更高的系统窗口层，系统拒绝跨层改挂并报 87（见任务 12-26-whiteboard-exit-owner-87）。
	// 插件窗口可能停住，不能同步等它换层，所以规则是：
	//  - 登记表只记下要换的方向，由维护线程在锁外异步提交。同一线程提交给同一窗口的请求按先后执行，最后提交的决定最终状态。
	//  - 平时每个窗口最多一个请求，读回确认之前不挂接、不排位，解除了也不丢登记。
	//  - 一秒没确认不代表它不会再执行，所以不当作没发生，而是按现在需要的方向再提交一次。
	//  - 解除后至少提交过一次最初的方向，才允许按时限结束。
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
			// 插件事先自己挂在它上面的，解除时也不能再挂回去。
			for (Entry& entry : entries_)
			{
				if (entry.originalOwner != target) continue;
				entry.originalOwner = nullptr;
				if (entry.leaving && Alive(entry) && ops_.Owner(entry.hwnd) == target) (void)ops_.SetOwner(entry.hwnd, nullptr);
			}
			ApplyAll();
		}

		// ---- 挂接 ----

		// 调用方负责先确认 hwnd 是本进程的顶层窗口。
		[[nodiscard]] ExternalResult Attach(std::string_view plugin, HWND hwnd, ExternalAnchor anchor, std::uint64_t& token)
		{
			token = 0;
			std::string name(plugin); // 可能失败的分配放在登记之前
			std::scoped_lock lock(mutex_);
			PruneLocked();
			if (stopped_ || std::find(closed_.begin(), closed_.end(), plugin) != closed_.end()) return ExternalResult::Stopped;
			std::size_t count = 0;
			Entry* revived = nullptr;
			for (Entry& entry : entries_)
			{
				// 上一次解除还没恢复完就又挂上：接着用原来的登记，最初的状态与还没执行的请求都不丢。
				if (entry.leaving) { if (entry.hwnd == hwnd) revived = &entry; continue; }
				if (entry.hwnd == hwnd) return ExternalResult::AlreadyAttached;
				if (entry.plugin == plugin) ++count;
			}
			if (count >= ExternalWindowLimit) return ExternalResult::LimitReached;
			if (!revived)
			{
				const std::uintptr_t tag = ops_.EnsureTag(hwnd);
				const DWORD thread = ops_.Thread(hwnd);
				if (!tag || !thread) return ExternalResult::InvalidWindow;
				Entry entry;
				entry.serial = ++nextSerial_;
				entry.hwnd = hwnd;
				entry.tag = tag;
				entry.thread = thread;
				// 原 owner 若本来就是 Inkeys 的窗口，解除时不能再挂回去：那时它可能已经销毁。
				const HWND original = ops_.Owner(hwnd);
				if (original && original != bar_ && original != canvas_ && original != settingOwner_)
				{
					// 打不上标记（例如属于别的进程）就无法确认以后还是它，解除时不挂回。
					entry.originalOwnerTag = ops_.EnsureTag(original);
					if (entry.originalOwnerTag) entry.originalOwner = original;
				}
				entry.originalTopmost = ops_.Topmost(hwnd);
				entries_.push_back(std::move(entry));
				revived = &entries_.back();
			}
			revived->token = ++nextToken_;
			revived->plugin = std::move(name);
			revived->anchor = anchor;
			revived->leaving = false;
			revived->busySince = Clock::now();
			Unsettle(*revived);
			Apply(*revived);
			token = revived->token;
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
			Unsettle(*entry);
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

		// 解除：当场离开 Inkeys 的窗口。原来的 owner 与置顶状态随后由维护流程恢复。返回是否有登记。
		bool Detach(std::uint64_t token)
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = Find(token);
			if (!entry) return false;
			Leave(*entry);
			std::erase_if(entries_, [this](Entry& item) { return item.leaving && RestoreStep(item); });
			return true;
		}
		// 插件已停止：解除它的全部窗口，并且不再接受它的挂接，正在进行中的调用也一样。
		void DetachPlugin(std::string_view plugin)
		{
			std::scoped_lock lock(mutex_);
			for (Entry& entry : entries_) if (entry.plugin == plugin) Leave(entry);
			std::erase_if(entries_, [this](Entry& item) { return item.leaving && RestoreStep(item); });
			if (std::find(closed_.begin(), closed_.end(), plugin) == closed_.end()) closed_.emplace_back(plugin);
		}
		// 服务停止的第一步：全部离开 Inkeys 的窗口，不再接受挂接与排位。已经开始的排位可能还没落下，
		// 所以登记留着，等窗口线程结束后再由调用方维护到恢复完（见 ExternalWindowHost::Finish）。
		void Close()
		{
			std::scoped_lock lock(mutex_);
			stopped_ = true;
			for (Entry& entry : entries_) Leave(entry);
		}
		// 服务停止的最后一步：丢掉剩下的登记，服务可以重新启动。
		void Reset()
		{
			std::scoped_lock lock(mutex_);
			entries_.clear();
			stopped_ = false;
		}

		// ---- 维护 ----

		[[nodiscard]] bool Empty() const { std::scoped_lock lock(mutex_); return entries_.empty(); }
		// 是否还有窗口没恢复完。只为防止迟到请求而多留的不算。
		[[nodiscard]] bool Restoring() const
		{
			std::scoped_lock lock(mutex_);
			return std::any_of(entries_.begin(), entries_.end(), [](const Entry& entry) { return entry.leaving && (entry.wanted || entry.asked || entry.placing); });
		}

		// 清掉已销毁的窗口，并把归属被外部改动过的窗口重新挂好。
		[[nodiscard]] std::vector<ExternalEntryView> Refresh()
		{
			std::scoped_lock lock(mutex_);
			PruneLocked();
			std::erase_if(entries_, [this](Entry& entry) { return entry.leaving && RestoreStep(entry); });
			std::vector<ExternalEntryView> views;
			views.reserve(entries_.size());
			for (Entry& entry : entries_)
			{
				if (entry.leaving) continue;
				Apply(entry);
				if (entry.linkError && !entry.linkReported && Clock::now() - entry.linkFailedAt >= LayerRetry)
				{
					entry.linkReported = true;
					linkReports_.push_back({ entry.plugin, entry.hwnd, entry.anchor, entry.linkError });
				}
				views.push_back({ entry.token, entry.plugin, entry.hwnd, entry.thread, entry.anchor, entry.owner,
					entry.unresponsive, entry.owner && (entry.owner == bar_ || entry.owner == canvas_), entry.settled,
					!entry.owner && (entry.asked || Target(entry)), entry.revision, entry.overlapped });
			}
			return views;
		}

		// 取出要提交的换层请求。只能由不拥有插件窗口的线程在锁外提交：在窗口自己的线程上会变成同步调用，重入登记表。
		[[nodiscard]] std::vector<ExternalLayerRequest> TakeLayerRequests()
		{
			std::scoped_lock lock(mutex_);
			std::vector<ExternalLayerRequest> requests;
			for (Entry& entry : entries_)
			{
				if (!entry.wanted || !Alive(entry)) continue;
				const bool topmost = *std::exchange(entry.wanted, std::nullopt);
				if (entry.asked && *entry.asked != topmost) entry.overlapped = true;
				entry.asked = topmost;
				entry.askedAt = Clock::now();
				entry.touched = true;
				requests.push_back({ entry.hwnd, entry.tag, *entry.asked });
			}
			return requests;
		}

		// 有窗口正在换层或恢复，要尽快再看一次。从这次变化算起超过时限仍没换成的，按普通周期重试。
		[[nodiscard]] bool Pending() const
		{
			std::scoped_lock lock(mutex_);
			return std::any_of(entries_.begin(), entries_.end(), [now = Clock::now()](const Entry& entry)
				{ return !entry.unresponsive && now - entry.busySince < LayerRetry && (entry.leaving || entry.asked || entry.wanted || entry.linkError); });
		}
		[[nodiscard]] std::vector<ExternalLinkReport> TakeLinkReports() { std::scoped_lock lock(mutex_); return std::exchange(linkReports_, {}); }

		// 记录探测结果：无响应的立即解除，恢复响应的重新挂上。返回状态是否变化。
		[[nodiscard]] bool SetResponsive(std::uint64_t token, bool responsive)
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = Find(token);
			if (!entry || !Alive(*entry) || entry->unresponsive == !responsive) return false;
			entry->unresponsive = !responsive;
			entry->askedAt = entry->busySince = Clock::now(); // 停住期间请求不会执行，恢复后重新计时
			Apply(*entry);
			return true;
		}

		// 排位在锁外进行，期间可能被解除、重新挂接或换点位。开始时核对快照仍然有效；结束之前登记不会消失，
		// 所以期间解除的窗口会在排位之后才恢复。返回 0 表示不用排。
		[[nodiscard]] std::uint64_t BeginPlace(const ExternalEntryView& view)
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = Find(view.token);
			if (stopped_ || !entry || !Alive(*entry) || entry->revision != view.revision || entry->asked || entry->unresponsive) return 0;
			entry->placing = true;
			entry->touched = true;
			return entry->serial;
		}
		// 返回这次排位是否算数。
		bool EndPlace(std::uint64_t serial, const ExternalEntryView& view, bool placed)
		{
			std::scoped_lock lock(mutex_);
			const auto entry = std::find_if(entries_.begin(), entries_.end(), [serial](const Entry& item) { return item.serial == serial; });
			if (entry == entries_.end()) return false;
			entry->placing = false;
			if (!placed || entry->leaving || entry->token != view.token || entry->revision != view.revision || entry->owner != view.owner) return false;
			entry->settled = true;
			return true;
		}

		// 最近一次拆输入队列失败的错误码，取出后清零。锁内不写日志，由持有者取走再写。
		[[nodiscard]] DWORD TakeSplitError() { std::scoped_lock lock(mutex_); return std::exchange(splitError_, DWORD{ 0 }); }

		// 掉出了该在的位置，需要重新整理。
		void MarkUnsettled(std::uint64_t token)
		{
			std::scoped_lock lock(mutex_);
			if (Entry* entry = Find(token)) Unsettle(*entry);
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
		using Clock = std::chrono::steady_clock;
		static constexpr std::chrono::seconds LayerRetry{ 1 };   // 换层请求多久没确认就再提交一次，也是频繁检查的时限和改挂失败多久后写日志
		static constexpr std::chrono::seconds RestoreLimit{ 2 }; // 提交过最后一次恢复之后，最多再等这么久

		struct Entry
		{
			std::uint64_t token = 0;
			std::uint64_t serial = 0; // 登记本身的编号，解除后重新挂接时不变
			std::string plugin;
			HWND hwnd = nullptr;
			std::uintptr_t tag = 0;
			DWORD thread = 0;
			ExternalAnchor anchor = ExternalAnchor::Bar;
			HWND originalOwner = nullptr;
			std::uintptr_t originalOwnerTag = 0;
			bool originalTopmost = false;
			HWND owner = nullptr;
			bool unresponsive = false;
			bool settled = false;
			std::uint64_t revision = 0;
			bool touched = false;           // 宿主动过它的置顶；没动过的窗口解除时保持原样
			bool placing = false;           // 窗口线程正在排它的位置
			std::optional<bool> wanted;     // 要换到的置顶状态，等维护线程提交
			std::optional<bool> asked;      // 已提交、还没确认执行的请求
			std::chrono::steady_clock::time_point askedAt{};
			bool overlapped = false;        // 前一个请求还没确认就提交了相反的：读到的状态不足以说明都已执行
			HWND lastTarget = nullptr;
			std::chrono::steady_clock::time_point busySince{}; // 最近一次需要调整的起点：换目标、解除、恢复响应
			bool leaving = false;           // 已解除，只等恢复原状
			DWORD linkError = 0;            // 挂不到目标上的错误码，0 为正常
			std::chrono::steady_clock::time_point linkFailedAt{};
			bool linkReported = false;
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
			const auto entry = std::find_if(entries_.begin(), entries_.end(), [token](const Entry& item) { return item.token == token && !item.leaving; });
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
		static void Unsettle(Entry& entry) noexcept { entry.settled = false; ++entry.revision; }
		// 已提交的换层请求是否还没确认执行。
		[[nodiscard]] bool Crossing(Entry& entry)
		{
			if (entry.asked && ops_.Topmost(entry.hwnd) == *entry.asked) entry.asked.reset();
			return entry.asked.has_value();
		}
		[[nodiscard]] static bool Overdue(const Entry& entry) { return !entry.unresponsive && Clock::now() - entry.askedAt >= LayerRetry; }
		[[nodiscard]] bool OriginalAlive(const Entry& entry)
		{
			return entry.originalOwner && ops_.Thread(entry.originalOwner) && ops_.Tag(entry.originalOwner) == entry.originalOwnerTag;
		}
		void Apply(Entry& entry)
		{
			if (!Alive(entry)) return;
			const HWND target = Target(entry);
			if (!target && entry.originalOwner && !OriginalAlive(entry)) entry.originalOwner = nullptr;
			const HWND wanted = target ? target : entry.originalOwner;
			if (entry.owner != target) Unsettle(entry);
			if (entry.lastTarget != target) { entry.lastTarget = target; entry.busySince = Clock::now(); }
			entry.wanted.reset();
			if (Crossing(entry))
			{
				// 请求执行之前谁也不挂，只保证已经离开旧目标：它可能马上就要最小化或销毁。
				if (const HWND current = ops_.Owner(entry.hwnd); current && current != wanted) (void)ops_.SetOwner(entry.hwnd, nullptr);
				entry.owner = nullptr;
				if (Overdue(entry)) entry.wanted = target ? ops_.Topmost(target) : entry.anchor == ExternalAnchor::Drawing ? false : *entry.asked;
				return;
			}
			const bool relink = ops_.Owner(entry.hwnd) != wanted;
			if (const DWORD error = relink ? ops_.SetOwner(entry.hwnd, wanted) : ERROR_SUCCESS)
			{
				(void)ops_.SetOwner(entry.hwnd, nullptr);
				entry.owner = nullptr;
				if (!target) return; // 原 owner 在另一层：排成普通窗口之后再挂回去
				if (!entry.linkError) entry.linkFailedAt = Clock::now();
				entry.linkError = error;
				// 两边置顶状态不同就按跨层处理：先换层，再挂接。
				if (const bool topmost = ops_.Topmost(target); ops_.Topmost(entry.hwnd) != topmost) entry.wanted = topmost;
				return;
			}
			if (target && entry.linkReported) linkReports_.push_back({ entry.plugin, entry.hwnd, entry.anchor, 0 });
			entry.linkReported = false;
			entry.linkError = 0;
			// 系统会把 owner 与 owned 窗口的线程连到同一条输入队列，鼠标消息互相等待，拖动明显卡顿，所以每次挂上都要拆开。
			// 首次挂接、恢复响应、目标重建、场景切换都经过这里。
			if (target && (relink || entry.owner != target))
				if (const DWORD error = ops_.SplitInput(entry.hwnd, target)) splitError_ = error;
			entry.owner = target;
			if (target) entry.touched = true;
		}
		void ApplyAll() { for (Entry& entry : entries_) if (!entry.leaving) Apply(entry); }
		// 当场离开 Inkeys 的窗口；同层时原 owner 也当场挂回。
		void Leave(Entry& entry)
		{
			if (entry.leaving || !Alive(entry)) return;
			entry.leaving = true;
			entry.unresponsive = false; // 解除后不再探测
			entry.busySince = Clock::now();
			entry.owner = nullptr;
			entry.wanted.reset();
			if (!OriginalAlive(entry)) entry.originalOwner = nullptr;
			if (ops_.Owner(entry.hwnd) != entry.originalOwner && ops_.SetOwner(entry.hwnd, entry.originalOwner) != ERROR_SUCCESS)
				(void)ops_.SetOwner(entry.hwnd, nullptr);
		}
		// 已解除的窗口恢复一步：先恢复置顶状态，再挂回原 owner。返回真表示结束，可以删掉登记。
		[[nodiscard]] bool RestoreStep(Entry& entry)
		{
			if (!Alive(entry)) return true;
			entry.wanted.reset();
			if (entry.placing) return false; // 排位结束后才知道要恢复什么
			if (Crossing(entry))
			{
				// 方向不对的不必等它执行，紧接着提交最初的方向，由先后次序保证结果。
				if (*entry.asked != entry.originalTopmost) { entry.wanted = entry.originalTopmost; return false; }
				return Clock::now() - entry.askedAt >= RestoreLimit;
			}
			if (entry.touched && ops_.Topmost(entry.hwnd) != entry.originalTopmost) { entry.wanted = entry.originalTopmost; return false; }
			if (OriginalAlive(entry) && !ops_.Owner(entry.hwnd)) (void)ops_.SetOwner(entry.hwnd, entry.originalOwner);
			// 可能还有迟到的请求：多留一会儿，期间重新挂接才不会把中途的状态当成最初的状态。
			return !entry.overlapped || Clock::now() - entry.askedAt >= RestoreLimit;
		}

		mutable std::mutex mutex_;
		Ops ops_;
		HWND bar_ = nullptr;
		HWND canvas_ = nullptr;
		HWND settingOwner_ = nullptr;
		std::uint64_t nextToken_ = 0;
		std::uint64_t nextSerial_ = 0;
		std::vector<std::string> closed_; // 已停止的插件；同一次运行里不会再启动
		bool stopped_ = false;            // 服务正在停止
		DWORD splitError_ = 0;
		std::vector<ExternalLinkReport> linkReports_;
		std::vector<Entry> entries_;
		std::vector<Freeze> freeze_;
	};
}
