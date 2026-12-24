#include <Windows.h>
#include "../support/Record.h"
#include <d2d1.h>
#include <dxgi.h>

#include <array>
#include <cstdint>
#include <iostream>
#include <string_view>

import Inkeys.UI.Bar.PresentDecision;
import Inkeys.UI.UI3.DirtyRegion;
import Inkeys.UI.UI3.SurfaceFrame;
import Inkeys.UI.UI3.VisualDirty;

namespace
{
	using Inkeys::UI::Bar::BarPresentAttemptResult;
	using Inkeys::UI::Bar::BarPresentCompletionKind;
	using Inkeys::UI::Bar::BarPresentDecision;
	using Inkeys::UI::Bar::BarPresentDemand;
	using Inkeys::UI::Bar::BarPresentFailureClass;
	using Inkeys::UI::Bar::BarPresentMappingMode;
	using Inkeys::UI::Bar::BarPresentMappingTracker;
	using Inkeys::UI::Bar::BarPresentMappingTuple;
	using Inkeys::UI::Bar::IsBarSharedDeviceLost;
	using Inkeys::UI::Bar::ShouldForceBarFullWindowReplacement;

	int failureCount = 0;

	void Check(bool condition, std::string_view name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		if (condition) return;
		++failureCount;
		std::cerr << "FAIL " << name << '\n';
	}

	[[nodiscard]] constexpr bool SameRect(const RECT& left, const RECT& right) noexcept
	{
		return left.left == right.left && left.top == right.top
			&& left.right == right.right && left.bottom == right.bottom;
	}

	void TestDemandAccumulationAndPriority()
	{
		BarPresentDecision decision;
		Check(!decision.ShouldPresent(), "present starts idle");

		decision.AddDemand({ false, true, false });
		Check(decision.ShouldPresent(), "lighting requests a present");
		Check(!decision.NeedsInteractivePass(), "lighting-only frame is cosmetic");

		decision.AddDemand({ true, false, true });
		Check(decision.HasPendingVisual(), "visual demand accumulates");
		Check(decision.HasPendingRenderOnce(), "render-once demand accumulates");
		Check(decision.NeedsInteractivePass(),
			"visual or render-once demand is interactive");
	}

	void TestCosmeticLeaseSkipRetainsPendingAndBounds()
	{
		constexpr RECT initialBounds{ 1, 2, 30, 40 };
		BarPresentDecision decision(initialBounds);
		decision.AddDemand({ false, true, false });

		const auto completion = decision.CompleteAttempt(
			BarPresentAttemptResult::CosmeticLeaseSkipped());
		Check(completion.kind == BarPresentCompletionKind::Deferred,
			"cosmetic lease skip is deferred");
		Check(decision.HasPendingLighting(),
			"cosmetic lease skip retains final lighting");
		Check(!decision.NeedsFullDirty(),
			"cosmetic lease skip does not invent dirty recovery");
		Check(SameRect(decision.LastPresentedBounds(), initialBounds),
			"cosmetic lease skip retains last-presented bounds");
	}

	void TestEveryPresentStageMustSucceed()
	{
		constexpr RECT initialBounds{ 1, 2, 30, 40 };
		constexpr RECT candidateBounds{ 5, 6, 70, 80 };
		struct FailureCase
		{
			BarPresentAttemptResult result;
			BarPresentFailureClass failureClass;
			std::string_view name;
		};
		constexpr std::array failures{
			FailureCase{ BarPresentAttemptResult::Acquired(
				E_FAIL, TRUE, S_OK, S_OK, candidateBounds),
				BarPresentFailureClass::GetDc, "GetDC failure" },
			FailureCase{ BarPresentAttemptResult::Acquired(
				S_OK, FALSE, S_OK, S_OK, candidateBounds),
				BarPresentFailureClass::UpdateLayeredWindow, "ULW failure" },
			FailureCase{ BarPresentAttemptResult::Acquired(
				S_OK, TRUE, E_FAIL, S_OK, candidateBounds),
				BarPresentFailureClass::ReleaseDc, "ReleaseDC failure" },
			FailureCase{ BarPresentAttemptResult::Acquired(
				S_OK, TRUE, S_OK, E_FAIL, candidateBounds),
				BarPresentFailureClass::EndDraw, "EndDraw failure" },
		};
		constexpr auto success = BarPresentAttemptResult::Acquired(
			S_OK, TRUE, S_OK, S_OK, candidateBounds);

		for (const auto& failureCase : failures)
		{
			BarPresentDecision decision(initialBounds);
			decision.AddDemand({ true, true, true });
			const auto failure = decision.CompleteAttempt(
				failureCase.result, 7, 11, 20);
			Check(failure.kind == BarPresentCompletionKind::Retry
				&& decision.ActiveFailureClass() == failureCase.failureClass
				&& decision.HasPendingVisual()
				&& decision.HasPendingLighting()
				&& decision.HasPendingRenderOnce()
				&& decision.NeedsFullDirty()
				&& SameRect(decision.LastPresentedBounds(), initialBounds),
				failureCase.name);

			Check(decision.CompleteAttempt(success).IsCommitted(),
				"complete present commits");
			Check(!decision.HasFailureBackoff(),
				"complete present clears failure backoff");
			Check(!decision.ShouldPresent(),
				"complete present clears pending demands");
			Check(!decision.NeedsFullDirty(),
				"complete present clears full-dirty retry");
			Check(SameRect(decision.LastPresentedBounds(), candidateBounds),
				"complete present advances last-presented bounds");
		}
	}

