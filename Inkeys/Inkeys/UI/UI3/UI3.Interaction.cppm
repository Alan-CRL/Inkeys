module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <concepts>
#include <condition_variable>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <utility>

export module Inkeys.UI.UI3.Interaction;

export namespace Inkeys::UI::UI3
{
	// 手势的局部变量留在协程帧里；等待消息只登记续接点，不运行嵌套消息泵。
	template<class T> class InteractionTask
	{
	public:
		struct promise_type;
		using Handle = std::coroutine_handle<promise_type>;
		struct promise_type
		{
			std::optional<T> result;
			std::exception_ptr error;
			std::coroutine_handle<> continuation;
			InteractionTask get_return_object() noexcept { return InteractionTask(Handle::from_promise(*this)); }
			std::suspend_always initial_suspend() const noexcept { return {}; }
			struct Final
			{
				bool await_ready() const noexcept { return false; }
				std::coroutine_handle<> await_suspend(Handle handle) const noexcept
				{
					return handle.promise().continuation ? handle.promise().continuation : std::noop_coroutine();
				}
				void await_resume() const noexcept {}
			};
			Final final_suspend() const noexcept { return {}; }
			template<class U> void return_value(U&& value) { result.emplace(std::forward<U>(value)); }
			void unhandled_exception() noexcept { error = std::current_exception(); }
		};
		InteractionTask() = default;
		explicit InteractionTask(Handle handle) noexcept : handle_(handle) {}
		InteractionTask(InteractionTask&& other) noexcept : handle_(std::exchange(other.handle_, {})) {}
		InteractionTask& operator=(InteractionTask&& other) noexcept
		{
			if (this != &other) { Reset(); handle_ = std::exchange(other.handle_, {}); }
			return *this;
		}
		InteractionTask(const InteractionTask&) = delete;
		~InteractionTask() { Reset(); }
		void Reset() noexcept { if (handle_) { handle_.destroy(); handle_ = {}; } }
		void Start() { if (handle_ && !handle_.done()) handle_.resume(); }
		bool Done() const noexcept { return !handle_ || handle_.done(); }
		void Rethrow() const { if (handle_ && handle_.promise().error) std::rethrow_exception(handle_.promise().error); }
		struct Awaiter
		{
			Handle handle;
			bool await_ready() const noexcept { return !handle || handle.done(); }
			std::coroutine_handle<> await_suspend(std::coroutine_handle<> parent) const noexcept
			{
				handle.promise().continuation = parent;
				return handle;
			}
			T await_resume()
			{
				if (handle.promise().error) std::rethrow_exception(handle.promise().error);
				return std::move(*handle.promise().result);
			}
		};
		Awaiter operator co_await() const noexcept { return { handle_ }; }
	private:
		Handle handle_{};
	};

	// 单一有界 FIFO：只合并相邻且属于同一接触的 Move，绝不跨越 Down/Up。
	template<class Event, std::size_t Capacity = 512> class InteractionMailbox
	{
	public:
		template<class CanCoalesce> bool Push(Event event, CanCoalesce canCoalesce)
		{return Push(std::move(event),std::move(canCoalesce),[](Event&){return true;});}
		template<class CanCoalesce,class Admit> bool Push(Event event, CanCoalesce canCoalesce,Admit admit)
		{
			std::lock_guard lock(mutex_);
			if(overflowed_)return false;
			const bool coalesce=!queue_.empty()&&canCoalesce(queue_.back(),event);
			if(!coalesce&&queue_.size()>=Capacity){queue_.clear();overflowed_=true;++revision_;wake_.notify_one();return false;}
			// 仅固定的接收元数据在锁内发布；业务处理仍全部由 worker 执行。
			if(!admit(event))return false;
			if(coalesce)queue_.back()=std::move(event);else queue_.push_back(std::move(event));
			++revision_;
			wake_.notify_one();
			return true;
		}
		bool Pop(Event& event)
		{
			std::lock_guard lock(mutex_);
			if (queue_.empty()) return false;
			event = std::move(queue_.front()); queue_.pop_front(); return true;
		}
		bool ConsumeOverflow() noexcept
		{
			std::lock_guard lock(mutex_);
			return std::exchange(overflowed_, false);
		}
		bool OverflowPending() const noexcept {std::lock_guard lock(mutex_);return overflowed_;}
		void CompleteOverflow() noexcept {std::lock_guard lock(mutex_);overflowed_=false;++revision_;wake_.notify_one();}
		template<class Predicate> std::size_t RemoveIf(Predicate predicate)
		{
			std::lock_guard lock(mutex_);
			std::size_t count = 0;
			for (auto it = queue_.begin(); it != queue_.end();)
				if (predicate(*it)) { it = queue_.erase(it); ++count; } else ++it;
			return count;
		}
		void Wake() noexcept { std::lock_guard lock(mutex_); ++revision_; wake_.notify_one(); }
		std::uint64_t Revision() const noexcept { std::lock_guard lock(mutex_); return revision_; }
		void WaitUntil(std::chrono::steady_clock::time_point deadline, std::uint64_t observed)
		{
			std::unique_lock lock(mutex_);
			wake_.wait_until(lock, deadline, [&] { return revision_ != observed || !queue_.empty() || overflowed_; });
		}
	private:
		mutable std::mutex mutex_;
		std::condition_variable wake_;
		std::deque<Event> queue_;
		std::uint64_t revision_ = 0;
		bool overflowed_ = false;
	};

