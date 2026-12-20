module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <cstdint>
#include <limits>

// UI3 表面帧管线（任务 12-06-surface-a-pipeline-core）：任何承载 UI3 内容的表面共用的
// 出帧需求、失败重试与提交确认。规则只此一份，宿主只提供推进事实与呈现适配（见 ui3-layers.md §7）。
export module Inkeys.UI.UI3.SurfaceFrame;
import Inkeys.UI.UI3.DirtyRegion;
import Inkeys.UI.UI3.FramePacing;
import Inkeys.UI.UI3.VisualDirty;

export namespace Inkeys::UI::UI3
{
	// 一帧的出帧需求：视觉（推进、调试）、光照、强制一帧。
	struct SurfacePresentDemand
	{
		bool visual = false;
		bool lighting = false;
		bool renderOnce = false;
	};

	enum class SurfacePresentCompletionKind : unsigned char
	{
		Deferred,
		Committed,
		Retry,
		RecreateTarget,
	};

	struct SurfacePresentCompletion
	{
		SurfacePresentCompletionKind kind = SurfacePresentCompletionKind::Deferred;

		[[nodiscard]] constexpr bool IsCommitted() const noexcept
		{
			return kind == SurfacePresentCompletionKind::Committed;
		}

		[[nodiscard]] constexpr bool NeedsTargetRecreation() const noexcept
		{
			return kind == SurfacePresentCompletionKind::RecreateTarget;
		}
	};

	// 呈现适配器报告的一次提交结果。失败类别由适配器定义（0 = 无失败），管线只用它区分失败序列。
	struct SurfacePresentOutcome
	{
		bool acquired = false;       // 适配器真正尝试了提交（让出租约的装饰帧为 false）
		bool complete = false;       // 提交的每一步都成功
		bool recreateTarget = false; // 需要重建目标
		std::uint8_t failureClass = 0;
		RECT presentedBounds{};
	};

	// 出帧需求累计、整块重试与失败退避。原 Bar::BarPresentDecision 的规则原样搬入，
	// ULW 四步结果由主栏适配器换算成 SurfacePresentOutcome。
	class SurfacePresentDecision
	{
	public:
		constexpr explicit SurfacePresentDecision(const RECT& initialPresentedBounds = {}) noexcept
			: lastPresentedBounds(initialPresentedBounds)
		{
		}

		constexpr void AddDemand(const SurfacePresentDemand& demand) noexcept
		{
			pendingVisual = pendingVisual || demand.visual;
			pendingLighting = pendingLighting || demand.lighting;
			pendingRenderOnce = pendingRenderOnce || demand.renderOnce;
		}

		[[nodiscard]] constexpr bool ShouldPresent() const noexcept
		{
			return pendingVisual || pendingLighting || pendingRenderOnce;
		}

		[[nodiscard]] constexpr bool NeedsInteractivePass() const noexcept
		{
			return pendingVisual || pendingRenderOnce;
		}

		[[nodiscard]] constexpr bool NeedsFullDirty() const noexcept
		{
			return fullDirtyRequired;
		}

		[[nodiscard]] constexpr RECT LastPresentedBounds() const noexcept
		{
			return lastPresentedBounds;
		}

		[[nodiscard]] constexpr bool HasPendingVisual() const noexcept
		{
			return pendingVisual;
		}

		[[nodiscard]] constexpr bool HasPendingLighting() const noexcept
		{
			return pendingLighting;
		}

		[[nodiscard]] constexpr bool HasPendingRenderOnce() const noexcept
		{
			return pendingRenderOnce;
		}

		[[nodiscard]] constexpr bool CanAttemptPresent(
			std::uint64_t frameSerial) const noexcept
		{
			return activeFailureClass == 0
				|| frameSerial >= nextRetryFrame;
		}

		[[nodiscard]] constexpr bool HasFailureBackoff() const noexcept
		{
			return activeFailureClass != 0;
		}

		[[nodiscard]] constexpr std::uint8_t ActiveFailureClass() const noexcept
		{
			return activeFailureClass;
		}

		[[nodiscard]] constexpr unsigned int ConsecutiveFailureCount() const noexcept
		{
			return consecutiveFailureCount;
		}

