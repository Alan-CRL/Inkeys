module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d2d1_1.h>
#include <memory>
#include "../../Business/PptSessionToken.h"
#include "../Ppt/Ppt.Recovery.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string_view>
#include <string>

export module Inkeys.UI.PageControl;

import Inkeys.UI.RenderPipeline;
import Inkeys.UI.Whiteboard;
import Inkeys.UI.Bar.Metrics;
export import Inkeys.Plugin.UiCenter;
import Inkeys.UI.UI3.DirtyRegion;

using namespace Inkeys::UI::UI3;

export namespace Inkeys::UI::PageControl
{
	void RegisterNativeTouchInput(std::size_t index,HWND hwnd);
	enum class Surface : std::uint8_t
	{
		BottomLeft,
		BottomRight,
		MiddleLeft,
		MiddleRight,
	};

	enum class WorkspaceMode : std::uint8_t
	{
		Hidden,
		PptCompact,
		WhiteboardExpanded,
	};

	struct WorkspaceInputPolicy
	{
		bool click = false;
		bool drag = false;
		bool longPress = false;
		bool wheel = false;
		bool persistPosition = false;
	};

	[[nodiscard]] constexpr WorkspaceInputPolicy ResolveWorkspaceInputPolicy(
		WorkspaceMode mode) noexcept
	{
		// 共享按钮实例不代表共享工作区业务能力。
		if (mode == WorkspaceMode::PptCompact)
			return { true, true, true, true, true };
		if (mode == WorkspaceMode::WhiteboardExpanded)
			return { true, false, false, false, false };
		return {};
	}

	inline constexpr unsigned int PptKeyboardDelayFallback = 1;
	inline constexpr unsigned int PptKeyboardSpeedFallback = 31;

	struct PptKeyboardRepeatTiming
	{
		std::chrono::milliseconds initialDelay{ 500 };
		std::chrono::milliseconds repeatInterval{ 33 };
	};

	[[nodiscard]] constexpr PptKeyboardRepeatTiming
		ResolvePptKeyboardRepeatTiming(
			unsigned int keyboardDelay, unsigned int keyboardSpeed) noexcept
	{
		keyboardDelay = (std::min)(keyboardDelay, 3U);
		keyboardSpeed = (std::min)(keyboardSpeed, 31U);
		// Windows 只公开序号和 2.5..30 Hz 范围，按频率线性映射后取最近毫秒。
		const unsigned int repeatRateNumerator = 155U + 55U * keyboardSpeed;
		const unsigned int repeatIntervalMilliseconds =
			(62000U + repeatRateNumerator / 2U) / repeatRateNumerator;
		return {
			std::chrono::milliseconds(250U * (keyboardDelay + 1U)),
			std::chrono::milliseconds(repeatIntervalMilliseconds),
		};
	}

	struct PptDirectionPressPolicy
	{
		bool invokeOnPointerDown = false;
		bool trackLongPress = false;
	};

	[[nodiscard]] constexpr PptDirectionPressPolicy
		ResolvePptDirectionPressPolicy(
			WorkspaceMode mode, bool longPressEnabled,
			bool repeatable = true) noexcept
	{
		if (mode != WorkspaceMode::PptCompact) return {};
		return { true, longPressEnabled && repeatable };
	}

	[[nodiscard]] constexpr bool ShouldKeepPptLongPressTracking(
		bool repeatEnabled, bool sessionOwned,
		bool sameDirectionHit) noexcept
	{
		return repeatEnabled && sessionOwned && sameDirectionHit;
	}

	[[nodiscard]] constexpr bool ShouldTriggerPptLongPressRepeat(
		bool repeatEnabled, std::chrono::steady_clock::duration held,
		bool hasRepeated,
		std::chrono::steady_clock::duration sinceLastRepeat,
		const PptKeyboardRepeatTiming& timing) noexcept
	{
		return repeatEnabled && held >= timing.initialDelay
			&& (!hasRepeated || sinceLastRepeat >= timing.repeatInterval);
	}

	[[nodiscard]] constexpr std::chrono::steady_clock::time_point
		ResolvePptLongPressRepeatAnchor(
			std::chrono::steady_clock::time_point lastRepeat,
			std::chrono::steady_clock::time_point now, bool hasRepeated,
			const PptKeyboardRepeatTiming& timing) noexcept
	{
		if (!hasRepeated) return now;
		const auto scheduled = lastRepeat + timing.repeatInterval;
		// 轻微帧量化保留计划相位；严重迟到从当前时刻重锚，禁止追赶积压。
		return now - scheduled >= timing.repeatInterval ? now : scheduled;
	}

	inline constexpr std::uint32_t PageControlTabletGestureStatusFlags =
		0x00000001U | 0x00000008U | 0x00000100U
		| 0x00000200U | 0x00010000U;

	struct PageControlTouchLockState
	{
		std::uint32_t id = 0;
		bool active = false;
		bool primary = false;
		std::uintptr_t source = 0;
	};

	enum class PageControlTouchMessage : std::uint8_t
	{
		None,
		Down,
		Move,
		Up,
	};

	struct PageControlTouchDecision
	{
		PageControlTouchLockState state;
		PageControlTouchMessage message = PageControlTouchMessage::None;
		bool cancelPrevious = false;
		bool fallbackLocked = false;
	};

	[[nodiscard]] constexpr PageControlTouchDecision
		ResolvePageControlTouchSample(
			PageControlTouchLockState current, std::uint32_t id,
			bool down, bool move, bool up, bool primary,
			bool batchHasPrimary, bool fallbackLocked,
			std::uintptr_t source = 0) noexcept
	{
		PageControlTouchDecision result{ current,
			PageControlTouchMessage::None, false, fallbackLocked };
		const bool canLockFallback = !batchHasPrimary
			&& !result.state.active && !result.fallbackLocked;
		// 某些触摸驱动不提供 PRIMARY，此时一批只允许首个 DOWN 兜底接管。
		if (down && (primary || canLockFallback))
		{
			if (result.state.active
				&& (result.state.id != id || result.state.source != source))
			{
				result.state = {};
				result.cancelPrevious = true;
			}
			if (!result.state.active)
			{
				result.state = { id, true, primary, source };
				result.message = PageControlTouchMessage::Down;
				if (!primary) result.fallbackLocked = true;
			}
		}

		const bool canTranslate = result.state.active
			&& result.state.id == id
			&& result.state.source == source
			&& (primary || !result.state.primary || !batchHasPrimary);
		if (result.message == PageControlTouchMessage::None
			&& move && canTranslate)
		{
			result.state.primary = result.state.primary || primary;
			result.message = PageControlTouchMessage::Move;
		}
		else if (result.message == PageControlTouchMessage::None
			&& up && canTranslate)
		{
			result.state = {};
			result.message = PageControlTouchMessage::Up;
		}
		return result;
	}

	[[nodiscard]] constexpr bool ShouldAcceptPageControlClientHit(
		WorkspaceMode mode, bool backgroundHit, bool widgetHit,
		bool inputLocked = false, bool menuOpen = false) noexcept
	{
		if (!backgroundHit) return false;
		// 锁定的是操作，不是可见面板的遮挡；过渡帧或等待回执时点击不能穿透落笔。
		if (mode != WorkspaceMode::Hidden && (inputLocked || menuOpen)) return true;
		const auto policy = ResolveWorkspaceInputPolicy(mode);
		return policy.drag || (policy.click && widgetHit);
	}

	struct DirectionContentPolicy
	{
		std::wstring_view icon;
		std::wstring_view label;
	};

	[[nodiscard]] constexpr bool IsPptEndPage(
		int currentPage, int totalPage) noexcept
	{
		return totalPage > 0 && currentPage < 0;
	}

	enum class PptDirectionAction : std::uint8_t
	{
		PreviousPage,
		NextPage,
		NextPageOnce,
	};

	[[nodiscard]] constexpr bool IsPptDirectionActionRepeatable(
		PptDirectionAction action) noexcept
	{
		return action != PptDirectionAction::NextPageOnce;
	}

	[[nodiscard]] constexpr DirectionContentPolicy ResolveDirectionContentPolicy(
		WorkspaceMode mode, bool next, bool nextIsAdd,
		bool nextIsEndShow = false) noexcept
	{
		if (mode == WorkspaceMode::PptCompact && next && nextIsEndShow)
			return { L"barEndShow", {} };
		if (mode != WorkspaceMode::WhiteboardExpanded)
			return { L"barMore", {} };
		if (!next) return { L"barMore", L"左翻页" };
		return nextIsAdd
			? DirectionContentPolicy{ L"barAdd", L"加页" }
			: DirectionContentPolicy{ L"barMore", L"右翻页" };
	}

	[[nodiscard]] constexpr double ResolveDirectionIconAngle(
		Surface surface, WorkspaceMode mode,
		bool next, bool nextIsAdd, bool nextIsEndShow = false) noexcept
	{
		if (mode == WorkspaceMode::PptCompact && next && nextIsEndShow)
			return 0.0;
		if (mode == WorkspaceMode::WhiteboardExpanded)
			return next && nextIsAdd ? 0.0 : next ? 90.0 : -90.0;
		const bool vertical = surface == Surface::MiddleLeft
			|| surface == Surface::MiddleRight;
		// barMore 原始方向朝上：竖栏 Previous 向上，Next 向下。
		return vertical ? (next ? 180.0 : 0.0) : (next ? 90.0 : -90.0);
	}

