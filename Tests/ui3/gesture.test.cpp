#include <algorithm>
#include "../support/Record.h"
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

import Inkeys.UI.UI3.Interaction;

using namespace Inkeys::UI::UI3;

namespace
{
	using namespace std::chrono_literals;
	int failures = 0;
	void Check(bool condition, std::string_view name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		if (!condition) { ++failures; std::cerr << "FAIL " << name << '\n'; }
	}
	PointerGestureRecognizer::Time At(int ms) { return PointerGestureRecognizer::Time{std::chrono::milliseconds(ms)}; }
	GesturePointerInput Input(ButtonPointerEvent kind, int ms, std::uint64_t hit = 7,
		double x = 0, double y = 0, GestureButton button = GestureButton::Primary, bool nativeDouble = false)
	{ return {kind, At(ms), x, y, hit, button, nativeDouble}; }
	bool Has(const GestureUpdate& result, GestureKind kind, std::uint64_t hit = 7)
	{
		for (std::size_t i = 0; i < result.count; ++i)
			if (result.events[i].kind == kind && result.events[i].target == hit) return true;
		return false;
	}
	void TestActivation()
	{
		PointerGestureRecognizer gesture;
		Check(gesture.Update(Input(ButtonPointerEvent::Down, 0)).count == 0, "release activation waits for Up");
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Up, 10)), GestureKind::Click), "release activates same target");
		Check(gesture.Update(Input(ButtonPointerEvent::Up, 11)).count == 0, "stale Up cannot repeat click");
		gesture.Update(Input(ButtonPointerEvent::Down, 20));
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Move, 21, 8)), GestureKind::Cancelled), "moving out cancels contact");
		Check(gesture.Update(Input(ButtonPointerEvent::Up, 22)).count == 0, "returning Up cannot reactivate");
		gesture.Update(Input(ButtonPointerEvent::Down, 30));
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Up, 31, 0)), GestureKind::Cancelled), "outside Up cancels click");
		GestureConfig config; config.activation = GestureActivation::OnPress;
		PointerGestureRecognizer palette(config);
		Check(Has(palette.Update(Input(ButtonPointerEvent::Down, 0)), GestureKind::Click), "palette activates on Down");
		Check(palette.Update(Input(ButtonPointerEvent::Move, 1)).count == 0, "palette same item does not repeat");
		Check(Has(palette.Update(Input(ButtonPointerEvent::Move, 2, 8)), GestureKind::Click, 8), "palette drag selects adjacent item");
		Check(palette.Update(Input(ButtonPointerEvent::Move, 3, 0)).count == 0, "palette gap has no action");
		Check(palette.Update(Input(ButtonPointerEvent::Move, 4, 8)).count == 0, "palette reentry keeps last swatch without duplicate selection");
		Check(Has(palette.Update(Input(ButtonPointerEvent::Move, 5, 7)), GestureKind::Click), "palette returning from another swatch selects original again");
		Check(palette.Update(Input(ButtonPointerEvent::Up, 6)).count == 0, "palette Up adds no click");
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Down, 40, 7, 0, 0, GestureButton::Secondary)),
			GestureKind::SecondaryClick), "main secondary click occurs on Down");
		Check(gesture.Update(Input(ButtonPointerEvent::Up, 41, 7, 0, 0, GestureButton::Secondary)).count == 0,
			"secondary Up does not repeat");
		config.secondaryActivation = GestureActivation::OnRelease;
		PointerGestureRecognizer secondary(config);
		secondary.Update(Input(ButtonPointerEvent::Down, 0, 7, 0, 0, GestureButton::Secondary));
		Check(secondary.Update(Input(ButtonPointerEvent::Up, 1)).count == 0, "other button Up cannot end secondary contact");
		Check(Has(secondary.Update(Input(ButtonPointerEvent::Up, 2, 7, 0, 0, GestureButton::Secondary)),
			GestureKind::SecondaryClick), "secondary release mode activates once");
	}
	void TestDoubleClick()
	{
		GestureConfig config; config.doubleClick = GestureDoubleClick::Interval; config.doubleClickInterval = 300ms;
		PointerGestureRecognizer gesture(config);
		gesture.Update(Input(ButtonPointerEvent::Down, 0));
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Up, 10)), GestureKind::Click), "first click is immediate");
		Check(!gesture.NextWake(), "double click history needs no timer wake");
		gesture.Update(Input(ButtonPointerEvent::Down, 300));
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Up, 500)), GestureKind::DoubleClick), "double interval includes exact Down boundary");
		gesture.Update(Input(ButtonPointerEvent::Down, 600)); gesture.Update(Input(ButtonPointerEvent::Up, 610));
		gesture.Update(Input(ButtonPointerEvent::Down, 901));
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Up, 902)), GestureKind::Click), "double interval plus one is single click");
		gesture.Update(Input(ButtonPointerEvent::Down, 910, 8));
		Check(Has(gesture.Update(Input(ButtonPointerEvent::Up, 911, 8)), GestureKind::Click, 8), "double requires same identity");
		config.doubleClick = GestureDoubleClick::Native;
		PointerGestureRecognizer native(config);
		native.Update(Input(ButtonPointerEvent::Down, 0)); native.Update(Input(ButtonPointerEvent::Up, 1));
		native.Update(Input(ButtonPointerEvent::Down, 5000, 0, 0, 0, GestureButton::Primary, true));
		native.Update(Input(ButtonPointerEvent::Move, 5001, 0));
		Check(Has(native.Update(Input(ButtonPointerEvent::Up, 5002, 0)), GestureKind::DoubleClick),
			"native continuation keeps first button despite animated hit displacement");
		native.Update(Input(ButtonPointerEvent::Down, 6000)); native.Update(Input(ButtonPointerEvent::Cancel, 6001));
		native.Update(Input(ButtonPointerEvent::Down, 6002, 0, 0, 0, GestureButton::Primary, true));
		Check(Has(native.Update(Input(ButtonPointerEvent::Up, 6003, 0)), GestureKind::DoubleClick), "native mode preserves last successful identity through cancelled attempts");
	}
	void TestHold()
	{
		GestureConfig config; config.holdEnabled = true; config.distance = GestureDistance::Axes;
		PointerGestureRecognizer geometry(config);
		geometry.Update(Input(ButtonPointerEvent::Down, 0));
		Check(geometry.NextWake() == At(200), "geometry first wake is ring delay");
		Check(geometry.Advance(At(199)).count == 0, "hold does not start one ms early");
		const auto start = geometry.Advance(At(200));
		Check(Has(start, GestureKind::LongPressStarted) && start.nextWake == At(1000), "hold starts at exact delay and schedules completion");
		Check(geometry.Advance(At(999)).count == 0, "hold does not complete one ms early");
		const auto done = geometry.Advance(At(1000));
		Check(Has(done, GestureKind::LongPressCompleted) && !done.nextWake, "hold completes exactly once at total deadline");
		Check(geometry.Advance(At(1001)).count == 0 && geometry.Update(Input(ButtonPointerEvent::Up, 1002)).count == 0,
			"completed hold consumes release click");
		geometry.Update(Input(ButtonPointerEvent::Down, 2000));
		const auto late = geometry.Update(Input(ButtonPointerEvent::Up, 3000));
		Check(late.count == 2 && Has(late, GestureKind::LongPressStarted) && Has(late, GestureKind::LongPressCompleted),
			"Up catches up both missed geometry deadlines");
		geometry.Update(Input(ButtonPointerEvent::Down, 4000));
		geometry.Update(Input(ButtonPointerEvent::Move, 4100, 7, 5, 5));
		Check(geometry.NextWake() == At(4200), "axis threshold allows diagonal equality");
		Check(Has(geometry.Update(Input(ButtonPointerEvent::Move, 4101, 7, 5.01, 0)), GestureKind::Cancelled)
			&& !geometry.NextWake(), "axis excess cancels hold without restart");
		Check(Has(geometry.Update(Input(ButtonPointerEvent::Up, 4102)), GestureKind::Click), "early movement cancels hold but preserves short click");
		geometry.Update(Input(ButtonPointerEvent::Down, 5000));
		geometry.Update(Input(ButtonPointerEvent::Move, 5200, 7, 6));
		Check(geometry.Update(Input(ButtonPointerEvent::Up, 5201)).count == 0, "movement at ring delay consumes short click");
		config.holdDelay = 500ms; config.holdDuration = 1500ms;
		config.movePolicy = GestureMovePolicy::RestartHold; config.distance = GestureDistance::Euclidean;
		config.cancelOnHitExit = false; config.consumeClickOnHoldStart = false; config.advanceHoldOnRelease = false;
		PointerGestureRecognizer picker(config);
		picker.Update(Input(ButtonPointerEvent::Down, 0));
		picker.Update(Input(ButtonPointerEvent::Move, 100, 0, 3, 4));
		Check(picker.NextWake() == At(500), "euclidean threshold includes exact distance five");
		Check(Has(picker.Update(Input(ButtonPointerEvent::Move, 500, 0, 4, 4)), GestureKind::Cancelled)
			&& picker.NextWake() == At(1000), "picker movement at deadline resets before locking");
		Check(picker.Advance(At(999)).count == 0 && Has(picker.Advance(At(1000)), GestureKind::LongPressStarted), "picker restart delay boundary");
		Check(picker.Advance(At(2499)).count == 0 && Has(picker.Advance(At(2500)), GestureKind::LongPressCompleted), "picker restart completion boundary");
		Check(picker.Update(Input(ButtonPointerEvent::Move, 2501, 0, 50)).count == 0 && !picker.NextWake(), "locked picker ignores subsequent movement");
		Check(Has(picker.Update(Input(ButtonPointerEvent::Up, 2502, 0)), GestureKind::Click), "picker lock preserves release submission");
		picker.Update(Input(ButtonPointerEvent::Down, 3000));
		const auto up = picker.Update(Input(ButtonPointerEvent::Up, 5000));
		Check(up.count == 1 && Has(up, GestureKind::Click), "picker Up does not synthesize unsampled lock");
	}
	void TestCancelAndLeave()
	{
		GestureConfig config; config.holdEnabled = true;
		for (const auto kind : {ButtonPointerEvent::Cancel, ButtonPointerEvent::Leave})
		{
			PointerGestureRecognizer gesture(config); gesture.Update(Input(ButtonPointerEvent::Down, 0));
			Check(Has(gesture.Update(Input(kind, 200)), GestureKind::Cancelled), "cancel or leave precedes same-time deadline");
			Check(!gesture.NextWake() && gesture.Advance(At(1000)).count == 0
				&& gesture.Update(Input(ButtonPointerEvent::Up, 1001)).count == 0, "terminal event removes all pending hold and click work");
		}
	}
	void TestCoroutineButtonMapping()
	{
		// 协程把等待主键期间的次键消息映射成 Move，来源已归一化，触摸/鼠标共用相同序列。
		PointerGestureRecognizer gesture;
		ButtonPointerState legacy;
		bool equivalent = true;
		for (const auto input : {Input(ButtonPointerEvent::Down, 0), Input(ButtonPointerEvent::Move, 1, 7, 0, 0, GestureButton::Secondary),
			Input(ButtonPointerEvent::Move, 2), Input(ButtonPointerEvent::Up, 3),
			Input(ButtonPointerEvent::Down, 4), Input(ButtonPointerEvent::Move, 5, 0), Input(ButtonPointerEvent::Move, 6), Input(ButtonPointerEvent::Up, 7),
			Input(ButtonPointerEvent::Down, 8), Input(ButtonPointerEvent::Cancel, 9), Input(ButtonPointerEvent::Up, 10)})
		{
			const auto old = legacy.Update(input.kind, input.hit);
			equivalent &= Has(gesture.Update(input), GestureKind::Click) == (old.activate == 7);
		}
		Check(equivalent, "coroutine click mapping matches pointer state through secondary messages exit reentry and cancel");
		GestureConfig config; config.doubleClick = GestureDoubleClick::Native;
		PointerGestureRecognizer native(config);
		native.Update(Input(ButtonPointerEvent::Down, 0)); native.Update(Input(ButtonPointerEvent::Up, 1));
		native.Update(Input(ButtonPointerEvent::Down, 2));
		InteractionMailbox<GesturePointerInput, 2> mailbox;
		const auto separate = [](const GesturePointerInput&, const GesturePointerInput&) { return false; };
		mailbox.Push(Input(ButtonPointerEvent::Move, 3), separate); mailbox.Push(Input(ButtonPointerEvent::Move, 4), separate);
		Check(!mailbox.Push(Input(ButtonPointerEvent::Up, 5), separate) && mailbox.ConsumeOverflow(), "mailbox overflow enters cancellation barrier");
		native.Update(Input(ButtonPointerEvent::Cancel, 6));
		Check(!Has(native.Update(Input(ButtonPointerEvent::Up, 7)), GestureKind::Click), "overflow cancel cannot activate queued or late Up");
		for (const int down : {10, 10000})
		{
			native.Update(Input(ButtonPointerEvent::Down, down));
			Check(Has(native.Update(Input(ButtonPointerEvent::Up, down+1)), GestureKind::Click), "native mode never infers double from time interval");
		}
		native.Update(Input(ButtonPointerEvent::Down, 20000, 0, 0, 0, GestureButton::Primary, true));
		Check(Has(native.Update(Input(ButtonPointerEvent::Up, 20001, 0)), GestureKind::DoubleClick), "native flag alone continues last accepted button");
	}
	void TestActivationFeedback()
	{
		// 激活反馈：线程局部作用域可嵌套、析构恢复外层；未绑定（含其他线程）为空操作。
		struct Counter { int count = 0; };
		const auto sink = [](Counter& counter)
		{ return ActivationFeedbackSink{ &counter, [](void* context) noexcept { ++static_cast<Counter*>(context)->count; } }; };
		Counter outer, inner;
		NotifyActivation();
		{
			ActivationFeedbackScope outerScope(sink(outer));
			NotifyActivation();
			{ ActivationFeedbackScope innerScope(sink(inner)); NotifyActivation(); }
			NotifyActivation();
			std::thread([] { NotifyActivation(); }).join();
		}
		NotifyActivation();
		Check(outer.count == 2 && inner.count == 1, "activation scope nests, restores outer sink and stays thread local");

		Counter hits;
		ActivationFeedbackScope scope(sink(hits));
		ButtonPointerState button;
		button.Update(ButtonPointerEvent::Down, 7);
		Check(hits.count == 0 && button.Update(ButtonPointerEvent::Up, 7).activate == 7 && hits.count == 1,
			"button state notifies once on same-hit Up");
		button.Update(ButtonPointerEvent::Down, 7); button.Update(ButtonPointerEvent::Move, 8); button.Update(ButtonPointerEvent::Up, 7);
		button.Update(ButtonPointerEvent::Down, 7); button.Update(ButtonPointerEvent::Up, 8);
		button.Update(ButtonPointerEvent::Down, 7); button.Update(ButtonPointerEvent::Cancel, 7); button.Update(ButtonPointerEvent::Up, 7);
		button.Update(ButtonPointerEvent::Down, 7); button.Update(ButtonPointerEvent::Leave, 7); button.Update(ButtonPointerEvent::Up, 7);
		Check(hits.count == 1, "button drag-out, cancel and leave do not notify");

		hits.count = 0;
		PointerGestureRecognizer release;
		release.Update(Input(ButtonPointerEvent::Down, 0));
		Check(hits.count == 0, "release activation does not notify on Down");
		release.Update(Input(ButtonPointerEvent::Up, 1));
		Check(hits.count == 1, "release activation notifies on Up");
		GestureConfig config; config.activation = GestureActivation::OnPress;
		PointerGestureRecognizer press(config);
		press.Update(Input(ButtonPointerEvent::Down, 0));
		Check(hits.count == 2, "press activation notifies on Down");
		press.Update(Input(ButtonPointerEvent::Up, 1));
		Check(hits.count == 2, "press activation Up does not notify again");
		config = {}; config.doubleClick = GestureDoubleClick::Interval;
		PointerGestureRecognizer twice(config);
		twice.Update(Input(ButtonPointerEvent::Down, 0)); twice.Update(Input(ButtonPointerEvent::Up, 1));
		twice.Update(Input(ButtonPointerEvent::Down, 2));
		Check(Has(twice.Update(Input(ButtonPointerEvent::Up, 3)), GestureKind::DoubleClick) && hits.count == 4,
			"primary double click notifies");

		hits.count = 0;
		config = {}; config.holdEnabled = true;
		PointerGestureRecognizer hold(config);
		hold.Update(Input(ButtonPointerEvent::Down, 0));
		const auto held = hold.Advance(At(1000));
		hold.Update(Input(ButtonPointerEvent::Up, 1001));
		Check(Has(held, GestureKind::LongPressStarted) && Has(held, GestureKind::LongPressCompleted) && hits.count == 0,
			"long press start and completion do not notify automatically");
		PointerGestureRecognizer secondary;
		secondary.Update(Input(ButtonPointerEvent::Down, 0, 7, 0, 0, GestureButton::Secondary));
		secondary.Update(Input(ButtonPointerEvent::Up, 1, 7, 0, 0, GestureButton::Secondary));
		config.secondaryActivation = GestureActivation::OnRelease;
		PointerGestureRecognizer secondaryRelease(config);
		secondaryRelease.Update(Input(ButtonPointerEvent::Down, 0, 7, 0, 0, GestureButton::Secondary));
		secondaryRelease.Update(Input(ButtonPointerEvent::Up, 1, 7, 0, 0, GestureButton::Secondary));
		Check(hits.count == 0, "secondary clicks do not notify");
		for (const auto kind : {ButtonPointerEvent::Cancel, ButtonPointerEvent::Leave})
		{
			PointerGestureRecognizer cancelled;
			cancelled.Update(Input(ButtonPointerEvent::Down, 0)); cancelled.Update(Input(kind, 1));
			cancelled.Update(Input(ButtonPointerEvent::Up, 2));
		}
		Check(hits.count == 0, "cancelled or left gestures do not notify");
	}

	// ---- 悬停/按压对账（B1）----
	const char* LeaveName(HoverLeave mode)
	{
		return mode == HoverLeave::Fade ? "fade" : mode == HoverLeave::Immediate ? "immediate" : "continue";
	}
	enum class FeedbackAction { Enter, LeaveFade, LeaveImmediate, LeaveContinue, PressOn, PressOff, LeaveContinuePress };
	// 记录操作的假视觉：悬停操作逐条记录；按下只看最终视觉（SetButtonPressedVisual 幂等）。
	struct HoverRecorder
	{
		std::vector<std::string> log;
		bool pressed = false;
		int pressCalls = 0;
		void Enter() { log.emplace_back("enter"); }
		void Leave(HoverLeave mode) { log.emplace_back(LeaveName(mode)); }
		void Press(bool value) { pressed = value; ++pressCalls; }
	};
	// 参照模型：旧闭包合并队列——按身份合并，悬停槽与按下槽各保留最后一条，帧前执行。
	struct LegacyFeedbackQueue
	{
		std::optional<std::string> hover;
		std::optional<bool> press;
		void Push(FeedbackAction action)
		{
			switch (action)
			{
			case FeedbackAction::Enter: hover = "enter"; break;
			case FeedbackAction::LeaveFade: hover = "fade"; break;
			case FeedbackAction::LeaveImmediate: hover = "immediate"; break;
			case FeedbackAction::LeaveContinue: hover = "continue"; break;
			case FeedbackAction::PressOn: press = true; break;
			case FeedbackAction::PressOff: press = false; break;
			// 旧按下续接：StopHover(immediate, preserve) 后 SetButtonPressed(true)。
			case FeedbackAction::LeaveContinuePress: hover = "continue"; press = true; break;
			}
		}
		void Flush(HoverRecorder& target)
		{
			if (hover) target.log.push_back(*hover);
			if (press) target.Press(*press);
			hover.reset(); press.reset();
		}
	};
	void ApplyAction(HoverPressRequest& request, FeedbackAction action)
	{
		switch (action)
		{
		case FeedbackAction::Enter: request.Enter(); break;
		case FeedbackAction::LeaveFade: request.Leave(HoverLeave::Fade); break;
		case FeedbackAction::LeaveImmediate: request.Leave(HoverLeave::Immediate); break;
		case FeedbackAction::LeaveContinue: request.Leave(HoverLeave::PressContinue); break;
		case FeedbackAction::PressOn: request.Press(true); break;
		case FeedbackAction::PressOff: request.Press(false); break;
		case FeedbackAction::LeaveContinuePress: request.LeaveAndPress(HoverLeave::PressContinue, true); break;
		}
	}
	// 逐帧比较：悬停操作序列逐条相同，按下视觉相同。
	bool MatchesLegacyQueue(const std::vector<std::vector<FeedbackAction>>& frames)
	{
		HoverPressRequest request; HoverPressReconciler reconciler; LegacyFeedbackQueue legacy;
		HoverRecorder oldVisual, newVisual;
		for (const auto& frame : frames)
		{
			for (const auto action : frame) { legacy.Push(action); ApplyAction(request, action); }
			legacy.Flush(oldVisual);
			reconciler.Reconcile(request.Read(), newVisual);
			if (oldVisual.log != newVisual.log || oldVisual.pressed != newVisual.pressed) return false;
		}
		return true;
	}
	void TestHoverPressRequestWord()
	{
		bool roundTrip = true;
		for (const std::uint64_t serial : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{0x123456789}, (std::uint64_t{1} << 60) - 1})
			for (const auto leave : {HoverLeave::Fade, HoverLeave::Immediate, HoverLeave::PressContinue})
				for (const bool hovered : {false, true})
					for (const bool pressed : {false, true})
					{
						const HoverPressState state{serial, hovered, leave, pressed};
						roundTrip &= HoverPressRequest::Unpack(HoverPressRequest::Pack(state)) == state;
					}
		Check(roundTrip, "hover request word packs serial leave hovered and pressed losslessly");
		HoverPressRequest request;
		Check(request.Read() == HoverPressState{}, "new hover request is unrequested");
		request.Enter();
		const auto entered = request.Read();
		Check(entered.serial != 0 && entered.hovered && !entered.pressed, "enter takes a serial and marks hovered");
		request.Press(true);
		const auto pressed = request.Read();
		Check(pressed.serial == entered.serial && pressed.hovered && pressed.pressed, "press changes only the pressed bit");
		request.Leave(HoverLeave::Immediate);
		const auto left = request.Read();
		Check(left.serial > pressed.serial && !left.hovered && left.leave == HoverLeave::Immediate && left.pressed,
			"leave takes a newer serial records mode and keeps pressed bit");
		HoverPressRequest other; other.Enter();
		Check(other.Read().serial > left.serial, "hover serial is process-wide monotonic across requests");
		HoverPressRequest copied(request), assigned; assigned = request;
		request.Enter(); request.Press(false);
		Check(copied.Read() == left && assigned.Read() == left, "copying a hover request snapshots its value");
		HoverPressRequest target; target.Assign(left);
		Check(target.Read() == left, "assign copies an external snapshot verbatim");
		HoverPressRequest contact; contact.Enter();
		const auto before = contact.Read();
		HoverPressReconciler reconciler; HoverRecorder visual;
		reconciler.Reconcile(before, visual);
		contact.LeaveAndPress(HoverLeave::PressContinue, true);
		const auto after = contact.Read();
		Check(after.serial > before.serial && !after.hovered && after.leave == HoverLeave::PressContinue && after.pressed,
			"leave and press writes leave mode and pressed bit with one serial");
		visual.log.clear();
		reconciler.Reconcile(after, visual);
		Check(visual.log == std::vector<std::string>{"continue"} && visual.pressed && visual.pressCalls == 1,
			"press continuation reconciles leave and press in the same frame");
		// 并发：两个写者交替写“续接+按下”与“淡出+松开”，读者不得读到撕裂组合或序号倒退。
		HoverPressRequest shared;
		std::atomic<bool> stop{false};
		std::atomic<int> torn{0}, backwards{0};
		std::thread reader([&]
			{
				std::uint64_t last = 0;
				while (!stop.load(std::memory_order_acquire))
				{
					const auto state = shared.Read();
					if ((state.leave == HoverLeave::PressContinue) != state.pressed) ++torn;
					if (state.serial < last) ++backwards;
					last = state.serial;
				}
			});
		auto writer = [&]
			{
				for (int i = 0; i < 20000; ++i)
					shared.LeaveAndPress(i % 2 ? HoverLeave::Fade : HoverLeave::PressContinue, i % 2 == 0);
			};
		std::thread first(writer), second(writer);
		first.join(); second.join();
		stop.store(true, std::memory_order_release); reader.join();
		Check(torn.load() == 0, "concurrent hover request reads are never torn");
		Check(backwards.load() == 0, "concurrent hover request serial never moves backwards");
	}
	void TestHoverPressReconciler()
	{
		using A = FeedbackAction;
		Check(MatchesLegacyQueue({{A::Enter}, {}, {A::LeaveFade}}), "reconciler enter then fade matches legacy queue");
		Check(MatchesLegacyQueue({{A::Enter}, {A::LeaveImmediate}}), "reconciler immediate leave matches legacy queue");
		Check(MatchesLegacyQueue({{A::Enter}, {A::LeaveContinue, A::PressOn}, {A::PressOff}}), "reconciler press continuation matches legacy queue");
		Check(MatchesLegacyQueue({{A::Enter}, {A::LeaveFade, A::Enter}}), "same-frame leave then enter replays only enter");
		Check(MatchesLegacyQueue({{A::Enter}, {A::LeaveFade}, {A::LeaveImmediate}}), "immediate leave after fade is executed");
		Check(MatchesLegacyQueue({{A::Enter}, {A::LeaveFade, A::LeaveImmediate}}), "same-frame fade then immediate executes immediate");
		Check(MatchesLegacyQueue({{A::Enter, A::LeaveFade}}), "same-frame enter then leave executes leave");
		Check(MatchesLegacyQueue({{A::PressOn}, {A::PressOff}, {A::PressOn, A::PressOff}, {A::PressOff, A::PressOn}}), "press toggles match legacy press slot");
		Check(MatchesLegacyQueue({{A::Enter}, {A::LeaveContinuePress}, {A::PressOff, A::Enter}}), "atomic leave and press matches legacy pair");
		Check(MatchesLegacyQueue({{A::Enter}, {A::Enter}}), "repeated enter restarts hover like legacy queue");
		// 随机脚本：每帧 0–3 个动作，逐帧对照旧队列。
		std::uint32_t seed = 0x5eedu;
		auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
		bool random = true;
		for (int script = 0; script < 300 && random; ++script)
		{
			std::vector<std::vector<FeedbackAction>> frames(24);
			for (auto& frame : frames)
				for (std::uint32_t n = next() % 4; n; --n) frame.push_back(static_cast<FeedbackAction>(next() % 7));
			random &= MatchesLegacyQueue(frames);
		}
		Check(random, "random hover scripts match legacy per-identity last-operation queue");
		HoverPressRequest request; HoverPressReconciler reconciler; HoverRecorder first;
		request.Enter(); request.Press(true);
		reconciler.Reconcile(request, first);
		HoverRecorder idle; reconciler.Reconcile(request, idle);
		Check(idle.log.empty() && idle.pressCalls == 0, "unchanged request performs no operation");
		reconciler.Forget();
		HoverRecorder replay; reconciler.Reconcile(request, replay);
		Check(replay.log == std::vector<std::string>{"enter"} && replay.pressed && replay.pressCalls == 1,
			"forget replays last hover operation and pressed state");
		request.Leave(HoverLeave::Fade); request.Press(false);
		reconciler.Forget();
		HoverRecorder released; reconciler.Reconcile(request, released);
		Check(released.log == std::vector<std::string>{"fade"} && released.pressCalls == 0,
			"forget replay of a released control only repeats its leave");
		HoverPressReconciler fresh; HoverRecorder none;
		Check(!fresh.Reconcile(HoverPressRequest{}, none) && none.log.empty() && none.pressCalls == 0,
			"unrequested control performs no operation");
	}
	struct TargetRecorder
	{
		std::vector<std::string> log;
		void Enter(int key) { log.push_back("enter" + std::to_string(key)); }
		void Leave(int key) { log.push_back("leave" + std::to_string(key)); }
	};
	struct GatedTargetRecorder : TargetRecorder
	{
		std::vector<bool> allowed;
		bool Hoverable(int key) const { return allowed[static_cast<std::size_t>(key)]; }
	};
	struct PressRecorder
	{
		std::vector<std::string> log;
		void Press(int key, bool value) { log.push_back("press" + std::to_string(key) + (value ? "+" : "-")); }
	};
	struct PressBeginRecorder : PressRecorder
	{
		void PressBegin(int key) { log.push_back("begin" + std::to_string(key)); }
	};
	using Log = std::vector<std::string>;
	void TestHoverTargetReconciler()
	{
		HoverTargetReconciler<int> list(-1); TargetRecorder ops;
		list.Reconcile(2, ops); list.Reconcile(2, ops);
		Check(ops.log == Log{"enter2"}, "target reconciler enters once");
		ops.log.clear(); list.Reconcile(5, ops);
		Check(ops.log == Log{"leave2", "enter5"} && list.Applied() == 5, "target switch leaves old before entering new");
		ops.log.clear(); list.Reconcile(-1, ops);
		Check(ops.log == Log{"leave5"} && list.Applied() == -1, "target cleared leaves applied");
		// Hoverable 门控：不可悬停期间每帧离开，恢复后不补进入（构造提示原语义）。
		HoverTargetReconciler<int> gated(-1); GatedTargetRecorder g; g.allowed = {true, true, true};
		gated.Reconcile(1, g); g.log.clear();
		g.allowed[1] = false; gated.Reconcile(1, g); gated.Reconcile(1, g);
		Check(g.log == Log{"leave1", "leave1"} && gated.Applied() == 1, "non-hoverable applied target leaves every frame");
		g.log.clear(); g.allowed[1] = true; gated.Reconcile(1, g);
		Check(g.log.empty(), "restored hoverable target is not re-entered");
		g.log.clear(); g.allowed[0] = false; gated.Reconcile(0, g);
		Check(g.log == Log{"leave1"} && gated.Applied() == 0, "non-hoverable request is recorded without enter");
		g.log.clear(); g.allowed[0] = true; gated.Reconcile(0, g);
		Check(g.log.empty(), "request that becomes hoverable later is not entered");
		// 构造提示原代码与 Prepare/Commit、Reconcile 逐帧对照（随机）。
		std::uint32_t seed = 0xc0ffeeu;
		auto next = [&] { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
		constexpr int Count = 4;
		int legacyApplied = -1;
		HoverTargetReconciler<int> planned(-1), reconciled(-1);
		bool prepareMatches = true, reconcileMatches = true;
		for (int frame = 0; frame < 4000; ++frame)
		{
			const int hoverTarget = static_cast<int>(next() % (Count + 1)) - 1;
			bool enabled[Count], wanted[Count];
			for (int i = 0; i < Count; ++i) { enabled[i] = next() % 4 != 0; wanted[i] = next() % 4 != 0; }
			Log legacy, prepared;
			for (int i = 0; i < Count; ++i)
			{
				const bool hover = enabled[i] && wanted[i] && hoverTarget == i;
				if (hover && legacyApplied != i) legacy.push_back("enter" + std::to_string(i));
				if (legacyApplied == i && !hover) legacy.push_back("leave" + std::to_string(i));
			}
			legacyApplied = hoverTarget >= 0 && enabled[hoverTarget] ? hoverTarget : -1;
			const int requested = hoverTarget >= 0 && enabled[hoverTarget] ? hoverTarget : -1;
			const auto plan = planned.Prepare(requested, [&](int key) { return wanted[key]; });
			for (int i = 0; i < Count; ++i)
			{
				if (plan.Enters(i)) prepared.push_back("enter" + std::to_string(i));
				if (plan.Leaves(i)) prepared.push_back("leave" + std::to_string(i));
			}
			planned.Commit(requested);
			GatedTargetRecorder r; r.allowed.assign(wanted, wanted + Count);
			reconciled.Reconcile(requested, r);
			prepareMatches &= prepared == legacy && planned.Applied() == legacyApplied;
			// Reconcile 固定先离开后进入；与按下标循环的顺序只在两个不同按钮之间不同，按集合比较。
			auto sortedLegacy = legacy; auto sortedReconciled = r.log;
			std::sort(sortedLegacy.begin(), sortedLegacy.end()); std::sort(sortedReconciled.begin(), sortedReconciled.end());
			reconcileMatches &= sortedLegacy == sortedReconciled && reconciled.Applied() == legacyApplied;
		}
		Check(prepareMatches, "prepare and commit reproduce construction prompt hover reconciliation");
		Check(reconcileMatches, "reconcile with hoverable hook equals prepare and commit");
		// Reset：条目消失后同键重新出现应重新进入；Reset(key) 只改悬停已施加值。
		HoverTargetReconciler<int> indicator(-1); TargetRecorder s;
		indicator.Reconcile(7, s); indicator.Reset(); indicator.Reconcile(7, s);
		Check(s.log == Log{"enter7", "enter7"}, "reset forgets applied target without operations");
		s.log.clear(); indicator.Reset(3); indicator.Reconcile(-1, s);
		Check(s.log == Log{"leave3"}, "reset to key makes it the applied target");
	}
	void TestHoverTargetPress()
	{
		HoverTargetReconciler<int> list(-1); PressBeginRecorder p;
		Check(list.ReconcilePress(2, p) && p.log == Log{"begin2", "press2+"}, "press begin runs before press");
		p.log.clear();
		Check(!list.ReconcilePress(2, p) && p.log.empty(), "unchanged press target performs no operation");
		Check(list.ReconcilePress(4, p) && p.log == Log{"press2-", "begin4", "press4+"}, "press switch releases old before beginning new");
		p.log.clear(); list.ReconcilePress(-1, p);
		Check(p.log == Log{"press4-"} && list.AppliedPressed() == -1, "press cleared releases applied target");
		HoverTargetReconciler<int> plain(-1); PressRecorder q;
		plain.ReconcilePress(1, q);
		Check(q.log == Log{"press1+"}, "press begin hook is optional");
		// 序号语义（翻页 Scene）：同一目标抬起再按下被同一帧消费，序号变化仍重放按下续接。
		HoverTargetReconciler<int> scene(-1); PressBeginRecorder s;
		scene.ReconcilePress(3, 10, s);
		Check(s.log == Log{"begin3", "press3+"}, "serial press begins target");
		s.log.clear();
		Check(!scene.ReconcilePress(3, 10, s) && s.log.empty(), "same press serial performs no operation");
		Check(scene.ReconcilePress(3, 11, s) && s.log == Log{"begin3", "press3+"}, "new press serial on same target replays begin without release");
		s.log.clear(); scene.ReconcilePress(-1, 12, s); scene.ReconcilePress(-1, 13, s);
		Check(s.log == Log{"press3-"}, "serial press release runs once");
		scene.ReconcilePress(5, 14, s); scene.Reset(); s.log.clear(); scene.ReconcilePress(5, 14, s);
		Check(s.log == Log{"begin5", "press5+"}, "reset forgets applied press target");
	}
}

int RunUi3GestureTests()
{
	TestActivation(); TestDoubleClick(); TestHold(); TestCancelAndLeave(); TestCoroutineButtonMapping(); TestActivationFeedback();
	TestHoverPressRequestWord(); TestHoverPressReconciler(); TestHoverTargetReconciler(); TestHoverTargetPress();
	return failures;
}

INKEYS_SUITE("gesture", "[pure][ui3]", RunUi3GestureTests);