		[[nodiscard]] constexpr std::uint64_t RetryDelayFrames() const noexcept
		{
			return retryDelayFrames;
		}

		[[nodiscard]] constexpr std::uint64_t NextRetryFrame() const noexcept
		{
			return nextRetryFrame;
		}

		constexpr void ObserveDemandGeneration(
			std::uint64_t demandGeneration) noexcept
		{
			if (HasFailureBackoff()
				&& demandGeneration != failureDemandGeneration)
				ResetFailureRecovery();
		}

		constexpr void ObserveDeviceGeneration(
			std::uint64_t deviceGeneration) noexcept
		{
			if (HasFailureBackoff()
				&& deviceGeneration != failureDeviceGeneration)
				ResetFailureRecovery();
		}

		constexpr void RecordFailure(std::uint8_t failureClass,
			std::uint64_t deviceGeneration,
			std::uint64_t demandGeneration,
			std::uint64_t frameSerial) noexcept
		{
			if (failureClass == 0)
			{
				ResetFailureRecovery();
				return;
			}

			const bool sameFailureSeries = activeFailureClass == failureClass
				&& failureDeviceGeneration == deviceGeneration
				&& failureDemandGeneration == demandGeneration;
			if (!sameFailureSeries) consecutiveFailureCount = 0;
			if (consecutiveFailureCount < MaximumBackoffFailureCount)
				++consecutiveFailureCount;

			activeFailureClass = failureClass;
			failureDeviceGeneration = deviceGeneration;
			failureDemandGeneration = demandGeneration;
			retryDelayFrames = CalculateRetryDelayFrames(consecutiveFailureCount);
			const std::uint64_t maximumFrame =
				(std::numeric_limits<std::uint64_t>::max)();
			nextRetryFrame = frameSerial > maximumFrame - retryDelayFrames
				? maximumFrame : frameSerial + retryDelayFrames;
		}

		constexpr void ResetFailureRecovery() noexcept
		{
			activeFailureClass = 0;
			failureDeviceGeneration = 0;
			failureDemandGeneration = 0;
			consecutiveFailureCount = 0;
			retryDelayFrames = 0;
			nextRetryFrame = 0;
		}

		constexpr void RequireFullDirtyRetry() noexcept
		{
			fullDirtyRequired = true;
		}

		constexpr void RequireVisualRetry() noexcept
		{
			// 候选已推进到动画终点时，脏区本身不能唤起下一次呈现。
			AddDemand({ true, false, false });
			RequireFullDirtyRetry();
		}

		[[nodiscard]] constexpr SurfacePresentCompletion CompleteAttempt(
			const SurfacePresentOutcome& result,
			std::uint64_t deviceGeneration = 0,
			std::uint64_t demandGeneration = 0,
			std::uint64_t frameSerial = 0) noexcept
		{
			if (!result.acquired)
			{
				// 装饰帧让出租约只延后提交，不能吞掉最后一次可见状态。
				return { SurfacePresentCompletionKind::Deferred };
			}

			if (!result.complete)
			{
				// 任一提交阶段失败都保留请求，并要求下一次覆盖完整目标。
				fullDirtyRequired = true;
				RecordFailure(result.failureClass, deviceGeneration,
					demandGeneration, frameSerial);
				return { result.recreateTarget
					? SurfacePresentCompletionKind::RecreateTarget
					: SurfacePresentCompletionKind::Retry };
			}

			// pending 与已呈现边界只在完整事务成功后一起推进。
			ResetFailureRecovery();
			lastPresentedBounds = result.presentedBounds;
			pendingVisual = false;
			pendingLighting = false;
			pendingRenderOnce = false;
			fullDirtyRequired = false;
			return { SurfacePresentCompletionKind::Committed };
		}

	private:
		[[nodiscard]] static constexpr std::uint64_t CalculateRetryDelayFrames(
			unsigned int failureCount) noexcept
		{
			if (failureCount == 0) return 0;
			const unsigned int shift = failureCount > 6 ? 6 : failureCount - 1;
			const std::uint64_t delay = std::uint64_t{ 1 } << shift;
			return delay < MaximumRetryDelayFrames
				? delay : MaximumRetryDelayFrames;
		}

