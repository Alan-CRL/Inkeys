module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

export module Inkeys.UI.Wheel.Picker;

// 数字滚轮选择器：纯逻辑 + 布局，不含 D2D/DWrite 依赖。
// 宿主只要拿到 Slots() 的槽描述就能画：值、DIP 偏移、字号、字重、透明度。
// 与主栏同一套手感常数，来历见 Bar.BottomDock.h:21-26 与 :1809 AdvanceBarBottomDockSpring。
export namespace Inkeys::UI::Wheel
{
	// ---- 尺寸（DIP） ----
	inline constexpr double ItemHeightDip = 50.0;          // 一格
	inline constexpr int VisibleRows = 3;                  // 三行可见
	inline constexpr double ViewportHeightDip = ItemHeightDip * VisibleRows; // 150
	inline constexpr double EdgeFadeDip = 13.0;            // 上下两端渐隐高度
	inline constexpr double CenterFontSizeDip = 44.0;
	inline constexpr int CenterFontWeight = 600;
	inline constexpr double AdjacentFontSizeDip = 36.0;
	inline constexpr int AdjacentFontWeight = 500;
	inline constexpr double AdjacentOpacity = 0.42;
	inline constexpr double CenterLetterSpacingDip = -1.0;
	// 槽数固定 5：三行可见 + 上下各一格预备，滑动时不出现空洞，也不逐值建元素。
	inline constexpr int SlotsPerColumn = 5;

	// ---- 交互 ----
	// 松手不是"投射一个落点再弹过去"，而是带着速度滑：速度指数衰减，
	// 滑行距离天然是 v/k，甩得狠就滑得远、轻轻推就一格。原来固定投射 0.10 s
	// 再立刻吸附，手感是"一松手就停"，甩开也只看得出 5 格。
	inline constexpr double FlingFrictionPerSecond = 3.4;   // 速度衰减率（1/s）
	inline constexpr double FlingStopItemsPerSecond = 0.7;  // 低于这个速度交给弹簧吸附
	inline constexpr double FlingMaxItems = 90.0;           // 单次滑行上限（格）
	inline constexpr double TypingWindowSeconds = 1.5;     // 数字直输窗口
	inline constexpr double WheelNotchItems = 1.0;         // 滚轮一格
	inline constexpr double WheelPageItems = 10.0;         // Ctrl / PageUp 十格

	// ---- 弹簧：与 BarBottomDock 完全同常数 ----
	inline constexpr double SpringOmega = 18.0;
	inline constexpr double SpringDampingRatio = 0.72;
	inline constexpr double SpringMaxDtSeconds = 0.032;
	inline constexpr double SpringStepSeconds = 1.0 / 120.0;
	// 落位判据从 DIP 换成"格"：1 格 = 50 DIP，故 0.15 DIP -> 0.003 格、4 DIP/s -> 0.08 格/s。
	inline constexpr double SettleDistanceItems = 0.15 / ItemHeightDip;
	inline constexpr double SettleVelocityItemsPerSecond = 4.0 / ItemHeightDip;

	struct SpringState
	{
		double position = 0.0;              // 单位：格
		double velocity = 0.0;              // 单位：格/秒
	};

	struct SpringResult
	{
		double position = 0.0;
		double velocity = 0.0;
		bool active = false;
	};

