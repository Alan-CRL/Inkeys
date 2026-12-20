module;

#include <Windows.h>
#include <d2d1.h>
#include <dxgi.h>

#include <cstdint>
#include <limits>

// 主栏呈现需求、映射提交与失败重试决策。
export module Inkeys.UI.Bar.PresentDecision;
import Inkeys.UI.UI3.FramePacing;
import Inkeys.UI.UI3.SurfaceFrame;

export namespace Inkeys::UI::Bar
{
	enum class BarPresentMappingMode : unsigned char
	{
		LocalDirty,
		FullReplacement,
	};

	[[nodiscard]] constexpr bool ShouldForceBarFullWindowReplacement(
		bool viewportMappingChanged,
		BarPresentMappingMode presentMappingMode,
		bool rootLayoutChanged = false) noexcept
	{
		return viewportMappingChanged || rootLayoutChanged
			|| presentMappingMode == BarPresentMappingMode::FullReplacement;
	}

	struct BarPresentMappingTuple
	{
		POINT source{};
		SIZE windowSize{};
		SIZE targetCapacity{};
		std::uint64_t deviceGeneration = 0;
	};

	[[nodiscard]] constexpr bool IsSameBarPresentMapping(
		const BarPresentMappingTuple& left,
		const BarPresentMappingTuple& right) noexcept
	{
		return left.source.x == right.source.x
			&& left.source.y == right.source.y
			&& left.windowSize.cx == right.windowSize.cx
			&& left.windowSize.cy == right.windowSize.cy
			&& left.targetCapacity.cx == right.targetCapacity.cx
			&& left.targetCapacity.cy == right.targetCapacity.cy
			&& left.deviceGeneration == right.deviceGeneration;
	}

	class BarPresentMappingTracker
	{
	public:
		[[nodiscard]] constexpr BarPresentMappingMode Resolve(
			const BarPresentMappingTuple& candidate) const noexcept
		{
			return hasPresentedMapping
				&& IsSameBarPresentMapping(lastPresentedMapping, candidate)
				? BarPresentMappingMode::LocalDirty
				: BarPresentMappingMode::FullReplacement;
		}

		constexpr void CommitPresented(
			const BarPresentMappingTuple& candidate) noexcept
		{
			// 只由完整呈现事务的成功路径推进，失败重试仍覆盖整窗。
			lastPresentedMapping = candidate;
			hasPresentedMapping = true;
		}

		[[nodiscard]] constexpr bool HasPresentedMapping() const noexcept
		{
			return hasPresentedMapping;
		}

		[[nodiscard]] constexpr BarPresentMappingTuple LastPresentedMapping()
			const noexcept
		{
			return lastPresentedMapping;
		}

	private:
		BarPresentMappingTuple lastPresentedMapping{};
		bool hasPresentedMapping = false;
	};

	// 判断规则与翻页共用 UI3 的一份；保留原名供主栏与测试调用。
	[[nodiscard]] constexpr bool IsBarSharedDeviceLost(HRESULT hr) noexcept
	{
		return Inkeys::UI::UI3::UiIsDeviceLost(hr);
	}

	// 出帧需求与完成结果由 UI3 表面帧管线定义；主栏保留原名。
	using BarPresentDemand = Inkeys::UI::UI3::SurfacePresentDemand;

	enum class BarPresentFailureClass : unsigned char
	{
		None,
		DeviceResources,
		GetDc,
		UpdateLayeredWindow,
		ReleaseDc,
		EndDraw,
	};

	enum class BarPresentLeaseOutcome : unsigned char
	{
		CosmeticSkipped,
		Acquired,
	};

	struct BarPresentAttemptResult
	{
		BarPresentLeaseOutcome lease = BarPresentLeaseOutcome::CosmeticSkipped;
		HRESULT getDcHr = E_FAIL;
		BOOL updateLayeredWindowResult = FALSE;
		HRESULT releaseDcHr = E_FAIL;
		HRESULT endDrawHr = E_FAIL;
		RECT presentedBounds{};

		[[nodiscard]] static constexpr BarPresentAttemptResult CosmeticLeaseSkipped() noexcept
		{
			return {};
		}

