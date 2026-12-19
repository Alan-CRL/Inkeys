module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <windows.h>

#include <vector>

export module Inkeys.UI.Bar.SurfaceLayout;

export import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.BottomDock;

using namespace Inkeys::UI::UI3;

export namespace Inkeys::UI::Bar
{
	struct WhiteboardControlsLayout
	{
		RECT mainBar, leftPager, rightPager;
		bool showRightPager;
	};

	// 白板底栏以描边包络为准，纹理损伤矩形还包含阴影及抗锯齿留白。
	[[nodiscard]] inline RECT WhiteboardStrokeBounds(double x, double y, double width, double height,
		double stroke, double scale) noexcept
	{
		const double half = stroke * 0.5;
		return {static_cast<LONG>(std::floor((x-half)*scale)), static_cast<LONG>(std::floor((y-half)*scale)),
			static_cast<LONG>(std::ceil((x+width+half)*scale)), static_cast<LONG>(std::ceil((y+height+half)*scale))};
	}

	// 底栏描边贴着已知整数像素线。纵向直接在像素域求包络，避免 DIP 往返让 ceil 多取一行。
	[[nodiscard]] inline RECT WhiteboardDockedBodyBounds(double x, LONG dockLine, double width,
		double height, double stroke, double scale) noexcept
	{
		const double half = stroke * 0.5;
		return {static_cast<LONG>(std::floor((x-half)*scale)), dockLine-static_cast<LONG>(std::ceil((height+stroke)*scale)),
			static_cast<LONG>(std::ceil((x+width+half)*scale)), dockLine};
	}

	[[nodiscard]] inline WhiteboardControlsLayout ResolveWhiteboardControlsLayout(
		SIZE client, SIZE mainContent, BarSizeMode mode, double dpiScale, double uiScale) noexcept
	{
		const LONG gap = std::lround(ButtonGapDip * uiScale);
		const LONG pagerBottomInset = std::lround(ButtonGapDip * dpiScale);
		const double heightDip = BarWhiteboardPaginationHeight(mode);
		const LONG pagerHeight = std::lround(heightDip * uiScale);
		// 分页按描边外沿贴底；主栏沿用居中底栏的屏幕 DIP 边距。
		const LONG pagerTop = client.cy - pagerBottomInset -
			static_cast<LONG>(std::ceil((heightDip + ButtonFrameThicknessDip / 2) * uiScale));
		const LONG rightEdge = client.cx - gap;
		RECT left{gap, pagerTop, gap + std::lround(BarWhiteboardPaginationLeftWidth(mode) * uiScale), pagerTop + pagerHeight};
		RECT right{rightEdge - std::lround(BarWhiteboardPaginationWidth(mode) * uiScale), pagerTop, rightEdge, left.bottom};
		const LONG bottom = client.cy - std::lround(BarWhiteboardBottomInsetDip * dpiScale);
		LONG x = (client.cx - mainContent.cx) / 2;
		const bool overlapsLeft = x < left.right + gap;
		const bool showRight = !overlapsLeft && x + mainContent.cx + gap <= right.left;
		// 左侧还有更多菜单，必须保留；即使主栏因此越过客户区右边也不再夹回。
		if (overlapsLeft) x = left.right + gap;
		return {{x, bottom - mainContent.cy, x + mainContent.cx, bottom}, left, right, showRight};
	}

	// 沿用已经覆盖轨迹的绘制块。只看宽高会漏掉向左或向上越界的内容。
	[[nodiscard]] inline RECT ResolveWhiteboardDrawRect(RECT previous, RECT motion, bool settle) noexcept
	{
		if (settle || IsRectEmpty(&previous) || IsRectEmpty(&motion)) return motion;
		const auto keep = [](LONG& lo, LONG& hi, LONG start, LONG end) {
			const LONG size = end - start;
			if (hi - lo >= size) return;
			lo = std::clamp(start, hi - size, lo);
			hi = lo + size;
		};
		keep(motion.left, motion.right, previous.left, previous.right);
		keep(motion.top, motion.bottom, previous.top, previous.bottom);
		return motion;
	}

	struct BarSurfacePoint
	{
		double x = 0.0;
		double y = 0.0;
	};

	[[nodiscard]] constexpr BarSurfacePoint
		ResolveBarSurfaceScreenPoint(double screenX, double screenY,
			LONG logicalLeft, LONG logicalTop, LONG presentationOutset) noexcept
	{
		return {
			screenX - static_cast<double>(logicalLeft) + presentationOutset,
			screenY - static_cast<double>(logicalTop) + presentationOutset,
		};
	}