	inline constexpr double PptControlLongSideDip = BarPptPaginationLongSideDip;
	inline constexpr double PptControlShortSideDip = BarPptPaginationShortSideDip;
	inline constexpr double PptDragHandleSlotDip = BarPaginationDragHandleSlotDip;
	inline constexpr double PptArrowButtonSideDip = ButtonTwoSideDip;
	inline constexpr double PptPageButtonLongSideDip = ButtonTwoSideDip;
	inline constexpr double PageControlGapDip = ButtonGapDip;
	inline constexpr double WhiteboardWidthDip = BarWhiteboardPaginationWidthDip;
	inline constexpr double WhiteboardLeftWidthDip = BarWhiteboardPaginationLeftWidthDip;
	inline constexpr double WhiteboardHeightDip = BarWhiteboardPaginationHeightDip;
	inline constexpr double WhiteboardButtonSideDip = ButtonTwoSideDip;

	enum class PptWidgetRole : std::uint8_t
	{
		DragHandle,
		Previous,
		Page,
		Next,
	};

	enum class PptPointerRegion : std::uint8_t
	{
		Background,
		DragHandle,
		Previous,
		Page,
		Next,
	};

	[[nodiscard]] constexpr bool CanStartPptDrag(
		PptPointerRegion region) noexcept
	{
		return region == PptPointerRegion::Background
			|| region == PptPointerRegion::DragHandle
			|| region == PptPointerRegion::Page;
	}

	[[nodiscard]] constexpr bool StartsPptDragImmediately(
		PptPointerRegion region) noexcept
	{
		return region == PptPointerRegion::DragHandle;
	}

	[[nodiscard]] constexpr bool HasExceededPptDragThreshold(
		POINT start, POINT current, int thresholdWidth,
		int thresholdHeight) noexcept
	{
		const long long dx = current.x >= start.x
			? static_cast<long long>(current.x) - start.x
			: static_cast<long long>(start.x) - current.x;
		const long long dy = current.y >= start.y
			? static_cast<long long>(current.y) - start.y
			: static_cast<long long>(start.y) - current.y;
		const long long width = (std::max)(1, thresholdWidth);
		const long long height = (std::max)(1, thresholdHeight);
		// SM_CXDRAG/SM_CYDRAG 描述以按下点为中心的矩形，越过半宽即开始拖动。
		return dx * 2 >= width || dy * 2 >= height;
	}

	[[nodiscard]] constexpr bool ShouldStartPptDragOnRelease(
		WorkspaceMode mode, PptPointerRegion region,
		bool dragging, bool dragPending, POINT start, POINT current,
		int thresholdWidth, int thresholdHeight) noexcept
	{
		if (!ResolveWorkspaceInputPolicy(mode).drag || !CanStartPptDrag(region))
			return false;
		return dragging || (dragPending && HasExceededPptDragThreshold(
			start, current, thresholdWidth, thresholdHeight));
	}

	struct DipRect
	{
		double left = 0.0;
		double top = 0.0;
		double right = 0.0;
		double bottom = 0.0;
	};

	struct PptWidgetContract
	{
		PptWidgetRole role = PptWidgetRole::Page;
		DipRect bounds{};
		bool displaysText = false;
		bool invokesBusinessAction = false;
		bool dragSource = false;
		bool immediateTextUpdate = false;
		bool hoverVisual = true;
		bool pressVisual = true;
		bool primaryTextBold = false;
		bool secondaryTextNormal = false;
	};

	// 命中合同与 Scene 的单行列表布局同源；小尺寸箭头为 1×1、不显示文字，页码为 2×1（竖向 1×2）。
	[[nodiscard]] inline std::array<PptWidgetContract, 4>
		ResolvePptWidgetContracts(Surface surface, bool compact = false) noexcept
	{
		const bool vertical = surface == Surface::MiddleLeft
			|| surface == Surface::MiddleRight;
		const bool right = surface == Surface::BottomRight;
		const auto geometry=Inkeys::UI::Bar::ResolveBarPptStandardPaginationGeometry(vertical,right,
			compact?BarSizeMode::Compact:BarSizeMode::Large);
		const auto rect=[](const auto& r){return DipRect{r.left,r.top,r.right,r.bottom};};
		const DipRect drag=rect(geometry.drag),previous=rect(geometry.previous),page=rect(geometry.page),next=rect(geometry.next);
		return {
			PptWidgetContract{ PptWidgetRole::DragHandle, drag,
				false, false, true, false, false, false, false, false },
			PptWidgetContract{ PptWidgetRole::Previous, previous,
				!compact, true, false, false, true, true, false, false },
			PptWidgetContract{ PptWidgetRole::Page, page,
				true, true, true, true, true, true, true, true },
			PptWidgetContract{ PptWidgetRole::Next, next,
				!compact, true, false, false, true, true, false, false },
		};
	}

	struct PptLayoutState
	{
		std::uint64_t session = 0;
		std::uint64_t epoch = 0;
		std::array<std::uint64_t, 2> pairVersions{};
		float bottomPairWidth = 0.0F;
		float bottomPairHeight = 0.0F;
		float middlePairWidth = 0.0F;
		float middlePairHeight = 0.0F;
		float bottomPairScale = 1.0F;
		float middlePairScale = 1.0F;
		bool showBottomPair = true;
		bool showMiddlePair = false;
		bool rememberPosition = true;
	};

	inline constexpr std::uint8_t PptDragCommittedSurfaceMask = 0x03;

	// latest-wins mailbox 只保存绝对布局；产品代码在外层负责线程同步和窗口提交。
	struct PptDragCommitTracker
	{
		PptLayoutState layout{};
		PptLayoutState committedLayout{};
		std::uint64_t revision = 0;
		std::uint8_t committedSurfaceMask = PptDragCommittedSurfaceMask;
		bool ownsLayout = false;
		bool pending = false;
		bool released = false;
		bool persistencePending = false;
	};

	struct PptDragPublicationResult
	{
		bool replacedPending = false;
		std::uint64_t replacedRevision = 0;
		bool requestPair = false;
	};

	struct PptDragReleaseResult
	{
		PptLayoutState layout{};
		std::uint64_t revision = 0;
		bool tracked = false;
		bool pending = false;
		bool persist = false;
	};

	struct PptDragRollbackResult
	{
		PptLayoutState layout{};
		std::uint64_t revision = 0;
		bool tracked = false;
		bool discardedPending = false;
	};

	inline void BeginPptDragTracking(PptDragCommitTracker& tracker,
		const PptLayoutState& layout) noexcept
	{
		if (!tracker.ownsLayout)
		{
			tracker.committedLayout = layout;
			tracker.revision = 0;
			tracker.committedSurfaceMask = PptDragCommittedSurfaceMask;
			tracker.pending = false;
		}
		tracker.layout = layout;
		tracker.ownsLayout = true;
		tracker.released = false;
		tracker.persistencePending = false;
	}

	[[nodiscard]] inline PptDragPublicationResult PublishPptDragCandidate(
		PptDragCommitTracker& tracker, const PptLayoutState& layout,
		std::uint64_t revision) noexcept
	{
		const PptDragPublicationResult result{
			tracker.pending,
			tracker.pending ? tracker.revision : 0,
			false,
		};
		tracker.layout = layout;
		tracker.revision = revision;
		tracker.committedSurfaceMask = 0;
		tracker.ownsLayout = true;
		tracker.pending = true;
		tracker.released = false;
		tracker.persistencePending = false;
		return result;
	}

	[[nodiscard]] inline bool MarkPptDragSurfaceCommitted(
		PptDragCommitTracker& tracker, std::uint64_t revision,
		std::uint8_t surfaceMask) noexcept
	{
		if (!tracker.pending || tracker.revision != revision
			|| (surfaceMask & PptDragCommittedSurfaceMask) == 0)
			return false;
		tracker.committedSurfaceMask |= static_cast<std::uint8_t>(
			surfaceMask & PptDragCommittedSurfaceMask);
		if (tracker.committedSurfaceMask != PptDragCommittedSurfaceMask)
			return false;
		tracker.pending = false;
		tracker.committedLayout = tracker.layout;
		if (tracker.released && !tracker.persistencePending)
			tracker.ownsLayout = false;
		return true;
	}

	[[nodiscard]] inline PptDragReleaseResult ReleasePptDragTracking(
		PptDragCommitTracker& tracker, bool persist) noexcept
	{
		if (!tracker.ownsLayout) return {};
		tracker.released = true;
		tracker.persistencePending = persist && tracker.revision != 0; // 这里确认运行期交接，不代表写盘。
		const PptDragReleaseResult result{
			tracker.layout,
			tracker.revision,
			true,
			tracker.pending,
			tracker.persistencePending,
		};
		if (!tracker.pending && !tracker.persistencePending)
			tracker.ownsLayout = false;
		return result;
	}

	[[nodiscard]] inline bool CompletePptDragPersistence(
		PptDragCommitTracker& tracker, std::uint64_t revision) noexcept
	{
		if (!tracker.ownsLayout || tracker.revision != revision
			|| !tracker.persistencePending)
			return false;
		tracker.persistencePending = false;
		if (tracker.released && !tracker.pending)
			tracker.ownsLayout = false;
		return true;
	}

