module;

#include <windows.h>
#include "Ppt.Recovery.h"
#include "../../Business/PptSessionToken.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

export module Inkeys.UI.Ppt;

export namespace Inkeys::UI::Ppt
{
	enum class Control : std::uint8_t
	{
		BottomLeft,
		BottomRight,
		MiddleLeft,
		MiddleRight,
	};

	struct LayoutConfiguration
	{
		float bottomPairWidth = 0.0F;
		float bottomPairHeight = 0.0F;
		float middlePairWidth = 0.0F;
		float middlePairHeight = 0.0F;
		float exitWidth = 0.0F;
		float exitHeight = 0.0F;
		float bottomPairScale = 1.0F;
		float middlePairScale = 1.0F;
		float exitScale = 1.0F;
		bool showBottomPair = true;
		bool showMiddlePair = false;
		bool showExit = true;
		bool rememberPosition = true;
	};

	// 运行偏好独立于磁盘基线；只有同场、同代次的已提交 pair 可以推进它。
	struct PositionState
	{
		LayoutConfiguration configuration;
		std::uint64_t session = 0;
		std::uint64_t epoch = 1;
		std::array<std::uint64_t, 2> pairVersions{};
		bool active = false;

		void RestorePositions(const LayoutConfiguration& saved) noexcept
		{
			configuration.bottomPairWidth = saved.bottomPairWidth;
			configuration.bottomPairHeight = saved.bottomPairHeight;
			configuration.middlePairWidth = saved.middlePairWidth;
			configuration.middlePairHeight = saved.middlePairHeight;
			++epoch;
			pairVersions = {};
		}

		bool BeginSession(std::uint64_t nextSession,
			const LayoutConfiguration& saved) noexcept
		{
			if (nextSession == 0 || nextSession <= session) return false;
			session = nextSession;
			active = true;
			RestorePositions(saved);
			return true;
		}

		bool EndSession(std::uint64_t expectedSession) noexcept
		{
			if (!active || session != expectedSession) return false;
			active = false;
			++epoch;
			return configuration.rememberPosition;
		}

		bool SetRemember(bool remember) noexcept
		{
			if (configuration.rememberPosition == remember) return false;
			configuration.rememberPosition = remember;
			return true; // 两个开关边沿都冻结当时的位置。
		}

		bool CommitPair(std::uint64_t expectedSession, std::uint64_t expectedEpoch,
			std::size_t pair, std::uint64_t version, float x, float y) noexcept
		{
			if (!active || session != expectedSession || epoch != expectedEpoch
				|| pair >= pairVersions.size() || version <= pairVersions[pair]
				|| !std::isfinite(x) || !std::isfinite(y)) return false;
			pairVersions[pair] = version;
			if (pair == 0)
			{
				configuration.bottomPairWidth = x;
				configuration.bottomPairHeight = y;
			}
			else
			{
				configuration.middlePairWidth = x;
				configuration.middlePairHeight = y;
			}
			return true;
		}
	};

	struct ControlLayout
	{
		RECT expanded{};
		RECT hidden{};
		SIZE backing{ 1, 1 };
		float scale = 1.0F;
		bool enabled = false;
	};

	struct RuntimeLayoutConfiguration
	{
		LayoutConfiguration configuration;
		float dpiScale = 1.0F;
	};

	struct VisualRect
	{
		float left = 0.0F;
		float top = 0.0F;
		float right = 0.0F;
		float bottom = 0.0F;
	};

	struct VisualLine
	{
		float x1 = 0.0F;
		float y1 = 0.0F;
		float x2 = 0.0F;
		float y2 = 0.0F;
	};

	struct ControlVisualGeometry
	{
		VisualLine dragHandle{};
		VisualRect previous{};
		VisualRect currentPage{};
		VisualRect totalPage{};
		VisualRect next{};
		VisualRect action{};
	};

	struct PageText
	{
		std::wstring current;
		std::wstring total;
	};

