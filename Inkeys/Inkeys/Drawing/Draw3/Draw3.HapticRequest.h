#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>

namespace Inkeys::Drawing::Draw3::Haptics
{
	inline constexpr std::uint64_t ClickLifetimeMs = 250;
	inline constexpr std::uint64_t ContactLifetimeMs = 5000;
	struct Context
	{
		std::uint64_t run = 0;
		std::uint64_t canvas = 0;
		bool operator==(const Context&) const = default;
	};

	// UI 操作自身可以切换/隐藏画布；点击资格由 Host/开关代际和接触凭据决定。
	inline Context ButtonContext(std::uint64_t run) noexcept { return { run, 0 }; }

	// Hard 撤销的唤醒句柄（W10）：邮箱持有，凭据只存弱引用；Host 停止时清空回调，之后的撤销不再唤醒。
	struct ClickWake
	{
		std::mutex mutex;
		std::function<void()> wake;
	};

	// 同一接触的消息、按下上下文和绘制请求共用凭据，取消不依赖队列空位。
	// 有效期从按钮激活时刻起算：按下激活、长按成功时接触仍按下也可发布；upAt 仅供 Up 精确匹配与诊断。
	struct ClickSource
	{
		Context context;
		std::uint32_t pointerId = 0;
		std::uint64_t downAt = 0;
		std::atomic<std::uint64_t> upAt = 0;
		std::atomic_bool submitted = false;

		// 状态与首次激活时刻单次原子提交（E3，design §7、§10.4）：低 2 位 Pending / Activated / Revoked，高位为激活时刻（毫秒）。
		// 撤销保留原激活时刻（诊断与普通 Leave 的保留判定仍可读）。
		enum class State : std::uint64_t { Pending = 0, Activated = 1, Revoked = 2 };
		// 单次快照：状态与激活时刻来自同一次读取。
		struct Snapshot { State state; std::uint64_t activatedAt; };
		Snapshot Load() const noexcept
		{
			const auto value = state_.load(std::memory_order_acquire);
			return { static_cast<State>(value & 3u), value >> 2 };
		}
		State StateNow() const noexcept { return Load().state; }
		bool Valid() const noexcept { return StateNow() != State::Revoked; }
		std::uint64_t ActivatedAt() const noexcept { return state_.load(std::memory_order_acquire) >> 2; }
		// 只有 Pending→Activated 发布激活时刻；已激活不推迟首个时刻，已撤销不发布。返回是否仍有效。
		// now 须满足 0 < now < 2^62（调用方为 GetTickCount64 或测试手动时钟）。
		bool ActivateAt(std::uint64_t now) noexcept
		{
			auto value = state_.load(std::memory_order_acquire);
			while ((value & 3u) == static_cast<std::uint64_t>(State::Pending))
				if (state_.compare_exchange_weak(value, (now << 2) | static_cast<std::uint64_t>(State::Activated),
					std::memory_order_acq_rel, std::memory_order_acquire)) return true;
			return (value & 3u) != static_cast<std::uint64_t>(State::Revoked);
		}
		// 无条件撤销（Hard：真实取消、身份不符、Host 停止等）。返回撤销前是否有效。
		// 已交给绘制线程的凭据由有效转为撤销时唤醒绘制线程复核（W10：已播放的 Click 由仲裁器 #1 解绑停止）。
		bool RevokeHard() noexcept
		{
			auto value = state_.load(std::memory_order_acquire);
			while ((value & 3u) != static_cast<std::uint64_t>(State::Revoked))
				if (state_.compare_exchange_weak(value, (value & ~std::uint64_t{ 3 }) | static_cast<std::uint64_t>(State::Revoked),
					std::memory_order_acq_rel, std::memory_order_acquire))
				{
					if (const auto wake = wake_.load(std::memory_order_acquire).lock())
					{
						std::lock_guard lock(wake->mutex);
						if (wake->wake) wake->wake();
					}
					return true;
				}
			return false;
		}
		// 发布到邮箱时登记唤醒句柄（弱引用）。
		void AttachWake(const std::shared_ptr<ClickWake>& wake) noexcept { wake_.store(wake, std::memory_order_release); }
		// 只撤销未激活的凭据（切换事务派生的取消、普通终态失配）；已激活保留。返回是否撤销。
		bool RevokePending() noexcept
		{
			auto expected = static_cast<std::uint64_t>(State::Pending);
			return state_.compare_exchange_strong(expected, static_cast<std::uint64_t>(State::Revoked),
				std::memory_order_acq_rel, std::memory_order_acquire);
		}