	[[nodiscard]] inline PptDragRollbackResult RollbackPptDragTracking(
		PptDragCommitTracker& tracker) noexcept
	{
		if (!tracker.ownsLayout) return {};
		const PptDragRollbackResult result{
			tracker.committedLayout,
			tracker.revision,
			true,
			tracker.pending,
		};
		tracker.layout = tracker.committedLayout;
		tracker.committedSurfaceMask = PptDragCommittedSurfaceMask;
		tracker.pending = false;
		tracker.released = true;
		tracker.persistencePending = false;
		tracker.ownsLayout = false;
		return result;
	}

	enum class PptNavigationDirection : std::uint8_t { None, Previous, Next };
	struct PptNavigationWaiting
	{
		std::uint64_t session = 0;
		std::uint64_t epoch = 0;
		PptNavigationDirection direction = PptNavigationDirection::None;
		bool waiting = false;
	};
	struct PptNavigationWaitingState
	{
		PptNavigationWaiting current;
		std::uint64_t activeSession = 0;
		std::uint64_t completedEpoch = 0;

		void BeginSession(std::uint64_t session) noexcept
		{
			if (!session || activeSession == session) return;
			current = {};
			activeSession = session;
			completedEpoch = 0;
		}
		bool Publish(std::uint64_t session, std::uint64_t epoch,
			PptNavigationDirection direction) noexcept
		{
			if (!session || session != activeSession || !epoch || epoch <= completedEpoch
				|| direction == PptNavigationDirection::None) return false;
			if (current.waiting && epoch <= current.epoch) return false;
			current = { session, epoch, direction, true };
			return true;
		}
		bool Complete(std::uint64_t session, std::uint64_t epoch) noexcept
		{
			if (!session || session != activeSession || !epoch) return false;
			// 完成可能先于锁外发布；即使尚无标记，也记住终态，拒绝迟到 Publish。
			completedEpoch = (std::max)(completedEpoch, epoch);
			if (!current.waiting || current.epoch != epoch) return false;
			current = {};
			return true;
		}
		bool Clear(std::uint64_t session = 0) noexcept
		{
			if (session && activeSession != session) return false;
			const bool changed = current.waiting;
			current = {};
			// 退出时退休整场；没有现存标记的在途发布也不能重新建立等待。
			activeSession = 0;
			completedEpoch = 0;
			return changed;
		}
	};

	struct PptState
	{
		std::uint64_t publicationRevision = 0;
		std::uint64_t targetRevision = 0;
		std::uint64_t pageAckEpoch = 0;
		PptRecovery::State recovery;
		// 白板期间放映控件不可见，但场次仍存活；菜单可用性不能由可见位推断。
		bool presentationActive = false;
		bool presentationVisible = false;
		bool whiteboardCovered = false;
		// 仅表示已观测到页面仍在准备；不授权输入，也不等同最终UI/Draw3回执。
		bool pagePreparing = false;
		// State=5 可先于总页数到达，不能用显示数字推断结束状态。
		bool endScreen = false;
		// 只供数字文本显示；业务命令、target和ACK始终使用原currentPage/totalPage。
		bool numericPageOverride = false;
		int displayedCurrentPage = -1, displayedTotalPage = -1;
		bool longPressEnabled = false;
		// 长按按输入设备单独开关；总开关 longPressEnabled 关闭时不起作用。
		bool longPressMouse = true, longPressTouch = false, longPressPen = true;
		// 闲置淡化时长（秒），0 表示关闭；来自 PPTHelper.IdleFadeSeconds 的发布快照。
		int idleFadeSeconds = 0;
		bool idleFadeBottomPair = true, idleFadeMiddlePair = true, idleFadeMainBar = false;
		int currentPage = -1;
		int totalPage = -1;
		PptNavigationWaiting navigationWaiting;
		PptLayoutState layout;
		// 帧内派生的 UI 全局尺度；不属于用户位置/控件倍率，不参与持久化。
		float uiScale = 0.0F;
		// 主栏已落地的小尺寸档位：翻页控件外框短边 42.5，箭头 1×1、页码 2×1。
		bool compactSize = false;
	};

	[[nodiscard]] constexpr bool IsPptEndPage(const PptState& ppt) noexcept
	{
		return ppt.endScreen || IsPptEndPage(ppt.currentPage, ppt.totalPage);
	}

	// 例行换页准备会在呈现后自行清除，不改变点击含义；真实故障保留原身份。
	[[nodiscard]] constexpr PptRecovery::State PptPressRecovery(const PptRecovery::State& value) noexcept
	{
		return value.kind == PptRecovery::Kind::None
			|| (value.kind == PptRecovery::Kind::Recovering && value.ordinaryPreparation) ? PptRecovery::State{} : value;
	}

	// 两次发布之间点击含义是否不变。页码、目标与准备进度变化不算；结束页会把“下一页”变成退出，按变化处理。
	[[nodiscard]] constexpr bool SamePptClickMeaning(const PptState& left, const PptState& right) noexcept
	{
		return left.layout.session == right.layout.session && left.layout.epoch == right.layout.epoch
			&& left.layout.pairVersions == right.layout.pairVersions
			&& left.layout.showBottomPair == right.layout.showBottomPair && left.layout.showMiddlePair == right.layout.showMiddlePair
			&& left.layout.bottomPairWidth == right.layout.bottomPairWidth && left.layout.bottomPairHeight == right.layout.bottomPairHeight
			&& left.layout.middlePairWidth == right.layout.middlePairWidth && left.layout.middlePairHeight == right.layout.middlePairHeight
			&& left.layout.bottomPairScale == right.layout.bottomPairScale && left.layout.middlePairScale == right.layout.middlePairScale
			&& left.presentationActive == right.presentationActive && left.presentationVisible == right.presentationVisible
			&& left.whiteboardCovered == right.whiteboardCovered && IsPptEndPage(left) == IsPptEndPage(right)
			&& PptPressRecovery(left.recovery) == PptPressRecovery(right.recovery);
	}

	[[nodiscard]] constexpr PptDirectionAction ResolvePptDirectionAction(
		bool next, const PptState& ppt) noexcept
	{
		if (!next) return PptDirectionAction::PreviousPage;
		return IsPptEndPage(ppt) ? PptDirectionAction::NextPageOnce : PptDirectionAction::NextPage;
	}

	// 按下时的输入设备决定这次按压能否长按：笔优先于触摸判断，其余按鼠标处理。
	[[nodiscard]] constexpr bool IsPptLongPressEnabledFor(const PptState& state, bool pen, bool touch) noexcept
	{
		return state.longPressEnabled && (pen ? state.longPressPen : touch ? state.longPressTouch : state.longPressMouse);
	}

	// 闲置背景/内容在渲染通道分别取上限，显隐透明度与命中始终独立。
	inline constexpr double PptIdleFadeOutSeconds = 0.5;
	inline constexpr double PptIdleFadeInSeconds = 0.15;
	inline constexpr int PptIdleFadeMaximumSeconds = 3600;
	// 控件发起翻页后，该时长内的页码变化视为控件自身结果，不触发外部翻页淡化。
	inline constexpr std::chrono::milliseconds PptControlNavigationGrace{ 3000 };

	struct PptIdleFadeInput
	{
		int timeoutSeconds = 0;
		bool eligible = false;
		bool engaged = false;
		bool externalTurn = false;
		std::chrono::steady_clock::time_point activity{};
		std::chrono::steady_clock::time_point now{};
	};

	struct PptIdleFadeDecision
	{
		bool dimmed = false;
		std::chrono::steady_clock::time_point wake = std::chrono::steady_clock::time_point::max();
	};

	[[nodiscard]] constexpr PptIdleFadeDecision ResolvePptIdleFade(
		const PptIdleFadeInput& input) noexcept
	{
		if (!input.eligible || input.timeoutSeconds <= 0 || input.engaged) return {};
		if (input.externalTurn) return { true };
		const auto deadline = input.activity + std::chrono::seconds(
			(std::min)(input.timeoutSeconds, PptIdleFadeMaximumSeconds));
		if (input.now >= deadline) return { true };
		return { false, deadline };
	}

	struct PptIdleFadeSnapshot
	{
		std::uint64_t session = 0;
		int timeoutSeconds = 0;
		bool visible = false, mainBar = false;
		bool operator==(const PptIdleFadeSnapshot&) const = default;
	};
	[[nodiscard]] PptIdleFadeSnapshot ReadPptIdleFadeSnapshot() noexcept;

	// 主栏由渲染 owner 记生命周期/保护边沿；输入只发布活动时间，外部翻页不参与。
	struct PptMainIdleFadeState
	{
		std::uint64_t session = 0;
		bool eligible = false, protectedLastFrame = false;
		std::chrono::steady_clock::time_point resetAt{};
		[[nodiscard]] PptIdleFadeDecision Update(const PptIdleFadeSnapshot& snapshot,
			bool sceneEligible, bool engaged, bool panelOpen,
			std::chrono::steady_clock::time_point activity,
			std::chrono::steady_clock::time_point now) noexcept
		{
			const bool next = sceneEligible && snapshot.visible && snapshot.mainBar
				&& snapshot.session != 0 && snapshot.timeoutSeconds > 0;
			const bool protectedNow = engaged || panelOpen;
			if (!next || !eligible || session != snapshot.session
				|| (protectedLastFrame && !protectedNow)) resetAt = now;
			session = snapshot.session; eligible = next; protectedLastFrame = protectedNow;
			return ResolvePptIdleFade({snapshot.timeoutSeconds, next, protectedNow, false,
				(std::max)(resetAt, activity), now});
		}
	};

