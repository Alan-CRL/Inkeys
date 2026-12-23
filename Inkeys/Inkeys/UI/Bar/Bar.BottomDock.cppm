module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include <limits>

// 主栏底栏吸附、工作区放置与拖动反馈策略。
export module Inkeys.UI.Bar.BottomDock;

export namespace Inkeys::UI::Bar
{
	inline constexpr double BarBottomDockThresholdDip = 20.0;
	inline constexpr double BarBottomDockCenterThresholdDip = 40.0;
	inline constexpr double BarWhiteboardBottomInsetDip = 5.0;
	inline constexpr double BarBottomDockVisualLimitDip = 24.0;
	inline constexpr double BarBottomDockSpringOmega = 18.0;
	inline constexpr double BarBottomDockSpringDampingRatio = 0.72;
	inline constexpr double BarBottomDockSpringMaxDtSeconds = 0.032;
	inline constexpr double BarBottomDockSpringStepSeconds = 1.0 / 120.0;
	inline constexpr double BarBottomDockSettleDistanceDip = 0.15;
	inline constexpr double BarBottomDockSettleVelocityDipPerSecond = 4.0;
	inline constexpr double BarBottomDockIndicatorHeightDip = 30.0;
	inline constexpr double BarBottomDockIndicatorCornerRadiusDip = 6.0;

	// 收纳凸起按屏幕 DIP 定尺寸，两档主栏观感一致；VisibleDip 为收起后留在收起线以上的高度。
	inline constexpr double BarStowTabWidthDip = 72.0;
	inline constexpr double BarStowTabMinimumWidthDip = 36.0;
	inline constexpr double BarStowTabHeightDip = 16.0;
	inline constexpr double BarStowTabVisibleDip = 24.0; // 收起后为正半圆：半径即可见高度，宽度收窄到它的两倍
	inline constexpr double BarStowTabCapRadiusDip = 7.0;
	inline constexpr double BarStowTabFootRadiusDip = 7.0;
	inline constexpr double BarStowTabIconDip = 12.0;
	inline constexpr double BarStowTabStowedIconRiseDip = 11.0; // 收起后箭头中心高出收起线的距离
	inline constexpr double BarStowTabHitExtensionDip = 6.0;
	inline constexpr double BarStowTabButtonInsetDip = 2.0; // 悬停、按下底板让出凸起轮廓的距离
	inline constexpr double BarStowTabGrowthWidthScale = 0.82;
	inline constexpr double BarStowPromptGapDip = 5.0;
	inline constexpr double BarStowSeconds = 0.32;
	inline constexpr double BarUnstowSeconds = 0.4;
	inline constexpr double BarStowTabSeconds = 0.28;

	enum class BarBottomDockMode
	{
		Floating,
		BottomDocked,
	};

	enum class BarBottomDockCenterMode
	{
		Free,
		Centered,
	};

	enum class BarBottomDockPhase
	{
		Stable,
		Capturing,
		Dragging,
		Detaching,
		Recovering,
	};

	// 桌面基线只在第一个覆盖工作区进入时捕获，PPT/白板互切不覆盖它。
	enum class BarWorkspaceScene { Desktop, Presentation, Whiteboard };
	enum class BarWorkspaceTransition { Keep, Enter, Switch, Leave };
	[[nodiscard]] constexpr bool ShouldPlaceBarWorkspaceDock(bool folded, BarBottomDockMode mode) noexcept
	{
		return !folded && mode == BarBottomDockMode::BottomDocked;
	}
	// 场景进入策略掩码：进入前主栏状态（含居中底栏）→ 是否自动变为居中底栏。
	inline constexpr int BarWorkspaceAutoDockBottom = 1;
	inline constexpr int BarWorkspaceAutoDockBottomFolded = 2;
	inline constexpr int BarWorkspaceAutoDockFloating = 4;
	inline constexpr int BarWorkspaceAutoDockFloatingFolded = 8;
	inline constexpr int BarWorkspaceAutoDockMaskAll = 15;
	inline constexpr int BarWorkspaceAutoDockMaskDefault = BarWorkspaceAutoDockBottom;
	[[nodiscard]] constexpr int NormalizeBarWorkspaceAutoDockMask(int mask) noexcept
	{
		return mask >= 0 && mask <= BarWorkspaceAutoDockMaskAll ? mask : BarWorkspaceAutoDockMaskDefault;
	}
	[[nodiscard]] constexpr int ClassifyBarWorkspaceEntryState(BarBottomDockMode mode, bool folded) noexcept
	{
		return mode == BarBottomDockMode::BottomDocked
			? (folded ? BarWorkspaceAutoDockBottomFolded : BarWorkspaceAutoDockBottom)
			: (folded ? BarWorkspaceAutoDockFloatingFolded : BarWorkspaceAutoDockFloating);
	}
	[[nodiscard]] constexpr bool ShouldTakeOverBarWorkspaceEntry(int mask, BarBottomDockMode mode, bool folded) noexcept
	{
		return (NormalizeBarWorkspaceAutoDockMask(mask) & ClassifyBarWorkspaceEntryState(mode, folded)) != 0;
	}
	// 方向：0 不改变、1 向右展开（主按钮在左）、2 向左展开；返回新的 mainBar 侧（true=向右展开）。
	[[nodiscard]] constexpr bool ResolveBarWorkspaceEntrySide(int direction, bool currentSide) noexcept
	{
		return direction == 1 ? true : direction == 2 ? false : currentSide;
	}
	[[nodiscard]] constexpr double ResolveBarWorkspaceBottomInsetDip(
		bool folded, bool whiteboard, bool presentation, bool minimized) noexcept
	{
		// 最小化只暂停白板全屏停靠，不结束工作区或覆盖桌面基线。
		return !folded && (whiteboard ? !minimized : presentation) ? BarWhiteboardBottomInsetDip : 0.0;
	}
	struct BarWorkspaceSceneState
	{
		BarWorkspaceScene scene = BarWorkspaceScene::Desktop;
		BarWorkspaceTransition Update(bool whiteboard, bool presentation) noexcept
		{
			const auto next = whiteboard ? BarWorkspaceScene::Whiteboard
				: presentation ? BarWorkspaceScene::Presentation : BarWorkspaceScene::Desktop;
			if (scene == next) return BarWorkspaceTransition::Keep;
			const auto result = scene == BarWorkspaceScene::Desktop ? BarWorkspaceTransition::Enter
				: next == BarWorkspaceScene::Desktop ? BarWorkspaceTransition::Leave : BarWorkspaceTransition::Switch;
			scene = next;
			return result;
		}
	};
	struct BarPptSceneState
	{
		std::uint64_t session = 0;
		bool active = false;
		std::optional<bool> pending;
		bool Publish(std::uint64_t nextSession, bool nextActive) noexcept
		{
			if (active == nextActive && (!nextActive || session == nextSession)) return false;
			session = nextSession;
			active = nextActive;
			// 同一观察轮可先退出 A 再进入 B；退出要求的居中不能被后来的 Enter 覆盖。
			if (!pending.has_value() || !active) pending = active;
			return true;
		}
		std::optional<bool> Take() noexcept
		{
			const auto result = pending;
			pending.reset();
			return result;
		}
	};

	struct BarBottomDockFeedbackGeometry
	{
		double leftDip = 0.0;
		double topDip = 0.0;
		double rightDip = 0.0;
		double bottomDip = 0.0;
	};

	enum class BarBottomDockFeedbackAction
	{
		None,
		FadeIn,
		FadeOut,
	};

	enum class BarBottomDockIndicatorContentPhase
	{
		Stable, ExpandingFrame, SwappingText, ShrinkingFrame,
	};

	enum class BarBottomDockIndicatorContentAction
	{
		None,
		ExpandFrame,
		SwapText,
		ShrinkFrame,
	};

	[[nodiscard]] inline BarBottomDockFeedbackAction
		ResolveBarBottomDockFeedbackAction(
			bool wasVisibleTarget, bool isVisibleTarget) noexcept
	{
		if (!wasVisibleTarget && isVisibleTarget)
			return BarBottomDockFeedbackAction::FadeIn;
		if (wasVisibleTarget && !isVisibleTarget)
			return BarBottomDockFeedbackAction::FadeOut;
		return BarBottomDockFeedbackAction::None;
	}

	[[nodiscard]] inline BarBottomDockIndicatorContentAction
		ResolveBarBottomDockIndicatorContentAction(
			double currentTextWidthDip, double targetTextWidthDip,
			bool textMatchesTarget) noexcept
	{
		currentTextWidthDip = (std::max)(0.0,
			std::isfinite(currentTextWidthDip) ? currentTextWidthDip : 0.0);
		targetTextWidthDip = (std::max)(0.0,
			std::isfinite(targetTextWidthDip) ? targetTextWidthDip : 0.0);
		if (!textMatchesTarget)
			return currentTextWidthDip + 0.000001 < targetTextWidthDip
				? BarBottomDockIndicatorContentAction::ExpandFrame
				: BarBottomDockIndicatorContentAction::SwapText;
		if (currentTextWidthDip > targetTextWidthDip + 0.000001)
			return BarBottomDockIndicatorContentAction::ShrinkFrame;
		if (currentTextWidthDip + 0.000001 < targetTextWidthDip)
			return BarBottomDockIndicatorContentAction::ExpandFrame;
		return BarBottomDockIndicatorContentAction::None;
	}

	// 共用原底栏提示的决策与阶段收尾；回调仍由各自渲染owner设置动画和损伤。
	template<class Width, class ContentMatches, class StartWidth, class StartTextSwap>
	inline void AdvanceBarIndicatorContent(BarBottomDockIndicatorContentPhase& phase, Width& width,
		double currentWidthDip, double desiredWidthDip, bool textMatches,
		ContentMatches contentMatches, StartWidth startWidth, StartTextSwap startTextSwap)
	{
		switch (phase)
		{
		case BarBottomDockIndicatorContentPhase::Stable:
			switch (ResolveBarBottomDockIndicatorContentAction(
				currentWidthDip, desiredWidthDip, textMatches))
			{
			case BarBottomDockIndicatorContentAction::ExpandFrame:
				startWidth(desiredWidthDip,
					BarBottomDockIndicatorContentPhase::ExpandingFrame);
				break;
			case BarBottomDockIndicatorContentAction::SwapText:
				startTextSwap();
				break;
			case BarBottomDockIndicatorContentAction::ShrinkFrame:
				startWidth(desiredWidthDip,
					BarBottomDockIndicatorContentPhase::ShrinkingFrame);
				break;
			case BarBottomDockIndicatorContentAction::None:
				break;
			}
			break;
		case BarBottomDockIndicatorContentPhase::ExpandingFrame:
			if (textMatches && desiredWidthDip + 0.000001
				< width.tar)
				startWidth(desiredWidthDip,
					BarBottomDockIndicatorContentPhase::ShrinkingFrame);
			else if (desiredWidthDip
				> width.tar + 0.000001)
				startWidth(desiredWidthDip,
					BarBottomDockIndicatorContentPhase::ExpandingFrame);
			break;
		case BarBottomDockIndicatorContentPhase::SwappingText:
			if (!textMatches) startTextSwap();
			else if (currentWidthDip > desiredWidthDip + 0.000001)
				startWidth(desiredWidthDip,
					BarBottomDockIndicatorContentPhase::ShrinkingFrame);
			else phase =
				BarBottomDockIndicatorContentPhase::Stable;
			break;
		case BarBottomDockIndicatorContentPhase::ShrinkingFrame:
			if (!textMatches)
			{
				if (currentWidthDip + 0.000001 < desiredWidthDip)
					startWidth(desiredWidthDip,
						BarBottomDockIndicatorContentPhase::ExpandingFrame);
				else startTextSwap();
			}
			break;
		}
		if (phase
			== BarBottomDockIndicatorContentPhase::ExpandingFrame
			&& width.IsSame())
		{
			if (!contentMatches())
				startTextSwap();
			else phase =
				BarBottomDockIndicatorContentPhase::Stable;
		}
		else if (phase
			== BarBottomDockIndicatorContentPhase::ShrinkingFrame
			&& width.IsSame())
			phase =
				BarBottomDockIndicatorContentPhase::Stable;
	}