		bool Current(Context current, std::uint64_t now) const noexcept
		{
			const auto value = state_.load(std::memory_order_acquire);
			const auto activated = value >> 2;
			return current.run && context == current && pointerId &&
				(value & 3u) == static_cast<std::uint64_t>(State::Activated) && activated && now >= activated &&
				now - activated <= ClickLifetimeMs && now >= downAt && now - downAt <= ContactLifetimeMs;
		}
	private:
		std::atomic<std::uint64_t> state_ = 0;
		std::atomic<std::weak_ptr<ClickWake>> wake_;
	};
	using Click = std::shared_ptr<ClickSource>;

	// 激光笔与其他书写工具一样允许连续波形（实机 12-12，激光笔用 InkContinuous）。
	inline bool ContinuousAllowed(bool selection, bool visible, bool blocked,
		bool quarantined, bool pan, bool suppressed) noexcept
	{
		return !selection && visible && !blocked && !quarantined && !pan && !suppressed;
	}

	// 画布范围变化只终止画布绑定，不能截断刚被选择/隐藏按钮启动的独立反馈。
	inline bool CanvasBindingInvalid(bool bound, bool leave, bool allowed, bool revisionMatches) noexcept
	{
		return bound && (leave || !allowed || !revisionMatches);
	}

	struct CanvasPointerRequest
	{
		std::uint32_t pointerId = 0;
		std::uint32_t cursorId = 0;
		bool eraserHint = false;
		bool inContact = false;
		std::uint64_t revision = 0;
		std::uintptr_t window = 0; // 建立范围的消息所属窗口（门禁恢复补登记只在同一窗口生效）
		bool rearmed = false;      // 门禁恢复补登记重建的范围：不是笔重新进入，不结束路由沿用（E2b）
	};

