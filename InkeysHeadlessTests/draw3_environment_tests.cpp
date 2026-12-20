#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <cstddef>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <array>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <tuple>
#include <system_error>
#include <utility>
#include <vector>
#include <initializer_list>
#include <optional>
#include <windows.h>

#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.CanvasFrameView.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.TouchpadNavigation.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.MouseInput.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.RtsStartup.h"
#include "../Inkeys/Inkeys/UI/Bar/Bar.RoutedInput.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.EnvironmentTarget.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.Product.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.Presentation.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.PresentationLayers.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.EnvironmentTransaction.h"

import Inkeys.Window;
import Inkeys.Drawing.Draw3.canvas_command;
import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.environments;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;
import Inkeys.Drawing.Draw3.paged_ink_store;
import Inkeys.UI.UI3.SurfaceCapacity;

namespace
{
	using namespace Inkeys::Drawing::Draw3;

	InkGuid Guid(std::uint8_t value)
	{
		std::array<std::uint8_t, 16> bytes{};
		bytes.back() = value;
		return InkGuid(bytes);
	}

	struct RouteRecorder : IInputHitProvider
	{
		std::vector<RoutedContactEvent> events;
		std::vector<RoutedContactId> cancels;
		bool preserve = false;
		LONG left = 0, right = 30;
		bool PreserveTrajectory(const RoutedContactEvent&) const override { return preserve; }
		std::function<bool(POINT)> NavigationHitTest(uint64_t revision) const override
		{
			if (!revision) return {};
			return [start = left, end = right](POINT point) { return point.x >= start && point.x < end; };
		}
		std::optional<uint64_t> HitTest(PointF point, InputDeviceType, uint64_t revision) const override
		{ return revision && point.x >= left && point.x < right ? std::optional<uint64_t>(17) : std::nullopt; }
		void Deliver(const RoutedContactEvent& event) override { events.push_back(event); }
		void Cancel(const RoutedContactId& id) override { cancels.push_back(id); }
	};

	struct RouteFixture
	{
		PresentationTarget target;
		ContactInputCoordinator input;
		explicit RouteFixture(IInputHitProvider& provider)
		{
			auto& table = target.upperLayers;
			table.Ensure(Layers::LayerKind::ShapeEditor).tiles.push_back({{0, 0, 30, 30}, {32, 32}});
			table.Submit([](const auto&, bool) { return true; }, [] { return true; });
			target.inputRouter.Register(Layers::LayerKind::ShapeEditor, provider);
			target.canvasViews.front().viewport.x = 25;
		}
		bool QueueDown(unsigned id, float x, InputDeviceType device)
		{
			ContactSnapshot sample;
			sample.position = {x, 10};
			return input.PublishDown(11, id, device, sample);
		}
		ContactHandle TakeDown()
		{
			ContactRecord* record = nullptr;
			while (input.TryDequeue(record))
			{
				if (record) return {record, record->Generation()};
				input.AcknowledgeControlWake();
			}
			return {};
		}
		ContactHandle Down(unsigned id, float x, InputDeviceType device = InputDeviceType::Touch)
		{
			return QueueDown(id, x, device) ? TakeDown() : ContactHandle{};
		}
		bool Move(unsigned id, float x)
		{
			ContactSnapshot sample;
			sample.position = {x, 20};
			return input.PublishMove(11, id, sample);
		}
		bool Up(unsigned id, float x)
		{
			ContactSnapshot sample;
			sample.position = {x, 30};
			return input.PublishUp(11, id, sample);
		}
		ContactRoute Route(ContactHandle handle) { return target.inputRouter.RouteDown(target, input, handle); }
		void Drain() { target.inputRouter.Drain(input); }
	};

	bool RoutedHoverAndWithdrawnContacts()
	{
		struct Control final : RouteRecorder
		{
			bool withdrawn = false;
			std::vector<std::optional<PointF>> hover;
			void Hover(std::optional<PointF> point, uint64_t) override { hover.push_back(point); }
			bool RejectWithdrawn(PointF p) const override { return withdrawn && p.x < right; }
		};
		RouteRecorder shape;
		Control control;
		RouteFixture f(shape);
		auto& table = f.target.upperLayers;
		auto& layer = table.Ensure(Layers::LayerKind::Controls);
		layer.tiles.push_back({{0,0,30,30},{32,32}});
		f.target.inputRouter.Register(Layers::LayerKind::Controls, control);
		table.Submit([](const auto&, bool) { return true; }, [] { return true; });
		f.target.inputRouter.Hover(f.target, PointF{8,8});
		f.target.inputRouter.Hover(f.target, PointF{88,8});
		if (control.hover.size() != 2 || !control.hover.front() || control.hover.back()) return false;
		layer.tiles.clear();
		table.Submit([](const auto&, bool) { return true; }, [] { return true; });
		control.withdrawn = true;
		auto oldHit = f.Down(11, 7);
		if (!oldHit || f.Route(oldHit) != ContactRoute::Rejected || !f.Up(11, 9)) return false;
		auto canvas = f.Down(11, 80);
		if (!canvas || f.Route(canvas) != ContactRoute::Canvas || !f.Up(11, 6)) return false;
		f.input.Recycle(canvas);
		return control.events.empty() && shape.events.empty() && !f.input.DiagnosticsSnapshot().occupiedSlots;
	}

	bool RoutedShortTapAndDrag()
	{
		RouteRecorder provider;
		RouteFixture f(provider);
		auto first = f.Down(7, 4);
		if (!first || !f.Up(7, 5)) return false;
		f.input.RequestRoutedCancel(); // Up 早于失焦，消费时仍按已发布的 Down/Up 次序。
		if (f.Route(first) != ContactRoute::Claimed) return false;
		f.Drain();
		if (provider.events.size() != 2 || provider.events[0].phase != ContactPhase::Down ||
			provider.events[1].phase != ContactPhase::Up || provider.events[1].client.x != 5 ||
			provider.events[0].ticket != provider.events[1].ticket || !provider.events[0].ticket) return false;
		auto drag = f.Down(7, 8);
		if (!drag || f.Route(drag) != ContactRoute::Claimed || f.input.ContactAdmitted(drag)) return false;
		auto& table = f.target.upperLayers;
		table.layers[0]->tiles.clear();
		table.Submit([](const auto&, bool) { return true; }, [] { return true; });
		f.target.canvasViews.front().viewport.x = -30;
		if (!f.Move(7, 60) || !f.Move(7, 70) || !f.Up(7, 75)) return false;
		f.Drain();
		const auto& e = provider.events;
		return e.size() == 5 && e[2].phase == ContactPhase::Down && e[3].phase == ContactPhase::Move &&
			e[4].phase == ContactPhase::Up && e[2].ticket != e[0].ticket && e[4].ticket == e[2].ticket &&
			e[3].world.x == 95 && e[4].world.x == 100 && e[4].source == InputDeviceType::Touch &&
			e[4].revision == e[2].revision && e[4].claim == 17 && f.input.DiagnosticsSnapshot().occupiedSlots == 0;
	}

	// 同号触点分别来自两块数位板；第一指占用控件不改变后续画布指的准入。
	bool RoutedControlAndCanvasContactsKeepTheirDownOwner()
	{
		RouteRecorder shape, controls;
		RouteFixture f(shape);
		auto& table = f.target.upperLayers;
		table.Ensure(Layers::LayerKind::Controls).tiles.push_back({{0,0,30,30},{32,32}});
		table.Submit([](const auto&, bool) { return true; }, [] { return true; });
		f.target.inputRouter.Register(Layers::LayerKind::Controls, controls);
		auto control = f.Down(9, 10);
		if (!control || f.Route(control) != ContactRoute::Claimed) return false;
		ContactSnapshot sample;
		sample.position = {90,10};
		if (!f.input.PublishDown(12, 9, InputDeviceType::Touch, sample)) return false;
		auto canvas = f.TakeDown();
		if (!canvas || f.Route(canvas) != ContactRoute::Canvas || !f.input.ContactAdmitted(canvas)) return false;
		sample.position.x = 5;
		if (!f.input.PublishMove(12, 9, sample) || !f.Move(9, 80)) return false;
		f.Drain();
		ContactSnapshot writing;
		if (!f.input.TryReadSnapshot(canvas, writing) || writing.phase != ContactPhase::Move ||
			writing.position.x != 5 || controls.events.size() != 2 || controls.events.back().client.x != 80)
			return false;
		if (!f.input.PublishUp(12, 9, sample) || !f.Up(9, 90)) return false;
		f.Drain();
		f.input.Recycle(canvas);
		return controls.events.size() == 3 && controls.events.back().phase == ContactPhase::Up &&
			controls.events.back().id.contextId == 11 && controls.events.back().id.generation == control.generation &&
			shape.events.empty() && !f.target.inputRouter.ActiveClaimedCount() && !f.input.DiagnosticsSnapshot().occupiedSlots;
	}

	bool RoutedEarlyUpBeforeDequeue()
	{
		RouteRecorder provider;
		RouteFixture f(provider);
		// 同一物理 ID 已复用，两次短按的四个边沿全部早于消费者的第一次出队。
		for (float x : {3.0f, 6.0f})
			if (!f.QueueDown(21, x, InputDeviceType::Pen) || !f.Up(21, x + 1)) return false;
		auto first = f.TakeDown();
		if (!first || f.Route(first) != ContactRoute::Claimed) return false;
		auto second = f.TakeDown();
		if (!second || f.Route(second) != ContactRoute::Claimed) return false;
		const auto& e = provider.events;
		return e.size() == 4 && e[0].phase == ContactPhase::Down && e[1].phase == ContactPhase::Up &&
			e[2].phase == ContactPhase::Down && e[3].phase == ContactPhase::Up &&
			e[0].client.x == 3 && e[1].client.x == 4 && e[2].client.x == 6 && e[3].client.x == 7 &&
			e[0].id.generation != e[2].id.generation && e[2].source == InputDeviceType::Pen &&
			e[1].ticket == e[0].ticket && e[3].ticket == e[2].ticket;
	}

	bool RoutedTrajectoryRetainsInterleavedMoves()
	{
		RouteRecorder provider;
		provider.preserve = true;
		RouteFixture f(provider);
		if (!f.QueueDown(1, 1, InputDeviceType::Touch) || !f.Move(1, 2) ||
			!f.QueueDown(2, 3, InputDeviceType::Touch) || !f.Move(2, 4) ||
			!f.Move(1, 5) || !f.Move(2, 6) || !f.Up(2, 7) || !f.Up(1, 8)) return false;
		auto first = f.TakeDown();
		if (!first || f.Route(first) != ContactRoute::Claimed || provider.events.size() != 2 ||
			provider.events.back().phase != ContactPhase::Move) return false;
		auto second = f.TakeDown();
		if (!second) return false;
		std::vector<ContactNavigationEvent> pan;
		f.input.DrainNavigationHistory(pan); // 平移已消费同一批历史，路由仍保有独立的读取位置。
		f.target.inputRouter.Drain(f.input, second.record->NavigationSequence());
		if (f.Route(second) != ContactRoute::Claimed || provider.events.size() != 8 || !provider.cancels.empty()) return false;
		for (size_t i = 0; i < 8; ++i)
			if (provider.events[i].client.x != static_cast<float>(i + 1)) return false;
		auto overflow = f.Down(3, 1);
		if (!overflow || f.Route(overflow) != ContactRoute::Claimed) return false;
		for (size_t i = 0; i <= kContactNavigationHistoryCapacity; ++i)
			if (!f.Move(3, 2)) return false;
		f.Drain();
		return provider.cancels.size() == 1 && provider.cancels.front().generation == overflow.generation &&
			f.Up(3, 3) && f.input.DiagnosticsSnapshot().occupiedSlots == 0;
	}

	bool RoutedTouchCursorLifecycle()
	{
		RouteRecorder provider;
		RouteFixture f(provider);
		auto& router = f.target.inputRouter;
		const auto touch = f.Down(4, 12);
		if (!touch || f.Route(touch) != ContactRoute::Claimed) return false;
		const auto down = router.ClaimedTouchPosition(touch.generation);
		const auto downRevision = router.TouchRevision();
		const auto mouse = f.Down(5, 12, InputDeviceType::MouseLeft);
		if (!down || down->x != 12 || !mouse || f.Route(mouse) != ContactRoute::Claimed ||
			router.ClaimedTouchPosition(mouse.generation) || router.TouchRevision() != downRevision) return false;
		if (!f.Move(4, 43)) return false;
		// 真实的鼠标失捕获只取消鼠标 owner，同时滑出控件的触摸仍跟随自己的路由。
		Detail::CancelRoutedOnWindowMessage(f.input, reinterpret_cast<HWND>(1), WM_CAPTURECHANGED, 0, true);
		f.Drain();
		const auto outside = router.ClaimedTouchPosition(touch.generation);
		if (!outside || outside->x != 43 || router.TouchRevision() == downRevision || provider.cancels.size() != 1 ||
			provider.cancels.front().generation != mouse.generation || !f.Up(5, 43) || !f.Up(4, 43)) return false;
		f.Drain();
		if (router.ClaimedTouchPosition(touch.generation)) return false;
		const auto reused = f.Down(4, 20);
		if (!reused || reused.generation == touch.generation || f.Route(reused) != ContactRoute::Claimed ||
			router.ClaimedTouchPosition(touch.generation) || !router.ClaimedTouchPosition(reused.generation)) return false;
		return router.Unregister(provider, f.input) && !router.ClaimedTouchPosition(reused.generation) && f.Up(4, 20);
	}

