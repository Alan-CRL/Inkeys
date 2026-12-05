module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cmath>

export module Inkeys.UI.UI3.AnimationRange;

import Inkeys.UI.UI3.Animation;

// 动画取值范围预测：当前值到目标值（含中点关键帧）在曲线上能到达的极值，以及按中心与尺寸区间合成的包络矩形。
// 桌面主栏与白板宿主主栏共用；与窗口、吸附无关。
export namespace Inkeys::UI::UI3
{
	struct UiScalarRange
	{
		double minimum = 0.0;
		double maximum = 0.0;
	};

	[[nodiscard]] inline UiScalarRange UiResolveSegmentRange(
		double start, double target, double curveMinimum,
		double curveMaximum) noexcept
	{
		if (!std::isfinite(start) || !std::isfinite(target)) return {};
		if (!std::isfinite(curveMinimum) || !std::isfinite(curveMaximum))
			curveMinimum = 0.0, curveMaximum = 1.0;
		if (curveMinimum > curveMaximum)
			(std::swap)(curveMinimum, curveMaximum);
		const double delta = target - start;
		const double first = start + delta * curveMinimum;
		const double second = start + delta * curveMaximum;
		return { (std::min)(first, second), (std::max)(first, second) };
	}

	[[nodiscard]] inline UiScalarRange UiResolveAnimationRange(
		double current, double start, double target,
		bool hasMiddle, double middle,
		const UiScalarRange& firstCurve,
		const UiScalarRange& secondCurve) noexcept
	{
		if (!std::isfinite(current)) return {};
		UiScalarRange range{ current, current };
		// 其他控件仍在动画时，稳定属性不能重新贡献已经结束的历史段。
		if (current == target && !hasMiddle) return range;
		auto AddSegment = [&](double segmentStart, double segmentTarget,
			const UiScalarRange& curve)
			{
				const auto segment = UiResolveSegmentRange(
					segmentStart, segmentTarget, curve.minimum, curve.maximum);
				range.minimum = (std::min)(range.minimum, segment.minimum);
				range.maximum = (std::max)(range.maximum, segment.maximum);
			};
		if (hasMiddle)
		{
			AddSegment(start, middle, firstCurve);
			AddSegment(middle, target, secondCurve);
		}
		else AddSegment(start, target, firstCurve);
		return range;
	}

	[[nodiscard]] inline RECT UiResolveAnimatedRect(
		const UiScalarRange& centerX,
		const UiScalarRange& centerY,
		const UiScalarRange& width,
		const UiScalarRange& height,
		double zoom, LONG outset) noexcept
	{
		if (!std::isfinite(zoom) || zoom <= 0.0) return {};
		const double maximumWidth = (std::max)(0.0, width.maximum);
		const double maximumHeight = (std::max)(0.0, height.maximum);
		outset = (std::max)(0L, outset);
		return RECT{
			static_cast<LONG>(std::floor(
				(centerX.minimum - maximumWidth / 2.0) * zoom)) - outset,
			static_cast<LONG>(std::floor(
				(centerY.minimum - maximumHeight / 2.0) * zoom)) - outset,
			static_cast<LONG>(std::ceil(
				(centerX.maximum + maximumWidth / 2.0) * zoom)) + outset,
			static_cast<LONG>(std::ceil(
				(centerY.maximum + maximumHeight / 2.0) * zoom)) + outset,
		};
	}

	// 按动画值的当前段（含中点关键帧）与各段曲线的极值，预测本段动画能到达的取值范围。
	template<class Value>
	[[nodiscard]] UiScalarRange UiPredictRange(const Value& value)
	{
		const auto first = UiGetCurveExtrema(value.activeCurve);
		const auto second = UiGetCurveExtrema(value.activeMiddleCurve);
		return UiResolveAnimationRange(
			value.val, value.startV, value.tar,
			value.hasMiddleV, value.middleV,
			{ first.minimum, first.maximum },
			{ second.minimum, second.maximum });
	}
}