	[[nodiscard]] constexpr bool IsPptExternalPageTurn(
		std::uint64_t previousSession, int previousPage,
		std::uint64_t session, int page, bool controlNavigationRecent) noexcept
	{
		return session != 0 && session == previousSession
			&& previousPage >= 0 && page >= 0 && page != previousPage
			&& !controlNavigationRecent;
	}

	[[nodiscard]] inline bool IsPptPagePreparing(const PptState& state) noexcept
	{
		return state.pagePreparing && state.presentationActive && state.presentationVisible
			&& state.layout.session != 0
			&& (state.recovery.kind == PptRecovery::Kind::None || state.recovery.kind == PptRecovery::Kind::Recovering);
	}

	[[nodiscard]] inline bool IsPptNavigationWaiting(
		const PptState& state, bool next) noexcept
	{
		const auto& waiting = state.navigationWaiting;
		return waiting.waiting && waiting.epoch != 0 && waiting.session == state.layout.session
			&& waiting.direction == (next ? PptNavigationDirection::Next
				: PptNavigationDirection::Previous);
	}

	[[nodiscard]] inline bool IsPptDragFrameOwned(
		const PptDragCommitTracker& tracker, const PptState& frame,
		std::size_t surfaceIndex) noexcept
	{
		if (surfaceIndex >= 4 || !tracker.ownsLayout
			|| tracker.layout.session != frame.layout.session
			|| tracker.layout.epoch != frame.layout.epoch) return false;
		const std::size_t pair = surfaceIndex / 2;
		if (tracker.layout.pairVersions[pair] != frame.layout.pairVersions[pair])
			return false;
		return pair == 0
			? tracker.layout.bottomPairWidth == frame.layout.bottomPairWidth
				&& tracker.layout.bottomPairHeight == frame.layout.bottomPairHeight
				&& tracker.layout.bottomPairScale == frame.layout.bottomPairScale
			: tracker.layout.middlePairWidth == frame.layout.middlePairWidth
				&& tracker.layout.middlePairHeight == frame.layout.middlePairHeight
				&& tracker.layout.middlePairScale == frame.layout.middlePairScale;
	}

	[[nodiscard]] inline bool IsPptDragGeometryAtTarget(
		const RECT& actualBounds, float actualScale,
		const RECT& targetBounds, float targetScale) noexcept
	{
		// 几何使用已拟合并舍入的像素矩形，不能把插值中间帧当作最终提交。
		return actualBounds.left == targetBounds.left
			&& actualBounds.top == targetBounds.top
			&& actualBounds.right == targetBounds.right
			&& actualBounds.bottom == targetBounds.bottom
			&& std::isfinite(actualScale) && std::isfinite(targetScale)
			&& std::abs(actualScale - targetScale) <= 0.0001F;
	}

	[[nodiscard]] inline bool MarkPptDragFrameCommitted(PptDragCommitTracker& tracker,
		const PptState& frame, std::size_t surfaceIndex) noexcept
	{
		if (surfaceIndex >= 4 || tracker.layout.session != frame.layout.session
			|| tracker.layout.epoch != frame.layout.epoch) return false;
		return MarkPptDragSurfaceCommitted(tracker, frame.layout.pairVersions[surfaceIndex / 2],
			static_cast<std::uint8_t>(1U << (surfaceIndex % 2)));
	}

	[[nodiscard]] inline bool MergePptPublication(const PptState& current,
		PptState& incoming) noexcept
	{
		if (incoming.layout.session < current.layout.session) return false;
		if (incoming.layout.session == current.layout.session
			&& (incoming.layout.epoch < current.layout.epoch
				|| (incoming.publicationRevision != 0
					&& incoming.publicationRevision < current.publicationRevision))) return false;
		if (incoming.layout.session == current.layout.session
			&& incoming.layout.epoch == current.layout.epoch)
		{
			if (incoming.layout.pairVersions[0] < current.layout.pairVersions[0])
			{
				incoming.layout.bottomPairWidth = current.layout.bottomPairWidth;
				incoming.layout.bottomPairHeight = current.layout.bottomPairHeight;
				incoming.layout.pairVersions[0] = current.layout.pairVersions[0];
			}
			if (incoming.layout.pairVersions[1] < current.layout.pairVersions[1])
			{
				incoming.layout.middlePairWidth = current.layout.middlePairWidth;
				incoming.layout.middlePairHeight = current.layout.middlePairHeight;
				incoming.layout.pairVersions[1] = current.layout.pairVersions[1];
			}
		}
		return true;
	}

	struct PptPageCommitState
	{
		std::uint64_t session = 0;
		std::uint64_t target = 0;
		int current = -1;
		int total = -1;
		std::uint64_t pageAckEpoch = 0;
		std::uint8_t required = 0;
		std::uint8_t committed = 0;
		bool acknowledged = false;
		std::uint8_t presentedPpt = 0;
		std::uint8_t pendingPptPresentation = 0;
		PptRecovery::State recovery;

		void BeginSurface(std::uint8_t mask) noexcept
		{
			pendingPptPresentation |= mask;
		}

		void FinishSurface(std::uint8_t mask, bool visiblePpt) noexcept
		{
			pendingPptPresentation &= static_cast<std::uint8_t>(~mask);
			if (visiblePpt) presentedPpt |= mask;
			else presentedPpt &= static_cast<std::uint8_t>(~mask);
		}

		void Publish(const PptState& state, std::uint8_t visibleMask) noexcept
		{
			if (session != state.layout.session || target != state.targetRevision
				|| current != state.currentPage || total != state.totalPage
				|| pageAckEpoch != state.pageAckEpoch || recovery != state.recovery)
			{
				const auto visible = presentedPpt;
				const auto pending = pendingPptPresentation;
				*this = { state.layout.session, state.targetRevision,
					state.currentPage, state.totalPage, state.pageAckEpoch };
				presentedPpt = visible;
				pendingPptPresentation = pending;
				recovery = state.recovery;
			}
			// 隐藏目标不是 HWND 已隐藏；淡出旧数字或未完成的呈现仍须交接。
			const auto requiredMask = static_cast<std::uint8_t>(visibleMask
				| presentedPpt | pendingPptPresentation);
			committed &= static_cast<std::uint8_t>(~(requiredMask & ~required));
			required = requiredMask;
		}

		bool Commit(const PptState& state, std::uint8_t mask) noexcept
		{
			if (session != state.layout.session || target != state.targetRevision
				|| current != state.currentPage || total != state.totalPage
				|| pageAckEpoch != state.pageAckEpoch || recovery != state.recovery
				|| state.recovery.kind != PptRecovery::Kind::None || state.recovery.revision != 0) return false;
			committed |= mask;
			if (acknowledged || session == 0 || target == 0
				|| current == 0 || current < -1 || total <= 0 ||
				(committed & required) != required)
				return false;
			acknowledged = true;
			return true;
		}
	};

	struct WhiteboardState
	{
		// 布局目标可先于 Draw3/Freeze 背景就绪，供反向重入立即重定向动画。
		bool expandedLayoutTarget = false;
		bool active = false;
		int currentPage = 1;
		int totalPage = 1;
		bool previousEnabled = false;
		bool previousInteractive = false;
		bool pageEnabled = true;
		bool pageInteractive = true;
		bool nextEnabled = true;
		bool nextInteractive = true;
		bool nextIsAdd = false;
		bool switching = false;
		std::uint64_t generation = 0;
		std::uint32_t backgroundRgb = 0x123B32;
		int pattern = 0;
		bool unsaved = false;
		int menu = 0;
	};


	// 同一页的主题回执保留当前菜单；换页、事务锁定或代次替换会退休旧的菜单身份。
	[[nodiscard]] inline WhiteboardState ResolveHostedPageSnapshot(const WhiteboardState& previous,
		const Whiteboard::PageState& page, std::uint32_t rgb, int pattern, bool unsaved,
		std::uint64_t generation) noexcept
	{
		WhiteboardState next;
		next.active = next.expandedLayoutTarget = true;
		next.currentPage = page.currentPage;
		next.totalPage = page.totalPage;
		next.previousEnabled = page.previousEnabled;
		next.pageEnabled = page.pageEnabled;
		next.nextEnabled = page.nextEnabled;
		next.previousInteractive = page.previousInteractive;
		next.pageInteractive = page.pageInteractive;
		next.nextInteractive = page.nextInteractive;
		next.nextIsAdd = page.nextIsAdd;
		next.switching = page.switching;
		next.generation = generation;
		next.backgroundRgb = rgb;
		next.pattern = pattern;
		next.unsaved = unsaved;
		if (!page.switching && previous.currentPage == page.currentPage && previous.generation == generation)
			next.menu = previous.menu;
		return next;
	}
	[[nodiscard]] constexpr int ResolveHostedPageMenu(unsigned side, std::uint32_t id, int current) noexcept
	{
		if (side != 0) return current;
		if (id == 5) return current ? 0 : 1;
		if (id == 8 && current) return current == 2 ? 1 : 2;
		if (id == 6 || id == 7) return 0;
		return current;
	}

