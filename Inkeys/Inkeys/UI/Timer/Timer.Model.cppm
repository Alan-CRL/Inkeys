module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

export module Inkeys.UI.Timer.Model;

// 计时器状态机：只管"多少秒、什么状态、什么时候收起"，不碰绘制、不碰窗口。
// 时间基准由宿主传入（steady_clock 秒），模块内不做任何时钟调用，便于无窗口测试。
export namespace Inkeys::UI::Timer
{
	enum class SegmentKind : std::uint8_t
	{
		Countdown, // 倒计时
		Stopwatch, // 正计时
		Clock,     // 时间（当日时分秒）
		Count,
	};

	enum class RunState : std::uint8_t
	{
		Setup,     // 设置态：滚轮可用
		Running,
		Paused,
		Ringing,   // 倒计时归零响铃
		Finished,  // 正计时被停或时钟态
		Count,
	};

	enum class CollapseState : std::uint8_t
	{
		Expanded,   // 面板
		Collapsing, // 正在收
		Collapsed,  // 三块数字卡
		Expanding,
		Count,
	};

	// 与易教学同一组预设文案；默认 5 分钟是刻意偏离（课堂最常用，且能让 chip 展示选中态）。
	inline constexpr std::array<int, 5> PresetMinutes{ 3, 5, 15, 30, 60 };
	inline constexpr int DefaultPresetIndex = 1;

	inline constexpr int MaxHours = 99;
	inline constexpr int MaxSeconds = MaxHours * 3600 + 59 * 60 + 59;

	// 静置多久自动收起。易教学的实测值没拿到（窗口状态在重开 App 后复位），
	// 6 s 是按"老师写板书时不希望面板一直挡着、抬笔就能点开"定的，待现场标定。
	inline constexpr double IdleCollapseDelaySeconds = 6.0;
	// 响铃无人处理时的自动降级，避免课堂里无限响。
	inline constexpr double RingDegradeSeconds = 90.0;
	// 收起/展开的形态切换时长（弹簧落位约 350 ms，这里给的是内容淡出窗口）。
	inline constexpr double CollapseContentFadeSeconds = 0.090;

	// 每帧结果：宿主据此决定要不要重画、要不要排下一帧。
	struct TickResult
	{
		bool changed = false;      // 显示内容变了（秒数、状态、收起进度）
		bool active = false;       // 还需要下一帧
		bool ringStarted = false;  // 刚归零，需要响铃
		bool ringDegraded = false; // 响铃超时自动停
		bool collapsed = false;    // 收起动作刚刚完成
		bool expanded = false;     // 展开动作刚刚完成
	};

	[[nodiscard]] constexpr int ClampTotalSeconds(int seconds) noexcept
	{
		return std::clamp(seconds, 0, MaxSeconds);
	}

	// HH:MM:SS，固定 8 字符，供 DWrite 直接排版（不做逐帧字符串拼接以外的事）。
	inline void FormatSeconds(int seconds, wchar_t (&out)[9]) noexcept
	{
		seconds = ClampTotalSeconds(seconds);
		const int hours = seconds / 3600;
		const int minutes = (seconds / 60) % 60;
		const int rest = seconds % 60;
		out[0] = static_cast<wchar_t>(L'0' + hours / 10);
		out[1] = static_cast<wchar_t>(L'0' + hours % 10);
		out[2] = L':';
		out[3] = static_cast<wchar_t>(L'0' + minutes / 10);
		out[4] = static_cast<wchar_t>(L'0' + minutes % 10);
		out[5] = L':';
		out[6] = static_cast<wchar_t>(L'0' + rest / 10);
		out[7] = static_cast<wchar_t>(L'0' + rest % 10);
		out[8] = L'\0';
	}

	class Model
	{
	public:
		void Initialization() noexcept
		{
			segment_ = SegmentKind::Countdown;
			state_ = RunState::Setup;
			collapse_ = CollapseState::Expanded;
			presetIndex_ = DefaultPresetIndex;
			totalSeconds_ = PresetMinutes[DefaultPresetIndex] * 60;
			elapsedAnchorSeconds_ = 0.0;
			elapsedBeforeAnchorSeconds_ = 0.0;
			clockSeconds_ = 0;
			lastActivitySeconds_ = 0.0;
			ringStartedSeconds_ = 0.0;
			ringPending_ = false;
			collapseProgress_ = 0.0;
		}