	// 激活反馈：宿主分派某次接触期间以线程局部作用域绑定接收者，按钮在动作开始执行的瞬间通知。
	// UI3 不认识笔、凭据或 Draw3；接收者必须 noexcept、只做内存与入队。未绑定时为空操作。
	struct ActivationFeedbackSink
	{
		void* context = nullptr;
		void (*activated)(void* context) noexcept = nullptr;
	};
	class ActivationFeedbackScope
	{
	public:
		explicit ActivationFeedbackScope(ActivationFeedbackSink sink) noexcept;
		~ActivationFeedbackScope();
		ActivationFeedbackScope(const ActivationFeedbackScope&) = delete;
		ActivationFeedbackScope& operator=(const ActivationFeedbackScope&) = delete;
	private:
		ActivationFeedbackSink previous_;
	};
	// 同一接触多次通知由宿主侧去重吸收，这里不做去重。
	void NotifyActivation() noexcept;
	// 持 UI 锁调用原语时使用：须在取锁之前构造。期间的通知只记标记，析构（锁已释放后）恢复外层接收者并补通知一次，
	// 发布与诊断日志不进入 UI 锁。
	class DeferredActivation
	{
	public:
		DeferredActivation() noexcept;
		~DeferredActivation();
		DeferredActivation(const DeferredActivation&) = delete;
		DeferredActivation& operator=(const DeferredActivation&) = delete;
	private:
		static void Mark(void* context) noexcept;
		bool activated_ = false;
		ActivationFeedbackSink previous_;
	};

	enum class ButtonPointerEvent { Move, Down, Up, Leave, Cancel };
	struct ButtonPointerResult
	{
		std::uint64_t previousHover = 0, hover = 0;
		std::uint64_t previousPressed = 0, pressed = 0, activate = 0;
	};
	class ButtonPointerState
	{
	public:
		ButtonPointerResult Update(ButtonPointerEvent event, std::uint64_t hit,
			std::optional<POINT> screenPoint = std::nullopt) noexcept
		{
			ButtonPointerResult result{ hover_, hover_, pressed_, pressed_, 0 };
			switch (event)
			{
			case ButtonPointerEvent::Down:
				suppressHoverUntilPointerMove_ = false;
				pressed_ = hit; hover_ = 0; break;
			case ButtonPointerEvent::Move:
				if (suppressHoverUntilPointerMove_)
				{
					if (!screenPoint || (screenPoint->x == hoverSuppressionScreenPoint_.x
						&& screenPoint->y == hoverSuppressionScreenPoint_.y))
					{
						hover_ = 0;
						break;
					}
					suppressHoverUntilPointerMove_ = false;
				}
				if (pressed_ && hit != pressed_) pressed_ = 0;
				hover_ = pressed_ ? 0 : hit; break;
			case ButtonPointerEvent::Up:
				if (pressed_ && hit == pressed_) { result.activate = pressed_; NotifyActivation(); }
				pressed_ = 0; hover_ = 0;
				suppressHoverUntilPointerMove_ = screenPoint.has_value();
				if (screenPoint) hoverSuppressionScreenPoint_ = *screenPoint;
				break;
			case ButtonPointerEvent::Leave: case ButtonPointerEvent::Cancel:
				suppressHoverUntilPointerMove_ = false;
				pressed_ = 0; hover_ = 0; break;
			}
			result.hover = hover_; result.pressed = pressed_; return result;
		}
		void Reset() noexcept { hover_ = pressed_ = 0; suppressHoverUntilPointerMove_ = false; }
	private:
		std::uint64_t hover_ = 0, pressed_ = 0;
		POINT hoverSuppressionScreenPoint_{};
		bool suppressHoverUntilPointerMove_ = false;
	};

