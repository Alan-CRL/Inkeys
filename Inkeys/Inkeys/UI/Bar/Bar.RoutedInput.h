#pragma once

#include "../../Input/UiPointerInput.h"
#include "../../Drawing/Draw3/Draw3.HapticRequest.h"
#include <array>
#include <atomic>
#include <memory>
#include <new>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <chrono>
#include <condition_variable>
#include <optional>
#include <utility>

namespace Inkeys::UI::Bar::Input
{
	namespace Pointer = Inkeys::Input::UiPointer;
	struct BarPointerInput
	{
		Pointer::Sample sample;
		POINT layoutPoint{};
		std::uint64_t captureToken = 0;
		// 白板宿主在绘制线程为真实笔生成的同接触凭据；鼠标/手指/悬停为空。
		Inkeys::Drawing::Draw3::Haptics::Click haptic;
		// 本条取消来自窗口级批量清理：consumer 只撤销未激活的会话凭据（E3，design §10.6）。
		bool hapticPendingOnly = false;
	};
	struct IBarCapture
	{
		virtual ~IBarCapture() = default;
		virtual std::uint64_t Acquire(std::uint64_t) = 0;
		virtual void Release(std::uint64_t) = 0;
	};
	struct RoutedBarCapture final : IBarCapture
	{
		std::uint64_t ticket = 0;
		std::uint64_t Acquire(std::uint64_t routed) override
		{
			if (ticket) return 0;
			return ticket = routed;
		}
		void Release(std::uint64_t expected) override
		{
			if (ticket == expected) ticket = 0;
		}
	};
	inline bool SameBarContact(const Pointer::Sample& a, const Pointer::Sample& b) noexcept
	{
		return a.source == b.source && a.device == b.device && a.contact == b.contact && a.generation == b.generation;
	}
	// 业务回调在真正执行时核对 worker 最近消费的接触，触点号复用不能继承旧动作。
	inline bool BarActionContactCurrent(const Pointer::Sample& action, const Pointer::Sample* latest) noexcept
	{
		return !action.generation || (latest && SameBarContact(action, *latest));
	}
	// 每个已认领的 Down 同时占用一个未来的终态槽。固定环避免终态再分配失败。
	template<class Action, std::size_t Capacity = 512, class Frame = std::nullptr_t> class RoutedInputMailbox
	{
	public:
		bool Push(const BarPointerInput& input, std::optional<Action> action, Frame frame = {})
		{
			std::lock_guard lock(mutex_);
			if (frozen_) return false;
			// 无票据的鼠标移动仅在空闲时交付；排队悬停不会挤占 Down 与终态的预留空间。
			if (!input.captureToken && input.sample.source == Pointer::Source::Mouse && input.sample.kind == Pointer::Kind::Move)
			{
				if (capture_.ticket) return false;
				if (size_ && !entries_[(head_ + size_ - 1) % entries_.size()].input.captureToken)
					entries_[(head_ + size_ - 1) % entries_.size()] = {input, {}, {}, std::move(frame)};
				else if (size_ + 2 < entries_.size())
				{
					entries_[(head_ + size_) % entries_.size()] = {input, {}, {}, std::move(frame)};
					++size_;
				}
				return true;
			}
			if (!input.captureToken || !input.sample.generation) return false;
			const auto kind = input.sample.kind;
			if (kind == Pointer::Kind::Down)
			{
				if (!action || size_ + 2 > entries_.size() || capture_.ticket) return false;
				// Cancel 可打断正在等待计时器或业务回执的协程，且不会作废前一笔已排队的 Up。
				try { cancelled_ = std::make_shared<std::atomic_bool>(false); }
				catch (const std::bad_alloc&) { return false; }
				(void)capture_.Acquire(input.captureToken);
				claimed_ = input;
				action_ = std::move(action);
			}
			else if (capture_.ticket != input.captureToken || !SameBarContact(claimed_.sample, input.sample)) return false;
			else if (kind == Pointer::Kind::Move)
			{
				if (size_)
				{
					auto& last = entries_[(head_ + size_ - 1) % entries_.size()];
					if (last.input.sample.kind == Pointer::Kind::Move && last.input.captureToken == input.captureToken)
					{
						last.input = input;
						last.frame = std::move(frame);
						return true;
					}
				}
				if (size_ + 1 >= entries_.size()) return true; // 保留末槽，允许省略中间移动。
			}
			else
			{
				if (kind == Pointer::Kind::Cancel) cancelled_->store(true, std::memory_order_release);
				capture_.Release(input.captureToken);
			}
			Append(input, std::move(frame));
			return true;
		}
		bool Frozen()
		{
			std::lock_guard lock(mutex_);
			return frozen_;
		}
		bool CancelContacts(bool freeze, Pointer::CancelReason reason = Pointer::CancelReason::Requested)
		{
			std::lock_guard lock(mutex_);
			if (frozen_) return false;
			frozen_ = freeze;
			if (capture_.ticket)
			{
				claimed_.sample.kind = Pointer::Kind::Cancel;
				claimed_.sample.cancelReason = reason;
				cancelled_->store(true, std::memory_order_release);
				capture_.Release(claimed_.captureToken);
				Append(claimed_);
			}
			return true;
		}
		struct Entry
		{
			BarPointerInput input;
			std::optional<Action> action;
			std::shared_ptr<const std::atomic_bool> cancelled;
			Frame frame{};
		};
		bool Pop(Entry& next)
		{
			std::lock_guard lock(mutex_);
			if (!size_) return false;
			next = std::move(entries_[head_]);
			head_ = (head_ + 1) % entries_.size();
			--size_;
			if (next.input.sample.kind == Pointer::Kind::Cancel) ++poppedCancels_;
			return true;
		}
		void ConfirmWorkerTurn()
		{
			std::lock_guard lock(mutex_);
			if (confirmedCancels_ != poppedCancels_)
			{
				confirmedCancels_ = poppedCancels_;
				cancelChanged_.notify_all();
			}
		}
		bool AwaitCancels(std::chrono::milliseconds timeout)
		{
			std::unique_lock lock(mutex_);
			return cancelChanged_.wait_for(lock, timeout, [&]{ return confirmedCancels_ == queuedCancels_; });
		}
		bool FrozenAndEmpty()
		{
			std::lock_guard lock(mutex_);
			return frozen_ && size_ == 0;
		}
	private:
		void Append(const BarPointerInput& input, Frame frame = {})
		{
			entries_[(head_ + size_) % entries_.size()] = {input, action_, cancelled_, std::move(frame)};
			++size_;
			if (input.sample.kind == Pointer::Kind::Cancel) ++queuedCancels_;
		}
		std::mutex mutex_;
		std::condition_variable cancelChanged_;
		std::uint64_t queuedCancels_ = 0, poppedCancels_ = 0, confirmedCancels_ = 0;
		std::array<Entry, Capacity> entries_{};
		std::size_t head_ = 0, size_ = 0;
		RoutedBarCapture capture_;
		BarPointerInput claimed_{};
		std::optional<Action> action_;
		std::shared_ptr<std::atomic_bool> cancelled_;
		bool frozen_ = false;
	};

}
