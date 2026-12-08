#pragma once

#include <windows.h>
#include <cstdint>
#include <optional>

namespace Inkeys::Window::Detail
{
	enum class RootRaiseEnvironment : std::uint8_t { Overlay, Desktop, Ppt, Whiteboard, Inactive };
	enum class RootRaiseState : std::uint8_t { Suspended, NoRoot, Stale, EnvironmentInactive, Executed, Failed };

	struct RootRaiseOutcome
	{
		RootRaiseState state;
		DWORD error = ERROR_SUCCESS;
		HWND root = nullptr;
	};

	enum class RootRaiseEdge : std::uint8_t { None, NotExecuted, Failed, Recovered };

	[[nodiscard]] inline HWND RootRaiseBand(RootRaiseEnvironment environment, bool overlayTopmost) noexcept
	{
		if (environment == RootRaiseEnvironment::Whiteboard || environment == RootRaiseEnvironment::Inactive) return nullptr;
		return overlayTopmost ? HWND_TOPMOST : HWND_NOTOPMOST;
	}

	// 保留 Win32 的 owner 联动，覆盖层只对根设置窗口带。
	inline constexpr UINT RootRaiseFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;

	// 实测（Win11 26300，可见与隐藏窗口一致）：根切换置顶带、或有窗口刚改挂进 owner 链时，
	// 第一次调用只完成带的切换，owned 窗口可能暂时排在各自 owner 之下（主栏会落到画布下方）；
	// 对根再调用一次，系统才把 owned 窗口规整到 owner 之上。稳定状态下一次调用即可。
	[[nodiscard]] constexpr bool RootRaiseNeedsSettle(bool bandChanged, bool ownershipChanged) noexcept
	{
		return bandChanged || ownershipChanged;
	}

	[[nodiscard]] inline RootRaiseEdge RecordRootRaiseEdge(
		std::optional<RootRaiseOutcome>& previous, RootRaiseOutcome current) noexcept
	{
		const auto before = previous;
		previous = current;
		if (current.state == RootRaiseState::Executed)
			return before && before->state == RootRaiseState::Failed ? RootRaiseEdge::Recovered : RootRaiseEdge::None;
		if (current.state == RootRaiseState::Failed)
			return !before || before->state != current.state || before->error != current.error
				? RootRaiseEdge::Failed : RootRaiseEdge::None;
		return !before || before->state != current.state ? RootRaiseEdge::NotExecuted : RootRaiseEdge::None;
	}

	enum class Draw3WindowIdentity : std::uint8_t { Ready, DrawpadMismatch, WindowGeneration };

	template<class Refresh, class Current>
	[[nodiscard]] Draw3WindowIdentity PrepareDraw3WindowIdentity(
		bool drawpadMatches, Refresh&& refresh, Current&& current)
	{
		if (!drawpadMatches) return Draw3WindowIdentity::DrawpadMismatch;
		// 根置顶是尽力操作，RTS 仅要求当前 HWND 仍属于本次启动的窗口代次。
		(void)refresh();
		return current() ? Draw3WindowIdentity::Ready : Draw3WindowIdentity::WindowGeneration;
	}
}
