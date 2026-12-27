#define NOMINMAX
#include <Windows.h>
#include "../support/Record.h"
#include <atomic>
#include <chrono>
#include <coroutine>
#include <cstdint>
#include <optional>
#include "../../Inkeys/Inkeys/UI/Bar/Bar.RoutedInput.h"
#include <utility>

#include <algorithm>
#include <array>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include "../../Inkeys/Inkeys/UI/Ppt/Ppt.Recovery.h"
#include <thread>

import Inkeys.UI.UI3.Interaction;
import Inkeys.UI.Bar.Atomic;

using namespace Inkeys::UI::UI3;

namespace
{
	int failures = 0;
	void Check(bool value, std::string_view name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(value, name, where);
		if (!value) { ++failures; std::cerr << "FAIL " << name << '\n'; }
	}
	struct Input
	{
		unsigned surface = 0, contact = 0, serial = 0;
		ButtonPointerEvent kind = ButtonPointerEvent::Move;
	};
	bool Coalesce(const Input& previous, const Input& next)
	{
		return previous.kind == ButtonPointerEvent::Move && next.kind == ButtonPointerEvent::Move
			&& previous.surface == next.surface && previous.contact == next.contact;
	}
	void TestCanvasRecoveryProjection()
	{
		using namespace Inkeys::Drawing::Draw3;
		using namespace Inkeys::UI;
		Bridge::ProductState desired;
		desired.workspace = Bridge::Workspace::Presentation;
		Bridge::PresentationTarget target;
		target.key.bytes[0] = 1; target.sessionRevision = 7; target.targetRevision = 9;
		target.sourceIdentity = "path:c:\\recovery.pptx"; target.totalPages = 2;
		desired.presentationTarget = std::make_shared<const Bridge::PresentationTarget>(target);
		CanvasRecoveryState fault;
		fault.status = CanvasRecoveryStatus::ProtectedConflict;
		fault.reason = CanvasRecoveryReason::TopologyConflict;
		fault.workspace = desired.workspace; fault.presentationTarget = Bridge::ReadyIdentityFor(target);
		fault.revision = 11; fault.retryAvailable = true;
		const auto view = PptRecovery::Project(fault, desired, 7, false, false);
		Check(view.kind == PptRecovery::Kind::Conflict && view.CanRetry(view), "current conflict has an exact retry token");
		Check(PptRecovery::Project(fault, desired, 7, true, false).kind == PptRecovery::Kind::None,
			"whiteboard transaction cannot publish PPT recovery interaction");
		Check(PptRecovery::Project(fault, desired, 8, false, false).kind == PptRecovery::Kind::None,
			"old presentation session cannot publish current fault");
		Check(!PptRecovery::Project(fault, desired, 7, false, true).CanRetry(view), "fatal consumer cannot be restarted by UI retry");
		auto newer = view; ++newer.revision;
		Check(!newer.CanRetry(view), "late retry click cannot claim a newer fault");
		++target.targetRevision;
		desired.presentationTarget = std::make_shared<const Bridge::PresentationTarget>(target);
		Check(PptRecovery::Project(fault, desired, 7, false, false).kind == PptRecovery::Kind::None,
			"new target retires old recovery UI");
	}

	void TestBarRuntimeIsolation()
	{
		BarPointerCancellation firstPointer, secondPointer;
		BarFrameSignals firstFrame, secondFrame;
		std::atomic<unsigned long long> serial{ 2 }, session{ 7 };
		std::atomic<bool> dragging{ true };
		firstPointer.activeOrdinal.store(11);
		secondPointer.activeOrdinal.store(11);
		Check(firstPointer.RequestForDrag(7, serial, session, dragging)
			&& firstPointer.requestedOrdinal.load() == 11 && secondPointer.requestedOrdinal.load() == 0,
			"bar drag cancellation stays with the instance even for equal pointer ordinals");
		firstFrame.sustainFlag = true;
		firstFrame.renderOnceFlag = true;
		firstFrame.wait.Notify();
		Check(firstFrame.wait.CurrentGeneration() == 1 && secondFrame.wait.CurrentGeneration() == 0
			&& !secondFrame.sustainFlag && !secondFrame.renderOnceFlag.exchange(false)
			&& firstFrame.renderOnceFlag.exchange(false) && firstFrame.sustainFlag,
			"bar wake generation and frame requests are consumed by their own instance");
	}