		static constexpr unsigned int MaximumBackoffFailureCount = 7;
		static constexpr std::uint64_t MaximumRetryDelayFrames = 60;
		RECT lastPresentedBounds{};
		bool pendingVisual = false;
		bool pendingLighting = false;
		bool pendingRenderOnce = false;
		bool fullDirtyRequired = false;
		std::uint8_t activeFailureClass = 0;
		std::uint64_t failureDeviceGeneration = 0;
		std::uint64_t failureDemandGeneration = 0;
		unsigned int consecutiveFailureCount = 0;
		std::uint64_t retryDelayFrames = 0;
		std::uint64_t nextRetryFrame = 0;
	};

	// 调试覆盖层状态：开关观察、刷新待定、末帧锁存与上一帧已呈现的框/文字/窗口范围。
	// 框的绘制仍由表面自己画，范围与时机只由这里决定。
	struct SurfaceDebugOverlay
	{
		DebugFrameSleepLatch sleepLatch;
		bool refreshPending = false;
		bool observedEnabled = false;
		bool observedFrameRateEnabled = false;
		RECT lastPresentedTextBounds{};
		RECT lastPresentedFrameBounds{};
		RECT lastPresentedWindowBounds{};
	};

	// 推进阶段与宿主报告的本帧事实；只报事实，不做分类。
	struct SurfaceDemandInputs
	{
		bool advanced = false;      // 动画、面板或成员登记表推进有变化
		bool sustain = false;       // 直接驱动（如整栏拖动）
		bool lighting = false;      // 主光或点光本帧变化（视觉键已由调用方标记）
		bool renderOnce = false;    // 交互线程或宿主强制一帧
		bool progressOnly = false;  // 推进了但登记表确认像素未变
		bool debugEnabled = false;
		bool debugFrameRateEnabled = false;
	};

	struct SurfaceDemandResult
	{
		bool debugToggled = false;          // 调试开关本帧切换（表面重置自己的指示计数）
		bool resumingFromIdle = false;      // 从已呈现末帧的休眠中恢复（表面重置帧率采样）
		bool hasActiveRendering = false;
		bool finalIdleFramePending = false;
		bool debugRendering = false;
	};

	// 未分类整块的来源位（诊断日志沿用）。
	inline constexpr std::uint32_t SurfaceFullSourceRenderOnce = 1u;
	inline constexpr std::uint32_t SurfaceFullSourceAdvance = 2u;
	inline constexpr std::uint32_t SurfaceFullSourceSustain = 4u;
	inline constexpr std::uint32_t SurfaceFullSourceLighting = 8u;

	// 呈现阶段的输入：业务损伤由 ResolveBusiness 得出，其余来自呈现适配器。
	struct SurfacePresentInputs
	{
		RECT business{};                   // 已解析的业务损伤
		RECT viewport{};                   // 本帧可提交范围
		bool mappingReplacement = false;   // 映射变化：业务与刷新都扩为整窗
		bool fullPresent = false;          // 只扩刷新范围（如整窗透明度）
		bool alphaOnly = false;            // 只有整窗透明度需求，不虚构业务损伤
		bool registryHasDamage = false;    // 成员登记表本帧有像素损伤
		bool debugEnabled = false;
	};

	struct SurfacePresentResolution
	{
		RECT business{};
		RECT present{};
		bool fallback = false;              // 空损伤退回整窗
		bool registryOnlyNoDamage = false;  // 需求均已分类而像素未变
		bool debugFinalIdleFrame = false;
		bool debugRecolorOnly = false;      // 调试末帧只把旧框重涂为绿框
		bool keepAliveEligible = false;     // 可用保活代替整窗兜底
		bool keepAlivePixel = false;        // 本帧需要呈现提交 1 px 保活像素（只在声明了保活能力时为真）
		std::uint64_t revision = 0;         // 本次计划的修订号：只有它的受理才能确认跟踪器、登记表与覆盖层
	};