	[[nodiscard]] inline bool ResolveBarBottomDockIndicatorTarget(
		BarBottomDockMode currentMode, bool dragActive,
		bool mainBarExpanded, bool gestureEligible) noexcept
	{
		return currentMode == BarBottomDockMode::BottomDocked
			&& dragActive && mainBarExpanded && gestureEligible;
	}

	[[nodiscard]] inline bool ResolveBarBottomDockIndicatorTarget(
		BarBottomDockMode currentMode, bool dragActive,
		bool mainBarExpanded) noexcept
	{
		return ResolveBarBottomDockIndicatorTarget(
			currentMode, dragActive, mainBarExpanded, true);
	}

	struct BarBottomDockIndicatorGestureEligibility
	{
		bool gestureActive = false;
		bool eligible = false;
	};

	[[nodiscard]] inline BarBottomDockIndicatorGestureEligibility
		ResolveBarBottomDockIndicatorGestureEligibility(
			bool previousGestureActive, bool enteredBottomDock,
			bool centerModeChanged, bool verticallyDocked,
			bool mainBarExpanded) noexcept
	{
		bool gestureActive = previousGestureActive;
		if (!verticallyDocked || !mainBarExpanded)
			gestureActive = false;
		else if (enteredBottomDock || centerModeChanged)
			gestureActive = true;
		return { gestureActive, gestureActive };
	}

	[[nodiscard]] inline BarBottomDockFeedbackGeometry
		ResolveBarBottomDockIndicatorGeometry(
			const BarBottomDockFeedbackGeometry& mainButton,
			const BarBottomDockFeedbackGeometry& mainBar,
			double actualLabelWidthDip,
			double actualLabelHeightDip,
			double visibleMainBarTopDip,
			double separatedGapDip = -1.0) noexcept
	{
		auto FiniteOrZero = [](double value) noexcept
			{ return std::isfinite(value) ? value : 0.0; };
		auto Normalize = [&](const BarBottomDockFeedbackGeometry& input) noexcept
			{
				BarBottomDockFeedbackGeometry result{
					FiniteOrZero(input.leftDip), FiniteOrZero(input.topDip),
					FiniteOrZero(input.rightDip), FiniteOrZero(input.bottomDip) };
				if (result.rightDip < result.leftDip)
					std::swap(result.leftDip, result.rightDip);
				if (result.bottomDip < result.topDip)
					std::swap(result.topDip, result.bottomDip);
				return result;
			};
		const auto button = Normalize(mainButton);
		const auto bar = Normalize(mainBar);
		actualLabelWidthDip = (std::max)(0.0, std::isfinite(actualLabelWidthDip)
			? actualLabelWidthDip : 0.0);
		actualLabelHeightDip = (std::max)(0.0,
			std::isfinite(actualLabelHeightDip) ? actualLabelHeightDip : 0.0);
		visibleMainBarTopDip = std::isfinite(visibleMainBarTopDip)
			? visibleMainBarTopDip : bar.topDip;
		// 高度扣除实际文字高度后的单侧余量同时作为水平内边距。
		const double padding = (std::max)(0.0,
			(BarBottomDockIndicatorHeightDip - actualLabelHeightDip) / 2.0);
		const double width = actualLabelWidthDip + padding * 2.0;
		const double center = ((std::min)(button.leftDip, bar.leftDip)
			+ (std::max)(button.rightDip, bar.rightDip)) / 2.0;
		// 大尺寸提示条半高压入主栏上沿；小尺寸传入非负间隙，整条位于主栏上方并保持该间隙。
		const double top = std::isfinite(separatedGapDip) && separatedGapDip >= 0.0
			? visibleMainBarTopDip - separatedGapDip - BarBottomDockIndicatorHeightDip
			: visibleMainBarTopDip - BarBottomDockIndicatorHeightDip / 2.0;
		return { center - width / 2.0, top, center + width / 2.0,
			top + BarBottomDockIndicatorHeightDip };
	}

	[[nodiscard]] inline BarBottomDockFeedbackGeometry
		ResolveBarBottomDockIndicatorScaledGeometry(
			const BarBottomDockFeedbackGeometry& geometry,
			double scale) noexcept
	{
		auto FiniteOrZero = [](double value) noexcept
			{ return std::isfinite(value) ? value : 0.0; };
		double left = FiniteOrZero(geometry.leftDip);
		double top = FiniteOrZero(geometry.topDip);
		double right = FiniteOrZero(geometry.rightDip);
		double bottom = FiniteOrZero(geometry.bottomDip);
		if (right < left) std::swap(left, right);
		if (bottom < top) std::swap(top, bottom);
		scale = (std::max)(0.0, std::isfinite(scale) ? scale : 0.0);
		const double centerX = (left + right) / 2.0;
		const double centerY = (top + bottom) / 2.0;
		const double halfWidth = (right - left) * scale / 2.0;
		const double halfHeight = (bottom - top) * scale / 2.0;
		return { centerX - halfWidth, centerY - halfHeight,
			centerX + halfWidth, centerY + halfHeight };
	}

	[[nodiscard]] inline bool IsBarBottomDockIndicatorHit(
		bool visible, const RECT& bounds, LONG x, LONG y) noexcept
	{
		return visible && bounds.right > bounds.left && bounds.bottom > bounds.top
			&& x >= bounds.left && x < bounds.right
			&& y >= bounds.top && y < bounds.bottom;
	}

		struct BarBottomDockEnvironment
		{
			RECT monitorBounds{};
			RECT workArea{};
			double zoom = 1.0;
			double insetDip = 0.0;
			double dpiScale = 1.0;
			double desktopDockLine = std::numeric_limits<double>::quiet_NaN();
		};

	[[nodiscard]] inline double NormalizeBarBottomDockZoom(double zoom) noexcept
	{
		return std::isfinite(zoom) && zoom > 0.0 ? zoom : 1.0;
	}

	// 世界端点先扣除同帧原点与连续直移量，不能让固定目标随 HWND 一起移动。
	[[nodiscard]] inline double ResolveBarBottomDockWorldTargetDip(
		double worldPx, double originPx, double translationPx, double zoom) noexcept
	{
		if (!std::isfinite(worldPx) || !std::isfinite(originPx) || !std::isfinite(translationPx))
			return std::numeric_limits<double>::quiet_NaN();
		const double local = (worldPx - originPx - translationPx) / NormalizeBarBottomDockZoom(zoom);
		return std::isfinite(local) ? local : std::numeric_limits<double>::quiet_NaN();
	}

	[[nodiscard]] inline double ScaleBarDragGrabOffsetForZoom(
		double screenOffset, double oldZoom, double newZoom) noexcept
	{
		// 抓住的逻辑点不受限位/呈现滞后影响，仅随真正的呈现比例变化缩放。
		oldZoom = NormalizeBarBottomDockZoom(oldZoom);
		newZoom = NormalizeBarBottomDockZoom(newZoom);
		return oldZoom == newZoom ? screenOffset : screenOffset * (newZoom / oldZoom);
	}

	[[nodiscard]] inline RECT ResolveBarBottomDockIndicatorVisualEnvelope(
		const BarBottomDockFeedbackGeometry& geometry,
		double scale, double strokeWidthDip, double gaussianOutsetDip,
		double zoom, LONG antialiasPaddingPx) noexcept
	{
		scale = (std::max)(0.0, std::isfinite(scale) ? scale : 0.0);
		if (scale <= 0.0) return {};
		strokeWidthDip = (std::max)(0.0,
			std::isfinite(strokeWidthDip) ? strokeWidthDip : 0.0);
		gaussianOutsetDip = (std::max)(0.0,
			std::isfinite(gaussianOutsetDip) ? gaussianOutsetDip : 0.0);
		zoom = NormalizeBarBottomDockZoom(zoom);
		antialiasPaddingPx = (std::max)(0L, antialiasPaddingPx);

		const auto scaled = ResolveBarBottomDockIndicatorScaledGeometry(
			geometry, scale);
		if (scaled.rightDip <= scaled.leftDip
			|| scaled.bottomDip <= scaled.topDip)
			return {};
		// Back 超调、随比例描边和固定 Gaussian 外扩共用同一个权威包络。
		const LONG visualPadding = static_cast<LONG>(std::ceil(
			(strokeWidthDip * scale + gaussianOutsetDip) * zoom))
			+ antialiasPaddingPx;
		return RECT{
			static_cast<LONG>(std::floor(scaled.leftDip * zoom))
				- visualPadding,
			static_cast<LONG>(std::floor(scaled.topDip * zoom))
				- visualPadding,
			static_cast<LONG>(std::ceil(scaled.rightDip * zoom))
				+ visualPadding,
			static_cast<LONG>(std::ceil(scaled.bottomDip * zoom))
				+ visualPadding,
		};
	}

	[[nodiscard]] inline double ResolveBarBottomDockInteractionZoom(
		UINT dpi, double configZoom, double uiBaseScale = 0.0) noexcept
	{
		const double dpiScale = std::clamp(
			static_cast<double>(dpi ? dpi : USER_DEFAULT_SCREEN_DPI)
				/ static_cast<double>(USER_DEFAULT_SCREEN_DPI),
			0.5, 4.0);
		if (!std::isfinite(configZoom) || configZoom <= 0.0)
			configZoom = 1.0;
		// 交互阈值只消费一次最终 zoom，不能再叠乘窗口 DPI。
		return NormalizeBarBottomDockZoom(
			(std::isfinite(uiBaseScale) && uiBaseScale > 0.0 ? uiBaseScale : dpiScale) * configZoom);
	}

		[[nodiscard]] inline double ResolveBarBottomDockInsetPixels(
			double insetDip, double dpiScale) noexcept
		{
			insetDip = (std::max)(0.0, std::isfinite(insetDip) ? insetDip : 0.0);
			dpiScale = NormalizeBarBottomDockZoom(
				std::isfinite(dpiScale) && dpiScale > 0.0 ? dpiScale : 1.0);
			return std::round(insetDip * dpiScale);
		}

		[[nodiscard]] inline double ResolveBarBottomDockLine(
			const RECT& monitorBounds, const RECT& workArea,
			double insetDip = 0.0, double dpiScale = 1.0,
			double desktopDockLine = std::numeric_limits<double>::quiet_NaN()) noexcept
		{
			const bool monitorValid = monitorBounds.right > monitorBounds.left
				&& monitorBounds.bottom > monitorBounds.top;
			if (!monitorValid) return static_cast<double>(monitorBounds.bottom);
			const double insetPx = ResolveBarBottomDockInsetPixels(insetDip, dpiScale);
			if (insetPx > 0.0)
			{
				// 白板铺满显示器后，底栏贴屏幕底边再上移统一边距，不再跟任务栏工作区。
				return static_cast<double>(monitorBounds.bottom) - insetPx;
			}
			// 桌面任务栏线来自同代 Display 快照；PPT/白板的真实 DIP 场景线优先。
			if (std::isfinite(desktopDockLine))
				return std::clamp(desktopDockLine,
					static_cast<double>(monitorBounds.top), static_cast<double>(monitorBounds.bottom));
			const bool workAreaValid = workArea.right > workArea.left
				&& workArea.bottom > workArea.top
				&& workArea.left >= monitorBounds.left
				&& workArea.top >= monitorBounds.top
				&& workArea.right <= monitorBounds.right
				&& workArea.bottom <= monitorBounds.bottom;
			return static_cast<double>(workAreaValid
				&& workArea.bottom < monitorBounds.bottom
				? workArea.bottom : monitorBounds.bottom);
		}

	[[nodiscard]] inline double ResolveBarVisibleBorderBottomScreen(
		double centerScreenY, double bodyHeightDip,
		double strokeWidthDip, double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		bodyHeightDip = (std::max)(0.0, std::isfinite(bodyHeightDip)
			? bodyHeightDip : 0.0);
		strokeWidthDip = (std::max)(0.0, std::isfinite(strokeWidthDip)
			? strokeWidthDip : 0.0);
		return centerScreenY + (bodyHeightDip + strokeWidthDip) * zoom / 2.0;
	}

	[[nodiscard]] inline double ResolveBarBottomDockCenterScreenY(
		double dockLineScreenY, double bodyHeightDip,
		double strokeWidthDip, double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		bodyHeightDip = (std::max)(0.0, std::isfinite(bodyHeightDip)
			? bodyHeightDip : 0.0);
		strokeWidthDip = (std::max)(0.0, std::isfinite(strokeWidthDip)
			? strokeWidthDip : 0.0);
		return dockLineScreenY - (bodyHeightDip + strokeWidthDip) * zoom / 2.0;
	}