		// ---- 读取 ----
		[[nodiscard]] SegmentKind Segment() const noexcept { return segment_; }
		[[nodiscard]] RunState State() const noexcept { return state_; }
		[[nodiscard]] CollapseState Collapse() const noexcept { return collapse_; }
		[[nodiscard]] int PresetIndex() const noexcept { return presetIndex_; }
		[[nodiscard]] int TotalSeconds() const noexcept { return totalSeconds_; }
		[[nodiscard]] double CollapseProgress() const noexcept { return collapseProgress_; }

		[[nodiscard]] bool IsRunning() const noexcept
		{
			return state_ == RunState::Running;
		}

		// 现在按"重置"有没有意义。设定态（还没开始计时）重置回到的就是眼前这个值，
		// 等于原地踏步——按钮该画成不可点。这条判断放模型里，别让每个宿主自己推。
		[[nodiscard]] bool CanReset() const noexcept
		{
			return state_ != RunState::Setup;
		}

		// 当前应显示的总秒数（倒计时=剩余，正计时=已过，时钟=当日秒）。
		[[nodiscard]] int DisplaySeconds() const noexcept
		{
			switch (segment_)
			{
			case SegmentKind::Countdown:
			{
				const int remain = totalSeconds_ - ElapsedSeconds();
				return remain > 0 ? remain : 0;
			}
			case SegmentKind::Stopwatch:
				return ElapsedSeconds();
			case SegmentKind::Clock:
				return clockSeconds_;
			default:
				return 0;
			}
		}

		// 0..1，给贴底 2 px 进度线用；倒计时是"已走过"的比例。
		[[nodiscard]] double Progress() const noexcept
		{
			if (segment_ == SegmentKind::Clock) return 0.0;
			if (segment_ == SegmentKind::Countdown)
			{
				if (totalSeconds_ <= 0) return 0.0;
				return std::clamp(1.0 - static_cast<double>(DisplaySeconds())
					/ static_cast<double>(totalSeconds_), 0.0, 1.0);
			}
			// 正计时没有终点，用 60 分钟一圈做参考进度，仅用于视觉。
			return std::clamp(static_cast<double>(ElapsedSeconds()) / 3600.0, 0.0, 1.0);
		}

		// ---- 设置 ----
		[[nodiscard]] bool SetSegment(SegmentKind kind, double nowSeconds) noexcept
		{
			// 跑着/响铃/响完停在那（Finished）都不许换段：换段会把 elapsed 锚点清零，等于把
			// 正在跑的倒计时、或者已经跑了两分钟的秒表静默丢掉。暂停**放开**——暂停本来就是
			// "我要改主意"的那一刻，锁着只剩一个死角，用户还得先重置才能选段。
			// 只列允许的两个状态，而不是列禁止的：以后再加状态时默认是锁着的。
			if (kind == segment_ || kind >= SegmentKind::Count
				|| (state_ != RunState::Setup && state_ != RunState::Paused))
				return false;
			segment_ = kind;
			state_ = RunState::Setup;
			elapsedAnchorSeconds_ = 0.0;
			elapsedBeforeAnchorSeconds_ = 0.0;
			ringPending_ = false;
			NotifyActivity(nowSeconds);
			return true;
		}

		[[nodiscard]] bool SetTotalSeconds(int seconds, double nowSeconds) noexcept
		{
			// 设定值只在 Setup 能改：运行/响铃时把滚轮位置写回来，等于拿"剩余"覆盖总时长，
			// 运行被打断，之后按重置也回不到原设定。这条规则必须在模型层，宿主别各写一份。
			if (state_ != RunState::Setup) return false;
			const int next = ClampTotalSeconds(seconds);
			if (next == totalSeconds_) return false;
			totalSeconds_ = next;
			if (state_ != RunState::Setup) state_ = RunState::Setup;
			elapsedAnchorSeconds_ = 0.0;
			elapsedBeforeAnchorSeconds_ = 0.0;
			presetIndex_ = MatchPreset(next);
			NotifyActivity(nowSeconds);
			return true;
		}

		// 点 chip：写时长并把 chip 标为选中；负数 = 无匹配（滚轮改出来的非预设值）。
		[[nodiscard]] bool ApplyPreset(int index, double nowSeconds) noexcept
		{
			if (index < 0 || index >= static_cast<int>(PresetMinutes.size())) return false;
			presetIndex_ = index;
			return SetTotalSeconds(PresetMinutes[static_cast<std::size_t>(index)] * 60,
				nowSeconds);
		}