	// 调试覆盖层并入刷新范围的输入：present 为业务刷新范围（有保活能力的呈现已并入保活像素）。
	struct SurfaceDebugPresentInputs
	{
		RECT present{};
		RECT business{};
		RECT viewport{};
		RECT currentTextBounds{};           // 本帧调试文字范围（表面自己的覆盖层文字）
		bool fullWindowReplacement = false; // 映射变化或整窗透明度
		bool alphaOnly = false;
		bool debugEnabled = false;
		bool finalIdleFrame = false;
	};

	struct SurfaceDebugPresent
	{
		RECT present{};                     // 最终提交范围（含新旧框、文字与开关刷新）
		RECT business{};                    // 防御兜底时扩为整窗的业务损伤
		DebugFrameRect frame{};             // 本帧要画的框
		RECT frameBounds{};                 // 记入“上一帧框”的范围（调试关闭时为空）
	};

	// 整块请求的选项。独立宿主一律用默认值（立即让跟踪器整块、并要求出帧）；
	// 两个开关只为让主栏的既有调用点与搬移前逐条等价。
	struct SurfaceFullRequest
	{
		bool requestFrame = true;  // 同时要求出帧（静止表面只有这一个变化时也会出帧）
		bool immediate = true;     // 立即让跟踪器整块（之后的观察与需求分类都看到整块）；否则到开帧时才整块
	};

	// 呈现能力声明：呈现之间唯一的规则差异在这里声明，不在宿主里写分支。
	struct SurfacePresenterCaps
	{
		// 需要维持帧节拍的呈现（ULW）在“推进但像素未变”的帧上提交 1 px 保活像素；其他呈现这类帧不光栅。
		bool keepAlivePixel = false;
		// 呈现自己画调试框（Draw3 图层块）：管线视调试为关——不做开关刷新、不重涂、不出框、覆盖层记为空；
		// 末帧锁存与 finalCommitted 照常。宿主仍传真实的调试开关。
		bool ownsDebugOverlay = false;
	};

	// 受理时一并确认的调试覆盖层范围（表面自己画的框与文字）。
	struct SurfaceOverlayCommit
	{
		bool debugEnabled = false;
		RECT textBounds{};
		RECT frameBounds{};
		RECT windowBounds{};
	};

	// 表面帧管线：出帧需求分类（原 Bar PrepareLightingAndDemand 的分类部分与 RenderFrame 字号需求，原样搬入）。
	// 跟踪器与需求决策由表面持有、这里引用；未分类整块、保活、调试覆盖层状态归管线。
	class SurfaceFramePipeline
	{
	public:
		SurfaceFramePipeline(DirtyRegionTracker& tracker, SurfacePresentDecision& decision,
			SurfacePresenterCaps caps = {}, const SurfaceDebugOverlay& initialDebug = {}) noexcept
			: debug(initialDebug), tracker_(tracker), decision_(decision), caps_(caps)
		{
			// 调试框归呈现：初始观察值也按关闭记，首次分类不能误判为开关切换。
			if (caps_.ownsDebugOverlay)
			{
				debug.observedEnabled = false;
				debug.observedFrameRateEnabled = false;
				debug.lastPresentedTextBounds = {};
				debug.lastPresentedFrameBounds = {};
				debug.lastPresentedWindowBounds = {};
			}
		}
		// 管线引用表面持有的跟踪器与需求决策：复制或移动会让新对象指向旧表面的成员。
		SurfaceFramePipeline(const SurfaceFramePipeline&) = delete;
		SurfaceFramePipeline& operator=(const SurfaceFramePipeline&) = delete;

		SurfaceDebugOverlay debug;

		// 有变化但没有视觉键登记（结构、样式、显示等）：保持到成功提交为止，本帧整块；
		// 默认同时要求出帧——静止表面只有这一个变化时也必须出帧，不能等别的事件。
		// 开帧之后、受理之前提出的请求不改本次计划（不立即改跟踪器，避免把局部计划按整块提交），留到下一次开帧；
		// 出帧要求随整块标记保持到它被成功提交，期间每次分类都重新提出。
		void RequireFull(std::uint32_t source = 0, SurfaceFullRequest request = {}) noexcept
		{
			MarkFull(source);
			if (request.immediate && !planOpen_) tracker_.ForceFullDamage();
			if (request.requestFrame)
			{
				fullFrameRequested_ = true;
				decision_.AddDemand({ true, false, false });
			}
		}
		[[nodiscard]] bool FullPending() const noexcept { return fullPending_; }
		[[nodiscard]] std::uint32_t FullSource() const noexcept { return fullSource_; }
		void ClearFull() noexcept
		{
			fullPending_ = false;
			fullSource_ = 0;
			fullFrameRequested_ = false;
		}