	// 半隐式欧拉 + 1/120 定步；公式与 AdvanceBarBottomDockSpring 一致，
	// 只把 ±24 DIP 的可视限位换成列的目标夹取（见 Column::EndDrag）。
	[[nodiscard]] inline SpringResult AdvanceSpring(SpringState& state,
		double targetItems, double dtSeconds, bool animationsEnabled) noexcept
	{
		if (!std::isfinite(targetItems)) targetItems = 0.0;
		if (!std::isfinite(state.position)) state.position = targetItems;
		if (!std::isfinite(state.velocity)) state.velocity = 0.0;
		if (!animationsEnabled)
		{
			state.position = targetItems;
			state.velocity = 0.0;
			return { state.position, state.velocity, false };
		}

		double remaining = std::clamp(std::isfinite(dtSeconds) ? dtSeconds : 0.0,
			0.0, SpringMaxDtSeconds);
		while (remaining > 0.0)
		{
			const double step = (std::min)(remaining, SpringStepSeconds);
			const double acceleration = SpringOmega * SpringOmega * (targetItems - state.position)
				- 2.0 * SpringDampingRatio * SpringOmega * state.velocity;
			state.velocity += acceleration * step;
			state.position += state.velocity * step;
			remaining -= step;
		}

		const bool settled = std::abs(state.position - targetItems) <= SettleDistanceItems
			&& std::abs(state.velocity) <= SettleVelocityItemsPerSecond;
		if (settled)
		{
			state.position = targetItems;
			state.velocity = 0.0;
		}
		return { state.position, state.velocity, !settled };
	}

	[[nodiscard]] inline double PositionToDip(double positionItems) noexcept
	{
		return positionItems * ItemHeightDip;
	}

	// 视觉环绕：位置可以跑出 [0,max]，取模回落；目标永远夹在 [0,max]，列间不自动进位。
	[[nodiscard]] inline int WrapValue(long long index, int span) noexcept
	{
		if (span <= 0) return 0;
		long long m = index % span;
		if (m < 0) m += span;
		return static_cast<int>(m);
	}

	struct SlotView
	{
		int value = 0;             // 该槽应显示的数字（已环绕）
		double offsetDip = 0.0;    // 相对视口中心的竖直偏移
		double fontSizeDip = AdjacentFontSizeDip;
		int fontWeight = AdjacentFontWeight;
		double opacity = 0.0;      // 0 = 视口外或两端渐隐到底
		bool center = false;       // 正中一行：可加 letter-spacing 并作为"当前值"
	};

	struct AdvanceResult
	{
		bool changed = false;              // 有任何槽需要重画
		bool active = false;               // 还需要下一帧（静态时必须是 false）
		std::optional<int> committed;       // 本次落位提交的值；宿主据此发 onChanged
	};

	class Column
	{
	public:
		void Initialization(int maxValueT, int valueT = 0) noexcept
		{
			maxValue_ = (std::max)(0, maxValueT);
			value_ = target_ = std::clamp(valueT, 0, maxValue_);
			springTarget_ = static_cast<double>(target_);
			spring_ = { springTarget_, 0.0 };
			dragging_ = false;
			gliding_ = false;
			glideTravel_ = 0.0;
			typedDigits_ = 0;
			typedDeadline_ = 0.0;
		}

		void SetMaxValue(int maxValueT) noexcept
		{
			maxValue_ = (std::max)(0, maxValueT);
			value_ = std::clamp(value_, 0, maxValue_);
			target_ = std::clamp(target_, 0, maxValue_);
			springTarget_ = std::clamp(springTarget_, 0.0, static_cast<double>(maxValue_));
			spring_.position = std::clamp(spring_.position,
				-static_cast<double>(maxValue_), static_cast<double>(maxValue_));
		}

		[[nodiscard]] int Value() const noexcept { return value_; }
		[[nodiscard]] int Target() const noexcept { return target_; }
		[[nodiscard]] int MaxValue() const noexcept { return maxValue_; }
		[[nodiscard]] double PositionItems() const noexcept { return spring_.position; }
		[[nodiscard]] bool Dragging() const noexcept { return dragging_; }

		[[nodiscard]] bool IsSettled() const noexcept
		{
			return !gliding_
				&& std::abs(spring_.position - springTarget_) <= SettleDistanceItems
				&& std::abs(spring_.velocity) <= SettleVelocityItemsPerSecond;
		}