	enum class GestureActivation { OnRelease, OnPress };
	enum class GestureButton { Primary, Secondary };
	enum class GestureMovePolicy { CancelHold, RestartHold };
	enum class GestureDistance { Axes, Euclidean };
	enum class GestureDoubleClick { Disabled, Interval, Native };
	struct GestureConfig
	{
		GestureActivation activation = GestureActivation::OnRelease;
		GestureActivation secondaryActivation = GestureActivation::OnPress;
		GestureDoubleClick doubleClick = GestureDoubleClick::Disabled;
		std::chrono::milliseconds doubleClickInterval{500}; // 同目标成功主键点击的 Down 间隔，含等于边界。
		bool holdEnabled = false;
		std::chrono::milliseconds holdDelay{200}, holdDuration{800}; // 均非负；时长从延时结束开始计。
		double moveThreshold = 5.0; // 调用方已乘坐标缩放；恰好等于阈值不算移动。
		GestureMovePolicy movePolicy = GestureMovePolicy::CancelHold;
		GestureDistance distance = GestureDistance::Euclidean;
		bool cancelOnHitExit = true; // 捕获取色可跨出色盘；普通按钮离开原命中即作废。
		bool consumeClickOnHoldStart = true;
		bool advanceHoldOnRelease = true; // 图形 Up 补到期提交；picker Up 沿用最后一次采样。
	};
	struct GesturePointerInput
	{
		using Time = std::chrono::steady_clock::time_point;
		ButtonPointerEvent kind = ButtonPointerEvent::Move;
		Time time{}; // 只消费调用方单调时间；本单元不读取时钟。
		double x = 0, y = 0;
		std::uint64_t hit = 0;
		GestureButton button = GestureButton::Primary;
		bool nativeDoubleClick = false; // 原生第二次 Down，Native 模式绑定最后成功目标，忽略动画后的 hit。
	};
	// Click：有效主键激活；SecondaryClick：次键按配置的边沿激活；DoubleClick：替代第二次 Click。
	// LongPressStarted/Completed：now >= 稳定点时间+延时 / 再加完成时长，各发一次。
	// Cancelled：Leave/Cancel、普通按钮移出命中、超移动阈值取消或重置长按；重置不结束接触。
	enum class GestureKind { Click, SecondaryClick, DoubleClick, LongPressStarted, LongPressCompleted, Cancelled };
	struct GestureEvent
	{
		GestureKind kind = GestureKind::Cancelled;
		std::uint64_t target = 0;
		GestureButton button = GestureButton::Primary;
		GesturePointerInput::Time time{};
	};
	struct GestureUpdate
	{
		// 一次跨过两个长按期限再抬起，最多产生开始、完成、点击；替换接触还可先取消。
		GestureEvent events[4]{};
		std::size_t count = 0;
		std::optional<GesturePointerInput::Time> nextWake;
	};
	class PointerGestureRecognizer
	{
	public:
		using Time = GesturePointerInput::Time;
		explicit PointerGestureRecognizer(GestureConfig config = {}) noexcept : config_(config) {}
		GestureUpdate Update(const GesturePointerInput& input) noexcept;
		GestureUpdate Advance(Time now) noexcept;
		std::optional<Time> NextWake() const noexcept;
		void Reset() noexcept;
	private:
		void Emit(GestureUpdate& result, GestureKind kind, Time time) const noexcept;
		void AdvanceHold(GestureUpdate& result, Time now) noexcept;
		void Activate(GestureUpdate& result, Time now) noexcept;
		void EndContact() noexcept;
		void CancelContact() noexcept;
		GestureConfig config_;
		std::uint64_t target_ = 0, lastClicked_ = 0;
		GestureButton button_ = GestureButton::Primary;
		Time downTime_{}, stableTime_{}, lastClickDown_{};
		double stableX_ = 0, stableY_ = 0;
		bool contact_ = false, clickAllowed_ = false, holdActive_ = false;
		bool holdStarted_ = false, holdCompleted_ = false, secondClick_ = false, nativeContinuation_ = false;
	};