		// 推进但像素未变时只保活（每帧登记表准备时清零）。
		[[nodiscard]] bool KeepAlive() const noexcept { return keepAlive_; }
		void ResetKeepAlive() noexcept { keepAlive_ = false; }

		// 光照阶段的视觉键登记：两个光源独立累计，鼠标光移动不能把静止主光拉进同一个大矩形。
		void MarkLighting(bool primaryChanged, bool cursorChanged,
			DirtyVisualKey primaryKey, DirtyVisualKey cursorKey)
		{
			if (primaryChanged) tracker_.MarkChanged(primaryKey);
			if (cursorChanged) tracker_.MarkChanged(cursorKey);
		}

		// 字号修正：全部由登记表采样的只唤醒下一帧，脏区由登记表比较得出；有未登记的修正时整块兜底。
		void ObserveFont(bool pending, bool uncovered) noexcept
		{
			fontRegistryOnly_ = pending && !uncovered;
			if (uncovered) { MarkFull(0); decision_.RequireVisualRetry(); }
			else if (pending) decision_.AddDemand({ true, false, false });
		}
		[[nodiscard]] bool FontRegistryOnly() const noexcept { return fontRegistryOnly_; }

		// 出帧需求分类。调用前表面须已按本帧事实标记视觉键（光照、直接驱动等），
		// 否则“有需求无登记”会落入未分类整块。
		SurfaceDemandResult Classify(const SurfaceDemandInputs& in) noexcept
		{
			SurfaceDemandResult result;
			const bool debugEnabled = DebugEnabled(in.debugEnabled);
			const bool debugFrameRateEnabled = DebugEnabled(in.debugFrameRateEnabled);
			if (debugEnabled != debug.observedEnabled
				|| debugFrameRateEnabled != debug.observedFrameRateEnabled)
			{
				// FPS 子项切换时只清理旧覆盖层；文字本身不能维持 60 FPS 空转。
				// 开启调试也必须刷新一次：静止时没有旧覆盖层可清，否则要等下一次业务变化才出现（且蓝框只画出局部）。
				debug.refreshPending = debug.refreshPending
					|| !DirtyRegionTracker::IsEmpty(debug.lastPresentedTextBounds)
					|| !DirtyRegionTracker::IsEmpty(debug.lastPresentedFrameBounds)
					|| !DirtyRegionTracker::IsEmpty(debug.lastPresentedWindowBounds)
					|| debugFrameRateEnabled || debugEnabled;
				debug.observedEnabled = debugEnabled;
				debug.observedFrameRateEnabled = debugFrameRateEnabled;
				// 开关边界重新武装最终帧锁存：没有活动时这次刷新帧就是绿色最终帧，不能停在红框。
				(void)debug.sleepLatch.Update(false, false);
				result.debugToggled = true;
			}
			const bool retryingNonSleepVisual = decision_.HasPendingVisual()
				&& !debug.sleepLatch.IsPending();
			result.hasActiveRendering = in.advanced
				|| in.sustain
				|| in.lighting
				|| in.renderOnce
				|| fullPending_
				|| retryingNonSleepVisual
				|| decision_.HasPendingLighting()
				|| decision_.HasPendingRenderOnce();
			// 从真正 idle 恢复时丢弃上一帧时刻，避免把休眠时间算作一帧间隔。
			result.resumingFromIdle = result.hasActiveRendering && debug.sleepLatch.IsPresented();
			result.finalIdleFramePending = debug.sleepLatch.Update(
				true, result.hasActiveRendering);
			result.debugRendering = result.finalIdleFramePending
				|| debug.refreshPending;
			if (in.renderOnce || ((in.advanced || in.sustain
				|| in.lighting)
				&& !tracker_.HasPendingDamage()))
			{
				// 需求只来自属性面板推进、且登记表确认像素未变：只保活，不整窗。
				if (!in.renderOnce && !in.sustain && !in.lighting && in.progressOnly)
					keepAlive_ = true;
				// 未接入视觉键的呈现请求不能冒险漏刷，保持到成功提交为止。
				else
					MarkFull((in.renderOnce ? SurfaceFullSourceRenderOnce : 0u)
						| (in.advanced ? SurfaceFullSourceAdvance : 0u)
						| (in.sustain ? SurfaceFullSourceSustain : 0u)
						| (in.lighting ? SurfaceFullSourceLighting : 0u));
			}
			decision_.AddDemand({
				in.advanced || in.sustain || result.debugRendering || fullFrameRequested_,
				in.lighting,
				in.renderOnce,
				});
			return result;
		}

