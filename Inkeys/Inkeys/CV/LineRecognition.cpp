module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

module Inkeys.CV.LineRecognition;

namespace Inkeys::CV
{
	namespace
	{
		constexpr double kPi = 3.14159265358979323846;

		// 三档参数（初值，靠样本标定）：长度单位桌面档为 DIP，大屏档为毫米或虚拟毫米。
		// 依据：Inkeys2 的抬笔拉直 T = max(15, 0.0341·L + 10.9)、最短 120（DIP）；86 寸 4K 200% 下约 1 DIP ≈ 1 mm。
		struct TierParameters
		{
			float minimumLength;
			float toleranceBase, toleranceSlope, toleranceFloor, toleranceCap;
			// 单侧弯曲不需要运动形态佐证的上限（矢高 / 弦长）。
			float straightRatio;
			// 目标修正证据对容差的放宽系数：T' = T·(1 + c·I)。
			float relax;
			// 平均偏离 / 容差：单侧弯曲的平均偏离约为峰值的 2/3，比例需高于它，否则容差内的自然弯线也会被否决。
			float meanRatio;
			float cornerDegrees, cornerValleyDegrees;
			// 设备噪声死区；端点抖动修正上限。
			float noise, endJitter;
		};
		constexpr std::array<TierParameters, 3> kTiers = { {
			{ 120.0f, 10.9f, 0.0341f, 15.0f, 60.0f, 0.015f, 0.6f, 0.7f, 20.0f, 12.0f, 2.0f, 5.0f },
			{ 160.0f, 13.0f, 0.041f, 18.0f, 72.0f, 0.02f, 0.8f, 0.75f, 24.0f, 15.0f, 3.0f, 6.0f },
			{ 120.0f, 10.9f, 0.0341f, 15.0f, 60.0f, 0.02f, 1.0f, 0.75f, 24.0f, 15.0f, 2.0f, 2.5f },
		} };
		constexpr float kLiftRatio = 0.35f;
		constexpr float kLiftRatioLowConfidence = 0.25f;
		// 单峰度门槛按“钩形剖面的 1.5 / 1.875”换算到同一裁剪口径的参考值上。
		constexpr float kBellFraction = 1.5f / 1.875f;
		constexpr double kWritingGapSeconds = 0.5;
		constexpr float kWritingSizeRatio = 2.5f;
		constexpr std::size_t kWritingChain = 8;
		constexpr float kBacktrackRatio = 0.03f;
		constexpr float kBacktrackChordRatio = 0.02f;
		constexpr std::uint32_t kWaveExtrema = 3;
		constexpr float kBowCoverage = 0.85f;
		constexpr std::size_t kResampleCount = 256;
		// 停留纠正的偏离容差倍数（Inkeys2 的停留为抬笔的 2 倍；初值，靠实机标定）。
		constexpr double kDwellToleranceScale = 1.5;

		struct Vec { double x = 0.0, y = 0.0; };
		Vec Sub(Vec a, Vec b) noexcept { return { a.x - b.x, a.y - b.y }; }
		Vec Add(Vec a, Vec b) noexcept { return { a.x + b.x, a.y + b.y }; }
		Vec Scale(Vec a, double s) noexcept { return { a.x * s, a.y * s }; }
		double Dot(Vec a, Vec b) noexcept { return a.x * b.x + a.y * b.y; }
		double Cross(Vec a, Vec b) noexcept { return a.x * b.y - a.y * b.x; }
		double Length(Vec a) noexcept { return std::hypot(a.x, a.y); }
		bool Finite(Vec a) noexcept { return std::isfinite(a.x) && std::isfinite(a.y); }

		double SignedAngle(Vec a, Vec b) noexcept
		{
			return std::atan2(Cross(a, b), Dot(a, b));
		}

		// 最小加加速度速度剖面 30u²(1−u)² 按同一口径（去掉低于峰值 5% 的首尾）求得的峰均比，作为单峰度的参考。
		float MinimumJerkBellReference() noexcept
		{
			static const float value = []
			{
				constexpr int steps = 4000;
				double peak = 0.0;
				for (int i = 0; i <= steps; ++i)
				{
					const double u = static_cast<double>(i) / steps;
					peak = (std::max)(peak, 30.0 * u * u * (1 - u) * (1 - u));
				}
				double sum = 0.0;
				int count = 0;
				for (int i = 0; i <= steps; ++i)
				{
					const double u = static_cast<double>(i) / steps;
					const double v = 30.0 * u * u * (1 - u) * (1 - u);
					if (v >= 0.05 * peak) { sum += v; ++count; }
				}
				return count ? static_cast<float>(peak / (sum / count)) : 1.875f;
			}();
			return value;
		}

		// 折线按弧长等距重采样（count 个点，含两端）。
		std::vector<Vec> Resample(const std::vector<Vec>& path, std::size_t count, double& totalLength)
		{
			std::vector<double> cumulative(path.size(), 0.0);
			for (std::size_t i = 1; i < path.size(); ++i)
				cumulative[i] = cumulative[i - 1] + Length(Sub(path[i], path[i - 1]));
			totalLength = cumulative.back();
			std::vector<Vec> result;
			result.reserve(count);
			if (totalLength <= 0.0)
			{
				result.assign(count, path.front());
				return result;
			}
			std::size_t segment = 1;
			for (std::size_t k = 0; k < count; ++k)
			{
				const double target = totalLength * static_cast<double>(k) / static_cast<double>(count - 1);
				while (segment + 1 < path.size() && cumulative[segment] < target) ++segment;
				const double span = cumulative[segment] - cumulative[segment - 1];
				const double t = span > 0.0 ? std::clamp((target - cumulative[segment - 1]) / span, 0.0, 1.0) : 0.0;
				result.push_back(Add(path[segment - 1], Scale(Sub(path[segment], path[segment - 1]), t)));
			}
			return result;
		}