	[[nodiscard]] inline bool ArePptStatesEquivalent(
		const PptState& left, const PptState& right) noexcept
	{
		auto SameFloat = [](float first, float second) noexcept
			{
				return first == second
					|| (std::isnan(first) && std::isnan(second));
			};
		return left.targetRevision == right.targetRevision
			&& left.pageAckEpoch == right.pageAckEpoch
			&& left.recovery == right.recovery
			&& left.layout.session == right.layout.session
			&& left.layout.epoch == right.layout.epoch
			&& left.layout.pairVersions == right.layout.pairVersions
			&& left.presentationActive == right.presentationActive
			&& left.presentationVisible == right.presentationVisible
			&& left.whiteboardCovered == right.whiteboardCovered
			&& left.pagePreparing == right.pagePreparing
			&& left.endScreen == right.endScreen
			&& left.numericPageOverride == right.numericPageOverride
			&& left.displayedCurrentPage == right.displayedCurrentPage
			&& left.displayedTotalPage == right.displayedTotalPage
			&& left.longPressEnabled == right.longPressEnabled
			&& left.longPressMouse == right.longPressMouse
			&& left.longPressTouch == right.longPressTouch
			&& left.longPressPen == right.longPressPen
			&& left.idleFadeSeconds == right.idleFadeSeconds
			&& left.idleFadeBottomPair == right.idleFadeBottomPair
			&& left.idleFadeMiddlePair == right.idleFadeMiddlePair
			&& left.idleFadeMainBar == right.idleFadeMainBar
			&& left.currentPage == right.currentPage
			&& left.totalPage == right.totalPage
			&& left.navigationWaiting.session == right.navigationWaiting.session
			&& left.navigationWaiting.epoch == right.navigationWaiting.epoch
			&& left.navigationWaiting.direction == right.navigationWaiting.direction
			&& left.navigationWaiting.waiting == right.navigationWaiting.waiting
			&& SameFloat(left.layout.bottomPairWidth,
				right.layout.bottomPairWidth)
			&& SameFloat(left.layout.bottomPairHeight,
				right.layout.bottomPairHeight)
			&& SameFloat(left.layout.middlePairWidth,
				right.layout.middlePairWidth)
			&& SameFloat(left.layout.middlePairHeight,
				right.layout.middlePairHeight)
			&& SameFloat(left.layout.bottomPairScale,
				right.layout.bottomPairScale)
			&& SameFloat(left.layout.middlePairScale,
				right.layout.middlePairScale)
			&& left.layout.showBottomPair == right.layout.showBottomPair
			&& left.layout.showMiddlePair == right.layout.showMiddlePair
			&& left.layout.rememberPosition == right.layout.rememberPosition;
	}

	[[nodiscard]] constexpr bool AreWhiteboardStatesEquivalent(
		const WhiteboardState& left, const WhiteboardState& right) noexcept
	{
		return left.expandedLayoutTarget == right.expandedLayoutTarget
			&& left.active == right.active
			&& left.currentPage == right.currentPage
			&& left.totalPage == right.totalPage
			&& left.previousEnabled == right.previousEnabled
			&& left.previousInteractive == right.previousInteractive
			&& left.pageEnabled == right.pageEnabled
			&& left.pageInteractive == right.pageInteractive
			&& left.nextEnabled == right.nextEnabled
			&& left.nextInteractive == right.nextInteractive
			&& left.nextIsAdd == right.nextIsAdd
			&& left.switching == right.switching
			&& left.generation == right.generation
			&& left.backgroundRgb == right.backgroundRgb && left.pattern == right.pattern
			&& left.unsaved == right.unsaved && left.menu == right.menu;
	}

	struct PptContinuousPress
	{
		std::uint64_t id = 0;
		bool dispatched = false;

		[[nodiscard]] constexpr bool Dispatch(std::uint64_t expected, PptDirectionAction action) noexcept
		{
			if (!id || id != expected || !IsPptDirectionActionRepeatable(action)) return false;
			dispatched = true;
			return true;
		}

		[[nodiscard]] constexpr std::uint64_t Retire(std::uint64_t expected) noexcept
		{
			if (!id || id != expected) return 0;
			const auto ended = dispatched ? id : 0;
			*this = {};
			return ended;
		}
	};

	struct PptCallbacks
	{
		std::function<void(const Business::PptSessionToken&, std::uint64_t)> previousPage;
		std::function<void(const Business::PptSessionToken&, std::uint64_t)> nextPage;
		std::function<void()> viewShow;
		std::function<void(std::size_t, PptLayoutState)> commitPosition;
		std::function<void(std::uint64_t, std::uint64_t, int, int, std::uint64_t)> pagePresented;
		std::function<void(PptRecovery::State)> retryCanvas;
		std::function<void(bool, std::uint64_t, const Business::PptSessionToken&, std::uint64_t)> repeatPage;
		std::function<void(std::uint64_t)> endContinuousPress;
	};

	struct WhiteboardCallbacks
	{
		std::function<void()> previousPage;
		std::function<void()> nextPage;
		std::function<void(std::uint32_t, int, std::uint64_t, int)> changeTheme;
		// 宿主接管首次打开，收到主栏让位确认后再提交菜单。主题子页沿用同一请求。
		std::function<void()> requestMenu;
		std::function<void()> cancelMenu;
	};


	// 两个分页场景与命中候选归各自白板宿主所有，只在 Draw3 绘制线程推进。
	class WhiteboardPages
	{
	public:
		using Time = std::chrono::steady_clock::time_point;
		WhiteboardPages();
		~WhiteboardPages();
		void Update(int currentPage, int totalPage, bool switching, std::uint32_t rgb,
			int pattern, bool unsaved, std::uint64_t generation);
		void SetWake(std::function<void()> wake);
		RECT Prepare(unsigned side, RECT body, float scale, BarSizeMode sizeMode, Time now, POINT clientOrigin = {}, bool settleAnimations = false);
		HRESULT Draw(unsigned side, ID2D1DeviceContext*, std::uint64_t deviceGeneration, Time now, bool settleAnimations = false);
		void DrawEnded(unsigned side, HRESULT result);
		RECT VisitLabelsForTest(unsigned side, const std::function<void(const std::wstring&, RECT)>&) const;
		void Accept(unsigned side);
		void Discard(unsigned side);
		bool HitTest(unsigned side, POINT screen) const;
		std::function<bool(POINT)> NavigationHit(unsigned side) const;
		bool ButtonPoint(unsigned side, unsigned id, POINT& screen) const;
		void PointerDown(unsigned side, POINT screen);
		void PointerMove(unsigned side, POINT screen);
		void PointerUp(unsigned side, POINT screen, const WhiteboardCallbacks&, std::uint64_t generation, int currentPage);
		void PointerCancel(unsigned side);
		void PointerLeave(unsigned side);
		void Withdraw(unsigned side);
		[[nodiscard]] std::uint64_t AcceptedGeneration(unsigned side) const;
		void OpenMenu();
		void DismissMenu();
		void ReleaseDeviceResources();
		[[nodiscard]] Time NextDue(unsigned side, Time now, bool settleAnimations = false) const;
		[[nodiscard]] Time BusinessDeadline(unsigned side) const;
		// 本批计划（表面帧管线，ui3-layers.md §7.1）：分类 → 开帧 → 业务与刷新解析，返回块局部损伤与修订号；
		// 不出帧时返回空损伤（非整块）、不开计划。finalFrame 为本块自己的末帧（Q-D3 A，各块独立锁存）。
		// 像素在 DrawEnded 光栅成功时受理；Accept 只提交命中与面板。
		[[nodiscard]] Inkeys::UI::UI3::SurfaceDamage Plan(unsigned side, bool settleAnimations, bool debug, bool* finalFrame = nullptr);
		[[nodiscard]] std::uint64_t Revision() const;
		[[nodiscard]] const WhiteboardState& State() const;
		void Invoke(unsigned side, std::uint32_t button, const WhiteboardCallbacks&);
		void Invoke(unsigned side, std::uint32_t button, const WhiteboardCallbacks&, std::uint64_t generation, int currentPage);
		// 插件界面服务：列出翻页与菜单的按钮，以及不经指针按下其中一个。usable 表示白板正在使用。
		[[nodiscard]] Inkeys::Plugin::UiElementSet PluginElements(bool usable) const;
		bool InvokePlugin(std::string_view id, const WhiteboardCallbacks&);
	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};

	struct ResolvedSurfaceLayout
	{
		RECT logicalBounds{};
		float scale = 1.0F;
		WorkspaceMode mode = WorkspaceMode::Hidden;
		bool visible = false;
		bool vertical = false;
	};

	// 配置范围只约束输入；已完成屏幕/资源适配的乘积不能再套用输入范围。
	[[nodiscard]] inline float NormalizeScale(float scale) noexcept
	{
		if (!std::isfinite(scale) || scale <= 0.0F) return 1.0F;
		return (std::max)(scale, 1.0F / 65536.0F);
	}

	[[nodiscard]] inline float NormalizeDpiScale(float scale) noexcept
	{
		return std::clamp(NormalizeScale(scale), 0.5F, 4.0F);
	}

	[[nodiscard]] inline float NormalizeRuntimeControlScale(float scale) noexcept
	{
		return (std::min)(NormalizeScale(scale), 3.0F);
	}

	[[nodiscard]] inline float ResolvePptUiScale(float dpiScale, float uiScale) noexcept
	{
		return std::isfinite(uiScale) && uiScale > 0.0F
			? NormalizeScale(uiScale) : NormalizeDpiScale(dpiScale);
	}

	struct PptDragPresentationTarget
	{
		RECT bounds{};
		LONG deltaX = 0;
		LONG deltaY = 0;
		bool pureTranslation = false;
	};

