module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>

module Inkeys.UI.UI3.Interaction;

namespace Inkeys::UI::UI3
{
	namespace
	{
		// 每个分派线程各自绑定；嵌套作用域析构时恢复外层，不跨线程泄漏宿主接收者。
		thread_local ActivationFeedbackSink activationFeedbackSink;
	}
	ActivationFeedbackScope::ActivationFeedbackScope(ActivationFeedbackSink sink) noexcept
		: previous_(activationFeedbackSink)
	{
		activationFeedbackSink = sink;
	}
	ActivationFeedbackScope::~ActivationFeedbackScope() { activationFeedbackSink = previous_; }
	void NotifyActivation() noexcept
	{
		const auto sink = activationFeedbackSink;
		if (sink.activated) sink.activated(sink.context);
	}
	DeferredActivation::DeferredActivation() noexcept : previous_(activationFeedbackSink)
	{
		activationFeedbackSink = {this, &DeferredActivation::Mark};
	}
	DeferredActivation::~DeferredActivation()
	{
		activationFeedbackSink = previous_;
		if (activated_) NotifyActivation();
	}
	void DeferredActivation::Mark(void* context) noexcept { static_cast<DeferredActivation*>(context)->activated_ = true; }

	void PointerGestureRecognizer::Emit(GestureUpdate& result, GestureKind kind, Time time) const noexcept
	{
		result.events[result.count++] = {kind, target_, button_, time};
		// 只有主键点击/双击自动视为动作执行；长按成功与否由控件判定后显式通知。
		if (button_ == GestureButton::Primary && (kind == GestureKind::Click || kind == GestureKind::DoubleClick))
			NotifyActivation();
	}
	void PointerGestureRecognizer::EndContact() noexcept
	{
		contact_ = clickAllowed_ = holdActive_ = holdStarted_ = holdCompleted_ = false;
		secondClick_ = nativeContinuation_ = false; target_ = 0;
	}
	void PointerGestureRecognizer::Reset() noexcept
	{
		EndContact(); lastClicked_ = 0; lastClickDown_ = {};
	}
	void PointerGestureRecognizer::CancelContact() noexcept
	{
		// Main 保留最后一次成功按钮；原生双击续击不受中途失败点击/Leave 清空历史影响。
		if (config_.doubleClick == GestureDoubleClick::Native) EndContact();
		else Reset();
	}
	std::optional<PointerGestureRecognizer::Time> PointerGestureRecognizer::NextWake() const noexcept
	{
		// 双击历史在下次 Down 惰性检查，不为过期历史额外唤醒。
		if (!contact_ || !holdActive_ || holdCompleted_) return std::nullopt;
		return stableTime_ + config_.holdDelay + (holdStarted_ ? config_.holdDuration : std::chrono::milliseconds{0});
	}
	void PointerGestureRecognizer::AdvanceHold(GestureUpdate& result, Time now) noexcept
	{
		if (!contact_ || !holdActive_ || holdCompleted_) return;
		const auto begin = stableTime_ + config_.holdDelay;
		if (!holdStarted_ && now >= begin)
		{
			holdStarted_ = true;
			if (config_.consumeClickOnHoldStart) clickAllowed_ = false;
			Emit(result, GestureKind::LongPressStarted, begin);
		}
		const auto complete = begin + config_.holdDuration;
		if (holdStarted_ && now >= complete)
		{
			holdCompleted_ = true;
			Emit(result, GestureKind::LongPressCompleted, complete);
		}
	}
	void PointerGestureRecognizer::Activate(GestureUpdate& result, Time now) noexcept
	{
		if (button_ == GestureButton::Secondary) Emit(result, GestureKind::SecondaryClick, now);
		else
		{
			Emit(result, secondClick_ ? GestureKind::DoubleClick : GestureKind::Click, now);
			lastClicked_ = secondClick_ && config_.doubleClick != GestureDoubleClick::Native ? 0 : target_;
			lastClickDown_ = downTime_;
		}
	}
	GestureUpdate PointerGestureRecognizer::Advance(Time now) noexcept
	{
		GestureUpdate result; AdvanceHold(result, now); result.nextWake = NextWake(); return result;
	}
	GestureUpdate PointerGestureRecognizer::Update(const GesturePointerInput& input) noexcept
	{
		GestureUpdate result;
		if (input.kind == ButtonPointerEvent::Cancel || input.kind == ButtonPointerEvent::Leave)
		{
			if (contact_) Emit(result, GestureKind::Cancelled, input.time);
			CancelContact(); return result;
		}
		if (input.kind == ButtonPointerEvent::Down)
		{
			if (contact_) { Emit(result, GestureKind::Cancelled, input.time); CancelContact(); }
			const bool nativeSecond = config_.doubleClick == GestureDoubleClick::Native
				&& input.button == GestureButton::Primary && input.nativeDoubleClick && lastClicked_ != 0;
			if (!input.hit && !nativeSecond) return result;
			contact_ = clickAllowed_ = true; target_ = nativeSecond ? lastClicked_ : input.hit; button_ = input.button;
			downTime_ = stableTime_ = input.time; stableX_ = input.x; stableY_ = input.y;
			holdActive_ = config_.holdEnabled && button_ == GestureButton::Primary;
			const bool same = button_ == GestureButton::Primary && lastClicked_ == target_;
			nativeContinuation_ = same && config_.doubleClick == GestureDoubleClick::Native && input.nativeDoubleClick;
			secondClick_ = nativeContinuation_ || (same && config_.doubleClick == GestureDoubleClick::Interval
				&& input.time >= lastClickDown_ && input.time - lastClickDown_ <= config_.doubleClickInterval);
			const auto activation = button_ == GestureButton::Primary ? config_.activation : config_.secondaryActivation;
			if (activation == GestureActivation::OnPress) Activate(result, input.time);
			AdvanceHold(result, input.time);
		}
		else if (contact_ && (input.kind != ButtonPointerEvent::Up || input.button == button_))
		{
			const bool exited = config_.cancelOnHitExit && !nativeContinuation_ && input.hit != target_;
			if (exited && !(button_ == GestureButton::Primary && config_.activation == GestureActivation::OnPress))
			{
				Emit(result, GestureKind::Cancelled, input.time); CancelContact(); return result;
			}
			if (input.kind == ButtonPointerEvent::Move)
			{
				if (button_ == GestureButton::Primary && config_.activation == GestureActivation::OnPress && input.hit && input.hit != target_)
				{
					// 预设色块跨项即激活；穿过留白保留最后色块，回到同项不重复选择。
					if (holdActive_) Emit(result, GestureKind::Cancelled, input.time);
					target_ = input.hit; stableTime_ = input.time; stableX_ = input.x; stableY_ = input.y;
					holdStarted_ = holdCompleted_ = secondClick_ = false;
					holdActive_ = config_.holdEnabled && target_ != 0;
					if (target_) Activate(result, input.time);
				}
				const double dx = input.x - stableX_, dy = input.y - stableY_;
				const bool moved = config_.distance == GestureDistance::Axes
					? std::abs(dx) > config_.moveThreshold || std::abs(dy) > config_.moveThreshold
					: std::hypot(dx, dy) > config_.moveThreshold;
				if (holdActive_ && !holdCompleted_ && moved)
				{
					// 移动先于到期判定：picker 在该采样重置稳定点，不能先锁色再忽略移动。
					if (config_.consumeClickOnHoldStart && input.time >= stableTime_ + config_.holdDelay) clickAllowed_ = false;
					Emit(result, GestureKind::Cancelled, input.time);
					holdStarted_ = false;
					if (config_.movePolicy == GestureMovePolicy::RestartHold)
					{ stableTime_ = input.time; stableX_ = input.x; stableY_ = input.y; }
					else holdActive_ = false;
				}
				AdvanceHold(result, input.time);
			}
			else if (input.kind == ButtonPointerEvent::Up)
			{
				if (config_.advanceHoldOnRelease) AdvanceHold(result, input.time);
				const auto activation = button_ == GestureButton::Primary ? config_.activation : config_.secondaryActivation;
				if (clickAllowed_ && activation == GestureActivation::OnRelease) Activate(result, input.time);
				EndContact();
			}
		}
		result.nextWake = NextWake(); return result;
	}

