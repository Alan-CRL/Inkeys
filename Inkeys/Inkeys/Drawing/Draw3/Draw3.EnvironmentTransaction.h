#pragma once

#include "Draw3.Bridge.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace Inkeys::Drawing::Draw3::Retarget
{
	enum class Step
	{
		Idle, CloseAdmission, SaveOldScene, StopOldInput, StartNewInput, PrepareHiddenFrame,
		WaitShown, RequestShownFrame, ConfirmFrame, WaitWindowReady, Commit, HideNewWindow,
		RestoreWindowSnapshot, RestorePresenter, StopNewInput, StartOldInput, RestoreOldFrame,
		OpenOldAdmission, Committed, RolledBack, SafeFailure
	};

	enum class Rollback { None, A, B, C };
	enum class Backend { DComp, HwndFlip, Win7Aero, Win7Basic, Ulw };
	enum class FrameResult { Pending, Presented, Occluded, Failed };
	enum class Confirmation { Pending, Confirmed, Failed, Unconfirmed };

	struct FrameIdentity
	{
		std::uint64_t transactionId = 0;
		std::uintptr_t window = 0;
		std::uint64_t generation = 0;
		bool auxiliary = false;
		std::uint64_t outputRevision = 0;
		Bridge::Workspace workspace = Bridge::Workspace::Desktop;
		std::optional<Bridge::PresentationReadyIdentity> presentation;
		std::uint64_t viewportRevision = 0, contentRevision = 0, deviceGeneration = 0;
		std::uint64_t pageRevision = 0; // 非空页的编辑也会使证据失效。

		friend bool operator==(const FrameIdentity&, const FrameIdentity&) noexcept = default;
	};

	// 环境交接的整帧必须来自已装入的页，且视口不再缺块或混入概览。
	struct FrameContent
	{
		bool pageReady = false;
		bool viewportReady = false;
		bool hasPlaceholder = false;

		// 已成功提交到后端的整窗更新，还需通过内容检查才能成为 T2/T4 的帧证据。
		constexpr FrameResult SubmittedEvidence() const noexcept
		{
			return pageReady && viewportReady && !hasPlaceholder ? FrameResult::Presented : FrameResult::Pending;
		}
	};

	struct Evidence
	{
		FrameResult frame = FrameResult::Pending;
		bool visible = false, iconic = false, flushed = false;
	};

	constexpr bool NeedsFlush(Backend backend) noexcept
	{
		switch (backend)
		{
		case Backend::DComp:
		case Backend::HwndFlip:
		case Backend::Win7Aero: return true;
		case Backend::Win7Basic:
		case Backend::Ulw: return false;
		}
		return false;
	}

	class FrameConfirmation
	{
	public:
		void Reset(Backend backend, std::uint64_t now) noexcept
		{
			*this = {};
			backend_ = backend;
			retryAt_ = now;
			clocks_[Frame].since = now;
		}

		Confirmation Observe(Evidence sample, std::uint64_t now) noexcept
		{
			if (sample.frame == FrameResult::Failed) return Confirmation::Failed;
			const bool visible = sample.visible && (backend_ == Backend::Ulw || !sample.iconic);
			// OCCLUDED 以及空提交均不能提供整帧证据；可见性必须在本轮仍然成立。
			Note(Frame, sample.frame == FrameResult::Presented);
			Note(Visibility, visible);
			Note(Flush, seen_[Frame] && visible && sample.flushed);
			if (seen_[Frame] && visible && (!NeedsFlush(backend_) || seen_[Flush]))
				return Confirmation::Confirmed;

			const Category missing = !seen_[Frame] ? Frame : !visible ? Visibility : Flush;
			auto& clock = clocks_[missing];
			if (!clock.since) clock.since = now;
			const auto deadline = *clock.since + 15000;
			if (now >= deadline) return seen_[Frame] ? Confirmation::Unconfirmed : Confirmation::Failed;
			if (now >= retryAt_ || missing != waiting_)
			{
				const auto backoff = 250U << clock.backoff;
				clock.backoff = (std::min)(clock.backoff + 1, 3U);
				retryAt_ = (std::min)(now + backoff, deadline);
			}
			waiting_ = missing;
			return Confirmation::Pending;
		}

		std::uint64_t RetryAt() const noexcept { return retryAt_; }

	private:
		enum Category : std::size_t { Frame, Visibility, Flush, Count };
		struct Clock { std::optional<std::uint64_t> since; unsigned backoff = 0; };

		void Note(Category category, bool acquired) noexcept
		{
			if (!acquired || seen_[category]) return;
			seen_[category] = true;
			clocks_[category] = {};
		}

		Backend backend_ = Backend::DComp;
		std::array<Clock, Count> clocks_{};
		std::array<bool, Count> seen_{};
		Category waiting_ = Frame;
		std::uint64_t retryAt_ = 0;
	};

	// 绘制线程独占。Current 是唯一待执行步骤；邮箱或产品回执必须带当时的事务和序号。
	class Transaction
	{
	public:
		Step Current() const noexcept { return step_; }
		std::uint64_t Id() const noexcept { return id_; }
		std::uint64_t Sequence() const noexcept { return sequence_; }
		std::uint64_t RetryAt() const noexcept { return confirmation_.RetryAt(); }
		Confirmation Result() const noexcept { return result_; }
		Rollback RollbackPoint() const noexcept { return rollback_; }
		const FrameIdentity& Identity() const noexcept { return identity_; }

		bool Begin(std::uint64_t id) noexcept
		{
			if (id == 0 || id == id_ || (step_ != Step::Idle && step_ != Step::Committed &&
				step_ != Step::RolledBack)) return false;
			id_ = id;
			identity_ = {};
			result_ = Confirmation::Pending;
			rollback_ = Rollback::None;
			windowPreparationDispatched_ = false;
			return Set(Step::CloseAdmission);
		}

		bool Complete(Step expected, bool success = true) noexcept
		{
			if (step_ != expected) return false;
			// 同步动作与输入 owner 已核对的回执共用这张表。T3/T4/T5a 另需专用回执，
			// 普通成功通知绝不能跳过窗口准备、上屏确认或最终的准入步骤。
			switch (expected)
			{
			case Step::CloseAdmission: return Set(success ? Step::SaveOldScene : Step::SafeFailure);
			case Step::SaveOldScene: return success ? Set(Step::StopOldInput) : Revert(Rollback::A, Step::OpenOldAdmission);
			case Step::StopOldInput: return Set(success ? Step::StartNewInput : Step::SafeFailure);
			case Step::StartNewInput: return success ? Set(Step::PrepareHiddenFrame) : Revert(Rollback::A, Step::StartOldInput);
			case Step::PrepareHiddenFrame: return success ? Set(Step::WaitShown) : Revert(Rollback::A, Step::RestorePresenter);
			case Step::Commit: return Set(success ? Step::Committed : Step::SafeFailure);
			case Step::HideNewWindow:
			case Step::RestoreWindowSnapshot: return Set(success ? Step::RestorePresenter : Step::SafeFailure);
			case Step::RestorePresenter: return Set(success ? Step::StopNewInput : Step::SafeFailure);
			case Step::StopNewInput: return Set(success ? Step::StartOldInput : Step::SafeFailure);
			case Step::StartOldInput: return Set(success ? Step::RestoreOldFrame : Step::SafeFailure);
			case Step::RestoreOldFrame: return Set(success ? Step::OpenOldAdmission : Step::SafeFailure);
			case Step::OpenOldAdmission: return Set(success ? Step::RolledBack : Step::SafeFailure);
			default: return false;
			}
		}

		bool PresentFailed() noexcept
		{
			switch (step_)
			{
			case Step::WaitShown:
			case Step::RequestShownFrame:
			case Step::ConfirmFrame:
				result_ = Confirmation::Failed;
				return Revert(Rollback::B, Step::HideNewWindow);
			case Step::WaitWindowReady:
			case Step::Commit:
				// 窗口准备已经开始，此时它可能已更换 owner 或隐藏旧组。
				result_ = Confirmation::Failed;
				return Revert(Rollback::C, Step::RestoreWindowSnapshot);
			default: return false;
			}
		}

		// Host 正在拆除两边输入，不把中断标成已经恢复旧准入的 RolledBack。
		bool StopHost() noexcept
		{
			if (step_ == Step::Idle || step_ == Step::Committed || step_ == Step::RolledBack ||
				step_ == Step::SafeFailure) return false;
			if (step_ == Step::StartNewInput || step_ == Step::PrepareHiddenFrame) rollback_ = Rollback::A;
			return Set(Step::SafeFailure);
		}

		bool Shown(std::uint64_t id, std::uint64_t sequence, bool success = true) noexcept
		{
			if (!Matches(Step::WaitShown, id, sequence)) return false;
			return success ? Set(Step::RequestShownFrame) : PresentFailed();
		}

		bool EstablishFrame(const FrameIdentity& identity, Backend backend, std::uint64_t now) noexcept
		{
			if (step_ != Step::RequestShownFrame || identity.transactionId != id_) return false;
			identity_ = identity;
			confirmation_.Reset(backend, now);
			return Set(Step::ConfirmFrame);
		}

		bool Observe(const FrameIdentity& identity, Evidence sample, std::uint64_t now) noexcept
		{
			if (step_ != Step::ConfirmFrame || identity != identity_) return false;
			result_ = confirmation_.Observe(sample, now);
			switch (result_)
			{
			case Confirmation::Failed: return Revert(Rollback::B, Step::HideNewWindow);
			case Confirmation::Confirmed:
			case Confirmation::Unconfirmed:
				windowPreparationDispatched_ = true;
				return Set(Step::WaitWindowReady);
			default: return true;
			}
		}

		bool WindowReady(std::uint64_t id, std::uint64_t sequence, bool success) noexcept
		{
			if (!Matches(Step::WaitWindowReady, id, sequence)) return false;
			return success ? Set(Step::Commit) : Revert(Rollback::C, Step::RestoreWindowSnapshot);
		}

		bool Invalidate(bool reprepare = false) noexcept
		{
			switch (step_)
			{
			case Step::PrepareHiddenFrame:
			case Step::WaitShown:
			case Step::RequestShownFrame:
			case Step::ConfirmFrame:
			case Step::WaitWindowReady:
			case Step::Commit: break;
			default: return false;
			}
			identity_ = {};
			result_ = Confirmation::Pending;
			// 尚未收到“已显示”时仍等产品侧。T5a 之后、真正开放准入之前也能撤销旧回执。
			if (reprepare || step_ == Step::PrepareHiddenFrame) return Set(Step::PrepareHiddenFrame);
			if (step_ == Step::WaitShown) return Set(Step::WaitShown);
			return Set(Step::RequestShownFrame);
		}

	private:
		bool Matches(Step step, std::uint64_t id, std::uint64_t sequence) const noexcept
		{
			return step_ == step && id_ == id && sequence_ == sequence;
		}
		bool Set(Step next) noexcept { step_ = next; ++sequence_; return true; }
		bool Revert(Rollback point, Step next) noexcept
		{
			// 窗口准备（T5a）一旦派发，产品侧可能已改挂 owner 或隐藏旧组。此后即使回执作废、阶段退回 T3/T4
			// 或重新准备，任何回滚都先交还 T0 快照（回滚 C），不能只隐藏新窗口。
			if (windowPreparationDispatched_ && point != Rollback::C)
			{
				point = Rollback::C;
				next = Step::RestoreWindowSnapshot;
			}
			rollback_ = point;
			return Set(next);
		}

		Step step_ = Step::Idle;
		std::uint64_t id_ = 0, sequence_ = 0;
		Rollback rollback_ = Rollback::None;
		bool windowPreparationDispatched_ = false;
		FrameIdentity identity_;
		FrameConfirmation confirmation_;
		Confirmation result_ = Confirmation::Pending;
	};
}