	[[nodiscard]] inline double ResolveBarBottomDockElasticOffsetForScreenGrip(
		double rigidGripScreenY, double dockCenterScreenY,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		if (!std::isfinite(dockCenterScreenY)) dockCenterScreenY = 0.0;
		if (!std::isfinite(rigidGripScreenY))
			rigidGripScreenY = dockCenterScreenY;
		return std::clamp((rigidGripScreenY - dockCenterScreenY) / zoom,
			-BarBottomDockVisualLimitDip, BarBottomDockVisualLimitDip);
	}

	[[nodiscard]] inline bool ShouldAllowBarBottomDockClick(
		bool directMoveFailed, bool gestureCancelled, bool modeChanged,
		double rawPathLengthScreen, double maximumElasticTravelScreen,
		double maximumInteractionZoom) noexcept
	{
		const double elasticClickSlopScreen = (std::max)(
			2.0, 3.0 * NormalizeBarBottomDockZoom(maximumInteractionZoom));
		return !directMoveFailed && !gestureCancelled && !modeChanged
			&& std::isfinite(rawPathLengthScreen)
			&& rawPathLengthScreen <= 20.0
			&& std::isfinite(maximumElasticTravelScreen)
			&& maximumElasticTravelScreen <= elasticClickSlopScreen;
	}

	[[nodiscard]] inline double ClampBarBottomDockMainCenterScreenX(
		double centerScreenX, const RECT& monitorBounds,
		double mainVisibleHalfWidthDip, double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		mainVisibleHalfWidthDip = (std::max)(0.0,
			std::isfinite(mainVisibleHalfWidthDip) ? mainVisibleHalfWidthDip : 0.0);
		const double halfWidth = mainVisibleHalfWidthDip * zoom;
		const double minimum = static_cast<double>(monitorBounds.left) + halfWidth;
		const double maximum = (std::max)(minimum,
			static_cast<double>(monitorBounds.right) - halfWidth);
		return std::clamp(centerScreenX, minimum, maximum);
	}

	[[nodiscard]] inline bool ResolveBarMainBarRightSide(
		double mainCenterX, double monitorWidth) noexcept
	{
		if (!std::isfinite(mainCenterX) || !std::isfinite(monitorWidth)
			|| monitorWidth <= 0.0)
			return true;
		// 中轴线上保持右展；只有抬手后越过中轴才切换到左展。
		return mainCenterX <= monitorWidth / 2.0;
	}

	[[nodiscard]] inline bool ResolveBarBottomDockPositionMainBarSide(
		BarBottomDockCenterMode presentedCenterMode,
		double mainCenterX, double windowWidth, bool currentSide) noexcept
	{
		// 居中态保持当前布局方向；未初始化窗口也不能参与重新分类。
		if (presentedCenterMode == BarBottomDockCenterMode::Centered
			|| !std::isfinite(windowWidth) || windowWidth <= 0.0)
			return currentSide;
		return ResolveBarMainBarRightSide(mainCenterX, windowWidth);
	}

	[[nodiscard]] inline double ResolveBarBottomDockInitialMainCenterScreenX(
		const RECT& monitorBounds, double bodyLeftFromMainCenterDip,
		double bodyRightFromMainCenterDip, double mainVisibleHalfWidthDip,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		if (!std::isfinite(bodyLeftFromMainCenterDip))
			bodyLeftFromMainCenterDip = -mainVisibleHalfWidthDip;
		if (!std::isfinite(bodyRightFromMainCenterDip))
			bodyRightFromMainCenterDip = mainVisibleHalfWidthDip;
		if (bodyRightFromMainCenterDip < bodyLeftFromMainCenterDip)
			std::swap(bodyLeftFromMainCenterDip, bodyRightFromMainCenterDip);
		const double monitorCenter = (static_cast<double>(monitorBounds.left)
			+ static_cast<double>(monitorBounds.right)) / 2.0;
		const double bodyCenterOffset = (bodyLeftFromMainCenterDip
			+ bodyRightFromMainCenterDip) * zoom / 2.0;
		return ClampBarBottomDockMainCenterScreenX(
			monitorCenter - bodyCenterOffset, monitorBounds,
			mainVisibleHalfWidthDip, zoom);
	}

	[[nodiscard]] inline double ResolveBarBottomDockMonitorCenterScreenX(
		const RECT& monitorBounds) noexcept
	{
		return (static_cast<double>(monitorBounds.left)
			+ static_cast<double>(monitorBounds.right)) / 2.0;
	}

	[[nodiscard]] inline bool ShouldCaptureBarBottomDockCenter(
		bool verticallyDocked, bool mainBarExpanded,
		double bodyCenterScreenX, const RECT& monitorBounds,
		double zoom) noexcept
	{
		if (!verticallyDocked || !mainBarExpanded
			|| monitorBounds.right <= monitorBounds.left
			|| !std::isfinite(bodyCenterScreenX))
			return false;
		zoom = NormalizeBarBottomDockZoom(zoom);
		return std::abs(bodyCenterScreenX
			- ResolveBarBottomDockMonitorCenterScreenX(monitorBounds))
			<= BarBottomDockCenterThresholdDip * zoom;
	}

	struct BarBottomDockCenterDragUpdate
	{
		BarBottomDockCenterMode mode = BarBottomDockCenterMode::Free;
		BarBottomDockPhase phase = BarBottomDockPhase::Stable;
		double monitorCenterScreenX = 0.0;
		double stableCenterScreenX = 0.0;
		double constrainedCenterScreenX = 0.0;
		double elasticOffsetDip = 0.0;
		bool captured = false;
		bool detached = false;
		bool modeChanged = false;
	};

	class BarBottomDockCenterDragTracker
	{
	public:
		void Begin(BarBottomDockCenterMode mode,
			double rawBodyCenterScreenX,
			bool verticallyDocked, bool mainBarExpanded,
			const BarBottomDockEnvironment& environment) noexcept
		{
			const bool enabled = verticallyDocked && mainBarExpanded
				&& environment.monitorBounds.right
					> environment.monitorBounds.left;
			mode_ = enabled ? mode : BarBottomDockCenterMode::Free;
			phase_ = BarBottomDockPhase::Dragging;
			stableCenterScreenX_ = ResolveBarBottomDockMonitorCenterScreenX(
				environment.monitorBounds);
			previousRawBodyCenterScreenX_ = std::isfinite(rawBodyCenterScreenX)
				? rawBodyCenterScreenX : stableCenterScreenX_;
			const double zoom = NormalizeBarBottomDockZoom(environment.zoom);
			elasticOffsetDip_ = mode_ == BarBottomDockCenterMode::Centered
				? std::clamp((previousRawBodyCenterScreenX_
					- stableCenterScreenX_) / zoom,
					-BarBottomDockCenterThresholdDip,
					BarBottomDockCenterThresholdDip)
				: 0.0;
		}

		[[nodiscard]] BarBottomDockCenterDragUpdate Update(
			double rawBodyCenterScreenX,
			bool verticallyDocked, bool mainBarExpanded,
			const BarBottomDockEnvironment& environment) noexcept
		{
			const double zoom = NormalizeBarBottomDockZoom(environment.zoom);
			const double thresholdScreen = BarBottomDockCenterThresholdDip * zoom;
			const bool enabled = verticallyDocked && mainBarExpanded
				&& environment.monitorBounds.right
					> environment.monitorBounds.left;
			const double monitorCenter = ResolveBarBottomDockMonitorCenterScreenX(
				environment.monitorBounds);
			if (!std::isfinite(rawBodyCenterScreenX))
				rawBodyCenterScreenX = previousRawBodyCenterScreenX_;

			BarBottomDockCenterDragUpdate result;
			if (mode_ == BarBottomDockCenterMode::Free
				&& phase_ == BarBottomDockPhase::Detaching)
				phase_ = BarBottomDockPhase::Recovering;

			if (!enabled)
			{
				if (mode_ == BarBottomDockCenterMode::Centered)
				{
					mode_ = BarBottomDockCenterMode::Free;
					phase_ = BarBottomDockPhase::Detaching;
					result.detached = true;
					result.modeChanged = true;
				}
				else if (phase_ != BarBottomDockPhase::Recovering)
					phase_ = BarBottomDockPhase::Dragging;
			}
			else if (mode_ == BarBottomDockCenterMode::Free)
			{
				const double currentDistance = rawBodyCenterScreenX - monitorCenter;
				const double previousDistance =
					previousRawBodyCenterScreenX_ - monitorCenter;
				const bool inCaptureBand = std::isfinite(currentDistance)
					&& std::abs(currentDistance) <= thresholdScreen;
				const bool segmentTouchesCaptureBand =
					std::isfinite(currentDistance)
					&& std::isfinite(previousDistance)
					&& (std::min)(previousDistance, currentDistance) <= thresholdScreen
					&& (std::max)(previousDistance, currentDistance) >= -thresholdScreen;
				if (inCaptureBand)
				{
					stableCenterScreenX_ = monitorCenter;
					elasticOffsetDip_ = std::clamp(currentDistance / zoom,
						-BarBottomDockCenterThresholdDip,
						BarBottomDockCenterThresholdDip);
					mode_ = BarBottomDockCenterMode::Centered;
					phase_ = BarBottomDockPhase::Capturing;
					result.captured = true;
					result.modeChanged = true;
				}
				else if (segmentTouchesCaptureBand)
				{
					// 高速横穿捕获带时消费完整线段，最终保持 Free 并连续恢复。
					stableCenterScreenX_ = monitorCenter;
					elasticOffsetDip_ = std::copysign(
						BarBottomDockCenterThresholdDip, currentDistance);
					phase_ = BarBottomDockPhase::Detaching;
					result.captured = true;
					result.detached = true;
					result.modeChanged = true;
				}
			}
			else
			{
				stableCenterScreenX_ = monitorCenter;
				const double offsetScreen = rawBodyCenterScreenX - monitorCenter;
				elasticOffsetDip_ = std::clamp(offsetScreen / zoom,
					-BarBottomDockCenterThresholdDip, BarBottomDockCenterThresholdDip);
				if (std::abs(offsetScreen) > thresholdScreen)
				{
					mode_ = BarBottomDockCenterMode::Free;
					phase_ = BarBottomDockPhase::Detaching;
					result.detached = true;
					result.modeChanged = true;
				}
				else phase_ = BarBottomDockPhase::Dragging;
			}

			previousRawBodyCenterScreenX_ = rawBodyCenterScreenX;
			result.mode = mode_;
			result.phase = phase_;
			result.monitorCenterScreenX = monitorCenter;
			result.stableCenterScreenX = stableCenterScreenX_;
			result.constrainedCenterScreenX =
				mode_ == BarBottomDockCenterMode::Centered
				? stableCenterScreenX_ : rawBodyCenterScreenX;
			result.elasticOffsetDip = elasticOffsetDip_;
			return result;
		}

		void Rebase(double rawBodyCenterScreenX,
			const RECT& monitorBounds) noexcept
		{
			stableCenterScreenX_ = ResolveBarBottomDockMonitorCenterScreenX(
				monitorBounds);
			previousRawBodyCenterScreenX_ = std::isfinite(rawBodyCenterScreenX)
				? rawBodyCenterScreenX : stableCenterScreenX_;
		}

		void End() noexcept
		{
			phase_ = std::abs(elasticOffsetDip_) > BarBottomDockSettleDistanceDip
				? BarBottomDockPhase::Recovering : BarBottomDockPhase::Stable;
		}

		void SetSettled() noexcept
		{
			phase_ = BarBottomDockPhase::Stable;
			elasticOffsetDip_ = 0.0;
		}

		[[nodiscard]] BarBottomDockCenterMode Mode() const noexcept
		{
			return mode_;
		}
		[[nodiscard]] BarBottomDockPhase Phase() const noexcept { return phase_; }
		[[nodiscard]] double ElasticOffsetDip() const noexcept
		{
			return elasticOffsetDip_;
		}

	private:
		BarBottomDockCenterMode mode_ = BarBottomDockCenterMode::Free;
		BarBottomDockPhase phase_ = BarBottomDockPhase::Stable;
		double previousRawBodyCenterScreenX_ = 0.0;
		double stableCenterScreenX_ = 0.0;
		double elasticOffsetDip_ = 0.0;
	};