		[[nodiscard]] static constexpr BarPresentAttemptResult Acquired(
			HRESULT getDcResult,
			BOOL updateLayeredWindowResult,
			HRESULT releaseDcResult,
			HRESULT endDrawResult,
			const RECT& bounds) noexcept
		{
			return {
				BarPresentLeaseOutcome::Acquired,
				getDcResult,
				updateLayeredWindowResult,
				releaseDcResult,
				endDrawResult,
				bounds,
			};
		}

		[[nodiscard]] constexpr bool IsComplete() const noexcept
		{
			return lease == BarPresentLeaseOutcome::Acquired
				&& SUCCEEDED(getDcHr)
				&& updateLayeredWindowResult != FALSE
				&& SUCCEEDED(releaseDcHr)
				&& SUCCEEDED(endDrawHr);
		}

		[[nodiscard]] constexpr bool NeedsTargetRecreation() const noexcept
		{
			return getDcHr == D2DERR_RECREATE_TARGET
				|| releaseDcHr == D2DERR_RECREATE_TARGET
				|| endDrawHr == D2DERR_RECREATE_TARGET;
		}

		[[nodiscard]] constexpr bool HasSharedDeviceLoss() const noexcept
		{
			return IsBarSharedDeviceLost(getDcHr)
				|| IsBarSharedDeviceLost(releaseDcHr)
				|| IsBarSharedDeviceLost(endDrawHr);
		}

		[[nodiscard]] constexpr BarPresentFailureClass GetFailureClass() const noexcept
		{
			if (lease != BarPresentLeaseOutcome::Acquired)
				return BarPresentFailureClass::None;
			if (FAILED(getDcHr)) return BarPresentFailureClass::GetDc;
			if (updateLayeredWindowResult == FALSE)
				return BarPresentFailureClass::UpdateLayeredWindow;
			if (FAILED(releaseDcHr)) return BarPresentFailureClass::ReleaseDc;
			if (FAILED(endDrawHr)) return BarPresentFailureClass::EndDraw;
			return BarPresentFailureClass::None;
		}
	};

	using BarPresentCompletionKind = Inkeys::UI::UI3::SurfacePresentCompletionKind;
	using BarPresentCompletion = Inkeys::UI::UI3::SurfacePresentCompletion;

	// 需求累计、整块重试与失败退避的规则在 UI3::SurfacePresentDecision（唯一实现）。
	// 主栏只把 ULW 四步结果与失败类别换算成 UI3 的提交结果。
	class BarPresentDecision : public Inkeys::UI::UI3::SurfacePresentDecision
	{
		using Base = Inkeys::UI::UI3::SurfacePresentDecision;
	public:
		using Base::Base;

		[[nodiscard]] constexpr BarPresentFailureClass ActiveFailureClass() const noexcept
		{
			return static_cast<BarPresentFailureClass>(Base::ActiveFailureClass());
		}

		constexpr void RecordFailure(BarPresentFailureClass failureClass,
			std::uint64_t deviceGeneration,
			std::uint64_t demandGeneration,
			std::uint64_t frameSerial) noexcept
		{
			Base::RecordFailure(static_cast<std::uint8_t>(failureClass),
				deviceGeneration, demandGeneration, frameSerial);
		}

		[[nodiscard]] constexpr BarPresentCompletion CompleteAttempt(
			const BarPresentAttemptResult& result,
			std::uint64_t deviceGeneration = 0,
			std::uint64_t demandGeneration = 0,
			std::uint64_t frameSerial = 0) noexcept
		{
			Inkeys::UI::UI3::SurfacePresentOutcome outcome;
			outcome.acquired = result.lease == BarPresentLeaseOutcome::Acquired;
			outcome.complete = result.IsComplete();
			outcome.recreateTarget = result.NeedsTargetRecreation();
			outcome.failureClass = static_cast<std::uint8_t>(result.GetFailureClass());
			outcome.presentedBounds = result.presentedBounds;
			return Base::CompleteAttempt(outcome, deviceGeneration, demandGeneration, frameSerial);
		}
	};
}
