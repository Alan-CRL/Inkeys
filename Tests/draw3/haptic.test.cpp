#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "../support/Record.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h"
#include <iostream>
#include <string_view>
#include <thread>

import Inkeys.Drawing.Draw3.haptic_feedback;
import Inkeys.UI.Bar.Haptics;

int RunDraw3HapticTests()
{
	using namespace Inkeys::Drawing::Draw3;
	namespace BH = Inkeys::UI::Bar::Haptics;
	int failures = RunPenHapticBackendTests();
	auto check = [&](bool result, const char* name, std::source_location where = std::source_location::current())
	{ (void)Inkeys::Testing::Record(result, name, where); if (!result) { ++failures; std::cerr << "FAILED pen haptics: " << name << '\n'; } };
	check(ResolveContinuousHapticFeedback(HapticToolFeedback::Pen) == HapticContinuousFeedback::InkContinuous &&
		ResolveContinuousHapticFeedback(HapticToolFeedback::Highlighter) == HapticContinuousFeedback::ChiselMarkerContinuous &&
		ResolveContinuousHapticFeedback(HapticToolFeedback::Eraser) == HapticContinuousFeedback::EraserContinuous,
		"production tool waveforms");
	check(Haptics::ContinuousAllowed(false, true, false, false, false, false), "eligible continuous pen");
	for (unsigned boundary = 0; boundary < 6; ++boundary)
	{
		check(!Haptics::ContinuousAllowed(boundary == 0, boundary != 1,
			boundary == 2, boundary == 3, boundary == 4, boundary == 5),
			"selection/hidden/admission/quarantine/pan/suppression stops preset");
	}
	check(!Haptics::CanvasBindingInvalid(false, true, false, false),
		"canvas leave/selection/reset does not detach independent UI feedback");
	check(Haptics::CanvasBindingInvalid(true, true, true, true) &&
		Haptics::CanvasBindingInvalid(true, false, false, true) &&
		Haptics::CanvasBindingInvalid(true, false, true, false) &&
		!Haptics::CanvasBindingInvalid(true, false, true, true),
		"canvas binding still ends on leave, admission or range invalidation");
	for (unsigned token = 0; token <= BH::SlotCount; ++token)
		for (unsigned flags = 0; flags < 4; ++flags)
		{
			const auto marker = BH::Marker(token, flags & 1, flags & 2);
			check(BH::IsMarker(WM_LBUTTONDOWN, marker) && BH::Token(WM_LBUTTONUP, marker) == token &&
				((marker - BH::MarkerBase) & 3) == static_cast<int>(flags), "marker preserves source/cancel/screen");
			check(!BH::IsMarker(WM_MOUSEWHEEL, marker) && !BH::IsMarker(WM_MOUSEHWHEEL, marker) &&
				!BH::IsMarker(WM_KEYDOWN, marker), "wheel and union data never become contact tokens");
			check(BH::Token(WM_MOUSEMOVE, BH::Marker(BH::Token(WM_MOUSEMOVE, marker), flags & 1, false)) == token,
				"screen normalization and Seek preserve token");
		}
	for (const auto message : { WM_LBUTTONDOWN, WM_LBUTTONUP, WM_MOUSEMOVE })
		check(!BH::IsMarker(message, 0) && !BH::IsMarker(message, -1) &&
			!BH::IsMarker(message, 32767) && !BH::IsMarker(message, static_cast<short>(BH::Marker(BH::SlotCount, true, true) + 1)),
			"ordinary mouse data and marker upper bound never become touch metadata");
	Haptics::ClickMailbox mailbox;
	mailbox.Start();
	Haptics::Context context{ mailbox.Run(), 9 };
	BH::PointerSample sample{ 11, 33, reinterpret_cast<HANDLE>(44), {10,20}, 100 };
	TOUCHINPUT touch{};
	touch.dwID = 7; // 不把 TOUCHINPUT ID 当 Pointer ID。
	touch.hSource = sample.device;
	touch.dwTime = sample.time;
	touch.dwMask = TOUCHINPUTMASKF_TIMEFROMSYSTEM;
	touch.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_DOWN;
	BH::ContactTokens tokens;
	tokens.Observe(WM_POINTERDOWN, sample, context, 1000);
	const auto wire = tokens.BindDown(touch, sample.point, 1001);
	check(wire != 0, "strict same source/time/point associates independent touch ID");
	tokens.Enqueued(wire);
	auto down = tokens.Dequeued(wire);
	sample.time = touch.dwTime = 101;
	touch.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_UP;
	tokens.Observe(WM_POINTERUP, sample, context, 1010);
	check(tokens.Touch(wire, touch, sample.point, true) == wire, "matching Pen Up seals contact");
	tokens.Enqueued(wire);
	auto up = tokens.Dequeued(wire);
	check(down && down == up, "Down/Up carry the same contact credential");
	const char* rejection = nullptr;
	check(!mailbox.Publish(down, context, 1011, &rejection) && std::string_view(rejection) == "not_activated",
		"released but not activated source is rejected");
	check(BH::Activate(down, 1010) &&
		mailbox.Publish(down, context, 1011) &&
		!mailbox.Publish(down, context, 1012, &rejection) &&
		std::string_view(rejection) == "duplicate", "duplicate click reports its rejection");
	check(mailbox.Take(context, 1012) == down && !mailbox.Take(context, 1012), "one owner consumption");
	check(!down->Current({context.run, context.canvas + 1}, 1012), "newer canvas presence rejects old Bar click");
	check(!down->Current(context, 1261), "UI stall expires click without changing operation");
	tokens.Invalidate(sample.id);
	check(!down->Current(context, 1012), "leave/cancel invalidates already consumed source");
	// 队列和按下 session 分别持有旧代际；短 token 不得提前复用。
	tokens.Enqueued(wire);
	sample.time = touch.dwTime = 102;
	tokens.Observe(WM_POINTERDOWN, sample, context, 1020);
	const auto second = tokens.BindDown(touch, sample.point, 1021);
	check(second && second != wire && tokens.Dequeued(wire) == down, "queued tombstone cannot alias new pointer lifetime");
	tokens.Enqueued(second);
	auto held = tokens.Dequeued(second);
	tokens.Invalidate();
	tokens.Cleared();
	sample.time = touch.dwTime = 103;
	tokens.Observe(WM_POINTERDOWN, sample, context, 1030);
	check(held && tokens.BindDown(touch, sample.point, 1031) != second, "held press keeps slot after queue clear");

	// 窗口线程先收到 Up/Leave 时，业务与绘制线程仍可稍后确认这次点击。
	for (const bool leaveBeforeTouchUp : { false, true })
	{
		BH::ContactTokens tracker;
		Haptics::ClickMailbox clicks;
		clicks.Start();
		const auto current = Haptics::ButtonContext(clicks.Run());
		auto pointer = sample;
		auto input = touch;
		input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_DOWN;
		tracker.Observe(WM_POINTERDOWN, pointer, current, 2000);
		const auto token = tracker.BindDown(input, pointer.point, 2001);
		const auto press = tracker.Hold(token);
		++pointer.time; input.dwTime = pointer.time;
		input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_UP;
		tracker.Observe(WM_POINTERUP, pointer, current, 2010);
		if (leaveBeforeTouchUp) check(tracker.Invalidate(pointer.id, true) == 0, "leave preserves completed pointer before Touch Up");
		check(tracker.Touch(token, input, pointer.point, true) == token, "Touch Up remains strictly matched after pointer leave");
		check(press == tracker.Hold(token) && BH::Activate(press, 2010) &&
			clicks.Publish(press, current, 2011),
			"completed click publishes after leave");
		check(tracker.Invalidate(pointer.id, true) == 0 && clicks.Take(current, 2012) == press &&
			!clicks.Publish(press, current, 2012) && !press->Current(current, 2261),
			"leave preserves pending click without bypassing consumption, duplication or expiry");
	}
	for (unsigned failure = 0; failure < 5; ++failure)
	{
		BH::ContactTokens tracker;
		auto pointer = sample;
		auto input = touch;
		input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_DOWN;
		tracker.Observe(WM_POINTERDOWN, pointer, context, 2000);
		const auto token = tracker.BindDown(input, pointer.point, 2001);
		const auto press = tracker.Hold(token);
		if (failure == 0) check(tracker.Invalidate(pointer.id, true) == 1, "leave during contact still cancels");
		++pointer.time; input.dwTime = pointer.time;
		input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_UP;
		tracker.Observe(WM_POINTERUP, pointer, context, 2010);
		tracker.Invalidate(pointer.id, true);
		if (failure == 1) tracker.Invalidate(pointer.id); // 捕获变化、隐藏和显式取消不保留完成凭据。
		if (failure == 2) tracker.Cancel(token);
		if (failure == 3) ++input.dwTime;
		if (failure == 4)
		{
			++pointer.time;
			tracker.Observe(WM_POINTERDOWN, pointer, context, 2011);
		}
		check(!tracker.Touch(token, input, pointer.point, true) && press &&
			!BH::Activate(press, 2011) && !mailbox.Publish(press, context, 2012),
			"leave preservation cannot revive incomplete, cancelled, mismatched or reused contact");
	}
	// 按下即执行/长按成功后已激活：普通终态关联失败与普通 Leave 不撤销已激活反馈，真实取消仍撤销。
	for (unsigned terminal = 0; terminal < 4; ++terminal)
	{
		BH::ContactTokens tracker;
		auto pointer = sample;
		auto input = touch;
		input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_DOWN;
		tracker.Observe(WM_POINTERDOWN, pointer, context, 2000);
		const auto token = tracker.BindDown(input, pointer.point, 2001);
		const auto press = tracker.Hold(token);
		check(token && BH::Activate(press, 2005), "press activation starts with a valid credential");
		if (terminal == 0)
		{
			++pointer.time; input.dwTime = pointer.time + 1; // Up 与 Pointer Up 时间不符
			input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_UP;
			tracker.Observe(WM_POINTERUP, pointer, context, 2010);
			check(!tracker.Touch(token, input, pointer.point, true) && press->Current(context, 2011),
				"activated credential survives an ordinary Up mismatch while that Up gets no credential");
		}
		if (terminal == 1)
			check(tracker.Invalidate(pointer.id, true) == 0 && press->Current(context, 2011),
				"activated credential survives an ordinary leave before Up");
		if (terminal == 2)
			check(tracker.Invalidate(pointer.id) == 1 && !press->Current(context, 2011),
				"real cancellation still revokes an activated credential");
		if (terminal == 3)
		{
			tracker.Cancel(token);
			check(!press->Current(context, 2011), "explicit cancel still revokes an activated credential");
		}
	}
	// 实测 Surface 的 mask=0x4 使用提供方时间；Down/Up 必须完整通过原业务凭据链。
	for (const DWORD mask : { DWORD(TOUCHINPUTMASKF_TIMEFROMSYSTEM), DWORD(TOUCHINPUTMASKF_CONTACTAREA) })
	{
		BH::ContactTokens tracker;
		auto pointer = sample;
		auto input = touch;
		input.dwMask = mask;
		input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_DOWN;
		tracker.Observe(WM_POINTERDOWN, pointer, context, 2000);
		const auto token = tracker.BindDown(input, pointer.point, 2001);
		check(token != 0, "system/provider time exact Pen Down binds");
		const auto press = tracker.Hold(token);
		++pointer.time; input.dwTime = pointer.time;
		input.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_UP;
		tracker.Observe(WM_POINTERUP, pointer, context, 2010);
		check(tracker.Touch(token, input, pointer.point, true) == token, "system/provider time exact Pen Up seals");
		const auto click = tracker.Hold(token);
		check(click == press && BH::Activate(click, 2010) && mailbox.Publish(click, context, 2011) && mailbox.Take(context, 2012) == press,
			"system/provider contact reaches accepted click mailbox");
		check(!mailbox.Publish(click, context, 2012), "provider time retains submitted de-duplication");
		check(press && !press->Current(context, 2261), "provider time retains Up expiry");
		for (unsigned failure = 0; failure < 6; ++failure)
		{
			BH::ContactTokens rejected;
			auto candidate = sample;
			auto raw = touch;
			raw.dwMask = mask;
			raw.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_DOWN;
			rejected.Observe(WM_POINTERDOWN, candidate, context, 2000);
			if (failure == 0) raw.dwFlags = TOUCHEVENTF_DOWN;
			if (failure == 1) raw.hSource = reinterpret_cast<HANDLE>(99);
			if (failure == 2) ++raw.dwTime;
			POINT point = candidate.point;
			if (failure == 3) ++point.x;
			check(!rejected.BindDown(raw, point, failure == 4 ? 2101 : failure == 5 ? 1999 : 2001),
				"provider time preserves pen/source/time/point/freshness checks");
		}
		{
			BH::ContactTokens ambiguous;
			ambiguous.Observe(WM_POINTERDOWN, sample, context, 2000);
			auto other = sample;
			++other.id;
			ambiguous.Observe(WM_POINTERDOWN, other, context, 2000);
			auto raw = touch;
			raw.dwMask = mask;
			check(!ambiguous.BindDown(raw, sample.point, 2001), "provider time ambiguous candidates rejected");
		}
		// 所有终态反例都先成功绑定 Down，确保实际检验 Up/取消失效链。
		for (unsigned failure = 0; failure < 8; ++failure)
		{
			BH::ContactTokens rejected;
			auto candidate = sample;
			auto raw = touch;
			raw.dwMask = mask;
			raw.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_DOWN;
			rejected.Observe(WM_POINTERDOWN, candidate, context, 2000);
			const auto wireToken = rejected.BindDown(raw, candidate.point, 2001);
			const auto lease = rejected.Hold(wireToken);
			check(wireToken != 0, "negative Up case starts with valid Pen Down");
			++candidate.time; raw.dwTime = candidate.time;
			raw.dwFlags = TOUCHEVENTF_PEN | TOUCHEVENTF_UP;
			if (failure != 0) rejected.Observe(WM_POINTERUP, candidate, context, 2010);
			if (failure == 1) ++raw.dwTime;
			if (failure == 2) raw.hSource = reinterpret_cast<HANDLE>(99);
			if (failure == 3) ++raw.dwID;
			if (failure == 4) raw.dwFlags = TOUCHEVENTF_UP;
			POINT point = candidate.point;
			if (failure == 5) ++point.y;
			if (failure == 6) rejected.Cancel(wireToken);
			if (failure == 7) rejected.Invalidate(candidate.id);
			check(!rejected.Touch(wireToken, raw, point, true) && lease && !BH::Activate(lease, 2010) && !lease->Current(context, 2011),
				"provider time missing/mismatched Up or cancel invalidates click");
		}
	}
	{
		BH::ContactTokens tracker;
		std::array<Haptics::Click, BH::SlotCount> leases;
		for (unsigned i = 0; i < leases.size(); ++i)
		{
			++sample.time; touch.dwTime = sample.time;
			tracker.Observe(WM_POINTERDOWN, sample, context, 3000 + i);
			const auto token = tracker.BindDown(touch, sample.point, 3000 + i);
			leases[i] = tracker.Hold(token);
		}
		++sample.time; touch.dwTime = sample.time;
		tracker.Observe(WM_POINTERDOWN, sample, context, 3010);
		check(!tracker.BindDown(touch, sample.point, 3011), "full token table only drops optional metadata");
		leases = {};
		tracker.Cleared();
		tracker.Observe(WM_POINTERDOWN, sample, context, 3020);
		check(tracker.BindDown(touch, sample.point, 3021) != 0, "drained source slots reusable");
	}
	auto source = [&](std::uint64_t now)
	{
		auto value = std::make_shared<Haptics::ClickSource>();
		value->context = context; value->pointerId = 11; value->downAt = now; value->ActivateAt(now + 1);
		return value;
	};
	{
		// 激活即震：接触仍按下也可发布与消费；抬起写 upAt 不改变有效期，有效期只看激活时刻与接触总时长。
		Haptics::ClickMailbox clicks;
		clicks.Start();
		const auto current = Haptics::ButtonContext(clicks.Run());
		auto press = std::make_shared<Haptics::ClickSource>();
		press->context = current; press->pointerId = 11; press->downAt = 7000;
		check(!clicks.Publish(press, current, 7001, &rejection) && std::string_view(rejection) == "not_activated",
			"unactivated held contact is rejected");
		check(BH::Activate(press, 7001) && BH::Activate(press, 7100) && press->ActivatedAt() == 7001,
			"first activation time is kept");
		check(clicks.Publish(press, current, 7002) && clicks.Take(current, 7003) == press,
			"activated contact publishes and is taken before release");
		press->upAt = 7200;
		check(press->Current(current, 7251) && !press->Current(current, 7252),
			"later release does not move activation lifetime");
		check(!clicks.Publish(press, current, 7010, &rejection) && std::string_view(rejection) == "duplicate",
			"second activation of the same contact is a duplicate");
		auto stale = std::make_shared<Haptics::ClickSource>();
		stale->context = current; stale->pointerId = 11; stale->downAt = 7000;
		BH::Activate(stale, 7000);
		check(!clicks.Publish(stale, current, 7251, &rejection) && std::string_view(rejection) == "expired",
			"publication more than 250ms after activation is rejected");
		auto longContact = std::make_shared<Haptics::ClickSource>();
		longContact->context = current; longContact->pointerId = 11; longContact->downAt = 7000;
		BH::Activate(longContact, 12000);
		check(clicks.Publish(longContact, current, 12000) && clicks.Take(current, 12000) == longContact &&
			!longContact->Current(current, 12001), "contact older than 5000ms is no longer current");
		auto overlong = std::make_shared<Haptics::ClickSource>();
		overlong->context = current; overlong->pointerId = 11; overlong->downAt = 7000;
		BH::Activate(overlong, 12001);
		check(!clicks.Publish(overlong, current, 12001, &rejection) && std::string_view(rejection) == "expired",
			"activation after 5000ms contact is rejected");
		check(!BH::Activate({}, 7000), "missing credential cannot activate");
	}
	std::array<Haptics::Click, 8> pending;
	for (auto& item : pending) { item = source(4000); check(mailbox.Publish(item, context, 4002), "bounded mailbox accepts free slot"); }
	check(!mailbox.Publish(source(4000), context, 4002, &rejection) &&
		std::string_view(rejection) == "mailbox_full", "full mailbox reports optional feedback rejection");
	pending[0]->RevokeHard();
	Haptics::ClickTakeDiagnostics dropped;
	check(mailbox.Take(context, 4003, &dropped) == pending[1] && dropped.dropped == 1 &&
		dropped.lastPointerId == pending[0]->pointerId &&
		std::string_view(dropped.lastReason) == "cancelled",
		"cancelled queued click reports its first discarded contact");
	mailbox.Stop();
	check(!mailbox.Take(context, 4004) && !mailbox.Publish(source(4000), context, 4004), "Host stop closes pending clicks");
	mailbox.Start();
	check(!mailbox.Publish(source(4000), {mailbox.Run(), context.canvas}, 4004), "old run cannot cross restart");
	context.run = mailbox.Run();
	check(mailbox.Publish(source(5000), context, 5002), "fresh run accepts new contact");
	check(!mailbox.Take(context, 5252, &dropped) && dropped.dropped == 1 &&
		std::string_view(dropped.lastReason) == "expired",
		"expired queued source reports its drop before backend");
	// UI 接受点切换 Selection/Laser/隐藏会改变画布范围，不能撤销自己的按钮反馈。
	Haptics::CanvasPointerMailbox canvasForButton;
	context = Haptics::ButtonContext(mailbox.Run());
	auto canvasIndependentClick = source(5800);
	check(mailbox.Publish(canvasIndependentClick, context, 5802), "UI click publishes before canvas transition");
	check(canvasForButton.Observe(11, false, true, false, 33), "prepare actual canvas range transition");
	const auto beforeCanvasReset = canvasForButton.Revision();
	canvasForButton.Reset();
	check(canvasForButton.Revision() != beforeCanvasReset && mailbox.Take(Haptics::ButtonContext(mailbox.Run()), 5803) == canvasIndependentClick &&
		canvasIndependentClick->Current(Haptics::ButtonContext(mailbox.Run()), 5803),
		"canvas transition does not cancel accepted UI feedback");
	// 禁用即时清队列并失效已取走的凭据；关闭/开启之间不能重放旧按下。
	const auto oldRun = context.run;
	auto queuedBeforeDisable = source(6000);
	auto takenBeforeDisable = source(6000);
	check(mailbox.Publish(takenBeforeDisable, context, 6002) && mailbox.Take(context, 6002) == takenBeforeDisable &&
		mailbox.Publish(queuedBeforeDisable, context, 6002), "prepare queued and in-flight preference requests");
	mailbox.SetEnabled(false);
	check(mailbox.Run() == 0 && !mailbox.Take(context, 6003) && !queuedBeforeDisable->Valid() &&
		!takenBeforeDisable->Current({mailbox.Run(), context.canvas}, 6003) &&
		!mailbox.Publish(source(6000), context, 6003, &rejection) && std::string_view(rejection) == "disabled",
		"disabled buttons reject publication and invalidate queued and in-flight clicks");
	mailbox.SetEnabled(true);
	context.run = mailbox.Run();
	check(context.run && context.run != oldRun && !mailbox.Publish(takenBeforeDisable, context, 6004) &&
		!mailbox.Take(context, 6004), "quick off/on cannot resurrect old credentials");
	check(mailbox.Publish(source(6000), context, 6004), "reenabled buttons accept fresh credentials");
	mailbox.SetEnabled(true);
	check(mailbox.Run() == context.run && mailbox.Take(context, 6004), "unchanged option preserves valid button request");
	mailbox.SetEnabled(false);
	mailbox.Stop();
	mailbox.Start();
	check(mailbox.Run() == 0, "disabled preference persists across Host restart");
	mailbox.Stop();
	mailbox.SetEnabled(true);
	check(mailbox.Run() == 0, "reenabling stopped Host cannot open publication");
	mailbox.Start();
	check(mailbox.Run() != 0, "later Host start respects enabled preference");
	{
		// 白板控件按钮凭据：按钮笔范围表增删、cursorId 唯一对照与路由 Down 准入规则。
		Haptics::ButtonPenRange range;
		const Haptics::Context button = Haptics::ButtonContext(mailbox.Run());
		const char* reason = nullptr;
		check(!range.Find(5, 0, false, &reason) && std::string_view(reason) == "not_in_range", "empty button range has no pen");
		range.Observe(41, 5);
		check(range.Find(5, 77, false, &reason) == 41 && std::string_view(reason) == "matched" && !range.Find(6, 77, false) && !range.Find(0, 41, false),
			"RTS contact maps its verified cursor to the unique in-range pen");
		auto rts = Haptics::RoutedButtonClick(range, true, 5, true, 77, false, button, 9000, &reason);
		check(rts && rts->pointerId == 41 && rts->downAt == 9000 && rts->context == button && rts->Valid() &&
			!rts->ActivatedAt() && !rts->upAt, "RTS pen Down creates an unactivated button credential");
		check(!Haptics::RoutedButtonClick(range, false, 5, true, 77, false, button, 9000, &reason) && std::string_view(reason) == "non_pen" &&
			!Haptics::RoutedButtonClick(range, true, 0, true, 77, false, button, 9000, &reason) && std::string_view(reason) == "unknown_cursor" &&
			!Haptics::RoutedButtonClick(range, true, 5, false, 77, false, button, 9000, &reason) && std::string_view(reason) == "unverified_cursor" &&
			!Haptics::RoutedButtonClick(range, true, 5, true, 77, false, Haptics::ButtonContext(0), 9000, &reason) &&
			std::string_view(reason) == "host_stopped", "mouse, touch, unknown or conflicting cursor and stopped Host have no credential");
		range.Observe(42, 5);
		check(!Haptics::RoutedButtonClick(range, true, 5, true, 77, false, button, 9000, &reason) && std::string_view(reason) == "multiple_pens",
			"two in-range pens sharing a cursor are ambiguous");
		range.Remove(42);
		range.Observe(41, 0);
		check(!range.Find(5, 77, false), "unknown cursor on update drops the stale range entry");
		range.Observe(43, 5);
		check(!Haptics::RoutedButtonClick(range, true, 5, true, 77, true, button, 9000, &reason) && std::string_view(reason) == "pointer_mismatch" &&
			Haptics::RoutedButtonClick(range, true, 5, true, 43, true, button, 9000), "Pointer backend requires pointerId == contactId");
		// 后端由当前接触决定，不读记录：同一条记录对 RTS 接触不核对接触号，对 Pointer 接触必须核对。
		check(Haptics::RoutedButtonClick(range, true, 5, true, 77, false, button, 9000) &&
			!range.Find(5, 77, true), "backend check follows the current contact, not the stored record");
		range.Observe(43, 6);
		check(!range.Find(5, 43, true) && range.Find(6, 43, true) == 43, "same pointer updates its cursor in place");
		range.Clear();
		check(!range.Find(6, 43, true), "window destruction clears the button range");
		// 满槽：第 9 支笔记不下时不得报唯一；腾出单个槽位不能证明漏记的笔已离开，表完全空或清表后才恢复。
		for (std::uint32_t id = 100; id < 108; ++id) range.Observe(id, id == 100 ? 9 : 20 + id);
		range.Observe(200, 9);
		check(!range.Find(9, 100, false, &reason) && std::string_view(reason) == "range_overflow",
			"overflowing range rejects instead of reporting a possibly missing pen as unique");
		range.Remove(107);
		check(!range.Find(9, 100, false, &reason) && std::string_view(reason) == "range_overflow",
			"removing an unrelated pen keeps overflow while the missed pen may still be in range");
		for (std::uint32_t id = 100; id < 107; ++id) range.Remove(id);
		range.Observe(100, 9);
		check(range.Find(9, 100, false) == 100, "fully emptied range clears overflow");
		range.Observe(101, 21);
		for (std::uint32_t id = 102; id < 109; ++id) range.Observe(id, 20 + id);
		range.Clear();
		range.Observe(100, 9);
		check(range.Find(9, 100, false) == 100, "clear resets overflow");
		range.Clear();
		range.Observe(41, 5);
		auto activated = Haptics::RoutedButtonClick(range, true, 5, true, 77, false, button, 9000);
		check(BH::Activate(activated, 9010) && mailbox.Publish(activated, button, 9011) && mailbox.Take(button, 9011) == activated,
			"routed credential activates and publishes once");
		auto cancelled = Haptics::RoutedButtonClick(range, true, 5, true, 77, false, button, 9100);
		cancelled->RevokeHard();
		check(!BH::Activate(cancelled, 9110) && !mailbox.Publish(cancelled, button, 9111, &reason) && std::string_view(reason) == "cancelled",
			"cancelled routed contact never publishes");
	}
	// E3：凭据状态单次原子提交（Pending / Activated / Revoked）与 W10 撤销唤醒。
	{
		Haptics::ClickSource source;
		check(source.Valid() && !source.ActivatedAt() && source.ActivateAt(100) && source.ActivatedAt() == 100 &&
			source.ActivateAt(200) && source.ActivatedAt() == 100, "first activation time is kept");
		check(!source.RevokePending() && source.Valid(), "pending-only revocation keeps an activated credential");
		check(source.RevokeHard() && !source.Valid() && source.ActivatedAt() == 100 && !source.RevokeHard(),
			"hard revocation is unconditional, keeps the activation time and reports only the first transition");
		Haptics::ClickSource pending;
		check(pending.RevokePending() && !pending.Valid() && !pending.ActivateAt(300) && !pending.ActivatedAt(),
			"a revoked pending credential never publishes an activation");
		// 并发：激活与“只撤销未激活”竞争，结果只能是“激活保留”或“撤销且从未激活”。
		unsigned activatedWins = 0, revokedWins = 0, broken = 0;
		for (unsigned round = 0; round < 2000; ++round)
		{
			Haptics::ClickSource raced;
			std::atomic_bool go = false;
			bool revoked = false;
			std::thread revoker([&] { while (!go.load(std::memory_order_acquire)) {} revoked = raced.RevokePending(); });
			go.store(true, std::memory_order_release);
			const bool activated = raced.ActivateAt(1000 + round);
			revoker.join();
			const auto snapshot = raced.Load();
			if (activated && !revoked && snapshot.state == Haptics::ClickSource::State::Activated && snapshot.activatedAt == 1000 + round) ++activatedWins;
			else if (!activated && revoked && snapshot.state == Haptics::ClickSource::State::Revoked && !snapshot.activatedAt) ++revokedWins;
			else ++broken;
		}
		check(!broken && activatedWins + revokedWins == 2000, "activation and pending-only revocation are linearizable");
		// W10：已发布的凭据被 Hard 撤销时唤醒一次；Stop 后不再回调；只撤销未激活不唤醒。
		Haptics::ClickMailbox wakeBox;
		wakeBox.Start();
		unsigned wakes = 0;
		wakeBox.SetWake([&] { ++wakes; });
		const Haptics::Context wakeContext{ wakeBox.Run(), 0 };
		auto published = std::make_shared<Haptics::ClickSource>();
		published->context = wakeContext; published->pointerId = 5; published->downAt = 500;
		check(published->ActivateAt(510) && wakeBox.Publish(published, wakeContext, 511), "wake test credential publishes");
		check(published->RevokeHard() && wakes == 1 && !published->RevokeHard() && wakes == 1, "hard revocation of a published credential wakes once");
		auto unpublished = std::make_shared<Haptics::ClickSource>();
		check(unpublished->RevokeHard() && wakes == 1, "a credential never handed to the mailbox does not wake");
		auto second = std::make_shared<Haptics::ClickSource>();
		second->context = wakeContext; second->pointerId = 6; second->downAt = 520;
		check(second->ActivateAt(530) && wakeBox.Publish(second, wakeContext, 531), "second wake credential publishes");
		wakeBox.Stop();
		check(wakes == 1, "stopping the mailbox clears the wake before revoking queued credentials");
	}
	// E3（design §10.6）：窗口级批量清理只撤销未激活凭据。
	{
		BH::ContactTokens tokens;
		const Haptics::Context windowContext{ 3, 0 };
		const BH::PointerSample first{ 71, 5, reinterpret_cast<HANDLE>(1), { 1, 1 }, 100 };
		const BH::PointerSample second{ 72, 6, reinterpret_cast<HANDLE>(2), { 2, 2 }, 100 };
		tokens.Observe(WM_POINTERDOWN, first, windowContext, 1000);
		tokens.Observe(WM_POINTERDOWN, second, windowContext, 1000);
		auto activated = tokens.Hold(1), pendingClick = tokens.Hold(2);
		check(activated && pendingClick && BH::Activate(activated, 1005), "window-level test credentials exist");
		check(tokens.InvalidatePending() == 1 && activated->Valid() && !pendingClick->Valid(),
			"window-level cleanup keeps the activated credential and revokes the pending one");
		check(tokens.Invalidate() == 1 && !activated->Valid(), "credential-level invalidation still revokes activated credentials");
	}
	// 门禁恢复补登记（实机 12-11）：关门时保留悬停范围为候选；接触未结束时保留并返回 -1，接触结束后在同一窗口重建一次；
	// 异笔落笔、取消、Leave、窗口不符都作废候选。
	{
		Haptics::CanvasPointerMailbox canvas;
		Haptics::CanvasPointerRequest request;
		check(canvas.Observe(21, false, true, false, 7, nullptr, 0x100) && canvas.Take(request), "hover range from a window");
		canvas.ResetForGate();
		check(canvas.Begin(7, 1, 1, true, false) == false && canvas.Rearm(0x100) == -1, "same pen contact keeps the candidate until it ends");
		check(canvas.End(1, 1, false) && canvas.Rearm(0x100) == 1 && canvas.Take(request) && request.pointerId == 21 && request.rearmed &&
			!request.inContact && canvas.Rearm(0x100) == 0, "candidate rebuilds one range after the contact ends");
		canvas.ResetForGate();
		check(canvas.Begin(9, 2, 1, true, false) == false && canvas.End(2, 1, false) && canvas.Rearm(0x100) == 0,
			"another pen's contact discards the candidate");
		check(canvas.Observe(22, false, true, false, 7, nullptr, 0x100), "second hover range");
		canvas.ResetForGate();
		check(canvas.Rearm(0x200) == 0 && canvas.Rearm(0x100) == 0, "candidate from another window is discarded");
		check(canvas.Observe(23, false, true, false, 7, nullptr, 0x100), "third hover range");
		canvas.ResetForGate();
		canvas.Reset();
		check(canvas.Rearm(0x100) == 0, "leave discards the candidate");
		check(canvas.Observe(24, false, true, true, 7, nullptr, 0x100), "range created by a contact message");
		canvas.ResetForGate();
		check(canvas.Rearm(0x100) == 0, "a range created by a contact message is not a candidate");
	}
	return failures;
}

INKEYS_SUITE("haptic", "[pure][draw3]", RunDraw3HapticTests);