	struct BarBottomDockDragUpdate
	{
		BarBottomDockMode mode = BarBottomDockMode::Floating;
		BarBottomDockPhase phase = BarBottomDockPhase::Stable;
		double dockLineScreenY = 0.0;
		double stableGripScreenY = 0.0;
		double constrainedGripScreenY = 0.0;
		double elasticOffsetDip = 0.0;
		bool captured = false;
		bool detached = false;
		bool modeChanged = false;
	};

	class BarBottomDockDragTracker
	{
	public:
		void Begin(BarBottomDockMode mode, double rawGripScreenY,
			double floatingVisibleBottomScreenY, double stableDockGripScreenY,
			const BarBottomDockEnvironment& environment) noexcept
		{
			mode_ = mode;
			phase_ = BarBottomDockPhase::Dragging;
			previousFloatingVisibleBottomScreenY_ = floatingVisibleBottomScreenY;
			stableGripScreenY_ = stableDockGripScreenY;
			const double zoom = NormalizeBarBottomDockZoom(environment.zoom);
			elasticOffsetDip_ = mode == BarBottomDockMode::BottomDocked
				? std::clamp((rawGripScreenY - stableGripScreenY_) / zoom,
					-BarBottomDockThresholdDip, BarBottomDockThresholdDip)
				: 0.0;
		}

		[[nodiscard]] BarBottomDockDragUpdate Update(
			double rawGripScreenY, double floatingVisibleBottomScreenY,
			const BarBottomDockEnvironment& environment) noexcept
		{
			const double zoom = NormalizeBarBottomDockZoom(environment.zoom);
				const double dockLine = ResolveBarBottomDockLine(
					environment.monitorBounds, environment.workArea,
					environment.insetDip, environment.dpiScale, environment.desktopDockLine);
			const double thresholdScreen = BarBottomDockThresholdDip * zoom;
			BarBottomDockDragUpdate result;
			result.mode = mode_;
			result.phase = phase_;
			result.dockLineScreenY = dockLine;
			if (mode_ == BarBottomDockMode::Floating
				&& phase_ == BarBottomDockPhase::Detaching)
				phase_ = BarBottomDockPhase::Recovering;

			if (mode_ == BarBottomDockMode::Floating)
			{
				const double currentDistance = floatingVisibleBottomScreenY - dockLine;
				const double previousDistance =
					previousFloatingVisibleBottomScreenY_ - dockLine;
				const bool inCaptureBand = std::isfinite(currentDistance)
					&& std::abs(currentDistance) <= thresholdScreen;
				const bool segmentTouchesCaptureBand =
					std::isfinite(currentDistance)
					&& std::isfinite(previousDistance)
					&& (std::min)(previousDistance, currentDistance) <= thresholdScreen
					&& (std::max)(previousDistance, currentDistance) >= -thresholdScreen;
				if (inCaptureBand)
				{
					// 抓住时用同一采样反推出稳定抓取点，避免 HWND 改 y 后跳变。
					stableGripScreenY_ = rawGripScreenY - currentDistance;
					elasticOffsetDip_ = std::clamp(currentDistance / zoom,
						-BarBottomDockThresholdDip, BarBottomDockThresholdDip);
					mode_ = BarBottomDockMode::BottomDocked;
					phase_ = BarBottomDockPhase::Capturing;
					result.captured = true;
					result.modeChanged = true;
				}
				else if (segmentTouchesCaptureBand)
				{
					// 单个高速采样先经过捕获区、再越过脱离阈值：消费完整线段，
					// 最终保持悬浮并从阈值形变量连续恢复，不能在 dock 上停一帧。
					stableGripScreenY_ = rawGripScreenY - currentDistance;
					elasticOffsetDip_ = std::copysign(
						BarBottomDockThresholdDip, currentDistance);
					phase_ = BarBottomDockPhase::Detaching;
					result.captured = true;
					result.detached = true;
					result.modeChanged = true;
				}
			}
			else
			{
				const double offsetScreen = rawGripScreenY - stableGripScreenY_;
				elasticOffsetDip_ = std::clamp(offsetScreen / zoom,
					-BarBottomDockVisualLimitDip, BarBottomDockVisualLimitDip);
				if (std::abs(offsetScreen) > thresholdScreen)
				{
					mode_ = BarBottomDockMode::Floating;
					phase_ = BarBottomDockPhase::Detaching;
					result.detached = true;
					result.modeChanged = true;
				}
				else phase_ = BarBottomDockPhase::Dragging;
			}

			previousFloatingVisibleBottomScreenY_ = floatingVisibleBottomScreenY;
			result.mode = mode_;
			result.phase = phase_;
			result.stableGripScreenY = stableGripScreenY_;
			result.constrainedGripScreenY = mode_ == BarBottomDockMode::BottomDocked
				? stableGripScreenY_ : rawGripScreenY;
			result.elasticOffsetDip = elasticOffsetDip_;
			return result;
		}

		void RebaseDockGrip(double stableDockGripScreenY,
			double floatingVisibleBottomScreenY) noexcept
		{
			stableGripScreenY_ = stableDockGripScreenY;
			previousFloatingVisibleBottomScreenY_ = floatingVisibleBottomScreenY;
		}

		void End() noexcept
		{
			phase_ = std::abs(elasticOffsetDip_) > BarBottomDockSettleDistanceDip
				? BarBottomDockPhase::Recovering : BarBottomDockPhase::Stable;
		}

		void SetSettled() noexcept
		{
			phase_ = BarBottomDockPhase::Stable;
			elasticOffsetDip_ = 0.0;
		}

		[[nodiscard]] BarBottomDockMode Mode() const noexcept { return mode_; }
		[[nodiscard]] BarBottomDockPhase Phase() const noexcept { return phase_; }
		[[nodiscard]] double ElasticOffsetDip() const noexcept
		{
			return elasticOffsetDip_;
		}

	private:
		BarBottomDockMode mode_ = BarBottomDockMode::BottomDocked;
		BarBottomDockPhase phase_ = BarBottomDockPhase::Stable;
		double previousFloatingVisibleBottomScreenY_ = 0.0;
		double stableGripScreenY_ = 0.0;
		double elasticOffsetDip_ = 0.0;
	};

	struct BarBottomDockVerticalMapping
	{
		double baseTopDip = 0.0;
		double baseBottomDip = 0.0;
		double visualTopDip = 0.0;
		double visualBottomDip = 0.0;
		double scaleY = 1.0;
		double rigidGripYDip = 0.0;
		double rigidOverlayTranslationYDip = 0.0;

		[[nodiscard]] double MapY(double valueDip) const noexcept
		{
			return visualTopDip + (valueDip - baseTopDip) * scaleY;
		}

		[[nodiscard]] double UnmapY(double valueDip) const noexcept
		{
			return baseTopDip + (valueDip - visualTopDip)
				/ (std::max)(0.000001, scaleY);
		}
	};

	struct BarBottomDockGrabAnchor
	{
		double normalizedY = 0.5;
		bool valid = false;
	};

	[[nodiscard]] inline BarBottomDockGrabAnchor ResolveBarBottomDockGrabAnchor(
		const BarBottomDockVerticalMapping& mapping, double rootYDip,
		double actualHeightDip, double pointerScreenY, double screenOriginY,
		double translationY, double zoom) noexcept
	{
		if (!std::isfinite(actualHeightDip) || actualHeightDip <= 0.0
			|| !std::isfinite(rootYDip) || !std::isfinite(pointerScreenY)) return {};
		const double logical = mapping.UnmapY((pointerScreenY - screenOriginY - translationY)
			/ NormalizeBarBottomDockZoom(zoom));
		const double normalized = (logical - rootYDip) / actualHeightDip + 0.5;
		return { normalized, std::isfinite(normalized) };
	}

	struct BarBottomDockShiftedShape
	{
		double topDip = 0.0;
		double bottomDip = 0.0;
		bool valid = false;
	};

	[[nodiscard]] inline BarBottomDockShiftedShape ResolveBarBottomDockShiftedShape(
		const BarBottomDockVerticalMapping& presented,
		double presentedOriginY, double presentedTranslationY, double presentedZoom,
		double nextOriginY, double nextTranslationY, double nextZoom,
		double nextTopScreenY) noexcept
	{
		if (!std::isfinite(nextTopScreenY)) return {};
		const double oldZoom = NormalizeBarBottomDockZoom(presentedZoom);
		const double zoom = NormalizeBarBottomDockZoom(nextZoom);
		const double presentedTop = presentedOriginY + presentedTranslationY
			+ presented.visualTopDip * oldZoom;
		// 顶边目标只由有效输入推进；底边形变不再反向改变整形平移量。
		const double shift = nextTopScreenY - presentedTop;
		const double top = (nextTopScreenY - nextOriginY - nextTranslationY) / zoom;
		const double bottom = (presentedOriginY + presentedTranslationY
			+ presented.visualBottomDip * oldZoom + shift - nextOriginY - nextTranslationY) / zoom;
		return { top, bottom, std::isfinite(top) && std::isfinite(bottom) && bottom > top };
	}

	struct BarBottomDockAnchoredVerticalMappingResult
	{
		BarBottomDockVerticalMapping mapping{};
		double shapeOffsetDip = 0.0;
		bool constrained = false;
	};

	[[nodiscard]] inline BarBottomDockAnchoredVerticalMappingResult
		ResolveBarBottomDockAnchoredVerticalMapping(
			double baseTopDip, double baseBottomDip,
			double desiredTopDip, double desiredBottomDip, bool pinBottom) noexcept
	{
		if (!std::isfinite(baseTopDip)) baseTopDip = 0.0;
		if (!std::isfinite(baseBottomDip) || baseBottomDip <= baseTopDip)
			baseBottomDip = baseTopDip + 1.0;
		if (!std::isfinite(desiredTopDip)) desiredTopDip = baseTopDip;
		if (!std::isfinite(desiredBottomDip)) desiredBottomDip = baseBottomDip;
		const double baseHeight = baseBottomDip - baseTopDip;
		const double minimumHeight = baseHeight * 0.000001;
		const bool constrained = desiredBottomDip - desiredTopDip < minimumHeight;
		const double height = (std::max)(minimumHeight, desiredBottomDip - desiredTopDip);
		const double bottom = desiredTopDip + height;
		const double topOffset = desiredTopDip - baseTopDip;
		// 高度不足时只约束底端，不能为满足底端或抓点而把顶边向上推。
		return { { baseTopDip, baseBottomDip, desiredTopDip, bottom, height / baseHeight,
			(baseTopDip + baseBottomDip) / 2.0 + topOffset, topOffset },
			pinBottom ? bottom - baseBottomDip : height - baseHeight, constrained };
	}

	struct BarBottomDockHorizontalMapping
	{
		double baseLeftDip = 0.0;
		double baseRightDip = 0.0;
		double visualLeftDip = 0.0;
		double visualRightDip = 0.0;
		double scaleX = 1.0;
		double rigidGripTranslationXDip = 0.0;
		double rigidOverlayTranslationXDip = 0.0;

		[[nodiscard]] double MapX(double valueDip) const noexcept
		{
			return visualLeftDip + (valueDip - baseLeftDip) * scaleX;
		}

		[[nodiscard]] double UnmapX(double valueDip) const noexcept
		{
			return baseLeftDip + (valueDip - visualLeftDip)
				/ (std::max)(0.000001, scaleX);
		}
	};

	struct BarBottomDockShiftedHorizontalShape
	{
		double gripOffsetDip = 0.0;
		double farErrorDip = 0.0;
		bool valid = false;
	};

