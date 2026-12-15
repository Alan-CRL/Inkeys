#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.MouseInput.h"
#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.SpeedEraser.h"
#include <chrono>
#include <deque>
#include <condition_variable>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <mutex>
#include <thread>

import Inkeys.Drawing.Draw3.contact_input;
import Inkeys.Drawing.Draw3.canvas_command;

namespace
{
	using namespace Inkeys::Drawing::Draw3;
	using Mouse = Detail::MouseInputState<ContactInputCoordinator, ContactSnapshot,
		InputDeviceType, ContactPhase>;

	bool Expect(bool condition, const char* name, int& failures)
	{
		if (!condition)
		{
			std::cerr << "[Draw3MouseInput] failed: " << name << '\n';
			++failures;
		}
		return condition;
	}

	ContactHandle Take(ContactInputCoordinator& input, int& failures)
	{
		ContactRecord* record = nullptr;
		// 页边界准入会发布 General ControlWake；遵守真实 ingress 合同，先消费并确认控制标记。
		while (input.TryDequeue(record))
		{
			if (record) return { record, record->Generation() };
			input.AcknowledgeControlWake();
		}
		Expect(false, "actual Coordinator Down", failures);
		return {};
	}

	void ExpectPhase(ContactInputCoordinator& input, ContactHandle handle,
		ContactPhase phase, const char* name, int& failures)
	{
		ContactSnapshot snapshot;
		Expect(handle && input.TryReadSnapshot(handle, snapshot) && snapshot.phase == phase,
			name, failures);
	}

	void TestExternalRetargetPreservesCommands(int& failures)
	{
		std::deque<CanvasCommand> commands;
		auto queue = [&](CanvasCommandType type) { commands.emplace_back().type = type; };
		bool stopComplete = false;
		std::mutex commandMutex;
		bool pendingCompletion = true;
		const auto beginRun = [] { return true; };
		const auto clearCompletion = [&] { pendingCompletion = false; };
		const auto retireOld = [&] { return stopComplete; };
		queue(CanvasCommandType::Undo);
		Expect(Detail::PrepareExternalAttachment(false, false, commandMutex, commands, beginRun, retireOld, clearCompletion) &&
			commands.empty() && !pendingCompletion,
			"first attach clears previous Host commands", failures);
		pendingCompletion = true;
		queue(CanvasCommandType::Clear);
		queue(CanvasCommandType::NextPage);
		Expect(!Detail::PrepareExternalAttachment(false, true, commandMutex, commands, beginRun, retireOld, clearCompletion) && commands.size() == 2,
			"second ordinary attach is rejected before queue reset", failures);
		Expect(!Detail::PrepareExternalAttachment(true, true, commandMutex, commands, beginRun, retireOld, clearCompletion) && commands.size() == 2,
			"retarget refuses an unproven stop", failures);
		stopComplete = true;
		Expect(Detail::PrepareExternalAttachment(true, true, commandMutex, commands, beginRun, retireOld, clearCompletion) &&
			pendingCompletion && commands.size() == 2 && commands.front().type == CanvasCommandType::Clear &&
			commands.back().type == CanvasCommandType::NextPage, "retarget preserves pending command order", failures);
	}

	void TestLifecycleAndHandover(int& failures)
	{
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse mouse;
		mouse.Start();
		Expect(mouse.Down(input, Mouse::Left, -320.0f, -120.0f, 10, false), "left Down", failures);
		const auto left = Take(input, failures);
		if (!left) return;
		const auto& down = left.record->DownSnapshot();
		Expect(left.record->DeviceType() == InputDeviceType::MouseLeft &&
			down.position.x == -320.0f && down.position.y == -120.0f && down.qpc == 10,
			"signed coordinates, QPC and device", failures);
		Expect(down.pressure < 0 && down.tilt < 0 && down.contactSize.width < 0 &&
			down.source.kind == SpeedEraser::SourceKind::Mouse &&
			down.source.recognition == SpeedEraser::SourceRecognition::Unknown,
			"compatibility input keeps unavailable capabilities unknown", failures);
		Expect(!mouse.Down(input, Mouse::Left, 0, 0, 11, false), "duplicate Down ignored", failures);
		mouse.Move(input, Mouse::Left, -321, -121, 12, false);
		ExpectPhase(input, left, ContactPhase::Move, "actual Move publication", failures);
		Expect(mouse.Down(input, Mouse::Right, 15, 16, 13, false), "right takes over", failures);
		ExpectPhase(input, left, ContactPhase::Up, "handover ends old stream", failures);
		const auto right = Take(input, failures);
		if (!right) return;
		Expect(right.record->DeviceType() == InputDeviceType::MouseRight,
			"right uses existing tool override identity", failures);
		mouse.Up(input, Mouse::Left, 20, 20, 14);
		Expect(mouse.Active(), "late old Up preserves new stream", failures);
		ExpectPhase(input, right, ContactPhase::Down, "old Up cannot touch right route", failures);
		mouse.Move(input, Mouse::Right, 30, 40, 15, false);
		mouse.Up(input, Mouse::Right, 31, 41, 16);
		mouse.Up(input, Mouse::Right, 31, 41, 17);
		mouse.Cancel(input, 18);
		ExpectPhase(input, right, ContactPhase::Up, "Up terminal is immutable", failures);
		input.Recycle(left);
		input.Recycle(right);
		const auto counts = input.DiagnosticsSnapshot();
		Expect(counts.downPublished == 2 && counts.terminalPublished == 2 &&
			counts.occupiedSlots == 0 && !mouse.Active(), "two unique streams fully recycled", failures);
	}

