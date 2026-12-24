#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "IdtMain.h"
#include "IdtConfiguration.h"
#include "IdtMagnification.h"
#include "IdtState.h"
#include "Inkeys/Helper/Helper.Fatal.h"
#include "Inkeys/Helper/ShutdownSupervisor.h"
#include "Inkeys/Log/Log.h"
#include "Launch/IdtSingleInstance.h"
#include "Launch/IdtCommandPipe.h"
#include "ShutdownProgressTrace.h"

import Inkeys.Helper.CrashHandler;
import Inkeys.Net.Update;
import Inkeys.Other.Config;
import Inkeys.UI.RenderPipeline;
import Inkeys.Window;

namespace
{
	// PptCOM 会长期持有该地址；不要把原子包装对象强转成 LONG 指针。
	LONG offSignalInterop = 0;
}

namespace ShutdownTrace = Inkeys::Shutdown::ProgressTrace;

void RetireLaunchCommands() noexcept
{
	Inkeys::Launch::CommandPipe::server.BeginExit();
}

void SetOffSignal(int signal)
{
	if (signal != 1 && signal != 2) return;
	// 首次请求决定关闭或重启；先建立独立监督，再进入任何可能卡住的清理。
	if (InterlockedCompareExchange(&offSignalInterop,
		static_cast<LONG>(signal), 0) != 0) return;
	// Arm 前只取纯值时刻，不写日志；不能让诊断 I/O 抢在独立退出保护之前。
	auto* preArmRecorder = ShutdownTrace::PreparedRecorder();
	const auto acceptedTrace = ShutdownTrace::Capture(preArmRecorder, "set-off");
	const auto windowTrace = ShutdownTrace::Capture(preArmRecorder, "set-off-window-begin");
	RetireLaunchCommands();
	Inkeys::Window::GetService().BeginShutdown();
	const auto windowEnd = ShutdownTrace::CaptureEnd(preArmRecorder, windowTrace);
	const auto armTrace = ShutdownTrace::Capture(preArmRecorder, "set-off-arm");
	// 已确认待更新时等旧进程完整退出；普通重启在窗口隐藏后提前接力。
	const auto shutdownIntent = signal == 1 ? Inkeys::Shutdown::Intent::Close
		: AutomaticUpdateState.load() == AutomaticUpdateStateEnum::UpdateRestart
		? Inkeys::Shutdown::Intent::UpdateRestart : Inkeys::Shutdown::Intent::Restart;
	const auto supervisor = Inkeys::Shutdown::ArmShutdownSupervisor(shutdownIntent);
	const DWORD supervisorError = GetLastError();
	const auto armEnd = ShutdownTrace::CaptureEnd(preArmRecorder, armTrace, "returned",
		static_cast<long>(supervisorError));
	// 纯关闭不再需要实例占位；Arm 已建立 15 秒保护，此后清理变慢也不会挡住用户重新打开。
	// 重启类意图由监督器接力占位，这里不能释放。
	if (signal == 1) Inkeys::Launch::ReleaseForClose();
	const auto publishTrace = ShutdownTrace::Capture(preArmRecorder, "set-off-publish");
	offSignal.store(signal, std::memory_order_release);
	const auto publishEnd = ShutdownTrace::CaptureEnd(preArmRecorder, publishTrace);
	if (supervisor == Inkeys::Shutdown::ArmResult::Failed)
	{
		// 首次普通owner的合法Arm已双失败，当前线程接管原截止，先于任何隐藏/日志/清理等待。
		Inkeys::UI::RenderPipeline::WakeForStop();
		Inkeys::Shutdown::EnforceFailedShutdownDeadline(shutdownIntent);
	}
	// Failed 接管仍先于任何输出；Arm 若未返回，本轮缓冲记录不会假装已经写出。
	auto& shutdownRecorder = ShutdownTrace::DefaultRecorder();
	ShutdownTrace::Begin(shutdownRecorder, acceptedTrace);
	ShutdownTrace::Scope acceptedScope(shutdownRecorder, acceptedTrace);
	ShutdownTrace::Begin(shutdownRecorder, windowTrace); ShutdownTrace::Emit(shutdownRecorder, windowEnd);
	ShutdownTrace::Begin(shutdownRecorder, armTrace); ShutdownTrace::Emit(shutdownRecorder, armEnd);
	ShutdownTrace::Begin(shutdownRecorder, publishTrace); ShutdownTrace::Emit(shutdownRecorder, publishEnd);
	{
		ShutdownTrace::Scope trace("set-off-hide");
		(void)Inkeys::Window::GetService().RequestHideAllUserWindows();
	}
	// 退出标志与调度器休眠事件必须同时发布，不能依赖 Bar 线程代为唤醒。
	{
		ShutdownTrace::Scope trace("set-off-wake");
		Inkeys::UI::RenderPipeline::WakeForStop();
	}
	if (supervisor == Inkeys::Shutdown::ArmResult::FallbackArmed)
		Inkeys::Log::Warn(Inkeys::Log::Module::Shutdown, "外部监督未建立；自身15秒退场已启动，不能保证重启，错误码={}",
			supervisorError);
	else if (supervisor != Inkeys::Shutdown::ArmResult::Armed)
		Inkeys::Log::Error(Inkeys::Log::Module::Shutdown, "15 秒保护未建立，错误码={}", supervisorError);
	// 受控退出清理期异常不应再由未处理异常过滤器误判为普通崩溃。
	{
		ShutdownTrace::Scope trace("set-off-crash-handler");
		CrashHandler::Shutdown();
	}
	{
		ShutdownTrace::Scope trace("set-off-magnifier");
		StopMagnifierCoordinator();
	}
}

namespace Inkeys::Shutdown
{
	ULONGLONG PublishFatalFailedCleanupNoWait() noexcept
	{
		// 运行期（启动门禁已完成）的已知失败强退：教学安全模式“提示并重启/静默重启”时不抢 Close，
		// 只把故障报告给看门狗，由看门狗线程走 UEF 抢 CrashRestart 并建立监督（提示档按静默重启处理）。
		// 本函数仍只做原子发布与唤醒，不建线程、不 Arm、不等待；调用方的原强退截止照常执行，
		// 监督已建立时进程死亡后由它拉起新实例，未建立时只是不重启。
		const int safetyMode = Inkeys::config.Application.TeachingSafetyMode.load();
		if (Inkeys::Fatal::RuntimeArmed() && safetyMode != 2 && !CrashHandler::CrashRestartSuppressed()
			&& InterlockedCompareExchange(&offSignalInterop, 0, 0) == 0)
		{
			Inkeys::Fatal::Report(Inkeys::Fatal::Reason::KnownFailureCleanup);
			return PublishedShutdownDeadlineTick();
		}
		// 启动期或“直接退出”档：失败清理owner已能自守截止；不能在这里重新建线程、Arm、日志或等待业务清理。
		LONG intent = InterlockedCompareExchange(&offSignalInterop, 1, 0);
		// 只有赢得意图的一方释放占位，避免与 SetOffSignal 的释放并发重复关闭同一句柄。
		const bool wonClose = intent == 0;
		if (intent == 0) intent = 1;
		RetireLaunchCommands();
		Inkeys::Window::GetService().BeginShutdown();
		if (intent == 1 || intent == 2)
			offSignal.store(static_cast<int>(intent), std::memory_order_release);
		if (wonClose) Inkeys::Launch::ReleaseForClose();
		Inkeys::UI::RenderPipeline::WakeForStop();
		return PublishedShutdownDeadlineTick();
	}
}

LONG* GetOffSignalInteropPointer()
{
	return &offSignalInterop;
}
