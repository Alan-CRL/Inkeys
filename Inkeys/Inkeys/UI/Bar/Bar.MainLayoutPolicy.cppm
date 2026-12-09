module;

#include "../../Drawing/Draw3/Draw3.Bridge.h"
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>

// 主栏图标排序与展开方向布局策略。
export module Inkeys.UI.Bar.MainLayoutPolicy;

export namespace Inkeys::UI::Bar
{
	enum class BarLayoutMode { Free, FixedBottomCenter };
	enum class BarWorkspaceTrim { Workspace, Whiteboard, Page };
	struct BarInstancePolicy
	{
		bool showMainButton;
		BarLayoutMode layoutMode;
		bool draggable, dockable;
		BarWorkspaceTrim workspaceTrim;
		bool actionsLive;

		static constexpr BarInstancePolicy Desktop() noexcept
		{ return {true, BarLayoutMode::Free, true, true, BarWorkspaceTrim::Workspace, true}; }
		static constexpr BarInstancePolicy Whiteboard() noexcept
		{ return {false, BarLayoutMode::FixedBottomCenter, false, false, BarWorkspaceTrim::Whiteboard, true}; }
		static constexpr BarInstancePolicy Preview() noexcept
		{ return {true, BarLayoutMode::Free, false, false, BarWorkspaceTrim::Page, false}; }

		constexpr bool TrimForWhiteboard(bool pageWhiteboard = false) const noexcept
		{
			return workspaceTrim == BarWorkspaceTrim::Whiteboard
				|| (workspaceTrim == BarWorkspaceTrim::Page && pageWhiteboard);
		}
	};

	[[nodiscard]] constexpr std::string_view BarLogEnvironmentName(
		std::optional<Inkeys::Drawing::Draw3::Bridge::Workspace> workspace) noexcept
	{
		using Inkeys::Drawing::Draw3::Bridge::Workspace;
		if (!workspace) return "none";
		switch (*workspace)
		{
		case Workspace::Desktop: return "desktop";
		case Workspace::Presentation: return "ppt";
		case Workspace::Whiteboard: return "whiteboard";
		}
		return "unknown";
	}

	using BarLogPrefix = std::array<char, sizeof("instance=whiteboard env=whiteboard")>;
	[[nodiscard]] constexpr BarLogPrefix FormatBarLogPrefix(BarWorkspaceTrim instance,
		std::optional<Inkeys::Drawing::Draw3::Bridge::Workspace> workspace) noexcept
	{
		const std::string_view kind = instance == BarWorkspaceTrim::Whiteboard ? "whiteboard"
			: instance == BarWorkspaceTrim::Page ? "preview" : "desktop";
		// 固定缓冲区供失败路径直接使用，日志前缀本身不分配内存。
		BarLogPrefix prefix{};
		std::size_t offset = 0;
		for (const auto part : std::array{std::string_view{"instance="}, kind,
			std::string_view{" env="}, BarLogEnvironmentName(workspace)})
			for (const char ch : part) prefix[offset++] = ch;
		return prefix;
	}

	enum class BarRouteLogEdge { None, Failed, Recovered };
	class BarRouteLogState
	{
	public:
		[[nodiscard]] constexpr BarRouteLogEdge Observe(bool failed) noexcept
		{
			if (failed == failed_) return BarRouteLogEdge::None;
			failed_ = failed;
			return failed ? BarRouteLogEdge::Failed : BarRouteLogEdge::Recovered;
		}
		[[nodiscard]] constexpr bool Failed() const noexcept { return failed_; }
	private:
		bool failed_ = false;
	};

	[[nodiscard]] inline std::array<char, 192> FormatWhiteboardBarFault(const char* stage, std::uint32_t hr) noexcept
	{
		using Inkeys::Drawing::Draw3::Bridge::Workspace;
		const auto prefix = FormatBarLogPrefix(BarInstancePolicy::Whiteboard().workspaceTrim, Workspace::Whiteboard);
		std::array<char, 192> text{};
		std::snprintf(text.data(), text.size(), "%s %s failed. HRESULT=0x%08X\n",
			prefix.data(), stage, static_cast<unsigned>(hr));
		return text;
	}