	[[nodiscard]] inline PptDragPresentationTarget
		ResolvePptDragPresentationTarget(
			const ResolvedSurfaceLayout& previous,
			const ResolvedSurfaceLayout& candidate,
			LONG presentationOutsetPixels) noexcept
	{
		PptDragPresentationTarget result;
		result.deltaX = candidate.logicalBounds.left
			- previous.logicalBounds.left;
		result.deltaY = candidate.logicalBounds.top
			- previous.logicalBounds.top;
		result.pureTranslation = previous.mode == candidate.mode
			&& previous.visible && candidate.visible
			&& NormalizeScale(previous.scale) == NormalizeScale(candidate.scale)
			&& candidate.logicalBounds.right - previous.logicalBounds.right
				== result.deltaX
			&& candidate.logicalBounds.bottom - previous.logicalBounds.bottom
				== result.deltaY;
		if (!result.pureTranslation) return result;

		// 目标使用候选的绝对逻辑位置，锁忙后覆盖旧候选也不会少走位移。
		const LONG outset = (std::max)(0L, presentationOutsetPixels);
		result.bounds = RECT{
			candidate.logicalBounds.left - outset,
			candidate.logicalBounds.top - outset,
			candidate.logicalBounds.right + outset,
			candidate.logicalBounds.bottom + outset,
		};
		return result;
	}

	[[nodiscard]] constexpr bool IsPageControlFrameRevisionCurrent(
		std::uint64_t frameRevision, std::uint64_t currentRevision) noexcept
	{
		return frameRevision == currentRevision;
	}

	[[nodiscard]] inline bool ShouldApplyPageControlSceneBounds(
		bool applied, const RECT& previousBounds, float previousScale,
		const RECT& candidateBounds, float candidateScale) noexcept
	{
		candidateScale = NormalizeScale(candidateScale);
		return !applied
			|| previousBounds.left != candidateBounds.left
			|| previousBounds.top != candidateBounds.top
			|| previousBounds.right != candidateBounds.right
			|| previousBounds.bottom != candidateBounds.bottom
			|| previousScale != candidateScale;
	}


	// 原生四窗随放映保活和显隐；独立白板覆盖期间四窗全部退场。
	[[nodiscard]] constexpr WorkspaceMode ResolvePptWindowMode(Surface surface, const PptState& ppt) noexcept
	{
		if (ppt.whiteboardCovered) return WorkspaceMode::Hidden;
		const bool bottom = surface == Surface::BottomLeft || surface == Surface::BottomRight;
		return (bottom ? ppt.presentationActive && ppt.layout.showBottomPair
			: ppt.presentationVisible && ppt.layout.showMiddlePair)
			? WorkspaceMode::PptCompact : WorkspaceMode::Hidden;
	}

	[[nodiscard]] inline WorkspaceMode ResolveWorkspaceMode(
		Surface surface, const PptState& ppt,
		const WhiteboardState& whiteboard, bool whiteboardMinimized = false) noexcept
	{
		if (whiteboard.active && whiteboardMinimized) return WorkspaceMode::Hidden;
		const bool bottom = surface == Surface::BottomLeft
			|| surface == Surface::BottomRight;
		if (whiteboard.expandedLayoutTarget)
			return bottom ? WorkspaceMode::WhiteboardExpanded
				: WorkspaceMode::Hidden;
		// 白板事务只暂时遮挡放映；共享底栏由场次事实保活，不经历隐藏/重新淡入。
		if (bottom) return ppt.presentationActive && ppt.layout.showBottomPair
			? WorkspaceMode::PptCompact : WorkspaceMode::Hidden;
		if (ppt.presentationVisible && ppt.layout.showMiddlePair)
			return WorkspaceMode::PptCompact;
		return WorkspaceMode::Hidden;
	}

	[[nodiscard]] inline bool ShouldAnimateWorkspaceLayout(
		Surface surface, WorkspaceMode previousMode, WorkspaceMode desiredMode,
		bool previouslyVisible) noexcept
	{
		if (previousMode == desiredMode) return false;
		const bool bottom = surface == Surface::BottomLeft
			|| surface == Surface::BottomRight;
		// 底栏从隐藏态出现时直接采用目标布局，仅执行渐显。
		return !bottom || previouslyVisible;
	}

	[[nodiscard]] constexpr bool ShouldPreserveSurfaceBoundsWhileHiding(
		Surface surface) noexcept
	{
		// 底栏在当前位置渐隐；只有两侧控件保留既有侧向退场。
		return surface == Surface::BottomLeft
			|| surface == Surface::BottomRight;
	}

	[[nodiscard]] constexpr bool ShouldKeepPageControlWindowVisible(
		bool targetVisible, bool exitTransitionActive) noexcept
	{
		// 共享光源请求不得延长隐藏生命周期；只由固定退场时限保活。
		return targetVisible || exitTransitionActive;
	}

	[[nodiscard]] constexpr bool ShouldSubscribePageControlLighting(
		bool targetVisible, bool exitTransitionActive) noexcept
	{
		return targetVisible || exitTransitionActive;
	}

	[[nodiscard]] constexpr bool ShouldNotifyPageControlCursorEntered(
		bool alreadyInside, bool translatingTouch,
		bool pointerGeneratedMouse) noexcept
	{
		return !alreadyInside && !translatingTouch
			&& !pointerGeneratedMouse;
	}

	[[nodiscard]] constexpr bool ShouldLockSurfaceInput(
		bool targetVisible, bool transitionActive,
		bool workspaceSwitching) noexcept
	{
		return !targetVisible || transitionActive || workspaceSwitching;
	}

	[[nodiscard]] constexpr bool ShouldContinuePageControlFrame(
		bool targetVisible, bool transitionDeadlineActive,
		bool boundsAnimationActive, bool sceneAnimationActive,
		bool longPressActive) noexcept
	{
		return transitionDeadlineActive || (targetVisible
			&& (boundsAnimationActive || sceneAnimationActive
				|| longPressActive));
	}

	[[nodiscard]] constexpr bool WhiteboardWorkspaceSwitching(
		const WhiteboardState& whiteboard) noexcept
	{
		return whiteboard.switching
			|| whiteboard.expandedLayoutTarget != whiteboard.active;
	}

	struct StableBackingResolution
	{
		SIZE size{ 1, 1 };
		bool changed = false;
		bool fits = true;
	};

	struct PageControlSurfaceBudget
	{
		float presentationOutsetDip = 10.0F;
		unsigned bitmapLimit = 16384;
	};

	[[nodiscard]] inline PageControlSurfaceBudget ResolvePageControlGroupBudget(
		const std::array<PageControlSurfaceBudget, 4>& surfaces,
		std::uint8_t visibleMask) noexcept
	{
		PageControlSurfaceBudget group;
		for (std::size_t index = 0; index < surfaces.size(); ++index)
		{
			if ((visibleMask & (1U << index)) == 0) continue;
			group.presentationOutsetDip = (std::max)(
				group.presentationOutsetDip, surfaces[index].presentationOutsetDip);
			group.bitmapLimit = (std::min)(group.bitmapLimit,
				(std::max)(1U, surfaces[index].bitmapLimit));
		}
		return group;
	}

	[[nodiscard]] inline StableBackingResolution ResolveStableBackingSize(
		SIZE current, SIZE presentation, SIZE targetContent,
		LONG currentOutset, double currentScale, double targetScale,
		unsigned bitmapLimit = 16384) noexcept
	{
		const LONG limit = static_cast<LONG>((std::max)(1U,
			(std::min)(bitmapLimit, 16384U)));
		current.cx = (std::max)(1L, current.cx);
		current.cy = (std::max)(1L, current.cy);
		presentation.cx = (std::max)(1L, presentation.cx);
		presentation.cy = (std::max)(1L, presentation.cy);
		targetContent.cx = (std::max)(1L, targetContent.cx);
		targetContent.cy = (std::max)(1L, targetContent.cy);
		currentOutset = (std::max)(0L, currentOutset);
		if (!std::isfinite(currentScale) || currentScale <= 0.0)
			currentScale = 1.0;
		if (!std::isfinite(targetScale) || targetScale <= 0.0)
			targetScale = currentScale;
		const LONG targetOutset = static_cast<LONG>(std::ceil(
			static_cast<double>(currentOutset)
				* (std::max)(1.0, targetScale / currentScale)));
		const SIZE resolved{
			(std::min)(limit, (std::max)({ current.cx, presentation.cx,
				targetContent.cx + targetOutset * 2 })),
			(std::min)(limit, (std::max)({ current.cy, presentation.cy,
				targetContent.cy + targetOutset * 2 })),
		};
		return { resolved, resolved.cx != current.cx || resolved.cy != current.cy,
			presentation.cx <= limit && presentation.cy <= limit
			&& targetContent.cx + targetOutset * 2 <= limit
			&& targetContent.cy + targetOutset * 2 <= limit };
	}

	[[nodiscard]] inline LONG ResolvePageControlBottomInsetPixels(float dpiScale) noexcept
	{
		// PPT/白板底边距是屏幕 DIP，不随主栏 UI 倍率或 PPT 局部倍率扩大。
		return static_cast<LONG>(std::lround(PageControlGapDip * NormalizeDpiScale(dpiScale)));
	}

	[[nodiscard]] inline LONG ResolvePageControlVisibleBottomOffsetPixels(double heightDip, float scale) noexcept
	{
		// 公共背景的描边以轮廓线为中心；布局锚定可见外沿，不能按透明 HWND 包络留边。
		return static_cast<LONG>(std::ceil((heightDip + ButtonFrameThicknessDip / 2.0) * scale));
	}