	inline bool SameCanvasBinding(const CanvasPointerRequest& bound, const CanvasPointerRequest& request) noexcept
	{
		return request.pointerId && request.cursorId && request.revision && bound.pointerId == request.pointerId &&
			bound.cursorId == request.cursorId && bound.revision == request.revision;
	}
	// Pointer 范围身份与 RTS 笔划分开：普通抬笔停止播放，但下一笔仍可核对同一 tablet cursor。
	class CanvasPointerMailbox
	{
	public:
		// clock：清除范围（Leave）时记录时刻的 QPC 时钟（E2b 悬停层据此作废 Leave 之前的悬停样本）；为空不记录。
		explicit CanvasPointerMailbox(std::int64_t (*clock)() noexcept = nullptr) noexcept : clock_(clock) {}
		struct State { CanvasPointerRequest pending; bool leave; };
		// 最近一次清除范围的 QPC 时刻（未记录为 0）。
		std::int64_t LeaveQpc() const noexcept { std::lock_guard lock(mutex_); return leaveQpc_; }
		State Inspect() const noexcept { std::lock_guard lock(mutex_); return { pending_, leave_ }; }
		std::uint64_t Revision() const noexcept { return revision_.load(std::memory_order_acquire); }
		void Reset() noexcept
		{
			std::lock_guard lock(mutex_);
			if (range_.pointerId || pending_.pointerId || contactValid_) ClearRange();
			activeCursor_ = 0; contactValid_ = false; candidate_ = {};
		}
		// 门禁关闭的重置（实机 12-11，绘制线程）：与 Reset 相同，但把未在接触中的现有范围留作补登记候选。
		// RTS 模式下画布窗口只收到 Enter / Leave，笔一直悬停不会再有新的范围请求；Leave、取消等窗口侧 Reset 清除候选。
		void ResetForGate() noexcept
		{
			std::lock_guard lock(mutex_);
			// 只保留由悬停消息建立的范围（消息未标接触）；接触消息建立的范围作废候选。范围已空时沿用之前保存的候选；
			// 同一范围内的普通 RTS 接触不作废候选（取消、身份冲突经 ClearRange 作废），补登记等接触结束后进行。
			if (range_.pointerId) candidate_ = range_.inContact ? CanvasPointerRequest{} : range_;
			if (range_.pointerId || pending_.pointerId || contactValid_) ClearRange(true);
			activeCursor_ = 0; contactValid_ = false;
		}
		// 门禁恢复补登记（绘制线程）：候选来自当前绘制目标窗口、范围仍空且不在接触中时，以新代际重建范围请求。
		// 候选只用一次；窗口不符或已有新范围时丢弃，不让旧场景的身份借门禁恢复复活。
		// 返回 1 已重建；0 无候选或已丢弃；-1 RTS 接触未结束，候选保留待接触结束后再试（门禁恢复后紧接落笔的情形）。
		int Rearm(std::uintptr_t window) noexcept
		{
			std::lock_guard lock(mutex_);
			if (!candidate_.pointerId) return 0;
			if (contactValid_) return -1;
			const auto candidate = std::exchange(candidate_, CanvasPointerRequest{});
			if (!window || candidate.window != window || range_.pointerId) return 0;
			const auto revision = revision_.fetch_add(1, std::memory_order_acq_rel) + 1;
			range_ = pending_ = candidate;
			range_.revision = pending_.revision = revision;
			range_.inContact = pending_.inContact = false;
			range_.rearmed = pending_.rearmed = true;
			sourceGeneration_ = 0;
			return 1;
		}
		bool Begin(std::uint32_t cursor, std::uint32_t contact, std::uint64_t generation,
			bool trusted, bool anotherPen, const char** reason = nullptr, std::uint32_t context = 0, std::uint64_t sourceGeneration = 0) noexcept
		{
			std::lock_guard lock(mutex_);
			activeCursor_ = trusted && !anotherPen ? cursor : 0;
			contact_ = contact; generation_ = generation; context_ = context; contactValid_ = true;
			contactRangeRevision_ = range_.revision;
			// 范围为空、只剩补登记候选时同样核对身份：另一支笔（或身份不明）落笔作废候选，同笔照常等待 Up 后补登记（Codex r3）。
			if (!range_.pointerId && candidate_.pointerId && candidate_.cursorId != activeCursor_) candidate_ = {};
			if (!activeCursor_ || (range_.pointerId && (range_.cursorId != activeCursor_ || (sourceGeneration_ && sourceGeneration_ != sourceGeneration))))
			{
				ClearRange();
				if (reason) *reason = anotherPen ? "multiple_pens" : !activeCursor_ ? "unknown_cursor" : "cursor_mismatch";
				return false;
			}
			sourceGeneration_ = sourceGeneration;
			pending_ = range_;
			if (reason) *reason = range_.pointerId ? "matched_range" : "await_range";
			return range_.pointerId != 0;
		}
		bool End(std::uint32_t contact, std::uint64_t generation, bool cancelled, std::uint32_t context = 0) noexcept
		{
			std::lock_guard lock(mutex_);
			// 旧接触迟到的终态不能停止后来一笔或清掉后来进入的范围。
			if (!contactValid_ || contact != contact_ || generation != generation_ || context != context_) return false;
			contactValid_ = false;
			if (range_.pointerId && contactRangeRevision_ != range_.revision) { activeCursor_ = 0; return false; }
			activeCursor_ = 0;
			pending_ = {};
			if (cancelled) ClearRange();
			return true;
		}
		bool Observe(std::uint32_t pointerId, bool eraserHint, bool start, bool inContact,
			std::uint32_t cursorId, const char** reason = nullptr, std::uintptr_t window = 0) noexcept
		{
			std::lock_guard lock(mutex_);
			if (!pointerId || !cursorId || !start || (activeCursor_ && activeCursor_ != cursorId))
			{
				if (reason) *reason = !pointerId ? "zero_pointer" : !cursorId ? "unknown_cursor"
					: !start ? "no_new_request" : "cursor_mismatch";
				if (start && (!cursorId || (activeCursor_ && activeCursor_ != cursorId))) ClearRange();
				return false;
			}
			// 同一范围的 Pointer Down 不另建代际；RTS 已负责每笔重新预设。
			if (range_.pointerId == pointerId && range_.cursorId == cursorId && range_.eraserHint == eraserHint)
			{ if (reason) *reason = "same_range"; return false; }
			const bool awaitingRange = !range_.pointerId;
			if (reason) *reason = "queued";
			candidate_ = {}; // 新的真实范围取代补登记候选
			const auto revision = revision_.fetch_add(1, std::memory_order_acq_rel) + 1;
			range_ = pending_ = { pointerId, cursorId, eraserHint, inContact, revision, window };
			if (contactValid_ && awaitingRange) contactRangeRevision_ = revision;
			if (!contactValid_) sourceGeneration_ = 0;
			return true;
		}
		bool Take(CanvasPointerRequest& request) noexcept
		{
			std::lock_guard lock(mutex_);
			request = pending_; pending_ = {};
			if (!request.pointerId) return false;
			leave_ = false;
			return true;
		}
		bool TakeLeave() noexcept
		{
			std::lock_guard lock(mutex_);
			const bool result = leave_; leave_ = false; return result;
		}
	private:
		// keepCandidate 只由 ResetForGate 传入：取消、身份冲突、Leave 等其他清除一律作废补登记候选。
		void ClearRange(bool keepCandidate = false) noexcept
		{
			revision_.fetch_add(1, std::memory_order_acq_rel);
			range_ = pending_ = {}; leave_ = true; sourceGeneration_ = 0;
			if (!keepCandidate) candidate_ = {};
			if (clock_) leaveQpc_ = clock_();
		}
		std::int64_t (*clock_)() noexcept = nullptr;
		std::int64_t leaveQpc_ = 0;
		mutable std::mutex mutex_;
		std::atomic<std::uint64_t> revision_ = 0;
		CanvasPointerRequest pending_, range_;
		std::uint32_t activeCursor_ = 0, contact_ = 0, context_ = 0;
		std::uint64_t generation_ = 0, sourceGeneration_ = 0, contactRangeRevision_ = 0;
		CanvasPointerRequest candidate_; // 门禁关闭时保留的补登记候选（只来自 ResetForGate）
		bool leave_ = false, contactValid_ = false;
	};
	// 按钮笔范围表：白板窗口 WndProc 线程记录在范围内的真实笔 Pointer，绘制线程按 tablet cursorId 精确且唯一对照取 pointerId。
	// 与画布范围（CanvasPointerMailbox）分开：不受 Pan/抑制门禁与 ResetHapticPointer 影响，只服务按钮单次反馈。
	class ButtonPenRange
	{
	public:
		// Enter/Down/Update 记录；cursor 未知时只移除该 pointer 的旧记录，不猜设备。
		// 满槽时新笔记不下，置溢出态使 Find 一律拒绝，不能在可能缺记录时报“唯一”。
		void Observe(std::uint32_t pointerId, std::uint32_t cursorId) noexcept
		{
			if (!pointerId) return;
			std::lock_guard lock(mutex_);
			Entry* free = nullptr;
			for (auto& entry : entries_)
			{
				if (entry.pointerId == pointerId)
				{
					entry = cursorId ? Entry{ pointerId, cursorId } : Entry{};
					// cursor 未知而清掉的若是最后一条，与 Remove 一样在表空时解除溢出。
					if (!cursorId && std::all_of(entries_.begin(), entries_.end(), [](const Entry& e) { return !e.pointerId; }))
						overflow_ = false;
					return;
				}
				if (!entry.pointerId && !free) free = &entry;
			}
			if (!cursorId) return;
			if (free) *free = { pointerId, cursorId };
			else overflow_ = true;
		}
		// Leave / 取消 / 失去捕获 / 离开范围。溢出态只在表完全空时解除：漏记的笔可能仍在范围内，
		// 腾出一个槽位不能证明它已离开。
		void Remove(std::uint32_t pointerId) noexcept
		{
			std::lock_guard lock(mutex_);
			bool empty = true;
			for (auto& entry : entries_)
			{
				if (entry.pointerId == pointerId) entry = {};
				empty = empty && !entry.pointerId;
			}
			if (empty) overflow_ = false;
		}
		// 取消模式、销毁、后端启停、窗口换绑：全部范围失效。
		void Clear() noexcept
		{
			std::lock_guard lock(mutex_);
			entries_ = {};
			overflow_ = false;
		}
		// 只接受同 cursorId 的唯一在范围笔；多笔歧义不回退“最近笔”。
		// pointerBackend 由调用方按当前接触的来源后端给出（不读记录）：Pointer 后端的接触号即 pointerId，须一致。
		std::uint32_t Find(std::uint32_t cursorId, std::uint32_t contactId, bool pointerBackend,
			const char** reason = nullptr) const noexcept
		{
			if (!cursorId) { if (reason) *reason = "unknown_cursor"; return 0; }
			std::lock_guard lock(mutex_);
			if (overflow_) { if (reason) *reason = "range_overflow"; return 0; }
			const Entry* match = nullptr;
			for (const auto& entry : entries_)
			{
				if (!entry.pointerId || entry.cursorId != cursorId) continue;
				if (match) { if (reason) *reason = "multiple_pens"; return 0; }
				match = &entry;
			}
			if (!match) { if (reason) *reason = "not_in_range"; return 0; }
			if (pointerBackend && match->pointerId != contactId) { if (reason) *reason = "pointer_mismatch"; return 0; }
			if (reason) *reason = "matched";
			return match->pointerId;
		}
	private:
		struct Entry
		{
			std::uint32_t pointerId = 0, cursorId = 0;
		};
		mutable std::mutex mutex_;
		std::array<Entry, 8> entries_{};
		bool overflow_ = false;
	};
	// 上层控件路由 Down 的按钮凭据：仅 cursor 已核对 Pointer 设备列表的 Pen 且范围表唯一命中；鼠标/手指/冲突/多笔无凭据。
	inline Click RoutedButtonClick(const ButtonPenRange& range, bool pen, std::uint32_t cursorId, bool cursorVerified,
		std::uint32_t contactId, bool pointerBackend, Context context, std::uint64_t now, const char** reason = nullptr) noexcept
	{
		if (reason) *reason = !pen ? "non_pen" : !cursorId ? "unknown_cursor" : !cursorVerified ? "unverified_cursor"
			: !context.run ? "host_stopped" : "none";
		if (!pen || !cursorId || !cursorVerified || !context.run) return {};
		const auto pointerId = range.Find(cursorId, contactId, pointerBackend, reason);
		if (!pointerId) return {};
		Click source;
		try { source = std::make_shared<ClickSource>(); }
		catch (...) { if (reason) *reason = "allocation_failed"; return {}; }
		source->context = context;
		source->pointerId = pointerId;
		source->downAt = now;
		return source;
	}
	// 只返回丢弃信息；由调用方在 mailbox 锁外输出诊断日志。
	struct ClickTakeDiagnostics
	{
		unsigned dropped = 0;
		std::uint32_t lastPointerId = 0;
		const char* lastReason = "none";
	};
	inline const char* ClickInactiveReason(const ClickSource& source, Context current,
		std::uint64_t now) noexcept
	{
		if (!current.run) return "host_stopped";
		if (source.context != current) return "context_changed";
		if (!source.pointerId) return "missing_pointer";
		const auto snapshot = source.Load();
		if (snapshot.state == ClickSource::State::Revoked) return "cancelled";
		const auto activated = snapshot.state == ClickSource::State::Activated ? snapshot.activatedAt : 0;
		if (!activated) return "not_activated";
		if (now < activated || now < source.downAt) return "clock_order";
		if (now - activated > ClickLifetimeMs || now - source.downAt > ContactLifetimeMs)
			return "expired";
		return "not_current";
	}
	class ClickMailbox
	{
	public:
		std::uint64_t Run() const noexcept { return run_.load(std::memory_order_acquire); }
		// 按钮开关只更新 Click 代际；不触碰画布范围，快速关开也不能复活旧请求。
		void SetEnabled(bool enabled) noexcept
		{
			std::lock_guard lock(mutex_);
			if (enabled_ == enabled) return;
			enabled_ = enabled;
			Clear();
			run_.store(running_ && enabled_ ? ++serial_ : 0, std::memory_order_release);
		}
		// Host 在 Start 后注入唤醒（W10）；Stop 先清空回调再清队，停止中的 Host 不被回调。
		void SetWake(std::function<void()> wake) noexcept
		{
			std::lock_guard lock(wake_->mutex);
			wake_->wake = std::move(wake);
		}
		void Start() noexcept
		{
			std::lock_guard lock(mutex_);
			Clear();
			running_ = true;
			run_.store(enabled_ ? ++serial_ : 0, std::memory_order_release);
		}
		void Stop() noexcept
		{
			{ std::lock_guard lock(wake_->mutex); wake_->wake = nullptr; }
			std::lock_guard lock(mutex_);
			running_ = false;
			run_.store(0, std::memory_order_release);
			Clear();
		}
		bool Publish(const Click& source, Context current, std::uint64_t now,
			const char** rejection = nullptr) noexcept
		{
			std::lock_guard lock(mutex_);
			if (rejection) *rejection = "none";
			if (!enabled_) { if (rejection) *rejection = "disabled"; return false; }
			if (!source) { if (rejection) *rejection = "missing_source"; return false; }
			if (current.run != Run()) { if (rejection) *rejection = "run_changed"; return false; }
			if (!source->Current(current, now))
			{
				if (rejection) *rejection = ClickInactiveReason(*source, current, now);
				return false;
			}
			for (auto& pending : pending_)
			{
				if (pending && !pending->Current(current, now)) pending.reset();
				if (pending) continue;
				if (source->submitted.exchange(true, std::memory_order_acq_rel))
				{
					if (rejection) *rejection = "duplicate";
					return false;
				}
				pending = source;
				source->AttachWake(wake_);
				return true;
			}
			if (rejection) *rejection = "mailbox_full";
			return false;
		}
		Click Take(Context current, std::uint64_t now,
			ClickTakeDiagnostics* diagnostics = nullptr) noexcept
		{
			std::lock_guard lock(mutex_);
			if (diagnostics) *diagnostics = {};
			// 调用方读取 run 之后按钮开关换代：旧 context 不得移走新 run 的有效项，留待调用方以新 run 重取。
			if (current.run != Run()) return {};
			for (auto& pending : pending_)
			{
				Click result = std::move(pending);
				if (result && result->Current(current, now)) return result;
				if (result && diagnostics)
				{
					++diagnostics->dropped;
					diagnostics->lastPointerId = result->pointerId;
					diagnostics->lastReason = ClickInactiveReason(*result, current, now);
				}
			}
			return {};
		}
	private:
		void Clear() noexcept
		{
			for (auto& pending : pending_)
			{
				if (pending) pending->RevokeHard();
				pending.reset();
			}
		}
		std::mutex mutex_;
		std::shared_ptr<ClickWake> wake_ = std::make_shared<ClickWake>();
		std::array<Click, 8> pending_{};
		std::atomic<std::uint64_t> run_ = 0;
		std::uint64_t serial_ = 0;
		bool enabled_ = true;
		bool running_ = false;
	};