	enum class BarIconOrder { FollowMainButton, FollowMainButtonReverse, LeftToRight, RightToLeft };
	enum class BarExpandDirectionAdjustment { Centerline, WhenSpaceInsufficient };
	[[nodiscard]] inline BarIconOrder NormalizeBarIconOrder(int value) noexcept
	{
		return value >= 0 && value <= 3 ? static_cast<BarIconOrder>(value) : BarIconOrder::FollowMainButton;
	}
	[[nodiscard]] inline BarExpandDirectionAdjustment NormalizeBarExpandDirectionAdjustment(int value) noexcept
	{
		return value == 0 ? BarExpandDirectionAdjustment::Centerline : BarExpandDirectionAdjustment::WhenSpaceInsufficient;
	}
	[[nodiscard]] inline bool MirrorBarMainIconsX(BarIconOrder order, bool opensRight) noexcept
	{
		switch (order)
		{
		case BarIconOrder::FollowMainButtonReverse: return opensRight;
		case BarIconOrder::LeftToRight: return false;
		case BarIconOrder::RightToLeft: return true;
		default: return !opensRight;
		}
	}
	[[nodiscard]] inline double ResolveBarMainIconX(double x, double width,
		BarIconOrder order, bool opensRight) noexcept
	{
		return MirrorBarMainIconsX(order, opensRight) ? width - x : x;
	}
	// 有限观察签名的 bit8..9 保存排序，bit10 保存方向策略；bit7 仍保留为非法位。
	[[nodiscard]] inline unsigned BarMainLayoutSignatureFlags(BarIconOrder order,
		BarExpandDirectionAdjustment adjustment) noexcept
	{
		return (static_cast<unsigned>(order) << 8) | (static_cast<unsigned>(adjustment) << 10);
	}

	[[nodiscard]] constexpr bool LockCenteredBarExpansion(bool centered, bool whiteboard,
		BarExpandDirectionAdjustment adjustment) noexcept
	{
		// 白板居中仍需响应屏幕边缘；中线策略保持居中方向，避免往返翻转。
		return centered && !(whiteboard && adjustment == BarExpandDirectionAdjustment::WhenSpaceInsufficient);
	}

	struct BarMainExpansionInput
	{
		double monitorLeft = 0.0, monitorRight = 0.0, mainCenterScreenX = 0.0;
		double zoom = 1.0, mainHalfWidthDip = 40.0, gapDip = 10.0;
		double layoutWidthDip = 0.0, mainStrokeHalfDip = 0.0, barStrokeHalfDip = 0.0;
		BarExpandDirectionAdjustment adjustment = BarExpandDirectionAdjustment::WhenSpaceInsufficient;
		bool directionLocked = false;
		bool operator==(const BarMainExpansionInput&) const = default;
	};
	[[nodiscard]] inline bool ResolveBarMainExpansionSide(const BarMainExpansionInput& input,
		bool currentSide) noexcept
	{
		if (input.directionLocked || !std::isfinite(input.monitorLeft)
			|| !std::isfinite(input.monitorRight) || input.monitorRight <= input.monitorLeft
			|| !std::isfinite(input.mainCenterScreenX)) return currentSide;
		if (input.adjustment == BarExpandDirectionAdjustment::Centerline)
			return input.mainCenterScreenX <= (input.monitorLeft + input.monitorRight) / 2.0;
		if (!std::isfinite(input.zoom) || input.zoom <= 0.0
			|| !std::isfinite(input.layoutWidthDip) || input.layoutWidthDip <= 0.0
			|| !std::isfinite(input.mainHalfWidthDip) || input.mainHalfWidthDip < 0.0
			|| !std::isfinite(input.gapDip) || input.gapDip < 0.0
			|| !std::isfinite(input.mainStrokeHalfDip) || input.mainStrokeHalfDip < 0.0
			|| !std::isfinite(input.barStrokeHalfDip) || input.barStrokeHalfDip < 0.0) return currentSide;
		const double mainExtent = (input.mainHalfWidthDip + input.mainStrokeHalfDip) * input.zoom;
		const double barExtent = (input.mainHalfWidthDip + input.gapDip
			+ input.layoutWidthDip + input.barStrokeHalfDip) * input.zoom;
		// 目标包络外扩至实际像素；不使用点击放大、动画宽度或回弹峰值判断换边。
		const auto fits = [&](bool right)
		{
			return std::floor(input.mainCenterScreenX - (right ? mainExtent : barExtent)) >= input.monitorLeft
				&& std::ceil(input.mainCenterScreenX + (right ? barExtent : mainExtent)) <= input.monitorRight;
		};
		// 两侧都不足时不改根位置，也不来回翻边。
		return !fits(currentSide) && fits(!currentSide) ? !currentSide : currentSide;
	}
	class BarMainExpansionCache
	{
	public:
		[[nodiscard]] bool Resolve(const BarMainExpansionInput& input, bool currentSide) noexcept
		{
			if (initialized_ && input == input_ && currentSide == result_) return result_;
			input_ = input;
			result_ = ResolveBarMainExpansionSide(input, currentSide);
			initialized_ = true;
			return result_;
		}
	private:
		BarMainExpansionInput input_;
		bool initialized_ = false, result_ = true;
	};
}
