#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <windows.h>

namespace Inkeys::Drawing::Draw3
{
	// 屏幕叠加物：画在已合成画布之上、每帧可能移动的短生命内容。
	// 现有呈现端把它们画进 backbuffer；第三步可改画到独立表面。它们从不写入 L0/L1/L2、
	// 热前像、页面历史或低分辨率概览。
	// 激光主体、粒子、点击光波、清屏碎裂与调试板和墨迹交错绘制，属于画布合成内容，不在此列，
	// 因此“激光笔尖可独立呈现”不改变激光主体的可见性与清除语义。
	enum class FrameOverlayKind : std::uint8_t
	{
		LaserTip,
		DrawingCursor,
		DebugMarker,
	};
	inline constexpr std::size_t kFrameOverlayKindCount = 3;

	struct FrameOverlay
	{
		FrameOverlayKind kind = FrameOverlayKind::DrawingCursor;
		// 本帧在 backbuffer 上占的范围（画布像素）；未重画的光标含上一份实际画着的范围。
		RECT bounds = {};
		// 本帧是否需要重画（脏区覆盖了它、或它自身变化）。
		bool redraw = false;
		// 种类内的数据下标：光标为本帧光标视觉数组下标，其余种类为 0。
		std::uint32_t payloadIndex = 0;
		// 是否参加“与帧脏区相交即补画”的收敛循环。常驻调试标记由调用方直接并入脏区，不参加。
		bool joinsConvergence = true;
	};

	// 本帧叠加物列表。Items() 的顺序就是绘制顺序（由下到上）。
	class FrameOverlaySet
	{
	public:
		void Clear() noexcept { items_.clear(); }
		void Reserve(std::size_t count) { items_.reserve(count); }
		FrameOverlay& Add(const FrameOverlay& overlay) { return items_.emplace_back(overlay); }

		std::span<FrameOverlay> Items() noexcept { return items_; }
		std::span<const FrameOverlay> Items() const noexcept { return items_; }
		std::size_t Size() const noexcept { return items_.size(); }

		std::size_t Count(FrameOverlayKind kind) const noexcept
		{
			return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(),
				[kind](const FrameOverlay& overlay) { return overlay.kind == kind; }));
		}
		std::size_t RedrawCount() const noexcept
		{
			return static_cast<std::size_t>(std::count_if(items_.begin(), items_.end(),
				[](const FrameOverlay& overlay) { return overlay.redraw; }));
		}
		// 全部非空范围的外接矩形；全空时返回空矩形。
		RECT Bounds() const noexcept
		{
			RECT result = {};
			bool any = false;
			for (const FrameOverlay& overlay : items_)
			{
				const RECT& rect = overlay.bounds;
				if (rect.left >= rect.right || rect.top >= rect.bottom) continue;
				if (!any)
				{
					result = rect;
					any = true;
					continue;
				}
				result.left = (std::min)(result.left, rect.left);
				result.top = (std::min)(result.top, rect.top);
				result.right = (std::max)(result.right, rect.right);
				result.bottom = (std::max)(result.bottom, rect.bottom);
			}
			return result;
		}
		void MarkAllRedraw() noexcept
		{
			for (FrameOverlay& overlay : items_) overlay.redraw = true;
		}

	private:
		std::vector<FrameOverlay> items_;
	};

	// 呈现端看到的本帧叠加物摘要（只读诊断）：现有后端不据此改变提交行为。
	// 只统计范围非空的项：列表总会登记激光笔尖与调试标记的占位项，它们为空时本帧没有对应像素。
	struct FrameOverlaySummary
	{
		std::uint32_t count = 0;
		std::uint32_t redrawCount = 0;
		std::uint32_t kindCounts[kFrameOverlayKindCount] = {};
		RECT bounds = {};
	};

	inline FrameOverlaySummary SummarizeFrameOverlays(const FrameOverlaySet& overlays) noexcept
	{
		FrameOverlaySummary summary;
		for (const FrameOverlay& overlay : overlays.Items())
		{
			const RECT& rect = overlay.bounds;
			if (rect.left >= rect.right || rect.top >= rect.bottom) continue;
			++summary.count;
			if (overlay.redraw) ++summary.redrawCount;
			const auto kind = static_cast<std::size_t>(overlay.kind);
			if (kind < kFrameOverlayKindCount) ++summary.kindCounts[kind];
		}
		summary.bounds = overlays.Bounds();
		return summary;
	}
}