	[[nodiscard]] inline BarBottomDockShiftedHorizontalShape ResolveBarBottomDockShiftedHorizontalShape(
		const BarBottomDockHorizontalMapping& presented,
		double presentedOriginX, double presentedTranslationX, double presentedZoom,
		double presentedGripScreenX,
		double nextOriginX, double nextTranslationX, double nextZoom,
		double nextGripScreenX, double nextBaseMainXDip, bool opensRight,
		double nextFarTargetDip) noexcept
	{
		if (!std::isfinite(presentedOriginX) || !std::isfinite(presentedTranslationX)
			|| !std::isfinite(presentedZoom) || presentedZoom <= 0.0
			|| !std::isfinite(presentedGripScreenX) || !std::isfinite(presented.visualLeftDip)
			|| !std::isfinite(presented.visualRightDip) || presented.visualRightDip <= presented.visualLeftDip
			|| !std::isfinite(nextOriginX) || !std::isfinite(nextTranslationX)
			|| !std::isfinite(nextZoom) || nextZoom <= 0.0 || !std::isfinite(nextGripScreenX)
			|| !std::isfinite(nextBaseMainXDip) || !std::isfinite(nextFarTargetDip)) return {};
		const double presentedFarDip = opensRight ? presented.visualRightDip : presented.visualLeftDip;
		const double shift = nextGripScreenX - presentedGripScreenX;
		// 模式交接随未显示的正常输入同移；松手使用成功抓手位置，shift 为零。
		const double nextFarScreenX = presentedOriginX + presentedTranslationX
			+ presentedFarDip * presentedZoom + shift;
		const double grip = ResolveBarBottomDockWorldTargetDip(
			nextGripScreenX, nextOriginX, nextTranslationX, nextZoom) - nextBaseMainXDip;
		const double farError = ResolveBarBottomDockWorldTargetDip(
			nextFarScreenX, nextOriginX, nextTranslationX, nextZoom) - nextFarTargetDip;
		return { grip, farError, std::isfinite(grip) && std::isfinite(farError) };
	}

	struct BarBottomDockCenteredRootPlacement
	{
		double mainCenterDip = 0.0;
		double bodyLeftDip = 0.0;
		double bodyRightDip = 0.0;
		bool valid = false;
	};

	struct BarBottomDockCenteredRootRange
	{
		double minimumDip = 0.0;
		double maximumDip = 0.0;
		bool valid = false;
	};

	[[nodiscard]] inline bool ShouldDeriveBarBottomDockCenteredRoot(
		bool verticallyDocked, BarBottomDockCenterMode centerMode,
		BarBottomDockPhase centerPhase, bool dragActive,
		bool mainBarExpanded, bool centerSpringActive,
		bool farEdgeSpringActive, bool displayTransitionActive,
		bool workspacePlacementActive) noexcept
	{
		return verticallyDocked
			&& centerMode == BarBottomDockCenterMode::Centered
			&& centerPhase == BarBottomDockPhase::Stable
			&& !dragActive && mainBarExpanded
			&& !centerSpringActive && !farEdgeSpringActive
			// 场景放置仅把 Y 留给 displayCenterY；普通显示过渡仍持有根 X。
			&& (!displayTransitionActive || workspacePlacementActive);
	}

	[[nodiscard]] inline BarBottomDockCenteredRootPlacement
		ResolveBarBottomDockCenteredRootPlacement(
			double monitorCenterDip, double mainButtonVisibleWidthDip,
			double mainBarCenterOffsetDip,
			double mainBarVisibleWidthDip) noexcept
	{
		if (!std::isfinite(monitorCenterDip)
			|| !std::isfinite(mainButtonVisibleWidthDip)
			|| !std::isfinite(mainBarCenterOffsetDip)
			|| !std::isfinite(mainBarVisibleWidthDip)
			|| mainButtonVisibleWidthDip <= 0.0
			|| mainBarVisibleWidthDip <= 0.0)
			return {};

		const double relativeLeftDip = (std::min)(
			-mainButtonVisibleWidthDip / 2.0,
			mainBarCenterOffsetDip - mainBarVisibleWidthDip / 2.0);
		const double relativeRightDip = (std::max)(
			mainButtonVisibleWidthDip / 2.0,
			mainBarCenterOffsetDip + mainBarVisibleWidthDip / 2.0);
		const double mainCenterDip = monitorCenterDip
			- (relativeLeftDip + relativeRightDip) / 2.0;
		return {
			mainCenterDip,
			mainCenterDip + relativeLeftDip,
			mainCenterDip + relativeRightDip,
			true,
		};
	}

	[[nodiscard]] inline BarBottomDockCenteredRootRange
		ResolveBarBottomDockCenteredRootRange(
			double monitorCenterDip,
			double mainButtonVisibleWidthMinimumDip,
			double mainButtonVisibleWidthMaximumDip,
			double mainBarCenterOffsetMinimumDip,
			double mainBarCenterOffsetMaximumDip,
			double mainBarVisibleWidthMinimumDip,
			double mainBarVisibleWidthMaximumDip) noexcept
	{
		if (!std::isfinite(monitorCenterDip)
			|| !std::isfinite(mainButtonVisibleWidthMinimumDip)
			|| !std::isfinite(mainButtonVisibleWidthMaximumDip)
			|| !std::isfinite(mainBarCenterOffsetMinimumDip)
			|| !std::isfinite(mainBarCenterOffsetMaximumDip)
			|| !std::isfinite(mainBarVisibleWidthMinimumDip)
			|| !std::isfinite(mainBarVisibleWidthMaximumDip)
			|| mainButtonVisibleWidthMinimumDip < 0.0
			|| mainButtonVisibleWidthMaximumDip <= 0.0
			|| mainButtonVisibleWidthMinimumDip
				> mainButtonVisibleWidthMaximumDip
			|| mainBarCenterOffsetMinimumDip
				> mainBarCenterOffsetMaximumDip
			|| mainBarVisibleWidthMinimumDip < 0.0
			|| mainBarVisibleWidthMaximumDip <= 0.0
			|| mainBarVisibleWidthMinimumDip
				> mainBarVisibleWidthMaximumDip)
			return {};

		const double buttonHalfMinimum =
			mainButtonVisibleWidthMinimumDip / 2.0;
		const double buttonHalfMaximum =
			mainButtonVisibleWidthMaximumDip / 2.0;
		const double barHalfMinimum = mainBarVisibleWidthMinimumDip / 2.0;
		const double barHalfMaximum = mainBarVisibleWidthMaximumDip / 2.0;
		const double barLeftMinimum =
			mainBarCenterOffsetMinimumDip - barHalfMaximum;
		const double barLeftMaximum =
			mainBarCenterOffsetMaximumDip - barHalfMinimum;
		const double barRightMinimum =
			mainBarCenterOffsetMinimumDip + barHalfMinimum;
		const double barRightMaximum =
			mainBarCenterOffsetMaximumDip + barHalfMaximum;
		const double relativeLeftMinimum = (std::min)(
			-buttonHalfMaximum, barLeftMinimum);
		const double relativeLeftMaximum = (std::min)(
			-buttonHalfMinimum, barLeftMaximum);
		const double relativeRightMinimum = (std::max)(
			buttonHalfMinimum, barRightMinimum);
		const double relativeRightMaximum = (std::max)(
			buttonHalfMaximum, barRightMaximum);
		const double bodyCenterMinimum =
			(relativeLeftMinimum + relativeRightMinimum) / 2.0;
		const double bodyCenterMaximum =
			(relativeLeftMaximum + relativeRightMaximum) / 2.0;
		return {
			monitorCenterDip - bodyCenterMaximum,
			monitorCenterDip - bodyCenterMinimum,
			true,
		};
	}

	// 同相轨道：一个量沿共同曲线进度 f 从 start 走向 target（value = start + (target - start)·f）；
	// 静止量 start == target。
	struct BarBottomDockCenteredPoseTrack
	{
		double start = 0.0;
		double target = 0.0;
		[[nodiscard]] constexpr double At(double f) const noexcept { return start + (target - start) * f; }
	};

	struct BarBottomDockCenteredPoseRange
	{
		double rootMinimumDip = 0.0, rootMaximumDip = 0.0;
		double barCenterMinimumDip = 0.0, barCenterMaximumDip = 0.0;
		double barLeftMinimumDip = 0.0, barLeftMaximumDip = 0.0;
		bool valid = false;
	};

	// 居中吸底时主按钮宽、主栏偏移与主栏宽同批次同曲线推进（布局一次 SetTar），它们是联动的：
	// 主栏变宽时根节点反向移动、主栏中心几乎不动。按独立区间分别取极值再相加，会把不可能同时出现的
	// 极值拼在一起（实机：宽 1128→1578 px 时预测多出约 340 px）。这里在共同进度 f ∈ [fMin, fMax]
	// （曲线极值，含 Back 过冲）上逐姿态求实际根位置、主栏中心与主栏左缘；分段线性，极值只在区间端点
	// 与 min/max 切换点取得。buttonVisible/barVisible 含描边（与摆放一致），barRaw 为主栏图元宽（求左缘）。
	[[nodiscard]] inline BarBottomDockCenteredPoseRange
		ResolveBarBottomDockCenteredPoseRange(
			double monitorCenterDip,
			const BarBottomDockCenteredPoseTrack& buttonVisibleWidth,
			const BarBottomDockCenteredPoseTrack& barCenterOffset,
			const BarBottomDockCenteredPoseTrack& barVisibleWidth,
			const BarBottomDockCenteredPoseTrack& barRawWidth,
			double fMinimum, double fMaximum) noexcept
	{
		if (!std::isfinite(fMinimum) || !std::isfinite(fMaximum) || fMinimum > fMaximum) return {};
		double candidates[6]{ fMinimum, fMaximum, 0.0, 0.0, 0.0, 0.0 };
		int count = 2;
		// 左缘切换：-bw/2 = o - w/2；右缘切换：bw/2 = o + w/2。两式都关于 f 线性。
		auto AddKink = [&](double at0, double at1)
			{
				const double slope = at1 - at0;
				if (slope == 0.0 || !std::isfinite(slope)) return;
				const double f = -at0 / slope;
				if (f > fMinimum && f < fMaximum) candidates[count++] = f;
			};
		auto LeftGap = [&](double f) { return barCenterOffset.At(f) - barVisibleWidth.At(f) / 2.0 + buttonVisibleWidth.At(f) / 2.0; };
		auto RightGap = [&](double f) { return barCenterOffset.At(f) + barVisibleWidth.At(f) / 2.0 - buttonVisibleWidth.At(f) / 2.0; };
		AddKink(LeftGap(0.0), LeftGap(1.0));
		AddKink(RightGap(0.0), RightGap(1.0));
		BarBottomDockCenteredPoseRange result;
		for (int index = 0; index < count; ++index)
		{
			const double f = candidates[index];
			const auto placement = ResolveBarBottomDockCenteredRootPlacement(monitorCenterDip,
				buttonVisibleWidth.At(f), barCenterOffset.At(f), barVisibleWidth.At(f));
			if (!placement.valid) return {};
			const double barCenter = placement.mainCenterDip + barCenterOffset.At(f);
			const double barLeft = barCenter - barRawWidth.At(f) / 2.0;
			if (!result.valid)
			{
				result = { placement.mainCenterDip, placement.mainCenterDip, barCenter, barCenter, barLeft, barLeft, true };
				continue;
			}
			result.rootMinimumDip = (std::min)(result.rootMinimumDip, placement.mainCenterDip);
			result.rootMaximumDip = (std::max)(result.rootMaximumDip, placement.mainCenterDip);
			result.barCenterMinimumDip = (std::min)(result.barCenterMinimumDip, barCenter);
			result.barCenterMaximumDip = (std::max)(result.barCenterMaximumDip, barCenter);
			result.barLeftMinimumDip = (std::min)(result.barLeftMinimumDip, barLeft);
			result.barLeftMaximumDip = (std::max)(result.barLeftMaximumDip, barLeft);
		}
		return result;
	}

	[[nodiscard]] inline bool ResolveBarBottomDockInitialMainBarSide(
		bool whiteboardPlacement, bool currentSide) noexcept
	{
		// 桌面首次放置固定为主按钮居左；白板入口继续沿用自己的方向。
		return whiteboardPlacement ? currentSide : true;
	}