	[[nodiscard]] inline ResolvedSurfaceLayout ResolveSurfaceLayout(
		Surface surface, const RECT& monitor, float dpiScale,
		const PptState& ppt, const WhiteboardState& whiteboard) noexcept
	{
		ResolvedSurfaceLayout result;
		result.mode = ResolveWorkspaceMode(surface, ppt, whiteboard);
		result.visible = result.mode != WorkspaceMode::Hidden;
		result.vertical = surface == Surface::MiddleLeft
			|| surface == Surface::MiddleRight;
		const bool left = surface == Surface::BottomLeft
			|| surface == Surface::MiddleLeft;
		// 所有分页 UI 共用主栏全局尺度；白板只隔离 PPT 的局部倍率与位置。
		float scale = ResolvePptUiScale(dpiScale, ppt.uiScale);
		const auto sizeMode = ppt.compactSize ? BarSizeMode::Compact : BarSizeMode::Large;
		const double longSide = ::BarPptPaginationLongSide(sizeMode);
		const double shortSide = ::BarPptPaginationShortSide(sizeMode);
		double widthDip = result.vertical ? shortSide : longSide;
		double heightDip = result.vertical ? longSide : shortSide;
		if (result.mode == WorkspaceMode::WhiteboardExpanded)
		{
			widthDip = surface == Surface::BottomLeft
				? ::BarWhiteboardPaginationLeftWidth(sizeMode)
				: ::BarWhiteboardPaginationWidth(sizeMode);
			heightDip = ::BarWhiteboardPaginationHeight(sizeMode);
		}
		else if (result.vertical)
			scale *= NormalizeRuntimeControlScale(ppt.layout.middlePairScale);
		else
			scale *= NormalizeRuntimeControlScale(ppt.layout.bottomPairScale);
		result.scale = scale;
		const LONG width = (std::max)(1L,
			static_cast<LONG>(std::lround(widthDip * scale)));
		const LONG height = (std::max)(1L,
			static_cast<LONG>(std::lround(heightDip * scale)));
		const LONG edge = static_cast<LONG>(std::lround(
			PageControlGapDip * scale));

		LONG x = monitor.left;
		LONG y = monitor.top;
		if (result.mode == WorkspaceMode::WhiteboardExpanded)
		{
			// Whiteboard 始终锚定左右下角，不读取或继承 PPT 用户位置。
			x = left ? monitor.left + edge
				: monitor.right - edge - width;
			y = monitor.bottom - ResolvePageControlBottomInsetPixels(dpiScale)
				- ResolvePageControlVisibleBottomOffsetPixels(heightDip, scale);
		}
		else if (result.vertical)
		{
			const LONG offsetX = static_cast<LONG>(std::lround(
				ppt.layout.middlePairWidth));
			const LONG offsetY = static_cast<LONG>(std::lround(
				ppt.layout.middlePairHeight));
			x = left ? monitor.left + edge + offsetX
				: monitor.right - edge - offsetX - width;
			y = monitor.top + (monitor.bottom - monitor.top - height) / 2
				- offsetY;
		}
		else
		{
			const LONG offsetX = static_cast<LONG>(std::lround(
				ppt.layout.bottomPairWidth));
			const LONG offsetY = static_cast<LONG>(std::lround(
				ppt.layout.bottomPairHeight));
			x = left ? monitor.left + edge + offsetX
				: monitor.right - edge - offsetX - width;
			y = monitor.bottom - ResolvePageControlBottomInsetPixels(dpiScale) - offsetY
				- ResolvePageControlVisibleBottomOffsetPixels(heightDip, scale);
		}
		result.logicalBounds = RECT{ x, y, x + width, y + height };
		return result;
	}

	[[nodiscard]] inline bool OverlapsWithGap(
		const RECT& first, const RECT& second, LONG gap) noexcept
	{
		return first.left < second.right + gap
			&& first.right + gap > second.left
			&& first.top < second.bottom + gap
			&& first.bottom + gap > second.top;
	}

	[[nodiscard]] inline PptLayoutState ClampPageControlLayout(
		Surface moved, const RECT& monitor, float dpiScale,
		PptLayoutState layout, float uiScale = 0.0F, bool compact = false) noexcept
	{
		const auto sizeMode = compact ? BarSizeMode::Compact : BarSizeMode::Large;
		const double longSide = ::BarPptPaginationLongSide(sizeMode);
		const double shortSide = ::BarPptPaginationShortSide(sizeMode);
		const float width = static_cast<float>((std::max)(1L,
			monitor.right - monitor.left));
		const float height = static_cast<float>((std::max)(1L,
			monitor.bottom - monitor.top));
		const bool bottom = moved == Surface::BottomLeft
			|| moved == Surface::BottomRight;
		if (bottom)
		{
			const float scale = ResolvePptUiScale(dpiScale, uiScale)
				* NormalizeRuntimeControlScale(layout.bottomPairScale);
			const double controlWidth = longSide;
			const double controlHeight = shortSide;
			layout.bottomPairWidth = (std::clamp)(layout.bottomPairWidth,
				0.0F, (std::max)(0.0F, width / 2.0F
					- static_cast<float>((controlWidth + PageControlGapDip) * scale)));
			layout.bottomPairHeight = (std::clamp)(layout.bottomPairHeight,
				0.0F, (std::max)(0.0F, height
					- static_cast<float>(ResolvePageControlVisibleBottomOffsetPixels(controlHeight, scale))
					- static_cast<float>(PageControlGapDip * scale)
					- static_cast<float>(ResolvePageControlBottomInsetPixels(dpiScale))));
		}
		else
		{
			const float scale = ResolvePptUiScale(dpiScale, uiScale)
				* NormalizeRuntimeControlScale(layout.middlePairScale);
			layout.middlePairWidth = (std::clamp)(layout.middlePairWidth,
				0.0F, (std::max)(0.0F, width / 2.0F
					- static_cast<float>((shortSide
						+ PageControlGapDip) * scale)));
			const float verticalLimit = (std::max)(0.0F,
				height / 2.0F - static_cast<float>(
					(longSide / 2.0
						+ PageControlGapDip) * scale));
			layout.middlePairHeight = (std::clamp)(layout.middlePairHeight,
				-verticalLimit, verticalLimit);
		}
		return layout;
	}

	[[nodiscard]] inline bool PageControlGroupsOverlap(
		const RECT& monitor, float dpiScale, const PptState& ppt,
		LONG gap) noexcept
	{
		for (const Surface bottom : { Surface::BottomLeft, Surface::BottomRight })
		{
			const auto bottomLayout = ResolveSurfaceLayout(bottom, monitor,
				dpiScale, ppt, {});
			if (!bottomLayout.visible) continue;
			for (const Surface middle : { Surface::MiddleLeft, Surface::MiddleRight })
			{
				const auto middleLayout = ResolveSurfaceLayout(middle, monitor,
					dpiScale, ppt, {});
				if (middleLayout.visible && OverlapsWithGap(bottomLayout.logicalBounds,
					middleLayout.logicalBounds, gap)) return true;
			}
		}
		return false;
	}

	struct PptDragCandidateResult
	{
		PptLayoutState layout;
		bool clamped = false;
		bool collisionRejected = false;
		bool centerSnapped = false;
		bool centerBlocked = false;
	};

	[[nodiscard]] inline PptDragCandidateResult ResolvePptDragCandidate(
		Surface moved, const RECT& monitor, float dpiScale,
		const PptState& ppt, PptLayoutState candidate,
		const PptLayoutState& feasible, double centerSnapDistanceDip) noexcept
	{
		const bool bottom = moved == Surface::BottomLeft
			|| moved == Surface::BottomRight;
		PptDragCandidateResult result{ ppt.layout };
		// 原始采样只提供当前 pair 的位置；边界/障碍始终使用本帧实际布局倍率。
		auto currentCandidate = ppt.layout;
		if (bottom)
		{
			currentCandidate.bottomPairWidth = candidate.bottomPairWidth;
			currentCandidate.bottomPairHeight = candidate.bottomPairHeight;
		}
		else
		{
			currentCandidate.middlePairWidth = candidate.middlePairWidth;
			currentCandidate.middlePairHeight = candidate.middlePairHeight;
		}
		const auto clamped = ClampPageControlLayout(moved, monitor, dpiScale, currentCandidate, ppt.uiScale, ppt.compactSize);
		result.clamped = bottom
			? candidate.bottomPairWidth != clamped.bottomPairWidth
				|| candidate.bottomPairHeight != clamped.bottomPairHeight
			: candidate.middlePairWidth != clamped.middlePairWidth
				|| candidate.middlePairHeight != clamped.middlePairHeight;
		if (bottom)
		{
			result.layout.bottomPairWidth = clamped.bottomPairWidth;
			result.layout.bottomPairHeight = clamped.bottomPairHeight;
		}
		else
		{
			result.layout.middlePairWidth = clamped.middlePairWidth;
			result.layout.middlePairHeight = clamped.middlePairHeight;
		}
		const LONG gap = static_cast<LONG>(std::lround(
			PageControlGapDip * NormalizeDpiScale(dpiScale)));
		auto Collides = [&](const PptLayoutState& layout)
		{
			PptState next = ppt;
			next.layout = layout;
			return PageControlGroupsOverlap(monitor, dpiScale, next, gap);
		};
		// 只在用户采样时吸附；两轴额外距离共用屏幕 DIP，不含现有间隙和控件倍率。
		if (!bottom && std::isfinite(centerSnapDistanceDip)
			&& centerSnapDistanceDip >= 0.0
			&& std::abs(result.layout.middlePairHeight)
				<= centerSnapDistanceDip * NormalizeDpiScale(dpiScale)
			&& result.layout.middlePairWidth
				<= centerSnapDistanceDip * NormalizeDpiScale(dpiScale))
		{
			auto centered = result.layout;
			centered.middlePairHeight = 0.0F;
			if (!Collides(centered))
			{
				result.layout = centered;
				result.centerSnapped = true;
				return result;
			}
			result.centerBlocked = true;
		}
		if (Collides(result.layout))
		{
			result.collisionRejected = true;
			if (bottom)
			{
				result.layout.bottomPairWidth = feasible.bottomPairWidth;
				result.layout.bottomPairHeight = feasible.bottomPairHeight;
			}
			else
			{
				result.layout.middlePairWidth = feasible.middlePairWidth;
				result.layout.middlePairHeight = feasible.middlePairHeight;
			}
		}
		return result;
	}

