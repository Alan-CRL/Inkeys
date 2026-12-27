module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include "Draw3.WhiteboardModel.h"

export module Inkeys.Drawing.Draw3.background;

import Inkeys.Drawing.Draw3.ink_document;

export namespace Inkeys::Drawing::Draw3
{
	enum class BackgroundKind { Solid, Pattern, Media };

	struct BackgroundRenderContext
	{
		virtual bool Solid(std::uint32_t rgb, std::span<const RECT> dirty) = 0;
		virtual bool Pattern(const WhiteboardTheme& theme, const InkViewport& viewport,
			std::span<const RECT> dirty) = 0;
	};

	struct BackgroundSource
	{
		virtual ~BackgroundSource() = default;
		virtual BackgroundKind Kind() const noexcept = 0;
		virtual RECT WorldBounds() const noexcept = 0;
		virtual std::uint64_t Revision() const noexcept = 0;
		virtual bool Render(BackgroundRenderContext&, const InkViewport&, std::span<const RECT>) const = 0;
	};

	struct BackgroundStack
	{
		std::array<const BackgroundSource*, 4> sources{};
		std::size_t count = 0;

		bool RenderUnder(BackgroundRenderContext& context, const InkViewport& viewport,
			std::span<const RECT> dirty) const
		{
			// 目标中已经是解析后的透明墨迹，under 混合先垫最靠近墨迹的来源。
			for (auto i = count; i > 0; --i)
				if (!sources[i - 1]->Render(context, viewport, dirty)) return false;
			return true;
		}

		auto Revisions() const noexcept
		{
			std::array<std::uint64_t, 4> revisions{};
			for (std::size_t i = 0; i < count; ++i) revisions[i] = sources[i]->Revision();
			return revisions;
		}
	};

	// 随内容引用按值携带页主题；栈只在渲染期间借用来源，不跨页保存指针。
	class WhiteboardBackground
	{
		struct Source : BackgroundSource
		{
			RECT WorldBounds() const noexcept override
			{
				constexpr LONG lo = (std::numeric_limits<LONG>::min)(), hi = (std::numeric_limits<LONG>::max)();
				return {lo, lo, hi, hi};
			}
			WhiteboardTheme theme;
		};
		struct SolidSource final : Source
		{
			BackgroundKind Kind() const noexcept override { return BackgroundKind::Solid; }
			std::uint64_t Revision() const noexcept override { return 1ull + theme.backgroundRgb; }
			bool Render(BackgroundRenderContext& context, const InkViewport&, std::span<const RECT> dirty) const override
			{ return context.Solid(theme.backgroundRgb, dirty); }
		} solid_;
		struct PatternSource final : Source
		{
			BackgroundKind Kind() const noexcept override { return BackgroundKind::Pattern; }
			std::uint64_t Revision() const noexcept override
			{ return 1ull + 2 * static_cast<unsigned>(theme.pattern) + IsLightWhiteboardBackground(theme.backgroundRgb); }
			bool Render(BackgroundRenderContext& context, const InkViewport& viewport, std::span<const RECT> dirty) const override
			{ return context.Pattern(theme, viewport, dirty); }
		} pattern_;
		bool active_ = false;
	public:
		void SetTheme(const WhiteboardTheme& theme) noexcept
		{
			active_ = true;
			solid_.theme = pattern_.theme = theme;
		}
		BackgroundStack Stack() const noexcept
		{
			if (!active_) return {};
			return {{ &solid_, &pattern_ }, solid_.theme.pattern == WhiteboardPattern::Blank ? 1u : 2u};
		}
	};
}
