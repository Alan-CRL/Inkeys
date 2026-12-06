module;

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

export module Inkeys.UI.UI3.WakeSignal;

export namespace Inkeys::UI::UI3
{
	// 多生产者只递增代次；单一渲染消费者一次合并已到达的全部通知。
	class WakeSignal final
	{
	public:
		using Generation = std::uint64_t;

		void Notify()
		{
			{
				std::lock_guard lock(mutex);
				++generation;
			}
			condition.notify_one();
		}

		Generation WaitAndConsume()
		{
			std::unique_lock lock(mutex);
			condition.wait(lock, [&]
				{
					return generation != consumedGeneration;
				});
			consumedGeneration = generation;
			return consumedGeneration;
		}

		Generation WaitUntilGenerationChange(Generation observedGeneration,
			std::chrono::steady_clock::time_point deadline)
		{
			std::unique_lock lock(mutex);
			// 通知先于阻塞到达时，谓词会立即命中，避免快照与等待之间丢失唤醒。
			(void)condition.wait_until(lock, deadline, [&]
				{
					return generation != observedGeneration;
				});
			consumedGeneration = generation;
			return consumedGeneration;
		}

		Generation CurrentGeneration() const
		{
			std::lock_guard lock(mutex);
			return generation;
		}

	private:
		mutable std::mutex mutex;
		std::condition_variable condition;
		Generation generation = 0;
		Generation consumedGeneration = 0;
	};

	// 到期与唤醒统一用 time_point::max() 表示“没有下一次”；汇总多个到期时取最早者。
	using UiWakeTime = std::chrono::steady_clock::time_point;
	inline constexpr UiWakeTime UiNoDeadline = UiWakeTime::max();
	[[nodiscard]] constexpr UiWakeTime UiEarliest(UiWakeTime a, UiWakeTime b) noexcept
	{
		return b < a ? b : a;
	}

	// 一次性到期：生产者发布期限，单一消费者到期时恰好取走一次；与具体表面分离，输入 worker 只消费数值。
	struct UiDeadline
	{
		std::atomic<std::int64_t> ticks = 0;
		bool Publish(UiWakeTime time) noexcept
		{
			const auto value = time == UiNoDeadline ? 0 : time.time_since_epoch().count();
			return ticks.exchange(value, std::memory_order_acq_rel) != value;
		}
		UiWakeTime Consume(UiWakeTime now, bool& due) noexcept
		{
			due = false; auto value = ticks.load(std::memory_order_acquire);
			if (!value) return UiNoDeadline;
			const UiWakeTime time{ UiWakeTime::duration(value) };
			if (now < time) return time;
			if (ticks.compare_exchange_strong(value, 0, std::memory_order_acq_rel)) due = true;
			return UiNoDeadline;
		}
	};
}