	void TestRecreateTargetRequestsResourceReset()
	{
		constexpr RECT initialBounds{ 1, 2, 30, 40 };
		constexpr RECT candidateBounds{ 5, 6, 70, 80 };
		constexpr std::array recreateFailures{
			BarPresentAttemptResult::Acquired(
				D2DERR_RECREATE_TARGET, TRUE, S_OK, S_OK, candidateBounds),
			BarPresentAttemptResult::Acquired(
				S_OK, TRUE, D2DERR_RECREATE_TARGET, S_OK, candidateBounds),
			BarPresentAttemptResult::Acquired(
				S_OK, TRUE, S_OK, D2DERR_RECREATE_TARGET, candidateBounds),
		};

		for (const auto& failure : recreateFailures)
		{
			BarPresentDecision decision(initialBounds);
			decision.AddDemand({ true, false, false });
			const auto completion = decision.CompleteAttempt(failure);
			Check(completion.NeedsTargetRecreation()
				&& decision.HasPendingVisual()
				&& decision.NeedsFullDirty()
				&& SameRect(decision.LastPresentedBounds(), initialBounds),
				"D2DERR_RECREATE_TARGET retains transaction and bounds");
		}
	}

	void TestSharedDeviceLossClassification()
	{
		constexpr RECT bounds{ 5, 6, 70, 80 };
		constexpr std::array<HRESULT, 3> sharedFailures{
			DXGI_ERROR_DEVICE_REMOVED,
			DXGI_ERROR_DEVICE_RESET,
			DXGI_ERROR_DRIVER_INTERNAL_ERROR,
		};
		for (const HRESULT failure : sharedFailures)
		{
			Check(IsBarSharedDeviceLost(failure),
				"DXGI shared-device failure is recognized");
			Check(BarPresentAttemptResult::Acquired(
				failure, TRUE, S_OK, S_OK, bounds).HasSharedDeviceLoss(),
				"GetDC shared-device failure is propagated");
			Check(BarPresentAttemptResult::Acquired(
				S_OK, TRUE, failure, S_OK, bounds).HasSharedDeviceLoss(),
				"ReleaseDC shared-device failure is propagated");
			Check(BarPresentAttemptResult::Acquired(
				S_OK, TRUE, S_OK, failure, bounds).HasSharedDeviceLoss(),
				"EndDraw shared-device failure is propagated");
		}
		Check(!IsBarSharedDeviceLost(D2DERR_RECREATE_TARGET),
			"local target recreation stays per-window");
		Check(!BarPresentAttemptResult::Acquired(
			E_FAIL, TRUE, S_OK, S_OK, bounds).HasSharedDeviceLoss(),
			"ordinary present failure stays local retry");
	}

	void TestBoundsAdvanceOnlyOnSuccess()
	{
		constexpr RECT initialBounds{ 1, 2, 30, 40 };
		constexpr RECT failedBounds{ 5, 6, 70, 80 };
		constexpr RECT committedBounds{ 9, 10, 90, 100 };
		BarPresentDecision decision(initialBounds);
		decision.AddDemand({ true, false, false });

		(void)decision.CompleteAttempt(BarPresentAttemptResult::Acquired(
			S_OK, FALSE, S_OK, S_OK, failedBounds));
		Check(SameRect(decision.LastPresentedBounds(), initialBounds),
			"failed present cannot advance bounds");

		const auto completion = decision.CompleteAttempt(
			BarPresentAttemptResult::Acquired(
				S_OK, TRUE, S_OK, S_OK, committedBounds));
		Check(completion.IsCommitted()
			&& SameRect(decision.LastPresentedBounds(), committedBounds),
			"successful present advances bounds exactly once");
	}

	void TestResourceResetForcesFullDirtyWithoutLosingDemand()
	{
		BarPresentDecision decision;
		decision.AddDemand({ true, false, false });
		decision.RequireFullDirtyRetry();
		Check(decision.NeedsFullDirty(), "resource reset forces full dirty");
		Check(decision.HasPendingVisual(), "resource reset retains visual demand");
	}