		struct SpeedSample
		{
			double time = 0.0;
			double speed = 0.0;
			Vec position;
			Vec velocity;
			std::uint8_t segment = 0;
		};

		// 显著峰：高于峰值 30%，相邻两峰之间的谷不高于前后两峰的 60%。一遍滞回扫描，平台只算一个峰。
		void SignificantPeaks(const std::vector<double>& values, std::vector<std::size_t>& peaks,
			std::vector<std::size_t>& valleys)
		{
			peaks.clear();
			valleys.clear();
			if (values.size() < 3) return;
			const double top = *std::max_element(values.begin(), values.end());
			if (top <= 0.0) return;
			bool inPeak = false, seenPeak = false;
			std::size_t peak = 0, valley = 0;
			for (std::size_t i = 0; i < values.size(); ++i)
			{
				const double value = values[i];
				if (!seenPeak)
				{
					if (value >= 0.3 * top) { seenPeak = inPeak = true; peak = i; }
					continue;
				}
				if (inPeak)
				{
					if (value > values[peak]) peak = i;
					else if (value <= 0.6 * values[peak]) { inPeak = false; valley = i; }
					continue;
				}
				if (value < values[valley]) valley = i;
				else if (value >= 0.3 * top && values[valley] <= 0.6 * value)
				{
					peaks.push_back(peak);
					valleys.push_back(valley);
					inPeak = true;
					peak = i;
				}
			}
			peaks.push_back(peak);
		}

		float RectangleGap(const LineContextStroke& a, const LineContextStroke& b) noexcept
		{
			const float dx = (std::max)({ 0.0f, a.left - b.right, b.left - a.right });
			const float dy = (std::max)({ 0.0f, a.top - b.bottom, b.top - a.bottom });
			return std::hypot(dx, dy);
		}

		float LongSide(const LineContextStroke& stroke) noexcept
		{
			return (std::max)(stroke.right - stroke.left, stroke.bottom - stroke.top);
		}
	}

	const char* LineRejectReasonName(LineRejectReason reason) noexcept
	{
		switch (reason)
		{
		case LineRejectReason::None: return "none";
		case LineRejectReason::InvalidInput: return "invalid_input";
		case LineRejectReason::MotionIncomplete: return "motion_incomplete";
		case LineRejectReason::MissingEndpoint: return "missing_endpoint";
		case LineRejectReason::TooShort: return "too_short";
		case LineRejectReason::Writing: return "writing";
		case LineRejectReason::Flick: return "flick";
		case LineRejectReason::Backtrack: return "backtrack";
		case LineRejectReason::Wave: return "wave";
		case LineRejectReason::Corner: return "corner";
		case LineRejectReason::Arc: return "arc";
		case LineRejectReason::Closed: return "closed";
		case LineRejectReason::Deviation: return "deviation";
		case LineRejectReason::SpeedProfile: return "speed_profile";
		case LineRejectReason::Cancelled: return "cancelled";
		}
		return "unknown";
	}

	const char* LineTierName(LineTier tier) noexcept
	{
		switch (tier)
		{
		case LineTier::DesktopPen: return "desktop_pen";
		case LineTier::DesktopTouch: return "desktop_touch";
		case LineTier::LargeScreen: return "large_screen";
		}
		return "unknown";
	}