		[[nodiscard]] static int MatchPreset(int totalSeconds) noexcept
		{
			for (int i = 0; i < static_cast<int>(PresetMinutes.size()); ++i)
				if (PresetMinutes[static_cast<std::size_t>(i)] * 60 == totalSeconds) return i;
			return -1;
		}

		void SetClockSeconds(int secondsOfDay) noexcept
		{
			clockSeconds_ = ((secondsOfDay % 86400) + 86400) % 86400;
		}

		// ---- 运行 ----
		[[nodiscard]] bool Start(double nowSeconds) noexcept
		{
			if (state_ == RunState::Running) return false;
			nowSeconds_ = nowSeconds;
			// 从 Finished 再按开始是"再跑一轮"，不是"接着上一轮"：上一轮的累计还留着的话，
			// 倒计时一上来就已经到点，下一帧立刻再响一次，看着像按钮没反应。
			if (state_ == RunState::Finished)
			{
				elapsedBeforeAnchorSeconds_ = 0.0;
				ringPending_ = false;
			}
			elapsedAnchorSeconds_ = nowSeconds;
			state_ = RunState::Running;
			NotifyActivity(nowSeconds);
			return true;
		}

		[[nodiscard]] bool Pause(double nowSeconds) noexcept
		{
			if (state_ != RunState::Running) return false;
			nowSeconds_ = nowSeconds;
			// 刚好卡在到点那一下：先进响铃，不算暂停（否则停在 0 又不响，看着像坏了）。
			if (ExpireIfDue(nowSeconds)) return false;
			elapsedBeforeAnchorSeconds_ = ElapsedSecondsExact();
			state_ = RunState::Paused;
			NotifyActivity(nowSeconds);
			return true;
		}

		[[nodiscard]] bool Toggle(double nowSeconds) noexcept
		{
			return state_ == RunState::Running ? Pause(nowSeconds) : Start(nowSeconds);
		}

		[[nodiscard]] bool Reset(double nowSeconds) noexcept
		{
			const bool wasActive = state_ != RunState::Setup;
			state_ = RunState::Setup;
			elapsedAnchorSeconds_ = 0.0;
			elapsedBeforeAnchorSeconds_ = 0.0;
			ringPending_ = false;
			presetIndex_ = MatchPreset(totalSeconds_);
			NotifyActivity(nowSeconds);
			return wasActive;
		}

		// 响铃被确认（点任意键/点面板）。
		[[nodiscard]] bool Acknowledge(double nowSeconds) noexcept
		{
			if (state_ != RunState::Ringing) return false;
			state_ = RunState::Setup;
			elapsedBeforeAnchorSeconds_ = 0.0;
			elapsedAnchorSeconds_ = 0.0;
			ringPending_ = false;
			NotifyActivity(nowSeconds);
			return true;
		}

		// ---- 每帧 ----
		[[nodiscard]] TickResult Tick(double nowSeconds) noexcept
		{
			TickResult result;
			nowSeconds_ = nowSeconds;
			const int beforeDisplay = DisplaySeconds();
			const RunState beforeState = state_;

			if (state_ == RunState::Running)
			{
				(void)ExpireIfDue(nowSeconds);
				if (segment_ == SegmentKind::Clock)
				{
					// 时钟态不累计，靠宿主 SetClockSeconds 推进。
				}
			}
			else if (state_ == RunState::Ringing)
			{
				if (nowSeconds - ringStartedSeconds_ >= RingDegradeSeconds)
				{
					state_ = RunState::Finished;
					result.ringDegraded = true;
				}
			}
			// 到点落在 Tick 之外的（暂停那一下已经进响铃了）：这一帧把信号补上。
			if (ringPending_)
			{
				ringPending_ = false;
				result.ringStarted = true;
			}

			result.changed = beforeDisplay != DisplaySeconds() || beforeState != state_;
			// 运行中只需要整秒重画：靠 DisplaySeconds 变化驱动，静态不排帧。
			result.active = state_ == RunState::Running || state_ == RunState::Ringing
				|| collapse_ == CollapseState::Collapsing || collapse_ == CollapseState::Expanding;
			return result;
		}