		// 开帧（原主栏 CalculateDirtyAndDrawPresent 开帧段）：并入登记表损伤；需求决策要求整块重试
		// （只有整窗透明度需求时除外）、有未分类变化或呈现报告根布局替换时整块。
		// 事务是同步的：同一时刻只有一份计划，BeginDamage → 观察 → 解析 → 绘制 → Accept／Reject。
		// 开新一帧即作废尚未受理的旧计划（迟到的受理按失败保留、整块重画），并记下本帧登记表候选，
		// 受理时只确认这份候选。
		void BeginDamage(const RECT& surfaceBounds, VisualDirtyRegistry* registry, const VisualAttempt* attempt,
			bool alphaOnly, bool rootReplaced)
		{
			plannedRevision_ = 0;
			planOpen_ = true;
			// 开帧之后提出的整块请求都不属于本次计划，受理时保留；本次计划的两段解析只看开帧时的整块状态。
			planFullEpoch_ = fullEpoch_;
			planFull_ = fullPending_;
			registry_ = attempt ? registry : nullptr;
			registrySerial_ = attempt ? attempt->serial : 0;
			tracker_.BeginFrame(surfaceBounds);
			// 面板登记表的脏区（旧∪新）在设好窗口范围后并入；失败重试时随 tracker 待定脏区保留。
			if (attempt)
				tracker_.IncludeDamage(RECT{}, attempt->damage);
			if ((decision_.NeedsFullDirty() && !alphaOnly)
				|| fullPending_ || rootReplaced)
				tracker_.ForceFullDamage();
		}

		// 业务损伤解析：观察段之后调用；开帧时有未分类整块时空损伤也整块。
		[[nodiscard]] RECT ResolveBusiness()
		{
			return tracker_.ResolveDamage(planFull_);
		}