	struct PageStatePublication
	{
		int currentPage = -1;
		int totalPage = -1;
	};
	enum class PageStateMode : std::uint8_t { Pending, BasicControl, InkReady };
	// 只缓存同场最近已准备好的纯数字；Pending中的目标数字不能提前成为可见页码。
	struct StablePageNumbers
	{
		std::uint64_t session = 0;
		int currentPage = -1, totalPage = -1;
		constexpr void Observe(std::uint64_t nextSession, int current, int total,
			PageStateMode mode, bool endScreen = false) noexcept
		{
			// 已显示无总数的结束页后，回退途中的未知帧不能再借用结束前的数字。
			if (session != nextSession || (endScreen && total <= 0))
			{
				*this = {};
				session = nextSession;
			}
			if(!session||mode==PageStateMode::Pending||total<=0
				|| (current!=-1&&(current<=0||current>total)))return;
			currentPage=current;totalPage=total;
		}
	};

	struct PagePresentationState
	{
		int currentPage = -1;
		int totalPage = -1;
		std::uint64_t targetRevision = 0;
		PageStateMode mode = PageStateMode::Pending;
		std::uint64_t pageAckEpoch = 0;
		bool endScreen = false;

		constexpr void Publish(int current, int total, std::uint64_t target,
			PageStateMode nextMode, bool atEnd = false) noexcept
		{
			if (currentPage != current || totalPage != total || targetRevision != target
				|| mode != nextMode) ++pageAckEpoch;
			currentPage = current;
			totalPage = total;
			targetRevision = target;
			mode = nextMode;
			endScreen = atEnd;
		}

		[[nodiscard]] constexpr std::optional<PageStatePublication> NumericPageOverride(
			const StablePageNumbers& stable, std::uint64_t session, bool continuous, bool recovering) const noexcept
		{
			const bool sameSession = session != 0 && session == stable.session;
			// 长按只填补同场短暂未知的数字。-1/N 和无总数的 State=5 都按本轮结束页显示。
			if (continuous)
			{
				if (mode != PageStateMode::BasicControl || currentPage != -1 || totalPage != -1
					|| endScreen || !sameSession || stable.totalPage <= 0) return std::nullopt;
			}
			else if (mode != PageStateMode::Pending && !recovering) return std::nullopt;

			// 普通等待仍须遮住尚未就绪的目标页，首次准备时显示占位符。
			if (!sameSession) return PageStatePublication{};
			return PageStatePublication{ stable.currentPage, stable.totalPage };
		}

		[[nodiscard]] constexpr bool CanAcknowledge(int current, int total,
			std::uint64_t target, std::uint64_t epoch) const noexcept
		{
			// 基础数字和暂存旧显示不代表 Draw3 已呈现，不能转发墨迹回执。
			return mode == PageStateMode::InkReady && target != 0
				&& epoch == pageAckEpoch
				&& target == targetRevision && current == currentPage && total == totalPage
				&& total > 0 && (current == -1 || (current > 0 && current <= total));
		}
	};

	[[nodiscard]] constexpr PageStatePublication ResolvePageStateForPublication(
		int readyCurrentPage, int readyTotalPage,
		int observedCurrentPage, int observedTotalPage) noexcept
	{
		if (observedTotalPage <= 0 || observedCurrentPage == 0) return {};
		if (observedCurrentPage < 0) return { -1, observedTotalPage };
		return { readyCurrentPage, readyTotalPage };
	}

	[[nodiscard]] inline ControlVisualGeometry ResolveControlVisualGeometry(
		Control control) noexcept
	{
		ControlVisualGeometry geometry;
		if (control == Control::BottomLeft || control == Control::BottomRight)
		{
			const bool left = control == Control::BottomLeft;
			geometry.dragHandle = left
				? VisualLine{ 10.0F, 11.25F, 10.0F, 31.25F }
				: VisualLine{ 155.0F, 11.25F, 155.0F, 31.25F };
			const float buttonInset = left ? 15.0F : 5.0F;
			geometry.previous = { buttonInset, 5.0F,
				buttonInset + 32.5F, 37.5F };
			geometry.currentPage = { buttonInset + 37.5F, 5.0F,
				buttonInset + 72.5F, 37.5F };
			geometry.totalPage = { buttonInset + 72.5F, 5.0F,
				buttonInset + 107.5F, 37.5F };
			geometry.next = { buttonInset + 112.5F, 5.0F,
				buttonInset + 145.0F, 37.5F };
		}
		else
		{
			geometry.dragHandle = { 11.25F, 10.0F, 31.25F, 10.0F };
			geometry.previous = { 5.0F, 15.0F, 37.5F, 47.5F };
			geometry.currentPage = { 5.0F, 52.5F, 37.5F, 87.5F };
			geometry.totalPage = { 5.0F, 87.5F, 37.5F, 122.5F };
			geometry.next = { 5.0F, 127.5F, 37.5F, 160.0F };
		}
		return geometry;
	}

