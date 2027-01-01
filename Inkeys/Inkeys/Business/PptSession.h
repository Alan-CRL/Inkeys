#pragma once

#include "../Drawing/Draw3/Draw3.Presentation.h"
#include "PptSessionToken.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace Inkeys::Business
{
	enum class PptLifecycle { Inactive, Active, Unknown };
	enum class PptPageStatus { Valid, EndScreen, Unknown };
	struct PptSessionSnapshot
	{
		std::uint64_t stateRevision = 0;
		std::uint64_t showSessionRevision = 0;
		std::uint64_t bindingRevision = 0;
		PptLifecycle lifecycle = PptLifecycle::Unknown;
		PptPageStatus pageStatus = PptPageStatus::Unknown;
		Drawing::Draw3::PresentationDescriptor descriptor;
		std::uint64_t continuousSettledPressId = 0;
	};
	struct PptSessionParseResult
	{
		std::optional<PptSessionSnapshot> snapshot;
		std::string error;
	};
	[[nodiscard]] PptSessionParseResult ParsePptSessionSnapshot(
		std::wstring_view json) noexcept;
	struct PptControlPage
	{
		int currentPage = -1;
		int totalPage = -1;
		bool known = false;
	};
	[[nodiscard]] constexpr bool CanStartPptControlSession(
		const PptSessionSnapshot& state) noexcept
	{
		return state.lifecycle == PptLifecycle::Active
			&& state.showSessionRevision != 0 && state.bindingRevision != 0;
	}
	[[nodiscard]] PptControlPage ResolvePptControlPage(
		const PptSessionSnapshot& state, int rawPage, int rawTotal) noexcept;

	struct PptShowAdmission
	{
		bool control = false; // 翻页与退出。
		bool ink = false;     // 画布与按页保存。
		bool window = false;  // 焦点、主栏定位与窗口关闭检测。
	};
	// ownerActive：COM 场次有效；windowMatches：放映窗口存在且进程相符。
	// 文稿与页码由 COM 证实，句柄缺失或失效只撤掉窗口能力，不影响翻页和书写。
	[[nodiscard]] constexpr PptShowAdmission ResolvePptShowAdmission(bool ownerActive,
		bool windowMatches, bool endedSession) noexcept
	{
		if (endedSession) return {};
		const bool show = ownerActive || windowMatches;
		return { show, show, windowMatches };
	}
	// 放映中画布没有目标的原因，只用于日志；不含路径和标题。
	[[nodiscard]] constexpr const char* PptInkBlockReason(const PptSessionSnapshot* state,
		int rawPage, int rawTotal) noexcept
	{
		using Status = Drawing::Draw3::PresentationDescriptorStatus;
		if (!state) return "state-unavailable";
		if (state->lifecycle != PptLifecycle::Active) return "show-unconfirmed";
		const auto& descriptor = state->descriptor;
		if (descriptor.status == Status::TransientBusy) return "busy";
		if (descriptor.fullName.empty() && descriptor.presentationName.empty()) return "document-identity";
		if (descriptor.status == Status::Unavailable) return "page-data";
		const bool end = state->pageStatus == PptPageStatus::EndScreen;
		if (!end && state->pageStatus != PptPageStatus::Valid) return "page-status";
		if (rawTotal <= 0 || descriptor.totalPage != static_cast<std::uint32_t>(rawTotal)
			|| (end ? rawPage != -1 : rawPage <= 0
				|| descriptor.currentPage != static_cast<std::uint32_t>(rawPage))) return "page-mismatch";
		return "target-pending";
	}

	// 描述符已观察不等于目标已应用；raw 暂时落后时保留待解析状态。
	class PptTargetCache
	{
	public:
		std::optional<Drawing::Draw3::Bridge::PresentationTarget> target;

		bool Update(bool descriptorChanged, const Drawing::Draw3::PresentationDescriptor* descriptor,
			bool trustedPage, bool trustedEndScreen, std::uint64_t session) noexcept
		{
			pending_ = pending_ || descriptorChanged || !target
				|| (target && target->sessionRevision != session);
			if (!pending_ || !descriptor || session == 0 || (!trustedPage && !trustedEndScreen))
				return false;
			auto resolved = trustedEndScreen
				? Drawing::Draw3::ResolveEndScreenTarget(*descriptor, session)
				: Drawing::Draw3::ResolvePresentationTarget(*descriptor, session);
			if (!resolved) return false;
			resolved->sessionRevision = session;
			target = std::move(resolved);
			pending_ = false;
			return true;
		}

		[[nodiscard]] bool Current() const noexcept { return target.has_value() && !pending_; }
	private:
		bool pending_ = true;
	};

	[[nodiscard]] inline bool MatchesPptPageUi(
		const Drawing::Draw3::Bridge::PresentationTarget& target,
		std::uint64_t session, std::uint64_t revision, int page, int total) noexcept
	{
		return target.sessionRevision == session && target.targetRevision == revision
			&& total > 0 && target.totalPages == static_cast<std::uint32_t>(total)
			&& (target.pageKind == Drawing::Draw3::Bridge::PresentationPageKind::EndScreen
				? page == -1 && target.pageIndex == target.totalPages
				: page > 0 && target.pageIndex == static_cast<std::uint32_t>(page - 1));
	}

	[[nodiscard]] constexpr bool MatchesPptShowSession(const PptSessionToken& session,
		std::uint64_t serviceGeneration, const PptSessionSnapshot& state) noexcept
	{
		return session.active && session.serviceGeneration == serviceGeneration
			&& session.showSessionRevision == state.showSessionRevision
			&& session.bindingRevision == state.bindingRevision;
	}
	[[nodiscard]] constexpr bool ShouldReadContinuousPptPage(
		std::optional<std::chrono::steady_clock::time_point> lastAdmitted,
		std::chrono::steady_clock::time_point now) noexcept
	{
		return !lastAdmitted || now - *lastAdmitted >= std::chrono::milliseconds(300);
	}

	// 同一场放映取得窗口锚点时，既有墨迹暂停仍然有效。
	[[nodiscard]] constexpr bool MatchesContinuousPptInkSession(
		const PptSessionToken& held, const PptSessionToken& current) noexcept
	{
		return held.active && current.active && held.localSession != 0
			&& held.localSession == current.localSession
			&& held.serviceGeneration == current.serviceGeneration
			&& held.showSessionRevision == current.showSessionRevision
			&& held.bindingRevision == current.bindingRevision;
	}

	[[nodiscard]] constexpr bool ShouldOpenContinuousPptInkGate(std::uint64_t pressId,
		const PptSessionToken& held, const PptSessionToken& current, std::uint64_t serviceGeneration,
		const PptSessionSnapshot* state) noexcept
	{
		return held.serviceGeneration != serviceGeneration || !MatchesContinuousPptInkSession(held, current) ||
			(state && MatchesPptShowSession(held, serviceGeneration, *state) &&
				state->continuousSettledPressId >= pressId);
	}

	[[nodiscard]] constexpr bool IsPptWindowConfirmedEnded(const PptSessionToken& session,
		bool exists, std::uint32_t processId, std::uint64_t processStartTime = 0) noexcept
	{
		// HWND 未知时只能依赖 COM 场次；查询失败也不能被推断成退出。
		return session.active && session.showWindow != 0 && (!exists
			|| (processId != 0 && processId != session.processId)
			|| (session.processStartTime != 0 && processStartTime != 0
				&& session.processStartTime != processStartTime));
	}

	// 没有窗口锚点时，绑定服务结束就是本场结束；新服务即使接回同一放映也会另开一场。
	[[nodiscard]] constexpr bool IsWindowlessPptServiceEnded(const PptSessionToken& session,
		std::uint64_t serviceGeneration) noexcept
	{
		return session.active && session.showWindow == 0 && session.serviceGeneration != serviceGeneration;
	}

	[[nodiscard]] constexpr bool IsFirstPptWindowAcquisition(const PptSessionToken& previous,
		std::uintptr_t acquiredWindow) noexcept
	{
		// 已知锚点因 COM 暂时失效而恢复只刷新窗口，不能把后台轮询当作进入放映。
		return previous.active && previous.showWindow == 0 && acquiredWindow != 0;
	}
	[[nodiscard]] constexpr bool MatchesPptFocusForeground(const PptFocusRequest& request,
		const PptFocusForeground& foreground) noexcept
	{
		return (request.session.showWindow != 0 && foreground.window == request.session.showWindow)
			|| (request.foreground.window != 0 && request.foreground.processId != 0
				&& foreground.window == request.foreground.window
				&& foreground.processId == request.foreground.processId);
	}
	struct PptFocusState
	{
		PptSessionToken session;
		PptFocusForeground foreground;
		bool controlAvailable = false;
		bool workspaceAllowed = false;
		bool modalActive = false;
		bool targetExists = false;
		bool targetVisible = false;
		std::uint32_t targetProcessId = 0;
		std::uint64_t targetProcessStartTime = 0;
	};
	[[nodiscard]] constexpr bool CanFocusPptSession(const PptFocusRequest& request,
		const PptFocusState& state) noexcept
	{
		// 无激活控件可从原外部前台显式交接；排队后切走、旧场次及模态期间均拒绝。
		return MatchesPptSession(request.session, state.session)
			&& state.controlAvailable && state.workspaceAllowed && !state.modalActive
			&& request.session.showWindow != 0 && request.session.processId != 0
			&& state.targetExists && state.targetVisible
			&& state.targetProcessId == request.session.processId
			&& !IsPptWindowConfirmedEnded(request.session, state.targetExists,
				state.targetProcessId, state.targetProcessStartTime)
			&& MatchesPptFocusForeground(request, state.foreground);
	}
	class PptFocusHandoff
	{
		std::optional<PptFocusRequest> pending;
	public:
		void Begin(const PptFocusRequest& request) noexcept
		{
			pending = request.session.active && request.session.showWindow != 0
				? std::optional<PptFocusRequest>(request) : std::nullopt;
		}
		void Reset() noexcept { pending.reset(); }
		void RebaseAfterWindowTransition(const PptFocusForeground& before,
			const PptFocusForeground& after, bool allowForegroundFallback = false) noexcept
		{
			if (!pending) return;
			const bool unchanged = before.window == after.window && before.processId == after.processId;
			// 仅本段实际隐藏的白板前台窗口可回退；外部 A→B 不能被窗口事务重新授权。
			if (!MatchesPptFocusForeground(*pending, before) || (!unchanged && !allowForegroundFallback))
				pending.reset();
			else pending->foreground = after;
		}
		[[nodiscard]] std::optional<PptFocusRequest> Take() noexcept
		{
			auto result = pending;
			pending.reset();
			return result;
		}
	};
}