		// 刷新范围解析（原主栏呈现段）：整窗替换、只扩刷新、空损伤整窗兜底、保活与调试末帧重涂。
		[[nodiscard]] SurfacePresentResolution ResolvePresent(const SurfacePresentInputs& in) noexcept
		{
			SurfacePresentResolution result;
			result.revision = plannedRevision_ = ++revisionSerial_;
			const bool forceFullWindowReplacement = in.mappingReplacement || in.fullPresent;
			// 先只按业务确定本帧刷新范围（整窗替换、1px 保活、整窗兜底都在这里定），调试框再标记这一最终范围：
			// 每次提交都有红/绿框，且框反映本帧真正重画的范围，而不是兜底之前的业务脏区。
			result.debugFinalIdleFrame = debug.sleepLatch.IsPending();
			// 本帧需求均已分类（无未分类请求；整幅需求已使 ResolveDamage 返回整窗），而解析出的业务脏区为空：
			// 被标记的键前后包络都为空（对象不可见、无旧像素），登记表也确认像素未变——没有任何像素需要重画，
			// 只保活，不再退回整窗。
			result.registryOnlyNoDamage = !planFull_ && !in.registryHasDamage;
			// 调试最终空闲帧只把上一帧框重涂为绿框，没有业务像素需要保活或整窗兜底。
			result.debugRecolorOnly = DebugEnabled(in.debugEnabled) && result.debugFinalIdleFrame
				&& !DirtyRegionTracker::IsEmpty(IntersectDirtyRect(debug.lastPresentedFrameBounds, in.viewport));
			result.keepAliveEligible = (keepAlive_ || result.registryOnlyNoDamage) && !in.alphaOnly
				&& !forceFullWindowReplacement && !DirtyRegionTracker::IsEmpty(in.viewport);
			// 映射 tuple 变化会重新解释整个表面，本帧必须清除并替换完整候选范围（业务与刷新都扩为整窗）；
			// alpha-only demand 只要求整窗提交，不虚构业务 scene dirty。
			const auto frameDamage = ResolveFrameDamage({ in.business, in.viewport,
				in.mappingReplacement, in.fullPresent, in.alphaOnly,
				result.debugRecolorOnly || result.keepAliveEligible });
			result.business = frameDamage.business;
			result.present = frameDamage.present;
			result.fallback = frameDamage.fallback;
			// 面板推进但像素未变：声明了保活能力的呈现提交 1 像素保活脏区维持帧节奏（该像素按原样重画，不改变画面）。
			result.keepAlivePixel = caps_.keepAlivePixel && DirtyRegionTracker::IsEmpty(result.present)
				&& !result.debugRecolorOnly && result.keepAliveEligible;
			return result;
		}

		// 调试覆盖层并入提交范围（原主栏呈现段）：在业务刷新范围确定后加入，避免红框反向污染业务 damage；
		// 框按窗口裁剪并保证最小可见尺寸，提交区并入上一帧框与文字以擦除旧覆盖层；
		// 整窗替换与开关刷新帧整窗重新提交，框标记整窗。
		[[nodiscard]] SurfaceDebugPresent ResolveDebugPresent(const SurfaceDebugPresentInputs& rawIn) const noexcept
		{
			// 调试框归呈现时按关闭解析：不出框、不扩整窗（旧覆盖层范围恒为空）。
			SurfaceDebugPresentInputs in = rawIn;
			in.debugEnabled = DebugEnabled(rawIn.debugEnabled);
			SurfaceDebugPresent result;
			result.business = in.business;
			const bool refreshWhole = in.fullWindowReplacement || debug.refreshPending;
			const RECT frameMark = in.debugEnabled && refreshWhole ? in.viewport : in.present;
			const auto debugDamage = ResolveDebugDamage(frameMark, debug.lastPresentedTextBounds,
				debug.lastPresentedFrameBounds, in.currentTextBounds, in.debugEnabled, in.finalIdleFrame, in.viewport);
			result.frame = debugDamage.frame;
			result.frameBounds = in.debugEnabled ? result.frame.bounds : RECT{};
			result.present = debugDamage.presentDamage;
			if (refreshWhole && !DirtyRegionTracker::IsEmpty(debug.lastPresentedWindowBounds))
				DirtyRegionTracker::UnionInPlace(result.present, debug.lastPresentedWindowBounds);
			if (in.debugEnabled && refreshWhole)
				DirtyRegionTracker::UnionInPlace(result.present, in.viewport);
			result.present = IntersectDirtyRect(result.present, in.viewport);
			// 业务刷新范围本来就是空（不需要保活像素的呈现在保活帧上）、覆盖层也没有新旧内容：本帧不光栅。
			if (DirtyRegionTracker::IsEmpty(result.present) && DirtyRegionTracker::IsEmpty(in.present))
				return result;
			if (DirtyRegionTracker::IsEmpty(result.present))
			{
				// 防御兜底（重涂条件已要求旧框与窗口相交，正常不可达）：整窗提交，框随之标记整窗。
				if (!in.alphaOnly) result.business = in.viewport;
				result.present = in.viewport;
				if (in.debugEnabled)
				{
					result.frame = ResolveDebugFrameRect(in.viewport, in.viewport);
					result.frameBounds = result.frame.bounds;
				}
			}
			return result;
		}

