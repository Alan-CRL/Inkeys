#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>

// 停留纠正的停留判定：纯逻辑，只在绘制线程使用，可在 headless 测试中直接运行。
namespace Inkeys::Drawing::Draw3::Dwell
{
	// 停留时间阈值（秒）。
	inline constexpr double kHoldSeconds = 1.0;

	// 位移阈值按输入设备分档；数值是实机标定前的初值，诊断日志会输出实际使用的值。
	enum class DeviceClass : std::uint8_t
	{
		Indirect = 0,    // 鼠标、触摸板、外接数位板
		ScreenPen = 1,   // 桌面屏幕笔
		DirectTouch = 2, // 桌面手指
		LargeScreen = 3  // 大屏（笔与手指同档）
	};

	inline const char* DeviceClassName(DeviceClass value) noexcept
	{
		switch (value)
		{
		case DeviceClass::Indirect: return "indirect";
		case DeviceClass::ScreenPen: return "screen_pen";
		case DeviceClass::DirectTouch: return "direct_touch";
		case DeviceClass::LargeScreen: return "large_screen";
		default: return "unknown";
		}
	}

	// 位移阈值：停留窗口内所有点的外接框对角线上限（DIP）。
	// 物理尺寸可信时按毫米换算；不可信时用 DIP 初值（桌面约 0.26 mm/DIP，大屏按屏幕短边比例）。
	// 依据：笔静止抖动约 0.2–0.5 mm，手指接触重心漂移 1–2 mm，红外框抖动 2–3 mm；Inkeys2 鼠标/笔 5 px、触摸约 3 mm。
	inline float ResolveDiameterDip(DeviceClass device, bool physicalTrusted, float millimetersPerDip,
		float screenShortSideDip) noexcept
	{
		const bool physical = physicalTrusted && std::isfinite(millimetersPerDip) && millimetersPerDip > 0.0f;
		float result = 4.0f;
		switch (device)
		{
		case DeviceClass::Indirect: result = 4.0f; break;
		case DeviceClass::ScreenPen: result = physical ? 1.5f / millimetersPerDip : 6.0f; break;
		case DeviceClass::DirectTouch: result = physical ? 3.0f / millimetersPerDip : 12.0f; break;
		case DeviceClass::LargeScreen:
			if (physical) result = 4.0f / millimetersPerDip;
			else if (std::isfinite(screenShortSideDip) && screenShortSideDip > 0.0f)
				result = (std::max)(4.0f, 0.0037f * screenShortSideDip);
			else result = 4.0f;
			break;
		default: break;
		}
		return std::clamp(result, 3.0f, 48.0f);
	}

	// 动态窗口：最近 kHoldSeconds 内的样本（另保留窗口起点之前的最后一个样本）外接框对角线不超过阈值才算停留。
	// 缓慢移动使窗口内位移超过阈值时，窗口前段被丢弃、停留时长从剩下的最早样本重新累计。
	// 触发一次后锁存，直到窗口被打断（笔离开停留范围）才重新武装；每次打断推进 Epoch，
	// 用来判断某个停留结果对应的停留是否仍在继续。
	class Detector
	{
	public:
		void Reset(float diameter, float minimumPath) noexcept
		{
			samples_.clear();
			diameter_ = diameter;
			minimumPath_ = minimumPath;
			path_ = 0.0;
			triggered_ = false;
			++epoch_;
		}

		// 断触续接：保留整笔路径长度，以新接触重新累计停留窗口（旧窗口作废、重新武装）。
		void Restart() noexcept
		{
			samples_.clear();
			triggered_ = false;
			++epoch_;
		}

		// 每个真实输入样本（同一坐标系、秒）。时间倒退的样本忽略。
		void Observe(float x, float y, double seconds) noexcept
		{
			if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(seconds)) return;
			if (!samples_.empty())
			{
				const Sample& last = samples_.back();
				if (seconds < last.seconds) return;
				path_ += std::hypot(static_cast<double>(x) - last.x, static_cast<double>(y) - last.y);
			}
			samples_.push_back({ x, y, seconds });
			// 从新到旧累积外接框，找到第一个使对角线超限的样本，连同更早的一起丢弃。
			float left = x, right = x, top = y, bottom = y;
			std::size_t keepFrom = 0;
			for (std::size_t i = samples_.size(); i-- > 0;)
			{
				const Sample& sample = samples_[i];
				left = (std::min)(left, sample.x); right = (std::max)(right, sample.x);
				top = (std::min)(top, sample.y); bottom = (std::max)(bottom, sample.y);
				if (std::hypot(right - left, bottom - top) > diameter_)
				{
					keepFrom = i + 1;
					break;
				}
			}
			if (keepFrom > 0)
			{
				samples_.erase(samples_.begin(), samples_.begin() + static_cast<std::ptrdiff_t>(keepFrom));
				if (triggered_) triggered_ = false;
				++epoch_;
			}
			// 只需窗口起点之前的最后一个样本，更早的丢掉，队列长度不超过约 1 秒的样本数。
			while (samples_.size() >= 2 && samples_[1].seconds <= seconds - kHoldSeconds) samples_.pop_front();
		}

		// 每帧调用（笔完全静止时数位板可能不再上报）：停留成立且本段尚未触发时返回 true 并锁存。
		bool Poll(double seconds) noexcept
		{
			if (triggered_ || samples_.empty() || !std::isfinite(seconds)) return false;
			if (path_ < minimumPath_) return false;
			if (samples_.front().seconds > seconds - kHoldSeconds) return false;
			triggered_ = true;
			return true;
		}

		bool Triggered() const noexcept { return triggered_; }
		std::uint64_t Epoch() const noexcept { return epoch_; }
		double PathLength() const noexcept { return path_; }
		float Diameter() const noexcept { return diameter_; }
		double HoldSeconds(double seconds) const noexcept
		{
			return samples_.empty() ? 0.0 : (std::max)(0.0, seconds - samples_.front().seconds);
		}
		// 停留点：窗口内样本的均值（抖动的中心）。
		bool HoldPoint(float& x, float& y) const noexcept
		{
			if (samples_.empty()) return false;
			double sx = 0.0, sy = 0.0;
			for (const Sample& sample : samples_) { sx += sample.x; sy += sample.y; }
			x = static_cast<float>(sx / static_cast<double>(samples_.size()));
			y = static_cast<float>(sy / static_cast<double>(samples_.size()));
			return true;
		}

	private:
		struct Sample { float x = 0.0f, y = 0.0f; double seconds = 0.0; };
		std::deque<Sample> samples_;
		float diameter_ = 4.0f;
		float minimumPath_ = 0.0f;
		double path_ = 0.0;
		bool triggered_ = false;
		std::uint64_t epoch_ = 0;
	};
}