	// 触觉轨迹自检接缝（E0）：仅 --draw3-haptic-trace-test 安装；生产为空指针，所有标记都不执行。
	// 标记只记账，不得改变被测代码的求值与顺序；Wait 类停点只在主循环顶部使用。
	enum class TracePoint : std::uint8_t
	{
		Iter,            // 主循环每轮开头（步进锁停点）
		Section,         // 触觉段进入
		SectionEnd,      // 触觉段退出
		IdleWait,        // 空闲等待（a: 0 即将进入普通等待、2 激光 Hold 等待、3 捕获唤醒代际后二次复查前、4 活动接触期限等待、5 紧邻无限 WaitDequeue）
		Route,           // processCommand 出口（text: 判定；a: cid；c: generation）
		Stroke,          // 实际建笔（a: cid；c: generation）
		Consume,         // 画布消费快照（a: cid；b: phase；c: generation）
		Retire,          // 笔划退休（a: cid；c: generation）
		Seal,            // seal 实际生效（a: force）
		Skip,            // 跳过触觉段的分支（text: 分支名）
		Site,            // 紧随其后的后端调用所属调用点（a: B 编号）；中间出现任何其他标记即作废
		PointerTakeLeave,// M12（a: leave）
		PointerTake,     // M13 成功（a: pointerId；b: cursorId；c: revision；value: eraserHint | inContact << 1）
		PointerReset,    // M6/M15 调用（text: 调用点）
		PointerBegin,    // M4（a: cursorId；b: matched；c: cid；text: reason）
		PointerEnd,      // M5/M18 尝试（a: cid；b: cancelled）
		PointerEndResult,// M5/M18 结果（b: 1 匹配并停止；0 不匹配）。掌触处的匹配结果由其后的 Stop 之前无 0 标记表示
		ClickTake,       // M16（object: 凭据地址或空；a: 丢弃数；b: 最后丢弃的 pointerId；text: 最后原因）
		ClickPass,       // 待发 Click 开始播放（object: 凭据地址）
		ClickGate,       // 待发 Click 被门禁保留（object；每项只记一次，E2a W4）
		ClickHold,       // 待发 Click 被异笔保护窗口保留（object；每项只记一次，E2a W5）
		ClickExpire,     // 待发 Click 失效丢弃（object；a: pointerId；text: 原因，E2a）
		HoverLayer,      // 悬停层进入或离开 Control（a: 1 进入 Control、0 离开；b: cursorId；text: 原因，E2b）
	};

