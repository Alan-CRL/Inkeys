module;

#include "../../../IdtAtomic.h"
#include <atomic>
#include <cstdint>

export module Inkeys.UI.Bar.Atomic;

import Inkeys.UI.UI3.WakeSignal;

export struct BarFrameSignals
{
	Inkeys::UI::UI3::WakeSignal wait;

	// 此标识表示 UI 将不检查是否变动，而持续渲染
	IdtAtomic<bool> sustainFlag = false;

	// 此标识表示 UI 下一帧即使没有计算值变化也需要渲染一次
	IdtAtomic<bool> renderOnceFlag = false;
};

export struct BarPointerCancellation
{
	std::atomic_uint64_t activeOrdinal{ 0 };
	std::atomic_uint64_t requestedOrdinal{ 0 };

	bool RequestForDrag(unsigned long long expectedSession,
		const std::atomic<unsigned long long>& serial,
		const std::atomic<unsigned long long>& activeSession,
		const std::atomic<bool>& active) noexcept
	{
		// 先冻结指针代次，再验证对应拖动 tuple；异步取消不能转而命中新 Down。
		const auto ordinal = activeOrdinal.load(std::memory_order_acquire);
		const auto before = serial.load(std::memory_order_acquire);
		if (!ordinal || !expectedSession || (before & 1ULL) != 0) return false;
		const bool dragging = active.load(std::memory_order_relaxed);
		const auto session = activeSession.load(std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_acquire);
		if (serial.load(std::memory_order_acquire) != before
			|| !dragging || session != expectedSession) return false;
		// 延迟的旧请求不能覆盖已经登记的更新取消代次。
		auto requested = requestedOrdinal.load(std::memory_order_acquire);
		while (requested < ordinal && !requestedOrdinal.compare_exchange_weak(
			requested, ordinal, std::memory_order_acq_rel, std::memory_order_acquire)) {}
		return true;
	}
};