	bool RoutedCancellationBoundaries()
	{
		RouteRecorder provider;
		RouteFixture f(provider);
		const HWND window = reinterpret_cast<HWND>(1);
		for (UINT reason : {unsigned(WM_KILLFOCUS), unsigned(WM_CAPTURECHANGED), unsigned(WM_CANCELMODE)})
		{
			auto contact = f.Down(23, 15);
			if (!contact || f.Route(contact) != ContactRoute::Claimed) return false;
			Detail::CancelRoutedOnWindowMessage(f.input, window, reason, 0);
			f.Drain();
			if (provider.cancels.empty() || provider.cancels.back().generation != contact.generation ||
				!f.input.HasQuarantinedContacts() || !f.Up(23, 3)) return false;
		}
		auto scene = f.Down(23, 15);
		if (!scene || f.Route(scene) != ContactRoute::Claimed) return false;
		f.target.inputRouter.CancelClaimed(f.input);
		return provider.cancels.size() == 4 && provider.events.size() == 4 && f.Up(23, 99) &&
			f.input.DiagnosticsSnapshot().occupiedSlots == 0;
	}

	namespace BarInput = Inkeys::UI::Bar::Input;
	namespace UiPointer = Inkeys::Input::UiPointer;

	// 白板控件按钮凭据只随认领的接触交出：各阶段共用同一凭据，Up 记录抬起时刻，取消使其失效，画布路径不保留。
	bool RoutedButtonClickFollowsClaimedContact()
	{
		RouteRecorder provider;
		RouteFixture f(provider);
		auto& router = f.target.inputRouter;
		const auto credential = [] { auto click = std::make_shared<Haptics::ClickSource>(); click->pointerId = 41; return click; };
		auto tap = credential();
		auto down = f.Down(31, 4, InputDeviceType::Pen);
		if (!down || router.RouteDown(f.target, f.input, down, false, nullptr, tap) != ContactRoute::Claimed ||
			!f.Move(31, 6) || !f.Up(31, 7)) return false;
		f.Drain();
		const auto& e = provider.events;
		if (e.size() != 3 || e[0].click != tap || e[1].click != tap || e[2].click != tap || !tap->upAt.load() || !tap->Valid())
			return false;
		auto cancelled = credential();
		auto held = f.Down(31, 5, InputDeviceType::Pen);
		if (!held || router.RouteDown(f.target, f.input, held, false, nullptr, cancelled) != ContactRoute::Claimed) return false;
		router.CancelClaimed(f.input);
		if (cancelled->Valid() || cancelled->upAt.load() || provider.cancels.size() != 1 || !f.Up(31, 5)) return false;
		auto canvas = credential();
		auto miss = f.Down(32, 80, InputDeviceType::Pen);
		if (!miss || router.RouteDown(f.target, f.input, miss, false, nullptr, canvas) != ContactRoute::Canvas ||
			canvas.use_count() != 1 || !f.Up(32, 81)) return false;
		f.input.Recycle(miss);
		auto mouse = f.Down(33, 4, InputDeviceType::MouseLeft);
		if (!mouse || f.Route(mouse) != ContactRoute::Claimed || provider.events.back().click || !f.Up(33, 4)) return false;
		f.Drain();
		if (router.ActiveClaimedCount() || f.input.DiagnosticsSnapshot().occupiedSlots != 0) return false;
		// E3（design §10.6）：窗口级取消（整体取消认领）保留已激活（按下即执行）的凭据；接触级源取消照常撤销。
		auto pressed = credential();
		auto press = f.Down(34, 5, InputDeviceType::Pen);
		if (!press || router.RouteDown(f.target, f.input, press, false, nullptr, pressed) != ContactRoute::Claimed ||
			!pressed->ActivateAt(100)) return false;
		router.CancelClaimed(f.input);
		if (!pressed->Valid() || !f.Up(34, 5)) return false;
		auto sourceCancelled = credential();
		auto source = f.Down(35, 5, InputDeviceType::Pen);
		if (!source || router.RouteDown(f.target, f.input, source, false, nullptr, sourceCancelled) != ContactRoute::Claimed ||
			!sourceCancelled->ActivateAt(200)) return false;
		ContactSnapshot cancel;
		cancel.position = {5, 30};
		if (!f.input.PublishCancelled(11, 35, cancel)) return false;
		f.Drain();
		return sourceCancelled->ActivatedAt() == 200 && !sourceCancelled->Valid() && !router.ActiveClaimedCount() &&
			f.input.DiagnosticsSnapshot().occupiedSlots == 0;
	}

	// 测试提供者真正使用 S5c 的定容邮箱；Down 的 Push 就是原子预留，不在 Deliver 再次投递。
	struct MailboxRoute final : RouteRecorder
	{
		BarInput::RoutedInputMailbox<uint64_t, 3> mailbox;
		unsigned ackCalls = 0;
		bool reclaimed = false, delivered = true;
		std::mutex ackMutex;
		std::condition_variable ackChanged;
		bool cancelSent = false, cancelReceived = false;
		BarInput::BarPointerInput Convert(const RoutedContactEvent& event, UiPointer::Kind kind)
		{
			BarInput::BarPointerInput input;
			input.captureToken = event.ticket;
			input.sample.kind = kind;
			input.sample.source = UiPointer::Source::Touch;
			input.sample.contact = event.id.contactId;
			input.sample.device = event.id.contextId;
			input.sample.generation = event.id.generation;
			input.layoutPoint = {static_cast<LONG>(event.client.x), static_cast<LONG>(event.client.y)};
			return input;
		}
		bool TryReserve(const RoutedContactEvent& event) override
		{ return mailbox.Push(Convert(event, UiPointer::Kind::Down), event.id.generation); }
		void Deliver(const RoutedContactEvent& event) override
		{
			if (event.phase == ContactPhase::Down) return;
			delivered &= mailbox.Push(Convert(event, event.phase == ContactPhase::Move ? UiPointer::Kind::Move : UiPointer::Kind::Up), {});
		}
		void Cancel(const RoutedContactId& id) override
		{
			RouteRecorder::Cancel(id);
			delivered &= mailbox.CancelContacts(false);
			{ std::lock_guard lock(ackMutex); cancelSent = true; }
			ackChanged.notify_all();
		}
		bool AwaitCancellations(std::chrono::milliseconds timeout) override
		{
			++ackCalls;
			std::unique_lock lock(ackMutex);
			return ackChanged.wait_for(lock, timeout, [&] { return cancelReceived; });
		}
		void ReclaimCancelled() override { reclaimed = true; }
	};

	bool RoutedMailboxKeepsPublishedHitFrame()
	{
		// 提交的新帧可以先于 worker 出队；被替换的 Move 同时带走旧坐标与旧命中版本。
		BarInput::RoutedInputMailbox<unsigned,6,unsigned> mailbox;
		BarInput::BarPointerInput sample{};
		sample.sample.kind = UiPointer::Kind::Down;
		sample.sample.source = UiPointer::Source::Touch;
		sample.captureToken = sample.sample.generation = 17;
		if (!mailbox.Push(sample, 17, 3)) return false;
		sample.sample.kind = UiPointer::Kind::Move;
		sample.layoutPoint.x = 40;
		if (!mailbox.Push(sample, {}, 4)) return false;
		sample.layoutPoint.x = 50;
		if (!mailbox.Push(sample, {}, 5)) return false;
		sample.sample.kind = UiPointer::Kind::Up;
		if (!mailbox.Push(sample, {}, 6)) return false;
		sample = {};
		sample.sample.source = UiPointer::Source::Mouse;
		sample.sample.kind = UiPointer::Kind::Move;
		if (!mailbox.Push(sample, {}, 7)) return false;
		decltype(mailbox)::Entry entry;
		return mailbox.Pop(entry) && entry.input.sample.kind == UiPointer::Kind::Down && entry.frame == 3 &&
			mailbox.Pop(entry) && entry.input.sample.kind == UiPointer::Kind::Move && entry.frame == 5 && entry.input.layoutPoint.x == 50 &&
			mailbox.Pop(entry) && entry.input.sample.kind == UiPointer::Kind::Up && entry.frame == 6 && entry.action == 17 &&
			mailbox.Pop(entry) && !entry.input.captureToken && !entry.action && !entry.cancelled && entry.frame == 7 && !mailbox.Pop(entry);
	}

	bool RoutedActionRequiresOriginalContact()
	{
		MailboxRoute bar;
		RouteFixture f(bar);
		auto first = f.Down(4, 8);
		if (!first || f.Route(first) != ContactRoute::Claimed || !f.Up(4, 9)) return false;
		f.Drain();
		decltype(bar.mailbox)::Entry down, terminal;
		if (!bar.mailbox.Pop(down) || !bar.mailbox.Pop(terminal)) return false;
		const auto action = down.input.sample;
		if (!BarInput::BarActionContactCurrent(action, &terminal.input.sample)) return false;
		auto next = f.Down(4, 8);
		if (!next || f.Route(next) != ContactRoute::Claimed || !bar.mailbox.Pop(down)) return false;
		// 同一设备同号的新接触已被实例消费，迟到的上一笔业务必须在执行处被拒绝。
		const bool retired = !BarInput::BarActionContactCurrent(action, &down.input.sample) &&
			!BarInput::BarActionContactCurrent(action, nullptr);
		if (!f.Up(4, 8)) return false;
		f.Drain();
		return retired && bar.mailbox.Pop(terminal) &&
			BarInput::BarActionContactCurrent(down.input.sample, &terminal.input.sample);
	}

	bool RoutedMailboxReservationAndRetirement()
	{
		MailboxRoute provider;
		RouteFixture f(provider);
		auto first = f.Down(4, 1);
		if (!first || f.Route(first) != ContactRoute::Claimed || !f.Move(4, 6)) return false;
		f.Drain();
		if (!f.Move(4, 9)) return false;
		f.Drain();
		if (!f.Up(4, 15)) return false;
		f.Drain();
		auto congested = f.Down(4, 2);
		if (!congested || f.Route(congested) != ContactRoute::Rejected ||
			!f.input.HasQuarantinedContacts() || !f.Up(4, 2)) return false;
		decltype(provider.mailbox)::Entry entry;
		for (auto kind : {UiPointer::Kind::Down, UiPointer::Kind::Move, UiPointer::Kind::Up})
		{
			if (!provider.mailbox.Pop(entry) || entry.input.sample.kind != kind || entry.action != first.generation ||
				entry.input.captureToken != first.generation || (kind == UiPointer::Kind::Move && entry.input.layoutPoint.x != 9)) return false;
		}
		if (provider.mailbox.Pop(entry)) return false;
		auto live = f.Down(4, 3);
		if (!live || f.Route(live) != ContactRoute::Claimed) return false;
		if (f.target.inputRouter.Unregister(provider, f.input) || !provider.reclaimed || provider.ackCalls != 1 ||
			provider.cancels.size() != 1 || provider.cancels[0].generation != live.generation || !f.Up(4, 3)) return false;
		if (!provider.mailbox.Pop(entry) || entry.input.sample.kind != UiPointer::Kind::Down ||
			!entry.cancelled || !entry.cancelled->load() || !provider.mailbox.Pop(entry) ||
			entry.input.sample.kind != UiPointer::Kind::Cancel || entry.action != live.generation) return false;
		auto unregistered = f.Down(4, 4);
		if (!unregistered || f.Route(unregistered) != ContactRoute::Canvas || !f.Up(4, 4)) return false;
		f.input.Recycle(unregistered);
		return provider.delivered && !provider.mailbox.Pop(entry);
	}

	bool RoutedMailboxAcknowledgesCancel()
	{
		MailboxRoute provider;
		RouteFixture f(provider);
		auto live = f.Down(2, 5);
		if (!live || f.Route(live) != ContactRoute::Claimed) return false;
		// 真实消费端取出票据匹配的 Cancel 后确认；Unregister 返回时必须有此证据。
		std::thread consumer([&]
		{
			std::unique_lock lock(provider.ackMutex);
			if (!provider.ackChanged.wait_for(lock, std::chrono::seconds(5), [&] { return provider.cancelSent; })) return;
			decltype(provider.mailbox)::Entry entry;
			if (!provider.mailbox.Pop(entry) || entry.input.sample.kind != UiPointer::Kind::Down ||
				!provider.mailbox.Pop(entry) || entry.input.sample.kind != UiPointer::Kind::Cancel ||
				entry.input.sample.generation != live.generation) return;
			provider.cancelReceived = true;
			lock.unlock();
			provider.ackChanged.notify_all();
		});
		const bool confirmed = f.target.inputRouter.Unregister(provider, f.input);
		consumer.join();
		return confirmed && provider.cancelReceived && !provider.reclaimed && provider.ackCalls == 1 &&
			f.Up(2, 7) && f.input.DiagnosticsSnapshot().occupiedSlots == 0;
	}