	// Surface 布局只保存 DIP 语义；每个 target 再独立转换为像素。
	struct BarSurfaceDipRect
	{
		double left = 0.0;
		double top = 0.0;
		double right = 0.0;
		double bottom = 0.0;

		[[nodiscard]] double Width() const noexcept
		{
			return right - left;
		}
		[[nodiscard]] double Height() const noexcept
		{
			return bottom - top;
		}
	};

	enum class BarSurfaceHorizontalAnchor : std::uint8_t
	{
		Left,
		Right,
	};

	struct BarSurfaceHorizontalGroupSpec
	{
		RECT screenBounds{};
		float dpiScale = 1.0F;
		double edgeMarginDip = ButtonGapDip;
		double bottomMarginDip = ButtonGapDip;
		double itemSizeDip = ButtonTwoSideDip;
		double gapDip = ButtonGapDip;
		BarSurfaceHorizontalAnchor anchor = BarSurfaceHorizontalAnchor::Left;
	};

	struct BarSurfaceHorizontalGroupLayout
	{
		RECT logicalBounds{};
		float dpiScale = 1.0F;
		double widthDip = 0.0;
		double heightDip = 0.0;
		std::vector<BarSurfaceDipRect> widgets;
	};

	// 纯布局入口由 Scene 和 headless tests 共用，避免 Whiteboard 复制几何。
	[[nodiscard]] inline BarSurfaceHorizontalGroupLayout
		ResolveBarSurfaceHorizontalGroupLayout(
			const BarSurfaceHorizontalGroupSpec& group,
			std::size_t widgetCount) noexcept
	{
		BarSurfaceHorizontalGroupLayout result;
		if (widgetCount == 0) return result;
		const RECT screen{
			(std::min)(group.screenBounds.left, group.screenBounds.right),
			(std::min)(group.screenBounds.top, group.screenBounds.bottom),
			(std::max)(group.screenBounds.left, group.screenBounds.right),
			(std::max)(group.screenBounds.top, group.screenBounds.bottom) };
		if (screen.right <= screen.left || screen.bottom <= screen.top)
			return result;
		auto normalizeDip = [](double value, double fallback) noexcept
		{
			return std::isfinite(value) && value >= 0.0 ? value : fallback;
		};
		result.dpiScale = std::isfinite(group.dpiScale) && group.dpiScale > 0.0F
			? (std::clamp)(group.dpiScale, 0.5F, 4.0F) : 1.0F;
		const double edgeDip = normalizeDip(group.edgeMarginDip, ButtonGapDip);
		const double bottomDip = normalizeDip(group.bottomMarginDip, ButtonGapDip);
		const double itemDip = normalizeDip(group.itemSizeDip, ButtonTwoSideDip);
		const double gapDip = normalizeDip(group.gapDip, ButtonGapDip);
		result.widthDip = edgeDip * 2.0
			+ itemDip * static_cast<double>(widgetCount)
			+ gapDip * static_cast<double>(widgetCount - 1);
		result.heightDip = edgeDip * 2.0 + itemDip;
		const LONG widthPixels = (std::max)(1L, static_cast<LONG>(
			std::lround(result.widthDip * result.dpiScale)));
		const LONG heightPixels = (std::max)(1L, static_cast<LONG>(
			std::lround(result.heightDip * result.dpiScale)));
		const LONG edgePixels = static_cast<LONG>(std::lround(
			edgeDip * result.dpiScale));
		const LONG bottomPixels = static_cast<LONG>(std::lround(
			bottomDip * result.dpiScale));
		const LONG left = group.anchor == BarSurfaceHorizontalAnchor::Left
			? screen.left + edgePixels
			: screen.right - edgePixels - widthPixels;
		const LONG top = screen.bottom - bottomPixels - heightPixels;
		result.logicalBounds = RECT{ left, top,
			left + widthPixels, top + heightPixels };
		result.widgets.reserve(widgetCount);
		for (std::size_t index = 0; index < widgetCount; ++index)
		{
			const double x = edgeDip
				+ static_cast<double>(index) * (itemDip + gapDip);
			result.widgets.push_back(BarSurfaceDipRect{
				x, edgeDip, x + itemDip, edgeDip + itemDip });
		}
		return result;
	}
}