	[[nodiscard]] inline BarBottomDockHorizontalMapping
		ResolveBarBottomDockHorizontalMapping(double baseLeftDip,
			double baseRightDip, bool opensRight,
			double rigidGripOffsetDip,
			double farEdgeOffsetDip = 0.0) noexcept
	{
		if (!std::isfinite(baseLeftDip)) baseLeftDip = 0.0;
		if (!std::isfinite(baseRightDip) || baseRightDip <= baseLeftDip)
			baseRightDip = baseLeftDip + 1.0;
		// 水平捕获带为 40 DIP；抓手和成功像素的坐标差不能被 24 DIP 弹簧保护截断。
		rigidGripOffsetDip = std::isfinite(rigidGripOffsetDip) ? rigidGripOffsetDip : 0.0;
		farEdgeOffsetDip = std::isfinite(farEdgeOffsetDip) ? farEdgeOffsetDip : 0.0;
		// 主栏近端跟随抓手，远端独立弹向稳定居中边界；主按钮本身不参与缩放。
		double visualLeft = baseLeftDip
			+ (opensRight ? rigidGripOffsetDip : farEdgeOffsetDip);
		double visualRight = baseRightDip
			+ (opensRight ? farEdgeOffsetDip : rigidGripOffsetDip);
		visualRight = (std::max)(visualLeft + 0.000001, visualRight);
		const double width = visualRight - visualLeft;
		return { baseLeftDip, baseRightDip, visualLeft, visualRight,
			width / (baseRightDip - baseLeftDip), rigidGripOffsetDip, 0.0 };
	}

	[[nodiscard]] inline BarBottomDockHorizontalMapping
		ResolveBarBottomDockRecoveringHorizontalMapping(double baseLeftDip,
			double baseRightDip, bool opensRight,
			double farEdgeOffsetDip) noexcept
	{
		return ResolveBarBottomDockHorizontalMapping(
			baseLeftDip, baseRightDip, opensRight, 0.0, farEdgeOffsetDip);
	}

	[[nodiscard]] inline double ResolveBarBottomDockRebasedFarEdgeOffsetDip(
		double presentedVisualFarEdgeDip, double presentedDirectTranslationPx,
		double nextDirectTranslationPx, double nextBaseFarEdgeDip,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		if (!std::isfinite(presentedVisualFarEdgeDip))
			presentedVisualFarEdgeDip = nextBaseFarEdgeDip;
		const double rebased = presentedVisualFarEdgeDip
			+ (presentedDirectTranslationPx - nextDirectTranslationPx) / zoom
			- nextBaseFarEdgeDip;
		return std::isfinite(rebased) ? rebased : 0.0;
	}

	[[nodiscard]] inline double MapBarBottomDockBodyPixelX(
		double valuePx, const BarBottomDockHorizontalMapping& mapping,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		return mapping.MapX(valuePx / zoom) * zoom;
	}

	[[nodiscard]] inline double UnmapBarBottomDockBodyPixelX(
		double valuePx, const BarBottomDockHorizontalMapping& mapping,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		return mapping.UnmapX(valuePx / zoom) * zoom;
	}

	[[nodiscard]] inline double UnmapBarBottomDockGripPixelX(
		double valuePx, const BarBottomDockHorizontalMapping& mapping,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		return valuePx - mapping.rigidGripTranslationXDip * zoom;
	}

	struct BarBottomDockHitTestPoint
	{
		double logicalX = 0.0;
		double logicalY = 0.0;
		double visualX = 0.0;
		double visualY = 0.0;
	};

	[[nodiscard]] inline double MapBarBottomDockBodyPixelY(
		double valuePx, const BarBottomDockVerticalMapping& mapping,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		return mapping.MapY(valuePx / zoom) * zoom;
	}

	[[nodiscard]] inline double UnmapBarBottomDockBodyPixelY(
		double valuePx, const BarBottomDockVerticalMapping& mapping,
		double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		return mapping.UnmapY(valuePx / zoom) * zoom;
	}

	[[nodiscard]] inline BarBottomDockHitTestPoint
		ResolveBarBottomDockRigidHitTestPoint(double visualX, double visualY,
			const BarBottomDockHorizontalMapping& horizontalMapping,
			const BarBottomDockVerticalMapping& verticalMapping,
			double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		return {
			visualX - horizontalMapping.rigidOverlayTranslationXDip * zoom,
			visualY - verticalMapping.rigidOverlayTranslationYDip * zoom,
			visualX,
			visualY,
		};
	}

	[[nodiscard]] inline BarBottomDockHitTestPoint
		ResolveBarBottomDockBodyHitTestPointFromRigid(
			double rigidX, double rigidY,
			const BarBottomDockHorizontalMapping& horizontalMapping,
			const BarBottomDockVerticalMapping& verticalMapping,
			double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		const double visualX = std::round(rigidX
			+ horizontalMapping.rigidOverlayTranslationXDip * zoom);
		const double visualY = std::round(rigidY
			+ verticalMapping.rigidOverlayTranslationYDip * zoom);
		return {
			UnmapBarBottomDockBodyPixelX(
				visualX, horizontalMapping, zoom),
			UnmapBarBottomDockBodyPixelY(
				visualY, verticalMapping, zoom),
			visualX,
			visualY,
		};
	}

	[[nodiscard]] inline BarBottomDockHitTestPoint
		ResolveBarBottomDockGripHitTestPointFromRigid(
			double rigidX, double rigidY,
			const BarBottomDockHorizontalMapping& horizontalMapping,
			const BarBottomDockVerticalMapping& verticalMapping,
			double zoom) noexcept
	{
		zoom = NormalizeBarBottomDockZoom(zoom);
		const double visualX = std::round(rigidX
			+ horizontalMapping.rigidOverlayTranslationXDip * zoom);
		const double visualY = std::round(rigidY
			+ verticalMapping.rigidOverlayTranslationYDip * zoom);
		return {
			UnmapBarBottomDockGripPixelX(
				visualX, horizontalMapping, zoom),
			UnmapBarBottomDockBodyPixelY(
				visualY, verticalMapping, zoom),
			visualX,
			visualY,
		};
	}

	struct BarBottomDockLocalLightGeometry
	{
		double centerX = 0.0;
		double centerY = 0.0;
		double radiusX = 0.0;
		double radiusY = 0.0;
	};

	[[nodiscard]] inline BarBottomDockLocalLightGeometry
		ResolveBarBottomDockBodyLocalLight(double centerXPx,
			double centerYPx, double radiusPx,
			const BarBottomDockHorizontalMapping& horizontalMapping,
			const BarBottomDockVerticalMapping& mapping,
			double zoom) noexcept
	{
		if (!std::isfinite(centerXPx)) centerXPx = 0.0;
		if (!std::isfinite(centerYPx)) centerYPx = 0.0;
		radiusPx = (std::max)(0.0,
			std::isfinite(radiusPx) ? radiusPx : 0.0);
		const double scaleX = (std::max)(0.000001,
			std::isfinite(horizontalMapping.scaleX)
				? horizontalMapping.scaleX : 1.0);
		const double scaleY = (std::max)(0.000001,
			std::isfinite(mapping.scaleY) ? mapping.scaleY : 1.0);
		// 光标点已经位于视觉坐标；绘制到形变组前先逆映射，避免再变换一次。
		return {
			UnmapBarBottomDockBodyPixelX(centerXPx, horizontalMapping, zoom),
			UnmapBarBottomDockBodyPixelY(centerYPx, mapping, zoom),
			radiusPx / scaleX,
			radiusPx / scaleY,
		};
	}

	[[nodiscard]] inline BarBottomDockLocalLightGeometry
		ResolveBarBottomDockRigidLocalLight(double centerXPx,
			double centerYPx, double radiusPx,
			double translationXDip, double translationYDip,
			double zoom) noexcept
	{
		if (!std::isfinite(centerXPx)) centerXPx = 0.0;
		if (!std::isfinite(centerYPx)) centerYPx = 0.0;
		radiusPx = (std::max)(0.0,
			std::isfinite(radiusPx) ? radiusPx : 0.0);
		zoom = NormalizeBarBottomDockZoom(zoom);
		translationXDip = std::isfinite(translationXDip)
			? translationXDip : 0.0;
		translationYDip = std::isfinite(translationYDip)
			? translationYDip : 0.0;
		return {
			centerXPx - translationXDip * zoom,
			centerYPx - translationYDip * zoom,
			radiusPx,
			radiusPx,
		};
	}

	[[nodiscard]] inline RECT TransformBarBottomDockBodyRect(
		const RECT& bounds, const BarBottomDockVerticalMapping& mapping,
		double zoom) noexcept
	{
		if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
			return {};
		const double mappedTop = MapBarBottomDockBodyPixelY(
			static_cast<double>(bounds.top), mapping, zoom);
		const double mappedBottom = MapBarBottomDockBodyPixelY(
			static_cast<double>(bounds.bottom), mapping, zoom);
		return RECT{
			bounds.left,
			static_cast<LONG>(std::floor((std::min)(mappedTop, mappedBottom))),
			bounds.right,
			static_cast<LONG>(std::ceil((std::max)(mappedTop, mappedBottom))),
		};
	}

	[[nodiscard]] inline RECT TransformBarBottomDockGripRect(
		RECT bounds, const BarBottomDockHorizontalMapping& horizontalMapping,
		const BarBottomDockVerticalMapping& verticalMapping,
		double zoom) noexcept
	{
		// 避免回弹的亚像素坐标经取整后把空边界变成一个像素。
		if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
			return {};
		zoom = NormalizeBarBottomDockZoom(zoom);
		const double xOffset = horizontalMapping.rigidGripTranslationXDip * zoom;
		const double top = MapBarBottomDockBodyPixelY(
			bounds.top, verticalMapping, zoom);
		const double bottom = MapBarBottomDockBodyPixelY(
			bounds.bottom, verticalMapping, zoom);
		return RECT{
			static_cast<LONG>(std::floor(bounds.left + xOffset)),
			static_cast<LONG>(std::floor((std::min)(top, bottom))),
			static_cast<LONG>(std::ceil(bounds.right + xOffset)),
			static_cast<LONG>(std::ceil((std::max)(top, bottom))) };
	}

	[[nodiscard]] inline BarBottomDockLocalLightGeometry
		ResolveBarBottomDockRigidLocalLight(double centerXPx,
			double centerYPx, double radiusPx,
			double translationDip, double zoom) noexcept
	{
		return ResolveBarBottomDockRigidLocalLight(centerXPx, centerYPx,
			radiusPx, 0.0, translationDip, zoom);
	}

	[[nodiscard]] inline BarBottomDockLocalLightGeometry
		ResolveBarBottomDockBodyLocalLight(double centerXPx,
			double centerYPx, double radiusPx,
			const BarBottomDockVerticalMapping& mapping,
			double zoom) noexcept
	{
		return ResolveBarBottomDockBodyLocalLight(centerXPx, centerYPx,
			radiusPx, BarBottomDockHorizontalMapping{}, mapping, zoom);
	}

	[[nodiscard]] inline RECT TransformBarBottomDockBodyRect(
		const RECT& bounds, const BarBottomDockHorizontalMapping& horizontal,
		const BarBottomDockVerticalMapping& vertical, double zoom) noexcept
	{
		if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
			return {};
		const double mappedLeft = MapBarBottomDockBodyPixelX(
			static_cast<double>(bounds.left), horizontal, zoom);
		const double mappedRight = MapBarBottomDockBodyPixelX(
			static_cast<double>(bounds.right), horizontal, zoom);
		const RECT verticalBounds = TransformBarBottomDockBodyRect(
			bounds, vertical, zoom);
		return RECT{
			static_cast<LONG>(std::floor((std::min)(mappedLeft, mappedRight))),
			verticalBounds.top,
			static_cast<LONG>(std::ceil((std::max)(mappedLeft, mappedRight))),
			verticalBounds.bottom,
		};
	}

	[[nodiscard]] inline RECT TranslateBarBottomDockRigidRect(
		const RECT& bounds, double translationDip, double zoom) noexcept
	{
		if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
			return {};
		zoom = NormalizeBarBottomDockZoom(zoom);
		const double translationPx = (std::isfinite(translationDip)
			? translationDip : 0.0) * zoom;
		return RECT{
			bounds.left,
			static_cast<LONG>(std::floor(bounds.top + translationPx)),
			bounds.right,
			static_cast<LONG>(std::ceil(bounds.bottom + translationPx)),
		};
	}

	[[nodiscard]] inline RECT TranslateBarBottomDockRigidRect(
		const RECT& bounds, double translationXDip,
		double translationYDip, double zoom) noexcept
	{
		RECT translated = TranslateBarBottomDockRigidRect(
			bounds, translationYDip, zoom);
		if (translated.right <= translated.left) return {};
		zoom = NormalizeBarBottomDockZoom(zoom);
		const double translationPx = (std::isfinite(translationXDip)
			? translationXDip : 0.0) * zoom;
		translated.left = static_cast<LONG>(std::floor(
			translated.left + translationPx));
		translated.right = static_cast<LONG>(std::ceil(
			translated.right + translationPx));
		return translated;
	}