	bool RoutedMouseAndTouchpadArbitration()
	{
		RouteRecorder provider;
		RouteFixture f(provider);
		using Mouse = Detail::MouseInputState<ContactInputCoordinator, ContactSnapshot, InputDeviceType, ContactPhase>;
		for (const auto preference : {InputPreference::RealTimeStylus, InputPreference::Pointer, InputPreference::MouseCompatibility})
		{
			Mouse mouse;
			unsigned starts = 0;
			const auto startMouse = [&] { ++starts; mouse.Start(); return true; };
			const auto actual = StartInputBackend(preference, true, startMouse, [&] {
				++starts;
				return HostInputMode::RtsExtended;
			}, startMouse);
			const bool rts = preference == InputPreference::RealTimeStylus;
			const auto expected = rts ? HostInputMode::RtsExtended : preference == InputPreference::Pointer ?
				HostInputMode::Pointer : HostInputMode::Win32Mouse;
			if (actual != expected || starts != 1) return false;
			// 各模式均尝试兼容鼠标 Down；RTS 下它未启动，只能由 RTS 包发布。
			const bool mouseDown = mouse.Down(f.input, Mouse::Left, 9, 10, 1, false);
			if (mouseDown == rts || (rts && !f.QueueDown(1, 9, InputDeviceType::MouseLeft))) return false;
			const auto contact = f.TakeDown();
			if (!contact || f.Route(contact) != ContactRoute::Claimed || f.TakeDown()) return false;
			mouse.Up(f.input, Mouse::Left, 9, 10, 2);
			if (rts && !f.Up(1, 9)) return false;
			f.Drain();
			if (provider.events.size() != 2 || provider.events[0].phase != ContactPhase::Down ||
				provider.events[1].phase != ContactPhase::Up || provider.events[0].ticket != provider.events[1].ticket ||
				provider.events[0].source != InputDeviceType::MouseLeft) return false;
			provider.events.clear();
		}
		auto canvas = f.Down(3, 90);
		if (!canvas || f.Route(canvas) != ContactRoute::Canvas || !f.Up(3, 90)) return false;
		f.input.Recycle(canvas);
		RouteRecorder panel;
		panel.left = 20;
		panel.right = 60;
		auto& table = f.target.upperLayers;
		table.Ensure(Layers::LayerKind::Controls).tiles.push_back({{20, 0, 60, 30}, {64, 32}});
		f.target.inputRouter.Register(Layers::LayerKind::Controls, panel);
		auto old = f.target.inputRouter.NavigationHitTest(f.target);
		if (!old || old({40, 0})) return false;
		table.Submit([](const auto&, bool) { return true; }, [] { return true; });
		auto top = f.Down(4, 25);
		if (!top || !f.Up(4, 26) || f.Route(top) != ContactRoute::Claimed || panel.events.size() != 2) return false;
		const auto hit = std::make_shared<const std::function<bool(POINT)>>(f.target.inputRouter.NavigationHitTest(f.target));
		return provider.events.empty() && !old({40, 0}) && (*hit)({40, 0}) &&
			!Detail::ControlAllowsTouchpad<POINT>(hit, [](POINT& point) { point = {9, 4}; return true; }) &&
			Detail::ControlAllowsTouchpad<POINT>(hit, [](POINT& point) { point = {90, 4}; return true; });
	}

	bool SurfaceCapacityPolicies()
	{
		namespace ui = Inkeys::UI::UI3;
		using ui::SurfaceCapacityPolicy;
		const auto is = [](SIZE value, LONG x, LONG y) { return value.cx == x && value.cy == y; };
		const auto full = (std::numeric_limits<LONG>::max)();
		const auto resolve = [](SurfaceCapacityPolicy policy, SIZE current, SIZE required, bool idle = false,
			SIZE reserve = {}, bool animating = false, LONG maxExtent = 0)
		{
			return ui::ResolveSurfaceCapacity({current, required, reserve, policy, idle, animating, maxExtent});
		};
		constexpr auto fit = SurfaceCapacityPolicy::Fit;
		constexpr auto dynamic = SurfaceCapacityPolicy::Dynamic;
		constexpr auto viewport = SurfaceCapacityPolicy::Viewport;
		// Fit：贴合内容，不取 2 的幂，可缩。
		bool ok = is(resolve(fit, {}, {17, 63}), 17, 63) && is(resolve(fit, {512, 512}, {20, 20}), 20, 20) &&
			is(resolve(fit, {8, 16}, {0, 1}), 8, 16);
		// Dynamic：突破时 1.25 倍并取 16；活动中不足一半才收（收到同样的余量）；休眠精确贴合。
		ok = ok && is(resolve(dynamic, {}, {100, 40}), 128, 64) &&
			is(resolve(dynamic, {128, 64}, {101, 33}), 128, 64) &&
			is(resolve(dynamic, {128, 64}, {63, 31}), 80, 48) &&
			is(resolve(dynamic, {128, 64}, {100, 40}, true), 100, 40) &&
			is(resolve(dynamic, {64, 64}, {80, 20}, true), 80, 20) &&
			is(resolve(dynamic, {128, 64}, {129, 40}), 176, 64);
		// 同一帧可能解析多次（预绘与提交），任意输入两次解析结果必须相同。
		for (LONG required = 1; required <= 300 && ok; required += 3)
			for (LONG current = 0; current <= 600 && ok; current += 7)
				for (bool idle : {false, true})
				{
					const SIZE once = resolve(dynamic, {current, current}, {required, required}, idle);
					ok = is(resolve(dynamic, once, {required, required}, idle), once.cx, once.cy) &&
						once.cx >= required;
				}
		// 两轴独立：高 7、容量高 16 时宽在 128↔129 之间来回，容量不反复重建。
		SIZE capacity{160, 16};
		for (int i = 0; i < 16; ++i)
		{
			const SIZE next = resolve(dynamic, capacity, {LONG(128 + (i & 1)), 7});
			ok = ok && is(next, 160, 16);
			capacity = next;
		}
		// Viewport：动画中只扩到包络，末帧收回到内容。
		ok = ok && is(resolve(viewport, {300, 80}, {200, 60}, false, {400, 70}, true), 400, 80) &&
			is(resolve(viewport, {400, 80}, {200, 60}, false, {}, false), 200, 60) &&
			is(resolve(viewport, {}, {200, 60}, false, {}, true), 200, 60);
		// 设备上限只截断余量；饱和不溢出；无效内容保持原容量。
		ok = ok && is(resolve(dynamic, {}, {4000, 100}, false, {}, false, 4096), 4096, 128) &&
			is(resolve(dynamic, {}, {5000, 100}, false, {}, false, 4096), 5000, 128) &&
			is(resolve(dynamic, {}, {full, full}), full, full) &&
			is(resolve(dynamic, {full, full}, {full, full}, true), full, full) &&
			is(resolve(dynamic, {8, 16}, {0, 1}, true), 8, 16) &&
			ui::SurfaceCapacityMaxExtent(0xb100) == 16384 && ui::SurfaceCapacityMaxExtent(0x9100) == 2048;
		return ok;
	}

	bool LayerDiagnosticsTrackAcceptedTiles()
	{
		using namespace Layers;
		LayerTable table;
		table.diagnostics.enabled = true;
		auto& cursor = table.Ensure(LayerKind::Cursor);
		cursor.tiles.push_back({{0, 0, 16, 16}, {16, 16}});
		const auto submit = [&](bool accept) {
			return table.Submit([](const auto&, bool) { return true; }, [&] { return accept; });
		};
		if (submit(false) != SubmitResult::Retry || table.diagnostics.created != 0) return false;
		if (submit(true) != SubmitResult::Accepted || table.diagnostics.created != 1) return false;
		cursor.tiles.front().capacity.cx = 32;
		if (submit(true) != SubmitResult::Accepted || table.diagnostics.grown != 1) return false;
		if (submit(true) != SubmitResult::Unchanged || table.diagnostics.grown != 1) return false;
		table.Invalidate();
		return table.diagnostics.released == 1;
	}

	bool LayerTableFollowsTargetSession()
	{
		struct Session
		{
			PresentationTarget scene;
			const EnvironmentTarget& Target() const noexcept { return scene.window; }
			bool Initialize(const EnvironmentTarget& window)
			{
				scene.window = window;
				return scene.window.primary != nullptr;
			}
			bool ReleaseSession(bool)
			{
				if (!scene.window.primary) return false;
				scene = {};
				return true;
			}
		};
		const EnvironmentTarget desktop{Bridge::Workspace::Desktop, reinterpret_cast<HWND>(1), nullptr,
			TargetPresentationKind::TransparentOverlay, 1};
		const EnvironmentTarget board{Bridge::Workspace::Whiteboard, reinterpret_cast<HWND>(2), nullptr,
			TargetPresentationKind::TransparentOverlay, 2};
		Targets::PresentationSessions<Session> sessions;
		if (!sessions.Create(desktop)) return false;
		auto& cursor = sessions.Active().scene.upperLayers.Ensure(Layers::LayerKind::Cursor);
		cursor.tiles.push_back({{0, 0, 8, 8}});
		if (!sessions.Create(board) || sessions.Active().scene.upperLayers.HasTiles()) return false;
		const auto* old = sessions.Find(desktop);
		if (!old || !old->scene.upperLayers.HasTiles() || !sessions.RemoveRetiring() || sessions.Find(desktop))
			return false;
		return sessions.Create(desktop) && !sessions.Active().scene.upperLayers.HasTiles();
	}

	bool LayerBatchPublishesOnlyOnAcceptance()
	{
		using namespace Layers;
		PresentationTarget target;
		auto& table = target.upperLayers;
		if (target.canvasViews.size() != 1 || table.HasTiles()) return false;
		for (auto kind : order) table.Ensure(kind).tiles.push_back({{0, 0, 16, 16}, {16, 16}});
		std::array<bool, order.size()> visited{};
		unsigned commits = 0;
		bool full = false, accept = true, candidateSeen = false;
		const auto submit = [&]()
		{
			return table.Submit([&](const auto& changed, bool rebuild)
			{
				visited = changed;
				full = rebuild;
				return true;
			}, [&]
			{
				++commits;
				const auto& cursor = table.Ensure(LayerKind::Cursor);
				candidateSeen = cursor.candidateRevision > cursor.committedRevision;
				return accept;
			});
		};
		if (table.Committed(LayerKind::Cursor).revision || commits ||
			submit() != SubmitResult::Accepted || !candidateSeen || full || commits != 1 ||
			submit() != SubmitResult::Unchanged || commits != 1) return false;
		auto& cursor = table.Ensure(LayerKind::Cursor);
		const auto revision = cursor.committedRevision;
		cursor.tiles.front().bounds = {20, 20, 36, 36};
		accept = false;
		if (submit() != SubmitResult::Retry || visited != std::array{false, false, true} ||
			cursor.candidateRevision != revision || table.Committed(LayerKind::Cursor).tiles.front().bounds.left != 0) return false;
		accept = true;
		if (submit() != SubmitResult::Accepted || !full || visited != std::array{true, true, true} ||
			cursor.committedRevision <= revision || table.Committed(LayerKind::Cursor).tiles.front().bounds.left != 20) return false;
		cursor.tiles.front().visible = false;
		accept = false;
		if (submit() != SubmitResult::Retry || submit() != SubmitResult::Recover || !full ||
			!table.Committed(LayerKind::Cursor).tiles.front().visible) return false;
		table.Invalidate();
		return cursor.committedRevision == 0 && cursor.tiles.front().redraw && table.Committed(LayerKind::Cursor).tiles.empty();
	}

	bool LayerFinalFrameRequiresAcceptance()
	{
		using namespace Layers;
		LayerTable table;
		auto& cursor = table.Ensure(LayerKind::Cursor);
		cursor.tiles.push_back({{10, 12, 29, 33}, {32, 32}});
		cursor.tiles.push_back({{44, 12, 63, 33}, {32, 32}});
		const auto submit = [&](bool accept)
		{
			table.UpdateSleepFrames(true, false);
			return table.Submit([](const auto&, bool) { return true; }, [&] { return accept; });
		};
		if (table.HasPendingFinalFrame() || submit(true) != SubmitResult::Accepted ||
			!table.HasPendingFinalFrame()) return false;
		const auto& active = table.Committed(LayerKind::Cursor).tiles.front();
		const RECT raster{0, 0, 19, 21}, texture{10, 12, 42, 44};
		const auto display = LayerDisplayBounds(active);
		if (active.debug.finalFrame || !active.debug.showCapacity || !EqualRect(&raster, &active.debug.damage) ||
			!EqualRect(&texture, &display)) return false;
		table.UpdateSleepFrames(true, false, false, true);
		if (table.HasChanges(false) || !table.HasPendingFinalFrame()) return false;
		if (submit(false) != SubmitResult::Retry || !table.HasPendingFinalFrame() || cursor.sleep.sleeping ||
			table.Committed(LayerKind::Cursor).tiles.front().debug.finalFrame) return false;
		if (submit(true) != SubmitResult::Accepted || !cursor.sleep.sleeping || table.HasPendingFinalFrame() ||
			!table.Committed(LayerKind::Cursor).tiles.front().debug.finalFrame || submit(true) != SubmitResult::Unchanged)
			return false;
		cursor.tiles.back().redraw = true;
		if (submit(true) != SubmitResult::Accepted || cursor.sleep.sleeping || !table.HasPendingFinalFrame()) return false;
		const auto& painted = table.Committed(LayerKind::Cursor).tiles;
		if (!IsRectEmpty(&painted.front().debug.damage) || !EqualRect(&raster, &painted.back().debug.damage)) return false;
		OffsetRect(&cursor.tiles.front().bounds, 3, 0);
		if (TileNeedsRaster(cursor.tiles.front(), painted.front()) || submit(true) != SubmitResult::Accepted) return false;
		const auto& moved = table.Committed(LayerKind::Cursor).tiles;
		if (!IsRectEmpty(&moved.front().debug.damage) || !IsRectEmpty(&moved.back().debug.damage)) return false;
		if (submit(true) != SubmitResult::Accepted || submit(true) != SubmitResult::Unchanged) return false;
		const auto& resting = table.Committed(LayerKind::Cursor).tiles;
		return resting.front().debug.finalFrame && EqualRect(&raster, &resting.front().debug.damage) &&
			resting.back().debug.finalFrame && EqualRect(&raster, &resting.back().debug.damage);
	}

