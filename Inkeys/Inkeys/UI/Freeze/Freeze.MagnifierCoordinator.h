#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Inkeys::UI::Freeze::MagnifierInternal
{
	template <typename Handle, typename IsWindow, typename ProcessId, typename IsChild>
	[[nodiscard]] std::vector<Handle> BuildFilterList(
		std::span<const Handle> candidates,
		std::uint32_t currentProcessId,
		IsWindow&& isWindow,
		ProcessId&& processId,
		IsChild&& isChild)
	{
		std::vector<Handle> result;
		result.reserve(candidates.size());
		for (const Handle handle : candidates)
		{
			if (!handle || !isWindow(handle) ||
				processId(handle) != currentProcessId || isChild(handle))
				continue;
			if (std::find(result.begin(), result.end(), handle) != result.end())
				continue;
			result.emplace_back(handle);
		}
		return result;
	}

	struct Request
	{
		std::uint64_t revision = 0;
		bool active = false;
	};

	enum class Stage : std::uint8_t
	{
		Applied,
		Hidden,
		Superseded,
		Stopped,
		InvalidTarget,
		PrepareHidden,
		Filter,
		Source,
		Invalidate,
		Redraw,
		Reveal,
		Conceal,
	};

	struct TransactionResult
	{
		Stage stage = Stage::Superseded;
		bool concealed = false;
	};

	struct CoordinatorSnapshot
	{
		Request latest{};
		std::uint64_t processedRevision = 0;
		std::uint64_t appliedRevision = 0;
		bool visible = false;
		bool stopped = false;
	};

	class Coordinator
	{
	public:
		void Reset() noexcept
		{
			std::scoped_lock lock(mutex_);
			latest_ = {};
			processedRevision_ = 0;
			appliedRevision_ = 0;
			visible_ = false;
			stopped_ = false;
		}

		void Publish(Request request) noexcept
		{
			{
				std::scoped_lock lock(mutex_);
				if (stopped_ || request.revision <= latest_.revision) return;
				latest_ = request;
			}
			condition_.notify_one();
		}

		void Stop() noexcept
		{
			{
				std::scoped_lock lock(mutex_);
				stopped_ = true;
			}
			condition_.notify_all();
		}

		[[nodiscard]] std::optional<Request> WaitNext() noexcept
		{
			std::unique_lock lock(mutex_);
			condition_.wait(lock, [this]
				{
					return stopped_ || latest_.revision > processedRevision_;
				});
			if (stopped_) return std::nullopt;
			return latest_;
		}

		[[nodiscard]] bool IsCurrentActive(Request request) const noexcept
		{
			std::scoped_lock lock(mutex_);
			return !stopped_ && latest_.revision == request.revision &&
				latest_.active && request.active;
		}

		[[nodiscard]] bool IsStopped() const noexcept
		{
			std::scoped_lock lock(mutex_);
			return stopped_;
		}

		[[nodiscard]] bool CommitApplied(Request request) noexcept
		{
			std::scoped_lock lock(mutex_);
			processedRevision_ = std::max(processedRevision_, request.revision);
			if (stopped_ || latest_.revision != request.revision ||
				!latest_.active || !request.active)
				return false;
			appliedRevision_ = request.revision;
			visible_ = true;
			return true;
		}

		void CompleteWithoutApply(Request request, bool concealed) noexcept
		{
			std::scoped_lock lock(mutex_);
			processedRevision_ = std::max(processedRevision_, request.revision);
			if (!concealed) return;
			appliedRevision_ = 0;
			visible_ = false;
		}

		[[nodiscard]] CoordinatorSnapshot Snapshot() const noexcept
		{
			std::scoped_lock lock(mutex_);
			return { latest_, processedRevision_, appliedRevision_, visible_, stopped_ };
		}

		// 多屏 9：撤下未确认时的有限等待：有更新的请求或已停止返回 true（交还调用方），超时返回 false 以便重试。
		[[nodiscard]] bool WaitNewerOrStop(std::uint64_t revision, std::chrono::milliseconds timeout) noexcept
		{
			std::unique_lock lock(mutex_);
			return condition_.wait_for(lock, timeout, [&] { return stopped_ || latest_.revision > revision; });
		}

		// 多屏 9：全部请求已处理且没有放大镜在显示；产品据此才增删、移动副屏窗口。
		[[nodiscard]] bool IdleAndConcealed() const noexcept
		{
			std::scoped_lock lock(mutex_);
			return processedRevision_ >= latest_.revision && !visible_;
		}

	private:
		mutable std::mutex mutex_;
		std::condition_variable condition_;
		Request latest_{};
		std::uint64_t processedRevision_ = 0;
		std::uint64_t appliedRevision_ = 0;
		bool visible_ = false;
		bool stopped_ = false;
	};

	template <typename Operations>
	[[nodiscard]] TransactionResult ExecutePresent(
		Coordinator& coordinator, Request request, Operations& operations) noexcept
	{
		auto obsoleteStage = [&coordinator]() noexcept
			{
				return coordinator.IsStopped() ? Stage::Stopped : Stage::Superseded;
			};
		auto cancel = [&operations](Stage stage) noexcept
			{
				return TransactionResult{ stage, operations.Conceal() };
			};
		auto requireCurrent = [&]() noexcept -> std::optional<TransactionResult>
			{
				if (coordinator.IsCurrentActive(request)) return std::nullopt;
				return cancel(obsoleteStage());
			};

		if (const auto obsolete = requireCurrent()) return *obsolete;
		if (!operations.TargetsCurrent()) return cancel(Stage::InvalidTarget);
		if (!operations.PrepareHidden()) return cancel(Stage::PrepareHidden);
		if (const auto obsolete = requireCurrent()) return *obsolete;
		if (!operations.TargetsCurrent()) return cancel(Stage::InvalidTarget);
		if (!operations.SubmitFilter()) return cancel(Stage::Filter);
		if (const auto obsolete = requireCurrent()) return *obsolete;
		if (!operations.TargetsCurrent()) return cancel(Stage::InvalidTarget);
		if (!operations.SubmitSource()) return cancel(Stage::Source);
		if (const auto obsolete = requireCurrent()) return *obsolete;
		if (!operations.Invalidate()) return cancel(Stage::Invalidate);
		if (const auto obsolete = requireCurrent()) return *obsolete;
		if (!operations.Redraw()) return cancel(Stage::Redraw);
		if (const auto obsolete = requireCurrent()) return *obsolete;
		if (!operations.TargetsCurrent()) return cancel(Stage::InvalidTarget);
		if (!operations.Reveal()) return cancel(Stage::Reveal);
		if (const auto obsolete = requireCurrent()) return *obsolete;
		if (!operations.TargetsCurrent()) return cancel(Stage::InvalidTarget);
		return { Stage::Applied, false };
	}

	// 多屏 9：每屏一组放大镜宿主作为一个整体执行同一事务（与 ExecutePresent 配合）。
	// 每一步依次作用于全部成员，任一成员失败即整步失败，由 ExecutePresent 统一撤下全部成员；
	// groupCurrent 核对组成员（显示器拓扑与各屏宿主）自事务开始后未变，变化即按 InvalidTarget 撤回。
	template <typename Member, typename GroupCurrent>
	class GroupOperations
	{
	public:
		GroupOperations(std::vector<Member> members, GroupCurrent groupCurrent)
			: members_(std::move(members)), groupCurrent_(std::move(groupCurrent))
		{
		}

		[[nodiscard]] bool TargetsCurrent() const
		{
			if (members_.empty() || !groupCurrent_()) return false;
			return std::all_of(members_.begin(), members_.end(),
				[](const Member& member) { return member.TargetsCurrent(); });
		}
		[[nodiscard]] bool PrepareHidden() { return Each([](Member& member) { return member.PrepareHidden(); }); }
		[[nodiscard]] bool SubmitFilter() { return Each([](Member& member) { return member.SubmitFilter(); }); }
		[[nodiscard]] bool SubmitSource() { return Each([](Member& member) { return member.SubmitSource(); }); }
		[[nodiscard]] bool Invalidate() { return Each([](Member& member) { return member.Invalidate(); }); }
		[[nodiscard]] bool Redraw() { return Each([](Member& member) { return member.Redraw(); }); }
		[[nodiscard]] bool Reveal() { return Each([](Member& member) { return member.Reveal(); }); }
		// 撤下不短路：某个成员失败时仍要撤下其余成员，结果为“全部已撤下”。
		[[nodiscard]] bool Conceal()
		{
			bool concealed = true;
			for (auto& member : members_) concealed = member.Conceal() && concealed;
			return concealed;
		}
		[[nodiscard]] bool CleanupComplete() const
		{
			return std::all_of(members_.begin(), members_.end(),
				[](const Member& member) { return member.CleanupComplete(); });
		}
		[[nodiscard]] const std::vector<Member>& Members() const noexcept { return members_; }

	private:
		template <typename Step>
		[[nodiscard]] bool Each(Step step)
		{
			for (auto& member : members_)
				if (!step(member)) return false;
			return true;
		}

		std::vector<Member> members_;
		GroupCurrent groupCurrent_;
	};
}