	std::uint64_t HoverPressRequest::NextSerial() noexcept
	{
		// 进程级计数，从 1 开始；0 保留为“从未请求”。60 位实际不会耗尽。
		static std::atomic<std::uint64_t> counter{0};
		return (counter.fetch_add(1, std::memory_order_relaxed) + 1) & ((std::uint64_t{1} << 60) - 1);
	}
	void HoverPressRequest::Write(bool hovered, HoverLeave mode, std::optional<bool> pressed) noexcept
	{
		auto expected = word_.load(std::memory_order_acquire);
		for (;;)
		{
			// 序号在读出旧值之后取：CAS 失败即重取，保证同一请求字内序号单调。
			const auto old = Unpack(expected);
			const HoverPressState next{ NextSerial(), hovered, mode, pressed.value_or(old.pressed) };
			if (word_.compare_exchange_weak(expected, Pack(next), std::memory_order_acq_rel, std::memory_order_acquire)) return;
		}
	}
	void HoverPressRequest::Enter() noexcept { Write(true, HoverLeave::Fade, std::nullopt); }
	void HoverPressRequest::Leave(HoverLeave mode) noexcept { Write(false, mode, std::nullopt); }
	void HoverPressRequest::LeaveAndPress(HoverLeave mode, bool pressed) noexcept { Write(false, mode, pressed); }
	void HoverPressRequest::Press(bool pressed) noexcept
	{
		if (pressed) word_.fetch_or(1u, std::memory_order_acq_rel);
		else word_.fetch_and(~std::uint64_t{1}, std::memory_order_acq_rel);
	}
}