	bool ManualLayerDamageAndPublication()
	{
		using namespace Layers;
		LayerTable table;
		auto& shape = table.Ensure(LayerKind::ShapeEditor);
		auto& cursor = table.Ensure(LayerKind::Cursor);
		shape.tiles.push_back({{30, 5, 50, 15}});
		table.Ensure(LayerKind::Controls).tiles.push_back({{37, 7, 44, 14}});
		cursor.tiles.push_back({{0, 0, 10, 10}});
		const auto apply = [](const auto&, bool) { return true; };
		if (table.Submit(apply, [] { return true; }) != SubmitResult::Accepted) return false;
		const auto previous = cursor.committedRevision;
		cursor.tiles.front().bounds = {35, 5, 45, 15};
		ManualDamage damage{{0, 0, 100, 100}};
		damage.Add({80, 80, 90, 90});
		table.AddChangedBounds(damage, false);
		const auto contains = [&](RECT expected) {
			for (auto rect : damage.Regions()) if (EqualRect(&rect, &expected)) return true;
			return false;
		};
		if (damage.count != 3 || !contains({0, 0, 10, 10}) ||
			!contains({35, 5, 45, 15}) || !contains({80, 80, 90, 90})) return false;
		std::vector<LayerKind> drawn;
		const RECT clip{38, 8, 41, 12};
		const auto draw = [&](LayerKind kind, std::size_t, const LayerTile&, RECT actual) {
			drawn.push_back(kind);
			return EqualRect(&actual, &clip) != FALSE;
		};
		if (!table.DrawIntersecting(clip, DisplayOrder(false), draw) ||
			drawn != std::vector{LayerKind::ShapeEditor, LayerKind::Controls, LayerKind::Cursor}) return false;
		drawn.clear();
		if (!table.DrawIntersecting(clip, DisplayOrder(true), draw) ||
			drawn != std::vector{LayerKind::ShapeEditor, LayerKind::Cursor, LayerKind::Controls}) return false;
		drawn.clear();
		if (!table.DrawIntersecting(clip, DisplayOrder(true), draw, true) ||
			drawn != std::vector{LayerKind::ShapeEditor, LayerKind::Controls}) return false;
		if (table.Submit(apply, [] { return false; }) != SubmitResult::Retry ||
			cursor.committedRevision != previous || table.Committed(cursor.kind).tiles.front().bounds.left != 0) return false;
		return table.Submit(apply, [] { return true; }) == SubmitResult::Accepted &&
			cursor.committedRevision > previous && table.Committed(cursor.kind).tiles.front().bounds.left == 35;
	}

	bool ShapeEditorManualDamageUsesLocalPlan()
	{
		using namespace Layers;
		LayerTable table;
		auto& shape = table.Ensure(LayerKind::ShapeEditor);
		const RECT bounds{30, 10, 100, 70};
		shape.tiles.push_back({bounds, {80, 64}});
		const auto apply = [](const auto&, bool) { return true; };
		const auto submit = [&](bool accept) { return table.Submit(apply, [=] { return accept; }); };
		const auto checkDamage = [&](std::optional<RECT> carry, bool hidden, RECT expected, bool localRaster = true) {
			ManualDamage damage{{0, 0, 200, 200}};
			table.AddChangedBounds(damage, hidden, [=](size_t, size_t) { return localRaster; }, carry);
			return damage.count == 1 && EqualRect(&damage.rects[0], &expected);
		};
		if (submit(true) != SubmitResult::Accepted) return false;
		auto& tile = shape.tiles.front();
		tile.redraw = tile.partial = true;
		tile.damage = {8, 6, 12, 11};
		if (!checkDamage(RECT{}, false, {38, 16, 42, 21}) ||
			!checkDamage(RECT{4, 5, 7, 8}, false, {34, 15, 42, 21}) ||
			!checkDamage(RECT{4, 5, 7, 8}, false, bounds, false) ||
			!checkDamage(std::nullopt, false, bounds) || !checkDamage(RECT{}, true, bounds))
			return false;
		tile.damage = {};
		if (!checkDamage(RECT{4, 5, 7, 8}, false, {34, 15, 37, 18})) return false;
		tile.damage = {8, 6, 12, 11};
		if (submit(false) != SubmitResult::Retry || !checkDamage(RECT{}, false, bounds) ||
			submit(true) != SubmitResult::Accepted)
			return false;
		tile.redraw = true;
		OffsetRect(&tile.bounds, 2, 0);
		return checkDamage(RECT{}, false, {30, 10, 102, 70});
	}

	bool ManualDamageRectangleLimit()
	{
		using namespace Layers;
		ManualDamage damage{{0, 0, 100, 100}};
		for (LONG x = 0; x < 32; x += 2) damage.Add({x, 10, x + 1, 11});
		if (damage.count != 16) return false;
		damage.Add({32, 10, 33, 11});
		damage.Add({40, 80, 41, 81});
		const RECT expected{0, 10, 41, 81};
		return damage.count == 1 && EqualRect(&damage.rects[0], &expected);
	}

	bool ManualCleanCanvasLifetime()
	{
		using namespace Layers;
		CleanCanvasLifetime state;
		return !state.Needed(false, false, false, false, 10) &&
			state.Needed(false, false, false, true, 11) &&
			state.Needed(true, false, false, false, 12) &&
			state.Needed(true, false, false, false, 3012) &&
			!state.Needed(true, false, false, false, 3013) &&
			!state.Needed(true, false, true, true, 3013) &&
			state.Needed(false, true, true, false, 3014) &&
			state.Needed(true, true, true, false, 9000) &&
			!state.Needed(false, false, false, false, 9001);
	}

	bool EnvironmentDiagnosticFormat()
	{
		using Bridge::Workspace;
		using EnvironmentDiagnostics::FormatEnvironment;
		using EnvironmentDiagnostics::ForwardPhase;
		using Targets::TargetPresentationKind;
		using namespace Retarget;
		EnvironmentGpuTransition gpu;
		gpu.released = {512, 4096, 32, 64, 128, true};
		gpu.vramMiB.before = 12.5;
		const auto text = FormatEnvironment(17, {4, 20, 9}, Workspace::Desktop, Workspace::Whiteboard,
			true, TargetPresentationKind::TransparentOverlay, 0xABCD, ForwardPhase(Step::Commit),
			Confirmation::Unconfirmed, gpu, 301, Step::Committed, Rollback::None);
		if (std::string_view(text.data()) !=
			"[Draw3Diag][environment] tx=17 page=4 viewportRevision=20 generation=9 "
			"from=desktop to=whiteboard targetChanged=1 kind=transparentOverlay hwnd=0xABCD phase=T5b confirm=timedout "
			"released={surface=512,sizeBytes=4096,undoBytes=32,compositionBytes=64,overviewBytes=128,pendingRetire=1} "
			"vramMiB={before=12.50,after=n/a} elapsedMs=301 result=committed") return false;

		gpu.released.sizeBytes = 0;
		gpu.vramMiB = {std::nullopt, 8.0};
		const auto same = FormatEnvironment(0, {1, 21, 9}, Workspace::Presentation, Workspace::Desktop,
			false, TargetPresentationKind::TransparentOverlay, 0xABCD, ForwardPhase(Step::Committed),
			Confirmation::Confirmed, gpu, 10, Step::Committed, Rollback::None);
		if (std::string_view(same.data()) !=
			"[Draw3Diag][environment] tx=0 page=1 viewportRevision=21 generation=9 "
			"from=ppt to=desktop targetChanged=0 kind=transparentOverlay hwnd=0xABCD phase=T5b confirm=confirmed "
			"released={sizeBytes=0,undoBytes=32,compositionBytes=64,overviewBytes=128} "
			"vramMiB={before=n/a,after=8.00} elapsedMs=10 result=committed") return false;

		for (const auto& [point, phase, result] : std::array{
			std::tuple{Rollback::A, Step::PrepareHiddenFrame, "phase=T2 confirm=failed"},
			std::tuple{Rollback::B, Step::ConfirmFrame, "phase=T4 confirm=failed"},
			std::tuple{Rollback::C, Step::WaitWindowReady, "phase=T5a confirm=failed"}})
		{
			const auto failed = FormatEnvironment(18, {0, 0, 10}, Workspace::Desktop, Workspace::Whiteboard,
				true, TargetPresentationKind::OpaqueWindow, 0, ForwardPhase(phase), Confirmation::Failed,
				{}, 50, Step::RolledBack, point);
			const auto expected = point == Rollback::A ? "result=rolledBackA" :
				point == Rollback::B ? "result=rolledBackB" : "result=rolledBackC";
			const std::string_view line(failed.data());
			if (line.find(result) == std::string_view::npos || line.find("kind=opaqueWindow hwnd=0x0") == std::string_view::npos ||
				!line.ends_with(expected)) return false;
		}
		const auto safe = FormatEnvironment(19, {}, Workspace::Desktop, Workspace::Whiteboard,
			true, TargetPresentationKind::TransparentOverlay, 0, ForwardPhase(Step::StopOldInput),
			Confirmation::Pending, {}, 5, Step::SafeFailure, Rollback::None);
		return std::string_view(safe.data()).find("phase=T2 confirm=failed") != std::string_view::npos &&
			std::string_view(safe.data()).ends_with("result=safeFailure");
	}

	bool UnloadDiagnosticFormat()
	{
		using EnvironmentDiagnostics::FormatUnload;
		using EnvironmentDiagnostics::UnloadTrigger;
		const auto leave = FormatUnload(17, {4, 20, 9}, Bridge::Workspace::Desktop, UnloadTrigger::Leave,
			{1, 2, 3, 4, 5, 6});
		if (std::string_view(leave.data()) !=
			"[Draw3Diag][unload] tx=17 page=4 viewportRevision=20 generation=9 env=desktop trigger=leave "
			"unloaded=1 kept={unconfirmed=2,writeFailed=3,persistenceOff=4,loading=5,current=6}") return false;
		const auto turn = FormatUnload(0, {2, 21, 9}, Bridge::Workspace::Whiteboard, UnloadTrigger::PageTurn, {});
		const auto receipt = FormatUnload(0, {5, 22, 10}, Bridge::Workspace::Presentation, UnloadTrigger::Receipt, {});
		return std::string_view(turn.data()).starts_with(
			"[Draw3Diag][unload] tx=0 page=2 viewportRevision=21 generation=9 env=whiteboard trigger=page-turn ") &&
			std::string_view(receipt.data()).starts_with(
			"[Draw3Diag][unload] tx=0 page=5 viewportRevision=22 generation=10 env=ppt trigger=receipt ");
	}

	bool UnloadRequiresConfirmedHealthyPage()
	{
		for (unsigned mask = 0; mask < 64; ++mask)
		{
			const bool current = (mask & 1) != 0, enabled = (mask & 2) != 0;
			const bool loading = (mask & 4) != 0, failed = (mask & 8) != 0;
			const bool healthy = (mask & 16) != 0, pending = (mask & 32) != 0;
			for (auto confirmed : std::array<std::optional<uint64_t>, 3>{std::nullopt, 0, 1})
			{
				for (uint64_t revision : {0ull, 1ull})
				{
					auto expected = confirmed == revision && !pending ? PageUnloadResult::Unload : PageUnloadResult::KeepUnconfirmed;
					if (!healthy || failed) expected = PageUnloadResult::KeepWriteFailed;
					if (loading) expected = PageUnloadResult::KeepLoading;
					if (!enabled) expected = PageUnloadResult::KeepPersistenceOff;
					if (current) expected = PageUnloadResult::KeepCurrent;
					if (EvaluateUnload({current, enabled, loading, failed, healthy, pending ? 2u : 0u,
						confirmed, revision}) != expected) return false;
				}
			}
		}
		return true;
	}