		// 外部赋值（点预设、重置、读秒）：animate=false 时直接落位，首帧不弹。
		[[nodiscard]] bool SetValue(int valueT, bool animate = false) noexcept
		{
			const int clamped = std::clamp(valueT, 0, maxValue_);
			const bool changed = clamped != value_ || clamped != target_;
			gliding_ = false;
			value_ = target_ = clamped;
			// 数字首尾相接，所以"从 59 到 00"既可以退一格也可以进 59 格。
			// 取同余里离当前位置最近的那个当落点：跨度再大也只滚几格，
			// 靠 Slots() 的取模把 60 显示成 00。
			const double span = static_cast<double>(maxValue_ + 1);
			const double turns =
				std::round((spring_.position - static_cast<double>(clamped)) / span);
			springTarget_ = static_cast<double>(clamped) + turns * span;
			if (!animate)
			{
				spring_ = { springTarget_, 0.0 };
			}
			return changed;
		}

		// 点击上下半格 / 滚轮 / 方向键：一次一格，可连发。
		[[nodiscard]] bool Step(int deltaItems, bool animate = true) noexcept
		{
			if (deltaItems == 0) return false;
			gliding_ = false;
			// 连发时以目标为基准：否则第二格还在弹簧中途，spring_.position 几乎没动，
			// 连续滚三格只会走一格（滚轮吞步）。
			const double base = animate && !dragging_ && IsSettled() ? spring_.position
				: springTarget_;
			const int span = maxValue_ + 1;   // 0…maxValue 首尾相接，滚到头再冒出来
			springTarget_ = base + static_cast<double>(deltaItems);
			target_ = WrapValue(static_cast<long long>(std::lround(springTarget_)), span);
			if (!animate)
			{
				spring_ = { springTarget_, 0.0 };
				value_ = target_;
			}
			return true;
		}

		void BeginDrag(double pointerYDip, double nowSeconds) noexcept
		{
			dragging_ = true;
			gliding_ = false;
			glideTravel_ = 0.0;
			dragStartPointerDip_ = pointerYDip;
			dragStartPosition_ = spring_.position;
			lastPointerDip_ = pointerYDip;
			lastSampleSeconds_ = nowSeconds;
			spring_.velocity = 0.0;
		}

		// 1:1 跟手：控件位移 = 指针位移，不缩放、不加惯性（惯性只在松手投射里体现）。
		[[nodiscard]] bool DragTo(double pointerYDip, double nowSeconds) noexcept
		{
			if (!dragging_) return false;
			// 指针上移（y 减小）数值变大：内容是跟手的，不是反向滚动。
			const double next = dragStartPosition_
				- (pointerYDip - dragStartPointerDip_) / ItemHeightDip;
			// 采样速度：一格/秒为单位，低于 16 ms 的采样直接丢弃，避免抖动放大。
			const double dtSample = nowSeconds - lastSampleSeconds_;
			if (dtSample >= 0.016)
			{
				// 与 position 同轴：指针上移产生正速度。
				const double instant =
					(lastPointerDip_ - pointerYDip) / ItemHeightDip / dtSample;
				// 一阶低通，0.35 权重；松手投射只用这个速度，不做二阶外推。
				spring_.velocity += (instant - spring_.velocity) * 0.35;
				lastPointerDip_ = pointerYDip;
				lastSampleSeconds_ = nowSeconds;
			}
			if (next == spring_.position) return false;
			spring_.position = next;
			return true;
		}