	[[nodiscard]] inline PageText ResolvePageText(Control control,
		int currentPage, int totalPage)
	{
		const int maximum = control == Control::MiddleLeft ||
			control == Control::MiddleRight ? 999 : 9999;
		return {
			currentPage < 0 ? L"-" : std::to_wstring((std::min)(maximum, currentPage)),
			L"/" + (totalPage < 0 ? std::wstring(L"-")
				: std::to_wstring((std::min)(maximum, totalPage))),
		};
	}

	[[nodiscard]] inline bool IsInPageHitArea(Control control,
		float x, float y) noexcept
	{
		const auto geometry = ResolveControlVisualGeometry(control);
		if (control == Control::BottomLeft || control == Control::BottomRight)
			return x >= geometry.currentPage.left && x <= geometry.totalPage.right;
		return y >= geometry.currentPage.top && y <= geometry.totalPage.bottom;
	}

	struct DragResolution
	{
		float width = 0.0F;
		float height = 0.0F;
		bool accepted = true;
	};

	struct PptDiagnosticDamageResolution
	{
		RECT damage{};
		bool drawActive = false;
		bool drawFinal = false;
		bool keepFinalFrame = false;
	};

	[[nodiscard]] inline float NormalizePptDpiScale(float dpiScale) noexcept
	{
		if (!std::isfinite(dpiScale) || dpiScale <= 0.0F) return 1.0F;
		return std::clamp(dpiScale, 0.5F, 4.0F);
	}

	[[nodiscard]] inline float NormalizePptRuntimeControlScale(float scale) noexcept
	{
		if (!std::isfinite(scale) || scale <= 0.0F) return 1.0F;
		return std::clamp(scale, 1.0F / 128.0F, 3.0F);
	}

	[[nodiscard]] inline float AdvanceLegacyValue(float current, float target,
		float divisor = 15.0F, float minimumStep = 0.1F) noexcept
	{
		if (!std::isfinite(current) || !std::isfinite(target) || divisor <= 0.0F ||
			minimumStep <= 0.0F) return target;
		const float difference = target - current;
		if (std::abs(difference) <= minimumStep) return target;
		const float step = (std::max)(minimumStep, std::abs(difference) / divisor);
		return current + std::copysign((std::min)(step, std::abs(difference)), difference);
	}

	[[nodiscard]] inline float EasePptDisplayTransition(float progress) noexcept
	{
		progress = std::clamp(progress, 0.0F, 1.0F);
		return progress < 0.5F
			? 4.0F * progress * progress * progress
			: 1.0F - std::pow(-2.0F * progress + 2.0F, 3.0F) / 2.0F;
	}

	[[nodiscard]] inline float InterpolatePptDisplayValue(
		float start, float target, float progress) noexcept
	{
		if (!std::isfinite(start) || !std::isfinite(target)) return target;
		const float eased = EasePptDisplayTransition(progress);
		return start + (target - start) * eased;
	}