	void TestRoutedBarMailbox()
	{
		namespace Route = Inkeys::UI::Bar::Input;
		using Route::Pointer::Kind;
		using Mailbox = Route::RoutedInputMailbox<unsigned, 4>;
		Mailbox first, second;
		Route::BarPointerInput input{};
		input.sample = {Kind::Down, Route::Pointer::Source::Pen};
		input.sample.generation = 42; input.sample.contact = 7; input.sample.device = 91;
		input.captureToken = 123;
		Check(first.Push(input, 10) && second.Push(input, 20), "two bars admit the same contact independently");
		auto move = input;
		move.sample.kind = Kind::Move;
		for (int x = 0; x <= 100; ++x)
		{
			move.layoutPoint.x = x;
			Check(first.Push(move, {}), "moves coalesce within one claim");
		}
		auto wrong = move;
		++wrong.sample.generation;
		Check(!first.Push(wrong, {}), "old contact identity cannot borrow a capture token");
		auto up = input;
		up.sample.kind = Kind::Up;
		Check(first.Push(up, {}), "terminal uses the reserved slot");
		++input.sample.generation;
		++input.captureToken;
		Check(!first.Push(input, 30), "one free slot cannot admit Down");
		Mailbox::Entry item;
		Check(first.Pop(item) && item.input.sample.kind == Kind::Down && item.action == 10, "queued tap retains Down");
		Check(first.Push(input, 30), "two free slots admit a new contact");
		Check(first.CancelContacts(true) && !first.Push(up, {}), "freeze closes admission");
		Check(first.Pop(item) && item.input.sample.kind == Kind::Move && item.input.layoutPoint.x == 100, "only latest Move survives");
		Check(first.Pop(item) && item.input.sample.kind == Kind::Up && item.action == 10, "original terminal remains ordered");
		Check(first.Pop(item) && item.input.sample.kind == Kind::Down && item.action == 30, "second Down remains ordered");
		Check(first.Pop(item) && item.input.sample.kind == Kind::Cancel && item.action == 30
			&& item.input.captureToken == input.captureToken && first.FrozenAndEmpty(), "freeze delivers Cancel under congestion");
		Check(second.Push(up, {}) && second.Pop(item) && item.action == 20 && item.input.sample.kind == Kind::Down
			&& second.Pop(item) && item.input.sample.kind == Kind::Up && !second.Pop(item), "retiring one bar leaves peer untouched");
	}