	void TestRepeatedFailureUsesBoundedBackoff()
	{
		constexpr RECT candidateBounds{ 5, 6, 70, 80 };
		constexpr auto failure = BarPresentAttemptResult::Acquired(
			E_FAIL, TRUE, S_OK, S_OK, candidateBounds);
		constexpr std::array<std::uint64_t, 8> expectedDelays{
			1, 2, 4, 8, 16, 32, 60, 60 };
		BarPresentDecision decision;
		decision.AddDemand({ true, false, false });

		std::uint64_t frameSerial = 100;
		for (std::size_t index = 0; index < expectedDelays.size(); ++index)
		{
			const auto completion = decision.CompleteAttempt(
				failure, 42, 9, frameSerial);
			const std::uint64_t expectedDelay = expectedDelays[index];
			const unsigned int expectedCount = static_cast<unsigned int>(
				index < 7 ? index + 1 : 7);
			Check(completion.kind == BarPresentCompletionKind::Retry,
				"repeated failure remains retryable");
			Check(decision.ConsecutiveFailureCount() == expectedCount,
				"repeated failure count saturates");
			Check(decision.RetryDelayFrames() == expectedDelay,
				"repeated failure applies bounded backoff");
			Check(!decision.CanAttemptPresent(frameSerial),
				"failure defers the current frame");
			if (expectedDelay > 1)
				Check(!decision.CanAttemptPresent(
					frameSerial + expectedDelay - 1),
					"backoff blocks early retry");
			frameSerial += expectedDelay;
			Check(decision.CanAttemptPresent(frameSerial),
				"backoff allows bounded retry");
		}
	}

	void TestFailureRecoveryTriggers()
	{
		constexpr RECT candidateBounds{ 5, 6, 70, 80 };
		constexpr auto getDcFailure = BarPresentAttemptResult::Acquired(
			E_FAIL, TRUE, S_OK, S_OK, candidateBounds);
		constexpr auto releaseDcFailure = BarPresentAttemptResult::Acquired(
			S_OK, TRUE, E_FAIL, S_OK, candidateBounds);
		constexpr auto success = BarPresentAttemptResult::Acquired(
			S_OK, TRUE, S_OK, S_OK, candidateBounds);
		BarPresentDecision decision;
		decision.AddDemand({ true, false, false });

		(void)decision.CompleteAttempt(getDcFailure, 5, 10, 1);
		decision.ObserveDemandGeneration(10);
		Check(decision.HasFailureBackoff(),
			"same demand generation keeps backoff");
		decision.ObserveDemandGeneration(11);
		Check(!decision.HasFailureBackoff()
			&& decision.CanAttemptPresent(1)
			&& decision.HasPendingVisual(),
			"new demand resets backoff without losing pending state");

		(void)decision.CompleteAttempt(getDcFailure, 5, 11, 2);
		decision.ObserveDeviceGeneration(5);
		Check(decision.HasFailureBackoff(),
			"same device generation keeps backoff");
		decision.ObserveDeviceGeneration(6);
		Check(!decision.HasFailureBackoff(),
			"new device generation resets backoff");

		decision.RecordFailure(
			BarPresentFailureClass::DeviceResources, 6, 11, 3);
		decision.RecordFailure(
			BarPresentFailureClass::ReleaseDc, 6, 11, 4);
		Check(decision.ActiveFailureClass() == BarPresentFailureClass::ReleaseDc
			&& decision.ConsecutiveFailureCount() == 1,
			"failure class change starts a new series");

		Check(decision.CompleteAttempt(success, 6, 11, 5).IsCommitted()
			&& !decision.HasFailureBackoff()
			&& !decision.ShouldPresent(),
			"successful present clears retry and demand");
	}

	void TestPresentMappingUsesSuccessfulTuple()
	{
		constexpr BarPresentMappingTuple baseline{
			POINT{ 10, 20 }, SIZE{ 300, 80 }, SIZE{ 512, 256 }, 7 };
		BarPresentMappingTracker tracker;
		Check(tracker.Resolve(baseline)
			== BarPresentMappingMode::FullReplacement,
			"first mapping replaces the full window");

		tracker.CommitPresented(baseline);
		Check(tracker.Resolve(baseline) == BarPresentMappingMode::LocalDirty,
			"stable successful mapping allows local dirty");
		Check(!ShouldForceBarFullWindowReplacement(
				false, BarPresentMappingMode::LocalDirty)
			&& ShouldForceBarFullWindowReplacement(
				true, BarPresentMappingMode::LocalDirty)
			&& ShouldForceBarFullWindowReplacement(
				false, BarPresentMappingMode::FullReplacement),
			"viewport and present mapping share one full replacement decision");

		constexpr std::array changedMappings{
			BarPresentMappingTuple{
				POINT{ 11, 20 }, SIZE{ 300, 80 }, SIZE{ 512, 256 }, 7 },
			BarPresentMappingTuple{
				POINT{ 10, 20 }, SIZE{ 301, 80 }, SIZE{ 512, 256 }, 7 },
			BarPresentMappingTuple{
				POINT{ 10, 20 }, SIZE{ 300, 80 }, SIZE{ 513, 256 }, 7 },
			BarPresentMappingTuple{
				POINT{ 10, 20 }, SIZE{ 300, 80 }, SIZE{ 512, 256 }, 8 },
		};
		for (const auto& changed : changedMappings)
			Check(tracker.Resolve(changed)
				== BarPresentMappingMode::FullReplacement,
				"each mapping tuple field requires full replacement");

		const auto failedCandidate = changedMappings.front();
		Check(tracker.Resolve(failedCandidate)
			== BarPresentMappingMode::FullReplacement
			&& tracker.Resolve(failedCandidate)
				== BarPresentMappingMode::FullReplacement,
			"failed candidate remains full replacement on retry");
		Check(tracker.Resolve(baseline) == BarPresentMappingMode::LocalDirty,
			"failed candidate does not advance the successful tuple");
		tracker.CommitPresented(failedCandidate);
		Check(tracker.Resolve(failedCandidate)
			== BarPresentMappingMode::LocalDirty,
			"successful retry commits the candidate mapping");
	}