	[[nodiscard]] inline ControlLayout ResolveControlLayout(Control control,
		const RECT& monitor, const LayoutConfiguration& config,
		bool presentationVisible, float dpiScale = 1.0F) noexcept
	{
		const float width = static_cast<float>(monitor.right - monitor.left);
		const float height = static_cast<float>(monitor.bottom - monitor.top);
		const float normalizedDpi = NormalizePptDpiScale(dpiScale);
		ControlLayout result;
		float x = 0.0F;
		float y = 0.0F;
		float hiddenX = 0.0F;
		float hiddenY = 0.0F;
		if (control == Control::BottomLeft || control == Control::BottomRight)
		{
			result.scale = NormalizePptRuntimeControlScale(config.bottomPairScale) * normalizedDpi;
			result.backing = {
				static_cast<LONG>((std::max)(1.0F, std::round(165.0F * result.scale))),
				static_cast<LONG>((std::max)(1.0F, std::round(42.5F * result.scale))) };
			const bool left = control == Control::BottomLeft;
			x = left ? config.bottomPairWidth + 5.0F * result.scale
				: width - config.bottomPairWidth - 170.0F * result.scale;
			y = height - config.bottomPairHeight - 47.5F * result.scale;
			hiddenX = x;
			// 底栏在目标位置渐显，不再从屏幕外飞入。
			hiddenY = y;
			result.enabled = presentationVisible && config.showBottomPair;
		}
		else if (control == Control::MiddleLeft || control == Control::MiddleRight)
		{
			result.scale = NormalizePptRuntimeControlScale(config.middlePairScale) * normalizedDpi;
			result.backing = {
				static_cast<LONG>((std::max)(1.0F, std::round(42.5F * result.scale))),
				static_cast<LONG>((std::max)(1.0F, std::round(165.0F * result.scale))) };
			const bool left = control == Control::MiddleLeft;
			x = left ? config.middlePairWidth + 5.0F * result.scale
				: width - config.middlePairWidth - 47.5F * result.scale;
			y = height / 2.0F - config.middlePairHeight - 82.5F * result.scale;
			hiddenX = left ? -47.5F * result.scale : width + 5.0F * result.scale;
			hiddenY = y;
			result.enabled = presentationVisible && config.showMiddlePair;
		}

		auto MakeRect = [&](float left, float top)
			{
				RECT value{
					monitor.left + static_cast<LONG>(std::floor(left)),
					monitor.top + static_cast<LONG>(std::floor(top)), 0, 0 };
				value.right = value.left + result.backing.cx;
				value.bottom = value.top + result.backing.cy;
				return value;
			};
		result.expanded = MakeRect(x, y);
		result.hidden = MakeRect(hiddenX, hiddenY);
		return result;
	}

	[[nodiscard]] inline bool PptRectsOverlap(const RECT& first,
		const RECT& second, LONG gap) noexcept
	{
		return first.left < second.right + gap && first.right + gap > second.left &&
			first.top < second.bottom + gap && first.bottom + gap > second.top;
	}

	[[nodiscard]] inline LayoutConfiguration ClampPptDrag(Control control,
		const RECT& monitor, LayoutConfiguration next,
		float dpiScale = 1.0F) noexcept
	{
		const float width = static_cast<float>(monitor.right - monitor.left);
		const float height = static_cast<float>(monitor.bottom - monitor.top);
		const float normalizedDpi = NormalizePptDpiScale(dpiScale);
		if (control == Control::BottomLeft || control == Control::BottomRight)
		{
			const float scale = NormalizePptRuntimeControlScale(next.bottomPairScale) * normalizedDpi;
			next.bottomPairWidth = std::clamp(next.bottomPairWidth, 0.0F,
				(std::max)(0.0F, width / 2.0F - 170.0F * scale));
			next.bottomPairHeight = std::clamp(next.bottomPairHeight, 0.0F,
				(std::max)(0.0F, height - 52.5F * scale));
		}
		else if (control == Control::MiddleLeft || control == Control::MiddleRight)
		{
			const float scale = NormalizePptRuntimeControlScale(next.middlePairScale) * normalizedDpi;
			const float horizontalLimit = (std::max)(0.0F,
				width / 2.0F - 47.5F * scale);
			const float verticalLimit = (std::max)(0.0F,
				height / 2.0F - 87.5F * scale);
			next.middlePairWidth = std::clamp(next.middlePairWidth,
				0.0F, horizontalLimit);
			next.middlePairHeight = std::clamp(next.middlePairHeight,
				-verticalLimit, verticalLimit);
		}
		return next;
	}

