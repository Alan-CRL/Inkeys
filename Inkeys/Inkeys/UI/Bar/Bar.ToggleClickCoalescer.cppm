module;

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <atomic>
#include "../../Drawing/Draw3/Draw3.Bridge.h"

export module Inkeys.UI.Bar.ToggleClickCoalescer;

export namespace Inkeys::UI::Bar
{
	enum class BarToggleChannel : std::size_t
	{
		Main,
		DrawAttribute,
		GeometryAttribute,
		More,
		ThicknessAdjust,
		PenTypeMenu,
		EraserAttribute,
		EraserSensitivity,
		RecallAttribute,
		Count,
	};

	struct BarDrawButtonToggleDecision
	{
		bool openDrawAttribute = false;
	};

	inline BarDrawButtonToggleDecision ResolveBarDrawButtonToggleDecision(
		bool drawAttributeOpen) noexcept
	{
		// 属性面板只负责显隐，不能改写最后选择的笔型。
		return { !drawAttributeOpen };
	}

	enum class BarClearClickAction : unsigned char
	{
		None,
		PublishClear,
		EnterSelection
	};

	inline BarClearClickAction ResolveBarClearClickAction(
		bool selectionMode, bool currentPageHasContent,
		bool doubleClickContinuation,
		bool clearAttemptedForDoubleClick,
		bool acceptedClearForDoubleClick) noexcept
	{
		if (doubleClickContinuation && clearAttemptedForDoubleClick)
			return acceptedClearForDoubleClick
				? BarClearClickAction::EnterSelection
				: BarClearClickAction::PublishClear;
		if (currentPageHasContent) return BarClearClickAction::PublishClear;
		return selectionMode
			? BarClearClickAction::None
			: BarClearClickAction::EnterSelection;
	}

	enum class BarEraserClearReturnMode : unsigned char
	{
		Drawing,
		Shape,
		Eraser,
		Selection,
	};

	inline BarEraserClearReturnMode ResolveEraserClearReturnMode(
		Inkeys::Drawing::Draw3::Bridge::CompletedStrokeKind kind,
		bool returnToSelection = false) noexcept
	{
		using Kind = Inkeys::Drawing::Draw3::Bridge::CompletedStrokeKind;
		if (returnToSelection) return BarEraserClearReturnMode::Selection;
		if (kind == Kind::Shape) return BarEraserClearReturnMode::Shape;
		if (kind == Kind::Eraser) return BarEraserClearReturnMode::Eraser;
		return BarEraserClearReturnMode::Drawing;
	}

	// 双击保护的合并窗口：面板开关与白板进入/退出共用。
	inline constexpr auto BarToggleMergeWindow = std::chrono::milliseconds(300);

	class BarToggleClickCoalescer
	{
	public:
		using Clock = std::chrono::steady_clock;
		using Duration = Clock::duration;

		explicit BarToggleClickCoalescer(
			Duration mergeWindow = BarToggleMergeWindow) noexcept
			: mergeWindow_(mergeWindow)
		{
		}

		bool TryBegin(
			BarToggleChannel channel,
			Clock::time_point now = Clock::now()) noexcept
		{
			const auto index = static_cast<std::size_t>(channel);
			if (index >= entries_.size()) return false;

			auto& entry = entries_[index];
			if (entry.active && now >= entry.lastToggle
				&& now - entry.lastToggle < mergeWindow_)
			{
				return false;
			}

			entry.lastToggle = now;
			entry.active = true;
			return true;
		}

		[[nodiscard]] bool CanBegin(BarToggleChannel channel, Clock::time_point now = Clock::now()) const noexcept
		{
			const auto index = static_cast<std::size_t>(channel);
			if (index >= entries_.size()) return false;
			const auto& entry = entries_[index];
			return !entry.active || now < entry.lastToggle || now - entry.lastToggle >= mergeWindow_;
		}

	private:
		struct Entry
		{
			Clock::time_point lastToggle{};
			bool active = false;
		};

		Duration mergeWindow_;
		std::array<Entry, static_cast<std::size_t>(BarToggleChannel::Count)>
			entries_{};
	};

	// 白板进入/退出的跨实例防连击：桌面栏与白板栏是两个实例，双击的第二击可能落在另一个实例的白板按钮上，
	// 每实例一份的合并器管不到，因此用进程级的一份。窗口内再次触发一律忽略。
	class BarWhiteboardRequestGuard
	{
	public:
		using Clock = std::chrono::steady_clock;
		// 记录一次进入/退出请求、发出它的实例与按下位置（屏幕像素）；窗口内的再次请求一律拒绝。
		bool TryBegin(bool whiteboardInstance, long x, long y, Clock::duration window, Clock::time_point now = Clock::now()) noexcept
		{
			const Lock lock(busy_);
			// 早于已记录时刻的采样（另一实例先完成记录）同样视为窗口内，不得回写旧时间。
			if (armed_ && (now < last_ || now - last_ < window)) return false;
			last_ = now; whiteboardSource_ = whiteboardInstance; x_ = x; y_ = y; armed_ = true;
			return true;
		}
		// 双击的第二击可能落到对面主栏（退出后桌面栏、进入后白板栏）同位置的其它按钮上：
		// 另一实例刚发出白板请求时，窗口内、落在第一击附近（双击容差内）的按下吞掉，不产生任何按钮语义；远处的正常点击不受影响。
		bool SuppressesOtherInstance(bool whiteboardInstance, long x, long y, long toleranceX, long toleranceY,
			Clock::duration window, Clock::time_point now = Clock::now()) noexcept
		{
			const Lock lock(busy_);
			return armed_ && whiteboardSource_ != whiteboardInstance && now >= last_ && now - last_ < window
				&& (x >= x_ ? x - x_ : x_ - x) <= toleranceX && (y >= y_ ? y - y_ : y_ - y) <= toleranceY;
		}
	private:
		// 记录的各字段必须成组读写；调用极少，用轻量自旋锁（模块接口里不放 std::mutex）。
		struct Lock
		{
			std::atomic_flag& flag;
			explicit Lock(std::atomic_flag& value) noexcept : flag(value) { while (flag.test_and_set(std::memory_order_acquire)) {} }
			~Lock() { flag.clear(std::memory_order_release); }
		};
		std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
		Clock::time_point last_{};
		long x_ = 0, y_ = 0;
		bool whiteboardSource_ = false, armed_ = false;
	};
	inline BarWhiteboardRequestGuard& WhiteboardRequestGuard() noexcept
	{
		static BarWhiteboardRequestGuard guard;
		return guard;
	}
	// 白板双击保护窗口：合并窗口与系统双击间隔取较大者（双击第二击最迟在双击间隔内到达）。
	inline std::chrono::steady_clock::duration WhiteboardDoubleClickWindow(unsigned systemDoubleClickMs) noexcept
	{
		return (std::max)(std::chrono::duration_cast<std::chrono::steady_clock::duration>(BarToggleMergeWindow),
			std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(systemDoubleClickMs)));
	}
}