	// 悬停/按压对账：交互线程只写请求，渲染当前树的线程经对账对象派生视觉（规范 §7）。
	// 离开方式与 StopButtonHoverVisual(immediate, preserveVisual) 一一对应：
	// Fade=(false,false)、Immediate=(true,false)、PressContinue=(true,true)。
	enum class HoverLeave : std::uint8_t { Fade, Immediate, PressContinue };

	// 单控件请求快照：可平凡复制，可进入白板快照。serial==0 表示从未请求进入/离开。
	struct HoverPressState
	{
		std::uint64_t serial = 0;
		bool hovered = false;
		HoverLeave leave = HoverLeave::Fade;
		bool pressed = false;
		friend bool operator==(const HoverPressState&, const HoverPressState&) = default;
	};

	// 输入侧请求字：一个原子字打包 [serial:60][leave:2][hovered:1][pressed:1]，同一控件内四项总是一致读出。
	// 序号取进程级单调计数，工作树与渲染树之间、对象替换前后都不会误判“相同”。
	class HoverPressRequest
	{
	public:
		HoverPressRequest() = default;
		// 复制即按值快照，副本与源此后各自独立。
		HoverPressRequest(const HoverPressRequest& other) noexcept : word_(other.word_.load(std::memory_order_acquire)) {}
		HoverPressRequest& operator=(const HoverPressRequest& other) noexcept
		{
			if (this != &other) word_.store(other.word_.load(std::memory_order_acquire), std::memory_order_release);
			return *this;
		}
		void Enter() noexcept;                   // 旧 Start*Hover：新序号，按下位不变
		void Leave(HoverLeave mode) noexcept;    // 旧 Stop*Hover(immediate, preserve)：新序号，按下位不变
		void Press(bool pressed) noexcept;       // 旧 SetButtonPressed：只改按下位，不改序号
		// 按下续接一次写入离开与按下，渲染侧不会读到“已离开未按下”的中间态。
		void LeaveAndPress(HoverLeave mode, bool pressed) noexcept;
		[[nodiscard]] HoverPressState Read() const noexcept { return Unpack(word_.load(std::memory_order_acquire)); }
		void Assign(const HoverPressState& value) noexcept { word_.store(Pack(value), std::memory_order_release); } // 白板抄入渲染图
		[[nodiscard]] static std::uint64_t NextSerial() noexcept;
		[[nodiscard]] static constexpr std::uint64_t Pack(const HoverPressState& value) noexcept
		{
			return (value.serial << 4) | (static_cast<std::uint64_t>(value.leave) & 3u) << 2
				| (value.hovered ? 2u : 0u) | (value.pressed ? 1u : 0u);
		}
		[[nodiscard]] static constexpr HoverPressState Unpack(std::uint64_t word) noexcept
		{
			return { word >> 4, (word & 2u) != 0, static_cast<HoverLeave>((word >> 2) & 3u), (word & 1u) != 0 };
		}
	private:
		void Write(bool hovered, HoverLeave mode, std::optional<bool> pressed) noexcept;
		std::atomic<std::uint64_t> word_{0};
	};

	// 形态一：逐控件，复刻旧闭包队列“每身份最后一条”。
	// ops：Enter()、Leave(HoverLeave)、Press(bool)；返回值忽略。
	class HoverPressReconciler
	{
	public:
		// 序号变化时只重放最后一条进入/离开；按下位变化时 Press。返回是否执行了操作。
		template<class Ops> bool Reconcile(const HoverPressState& request, Ops&& ops)
		{
			bool applied = false;
			if (request.serial != appliedSerial_)
			{
				appliedSerial_ = request.serial;
				if (request.serial != 0)
				{
					if (request.hovered) ops.Enter(); else ops.Leave(request.leave);
					applied = true;
				}
			}
			if (request.pressed != appliedPressed_)
			{
				appliedPressed_ = request.pressed;
				ops.Press(request.pressed);
				applied = true;
			}
			return applied;
		}
		template<class Ops> bool Reconcile(const HoverPressRequest& request, Ops&& ops) { return Reconcile(request.Read(), ops); }
		// 渲染对象被替换：丢弃已施加记录、不调用操作；下次对账重放当前请求。
		void Forget() noexcept { appliedSerial_ = 0; appliedPressed_ = false; }
		[[nodiscard]] std::uint64_t AppliedSerial() const noexcept { return appliedSerial_; }
		[[nodiscard]] bool AppliedPressed() const noexcept { return appliedPressed_; }
	private:
		std::uint64_t appliedSerial_ = 0;
		bool appliedPressed_ = false;
	};

