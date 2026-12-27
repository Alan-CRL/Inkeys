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
		// 单笔的圆弧判定（矢高 / 弦长，各档相同）：直区内的单侧弯曲不需要运动形态佐证；超过上限按圆弧否决，运动形态不豁免。
		// 实测弧线 ≥ 0.071，有意画的直线大多 ≤ 0.062（慢速仔细画时个别到 0.076，与弧线重叠）。多笔线形仍用 straightRatio。
		constexpr double kBowFreeRatio = 0.045;
		constexpr double kBowLimit = 0.07;
		// 像不像圆弧：峰数的滞回取峰值偏离的 15%（至少一个噪声死区）；曲率换向的滞回取 max(8°, 50% 净转角)。
		// 实测 22 笔弧线 21 笔都是单峰、无换向；有意画的直线常有两个以上的峰或明显换向。
		constexpr double kBowHumpHysteresis = 0.15;
		constexpr double kBowReversalFloorDegrees = 8.0;
		constexpr double kBowReversalRatio = 0.5;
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
		// 停留纠正的最短弦长倍数（各档减半）。
		constexpr double kDwellMinimumLengthScale = 0.5;

		struct Vec { double x = 0.0, y = 0.0; };
		Vec Sub(Vec a, Vec b) noexcept { return { a.x - b.x, a.y - b.y }; }
		Vec Add(Vec a, Vec b) noexcept { return { a.x + b.x, a.y + b.y }; }
		Vec Scale(Vec a, double s) noexcept { return { a.x * s, a.y * s }; }
		double Dot(Vec a, Vec b) noexcept { return a.x * b.x + a.y * b.y; }
		double Cross(Vec a, Vec b) noexcept { return a.x * b.y - a.y * b.x; }
		double Length(Vec a) noexcept { return std::hypot(a.x, a.y); }
		bool Finite(Vec a) noexcept { return std::isfinite(a.x) && std::isfinite(a.y); }

		// 样本数先在浮点域封顶再转整数：极端但有限的输入（例如远处的停留点）直接转换会越出 size_t（未定义行为）。
		std::size_t ClampedCount(double value, std::size_t limit) noexcept
		{
			if (!(value > 0.0)) return 0;
			return value >= static_cast<double>(limit) ? limit : static_cast<std::size_t>(value);
		}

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

		// 判定单位：桌面档与间接输入用 DIP；大屏档（屏幕笔与手指）标尺可信时用毫米，否则用虚拟毫米
		// （DIP × 1000 / 屏幕短边 DIP，屏幕尺寸未知时短边按 1080 DIP）。长度、速度、加速度都用同一单位。
		struct Units
		{
			LineTier tier = LineTier::DesktopPen;
			double ux = 1.0, uy = 1.0;
			bool physical = false;
		};

		Units ResolveUnits(const ShapeRecognitionContext& context) noexcept
		{
			Units result;
			const double dipX = context.dipPerPixelX > 0.0f && std::isfinite(context.dipPerPixelX) ? context.dipPerPixelX : 1.0;
			const double dipY = context.dipPerPixelY > 0.0f && std::isfinite(context.dipPerPixelY) ? context.dipPerPixelY : 1.0;
			const bool large = context.deviceMode == ShapeDeviceMode::LargeTouch && context.inputClass != ShapeInputClass::Indirect;
			result.ux = dipX;
			result.uy = dipY;
			if (!large) result.tier = context.inputClass == ShapeInputClass::DirectTouch ? LineTier::DesktopTouch : LineTier::DesktopPen;
			else
			{
				result.tier = LineTier::LargeScreen;
				// 物理标尺的有效范围与闭合图形一致（ShapeRecognition 的 PhysicalScaleValid）；无效时按虚拟毫米。
				if (context.physicalScaleTrusted && std::isfinite(context.millimetersPerDipX) && std::isfinite(context.millimetersPerDipY) &&
					context.millimetersPerDipX >= 0.01f && context.millimetersPerDipY >= 0.01f &&
					context.millimetersPerDipX <= 10.0f && context.millimetersPerDipY <= 10.0f)
				{
					result.ux = dipX * context.millimetersPerDipX;
					result.uy = dipY * context.millimetersPerDipY;
					result.physical = true;
				}
				else
				{
					const double shortSide = std::isfinite(context.screenShortSideDip) && context.screenShortSideDip > 0.0f
						? context.screenShortSideDip : 1080.0;
					result.ux = dipX * 1000.0 / shortSide;
					result.uy = dipY * 1000.0 / shortSide;
				}
			}
			return result;
		}

		// 直线拉直的容差 T(L)。
		double Tolerance(const TierParameters& p, double length) noexcept
		{
			return std::clamp(p.toleranceBase + p.toleranceSlope * length,
				static_cast<double>(p.toleranceFloor), static_cast<double>(p.toleranceCap));
		}

		// 书写语境：与上一笔间隔短、挨得近，且长度不到周围字迹的 2.5 倍时视为书写。
		// current 已换算到判定单位；previous 是画布 px（这里逐笔换算），最旧在前。
		bool IsWriting(std::span<const LineContextStroke> previous, const LineContextStroke& current, double chord,
			const TierParameters& p, double ux, double uy, std::uint32_t& chainCount, float& writingSize)
		{
			std::vector<LineContextStroke> chain;
			const std::size_t first = previous.size() > kWritingChain ? previous.size() - kWritingChain : 0;
			const LineContextStroke* later = &current;
			for (std::size_t i = previous.size(); i-- > first;)
			{
				LineContextStroke stroke = previous[i];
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
			chainCount = static_cast<std::uint32_t>(chain.size());
			if (sizes.empty()) return false;
			std::nth_element(sizes.begin(), sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2), sizes.end());
			writingSize = sizes[sizes.size() / 2];
			return chord < kWritingSizeRatio * writingSize;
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
			const Units units = ResolveUnits(input.context);
			const double ux = units.ux, uy = units.uy;
			f.tier = units.tier;
			f.physicalUnit = units.physical;
			f.unitPerPixelX = static_cast<float>(ux);
			f.unitPerPixelY = static_cast<float>(uy);
			const TierParameters& p = kTiers[static_cast<std::size_t>(f.tier)];
			// 停留纠正是用户主动停住请求的，最短弦长放宽到各档的一半；书写判定仍按原最短长度区分线条与字迹。
			f.minimumLength = static_cast<float>(p.minimumLength * (input.dwell ? kDwellMinimumLengthScale : 1.0));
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
			if (!std::isfinite(chord) || chord <= 0.0 || (!input.motionPiece && chord < f.minimumLength))
				return reject(LineRejectReason::TooShort);
			const Vec u = Scale(chordVector, 1.0 / chord), n{ -u.y, u.x };
			const auto frame = [&](Vec point) { const Vec d = Sub(point, a); return Vec{ Dot(d, u), Dot(d, n) }; };

			// 书写语境：与上一笔间隔短、挨得近，且长度不到周围字迹的 2.5 倍时视为书写（逐笔运动模式在整体上判定）。
			if (!input.motionPiece)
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
				if (IsWriting(input.previous, current, chord, p, ux, uy, f.writingChain, f.writingSize))
					return reject(LineRejectReason::Writing);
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
			const std::size_t trimHead = f.startShift > 0.0f && step > 0.0 ? ClampedCount(2.0 * p.endJitter / step, samples.size()) : 0;
			const std::size_t trimTail = f.endShift > 0.0f && step > 0.0 ? ClampedCount(2.0 * p.endJitter / step, samples.size()) : 0;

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
			if (!input.motionPiece)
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
			std::vector<std::size_t> peaks, valleys, valleyPeaks;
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
			// 谷前的峰随谷一起保留：过滤后下标不再与 peaks 对应，修正证据要从这个谷自己的前峰算起。
			{
				std::vector<std::size_t> sameSegment, sameSegmentPeaks;
				for (std::size_t k = 0; k < valleys.size(); ++k)
					if (model[peaks[k]].segment == model[peaks[k + 1]].segment)
					{
						sameSegment.push_back(valleys[k]);
						sameSegmentPeaks.push_back(peaks[k]);
					}
				valleys.swap(sameSegment);
				valleyPeaks.swap(sameSegmentPeaks);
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
				const Vec before = direction(valleyPeaks[k], valley), after = direction(valley, model.size() - 1);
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
			// 端部另看末端/起端小钩：端部一小段与主体方向的夹角。（逐笔运动模式在整体上判定几何。）
			if (!input.motionPiece)
			{
				const std::size_t w = (std::max)(std::size_t{ 3 }, ClampedCount(0.08 * chord / (std::max)(step, 1e-9), samples.size()));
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
				const std::size_t hook = (std::min)(samples.size() / 4, ClampedCount(hookLength / (std::max)(step, 1e-9), samples.size()));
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
				// 像不像圆弧（两侧波动已由同侧覆盖排除）：在平滑后的轨迹上（窗口同波浪，平滑也只取所看区间内的样本，端点抖动段不参与）计两样：
				// 峰数——去掉首尾 5%，横向偏离按峰值 15% 的滞回计转折，单峰圆弧升转降一次记 1；
				// 曲率换向——去掉首尾 15%（起笔、收笔的小钩常反向弯，不算），前进方向（步长为样本数的 1/16）按 max(8°, 50% 净转角)
				// 的滞回计反转，圆弧一路同向转，记 0。多峰或中段有明显换向（多段弯曲、向心方向相反）都不按圆弧否决。
				{
					const std::size_t window = (std::max)(std::size_t{ 1 }, local.size() / 32);
					const auto smoothed = [&](std::size_t from, std::size_t to)
					{
						std::vector<Vec> out;
						for (std::size_t i = from; i < to; ++i)
						{
							const std::size_t lo = (std::max)(from, i >= window ? i - window : 0), hi = (std::min)(to - 1, i + window);
							Vec sum;
							for (std::size_t k = lo; k <= hi; ++k) sum = Add(sum, local[k]);
							out.push_back(Scale(sum, 1.0 / static_cast<double>(hi - lo + 1)));
						}
						return out;
					};
					// 显著转折计数：方向未定时同时记最高与最低点，跨度超过滞回后按后出现的极值定方向；之后每次反向超过滞回记一次。
					const auto turnsOf = [](const std::vector<double>& values, double hysteresis)
					{
						int direction = 0;
						double extreme = 0.0, low = values.empty() ? 0.0 : values.front(), high = low;
						std::size_t lowAt = 0, highAt = 0;
						std::uint32_t turns = 0;
						for (std::size_t i = 0; i < values.size(); ++i)
						{
							const double value = values[i];
							if (direction == 0)
							{
								if (value < low) { low = value; lowAt = i; }
								if (value > high) { high = value; highAt = i; }
								if (high - low > hysteresis)
								{
									direction = highAt > lowAt ? 1 : -1;
									extreme = direction > 0 ? high : low;
								}
								continue;
							}
							if (direction > 0 && value < extreme - hysteresis) { ++turns; direction = -1; extreme = value; }
							else if (direction < 0 && value > extreme + hysteresis) { ++turns; direction = 1; extreme = value; }
							else if ((direction > 0 && value > extreme) || (direction < 0 && value < extreme)) extreme = value;
						}
						return turns;
					};
					const std::size_t edge = local.size() / 20, turnEdge = local.size() * 15 / 100;
					std::vector<double> lateral;
					double top = 0.0;
					for (const Vec& point : smoothed((std::max)(validBegin, edge), (std::min)(validEnd, local.size() - edge)))
					{
						lateral.push_back(point.y);
						if (std::abs(point.y) > std::abs(top)) top = point.y;
					}
					f.bowHumps = turnsOf(lateral, (std::max)(static_cast<double>(p.noise), kBowHumpHysteresis * std::abs(top)));
					const std::vector<Vec> track = smoothed((std::max)(validBegin, turnEdge), (std::min)(validEnd, local.size() - turnEdge));
					const std::size_t stride = (std::max)(std::size_t{ 1 }, local.size() / 16);
					std::vector<double> heading;
					for (std::size_t i = 0; i + stride < track.size(); ++i)
					{
						const Vec d = Sub(track[i + stride], track[i]);
						heading.push_back(std::atan2(d.y, d.x) * 180.0 / kPi);
					}
					const double net = heading.size() > 1 ? heading.back() - heading.front() : 0.0;
					f.bowReversals = turnsOf(heading, (std::max)(kBowReversalFloorDegrees, kBowReversalRatio * std::abs(net)));
				}
				const bool arcLike = f.bowOneSided && f.bowHumps <= 1 && f.bowReversals == 0;
				const double bowRatio = maxDeviation / chord;
				// 明显的单侧弧线直接否决：钟形速度与修正证据都不豁免（弧线末段自然弯向终点，常被误认为修正）。
				// 只看峰在中段（0.3–0.7）的弯曲：实测弧线的峰在 0.38–0.59；先偏后修正的直线，偏离最大处在修正点（偏后）。
				if (!input.dwell && !input.motionPiece && arcLike && f.bowPeakPosition >= 0.3f && f.bowPeakPosition <= 0.7f &&
					bowRatio > kBowLimit)
					return reject(LineRejectReason::Arc);
				const bool bellShaped = (f.speedPeaks <= 1 && f.bell >= f.bellThreshold) ||
					(f.speedPeaks == 2 && f.correction > 0.0f);
				// 停留模式不看速度：弧线只由放宽后的偏离判定。
				if (!input.dwell && !input.motionPiece && arcLike && bowRatio > kBowFreeRatio &&
					!(bellShaped || f.correction > 0.0f))
					return reject(LineRejectReason::Arc);
				// 有目标的直线是一次奔向终点的运动；速度剖面接近匀速（峰均比低）且没有修正证据的笔画不拉直。
				// 只看“平不平”，不看峰的个数：慢而仔细地画线常有好几次子运动。
				if (!input.dwell && f.bell < f.bellThreshold && f.correction <= 0.0f) return reject(LineRejectReason::SpeedProfile);
			}

			if (!input.motionPiece && (maxDeviation > relaxed || area / chord > p.meanRatio * relaxed))
				return reject(LineRejectReason::Deviation);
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

	namespace
	{
		// 多笔线形的分档参数（初值，靠实机日志标定；单位同直线拉直：桌面 DIP，大屏毫米或虚拟毫米）。
		struct GroupParameters
		{
			// 虚线：单节最长、单节最短的绝对下限、总长下限。
			float dashMaximum, dashMinimumFloor, dashSpanMinimum;
			// 方向：每笔与整体拟合线的夹角；折线：前后半各自拟合的夹角（度）。
			float pieceAngleDegrees, polylineDegrees;
			// 间隙：虚线间隔的下限 G0 与实线接续的上限 G_join 的绝对下限。
			float gapMinimumFloor, joinFloor;
			// 相邻拼接：近端距离、方向夹角（度）。
			float snapDistance, snapDegrees;
		};
		constexpr std::array<GroupParameters, 3> kGroupTiers = { {
			{ 72.0f, 6.0f, 60.0f, 15.0f, 10.0f, 6.0f, 12.0f, 24.0f, 10.0f },
			{ 96.0f, 8.0f, 80.0f, 18.0f, 12.0f, 8.0f, 16.0f, 32.0f, 12.0f },
			{ 72.0f, 4.0f, 60.0f, 18.0f, 12.0f, 3.0f, 6.0f, 20.0f, 12.0f },
		} };
		// 虚线：单节相对最长（相对其余各节中位数）、单节直度（偏离 / 节长、路径 / 弦长）、间隙上限（相对节长与间隙的中位数）。
		constexpr double kDashRelativeLength = 2.5;
		constexpr double kDashStraightRatio = 0.2;
		constexpr double kDashPathRatio = 1.3;
		constexpr double kDashGapToPiece = 3.0;
		constexpr double kDashGapToGap = 2.5;
		constexpr double kDashTimeGapSeconds = 1.0;
		constexpr double kDashCollinearRatio = 0.6;
		// 多笔直线：可测笔的最短长度（相对最短可拉直长度）。
		constexpr double kMotionPieceRatio = 0.5;

		// 箭头头部（初值，按实机日志标定；用户 2026-12-11 裁定翼长上限为 64 / 80 DIP、50 mm 与杆长的 1/4）。
		struct ArrowParameters
		{
			// 顶点到杆端距离的绝对下限、翼长下限的绝对下限、翼长的绝对上限。
			float tipFloor, wingMinimumFloor, wingMaximum;
		};
		constexpr std::array<ArrowParameters, 3> kArrowTiers = { {
			{ 24.0f, 8.0f, 64.0f },
			{ 32.0f, 10.0f, 80.0f },
			{ 20.0f, 4.0f, 50.0f },
		} };
		constexpr double kArrowTipWidthRatio = 4.0;
		constexpr double kArrowWingMinimumWidthRatio = 2.5;
		constexpr double kArrowWingShaftRatio = 0.25;
		constexpr double kArrowWingStraightRatio = 0.25;
		constexpr double kArrowWingMinimumDegrees = 10.0;
		constexpr double kArrowWingMaximumDegrees = 70.0;
		constexpr double kArrowOpeningMaximumDegrees = 140.0;
		constexpr double kArrowWingBalance = 2.5;
		// 输出头长的下限（线宽单位），避免缩成一个点。
		constexpr double kArrowHeadMinimumUnits = 2.0;
		constexpr std::size_t kArrowMaximumPieces = 4;
		// 多笔直线与延伸：每笔在其余笔（与原线）之外至少要贡献的新长度（相对自身长度）；重描同一段不算接续。
		constexpr double kContributionRatio = 0.1;

		// 区间 [lo, hi] 减去若干区间的并集后剩下的长度。
		double UncoveredLength(double lo, double hi, std::vector<std::pair<double, double>> others)
		{
			std::sort(others.begin(), others.end());
			double uncovered = 0.0, cursor = lo;
			for (const auto& [a, b] : others)
			{
				if (b <= cursor) continue;
				if (a >= hi) break;
				if (a > cursor) uncovered += (std::min)(a, hi) - cursor;
				cursor = (std::max)(cursor, b);
				if (cursor >= hi) break;
			}
			if (cursor < hi) uncovered += hi - cursor;
			return uncovered;
		}

		double Median(std::vector<double> values)
		{
			if (values.empty()) return 0.0;
			const std::size_t middle = values.size() / 2;
			std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(middle), values.end());
			if (values.size() % 2 == 1) return values[middle];
			const double upper = values[middle];
			const double lower = *std::max_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(middle));
			return 0.5 * (lower + upper);
		}

		// 一笔在判定单位下的几何：去重后的点列、弦、路径长、笔宽中位数（单位与画布 px）。
		struct Piece
		{
			std::vector<Vec> path;
			Vec a, b;
			double chord = 0.0, pathLength = 0.0;
			double width = 0.0, widthPixels = 0.0;
			double startTime = 0.0, endTime = 0.0;
			// 投影区间（沿整体方向）。
			double lo = 0.0, hi = 0.0;
		};

		bool PreparePiece(const LinePiece& source, double ux, double uy, Piece& piece)
		{
			std::vector<double> widths;
			for (const InkPoint& point : source.points)
			{
				const Vec value{ point.x * ux, point.y * uy };
				if (!Finite(value)) return false;
				if (piece.path.empty() || Length(Sub(value, piece.path.back())) > 1e-6) piece.path.push_back(value);
				if (std::isfinite(point.width) && point.width > 0.0f) widths.push_back(point.width);
			}
			if (piece.path.empty()) return false;
			piece.a = piece.path.front();
			piece.b = piece.path.back();
			piece.chord = Length(Sub(piece.b, piece.a));
			for (std::size_t i = 1; i < piece.path.size(); ++i) piece.pathLength += Length(Sub(piece.path[i], piece.path[i - 1]));
			piece.widthPixels = Median(widths);
			piece.width = piece.widthPixels * std::sqrt(ux * uy);
			piece.startTime = source.startTime;
			piece.endTime = source.endTime;
			return true;
		}

		// 按弧长均匀取样（每笔至少两点），使长笔与短笔按长度计权。
		void SamplePieces(const std::vector<Piece>& pieces, std::vector<Vec>& samples, std::vector<std::size_t>* owner = nullptr)
		{
			double total = 0.0;
			for (const Piece& piece : pieces) total += piece.pathLength;
			const double step = total > 0.0 ? total / 512.0 : 1.0;
			for (std::size_t index = 0; index < pieces.size(); ++index)
			{
				const Piece& piece = pieces[index];
				const std::size_t count = std::clamp<std::size_t>(static_cast<std::size_t>(piece.pathLength / step) + 2, 2, 256);
				double length = 0.0;
				const std::vector<Vec> resampled = piece.path.size() >= 2 ? Resample(piece.path, count, length)
					: std::vector<Vec>(2, piece.path.front());
				for (const Vec& point : resampled)
				{
					samples.push_back(point);
					if (owner) owner->push_back(index);
				}
			}
		}

		// 总体最小二乘拟合：返回质心与主方向（单位向量）。点退化时返回假。
		bool FitLine(const std::vector<Vec>& points, Vec& center, Vec& direction)
		{
			if (points.size() < 2) return false;
			for (const Vec& point : points) center = Add(center, point);
			center = Scale(center, 1.0 / static_cast<double>(points.size()));
			double xx = 0.0, xy = 0.0, yy = 0.0;
			for (const Vec& point : points)
			{
				const Vec d = Sub(point, center);
				xx += d.x * d.x; xy += d.x * d.y; yy += d.y * d.y;
			}
			if (xx + yy <= 1e-12) return false;
			const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
			direction = { std::cos(angle), std::sin(angle) };
			return true;
		}

		// 两个方向的不分正反的夹角（度）。
		double LineAngleDegrees(Vec a, Vec b) noexcept
		{
			const double la = Length(a), lb = Length(b);
			if (la <= 0.0 || lb <= 0.0) return 0.0;
			const double cosine = std::clamp(std::abs(Dot(a, b)) / (la * lb), 0.0, 1.0);
			return std::acos(cosine) * 180.0 / kPi;
		}

		// 单笔往复（沿该笔自身的弦方向）：与直线拉直的往复判定同一规则。
		bool PieceBacktracks(const Piece& piece, double noise)
		{
			if (piece.chord < 3.0 * noise || piece.path.size() < 3) return false;
			const Vec u = Scale(Sub(piece.b, piece.a), 1.0 / piece.chord);
			double runMax = -std::numeric_limits<double>::infinity(), depth = 0.0, total = 0.0, worst = 0.0;
			for (const Vec& point : piece.path)
			{
				const double x = Dot(Sub(point, piece.a), u);
				if (x >= runMax)
				{
					if (depth > noise) total += depth;
					depth = 0.0;
					runMax = x;
					continue;
				}
				depth = (std::max)(depth, runMax - x);
				worst = (std::max)(worst, runMax - x);
			}
			if (depth > noise) total += depth;
			return worst > (std::max)(noise, kBacktrackChordRatio * piece.chord) || total / piece.chord > kBacktrackRatio;
		}

		InkPoint ToPixel(Vec point, double ux, double uy) noexcept
		{
			return { static_cast<float>(point.x / ux), static_cast<float>(point.y / uy), 0.0f };
		}

		// 一组笔各自拟合后的夹角（折线判定）；任一组点不足以定方向时返回 0。
		double HalvesAngle(const std::vector<Piece>& pieces, std::size_t firstEnd, std::size_t secondBegin)
		{
			const std::vector<Piece> first(pieces.begin(), pieces.begin() + static_cast<std::ptrdiff_t>(firstEnd));
			const std::vector<Piece> second(pieces.begin() + static_cast<std::ptrdiff_t>(secondBegin), pieces.end());
			std::vector<Vec> a, b;
			SamplePieces(first, a);
			SamplePieces(second, b);
			Vec ca, da, cb, db;
			if (!FitLine(a, ca, da) || !FitLine(b, cb, db)) return 0.0;
			return LineAngleDegrees(da, db);
		}
	}

	const char* LineGroupRejectReasonName(LineGroupRejectReason reason) noexcept
	{
		switch (reason)
		{
		case LineGroupRejectReason::None: return "none";
		case LineGroupRejectReason::InvalidInput: return "invalid_input";
		case LineGroupRejectReason::TooFewPieces: return "too_few_pieces";
		case LineGroupRejectReason::Dot: return "dot";
		case LineGroupRejectReason::SegmentTooLong: return "segment_too_long";
		case LineGroupRejectReason::SegmentNotStraight: return "segment_not_straight";
		case LineGroupRejectReason::Direction: return "direction";
		case LineGroupRejectReason::NotCollinear: return "not_collinear";
		case LineGroupRejectReason::Polyline: return "polyline";
		case LineGroupRejectReason::Order: return "order";
		case LineGroupRejectReason::GapTooSmall: return "gap_too_small";
		case LineGroupRejectReason::GapTooLarge: return "gap_too_large";
		case LineGroupRejectReason::GapIrregular: return "gap_irregular";
		case LineGroupRejectReason::TimeGap: return "time_gap";
		case LineGroupRejectReason::TooShort: return "too_short";
		case LineGroupRejectReason::Writing: return "writing";
		case LineGroupRejectReason::Backtrack: return "backtrack";
		case LineGroupRejectReason::Motion: return "motion";
		case LineGroupRejectReason::MotionUnmeasured: return "motion_unmeasured";
		case LineGroupRejectReason::Arc: return "arc";
		case LineGroupRejectReason::Deviation: return "deviation";
		case LineGroupRejectReason::Disconnected: return "disconnected";
		case LineGroupRejectReason::NoExtension: return "no_extension";
		case LineGroupRejectReason::Retrace: return "retrace";
		case LineGroupRejectReason::DashLike: return "dash_like";
		case LineGroupRejectReason::Cancelled: return "cancelled";
		}
		return "unknown";
	}

	LineUnits ResolveLineUnits(const ShapeRecognitionContext& context) noexcept
	{
		const Units units = ResolveUnits(context);
		return { units.tier, static_cast<float>(units.ux), static_cast<float>(units.uy) };
	}

	LineGroupResult RecognizeDashedLine(const DashedLineInput& input) noexcept
	{
		LineGroupResult result;
		LineGroupFeatures& f = result.features;
		const auto reject = [&](LineGroupRejectReason reason)
		{
			result.accepted = false;
			result.reason = reason;
			return result;
		};
		const auto cancelled = [&] { return input.cancellation && input.cancellation->Requested(); };
		try
		{
			const Units units = ResolveUnits(input.context);
			const double ux = units.ux, uy = units.uy;
			f.tier = units.tier;
			f.unitPerPixelX = static_cast<float>(ux);
			f.unitPerPixelY = static_cast<float>(uy);
			const TierParameters& p = kTiers[static_cast<std::size_t>(units.tier)];
			const GroupParameters& g = kGroupTiers[static_cast<std::size_t>(units.tier)];
			f.pieceCount = static_cast<std::uint32_t>(input.pieces.size());
			if (input.pieces.size() < 3) return reject(LineGroupRejectReason::TooFewPieces);
			std::vector<Piece> pieces(input.pieces.size());
			for (std::size_t i = 0; i < pieces.size(); ++i)
				if (!PreparePiece(input.pieces[i], ux, uy, pieces[i])) return reject(LineGroupRejectReason::InvalidInput);
			std::vector<double> widths, lengths;
			for (const Piece& piece : pieces) { widths.push_back(piece.width); lengths.push_back(piece.chord); }
			const double width = Median(widths);
			f.width = static_cast<float>(width);

			// 逐节：太短是点（点虚线），太长不是一节；每节自身要近似直线。
			const double dashMinimum = (std::max)(3.0 * width, static_cast<double>(g.dashMinimumFloor));
			f.minPiece = static_cast<float>(*std::min_element(lengths.begin(), lengths.end()));
			f.maxPiece = static_cast<float>(*std::max_element(lengths.begin(), lengths.end()));
			f.medianPiece = static_cast<float>(Median(lengths));
			for (const Piece& piece : pieces)
			{
				if (piece.chord < dashMinimum) return reject(LineGroupRejectReason::Dot);
				if (piece.chord > g.dashMaximum) return reject(LineGroupRejectReason::SegmentTooLong);
				const Vec u = Scale(Sub(piece.b, piece.a), 1.0 / piece.chord);
				double deviation = 0.0;
				for (const Vec& point : piece.path) deviation = (std::max)(deviation, std::abs(Cross(u, Sub(point, piece.a))));
				if (piece.pathLength > kDashPathRatio * piece.chord ||
					deviation > (std::max)(static_cast<double>(p.noise), kDashStraightRatio * piece.chord))
					return reject(LineGroupRejectReason::SegmentNotStraight);
			}
			// 相对最长：中途没耐心拉出的一长截。
			for (std::size_t i = 0; i < pieces.size(); ++i)
			{
				std::vector<double> others;
				for (std::size_t k = 0; k < pieces.size(); ++k) if (k != i) others.push_back(pieces[k].chord);
				if (pieces[i].chord > kDashRelativeLength * Median(others)) return reject(LineGroupRejectReason::SegmentTooLong);
			}
			if (cancelled()) return reject(LineGroupRejectReason::Cancelled);

			// 整体拟合；方向朝向“首节 → 末节”。
			std::vector<Vec> samples;
			SamplePieces(pieces, samples);
			Vec center, u;
			if (!FitLine(samples, center, u)) return reject(LineGroupRejectReason::InvalidInput);
			const auto mid = [](const Piece& piece) { return Scale(Add(piece.a, piece.b), 0.5); };
			if (Dot(Sub(mid(pieces.back()), mid(pieces.front())), u) < 0.0) u = Scale(u, -1.0);
			const Vec n{ -u.y, u.x };
			for (const Piece& piece : pieces)
			{
				const double angle = LineAngleDegrees(Sub(piece.b, piece.a), u);
				f.maxAngleDegrees = (std::max)(f.maxAngleDegrees, static_cast<float>(angle));
				if (angle > g.pieceAngleDegrees) return reject(LineGroupRejectReason::Direction);
			}
			// 折线：前半与后半各自拟合（奇数时中间一节两边都算）。
			const std::size_t half = pieces.size() / 2;
			const double bend = HalvesAngle(pieces, pieces.size() - half, half);
			f.polylineDegrees = static_cast<float>(bend);
			if (bend > g.polylineDegrees) return reject(LineGroupRejectReason::Polyline);
			// 投影区间与总长。
			for (Piece& piece : pieces)
			{
				piece.lo = std::numeric_limits<double>::infinity();
				piece.hi = -std::numeric_limits<double>::infinity();
				for (const Vec& point : piece.path)
				{
					const double along = Dot(Sub(point, center), u);
					piece.lo = (std::min)(piece.lo, along);
					piece.hi = (std::max)(piece.hi, along);
				}
			}
			const double span = pieces.back().hi - pieces.front().lo;
			f.length = static_cast<float>(span);
			const double tolerance = kDashCollinearRatio * Tolerance(p, span);
			f.tolerance = static_cast<float>(tolerance);
			// 平均偏离用等弧长样本；最大偏离用原始点（重采样会漏掉尖峰）。
			double maxDeviation = 0.0, sumDeviation = 0.0;
			for (const Vec& point : samples) sumDeviation += std::abs(Dot(Sub(point, center), n));
			for (const Piece& piece : pieces)
				for (const Vec& point : piece.path) maxDeviation = (std::max)(maxDeviation, std::abs(Dot(Sub(point, center), n)));
			f.maxDeviation = static_cast<float>(maxDeviation);
			f.meanDeviation = static_cast<float>(sumDeviation / static_cast<double>(samples.size()));
			if (maxDeviation > tolerance) return reject(LineGroupRejectReason::NotCollinear);
			// 顺序与间隙：按入库顺序沿线单调前进，节与节之间有间隔（相连的分段直线不是虚线）、间隔不过大也不过于不均。
			std::vector<double> gaps;
			for (std::size_t i = 1; i < pieces.size(); ++i)
			{
				if (pieces[i].lo < pieces[i - 1].hi - p.noise) return reject(LineGroupRejectReason::Order);
				gaps.push_back(pieces[i].lo - pieces[i - 1].hi);
			}
			const double gapMinimum = (std::max)(1.5 * width, static_cast<double>(g.gapMinimumFloor));
			const double medianGap = Median(gaps), medianPiece = Median(lengths);
			f.minGap = static_cast<float>(*std::min_element(gaps.begin(), gaps.end()));
			f.maxGap = static_cast<float>(*std::max_element(gaps.begin(), gaps.end()));
			f.medianGap = static_cast<float>(medianGap);
			for (const double gap : gaps)
			{
				if (gap < gapMinimum) return reject(LineGroupRejectReason::GapTooSmall);
				if (gap > kDashGapToPiece * medianPiece) return reject(LineGroupRejectReason::GapTooLarge);
				if (gap > kDashGapToGap * medianGap + p.noise) return reject(LineGroupRejectReason::GapIrregular);
			}
			// 节间时间：上一节抬笔到下一节落笔。已落地虚线组内部、以及组到第一条新节之间不查。
			for (std::size_t i = 1; i < pieces.size(); ++i)
			{
				if (i <= input.leadingGroupCount) continue;
				const double seconds = pieces[i].startTime - pieces[i - 1].endTime;
				f.maxTimeGap = (std::max)(f.maxTimeGap, static_cast<float>(seconds));
				if (seconds > kDashTimeGapSeconds) return reject(LineGroupRejectReason::TimeGap);
			}
			if (span < g.dashSpanMinimum) return reject(LineGroupRejectReason::TooShort);

			std::vector<double> pixelWidths;
			for (const Piece& piece : pieces) pixelWidths.push_back(piece.widthPixels);
			// 平均密度：各节中心线投影长与相邻间隙的均值（判定单位），按拟合方向上的 px/单位 换回画布 px。
			double sumPiece = 0.0, sumGap = 0.0;
			for (const Piece& piece : pieces) sumPiece += piece.hi - piece.lo;
			for (const double gap : gaps) sumGap += gap;
			const double pixelPerUnit = std::hypot(u.x / ux, u.y / uy);
			result.accepted = true;
			result.reason = LineGroupRejectReason::None;
			result.start = ToPixel(Add(center, Scale(u, pieces.front().lo)), ux, uy);
			result.end = ToPixel(Add(center, Scale(u, pieces.back().hi)), ux, uy);
			result.width = static_cast<float>(Median(pixelWidths));
			result.dashLength = static_cast<float>(sumPiece / static_cast<double>(pieces.size()) * pixelPerUnit);
			result.dashGap = static_cast<float>(sumGap / static_cast<double>(gaps.size()) * pixelPerUnit);
			result.quality = static_cast<float>(std::clamp(1.0 - maxDeviation / (std::max)(tolerance, 1e-9), 0.0, 1.0));
			return result;
		}
		catch (...)
		{
			return reject(LineGroupRejectReason::InvalidInput);
		}
	}

	LineGroupResult RecognizeMultiStrokeLine(const MultiStrokeLineInput& input) noexcept
	{
		LineGroupResult result;
		LineGroupFeatures& f = result.features;
		const auto reject = [&](LineGroupRejectReason reason)
		{
			result.accepted = false;
			result.reason = reason;
			return result;
		};
		const auto cancelled = [&] { return input.cancellation && input.cancellation->Requested(); };
		try
		{
			const Units units = ResolveUnits(input.context);
			const double ux = units.ux, uy = units.uy;
			f.tier = units.tier;
			f.unitPerPixelX = static_cast<float>(ux);
			f.unitPerPixelY = static_cast<float>(uy);
			const TierParameters& p = kTiers[static_cast<std::size_t>(units.tier)];
			const GroupParameters& g = kGroupTiers[static_cast<std::size_t>(units.tier)];
			f.pieceCount = static_cast<std::uint32_t>(input.pieces.size());
			if (input.pieces.empty() || (!input.hasAnchor && input.pieces.size() < 2)) return reject(LineGroupRejectReason::TooFewPieces);
			std::vector<Piece> pieces(input.pieces.size());
			for (std::size_t i = 0; i < pieces.size(); ++i)
				if (!PreparePiece(input.pieces[i], ux, uy, pieces[i])) return reject(LineGroupRejectReason::InvalidInput);
			std::vector<double> widths;
			for (const Piece& piece : pieces) widths.push_back(piece.width);
			const double width = Median(widths);
			f.width = static_cast<float>(width);
			// 太短（与笔宽、噪声同量级）的笔没有可靠方向，不判方向。
			const double directionMinimum = (std::max)(3.0 * width, 3.0 * static_cast<double>(p.noise));
			// 单笔内部不允许超过阈值的折返（衔接处的重合不算）。
			for (const Piece& piece : pieces)
				if (PieceBacktracks(piece, p.noise)) return reject(LineGroupRejectReason::Backtrack);
			const double joinMaximum = (std::max)(3.0 * width, static_cast<double>(g.joinFloor));

			// 方向与原点：延伸时固定为原线方向（原线不旋转）；原始多笔时整体拟合。
			Vec origin, u;
			std::vector<Vec> samples;
			SamplePieces(pieces, samples);
			double anchorLength = 0.0;
			if (input.hasAnchor)
			{
				origin = { input.anchorStart.x * ux, input.anchorStart.y * uy };
				const Vec end{ input.anchorEnd.x * ux, input.anchorEnd.y * uy };
				anchorLength = Length(Sub(end, origin));
				if (!Finite(origin) || !Finite(end) || !(anchorLength > 0.0)) return reject(LineGroupRejectReason::InvalidInput);
				u = Scale(Sub(end, origin), 1.0 / anchorLength);
			}
			else
			{
				if (!FitLine(samples, origin, u)) return reject(LineGroupRejectReason::InvalidInput);
				const auto mid = [](const Piece& piece) { return Scale(Add(piece.a, piece.b), 0.5); };
				if (Dot(Sub(mid(pieces.back()), mid(pieces.front())), u) < 0.0) u = Scale(u, -1.0);
			}
			const Vec n{ -u.y, u.x };
			for (const Piece& piece : pieces)
			{
				if (piece.chord < directionMinimum) continue;
				const double angle = LineAngleDegrees(Sub(piece.b, piece.a), u);
				f.maxAngleDegrees = (std::max)(f.maxAngleDegrees, static_cast<float>(angle));
				if (angle > g.pieceAngleDegrees) return reject(LineGroupRejectReason::Direction);
			}
			// 投影区间的并集必须连通：相邻区间的空隙不超过实线接续上限，重合不限。
			std::vector<std::pair<double, double>> intervals;
			for (Piece& piece : pieces)
			{
				piece.lo = std::numeric_limits<double>::infinity();
				piece.hi = -std::numeric_limits<double>::infinity();
				for (const Vec& point : piece.path)
				{
					const double along = Dot(Sub(point, origin), u);
					piece.lo = (std::min)(piece.lo, along);
					piece.hi = (std::max)(piece.hi, along);
				}
				intervals.push_back({ piece.lo, piece.hi });
			}
			// 单笔沿整体方向的来回（弦长接近零的来回笔，按弦方向的往复判定抓不到）：正反两个方向各算最大回退，
			// 取较小的那个；横向弯曲不算回退。
			for (const Piece& piece : pieces)
			{
				double worst[2] = { 0.0, 0.0 };
				for (int side = 0; side < 2; ++side)
				{
					double runMax = -std::numeric_limits<double>::infinity();
					for (const Vec& point : piece.path)
					{
						const double x = (side == 0 ? 1.0 : -1.0) * Dot(Sub(point, origin), u);
						runMax = (std::max)(runMax, x);
						worst[side] = (std::max)(worst[side], runMax - x);
					}
				}
				if ((std::min)(worst[0], worst[1]) > (std::max)(static_cast<double>(p.noise), kBacktrackChordRatio * (piece.hi - piece.lo)))
					return reject(LineGroupRejectReason::Backtrack);
			}
			// 原始多笔：这组笔仍可能成为虚线（每笔都在虚线节长以内、按入库顺序节间都不超过 1 s）且某个接头空隙
			// 已达虚线间隔下限时，留给虚线判定（第三节还没画时不能先合成实线，否则之后凑不成虚线）。
			// 有一笔超出节长或节间超时，就不可能再成虚线，照常按实线判定。
			bool dashEligible = !input.hasAnchor;
			for (std::size_t i = 0; dashEligible && i < pieces.size(); ++i)
				dashEligible = pieces[i].chord <= g.dashMaximum &&
					(i == 0 || pieces[i].startTime - pieces[i - 1].endTime <= kDashTimeGapSeconds);
			// 只有每个接头都隔着虚线间隔时才可能成虚线（有相接或重合的接头，虚线判定必然否决）。
			if (dashEligible)
			{
				const double dashGap = (std::max)(1.5 * width, static_cast<double>(g.gapMinimumFloor));
				std::vector<const Piece*> ordered;
				for (const Piece& piece : pieces) ordered.push_back(&piece);
				std::sort(ordered.begin(), ordered.end(), [](const Piece* x, const Piece* y) { return x->lo < y->lo; });
				double reachHi = ordered.front()->hi;
				bool allGapped = true;
				for (std::size_t i = 1; i < ordered.size(); ++i)
				{
					allGapped = allGapped && ordered[i]->lo - reachHi >= dashGap;
					reachHi = (std::max)(reachHi, ordered[i]->hi);
				}
				if (allGapped) return reject(LineGroupRejectReason::DashLike);
			}
			if (input.hasAnchor) intervals.push_back({ 0.0, anchorLength });
			std::sort(intervals.begin(), intervals.end());
			double reach = intervals.front().second, maxGap = 0.0;
			for (std::size_t i = 1; i < intervals.size(); ++i)
			{
				maxGap = (std::max)(maxGap, intervals[i].first - reach);
				reach = (std::max)(reach, intervals[i].second);
			}
			f.maxGap = static_cast<float>(maxGap);
			if (maxGap > joinMaximum) return reject(LineGroupRejectReason::Disconnected);
			// 衔接处的横向错位：沿线相邻的两笔，各自靠近对方的那一端到对方所在直线的距离不超过实线接续上限
			// （平行错开的两笔整体拟合后可能仍在容差内）。延伸时看新笔近端到原线的距离。
			{
				const auto lineDistance = [](const Piece& line, Vec point)
				{
					const Vec d = Sub(line.b, line.a);
					return std::abs(Cross(d, Sub(point, line.a))) / Length(d);
				};
				std::vector<const Piece*> ordered;
				for (const Piece& piece : pieces) ordered.push_back(&piece);
				std::sort(ordered.begin(), ordered.end(), [](const Piece* x, const Piece* y) { return x->lo < y->lo; });
				const auto nearEndpoint = [&](const Piece& piece, bool low)
				{
					const double along = Dot(Sub(piece.a, origin), u), other = Dot(Sub(piece.b, origin), u);
					return (along < other) == low ? piece.a : piece.b;
				};
				double offset = 0.0;
				if (input.hasAnchor)
				{
					for (const Piece& piece : pieces)
					{
						// 新笔靠近原线的一端：投影落在原线区间内或离它最近的一端。
						const Vec a = piece.a, b = piece.b;
						const auto outside = [&](Vec point)
						{
							const double along = Dot(Sub(point, origin), u);
							return along < 0.0 ? -along : along > anchorLength ? along - anchorLength : 0.0;
						};
						const Vec nearPoint = outside(a) <= outside(b) ? a : b;
						offset = (std::max)(offset, std::abs(Dot(Sub(nearPoint, origin), n)));
					}
				}
				else
				{
					for (std::size_t i = 1; i < ordered.size(); ++i)
					{
						const Piece& before = *ordered[i - 1];
						const Piece& after = *ordered[i];
						if (before.chord < directionMinimum || after.chord < directionMinimum) continue;
						offset = (std::max)({ offset, lineDistance(before, nearEndpoint(after, true)),
							lineDistance(after, nearEndpoint(before, false)) });
					}
				}
				if (offset > joinMaximum) return reject(LineGroupRejectReason::NotCollinear);
			}
			// 接续而不是重描：每笔都要在其余笔（延伸时含原线）之外贡献足够的新长度；衔接处的重合不限长度。
			for (std::size_t i = 0; i < pieces.size(); ++i)
			{
				std::vector<std::pair<double, double>> others;
				for (std::size_t k = 0; k < pieces.size(); ++k) if (k != i) others.push_back({ pieces[k].lo, pieces[k].hi });
				if (input.hasAnchor) others.push_back({ 0.0, anchorLength });
				const double contribution = UncoveredLength(pieces[i].lo, pieces[i].hi, std::move(others));
				// 延伸时短补笔（不到任何长度门槛）也可以：只要求超出噪声；原始多笔用较大的下限防重描。
				const double floor = input.hasAnchor ? static_cast<double>(p.noise) : 2.0 * joinMaximum;
				const double required = (std::max)(floor, kContributionRatio * (pieces[i].hi - pieces[i].lo));
				if (contribution < required)
					return reject(input.hasAnchor ? LineGroupRejectReason::NoExtension : LineGroupRejectReason::Retrace);
			}
			const double lo = intervals.front().first;
			double hi = intervals.front().second;
			for (const auto& interval : intervals) hi = (std::max)(hi, interval.second);
			const double length = hi - lo;
			f.length = static_cast<float>(length);
			const double tolerance = Tolerance(p, length);
			f.tolerance = static_cast<float>(tolerance);
			// 平均偏离用等弧长样本；最大偏离用原始点（重采样会漏掉尖峰）。
			double maxDeviation = 0.0, sumDeviation = 0.0;
			for (const Vec& point : samples) sumDeviation += std::abs(Dot(Sub(point, origin), n));
			for (const Piece& piece : pieces)
				for (const Vec& point : piece.path) maxDeviation = (std::max)(maxDeviation, std::abs(Dot(Sub(point, origin), n)));
			f.maxDeviation = static_cast<float>(maxDeviation);
			f.meanDeviation = static_cast<float>(sumDeviation / static_cast<double>(samples.size()));
			if (cancelled()) return reject(LineGroupRejectReason::Cancelled);

			if (input.hasAnchor)
			{
				// 延伸：新笔不做运动判定；必须真正延伸出去（完全画在原线上的笔不吞掉）。
				const double extension = (std::max)(-lo, hi - anchorLength);
				f.extension = static_cast<float>(extension);
				if (maxDeviation > tolerance) return reject(LineGroupRejectReason::Deviation);
				if (!(extension > p.noise)) return reject(LineGroupRejectReason::NoExtension);
				result.accepted = true;
				result.reason = LineGroupRejectReason::None;
				result.start = ToPixel(Add(origin, Scale(u, lo)), ux, uy);
				result.end = ToPixel(Add(origin, Scale(u, hi)), ux, uy);
				result.width = input.anchorWidth;
				result.quality = static_cast<float>(std::clamp(1.0 - maxDeviation / (std::max)(tolerance, 1e-9), 0.0, 1.0));
				return result;
			}

			// 原始多笔：折线（按笔分前后半）、长度、偏离、书写语境，然后逐笔运动判定。
			if (pieces.size() >= 2 && pieces.front().chord >= directionMinimum && pieces.back().chord >= directionMinimum)
			{
				const std::size_t half = pieces.size() / 2;
				const double bend = HalvesAngle(pieces, pieces.size() - half, half);
				f.polylineDegrees = static_cast<float>(bend);
				if (bend > g.polylineDegrees) return reject(LineGroupRejectReason::Polyline);
			}
			if (length < p.minimumLength) return reject(LineGroupRejectReason::TooShort);
			if (maxDeviation > tolerance || f.meanDeviation > p.meanRatio * tolerance) return reject(LineGroupRejectReason::Deviation);
			{
				LineContextStroke current;
				current.left = current.right = static_cast<float>(samples.front().x);
				current.top = current.bottom = static_cast<float>(samples.front().y);
				for (const Vec& point : samples)
				{
					current.left = (std::min)(current.left, static_cast<float>(point.x));
					current.top = (std::min)(current.top, static_cast<float>(point.y));
					current.right = (std::max)(current.right, static_cast<float>(point.x));
					current.bottom = (std::max)(current.bottom, static_cast<float>(point.y));
				}
				current.startTime = pieces.front().startTime;
				std::uint32_t chain = 0;
				float size = 0.0f;
				if (IsWriting(input.previous, current, length, p, ux, uy, chain, size)) return reject(LineGroupRejectReason::Writing);
			}
			// 逐笔运动判定：够长、运动数据完整的笔各自做出锋与速度剖面；太短的免检，但至少要有一笔可测。
			const LineRecognitionResult* longest = nullptr;
			std::vector<LineRecognitionResult> motions(pieces.size());
			double longestChord = 0.0;
			for (std::size_t i = 0; i < pieces.size(); ++i)
			{
				const LinePiece& source = input.pieces[i];
				if (pieces[i].chord < kMotionPieceRatio * p.minimumLength || !source.motionComplete) continue;
				LineRecognitionInput value;
				value.points = source.points;
				value.modeled = source.modeled;
				value.input = source.input;
				value.motionComplete = source.motionComplete;
				value.context = input.context;
				value.startTime = source.startTime;
				value.cancellation = input.cancellation;
				value.motionPiece = true;
				motions[i] = RecognizeLine(value);
				if (motions[i].reason == LineRejectReason::Cancelled) return reject(LineGroupRejectReason::Cancelled);
				// 运动数据不足（太稀疏）时这一笔视为不可测。
				if (motions[i].reason == LineRejectReason::MotionIncomplete || motions[i].reason == LineRejectReason::MissingEndpoint ||
					motions[i].reason == LineRejectReason::InvalidInput) continue;
				++f.measured;
				if (!motions[i].accepted)
				{
					f.failedPiece = static_cast<std::int32_t>(i);
					f.pieceReason = motions[i].reason;
					return reject(LineGroupRejectReason::Motion);
				}
				if (pieces[i].chord > longestChord) { longestChord = pieces[i].chord; longest = &motions[i]; }
			}
			if (f.measured == 0 || !longest) return reject(LineGroupRejectReason::MotionUnmeasured);
			// 圆弧：整体偏离主要在一侧、峰在中段、超出直区时，取最长可测笔的目标运动证据（与单笔同一规则）。
			{
				double oneSide = 0.0, beyond = 0.0, peakAlong = 0.0, peakY = 0.0;
				for (const Vec& point : samples)
				{
					const double y = Dot(Sub(point, origin), n);
					if (std::abs(y) > std::abs(peakY)) { peakY = y; peakAlong = Dot(Sub(point, origin), u); }
				}
				for (const Vec& point : samples)
				{
					const double y = Dot(Sub(point, origin), n);
					if (std::abs(y) <= p.noise) continue;
					beyond += 1.0;
					if (y * peakY > 0.0) oneSide += 1.0;
				}
				const double position = length > 0.0 ? (peakAlong - lo) / length : 0.0;
				const bool oneSided = beyond >= 0.5 * static_cast<double>(samples.size()) && beyond > 0.0 &&
					oneSide / beyond >= kBowCoverage && position >= 0.25 && position <= 0.75;
				const LineRecognitionFeatures& m = longest->features;
				const bool aimed = (m.speedPeaks <= 1 && m.bell >= m.bellThreshold) || m.correction > 0.0f;
				if (oneSided && maxDeviation / length > p.straightRatio && !aimed) return reject(LineGroupRejectReason::Arc);
			}
			std::vector<double> pixelWidths;
			for (const Piece& piece : pieces) pixelWidths.push_back(piece.widthPixels);
			result.accepted = true;
			result.reason = LineGroupRejectReason::None;
			result.start = ToPixel(Add(origin, Scale(u, lo)), ux, uy);
			result.end = ToPixel(Add(origin, Scale(u, hi)), ux, uy);
			result.width = static_cast<float>(Median(pixelWidths));
			result.quality = static_cast<float>(std::clamp(1.0 - maxDeviation / (std::max)(tolerance, 1e-9), 0.0, 1.0));
			return result;
		}
		catch (...)
		{
			return reject(LineGroupRejectReason::InvalidInput);
		}
	}

	DashFitResult FitDashPattern(double length, double dash, double gap, double width) noexcept
	{
		DashFitResult result;
		if (!std::isfinite(length) || !std::isfinite(dash) || !std::isfinite(gap) || !std::isfinite(width) ||
			length <= 0.0 || dash <= 0.0 || gap <= 0.0 || width <= 0.0) return result;
		// 线宽变粗（取设定宽度为下限）后，圆头会吃掉间隔：实段至少半个线宽，中心间隔至少 1.5 线宽（可见间隔 ≥ 0.5w）。
		dash = (std::max)(dash, 0.5 * width);
		gap = (std::max)(gap, 1.5 * width);
		// n 节、n−1 个间隔正好铺满线长；没有延长与拼接时 n 即手绘节数、k = 1。
		const double count = (std::max)(2.0, std::round((length + gap) / (dash + gap)));
		if (count > 100000.0) return result;
		const double k = length / (count * dash + (count - 1.0) * gap);
		result.count = static_cast<int>(count);
		result.dashUnits = static_cast<float>(k * dash / width);
		result.gapUnits = static_cast<float>(k * gap / width);
		result.valid = std::isfinite(result.dashUnits) && std::isfinite(result.gapUnits) &&
			result.dashUnits > 0.0f && result.gapUnits > 0.0f;
		return result;
	}

	const char* ArrowRejectReasonName(ArrowRejectReason reason) noexcept
	{
		switch (reason)
		{
		case ArrowRejectReason::None: return "none";
		case ArrowRejectReason::InvalidInput: return "invalid_input";
		case ArrowRejectReason::TooManyPieces: return "too_many_pieces";
		case ArrowRejectReason::ApexFar: return "apex_far";
		case ArrowRejectReason::OneWing: return "one_wing";
		case ArrowRejectReason::WingShort: return "wing_short";
		case ArrowRejectReason::WingLong: return "wing_long";
		case ArrowRejectReason::WingNotStraight: return "wing_not_straight";
		case ArrowRejectReason::WingAngle: return "wing_angle";
		case ArrowRejectReason::OpeningWide: return "opening_wide";
		case ArrowRejectReason::WingUnbalanced: return "wing_unbalanced";
		case ArrowRejectReason::StrayStroke: return "stray_stroke";
		case ArrowRejectReason::Cancelled: return "cancelled";
		}
		return "unknown";
	}

	ArrowHeadResult RecognizeArrowHead(const ArrowHeadInput& input) noexcept
	{
		ArrowHeadResult result;
		ArrowHeadFeatures& f = result.features;
		const auto reject = [&](ArrowRejectReason reason)
		{
			result.accepted = false;
			result.reason = reason;
			return result;
		};
		const auto cancelled = [&] { return input.cancellation && input.cancellation->Requested(); };
		try
		{
			const Units units = ResolveUnits(input.context);
			const double ux = units.ux, uy = units.uy;
			f.tier = units.tier;
			f.unitPerPixelX = static_cast<float>(ux);
			f.unitPerPixelY = static_cast<float>(uy);
			const TierParameters& p = kTiers[static_cast<std::size_t>(units.tier)];
			const ArrowParameters& a = kArrowTiers[static_cast<std::size_t>(units.tier)];
			f.pieceCount = static_cast<std::uint32_t>(input.pieces.size());
			if (input.pieces.empty()) return reject(ArrowRejectReason::InvalidInput);
			if (input.pieces.size() > kArrowMaximumPieces) return reject(ArrowRejectReason::TooManyPieces);
			const Vec shaft[2] = { { input.shaftStart.x * ux, input.shaftStart.y * uy }, { input.shaftEnd.x * ux, input.shaftEnd.y * uy } };
			if (!Finite(shaft[0]) || !Finite(shaft[1])) return reject(ArrowRejectReason::InvalidInput);
			const double shaftLength = Length(Sub(shaft[1], shaft[0]));
			const double width = static_cast<double>(input.shaftWidth) * std::sqrt(ux * uy);
			if (!(shaftLength > 0.0) || !(width > 0.0) || !std::isfinite(width)) return reject(ArrowRejectReason::InvalidInput);
			f.shaftLength = static_cast<float>(shaftLength);
			f.shaftWidth = static_cast<float>(width);
			std::vector<Piece> pieces(input.pieces.size());
			for (std::size_t i = 0; i < pieces.size(); ++i)
				if (!PreparePiece(input.pieces[i], ux, uy, pieces[i])) return reject(ArrowRejectReason::InvalidInput);
			std::vector<Vec> samples;
			std::vector<std::size_t> owner;
			SamplePieces(pieces, samples, &owner);
			if (samples.empty()) return reject(ArrowRejectReason::InvalidInput);
			if (cancelled()) return reject(ArrowRejectReason::Cancelled);

			const double noise = p.noise;
			const double tipLimit = (std::max)(kArrowTipWidthRatio * width, static_cast<double>(a.tipFloor));
			const double wingMinimum = (std::max)(kArrowWingMinimumWidthRatio * width, static_cast<double>(a.wingMinimumFloor));
			const double wingMaximum = (std::min)(static_cast<double>(a.wingMaximum), kArrowWingShaftRatio * shaftLength);
			f.wingLimit = static_cast<float>(wingMaximum);

			// 对杆的一端尝试：顶点是头部沿外向方向最远的点；以过顶点、沿杆的轴把点分成两翼。
			struct Attempt
			{
				ArrowRejectReason reason = ArrowRejectReason::InvalidInput;
				double apexDistance = std::numeric_limits<double>::infinity();
				double quality = 0.0, headLength = 0.0, headWidth = 0.0;
				double wingLength[2] = {}, wingAngle[2] = {}, opening = 0.0;
			};
			const auto attempt = [&](int tip) -> Attempt
			{
				Attempt out;
				const Vec e = shaft[tip];
				const Vec d = Scale(Sub(e, shaft[1 - tip]), 1.0 / shaftLength);
				const Vec back = Scale(d, -1.0);
				std::size_t apexIndex = 0;
				for (std::size_t i = 1; i < samples.size(); ++i)
					if (Dot(samples[i], d) > Dot(samples[apexIndex], d)) apexIndex = i;
				const Vec apex = samples[apexIndex];
				out.apexDistance = Length(Sub(apex, e));
				if (out.apexDistance > tipLimit) { out.reason = ArrowRejectReason::ApexFar; return out; }
				// 每笔至少有一点离顶点不超过翼长上限：整笔都在远处的不属于头部（翼本身过长由下面的翼长检查否决）。
				std::vector<double> nearest(pieces.size(), std::numeric_limits<double>::infinity());
				for (std::size_t i = 0; i < samples.size(); ++i)
					nearest[owner[i]] = (std::min)(nearest[owner[i]], Length(Sub(samples[i], apex)));
				for (const double distance : nearest)
					if (distance > wingMaximum + noise) { out.reason = ArrowRejectReason::StrayStroke; return out; }
				// 分翼：离顶点太近的点不分侧。
				std::vector<Vec> sides[2];
				for (const Vec& point : samples)
				{
					const Vec v = Sub(point, apex);
					if (Length(v) < 2.0 * noise) continue;
					// 翼长上限对所有点都成立：恰好落在杆轴线上的点不分侧，但沿杆远远重描的笔画也不能算进头部。
					if (Length(v) > wingMaximum) { out.reason = ArrowRejectReason::WingLong; return out; }
					const double lateral = Cross(d, v);
					if (lateral == 0.0) continue;
					sides[lateral > 0.0 ? 0 : 1].push_back(v);
				}
				if (sides[0].empty() || sides[1].empty()) { out.reason = ArrowRejectReason::OneWing; return out; }
				double straightRatio = 0.0, angleRatio = 0.0;
				for (int s = 0; s < 2; ++s)
				{
					// 过顶点的方向：∑ v vᵀ 的主方向，朝向该侧点的平均方向。
					double xx = 0.0, xy = 0.0, yy = 0.0;
					Vec mean;
					for (const Vec& v : sides[s]) { xx += v.x * v.x; xy += v.x * v.y; yy += v.y * v.y; mean = Add(mean, v); }
					const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
					Vec u{ std::cos(angle), std::sin(angle) };
					if (Dot(u, mean) < 0.0) u = Scale(u, -1.0);
					double length = 0.0, reach = 0.0, deviation = 0.0;
					for (const Vec& v : sides[s])
					{
						length = (std::max)(length, Dot(v, u));
						reach = (std::max)(reach, Length(v));
						deviation = (std::max)(deviation, std::abs(Cross(u, v)));
					}
					out.wingLength[s] = length;
					out.wingAngle[s] = std::acos(std::clamp(Dot(u, back), -1.0, 1.0)) * 180.0 / kPi;
					if (length < wingMinimum) { out.reason = ArrowRejectReason::WingShort; return out; }
					// 上限按点到顶点的实际距离：沿翼线的投影会少算侧偏，略长的翼也能混过。
					if (reach > wingMaximum) { out.reason = ArrowRejectReason::WingLong; return out; }
					const double straightLimit = (std::max)(noise, kArrowWingStraightRatio * length);
					if (deviation > straightLimit) { out.reason = ArrowRejectReason::WingNotStraight; return out; }
					if (out.wingAngle[s] < kArrowWingMinimumDegrees || out.wingAngle[s] > kArrowWingMaximumDegrees)
					{ out.reason = ArrowRejectReason::WingAngle; return out; }
					straightRatio = (std::max)(straightRatio, deviation / straightLimit);
					angleRatio = (std::max)(angleRatio, out.wingAngle[s] / kArrowWingMaximumDegrees);
				}
				out.opening = out.wingAngle[0] + out.wingAngle[1];
				if (out.opening > kArrowOpeningMaximumDegrees) { out.reason = ArrowRejectReason::OpeningWide; return out; }
				const double longer = (std::max)(out.wingLength[0], out.wingLength[1]);
				const double shorter = (std::min)(out.wingLength[0], out.wingLength[1]);
				if (longer > kArrowWingBalance * shorter) { out.reason = ArrowRejectReason::WingUnbalanced; return out; }
				// 头部尺寸：两翼沿杆方向的投影长与横向半宽各取平均，换成线宽单位。
				double along = 0.0, half = 0.0;
				for (int s = 0; s < 2; ++s)
				{
					const double radians = out.wingAngle[s] * kPi / 180.0;
					along += 0.5 * out.wingLength[s] * std::cos(radians);
					half += 0.5 * out.wingLength[s] * std::sin(radians);
				}
				out.headLength = (std::max)(along / width, kArrowHeadMinimumUnits);
				out.headWidth = 2.0 * half / width;
				out.quality = 1.0 - (std::max)({ out.apexDistance / tipLimit, longer / wingMaximum, straightRatio, angleRatio,
					out.opening / kArrowOpeningMaximumDegrees, longer / (kArrowWingBalance * shorter) });
				out.reason = ArrowRejectReason::None;
				return out;
			};
			const Attempt atStart = attempt(0);
			const Attempt atEnd = attempt(1);
			const bool startOk = atStart.reason == ArrowRejectReason::None;
			const bool endOk = atEnd.reason == ArrowRejectReason::None;
			// 两端都成立时取质量高的一端；都不成立时报告顶点更近的那一端的原因。
			const bool useEnd = endOk && startOk ? atEnd.quality >= atStart.quality :
				endOk ? true : startOk ? false : atEnd.apexDistance <= atStart.apexDistance;
			const Attempt& chosen = useEnd ? atEnd : atStart;
			f.apexDistance = static_cast<float>(chosen.apexDistance);
			for (int s = 0; s < 2; ++s)
			{
				f.wingLength[s] = static_cast<float>(chosen.wingLength[s]);
				f.wingAngle[s] = static_cast<float>(chosen.wingAngle[s]);
			}
			f.opening = static_cast<float>(chosen.opening);
			result.tipAtEnd = useEnd;
			if (chosen.reason != ArrowRejectReason::None) return reject(chosen.reason);
			if (cancelled()) return reject(ArrowRejectReason::Cancelled);
			result.accepted = true;
			result.reason = ArrowRejectReason::None;
			result.headLength = static_cast<float>(chosen.headLength);
			result.headWidth = static_cast<float>(chosen.headWidth);
			result.quality = static_cast<float>(std::clamp(chosen.quality, 0.0, 1.0));
			return result;
		}
		catch (...)
		{
			return reject(ArrowRejectReason::InvalidInput);
		}
	}

	LineSnapResult SnapLineToNeighbor(InkPoint start, InkPoint end, InkPoint previousStart, InkPoint previousEnd,
		const LineUnits& units) noexcept
	{
		LineSnapResult result;
		result.start = start;
		result.end = end;
		const double ux = units.unitPerPixelX > 0.0f && std::isfinite(units.unitPerPixelX) ? units.unitPerPixelX : 1.0;
		const double uy = units.unitPerPixelY > 0.0f && std::isfinite(units.unitPerPixelY) ? units.unitPerPixelY : 1.0;
		const std::size_t tier = (std::min)(static_cast<std::size_t>(units.tier), kTiers.size() - 1);
		const TierParameters& p = kTiers[tier];
		const GroupParameters& g = kGroupTiers[tier];
		const Vec ends[2] = { { start.x * ux, start.y * uy }, { end.x * ux, end.y * uy } };
		const Vec previous[2] = { { previousStart.x * ux, previousStart.y * uy }, { previousEnd.x * ux, previousEnd.y * uy } };
		for (const Vec& point : ends) if (!Finite(point)) return result;
		for (const Vec& point : previous) if (!Finite(point)) return result;
		const double newLength = Length(Sub(ends[1], ends[0]));
		const double previousLength = Length(Sub(previous[1], previous[0]));
		if (!(newLength > 0.0) || !(previousLength > 0.0)) return result;
		if (LineAngleDegrees(Sub(ends[1], ends[0]), Sub(previous[1], previous[0])) > g.snapDegrees) return result;
		const double lateralLimit = Tolerance(p, newLength);
		double best = std::numeric_limits<double>::infinity();
		for (std::uint8_t nearIndex = 0; nearIndex < 2; ++nearIndex)
			for (std::uint8_t jointIndex = 0; jointIndex < 2; ++jointIndex)
			{
				const Vec q = previous[jointIndex];
				const double distance = Length(Sub(ends[nearIndex], q));
				if (distance > g.snapDistance || distance >= best) continue;
				// 外向方向：从前一条的另一端指向这一端。远端必须真正延伸出去，不折回压在前一条上。
				const Vec outward = Scale(Sub(q, previous[1 - jointIndex]), 1.0 / previousLength);
				const Vec remote = Sub(ends[1 - nearIndex], q);
				const double along = Dot(remote, outward);
				const double lateral = std::abs(Cross(outward, remote));
				if (along <= g.snapDistance || lateral > lateralLimit) continue;
				best = distance;
				const InkPoint joined = ToPixel(q, ux, uy);
				const InkPoint projected = ToPixel(Add(q, Scale(outward, along)), ux, uy);
				result.snapped = true;
				result.nearEnd = nearIndex;
				result.start = nearIndex == 0 ? joined : projected;
				result.end = nearIndex == 0 ? projected : joined;
			}
		// 线宽（InkPoint.width）不在这里决定。
		result.start.width = start.width;
		result.end.width = end.width;
		return result;
	}
}