		// 松手：速度留着，滑行交给 Advance。落点由速度自己决定（v/k 格），
		// 所以"指针最后停在哪"不影响滑多远——手指甩出去再抬起来，也一样继续滑。
		[[nodiscard]] bool EndDrag(bool animate = true) noexcept
		{
			if (!dragging_) return false;
			dragging_ = false;
			glideTravel_ = 0.0;
			gliding_ = animate && std::abs(spring_.velocity) > FlingStopItemsPerSecond;
			if (gliding_)
			{
				// 滑行期间目标不会被弹簧拉走，位置由速度积分（见 Advance）。
				springTarget_ = spring_.position;
			}
			else
			{
				springTarget_ = std::round(spring_.position);
				spring_.velocity = 0.0;
			}
			if (!animate)
			{
				gliding_ = false;
				spring_ = { springTarget_, 0.0 };
			}
			const int nextTarget = WrapValue(static_cast<long long>(std::lround(springTarget_)),
				maxValue_ + 1);
			const bool changed = nextTarget != target_;
			target_ = nextTarget;
			if (!animate) value_ = target_;
			return changed;
		}

		void CancelDrag() noexcept
		{
			if (!dragging_) return;
			dragging_ = false;
			gliding_ = false;
			springTarget_ = std::round(spring_.position);
			target_ = WrapValue(static_cast<long long>(springTarget_), maxValue_ + 1);
		}

		// 每帧调用。静态时返回 active=false，宿主不得为此排帧。
		[[nodiscard]] AdvanceResult Advance(double dtSeconds, bool animationsEnabled) noexcept
		{
			AdvanceResult result;
			if (dragging_)
			{
				// 拖拽期间位置由指针驱动，但速度要留给松手投射用。
				result.active = true;
				return result;
			}

			const double before = spring_.position;
			if (gliding_ && animationsEnabled)
			{
				// 指数衰减滑行：v(t) = v0·e^(-k·t)。位置直接积分，
				// 位移总量 v0/k 由松手速度决定，跟指针最后停在哪无关。
				const double dt = std::clamp(std::isfinite(dtSeconds) ? dtSeconds : 0.0,
					0.0, SpringMaxDtSeconds);
				const double v0 = spring_.velocity;
				const double decay = std::exp(-FlingFrictionPerSecond * dt);
				const double step = v0 * (1.0 - decay) / FlingFrictionPerSecond;
				spring_.position += step;
				glideTravel_ = std::abs(step);
				spring_.velocity = v0 * decay;
				if (std::abs(spring_.velocity) <= FlingStopItemsPerSecond)
				{
					// 滑完了才定落点：落到最近的整数，剩下的交给弹簧收口。
					gliding_ = false;
					springTarget_ = std::round(spring_.position);
				}
				else
				{
					springTarget_ = spring_.position;
				}
				const int nextTarget = WrapValue(static_cast<long long>(std::lround(springTarget_)),
					maxValue_ + 1);
				if (nextTarget != target_)
				{
					target_ = nextTarget;
					result.committed = target_;
				}
				result.changed = spring_.position != before || result.committed.has_value();
				result.active = true;   // 滑完那一帧还得再跑一次弹簧
				return result;
			}
			gliding_ = false;   // 动画被关掉时直接收敛，别卡在滑行态
			const auto spring = AdvanceSpring(spring_, springTarget_,
				dtSeconds, animationsEnabled);
			result.changed = spring.position != before;
			result.active = spring.active;
			if (!spring.active && value_ != target_)
			{
				value_ = target_;
				result.committed = value_;
				result.changed = true;
			}
			return result;
		}