		// 受理：本次计划（revision）的真正成功提交，在同一次调用里确认跟踪器、开帧时记下的登记表候选与调试覆盖层
		// （记下本帧框/文字/窗口范围，结束刷新待定与末帧；计划之后又有新的整块请求时保留整块）。
		// 过期（已开新一帧）、重复或未计划的受理，以及登记表已不认这份候选（被后续准备淘汰）时，
		// 不推进任何快照，按失败保留（下一次整块），返回 false。
		// 受理后仍有整块请求（开帧之后提出）时重新要求出帧；finalCommitted 只在表面可以休眠时为真。
		// 必须在 SurfacePresentDecision::CompleteAttempt(成功) 之后调用：出帧需求由这里做最后决定
		// （反过来会被 CompleteAttempt 清掉）；受理失败时同样在这里要求一次整块重试帧。
		bool Accept(std::uint64_t revision, const SurfaceOverlayCommit& overlay, bool* finalCommitted = nullptr)
		{
			if (finalCommitted) *finalCommitted = false;
			if (revision == 0 || revision != plannedRevision_)
			{
				RetainAndRetry();
				return false;
			}
			// 登记表先确认：它不认这份候选时（已淘汰或早于已提交），屏幕状态与快照无法对应，整次按失败保留。
			if (registry_ && !registry_->Commit(registrySerial_))
			{
				RetainAndRetry();
				return false;
			}
			plannedRevision_ = 0;
			planOpen_ = false;
			registry_ = nullptr;
			tracker_.CommitPresented();
			const bool overlayEnabled = DebugEnabled(overlay.debugEnabled);
			debug.lastPresentedTextBounds = overlayEnabled ? overlay.textBounds : RECT{};
			debug.lastPresentedFrameBounds = overlayEnabled ? overlay.frameBounds : RECT{};
			debug.lastPresentedWindowBounds = overlayEnabled ? overlay.windowBounds : RECT{};
			debug.refreshPending = false;
			const bool final = debug.sleepLatch.CommitPresented();
			if (fullEpoch_ == planFullEpoch_) ClearFull();
			else if (fullFrameRequested_) decision_.AddDemand({ true, false, false });
			if (finalCommitted) *finalCommitted = final && !fullPending_;
			return true;
		}

		// 拒收：只针对当前计划；过期修订的拒收忽略（它的像素从未上屏，当前计划的损伤本就以已提交快照为基准）。
		void Reject(std::uint64_t revision)
		{
			if (revision != 0 && revision == plannedRevision_) Retain();
		}

		// 提交失败、取消或设备丢失：保留损伤，下一次整块重画；当前计划作废，迟到的受理不再生效。
		void Retain()
		{
			tracker_.RetainForRetry(true);
			plannedRevision_ = 0;
			planOpen_ = false;
			registry_ = nullptr;
		}

	private:
		// 调试框归呈现自己时，管线内部一律视调试为关。
		[[nodiscard]] bool DebugEnabled(bool enabled) const noexcept
		{
			return enabled && !caps_.ownsDebugOverlay;
		}

		// 受理失败：提交已报告成功（需求已被清掉），这里保留损伤并重新要求一次整块重试帧，表面不能带着待定损伤休眠。
		void RetainAndRetry()
		{
			Retain();
			decision_.RequireVisualRetry();
		}

		void MarkFull(std::uint32_t source) noexcept
		{
			fullPending_ = true;
			fullSource_ |= source;
			++fullEpoch_;
		}

		DirtyRegionTracker& tracker_;
		SurfacePresentDecision& decision_;
		bool fullPending_ = false;
		std::uint32_t fullSource_ = 0;
		bool keepAlive_ = false;
		bool fontRegistryOnly_ = false;
		SurfacePresenterCaps caps_{};
		bool fullFrameRequested_ = false;
		bool planFull_ = false;                 // 开帧时的未分类整块（本次计划的解析只看它）
		bool planOpen_ = false;                 // BeginDamage 到 Accept／Reject／Retain 之间
		VisualDirtyRegistry* registry_ = nullptr;
		std::uint64_t registrySerial_ = 0;
		std::uint64_t revisionSerial_ = 0, plannedRevision_ = 0;
		std::uint64_t fullEpoch_ = 0, planFullEpoch_ = 0;
	};
}