	void TestAdmissionAndCancel(int& failures)
	{
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse mouse;
		// RTS 模式从不 Start 鼠标 producer，所有 WM_MOUSE 只能维护光标。
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 1, false), "RTS mode no second producer", failures);
		mouse.Move(input, Mouse::Left, 2, 3, 2, false);
		mouse.Up(input, Mouse::Left, 2, 3, 3);
		Expect(input.DiagnosticsSnapshot().downPublished == 0, "RTS mouse contact count zero", failures);
		mouse.Start(Mouse::Left);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 4, false), "startup held key quarantined", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 5);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 6, true), "selection refuses Down", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 7);
		input.SetAdmissionBlocked(true);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 8, false), "page boundary refuses Down", failures);
		input.SetAdmissionBlocked(false);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 9, false), "rejected held key cannot reenter", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 10);
		Expect(mouse.Down(input, Mouse::Left, 1, 2, 11, false), "new physical Down admitted", failures);
		const auto first = Take(input, failures);
		if (!first) return;
		input.SetAdmissionBlocked(true);
		Expect(!input.ContactAdmitted(first), "actual Coordinator admission revision invalidated", failures);
		mouse.Move(input, Mouse::Left, 3, 4, 12, false);
		mouse.Cancel(input, 13);
		ExpectPhase(input, first, ContactPhase::Cancelled, "boundary cancellation, never synthetic Up", failures);
		input.Recycle(first);
		mouse.Up(input, Mouse::Left, 3, 4, 14);
		input.SetAdmissionBlocked(false);
		Expect(mouse.Down(input, Mouse::Right, 1, 2, 15, false), "right after boundary", failures);
		const auto second = Take(input, failures);
		mouse.Move(input, 0, 3, 4, 16, false);
		ExpectPhase(input, second, ContactPhase::Cancelled, "missing buttons cancel rather than Up", failures);
		mouse.Cancel(input, 17); // CaptureChanged / CancelMode / Hide 复用同一生产终态。
		mouse.Stop(input, 18);
		Expect(!mouse.Active() && !mouse.Open(), "cancel and stop idempotent", failures);
		Expect(input.DiagnosticsSnapshot().terminalPublished == 2, "one terminal per route", failures);
		input.Recycle(second);
	}

	void TestCaptureLossResynchronization(int& failures)
	{
		ContactInputCoordinator input;
		Mouse mouse;
		mouse.Start();
		Expect(mouse.Down(input, Mouse::Left, 1, 2, 1, false), "capture-loss initial Down", failures);
		const auto old = Take(input, failures);
		mouse.CaptureLost(input, 2);
		ExpectPhase(input, old, ContactPhase::Cancelled, "capture loss cancels old stream", failures);
		input.Recycle(old);
		// 用户在别窗释放（没有本窗 Up），回到画布的真实同键 Down 不能丢掉。
		Expect(mouse.Down(input, Mouse::Left, 3, 4, 3, false), "new same-button Down after external Up", failures);
		const auto next = Take(input, failures);
		mouse.Up(input, Mouse::Left, 3, 4, 4);
		input.Recycle(next);

		mouse.Start(Mouse::Left);
		mouse.CaptureLost(input, 5);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 6, false), "capture loss preserves startup quarantine", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 7);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 8, true), "selection key quarantine begins", failures);
		mouse.CaptureLost(input, 9);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 10, false), "capture loss preserves selection quarantine", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 11);
		Expect(mouse.Down(input, Mouse::Left, 1, 2, 12, false), "new Down after selection Up", failures);
		const auto boundary = Take(input, failures);
		input.SetAdmissionBlocked(true);
		mouse.Move(input, Mouse::Left, 2, 3, 13, false);
		mouse.CaptureLost(input, 14);
		input.SetAdmissionBlocked(false);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 15, false), "capture loss preserves page-boundary quarantine", failures);
		ExpectPhase(input, boundary, ContactPhase::Cancelled, "boundary stream stays cancelled", failures);
		input.Recycle(boundary);
		mouse.Up(input, Mouse::Left, 1, 2, 16);
		mouse.Stop(input, 17);
	}

	void TestStopOwnerInterleaving(int& failures)
	{
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse mouse;
		mouse.Start();
		std::mutex mutex;
		std::condition_variable condition;
		bool ownerDownComplete = false, resumeOwner = false;
		bool ownerWaitCompleted = false;
		std::thread owner([&]
		{
			(void)mouse.Down(input, Mouse::Left, 1, 2, 1, false);
			{
				std::unique_lock lock(mutex);
				ownerDownComplete = true;
				condition.notify_all();
				ownerWaitCompleted = condition.wait_for(lock, std::chrono::seconds(2),
					[&] { return resumeOwner; });
			}
			// CloseAdmission 与 owner 消息交错：迟到 Up 必须取消，不能作为正常提交。
			mouse.Up(input, Mouse::Left, 4, 5, 2);
			(void)mouse.Down(input, Mouse::Right, 4, 5, 3, false);
			mouse.Stop(input, 4);
		});
		{
			std::unique_lock lock(mutex);
			Expect(condition.wait_for(lock, std::chrono::seconds(2),
				[&] { return ownerDownComplete; }), "owner Down completes before timeout", failures);
		}
		const auto contact = Take(input, failures);
		mouse.CloseAdmission();
		{
			std::scoped_lock lock(mutex);
			resumeOwner = true;
		}
		condition.notify_all();
		owner.join(); // 新一代必须在 owner 确认和旧 consumer 收尾之后 Reset。
		Expect(ownerWaitCompleted, "owner cancellation resumes before timeout", failures);
		ExpectPhase(input, contact, ContactPhase::Cancelled, "stop wins late Up", failures);
		Expect(!mouse.Active() && input.DiagnosticsSnapshot().downPublished == 1 &&
			input.DiagnosticsSnapshot().terminalPublished == 1,
			"stop closes admission before owner cancellation", failures);
		input.Recycle(contact);
		input.ResetForNextRun();
		mouse.Start();
		mouse.Up(input, Mouse::Left, 9, 9, 5);
		Expect(!mouse.Active(), "old Up cannot create a next-generation stream", failures);
		Expect(mouse.Down(input, Mouse::Right, 10, 11, 6, false), "new generation starts clean", failures);
		const auto next = Take(input, failures);
		mouse.Stop(input, 7);
		ExpectPhase(input, next, ContactPhase::Cancelled, "owner Stop cancels active contact", failures);
		input.Recycle(next);
	}

	// 白板移动模式：兜底鼠标左键必须送达控制器作为平移触点，其他 Selection 场景仍隔离。
	void TestCanvasPanModeIsolation(int& failures)
	{
		Expect(Detail::MouseSelectionIsolates(true, false), "desktop/PPT Selection isolates", failures);
		Expect(!Detail::MouseSelectionIsolates(true, true), "whiteboard Move mode does not isolate", failures);
		Expect(!Detail::MouseSelectionIsolates(false, false) && !Detail::MouseSelectionIsolates(false, true),
			"drawing tools never isolate", failures);

		Detail::MouseSelectionModeState mode;
		mode.SetSelection(false);
		mode.SetWhiteboard(true); // 工作区确认先于准入重开；此时仍是绘制工具。
		Expect(!mode.CanvasPan() && !mode.Isolates(), "whiteboard drawing mode", failures);
		mode.SetSelection(true); // 不推进绘制帧，首个 Down 必须已经可以平移。
		Expect(mode.CanvasPan() && !mode.Isolates(), "selection synchronously enables pan", failures);
		mode.SetWhiteboard(false);
		Expect(!mode.CanvasPan() && mode.Isolates(), "confirmed desktop keeps Selection isolated", failures);
		mode.SetWhiteboard(true);
		Expect(mode.CanvasPan() && !mode.Isolates(), "workspace confirmation enables pan before admission", failures);
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse mouse;
		mouse.Start();
		Expect(mouse.Down(input, Mouse::Left, 10, 20, 1, mode.Isolates()),
			"Move mode admits left Down", failures);
		const auto pan = Take(input, failures);
		if (!pan) return;
		Expect(pan.record->DeviceType() == InputDeviceType::MouseLeft, "pan contact is MouseLeft", failures);
		mouse.Move(input, Mouse::Left, 14, 26, 2, Detail::MouseSelectionIsolates(true, true));
		ExpectPhase(input, pan, ContactPhase::Move, "Move mode keeps publishing Move", failures);
		mode.SetSelection(false);
		mouse.Move(input, Mouse::Left, 15, 27, 3, mode.Isolates());
		ExpectPhase(input, pan, ContactPhase::Move, "switching to drawing keeps the existing whiteboard mouse stream", failures);
		// 工作区离开白板（Selection 不变、平移模式关闭）：活动流收为 Cancelled，并隔离该键。
		mode.SetSelection(true);
		mode.SetWhiteboard(false);
		mouse.Move(input, Mouse::Left, 16, 28, 4, mode.Isolates());
		ExpectPhase(input, pan, ContactPhase::Cancelled, "switching to desktop Selection cancels the stream", failures);
		input.Recycle(pan);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 5, mode.Isolates()),
			"desktop Selection refuses the same held key", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 6);
		// 右键在移动模式也只是普通兜底接触（控制器负责丢弃），隔离只取决于模式位。
		Expect(mouse.Down(input, Mouse::Right, 3, 4, 7, Detail::MouseSelectionIsolates(true, true)),
			"Move mode still forwards right button for controller-side discard", failures);
		const auto right = Take(input, failures);
		if (right) { mouse.Up(input, Mouse::Right, 3, 4, 8); input.Recycle(right); }
		Expect(input.DiagnosticsSnapshot().occupiedSlots == 0, "pan mode streams fully recycled", failures);
	}

	// 模式发布后直接 Down，不借助绘制线程下一帧；旧终态未回收时也能开始下一次拖动。
	void TestCanvasPanImmediateDownAndRapidRestart(int& failures)
	{
		for (const bool workspaceFirst : { false, true })
		{
			Detail::MouseSelectionModeState mode;
			mode.SetSelection(false);
			ContactInputCoordinator input;
			input.EnableDiagnostics(true);
			Mouse mouse;
			mouse.Start();
			if (workspaceFirst) mode.SetWhiteboard(true);
			mode.SetSelection(true);
			if (!workspaceFirst) mode.SetWhiteboard(true);
			Expect(mode.CanvasPan(), "both mode publication orders confirm Move", failures);
			ContactHandle previous{};
			for (int drag = 0; drag != 3; ++drag)
			{
				const std::int64_t qpc = 10 + drag * 4;
				Expect(mouse.Down(input, Mouse::Left, 17, 29, qpc, mode.Isolates()),
					"first or rapid Move Down admitted without another publication", failures);
				const auto current = Take(input, failures);
				if (!current) break;
				if (previous)
				{
					ExpectPhase(input, previous, ContactPhase::Up,
						"next Down preserves unconsumed previous Up", failures);
					input.Recycle(previous);
				}
				const auto& down = current.record->DownSnapshot();
				Expect(down.position.x == 17 && down.position.y == 29 && down.qpc == qpc,
					"immediate Down keeps client coordinates and time", failures);
				mouse.Move(input, Mouse::Left, -41, 700, qpc + 1, mode.Isolates());
				ContactSnapshot moved{};
				Expect(input.TryReadSnapshot(current, moved) && moved.phase == ContactPhase::Move
					&& moved.position.x == -41 && moved.position.y == 700 && moved.qpc == qpc + 1,
					"Move preserves signed outside-client coordinates", failures);
				mouse.Up(input, Mouse::Left, -43, 701, qpc + 2);
				ContactSnapshot ended{};
				Expect(input.TryReadSnapshot(current, ended) && ended.phase == ContactPhase::Up
					&& ended.position.x == -43 && ended.position.y == 701 && ended.qpc == qpc + 2,
					"rapid Up keeps terminal coordinates", failures);
				previous = current;
			}
			if (previous) input.Recycle(previous);
			const auto counts = input.DiagnosticsSnapshot();
			Expect(!mouse.Active() && counts.downPublished == 3 && counts.terminalPublished == 3
				&& counts.occupiedSlots == 0, "rapid Move drags each terminate exactly once", failures);
		}
	}

	// 公式 E（11-26 调查定稿）：数值与调查 demo TouchContactProbe v3.4 自检一致，输入取自实机日志的描述符与样本。
	void TestContactAreaFormulaE(int& failures)
	{
		using SpeedEraser::ContactLengthMetrics;
		using SpeedEraser::ResolveContactLengthTransform;
		const auto closeTo = [](double value, double expected) { return std::abs(value - expected) < 0.01; };
		const auto pixels = [](const SpeedEraser::ContactLengthTransform& t, double raw)
			{ return t.status == SpeedEraser::ContactAreaUnits::CanvasPixels ? raw * t.spanToCanvas : -1.0; };
		constexpr uint32_t cm = 2;
		// Surface Pro 11，200%：宽高与位置轴同量程，E 与 WM_POINTER 吻合（包 1693×1674）；HID = raw × Cx，高也乘 Cx。
		auto w = ResolveContactLengthTransform({ cm, 1000.29218f, 0, 27388, true }, { cm, 1000.f, 0, 27388, true },
			0.07559055f, 0.7188451f, 0.7188451f);
		auto h = ResolveContactLengthTransform({ cm, 1000.43835f, 0, 18258, true }, { cm, 999.99994f, 0, 18258, true },
			0.07559055f, 0.7188451f, 0.7188189f);
		Expect(closeTo(pixels(w, 1693), 127.975) && closeTo(pixels(h, 1674), 126.543), "formula E on Surface Pro 11", failures);
		// 红外大屏，300%：宽高上限 18950×10660 对应整屏（包 1270×2059）；旧式会大约 2.25 倍。
		w = ResolveContactLengthTransform({ cm, 377.1958f, 0, 32767, true }, { cm, 100.f, 0, 18950, true },
			0.11338583f, 0.9675294f, 0.9675294f);
		h = ResolveContactLengthTransform({ cm, 657.57574f, 0, 32767, true }, { cm, 100.f, 0, 10660, true },
			0.11338583f, 0.9675294f, 1.7200525f);
		Expect(closeTo(pixels(w, 1270), 248.995) && closeTo(pixels(h, 2059), 403.661), "formula E on infrared panel", failures);
		// 满量程 HID 18950 按最近整数编码为包原值 19586，还原约 18950.03，仍在声明范围内；再多一个原值计数才越界。
		Expect(SpeedEraser::ConvertContactArea(19586, 100, w, h).units == SpeedEraser::ContactAreaUnits::CanvasPixels &&
			SpeedEraser::ConvertContactArea(19587, 100, w, h).units == SpeedEraser::ContactAreaUnits::OutsideMetrics,
			"integer packet endpoint of the declared HID range is accepted", failures);
		// 设备 9：逻辑上限同位置轴、声明物理范围不同，E 不受声明影响（包宽 3285）。
		w = ResolveContactLengthTransform({ cm, 377.1958f, 0, 32767, true }, { cm, 657.57574f, 0, 32767, true },
			0.07559055f, 0.64501965f, 0.64501965f);
		Expect(closeTo(pixels(w, 3285), 248.315), "formula E ignores declared physical range", failures);
		// 设备 11：宽高 usage 没有单位与分辨率，E 只用逻辑上限仍有定义。
		w = ResolveContactLengthTransform({ cm, 1612.5492f, 0, 32767, true }, { 0, 0.f, 0, 32767, true },
			0.047244094f, 0.8062746f, 0.8062746f);
		Expect(closeTo(pixels(w, 12), 0.567), "formula E without size units", failures);
		Expect(ResolveContactLengthTransform({ cm, 1000.f, 0, 25000, true }, {}, 0.25f, 1, 1).status ==
			SpeedEraser::ContactAreaUnits::Missing &&
			ResolveContactLengthTransform({ cm, 1000.f, 0, 25000, true }, { cm, 100.f, 0, 0, true }, 0.25f, 1, 1).status ==
			SpeedEraser::ContactAreaUnits::InvalidSpanRange &&
			ResolveContactLengthTransform({ cm, 1000.f, 0, 25000, true }, { cm, 100.f, 0, 100, true }, 0.25f, 0, 1).status ==
			SpeedEraser::ContactAreaUnits::InvalidDigitizerScale, "formula E rejects missing or invalid metadata", failures);

		// WM_POINTER：HID 原值按 E；红外屏 HID 1464×2033（日志 18）与 RTS 同为约 296.7×411.9 px。
		const auto ir = PointerInput::ContactAreaE(PointerInput::ResolveContactAreaScale(18950, 10660, 3840, 2160, false), 1464, 2033);
		Expect(ir.units == SpeedEraser::ContactAreaUnits::CanvasPixels && closeTo(ir.widthPx, 296.663) &&
			closeTo(ir.heightPx, 411.940) && ir.rawWidth == 1464 && ir.rawHeight == 2033, "pointer formula E on infrared panel", failures);
		// Surface 横屏 E 等于 rcContactRaw（HID 1217×1203 → 约 128×127 px）；竖屏显示 1920×2880，HID 宽落在屏幕竖直方向。
		const auto landscape = PointerInput::ContactAreaE(PointerInput::ResolveContactAreaScale(27388, 18258, 2880, 1920, false), 1217, 1203);
		const auto portrait = PointerInput::ContactAreaE(PointerInput::ResolveContactAreaScale(27388, 18258, 1920, 2880, true), 1217, 1203);
		Expect(closeTo(landscape.widthPx, 127.974) && closeTo(landscape.heightPx, 126.507) &&
			closeTo(portrait.widthPx, 126.507) && closeTo(portrait.heightPx, 127.974), "pointer formula E portrait pairing", failures);
		Expect(PointerInput::ContactAreaE(PointerInput::ResolveContactAreaScale(0, 18258, 2880, 1920, false), 1217, 1203).units ==
			SpeedEraser::ContactAreaUnits::Missing &&
			PointerInput::ContactAreaE(PointerInput::ResolveContactAreaScale(27388, 18258, 2880, 1920, false), 0, 1203).units ==
			SpeedEraser::ContactAreaUnits::Missing, "pointer formula E falls back without span or size", failures);
	}

	void TestCanvasPanCancellationAndWorkspaceReset(int& failures)
	{
		for (const bool captureLost : { false, true })
		{
			Detail::MouseSelectionModeState mode;
			mode.SetWhiteboard(true);
			ContactInputCoordinator input;
			input.EnableDiagnostics(true);
			Mouse mouse;
			mouse.Start();
			Expect(mouse.Down(input, Mouse::Left, 7, 9, 1, mode.Isolates()),
				"cancellation fixture Move Down", failures);
			const auto contact = Take(input, failures);
			if (!contact) continue;
			mouse.Move(input, Mouse::Left, -8, 400, 2, mode.Isolates());
			if (captureLost) mouse.CaptureLost(input, 3);
			else mouse.Cancel(input, 3);
			// 原生取消可能同步触发失捕获，随后还有迟到 Move/Up；终态只能发布一次。
			mouse.CaptureLost(input, 4);
			mouse.Cancel(input, 5);
			mouse.Move(input, Mouse::Left, 100, 200, 6, mode.Isolates());
			mouse.Up(input, Mouse::Left, 100, 200, 7);
			ContactSnapshot ended{};
			Expect(input.TryReadSnapshot(contact, ended) && ended.phase == ContactPhase::Cancelled
				&& ended.position.x == -8 && ended.position.y == 400 && ended.qpc == 3,
				"reentrant cancellation preserves first terminal and last accepted position", failures);
			Expect(!mouse.Active() && input.DiagnosticsSnapshot().terminalPublished == 1,
				"cancellation cascade leaves no active mouse owner", failures);
			input.Recycle(contact);
			Expect(mouse.Down(input, Mouse::Left, 11, 13, 8, mode.Isolates()),
				"fresh Down after cancellation is accepted", failures);
			const auto next = Take(input, failures);
			mode.ResetWorkspace();
			mouse.Move(input, Mouse::Left, 15, 17, 9, mode.Isolates());
			ExpectPhase(input, next, ContactPhase::Cancelled,
				"workspace reset cancels an active Move drag", failures);
			mouse.CaptureLost(input, 10);
			mode.SetWhiteboard(true);
			Expect(!mouse.Down(input, Mouse::Left, 15, 17, 11, mode.Isolates()),
				"workspace reset quarantine survives capture loss and mode reentry", failures);
			mouse.Up(input, Mouse::Left, 15, 17, 12);
			input.Recycle(next);
			const auto counts = input.DiagnosticsSnapshot();
			Expect(!mouse.Active() && counts.downPublished == 2 && counts.terminalPublished == 2
				&& counts.occupiedSlots == 0, "reset and capture-loss routes fully retired", failures);
		}
	}
	void TestCanvasPanWorkspaceRestart(int& failures)
	{
		Detail::MouseSelectionModeState mode;
		mode.SetWhiteboard(true);
		mode.SetSelection(true);
		Expect(mode.CanvasPan(), "restart fixture confirmed whiteboard Selection", failures);
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse mouse;
		mouse.Start();
		Expect(mouse.Down(input, Mouse::Left, 10, 20, 1, mode.Isolates()),
			"old whiteboard run admits Down", failures);
		const auto old = Take(input, failures);
		mouse.Stop(input, 2);
		ExpectPhase(input, old, ContactPhase::Cancelled, "restart cancels old mouse stream", failures);
		input.Recycle(old);
		// Stop/Detach 后同一 Host 以默认 Desktop 重启，不靠 SetWhiteboard(false) 回调清理旧门禁。
		mode.ResetWorkspace();
		mode.ResetWorkspace(); // Attach/Detach 的重复复位幂等。
		input.ResetForNextRun();
		mouse.Start();
		mode.SetSelection(true);
		const auto publishedBeforeRestartDown = input.DiagnosticsSnapshot().downPublished;
		Expect(!mode.CanvasPan() && mode.Isolates(), "Desktop restart clears stale pan gate", failures);
		Expect(!mouse.Down(input, Mouse::Left, 10, 20, 3, mode.Isolates()) &&
			input.DiagnosticsSnapshot().downPublished == publishedBeforeRestartDown && !mouse.Active(),
			"first Desktop Selection Down stays isolated without workspace callback", failures);
		mouse.Up(input, Mouse::Left, 10, 20, 4);
		mode.SetWhiteboard(true); // 新一代确认仍须立即放行首个 Down，不等待绘制帧。
		Expect(mouse.Down(input, Mouse::Left, 10, 20, 5, mode.Isolates()),
			"fresh workspace confirmation reopens pan synchronously", failures);
		const auto next = Take(input, failures);
		mouse.Up(input, Mouse::Left, 10, 20, 6);
		input.Recycle(next);
	}

	// 多屏 5：每个画布窗口一组鼠标兼容生产者。各实例的 contactId 都从 1 起，靠 target 区分路由；
	// 落下窗口持有捕获后，越到另一屏的点按该窗口客户区带符号坐标继续上报。
	void TestPerWindowMouseProducers(int& failures)
	{
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse primary, secondary;
		secondary.SetTarget(2);
		primary.Start();
		secondary.Start();
		Expect(primary.Target() == 0 && secondary.Target() == 2, "mouse producers keep their window ordinal", failures);
		Expect(primary.Down(input, Mouse::Left, 5, 6, 1, false), "primary window Down", failures);
		const auto first = Take(input, failures);
		Expect(secondary.Down(input, Mouse::Left, 7, 8, 2, false), "secondary window Down with the same contact id", failures);
		const auto second = Take(input, failures);
		if (!first || !second) return;
		Expect(first.record->ContactId() == second.record->ContactId() &&
			first.record->TabletContextId() == second.record->TabletContextId(),
			"both windows reuse the compatibility identity", failures);
		Expect(first.record->DownSnapshot().target == 0 && second.record->DownSnapshot().target == 2,
			"Down snapshots carry the producing window", failures);
		secondary.Move(input, Mouse::Left, -1900, 40, 3, false);
		ContactSnapshot moved{}, untouched{};
		Expect(input.TryReadSnapshot(second, moved) && moved.phase == ContactPhase::Move &&
			moved.position.x == -1900 && moved.target == 2,
			"captured secondary Move keeps signed client coordinates beyond its monitor", failures);
		Expect(input.TryReadSnapshot(first, untouched) && untouched.phase == ContactPhase::Down &&
			untouched.position.x == 5, "secondary Move cannot reach the primary stream", failures);
		secondary.Up(input, Mouse::Left, -1901, 41, 4);
		ExpectPhase(input, second, ContactPhase::Up, "secondary Up ends only its stream", failures);
		ExpectPhase(input, first, ContactPhase::Down, "primary stream survives the secondary Up", failures);
		primary.Stop(input, 5);
		ExpectPhase(input, first, ContactPhase::Cancelled, "primary stop cancels its own stream", failures);
		input.Recycle(first);
		input.Recycle(second);
		Expect(input.DiagnosticsSnapshot().occupiedSlots == 0, "per-window mouse streams fully recycled", failures);
	}

	// 多屏 5：启动时按住的键单独隔离：仍拒收 Down、由该键 Up 解除；附属窗口确认新按下后可单独解除，
	// 不影响另一键的启动隔离，也不动选择隔离。
	void TestStartupIsolationRelease(int& failures)
	{
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse mouse;
		mouse.Start(Mouse::Left | Mouse::Right);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 1, false), "startup-held left stays isolated", failures);
		mouse.ReleaseStartupButtons(Mouse::Left);
		Expect(mouse.Down(input, Mouse::Left, 1, 2, 2, false), "released startup isolation admits the new press", failures);
		const auto left = Take(input, failures);
		Expect(!mouse.Down(input, Mouse::Right, 3, 4, 3, false), "the other startup-held button stays isolated", failures);
		ExpectPhase(input, left, ContactPhase::Down, "isolated right press does not hand over the left stream", failures);
		mouse.Up(input, Mouse::Left, 5, 6, 4);
		ExpectPhase(input, left, ContactPhase::Up, "left stream ends normally", failures);
		if (left) input.Recycle(left);
		mouse.Up(input, Mouse::Right, 0, 0, 5);
		Expect(mouse.Down(input, Mouse::Right, 1, 1, 6, false), "an Up clears that button's startup isolation", failures);
		const auto right = Take(input, failures);
		mouse.Up(input, Mouse::Right, 1, 1, 7);
		if (right) input.Recycle(right);
		Expect(!mouse.Down(input, Mouse::Left, 1, 1, 8, true), "selection isolation begins", failures);
		mouse.ReleaseStartupButtons(Mouse::Left | Mouse::Right);
		Expect(!mouse.Down(input, Mouse::Left, 1, 1, 9, false), "startup release keeps selection isolation", failures);
		mouse.Up(input, Mouse::Left, 1, 1, 10);
		Expect(!mouse.Active() && input.DiagnosticsSnapshot().occupiedSlots == 0,
			"startup isolation streams fully recycled", failures);
	}

	// 多屏 5：附属窗口 owner 握手的等待（假时钟，不真等）。窗口在等待前或等待中销毁时立即返回，不等到超时；
	// 旧请求的迟到回执不能冒充本请求；WM_DESTROY 发布的最终回执直接确认。
	void TestOwnerAckWait(int& failures)
	{
		using Detail::OwnerAckResult;
		struct Fake
		{
			std::uint64_t ack = 0, clock = 0;
			int alivePolls = 1 << 30, slices = 0;
			OwnerAckResult Wait(std::uint64_t sequence, std::uint64_t timeout = 5000)
			{
				return Detail::WaitOwnerAck(sequence, timeout,
					[this] { return ack; },
					[this] { return alivePolls-- > 0; },
					[this](std::uint64_t milliseconds) { ++slices; clock += milliseconds; return true; },
					[this] { return clock; });
			}
		};
		Fake gone;
		gone.alivePolls = 0;
		Expect(gone.Wait(7) == OwnerAckResult::WindowGone && gone.slices == 0 && gone.clock == 0,
			"a window destroyed before the wait returns at once", failures);
		Fake dying;
		dying.alivePolls = 3; // 投递的 Stop 随窗口丢弃，回执永远不来
		Expect(dying.Wait(7) == OwnerAckResult::WindowGone && dying.slices == 3 &&
			dying.clock == 3 * Detail::kOwnerAckSliceMs, "a window destroyed during the wait returns within a few slices", failures);
		Fake destroyed;
		destroyed.ack = (std::numeric_limits<std::uint64_t>::max)(); // WM_DESTROY 收尾发布的最终回执
		Expect(destroyed.Wait(7) == OwnerAckResult::Confirmed && destroyed.slices == 0,
			"the final ack published by WM_DESTROY confirms the stop", failures);
		Fake stale;
		stale.ack = (6u << 1) | 1u; // 上一次请求（序号 6）的迟到回执
		stale.alivePolls = 1 << 30;
		Expect(stale.Wait(7, 100) == OwnerAckResult::TimedOut && stale.clock >= 100,
			"a late ack of an older request does not confirm this request", failures);
		Fake rejected;
		rejected.ack = 7u << 1; // 本请求执行了但未能证明停产
		Expect(rejected.Wait(7) == OwnerAckResult::Rejected, "an unsuccessful ack is not a confirmation", failures);
		Fake newer;
		newer.ack = (9u << 1) | 1u;
		Expect(newer.Wait(7) == OwnerAckResult::Confirmed, "a newer successful ack covers this request", failures);
	}

	// 多屏 5：附属画布窗口的 HWND 路由表；主窗口不登记，HWND 与序号各自唯一，迟到的移除不能删掉新状态。
	void TestWindowTargetRegistry(int& failures)
	{
		struct State { int value = 0; };
		Detail::WindowTargetRegistry<State> registry;
		const HWND a = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x1010));
		const HWND b = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x2020));
		auto stateA = std::make_shared<State>(State{ 1 });
		auto stateB = std::make_shared<State>(State{ 2 });
		Expect(registry.Size() == 0 && !registry.Find(a), "empty registry routes nothing", failures);
		Expect(!registry.Add(a, 0, stateA), "ordinal 0 is reserved for the primary window", failures);
		Expect(!registry.Add(nullptr, 1, stateA) && !registry.Add(a, 1, nullptr), "null window or state rejected", failures);
		Expect(registry.Add(a, 1, stateA) && registry.Find(a) == stateA, "secondary window registered", failures);
		Expect(!registry.Add(a, 3, stateB), "same HWND cannot attach twice", failures);
		Expect(!registry.Add(b, 1, stateB), "same ordinal cannot attach twice", failures);
		Expect(registry.Add(b, 2, stateB) && registry.Size() == 2 && registry.Find(b) == stateB,
			"second secondary window registered", failures);
		int closed = 0;
		registry.ForEachLocked([&](State& state) { closed += state.value; });
		Expect(closed == 3, "locked visitor reaches every secondary window", failures);
		std::vector<std::shared_ptr<State>> snapshot;
		Expect(registry.Snapshot(snapshot) && snapshot.size() == 2, "snapshot copies every state", failures);
		auto replacement = std::make_shared<State>(State{ 4 });
		Expect(registry.Remove(a, stateA.get()) && !registry.Find(a), "exact removal detaches the window", failures);
		Expect(registry.Add(a, 1, replacement), "window can reattach after removal", failures);
		Expect(!registry.Remove(a, stateA.get()) && registry.Find(a) == replacement,
			"late removal of the old state keeps the reattached window", failures);
		Expect(registry.Remove(a, nullptr) && registry.Remove(b, stateB.get()) && registry.Size() == 0 &&
			!registry.Find(b), "registry empties", failures);
		Expect(stateA.use_count() == 2, "snapshot keeps a removed state alive for in-flight work", failures);
	}

	// A2：准入拒收但仍按住的键使光标保持接触态（按画布帧率跟随、不出墨）；选择隔离不算接触。
	void TestAdmissionRejectedCursorHeld(int& failures)
	{
		ContactInputCoordinator input;
		input.EnableDiagnostics(true);
		Mouse mouse;
		mouse.Start();
		input.SetAdmissionBlocked(true);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 1, false) && !mouse.Active() && mouse.CursorHeld(),
			"admission-rejected held button keeps the cursor in contact", failures);
		mouse.Move(input, Mouse::Left, 3, 4, 2, false);
		Expect(mouse.CursorHeld() && input.DiagnosticsSnapshot().downPublished == 0,
			"held rejected button moves without producing ink", failures);
		mouse.Up(input, Mouse::Left, 3, 4, 3);
		Expect(!mouse.CursorHeld(), "Up ends the rejected cursor contact", failures);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 4, false) && mouse.CursorHeld(), "second rejected Down", failures);
		mouse.Move(input, 0, 3, 4, 5, false);
		Expect(!mouse.CursorHeld(), "missing button state ends the rejected cursor contact", failures);
		mouse.Up(input, Mouse::Left, 3, 4, 6);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 7, false) && mouse.CursorHeld(), "third rejected Down", failures);
		mouse.CaptureLost(input, 8);
		Expect(!mouse.CursorHeld(), "capture loss ends the rejected cursor contact", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 9);
		input.SetAdmissionBlocked(false);
		Expect(!mouse.Down(input, Mouse::Left, 1, 2, 10, true) && !mouse.CursorHeld(),
			"selection isolation is not a cursor contact", failures);
		mouse.Up(input, Mouse::Left, 1, 2, 11);
		// 绘制中途遇到页边界：取消笔迹，但按住的键仍保持光标接触态。
		Expect(mouse.Down(input, Mouse::Left, 1, 2, 12, false) && mouse.CursorHeld(), "admitted Down", failures);
		const auto stroke = Take(input, failures);
		input.SetAdmissionBlocked(true);
		mouse.Move(input, Mouse::Left, 5, 6, 13, false);
		ExpectPhase(input, stroke, ContactPhase::Cancelled, "boundary cancels the stroke", failures);
		Expect(!mouse.Active() && mouse.CursorHeld(), "boundary-cancelled held button keeps the cursor contact", failures);
		input.Recycle(stroke);
		mouse.Up(input, Mouse::Left, 5, 6, 14);
		Expect(!mouse.CursorHeld(), "Up after boundary cancel ends the cursor contact", failures);
		input.SetAdmissionBlocked(false);
	}
}

int RunDraw3MouseInputTests()
{
	int failures = 0;
	TestLifecycleAndHandover(failures);
	TestExternalRetargetPreservesCommands(failures);
	TestAdmissionAndCancel(failures);
	TestAdmissionRejectedCursorHeld(failures);
	TestCaptureLossResynchronization(failures);
	TestStopOwnerInterleaving(failures);
	TestCanvasPanModeIsolation(failures);
	TestCanvasPanWorkspaceRestart(failures);
	TestCanvasPanImmediateDownAndRapidRestart(failures);
	TestCanvasPanCancellationAndWorkspaceReset(failures);
	TestPerWindowMouseProducers(failures);
	TestStartupIsolationRelease(failures);
	TestOwnerAckWait(failures);
	TestWindowTargetRegistry(failures);
	TestContactAreaFormulaE(failures);
	if (!failures) std::cout << "PASS Draw3 mouse input lifecycle, stop interleaving, canvas pan mode, per-window producers and contact area formula E\n";
	return failures;
}