	bool PresentationColdReadRejectsStaleTargets()
	{
		PresentationPageState page;
		page.revision = 7;
		page.metadata.emplace().binding = 0;
		auto guid = Guid(4);
		Bridge::PresentationTarget target;
		target.bindingMode = Bridge::SlideBindingMode::StableSlideId;
		target.sessionRevision = 2;
		target.targetRevision = 3;
		target.bindingRevision = 4;
		page.StartRead(target);
		PagedInkRequestIdentity first{draw3::uink::UInkGuid(guid.Bytes()), 0, 6,
			page.pageLoadGeneration, std::nullopt, PagedInkRequestKind::Load};
		if (!page.MatchesRead(target, 6, guid, first) || page.MatchesRead(target, 7, guid, first) ||
			page.MatchesRead(target, 6, Guid(5), first)) return false;
		page.CancelRead();
		if (page.residency != PresentationPageResidency::Cold || page.MatchesRead(target, 6, guid, first)) return false;
		++target.targetRevision;
		page.StartRead(target);
		if (page.MatchesRead(target, 6, guid, first)) return false;
		auto next = first;
		next.loadGeneration = page.pageLoadGeneration;
		if (!page.MatchesRead(target, 6, guid, next)) return false;
		auto changed = target;
		++changed.bindingRevision;
		if (page.MatchesRead(changed, 6, guid, next)) return false;
		changed = target;
		++changed.sessionRevision;
		if (page.MatchesRead(changed, 6, guid, next)) return false;
		++page.revision;
		return !page.MatchesRead(target, 6, guid, next);
	}

