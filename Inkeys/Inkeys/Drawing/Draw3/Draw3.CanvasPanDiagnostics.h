#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

namespace Inkeys::Drawing::Draw3
{
	enum class HistoryOperationClass { Hot, Mixed, Cold, Offscreen, FocusLayer };

	constexpr HistoryOperationClass ClassifyHistoryOperation(std::size_t hotDomains, std::size_t coldDomains,
		std::size_t offscreenDomains, bool focusLayer = false) noexcept
	{
		if (focusLayer) return HistoryOperationClass::FocusLayer;
		// 同一个写域内也可能有一部分保守足迹在视口外。
		if (hotDomains != 0) return coldDomains != 0 || offscreenDomains != 0
			? HistoryOperationClass::Mixed : HistoryOperationClass::Hot;
		return coldDomains != 0 ? HistoryOperationClass::Cold : HistoryOperationClass::Offscreen;
	}

	// render 和 pan-summary 使用同一工作耗时：帧总时长扣除 Present 与独立记录的等待。
	inline double PanFrameWorkMilliseconds(double elapsedMs, double presentMs, double waitMs) noexcept
	{
		return (std::max)(0.0, elapsedMs - presentMs - waitMs);
	}

	class CanvasPanDiagnosticSamples
	{
	public:
		static constexpr std::size_t Capacity = 4096;

		void Add(double value) noexcept
		{
			if (count_ < Capacity) values_[count_++] = value;
			else ++dropped_;
		}

		std::size_t Count() const noexcept { return count_; }
		std::size_t Dropped() const noexcept { return dropped_; }

		void Sort() noexcept { std::sort(values_.begin(), values_.begin() + count_); }

		// 结束手势时只排序一次；按最近秩取样，空样本用 -1。
		double SortedPercentile(std::size_t percent) const noexcept
		{
			const std::size_t rank = std::clamp(percent, std::size_t{ 1 }, std::size_t{ 100 });
			return count_ ? values_[(count_ * rank + 99) / 100 - 1] : -1.0;
		}

	private:
		std::array<double, Capacity> values_;
		std::size_t count_ = 0, dropped_ = 0;
	};
}