	[[nodiscard]] inline RECT ResolveBarBottomDockVisualEnvelope(
		const RECT& bounds, double zoom,
		double horizontalOutsetDip = BarBottomDockVisualLimitDip,
		double verticalOutsetDip = BarBottomDockVisualLimitDip) noexcept
	{
		if (bounds.right <= bounds.left || bounds.bottom <= bounds.top)
			return {};
		zoom = NormalizeBarBottomDockZoom(zoom);
		const LONG horizontalPadding = static_cast<LONG>(
			std::ceil((std::max)(BarBottomDockVisualLimitDip,
				std::isfinite(horizontalOutsetDip) ? horizontalOutsetDip : 0.0) * zoom));
		const LONG verticalPadding = static_cast<LONG>(
			std::ceil((std::max)(BarBottomDockVisualLimitDip,
				std::isfinite(verticalOutsetDip) ? verticalOutsetDip : 0.0) * zoom));
		return RECT{ bounds.left - horizontalPadding,
			bounds.top - verticalPadding, bounds.right + horizontalPadding,
			bounds.bottom + verticalPadding };
	}

	[[nodiscard]] inline RECT ResolveBarBottomDockCapacityEnvelope(
		const RECT& elasticBaseBounds, double zoom,
		double horizontalOutsetDip = BarBottomDockVisualLimitDip,
		double verticalOutsetDip = BarBottomDockVisualLimitDip) noexcept
	{
		if (elasticBaseBounds.right <= elasticBaseBounds.left
			|| elasticBaseBounds.bottom <= elasticBaseBounds.top)
			return {};
		// 始终从未形变基线扩完整包络，不能从端点映射后的 bounds 反推。
		return ResolveBarBottomDockVisualEnvelope(
			elasticBaseBounds, zoom, horizontalOutsetDip, verticalOutsetDip);
	}

	[[nodiscard]] inline bool
		ShouldKeepBarBottomDockedAfterBlockedDownwardRelease(
			bool downwardDetachSeen, double rawMainCenterScreenY,
			double maximumVisibleCenterScreenY, double dockCenterScreenY,
			double toleranceScreenPx = 0.5) noexcept
	{
		if (!downwardDetachSeen || !std::isfinite(rawMainCenterScreenY)
			|| !std::isfinite(maximumVisibleCenterScreenY)
			|| !std::isfinite(dockCenterScreenY))
			return false;
		toleranceScreenPx = std::isfinite(toleranceScreenPx)
			? (std::max)(0.0, toleranceScreenPx) : 0.5;
		return rawMainCenterScreenY > maximumVisibleCenterScreenY
			&& maximumVisibleCenterScreenY
				<= dockCenterScreenY + toleranceScreenPx;
	}

	// 所有写者先独占奇数 serial，避免两个 fetch_add 把写入中的 tuple 误标为稳定。
	inline void BeginBarBottomDockTransition(
		std::atomic<unsigned long long>& serial) noexcept
	{
		auto expected = serial.load(std::memory_order_acquire);
		for (;;)
		{
			if ((expected & 1ULL) == 0 && serial.compare_exchange_weak(
				expected, expected + 1, std::memory_order_acq_rel, std::memory_order_acquire))
			{
				// 奇数所有权先于后续 relaxed 载荷发布，配对读端的校验前 acquire 栅栏。
				std::atomic_thread_fence(std::memory_order_release);
				return;
			}
			expected = serial.load(std::memory_order_acquire);
		}
	}

	[[nodiscard]] inline bool TryBeginBarBottomDockFrameTransition(
		std::atomic<unsigned long long>& serial,
		unsigned long long consumedSerial, bool dragActive) noexcept
	{
		// 渲染帧只能归位自己消费过的非拖动状态；不能替更新的抓取或捕获确认屏障。
		if (dragActive || (consumedSerial & 1ULL) != 0) return false;
		if (!serial.compare_exchange_strong(consumedSerial, consumedSerial + 1,
			std::memory_order_acq_rel, std::memory_order_acquire)) return false;
		std::atomic_thread_fence(std::memory_order_release);
		return true;
	}

	inline unsigned long long FinishBarBottomDockTransition(
		std::atomic<unsigned long long>& serial,
		std::atomic<unsigned long long>& deferredSerial, bool deferWindowMove) noexcept
	{
		const auto next = serial.load(std::memory_order_relaxed) + 1;
		if (deferWindowMove) deferredSerial.store(next, std::memory_order_relaxed);
		serial.store(next, std::memory_order_release);
		return next;
	}

	[[nodiscard]] constexpr bool ShouldDeferBarBottomDockReleaseHandoff(
		bool dragActive, bool directDragStillOwnsWindow,
		bool directTranslationPending) noexcept
	{
		return !dragActive && directDragStillOwnsWindow
			&& directTranslationPending;
	}

	[[nodiscard]] inline POINT ResolveBarBottomDockFrameTranslation(
		unsigned long long frameTransitionSerial,
		unsigned long long observedSerialBefore,
		unsigned long long observedSerialAfter,
		POINT latestTranslation, POINT presentedTranslation) noexcept
	{
		// serial 为偶数且提交前后未变化时，最新位移仍属于当前形态。
		const bool frameStillCurrent = (frameTransitionSerial & 1ULL) == 0
			&& observedSerialBefore == frameTransitionSerial
			&& observedSerialAfter == frameTransitionSerial;
		return frameStillCurrent ? latestTranslation : presentedTranslation;
	}

	struct BarBottomDockFramePresentationDecision
	{
		POINT translation{};
		bool deferred = false;
	};

	[[nodiscard]] inline BarBottomDockFramePresentationDecision
		ResolveBarBottomDockFramePresentation(
			unsigned long long frameTransitionSerial, POINT frameTranslation,
			unsigned long long observedSerialBefore,
			unsigned long long observedSerialAfter,
			unsigned long long deferredTransitionSerial,
			unsigned long long presentedTransitionSerial,
			POINT latestTranslation, POINT presentedTranslation,
			bool requireFrameTranslation = false) noexcept
	{
		// 尚未完成的发布无法区分普通采样与新形态，不能提交混合 tuple。
		if ((frameTransitionSerial & 1ULL) != 0
			|| (observedSerialBefore & 1ULL) != 0
			|| observedSerialBefore != observedSerialAfter
			|| deferredTransitionSerial > frameTransitionSerial)
			return { presentedTranslation, true };
		// 首张转换位图已包含此屏障：使用配套位移，后续普通采样不能使其饥饿。
		if (deferredTransitionSerial > presentedTransitionSerial)
			return { frameTranslation, false };
		// 屏幕吸附端点已按本帧直移量反算，不能再搭配较新的 HWND 位移。
		if (requireFrameTranslation) return { frameTranslation, false };
		return { ResolveBarBottomDockFrameTranslation(frameTransitionSerial,
			observedSerialBefore, observedSerialAfter,
			latestTranslation, presentedTranslation), false };
	}

	[[nodiscard]] inline bool ShouldDeferBarDirectWindowMove(
		unsigned long long awaitedTransitionSerial,
		unsigned long long candidateTransitionSerial,
		unsigned long long observedSerialBefore,
		unsigned long long observedSerialAfter,
		unsigned long long deferredTransitionSerial,
		unsigned long long presentedTransitionSerial) noexcept
	{
		// 局部门禁之外，还必须确认当前稳定 tuple 已包含所有未呈现屏障。
		return awaitedTransitionSerial != 0
			|| deferredTransitionSerial > presentedTransitionSerial
			|| deferredTransitionSerial > candidateTransitionSerial
			|| (candidateTransitionSerial & 1ULL) != 0
			|| observedSerialBefore != candidateTransitionSerial
			|| observedSerialAfter != candidateTransitionSerial;
	}

	[[nodiscard]] inline BarBottomDockVerticalMapping
		ResolveBarBottomDockVerticalMapping(double baseTopDip,
			double baseBottomDip, double elasticOffsetDip,
			double captureBottomOffsetDip = 0.0,
		bool preserveCaptureBottomOffset = false) noexcept
	{
		if (!std::isfinite(baseTopDip)) baseTopDip = 0.0;
		if (!std::isfinite(baseBottomDip) || baseBottomDip <= baseTopDip)
			baseBottomDip = baseTopDip + 1.0;
		elasticOffsetDip = std::clamp(
			std::isfinite(elasticOffsetDip) ? elasticOffsetDip : 0.0,
			-BarBottomDockVisualLimitDip, BarBottomDockVisualLimitDip);
		captureBottomOffsetDip = std::isfinite(captureBottomOffsetDip) ? captureBottomOffsetDip : 0.0;
		// 仅成功像素的捕获初值可超出常规保护，不能在映射阶段再次截断。
		if (!preserveCaptureBottomOffset)
			captureBottomOffsetDip = std::clamp(captureBottomOffsetDip,
				-BarBottomDockVisualLimitDip, BarBottomDockVisualLimitDip);
		// 捕获首帧下端点保留原屏幕位置，再独立弹向 dock 线。
		const double visualBottom = baseBottomDip + captureBottomOffsetDip;
		const double visualTop = (std::min)(visualBottom - 0.000001,
			baseTopDip + elasticOffsetDip);
		const double baseHeight = baseBottomDip - baseTopDip;
		return {
			baseTopDip,
			baseBottomDip,
			visualTop,
			visualBottom,
			(visualBottom - visualTop) / baseHeight,
			(baseTopDip + baseBottomDip) / 2.0 + elasticOffsetDip,
			elasticOffsetDip,
		};
	}

	// 字体静止目标复用已解析的真实抓手；捕获下端点的独立弹簧仍以零偏移为终点。
	[[nodiscard]] inline double ResolveBarBottomDockFontTargetScale(
		const BarBottomDockVerticalMapping& resolved, bool directHold) noexcept
	{
		return directHold ? ResolveBarBottomDockVerticalMapping(
			resolved.baseTopDip, resolved.baseBottomDip, resolved.rigidOverlayTranslationYDip, 0.0, true).scaleY : 1.0;
	}

	[[nodiscard]] inline BarBottomDockVerticalMapping
		ResolveBarBottomDockRecoveringVerticalMapping(double baseTopDip,
			double baseBottomDip, double elasticOffsetDip,
			double captureBottomOffsetDip = 0.0,
		bool preserveCaptureBottomOffset = false,
		bool preserveElasticOffset = false) noexcept
	{
		if (!std::isfinite(baseTopDip)) baseTopDip = 0.0;
		if (!std::isfinite(baseBottomDip) || baseBottomDip <= baseTopDip)
			baseBottomDip = baseTopDip + 1.0;
		elasticOffsetDip = std::isfinite(elasticOffsetDip) ? elasticOffsetDip : 0.0;
		if (!preserveElasticOffset)
			elasticOffsetDip = std::clamp(elasticOffsetDip,
				-BarBottomDockVisualLimitDip, BarBottomDockVisualLimitDip);
		captureBottomOffsetDip = std::isfinite(captureBottomOffsetDip) ? captureBottomOffsetDip : 0.0;
		// 仅成功像素的捕获初值可超出常规保护，不能在映射阶段再次截断。
		if (!preserveCaptureBottomOffset)
			captureBottomOffsetDip = std::clamp(captureBottomOffsetDip,
				-BarBottomDockVisualLimitDip, BarBottomDockVisualLimitDip);
		const double visualBottom = (std::max)(baseTopDip + 0.000001,
			baseBottomDip - elasticOffsetDip + captureBottomOffsetDip);
		const double baseHeight = baseBottomDip - baseTopDip;
		return {
			baseTopDip,
			baseBottomDip,
			baseTopDip,
			visualBottom,
			(visualBottom - baseTopDip) / baseHeight,
			(baseTopDip + baseBottomDip) / 2.0,
			0.0,
		};
	}