	[[nodiscard]] inline bool PptDragCollides(Control control, const RECT& monitor,
		const LayoutConfiguration& config, float dpiScale = 1.0F) noexcept
	{
		const bool bottom = control == Control::BottomLeft ||
			control == Control::BottomRight;
		const float commonScale = (std::min)(
			NormalizePptRuntimeControlScale(config.bottomPairScale),
			NormalizePptRuntimeControlScale(config.middlePairScale)) *
			NormalizePptDpiScale(dpiScale);
		const LONG gap = static_cast<LONG>(std::lround(10.0F * commonScale));
		constexpr std::array<Control, 4> controls{
			Control::BottomLeft, Control::BottomRight, Control::MiddleLeft,
			Control::MiddleRight };
		for (const auto moved : controls)
		{
			const bool movedInGroup = bottom
				? (moved == Control::BottomLeft || moved == Control::BottomRight)
				: (moved == Control::MiddleLeft || moved == Control::MiddleRight);
			if (!movedInGroup) continue;
			const auto movedLayout = ResolveControlLayout(moved, monitor, config, true,
				dpiScale);
			for (const auto other : controls)
			{
				const bool otherInGroup = bottom
					? (other == Control::BottomLeft || other == Control::BottomRight)
					: (other == Control::MiddleLeft || other == Control::MiddleRight);
				if (otherInGroup) continue;
				const auto otherLayout = ResolveControlLayout(other, monitor, config, true,
					dpiScale);
				if (movedLayout.enabled && otherLayout.enabled &&
					PptRectsOverlap(movedLayout.expanded, otherLayout.expanded, gap))
					return true;
			}
		}
		return false;
	}

	[[nodiscard]] inline RuntimeLayoutConfiguration ResolveRuntimeLayoutConfiguration(
		const RECT& monitor, LayoutConfiguration configuration,
		float dpiScale = 1.0F) noexcept
	{
		const float width = static_cast<float>((std::max)(1L,
			monitor.right - monitor.left));
		const float height = static_cast<float>((std::max)(1L,
			monitor.bottom - monitor.top));
		const float fittedDpi = NormalizePptDpiScale(dpiScale);
		auto Fit = [&](bool enabled, float baseWidth, float baseHeight, float& scale)
			{
				scale = std::clamp(scale, 0.5F, 3.0F);
				if (!enabled) return;
				const float maximum = (std::min)(width / (baseWidth * fittedDpi),
					height / (baseHeight * fittedDpi));
				scale = (std::min)(scale, (std::max)(1.0F / 128.0F, maximum));
			};
		Fit(configuration.showBottomPair, 350.0F, 52.5F,
			configuration.bottomPairScale);
		Fit(configuration.showMiddlePair, 95.0F, 175.0F,
			configuration.middlePairScale);

		if (configuration.showBottomPair)
			configuration = ClampPptDrag(Control::BottomLeft, monitor,
				configuration, fittedDpi);
		auto ResolveLowerPriority = [&](Control control, float& scale,
			float& offsetX, float& offsetY)
		{
			configuration = ClampPptDrag(control, monitor, configuration, fittedDpi);
			if (!PptDragCollides(control, monitor, configuration, fittedDpi)) return;
			offsetX = 0.0F;
			offsetY = 0.0F;
			configuration = ClampPptDrag(control, monitor, configuration, fittedDpi);
			for (int attempt = 0; attempt < 24 &&
				PptDragCollides(control, monitor, configuration, fittedDpi); ++attempt)
			{
				scale = (std::max)(1.0F / 128.0F, scale * 0.75F);
				configuration = ClampPptDrag(control, monitor, configuration, fittedDpi);
			}
		};
		const bool showMiddlePair = configuration.showMiddlePair;
		if (showMiddlePair)
			ResolveLowerPriority(Control::MiddleLeft, configuration.middlePairScale,
				configuration.middlePairWidth, configuration.middlePairHeight);
		return { configuration, fittedDpi };
	}