	bool ColdPresentationTailSupportsStrokeUndo()
	{
		namespace files = std::filesystem;
		using namespace draw3::uink;
		const auto root = files::temp_directory_path() / (L"Inkeys-Headless-PptCold-" +
			std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
		if (!files::create_directory(root)) return false;
		struct Cleanup
		{
			const files::path& path;
			~Cleanup() { std::error_code error; files::remove_all(path, error); }
		} cleanup{root};

		DrawingDocumentSlot slot;
		auto& target = slot.presentationTarget.emplace();
		target.key.bytes = Guid(1).Bytes();
		target.bindingMode = Bridge::SlideBindingMode::StableSlideId;
		target.totalPages = 1;
		target.slideIds = {101};
		target.slideId = 101;
		target.sessionRevision = target.targetRevision = target.bindingRevision = 1;
		PagedInkStoreOptions options;
		options.root = root.wstring();
		options.naming = {PagedInkFileKind::Presentation, L"cold.pptx", UInkGuid(target.key.bytes)};
		options.pageContext.workspaceGuid = UInkGuid(Guid(2).Bytes());
		options.pageContext.workspaceType = 2;
		options.hostId = FormatPresentationKey(target.key);
		PagedInkStore store(std::move(options));
		slot.presentationStore = &store;
		slot.slotGeneration = 9;
		slot.persistenceInitialized = true;
		Draw3UInkCanvasSnapshot snapshot;
		snapshot.pageGuid = UInkGuid(Guid(7).Bytes());
		snapshot.pageNumber = 1;
		snapshot.slideId = target.slideId;
		snapshot.intervalOrdinal = 1;
		Draw3UInkStrokeSnapshot prefix;
		prefix.points = {{20, 20, 4}, {30, 30, 4}};
		snapshot.operations.emplace_back(prefix);
		snapshot.operations.emplace_back(Draw3UInkClearSnapshot{1});
		for (auto kind : {Draw3UInkStrokeKind::Pen, Draw3UInkStrokeKind::Eraser})
		{
			Draw3UInkStrokeSnapshot stroke;
			stroke.style.kind = kind;
			stroke.undoId = static_cast<uint32_t>(snapshot.operations.size());
			stroke.points = {{2, 2, 4}, {12, 12, 4}};
			snapshot.strokes.push_back(stroke);
			snapshot.operations.emplace_back(std::move(stroke));
		}
		uint64_t token = 0;
		const auto allocate = [&] { return ++token; };
		auto hot = MaterializeCanvasPage(snapshot, false, allocate);
		slot.document.emplace(Guid(2));
		if (!hot || slot.document->AppendPage(std::move(hot->first)) != 0) return false;
		auto& runtime = slot.pageRuntimeStates.emplace_back(std::move(hot->second));
		auto& page = *slot.document->PageAt(0);
		auto& state = slot.presentationPages.emplace_back();
		state.revision = 3;
		state.boundaryGeneration = 1;
		state.metadata = PagedInkPageMetadata{snapshot.pageGuid, 0, 1, 101, 0};
		PagedInkSaveRequest full{{snapshot.pageGuid, state.revision, slot.slotGeneration, 0,
			state.boundaryGeneration, PagedInkRequestKind::Full}, snapshot};
		if (store.Save(std::move(full)) != PagedInkAdmission::Accepted) return false;
		++state.pendingWrites;
		const auto owner = DocumentSlotRefs(slot);
		if (EvictPresentationPage(owner, page, runtime, state, false, store.FileState()) != PageUnloadResult::KeepUnconfirmed ||
			runtime.history.Items().size() != 2) return false;
		store.Drain();
		auto saved = store.Take();
		if (!saved || saved->result != PagedInkResult::Succeeded || saved->confirmedRevision != state.revision ||
			!saved->confirmedBoundary || saved->degraded) return false;
		--state.pendingWrites;
		state.unloadConfirmedRevision = state.confirmedRevision = saved->confirmedRevision;
		state.previousIntervalOnDisk = state.confirmedBoundary = saved->confirmedBoundary;
		if (EvictPresentationPage(owner, page, runtime, state, false, store.FileState()) != PageUnloadResult::Unload ||
			!runtime.history.Items().empty() || !BeginPresentationPageRead(owner)) return false;
		store.Drain();
		auto loaded = store.Take();
		if (!loaded || CompletePresentationPageRead(owner, *loaded, allocate) != PresentationReadSettlement::Installed ||
			runtime.history.LastRedoItem() || runtime.clearRedoContinuation || !runtime.previousClearUndoAvailable)
			return false;
		const auto* canvas = page.FindCanvas(kDefaultDeviceKey);
		if (!canvas || canvas->Strokes().size() != 2 || canvas->Strokes()[1].Style().inkType != StoredInkType::Eraser)
			return false;
		const auto eraser = runtime.history.UndoLastVisible();
		const auto pen = runtime.history.UndoLastVisible();
		if (!eraser || eraser->index != 1 || !pen || pen->index != 0 || runtime.history.LastVisibleItem()) return false;
		runtime.intervalLoadPending = true;
		if (store.LoadPreviousInterval({{snapshot.pageGuid, slot.slotGeneration, 1},
			*state.previousIntervalOnDisk}) != PagedInkAdmission::Accepted) return false;
		store.Drain();
		auto previous = store.Take();
		if (!previous || previous->result != PagedInkResult::Succeeded || !previous->snapshot ||
			previous->confirmedBoundary != state.previousIntervalOnDisk ||
			!CanInstallPreviousClearInterval(runtime, previous->snapshot->intervalOrdinal)) return false;
		auto restored = MaterializeCanvasPage(*previous->snapshot, false, allocate);
		if (!restored || restored->second.intervalOrdinal || restored->second.undoFloor) return false;
		const auto beforeClear = restored->second.history.UndoLastVisible();
		return beforeClear && beforeClear->index == 0 && !restored->second.history.LastVisibleItem();
	}

	bool GpuPoolWatermarkFollowsPhysicalPages()
	{
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = 128; desc.Height = 64; desc.ArraySize = 2;
		desc.MipLevels = 3; desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
		const auto twoSlots = TexturePayloadBytes(desc);
		if (twoSlots != (128ull * 64 + 64 * 32 + 32 * 16) * 4 * 2) return false;
		desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R16_FLOAT;
		const auto replacementBytes = TexturePayloadBytes(desc);
		if (replacementBytes != (128ull * 64 + 64 * 32 + 32 * 16) * 2) return false;

		GpuPoolWatermark watermark;
		std::vector<GpuPoolPageAllocation> pages(1);
		pages[0].Record(watermark, twoSlots);
		if (watermark.pages != 1 || watermark.bytes != twoSlots) return false;
		pages.emplace_back();
		pages.back().Record(watermark, twoSlots);
		if (watermark.pages != 2 || watermark.bytes != 2 * twoSlots) return false;
		{
			// 候选尚未发布就销毁，旧页的计量不动。
			GpuPoolPageAllocation failedCandidate;
			failedCandidate.Record(watermark, replacementBytes);
			if (watermark.pages != 3 || watermark.bytes != 2 * twoSlots + replacementBytes) return false;
		}
		if (watermark.pages != 2 || watermark.bytes != 2 * twoSlots) return false;
		GpuPoolPageAllocation replacement;
		replacement.Record(watermark, replacementBytes);
		pages.front() = std::move(replacement);
		pages.back() = {};
		if (watermark.pages != 1 || watermark.bytes != replacementBytes) return false;
		pages.clear();
		return watermark.pages == 0 && watermark.bytes == 0;
	}

	bool UnavailableVideoMemoryIsDistinctFromZero()
	{
		return !VideoMemoryUsageMiB(std::nullopt, std::nullopt) &&
			VideoMemoryUsageMiB(0, std::nullopt) == std::optional{ 0.0 } &&
			VideoMemoryUsageMiB(std::nullopt, 1024 * 1024) == std::optional{ 1.0 } &&
			VideoMemoryUsageMiB(1024 * 1024, 2 * 1024 * 1024) == std::optional{ 3.0 };
	}

	bool EnvironmentTargetsRejectStaleGenerations()
	{
		Targets::EnvironmentTargetTable table;
		EnvironmentTarget desktop{ Bridge::Workspace::Desktop, reinterpret_cast<HWND>(1),
			reinterpret_cast<HWND>(2), TargetPresentationKind::TransparentOverlay, 10 };
		EnvironmentTarget board{ Bridge::Workspace::Whiteboard, reinterpret_cast<HWND>(3),
			nullptr, TargetPresentationKind::OpaqueWindow, 6 };
		auto unversioned = desktop;
		unversioned.generation = 0;
		if (table.Register(unversioned) || table.Active().primary || !table.Register(desktop) || !table.Register(desktop) ||
			!SameEnvironmentTarget(table.Active(), desktop) || table.Unregister(desktop) ||
			!SameEnvironmentTarget(table.Resolve(Bridge::Workspace::Presentation), desktop) ||
			!SameEnvironmentTarget(table.Resolve(Bridge::Workspace::Whiteboard), desktop)) return false;

		if (!table.Register(board) || !table.Register(board)) return false;
		auto changed = board;
		changed.primary = reinterpret_cast<HWND>(4);
		if (table.Register(changed)) return false;
		++changed.generation;
		if (!table.Register(changed) || table.Register(board) || table.Activate(board) || table.Unregister(board) ||
			!table.Activate(changed) || table.Unregister(changed) || !SameEnvironmentTarget(table.Active(), changed)) return false;
		if (!table.Activate(desktop) || !table.Unregister(changed) || table.Register(changed) || table.Activate(changed)) return false;
		return SameEnvironmentTarget(table.Resolve(Bridge::Workspace::Whiteboard), desktop);
	}

	bool WhiteboardRouteCreationFailures()
	{
		using namespace Targets;
		using enum WhiteboardRoute;
		WhiteboardRoute attempted = Unavailable;
		int attempts = 0;
		auto create = [&](bool flip, bool composition, bool styled, bool succeeds,
			bool forceSequential = false, bool sequentialFails = false)
		{
			attempted = Unavailable;
			attempts = 0;
			return CreateWhiteboardRoute(SelectWhiteboardRoute(flip && !forceSequential, composition), styled, flip,
				[&](WhiteboardRoute route) {
					++attempts;
					attempted = route;
					return succeeds && !(sequentialFails && route == Win7Sequential);
				});
		};
		if (create(true, true, true, true) != Composition || attempted != Composition || attempts != 1 ||
			create(true, true, true, false) != RecreateWithoutRedirectionStyle || attempted != Composition ||
			create(true, false, true, false) != RecreateWithoutRedirectionStyle || attempts != 0) return false;
		if (create(true, false, false, true) != HwndFlip || attempted != HwndFlip ||
			create(true, true, false, true) != HwndFlip || attempted != HwndFlip ||
			create(true, false, false, false) != Unavailable || attempted != HwndFlip) return false;
		return create(false, false, false, true) == Win7Sequential && attempted == Win7Sequential && attempts == 1 &&
			create(false, false, false, false) == Unavailable && attempted == Win7Sequential && attempts == 1 &&
			create(true, true, false, true, true) == Win7Sequential && attempted == Win7Sequential && attempts == 1 &&
			create(true, true, false, true, true, true) == HwndFlip && attempted == HwndFlip && attempts == 2 &&
			create(true, true, false, false, true) == Unavailable && attempted == HwndFlip && attempts == 2;
	}

	bool WhiteboardRecreationRequestIsGenerationScoped()
	{
		Targets::WhiteboardRecreationRequest channel;
		const EnvironmentTarget old{Bridge::Workspace::Whiteboard, reinterpret_cast<HWND>(2),
			nullptr, TargetPresentationKind::OpaqueWindow, 1};
		auto replacement = old;
		++replacement.generation;
		if (channel.Take() || channel.Suspended(old)) return false;
		channel.Publish(old);
		const auto request = channel.Take();
		return request && SameEnvironmentTarget(*request, old) && !channel.Take() &&
			channel.Suspended(old) && !channel.Suspended(replacement);
	}

	bool NextEnvironmentTargetCommitsOrRollsBack()
	{
		Targets::EnvironmentTargetTable table;
		const EnvironmentTarget desktop{Bridge::Workspace::Desktop, reinterpret_cast<HWND>(1),
			nullptr, TargetPresentationKind::TransparentOverlay, 1};
		const EnvironmentTarget original{Bridge::Workspace::Whiteboard, reinterpret_cast<HWND>(2),
			nullptr, TargetPresentationKind::OpaqueWindow, 1};
		auto candidate = original;
		candidate.primary = reinterpret_cast<HWND>(3);
		++candidate.generation;
		if (!table.Register(desktop) || !table.Register(original) || !table.Activate(original) ||
			!table.Register(candidate) || !table.Register(candidate) ||
			!SameEnvironmentTarget(table.Active(), original) ||
			!SameEnvironmentTarget(table.Resolve(original.workspace), original) ||
			!SameEnvironmentTarget(table.Destination(original.workspace), candidate)) return false;

		// 回滚不复用已见过的代次，迟到的旧候选也不能撤销下一次切换。
		if (!table.DiscardNext(candidate) || table.Register(candidate) ||
			!SameEnvironmentTarget(table.Destination(original.workspace), original)) return false;
		auto replacement = candidate;
		++replacement.generation;
		return table.Register(replacement) && !table.DiscardNext(candidate) && table.Activate(replacement) &&
			SameEnvironmentTarget(table.Active(), replacement) &&
			SameEnvironmentTarget(table.Resolve(original.workspace), replacement) &&
			!table.Activate(original) && !table.DiscardNext(replacement);
	}

	bool PresentationSessionsRetireOnlyTheirOwnTarget()
	{
		struct Session
		{
			EnvironmentTarget target;
			const EnvironmentTarget& Target() const noexcept { return target; }
			unsigned* rendererReleases = nullptr;
			unsigned* outputReleases = nullptr;
			bool* retirementReady = nullptr;
			bool Initialize(const EnvironmentTarget& window, unsigned& renderer, unsigned& outputs, bool& ready, bool succeed = true)
			{
				target = window;
				rendererReleases = &renderer;
				outputReleases = &outputs;
				retirementReady = &ready;
				return succeed;
			}
			bool ReleaseSession(bool releaseRenderer) noexcept
			{
				if (!*retirementReady) return false;
				if (releaseRenderer) ++*rendererReleases;
				++*outputReleases;
				target = {};
				return true;
			}
		};
		Targets::PresentationSessions<Session> sessions;
		unsigned rendererReleases = 0, outputReleases = 0;
		bool ready = true;
		EnvironmentTarget desktop{ Bridge::Workspace::Desktop, reinterpret_cast<HWND>(1),
			reinterpret_cast<HWND>(2), TargetPresentationKind::TransparentOverlay, 1 };
		EnvironmentTarget board{ Bridge::Workspace::Whiteboard, reinterpret_cast<HWND>(3),
			nullptr, TargetPresentationKind::TransparentOverlay, 1 };
		auto stale = desktop;
		++stale.generation;
		const auto create = [&](const EnvironmentTarget& target)
		{
			return sessions.Create(target, rendererReleases, outputReleases, ready);
		};
		if (!create(desktop) || create(desktop) || !create(board) ||
			!SameEnvironmentTarget(sessions.Active().Target(), board) || create(stale) || sessions.Remove(stale)) return false;
		ready = false;
		if (sessions.Remove(desktop)) return false;
		ready = true;
		if (!sessions.Remove(desktop) || rendererReleases != 0 || outputReleases != 1 ||
			sessions.Remove(desktop) || !SameEnvironmentTarget(sessions.Active().Target(), board)) return false;
		if (!sessions.Remove(board) || rendererReleases != 1 || outputReleases != 2 ||
			sessions.Active().Target().primary || sessions.Remove(board)) return false;
		// 候选建立失败后，仍能按原身份清理部分建立的资源。
		return !sessions.Create(stale, rendererReleases, outputReleases, ready, false) &&
			sessions.Remove(stale) && !sessions.Active().Target().primary;
	}

	bool RollbackRestoresPresentationSession()
	{
		struct Session
		{
			EnvironmentTarget target;
			unsigned* cleared = nullptr;
			bool* ready = nullptr;
			const EnvironmentTarget& Target() const noexcept { return target; }
			bool Initialize(const EnvironmentTarget& value, unsigned& count, bool& canRelease)
			{
				target = value;
				cleared = &count;
				ready = &canRelease;
				return true;
			}
			bool ReleaseSession(bool releaseRenderer, bool preserveDeviceResources) noexcept
			{
				if (!*ready || !releaseRenderer || !preserveDeviceResources) return false;
				++*cleared;
				target = {};
				return true;
			}
		};
		Targets::PresentationSessions<Session> sessions;
		const auto* address = &sessions.Active();
		const EnvironmentTarget oldTarget{ Bridge::Workspace::Desktop, reinterpret_cast<HWND>(1),
			nullptr, TargetPresentationKind::TransparentOverlay, 7 };
		auto next = oldTarget;
		next.primary = reinterpret_cast<HWND>(2);
		++next.generation;
		unsigned oldClears = 0, newClears = 0;
		bool ready = true;
		if (!sessions.Create(oldTarget, oldClears, ready) || !sessions.Create(next, newClears, ready)) return false;
		ready = false;
		if (sessions.Restore(oldTarget, next) || !SameEnvironmentTarget(sessions.Active().Target(), next)) return false;
		ready = true;
		auto stale = next;
		--stale.generation;
		return !sessions.Restore(oldTarget, stale) && !sessions.Restore(stale, next) &&
			sessions.Restore(oldTarget, next) && &sessions.Active() == address &&
			SameEnvironmentTarget(sessions.Active().Target(), oldTarget) && oldClears == 0 &&
			newClears == 1 && !sessions.Restore(oldTarget, next);
	}

	namespace rt = Inkeys::Drawing::Draw3::Retarget;
	using rt::Step;

	struct TransactionFixture
	{
		rt::Transaction tx;
		rt::FrameIdentity key;
		std::vector<Step> calls;

		// 假 owner、呈现器、保存和窗口执行器只回报操作结果。所有后继步骤由生产核心决定。
		bool Execute(Step expected, bool success = true)
		{
			if (tx.Current() != expected) return false;
			calls.push_back(tx.Current());
			return tx.Complete(expected, success);
		}
		bool Start()
		{
			key.transactionId = 71;
			key.window = 3;
			key.generation = 5;
			key.auxiliary = true;
			key.outputRevision = 6;
			key.workspace = Bridge::Workspace::Presentation;
			key.presentation.emplace();
			key.presentation->sessionRevision = 18;
			key.presentation->pageIndex = 2;
			key.viewportRevision = 7;
			key.contentRevision = 8;
			key.deviceGeneration = 9;
			return tx.Begin(key.transactionId) && Execute(Step::CloseAdmission) && Execute(Step::SaveOldScene);
		}
		bool PrepareHidden()
		{
			return Start() && Execute(Step::StopOldInput) && Execute(Step::StartNewInput) &&
				Execute(Step::PrepareHiddenFrame) && tx.Current() == Step::WaitShown;
		}
		bool StartConfirmation(rt::Backend backend = rt::Backend::Ulw)
		{
			return PrepareHidden() && tx.Shown(tx.Id(), tx.Sequence()) &&
				tx.EstablishFrame(key, backend, 0) && tx.Current() == Step::ConfirmFrame;
		}
		bool FinishRollback()
		{
			return Execute(Step::RestorePresenter) && Execute(Step::StopNewInput) &&
				Execute(Step::StartOldInput) && Execute(Step::RestoreOldFrame) &&
				Execute(Step::OpenOldAdmission) && tx.Current() == Step::RolledBack;
		}
	};

	bool RetargetFullFrameRequiresReadyContent()
	{
		TransactionFixture f;
		if (!f.StartConfirmation(rt::Backend::DComp)) return false;
		// 即使窗口可见、DWM 已 flush，冷页、缺块或仍含概览的全帧都不能推进到 T5a。
		for (const auto content : { rt::FrameContent{false, true, false},
			rt::FrameContent{true, false, false}, rt::FrameContent{true, true, true} })
		{
			if (!f.tx.Observe(f.key, {content.SubmittedEvidence(), true, false, true}, 1) ||
				f.tx.Current() != Step::ConfirmFrame) return false;
		}
		const rt::FrameContent ready{true, true, false};
		return f.tx.Observe(f.key, {ready.SubmittedEvidence(), true, false, true}, 2) &&
			f.tx.Current() == Step::WaitWindowReady && f.tx.Result() == rt::Confirmation::Confirmed;
	}

	bool RetargetCommitRequiresMatchingWindowReady()
	{
		TransactionFixture f;
		if (!f.PrepareHidden()) return false;
		const auto shown = f.tx.Sequence();
		if (f.tx.Begin(f.tx.Id() + 1) || f.tx.Shown(80, shown) || f.tx.Shown(f.tx.Id(), shown - 1) ||
			f.tx.EstablishFrame(f.key, rt::Backend::Ulw, 0) || f.tx.WindowReady(f.tx.Id(), shown, true) ||
			!f.tx.Shown(f.tx.Id(), shown) || !f.tx.EstablishFrame(f.key, rt::Backend::Ulw, 0)) return false;
		if (!f.tx.Observe(f.key, { rt::FrameResult::Presented, true }, 1) ||
			f.tx.Current() != Step::WaitWindowReady || f.tx.Result() != rt::Confirmation::Confirmed) return false;
		const auto ready = f.tx.Sequence();
		if (f.tx.Complete(Step::WaitWindowReady) || f.tx.Complete(Step::Commit) ||
			f.tx.WindowReady(f.tx.Id(), shown, true) || f.tx.WindowReady(72, ready, true) ||
			f.tx.Current() != Step::WaitWindowReady) return false;
		return f.tx.WindowReady(f.tx.Id(), ready, true) && f.Execute(Step::Commit) &&
			f.tx.Current() == Step::Committed && f.calls == std::vector<Step>{ Step::CloseAdmission, Step::SaveOldScene,
				Step::StopOldInput, Step::StartNewInput, Step::PrepareHiddenFrame, Step::Commit } &&
			!f.tx.Invalidate(true) &&
			!f.tx.WindowReady(f.tx.Id(), ready, false) && !f.tx.Begin(f.tx.Id()) && f.tx.Begin(72);
	}

	bool RetargetPreparationRollbackAndUnsafeStop()
	{
		TransactionFixture stop, start, hidden;
		if (!stop.Start() || !stop.Execute(Step::StopOldInput, false) || stop.tx.Current() != Step::SafeFailure ||
			stop.tx.Begin(72) || stop.tx.Complete(Step::StartNewInput)) return false;
		if (!start.Start() || !start.Execute(Step::StopOldInput) || !start.Execute(Step::StartNewInput, false) ||
			!start.Execute(Step::StartOldInput) || !start.Execute(Step::RestoreOldFrame) ||
			!start.Execute(Step::OpenOldAdmission) || start.tx.Current() != Step::RolledBack) return false;
		return hidden.Start() && hidden.Execute(Step::StopOldInput) && hidden.Execute(Step::StartNewInput) &&
			hidden.Execute(Step::PrepareHiddenFrame, false) && hidden.tx.RollbackPoint() == rt::Rollback::A &&
			hidden.FinishRollback();
	}

	bool WhiteboardRecreationRollbackLeavesForPrimary()
	{
		using Switch = WhiteboardEnvironmentSwitch;
		for (auto primary : {Bridge::Workspace::Desktop, Bridge::Workspace::Presentation})
		{
			if (Switch::AfterRecreation(Switch::Result::Committed, primary) ||
				Switch::AfterRecreation(Switch::Result::Pending, primary)) return false;
			for (bool shown : {false, true})
			{
				TransactionFixture f;
				if (shown)
				{
					if (!f.PrepareHidden() || !f.tx.Shown(f.tx.Id(), f.tx.Sequence(), false) ||
						!f.Execute(Step::HideNewWindow)) return false;
				}
				else if (!f.Start() || !f.Execute(Step::StopOldInput) || !f.Execute(Step::StartNewInput) ||
					!f.Execute(Step::PrepareHiddenFrame, false)) return false;
				if (!f.FinishRollback() || Switch::AfterRecreation(Switch::Result::Failed, primary) != primary)
					return false;
			}
		}
		return true;
	}

	bool WhiteboardWindowHandoffOrder()
	{
		using namespace Inkeys::Window;
		using Phase = WhiteboardHandoffPhase;
		using enum WhiteboardWindowOperation;
		for (bool entering : {true, false})
		{
			for (auto failure : {rt::Rollback::None, rt::Rollback::A, rt::Rollback::B, rt::Rollback::C})
			{
				TransactionFixture f;
				bool desk = entering, board = !entering, boardOwnsSetting = !entering, raised = false;
				const auto apply = [&](Phase phase)
				{
					for (auto action : PlanWhiteboardWindowOperations(phase, entering))
					{
						switch (action)
						{
						case ShowDesktop: desk = true; break;
						case ApplyBoard: board = entering; break;
						case MoveSetting: boardOwnsSetting = entering; break;
						case RaiseDesktop: if (boardOwnsSetting || !desk) return false; raised = true; break;
						case HideDesktop: desk = false; break;
						case RestoreDesktop: desk = entering; break;
						case RestoreBoard: board = !entering; break;
						case RestoreSetting: boardOwnsSetting = !entering; break;
						}
						// 先撤旧组再显示新组。owned 窗口不随 owner 隐藏，设置可暂挂在已隐藏的桌面组上；
						// 但白板离开时可能最小化，会连带藏起 owned 窗口，设置必须先离开白板。
						if (boardOwnsSetting && !board) return false;
					}
					return true;
				};
				if (!f.Start() || !f.Execute(Step::StopOldInput) || !f.Execute(Step::StartNewInput) ||
					!f.Execute(Step::PrepareHiddenFrame, failure != rt::Rollback::A)) return false;
				if (failure != rt::Rollback::A)
				{
					if (!apply(Phase::ShowDestination) || desk == entering || board != entering || !f.tx.Shown(f.tx.Id(), f.tx.Sequence()) ||
						!f.tx.EstablishFrame(f.key, rt::Backend::Ulw, 0)) return false;
					if (!f.tx.Observe(f.key, {failure == rt::Rollback::B ? rt::FrameResult::Failed :
						rt::FrameResult::Presented, true}, 1)) return false;
					if (failure != rt::Rollback::B)
					{
						if (!entering)
						{
							const auto obsolete = f.tx.Sequence();
							++f.key.presentation->pageIndex;
							if (!f.tx.Invalidate() || f.tx.WindowReady(f.tx.Id(), obsolete, true) ||
								!f.tx.EstablishFrame(f.key, rt::Backend::Ulw, 2) ||
								!f.tx.Observe(f.key, {rt::FrameResult::Presented, true}, 3)) return false;
						}
						if (!apply(Phase::PrepareCommit) || !f.tx.WindowReady(f.tx.Id(), f.tx.Sequence(), failure != rt::Rollback::C))
							return false;
					}
				}
				if (failure == rt::Rollback::None)
				{
					if (!f.Execute(Step::Commit) || desk == board || board != entering || boardOwnsSetting != board || raised == entering) return false;
				}
				else
				{
					if (f.tx.RollbackPoint() != failure || !apply(Phase::Restore)) return false;
					if (failure != rt::Rollback::A && !f.Execute(failure == rt::Rollback::B ?
						Step::HideNewWindow : Step::RestoreWindowSnapshot)) return false;
					if (!f.FinishRollback() || desk == board || desk != entering || boardOwnsSetting != board) return false;
				}
			}
		}
		return true;
	}

	bool RetargetShowFailureRollsBack()
	{
		TransactionFixture f;
		if (!f.PrepareHidden()) return false;
		const auto sequence = f.tx.Sequence();
		return !f.tx.Shown(f.tx.Id() + 1, sequence, false) && !f.tx.Shown(f.tx.Id(), sequence - 1, false) &&
			f.tx.Shown(f.tx.Id(), sequence, false) && f.tx.RollbackPoint() == rt::Rollback::B &&
			f.tx.Result() == rt::Confirmation::Failed && !f.tx.Shown(f.tx.Id(), sequence, true) &&
			f.Execute(Step::HideNewWindow) && f.FinishRollback();
	}

	bool RetargetPresentationAndWindowRollback()
	{
		TransactionFixture frame, window;
		if (!frame.StartConfirmation() || !frame.tx.Observe(frame.key, { rt::FrameResult::Failed }, 1) ||
			frame.tx.RollbackPoint() != rt::Rollback::B || !frame.Execute(Step::HideNewWindow) ||
			!frame.FinishRollback()) return false;
		return window.StartConfirmation() && window.tx.Observe(window.key, { rt::FrameResult::Presented, true }, 1) &&
			window.tx.WindowReady(window.tx.Id(), window.tx.Sequence(), false) &&
			window.tx.RollbackPoint() == rt::Rollback::C && window.Execute(Step::RestoreWindowSnapshot) &&
			window.FinishRollback();
	}

	bool RetargetStopSettlesOutstandingOwnerRequest()
	{
		TransactionFixture stop, start;
		return stop.Start() && stop.tx.StopHost() && stop.tx.Current() == Step::SafeFailure &&
			!stop.tx.Complete(Step::StopOldInput) && start.Start() && start.Execute(Step::StopOldInput) &&
			start.tx.StopHost() && start.tx.RollbackPoint() == rt::Rollback::A &&
			start.tx.Current() == Step::SafeFailure && !start.tx.Complete(Step::StartNewInput);
	}

	bool RetargetFailureDuringWindowPreparationRestoresSnapshot()
	{
		TransactionFixture f;
		return f.StartConfirmation() && f.tx.Observe(f.key, { rt::FrameResult::Presented, true }, 1) &&
			f.tx.PresentFailed() && f.tx.RollbackPoint() == rt::Rollback::C &&
			f.Execute(Step::RestoreWindowSnapshot) && f.FinishRollback();
	}

	// T5a 已派发后回执作废、退回 T3/T4 再失败：仍须恢复 T0 快照，不能按回滚 B 只隐藏新窗口。
	bool RetargetFailureAfterInvalidatedWindowPreparationRestoresSnapshot()
	{
		TransactionFixture f;
		if (!f.StartConfirmation() || !f.tx.Observe(f.key, { rt::FrameResult::Presented, true }, 1) ||
			f.tx.Current() != Step::WaitWindowReady) return false;
		return f.tx.Invalidate() && f.tx.Current() == Step::RequestShownFrame && f.tx.PresentFailed() &&
			f.tx.RollbackPoint() == rt::Rollback::C && f.tx.Current() == Step::RestoreWindowSnapshot &&
			f.Execute(Step::RestoreWindowSnapshot) && f.FinishRollback();
	}

	bool RetargetRepeatedPresentCannotExtendConfirmation()
	{
		TransactionFixture f;
		if (!f.StartConfirmation(rt::Backend::DComp)) return false;
		const rt::Evidence noFlush{ rt::FrameResult::Presented, true };
		for (std::uint64_t t = 0; t < 15000; t += 100)
			if (!f.tx.Observe(f.key, noFlush, t) || f.tx.Current() != Step::ConfirmFrame) return false;
		return f.tx.Observe(f.key, noFlush, 15000) && f.tx.Result() == rt::Confirmation::Unconfirmed &&
			f.tx.Current() == Step::WaitWindowReady && f.tx.WindowReady(f.tx.Id(), f.tx.Sequence(), true) &&
			f.Execute(Step::Commit) && f.tx.Current() == Step::Committed;
	}

	bool RetargetBudgetBackoffAndFirstEvidence()
	{
		TransactionFixture f;
		if (!f.StartConfirmation(rt::Backend::Win7Aero)) return false;
		std::uint64_t now = 0;
		for (const unsigned delay : std::array<unsigned, 5>{ 250, 500, 1000, 2000, 2000 })
		{
			if (!f.tx.Observe(f.key, {}, now) || f.tx.RetryAt() != now + delay) return false;
			now += delay;
		}
		const rt::Evidence arrived{ rt::FrameResult::Presented };
		if (!f.tx.Observe(f.key, arrived, 14999) || f.tx.RetryAt() != 15249 ||
			!f.tx.Observe(f.key, arrived, 15000) || f.tx.Current() != Step::ConfirmFrame) return false;
		// 首次可见转入独立的 flush 预算；相同的两项证据不能再次清零。
		const rt::Evidence visible{ rt::FrameResult::Presented, true };
		if (!f.tx.Observe(f.key, visible, 29998) || f.tx.RetryAt() != 30248 ||
			!f.tx.Observe(f.key, visible, 44997) || f.tx.RetryAt() != 44998) return false;
		return f.tx.Observe(f.key, visible, 44998) && f.tx.Result() == rt::Confirmation::Unconfirmed;
	}

	bool RetargetBackendEvidence()
	{
		for (const auto backend : std::array{ rt::Backend::DComp, rt::Backend::HwndFlip,
			rt::Backend::Win7Aero, rt::Backend::Win7Basic, rt::Backend::Ulw })
		{
			TransactionFixture f;
			if (!f.StartConfirmation(backend) ||
				!f.tx.Observe(f.key, { rt::FrameResult::Pending, true, false, true }, 0) ||
				f.tx.Current() != Step::ConfirmFrame) return false;
			if (!f.tx.Observe(f.key, { rt::FrameResult::Presented, true, true, false }, 1)) return false;
			if (backend != rt::Backend::Ulw)
			{
				if (f.tx.Current() != Step::ConfirmFrame ||
					!f.tx.Observe(f.key, { rt::FrameResult::Pending, true }, 2)) return false;
				if (backend != rt::Backend::Win7Basic && (f.tx.Current() != Step::ConfirmFrame ||
					!f.tx.Observe(f.key, { rt::FrameResult::Pending, true, false, true }, 3))) return false;
			}
			if (f.tx.Current() != Step::WaitWindowReady || f.tx.Result() != rt::Confirmation::Confirmed) return false;
		}
		for (const auto win7 : { rt::Backend::Win7Aero, rt::Backend::Win7Basic })
		{
			TransactionFixture f;
			const rt::Evidence occluded{ rt::FrameResult::Occluded, true, false, true };
			if (!f.StartConfirmation(win7) || !f.tx.Observe(f.key, occluded, 0) ||
				f.tx.Current() != Step::ConfirmFrame || !f.tx.Observe(f.key, occluded, 15000) ||
				f.tx.Result() != rt::Confirmation::Failed || f.tx.Current() != Step::HideNewWindow) return false;
		}
		return true;
	}

	bool RetargetPptChangesInvalidateReceipts()
	{
		TransactionFixture f;
		if (!f.StartConfirmation()) return false;
		const rt::Evidence frame{ rt::FrameResult::Presented, true };
		const auto initial = f.key;
		if (!f.tx.Observe(initial, frame, 1)) return false;
		const auto oldWindowReady = f.tx.Sequence();
		for (const unsigned page : { 3U, 8U, 4U })
		{
			const auto previous = f.key;
			f.key.presentation->pageIndex = page;
			if (!f.tx.Invalidate() || f.tx.Current() != Step::RequestShownFrame ||
				!f.tx.EstablishFrame(f.key, rt::Backend::Ulw, 2) || f.tx.Observe(previous, frame, 3) ||
				!f.tx.Observe(f.key, frame, 4) || f.tx.WindowReady(f.tx.Id(), oldWindowReady, true)) return false;
		}
		// 放映结束改在同一个桌面 HWND 准备桌面文档；不能继续接受之前的 PPT 窗口准备回执。
		const auto page = f.key;
		f.key.workspace = Bridge::Workspace::Desktop;
		f.key.presentation.reset();
		return f.tx.Invalidate(true) && f.Execute(Step::PrepareHiddenFrame) &&
			f.tx.Shown(f.tx.Id(), f.tx.Sequence()) && f.tx.EstablishFrame(f.key, rt::Backend::Ulw, 5) &&
			!f.tx.Observe(page, frame, 6) && f.tx.Observe(f.key, frame, 6) &&
			f.tx.WindowReady(f.tx.Id(), f.tx.Sequence(), true) && f.Execute(Step::Commit);
	}

	bool RetargetRejectsEveryStaleFrameField()
	{
		TransactionFixture f;
		if (!f.StartConfirmation()) return false;
		std::array<rt::FrameIdentity, 12> keys;
		keys.fill(f.key);
		++keys[0].transactionId;
		++keys[1].window;
		++keys[2].generation;
		keys[3].auxiliary = !keys[3].auxiliary;
		++keys[4].outputRevision;
		keys[5].workspace = Bridge::Workspace::Whiteboard;
		++keys[6].presentation->sessionRevision;
		++keys[7].presentation->pageIndex;
		++keys[8].viewportRevision;
		++keys[9].contentRevision;
		++keys[10].deviceGeneration;
		++keys[11].pageRevision;
		for (const auto& stale : keys)
			if (f.tx.Observe(stale, { rt::FrameResult::Failed }, 1) || f.tx.Current() != Step::ConfirmFrame) return false;
		return f.tx.Observe(f.key, { rt::FrameResult::Presented, true }, 1) && f.tx.Current() == Step::WaitWindowReady;
	}

	bool EnvironmentResetPreservesAliases()
	{
		DrawingEnvironments env;
		auto& desktop = env.desktop;
		auto& board = env.whiteboard;
		auto& ppt = env.presentation;
		auto& pages = board.pages;
		auto& workspace = env.activeWorkspace;
		workspace = Bridge::Workspace::Whiteboard;
		desktop.slot.document.emplace(Guid(1));
		desktop.journal.epoch = 5;
		desktop.journal.pendingWrites = 2;
		desktop.clearGeneration = 3;
		desktop.clearRecovery.emplace();
		desktop.clearArchivePath = L"clear.uink";
		desktop.recoveryDurable.emplace();
		board.slot.document.emplace(Guid(2));
		pages.resize(3);
		board.themes.resize(3);
		board.viewports.Remember(2, { -91, 43, 1 });
		board.loading = 2;
		board.loadingGeneration = board.nextLoadGeneration = 5;
		board.loadingCommand = CanvasCommandType::SetPage;
		board.pageReady.emplace();
		board.previousLoad.emplace();
		board.previousReady.emplace();
		board.readFailed = board.recoveryDurablePending = true;
		board.generation = 8;
		// 空根不会创建文件，也能覆盖真实 store 析构与 worker 回收。
		board.store.emplace(PagedInkStoreOptions{});
		desktop.store.emplace(PagedInkStoreOptions{});
		ppt.isolatedSlot.document.emplace(Guid(3));
		ppt.slots[PresentationLaneKey{}].slotGeneration = 9;
		ppt.evictionWake = true;
		ppt.nextSlotGeneration = 10;
		ppt.activeKey.emplace();
		ppt.activeTarget.emplace();
		ppt.activePages.resize(1);
		ppt.activeRetainedSlides.push_back({ {}, InkPage(Guid(4)), {}, {} });
		ppt.activeStore = &*board.store;
		ppt.persistenceInitialized = ppt.emptyLaneVerified = ppt.loadPending = true;
		ppt.slotGeneration = 9;
		env.document.emplace(Guid(5));
		env.pageRuntimeStates.resize(2);
		env.currentPageIndex = 1;
		env.Reset();

		const auto viewport = board.viewports.Recall(2);
		const bool reset = workspace == Bridge::Workspace::Desktop && !env.document &&
			env.pageRuntimeStates.empty() && env.currentPageIndex == 0 && !env.ActivePage() &&
			!desktop.slot.document && desktop.journal.epoch == 1 && desktop.journal.pendingWrites == 0 &&
			!desktop.store && !desktop.clearRecovery && !desktop.recoveryDurable &&
			desktop.clearArchivePath.empty() && desktop.clearGeneration == 0 &&
			!board.slot.document && pages.empty() && board.themes.empty() && viewport.x == 0 && viewport.y == 0 &&
			!board.loading && board.loadingGeneration == 0 && board.nextLoadGeneration == 0 &&
			board.loadingCommand == CanvasCommandType::NextPage && !board.pageReady &&
			!board.previousLoad && !board.previousReady && !board.readFailed && !board.store &&
			!board.recoveryDurablePending && board.generation == 1 &&
			!ppt.isolatedSlot.document && ppt.slots.empty() && !ppt.evictionWake && ppt.nextSlotGeneration == 1 &&
			!ppt.activeKey && !ppt.activeTarget && ppt.activeRetainedSlides.empty() && ppt.activePages.empty() &&
			!ppt.activeStore && !ppt.persistenceInitialized && !ppt.emptyLaneVerified && !ppt.loadPending &&
			ppt.slotGeneration == 0;
		pages.emplace_back();
		return reset && &pages == &env.whiteboard.pages && env.whiteboard.pages.size() == 1;
	}

	bool ViewBindingTracksContentAndTransform()
	{
		DrawingEnvironments env;
		env.document.emplace(Guid(1));
		for (const auto id : std::array<std::uint8_t, 2>{ 2, 3 })
		{
			InkPage page{ Guid(id) };
			if (!page.GetOrCreateCanvas(kDefaultDeviceKey) || !env.document->AppendPage(std::move(page))) return false;
		}
		PresentationTarget target;
		const POINT origin{ -123, 81 };
		auto bind = [&](LONG width, float dpi)
		{
			UpdateCanvasViewBinding(target, env, {}, origin, width, 300, dpi);
			return target.transform.revision;
		};
		const auto& view = target.canvasViews.front();
		if (bind(400, 1) != 1 || bind(400, 1) != 1 || view.content.page != env.ActivePage()) return false;
		env.currentPageIndex = 1;
		if (bind(400, 1) != 2 || view.content.identity.pageGuid != Guid(3).Bytes() ||
			view.content.document != &*env.document || view.content.page != env.ActivePage()) return false;
		if (!view.content.canvas->SetViewport({ -64, 39, 1 }) || bind(400, 1) != 3) return false;
		if (bind(640, 1) != 4 || bind(640, 1.5f) != 5 || bind(640, 1.5f) != 5) return false;

		// 冷读可保留 GUID 和视口而替换底层画布，修订不变也要重新绑定借用地址。
		InkPage restored{ Guid(3) };
		auto* restoredCanvas = restored.GetOrCreateCanvas(kDefaultDeviceKey);
		if (!restoredCanvas || !restoredCanvas->SetViewport({ -64, 39, 1 }) ||
			!env.document->ReplacePage(1, std::move(restored)) || bind(640, 1.5f) != 5 ||
			view.content.canvas != env.ActiveCanvas()) return false;

		const draw3::shapes::Vec2 point{ 20.25f, 15.5f };
		const auto& hit = HitCanvasView(target, point);
		const auto world = TargetPointToContent(target, hit, point);
		const auto screen = target.transform.ContentOriginOnScreen();
		return &hit == &view && view.revision == target.transform.revision &&
			view.clipInTarget.right == 640 && view.clipInTarget.bottom == 300 &&
			target.transform.dpiScale == 1.5f && world.x == -43.75f && world.y == 54.5f &&
			screen.x + world.x == origin.x + point.x && screen.y + world.y == origin.y + point.y;
	}
}

int RunDraw3EnvironmentTests()
{
	int failures = 0;
	if (!RoutedHoverAndWithdrawnContacts()) { std::fputs("FAIL RoutedHoverAndWithdrawnContacts\n", stderr); ++failures; }
	if (!RoutedShortTapAndDrag()) { std::fputs("FAIL RoutedShortTapAndDrag\n", stderr); ++failures; }
	if (!RoutedButtonClickFollowsClaimedContact()) { std::fputs("FAIL RoutedButtonClickFollowsClaimedContact\n", stderr); ++failures; }
	if (!RoutedControlAndCanvasContactsKeepTheirDownOwner()) { std::fputs("FAIL RoutedControlAndCanvasContactsKeepTheirDownOwner\n", stderr); ++failures; }
	if (!RoutedEarlyUpBeforeDequeue()) { std::fputs("FAIL RoutedEarlyUpBeforeDequeue\n", stderr); ++failures; }
	if (!RoutedTrajectoryRetainsInterleavedMoves()) { std::fputs("FAIL RoutedTrajectoryRetainsInterleavedMoves\n", stderr); ++failures; }
	if (!RoutedTouchCursorLifecycle()) { std::fputs("FAIL RoutedTouchCursorLifecycle\n", stderr); ++failures; }
	if (!RoutedCancellationBoundaries()) { std::fputs("FAIL RoutedCancellationBoundaries\n", stderr); ++failures; }
	if (!RoutedMailboxKeepsPublishedHitFrame()) { std::fputs("FAIL RoutedMailboxKeepsPublishedHitFrame\n", stderr); ++failures; }
	if (!RoutedActionRequiresOriginalContact()) { std::fputs("FAIL RoutedActionRequiresOriginalContact\n", stderr); ++failures; }
	if (!RoutedMailboxReservationAndRetirement()) { std::fputs("FAIL RoutedMailboxReservationAndRetirement\n", stderr); ++failures; }
	if (!RoutedMailboxAcknowledgesCancel()) { std::fputs("FAIL RoutedMailboxAcknowledgesCancel\n", stderr); ++failures; }
	if (!RoutedMouseAndTouchpadArbitration()) { std::fputs("FAIL RoutedMouseAndTouchpadArbitration\n", stderr); ++failures; }
	if (!SurfaceCapacityPolicies()) { std::fputs("FAIL SurfaceCapacityPolicies\n", stderr); ++failures; }
	if (!LayerDiagnosticsTrackAcceptedTiles()) { std::fputs("FAIL LayerDiagnosticsTrackAcceptedTiles\n", stderr); ++failures; }
	if (!LayerTableFollowsTargetSession()) { std::fputs("FAIL LayerTableFollowsTargetSession\n", stderr); ++failures; }
	if (!LayerBatchPublishesOnlyOnAcceptance()) { std::fputs("FAIL LayerBatchPublishesOnlyOnAcceptance\n", stderr); ++failures; }
	if (!LayerFinalFrameRequiresAcceptance()) { std::fputs("FAIL LayerFinalFrameRequiresAcceptance\n", stderr); ++failures; }
	if (!ShapeEditorManualDamageUsesLocalPlan()) { std::fputs("FAIL ShapeEditorManualDamageUsesLocalPlan\n", stderr); ++failures; }
	if (!ManualLayerDamageAndPublication()) { std::fputs("FAIL ManualLayerDamageAndPublication\n", stderr); ++failures; }
	if (!ManualDamageRectangleLimit()) { std::fputs("FAIL ManualDamageRectangleLimit\n", stderr); ++failures; }
	if (!ManualCleanCanvasLifetime()) { std::fputs("FAIL ManualCleanCanvasLifetime\n", stderr); ++failures; }
	if (!EnvironmentDiagnosticFormat()) { std::fputs("FAIL EnvironmentDiagnosticFormat\n", stderr); ++failures; }
	if (!UnloadDiagnosticFormat()) { std::fputs("FAIL UnloadDiagnosticFormat\n", stderr); ++failures; }
	if (!UnloadRequiresConfirmedHealthyPage()) { std::fputs("FAIL UnloadRequiresConfirmedHealthyPage\n", stderr); ++failures; }
	if (!PresentationColdReadRejectsStaleTargets()) { std::fputs("FAIL PresentationColdReadRejectsStaleTargets\n", stderr); ++failures; }
	if (!ColdPresentationTailSupportsStrokeUndo()) { std::fputs("FAIL ColdPresentationTailSupportsStrokeUndo\n", stderr); ++failures; }
	if (!GpuPoolWatermarkFollowsPhysicalPages()) { std::fputs("FAIL GpuPoolWatermarkFollowsPhysicalPages\n", stderr); ++failures; }
	if (!UnavailableVideoMemoryIsDistinctFromZero()) { std::fputs("FAIL UnavailableVideoMemoryIsDistinctFromZero\n", stderr); ++failures; }
	if (!WhiteboardRecreationRollbackLeavesForPrimary()) { std::fputs("FAIL WhiteboardRecreationRollbackLeavesForPrimary\n", stderr); ++failures; }
	if (!WhiteboardRouteCreationFailures()) { std::fputs("FAIL WhiteboardRouteCreationFailures\n", stderr); ++failures; }
	if (!WhiteboardRecreationRequestIsGenerationScoped()) { std::fputs("FAIL WhiteboardRecreationRequestIsGenerationScoped\n", stderr); ++failures; }
	if (!NextEnvironmentTargetCommitsOrRollsBack()) { std::fputs("FAIL NextEnvironmentTargetCommitsOrRollsBack\n", stderr); ++failures; }
	if (!EnvironmentTargetsRejectStaleGenerations()) { std::fputs("FAIL EnvironmentTargetsRejectStaleGenerations\n", stderr); ++failures; }
	if (!PresentationSessionsRetireOnlyTheirOwnTarget()) { std::fputs("FAIL PresentationSessionsRetireOnlyTheirOwnTarget\n", stderr); ++failures; }
	if (!EnvironmentResetPreservesAliases()) { std::fputs("FAIL EnvironmentResetPreservesAliases\n", stderr); ++failures; }
	if (!ViewBindingTracksContentAndTransform()) { std::fputs("FAIL ViewBindingTracksContentAndTransform\n", stderr); ++failures; }
	if (!RollbackRestoresPresentationSession()) { std::fputs("FAIL RollbackRestoresPresentationSession\n", stderr); ++failures; }
	if (!RetargetFullFrameRequiresReadyContent()) { std::fputs("FAIL RetargetFullFrameRequiresReadyContent\n", stderr); ++failures; }
	if (!RetargetCommitRequiresMatchingWindowReady()) { std::fputs("FAIL RetargetCommitRequiresMatchingWindowReady\n", stderr); ++failures; }
	if (!RetargetPreparationRollbackAndUnsafeStop()) { std::fputs("FAIL RetargetPreparationRollbackAndUnsafeStop\n", stderr); ++failures; }
	if (!WhiteboardWindowHandoffOrder()) { std::fputs("FAIL WhiteboardWindowHandoffOrder\n", stderr); ++failures; }
	if (!RetargetShowFailureRollsBack()) { std::fputs("FAIL RetargetShowFailureRollsBack\n", stderr); ++failures; }
	if (!RetargetPresentationAndWindowRollback()) { std::fputs("FAIL RetargetPresentationAndWindowRollback\n", stderr); ++failures; }
	if (!RetargetStopSettlesOutstandingOwnerRequest()) { std::fputs("FAIL RetargetStopSettlesOutstandingOwnerRequest\n", stderr); ++failures; }
	if (!RetargetFailureDuringWindowPreparationRestoresSnapshot()) { std::fputs("FAIL RetargetFailureDuringWindowPreparationRestoresSnapshot\n", stderr); ++failures; }
	if (!RetargetFailureAfterInvalidatedWindowPreparationRestoresSnapshot()) { std::fputs("FAIL RetargetFailureAfterInvalidatedWindowPreparationRestoresSnapshot\n", stderr); ++failures; }
	if (!RetargetRepeatedPresentCannotExtendConfirmation()) { std::fputs("FAIL RetargetRepeatedPresentCannotExtendConfirmation\n", stderr); ++failures; }
	if (!RetargetBudgetBackoffAndFirstEvidence()) { std::fputs("FAIL RetargetBudgetBackoffAndFirstEvidence\n", stderr); ++failures; }
	if (!RetargetBackendEvidence()) { std::fputs("FAIL RetargetBackendEvidence\n", stderr); ++failures; }
	if (!RetargetPptChangesInvalidateReceipts()) { std::fputs("FAIL RetargetPptChangesInvalidateReceipts\n", stderr); ++failures; }
	if (!RetargetRejectsEveryStaleFrameField()) { std::fputs("FAIL RetargetRejectsEveryStaleFrameField\n", stderr); ++failures; }
	return failures;
}