	// UI3 表面帧管线：出帧需求分类、损伤解析与同步受理事务（原主栏 PrepareLightingAndDemand 与呈现段，任务 12-06 A）。
	void TestSurfaceDemandClassification()
	{
		using namespace Inkeys::UI::UI3;
		struct Fixture
		{
			RECT window{ 0, 0, 100, 40 };
			DirtyRegionTracker tracker;
			BarPresentDecision decision;
			SurfaceFramePipeline pipeline{ tracker, decision };
			Fixture()
			{
				// 首帧之后跟踪器才区分局部与整块。
				tracker.BeginFrame(window);
				tracker.CommitPresented();
				tracker.BeginFrame(window);
			}
			// 一帧完整事务：开帧 → 解析 → 返回计划。
			SurfacePresentResolution Plan(VisualDirtyRegistry* registry = nullptr, const VisualAttempt* attempt = nullptr)
			{
				pipeline.BeginDamage(window, registry, attempt, false, false);
				SurfacePresentInputs in;
				in.business = pipeline.ResolveBusiness();
				in.viewport = window;
				in.registryHasDamage = attempt && attempt->HasDamage();
				return pipeline.ResolvePresent(in);
			}
			void Presented()
			{
				SurfacePresentOutcome done;
				done.acquired = done.complete = true;
				done.presentedBounds = window;
				(void)decision.SurfacePresentDecision::CompleteAttempt(done);
			}
		};
		const auto keyMarked = [](const DirtyRegionTracker& tracker, DirtyVisualKey wanted)
		{
			bool found = false;
			tracker.VisitChangedKeys([&](DirtyVisualKey key, const RECT&, const RECT&) { found = found || key == wanted; });
			return found;
		};
		{
			Fixture f;
			f.tracker.MarkChanged(7);
			const auto r = f.pipeline.Classify({ true });
			Check(!f.pipeline.FullPending() && r.hasActiveRendering && f.decision.HasPendingVisual(),
				"surface: registered advance stays partial and requests a frame");
		}
		{
			Fixture f;
			(void)f.pipeline.Classify({ true });
			Check(f.pipeline.FullPending() && f.pipeline.FullSource() == SurfaceFullSourceAdvance,
				"surface: unregistered advance falls back to full with the advance source");
		}
		{
			Fixture f;
			SurfaceDemandInputs in;
			in.advanced = true;
			in.progressOnly = true;
			(void)f.pipeline.Classify(in);
			Check(!f.pipeline.FullPending() && f.pipeline.KeepAlive(),
				"surface: progress without pixel change only keeps alive");
			const auto plan = f.Plan();
			Check(plan.keepAliveEligible && !plan.fallback && DirtyRegionTracker::IsEmpty(plan.present) && !plan.keepAlivePixel,
				"surface: keep-alive frame does not fall back to the whole surface and needs no pixel without the capability");
			BarPresentDecision ulwDecision;
			DirtyRegionTracker ulwTracker;
			ulwTracker.BeginFrame(f.window); ulwTracker.CommitPresented();
			SurfaceFramePipeline ulw{ ulwTracker, ulwDecision, SurfacePresenterCaps{ true } };
			(void)ulw.Classify(in);
			ulw.BeginDamage(f.window, nullptr, nullptr, false, false);
			SurfacePresentInputs pin;
			pin.business = ulw.ResolveBusiness();
			pin.viewport = f.window;
			Check(ulw.ResolvePresent(pin).keepAlivePixel, "surface: a keep-alive capable presenter is asked for the keep-alive pixel");
		}
		{
			Fixture f;
			f.tracker.MarkChanged(7);
			SurfaceDemandInputs in;
			in.renderOnce = true;
			(void)f.pipeline.Classify(in);
			Check(f.pipeline.FullPending() && f.pipeline.FullSource() == SurfaceFullSourceRenderOnce
				&& f.decision.HasPendingRenderOnce(), "surface: render-once is always full");
		}
		{
			Fixture f;
			f.tracker.MarkChanged(9);
			SurfaceDemandInputs in;
			in.lighting = true;
			(void)f.pipeline.Classify(in);
			Check(!f.pipeline.FullPending() && f.decision.HasPendingLighting() && !f.decision.HasPendingVisual(),
				"surface: registered light change is a lighting-only demand");
		}
		{
			// 静止：第一次只补一个末帧（调试绿框），提交后不再出帧。
			Fixture f;
			const auto first = f.pipeline.Classify({});
			Check(!first.hasActiveRendering && first.finalIdleFramePending && first.debugRendering
				&& f.decision.HasPendingVisual() && !f.pipeline.FullPending(), "surface: idle schedules one final frame");
			const auto plan = f.Plan();
			bool final = false;
			Check(f.pipeline.Accept(plan.revision, {}, &final) && final, "surface: accepting the final frame reports it");
			f.Presented();
			const auto second = f.pipeline.Classify({});
			Check(!second.finalIdleFramePending && !f.decision.ShouldPresent(), "surface: committed final frame stays asleep");
		}
		{
			Fixture f;
			f.pipeline.ObserveFont(true, true);
			Check(f.pipeline.FullPending() && f.decision.NeedsFullDirty() && !f.pipeline.FontRegistryOnly(),
				"surface: uncovered font correction is full");
			Fixture g;
			g.pipeline.ObserveFont(true, false);
			Check(!g.pipeline.FullPending() && g.decision.HasPendingVisual() && g.pipeline.FontRegistryOnly(),
				"surface: registry-covered font correction only wakes");
		}
		{
			// 失败保留：下一次整块；本次计划的受理清除未分类整块与来源位。
			Fixture f;
			f.tracker.MarkChanged(7);
			(void)f.pipeline.Classify({ true });
			const auto failed = f.Plan();
			f.pipeline.Reject(failed.revision);
			Check(!f.pipeline.Accept(failed.revision, {}), "surface: a rejected plan cannot be accepted later");
			f.pipeline.BeginDamage(f.window, nullptr, nullptr, false, false);
			(void)f.pipeline.ResolveBusiness();
			Check(f.tracker.ResolvedFullDamage(), "surface: retained attempt redraws the whole surface");
			f.pipeline.RequireFull(SurfaceFullSourceSustain);
			const auto plan = f.Plan();
			Check(f.pipeline.Accept(plan.revision, {}) && !f.pipeline.FullPending() && !f.pipeline.FullSource(),
				"surface: accepted frame clears the full request and its source");
			Check(!f.pipeline.Accept(plan.revision, {}), "surface: a duplicate acceptance does not commit twice");
		}
		{
			// 单一在途计划：计划 A 后开新一帧 B，A 的迟到受理不得提交跟踪器（B 的已标记键必须仍在），并按失败保留。
			Fixture f;
			f.tracker.MarkChanged(7);
			(void)f.pipeline.Classify({ true });
			const auto a = f.Plan();
			f.pipeline.BeginDamage(f.window, nullptr, nullptr, false, false);
			// §7.1 顺序：先报告提交成功（清掉出帧需求），过期受理仍须重新要求整块出帧。
			f.Presented();
			const bool stale = !f.pipeline.Accept(a.revision, {});
			Check(stale && keyMarked(f.tracker, 7), "surface: a plan superseded by a new frame cannot commit the tracker");
			Check(f.decision.ShouldPresent() && f.decision.NeedsFullDirty(), "surface: a stale acceptance schedules a full redraw");
			(void)f.pipeline.ResolveBusiness();
			Check(f.tracker.ResolvedFullDamage(), "surface: a stale acceptance is retained as a full redraw");
		}
		{
			// 过期修订的拒收不得作废当前计划。
			Fixture f;
			f.tracker.MarkChanged(7);
			(void)f.pipeline.Classify({ true });
			const auto a = f.Plan();
			const auto b = f.Plan();
			f.pipeline.Reject(a.revision);
			Check(f.pipeline.Accept(b.revision, {}), "surface: a stale rejection leaves the current plan acceptable");
		}
		{
			// 登记表候选与计划绑定：开帧后再准备出的候选不会被这次受理确认。
			Fixture f;
			double value = 0.0;
			VisualDirtyRegistry registry;
			const auto group = registry.AddGroup([](VisualGroupSample& sample) { sample.visible = true; });
			(void)registry.Add(group, [&value](VisualSample& sample)
			{
				sample.visible = true;
				sample.bounds = RECT{ 10, 10, 20, 20 };
				sample.state.Real(value);
			});
			const auto a = registry.Prepare();
			(void)f.pipeline.Classify({ true });
			const auto plan = f.Plan(&registry, &a);
			value = 0.5;
			const auto b = registry.Prepare();
			Check(f.pipeline.Accept(plan.revision, {}) && registry.CommittedSerial() == a.serial && b.serial != a.serial,
				"surface: acceptance commits the registry candidate recorded at BeginDamage");
		}
		{
			// 计划之后的整块请求：不改本次计划的跟踪器提交（不立即整块）；受理后保留整块，且出帧要求持续到它被提交。
			Fixture f;
			f.tracker.MarkChanged(7);
			(void)f.pipeline.Classify({ true });
			const auto a = f.Plan();
			f.pipeline.RequireFull(SurfaceFullSourceRenderOnce);
			// 计划未受理时不立即让跟踪器整块（整块待定时任何键都需观察）。
			const bool deferred = !f.tracker.ShouldObserve(12345);
			Check(f.pipeline.Accept(a.revision, {}) && f.pipeline.FullPending() && f.pipeline.FullSource() == SurfaceFullSourceRenderOnce
				&& deferred, "surface: a full request made after planning survives the acceptance");
			f.Presented();
			(void)f.pipeline.Classify({});
			Check(f.decision.ShouldPresent(), "surface: a surviving full request still schedules a frame after completion");
			f.pipeline.BeginDamage(f.window, nullptr, nullptr, false, false);
			(void)f.pipeline.ResolveBusiness();
			Check(f.tracker.ResolvedFullDamage(), "surface: the surviving full request applies at the next frame");
		}
		{
			// 静止后只有一个无登记的结构变化：必须出帧。
			Fixture f;
			const auto idle = f.Plan();
			(void)f.pipeline.Classify({});
			(void)f.pipeline.Accept(idle.revision, {});
			f.Presented();
			f.pipeline.RequireFull();
			(void)f.pipeline.Classify({});
			Check(f.decision.ShouldPresent() && f.pipeline.FullPending(), "surface: a structural change alone schedules a frame");
		}
		{
			// 整块请求的两个开关：默认立即让跟踪器整块；开帧整块的请求在开帧前不改变需求分类看到的待定损伤。
			Fixture f;
			f.pipeline.RequireFull(0, { true, false });
			Check(!f.tracker.HasPendingDamage() && f.decision.HasPendingVisual(), "surface: a deferred full request waits for the frame");
			Fixture g;
			g.pipeline.RequireFull(0, { false, true });
			Check(g.tracker.HasPendingDamage() && !g.decision.HasPendingVisual(), "surface: an immediate full request without a frame");
		}
		{
			// 调试开关：已进入休眠后切换（含只切 FPS 子项）要重新武装末帧并刷新覆盖层；从休眠恢复时报告 resumingFromIdle。
			Fixture f;
			SurfaceDemandInputs on;
			on.debugEnabled = true;
			const auto enabled = f.pipeline.Classify(on);
			Check(enabled.debugToggled && f.pipeline.debug.refreshPending && f.pipeline.debug.observedEnabled,
				"surface: enabling debug refreshes the overlay");
			(void)f.pipeline.Accept(f.Plan().revision, { true });
			f.Presented();
			SurfaceDemandInputs fps = on;
			fps.debugFrameRateEnabled = true;
			const auto toggled = f.pipeline.Classify(fps);
			Check(toggled.debugToggled && toggled.finalIdleFramePending && f.pipeline.debug.refreshPending,
				"surface: toggling only the frame-rate overlay rearms the final frame and refreshes");
			(void)f.pipeline.Accept(f.Plan().revision, { true });
			f.Presented();
			SurfaceDemandInputs resume = fps;
			resume.advanced = true;
			f.tracker.MarkChanged(7);
			const auto resumed = f.pipeline.Classify(resume);
			Check(resumed.resumingFromIdle && !resumed.debugToggled, "surface: activity after the final frame reports resuming from idle");
		}
		{
			// 调试末帧只重涂旧框；开关刷新帧整窗提交；受理记下框、文字与窗口范围。
			Fixture f;
			f.pipeline.debug.observedEnabled = true;
			f.pipeline.debug.lastPresentedFrameBounds = RECT{ 10, 10, 30, 20 };
			(void)f.pipeline.Classify({ false, false, false, false, false, true });
			f.pipeline.BeginDamage(f.window, nullptr, nullptr, false, false);
			SurfacePresentInputs in;
			in.business = f.pipeline.ResolveBusiness();
			in.viewport = f.window;
			in.debugEnabled = true;
			const auto plan = f.pipeline.ResolvePresent(in);
			Check(plan.debugFinalIdleFrame && plan.debugRecolorOnly && !plan.fallback && DirtyRegionTracker::IsEmpty(plan.present),
				"surface: the final debug frame only recolors the old frame");
			const auto overlay = f.pipeline.ResolveDebugPresent({ plan.present, plan.business, f.window, {}, false, false, true, true });
			Check(!DirtyRegionTracker::IsEmpty(overlay.present) && overlay.present.left <= 10 && overlay.present.right >= 30,
				"surface: the recolored old frame is presented");
			f.pipeline.debug.refreshPending = true;
			const auto refresh = f.pipeline.ResolveDebugPresent({ {}, {}, f.window, {}, false, false, true, false });
			Check(refresh.present.left == 0 && refresh.present.top == 0 && refresh.present.right == 100 && refresh.present.bottom == 40,
				"surface: a debug refresh frame presents the whole surface");
			const RECT text{ 1, 2, 3, 4 }, frame{ 5, 6, 7, 8 };
			Check(f.pipeline.Accept(plan.revision, { true, text, frame, f.window }), "surface: the debug frame is accepted");
			Check(f.pipeline.debug.lastPresentedTextBounds.right == 3 && f.pipeline.debug.lastPresentedFrameBounds.right == 7
				&& f.pipeline.debug.lastPresentedWindowBounds.right == 100 && !f.pipeline.debug.refreshPending,
				"surface: overlay commit records text, frame and window bounds");
		}
		{
			// 不提供保活像素的呈现：保活帧的业务刷新范围为空，并入调试覆盖层（调试关闭）后仍为空，不兜底整块。
			Fixture f;
			const auto overlay = f.pipeline.ResolveDebugPresent({ {}, {}, f.window, {}, false, false, false, false });
			Check(DirtyRegionTracker::IsEmpty(overlay.present) && DirtyRegionTracker::IsEmpty(overlay.business),
				"surface: an empty keep-alive frame stays empty without a keep-alive pixel");
		}
		{
			// 有保活能力的呈现在调试末帧只重涂旧框，不补保活像素。
			RECT window{ 0, 0, 100, 40 };
			DirtyRegionTracker tracker;
			tracker.BeginFrame(window); tracker.CommitPresented();
			BarPresentDecision decision;
			SurfaceFramePipeline ulw{ tracker, decision, SurfacePresenterCaps{ true } };
			ulw.debug.observedEnabled = true;
			ulw.debug.lastPresentedFrameBounds = RECT{ 10, 10, 30, 20 };
			(void)ulw.Classify({ false, false, false, false, false, true });
			ulw.BeginDamage(window, nullptr, nullptr, false, false);
			SurfacePresentInputs in;
			in.business = ulw.ResolveBusiness();
			in.viewport = window;
			in.debugEnabled = true;
			const auto plan = ulw.ResolvePresent(in);
			Check(plan.debugRecolorOnly && !plan.keepAlivePixel, "surface: the final debug frame recolors without a keep-alive pixel");
		}
		{
			// 调试框归呈现（Draw3 图层块）：开关切换不产生刷新或整窗计划、不出框、不记覆盖层；末帧锁存照常。
			RECT window{ 0, 0, 100, 40 };
			DirtyRegionTracker tracker;
			tracker.BeginFrame(window); tracker.CommitPresented();
			BarPresentDecision decision;
			SurfaceDebugOverlay initial;
			initial.observedEnabled = true;
			SurfacePresenterCaps caps;
			caps.ownsDebugOverlay = true;
			SurfaceFramePipeline layer{ tracker, decision, caps, initial };
			struct Frame { SurfaceDemandResult demand; SurfacePresentResolution plan; SurfaceDebugPresent overlay; };
			const auto present = [&](SurfaceDemandInputs in, bool* final)
			{
				const auto demand = layer.Classify(in);
				layer.BeginDamage(window, nullptr, nullptr, false, false);
				SurfacePresentInputs pin;
				pin.business = layer.ResolveBusiness();
				pin.viewport = window;
				pin.debugEnabled = in.debugEnabled;
				const auto plan = layer.ResolvePresent(pin);
				const auto overlay = layer.ResolveDebugPresent({ plan.present, plan.business, window, {}, false, false,
					in.debugEnabled, plan.debugFinalIdleFrame });
				SurfacePresentOutcome done;
				done.acquired = done.complete = true;
				done.presentedBounds = window;
				(void)decision.SurfacePresentDecision::CompleteAttempt(done);
				(void)layer.Accept(plan.revision, { in.debugEnabled, RECT{ 1, 2, 3, 4 }, overlay.frameBounds, window }, final);
				return Frame{ demand, plan, overlay };
			};
			SurfaceDemandInputs on;
			on.debugEnabled = on.debugFrameRateEnabled = true;
			bool final = false;
			const auto [first, firstPlan, firstOverlay] = present(on, &final);
			Check(!first.debugToggled && !layer.debug.refreshPending && first.finalIdleFramePending
				&& !firstPlan.debugRecolorOnly && DirtyRegionTracker::IsEmpty(firstOverlay.present)
				&& DirtyRegionTracker::IsEmpty(firstOverlay.frameBounds) && final,
				"surface: a presenter owning the debug overlay gets no overlay plan and still commits the final frame");
			Check(DirtyRegionTracker::IsEmpty(layer.debug.lastPresentedTextBounds)
				&& DirtyRegionTracker::IsEmpty(layer.debug.lastPresentedFrameBounds)
				&& DirtyRegionTracker::IsEmpty(layer.debug.lastPresentedWindowBounds),
				"surface: a presenter owning the debug overlay records no overlay bounds");
			const auto toggled = layer.Classify({});
			Check(!toggled.debugToggled && !toggled.finalIdleFramePending && !layer.debug.refreshPending
				&& !decision.ShouldPresent(), "surface: toggling debug does not wake a presenter owning the overlay");
			tracker.MarkChanged(7);
			SurfaceDemandInputs active = on;
			active.advanced = true;
			const auto [busy, busyPlan, busyOverlay] = present(active, &final);
			Check(!busy.debugToggled && !busyPlan.fallback && !final
				&& busyOverlay.present.right - busyOverlay.present.left < 100,
				"surface: an active frame of a presenter owning the overlay stays partial with debug on");
			const auto [idle, idlePlan, idleOverlay] = present(on, &final);
			Check(idle.finalIdleFramePending && final && DirtyRegionTracker::IsEmpty(idleOverlay.present),
				"surface: the final frame latch rearms after activity for a presenter owning the overlay");
		}
		{
			// 开帧之后、生成修订之前的整块请求也不属于本次计划：受理保留它，本次只按局部提交跟踪器。
			Fixture f;
			f.tracker.MarkChanged(7);
			(void)f.pipeline.Classify({ true });
			f.pipeline.BeginDamage(f.window, nullptr, nullptr, false, false);
			SurfacePresentInputs in;
			in.business = f.pipeline.ResolveBusiness();
			in.viewport = f.window;
			f.pipeline.RequireFull();
			const bool deferred = !f.tracker.ShouldObserve(12345);
			const auto plan = f.pipeline.ResolvePresent(in);
			f.Presented();
			Check(deferred && !plan.fallback && !f.tracker.ResolvedFullDamage()
				&& f.pipeline.Accept(plan.revision, {}) && f.pipeline.FullPending() && f.decision.ShouldPresent(),
				"surface: a full request between BeginDamage and ResolvePresent survives the acceptance");
		}
		{
			// 开帧之后、业务解析之前的整块请求：本次空损伤不按整块兜底（解析只看开帧时的整块状态），也不按整窗确认跟踪器。
			Fixture f;
			(void)f.pipeline.Classify({});
			f.pipeline.BeginDamage(f.window, nullptr, nullptr, false, false);
			f.pipeline.RequireFull();
			SurfacePresentInputs in;
			in.business = f.pipeline.ResolveBusiness();
			in.viewport = f.window;
			const bool partial = DirtyRegionTracker::IsEmpty(in.business) && !f.tracker.ResolvedFullDamage();
			const auto plan = f.pipeline.ResolvePresent(in);
			f.Presented();
			Check(partial && !plan.fallback && DirtyRegionTracker::IsEmpty(plan.present)
				&& f.pipeline.Accept(plan.revision, {}) && f.pipeline.FullPending() && f.decision.ShouldPresent(),
				"surface: a full request before ResolveBusiness does not turn the current plan into a whole-surface one");
		}
		{
			// 静止末帧之后又有整块请求：按 §7.1 顺序先完成提交再受理，表面不得休眠，必须继续出帧。
			Fixture f;
			(void)f.pipeline.Classify({});
			const auto plan = f.Plan();
			f.pipeline.RequireFull();
			f.Presented();
			bool final = true;
			Check(f.pipeline.Accept(plan.revision, {}, &final) && !final && f.decision.ShouldPresent(),
				"surface: a full request after the final plan keeps the surface awake");
		}
		{
			// 登记表已淘汰开帧时记下的候选：受理整体按失败保留，不确认跟踪器与覆盖层；
			// 计划关闭、跟踪器转为整块重试，并在提交已报告成功之后重新要求出帧。
			Fixture f;
			double value = 0.0;
			VisualDirtyRegistry registry;
			const auto group = registry.AddGroup([](VisualGroupSample& sample) { sample.visible = true; });
			(void)registry.Add(group, [&value](VisualSample& sample)
			{
				sample.visible = true;
				sample.bounds = RECT{ 10, 10, 20, 20 };
				sample.state.Real(value);
			});
			const auto a = registry.Prepare();
			f.tracker.MarkChanged(7);
			(void)f.pipeline.Classify({ true });
			const auto plan = f.Plan(&registry, &a);
			for (int i = 1; i <= 6; ++i)
			{
				value = i;
				(void)registry.Prepare();
			}
			const bool partialPlan = !f.tracker.ShouldObserve(12345);
			f.Presented();
			Check(!f.pipeline.Accept(plan.revision, { true, RECT{ 1, 1, 2, 2 } }) && keyMarked(f.tracker, 7)
				&& DirtyRegionTracker::IsEmpty(f.pipeline.debug.lastPresentedTextBounds),
				"surface: an evicted registry candidate fails the whole acceptance");
			Check(partialPlan && f.tracker.ShouldObserve(12345) && f.decision.ShouldPresent() && f.decision.NeedsFullDirty(),
				"surface: a failed acceptance retains a full redraw and schedules it");
		}
	}
}

int RunPresentDecisionTests()
{
	TestDemandAccumulationAndPriority();
	TestCosmeticLeaseSkipRetainsPendingAndBounds();
	TestEveryPresentStageMustSucceed();
	TestRecreateTargetRequestsResourceReset();
	TestSharedDeviceLossClassification();
	TestBoundsAdvanceOnlyOnSuccess();
	TestResourceResetForcesFullDirtyWithoutLosingDemand();
	TestRepeatedFailureUsesBoundedBackoff();
	TestFailureRecoveryTriggers();
	TestPresentMappingUsesSuccessfulTuple();
	TestSurfaceDemandClassification();
	return failureCount;
}

INKEYS_SUITE("present-decision", "[pure][platform]", RunPresentDecisionTests);