	struct TraceEvent
	{
		TracePoint point = TracePoint::Iter;
		std::uint32_t a = 0, b = 0;
		std::uint64_t c = 0;
		std::int64_t value = 0;
		const void* object = nullptr;
		const char* text = nullptr;
	};

	// 返回边界注入点（只在可达性表 §9.4 批准的位置使用）。
	enum class TraceInject : std::uint8_t { CompositionChange, ManualCanvas, LatencyTripped, UlwFailed };

	class ITraceSink
	{
	public:
		virtual ~ITraceSink() = default;
		// 记账；测试为某标记布置分支屏障时可在此阻塞（只用于可达性表 §4.2 所列停点，均不持 DC 锁）。
		virtual void Mark(const TraceEvent& event) noexcept = 0;
		// 主循环顶部步进锁：测试线程放行前阻塞绘制线程（不持任何 DC 锁）。
		virtual void Park() noexcept = 0;
		// 触觉时钟（替换 Click 有效性相关的 GetTickCount64）。
		virtual std::uint64_t Now() noexcept = 0;
		virtual bool Inject(TraceInject point) noexcept = 0;
		// 悬停层测试接缝（E2b）：返回 true 时以测试值替换上层提交键 / 只读层命中；默认走真实路由。
		virtual bool HoverLayersForTest(std::uint64_t&) noexcept { return false; }
		virtual bool HoverHitForTest(float, float, bool&) noexcept { return false; }
		// 把下一次 Pen 路由的触觉通知标为 Claimed（只影响触觉通知，不改路由）。
		virtual bool RouteClaimedForTest() noexcept { return false; }
	};
}