		// 渲染用的 5 个槽。位置连续，槽值环绕。
		[[nodiscard]] std::array<SlotView, SlotsPerColumn> Slots() const noexcept
		{
			std::array<SlotView, SlotsPerColumn> slots{};
			const double base = std::floor(spring_.position);
			const int span = maxValue_ + 1;
			for (int i = 0; i < SlotsPerColumn; ++i)
			{
				const int k = i - 2; // -2..+2，围绕 floor(position)
				const long long index = static_cast<long long>(base) + k;
				const double offsetDip = (static_cast<double>(index) - spring_.position)
					* ItemHeightDip;
				// d：离中心的格数（0 = 正中，1 = 相邻，2 = 视口外）。
				const double d = std::abs(offsetDip) / ItemHeightDip;
				const double ease = std::clamp(d, 0.0, 1.0);
				const double smooth = ease * ease * (3.0 - 2.0 * ease); // smoothstep
				SlotView& slot = slots[static_cast<std::size_t>(i)];
				slot.value = WrapValue(index, span);
				slot.offsetDip = offsetDip;
				slot.fontSizeDip = CenterFontSizeDip
					+ (AdjacentFontSizeDip - CenterFontSizeDip) * smooth;
				slot.fontWeight = d < 0.5 ? CenterFontWeight : AdjacentFontWeight;
				slot.center = d < 0.5;
				// 基础透明度 1 -> AdjacentOpacity 按 d 线性衰减，再乘边缘淡出（半视口之外一格内归零）。
				const double baseOpacity = 1.0 + (AdjacentOpacity - 1.0) * std::clamp(d, 0.0, 1.0);
				const double halfRows = (VisibleRows - 1) / 2.0; // 1.0
				const double edge = std::clamp(halfRows + 1.0 - d, 0.0, 1.0);
				slot.opacity = baseOpacity * edge;
			}
			return slots;
		}

		// 命中分区：-1 上半 = 减一格，+1 下半 = 加一格，0 = 中心行（用于点开直输）。
		[[nodiscard]] int HitZone(double pointerYDip) const noexcept
		{
			const double local = pointerYDip - ViewportHeightDip / 2.0;
			if (local < -ItemHeightDip / 6.0) return -1;
			if (local > ItemHeightDip / 6.0) return 1;
			return 0;
		}

		// 数字直输：窗口内累积两位，越界按位截断。
		[[nodiscard]] bool TypeDigit(int digit, double nowSeconds) noexcept
		{
			if (digit < 0 || digit > 9) return false;
			if (nowSeconds > typedDeadline_) typedDigits_ = 0;
			typedDigits_ = typedDigits_ * 10 + digit;
			typedDeadline_ = nowSeconds + TypingWindowSeconds;
			if (typedDigits_ > maxValue_ || typedDigits_ > 99)
			{
				// 两位都越界时只看个位，模拟"重新输入"。
				typedDigits_ = digit;
				if (typedDigits_ > maxValue_) typedDigits_ = std::min(digit, maxValue_);
			}
			return SetValue(typedDigits_, false);
		}

	private:
		int maxValue_ = 0;
		int value_ = 0;   // 已提交（对外可见）的值
		int target_ = 0;  // 意图值（始终在 0…max 内）
		double springTarget_ = 0.0;  // 弹簧目标（连续，可以跑到 0…max 之外，显示时取模）
		SpringState spring_{};
		bool dragging_ = false;
		bool gliding_ = false;      // 松手后正在惯性滑行
		double glideTravel_ = 0.0;  // 本次滑行已经走了多远（格），用来兜住上限
		double dragStartPointerDip_ = 0.0;
		double dragStartPosition_ = 0.0;
		double lastPointerDip_ = 0.0;
		double lastSampleSeconds_ = 0.0;
		int typedDigits_ = 0;
		double typedDeadline_ = 0.0;
	};

	// 三列组合成一个总秒数，并把总秒数拆回三列（供预设/重置使用）。
	[[nodiscard]] inline int ComposeSeconds(int hours, int minutes, int seconds) noexcept
	{
		hours = std::clamp(hours, 0, 99);
		minutes = std::clamp(minutes, 0, 59);
		seconds = std::clamp(seconds, 0, 59);
		return hours * 3600 + minutes * 60 + seconds;
	}

	inline void DecomposeSeconds(int totalSeconds, int& hours, int& minutes, int& seconds) noexcept
	{
		totalSeconds = std::clamp(totalSeconds, 0, 99 * 3600 + 59 * 60 + 59);
		hours = totalSeconds / 3600;
		minutes = (totalSeconds / 60) % 60;
		seconds = totalSeconds % 60;
	}
}