	// —— 底栏收纳 ——
	// 桌面底栏展开时可用；白板主栏固定贴底，始终可用。
	[[nodiscard]] constexpr bool IsBarStowAvailable(bool enabled, bool dockable, bool fixedBottom,
		BarBottomDockMode mode, bool folded) noexcept
	{
		return enabled && (fixedBottom || (dockable && mode == BarBottomDockMode::BottomDocked && !folded));
	}
	// 拖动期间锁存上一次显隐，松手后再按最终结果求值；折叠会移除依附的主栏，不受锁存限制。
	[[nodiscard]] constexpr bool ResolveBarStowTabTarget(bool available, bool folded,
		bool dragActive, bool previousTarget) noexcept
	{
		return dragActive && !folded ? previousTarget : available;
	}
	// 屏幕 DIP → 主栏布局 DIP。用户自定义缩放（configZoom）仍然作用于凸起。
	[[nodiscard]] inline double ResolveBarStowUnit(double dpiZoom, double configZoom, double layoutZoom) noexcept
	{
		dpiZoom = NormalizeBarBottomDockZoom(dpiZoom);
		configZoom = NormalizeBarBottomDockZoom(configZoom);
		return dpiZoom * configZoom / NormalizeBarBottomDockZoom(layoutZoom);
	}
	// 收起线：有任务栏垫底时为停靠线（任务栏上沿），否则为屏幕底边；5 DIP 停靠间隙不参与截断。
	[[nodiscard]] inline double ResolveBarStowEdgeScreenY(const RECT& monitorBounds,
		double dockLineScreenY, double dpiScale) noexcept
	{
		const double bottom = static_cast<double>(monitorBounds.bottom);
		if (!std::isfinite(dockLineScreenY)) return bottom;
		const double inset = ResolveBarBottomDockInsetPixels(BarWhiteboardBottomInsetDip, dpiScale);
		return dockLineScreenY >= bottom - inset - 0.5 || dockLineScreenY <= monitorBounds.top
			? bottom : dockLineScreenY;
	}
	// 根位置由停靠中心与收起中心按同一进度合成；任务栏移动任一端点时进度不变，位置保持连续。
	[[nodiscard]] inline double ResolveBarStowOffsetPx(double dockCenterY, double stowEdgeY,
		double sinkPx, double bodyHalfHeightPx, double progress) noexcept
	{
		progress = std::clamp(std::isfinite(progress) ? progress : 0.0, 0.0, 1.0);
		if (progress <= 0.0) return 0.0;
		const double offset = (stowEdgeY + sinkPx + bodyHalfHeightPx - dockCenterY) * progress;
		return std::isfinite(offset) ? offset : 0.0;
	}

	struct BarStowTabInput
	{
		double barLeftDip = 0.0, barTopDip = 0.0, barWidthDip = 0.0, barCornerDip = 0.0;
		bool hasMainButton = true;
		double mainLeftDip = 0.0, mainWidthDip = 0.0;
		double unit = 1.0;      // 屏幕 DIP → 布局 DIP
		double growth = 0.0;    // 0 缩回、1 长出
		double stow = 0.0;      // 0 展开、1 收起
		double sinkDip = 0.0;   // 收起后主栏上沿低于收起线的深度（布局 DIP）
		double buttonGapDip = 5.0, buttonSideDip = 32.5;
		std::optional<double> edgeDip; // 有收纳位移时的收起线（布局 DIP）
	};
	struct BarStowTabGeometry
	{
		double centerDip = 0.0, widthDip = 0.0, heightDip = 0.0; // 中心为布局绝对坐标
		double capRadiusDip = 0.0, footRadiusDip = 0.0;
		double footLiftDip = 0.0; // 主栏上沿沉到收起线以下后，根部小弧停在收起线上，高出主栏上沿的距离
		double hitExtensionDip = 0.0; // 可点范围越过主栏上沿的部分：轮廓不延伸，悬停与按下底板覆盖到此
		double topDip = 0.0;
		double growth = 0.0; // 计入主栏可用宽度后的实际生长程度
		bool valid = false;
	};
	[[nodiscard]] inline BarStowTabGeometry ResolveBarStowTabGeometry(const BarStowTabInput& input) noexcept
	{
		BarStowTabGeometry result;
		const double unit = std::isfinite(input.unit) && input.unit > 0.0 ? input.unit : 1.0;
		double growth = std::clamp(std::isfinite(input.growth) ? input.growth : 0.0, 0.0, 1.0);
		const double stow = std::clamp(std::isfinite(input.stow) ? input.stow : 0.0, 0.0, 1.0);
		result.footRadiusDip = BarStowTabFootRadiusDip * unit;
		// 主栏较窄时凸起跟着收窄；折叠、展开途中宽度不足则平滑缩没，不会突然消失。
		const double span = input.barWidthDip - 2.0 * (input.barCornerDip + result.footRadiusDip);
		if (!std::isfinite(span)) return {};
		growth *= std::clamp((span / (BarStowTabMinimumWidthDip * unit) - 1.0) * 2.0, 0.0, 1.0);
		result.growth = growth;
		// 展开时较宽，收起时两侧随进度收窄到半圆的直径。
		result.widthDip = (std::max)(0.0, (std::min)(span, std::lerp(BarStowTabWidthDip, BarStowTabVisibleDip * 2.0, stow) * unit
			* (BarStowTabGrowthWidthScale + (1.0 - BarStowTabGrowthWidthScale) * growth)));
		// 顶部圆角随收起连续变大，两侧相接后成为半圆。
		result.capRadiusDip = (std::min)(std::lerp(BarStowTabCapRadiusDip, BarStowTabVisibleDip, stow) * unit, result.widthDip / 2.0);
		// 收起时拉长，让主栏上沿连同投影、柔光完全沉到收起线以下。
		const double stowedHeight = BarStowTabVisibleDip * unit + (std::max)(0.0, input.sinkDip);
		result.heightDip = (BarStowTabHeightDip * unit
			+ (stowedHeight - BarStowTabHeightDip * unit) * stow) * growth;
		result.topDip = input.barTopDip - result.heightDip;
		if (stow > 0.0 && input.edgeDip)
			result.footLiftDip = std::clamp(input.barTopDip - *input.edgeDip, 0.0, result.heightDip);
		// 有主按钮时以整体外框居中，白板没有主按钮则以主栏居中。
		const double barRight = input.barLeftDip + input.barWidthDip;
		const double left = input.hasMainButton ? (std::min)(input.barLeftDip, input.mainLeftDip) : input.barLeftDip;
		const double right = input.hasMainButton
			? (std::max)(barRight, input.mainLeftDip + input.mainWidthDip) : barRight;
		// 根部须落在主栏上沿的直边内；主栏过窄（展开、折叠途中）时视为放不下。
		const double reserve = input.barCornerDip + result.footRadiusDip + result.widthDip / 2.0;
		const double minimum = input.barLeftDip + reserve, maximum = barRight - reserve;
		if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(input.barTopDip)
			|| !std::isfinite(minimum) || !std::isfinite(maximum)) return {};
		// 收窄到恰好占满直边时上下限只差舍入误差。
		result.centerDip = std::clamp((left + right) / 2.0, minimum, (std::max)(minimum, maximum));
		result.hitExtensionDip = (std::min)(BarStowTabHitExtensionDip * unit,
			input.buttonGapDip + input.buttonSideDip / 4.0) * (1.0 - stow) * growth;
		result.valid = growth > 0.0 && result.widthDip > 0.0;
		return result;
	}

	struct BarBottomDockSpringState
	{
		double positionDip = 0.0;
		double velocityDipPerSecond = 0.0;
	};

	[[nodiscard]] inline bool SeedBarBottomDockCaptureBottom(
		BarBottomDockSpringState& spring,
		BarBottomDockMode presentedMode, BarBottomDockMode nextMode,
		double presentedBottomScreenY, double nextBaseBottomScreenY,
		double zoom, bool animationsEnabled) noexcept
	{
		if (presentedMode != BarBottomDockMode::Floating
			|| nextMode != BarBottomDockMode::BottomDocked) return false;
		// 捕获从成功像素播入；被跳过的候选帧不能消费这次交接。
		const double offset = (presentedBottomScreenY - nextBaseBottomScreenY)
			/ NormalizeBarBottomDockZoom(zoom);
		spring.positionDip = animationsEnabled && std::isfinite(offset) ? offset : 0.0;
		spring.velocityDipPerSecond = 0.0;
		return true;
	}

	[[nodiscard]] inline bool SeedBarBottomDockDetach(
		BarBottomDockSpringState& spring, BarBottomDockSpringState& captureBottom,
		BarBottomDockMode presentedMode, BarBottomDockMode nextMode,
		double presentedBaseTopScreenY, double presentedTopScreenY, double presentedBottomScreenY,
		double nextBaseTopScreenY, double nextBaseBottomScreenY,
		double zoom, bool animationsEnabled) noexcept
	{
		if (presentedMode != BarBottomDockMode::BottomDocked
			|| nextMode != BarBottomDockMode::Floating) return false;
		zoom = NormalizeBarBottomDockZoom(zoom);
		const double elastic = (presentedTopScreenY - presentedBaseTopScreenY) / zoom;
		// Floating 顶端由当前指针平移持有；底端跟随同一平移，保留成功帧完整高度。
		const double normalMove = nextBaseTopScreenY - presentedTopScreenY;
		const double capture = elastic
			+ (presentedBottomScreenY + normalMove - nextBaseBottomScreenY) / zoom;
		spring = { animationsEnabled && std::isfinite(elastic) ? elastic : 0.0, 0.0 };
		captureBottom = { animationsEnabled && std::isfinite(capture) ? capture : 0.0, 0.0 };
		return true;
	}

	struct BarBottomDockSpringResult
	{
		double positionDip = 0.0;
		double velocityDipPerSecond = 0.0;
		bool active = false;
	};

	[[nodiscard]] inline BarBottomDockSpringResult AdvanceBarBottomDockSpring(
		BarBottomDockSpringState& state, double targetDip, double dtSeconds,
		bool animationsEnabled = true, bool preservePresentedOffset = false) noexcept
	{
		if (!std::isfinite(targetDip)) targetDip = 0.0;
		targetDip = std::clamp(targetDip,
			-BarBottomDockVisualLimitDip, BarBottomDockVisualLimitDip);
		if (!std::isfinite(state.positionDip)) state.positionDip = targetDip;
		if (!std::isfinite(state.velocityDipPerSecond))
			state.velocityDipPerSecond = 0.0;
		if (!animationsEnabled)
		{
			state.positionDip = targetDip;
			state.velocityDipPerSecond = 0.0;
			return { state.positionDip, state.velocityDipPerSecond, false };
		}

		// 水平交接允许从真实旧像素连续衰减；保护只阻止进一步向外发散。
		const double positionLimitDip = preservePresentedOffset
			? (std::max)(BarBottomDockVisualLimitDip, std::abs(state.positionDip))
			: BarBottomDockVisualLimitDip;
		dtSeconds = std::clamp(std::isfinite(dtSeconds) ? dtSeconds : 0.0,
			0.0, BarBottomDockSpringMaxDtSeconds);
		double remaining = dtSeconds;
		while (remaining > 0.0)
		{
			const double step = (std::min)(remaining, BarBottomDockSpringStepSeconds);
			const double acceleration = BarBottomDockSpringOmega
				* BarBottomDockSpringOmega * (targetDip - state.positionDip)
				- 2.0 * BarBottomDockSpringDampingRatio
				* BarBottomDockSpringOmega * state.velocityDipPerSecond;
			state.velocityDipPerSecond += acceleration * step;
			state.positionDip += state.velocityDipPerSecond * step;
			if (state.positionDip > positionLimitDip)
			{
				state.positionDip = positionLimitDip;
				if (state.velocityDipPerSecond > 0.0)
					state.velocityDipPerSecond = 0.0;
			}
			else if (state.positionDip < -positionLimitDip)
			{
				state.positionDip = -positionLimitDip;
				if (state.velocityDipPerSecond < 0.0)
					state.velocityDipPerSecond = 0.0;
			}
			remaining -= step;
		}

		const bool settled = std::abs(state.positionDip - targetDip)
			<= BarBottomDockSettleDistanceDip
			&& std::abs(state.velocityDipPerSecond)
			<= BarBottomDockSettleVelocityDipPerSecond;
		if (settled)
		{
			state.positionDip = targetDip;
			state.velocityDipPerSecond = 0.0;
		}
		return { state.positionDip, state.velocityDipPerSecond, !settled };
	}
}