	[[nodiscard]] inline PptState ResolveRuntimePageControlLayout(
		const RECT& monitor, float dpiScale, PptState ppt,
		float presentationOutsetDip = 10.0F, unsigned bitmapLimit = 16384) noexcept
	{
		const bool bottomVisible = ppt.presentationActive && ppt.layout.showBottomPair;
		const bool middleVisible = ppt.presentationVisible && ppt.layout.showMiddlePair;
		if (!bottomVisible && !middleVisible) return ppt;
		const float normalizedDpi = ResolvePptUiScale(dpiScale, ppt.uiScale);
		const float width = static_cast<float>((std::max)(1L,
			monitor.right - monitor.left));
		const float height = static_cast<float>((std::max)(1L,
			monitor.bottom - monitor.top));
		const LONG gap = static_cast<LONG>(std::lround(
			PageControlGapDip * NormalizeDpiScale(dpiScale)));

		auto FitScale = [&](bool visible, bool bottom, double controlWidth,
			double controlHeight, float& userScale)
		{
			if (!visible) return;
			const float maximum = (std::min)(
				width / static_cast<float>((controlWidth + PageControlGapDip) * 2.0
					* normalizedDpi),
				// 底部可见高度包含半个共享描边，并为其向外取整预留至多一像素。
				bottom ? (std::max)(0.0F, height - static_cast<float>(ResolvePageControlBottomInsetPixels(dpiScale)) - 1.0F)
					/ static_cast<float>((controlHeight + PageControlGapDip + ButtonFrameThicknessDip / 2.0) * normalizedDpi)
					: height / static_cast<float>((controlHeight + PageControlGapDip * 2.0) * normalizedDpi));
			const float resourceMaximum = static_cast<float>((std::max)(1U, bitmapLimit) - 1U)
				/ static_cast<float>((std::max)(controlWidth, controlHeight)
					+ 2.0 * presentationOutsetDip) / normalizedDpi;
			const float screenMaximum = (std::min)(
				width / static_cast<float>((controlWidth + 2.0 * presentationOutsetDip)
					* 2.0 * normalizedDpi),
				height / static_cast<float>((controlHeight + 2.0 * presentationOutsetDip)
					* normalizedDpi));
			userScale = (std::min)({ std::clamp(NormalizeScale(userScale), 0.5F, 3.0F),
				maximum, screenMaximum, resourceMaximum });
		};
		const auto fitSizeMode = ppt.compactSize ? BarSizeMode::Compact : BarSizeMode::Large;
		FitScale(bottomVisible, true, ::BarPptPaginationLongSide(fitSizeMode),
			::BarPptPaginationShortSide(fitSizeMode), ppt.layout.bottomPairScale);
		FitScale(middleVisible, false, ::BarPptPaginationShortSide(fitSizeMode),
			::BarPptPaginationLongSide(fitSizeMode), ppt.layout.middlePairScale);
		if (bottomVisible)
			ppt.layout = ClampPageControlLayout(Surface::BottomLeft,
				monitor, dpiScale, ppt.layout, ppt.uiScale, ppt.compactSize);
		if (middleVisible)
			ppt.layout = ClampPageControlLayout(Surface::MiddleLeft,
				monitor, dpiScale, ppt.layout, ppt.uiScale, ppt.compactSize);

		auto TryNearest = [](float start, float minimum, float maximum,
			auto&& invalid, float& resolved)
		{
			start = (std::clamp)(start, minimum, maximum);
			const int distanceLimit = static_cast<int>(std::ceil((std::max)(
				std::abs(start - minimum), std::abs(maximum - start))));
			for (int distance = 0; distance <= distanceLimit; ++distance)
			{
				const float positive = start + static_cast<float>(distance);
				if (positive <= maximum && !invalid(positive))
				{
					resolved = positive;
					return true;
				}
				if (distance == 0) continue;
				const float negative = start - static_cast<float>(distance);
				if (negative >= minimum && !invalid(negative))
				{
					resolved = negative;
					return true;
				}
			}
			return false;
		};

		// 自动纠偏固定底部组，只让侧边组寻找最近可行位置。
		if (middleVisible)
		{
			for (int attempt = 0; attempt < 24; ++attempt)
			{
				ppt.layout = ClampPageControlLayout(Surface::MiddleLeft,
					monitor, dpiScale, ppt.layout, ppt.uiScale, ppt.compactSize);
				PptLayoutState upper = ppt.layout;
				upper.middlePairHeight = height;
				upper = ClampPageControlLayout(Surface::MiddleLeft,
					monitor, dpiScale, upper, ppt.uiScale, ppt.compactSize);
				const float limit = upper.middlePairHeight;
				float resolved = ppt.layout.middlePairHeight;
				const bool found = TryNearest(ppt.layout.middlePairHeight,
					-limit, limit, [&](float candidate)
					{
						PptState next = ppt;
						next.layout.middlePairHeight = candidate;
						return PageControlGroupsOverlap(
							monitor, dpiScale, next, gap);
					}, resolved);
				if (found)
				{
					ppt.layout.middlePairHeight = resolved;
					break;
				}
				if (ppt.layout.middlePairScale <= 1.0F / 65536.0F) break;
				ppt.layout.middlePairScale = (std::max)(1.0F / 65536.0F,
					ppt.layout.middlePairScale * 0.75F);
			}
		}
		return ppt;
	}

	[[nodiscard]] inline RECT ResolveHiddenSurfaceBounds(
		Surface surface, const RECT& monitor, RECT visibleBounds) noexcept
	{
		const LONG width = visibleBounds.right - visibleBounds.left;
		if (surface == Surface::MiddleLeft)
		{
			visibleBounds.right = monitor.left;
			visibleBounds.left = monitor.left - width;
		}
		else if (surface == Surface::MiddleRight)
		{
			visibleBounds.left = monitor.right;
			visibleBounds.right = monitor.right + width;
		}
		return visibleBounds;
	}

	// 复用产品 Scene/布局的无 HWND 离屏回归；由已有 UI 离屏入口调用。
	int RunOffscreenTests();
	// 独立命令入口：屏外真实四 HWND、ULW 与 Window Service 提交回归。
	int RunHiddenWindowTests();
#if INKEYS_TESTING
	int RunHiddenPagerCanvasInterferenceTests();
#endif
	bool Acquire();
	void Release() noexcept;
	[[nodiscard]] WNDPROC WindowProc() noexcept;
	void SetPptCallbacks(PptCallbacks callbacks);
	void FlushPositionCommits();
	void PublishPptState(const PptState& state) noexcept;
	// 插件界面服务：放映翻页的当前状态，以及不经指针按下其中一个按钮。
	struct PresentationButtons
	{
		bool active = false;    // 正在放映
		bool visible = false;   // 翻页控件正显示在屏幕上
		bool previous = false, page = false, next = false; // 现在按下会生效，与界面上的灰显一致
		bool endPage = false;
		int currentPage = -1, totalPage = -1;
	};
	[[nodiscard]] PresentationButtons ReadPresentationButtons() noexcept;
	enum class PresentationButton { Previous, Page, Next };
	// 只在交互线程上调用，与指针按下走同一个业务回调。返回是否已交给业务。
	bool PressPresentationButton(PresentationButton button);
	[[nodiscard]] bool CanAcceptPptWheel(const Business::PptSessionToken& session) noexcept;
	void ConsumePptWheel(const Business::PptSessionToken& session,
		std::uint64_t routeGeneration, short delta) noexcept;
	void ResetWheelInput() noexcept;
	void DrainLocalWheel() noexcept;
	void SetDebugEnabled(bool enabled) noexcept;
	void NotifyLayoutChanged() noexcept;
	void CancelPointerCapture() noexcept;
	struct OffscreenSnapshot
	{
		PptState ppt;
		WhiteboardState whiteboard;
	};
	// 与产品共用内容投影、脏区和 GetDC 事务，仅替换最后的 HWND 提交。
	[[nodiscard]] std::function<Inkeys::UI::RenderPipeline::FrameResult(
		const Inkeys::UI::RenderPipeline::FrameContext&)>
		CreatePageControlOffscreenRenderCallback(unsigned index,
			std::function<OffscreenSnapshot()> provider,RECT logicalBounds,float scale,
			std::function<BOOL(const UPDATELAYEREDWINDOWINFO&)> sink,HWND inputIdentity=nullptr);
}