	LineRecognitionResult RecognizeLine(const LineRecognitionInput& input) noexcept
	{
		LineRecognitionResult result;
		LineRecognitionFeatures& f = result.features;
		const auto reject = [&](LineRejectReason reason)
		{
			result.accepted = false;
			result.reason = reason;
			return result;
		};
		const auto cancelled = [&] { return input.cancellation && input.cancellation->Requested(); };
		try
		{
			// 判定单位：桌面档与间接输入用 DIP；大屏档（屏幕笔与手指）标尺可信时用毫米，否则用虚拟毫米
			// （DIP × 1000 / 屏幕短边 DIP，屏幕尺寸未知时短边按 1080 DIP）。长度、速度、加速度都用同一单位。
			const ShapeRecognitionContext& context = input.context;
			const double dipX = context.dipPerPixelX > 0.0f && std::isfinite(context.dipPerPixelX) ? context.dipPerPixelX : 1.0;
			const double dipY = context.dipPerPixelY > 0.0f && std::isfinite(context.dipPerPixelY) ? context.dipPerPixelY : 1.0;
			const bool large = context.deviceMode == ShapeDeviceMode::LargeTouch && context.inputClass != ShapeInputClass::Indirect;
			double ux = dipX, uy = dipY;
			if (!large) f.tier = context.inputClass == ShapeInputClass::DirectTouch ? LineTier::DesktopTouch : LineTier::DesktopPen;
			else
			{
				f.tier = LineTier::LargeScreen;
				if (context.physicalScaleTrusted && context.millimetersPerDipX > 0.0f && context.millimetersPerDipY > 0.0f)
				{
					ux = dipX * context.millimetersPerDipX;
					uy = dipY * context.millimetersPerDipY;
					f.physicalUnit = true;
				}
				else
				{
					const double shortSide = context.screenShortSideDip > 0.0f ? context.screenShortSideDip : 1080.0;
					ux = dipX * 1000.0 / shortSide;
					uy = dipY * 1000.0 / shortSide;
				}
			}
			f.unitPerPixelX = static_cast<float>(ux);
			f.unitPerPixelY = static_cast<float>(uy);
			const TierParameters& p = kTiers[static_cast<std::size_t>(f.tier)];
			f.minimumLength = p.minimumLength;
			const auto toUnit = [&](double x, double y) { return Vec{ x * ux, y * uy }; };

			// 几何。
			std::vector<Vec> path;
			path.reserve(input.points.size());
			for (const InkPoint& point : input.points)
			{
				const Vec value = toUnit(point.x, point.y);
				if (!Finite(value)) return reject(LineRejectReason::InvalidInput);
				if (path.empty() || Length(Sub(value, path.back())) > 1e-6) path.push_back(value);
			}
			if (path.size() < 8) return reject(LineRejectReason::InvalidInput);

			// 运动数据必须完整：截断、缺物理事件流或建模流时不拉直。停留模式不用建模流，只要物理事件流。
			if (input.input.size() < 3 || (!input.dwell && (!input.motionComplete || input.modeled.size() < 4)))
				return reject(LineRejectReason::MotionIncomplete);
			if (input.dwell && !Finite(toUnit(input.holdPoint.x, input.holdPoint.y))) return reject(LineRejectReason::InvalidInput);

			// 物理事件流：按段算真实速度（不跨段）。
			std::uint8_t lastSegment = 0;
			for (const LineInputSample& sample : input.input) lastSegment = (std::max)(lastSegment, sample.segment);
			std::vector<SpeedSample> raw;
			raw.reserve(input.input.size());
			for (const LineInputSample& sample : input.input)
			{
				if (sample.synthetic || !std::isfinite(sample.time)) continue;
				const Vec position = toUnit(sample.x, sample.y);
				if (!Finite(position)) return reject(LineRejectReason::InvalidInput);
				SpeedSample value;
				value.time = sample.time;
				value.position = position;
				value.segment = sample.segment;
				if (!raw.empty() && raw.back().segment == sample.segment)
				{
					const double dt = sample.time - raw.back().time;
					if (dt > 1e-6) value.speed = Length(Sub(position, raw.back().position)) / dt;
				}
				raw.push_back(value);
			}
			// 真实落笔点与真实抬起点：抬起取最后一段里最后一个真实（非合成）的抬起。
			const auto downIt = std::find_if(input.input.begin(), input.input.end(), [](const LineInputSample& sample)
				{ return sample.phase == 0 && !sample.synthetic; });
			const LineInputSample* up = nullptr;
			for (auto it = input.input.rbegin(); it != input.input.rend(); ++it)
				if (it->phase == 2 && !it->synthetic && it->segment == lastSegment) { up = &*it; break; }
			if (downIt == input.input.end() || (!up && !input.dwell) || raw.size() < 3) return reject(LineRejectReason::MissingEndpoint);
			// 停留模式还没有抬起：终点取停留点（停留窗口内样本的均值）。
			Vec a = toUnit(downIt->x, downIt->y), b = input.dwell ? toUnit(input.holdPoint.x, input.holdPoint.y) : toUnit(up->x, up->y);
			InkPoint startPixel{ downIt->x, downIt->y, 0.0f },
				endPixel = input.dwell ? InkPoint{ input.holdPoint.x, input.holdPoint.y, 0.0f } : InkPoint{ up->x, up->y, 0.0f };

			// 5 点中值（不跨段）的真实速度：输入时间戳抖动会造成孤立的单帧速度尖刺，均值平滑去不掉，会把峰值抬高、
			// 让抬笔速度比与单峰度都失真。
			std::vector<double> smoothed(raw.size(), 0.0);
			for (std::size_t i = 0; i < raw.size(); ++i)
			{
				std::array<double, 5> window = {};
				std::size_t count = 0;
				for (std::size_t k = i >= 2 ? i - 2 : 0; k <= i + 2 && k < raw.size(); ++k)
					if (raw[k].segment == raw[i].segment) window[count++] = raw[k].speed;
				std::nth_element(window.begin(), window.begin() + static_cast<std::ptrdiff_t>(count / 2), window.begin() + static_cast<std::ptrdiff_t>(count));
				smoothed[i] = window[count / 2];
			}
			const double rawPeak = *std::max_element(smoothed.begin(), smoothed.end());
			f.peakSpeed = static_cast<float>(rawPeak);

			// 端点抖动：笔已停住之后（抬笔）或起动之前（落笔）的极短位移，且方向与主体明显不同，才把该端改回停住/起动时的真实位置。
			// “停住”指帧间位移小于半个噪声死区的静止样本：末端在抖动上限的路程内找最后一个静止样本，起端找起动前最后一个。
			{
				const auto stationary = [&](std::size_t i)
				{
					return i > 0 && raw[i].segment == raw[i - 1].segment &&
						Length(Sub(raw[i].position, raw[i - 1].position)) < 0.5 * p.noise;
				};
				std::size_t stop = raw.size();
				double tail = 0.0;
				for (std::size_t i = raw.size() - 1; !input.dwell && i > 1 && raw[i].segment == lastSegment; --i)
				{
					tail += Length(Sub(raw[i].position, raw[i - 1].position));
					if (tail > p.endJitter) break;
					if (stationary(i - 1)) { stop = i - 1; break; }
				}
				if (stop < raw.size())
				{
					const Vec rest = raw[stop].position;
					const Vec hook = Sub(b, rest), body = Sub(rest, a);
					if (Length(hook) > 0.5 * p.noise && Length(body) > 0.0 && std::abs(SignedAngle(body, hook)) > kPi / 6.0)
					{
						f.endShift = static_cast<float>(Length(hook));
						b = rest;
						endPixel = { static_cast<float>(rest.x / ux), static_cast<float>(rest.y / uy), 0.0f };
					}
				}
				std::size_t begin = raw.size();
				double head = 0.0;
				for (std::size_t i = 1; i < raw.size() && raw[i].segment == raw.front().segment; ++i)
				{
					head += Length(Sub(raw[i].position, raw[i - 1].position));
					if (head > p.endJitter) break;
					if (stationary(i)) begin = i;
				}
				if (begin < raw.size())
				{
					const Vec rest = raw[begin].position;
					const Vec hook = Sub(rest, a), body = Sub(b, rest);
					if (Length(hook) > 0.5 * p.noise && Length(body) > 0.0 && std::abs(SignedAngle(hook, body)) > kPi / 6.0)
					{
						f.startShift = static_cast<float>(Length(hook));
						a = rest;
						startPixel = { static_cast<float>(rest.x / ux), static_cast<float>(rest.y / uy), 0.0f };
					}
				}
			}

			const Vec chordVector = Sub(b, a);
			const double chord = Length(chordVector);
			f.chord = static_cast<float>(chord);
			if (!std::isfinite(chord) || chord < p.minimumLength) return reject(LineRejectReason::TooShort);
			const Vec u = Scale(chordVector, 1.0 / chord), n{ -u.y, u.x };
			const auto frame = [&](Vec point) { const Vec d = Sub(point, a); return Vec{ Dot(d, u), Dot(d, n) }; };

			// 书写语境：与上一笔间隔短、挨得近，且长度不到周围字迹的 2.5 倍时视为书写。
			{
				LineContextStroke current;
				const auto bounds = [&](Vec point)
				{
					current.left = (std::min)(current.left, static_cast<float>(point.x));
					current.top = (std::min)(current.top, static_cast<float>(point.y));
					current.right = (std::max)(current.right, static_cast<float>(point.x));
					current.bottom = (std::max)(current.bottom, static_cast<float>(point.y));
				};
				current.left = current.right = static_cast<float>(path.front().x);
				current.top = current.bottom = static_cast<float>(path.front().y);
				for (const Vec& point : path) bounds(point);
				current.startTime = input.startTime;
				std::vector<LineContextStroke> chain;
				const std::size_t first = input.previous.size() > kWritingChain ? input.previous.size() - kWritingChain : 0;
				const LineContextStroke* later = &current;
				for (std::size_t i = input.previous.size(); i-- > first;)
				{
					LineContextStroke stroke = input.previous[i];
					stroke.left = static_cast<float>(stroke.left * ux); stroke.right = static_cast<float>(stroke.right * ux);
					stroke.top = static_cast<float>(stroke.top * uy); stroke.bottom = static_cast<float>(stroke.bottom * uy);
					stroke.width = static_cast<float>(stroke.width * std::sqrt(ux * uy));
					const double gapSeconds = later->startTime - stroke.endTime;
					const float reach = later == &current
						? static_cast<float>((std::max)(0.5 * chord, static_cast<double>(LongSide(stroke))))
						: (std::max)(LongSide(*later), LongSide(stroke));
					if (!(gapSeconds <= kWritingGapSeconds && gapSeconds >= -0.05) || RectangleGap(*later, stroke) > reach) break;
					if (LongSide(stroke) >= p.minimumLength) break; // 线条尺度的笔画不是字迹
					chain.push_back(stroke);
					later = &chain.back();
				}
				std::vector<float> sizes;
				for (const LineContextStroke& stroke : chain)
					if (LongSide(stroke) >= 2.0f * stroke.width) sizes.push_back(LongSide(stroke)); // 点不计入
				f.writingChain = static_cast<std::uint32_t>(chain.size());
				if (!sizes.empty())
				{
					std::nth_element(sizes.begin(), sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2), sizes.end());
					f.writingSize = sizes[sizes.size() / 2];
					if (chord < kWritingSizeRatio * f.writingSize) return reject(LineRejectReason::Writing);
				}
			}
			if (cancelled()) return reject(LineRejectReason::Cancelled);

			// 出锋：抬笔时仍在高速。抬起前 16–50 ms、至少 2 个间隔的窗口按“路径长度 ÷ 时间”；
			// 与上一个样本同位置的抬起点不计（它只表示抬起到达，不是减速）。覆盖不足时改用 Modeler 的同源速度，并收紧门槛。
			// 停留模式没有抬起，不判出锋。
			if (!input.dwell)
			{
				std::size_t end = raw.size() - 1;
				// 帧间隔的中位数（最后一段）：判断同位置的抬起是“随最后一帧到达”还是“停住之后才抬起”。
				std::vector<double> intervals;
				for (std::size_t i = 1; i < raw.size(); ++i)
					if (raw[i].segment == lastSegment && raw[i - 1].segment == lastSegment && raw[i].time > raw[i - 1].time)
						intervals.push_back(raw[i].time - raw[i - 1].time);
				double frame = 1.0 / 60.0;
				if (!intervals.empty())
				{
					std::nth_element(intervals.begin(), intervals.begin() + static_cast<std::ptrdiff_t>(intervals.size() / 2), intervals.end());
					frame = intervals[intervals.size() / 2];
				}
				bool rested = false;
				if (end > 0 && raw[end].segment == raw[end - 1].segment &&
					Length(Sub(raw[end].position, raw[end - 1].position)) < 0.5 * p.noise)
				{
					if (raw[end].time - raw[end - 1].time <= 1.5 * frame) --end;
					else rested = true;
				}
				std::size_t begin = end;
				while (begin > 0 && raw[begin - 1].segment == lastSegment && raw[end].time - raw[begin - 1].time <= 0.05) --begin;
				const double span = raw[end].time - raw[begin].time;
				if (rested)
				{
					// 停住之后才抬起：抬起时速度为 0。
					f.liftSpeed = 0.0f;
					f.liftSpeedRatio = 0.0f;
				}
				else if (end >= begin + 2 && span >= 0.016)
				{
					double distance = 0.0;
					for (std::size_t i = begin + 1; i <= end; ++i) distance += Length(Sub(raw[i].position, raw[i - 1].position));
					f.liftSpeed = static_cast<float>(distance / span);
					f.liftSpeedRatio = rawPeak > 0.0 ? static_cast<float>(f.liftSpeed / rawPeak) : 0.0f;
				}
				else
				{
					f.liftLowConfidence = true;
					double modelPeak = 0.0, modelLift = 0.0;
					for (const LineModelSample& sample : input.modeled)
					{
						if (sample.phase == 3 || sample.phase == 4) continue;
						const double speed = Length(Vec{ sample.velocityX * ux, sample.velocityY * uy });
						if (!std::isfinite(speed)) continue;
						modelPeak = (std::max)(modelPeak, speed);
						if (sample.segment == lastSegment) modelLift = speed;
					}
					f.liftSpeed = static_cast<float>(modelLift);
					f.liftSpeedRatio = modelPeak > 0.0 ? static_cast<float>(modelLift / modelPeak) : 0.0f;
				}
				if (f.liftSpeedRatio > (f.liftLowConfidence ? kLiftRatioLowConfidence : kLiftRatio))
					return reject(LineRejectReason::Flick);
			}

			// 等距重采样后的端点坐标系。
			double pathLength = 0.0;
			const std::vector<Vec> samples = Resample(path, kResampleCount, pathLength);
			f.pathLength = static_cast<float>(pathLength);
			if (pathLength > 3.0 * chord) return reject(LineRejectReason::Closed);
			std::vector<Vec> local(samples.size());
			for (std::size_t i = 0; i < samples.size(); ++i) local[i] = frame(samples[i]);
			const double step = pathLength / static_cast<double>(samples.size() - 1);
			// 端点抖动修正过的一端，抖动段不参与往复判定。
			const std::size_t trimHead = f.startShift > 0.0f && step > 0.0 ? static_cast<std::size_t>(2.0 * p.endJitter / step) : 0;
			const std::size_t trimTail = f.endShift > 0.0f && step > 0.0 ? static_cast<std::size_t>(2.0 * p.endJitter / step) : 0;

			// 往复：超出死区的回退段累计（相对弦长）与最大回撤。
			{
				double runMax = -std::numeric_limits<double>::infinity(), episodeDepth = 0.0, total = 0.0, worst = 0.0;
				const std::size_t from = (std::min)(trimHead, local.size() - 1);
				const std::size_t to = local.size() > trimTail ? local.size() - trimTail : 1;
				for (std::size_t i = from; i < to; ++i)
				{
					const double x = local[i].x;
					if (x >= runMax)
					{
						if (episodeDepth > p.noise) total += episodeDepth;
						episodeDepth = 0.0;
						runMax = x;
						continue;
					}
					episodeDepth = (std::max)(episodeDepth, runMax - x);
					worst = (std::max)(worst, runMax - x);
				}
				if (episodeDepth > p.noise) total += episodeDepth;
				f.backtrackRatio = static_cast<float>(total / chord);
				f.backtrackMax = static_cast<float>(worst);
				if (worst > (std::max)(static_cast<double>(p.noise), kBacktrackChordRatio * chord) || f.backtrackRatio > kBacktrackRatio)
					return reject(LineRejectReason::Backtrack);
			}

			// 横向偏离：最大值与梯形法绝对面积（只对向前的段积分；相邻异号在过零点拆成两个三角形）。
			double maxDeviation = 0.0, area = 0.0, peakX = 0.0, peakY = 0.0;
			// 有效区间：端点抖动修正过的一端去掉抖动段（往复、偏离、折角共用）。
			const std::size_t validBegin = (std::min)(trimHead, local.size() / 4);
			const std::size_t validEnd = local.size() - (std::min)(trimTail, local.size() / 4);
			for (std::size_t i = validBegin; i < validEnd; ++i)
			{
				if (std::abs(local[i].y) > maxDeviation) { maxDeviation = std::abs(local[i].y); peakX = local[i].x; peakY = local[i].y; }
				if (i == validBegin) continue;
				const double dx = local[i].x - local[i - 1].x;
				if (dx <= 0.0) continue;
				const double y0 = local[i - 1].y, y1 = local[i].y;
				if (y0 * y1 >= 0.0) area += 0.5 * (std::abs(y0) + std::abs(y1)) * dx;
				else
				{
					const double p0 = std::abs(y0), p1 = std::abs(y1);
					area += dx * (p0 * p0 + p1 * p1) / (2.0 * (p0 + p1));
				}
			}
			f.maxDeviation = static_cast<float>(maxDeviation);
			f.meanDeviation = static_cast<float>(area / chord);
			const double tolerance = std::clamp(p.toleranceBase + p.toleranceSlope * chord,
				static_cast<double>(p.toleranceFloor), static_cast<double>(p.toleranceCap)) *
				(input.dwell ? kDwellToleranceScale : 1.0);
			f.tolerance = static_cast<float>(tolerance);

			// 波浪：平滑后的横向偏离按局部幅度的滞回计数显著的转折。
			{
				const std::size_t window = (std::max)(std::size_t{ 1 }, local.size() / 32);
				std::vector<double> y(local.size(), 0.0);
				for (std::size_t i = 0; i < local.size(); ++i)
				{
					const std::size_t lo = i >= window ? i - window : 0, hi = (std::min)(local.size() - 1, i + window);
					double sum = 0.0;
					for (std::size_t k = lo; k <= hi; ++k) sum += local[k].y;
					y[i] = sum / static_cast<double>(hi - lo + 1);
				}
				const double hysteresis = (std::max)(static_cast<double>(p.noise), 0.25 * tolerance);
				int direction = 0;
				double extreme = 0.0;
				std::uint32_t turns = 0;
				for (const double value : y)
				{
					if (direction >= 0 && value < extreme - hysteresis)
					{
						if (direction > 0) ++turns;
						direction = -1; extreme = value;
					}
					else if (direction <= 0 && value > extreme + hysteresis)
					{
						if (direction < 0) ++turns;
						direction = 1; extreme = value;
					}
					else if ((direction > 0 && value > extreme) || (direction < 0 && value < extreme) || direction == 0)
						extreme = direction == 0 ? extreme : value;
				}
				// 结尾回到弦上：最后一个方向的极值也算一次转折。
				if (direction > 0 && extreme - y.back() > hysteresis) ++turns;
				if (direction < 0 && y.back() - extreme > hysteresis) ++turns;
				f.waveExtrema = turns;
				if (turns >= kWaveExtrema) return reject(LineRejectReason::Wave);
			}
			if (cancelled()) return reject(LineRejectReason::Cancelled);

			// Modeler 速度剖面：单峰度与显著峰谷（只取真实驱动的阶段；续接插值与停笔推进不作证据，也不跨段）。
			// 停留模式不看速度：不建速度剖面，没有峰谷与修正证据，折角只按几何门槛。
			std::vector<SpeedSample> model;
			std::vector<std::size_t> peaks, valleys;
			double modelPeak = 0.0;
			if (!input.dwell)
			{
			model.reserve(input.modeled.size());
			for (const LineModelSample& sample : input.modeled)
			{
				if (sample.phase == 3 || sample.phase == 4) continue;
				SpeedSample value;
				value.time = sample.time;
				value.position = toUnit(sample.x, sample.y);
				value.velocity = Vec{ sample.velocityX * ux, sample.velocityY * uy };
				value.speed = Length(value.velocity);
				value.segment = sample.segment;
				if (!Finite(value.position) || !std::isfinite(value.speed) || !std::isfinite(value.time)) continue;
				model.push_back(value);
			}
			if (model.size() < 4) return reject(LineRejectReason::MotionIncomplete);
			// Modeler 速度同样先做 5 点中值（不跨段），去掉输入跳变带来的尖刺。
			std::vector<double> speeds(model.size());
			for (std::size_t i = 0; i < model.size(); ++i)
			{
				std::array<double, 5> window = {};
				std::size_t count = 0;
				for (std::size_t k = i >= 2 ? i - 2 : 0; k <= i + 2 && k < model.size(); ++k)
					if (model[k].segment == model[i].segment) window[count++] = model[k].speed;
				std::nth_element(window.begin(), window.begin() + static_cast<std::ptrdiff_t>(count / 2), window.begin() + static_cast<std::ptrdiff_t>(count));
				speeds[i] = window[count / 2];
			}
			modelPeak = *std::max_element(speeds.begin(), speeds.end());
			{
				// 去掉首尾低于峰值 5% 的静止时间，按时间加权求平均速度。
				std::size_t first = 0, last = model.size() - 1;
				while (first < last && speeds[first] < 0.05 * modelPeak) ++first;
				while (last > first && speeds[last] < 0.05 * modelPeak) --last;
				double weighted = 0.0, duration = 0.0;
				for (std::size_t i = first + 1; i <= last; ++i)
				{
					if (model[i].segment != model[i - 1].segment) continue;
					const double dt = model[i].time - model[i - 1].time;
					if (!(dt > 0.0) || dt > 0.2) continue;
					weighted += 0.5 * (speeds[i] + speeds[i - 1]) * dt;
					duration += dt;
				}
				f.bell = duration > 0.0 && weighted > 0.0 ? static_cast<float>(modelPeak / (weighted / duration)) : 0.0f;
				f.bellThreshold = kBellFraction * MinimumJerkBellReference();
			}
			std::vector<double> smoothSpeeds(speeds.size(), 0.0);
			for (std::size_t i = 0; i < speeds.size(); ++i)
			{
				const std::size_t lo = i >= 2 ? i - 2 : 0, hi = (std::min)(speeds.size() - 1, i + 2);
				double sum = 0.0;
				std::size_t count = 0;
				for (std::size_t k = lo; k <= hi; ++k)
					if (model[k].segment == model[i].segment) { sum += speeds[k]; ++count; }
				smoothSpeeds[i] = sum / static_cast<double>(count);
			}
			SignificantPeaks(smoothSpeeds, peaks, valleys);
			// 断触续接的前后两段不是同一次运动：前段收笔、后段起速不能拼成一个速度谷。
			{
				std::vector<std::size_t> sameSegment;
				for (std::size_t k = 0; k < valleys.size(); ++k)
					if (model[peaks[k]].segment == model[peaks[k + 1]].segment) sameSegment.push_back(valleys[k]);
				valleys.swap(sameSegment);
			}
			f.speedPeaks = static_cast<std::uint32_t>(peaks.size());

			// 转向与曲率：ω = (v×a)/V²，按有效速度过滤；曲率同号覆盖的弦长比例（佐证，不单独否决）。
			{
				double total = 0.0, net = 0.0, sameSign = 0.0, covered = 0.0;
				std::vector<std::pair<double, int>> signs;
				for (std::size_t i = 1; i < input.modeled.size(); ++i)
				{
					const LineModelSample& s = input.modeled[i];
					const LineModelSample& prev = input.modeled[i - 1];
					if (s.phase == 3 || s.phase == 4 || s.segment != prev.segment) continue;
					const Vec v{ s.velocityX * ux, s.velocityY * uy }, acc{ s.accelerationX * ux, s.accelerationY * uy };
					const double speed = Length(v);
					const double dt = s.time - prev.time;
					if (speed < 0.1 * modelPeak || !(dt > 0.0) || dt > 0.2) continue;
					const double omega = Cross(v, acc) / (speed * speed);
					if (!std::isfinite(omega)) continue;
					total += std::abs(omega) * dt;
					net += omega * dt;
					const double curvature = Cross(v, acc) / (speed * speed * speed);
					const double along = Dot(Sub(toUnit(s.x, s.y), a), u) / chord;
					if (std::abs(curvature) * chord > 0.5) signs.push_back({ along, curvature > 0 ? 1 : -1 });
				}
				f.totalTurnDegrees = static_cast<float>(total * 180.0 / kPi);
				f.netTurnDegrees = static_cast<float>(net * 180.0 / kPi);
				if (!signs.empty())
				{
					int positive = 0;
					for (const auto& [along, sign] : signs) positive += sign > 0;
					const int dominant = positive * 2 >= static_cast<int>(signs.size()) ? 1 : -1;
					double lo = 1.0, hi = 0.0;
					for (const auto& [along, sign] : signs)
						if (sign == dominant) { lo = (std::min)(lo, along); hi = (std::max)(hi, along); sameSign += 1.0; }
					covered = hi > lo ? hi - lo : 0.0;
					f.curvatureSpread = static_cast<float>(covered * sameSign / static_cast<double>(signs.size()));
				}
			}
			} // !input.dwell：速度剖面到此为止（块内保持原缩进，减少改动）

			if (cancelled()) return reject(LineRejectReason::Cancelled);

			// 目标修正证据：取弦向 0.45–0.95 内最后一个显著速度谷。谷前大致朝终点前进但偏离；谷处转向使偏离减小；
			// 在同一位置比较修正前后的外推脱靶距离；谷后近似直线趋近终点。
			const Vec bLocal = frame(b);
			for (std::size_t k = valleys.size(); k-- > 0;)
			{
				const std::size_t valley = valleys[k];
				const Vec at = frame(model[valley].position);
				const double along = at.x / chord;
				if (along < 0.45 || along > 0.95) continue;
				f.correctionPosition = static_cast<float>(along);
				const auto direction = [&](std::size_t from, std::size_t to)
				{
					Vec sum;
					for (std::size_t i = from; i <= to && i < model.size(); ++i)
					{
						if (model[i].segment != model[valley].segment || model[i].speed < 0.1 * modelPeak) continue;
						const Vec v{ Dot(model[i].velocity, u), Dot(model[i].velocity, n) };
						if (v.x <= 0.0) continue; // 只取前向样本
						sum = Add(sum, Scale(v, 1.0 / Length(v)));
					}
					const double length = Length(sum);
					return length > 0.0 ? Scale(sum, 1.0 / length) : Vec{};
				};
				const Vec before = direction(peaks[k], valley), after = direction(valley, model.size() - 1);
				const Vec g = Sub(bLocal, at);
				if (Length(before) == 0.0 || Length(after) == 0.0 || Length(g) < 2.0 * p.noise) break;
				const double missBefore = std::abs(Cross(before, g)), missAfter = std::abs(Cross(after, g));
				f.missBefore = static_cast<float>(missBefore);
				f.missAfter = static_cast<float>(missAfter);
				const double side = at.y >= 0.0 ? 1.0 : -1.0;
				const bool aimed = before.x >= 0.8;
				const bool towardChord = std::abs(at.y) > p.noise &&
					(std::atan2(after.y, after.x) - std::atan2(before.y, before.x)) * side < 0.0;
				bool straightAfter = true;
				const Vec post = Sub(bLocal, at);
				const double postLength = Length(post);
				for (std::size_t i = valley; i < model.size() && postLength > 0.0; ++i)
				{
					const Vec q = Sub(frame(model[i].position), at);
					if (std::abs(Cross(post, q)) / postLength > 0.3 * maxDeviation + p.noise) { straightAfter = false; break; }
				}
				if (aimed && towardChord && straightAfter && missBefore > p.noise && missAfter < 0.5 * missBefore)
					f.correction = static_cast<float>(std::clamp(1.0 - missAfter / missBefore, 0.0, 1.0));
				break;
			}
			const double relaxed = tolerance * (1.0 + p.relax * f.correction);
			f.relaxedTolerance = static_cast<float>(relaxed);

			// 折角：窗口内的方向变化（窗口为弦长的 8%）；附近有速度谷且没有修正证据时用较小门槛。
			// 端部另看末端/起端小钩：端部一小段与主体方向的夹角。
			{
				const std::size_t w = (std::max)(std::size_t{ 3 }, static_cast<std::size_t>(0.08 * chord / (std::max)(step, 1e-9)));
				double best = 0.0;
				std::size_t at = 0;
				// 显著速度谷沿弦的位置；修正证据所在的谷不算（那是修正转向）。
				std::vector<double> valleyAlong;
				for (const std::size_t valley : valleys) valleyAlong.push_back(frame(model[valley].position).x);
				const double reachAlong = static_cast<double>(w) * step;
				const double plain = p.cornerDegrees * kPi / 180.0, nearValley = p.cornerValleyDegrees * kPi / 180.0;
				bool cornerFound = false;
				for (std::size_t i = validBegin + w; i + w < validEnd; ++i)
				{
					const double angle = std::abs(SignedAngle(Sub(samples[i], samples[i - w]), Sub(samples[i + w], samples[i])));
					if (angle > best) { best = angle; at = i; }
					if (cornerFound || angle < nearValley) continue;
					if (angle >= plain) { cornerFound = true; continue; }
					const double along = local[i].x;
					const bool correctionHere = f.correction > 0.0f && std::abs(f.correctionPosition * chord - along) <= reachAlong;
					for (const double valleyX : valleyAlong)
						if (std::abs(valleyX - along) <= reachAlong && !correctionHere) { cornerFound = true; f.cornerSpeedValley = true; break; }
				}
				f.cornerAngleDegrees = static_cast<float>(best * 180.0 / kPi);
				f.cornerPosition = at ? static_cast<float>(local[at].x / chord) : 0.0f;
				f.cornerConcentration = f.totalTurnDegrees > 0.0f ? f.cornerAngleDegrees / f.totalTurnDegrees : 0.0f;
				// 速度谷处的折角用较小门槛（谷是显著谷：两峰之间、同一段）；修正证据的谷就在这个折点上时视为修正转向。
				if (cornerFound) return reject(LineRejectReason::Corner);
				// 端部小钩：端部一段（弦长 6%，至少 3 倍抖动上限）与主体方向的夹角。
				const double hookLength = (std::max)(0.06 * chord, 3.0 * p.endJitter);
				const std::size_t hook = (std::min)(samples.size() / 4, static_cast<std::size_t>(hookLength / (std::max)(step, 1e-9)));
				if (hook >= 1 && samples.size() > 2 * hook + 2)
				{
					const Vec headBody = Sub(samples[samples.size() - 1 - hook], samples[hook]);
					const double bodyLength = Length(headBody);
					const Vec endSegment = Sub(b, samples[samples.size() - 1 - hook]), startSegment = Sub(samples[hook], a);
					const double endHook = std::abs(SignedAngle(headBody, endSegment));
					const double startHook = std::abs(SignedAngle(startSegment, headBody));
					// 小钩带来的横向偏移：端部那段垂直于主体方向的分量。
					const double endLateral = bodyLength > 0.0 ? std::abs(Cross(headBody, endSegment)) / bodyLength : 0.0;
					const double startLateral = bodyLength > 0.0 ? std::abs(Cross(headBody, startSegment)) / bodyLength : 0.0;
					const double hookLateral = (std::max)(2.0 * p.endJitter, 0.3 * tolerance);
					const double hookAngle = p.cornerDegrees * kPi / 180.0;
					if ((endHook >= hookAngle && endLateral > hookLateral) || (startHook >= hookAngle && startLateral > hookLateral))
						return reject(LineRejectReason::Corner);
				}
			}

			// 圆弧：偏离主要在一侧、峰在中段、超出直区时，必须呈目标运动形态（单峰钟形或有修正证据），否则按描弧否决。
			{
				double oneSide = 0.0, beyond = 0.0;
				const double dominant = peakY >= 0.0 ? 1.0 : -1.0;
				const std::size_t margin = local.size() / 20;
				for (std::size_t i = margin; i + margin < local.size(); ++i)
				{
					if (std::abs(local[i].y) <= p.noise) continue;
					beyond += 1.0;
					if (local[i].y * dominant > 0.0) oneSide += 1.0;
				}
				const double interior = static_cast<double>(local.size() - 2 * margin);
				f.bowCoverage = beyond > 0.0 ? static_cast<float>(oneSide / beyond) : 0.0f;
				f.bowPeakPosition = static_cast<float>(peakX / chord);
				f.bowOneSided = interior > 0.0 && beyond >= 0.5 * interior && f.bowCoverage >= kBowCoverage &&
					f.bowPeakPosition >= 0.25f && f.bowPeakPosition <= 0.75f;
				const bool bellShaped = (f.speedPeaks <= 1 && f.bell >= f.bellThreshold) ||
					(f.speedPeaks == 2 && f.correction > 0.0f);
				// 停留模式不看速度：弧线只由放宽后的偏离判定。
				if (!input.dwell && f.bowOneSided && maxDeviation / chord > p.straightRatio && !(bellShaped || f.correction > 0.0f))
					return reject(LineRejectReason::Arc);
				// 有目标的直线是一次奔向终点的运动；速度剖面接近匀速（峰均比低）且没有修正证据的笔画不拉直。
				// 只看“平不平”，不看峰的个数：慢而仔细地画线常有好几次子运动。
				if (!input.dwell && f.bell < f.bellThreshold && f.correction <= 0.0f) return reject(LineRejectReason::SpeedProfile);
			}

			if (maxDeviation > relaxed || area / chord > p.meanRatio * relaxed) return reject(LineRejectReason::Deviation);
			result.accepted = true;
			result.reason = LineRejectReason::None;
			result.start = startPixel;
			result.end = endPixel;
			result.quality = static_cast<float>(std::clamp(1.0 - maxDeviation / relaxed, 0.0, 1.0));
			return result;
		}
		catch (...)
		{
			return reject(LineRejectReason::InvalidInput);
		}
	}
}