	// 形态二：列表 + 目标（面板 appliedHover_ 的唯一实现）。Key 须可比较、可复制。
	// 规则：A≠None 且 (R≠A 或 !Hoverable(A)) → Leave(A)；R≠None、R≠A 且 Hoverable(R) → Enter(R)；A=R。
	// 已施加值不看 Hoverable：不可悬停期间每帧离开，恢复后不补进入（构造提示原语义）。
	template<class Key> class HoverTargetReconciler
	{
	public:
		explicit HoverTargetReconciler(Key none = Key{}) noexcept : none_(none), applied_(none), appliedPressed_(none) {}
		struct Plan
		{
			Key none{}, leave{}, enter{};
			[[nodiscard]] bool Leaves(const Key& key) const noexcept { return leave != none && key == leave; }
			[[nodiscard]] bool Enters(const Key& key) const noexcept { return enter != none && key == enter; }
		};
		// 分步：站点在各自循环位置执行 Leaves/Enters，循环后 Commit，保持原有“Retarget 之后”的顺序。
		template<class Hoverable> [[nodiscard]] Plan Prepare(const Key& requested, Hoverable&& hoverable) const
		{
			Plan plan{ none_, none_, none_ };
			if (applied_ != none_ && (requested != applied_ || !hoverable(applied_))) plan.leave = applied_;
			if (requested != none_ && requested != applied_ && hoverable(requested)) plan.enter = requested;
			return plan;
		}
		[[nodiscard]] Plan Prepare(const Key& requested) const { return Prepare(requested, [](const Key&) noexcept { return true; }); }
		void Commit(const Key& requested) noexcept { applied_ = requested; }
		// ops：Enter(Key)、Leave(Key)，可选 Hoverable(Key)。先离开后进入。返回是否执行了操作。
		template<class Ops> bool Reconcile(const Key& requested, Ops&& ops)
		{
			Plan plan;
			if constexpr (requires { { ops.Hoverable(requested) } -> std::convertible_to<bool>; })
				plan = Prepare(requested, [&](const Key& key) { return static_cast<bool>(ops.Hoverable(key)); });
			else plan = Prepare(requested);
			if (plan.leave != none_) ops.Leave(plan.leave);
			if (plan.enter != none_) ops.Enter(plan.enter);
			Commit(requested);
			return plan.leave != none_ || plan.enter != none_;
		}
		// 按下只在目标变化时执行：旧目标 Press(old,false)，新目标先可选 PressBegin(new) 再 Press(new,true)。
		template<class Ops> bool ReconcilePress(const Key& requested, Ops&& ops)
		{
			if (requested == appliedPressed_) return false;
			ApplyPress(requested, ops);
			return true;
		}
		// 序号语义：同一目标抬起再按下被同一帧消费时，序号变化仍重放 PressBegin/Press(true)，不先释放。
		template<class Ops> bool ReconcilePress(const Key& requested, std::uint64_t pressSerial, Ops&& ops)
		{
			const bool repeat = requested != none_ && requested == appliedPressed_ && pressSerial != appliedPressSerial_;
			appliedPressSerial_ = pressSerial;
			if (requested == appliedPressed_ && !repeat) return false;
			ApplyPress(requested, ops);
			return true;
		}
		// Reset()：悬停与按下的已施加记录全部回到 None；Reset(key)：只改悬停已施加值。均不调用操作。
		void Reset() noexcept { applied_ = appliedPressed_ = none_; appliedPressSerial_ = 0; }
		void Reset(const Key& applied) noexcept { applied_ = applied; }
		[[nodiscard]] const Key& Applied() const noexcept { return applied_; }
		[[nodiscard]] const Key& AppliedPressed() const noexcept { return appliedPressed_; }
		[[nodiscard]] const Key& None() const noexcept { return none_; }
	private:
		template<class Ops> void ApplyPress(const Key& requested, Ops& ops)
		{
			if (appliedPressed_ != none_ && appliedPressed_ != requested) ops.Press(appliedPressed_, false);
			if (requested != none_)
			{
				if constexpr (requires { ops.PressBegin(requested); }) ops.PressBegin(requested);
				ops.Press(requested, true);
			}
			appliedPressed_ = requested;
		}
		Key none_, applied_, appliedPressed_;
		std::uint64_t appliedPressSerial_ = 0;
	};
}