	[[nodiscard]] inline RECT ResolvePptDamage(SIZE backing,
		const RECT& previousVisual, const RECT& currentVisual,
		bool requireFull) noexcept
	{
		const RECT full{ 0, 0, (std::max)(1L, backing.cx),
			(std::max)(1L, backing.cy) };
		if (requireFull) return full;
		RECT damage{
			(std::min)(previousVisual.left, currentVisual.left),
			(std::min)(previousVisual.top, currentVisual.top),
			(std::max)(previousVisual.right, currentVisual.right),
			(std::max)(previousVisual.bottom, currentVisual.bottom) };
		damage.left = std::clamp(damage.left, full.left, full.right);
		damage.top = std::clamp(damage.top, full.top, full.bottom);
		damage.right = std::clamp(damage.right, full.left, full.right);
		damage.bottom = std::clamp(damage.bottom, full.top, full.bottom);
		if (damage.right <= damage.left || damage.bottom <= damage.top)
			return full;
		return damage;
	}

	[[nodiscard]] inline PptDiagnosticDamageResolution ResolvePptDiagnosticDamage(
		SIZE backing, RECT businessDamage, const RECT& previousDiagnostic,
		bool requireFull, bool debugEnabled, bool active,
		bool finalPending) noexcept
	{
		auto Union = [](RECT& destination, const RECT& source)
			{
				if (source.right <= source.left || source.bottom <= source.top) return;
				if (destination.right <= destination.left || destination.bottom <= destination.top)
					destination = source;
				else
				{
					destination.left = (std::min)(destination.left, source.left);
					destination.top = (std::min)(destination.top, source.top);
					destination.right = (std::max)(destination.right, source.right);
					destination.bottom = (std::max)(destination.bottom, source.bottom);
				}
			};
		const bool drawActive = debugEnabled && active;
		const bool drawFinal = debugEnabled && !active && finalPending;
		if (drawActive || drawFinal) Union(businessDamage, previousDiagnostic);
		return {
			ResolvePptDamage(backing, businessDamage, businessDamage, requireFull),
			drawActive,
			drawFinal,
			drawActive,
		};
	}

	enum class ConfigGroup : std::uint8_t
	{
		BottomPair,
		MiddlePair,
		ExitShow,
		// 只重新发布快照，供翻页控件读取闲置淡化时长。
		IdleFade,
		All,
	};

	struct BusinessCallbacks
	{
		std::function<void(const Business::PptSessionToken&, std::uint64_t)> previousPage;
		std::function<void(const Business::PptSessionToken&, std::uint64_t)> nextPage;
		std::function<void()> viewShow;
		std::function<void(std::string)> persistSettings;
		std::function<void(std::uint64_t, std::uint64_t, int, int)> pagePresented;
		std::function<void(PptRecovery::State)> retryCanvas;
		std::function<void(bool, std::uint64_t, const Business::PptSessionToken&, std::uint64_t)> repeatPage;
		std::function<void(std::uint64_t)> endContinuousPress;
	};

	// 初始化只注册渲染客户端；窗口本身仍由 Window Service 创建和销毁。
	bool Initialize(BusinessCallbacks callbacks);
	void Shutdown() noexcept;

	[[nodiscard]] WNDPROC WindowProc() noexcept;
	void PublishPresentationVisible(bool visible) noexcept;
	void PublishSession(std::uint64_t session, bool active, HWND showWindow) noexcept;
	void PublishPageState(int currentPage, int totalPage,
		std::uint64_t targetRevision = 0,
		PageStateMode mode = PageStateMode::InkReady, bool continuousNavigation = false,
		bool endScreen = false) noexcept;
	void PublishNavigationWaiting(std::uint64_t session, std::uint64_t epoch, bool next) noexcept;
	void CompleteNavigationWaiting(std::uint64_t session, std::uint64_t epoch) noexcept;
	void ClearNavigationWaiting(std::uint64_t session = 0) noexcept;
	void PublishCanvasRecovery(PptRecovery::State recovery) noexcept;
	void ResetPositions() noexcept;
	void NotifyConfigurationChanged(ConfigGroup group) noexcept;
	void SetDebugEnabled(bool enabled) noexcept;
}