	void TestMailboxBoundaries()
	{
		InteractionMailbox<Input, 8> mailbox;
		Check(mailbox.Push({ 1, 5, 1, ButtonPointerEvent::Down }, Coalesce), "ui3 mailbox accepts Down");
		for (unsigned serial = 2; serial != 1002; ++serial)
			Check(mailbox.Push({ 1, 5, serial, ButtonPointerEvent::Move }, Coalesce), "ui3 consecutive Move coalesces");
		Check(mailbox.Push({ 2, 5, 1002, ButtonPointerEvent::Down }, Coalesce), "ui3 other surface preserves boundary");
		Check(mailbox.Push({ 1, 5, 1003, ButtonPointerEvent::Up }, Coalesce), "ui3 mailbox accepts Up");
		Input event;
		Check(mailbox.Pop(event) && event.serial == 1, "ui3 Down remains first");
		Check(mailbox.Pop(event) && event.serial == 1001, "ui3 last consecutive Move retained");
		Check(mailbox.Pop(event) && event.surface == 2 && event.serial == 1002, "ui3 targets remain ordered");
		Check(mailbox.Pop(event) && event.kind == ButtonPointerEvent::Up, "ui3 Up remains last");
		Check(!mailbox.Pop(event), "ui3 move storm stays bounded");
		for (unsigned index = 0; index != 8; ++index)
			Check(mailbox.Push({ index, 0, index, ButtonPointerEvent::Down }, Coalesce), "ui3 capacity admits exact bound");
		Check(!mailbox.Push({ 9, 0, 9, ButtonPointerEvent::Up }, Coalesce), "ui3 overflow reported");
		Check(mailbox.ConsumeOverflow() && !mailbox.ConsumeOverflow(), "ui3 overflow cancellation is consumed once");
		Check(!mailbox.Pop(event), "ui3 overflow discards complete in-flight gesture");
		const auto revision = mailbox.Revision(); mailbox.Wake();
		const auto before = std::chrono::steady_clock::now();
		mailbox.WaitUntil(before + std::chrono::seconds(1), revision);
		Check(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(100), "ui3 wake before wait is retained");
	}
	void TestPointerState()
	{
		std::array<ButtonPointerState, 5> states;
		Check(states[0].Update(ButtonPointerEvent::Down, 7).pressed == 7, "ui3 standard Down captures identity");
		Check(states[4].Update(ButtonPointerEvent::Down, 8).pressed == 8, "ui3 independent surface can press");
		Check(states[4].Update(ButtonPointerEvent::Up, 8).activate == 8, "ui3 independent surface can release");
		Check(states[0].Update(ButtonPointerEvent::Up, 7).activate == 7, "ui3 first surface retains its contact");
		states[1].Update(ButtonPointerEvent::Down, 9);
		states[1].Update(ButtonPointerEvent::Move, 10);
		Check(states[1].Update(ButtonPointerEvent::Up, 9).activate == 0, "ui3 drag-out cannot reactivate on Up");
		states[2].Update(ButtonPointerEvent::Down, 11);
		Check(states[2].Update(ButtonPointerEvent::Cancel, 11).pressed == 0, "ui3 Cancel releases pressed state");
		Check(states[2].Update(ButtonPointerEvent::Up, 11).activate == 0, "ui3 stale Up after Cancel has no action");

		ButtonPointerState clicked;
		const POINT anchor{ 120, 240 };
		Check(clicked.Update(ButtonPointerEvent::Move, 12, anchor).hover == 12,
			"ui3 pointer hover starts from a real hit");
		Check(clicked.Update(ButtonPointerEvent::Down, 12, anchor).pressed == 12,
			"ui3 pointer Down starts a new gesture");
		const auto released = clicked.Update(ButtonPointerEvent::Up, 12, anchor);
		Check(released.activate == 12 && released.pressed == 0 && released.hover == 0,
			"ui3 Up activates once and clears press and hover");
		Check(clicked.Update(ButtonPointerEvent::Move, 12, anchor).hover == 0,
			"ui3 same-screen-coordinate Move stays suppressed after Up");
		Check(clicked.Update(ButtonPointerEvent::Move, 12).hover == 0,
			"ui3 coordinate-less Move cannot accidentally rehover after an anchored Up");
		Check(clicked.Update(ButtonPointerEvent::Move, 12, POINT{ 121, 240 }).hover == 12,
			"ui3 real screen movement restores hover");
		clicked.Update(ButtonPointerEvent::Down, 12, anchor);
		clicked.Update(ButtonPointerEvent::Up, 12, anchor);
		clicked.Update(ButtonPointerEvent::Leave, 0, anchor);
		Check(clicked.Update(ButtonPointerEvent::Move, 12, anchor).hover == 12,
			"ui3 Leave resets click hover suppression");
		clicked.Update(ButtonPointerEvent::Down, 12, anchor);
		clicked.Update(ButtonPointerEvent::Up, 12, anchor);
		clicked.Update(ButtonPointerEvent::Cancel, 0, anchor);
		Check(clicked.Update(ButtonPointerEvent::Move, 12, anchor).hover == 12,
			"ui3 Cancel resets click hover suppression");
		clicked.Update(ButtonPointerEvent::Down, 12, anchor);
		clicked.Update(ButtonPointerEvent::Up, 12, anchor);
		clicked.Reset();
		Check(clicked.Update(ButtonPointerEvent::Move, 12, anchor).hover == 12,
			"ui3 Reset clears click hover suppression");
	}
	struct Continuation
	{
		std::coroutine_handle<> suspended;
		bool await_ready() const noexcept { return false; }
		void await_suspend(std::coroutine_handle<> handle) noexcept { suspended = handle; }
		void await_resume() const noexcept {}
		void Resume() { auto handle = std::exchange(suspended, {}); handle.resume(); }
	};
	InteractionTask<int> WaitForGesture(Continuation& wait, unsigned& frames)
	{
		struct Frame { unsigned& count; ~Frame() { ++count; } } frame{ frames };
		co_await wait;
		co_return 3;
	}
	InteractionTask<int> ParentGesture(Continuation& wait, unsigned& frames, int& result)
	{
		result = co_await WaitForGesture(wait, frames);
		co_return result + 1;
	}
	void TestContinuations()
	{
		Continuation wait; unsigned frames = 0; int result = 0;
		auto mainGesture = ParentGesture(wait, frames, result); mainGesture.Start();
		Check(!mainGesture.Done() && wait.suspended, "ui3 nested gesture yields to owner");
		ButtonPointerState paging;
		paging.Update(ButtonPointerEvent::Down, 20);
		Check(paging.Update(ButtonPointerEvent::Up, 20).activate == 20 && !mainGesture.Done(),
			"ui3 paging continues while main coroutine awaits");
		wait.Resume();
		Check(mainGesture.Done() && result == 3 && frames == 1, "ui3 nested continuation resumes exactly once");
		mainGesture.Rethrow();
		Continuation cancelledWait; int unused = 0;
		{ auto cancelled = ParentGesture(cancelledWait, frames, unused); cancelled.Start(); }
		Check(frames == 2, "ui3 shutdown destroys suspended child gesture frame");
	}

}

int RunUi3InputTests()
{
	TestBarRuntimeIsolation();
	TestCanvasRecoveryProjection();
	TestRoutedBarMailbox();
	TestMailboxBoundaries(); TestPointerState(); TestContinuations();
	return failures;
}

INKEYS_SUITE("input", "[pure][ui3]", RunUi3InputTests);
