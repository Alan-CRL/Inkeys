module;

#include <cstdint>
#include <optional>

// 主栏自动收起策略及交互候选状态。
export module Inkeys.UI.Bar.AutoCollapse;

export import Inkeys.UI.Bar.BottomDock;

export namespace Inkeys::UI::Bar
{
	// 多步构造的提示仍需主栏，绘制自动收起在会话期间暂停；橡皮策略保持独立。
	[[nodiscard]] constexpr bool ShouldPauseDrawingAutoCollapse(bool constructionActive, bool erasing) noexcept
	{
		return constructionActive && !erasing;
	}

	// 只按真实竖向模式判断，居中底栏和自由底栏共享 BottomDocked；样式不参与策略。
	[[nodiscard]] constexpr bool ShouldAutoCollapse(int policy, BarBottomDockMode mode) noexcept
	{
		return policy == 2 || (policy == 1 && mode == BarBottomDockMode::Floating);
	}

	class DragCollapseGate
	{
	public:
		[[nodiscard]] bool Take(int policy, BarBottomDockMode mode, bool dragged) noexcept
		{
			if (triggered_ || !dragged || !ShouldAutoCollapse(policy, mode)) return false;
			triggered_ = true;
			return true;
		}
	private:
		bool triggered_ = false;
	};

	// 截止点和场景版本由交互 owner 持有；任何新输入/策略变化都取消旧候选。
	class OutsideCollapsePending
	{
	public:
		void Arm(std::uint64_t tick, std::uint64_t context) noexcept
		{
			deadline_ = tick + 100;
			context_ = context;
			pending_ = true;
		}
		void Cancel() noexcept { pending_ = false; }
		[[nodiscard]] bool Take(std::uint64_t now,
			std::uint64_t currentContext, bool enabled) noexcept
		{
			if (!pending_) return false;
			if (!enabled || context_ != currentContext) { Cancel(); return false; }
			if (now < deadline_) return false;
			Cancel();
			return true;
		}
	private:
		std::uint64_t deadline_ = 0, context_ = 0;
		bool pending_ = false;
	};

	inline constexpr std::uint64_t BarStowLeaveMs = 3000;      // 悬停展开后，鼠标连续离开多久收起
	inline constexpr std::uint64_t BarStowStrokeMs = 60000;    // 展开后多久内落笔会收起
	inline constexpr std::uint64_t BarStowConfirmMs = 500;     // 悬停展开后多久内的按下视为确认展开（略长于展开动画）

	// 主栏自动展开与收起的判据，只由交互 worker 读写；每个主栏实例各持一份。
	class BarStowAutomation
	{
	public:
		// 场景切换、折叠等也会改写收纳状态；那不是用户的操作，旧记录全部作废。
		void Sync(bool stowed) noexcept
		{
			if (stowed_ != stowed) Restart(stowed);
		}
		void Toggled(bool stowed, bool byHover, std::uint64_t now) noexcept
		{
			Restart(stowed);
			if (stowed) return;
			expandedAt_ = now;
			hoverExpanded_ = byHover;
		}
		// 主栏不再可收起（折叠、脱离底栏、关闭功能）时调用。
		void Forget() noexcept { Restart(stowed_); }

		// 收起后鼠标须先在半圆外出现过，再以不同的屏幕位置进入，才算“移入”。
		// 点击收起时凸起会从光标下滑走，触摸落笔收起时凸起会扫过停放的光标，两者都不是移入。
		[[nodiscard]] bool WaitingForOutside() const noexcept { return stowed_ && !outside_; }
		[[nodiscard]] bool PointerEnters(long x, long y, bool inside) noexcept
		{
			if (!stowed_) return false;
			if (!inside) { outside_ = Point{ x, y }; return false; }
			return outside_ && (outside_->x != x || outside_->y != y);
		}

		// 移向半圆准备点击时悬停已先展开；紧接着的按下是确认展开，不能再收回去，并按点击展开处理。
		[[nodiscard]] bool ConfirmByPress(std::uint64_t now) noexcept
		{
			if (!hoverExpanded_ || now - *expandedAt_ > BarStowConfirmMs) return false;
			hoverExpanded_ = false;
			return true;
		}

		[[nodiscard]] bool HoverExpanded() const noexcept { return hoverExpanded_; }
		// inside 包含按住、拖动与触摸操作；返回仍需等待的截止点，到期返回 now。没有等待时返回空。
		[[nodiscard]] std::optional<std::uint64_t> LeaveDeadline(std::uint64_t now, bool enabled, bool inside) noexcept
		{
			if (!hoverExpanded_ || !enabled || inside) { leftAt_.reset(); return {}; }
			if (!leftAt_) leftAt_ = now;
			return *leftAt_ + BarStowLeaveMs;
		}
		// 按落笔被受理的时刻判断，与 worker 何时处理无关；早于本次展开的笔迹不算。
		[[nodiscard]] bool StowsOnStroke(std::uint64_t strokeAt) const noexcept
		{
			return !stowed_ && expandedAt_ && strokeAt >= *expandedAt_ && strokeAt - *expandedAt_ <= BarStowStrokeMs;
		}
	private:
		struct Point { long x = 0, y = 0; };
		void Restart(bool stowed) noexcept
		{
			stowed_ = stowed; hoverExpanded_ = false;
			expandedAt_.reset(); leftAt_.reset(); outside_.reset();
		}
		bool stowed_ = false, hoverExpanded_ = false;
		std::optional<std::uint64_t> expandedAt_, leftAt_;
		std::optional<Point> outside_;
	};
}