		// ---- 收起 / 展开 ----
		// 任何指针或键盘活动都重置静置计时。
		// 收起只在**跑着**的时候发生：跑着才需要给桌面让位，设定态/暂停态收起来纯属碍事。
		void NotifyActivity(double nowSeconds) noexcept
		{
			nowSeconds_ = nowSeconds;
			lastActivitySeconds_ = nowSeconds;
			if (collapse_ == CollapseState::Collapsed || collapse_ == CollapseState::Collapsing)
				collapse_ = CollapseState::Expanding;
		}

		[[nodiscard]] TickResult AdvanceCollapse(double dtSeconds, double nowSeconds) noexcept
		{
			TickResult result;
			nowSeconds_ = nowSeconds;
			// 时钟段没有"开始"这一步，state_ 永远停在 Setup；它跟跑着的计时一样该收起来，
			// 否则选到时钟就等于钉死一块 798×767 的板在桌面上。
			const bool mayCollapse = state_ == RunState::Running
				|| segment_ == SegmentKind::Clock;
			const bool idle = nowSeconds - lastActivitySeconds_ >= IdleCollapseDelaySeconds;

			if (collapse_ == CollapseState::Expanded && idle && mayCollapse)
				collapse_ = CollapseState::Collapsing;
			if (collapse_ == CollapseState::Collapsed && !idle)
				collapse_ = CollapseState::Expanding;

			const double step = dtSeconds > 0.0 ? dtSeconds / 0.35 : 1.0; // 350 ms 走完
			switch (collapse_)
			{
			case CollapseState::Collapsing:
				collapseProgress_ = std::min(1.0, collapseProgress_ + step);
				if (collapseProgress_ >= 1.0)
				{
					collapse_ = CollapseState::Collapsed;
					result.collapsed = true;
				}
				result.changed = true;
				result.active = true;
				break;
			case CollapseState::Expanding:
				collapseProgress_ = std::max(0.0, collapseProgress_ - step);
				if (collapseProgress_ <= 0.0)
				{
					collapse_ = CollapseState::Expanded;
					result.expanded = true;
				}
				result.changed = true;
				result.active = true;
				break;
			default:
				break;
			}
			return result;
		}

	private:
		// 已走过秒数 = 暂停前累计 + 运行中经过的时间；now_ 由 Tick/Start/Pause 更新。
		// 保留小数：暂停时把 int 写回累计，每次暂停都丢掉不足一秒，暂停几次误差就攒起来了。
		[[nodiscard]] double ElapsedSecondsExact() const noexcept
		{
			double elapsed = elapsedBeforeAnchorSeconds_;
			if (state_ == RunState::Running)
				elapsed += std::max(0.0, nowSeconds_ - elapsedAnchorSeconds_);
			return elapsed;
		}

		// 只给显示用：秒数是整数，误差落在这一层。
		[[nodiscard]] int ElapsedSeconds() const noexcept
		{
			return static_cast<int>(ElapsedSecondsExact());
		}

		// 到点判定只有一处：Tick 每帧问一次，暂停前也要先问一次——0.99 s 那一帧还在跑、
		// 1.01 s 用户按暂停，光把状态改成 Paused 就永远停在 0 且不再响铃。
		[[nodiscard]] bool ExpireIfDue(double nowSeconds) noexcept
		{
			if (state_ != RunState::Running || segment_ != SegmentKind::Countdown) return false;
			if (ElapsedSecondsExact() < static_cast<double>(totalSeconds_)) return false;
			elapsedBeforeAnchorSeconds_ = totalSeconds_;
			state_ = RunState::Ringing;
			ringStartedSeconds_ = nowSeconds;
			// Tick 之间撞到点的（暂停那一下）：记个待发信号，下一帧补响，别静默吞掉。
			ringPending_ = true;
			return true;
		}

		SegmentKind segment_ = SegmentKind::Countdown;
		RunState state_ = RunState::Setup;
		CollapseState collapse_ = CollapseState::Expanded;
		int presetIndex_ = DefaultPresetIndex;
		int totalSeconds_ = 300;
		double elapsedAnchorSeconds_ = 0.0;
		double elapsedBeforeAnchorSeconds_ = 0.0;
		int clockSeconds_ = 0;
		double lastActivitySeconds_ = 0.0;
		double ringStartedSeconds_ = 0.0;
		bool ringPending_ = false;   // 到点发生在 Tick 之外，留给下一帧发响铃信号
		double collapseProgress_ = 0.0;
		double nowSeconds_ = 0.0; // 最后一次已知时间，DisplaySeconds 据此外推
	};
}
