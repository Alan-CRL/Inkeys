/*
 * @file		IdtMain.cpp
 * @brief		智绘教项目中心源文件
 * @note		用于初始化智绘教并调用相关模块
 *
 * @envir		MSVC v143 | Windows SDK 10.0.26100
 * @site		https://github.com/Alan-CRL/Inkeys
 *
 * @author		Alan-CRL
 * @qq			2685549821
 * @email		alan-crl@foxmail.com
*/

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Inkeys/Helper/Ui3PresentationFixtureAuth.h"
#include <cstddef>
#include <cstdint>

#ifdef MessageBox
#undef MessageBox
#endif

import Inkeys.Helper.CrashHandler;
import Inkeys.UI.Setting;
import Inkeys.UI.Bar;
import Inkeys.UI.Freeze;
import Inkeys.UI.Ppt;
import Inkeys.UI.PageControl;
import Inkeys.UI.UI3;
import Inkeys.UI.RenderPipeline;
import Inkeys.Helper.Thread;
import Inkeys.Helper.ProcessScheduling;
import Inkeys.Net.Update;
import Inkeys.Load;
import Inkeys.Other.Gesture;
import Inkeys.Conv.Text;
import Inkeys.Text.Split;
import Inkeys.Text.Font;
import Inkeys.Other.Config;
import Inkeys.Message;
import Inkeys.Window;
import Inkeys.Display;
import Inkeys.UI.MessageBox;
import Inkeys.UI.StartupPreview;
import Inkeys.Startup.Progress;
import Inkeys.Drawing.Draw3.contact_measurement;
import Inkeys.Drawing.Draw3.diagnostics;
import Inkeys.Drawing.Draw3.shape_recognition;
import Inkeys.Drawing.Draw3.drawing_controller;
import Inkeys.Drawing.Draw3.graphics_initialization;
import Inkeys.Drawing.Draw3.renderer;
import Inkeys.Drawing.Draw3.ink_prediction;
import Inkeys.Drawing.Draw3.transparent_presentation;
import Inkeys.UI.UI3.PresentationProbe;

using namespace Inkeys::UI::UI3;

#include "IdtMain.h"
#include "Inkeys/Drawing/Draw3/Draw3.DiagnosticOutput.h"
#include "Inkeys/Drawing/Draw3/Draw3.ScrollFollowTest.h"
#include "Inkeys/Drawing/Draw3/Draw3.DesktopPersistenceTest.h"
#include "Inkeys/Business/ScrollFollow.h"
#include "Inkeys/Other/Other.Config.ViewAdjustTest.h"
#include "Inkeys/Drawing/Draw3/Draw3.PptTiming.h"
#include "Inkeys/Helper/FailedCleanupDeadline.h"
#include "Inkeys/Helper/FailedCleanupRealCases.h"
#include "Inkeys/Helper/Helper.Fatal.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include "Inkeys/UI/StartupPreview.Effect.h"
#include "Inkeys/UI/Setting/Setting.PointerInput.h"
#include "Inkeys/UI/ScrollFollowDebug/ScrollFollowDebug.h"
#include "PptSettingsPersistence.h"
#include "ShutdownProgressTrace.h"
#include "PptWaitingDiagnostics.h"
#include "resource.h"
#include <array>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <io.h>

int RunShapeCoreTests();

#include "IdtConfiguration.h"
#include "Inkeys/Drawing/Draw3/Draw3.HapticDiagnostics.h"
#include "Inkeys/Input/UiPointerDiagnostics.h"
#include "IdtDraw.h"
#include "IdtGuid.h"
#include "IdtI18n.h"
#include "IdtI18nKeys.g.h"
#include "IdtImage.h"
#include "IdtMagnification.h"
#include "IdtOther.h"
#include "IdtPlug-in.h"
#include "IdtStart.h"
#include "IdtState.h"
#include "IdtTime.h"
#include "Inkeys/Window/Window.Legacy.hpp"
#include "Inkeys/Window/Window.ZOrderPolicy.h"
#include "Inkeys/Drawing/Draw3/Draw3.HiddenWindowTest.h"
#include "Inkeys/Drawing/Draw3/Draw3.ShapeRendererTests.h"
#include "Inkeys/Drawing/Draw3/Draw3.PerformanceProbe.h"
#include "Inkeys/Drawing/Draw3/Draw3.HistoryProbe.h"
#include "Inkeys/Drawing/Draw3/Draw3.Product.h"
#include "Inkeys/Helper/ShutdownSupervisor.h"
#include "Inkeys/Net/UpdatePathSafety.h"
#include "Launch/IdtLaunchState.h"
#include "Launch/IdtSingleInstance.h"
#include "Launch/IdtCommandPipe.h"
#include "SuperTop/IdtSuperTop.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <lm.h>
#include <shellscalingapi.h>
#include <shellapi.h>
#include <shlobj.h>

import Inkeys.UI.StartupPlacement;
import Inkeys.UI.Bar.PresentationSource;
#pragma comment(lib, "netapi32.lib")

namespace Inkeys::Drawing::Draw3
{
	int RunCacheBudgetBenchmark() noexcept;
}

#ifdef MessageBox
#undef MessageBox
#endif

wstring buildTime = __DATE__ L" " __TIME__;		// 构建时间
wstring editionVersion = L"3.0.0-dev.14163";	// 程序发布版本
wstring editionDate = L"3.0.0-20261109a";		// 程序发布日期

wstring userId;									// 用户GUID
wstring globalPath;								// 程序当前路径
wstring pluginPath;								// 数据保存的路径

wstring programArchitecture = L"win32";
wstring targetArchitecture = L"win32";
wstring windowsEdition;

IdtAtomic<int> offSignal;						// 关闭指令
namespace
{
	// PptCOM 会长期持有该地址；不要把原子包装对象强转成 LONG 指针。
	LONG offSignalInterop = 0;
	Inkeys::Display::Subscription displaySubscription;

	// 快照回调在绘制线程的发布锁内运行，只投递恢复动作；实际切工具会重新发布 Draw3 状态。
	void SubmitShapeToolRestore(std::shared_ptr<const Inkeys::Drawing::Draw3::ShapeUiSnapshot> next = {}) noexcept
	{
		// 同一把锁排定发布与重试顺序；拥塞时保留最新的会话代次，直到业务队列收下。
		static std::mutex mutex;
		static std::shared_ptr<const Inkeys::Drawing::Draw3::ShapeUiSnapshot> pending;
		static std::atomic_bool retry = false;
		if (!next && !retry.load(std::memory_order_acquire)) return;
		std::scoped_lock lock(mutex);
		if (next) pending = std::move(next);
		if (!pending) return;
		if (Inkeys::UI::UI3::QueueInteractionComponentAction(
			[workspace = pending->finishedEditingWorkspace, epoch = pending->finishedEditingEntryEpoch]
			{ RestoreToolAfterShapeEditing(workspace, epoch); }))
			pending.reset();
		retry.store(static_cast<bool>(pending), std::memory_order_release);
	}
	void ShapeSnapshotPublished(void*) noexcept
	{
		const auto snapshot = Inkeys::Drawing::Draw3::ProductShapeUiSnapshot();
		const bool editing = snapshot && snapshot->object.has_value();
		const bool constructing = snapshot && snapshot->construction.active;
		const auto session = snapshot ? snapshot->identity.session : 0;
		static bool previousEditing = false, previousConstructing = false;
		static std::uint64_t previousSession = 0, finishedSession = 0, finishedEpoch = 0;
		if (constructing || constructing != previousConstructing || editing != previousEditing || session != previousSession)
			Inkeys::UI::RenderPipeline::Request(Inkeys::UI::RenderPipeline::Client::Bar);
		previousEditing = editing;
		previousConstructing = constructing;
		previousSession = session;
		if (!snapshot || !snapshot->finishedEditingSession ||
			(snapshot->finishedEditingSession == finishedSession && snapshot->finishedEditingEntryEpoch == finishedEpoch)) return;
		finishedSession = snapshot->finishedEditingSession;
		finishedEpoch = snapshot->finishedEditingEntryEpoch;
		SubmitShapeToolRestore(snapshot);
	}

	std::atomic_bool startupPreviewManualDelayRequested = false;
	// 首帧后的根置顶刷新失败时置位，由之后首次成功的刷新补报启动里程碑。
	std::atomic_bool initialTopmostMilestonePending = false;
	constexpr LONGLONG kMaximumUpdateInstructionBytes = 64LL * 1024LL;

#ifndef IDT_RELEASE
	bool HasCommandLineSwitch(const wchar_t* first, const wchar_t* second) noexcept
	{
		int argumentCount = 0;
		LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
		if (!arguments) return false;
		bool found = false;
		for (int index = 1; index < argumentCount && !found; ++index)
		{
			found = CompareStringOrdinal(arguments[index], -1, first, -1, TRUE) == CSTR_EQUAL ||
				CompareStringOrdinal(arguments[index], -1, second, -1, TRUE) == CSTR_EQUAL;
		}
		LocalFree(arguments);
		return found;
	}

#endif

	[[nodiscard]] HMODULE LoadSystemLibrary(const wchar_t* fileName) noexcept
	{
		if (!fileName || !*fileName) return nullptr;
		wchar_t systemPath[MAX_PATH]{};
		const UINT length = GetSystemDirectoryW(systemPath, ARRAYSIZE(systemPath));
		if (length == 0 || length >= ARRAYSIZE(systemPath)) return nullptr;
		const bool needsSeparator = systemPath[length - 1] != L'\\';
		const size_t nameLength = wcslen(fileName);
		const size_t required = static_cast<size_t>(length)
			+ (needsSeparator ? 1u : 0u) + nameLength + 1u;
		if (required > ARRAYSIZE(systemPath)) return nullptr;
		std::size_t offset = length;
		if (needsSeparator) systemPath[offset++] = L'\\';
		if (wcscpy_s(systemPath + offset, ARRAYSIZE(systemPath) - offset,
			fileName) != 0) return nullptr;
		// Win7 上可选 DLL 必须从 System32 绝对路径加载，避免应用目录同名 DLL 劫持。
		return LoadLibraryW(systemPath);
	}

	[[nodiscard]] bool EnsureProcessDpiAwareness() noexcept
	{
		using SetAwareness = HRESULT(WINAPI*)(PROCESS_DPI_AWARENESS);
		HMODULE shcore = LoadSystemLibrary(L"Shcore.dll");
		if (shcore)
		{
			const auto setAwareness = reinterpret_cast<SetAwareness>(
				GetProcAddress(shcore, "SetProcessDpiAwareness"));
			if (setAwareness)
			{
				const HRESULT result = setAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
				FreeLibrary(shcore);
				// E_ACCESSDENIED 表示 manifest 或更早调用已完成配置。
				if (SUCCEEDED(result) || result == E_ACCESSDENIED) return true;
			}
			else FreeLibrary(shcore);
		}
		return SetProcessDPIAware() != FALSE
			|| GetLastError() == ERROR_ACCESS_DENIED;
	}

	void ShowStartupMessage(const wchar_t* body) noexcept
	{
		// 先取消恢复询问，避免它占住启动报错所需的全局弹窗准入。
		Inkeys::Drawing::Draw3::CancelInkRecoveryPrompts();
		if (Inkeys::Shutdown::IsAuthorizedStartupFailureChild())
		{
			const auto failure = Inkeys::Startup::ActiveSnapshot();
			if (failure.failed)
				Inkeys::Shutdown::HoldAuthorizedStartupBoundary(failure.failureCode, 1);
		}
		auto request = Inkeys::UI::MessageBox::MakeOkRequest(
			L"Inkeys Tips", body);
		request.ownerlessTopmostAtCreation = true;
		request.fallback.modality =
			Inkeys::UI::MessageBox::SystemModality::System;
		(void)Inkeys::UI::MessageBox::Show(request);
	}

	bool StartWhiteboardReplacement(const std::wstring& image)
	{
		using namespace Inkeys::Launch::CommandPipe;
		const bool requested = TakeHandoffIntent(LaunchState::openWhiteboard);
		const bool started = Inkeys::Launch::StartReplacement(image, requested ? WhiteboardArgument : L"");
		const DWORD replacementError = GetLastError();
		// 替换失败的这次意图作废；原进程继续时只接收后续新请求。
		if (!started) (void)server.Start(Inkeys::Launch::logicalRoot);
		SetLastError(replacementError); // 保留取消提升等原始失败原因。
		return started;
	}

	void ReportStartupMilestoneForManualTest(
		Inkeys::Startup::Milestone milestone) noexcept
	{
		if (!Inkeys::Startup::Report(milestone)) return;
		wchar_t enabled[2]{};
		if (!Inkeys::UI::StartupPreview::IsActive()
			|| (!startupPreviewManualDelayRequested.load(std::memory_order_acquire)
				&& (GetEnvironmentVariableW(
					L"INKEYS_STARTUP_PREVIEW_MANUAL_DELAY", enabled, 2) == 0
					|| enabled[0] != L'1'))) return;
		static bool firstVisibleMilestone = true;
		const auto delay = firstVisibleMilestone
			? std::chrono::milliseconds(3200)
			: std::chrono::milliseconds(600);
		firstVisibleMilestone = false;
		// 仅显式人工测试时放慢阶段，普通启动和渲染回调都不得等待。
		std::this_thread::sleep_for(delay);
	}

	// 预览路径与普通启动路径共用同一 0xD002 文案。共享渲染管线依赖 D2D 1.1 / DWrite 1.1，
	// Win7 SP1 需要平台更新 KB2670838，因此附带安装提示。
	constexpr const wchar_t* RenderPipelineStartupFailureMessage =
		L"Unable to initialize the shared rendering pipeline.\n"
		L"On Windows 7, please try installing update KB2670838 (see www.inkeys.top/win7).\n"
		L"共享渲染管线初始化失败。\n"
		L"Windows 7 用户请尝试安装 KB2670838 更新（详情见 www.inkeys.top/win7）。";

	void PublishFatalStartupFailure(
		std::uint32_t code, const wchar_t* message) noexcept
	{
		// 已确认无法启动时先建立退场监督，红帧、提示与清理都不得挡住15秒截止。
		SetOffSignal(1);
		(void)Inkeys::Startup::ReportFailure(code);
		constexpr auto failureFrameBudget = std::chrono::milliseconds(350);
		const auto failureFrameDeadline = std::chrono::steady_clock::now()
			+ failureFrameBudget;
		Inkeys::UI::StartupPreview::RequestFailureFrame();
		if (Inkeys::UI::StartupPreview::WaitForFailureFrame(failureFrameBudget))
		{
			// 红帧较早提交时用完剩余预算，避免只显示一个渲染帧便被销毁。
			std::this_thread::sleep_until(failureFrameDeadline);
		}
		ShowStartupMessage(message);
		// 对话框确认后才淡出 Preview；无 Preview 时两个调用都会立即降级返回。
		Inkeys::UI::StartupPreview::RequestFadeOutForExit();
		(void)Inkeys::UI::StartupPreview::WaitForFadeOut(
			std::chrono::milliseconds(500));
		Inkeys::UI::StartupPreview::Stop();
	}

#if defined(INKEYS_ENABLE_UI3_PRESENTATION_HARNESS) && INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
	bool RunStartupPreviewRetryFailureForManualTest() noexcept
	{
		// 仅测试构建且同时明确开启慢速观察和故障注入；命令行慢速开关不授权故障。
		if (!Inkeys::UI::StartupPreview::IsActive()) return true;
		const auto ExactEnvironmentOptIn = [](const wchar_t* name) noexcept
			{
				wchar_t enabled[2]{};
				return GetEnvironmentVariableW(name, enabled, 2) == 1
					&& enabled[0] == L'1';
			};
		if (!ExactEnvironmentOptIn(L"INKEYS_STARTUP_PREVIEW_RETRY_FAILURE")
			|| !ExactEnvironmentOptIn(L"INKEYS_STARTUP_PREVIEW_MANUAL_DELAY"))
			return true;

		std::this_thread::sleep_for(std::chrono::milliseconds(800));
		// 先建立 Close 的15秒监督；重试由下方唯一启动点负责，不能另行 Arm Restart。
		SetOffSignal(1);
		if (!LaunchState::warnTry)
		{
			Inkeys::Log::Warn(Inkeys::Log::Module::Launch,
				"人工测试阶段首次失败，淡出后以 -WarnTry 重试");
			// 首次重试保持普通颜色，等 Preview 淡出再启动继承两项环境开关的子进程。
			Inkeys::UI::StartupPreview::RequestFadeOutForExit();
			(void)Inkeys::UI::StartupPreview::WaitForFadeOut(
				std::chrono::milliseconds(500));
			Inkeys::UI::StartupPreview::Stop();
			const auto launchResult = reinterpret_cast<INT_PTR>(ShellExecuteW(
				nullptr, nullptr, GetCurrentExePath().c_str(),
				L"-WarnTry", nullptr, SW_SHOWNORMAL));
			if (launchResult <= 32)
			{
				Inkeys::Log::Critical(Inkeys::Log::Module::Launch,
					"人工测试重试进程启动失败, shellResult={}",
					launchResult);
				PublishFatalStartupFailure(0xD0FEu,
					L"人工测试：无法启动模拟重试进程，测试已停止。");
			}
			return false;
		}

		Inkeys::Log::Critical(Inkeys::Log::Module::Launch,
			"人工测试阶段重试后仍失败");
		PublishFatalStartupFailure(0xD0FEu,
			L"人工测试：模拟初始化阶段重试后仍失败。");
		return false;
	}
#endif

	bool WriteStartupPreviewSmokeReport(const std::wstring& path, bool passed,
		const Inkeys::UI::StartupPreview::Diagnostics& preview,
		const Inkeys::UI::Bar::PresentationAlphaDiagnostics& alpha) noexcept
	{
		try
		{
			if (path.empty()) return false;
			const std::string report = std::string(passed ? "PASS\r\n" : "FAIL\r\n")
				+ "totalWidthDip=" + std::to_string(preview.totalWidthDip) + "\r\n"
				+ "previewFirstAlpha0Committed=" + (preview.firstFrameCommitted ? "1\r\n" : "0\r\n")
				+ "previewFadeOutCommitted=" + (preview.previewFadeOutCommitted ? "1\r\n" : "0\r\n")
				+ "barAlpha0Committed=" + (preview.barAlpha0Committed
					&& alpha.transparentCommitted ? "1\r\n" : "0\r\n")
				+ "barAlpha255Committed=" + (preview.barAlpha255Committed
					&& alpha.opaqueCommitted ? "1\r\n" : "0\r\n")
				+ "automaticStopPosted=" + (preview.automaticStopPosted ? "1\r\n" : "0\r\n")
				+ "ownerThreadExited=" + (preview.ownerThreadExited ? "1\r\n" : "0\r\n")
				+ "previewInactive=" + (preview.previewInactive ? "1\r\n" : "0\r\n")
				+ "recovery=" + (passed ? "visible\r\n"
					: (!preview.firstFrameCommitted ? "bypassed\r\n" : "fatal\r\n"))
				+ "requestedAlpha=" + std::to_string(alpha.requested) + "\r\n"
				+ "committedAlpha=" + std::to_string(alpha.committed) + "\r\n";
			HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
				CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE) return false;
			DWORD written = 0;
			const bool succeeded = WriteFile(file, report.data(),
				static_cast<DWORD>(report.size()), &written, nullptr) != FALSE
				&& written == report.size() && FlushFileBuffers(file) != FALSE;
			CloseHandle(file);
			return succeeded;
		}
		catch (...)
		{
			return false;
		}
	}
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
	// 监督建立前只能原子撤销；Host/Capture短锁也可能被故障线程持有。
	Inkeys::Business::ScrollFollow::RequestShutdownNoWait();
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
	{
		ShutdownTrace::Scope trace("set-off-scroll-follow");
		Inkeys::Business::ScrollFollow::RequestShutdown();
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
		Inkeys::Business::ScrollFollow::RequestShutdownNoWait();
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

IdtAtomic<bool> useMouseInput;

using namespace Inkeys;

namespace
{
	bool PublishEmbeddedResourceFileAtomically(const std::wstring& path,
		LPCWSTR type, LPCWSTR name) noexcept
	{
		const HRSRC resource = FindResourceW(nullptr, name, type);
		if (!resource) return false;
		const DWORD size = SizeofResource(nullptr, resource);
		const HGLOBAL loaded = LoadResource(nullptr, resource);
		const auto* bytes = loaded
			? static_cast<const char*>(LockResource(loaded)) : nullptr;
		if (!bytes || !size) return false;
		const DWORD attributes = GetFileAttributesW(path.c_str());
		if (attributes != INVALID_FILE_ATTRIBUTES)
		{
			if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
				return false;
		}
		else
		{
			const DWORD error = GetLastError();
			if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
				return false;
		}
		try
		{
			// 同目录新临时文件完整写入后再发布，失败不截断原 DLL。
			return Inkeys::PptSettings::WriteAtomically(path,
				std::string(bytes, size));
		}
		catch (...) { return false; }
	}

	HANDLE OpenVerifiedEmbeddedResourceFile(const std::wstring& path,
		LPCWSTR type, LPCWSTR name) noexcept
	{
		const HRSRC resource = FindResourceW(nullptr, name, type);
		if (!resource) return INVALID_HANDLE_VALUE;
		const DWORD expectedSize = SizeofResource(nullptr, resource);
		const HGLOBAL loaded = LoadResource(nullptr, resource);
		const auto* expected = loaded
			? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
		if (!expected || !expectedSize) return INVALID_HANDLE_VALUE;
		const DWORD attributes = GetFileAttributesW(path.c_str());
		if (attributes == INVALID_FILE_ATTRIBUTES ||
			(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
			return INVALID_HANDLE_VALUE;
		// 验证时独占写入/删除共享权，并保持句柄到 LoadLibrary 返回。
		HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
			nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (file == INVALID_HANDLE_VALUE) return file;
		BY_HANDLE_FILE_INFORMATION info = {};
		LARGE_INTEGER actualSize = {};
		if (!GetFileInformationByHandle(file, &info) ||
			(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
			!GetFileSizeEx(file, &actualSize) || actualSize.QuadPart != expectedSize)
		{
			CloseHandle(file);
			return INVALID_HANDLE_VALUE;
		}
		std::array<unsigned char, 64 * 1024> buffer = {};
		DWORD offset = 0;
		while (offset < expectedSize)
		{
			const DWORD count = (std::min)(static_cast<DWORD>(buffer.size()),
				expectedSize - offset);
			DWORD read = 0;
			if (!ReadFile(file, buffer.data(), count, &read, nullptr) ||
				read != count || std::memcmp(buffer.data(), expected + offset, count) != 0)
			{
				CloseHandle(file);
				return INVALID_HANDLE_VALUE;
			}
			offset += count;
		}
		return file;
	}

	HANDLE EnsureVerifiedEmbeddedResourceFile(const std::wstring& path,
		LPCWSTR type, LPCWSTR name) noexcept
	{
		// 正确的只读文件可直接复用；验证获得的 read pin 仍须持有到 LoadLibrary 返回。
		const HANDLE verified = OpenVerifiedEmbeddedResourceFile(path, type, name);
		if (verified != INVALID_HANDLE_VALUE) return verified;
		if (!PublishEmbeddedResourceFileAtomically(path, type, name))
			return INVALID_HANDLE_VALUE;
		return OpenVerifiedEmbeddedResourceFile(path, type, name);
	}

	// C1.6b：崩溃场景是白板且已恢复时，由主循环在启动完成后请求进入白板（走现有准入与交接）。
	std::atomic<bool> g_recoveryEnterWhiteboard{ false };
	void RequestRecoveryEnterWhiteboard(void*)
	{
		g_recoveryEnterWhiteboard.store(true, std::memory_order_release);
	}
	// C1.6b：恢复的墨迹在当前画面上可见时切到绘制（用户决定，2026-11-27）。可能来自绘制线程，只置标志，由主循环处理。
	std::atomic<bool> g_recoveryEnterDrawing{ false };
	void RequestRecoveryEnterDrawing(void*)
	{
		g_recoveryEnterDrawing.store(true, std::memory_order_release);
	}

	// C1.6b 崩溃恢复弹窗：在 Draw3 的恢复线程上同步调用。scene 0 桌面、1 白板；正文给出场景与最后保存时间。
	Inkeys::Drawing::Draw3::RecoveryPromptResult PromptInkRecovery(
		void*, int scene, std::uint64_t lastWriteFileTime, std::stop_token cancellation)
	{
		using Inkeys::Drawing::Draw3::RecoveryPromptResult;
		using Inkeys::UI::MessageBox::Result;
		if (cancellation.stop_requested()) return RecoveryPromptResult::Unavailable;
		std::wstring title = L"Recover ink";
		std::wstring body = scene == 1
			? L"Inkeys did not exit normally last time. Recover the ink in the whiteboard?\nLast saved: {}"
			: L"Inkeys did not exit normally last time. Recover the ink on the desktop canvas?\nLast saved: {}";
		std::wstring yes = L"Recover", no = L"Don't recover";
		LANGID language = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
		I18n::TextSnapshot localized;
		if (I18n::capture({ I18nKey.Dialogs.InkRecovery.Title,
			scene == 1 ? I18nKey.Dialogs.InkRecovery.Whiteboard : I18nKey.Dialogs.InkRecovery.Desktop,
			I18nKey.Dialogs.InkRecovery.Yes, I18nKey.Dialogs.InkRecovery.No }, localized)
			&& localized.text.size() == 4)
		{
			title = localized.text[0]; body = localized.text[1];
			yes = localized.text[2]; no = localized.text[3]; language = localized.language;
		}
		// 最后保存时间：今天只显示时分，否则带日期。
		std::wstring when = L"-";
		if (lastWriteFileTime != 0)
		{
			FILETIME utc{ static_cast<DWORD>(lastWriteFileTime), static_cast<DWORD>(lastWriteFileTime >> 32) };
			FILETIME local{};
			SYSTEMTIME saved{}, today{};
			if (FileTimeToLocalFileTime(&utc, &local) && FileTimeToSystemTime(&local, &saved))
			{
				GetLocalTime(&today);
				wchar_t buffer[64]{};
				if (saved.wYear == today.wYear && saved.wMonth == today.wMonth && saved.wDay == today.wDay)
					swprintf_s(buffer, L"%02u:%02u", saved.wHour, saved.wMinute);
				else
					swprintf_s(buffer, L"%04u-%02u-%02u %02u:%02u", saved.wYear, saved.wMonth, saved.wDay,
						saved.wHour, saved.wMinute);
				when = buffer;
			}
		}
		if (const auto position = body.find(L"{}"); position != std::wstring::npos) body.replace(position, 2, when);
		auto request = Inkeys::UI::MessageBox::MakeYesNoRequest(title.c_str(), body.c_str());
		request.language = language;
		request.labels.yes = yes.c_str();
		request.labels.no = no.c_str();
		// 主栏已建立：与运行中的其他确认框一样挂在主栏下，随置顶链一起保持在上层。
		// 主栏还没建好时不要求所有者，退回无所有者置顶（MessageBox 会周期重新置顶）。
		request.cancellation = cancellation; // 程序退出时关闭询问
		const HWND bar = Inkeys::Window::GetService().Handle(Inkeys::Window::WindowRole::Bar);
		if (bar && IsWindow(bar)) request.owner = bar;
		else request.ownerlessTopmostAtCreation = true;
		auto result = Inkeys::UI::MessageBox::Show(request);
		if (request.owner && result == Result::Failed && !cancellation.stop_requested())
		{
			// 主栏探测或建窗失败时，改用无所有者置顶框重试一次。
			request.owner = nullptr;
			request.ownerlessTopmostAtCreation = true;
			result = Inkeys::UI::MessageBox::Show(request);
		}
		if (cancellation.stop_requested()) return RecoveryPromptResult::Unavailable;
		if (result == Result::Yes) return RecoveryPromptResult::Accepted;
		if (result == Result::No) return RecoveryPromptResult::Declined;
		return RecoveryPromptResult::Unavailable;
	}

	LONG WINAPI CrashFilterLifecycleSentinel(EXCEPTION_POINTERS*)
	{
		return EXCEPTION_CONTINUE_SEARCH;
	}

	int RunCrashFilterLifecycleTest() noexcept
	{
		// 仅显式无窗口测试进程触碰 UEF；退出前恢复进入测试时的原处理器。
		const auto original = SetUnhandledExceptionFilter(nullptr);
		const auto originalPureCall = _get_purecall_handler();
		const auto originalInvalidParameter = _get_invalid_parameter_handler();
		const auto originalAbort = signal(SIGABRT, SIG_GET);
		CrashHandler::Initialize();
		CrashHandler::Initialize();
		// 教学安全模式：CRT 三个入口必须改为交给处理核心，重复初始化不得覆盖首次保存的旧值。
		const bool crtInstalled = _get_purecall_handler() != nullptr
			&& _get_invalid_parameter_handler() != nullptr
			&& signal(SIGABRT, SIG_GET) != SIG_DFL && signal(SIGABRT, SIG_GET) != SIG_ERR;
		const auto installed = SetUnhandledExceptionFilter(nullptr);
		SetUnhandledExceptionFilter(installed);
		CrashHandler::Shutdown();
		CrashHandler::Shutdown();
		const bool crtRestored = _get_purecall_handler() == originalPureCall
			&& _get_invalid_parameter_handler() == originalInvalidParameter
			&& signal(SIGABRT, SIG_GET) == originalAbort;
		if (!crtInstalled || !crtRestored)
		{
			SetUnhandledExceptionFilter(original);
			std::fputs("[CrashFilter] FAIL: CRT fatal entries were not installed or restored\n", stderr);
			return 1;
		}
		const auto afterNull = SetUnhandledExceptionFilter(CrashFilterLifecycleSentinel);
		if (!installed || afterNull != nullptr)
		{
			SetUnhandledExceptionFilter(original);
			std::fputs("[CrashFilter] FAIL: null previous filter was not restored\n", stderr);
			return 1;
		}

		CrashHandler::Initialize();
		const auto installedWithSentinel = SetUnhandledExceptionFilter(nullptr);
		SetUnhandledExceptionFilter(installedWithSentinel);
		CrashHandler::Shutdown();
		const auto afterSentinel = SetUnhandledExceptionFilter(original);
		if (!installedWithSentinel ||
			installedWithSentinel == CrashFilterLifecycleSentinel ||
			afterSentinel != CrashFilterLifecycleSentinel)
		{
			std::fputs("[CrashFilter] FAIL: non-null previous filter was not restored\n", stderr);
			return 1;
		}
		std::fputs("[CrashFilter] PASS: install and shutdown restore both previous filters\n", stderr);
		return 0;
	}

	#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
	int RunDesktopShortcutTest() noexcept
	{
		namespace fs = std::filesystem;
		const auto root = fs::temp_directory_path() / (L"inkeys-shortcut-shell-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
		const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(initialized)) return 1;
		struct Scope { fs::path root; ~Scope() { std::error_code ec; fs::remove_all(root,ec); CoUninitialize(); } } scope{root};
		try
		{
			int failures=0;
			auto check=[&](bool value,const char* name) { if (!value) { ++failures; std::fprintf(stderr,"[DesktopShortcutShell] FAIL: %s\n",name); } };
			const auto exe=GetCurrentExePath();
			using Kind = Inkeys::Business::DesktopShortcut::Kind;
			for (auto kind : {Kind::App,Kind::Whiteboard})
			for (bool correct : {false,true}) for (bool create : {false,true})
			{
				const auto directory=root/(std::to_wstring(static_cast<int>(kind))+std::to_wstring(correct)+std::to_wstring(create)); fs::create_directories(directory);
				const auto selected=directory/L"Selected.lnk", old=directory/L"Old.lnk";
				check(shortcutAssistant.SetShortcut(L"Selected",correct,create,directory.wstring(),kind),"independent missing-file guarantee succeeds");
				check(fs::exists(selected)==create,"only creation switch fills a missing shortcut");
				check(shortcutAssistant.CreateShortcut(old.wstring(),exe,kind),"create real ShellLink fixture");
				check(shortcutAssistant.SetShortcut(L"Selected",correct,create,directory.wstring(),kind),"apply frozen guarantee request");
				check(fs::exists(old)==!correct && fs::exists(selected)==(correct||create),"correction unifies old names independently");
				check(shortcutAssistant.CreateShortcut(selected.wstring(),(directory/L"Other.exe").wstring(),kind),"create wrong-target fixture");
				check(shortcutAssistant.SetShortcut(L"Selected",correct,create,directory.wstring(),kind),"apply target correction");
				check(shortcutAssistant.MatchesShortcut(selected.wstring(),exe,kind)==(correct||create),"each enabled guarantee repairs selected wrong target");
				check(!shortcutAssistant.SetShortcut(L"../invalid",true,true,directory.wstring(),kind),"invalid path does not perform shell operations");
			}
			const auto caseDirectory=root/L"case-only"; fs::create_directories(caseDirectory);
			const auto lower=caseDirectory/L"inkeys.lnk";
			check(shortcutAssistant.CreateShortcut(lower.wstring(),exe)
				&& shortcutAssistant.SetShortcut(L"Inkeys",true,false,caseDirectory.wstring())
				&& fs::exists(lower) && shortcutAssistant.IsShortcutPointingToDirectory(lower.wstring(),exe),
				"case-only selection cannot create and then delete the same Windows file");
			const auto unicodeDirectory=root/L"unicode-case"; fs::create_directories(unicodeDirectory);
			const auto unicodeLower=unicodeDirectory/L"ä.lnk";
			check(shortcutAssistant.CreateShortcut(unicodeLower.wstring(),exe)
				&& shortcutAssistant.SetShortcut(L"Ä",true,false,unicodeDirectory.wstring())
				&& fs::exists(unicodeLower) && shortcutAssistant.IsShortcutPointingToDirectory(unicodeLower.wstring(),exe),
				"Unicode case-only names cannot delete the same Windows file");
			const auto mixed=root/L"categories"; fs::create_directories(mixed);
			const auto appOld=mixed/L"OldApp.lnk", boardOld=mixed/L"OldBoard.lnk", custom=mixed/L"CustomArguments.lnk";
			auto fixture=[&](const fs::path& path,const std::wstring& arguments,int icon) {
				IShellLinkW* link=nullptr; IPersistFile* file=nullptr;
				HRESULT result=CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_IShellLinkW,reinterpret_cast<void**>(&link));
				if (FAILED(result)) return false;
				result=link->SetPath(exe.c_str());
				if (SUCCEEDED(result)) result=link->SetArguments(arguments.c_str());
				if (SUCCEEDED(result)) result=link->SetIconLocation(exe.c_str(),icon);
				if (SUCCEEDED(result)) result=link->QueryInterface(IID_IPersistFile,reinterpret_cast<void**>(&file));
				if (SUCCEEDED(result)) { result=file->Save(path.c_str(),TRUE); file->Release(); }
				link->Release(); return SUCCEEDED(result);
			};
			check(shortcutAssistant.CreateShortcut(appOld.wstring(),exe)
				&& shortcutAssistant.CreateShortcut(boardOld.wstring(),exe,Kind::Whiteboard)
				&& fixture(custom,L"-Whiteboard"+std::wstring(1100,L' ')+L"-Other",0),"create two categories and long unknown arguments");
			check(shortcutAssistant.ClassifyShortcut(custom.wstring(),exe)==ShortcutAssistantClass::Classification::NotOurs,
				"long argument suffix cannot be truncated into a whiteboard classification");
			check(shortcutAssistant.SetShortcut(L"App",true,false,mixed.wstring())
				&& !fs::exists(appOld) && fs::exists(boardOld) && fs::exists(custom),"application correction preserves whiteboard and unknown argument links");
			check(shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& !fs::exists(boardOld) && fs::exists(mixed/L"App.lnk") && fs::exists(custom)
				&& shortcutAssistant.MatchesShortcut((mixed/L"Board.lnk").wstring(),exe,Kind::Whiteboard),
				"whiteboard correction preserves application and reads back its exact arguments/icon");
			const auto board=mixed/L"Board.lnk";
			check(shortcutAssistant.CreateShortcut(board.wstring(),exe)
				&& shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard),"wrong category at selected name is corrected");
			check(fixture(board,L"-Whiteboard",0) && !shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard)
				&& shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard),"whiteboard wrong icon is corrected despite matching arguments");
			check(fixture(board,L"  -whiteboard  ",0)
				&& shortcutAssistant.ClassifyShortcut(board.wstring(),exe)==ShortcutAssistantClass::Classification::Whiteboard
				&& shortcutAssistant.SetShortcut(L"Board",true,false,mixed.wstring(),Kind::Whiteboard)
				&& shortcutAssistant.MatchesShortcut(board.wstring(),exe,Kind::Whiteboard),"whiteboard trim/case classification is normalized to canonical contents");
			check(shortcutAssistant.CreateShortcut((mixed/L"board.lnk").wstring(),exe,Kind::Whiteboard)
				&& shortcutAssistant.SetShortcut(L"BOARD",true,false,mixed.wstring(),Kind::Whiteboard)
				&& fs::exists(board),"case-only whiteboard name never deletes its own selected link");
			const auto wrongExe=mixed/L"Different.exe";
			check(shortcutAssistant.ClassifyShortcut(board.wstring(),wrongExe.wstring())==ShortcutAssistantClass::Classification::NotOurs,
				"target classification requires exact executable identity rather than a substring");
			std::fprintf(stderr,"[DesktopShortcutShell] %s: real ShellLink operations in isolated temporary directories\n",failures ? "FAIL" : "PASS");
			return failures ? 1 : 0;
		}
		catch (...) { std::fputs("[DesktopShortcutShell] FAIL: isolated test exception\n",stderr); return 1; }
	}

	#endif

	int RunConfigBoundaryTest() noexcept
	{
		const char* stage = "setup";
		try
		{
			// 仅在仓库忽略目录放隔离配置，精确参数返回后绝不进入产品启动链。
			const auto root = std::filesystem::current_path() /
				"TestResults" / "release-hardening" /
				("config-boundary-" + std::to_string(GetCurrentProcessId()));
			std::filesystem::create_directories(root / "Inkeys" / "Config");
			globalPath = root.wstring() + L"\\";
			const auto mainConfig = root / "Inkeys" / "Config" / "main.json";
			const auto writeBytes = [](const std::filesystem::path& path,
				const std::string& bytes)
				{
					std::ofstream file(path, std::ios::binary | std::ios::trunc);
					file.write(bytes.data(), bytes.size());
					return file.good();
				};
			const auto readBytes = [](const std::filesystem::path& path)
				{
					std::ifstream file(path, std::ios::binary);
					return std::string(std::istreambuf_iterator<char>(file),
						std::istreambuf_iterator<char>());
				};
			stage = "main malformed";
			if (!writeBytes(mainConfig, "{broken")) return 1;
			Inkeys::Config isolatedConfig;
			const bool badMainRead = isolatedConfig.ReadAll();
			const bool badMainWrite = isolatedConfig.Write();
			if (badMainRead || badMainWrite || readBytes(mainConfig) != "{broken")
			{
				std::fputs("[ConfigBoundary] FAIL: malformed existing file was overwritten\n", stderr);
				return 1;
			}
			for (const char* nonObject : { "[]", "1", "\"x\"" })
			{
				Inkeys::Config nonObjectConfig;
				if (!writeBytes(mainConfig, nonObject)) return 1;
				stage = "non-object main read";
				const bool mainRead = nonObjectConfig.ReadAll();
				stage = "non-object main write";
				const bool mainWrite = nonObjectConfig.Write();
				if (mainRead || mainWrite || readBytes(mainConfig) != nonObject)
				{
					std::fputs("[ConfigBoundary] FAIL: non-object JSON was accepted\n", stderr);
					return 1;
				}
			}
			stage = "deeply nested";
			const std::string deeplyNested = "{\"unknown\":" +
				std::string(80, '[') + "0" + std::string(80, ']') + "}";
			Inkeys::Config deepConfig;
			if (!writeBytes(mainConfig, deeplyNested) || deepConfig.ReadAll() ||
				deepConfig.Write() || readBytes(mainConfig) != deeplyNested)
			{
				std::fputs("[ConfigBoundary] FAIL: deeply nested JSON replaced the last file\n", stderr);
				return 1;
			}
			stage = "near limit";
			std::string nearLimit = "{\"unknown\":\"";
			nearLimit.append(16 * 1024 * 1024 - 128, 'x');
			nearLimit += "\"}";
			Inkeys::Config nearLimitConfig;
			if (!writeBytes(mainConfig, nearLimit) ||
				!nearLimitConfig.ReadAll() || nearLimitConfig.Write() ||
				readBytes(mainConfig) != nearLimit)
			{
				std::fputs("[ConfigBoundary] FAIL: expanded JSON replaced the last readable file\n", stderr);
				return 1;
			}
			stage = "single instance startup preference";
			for (const char* value : { "false", "true", "0", "1", "\"true\"", "null", "[]", "{}" })
			{
				const std::string json=std::string("{\"Config\":{\"AllowMultipleInstances\":")+value+"}}";
				Inkeys::Config policy;
				if (!writeBytes(mainConfig,json) || !policy.ReadMini({"Config.AllowMultipleInstances"},true)
					|| policy.Config.AllowMultipleInstances != (strcmp(value,"true")==0) || readBytes(mainConfig)!=json) return 1;
			}
			Inkeys::Config emptyPolicy;
			if (!writeBytes(mainConfig,"{}") || !emptyPolicy.ReadMini({"Config.AllowMultipleInstances"},true)
				|| emptyPolicy.Config.AllowMultipleInstances) return 1;
			const std::string legacyPolicy=R"({"Config":{"AllowMultipleInstances":true},"UI":{"Bar":{"ButtonLayout":[]}}})";
			if (!writeBytes(mainConfig,legacyPolicy) || !emptyPolicy.ReadMini({"Config.AllowMultipleInstances"},true)
				|| !emptyPolicy.Config.AllowMultipleInstances || readBytes(mainConfig)!=legacyPolicy) return 1;
			emptyPolicy.Config.AllowMultipleInstances=false;
			Inkeys::Config restoredPolicy;
			if (!emptyPolicy.Write() || !restoredPolicy.ReadMini({"Config.AllowMultipleInstances"},true)
				|| restoredPolicy.Config.AllowMultipleInstances) return 1;
			stage = "eraser cursor configuration";
			{
				Inkeys::Config appearance;
				auto& eraser = appearance.Drawing.Eraser;
				const std::array fields{ &eraser.Shape, &eraser.CursorPattern, &eraser.CursorTheme };
				const std::array names{ "Shape", "CursorPattern", "CursorTheme" };
				const auto upload = appearance.GetUploadInfo();
				for (size_t index = 0; index < fields.size(); ++index)
				{
					const std::string path = std::string("Drawing.Eraser.") + names[index];
					if (fields[index]->load() != 0 || !writeBytes(mainConfig, "{}")) return 1;
					*fields[index] = 1;
					if (!appearance.ReadMini({path}) || fields[index]->load() != 0) return 1;
					// 布尔/浮点/超宽整数不能经过窄化伪装成合法外观值。
					for (const char* raw : { "0", "1", "2", "-1", "3", "99", "true", "1.0", "\"1\"", "null", "[]", "{}",
						"4294967296", "4294967297", "18446744073709551615", "-4294967296", "-4294967295" })
					{
						const std::string json = std::string("{\"Drawing\":{\"Eraser\":{\"") + names[index] + "\":" + raw + "}}}";
						const int expected = strcmp(raw,"1") == 0 ? 1 : index != 2 && strcmp(raw,"2") == 0 ? 2 : 0;
						*fields[index] = 99;
						if (!writeBytes(mainConfig,json) || !appearance.ReadMini({path}) || fields[index]->load() != expected) return 1;
						*fields[index] = 99;
						if (!appearance.ReadAll() || fields[index]->load() != expected) return 1;
					}
				}
				eraser.Shape=2; eraser.CursorPattern=2; eraser.CursorTheme=1;
				Inkeys::Config frozen; frozen=appearance;
				eraser.Shape=0; eraser.CursorPattern=0; eraser.CursorTheme=0;
				Inkeys::Config restored;
				if (!frozen.Write() || !restored.ReadAll() || restored.Drawing.Eraser.Shape.load()!=2 ||
					restored.Drawing.Eraser.CursorPattern.load()!=2 || restored.Drawing.Eraser.CursorTheme.load()!=1 ||
					frozen.GetUploadInfo()!=upload) return 1;
				// 手掌独立形状：缺键为 -1（跟随），只接受 -1..2 的窄整数。
				auto& palmShape = appearance.Drawing.PalmEraser.Shape;
				if (palmShape.load() != -1) return 1;
				for (const char* raw : { "-1", "0", "1", "2", "3", "-2", "true", "1.0", "\"1\"", "null", "4294967297" })
				{
					const std::string json = std::string("{\"Drawing\":{\"PalmEraser\":{\"Shape\":") + raw + "}}}";
					const int expected = strcmp(raw,"0") == 0 ? 0 : strcmp(raw,"1") == 0 ? 1 : strcmp(raw,"2") == 0 ? 2 : -1;
					palmShape = 99;
					if (!writeBytes(mainConfig,json) || !appearance.ReadMini({"Drawing.PalmEraser.Shape"}) || palmShape.load() != expected) return 1;
				}
				stage = "palm eraser size configuration";
				auto& palm = appearance.Drawing.PalmEraser;
				const std::array sizeFields{ &palm.SizeMode, &palm.SizeMethodCircle, &palm.SizeMethodRectangle,
					&palm.SizeMethodSquare, &palm.SizeMultiplierPercent };
				const std::array sizeNames{ "SizeMode", "SizeMethodCircle", "SizeMethodRectangle", "SizeMethodSquare", "SizeMultiplierPercent" };
				for (size_t index = 0; index < sizeFields.size(); ++index)
				{
					const std::string path = std::string("Drawing.PalmEraser.") + sizeNames[index];
					const int defaultValue = index == 4 ? 100 : 0;
					if (sizeFields[index]->load() != defaultValue || !writeBytes(mainConfig, "{}")) return 1;
					*sizeFields[index] = 99;
					if (!appearance.ReadMini({path}) || sizeFields[index]->load() != defaultValue) return 1;
					// 覆盖全部合法枚举、倍率两端和相邻越界值，以及不能窄化的原始类型。
					for (const char* raw : { "0", "1", "2", "3", "4", "-1", "24", "25", "100", "300", "301",
						"true", "false", "1.0", "100.0", "\"1\"", "null", "[]", "{}", "4294967296", "4294967297",
						"4294967396", "18446744073709551615", "-4294967296", "-4294967295" })
					{
						const std::string json = std::string("{\"Drawing\":{\"PalmEraser\":{\"") + sizeNames[index] + "\":" + raw + "}}}";
						const int expected = index == 4 ? (strcmp(raw,"25") == 0 ? 25 : strcmp(raw,"300") == 0 ? 300 : 100)
							: strcmp(raw,"1") == 0 ? 1 : strcmp(raw,"2") == 0 ? 2 : index != 0 && strcmp(raw,"3") == 0 ? 3 : 0;
						*sizeFields[index] = 99;
						if (!writeBytes(mainConfig,json) || !appearance.ReadMini({path}) || sizeFields[index]->load() != expected) return 1;
						*sizeFields[index] = 99;
						if (!appearance.ReadAll() || sizeFields[index]->load() != expected) return 1;
					}
				}
			}
			stage = "canvas cache configuration";
			{
				using Limits = Inkeys::CanvasCacheCustomLimits;
				Inkeys::Config canvasCache;
				auto& cache = canvasCache.Storage.CanvasCache;
				const int automatic = static_cast<int>(Inkeys::CanvasCacheTier::Auto);
				const int custom = static_cast<int>(Inkeys::CanvasCacheTier::Custom);
				if (!writeBytes(mainConfig, "{}") || !canvasCache.ReadAll()
					|| cache.Tier.load() != automatic || cache.CustomUndoMB.load() != 64 || cache.CustomCompositionMB.load() != 192)
				{
					std::fputs("[ConfigBoundary] FAIL: missing canvas cache keys did not use defaults\n", stderr);
					return 1;
				}
				cache.Tier = custom;
				cache.CustomUndoMB = Limits::UndoMinMB;
				cache.CustomCompositionMB = Limits::CompositionMaxMB;
				if (!canvasCache.Write() || !canvasCache.ReadAll()
					|| cache.Tier.load() != custom || cache.CustomUndoMB.load() != Limits::UndoMinMB
					|| cache.CustomCompositionMB.load() != Limits::CompositionMaxMB)
				{
					std::fputs("[ConfigBoundary] FAIL: canvas cache preferences did not round-trip\n", stderr);
					return 1;
				}
			}
			stage = "touch reconnect configuration";
			// 旧配置缺键默认开启；关闭及重新开启都必须经真实 main.json 写入/读取恢复。
			Inkeys::Config reconnectDefaults;
			if (!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect ||
				!writeBytes(mainConfig, "{}") || !reconnectDefaults.ReadAll() ||
				!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect)
			{
				std::fputs("[ConfigBoundary] FAIL: touch reconnect default was not enabled\n", stderr);
				return 1;
			}
			// 适用设备（触摸 / 笔尾）旧配置缺键时默认都开启，且各自独立往返。
			if (!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectTouch ||
				!reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectPenTail)
			{
				std::fputs("[ConfigBoundary] FAIL: touch reconnect device defaults were not enabled\n", stderr);
				return 1;
			}
			for (const bool enabled : { false, true })
			{
				reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect = enabled;
				reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectTouch = enabled;
				reconnectDefaults.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectPenTail = !enabled;
				Inkeys::Config restoredReconnect;
				if (!reconnectDefaults.Write() || !restoredReconnect.ReadAll() ||
					restoredReconnect.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectTouch.load() != enabled ||
					restoredReconnect.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectPenTail.load() == enabled ||
					restoredReconnect.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect.load() != enabled)
				{
					std::fputs("[ConfigBoundary] FAIL: touch reconnect preference did not round-trip\n", stderr);
					return 1;
				}
			}
			stage = "PPT idle fade scopes";
			Inkeys::Config idleDefaults;
			if (!writeBytes(mainConfig,"{}") || !idleDefaults.ReadAll()
				|| !idleDefaults.PlugIn.PPTHelper.IdleFadeBottomPair
				|| !idleDefaults.PlugIn.PPTHelper.IdleFadeMiddlePair
				|| idleDefaults.PlugIn.PPTHelper.IdleFadeMainBar) return 1;
			for (int mask=0;mask<8;++mask)
			{
				idleDefaults.PlugIn.PPTHelper.IdleFadeBottomPair=(mask&1)!=0;
				idleDefaults.PlugIn.PPTHelper.IdleFadeMiddlePair=(mask&2)!=0;
				idleDefaults.PlugIn.PPTHelper.IdleFadeMainBar=(mask&4)!=0;
				idleDefaults.PlugIn.PPTHelper.IdleFadeSeconds=15;
				idleDefaults.Experimental.Inkeys3.UI3.BackgroundOpacity=45;
				idleDefaults.Experimental.Inkeys3.UI3.ContentOpacity=55;
				Inkeys::Config full,mini;
				if (!idleDefaults.Write() || !full.ReadAll() || !mini.ReadMini({"PlugIn.PPTHelper"},true)) return 1;
				for (auto* restored:{&full,&mini})
					if (restored->PlugIn.PPTHelper.IdleFadeBottomPair.load()!=((mask&1)!=0)
						|| restored->PlugIn.PPTHelper.IdleFadeMiddlePair.load()!=((mask&2)!=0)
						|| restored->PlugIn.PPTHelper.IdleFadeMainBar.load()!=((mask&4)!=0)
						|| restored->PlugIn.PPTHelper.IdleFadeSeconds!=15) return 1;
				if (full.Experimental.Inkeys3.UI3.BackgroundOpacity!=45
					|| full.Experimental.Inkeys3.UI3.ContentOpacity!=55) return 1;
			}
			for (const char* invalid:{"0","1","\"false\"","null","{}","[]"})
			{
				const auto json=std::string("{\"PlugIn\":{\"PPTHelper\":{\"IdleFadeBottomPair\":")+invalid
					+",\"IdleFadeMiddlePair\":"+invalid+",\"IdleFadeMainBar\":"+invalid+"}}}";
				Inkeys::Config value;
				if (!writeBytes(mainConfig,json)||!value.ReadAll()||!value.PlugIn.PPTHelper.IdleFadeBottomPair
					||!value.PlugIn.PPTHelper.IdleFadeMiddlePair||value.PlugIn.PPTHelper.IdleFadeMainBar) return 1;
			}
			stage = "performance and general drawing preferences";
			Inkeys::Config drawingDefaults;
			if (!writeBytes(mainConfig, "{}") || !drawingDefaults.ReadAll() ||
				drawingDefaults.UI.FrameRate != 60 || drawingDefaults.Drawing.FrameRate != 120 ||
				!drawingDefaults.Drawing.MultiTouchEnabled ||
				drawingDefaults.Drawing.InkPredictionMode != 2 || drawingDefaults.Drawing.Laser.MultiTouchEnabled ||
				drawingDefaults.Drawing.Particles.Enabled || drawingDefaults.Drawing.Particles.Direction != 0 ||
				drawingDefaults.Drawing.Particles.Limit != 1 ||
				!drawingDefaults.Drawing.Particles.LaserTrail || !drawingDefaults.Drawing.Particles.LaserDissolve ||
				!drawingDefaults.Drawing.Particles.ClearDissolve || !drawingDefaults.Drawing.Laser.ClickWaveEnabled ||
				!drawingDefaults.Drawing.MultiTouchTools.Pen ||
				!drawingDefaults.Drawing.MultiTouchTools.Highlighter || !drawingDefaults.Drawing.MultiTouchTools.Eraser ||
				!drawingDefaults.Drawing.MultiTouchTools.Shape || drawingDefaults.UI.DesktopCanvasNonFullscreen) return 1;
			for (const int frameRate : { 30, 60, 120, 240 })
				for (const int prediction : { 0, 1, 2 })
				{
					drawingDefaults.UI.FrameRate = frameRate == 30 ? 30 : 60;
					drawingDefaults.Drawing.FrameRate = frameRate;
					drawingDefaults.Drawing.InkPredictionMode = prediction;
					drawingDefaults.Drawing.MultiTouchEnabled = false;
					drawingDefaults.Drawing.Laser.MultiTouchEnabled = true;
					drawingDefaults.Drawing.Particles.Enabled = prediction == 1;
					// 预测只有三档，在 240 FPS 轮次偏移一档以覆盖极致档。
					const int limit = prediction + (frameRate == 240 ? 1 : 0);
					drawingDefaults.Drawing.Particles.Direction = prediction == 2 ? 1 : 0;
					drawingDefaults.Drawing.Particles.Limit = limit;
					drawingDefaults.Drawing.Particles.LaserTrail = prediction == 0;
					drawingDefaults.Drawing.Particles.LaserDissolve = prediction == 2;
					drawingDefaults.Drawing.Particles.ClearDissolve = prediction != 2;
					drawingDefaults.Drawing.Laser.ClickWaveEnabled = prediction == 1;
					Inkeys::Config restoredDrawing;
					if (!drawingDefaults.Write() || !restoredDrawing.ReadAll() ||
						restoredDrawing.UI.FrameRate.load() != drawingDefaults.UI.FrameRate.load() ||
						restoredDrawing.Drawing.FrameRate != frameRate || restoredDrawing.Drawing.InkPredictionMode != prediction ||
						restoredDrawing.Drawing.MultiTouchEnabled || !restoredDrawing.Drawing.Laser.MultiTouchEnabled ||
						restoredDrawing.Drawing.Particles.Enabled.load() != (prediction == 1) ||
						restoredDrawing.Drawing.Particles.Direction.load() != (prediction == 2 ? 1 : 0) ||
						restoredDrawing.Drawing.Particles.Limit.load() != limit ||
						restoredDrawing.Drawing.Particles.LaserTrail.load() != (prediction == 0) ||
						restoredDrawing.Drawing.Particles.LaserDissolve.load() != (prediction == 2) ||
						restoredDrawing.Drawing.Particles.ClearDissolve.load() != (prediction != 2) ||
						restoredDrawing.Drawing.Laser.ClickWaveEnabled.load() != (prediction == 1)) return 1;
				}
			// 全局关闭不清除激光子偏好；类型错误和超宽整数不能变成合法的离散选项。
			for (const char* invalid : { "true", "false", "30.0", "\"60\"", "-1", "0", "90", "4294967326", "18446744073709551615" })
			{
				const auto json = std::string("{\"UI\":{\"FrameRate\":") + invalid +
					"},\"Drawing\":{\"FrameRate\":" + invalid + "}}";
				Inkeys::Config invalidDrawing;
				if (!writeBytes(mainConfig, json) || !invalidDrawing.ReadAll() ||
					invalidDrawing.UI.FrameRate != 60 || invalidDrawing.Drawing.FrameRate != 120) return 1;
			}
			for (const char* invalid : { "true", "false", "1.0", "\"2\"", "-1", "3", "4294967298", "18446744073709551615" })
			{
				Inkeys::Config invalidPrediction;
				if (!writeBytes(mainConfig, std::string("{\"Drawing\":{\"InkPredictionMode\":") + invalid + "}}") ||
					!invalidPrediction.ReadAll() || invalidPrediction.Drawing.InkPredictionMode != 2) return 1;
			}
			stage = "canvas particle limit validation";
			for (const char* invalid : { "true", "false", "\"1\"", "\"0\"", "1.5", "0.0", "-1", "4",
				"4294967296", "4294967298", "18446744073709551615", "null", "{}", "[]" })
			{
				Inkeys::Config invalidLimit;
				if (!writeBytes(mainConfig, std::string("{\"Drawing\":{\"Particles\":{\"Limit\":") + invalid + "}}}") ||
					!invalidLimit.ReadAll() || invalidLimit.Drawing.Particles.Limit != 1) return 1;
			}
			stage = "whiteboard theme preference";
			Inkeys::Config themeConfig;
			if (!themeConfig.SetWhiteboardThemeDefault(0xE5E7EB,2) || !themeConfig.Write()) return 1;
			Inkeys::Config restartedTheme;
			if (!restartedTheme.ReadAll()) return 1;
			const auto rememberedTheme=restartedTheme.Drawing.Whiteboard.DefaultTheme.load();
			if (rememberedTheme.backgroundRgb!=0xE5E7EB || rememberedTheme.pattern!=2 ||
				Inkeys::Drawing::Draw3::RunWhiteboardThemePreferenceProductionTest({rememberedTheme.backgroundRgb,
					static_cast<Inkeys::Drawing::Draw3::WhiteboardPattern>(rememberedTheme.pattern)})!=0)
			{
				std::fputs("[ConfigBoundary] FAIL: persisted theme did not initialize a fresh whiteboard Controller\n",stderr);
				return 1;
			}
			stage = "pen haptic configuration";
			Inkeys::Config hapticDefaults;
			if (!hapticDefaults.Drawing.Haptics.Drawing || !hapticDefaults.Drawing.Haptics.Buttons ||
				!writeBytes(mainConfig, "{}") || !hapticDefaults.ReadAll() ||
				!hapticDefaults.Drawing.Haptics.Drawing || !hapticDefaults.Drawing.Haptics.Buttons)
			{
				std::fputs("[ConfigBoundary] FAIL: pen haptic defaults were not enabled\n", stderr);
				return 1;
			}
			for (const bool drawing : { false, true }) for (const bool buttons : { false, true })
			{
				hapticDefaults.Drawing.Haptics.Drawing = drawing;
				hapticDefaults.Drawing.Haptics.Buttons = buttons;
				Inkeys::Config restoredHaptics;
				if (!hapticDefaults.Write() || !restoredHaptics.ReadAll() ||
					restoredHaptics.Drawing.Haptics.Drawing.load() != drawing ||
					restoredHaptics.Drawing.Haptics.Buttons.load() != buttons)
				{
					std::fputs("[ConfigBoundary] FAIL: independent pen haptic preferences did not round-trip\n", stderr);
					return 1;
				}
			}
			stage = "Draw3 device preferences";
			Inkeys::Config deviceDefaults;
			constexpr int automaticAcceleration = static_cast<int>(Inkeys::Draw3RenderAccelerationPreference::Automatic);
			if (deviceDefaults.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != automaticAcceleration ||
				!deviceDefaults.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility ||
				!writeBytes(mainConfig, "{}") || !deviceDefaults.ReadAll() ||
				deviceDefaults.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != automaticAcceleration ||
				!deviceDefaults.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility)
			{
				std::fputs("[ConfigBoundary] FAIL: Draw3 device preferences did not default to automatic/compatible\n", stderr);
				return 1;
			}
			// 画布渲染加速三档：自动 / 硬件加速 / 软件加速。
			for (const int acceleration : { 0, 1, 2 })
				for (const bool compatibility : { false, true })
				{
					deviceDefaults.Experimental.Inkeys3.Draw3.RenderAcceleration = acceleration;
					deviceDefaults.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility = compatibility;
					Inkeys::Config restoredDevice;
					if (!deviceDefaults.Write() || !restoredDevice.ReadAll() ||
						restoredDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != acceleration ||
						restoredDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility.load() != compatibility)
					{
						std::fputs("[ConfigBoundary] FAIL: Draw3 device preferences did not round-trip\n", stderr);
						return 1;
					}
					Inkeys::Config copiedDevice;
					copiedDevice = restoredDevice;
					Inkeys::Config miniDevice;
					if (!miniDevice.ReadMini({ "Experimental.Inkeys3.Draw3.RenderAcceleration",
						"Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility" }) ||
						miniDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != acceleration ||
						miniDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility.load() != compatibility ||
						copiedDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != acceleration ||
						copiedDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility.load() != compatibility)
						return 1;
					const auto uploadInfo = restoredDevice.GetUploadInfo();
					if (uploadInfo.find("RenderAcceleration") != std::string::npos ||
						uploadInfo.find("EnableZhaoxinCompatibility") != std::string::npos) return 1;
				}
			// 加速档只接受精确整数 0..2；兆芯兼容只接受布尔值；非法值均回到默认。
			const std::pair<const char*, const char*> invalidDeviceValues[]{ { "3", "0" }, { "-1", "1" },
				{ "true", "\"false\"" }, { "\"1\"", "null" }, { "null", "{}" }, { "{}", "[]" }, { "[]", "0" } };
			for (const auto& [acceleration, compatibility] : invalidDeviceValues)
			{
				Inkeys::Config invalidDevice;
				const std::string invalidJson = "{\"Experimental\":{\"Inkeys3\":{\"Draw3\":{" +
					std::string("\"RenderAcceleration\":") + acceleration +
					",\"EnableZhaoxinCompatibility\":" + compatibility + "}}}}";
				if (!writeBytes(mainConfig, invalidJson) || !invalidDevice.ReadAll() ||
					invalidDevice.Experimental.Inkeys3.Draw3.RenderAcceleration.load() != automaticAcceleration ||
					!invalidDevice.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility)
				{
					std::fputs("[ConfigBoundary] FAIL: invalid Draw3 device preferences were accepted\n", stderr);
					return 1;
				}
			}
			stage = "palm eraser configuration";
			{
				using PalmSettings = Inkeys::Drawing::Draw3::PalmEraser::Settings;
				struct RestorePalmDeviceDefault final
				{
					bool previous = Inkeys::ConfigDetail::GetDefaultLargeScreenDevice();
					~RestorePalmDeviceDefault() { Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(previous); }
				} restorePalmDefault;
				const auto palmSnapshot = [](const Inkeys::Config& value)
				{
					const auto& saved = value.Drawing.PalmEraser;
					PalmSettings result;
					result.enabled = saved.Enabled.load(); result.thresholdPercent = saved.ThresholdPercent.load();
					result.recognitionWindowMs = saved.RecognitionWindowMs.load();
					result.parallelWriting = saved.ParallelWriting.load();
					result.sizeMode = saved.SizeMode.load();
					result.sizeMethods = { saved.SizeMethodCircle.load(), saved.SizeMethodRectangle.load(), saved.SizeMethodSquare.load() };
					result.sizeMultiplierPercent = saved.SizeMultiplierPercent.load();
					result.tools = { saved.Tools.Pen.load(), saved.Tools.HardPen.load(), saved.Tools.Highlighter.load(),
						saved.Tools.Laser.load(), saved.Tools.Eraser.load(), saved.Tools.Shape.load(), saved.Tools.Brush.load() };
					return result;
				};
				const auto requirePalm = [](bool condition, const char* check)
				{
					if (!condition) std::fprintf(stderr, "[ConfigBoundary] FAIL: PalmEraser %s\n", check);
					return condition;
				};
				for (const bool largeScreen : { false, true })
				{
					Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(largeScreen);
					PalmSettings defaults; defaults.enabled = largeScreen;
					Inkeys::Config fresh, mini;
					if (!requirePalm(writeBytes(mainConfig, "{}") && fresh.ReadAll()
						&& mini.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(fresh) == defaults
						&& palmSnapshot(mini) == defaults, "frozen device defaults/ReadMini")) return 1;
					// 缺省大屏即使没有 EDID 仍开启，并用用户确认的100×100系统DIP阈值。
					Inkeys::Drawing::Draw3::SpeedEraser::DisplayScale noEdid;
					noEdid.monitor = 1; noEdid.pixelWidth = 1920; noEdid.pixelHeight = 1080;
					noEdid.logicalOutputKnown = true;
					const auto fallbackScale = Inkeys::Drawing::Draw3::PalmEraser::ResolvePreviewScale(noEdid);
					Inkeys::Drawing::Draw3::PalmEraser::State fallbackState;
					fallbackState.Begin(palmSnapshot(fresh), fallbackScale,
						Inkeys::Drawing::Draw3::PalmEraser::ToolCategory::Pen, 1000, 1000);
					(void)fallbackState.Observe({100,100,100,100,
						Inkeys::Drawing::Draw3::SpeedEraser::ContactAreaUnits::CanvasPixels}, 1050);
					if (!requirePalm(fallbackScale.available && fallbackScale.estimated
						&& fallbackState.active == largeScreen, "EDID loss preserves frozen device default and DIP recognition")) return 1;
					for (const int window : { 100, 150, 250, 500 }) for (const int percent : { 1, 9, 10, 24, 25, 100, 400 })
					{
						auto& saved = fresh.Drawing.PalmEraser;
						saved.Enabled = !largeScreen; saved.ThresholdPercent = percent;
						saved.RecognitionWindowMs = window; saved.ParallelWriting = window != 250;
						saved.SizeMode = window % 3;
						saved.SizeMethodCircle = percent % 4; saved.SizeMethodRectangle = (percent + 1) % 4;
						saved.SizeMethodSquare = (percent + 2) % 4; saved.SizeMultiplierPercent = 25 + percent % 276;
						const std::array fields{ &saved.Tools.Pen, &saved.Tools.HardPen, &saved.Tools.Highlighter,
							&saved.Tools.Laser, &saved.Tools.Eraser, &saved.Tools.Shape, &saved.Tools.Brush };
						for (size_t index = 0; index < fields.size(); ++index) *fields[index] = (index + window + percent) % 2 == 0;
						const auto expected = palmSnapshot(fresh);
						Inkeys::Config restored, partial;
						partial.UI.FrameRate = 30;
						if (!requirePalm(fresh.Write() && restored.ReadAll()
							&& partial.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(restored) == expected
							&& palmSnapshot(partial) == expected && partial.UI.FrameRate == 30,
							"valid values and seven tools roundtrip")) return 1;
						Inkeys::Config copied, assigned; copied = restored; assigned = restored;
						if (!requirePalm(palmSnapshot(copied) == expected && palmSnapshot(assigned) == expected
							&& restored.GetUploadInfo().find("PalmEraser") == std::string::npos,
							"copy/assignment/NoUpload")) return 1;
						copied.ResetToDefaults();
						if (!requirePalm(palmSnapshot(copied) == defaults, "reset and Brush default")) return 1;
					}
					// 类型和宽整数必须在窄化前拒绝，不能把低32位误读为100或150。
					for (const char* key : { "ThresholdPercent", "RecognitionWindowMs" })
						for (const char* invalid : { "true", "false", "250.0", "\"250\"", "-1", "0", "401",
							"4294967396", "4294967446", "18446744073709551615", "null", "{}", "[]" })
						{
							const auto json = std::string("{\"Drawing\":{\"PalmEraser\":{\"") + key + "\":" + invalid + "}}}";
							Inkeys::Config invalidAll, invalidMini;
							if (!requirePalm(writeBytes(mainConfig, json) && invalidAll.ReadAll()
								&& invalidMini.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(invalidAll) == defaults
								&& palmSnapshot(invalidMini) == defaults, "strict integer type/range fallback")) return 1;
						}
					for (const char* invalid : { "0", "1", "\"false\"", "null", "{}", "[]" })
					{
						const auto json = std::string("{\"Drawing\":{\"PalmEraser\":{\"Enabled\":") + invalid
							+ ",\"ParallelWriting\":" + invalid + ",\"Tools\":{\"Brush\":" + invalid + "}}}}";
						Inkeys::Config invalidAll, invalidMini;
						if (!requirePalm(writeBytes(mainConfig, json) && invalidAll.ReadAll()
							&& invalidMini.ReadMini({ "Drawing.PalmEraser" }) && palmSnapshot(invalidAll) == defaults
							&& palmSnapshot(invalidMini) == defaults, "strict bool fallback")) return 1;
					}
				}
			}
			stage = "taskbar scale device defaults";
			struct RestoreDeviceDefault final
			{
				bool previous = Inkeys::ConfigDetail::GetDefaultLargeScreenDevice();
				~RestoreDeviceDefault() { Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(previous); }
			} restoreDeviceDefault;
			for (const bool largeScreen : { false, true })
			{
				Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(largeScreen);
				// 小尺寸模式起默认统一为基础量模式 1，不再随大屏设备变化；保留两种设备循环以确认与设备无关。
				const int defaultMode = 1;
				Inkeys::Config scaleDefaults;
				if (scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode)
					return 1;
				for (const char* value : { "missing", "-1", "3", "1.0", "2.0", "\"1\"", "\"false\"", "4294967297", "null", "{}", "[]" })
				{
					const std::string document = std::string(value) == "missing" ? "{}"
						: "{\"UI\":{\"Bar\":{\"UseTaskbarHeightAsScaleBase\":" + std::string(value) + "}}}";
					if (!writeBytes(mainConfig, document)) return 1;
					scaleDefaults.UI.Bar.Zoom2 = 1.5;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
					if (!scaleDefaults.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" }) ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode ||
						scaleDefaults.UI.Bar.Zoom2.load() != 1.5) return 1;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
					if (!scaleDefaults.ReadAll() ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode) return 1;
				}
				struct ScaleModeCase final
				{
					const char* json;
					int expected;
				};
				for (const auto& test : { ScaleModeCase{ "false", 0 }, ScaleModeCase{ "true", 2 },
					ScaleModeCase{ "0", 0 }, ScaleModeCase{ "1", 1 }, ScaleModeCase{ "2", 2 } })
				{
					const std::string document = "{\"UI\":{\"Bar\":{\"UseTaskbarHeightAsScaleBase\":"
						+ std::string(test.json) + "}}}";
					if (!writeBytes(mainConfig, document) || !scaleDefaults.ReadAll() ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected) return 1;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = (test.expected + 1) % 3;
					if (!scaleDefaults.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" }) ||
						scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected) return 1;
					Inkeys::Config frozenScale;
					frozenScale = scaleDefaults;
					scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = (test.expected + 1) % 3;
					if (!frozenScale.Write()) return 1;
					Inkeys::Config restoredScale;
					if (!restoredScale.ReadAll() ||
						restoredScale.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected ||
						!restoredScale.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" }) ||
						restoredScale.UI.Bar.UseTaskbarHeightAsScaleBase.load() != test.expected) return 1;
					const auto scaleUpload = restoredScale.GetUploadInfo();
					restoredScale.UI.Bar.UseTaskbarHeightAsScaleBase = (test.expected + 1) % 3;
					if (restoredScale.GetUploadInfo() != scaleUpload) return 1;
				}
				scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
				scaleDefaults.ResetToDefaults();
				if (scaleDefaults.UI.Bar.UseTaskbarHeightAsScaleBase.load() != defaultMode) return 1;
			}
			stage = "fresh file";
			globalPath = (root / "fresh").wstring() + L"\\";
			Inkeys::Config freshConfig;
			const bool freshCreated = freshConfig.Write() &&
				std::filesystem::exists(root / "fresh" / "Inkeys" / "Config" / "main.json");
			if (!freshCreated)
			{
				std::fputs("[ConfigBoundary] FAIL: first-run file creation was blocked\n", stderr);
				return 1;
			}
			std::fputs("[ConfigBoundary] PASS: bounded reads, first-run creation, touch reconnect, Draw3 and device-based UI scale defaults\n", stderr);
			return 0;
		}
		catch (...)
		{
			std::fprintf(stderr,
				"[ConfigBoundary] FAIL: isolated test exception at %s\n", stage);
			return 1;
		}
	}

	int RunDdbDisabledPreservationTest() noexcept
	{
		try
		{
			const auto root = std::filesystem::current_path() /
				"TestResults" / "release-hardening" /
				("ddb-disabled-" + std::to_string(GetCurrentProcessId()));
			const auto directory = root / "DesktopDrawpadBlocker";
			std::filesystem::create_directories(directory);
			const auto sentinel = directory / "user-data.txt";
			std::ofstream file(sentinel, std::ios::binary | std::ios::trunc);
			file << "preserve";
			file.close();
			pluginPath = root.wstring() + L"\\";
			Inkeys::config.PlugIn.DesktopDrawpadBlocker.Enable = false;
			StartDesktopDrawpadBlocker();
			std::ifstream after(sentinel, std::ios::binary);
			const std::string content(std::istreambuf_iterator<char>{ after },
				std::istreambuf_iterator<char>{});
			if (content != "preserve")
			{
				std::fputs("[DdbDisabled] FAIL: unknown file was removed\n", stderr);
				return 1;
			}
			std::fputs("[DdbDisabled] PASS: unknown directory contents preserved\n", stderr);
			return 0;
		}
		catch (...)
		{
			std::fputs("[DdbDisabled] FAIL: isolated test exception\n", stderr);
			return 1;
		}
	}

	int RunPptComResourceVerificationTest() noexcept
	{
		try
		{
			const auto root = std::filesystem::current_path() /
				"TestResults" / "release-hardening" /
				("pptcom-resource-" + std::to_string(GetCurrentProcessId()));
			std::filesystem::create_directories(root);
			const auto file = root / "PptCOM.dll";
			if (!PublishEmbeddedResourceFileAtomically(file.wstring(),
				L"DLL", MAKEINTRESOURCE(222))) return 1;
			const HANDLE verified = OpenVerifiedEmbeddedResourceFile(
				file.wstring(), L"DLL", MAKEINTRESOURCE(222));
			if (verified == INVALID_HANDLE_VALUE) return 1;
			const HANDLE writer = CreateFileW(file.c_str(), GENERIC_WRITE,
				FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			const bool writeBlocked = writer == INVALID_HANDLE_VALUE;
			if (writer != INVALID_HANDLE_VALUE) CloseHandle(writer);
			ACTCTX actCtx = {};
			actCtx.cbSize = sizeof(actCtx);
			actCtx.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID | ACTCTX_FLAG_HMODULE_VALID;
			actCtx.lpResourceName = MAKEINTRESOURCE(221);
			actCtx.hModule = GetModuleHandleW(nullptr);
			const HANDLE activation = CreateActCtxW(&actCtx);
			ULONG_PTR cookie = 0;
			const bool active = activation != INVALID_HANDLE_VALUE &&
				ActivateActCtx(activation, &cookie) != FALSE;
			const HMODULE loaded = active ? LoadLibraryW(file.c_str()) : nullptr;
			if (loaded) FreeLibrary(loaded);
			if (active) DeactivateActCtx(0, cookie);
			if (activation != INVALID_HANDLE_VALUE) ReleaseActCtx(activation);
			CloseHandle(verified);
			const HANDLE publicationLock = CreateFileW(file.c_str(), GENERIC_READ,
				FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			const bool atomicFailurePreserved = publicationLock != INVALID_HANDLE_VALUE &&
				!PublishEmbeddedResourceFileAtomically(file.wstring(),
					L"DLL", MAKEINTRESOURCE(222));
			if (publicationLock != INVALID_HANDLE_VALUE) CloseHandle(publicationLock);
			const HANDLE stillVerified = OpenVerifiedEmbeddedResourceFile(
				file.wstring(), L"DLL", MAKEINTRESOURCE(222));
			if (stillVerified != INVALID_HANDLE_VALUE) CloseHandle(stillVerified);
			const std::wstring resourcePath = file.wstring();
			const DWORD originalAttributes = GetFileAttributesW(file.c_str());
			// 仅本测试新建的私有文件设只读；生产助手不修改 attributes。
			const bool correctReadonlySet = originalAttributes != INVALID_FILE_ATTRIBUTES &&
				SetFileAttributesW(file.c_str(), originalAttributes | FILE_ATTRIBUTE_READONLY) != FALSE;
			const HANDLE correctReadonly = correctReadonlySet
				? EnsureVerifiedEmbeddedResourceFile(resourcePath, L"DLL", MAKEINTRESOURCE(222))
				: INVALID_HANDLE_VALUE;
			BY_HANDLE_FILE_INFORMATION readonlyInfo = {};
			const bool correctReadonlyVerified = correctReadonly != INVALID_HANDLE_VALUE &&
				GetFileInformationByHandle(correctReadonly, &readonlyInfo) != FALSE &&
				(readonlyInfo.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;
			if (correctReadonly != INVALID_HANDLE_VALUE) CloseHandle(correctReadonly);
			const bool correctReadonlyRestored = correctReadonlySet &&
				SetFileAttributesW(file.c_str(), originalAttributes) != FALSE;
			std::ofstream corrupted(file, std::ios::binary | std::ios::trunc);
			corrupted << "untrusted";
			corrupted.close();
			const HANDLE rejected = OpenVerifiedEmbeddedResourceFile(
				file.wstring(), L"DLL", MAKEINTRESOURCE(222));
			if (rejected != INVALID_HANDLE_VALUE) CloseHandle(rejected);
			const bool wrongReadonlySet = originalAttributes != INVALID_FILE_ATTRIBUTES &&
				SetFileAttributesW(file.c_str(), originalAttributes | FILE_ATTRIBUTE_READONLY) != FALSE;
			const HANDLE wrongReadonly = wrongReadonlySet
				? EnsureVerifiedEmbeddedResourceFile(resourcePath, L"DLL", MAKEINTRESOURCE(222))
				: INVALID_HANDLE_VALUE;
			if (wrongReadonly != INVALID_HANDLE_VALUE) CloseHandle(wrongReadonly);
			const HANDLE preservedFile = CreateFileW(file.c_str(), GENERIC_READ,
				FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			std::array<char, 9> preservedBytes = {};
			DWORD preservedCount = 0;
			LARGE_INTEGER preservedSize = {};
			const bool wrongReadonlyPreserved = wrongReadonlySet && wrongReadonly == INVALID_HANDLE_VALUE &&
				preservedFile != INVALID_HANDLE_VALUE && GetFileSizeEx(preservedFile, &preservedSize) != FALSE &&
				preservedSize.QuadPart == static_cast<LONGLONG>(preservedBytes.size()) &&
				ReadFile(preservedFile, preservedBytes.data(), static_cast<DWORD>(preservedBytes.size()), &preservedCount, nullptr) != FALSE &&
				preservedCount == preservedBytes.size() && std::memcmp(preservedBytes.data(), "untrusted", preservedBytes.size()) == 0;
			if (preservedFile != INVALID_HANDLE_VALUE) CloseHandle(preservedFile);
			const bool wrongReadonlyRestored = wrongReadonlySet &&
				SetFileAttributesW(file.c_str(), originalAttributes) != FALSE;
			if (!writeBlocked || !loaded || !atomicFailurePreserved ||
				stillVerified == INVALID_HANDLE_VALUE ||
				rejected != INVALID_HANDLE_VALUE)
			{
				std::fputs("[PptComResource] FAIL: load, corruption or concurrent writer contract\n", stderr);
				return 1;
			}
			if (!correctReadonlyVerified || !correctReadonlyRestored || !wrongReadonlyPreserved || !wrongReadonlyRestored)
			{
				std::fprintf(stderr, "[PptComResource] FAIL: readonly correct=%d restored=%d wrong_preserved=%d restored=%d\n",
					correctReadonlyVerified, correctReadonlyRestored, wrongReadonlyPreserved, wrongReadonlyRestored);
				return 1;
			}
			std::fputs("[PptComResource] PASS: embedded bytes verified under read lock; correct readonly reuse and wrong readonly preservation\n", stderr);
			return 0;
		}
		catch (...)
		{
			std::fputs("[PptComResource] FAIL: isolated test exception\n", stderr);
			return 1;
		}
	}

	bool PrepareDraw3WindowTopmost(Inkeys::Window::Service& service, HWND drawpad,
		Inkeys::Window::RootRaiseTrigger trigger)
	{
		using Role = Inkeys::Window::WindowRole;
		constexpr std::array<Role, 3> roles{
			Role::MagnifierHost, Role::DrawpadPresentation, Role::Drawpad };
		constexpr std::array<const char*, 3> names{ "Mag", "Presentation", "Drawpad" };
		std::array<HWND, roles.size()> windows{}, owners{};
		std::array<LONG_PTR, roles.size()> styles{};
		std::array<DWORD, roles.size()> styleErrors{};
		std::array<bool, roles.size()> valid{};
		std::array<std::uint64_t, roles.size()> generations{};
		for (size_t i = 0; i != roles.size(); ++i)
		{
			windows[i] = service.Handle(roles[i]);
			generations[i] = service.WindowGeneration(roles[i]);
		}
		const HWND root = service.OverlayRoot();
		const bool desktopTopmost = service.OverlayTopmost() && !service.WhiteboardWindowMode();
		const char* phase = trigger == Inkeys::Window::RootRaiseTrigger::StartupRebuild ? "rebuilt-ulw" : "initial";
		const char* failedRole = "Drawpad";

		// 根置顶仍先于 RTS 注册，失败由窗口线程记录，启动只核验窗口身份。
		constexpr DWORD startupRefreshMilliseconds = 5000;
		using namespace Inkeys::Window::Detail;
		const auto identity = PrepareDraw3WindowIdentity(
			drawpad && drawpad == windows[2] && IsWindow(drawpad),
			[&] { return service.RequestTopmostRefresh(trigger, startupRefreshMilliseconds); },
			[&]
			{
				for (size_t i = 0; i != roles.size(); ++i)
				{
					if (windows[i] != service.Handle(roles[i])
						|| generations[i] != service.WindowGeneration(roles[i]))
					{
						failedRole = names[i];
						return false;
					}
				}
				return true;
			});
		const char* failure = identity == Draw3WindowIdentity::DrawpadMismatch ? "drawpad-mismatch"
			: identity == Draw3WindowIdentity::WindowGeneration ? "window-generation" : nullptr;
		if (!failure) failedRole = "Root";
		for (size_t i = 0; i != roles.size(); ++i)
		{
			if (i == 0 && !windows[i]) continue; // Mag 为可选窗口，缺失时由辅助呈现窗作为根。
			valid[i] = IsWindow(windows[i]) != FALSE;
			if (valid[i])
			{
				owners[i] = GetWindow(windows[i], GW_OWNER);
				SetLastError(ERROR_SUCCESS);
				styles[i] = GetWindowLongPtrW(windows[i], GWL_EXSTYLE);
				styleErrors[i] = styles[i] == 0 ? GetLastError() : ERROR_SUCCESS;
			}
		}

		// HWND 身份失败后先建立独立退场监督。
		if (failure) SetOffSignal(1);
		char message[2048]{};
		std::snprintf(message, sizeof(message),
			"[Draw3Topmost] phase=%s result=%s cause=%s role=%s root=%p desktop=%d "
			"Mag={hwnd=%p owner=%p valid=%d exstyle=0x%llX error=%lu} "
			"Presentation={hwnd=%p owner=%p valid=%d exstyle=0x%llX error=%lu} "
			"Drawpad={hwnd=%p owner=%p valid=%d exstyle=0x%llX error=%lu}",
			phase, failure ? "failed" : "ready", failure ? failure : "none", failedRole,
			static_cast<void*>(root), desktopTopmost,
			static_cast<void*>(windows[0]), static_cast<void*>(owners[0]), valid[0],
			static_cast<unsigned long long>(styles[0]), styleErrors[0],
			static_cast<void*>(windows[1]), static_cast<void*>(owners[1]), valid[1],
			static_cast<unsigned long long>(styles[1]), styleErrors[1],
			static_cast<void*>(windows[2]), static_cast<void*>(owners[2]), valid[2],
			static_cast<unsigned long long>(styles[2]), styleErrors[2]);
		// 日志服务未启动（私有测试 child）时保留原 stderr 回退。
		if (Inkeys::Log::Started())
		{
			if (failure) Inkeys::Log::Error(Inkeys::Log::Module::Window, "{}", message);
			else Inkeys::Log::Info(Inkeys::Log::Module::Window, "{}", message);
		}
		else std::fprintf(stderr, "%s\n", message);
		return failure == nullptr;
	}

	template <typename StartWindows>
	bool StartDraw3ProductWithFallback(Inkeys::Window::Service& windowService,
		std::vector<Inkeys::Window::WindowSpec>& windowSpecs, HWND& drawpad_window,
		Inkeys::Drawing::Draw3::HostStyleCallbacks draw3StyleCallbacks,
		Inkeys::Drawing::Draw3::HostStartOptions& draw3StartOptions,
		Inkeys::Drawing::Draw3::HostRuntimeCallbacks draw3RuntimeCallbacks,
		bool retryWithLegacyWindows, StartWindows&& StartWindowService,
		Inkeys::Shutdown::CleanupRealPacket* observation = nullptr)
	{
		if (!PrepareDraw3WindowTopmost(windowService, drawpad_window, Inkeys::Window::RootRaiseTrigger::Startup)) return false;
		Inkeys::Shutdown::FailedCleanupDeadline firstHostCleanup(
			observation ? &Inkeys::Shutdown::PublishAuthorizedCleanupFatal
			: &Inkeys::Shutdown::PublishFatalFailedCleanupNoWait);
		firstHostCleanup.PrepareOrFatal();
		const auto firstHostFailure = firstHostCleanup.Signal();
		// 兼容路径可能重建窗口链，每次启动都从窗口服务取同一代的目标。
		const auto desktopTarget = [&]
		{
			using namespace Inkeys::Drawing::Draw3;
			using Role = Inkeys::Window::WindowRole;
			return EnvironmentTarget{ Bridge::Workspace::Desktop, drawpad_window,
				windowService.Handle(Role::DrawpadPresentation), TargetPresentationKind::TransparentOverlay,
				windowService.WindowGeneration(Role::Drawpad) };
		};
		draw3StartOptions.failedCleanup = firstHostFailure;
		bool draw3Started = Inkeys::Drawing::Draw3::StartProduct(
			desktopTarget(), draw3StyleCallbacks, draw3StartOptions, draw3RuntimeCallbacks);
		if (!draw3Started && retryWithLegacyWindows)
		{
			// 同一失败episode覆盖Host内部清理、失败日志和旧Window owner join。
			const ULONGLONG firstGrace = firstHostFailure.BeginKnownFailure();
			if (observation)
			{
				observation->trace.firstStartFalseTick = GetTickCount64();
				observation->trace.graceDeadline = firstGrace;
			}
			// NOREDIRECTIONBITMAP 在绑定 DComp 后不可清除；显示前顺序重建唯一 HWND 链再走 legacy fallback。
			if (!observation) Inkeys::Log::Warn(Inkeys::Log::Module::Draw3, "Draw3 Host 启动失败，重建隐藏窗口链并以 ULW 重试");
			// 重建窗口会开始新的 Host 代次，先保留首次尝试的实际错误供软件调试页显示。
			draw3StartOptions.previousAttempt = Inkeys::Drawing::Draw3::ProductHost().CanvasFallbackReport();
			const HWND oldDrawpad = observation ? drawpad_window : nullptr;
			const HWND oldPresentation = observation ? windowService.Handle(
				Inkeys::Window::WindowRole::DrawpadPresentation) : nullptr;
			Inkeys::Drawing::Draw3::StopProduct();
			windowService.StopAndJoin();
			firstHostCleanup.CompleteOrFatal(); // 旧scope必须真取消/join，下一普通初始化不继承其时钟。
			if (observation)
			{
				observation->trace.oldJoinTick = GetTickCount64();
				InterlockedExchange(&observation->trace.oldSignalCancelled, firstHostFailure.BeginKnownFailure() == 0 ? 1 : 0);
				InterlockedExchange(&observation->trace.oldChainDestroyed,
					!Inkeys::Drawing::Draw3::ProductRunning() && !IsWindow(oldDrawpad) && !IsWindow(oldPresentation) ? 1 : 0);
			}
			for (auto& spec : windowSpecs)
			{
				if (spec.role != Inkeys::Window::WindowRole::Drawpad) continue;
				spec.exStyle &= ~(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED);
				break;
			}
			if (InterlockedCompareExchange(&offSignalInterop, 0, 0) == 0 && StartWindowService())
			{
				if (!PrepareDraw3WindowTopmost(windowService, drawpad_window, Inkeys::Window::RootRaiseTrigger::StartupRebuild)) return false;
				Inkeys::Shutdown::FailedCleanupDeadline ulwHostCleanup(
					observation ? &Inkeys::Shutdown::PublishAuthorizedCleanupFatal
					: &Inkeys::Shutdown::PublishFatalFailedCleanupNoWait);
				ulwHostCleanup.PrepareOrFatal();
				draw3StartOptions.failedCleanup = ulwHostCleanup.Signal();
				draw3StartOptions.allowDirectComposition = false;
				// 保留原偏好用于诊断，重建的窗口链只尝试 ULW。
				draw3StartOptions.requiredPresentationMode = Inkeys::Drawing::Draw3::HostPresentationMode::UlwDirtyRect;
				draw3Started = Inkeys::Drawing::Draw3::StartProduct(
					desktopTarget(), draw3StyleCallbacks, draw3StartOptions, draw3RuntimeCallbacks);
				if (!draw3Started) (void)draw3StartOptions.failedCleanup.BeginKnownFailure();
				ulwHostCleanup.CompleteOrFatal();
			}
		}
		else
		{
			if (!draw3Started) (void)firstHostFailure.BeginKnownFailure();
			firstHostCleanup.CompleteOrFatal();
		}
		return draw3Started;
	}
}

namespace Inkeys::Shutdown
{
	int RunMainFailedCleanupUlwCounterexample(const VerifiedCleanupRealLaunch& launch) noexcept
	{
		if (!IsAuthorizedCleanupRealLaunch(launch) || launch.scenario != CleanupRealCase::MainUlw) return 84;
		using namespace Inkeys::Drawing::Draw3;
		using Role = Inkeys::Window::WindowRole;
		struct State
		{
			Inkeys::Window::Service* service = nullptr;
			CleanupRealPacket* packet = nullptr;
			std::atomic<unsigned> generation{ 0 }, styleRejected{ 0 }, graphicsReady{ 0 };
			std::array<std::atomic<unsigned>, 3> created{}, destroyed{};
			std::array<std::atomic<HWND>, 3> windows{};
		};
		std::shared_ptr<State> state;
		std::array<HANDLE, 3> oldOwners{};
		auto& packet = *launch.packet;
		auto& service = Inkeys::Window::GetService();
		const auto fail = [&](DWORD error) noexcept
			{
				InterlockedExchange(&packet.header.error, error);
				InterlockedExchange(&packet.header.result, 2);
				PublishCleanupRealStage(packet, CleanupRealStage::PrerequisiteFailed);
				SetOffSignal(1); // 错误清理也先走正式15秒保护，不返回释放仍活owner的context。
				StopProduct();
				service.StopAndJoin();
				for (HANDLE owner : oldOwners) if (owner) CloseHandle(owner);
				oldOwners.fill(nullptr);
				return static_cast<int>(error);
			};
		try
		{
			if (!ShouldPreconfigureNoRedirectionBitmap()) return fail(91);
			state = std::make_shared<State>();
			state->service = &service;
			state->packet = &packet;
			std::vector<Inkeys::Window::WindowSpec> specs;
			constexpr std::array<Role, 3> roles{ Role::MagnifierHost, Role::DrawpadPresentation, Role::Drawpad };
			for (unsigned i = 0; i != roles.size(); ++i)
			{
				Inkeys::Window::WindowSpec spec;
				spec.role = roles[i];
				spec.className = L"Inkeys.Cleanup.Main." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(i);
				spec.title = L"Inkeys owned Main ULW counterexample";
				spec.x = spec.y = -32000;
				spec.width = 320; spec.height = 240;
				spec.style = WS_POPUP | WS_CLIPCHILDREN;
				spec.exStyle = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
				if (roles[i] == Role::Drawpad) spec.exStyle |= WS_EX_NOREDIRECTIONBITMAP;
				else spec.exStyle |= WS_EX_LAYERED | WS_EX_TRANSPARENT;
				spec.windowProc = roles[i] == Role::Drawpad ? DrawpadMsgCallback : DefWindowProcW;
				spec.bindMessages = false;
				spec.visible = false;
				spec.created = [state, i](HWND window)
					{
						state->windows[i].store(window, std::memory_order_release);
						state->created[i].fetch_add(1, std::memory_order_acq_rel);
						if (state->generation.load(std::memory_order_acquire) == 1)
							state->packet->trace.ownerThreadIds[i] = GetCurrentThreadId();
					};
				spec.destroyed = [state, i]
					{
						state->destroyed[i].fetch_add(1, std::memory_order_acq_rel);
						state->windows[i].store(nullptr, std::memory_order_release);
					};
				specs.push_back(std::move(spec));
			}
			HWND drawpad = nullptr;
			const auto startWindows = [&]
				{
					const unsigned generation = state->generation.fetch_add(1, std::memory_order_acq_rel) + 1;
					FailedCleanupDeadline scope(&PublishAuthorizedCleanupFatal);
					scope.PrepareOrFatal();
					const bool started = service.Start(specs, scope.Signal());
					scope.CompleteOrFatal();
					if (!started) return false;
					drawpad = service.Handle(Role::Drawpad);
					const HWND presentation = service.Handle(Role::DrawpadPresentation);
					for (unsigned i = 0; i != roles.size(); ++i)
					{
						const HWND window = service.Handle(roles[i]);
						DWORD pid = 0;
						const DWORD tid = GetWindowThreadProcessId(window, &pid);
						if (!window || !tid || pid != GetCurrentProcessId() || IsWindowVisible(window)) return false;
						if (generation == 1)
						{
							oldOwners[i] = OpenThread(SYNCHRONIZE, FALSE, tid);
							if (!oldOwners[i]) return false;
						}
					}
					if (generation == 1)
					{
						packet.trace.oldGeneration = generation;
						packet.trace.oldDrawpad = reinterpret_cast<ULONG_PTR>(drawpad);
						packet.trace.oldPresentation = reinterpret_cast<ULONG_PTR>(presentation);
					}
					else
					{
						for (unsigned i = 0; i != roles.size(); ++i)
							if (WaitForSingleObject(oldOwners[i], 0) != WAIT_OBJECT_0
								|| state->created[i].load(std::memory_order_acquire) != 2
								|| state->destroyed[i].load(std::memory_order_acquire) != 1) return false;
						packet.trace.newGeneration = generation;
						packet.trace.newDrawpad = reinterpret_cast<ULONG_PTR>(drawpad);
						packet.trace.newPresentation = reinterpret_cast<ULONG_PTR>(presentation);
					}
					PublishCleanupRealStage(packet, CleanupRealStage::WindowReady);
					return drawpad && presentation;
				};
			if (!startWindows()) return fail(90);
			const HostStyleCallbacks styles{ state.get(), [](void* context, HWND primary, DWORD set, DWORD clear) -> bool
			{
				auto* state = static_cast<State*>(context);
				if (state->generation.load(std::memory_order_acquire) == 1)
				{
					state->styleRejected.fetch_add(1, std::memory_order_acq_rel);
					if (InterlockedCompareExchange(&state->packet->trace.faultReached, 2, 0) == 0)
					{
						state->packet->trace.failureTick = GetTickCount64();
						state->packet->trace.gateTick = state->packet->trace.failureTick;
						InterlockedExchange(&state->packet->trace.faultReached, 1);
						PublishCleanupRealStage(*state->packet, CleanupRealStage::FaultReached);
					}
					return false; // 首Host所有真实mode都拒绝，不能在其内部ULW成功绕过Main重建。
				}
				return primary == state->service->Handle(Role::Drawpad) &&
					state->service->SetExtendedStyleFlags(Role::Drawpad, set, clear);
			} };
			HostStartOptions options;
			options.allowDirectComposition = true;
			options.enableHiddenTestContactInjection = true;
			options.startupContext = state.get();
			options.startupMilestone = [](void* context, HostStartupStage stage) noexcept
				{
					if (stage == HostStartupStage::GraphicsReady)
						static_cast<State*>(context)->graphicsReady.fetch_add(1, std::memory_order_acq_rel);
				};
			if (!StartDraw3ProductWithFallback(service, specs, drawpad, styles, options, {}, true, startWindows, &packet)) return fail(90);
			InterlockedExchange(&packet.trace.startReturned, 1);
			if (!state->styleRejected.load(std::memory_order_acquire) || state->graphicsReady.load(std::memory_order_acquire) < 2
				|| !packet.trace.firstStartFalseTick || !packet.trace.oldSignalCancelled || !packet.trace.oldChainDestroyed
				|| packet.trace.newGeneration != 2 || InterlockedCompareExchange(GetOffSignalInteropPointer(), 0, 0)) return fail(90);
			const auto wait = [](auto&& predicate, ULONGLONG milliseconds)
				{
					const ULONGLONG start = GetTickCount64();
					do { if (predicate()) return true; Sleep(10); } while (GetTickCount64() - start < milliseconds);
					return predicate();
				};
			Bridge::ProductState product;
			product.tool = Bridge::Tool::Pen;
			product.widthDip = 6.0f; product.colorRgba = 0xFF3050A0u;
			product.selectionMode = false;
			product.workspace = Bridge::Workspace::Desktop;
			PublishProductState(product);
			const auto ready = []
				{
					const auto value = ProductRuntimeSnapshot();
					return value.running && value.firstFrameReady && value.lastPresentSucceeded && !value.selectionMode
						&& value.presentationMode == HostPresentationMode::UlwDirtyRect
						&& value.requestedOutputTarget == HostOutputTarget::PrimaryDrawpad
						&& value.readyOutputTarget == value.requestedOutputTarget && value.readyOutputRevision == value.requestedOutputRevision
						&& value.presentedContentRevision == value.contentRevision;
				};
			if (!wait(ready, 5000) || (static_cast<DWORD>(GetWindowLongPtrW(drawpad, GWL_EXSTYLE))
				& (WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT))) return fail(90);
			packet.trace.firstSuccessTick = GetTickCount64();
			packet.trace.baselineSuccessPresents = ProductRuntimeSnapshot().successfulPresentCount;
			// 超过旧绝对grace之后仍活；不是从新Host启动重新算另一份15秒。
			while (GetTickCount64() < packet.trace.graceDeadline + 1000u) Sleep(20);
			if (InterlockedCompareExchange(GetOffSignalInteropPointer(), 0, 0) || !ready()) return fail(90);
			const auto before = ProductRuntimeSnapshot();
			const auto post = [&](HiddenTestContactPhase phase, int x, int y)
				{
					DWORD pid = 0;
					return GetWindowThreadProcessId(drawpad, &pid) && pid == GetCurrentProcessId() && !IsWindowVisible(drawpad)
						&& PostMessageW(drawpad, kDraw3HiddenTestContactMessage,
							static_cast<WPARAM>(phase) | kHiddenTestIntegratedPenFlag, MAKELPARAM(x, y));
				};
			if (!post(HiddenTestContactPhase::Down, 20, 40) || !wait([&]
				{ const auto value = ProductRuntimeSnapshot(); return value.inputDownPublished == before.inputDownPublished + 1
				&& value.pen.active && value.pen.inputSequence > before.pen.inputSequence; }, 2000)) return fail(90);
			const auto stroke = ProductRuntimeSnapshot().pen.strokeId;
			for (int i = 1; i <= 16; ++i)
			{
				const auto previous = ProductRuntimeSnapshot();
				if (!post(HiddenTestContactPhase::Move, 20 + i * 4, 40 + (i % 5) * 3) || !wait([&]
					{ const auto value = ProductRuntimeSnapshot(); return value.inputMovePublished == previous.inputMovePublished + 1
					&& value.pen.strokeId == stroke && value.pen.inputSequence > previous.pen.inputSequence; }, 2000)) return fail(90);
			}
			if (!post(HiddenTestContactPhase::Up, 84, 43) || !wait([&]
				{ const auto value = ProductRuntimeSnapshot(); return value.inputTerminalPublished == before.inputTerminalPublished + 1
				&& value.inputRecycled >= before.inputRecycled + 1 && value.currentPageHasContent
				&& value.completedStrokeKind == Bridge::CompletedStrokeKind::Drawing
				&& value.successfulPresentCount > before.successfulPresentCount && ready(); }, 5000)) return fail(90);
			packet.trace.postGraceStrokeTick = GetTickCount64();
			packet.trace.afterGraceSuccessPresents = ProductRuntimeSnapshot().successfulPresentCount;
			if (!RunAuthorizedCleanupClose(launch)) return fail(90);
			packet.trace.stopEnterTick = GetTickCount64();
			StopProduct();
			service.StopAndJoin();
			packet.trace.stopReturnTick = GetTickCount64();
			InterlockedExchange(&packet.trace.stopReturned, 1);
			for (unsigned i = 0; i != roles.size(); ++i)
				if (state->destroyed[i].load(std::memory_order_acquire) != 2) return fail(90);
			for (HANDLE owner : oldOwners) if (owner) CloseHandle(owner);
			oldOwners.fill(nullptr);
			InterlockedExchange(&packet.header.result, 1);
			PublishCleanupRealStage(packet, CleanupRealStage::Finished);
			return 0;
		}
		catch (...) { return fail(90); }
	}
}

namespace Inkeys::UI::Bar
{
	bool EnsureAuthorizedUi3FixtureDpiAwareness(const Ui3FixtureAuthorization& authorization) noexcept
	{
		// 复用正式可信系统 DLL / Win7 回退，不给普通调用制造可修改的测试 DPI 策略。
		return IsAuthorizedUi3Fixture(authorization) && EnsureProcessDpiAwareness();
	}
}

// 程序入口点
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, LPWSTR lpCmdLine, int /*nCmdShow*/)
{
	// 扫描整个argv：错位或附带参数的专测也必须早退，harness关闭同样适用。
	{
		int count = 0; LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
		if (!arguments) return 2;
		int selected = 0; bool malformed = false;
		const wchar_t* flags[] = {L"--scroll-follow-protocol-test", L"--scroll-follow-hidden-test", L"--bar-view-adjust-config-test", L"--scroll-follow-persistence-test", L"--freeze-capture-live-test", L"--scroll-follow-live-test", L"--scroll-follow-live-ink-test", L"--scroll-follow-live-long-test", L"--scroll-follow-live-external-test", L"--scroll-follow-debug-exclusion-test", L"--scroll-follow-debug-product-test"};
		// 已撤销的内部probe只拒绝，防止旧命令误入普通GUI启动。
		for (int index=1;index<count;++index)
			if(wcslen(arguments[index])>=wcslen(L"--freeze-capture-live-probe") && CompareStringOrdinal(arguments[index],
				static_cast<int>(wcslen(L"--freeze-capture-live-probe")),L"--freeze-capture-live-probe",-1,TRUE)==CSTR_EQUAL)
			{LocalFree(arguments);return 2;}
		for (int index = 1; index < count; ++index)
			for (int test = 0; test < static_cast<int>(std::size(flags)); ++test)
				if (wcslen(arguments[index]) >= wcslen(flags[test]) && CompareStringOrdinal(arguments[index], static_cast<int>(wcslen(flags[test])), flags[test], -1, TRUE) == CSTR_EQUAL)
				{
					selected = test + 1;
					malformed |= CompareStringOrdinal(arguments[index], -1, flags[test], -1, TRUE) != CSTR_EQUAL;
				}
		LocalFree(arguments);
		if (selected)
		{
			if (count != 2 || malformed) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			Inkeys::Drawing::Draw3::DiagnosticOutput::Session diagnostics;
			// 专测协议依赖标准流。
			(void)diagnostics.Start(Inkeys::Drawing::Draw3::DiagnosticOutput::Mode::StdStream);
			int result = 2;
			if (selected == 1) result = Inkeys::Drawing::Draw3::RunScrollFollowProtocolTests() + Inkeys::Business::ScrollFollow::RunScrollFollowControlTests();
			if (selected == 2 && EnsureProcessDpiAwareness()) result = Inkeys::Drawing::Draw3::RunScrollFollowInvisibleHostTest();
			if (selected == 3) result = Inkeys::Tests::RunBarViewAdjustConfigTests();
			if (selected == 4 && EnsureProcessDpiAwareness()) result = Inkeys::Drawing::Draw3::RunScrollFollowPersistenceTest();
			if (selected == 5 && EnsureProcessDpiAwareness()) result = RunFreezeCaptureLiveTest();
			if (selected == 6 && EnsureProcessDpiAwareness()) result = RunScrollFollowProductLiveTest();
			if (selected == 7 && EnsureProcessDpiAwareness()) result = RunScrollFollowProductLiveInkTest();
			if (selected == 8 && EnsureProcessDpiAwareness()) result = RunScrollFollowProductLiveLongTest();
			if (selected == 9 && EnsureProcessDpiAwareness()) result = RunScrollFollowProductLiveExternalTest();
			if (selected == 10 && EnsureProcessDpiAwareness()) result = RunScrollFollowDebugExclusionTest();
			if (selected == 11 && EnsureProcessDpiAwareness()) result = RunScrollFollowDebugProductTest();
			(void)diagnostics.Stop(); return result;
#else
			return 2;
#endif
		}
	}
	// 内部监督进程和隔离测试必须在配置、单实例与任何 HWND 初始化前退出。
	int ui3FixtureExitCode = 0;
	if (Inkeys::UI::Bar::TryRunUi3PresentationFixtureEarly(GetCommandLineW(), ui3FixtureExitCode)) return ui3FixtureExitCode;
	int supervisorExitCode = 0;
	if (Inkeys::Shutdown::TryRunShutdownSupervisorEarly(
		GetCommandLineW(), supervisorExitCode)) return supervisorExitCode;
	// 自检沿用启动方的重定向；必要时补齐 CRT stderr 句柄，不创建交互控制台。
	const auto runDraw3SelfTest = [](auto&& test)
	{
		const HANDLE errorHandle = GetStdHandle(STD_ERROR_HANDLE);
		if (!errorHandle || errorHandle == INVALID_HANDLE_VALUE)
		{
			const int descriptor = _fileno(stderr);
			const intptr_t redirected = descriptor >= 0 ? _get_osfhandle(descriptor) : -1;
			if (redirected != -1 && redirected != -2)
				(void)SetStdHandle(STD_ERROR_HANDLE, reinterpret_cast<HANDLE>(redirected));
		}
		// 自检协议依赖标准流：显式选择 StdStream 模式，产品诊断行在自检期间仍写 stdout/stderr。
		Inkeys::Drawing::Draw3::DiagnosticOutput::Session diagnostics;
		(void)diagnostics.Start(Inkeys::Drawing::Draw3::DiagnosticOutput::Mode::StdStream);
		const int result = test();
		(void)diagnostics.Stop();
		return result;
	};
	constexpr wchar_t kHostMetricsSmokeArg[] = L"--draw3-host-metrics-smoke";
	{
		int count = 0; LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
		if (!arguments) return 2;
		// 定格读回自检先于配置、单实例与普通业务；关闭 harness 或参数错误立即退出。
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--freeze-mag-printwindow-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			if (!EnsureProcessDpiAwareness()) return 2;
			return RunFreezeMagnifierPrintWindowTest();
#else
			return 2;
#endif
		}
		// 资源生命周期入口先验参并早退，关闭 harness 也不得进入普通产品启动。
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--setting-texture-recovery-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return Inkeys::UI::Setting::RunTextureRecoveryProductionTest();
#else
			return 2;
#endif
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-laser-resources-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunLaserResourceLifecycleValidation(); });
#else
			return 2;
#endif
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-layers-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPresentationLayersTest(); });
#else
			return 2;
#endif
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-environment-retarget-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunEnvironmentRetargetTest(); });
#else
			return 2;
#endif
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-auxiliary-resource-lifecycle-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunAuxiliaryPresentationResourceLifecycleTest(); });
#else
			return 2;
#endif
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--ui3-idle-capacity-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return Inkeys::UI::Bar::RunIdleBackingResourceLifecycleTest();
#else
			return 2;
#endif
		}
		// 诊断输出自检严格早退，harness 关闭时也不能落入普通 GUI。
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-diagnostic-output-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return Inkeys::Drawing::Draw3::DiagnosticOutput::RunProductionTest([]() noexcept
			{
				using namespace Inkeys::Drawing::Draw3;
				SetCanvasPanDiagnosticsEnabled(true);
				SetLastError(ERROR_INVALID_DATA);
				LogCanvasPan("helper=canvas-pan-production value=%d", 42);
				LogCanvasPan("helper=canvas-pan-last-error preserved=%u", GetLastError() == ERROR_INVALID_DATA ? 1u : 0u);
				SetCanvasPanDiagnosticsEnabled(false);
				LogCanvasPan("helper=canvas-pan-disabled");
				SetCursorDiagnosticsEnabled(true);
				RecordCursorDiagnostic("helper=production message=中文 value=%d", 42);
				FlushCursorDiagnostics();
				LogFrameTiming(1, 2, 3, 4, 1.25, 16.0, false);
				LogHResult("[diagnostic-helper]", E_FAIL);
				LogWin32Error("[diagnostic-helper]", ERROR_INVALID_HANDLE);
				SetEnvironmentVariableW(L"INKEYS_PPT_TIMING", L"1");
				TracePptTiming("diagnostic-helper", 1, 2);
				SetCursorDiagnosticsEnabled(false);
			});
#else
			return 2;
#endif
		}
		// 完成回执自检严格早退，坏参数和关闭harness都不得进入普通窗口。
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-ppt-completion-delivery-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPresentationCompletionDeliveryTest(); });
#else
			return 2;
#endif
		}
		// 生产策略和上传回归仅使用离屏资源；严格验参后在任何产品 HWND 初始化前返回。
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-device-policy-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunGraphicsDeviceSelectionTest(); });
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-renderer-upload-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunRendererUploadValidation(); });
		}
		// 画布调试板合成顺序/关闭字节一致/标记原语像素读回；仅离屏 WARP，无 HWND。
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-canvas-debug-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunCanvasDebugOverlayValidation(); });
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-whiteboard-window-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) { std::fputs("[WhiteboardWindow] FAIL argument count\n", stderr); return 2; }
			return runDraw3SelfTest([] {
				// 白板控件复用 UI3 字体，自检在产品启动之前进入，需显式建立同一组共享资产。
				if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) { std::fputs("[WhiteboardWindow] FAIL initialize COM\n", stderr); return 1; }
				struct ComScope { ~ComScope() { CoUninitialize(); } } com;
				if (FAILED(Inkeys::UI::RenderPipeline::Initialize())) { std::fputs("[WhiteboardWindow] FAIL initialize RenderPipeline\n", stderr); return 1; }
				struct PipelineScope { ~PipelineScope() { Inkeys::UI::RenderPipeline::Shutdown(); } } pipeline;
				IdtFontFileLoader::IsLoaderInitialized();
				IdtFontCollectionLoader::IsLoaderInitialized();
				const std::array<UINT, 4> fonts{IDR_TTF1, IDR_TTF7, IDR_TTF3, IDR_TTF8};
				if (FAILED(Inkeys::UI::RenderPipeline::InitializeFontCollection(IdtFontFileLoader::GetLoader(),
					IdtFontCollectionLoader::GetLoader(), fonts))) { std::fputs("[WhiteboardWindow] FAIL initialize font collection\n", stderr); return 1; }
				// 自检同样早于产品的语言包加载；不加载时控件上的翻译文字全部为空。
				if (!I18n::load(1, L"JSON", L"zh-CN")) { std::fputs("[WhiteboardWindow] FAIL load zh-CN\n", stderr); return 1; }
				const auto& ui = Inkeys::config.Experimental.Inkeys3.UI3;
				Inkeys::UI::Bar::SetThemeMode(Inkeys::NormalizeThemeMode(ui.ThemeMode));
				Inkeys::UI::Bar::SetSizeMode(static_cast<int>(NormalizeBarSizeMode(ui.SizeMode)));
				Inkeys::UI::Bar::SetResidentOpacity(Inkeys::NormalizeResidentBackgroundOpacity(ui.BackgroundOpacity),
					Inkeys::NormalizeResidentContentOpacity(ui.ContentOpacity));
				Inkeys::UI::Bar::InitializeBarStyle(DesktopBarInstance());
				return Inkeys::Drawing::Draw3::RunWhiteboardWindowTest();
			});
		}
		// 白板背景纹理 under pass：alpha 不累积、相位/门控/不进 L2；仅离屏 WARP，无 HWND。
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-whiteboard-pattern-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunWhiteboardPatternValidation(); });
		}
		// PowerShell 启动可能追加空格；按 argv 识别 GPU 自检，坏参数仍先于产品窗口退出。
		if (count > 1 && wcscmp(arguments[1], L"--draw3-shape-renderer-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return Inkeys::Drawing::Draw3::RunShapeRendererTests();
		}
		if (count > 1 && wcscmp(arguments[1], L"--draw3-shape-core-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return RunShapeCoreTests() + Inkeys::Drawing::Draw3::RunShapeDocumentProductionTest();
		}
		// 合成节点构建提速的逐字节 A/B；仅离屏 WARP，无 HWND。
		if (count > 1 && wcscmp(arguments[1], L"--draw3-history-raster-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunHistoryRasterEquivalenceTest(); });
		}
		// 低分辨率概览近似与失效规则；仅离屏 WARP，无 HWND。
		if (count > 1 && wcscmp(arguments[1], L"--draw3-page-overview-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPageOverviewValidationTest(); });
		}
		// 瓦片就绪表与写前补齐的组合像素验证；仅离屏 WARP，无 HWND。
		if (count > 1 && wcscmp(arguments[1], L"--draw3-tile-readiness-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunTileReadinessCombinationTest(); });
		}
		// 双纹理搬移、部分瓦片补画与全量恢复逐像素对比。
		if (count > 1 && wcscmp(arguments[1], L"--draw3-pan-shift-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPanShiftTest(); });
		}
		// 离屏和隐藏交换链共用一组平移帧，分别核对合成写域和运行时滚动。
		if (count > 1 && wcscmp(arguments[1], L"--draw3-pan-scroll-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPanScrollTest(false); });
		}
		if (count > 1 && wcscmp(arguments[1], L"--draw3-pan-scroll-swapchain-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPanScrollTest(true); });
		}
		if (count > 1 && wcscmp(arguments[1], L"--draw3-cache-budget-benchmark") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunCacheBudgetBenchmark(); });
		}
		// 冷翻页性能基准：优先硬件 GPU 的离屏设备，无 HWND。
		if (count > 1 && wcscmp(arguments[1], L"--draw3-cold-flip-benchmark") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunColdFlipGpuBenchmark(10); });
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-renderer-pixel-test", -1, TRUE) == CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunRendererPixelTest(); });
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-renderer-pixel-test-hardware", -1, TRUE) == CSTR_EQUAL)
		{
			// 硬件探针与 WARP 分开，缺硬件时明确退出，不进入产品初始化。
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunRendererHardwarePixelTest(); });
		}
		if (count > 1 && wcscmp(arguments[1], L"--shape-editor-native-input-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return Inkeys::Drawing::Draw3::RunShapeEditorNativeInputTests();
		}
		if (count > 1 && wcscmp(arguments[1], L"--ui3-shape-editor-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return Inkeys::UI::Bar::RunShapeEditorOffscreenTest();
		}
		if (count > 1 && wcscmp(arguments[1], L"--ui3-geometry-attribute-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return Inkeys::UI::Bar::RunGeometryAttributeOffscreenTest();
		}
		if (count > 1 && wcscmp(arguments[1], L"--ui3-golden-dump") == 0)
		{
			if (count != 3) { LocalFree(arguments); return 2; }
			const std::wstring outputDirectory = arguments[2];
			LocalFree(arguments);
			return Inkeys::UI::Bar::RunUi3GoldenDump(outputDirectory.c_str());
		}
		if (count > 1 && wcscmp(arguments[1], L"--ui3-trace-dump") == 0)
		{
			if (count != 3) { LocalFree(arguments); return 2; }
			const std::wstring outputDirectory = arguments[2];
			LocalFree(arguments);
			return Inkeys::UI::Bar::RunUi3TraceDump(outputDirectory.c_str());
		}
		// 第二宿主验证：主栏内容画进测试自建的帧目标与外部上下文；不创建任何 HWND。
		if (count > 1 && wcscmp(arguments[1], L"--ui3-host-offscreen-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return Inkeys::UI::Bar::RunUi3HostOffscreenTest();
		}
		// UI3 自动脏区离屏验证：完整主栏场景，逐项核对实际变化像素落在登记表脏区内；不创建 HWND。
		if (count > 1 && wcscmp(arguments[1], L"--ui3-attribute-dirty-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return Inkeys::UI::Bar::RunUi3AttributeDirtyTest();
		}
		if (count > 1 && wcscmp(arguments[1], L"--shape-tool-state-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return RunShapeToolStateProductionTest();
		}
		if (count > 1 && wcscmp(arguments[1], L"--state-mode-production-test") == 0)
		{
			// 先退出启动链；保存隔离仅用临时目录，FineDial 只检查失效/取消提交。
			LocalFree(arguments);
			if (count != 2) return 2;
			const int constructionResult = Inkeys::UI::Bar::RunConstructionAutoCollapseProductionTest();
			if (constructionResult != 0) return constructionResult;
			const int stateResult = RunStateModeProductionTest();
			return stateResult != 0 ? stateResult
				: Inkeys::UI::Bar::RunThicknessFineDialProductionTest();
		}
		if (count > 1 && CompareStringOrdinal(arguments[1],-1,L"--desktop-shortcut-test",-1,TRUE)==CSTR_EQUAL)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
			const int queue = Inkeys::UI::Setting::RunBusinessCancellationProductionTest();
			return queue ? queue : RunDesktopShortcutTest();
#else
			return 2;
#endif
		}
		if (count > 1 && wcscmp(arguments[1], L"--setting-business-cancellation-test") == 0)
		{
			// 无窗口队列取消回归必须先于配置、单实例及产品 HWND 初始化退出。
			LocalFree(arguments);
			if (count != 2) return 2;
			return Inkeys::UI::Setting::RunBusinessCancellationProductionTest();
		}
		if (count > 1 && wcscmp(arguments[1], L"--pen-width-production-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			const int preferences = RunPenWidthPreferencesProductionTest();
			if (preferences != 0) return preferences;
			const int state = RunPenWidthStateProductionTest();
			return state != 0 ? state
				: Inkeys::UI::Bar::RunThicknessFineDialProductionTest();
		}
		if (count > 1 && wcscmp(arguments[1], L"--draw3-pen-taper-test") == 0)
		{
			// 生产几何自检在配置、单实例和窗口初始化之前退出。
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPenTaperProductionProbe(); });
		}
		if (count > 1 && wcscmp(arguments[1], L"--draw3-palm-eraser-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPalmEraserProductionProbe(); });
		}
		if (count > 1 && wcscmp(arguments[1], L"--draw3-pen-width-test") == 0)
		{
			LocalFree(arguments);
			if (count != 2) return 2;
			return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPenWidthProductionProbe(); });
		}
		if (count > 1 && CompareStringOrdinal(arguments[1], -1,
			L"--draw3-whiteboard-load-benchmark", -1, TRUE) == CSTR_EQUAL)
		{
			unsigned rounds = 20;
			bool valid = count == 2;
			if (count == 4 && wcscmp(arguments[2], L"--rounds") == 0)
			{
				rounds = 0;
				const wchar_t* digit = arguments[3];
				for (; *digit >= L'0' && *digit <= L'9' && rounds <= 1000; ++digit)
					rounds = rounds * 10 + (*digit - L'0');
				valid = !*digit && rounds >= 2 && rounds <= 1000;
			}
			LocalFree(arguments);
			return runDraw3SelfTest([&]
			{
				if (valid) return Inkeys::Drawing::Draw3::RunWhiteboardLoadBenchmark(rounds);
				std::fputs("[Whiteboard.LoadBenchmark] usage: --draw3-whiteboard-load-benchmark [--rounds 2..1000]\n", stderr);
				return 2;
			});
		}
		// argv 识别也覆盖给 mode 加引号的合法写法；坏形状不能落入普通 GUI。
		if (count > 1 && wcscmp(arguments[1], kHostMetricsSmokeArg) == 0)
		{
			int result = 2;
			if (count == 4 && wcscmp(arguments[2], L"--output-root") == 0)
				result = runDraw3SelfTest([&] { return Inkeys::Drawing::Draw3::RunHiddenWindowRuntimeMetricsSmoke(arguments[3]); });
			LocalFree(arguments);
			return result;
		}
		LocalFree(arguments);
	}
	const bool isolatedStartupFailure = Inkeys::Shutdown::IsAuthorizedStartupFailureChild();
	constexpr wchar_t kUpdateBoundaryArg[] = L"--staged-update-json-boundary-test";
	if (lpCmdLine && wcsncmp(lpCmdLine, kUpdateBoundaryArg,
		ARRAYSIZE(kUpdateBoundaryArg) - 1) == 0 &&
		(lpCmdLine[ARRAYSIZE(kUpdateBoundaryArg) - 1] == L' ' ||
			lpCmdLine[ARRAYSIZE(kUpdateBoundaryArg) - 1] == L'\0'))
	{
		int argumentCount = 0;
		LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
		if (!arguments) return 2;
		int result = 2;
		if (argumentCount == 4)
		{
			const bool valid = CompareStringOrdinal(arguments[3], -1,
				L"valid", -1, TRUE) == CSTR_EQUAL;
			const bool invalid = CompareStringOrdinal(arguments[3], -1,
				L"invalid", -1, TRUE) == CSTR_EQUAL;
			if (valid || invalid)
				result = RunStagedUpdateJsonBoundaryProbe(arguments[2], valid);
		}
		LocalFree(arguments);
		return result;
	}
	// 资源与真实格式化验证在任何配置、互斥体和产品 UI 初始化前退出。
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--i18n-locales-test", -1, TRUE) == CSTR_EQUAL)
	{
#if defined(INKEYS_ENABLE_UI3_PRESENTATION_HARNESS) && INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
		return IdtTest::RunI18nLocaleTests();
#else
		return 2;
#endif
	}
	// 字体事务只使用无 HWND WARP，必须早于所有产品窗口初始化。
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--setting-font-lifecycle-test", -1, TRUE) == CSTR_EQUAL)
	{
#if defined(INKEYS_ENABLE_UI3_PRESENTATION_HARNESS) && INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
		return Inkeys::UI::Setting::RunFontLifecycleProductionTest();
#else
		return 2;
#endif
	}
	// 隐藏验收必须先于配置、互斥体和任何产品 UI 初始化。
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--pptcom-resource-verification-test", -1, TRUE) == CSTR_EQUAL)
		return RunPptComResourceVerificationTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--ddb-disabled-preserve-test", -1, TRUE) == CSTR_EQUAL)
		return RunDdbDisabledPreservationTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--config-boundary-test", -1, TRUE) == CSTR_EQUAL)
		return RunConfigBoundaryTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--supertop-token-failure-test", -1, TRUE) == CSTR_EQUAL)
		return RunSuperTopTokenFailureTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--crash-filter-lifecycle-test", -1, TRUE) == CSTR_EQUAL)
		return RunCrashFilterLifecycleTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--bar-eraser-offscreen-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::UI::Bar::RunEraserAttributeOffscreenTest();
	// 多目标 UI3 验收只替换最终 HWND 提交，不创建或显示产品窗口。
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--ui3-multitarget-benchmark", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::UI::Bar::RunUi3MultiTargetOffscreenBenchmark();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--ui3-workspace-centering-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::UI::Bar::RunUi3WorkspaceCenteringTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--ui3-bottom-dock-transition-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::UI::Bar::RunUi3BottomDockTransitionTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--ui3-input-worker-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::UI::Bar::RunSharedInteractionWorkerTests();
	// 显式无窗口诊断在配置、单实例和 Drawpad HWND 初始化前退出。
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-disabled-recovery-crash-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::Drawing::Draw3::RunDisabledRecoveryCrashTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-disabled-recovery-crash-child-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::Drawing::Draw3::RunDisabledRecoveryCrashChildTest(true);
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-disabled-recovery-restart-child-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::Drawing::Draw3::RunDisabledRecoveryCrashChildTest(false);
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-renderer-map-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunRendererMapCompatibilityTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-renderer-commit-failure-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunRendererFailureCommitTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-laser-raster-failure-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunLaserRasterFailureTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-contact-measurement-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunContactMeasurementSelfTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-whiteboard-storage-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::Drawing::Draw3::RunWhiteboardStorageProductionTest();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-parked-desktop-exit-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunParkedDesktopExitAutoSaveTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-parked-ppt-retained-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunParkedPresentationRetainedSaveTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-loaded-retained-install-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPresentationLoadedRetainedInstallTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-pending-topology-load-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPendingPresentationTopologyLoadTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-canvas-pan-feel-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunCanvasPanFeelProductionProbe(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-control-fence-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunDraw3ControlFenceProductionProbe(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-fallback-stable-controller-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunFallbackStableControllerIsolationProbe(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-fallback-stable-lane-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunFallbackStableControllerLaneProbe(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-ppt-current-load-retry-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunPresentationCurrentLoadRetryProbe(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-geometry-benchmark", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunDraw3GeometryBenchmark(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-history-benchmark", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunDraw3HistoryBenchmark(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-ulw-copy-benchmark", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunUlwDirtyCopyBenchmark(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-ulw-pipeline-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunUlwPipelineSelfTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--page-control-hidden-test", -1, TRUE) == CSTR_EQUAL)
		return Inkeys::UI::PageControl::RunHiddenWindowTests();
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-eraser-hidden-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunHiddenWindowIntegrationTest(true); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-shape-focus-hidden-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunShapeFocusHiddenTest(); });
	if (lpCmdLine && CompareStringOrdinal(lpCmdLine, -1,
		L"--draw3-hidden-test", -1, TRUE) == CSTR_EQUAL)
		return runDraw3SelfTest([] { return Inkeys::Drawing::Draw3::RunHiddenWindowIntegrationTest(); });

	int singleInstanceTestResult = 0;
	if (Inkeys::Launch::CommandPipe::TryRunTests(singleInstanceTestResult)) return singleInstanceTestResult;
	if (Inkeys::Launch::TryRunTests(singleInstanceTestResult))
		return singleInstanceTestResult || !Inkeys::Launch::CommandPipe::IsSingleInstanceTestDriver()
			? singleInstanceTestResult : Inkeys::Launch::CommandPipe::RunTests();

	// 只在正常入口预热诊断静态对象；不输出、不取时钟，监督/测试早期模式保持原路径。
	ShutdownTrace::WarmUp();
	Inkeys::Business::PptWaitTrace::Prepare();

	// 进程级 owner 兜住启动失败返回；Host/RTS 退出后才停止独立输出器。
	Inkeys::Drawing::Draw3::DiagnosticOutput::Session draw3DiagnosticOutput;
	const bool scrollFollowConsole = HasCommandLineSwitch(L"--scroll-follow-console", L"--scroll-follow-verbose");
	const bool scrollFollowVerbose = HasCommandLineSwitch(L"--scroll-follow-verbose", L"--scroll-follow-verbose");
	Inkeys::Business::ScrollFollow::SetDiagnostics(scrollFollowConsole, scrollFollowVerbose);
	const bool scrollFollowDebugWindow = HasCommandLineSwitch(
		L"--scroll-follow-debug-window", L"--scroll-follow-debug-window");
	bool pptComConsoleOutputEnabled = false;
	bool draw3ConsoleOutputEnabled = false;
	bool shapeRecognitionConsoleOutputEnabled = false;
#ifndef IDT_RELEASE
	const bool rtsTraceCommandLineEnabled = HasCommandLineSwitch(
		L"-rts-trace", L"--rts-trace");
#else
	const bool rtsTraceCommandLineEnabled = false;
#endif
	bool touchAreaConsoleOutputEnabled = false;
	bool cursorConsoleOutputEnabled = false;
	bool canvasPanConsoleOutputEnabled = false;
	// 白板入口与启动失败、正常退出清理路径使用同一功能开关。

	// 路径预处理
	{
		globalPath = GetCurrentExeDirectory() + L"\\";


		wstring appName = GetCurrentExeName();
		if (!isAsciiPrintable(appName))
		{
			ShowStartupMessage(L"The Inkeys file name can contain only English characters. Rename the file and restart Inkeys. (#3)");
			return 0;
		}

		// 获取目录
		{
			// 获取插件存储路径
			{
				/*
				wchar_t buffer[MAX_PATH];
				if (GetEnvironmentVariableW(L"ProgramData", buffer, MAX_PATH) != 0) pluginPath = buffer;
				else pluginPath = L"C:\\ProgramData";*/

				pluginPath = globalPath;
				pluginPath += L"Inkeys\\Plugin\\";
			}
		}
	}
	struct CommandPipeLifetime
	{
		~CommandPipeLifetime() { Inkeys::Launch::CommandPipe::server.Stop(); }
	} commandPipeLifetime;
	// 防止重复启动
	{
		// 相关标识
		bool superTopComplete = false;
		LaunchState::openWhiteboard = Inkeys::Launch::CommandPipe::HasWhiteboardArgument();

		{
			vector<wstring> args = Inkeys::Split::Run(GetCommandLineW(), L'*');
			for (size_t i = 1; i < args.size(); i++)
			{
				bool addCommandLine = true;

				wstring commandLine = args[i];

				cout << utf16ToUtf8(commandLine) << endl;

				if (commandLine.rfind(Inkeys::Launch::HandoffPrefix, 0) == 0) addCommandLine = false;
				else if (commandLine == L"-Whiteboard" || commandLine == L"\"-Whiteboard\"") addCommandLine = false;
				else if (commandLine == L"-Restart") LaunchState::restart = true;
				else if (commandLine == L"-WarnTry") LaunchState::warnTry = true;
				else if (commandLine == L"-CrashTry") LaunchState::crashTry = true;
				else if (commandLine == L"-SuperTopComplete") superTopComplete = true, addCommandLine = false;
				else if (commandLine.substr(0, 9) == L"-SuperTop")
				{
					addCommandLine = false;

					wregex pattern(LR"(^[^*]*\*([^*]+)\*[^*]*$)");
					wsmatch matches;
					if (regex_match(commandLine, matches, pattern))
					{
						SurperTopMain(matches[1].str());
						exit(0);
					}
				}

				if (addCommandLine) LaunchState::commandLine += commandLine + L" ";
			}
		}

		// 内部接力先验真并等待精确父进程；普通参数不再豁免单实例门。
		if (!isolatedStartupFailure)
		{
			const int handoff = Inkeys::Launch::Adopt();
			if (handoff < 0)
			{
				ShowStartupMessage(L"Inkeys could not validate the startup handoff. The existing instance has been preserved.");
				return 0;
			}
			Inkeys::Config startupPolicy;
			const auto ownRoot = GetCurrentExeDirectory();
			const auto savedPath = globalPath;
			if (handoff > 0) globalPath = Inkeys::Launch::logicalRoot + L"\\";
			(void)startupPolicy.ReadMini({ "Config.AllowMultipleInstances" }, true);
			globalPath = savedPath;
			// Adopt已在Ready前完成全部准入，不能在旧进程退出后再次否决。
			using CommandAdmission = Inkeys::Launch::CommandPipe::Admission;
			const auto admission = handoff > 0 ? CommandAdmission::Accepted
				: Inkeys::Launch::CommandPipe::Admit(ownRoot, LaunchState::openWhiteboard, startupPolicy.Config.AllowMultipleInstances);
			if (admission == CommandAdmission::Forwarded) return 0;
			if (admission != CommandAdmission::Accepted)
			{
				ShowStartupMessage(admission == CommandAdmission::ForwardFailed
					? L"Inkeys could not forward the whiteboard request. The existing instance has been preserved."
					: admission == CommandAdmission::Duplicate
					? L"Inkeys is already running from this installation directory."
					: L"Inkeys could not establish its startup protection. Check directory and process permissions.");
				return 0;
			}
			// 准入后立即监听，启动中的请求只置位；失败退出由进程级 owner 丢弃。
			(void)Inkeys::Launch::CommandPipe::server.Start(Inkeys::Launch::logicalRoot);
			if (!Inkeys::Launch::CommandPipe::server.LifetimeReady())
			{
				ShowStartupMessage(L"Inkeys could not establish its whiteboard startup protection. Check process permissions.");
				return 0;
			}
			if (LaunchState::openWhiteboard) Inkeys::Launch::CommandPipe::server.Queue();
		}
		if (LaunchState::crashTry) CrashHandler::IsSecond(true);
	}
	// 转发已在上方早退；只有实际冷启动才执行会写文件的目录权限探针。
	{
		int typeRoot = 0;

		if (globalPath.find(L"C:\\Program Files\\") != globalPath.npos || globalPath.find(L"C:\\Program Files (x86)\\") != globalPath.npos || globalPath.find(L"C:\\Windows\\") != globalPath.npos) typeRoot = 2;
		else
		{
			wstring time = getTimestamp();
			wstring path = globalPath + L"IdtRootCheck" + time;

			error_code ec;
			try {
				// 创建空白文件
				wofstream ofs(path);
				if (!ofs) typeRoot = 1;
				ofs.close();
				if (_waccess(path.c_str(), 0) == -1) typeRoot = 1;

				// 删除文件
				filesystem::remove(path, ec);
				if (ec) typeRoot = 1;
				if (_waccess(path.c_str(), 0) == 0) typeRoot = 1;
			}
			catch (const filesystem::filesystem_error)
			{
				typeRoot = 1;
			}
		}

		if (typeRoot == 1)
		{
			ShowStartupMessage(L"The current directory permissions are restricted, so Inkeys cannot run normally. Move Inkeys to another directory and try again. (#1)");
			return 0;
		}
		else if (typeRoot == 2)
		{
			ShowStartupMessage(L"The current directory permissions are restricted (file operations are redirected to the virtual store), so Inkeys cannot run normally. Move Inkeys to another directory and try again. (#2)");
			return 0;
		}
	}
	// 崩溃助手初始化
	{
		if (isolatedStartupFailure) CrashHandler::SetFlag(2);
		CrashHandler::Initialize();
	}
	// 体系架构识别
	{
	#if defined(_M_ARM64)
		programArchitecture = L"arm64";
	#elif defined(_M_ARM64EC)
		programArchitecture = L"arm64ec";
	#elif defined(_WIN64)
		programArchitecture = L"win64";
	#else
		programArchitecture = L"win32";
	#endif

		USHORT processMachine = 0, nativeMachine = 0;
		bool successFlg = false;

		HMODULE hKernel32 = GetModuleHandleW(L"kernel32");
		if (hKernel32)
		{
			typedef BOOL(WINAPI* LPFN_ISWOW64PROCESS2)(HANDLE, USHORT*, USHORT*);
			LPFN_ISWOW64PROCESS2 fnIsWow64Process2 = (LPFN_ISWOW64PROCESS2)GetProcAddress(hKernel32, "IsWow64Process2");

			if (fnIsWow64Process2)
			{
				// 如果 IsWow64Process2 可用
				if (fnIsWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine))
				{
					if (nativeMachine == IMAGE_FILE_MACHINE_ARM64)
					{
						targetArchitecture = L"arm64";
						successFlg = true;
					}
					else if (nativeMachine == IMAGE_FILE_MACHINE_AMD64)
					{
						targetArchitecture = L"win64";
						successFlg = true;
					}
					else
					{
						targetArchitecture = L"win32";
						successFlg = true;
					}
				}
			}
		}
		if (!successFlg)
		{
			SYSTEM_INFO sysInfo;
			GetNativeSystemInfo(&sysInfo);
			if (sysInfo.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) targetArchitecture = L"arm64";
			else if (sysInfo.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) targetArchitecture = L"win64";
			else targetArchitecture = L"win32";
		}

		if (targetArchitecture == L"arm64" && programArchitecture != L"arm64" && programArchitecture != L"arm64ec") inconsistentArchitecture = true;
		if (targetArchitecture == L"win64" && programArchitecture != L"win64") inconsistentArchitecture = true;
		if (targetArchitecture == L"win32" && programArchitecture != L"win32") inconsistentArchitecture = true;
	}
	// 检查系统版本
	{
		IdtSysVersionStruct windowsVersion = GetWindowsVersion();
		windowsEdition = to_wstring(windowsVersion.majorVersion) + L"." + to_wstring(windowsVersion.minorVersion) + L"." + to_wstring(windowsVersion.buildNumber);
	}
	// 程序自动更新
	{
		if (!isolatedStartupFailure && _waccess((globalPath + L"update.json").c_str(), 4) == 0)
		{
			wstring tedition, representation;
			string thash_md5, thash_sha256;
			wstring old_name;

			bool flag = true;
			bool keepUpdateInstruction = false; // 等待旧进程超时时保留暂存指令，不当作损坏指令删除
			string jsonContent;

			HANDLE fileHandle = NULL;
			if (OccupyFileForRead(&fileHandle, globalPath + L"update.json"))
			{
				LARGE_INTEGER fileSize;
				if (flag && (!GetFileSizeEx(fileHandle, &fileSize) ||
					fileSize.QuadPart <= 0 ||
					fileSize.QuadPart > kMaximumUpdateInstructionBytes)) flag = false;

				if (flag)
				{
					DWORD dwSize = static_cast<DWORD>(fileSize.QuadPart);
					jsonContent = string(dwSize, '\0');

					DWORD bytesRead = 0;
					if (flag && SetFilePointer(fileHandle, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) flag = false;
					if (flag && (!ReadFile(fileHandle, &jsonContent[0], dwSize, &bytesRead, NULL) || bytesRead != dwSize)) flag = false;
					if (flag && jsonContent.compare(0, 3, "\xEF\xBB\xBF") == 0) jsonContent = jsonContent.substr(3);
				}
			}
			else flag = false;
			UnOccupyFile(&fileHandle);

			Json::Value updateVal;
			if (flag)
			{
				istringstream jsonContentStream(jsonContent);
				Json::CharReaderBuilder readerBuilder;
				readerBuilder["stackLimit"] = 32;
				string jsonErr;

				bool parsed = false;
				try
				{
					parsed = Json::parseFromStream(readerBuilder, jsonContentStream,
						&updateVal, &jsonErr);
					if (!parsed || !updateVal.isObject()) { flag = false; }
					else
					{
						if (updateVal.isMember("edition") && updateVal["edition"].isString()) tedition = utf8ToUtf16(updateVal["edition"].asString());
						else flag = false;

						if (updateVal.isMember("representation") && updateVal["representation"].isString()) representation = utf8ToUtf16(updateVal["representation"].asString());
						else flag = false;

						if (updateVal.isMember("hash") && updateVal["hash"].isObject())
						{
							if (updateVal["hash"].isMember("md5") && updateVal["hash"]["md5"].isString()) thash_md5 = updateVal["hash"]["md5"].asString();
							else flag = false;
							if (updateVal["hash"].isMember("sha256") && updateVal["hash"]["sha256"].isString()) thash_sha256 = updateVal["hash"]["sha256"].asString();
							else flag = false;
						}
						else flag = false;

						if (updateVal.isMember("old_name") && updateVal["old_name"].isString()) old_name = utf8ToUtf16(updateVal["old_name"].asString());
					}
				}
				catch (const std::exception&) { flag = false; }
			}
			// 更新指令来自可写文件；任何拼接路径必须先限制为本目录单个 EXE 文件名。
			if (!IsSafeUpdateExecutableName(representation)) flag = false;
			if (!IsSafeUpdateHash(thash_md5, 32) ||
				!IsSafeUpdateHash(thash_sha256, 64)) flag = false;
			if (!old_name.empty() && !IsSafeUpdateExecutableName(old_name))
			{
				old_name.clear();
				flag = false;
			}
			if (!flag) old_name.clear(); // 损坏的更新指令不能指定失败回退要执行的旧程序。

			string hash_md5, hash_sha256;
			if (flag)
			{
				{
					hashwrapper* myWrapper = new md5wrapper();
					hash_md5 = myWrapper->getHashFromFileW(GetCurrentExePath());
					delete myWrapper;
				}
				{
					hashwrapper* myWrapper = new sha256wrapper();
					hash_sha256 = myWrapper->getHashFromFileW(GetCurrentExePath());
					delete myWrapper;
				}
			}

			if (flag && tedition == editionDate && hash_md5 == thash_md5 && hash_sha256 == thash_sha256)
			{
				//符合条件，开始替换版本
				filesystem::path directory(globalPath);
				wstring main_path = directory.parent_path().parent_path().wstring() + L"\\";

				// 接力启动时占位不再证明旧进程已死（关闭会提前释放占位），同样要等根目录 EXE 退出；
				// 接力路径的等待上限略长于 15 秒强杀，超时保留暂存指令，旧版重启后下次再试。
				const int maxWaitTimes = Inkeys::Launch::adopted ? 200 : 20;
				const wstring waitedName = old_name.empty() ? wstring(L"智绘教.exe") : old_name;
				int times = 0;
				for (; times <= maxWaitTimes; times++)
				{
					if (!isProcessRunning((main_path + waitedName).c_str()) &&
						!isProcessRunning((main_path + L"Inkeys.exe").c_str()))
						break;

					this_thread::sleep_for(chrono::milliseconds(100));
				}
				if (times > maxWaitTimes)
				{
					keepUpdateInstruction = Inkeys::Launch::adopted;
					goto fail;
				}
				// 兼容旧更新器直接拉起的安装包：只有现有指令/哈希已验真且旧进程退出后才绑定安装根。
				if (!Inkeys::Launch::adopted)
				{
					const auto root = filesystem::path(main_path).lexically_normal().wstring();
					Inkeys::Config policy; const auto savedPath = globalPath; globalPath = main_path;
					(void)policy.ReadMini({ "Config.AllowMultipleInstances" }, true); globalPath = savedPath;
					if (Inkeys::Launch::Acquire(root, policy.Config.AllowMultipleInstances) != Inkeys::Launch::Admission::Accepted)
					{
						ShowStartupMessage(L"Inkeys is already running or updating from this installation directory.");
						return 0; // 准入被拒绝不能删除另一条有效更新指令或启动回滚。
					}
				}

				(void)Inkeys::Launch::CommandPipe::server.Start(Inkeys::Launch::logicalRoot);
				if (!Inkeys::Launch::CommandPipe::server.LifetimeReady())
				{
					ShowStartupMessage(L"Inkeys could not establish its whiteboard startup protection. Check process permissions.");
					return 0;
				}

				bool rollbackSafe = true;
				const bool launched = [&]() -> bool
					{
						const wstring target = main_path + L"Inkeys.exe";
						wchar_t stagedPath[MAX_PATH]{};
						if (!GetTempFileNameW(main_path.c_str(), L"IKU", 0, stagedPath))
							return false;
						const auto removeStage = [&]() noexcept
							{
								error_code ignored;
								filesystem::remove(stagedPath, ignored);
							};
						error_code ec;
						filesystem::copy_file(globalPath + representation, stagedPath,
							filesystem::copy_options::overwrite_existing, ec);
						if (ec) { removeStage(); return false; }
						// 先在同卷临时文件完成复制及复核，旧 EXE 保持可启动。
						md5wrapper md5;
						sha256wrapper sha256;
						if (md5.getHashFromFileW(stagedPath) != thash_md5 ||
							sha256.getHashFromFileW(stagedPath) != thash_sha256)
						{
							removeStage();
							return false;
						}
						const bool hadTarget = filesystem::exists(target, ec);
						if (ec) { removeStage(); return false; }
						wchar_t backupPath[MAX_PATH]{};
						if (hadTarget)
						{
							if (!GetTempFileNameW(main_path.c_str(), L"IKB", 0, backupPath))
							{
								removeStage();
								return false;
							}
							filesystem::copy_file(target, backupPath,
								filesystem::copy_options::overwrite_existing, ec);
							if (ec)
							{
								removeStage();
								filesystem::remove(backupPath, ec);
								return false;
							}
						}
						if (!MoveFileExW(stagedPath, target.c_str(),
							MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
						{
							removeStage();
							if (hadTarget) filesystem::remove(backupPath, ec);
							return false;
						}
						if (StartWhiteboardReplacement(target)) return true;
						// 启动失败时回滚本次替换；备份在启动成功后仍保留供人工恢复。
						if (hadTarget)
							rollbackSafe = MoveFileExW(backupPath, target.c_str(),
								MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
						else
						{
							filesystem::remove(target, ec);
							rollbackSafe = !ec;
						}
						return false;
					}();
				if (launched) return 0;
				if (!rollbackSafe)
				{
					ShowStartupMessage(L"更新程序启动失败，旧版本恢复也未完成。请检查 Inkeys.exe 与 IKB 备份文件。");
					return 0;
				}
				goto fail;
			}
			else flag = false;

			if (!flag)
			{
			fail:
				Inkeys::Launch::CommandPipe::DiscardIntent(LaunchState::openWhiteboard);
				error_code ec;
				if (!keepUpdateInstruction) filesystem::remove(globalPath + L"update.json", ec);

				filesystem::path directory(globalPath);
				wstring main_path = directory.parent_path().parent_path().wstring() + L"\\";

				// 旧 Inkeys2 不写 old_name：优先恢复智绘教.exe，且始终只在安装主目录选普通 EXE。
				std::array<wstring, 3> triedNames;
				size_t triedCount = 0;
				for (; triedCount < triedNames.size();)
				{
					const wstring fallbackName = SelectUpdateRollbackExecutableName(
						old_name, [&](wstring_view name)
						{
							for (size_t i = 0; i < triedCount; ++i)
								if (_wcsicmp(triedNames[i].c_str(), wstring(name).c_str()) == 0)
									return false;
							const wstring candidate = main_path + wstring(name);
							const DWORD attributes = GetFileAttributesW(candidate.c_str());
							return attributes != INVALID_FILE_ATTRIBUTES &&
								(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0;
						});
					if (fallbackName.empty()) break;
					triedNames[triedCount++] = fallbackName;
					if (!Inkeys::Launch::Equal(Inkeys::Launch::logicalRoot, filesystem::path(main_path).lexically_normal().wstring()))
					{
						Inkeys::Config policy; const auto savedPath = globalPath; globalPath = main_path;
						(void)policy.ReadMini({ "Config.AllowMultipleInstances" }, true); globalPath = savedPath;
						if (Inkeys::Launch::Acquire(main_path, policy.Config.AllowMultipleInstances) != Inkeys::Launch::Admission::Accepted) return 0;
					}
					const auto fallbackPath = main_path + fallbackName;
					if (StartWhiteboardReplacement(fallbackPath)) return 0;
					// 用户取消提升后不能再悄悄尝试另一份旧程序。
					if (GetLastError() == ERROR_CANCELLED) return 0;
				}
				ShowStartupMessage(L"更新回退启动失败，请手动打开安装目录中的旧版本程序。");

				return 0;
			}
		}
		if (!isolatedStartupFailure && _waccess((globalPath + L"installer\\update.json").c_str(), 4) == 0)
		{
			wstring tedition, path;
			string thash_md5, thash_sha256;

			bool flag = true;
			bool mandatoryUpdate = false;
			string jsonContent;

			HANDLE fileHandle = NULL;
			if (OccupyFileForRead(&fileHandle, globalPath + L"installer\\update.json"))
			{
				LARGE_INTEGER fileSize;
				if (flag && (!GetFileSizeEx(fileHandle, &fileSize) ||
					fileSize.QuadPart <= 0 ||
					fileSize.QuadPart > kMaximumUpdateInstructionBytes)) flag = false;

				if (flag)
				{
					DWORD dwSize = static_cast<DWORD>(fileSize.QuadPart);
					jsonContent = string(dwSize, '\0');

					DWORD bytesRead = 0;
					if (flag && SetFilePointer(fileHandle, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER) flag = false;
					if (flag && (!ReadFile(fileHandle, &jsonContent[0], dwSize, &bytesRead, NULL) || bytesRead != dwSize)) flag = false;
					if (flag && jsonContent.compare(0, 3, "\xEF\xBB\xBF") == 0) jsonContent = jsonContent.substr(3);
				}
			}
			else flag = false;
			UnOccupyFile(&fileHandle);

			Json::Value updateVal;
			if (flag)
			{
				istringstream jsonContentStream(jsonContent);
				Json::CharReaderBuilder readerBuilder;
				readerBuilder["stackLimit"] = 32;
				string jsonErr;

				bool parsed = false;
				try
				{
					parsed = Json::parseFromStream(readerBuilder, jsonContentStream,
						&updateVal, &jsonErr);
					if (!parsed || !updateVal.isObject()) { flag = false; }
					else
					{
						if (updateVal.isMember("edition") && updateVal["edition"].isString()) tedition = utf8ToUtf16(updateVal["edition"].asString());
						else flag = false;

						if (updateVal.isMember("path") && updateVal["path"].isString()) path = utf8ToUtf16(updateVal["path"].asString());
						else flag = false;

						if (updateVal.isMember("hash") && updateVal["hash"].isObject())
						{
							if (updateVal["hash"].isMember("md5") && updateVal["hash"]["md5"].isString()) thash_md5 = updateVal["hash"]["md5"].asString();
							else flag = false;
							if (updateVal["hash"].isMember("sha256") && updateVal["hash"]["sha256"].isString()) thash_sha256 = updateVal["hash"]["sha256"].asString();
							else flag = false;
						}
						else flag = false;

						if (updateVal.isMember("MandatoryUpdate") && updateVal["MandatoryUpdate"].isBool())
							mandatoryUpdate = updateVal["MandatoryUpdate"].asBool();
					}
				}
				catch (const std::exception&) { flag = false; }
			}
			// 待启动的更新程序只能位于本程序的 installer 子目录。
			if (!IsSafeStagedUpdatePath(path)) flag = false;
			if (!IsSafeUpdateHash(thash_md5, 32) ||
				!IsSafeUpdateHash(thash_sha256, 64)) flag = false;

			string hash_md5, hash_sha256;
			if (flag)
			{
				{
					hashwrapper* myWrapper = new md5wrapper();
					hash_md5 = myWrapper->getHashFromFileW(globalPath + path);
					delete myWrapper;
				}
				{
					hashwrapper* myWrapper = new sha256wrapper();
					hash_sha256 = myWrapper->getHashFromFileW(globalPath + path);
					delete myWrapper;
				}
			}

			if (Inkeys::Launch::CommandPipe::TryStartupUpdate(
				flag && _waccess((globalPath + path).c_str(), 0) == 0 && hash_md5 == thash_md5 && hash_sha256 == thash_sha256,
				tedition, editionDate, mandatoryUpdate, LaunchState::openWhiteboard, [&]()
			{
				//符合条件，开始替换版本

				// 退出中的旧实例已提前释放单实例占位，但可能仍在清理并占用根目录 EXE；
				// 此时交给安装进程会因覆盖失败而丢掉暂存更新。先等其他实例消失（上限略长于 15 秒强杀），
				// 超时则本次不更新、不改写指令（保留 MandatoryUpdate），正常启动，下次再试。
				{
					const DWORD selfProcessId = GetCurrentProcessId();
					const wstring currentImage = GetCurrentExePath();
					const wstring replacementTarget = globalPath + L"Inkeys.exe";
					int waitTimes = 0;
					for (; waitTimes < 200; ++waitTimes)
					{
						if (!isProcessRunning(currentImage, selfProcessId) &&
							!isProcessRunning(replacementTarget, selfProcessId)) break;
						this_thread::sleep_for(chrono::milliseconds(100));
					}
					if (waitTimes >= 200) flag = false;
				}

				const wstring oldName = GetCurrentExeName();
				if (!flag || !IsSafeUpdateExecutableName(oldName)) flag = false;
				updateVal["old_name"] = Json::Value(utf16ToUtf8(oldName));
				if (mandatoryUpdate && flag) updateVal["MandatoryUpdate"] = Json::Value(false);

				if (flag)
				{
					Json::StreamWriterBuilder writerBuilder;
					string nextJson;
					try { nextJson = "\xEF\xBB\xBF" + Json::writeString(writerBuilder, updateVal); }
					catch (const Json::Exception&) { flag = false; }
					const wstring installerPath = globalPath + L"installer\\";
					const DWORD installerAttributes = GetFileAttributesW(installerPath.c_str());
					if (nextJson.empty() || nextJson.size() > kMaximumUpdateInstructionBytes ||
						installerAttributes == INVALID_FILE_ATTRIBUTES ||
						(installerAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
						(installerAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) flag = false;
					if (flag)
					{
						wchar_t temporaryPath[MAX_PATH]{};
						if (!GetTempFileNameW(installerPath.c_str(), L"IKJ", 0,
							temporaryPath)) flag = false;
						if (flag)
						{
							const HANDLE temporary = CreateFileW(temporaryPath, GENERIC_WRITE,
								0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
							if (temporary == INVALID_HANDLE_VALUE) flag = false;
							else
							{
								DWORD bytesWritten = 0;
								flag = WriteFile(temporary, nextJson.data(),
									static_cast<DWORD>(nextJson.size()), &bytesWritten, nullptr) &&
									bytesWritten == nextJson.size() && FlushFileBuffers(temporary);
								if (!CloseHandle(temporary)) flag = false;
							}
							// 同目录临时指令完整落盘后才替换旧指令；失败保留上次有效文件。
							if (flag) flag = MoveFileExW(temporaryPath,
								(globalPath + L"installer\\update.json").c_str(),
								MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
							if (!flag) DeleteFileW(temporaryPath);
						}
					}
				}

				if (flag)
				{
					if (StartWhiteboardReplacement(globalPath + path)) return true;
					flag = false;
				}
				return false;
			})) return 0;
			// 无效或发布失败的指令不清理未知文件，也不覆盖最后一次有效更新点。
		}
	}

	// InkeysSuperTop 阶段
	bool SuperTopFailSignal = false;
	if (!isolatedStartupFailure)
	{
		// 主配置尚未加载，只读探测 main.json；旧版 deploy.json 不再兼容。
		Inkeys::Config superTopProbe;
		const bool superTopEnabled = superTopProbe.ReadMini({ "PlugIn.SuperTop.Enable" }, true)
			&& superTopProbe.PlugIn.SuperTop.Enable;

		HANDLE proc_self = GetCurrentProcess();
		HANDLE tok_self = nullptr;
		const bool tokenReady = OpenProcessToken(proc_self, TOKEN_ALL_ACCESS, &tok_self) != FALSE;

		if (superTopEnabled && tokenReady && !hasUiAccess(tok_self))
		{
			while (true)
			{
				bool hasExistsFaild = false;

				error_code ec;
				if (filesystem::exists(globalPath + L"superTop_try.signal", ec))
				{
					string dateContent;
					{
						HANDLE fileHandle = NULL;
						if (!OccupyFileForRead(&fileHandle, globalPath + L"superTop_try.signal"))
						{
							UnOccupyFile(&fileHandle);
							break;
						}

						LARGE_INTEGER fileSize;
						if (!GetFileSizeEx(fileHandle, &fileSize))
						{
							UnOccupyFile(&fileHandle);
							break;
						}

						DWORD dwSize = static_cast<DWORD>(fileSize.QuadPart);
						dateContent = string(dwSize, '\0');

						DWORD bytesRead = 0;
						if (SetFilePointer(fileHandle, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER)
						{
							UnOccupyFile(&fileHandle);
							break;
						}
						if (!ReadFile(fileHandle, &dateContent[0], dwSize, &bytesRead, NULL) || bytesRead != dwSize)
						{
							UnOccupyFile(&fileHandle);
							break;
						}

						if (dateContent.compare(0, 3, "\xEF\xBB\xBF") == 0) dateContent = dateContent.substr(3);
						UnOccupyFile(&fileHandle);
					}

					double diff;
					{
						tm tm = {};
						int year, month, day, hour, minute, second;
						if (sscanf_s(dateContent.c_str(), "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6)
							break;

						tm.tm_year = year - 1900; // 年份从1900开始
						tm.tm_mon = month - 1;    // 月份0-11
						tm.tm_mday = day;
						tm.tm_hour = hour;
						tm.tm_min = minute;
						tm.tm_sec = second;
						tm.tm_isdst = -1;         // 让系统自动判断夏令时

						time_t old_time = mktime(&tm);
						time_t new_time = time(nullptr);

						diff = difftime(new_time, old_time);
					}

					// 如果小于 30s 则视为同一次尝试，此时宣告尝试失败
					if (diff <= 30)
					{
						SuperTopFailSignal = true;
						break;
					}
					else hasExistsFaild = true;
				}

				{
					if (!filesystem::exists(globalPath + L"superTop_try.signal", ec) || hasExistsFaild)
					{
						string date;
						{
							auto now = chrono::system_clock::now();
							time_t t = chrono::system_clock::to_time_t(now);
							tm tm; localtime_s(&tm, &t);

							ostringstream oss;
							oss << put_time(&tm, "%Y-%m-%d %H:%M:%S");
							date = oss.str();
						}

						bool isSuccess = false;
						while (true)
						{
							HANDLE fileHandle = NULL;
							if (!OccupyFileForWrite(&fileHandle, globalPath + L"superTop_try.signal"))
							{
								UnOccupyFile(&fileHandle);
								break;
							}
							if (SetFilePointer(fileHandle, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER)
							{
								UnOccupyFile(&fileHandle);
								break;
							}
							if (!SetEndOfFile(fileHandle))
							{
								UnOccupyFile(&fileHandle);
								break;
							}

							Json::StreamWriterBuilder writerBuilder;
							string dateContent = "\xEF\xBB\xBF" + date;

							DWORD bytesWritten = 0;
							if (!WriteFile(fileHandle, dateContent.data(), static_cast<DWORD>(dateContent.size()), &bytesWritten, NULL) || bytesWritten != dateContent.size())
							{
								UnOccupyFile(&fileHandle);
								break;
							}

							UnOccupyFile(&fileHandle);

							isSuccess = true;
							break;
						}

						if (!isSuccess)
						{
							HANDLE fileHandle = NULL;
							OccupyFileForWrite(&fileHandle, globalPath + L"superTop_try.signal");
							UnOccupyFile(&fileHandle);
						}
					}

					// SuperTop 三段式只携带此次尚未消费的意图，失败后不重放。
					const bool whiteboard = Inkeys::Launch::CommandPipe::TakeHandoffIntent(LaunchState::openWhiteboard);
					LaunchSurperTop(LaunchState::commandLine + (whiteboard ? L" -Whiteboard" : L""));
					(void)Inkeys::Launch::CommandPipe::server.Start(Inkeys::Launch::logicalRoot);
				}
				break;
			}
		}

		error_code ec;
		filesystem::remove(globalPath + L"superTop_try.signal", ec);

		hasSuperTop = tokenReady && hasUiAccess(tok_self);
		if (tok_self) CloseHandle(tok_self);
	}

	// 只有最终进程越过 SuperTop 分支后，才建立唯一 T0 与启动状态。
	const auto startupT0 = chrono::steady_clock::now();
	std::wstring startupPreviewSmokePath;
	{
		int argumentCount = 0;
		LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
		if (arguments)
		{
			for (int index = 1; index < argumentCount; ++index)
			{
				if (CompareStringOrdinal(arguments[index], -1,
					L"--startup-preview-smoke", -1, TRUE) == CSTR_EQUAL
					&& index + 1 < argumentCount)
				{
					startupPreviewSmokePath = arguments[index + 1];
					++index;
					continue;
				}
				if (CompareStringOrdinal(arguments[index], -1,
					L"--startup-preview-manual-delay", -1, TRUE) == CSTR_EQUAL)
				{
					// 命令行入口方便人工观察；环境变量入口继续兼容脚本。
					startupPreviewManualDelayRequested.store(true,
						std::memory_order_release);
					continue;
				}
			}
			LocalFree(arguments);
		}
	}
	const bool startupPreviewSmokeRequested =
		!startupPreviewSmokePath.empty();
	// Mini 和正式配置共用同一次设备缺省；触控设备提前复用正式显示枚举，避免猜测物理尺寸。
	const bool startupDpiAwarenessReady = EnsureProcessDpiAwareness();
	const int startupDigitizerStatus = GetSystemMetrics(SM_DIGITIZER);
	const bool displayInitializedBeforeMini = startupDpiAwarenessReady
		&& Inkeys::ConfigDetail::HasReadyTouchDevice(startupDigitizerStatus);
	const bool earlyDisplayInitializeSucceeded = !displayInitializedBeforeMini
		|| Inkeys::Display::Initialize();
	const bool defaultLargeScreenDevice = [&]
	{
		const auto snapshot = displayInitializedBeforeMini ? Inkeys::Display::GetSnapshot() : nullptr;
		const auto* monitor = snapshot ? snapshot->Primary() : nullptr;
		return Inkeys::ConfigDetail::ResolveDefaultLargeScreenDevice(startupDigitizerStatus,
			monitor && monitor->physicalSize.available,
			monitor ? monitor->physicalSize.widthCm : 0,
			monitor ? monitor->physicalSize.heightCm : 0);
	}();
	Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(defaultLargeScreenDevice);
	Inkeys::Config startupMiniConfig;
	(void)startupMiniConfig.ReadMini({
		"Experimental.Inkeys3.UI3.StartupPreview.Enable",
		"Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations",
		"Experimental.Inkeys3.UI3.StartupPreview.Effect",
		"Experimental.Inkeys3.UI3.ThemeMode",
		"Experimental.Inkeys3.UI3.BackgroundOpacity",
		"Experimental.Inkeys3.UI3.ContentOpacity",
		"Experimental.Inkeys3.UI3.StartupPreview.CachedStartupBarWidthDip",
		"Experimental.Inkeys3.UI3.StartupPreview.CachedStartupBarWidthDipCompact",
		"Experimental.Inkeys3.UI3.SizeMode",
		"UI.Bar.Zoom2", "UI.Bar.UseTaskbarHeightAsScaleBase", "UI.Bar.StartupPlacement" });
	// 调试开关只启用慢速成功观察，不授权失败注入。
	if (startupMiniConfig.Experimental.Inkeys3.UI3.Debug.DelayWaitingOperations)
		startupPreviewManualDelayRequested.store(true, std::memory_order_release);
	// Mini 读取后冻结本次启动位置，ReadAll 或设置改动只影响下次启动。
	const auto startupPlacement = Inkeys::UI::NormalizeStartupPlacement(
		startupMiniConfig.UI.Bar.StartupPlacement.load());
	const bool startupPreviewConfigured = startupPreviewSmokeRequested
		|| startupMiniConfig.Experimental.Inkeys3.UI3.StartupPreview.Enable;
	bool startupPreviewStarted = false;
	Inkeys::Startup::ProgressTracker startupProgress(
		Inkeys::Startup::Plan::ForStartup(startupPreviewConfigured), startupT0);
	Inkeys::Startup::SetActiveTracker(&startupProgress);
	struct StartupProgressScope final
	{
		Inkeys::Startup::ProgressTracker* tracker = nullptr;
		~StartupProgressScope()
		{
			Inkeys::UI::StartupPreview::Stop();
			Inkeys::Startup::ClearActiveTracker(tracker);
		}
	} startupProgressScope{ &startupProgress };
	(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::SuperTopCrossed);
	(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::MiniConfigRead);
	if (!startupDpiAwarenessReady)
	{
		PublishFatalStartupFailure(0xD001u,
			L"Unable to configure process DPI awareness.\n无法配置进程 DPI 感知，程序无法安全启动。");
		return 1;
	}
	(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::DpiAwarenessReady);

	if (startupPreviewConfigured)
	{
		const HRESULT earlyRenderResult = Inkeys::UI::RenderPipeline::Initialize();
		if (FAILED(earlyRenderResult))
		{
			PublishFatalStartupFailure(0xD002u, RenderPipelineStartupFailureMessage);
			return 1;
		}
		// 现有 Initialize 是一个原子握手；三个真实子资源在成功返回后合并报告。
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::RenderFactoriesReady);
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::RenderDeviceReady);
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::RenderSchedulerReady);

		MONITORINFO monitorInfo{};
		monitorInfo.cbSize = sizeof(monitorInfo);
		const HMONITOR primaryMonitor = MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY);
		(void)GetMonitorInfoW(primaryMonitor, &monitorInfo);
		const UINT startupDpi = Inkeys::Display::QueryEffectiveDpi(primaryMonitor);
		Inkeys::UI::StartupPreview::StartOptions previewOptions;
		previewOptions.instance = hInstance;
		previewOptions.startupPlacement = startupPlacement;
		// Mini 外观随本次预览冻结，设置改动与后续 ReadAll 不会让启动帧切回默认材质。
		previewOptions.effect = Inkeys::UI::NormalizeStartupPreviewEffect(
			startupMiniConfig.Experimental.Inkeys3.UI3.StartupPreview.Effect.load());
		previewOptions.themeMode = Inkeys::NormalizeThemeMode(startupMiniConfig.Experimental.Inkeys3.UI3.ThemeMode.load());
		previewOptions.backgroundOpacity = Inkeys::NormalizeResidentBackgroundOpacity(
			startupMiniConfig.Experimental.Inkeys3.UI3.BackgroundOpacity.load());
		previewOptions.contentOpacity = Inkeys::NormalizeResidentContentOpacity(
			startupMiniConfig.Experimental.Inkeys3.UI3.ContentOpacity.load());
		// 启动预览按本次界面尺寸绘制：小尺寸读取独立缓存宽度，高度与折叠外形按 42.5 DIP，任务栏基础量两档统一为 48。
		const auto startupSizeMode = NormalizeBarSizeMode(startupMiniConfig.Experimental.Inkeys3.UI3.SizeMode.load());
		const auto& startupSizeMetrics = ResolveBarSizeMetrics(startupSizeMode);
		previewOptions.compact = startupSizeMode == BarSizeMode::Compact;
		previewOptions.cachedWidthDip = previewOptions.compact
			? Inkeys::UI::StartupPreview::ResolveCachedStartupBarWidthDip(
				startupMiniConfig.Experimental.Inkeys3.UI3.StartupPreview.CachedStartupBarWidthDipCompact.load(), true)
			: Inkeys::UI::StartupPreview::ResolveCachedStartupBarWidthDip(
				startupMiniConfig.Experimental.Inkeys3.UI3.StartupPreview.
				CachedStartupBarWidthDip);
		previewOptions.barZoom = startupMiniConfig.UI.Bar.Zoom2;
		previewOptions.dpi = startupDpi;
		const auto scaleBaseMode = static_cast<Inkeys::Display::UiScaleBaseMode>(
			startupMiniConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load());
		if (const auto taskbarMonitor = Inkeys::Display::QueryTaskbarMonitorInfo(primaryMonitor))
		{
			// Mini 的基准倍率和贴底线共用一次 Shell 采样，不依赖稍后完整枚举。
			previewOptions.dpi = taskbarMonitor->effectiveDpiX;
			previewOptions.uiBaseScale = Inkeys::Display::ResolveUiScaleBase(
				taskbarMonitor->effectiveDpiX, taskbarMonitor->taskbarThicknessPx, 0, 0,
				scaleBaseMode, startupSizeMetrics.barHeight, startupSizeMetrics.taskbarBasicQuantity);
			previewOptions.desktopDockLine = Inkeys::Display::ResolveDesktopBottomDockLine(*taskbarMonitor);
			monitorInfo.rcMonitor = taskbarMonitor->bounds;
			monitorInfo.rcWork = taskbarMonitor->workArea;
		}
		else previewOptions.uiBaseScale = Inkeys::Display::ResolveUiScaleBase(
			startupDpi, 0, 0, 0, scaleBaseMode, startupSizeMetrics.barHeight, startupSizeMetrics.taskbarBasicQuantity);
		previewOptions.monitorBounds = monitorInfo.rcMonitor;
		previewOptions.workArea = monitorInfo.rcWork;
		previewOptions.contentBounds = Inkeys::UI::StartupPreview::ResolveStartupPreviewBounds(
			previewOptions.monitorBounds, previewOptions.workArea,
			previewOptions.cachedWidthDip,
			startupSizeMetrics.barHeight,
			previewOptions.dpi, previewOptions.barZoom, startupPlacement, previewOptions.uiBaseScale,
			previewOptions.desktopDockLine, startupSizeMetrics.mainButtonSide);
		previewOptions.progress = &startupProgress;
		previewOptions.requestBarAlpha = [](std::uint8_t alpha)
			{ Inkeys::UI::Bar::RequestPresentationAlpha(alpha); };
		(void)Inkeys::Startup::Report(
			Inkeys::Startup::Milestone::PreviewGeometryReady);
		if (startupPreviewConfigured)
		{
			startupPreviewStarted = Inkeys::UI::StartupPreview::Start(previewOptions);
			if (!startupPreviewStarted)
			{
				// Preview 是可降级阶段；attempt 已有界结束后收敛可选权重，正式 Bar 保持 255。
				(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::PreviewOwnerReady);
				(void)Inkeys::Startup::Report(
					Inkeys::Startup::Milestone::PreviewRenderClientReady);
				(void)Inkeys::Startup::Report(
					Inkeys::Startup::Milestone::PreviewFirstFrameCommitted);
			}
		}
		if (startupPreviewSmokeRequested)
		{
			if (!startupPreviewStarted)
			{
				(void)WriteStartupPreviewSmokeReport(startupPreviewSmokePath, false,
					Inkeys::UI::StartupPreview::SnapshotDiagnostics(),
					Inkeys::UI::Bar::SnapshotPresentationAlphaDiagnostics());
				Inkeys::UI::RenderPipeline::Shutdown();
				return 3;
			}
			// 显式 smoke 模式短暂保留程序化首帧，供无输入截图验证。
			this_thread::sleep_for(chrono::milliseconds(1500));
		}
	}

	// 用户ID获取
	{
		userId = utf8ToUtf16(getDeviceGUID());
		if (userId.empty() || !isValidString(userId)) userId = L"Error";
	}
	// 日志服务初始化
	{
		// 唯一写线程与 Inkeys\Logs 会话文件；旧 log\ 目录不再读取、创建或清理。
		Inkeys::Log::SessionInfo logSession;
		logSession.rootPath = globalPath;
		logSession.editionDate = editionDate;
		logSession.editionVersion = editionVersion;
		logSession.buildTime = buildTime;
		// 项目 Debug 配置不定义 _DEBUG，构建类型以项目自己的 IDT_RELEASE 宏为准。
#ifdef IDT_RELEASE
		logSession.buildConfiguration = L"Release";
#else
		logSession.buildConfiguration = L"Dev";
#endif
		logSession.architecture = programArchitecture;
		logSession.targetArchitecture = targetArchitecture;
		logSession.osVersion = windowsEdition;
		logSession.userId = userId;
		logSession.launch = L"restart=" + to_wstring(LaunchState::restart) + L" warnTry=" + to_wstring(LaunchState::warnTry)
			+ L" crashTry=" + to_wstring(LaunchState::crashTry) + L" whiteboard=" + to_wstring(LaunchState::openWhiteboard)
			+ L" superTop=" + to_wstring(LaunchState::superTop);
		// 读取配置前暂用信息档；正式等级、通道与启动清理在配置读取后由 ApplyConfig 一次设置。
		logSession.threshold = Inkeys::Log::Threshold::Info;
		(void)Inkeys::Log::Start(logSession);

		// 诊断满缓冲时保留聚合，不能反过来阻塞渲染线程；被等级过滤属于有意不写，不视为丢弃。
		(void)Inkeys::UI::RenderPipeline::SetDiagnosticsSink(
			[](std::string_view message)
			{
				if (!Inkeys::Log::Enabled(Inkeys::Log::Level::Warn)) return true;
				return Inkeys::Log::TryWrite(Inkeys::Log::Level::Warn, Inkeys::Log::Module::UI3, std::nullopt, message);
			});
		Inkeys::Log::Info(Inkeys::Log::Module::Main, "日志开始记录 {} {}", utf16ToUtf8(editionDate), utf16ToUtf8(userId));

		if (LaunchState::crashTry) Inkeys::Log::Warn(Inkeys::Log::Module::Main, "发现程序先前发生过崩溃错误");
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::LoggingReady);
	}
	// DPI初始化
	{
		// 进程 awareness 已在 T0 后、任何 HWND/Display 前确定；此处保留原启动进度槽。

		Inkeys::Log::Info(Inkeys::Log::Module::Main, "DPI初始化完成");
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::LegacySurfaceReady);
	}
	// COM初始化
	HANDLE hActCtx = INVALID_HANDLE_VALUE;
	ULONG_PTR ulCookie = 0;
	bool actCtxActivated = false;
	HMODULE pptComModule = nullptr;
	const HRESULT comInitializeResult = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	const bool isolatedComFailure = Inkeys::Shutdown::IsAuthorizedStartupFailure(
		Inkeys::Shutdown::StartupFailureSite::Com);
	if (!isolatedComFailure && (SUCCEEDED(comInitializeResult) || comInitializeResult == RPC_E_CHANGED_MODE))
		ReportStartupMilestoneForManualTest(Inkeys::Startup::Milestone::ComReady);
	else
	{
		if (isolatedComFailure) Inkeys::Shutdown::PublishAuthorizedStartupFailure(
			Inkeys::Shutdown::StartupFailureSite::Com, 0xD004u, comInitializeResult);
		PublishFatalStartupFailure(0xD004u,
			L"COM 运行环境初始化失败，程序无法继续启动。");
		if (isolatedComFailure && SUCCEEDED(comInitializeResult)) CoUninitialize();
		Inkeys::UI::RenderPipeline::Shutdown();
		return 1;
	}

	// 显示器信息初始化
	{
		if (!(displayInitializedBeforeMini ? earlyDisplayInitializeSucceeded
			: Inkeys::Display::Initialize()))
			Inkeys::Log::Warn(Inkeys::Log::Module::Main, "显示器枚举失败，使用兼容回退信息");
		const auto displaySnapshot = Inkeys::Display::GetSnapshot();
		if (displaySnapshot && displaySnapshot->monitors.size() > 1)
			Inkeys::Log::Info(Inkeys::Log::Module::Main, "拥有多个显示器");
		Inkeys::Log::Info(Inkeys::Log::Module::Main, "显示器信息初始化完成");
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::DisplayReady);
	}

	// 配置信息初始化
	{
		// 读取配置
		{
		#pragma region 新配置 Test

			config.ReadAll(); // 是否失败不重要（失败的情况可能是首次启动软件，导致配置文件尚未创建）
			// 语言与更新架构的缺省依赖运行环境，仅在配置尚未确定时补齐。
			if (config.Application.Language == -1)
				config.Application.Language = Inkeys::Localization::IndexForSystemLanguage(GetUserDefaultUILanguage());
			{
				const auto updateTarget = config.GetUpdateTarget();
				if (updateTarget.architecture.empty())
				{
					std::string architecture = utf16ToUtf8(programArchitecture);
					if (architecture == "arm64ec") architecture = "arm64";
					config.SetUpdateArchitecture(std::move(architecture));
				}
				else if (updateTarget.architecture != "win32" && updateTarget.architecture != "win64"
					&& updateTarget.architecture != "arm64")
					config.SetUpdateArchitecture("win32");
			}
			Inkeys::UI::RenderPipeline::SetFrameRate(config.UI.FrameRate);
			// 偏好在 Host 创建绘制线程前发布；后续每笔锁存，启动预览不改变画布参数。
			Inkeys::Drawing::Draw3::ProductHost().SetGeneralDrawingOptions(
				config.Drawing.MultiTouchEnabled, config.Drawing.InkPredictionMode.load());
			const auto& multiTouchTools = config.Drawing.MultiTouchTools;
			Inkeys::Drawing::Draw3::ProductHost().SetMultiTouchToolOptions(multiTouchTools.Pen.load(),
				multiTouchTools.Highlighter.load(), multiTouchTools.Eraser.load(), multiTouchTools.Shape.load());
			const auto& liveTaper = config.Drawing.LiveTaper;
			Inkeys::Drawing::Draw3::ProductHost().SetLiveTaperOptions(
				liveTaper.Enabled.load(), liveTaper.Mouse.load(), liveTaper.Touch.load(), liveTaper.Pen.load());
			const auto& panInertia = config.Drawing.Whiteboard.PanInertia;
			Inkeys::Drawing::Draw3::ProductHost().SetCanvasPanInertiaOptions({
				panInertia.Enabled.load(), panInertia.Mouse.load(), panInertia.Touchpad.load(),
				panInertia.Touch.load(), panInertia.Pen.load(), panInertia.PenTail.load() });
			const auto& laser = config.Drawing.Laser;
			const auto& particles = config.Drawing.Particles;
			Inkeys::Drawing::Draw3::ProductHost().SetLaserOptions(laser.MultiTouchEnabled.load(), {
				particles.Enabled.load(), particles.Direction.load() == 1, particles.LaserTrail.load(),
				particles.LaserDissolve.load(), particles.ClearDissolve.load(), laser.ClickWaveEnabled.load(),
				static_cast<uint32_t>(particles.Limit.load()) });
			Inkeys::Drawing::Draw3::ProductHost().SetDevicePerformanceRecording(
				config.Drawing.DevicePerformanceRecording);
			InitializeEraserInputPreferences();
			Inkeys::Drawing::Draw3::ProductHost().SetPalmEraserOptions(PalmEraserPreferencesSnapshot());
			// 画布调试开关来自配置；可视化位启动时恒为未选中。
			PublishCanvasDebugOptions();
			Inkeys::Drawing::Draw3::ProductHost().SetHapticPreferences(
				config.Drawing.Haptics.Drawing, config.Drawing.Haptics.Buttons);
			Inkeys::Drawing::Draw3::ProductHost().SetInterruptedStrokeReconnectEnabled(
				config.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnect);
			Inkeys::Drawing::Draw3::ProductHost().SetInterruptedStrokeReconnectDevices(
				config.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectTouch,
				config.Experimental.Inkeys3.Draw3.InterruptedStrokeReconnectPenTail);
			{
				// 面积辅助是持久化实验选项，正式构建也恢复；控制台诊断仍独立控制。
				auto& host = Inkeys::Drawing::Draw3::ProductHost();
				auto options = host.EraserDevelopmentOptions();
				options.touchContactAreaAssistance =
					config.Experimental.Inkeys3.Draw3.TouchContactAreaAssistance;
				host.SetEraserDevelopmentOptions(options);
			}
			pptComConsoleOutputEnabled =
				config.Experimental.Inkeys3.ConsoleOutput.PptCOM;
		#ifndef IDT_RELEASE
			// 单次 Win7 采集只覆盖局部诊断开关，不写入持久化配置。
			wchar_t win7DiagnosticsValue[2]{};
			const bool win7DiagnosticsEnabled =
				GetEnvironmentVariableW(L"INKEYS_DRAW3_WIN7_DIAGNOSTICS",
					win7DiagnosticsValue, 2) == 1 && win7DiagnosticsValue[0] == L'1';
		#else
			const bool win7DiagnosticsEnabled = false;
		#endif
			draw3ConsoleOutputEnabled =
				config.Experimental.Inkeys3.ConsoleOutput.Draw3 || win7DiagnosticsEnabled;
			Inkeys::Drawing::Draw3::SetStartupEnvironmentDiagnosticsEnabled(
				draw3ConsoleOutputEnabled);
			touchAreaConsoleOutputEnabled =
				config.Experimental.Inkeys3.ConsoleOutput.TouchArea;
			cursorConsoleOutputEnabled =
				config.Experimental.Inkeys3.ConsoleOutput.Cursor || win7DiagnosticsEnabled;
		#ifndef IDT_RELEASE
			shapeRecognitionConsoleOutputEnabled =
				config.Experimental.Inkeys3.ConsoleOutput.ShapeRecognition;
		#endif
			canvasPanConsoleOutputEnabled = config.Experimental.Inkeys3.ConsoleOutput.CanvasPan;
			Inkeys::Drawing::Draw3::HapticDiagnostics::SetEnabled(
				config.Experimental.Inkeys3.ConsoleOutput.Haptics);
			{
				// 8 个调试开关不再分配控制台，改为日志调试通道；须在设备初始化前设置，避免遗漏显示/EDID 与 TouchAreaDevice 启动信息。
				using Inkeys::Log::Channel;
				std::uint32_t channelMask = 0;
				const auto addChannel = [&channelMask](bool enabled, Channel channel)
					{
						if (enabled) channelMask |= 1u << static_cast<std::uint32_t>(channel);
					};
				addChannel(touchAreaConsoleOutputEnabled, Channel::TouchArea);
				addChannel(pptComConsoleOutputEnabled, Channel::PptCOM);
				addChannel(draw3ConsoleOutputEnabled, Channel::Draw3);
				addChannel(Inkeys::Drawing::Draw3::HapticDiagnostics::Enabled(), Channel::Haptics);
				addChannel(cursorConsoleOutputEnabled, Channel::Cursor);
				addChannel(canvasPanConsoleOutputEnabled, Channel::CanvasPan);
				addChannel(config.Experimental.Inkeys3.ConsoleOutput.ContactArea, Channel::ContactArea);
				addChannel(config.Experimental.Inkeys3.ConsoleOutput.InputTrace, Channel::InputTrace);
				// 等级与清理参数来自配置（读取失败时为 schema 默认：信息 / 7 天 / 无限制）；启动清理在此之后才执行。
				const auto& logging = config.Application.Logging;
				Inkeys::Log::ApplyConfig(static_cast<Inkeys::Log::Threshold>((std::clamp)(logging.Threshold.load(), 0, 4)),
					logging.RetentionDays.load(), logging.MaxSizeMB.load(), channelMask);
			}
			(void)draw3DiagnosticOutput.Start(Inkeys::Drawing::Draw3::DiagnosticOutput::Mode::Log);
		#ifndef IDT_RELEASE
			// 识别数据集写标准输出，供 PowerShell 重定向采集；不再为它分配控制台。
			Inkeys::Drawing::Draw3::SetShapeRecognitionDiagnosticsEnabled(
				shapeRecognitionConsoleOutputEnabled);
		#endif
			if (win7DiagnosticsEnabled)
				Inkeys::Log::Trace(Inkeys::Log::Channel::Draw3, Inkeys::Log::Module::Draw3, Inkeys::Log::Level::Info,
					"[Draw3Win7Diagnostics] enabled=1 draw3=1 cursor=1");
			Inkeys::Drawing::Draw3::SetCursorDiagnosticsEnabled(
				cursorConsoleOutputEnabled);
			Inkeys::Drawing::Draw3::SetCanvasPanDiagnosticsEnabled(canvasPanConsoleOutputEnabled);
			if (touchAreaConsoleOutputEnabled)
			{
				auto& host = Inkeys::Drawing::Draw3::ProductHost();
				auto options = host.EraserDevelopmentOptions();
				options.touchAreaTrace = true;
				host.SetEraserDevelopmentOptions(options);
			}
			double animationSpeedRate = static_cast<double>(
				config.Experimental.Inkeys3.UI3.Animation.SpeedRate);
			animationSpeedRate = isfinite(animationSpeedRate)
				? clamp(animationSpeedRate, 0.1, 5.0) : 1.0;
			config.Experimental.Inkeys3.UI3.Animation.SpeedRate = animationSpeedRate;
			const int themeMode = Inkeys::NormalizeThemeMode(
				config.Experimental.Inkeys3.UI3.ThemeMode);
			// 非法或旧配置统一收敛到可持久化的深色模式 1。
			config.Experimental.Inkeys3.UI3.ThemeMode = themeMode;
			// 常驻透明度：背景 0 跟随主题默认，其余与内容一起收敛到 30~100。
			const int backgroundOpacity = Inkeys::NormalizeResidentBackgroundOpacity(
				config.Experimental.Inkeys3.UI3.BackgroundOpacity);
			const int contentOpacity = Inkeys::NormalizeResidentContentOpacity(
				config.Experimental.Inkeys3.UI3.ContentOpacity);
			config.Experimental.Inkeys3.UI3.BackgroundOpacity = backgroundOpacity;
			config.Experimental.Inkeys3.UI3.ContentOpacity = contentOpacity;
			// 界面尺寸只保留 0/1；必须在 Bar 与翻页控件初始化前发布，首帧即按所选尺寸构建。
			const int sizeMode = static_cast<int>(NormalizeBarSizeMode(
				config.Experimental.Inkeys3.UI3.SizeMode));
			config.Experimental.Inkeys3.UI3.SizeMode = sizeMode;
			if (!config.Write())
				Inkeys::Log::Warn(Inkeys::Log::Module::Config, "main.json 写回失败，保留现存配置文件");
			Inkeys::UI::Bar::SetThemeMode(themeMode);
			Inkeys::UI::Bar::SetSizeMode(sizeMode);
			Inkeys::UI::Bar::SetResidentOpacity(backgroundOpacity, contentOpacity);
			Inkeys::UI::Bar::SetAnimationOptions(
				static_cast<bool>(config.Experimental.Inkeys3.UI3.Animation.Enable),
				animationSpeedRate);
			Inkeys::UI::Bar::SetEdgeLightingOptions(
				config.Experimental.Inkeys3.UI3.EdgeLighting.Enable,
				config.Experimental.Inkeys3.UI3.EdgeLighting.Dynamic);
			Inkeys::UI::Bar::SetDebugOptions(
				config.Experimental.Inkeys3.UI3.Debug.Enable,
				config.Experimental.Inkeys3.UI3.Debug.ShowFrameRate);
			// PPT 五窗复用 UI3 脏区诊断开关，但按设计不显示帧率。
			Inkeys::UI::Ppt::SetDebugEnabled(
				config.Experimental.Inkeys3.UI3.Debug.Enable);

			configOnce = Inkeys::config;

		#pragma endregion

			// 显示快照已就绪；恢复偏好和迁移必须先于配置清理及首笔准入。
			Inkeys::Business::PenWidth::Context penWidthStartupContext;
			penWidthStartupContext.paintDevice = config.Drawing.PaintDevice;
			if (const auto display = Inkeys::Display::GetSnapshot())
			{
				penWidthStartupContext.revision = display->generation;
				if (const auto* target = display->Primary())
				{
					penWidthStartupContext.effectiveDpi = target->effectiveDpiX;
					penWidthStartupContext.pixelWidth = target->pixelWidth;
					penWidthStartupContext.pixelHeight = target->pixelHeight;
				}
			}
			InitializePenWidthPreferences(penWidthStartupContext);
			{
				auto& status = config.Experimental.Inkeys3.UI3.StatusIndicator;
				Inkeys::UI::Bar::SetStatusIndicatorOptions(status.Enable, status.PptSlideshow,
					status.SuperTop, status.NewVersion);
			}
		}

		// 初次读取配置后的操作
		{
			// 开机自启设定
			{
				if (!isolatedStartupFailure)
				{
					bool isStartUp = QueryStartupState(GetCurrentExePath(), L"$Inkeys");
					const bool startUp = config.Application.StartUp;
					if (isStartUp != startUp) SetStartupState(startUp, GetCurrentExePath(), L"$Inkeys");
				}
			}
			// 崩溃选项设定
			if (!isolatedStartupFailure)
				CrashHandler::SetFlag(config.Application.TeachingSafetyMode);
		}
		// 配置修正
		{
			if (SuperTopFailSignal)
			{
				config.PlugIn.SuperTop.Enable = false;
				(void)config.Write();
			}
		}

		// 非法语言值回退英语。
		if (!Inkeys::Localization::IsValidIndex(config.Application.Language))
			config.Application.Language = 0;

		// 更新通道在完整配置读取后才确定，因此不进入会话头而记在此处。
		Inkeys::Log::Info(Inkeys::Log::Module::Config, "配置信息初始化完成 channel={}", config.GetUpdateTarget().channel);
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::FullConfigReady);
	}
	// GPU 调度档位与电源节流：早于 Draw3 首帧应用，避免画布先以后台优先级运行；失败只记日志，不影响启动。
	(void)Inkeys::Helper::ApplyProcessScheduling(
		Inkeys::Helper::NormalizeGpuSchedulingTier(config.Experimental.Inkeys3.Draw3.GpuSchedulingPriority.load()),
		config.Experimental.Inkeys3.Draw3.DisablePowerThrottling.load());
	// 显示快照同时更新旧绘图尺度和形状编辑层的显示器工作区。
	displaySubscription = Inkeys::Display::Subscribe([](Inkeys::Display::SnapshotPtr snapshot)
		{
			Inkeys::Drawing::Draw3::RequestShapeEditorRefresh();
			const auto* monitor = snapshot ? snapshot->Primary() : nullptr;
			if (!monitor)
			{
				drawingScale = 1.0F;
				stopTimingError = 5;
				return;
			}
			drawingScale = min(static_cast<float>(monitor->pixelWidth) / 1920.0F,
				static_cast<float>(monitor->pixelHeight) / 1080.0F);
			if (Inkeys::config.Drawing.PaintDevice == 1 || !monitor->physicalSize.available)
				stopTimingError = 5;
			else
				stopTimingError = min(0.3F * static_cast<float>(monitor->pixelWidth) /
					static_cast<float>(monitor->physicalSize.widthCm),
					0.5F * static_cast<float>(monitor->pixelHeight) /
					static_cast<float>(monitor->physicalSize.heightCm));
		});
	// I18N初始化
	{
		// 默认以 zh-CN 作为完整兜底语言，再叠加配置指定的语言
		I18n::load(1, L"JSON", Inkeys::Localization::LocaleForIndex(config.Application.Language).code);

		Inkeys::Log::Info(Inkeys::Log::Module::Main, "I18N初始化完成");
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::I18nReady);
	}
	// 插件初始化
	{
		if (hasSuperTop) Inkeys::UI::Bar::PublishSuperTopStatusIndicator();
		// 桌面快捷方式初始化
		if (!isolatedStartupFailure) shortcutAssistant.SetShortcut();
		// 启动 DesktopDrawpadBlocker
		if (!isolatedStartupFailure) StartDesktopDrawpadBlocker();
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::PluginsReady);
	}

	// COM 清单加载
	{
		DWORD pptComFailureError = ERROR_SUCCESS;
		bool pptComFailureObserved = false;
		auto RecordPptComFailure = [&](DWORD error) noexcept
			{
				if (pptComFailureObserved) return;
				pptComFailureObserved = true;
				pptComFailureError = error;
				// 已知不能继续启动后先建立监督；异步文件日志可能阻塞。
				SetOffSignal(1);
			};
		//PptCOM 组件加载
		{
			const std::wstring pptComPath = globalPath + L"PptCOM.dll";
			const HANDLE verifiedPptCom = EnsureVerifiedEmbeddedResourceFile(
				pptComPath, L"DLL", MAKEINTRESOURCE(222));
			if (verifiedPptCom == INVALID_HANDLE_VALUE)
			{
				// 资源助手不承诺保留LastError；用通用失败码，避免记录陈旧的系统错误。
				RecordPptComFailure(ERROR_GEN_FAILURE);
				Inkeys::Log::Error(Inkeys::Log::Module::PptCOM, "PptCOM.dll 验证或原子发布失败，拒绝加载");
			}

			ACTCTX actCtx = { 0 };
			actCtx.cbSize = sizeof(actCtx);
			actCtx.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID | ACTCTX_FLAG_HMODULE_VALID;
			actCtx.lpResourceName = MAKEINTRESOURCE(221);
			actCtx.hModule = GetModuleHandle(NULL);

			if (verifiedPptCom != INVALID_HANDLE_VALUE)
			{
				hActCtx = CreateActCtx(&actCtx);
				if (hActCtx == INVALID_HANDLE_VALUE) RecordPptComFailure(GetLastError());
			}
			if (hActCtx != INVALID_HANDLE_VALUE)
			{
				actCtxActivated = ActivateActCtx(hActCtx, &ulCookie) != FALSE;
				if (!actCtxActivated) RecordPptComFailure(GetLastError());
			}
			if (actCtxActivated)
			{
				pptComModule = LoadLibraryW(pptComPath.c_str());
				if (!pptComModule) RecordPptComFailure(GetLastError());
			}
			if (verifiedPptCom != INVALID_HANDLE_VALUE)
				CloseHandle(verifiedPptCom);
		}
		const bool isolatedPptComFailure = Inkeys::Shutdown::IsAuthorizedStartupFailure(
			Inkeys::Shutdown::StartupFailureSite::PptCom);
		if (!actCtxActivated || !pptComModule || isolatedPptComFailure)
		{
			// 先记录真实初始化结果；测试合成fatal的通用错误不能冒充DLL/activation原结果。
			const HRESULT actualPptComResult = actCtxActivated && pptComModule
				? S_OK : HRESULT_FROM_WIN32(pptComFailureObserved
					? pptComFailureError : ERROR_GEN_FAILURE);
			if (!pptComFailureObserved) RecordPptComFailure(ERROR_GEN_FAILURE);
			const DWORD originalError = pptComFailureError;
			if (isolatedPptComFailure)
			{
				Inkeys::Shutdown::PublishAuthorizedStartupFailure(
					Inkeys::Shutdown::StartupFailureSite::PptCom, 0xD005u, actualPptComResult);
				Inkeys::Shutdown::HoldAuthorizedStartupBoundary(0xD005u, 2);
			}
			Inkeys::Log::Critical(Inkeys::Log::Module::PptCOM, "PptCOM activation 初始化失败, error={}",
				static_cast<unsigned long>(originalError));
			PublishFatalStartupFailure(0xD005u,
				L"PptCOM 组件初始化失败，程序无法继续启动。");
			if (pptComModule) FreeLibrary(pptComModule);
			if (actCtxActivated) DeactivateActCtx(0, ulCookie);
			if (hActCtx != INVALID_HANDLE_VALUE) ReleaseActCtx(hActCtx);
			if (SUCCEEDED(comInitializeResult)) CoUninitialize();
			Inkeys::UI::RenderPipeline::Shutdown();
			return 1;
		}

		Inkeys::Log::Info(Inkeys::Log::Module::Main, "COM初始化完成");
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::PptComReady);
	}
#if defined(INKEYS_ENABLE_UI3_PRESENTATION_HARNESS) && INKEYS_ENABLE_UI3_PRESENTATION_HARNESS
	if (!RunStartupPreviewRetryFailureForManualTest())
	{
		// 此处 PptCOM 已激活；与真实初始化失败保持同样的资源清理边界。
		if (pptComModule) FreeLibrary(pptComModule);
		if (actCtxActivated) DeactivateActCtx(0, ulCookie);
		if (hActCtx != INVALID_HANDLE_VALUE) ReleaseActCtx(hActCtx);
		if (SUCCEEDED(comInitializeResult)) CoUninitialize();
		Inkeys::UI::RenderPipeline::Shutdown();
		return 1;
	}
#endif
	// 自动更新初始化
	{
	#ifdef IDT_RELEASE
		if (!isolatedStartupFailure) thread(AutomaticUpdate).detach();
	#endif
	}

	// 界面绘图库初始化
	{
		HRESULT hr = Inkeys::UI::RenderPipeline::Initialize();
		if (FAILED(hr))
		{
			SetOffSignal(1);
			Inkeys::Log::Critical(Inkeys::Log::Module::Main, "界面绘图库初始化失败, hr=0x{:08X}", static_cast<unsigned int>(hr));
			PublishFatalStartupFailure(0xD002u, RenderPipelineStartupFailureMessage);
			return 0;
		}
		if (hr == S_OK)
		{
			ReportStartupMilestoneForManualTest(
				Inkeys::Startup::Milestone::RenderFactoriesReady);
			ReportStartupMilestoneForManualTest(
				Inkeys::Startup::Milestone::RenderDeviceReady);
			ReportStartupMilestoneForManualTest(
				Inkeys::Startup::Milestone::RenderSchedulerReady);
		}

		Inkeys::Log::Info(Inkeys::Log::Module::Main, "界面绘图库初始化完成");
	}
	// 字体初始化
	{
		{
			vector<UINT> fontResourceIDs;
			fontResourceIDs.emplace_back(IDR_TTF1); // HarmonyOS Sans SC
			fontResourceIDs.emplace_back(IDR_TTF7); // HarmonyOS Sans SC Bold
			fontResourceIDs.emplace_back(IDR_TTF3); // HarmonyOS Sans TC
			fontResourceIDs.emplace_back(IDR_TTF8); // HarmonyOS Sans TC Bold
			fontResourceIDs.emplace_back(IDR_NOTO_JP_REGULAR);
			fontResourceIDs.emplace_back(IDR_NOTO_JP_BOLD);
			fontResourceIDs.emplace_back(IDR_NOTO_KR_REGULAR);
			fontResourceIDs.emplace_back(IDR_NOTO_KR_BOLD);

			IdtFontFileLoader::IsLoaderInitialized();
			IdtFontCollectionLoader::IsLoaderInitialized();

			const HRESULT fontHr = Inkeys::UI::RenderPipeline::InitializeFontCollection(
				IdtFontFileLoader::GetLoader(),
				IdtFontCollectionLoader::GetLoader(), fontResourceIDs);
			const bool isolatedFontFailure = Inkeys::Shutdown::IsAuthorizedStartupFailure(
				Inkeys::Shutdown::StartupFailureSite::Font);
			if (FAILED(fontHr) || isolatedFontFailure)
			{
				SetOffSignal(1);
				if (isolatedFontFailure)
				{
					Inkeys::Shutdown::PublishAuthorizedStartupFailure(
						Inkeys::Shutdown::StartupFailureSite::Font, 0xD003u, fontHr);
					Inkeys::Shutdown::HoldAuthorizedStartupBoundary(0xD003u, 2);
				}
				Inkeys::Log::Critical(Inkeys::Log::Module::Main,
					"UI 字体集合初始化失败, hr=0x{:08X}",
					static_cast<unsigned int>(fontHr));
				PublishFatalStartupFailure(0xD003u,
					L"UI 字体资源初始化失败，程序无法继续启动。");
				Inkeys::UI::RenderPipeline::Shutdown();
				return 0;
			}

			// ----- 开始诊断代码 -----
			/*if (auto dWriteFontCollection = Inkeys::UI::RenderPipeline::FontCollection())
			{
				UINT32 familyCount = dWriteFontCollection->GetFontFamilyCount();
				wchar_t buffer[256];
				swprintf_s(buffer, L"诊断：找到 %u 个字体家族。\n", familyCount);
				Testw(buffer);

				for (UINT32 i = 0; i < familyCount; ++i)
				{
					ComPtr<IDWriteFontFamily> fontFamily;
					HRESULT hr = dWriteFontCollection->GetFontFamily(i, &fontFamily);
					if (FAILED(hr)) continue;

					// 获取家族名
					ComPtr<IDWriteLocalizedStrings> familyNames;
					hr = fontFamily->GetFamilyNames(&familyNames);
					if (FAILED(hr)) continue;

					UINT32 index = 0;
					BOOL exists = false;
					hr = familyNames->FindLocaleName(L"en-us", &index, &exists);
					if (FAILED(hr) || !exists) index = 0;

					UINT32 length = 0;
					hr = familyNames->GetStringLength(index, &length);
					if (FAILED(hr)) continue;

					std::wstring name(length + 1, L'\0');
					hr = familyNames->GetString(index, &name[0], length + 1);
					if (FAILED(hr)) continue;

					swprintf_s(buffer, L"字体家族 %u 的名称是: \"%s\"\n", i, name.c_str());
					Testw(buffer);

					// ==== 检测家族内的字体字重 ====
					UINT32 fontCount = fontFamily->GetFontCount();
					for (UINT32 j = 0; j < fontCount; ++j)
					{
						ComPtr<IDWriteFont> font;
						hr = fontFamily->GetFont(j, &font);
						if (FAILED(hr)) continue;

						DWRITE_FONT_WEIGHT weight = font->GetWeight();
						DWRITE_FONT_STYLE  style = font->GetStyle();
						DWRITE_FONT_STRETCH stretch = font->GetStretch();

						swprintf_s(buffer, L"  样式 %u: Weight=%u, Style=%u, Stretch=%u\n",
							j, weight, style, stretch);
						Testw(buffer);
					}
				}
			}*/
		}

		Inkeys::Log::Info(Inkeys::Log::Module::Main, "字体初始化完成");
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::FontsReady);
	}

	// 窗口
	{
		wstring ClassName;
		if (userId == L"Error") ClassName = L"Inkeys";
		else ClassName = userId;

		// 窗口创建完成后处理的
		auto disableGestureFuc = [&](HWND hWnd) -> void
			{
				Inkeys::Gesture::DisableEdgeGestures(hWnd, true);
			};
		auto touchRegisterFuc = [disableGestureFuc](const char* role)
			{
				return [disableGestureFuc,role](HWND hWnd)
				{
					// 保留原有单次注册与 flags；GLE 必须在任何诊断查询之前取得。
					const BOOL registered=RegisterTouchWindow(hWnd,0);
					const DWORD registrationError=registered?ERROR_SUCCESS:GetLastError();
					Inkeys::Input::UiPointer::Diagnostics::TouchRegistration(role,hWnd,0,registered,registrationError);
					disableGestureFuc(hWnd);
				};
			};

		SettingWindowBegin();

		const DWORD overlayStyle = WS_POPUP | WS_CLIPCHILDREN;
		const DWORD overlayExStyle = WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
		const auto displaySnapshot = Inkeys::Display::GetSnapshot();
		const auto* primaryMonitor = displaySnapshot ? displaySnapshot->Primary() : nullptr;
		const int overlayWidth = primaryMonitor ? primaryMonitor->pixelWidth : GetSystemMetrics(SM_CXSCREEN);
		const int overlayHeight = primaryMonitor ? primaryMonitor->pixelHeight : GetSystemMetrics(SM_CYSCREEN);
		HICON applicationIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_ICON1));
		std::vector<Inkeys::Window::WindowSpec> windowSpecs;
		auto createdDrawpadHwnd = std::make_shared<std::atomic<HWND>>(nullptr);
		const auto& draw3Config = configOnce.Experimental.Inkeys3.Draw3;
		using PresentationPreference = Inkeys::Draw3PresentationPreference;
		using HostMode = Inkeys::Drawing::Draw3::HostPresentationMode;
		const auto presentationPreference = static_cast<PresentationPreference>(draw3Config.PresentationMode.load());
		HostMode preferredMode = HostMode::Automatic;
		switch (presentationPreference)
		{
		case PresentationPreference::DirectComposition: preferredMode = HostMode::DirectCompositionVisualTree; break;
		case PresentationPreference::Win7Dwm: preferredMode = HostMode::DwmBlurBehind; break;
		case PresentationPreference::Ulw: preferredMode = HostMode::UlwDirtyRect; break;
		default: break;
		}
		// 仅 DComp 路径在创建 HWND 前申请 NOREDIRECTIONBITMAP，Win7Dwm 需要普通重定向窗口。
		const bool preferDraw3DirectComposition =
			(preferredMode == HostMode::Automatic || preferredMode == HostMode::DirectCompositionVisualTree) &&
			Inkeys::Drawing::Draw3::ShouldPreconfigureNoRedirectionBitmap();

		// 放大窗口固定保留 1 像素，不再读取已废弃的 AvoidFullScreen 配置。
		Inkeys::Window::WindowSpec magnifierHost;
		magnifierHost.role = Inkeys::Window::WindowRole::MagnifierHost;
		magnifierHost.className = L"Inkeys6;" + ClassName;
		magnifierHost.title = L"Inkeys6 MagnifierHostWindow";
		magnifierHost.width = GetSystemMetrics(SM_CXSCREEN);
		magnifierHost.height = GetSystemMetrics(SM_CYSCREEN) - 1;
		magnifierHost.style = WS_POPUP | WS_CLIPCHILDREN;
		magnifierHost.exStyle = overlayExStyle;
		magnifierHost.windowProc = MagnifierHostWindowWndProc;
		magnifierHost.optional = true;
		magnifierHost.bindMessages = false;
		magnifierHost.beforeCreate = PrepareMagnifierWindow;
		magnifierHost.created = MagnifierHostCreated;
		magnifierHost.destroyed = ShutdownMagnifierWindow;
		windowSpecs.push_back(std::move(magnifierHost));

		Inkeys::Window::WindowSpec magnifierChildSpec;
		magnifierChildSpec.role = Inkeys::Window::WindowRole::MagnifierChild;
		magnifierChildSpec.className = WC_MAGNIFIER;
		magnifierChildSpec.title = L"Inkeys Screen Magnifier";
		magnifierChildSpec.width = GetSystemMetrics(SM_CXSCREEN);
		magnifierChildSpec.height = GetSystemMetrics(SM_CYSCREEN) - 1;
		magnifierChildSpec.style = WS_CHILD | WS_VISIBLE | MS_CLIPAROUNDCURSOR;
		magnifierChildSpec.exStyle = WS_EX_NOACTIVATE;
		magnifierChildSpec.optional = true;
		magnifierChildSpec.bindMessages = false;
		magnifierChildSpec.created = MagnifierChildCreated;
		windowSpecs.push_back(std::move(magnifierChildSpec));

		auto AddOverlayWindow = [&](Inkeys::Window::WindowRole role, const wchar_t* suffix,
			const wchar_t* title, WNDPROC proc, DWORD extraStyle, const function<void(HWND)>& created)
			{
				Inkeys::Window::WindowSpec spec;
				spec.role = role;
				spec.className = wstring(suffix) + ClassName;
				spec.title = title;
				spec.width = overlayWidth;
				spec.height = overlayHeight;
				spec.style = overlayStyle;
				spec.exStyle = overlayExStyle | extraStyle;
				if (role == Inkeys::Window::WindowRole::DrawpadPresentation)
				{
					// 选择态仅用此窗口 ULW 呈现；固定透明样式不能随模式切换。
					spec.exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT |
						WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
					spec.bindMessages = false;
				}
				else if (role == Inkeys::Window::WindowRole::Drawpad)
				{
					spec.pptPresentationActive = &Inkeys::UI::Bar::PptPresentationActive;
					// DComp 的不可变样式只在能力探测通过时预置；否则创建可用于 ULW 的 HWND。
					spec.exStyle &= ~(WS_EX_LAYERED | WS_EX_TRANSPARENT);
					if (preferDraw3DirectComposition)
						spec.exStyle |= WS_EX_NOREDIRECTIONBITMAP;
				}

				spec.windowProc = proc;
				spec.created = [created,role](HWND hwnd)
				{
					if(created)created(hwnd);
					// Window Service 已登记 HWND，且原回调已注册 WM_TOUCH 后再接入五窗路由。
					if(role==Inkeys::Window::WindowRole::Bar)Inkeys::UI::Bar::RegisterNativeTouchInput(hwnd);
					else if(role>=Inkeys::Window::WindowRole::PptBottomLeft&&role<=Inkeys::Window::WindowRole::PptMiddleRight)
						Inkeys::UI::PageControl::RegisterNativeTouchInput(static_cast<std::size_t>(role)-static_cast<std::size_t>(Inkeys::Window::WindowRole::PptBottomLeft),hwnd);
				};
				if (role >= Inkeys::Window::WindowRole::PptBottomLeft &&
					role <= Inkeys::Window::WindowRole::PptMiddleRight)
				{
					// 底部共享窗预留白板 2x2 形态容量，透明区由 PageControl 穿透命中。
					spec.width = role <= Inkeys::Window::WindowRole::PptBottomRight
						? 230 : 43;
					spec.height = role <= Inkeys::Window::WindowRole::PptBottomRight
						? 80 : 165;
					spec.bindMessages = false;
				}
				else if (role == Inkeys::Window::WindowRole::Bar)
				{
					// Bar 的 HWND 会动态改变，鼠标坐标必须在入队时固化到布局空间。
					spec.messageCallback = [](HWND hwnd, UINT message,
						WPARAM wParam, LPARAM lParam)
						{
							return Inkeys::UI::Bar::QueueWindowMessageInLayoutSpace(
								hwnd, message, wParam, lParam);
						};
				}
				windowSpecs.push_back(std::move(spec));
			};
		// 这里只登记模板，首次 Ensure 才由 overlay owner 创建独立白板。
		Inkeys::Window::WindowSpec whiteboardSpec;
		whiteboardSpec.role = Inkeys::Window::WindowRole::Whiteboard;
		whiteboardSpec.className = L"Inkeys.Whiteboard;" + ClassName;
		whiteboardSpec.title = IW(I18nKey.UI.Bar.MainButtons.WhiteboardWindowTitle);
		whiteboardSpec.largeIcon = whiteboardSpec.smallIcon = applicationIcon;
		whiteboardSpec.windowProc = Inkeys::Drawing::Draw3::EnvironmentTargetMsgCallback;
		whiteboardSpec.whiteboardIntent = [](Inkeys::Window::WhiteboardIntentEvent event)
		{
			using Inkeys::Window::WhiteboardIntent;
			if (event.intent == WhiteboardIntent::Close) NotifyWhiteboardWindowCloseRequested();
			else NotifyWhiteboardWindowViewRequested(event.intent == WhiteboardIntent::Minimize);
		};
		whiteboardSpec.whiteboardCursor = [](Inkeys::Window::WhiteboardPointer, bool dragging)
		{
			using Inkeys::Drawing::Draw3::CursorPresentation;
			using Inkeys::Window::WhiteboardCursor;
			// 输入来源由 Draw3 发布，窗口线程补充当前鼠标捕获状态。
			switch (Inkeys::Drawing::Draw3::QueryProductCursorPresentation(dragging))
			{
			case CursorPresentation::Canvas: return WhiteboardCursor::CanvasCursor;
			case CursorPresentation::SystemHandOpen: return WhiteboardCursor::SystemHandOpen;
			case CursorPresentation::SystemHandGrab: return WhiteboardCursor::SystemHandGrab;
			case CursorPresentation::SystemDefault: return WhiteboardCursor::SystemDefault;
			default: return WhiteboardCursor::None;
			}
		};
		windowSpecs.push_back(std::move(whiteboardSpec));
		AddOverlayWindow(Inkeys::Window::WindowRole::DrawpadPresentation,
			L"Inkeys2.Presentation;", L"Inkeys DrawpadPresentationWindow",
			DefWindowProcW, 0, {});
		AddOverlayWindow(Inkeys::Window::WindowRole::Drawpad, L"Inkeys2;", L"Inkeys DrawpadWindow",
			[](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT
			{
				// S4a 的活动目标仍是 Drawpad。将既有工具变化唤醒也投递给按需创建的白板。
				const auto result = DrawpadMsgCallback(hwnd, message, wParam, lParam);
				if (message == Inkeys::Window::Draw3SystemCursorRefreshMessage)
					Inkeys::Window::GetService().RequestWhiteboardCursorRefresh();
				return result;
			}, 0, [createdDrawpadHwnd, disableGestureFuc](HWND hwnd)
			{
				// created 回调只发布 HWND；Draw3 在 Window Service 完成创建后再同步启动。
				disableGestureFuc(hwnd);
				createdDrawpadHwnd->store(hwnd, std::memory_order_release);
			});
		AddOverlayWindow(Inkeys::Window::WindowRole::PptBottomLeft,
			L"Inkeys4.BottomLeft;", L"Inkeys Ppt Bottom Left",
			Inkeys::UI::Ppt::WindowProc(), 0, touchRegisterFuc("bottom-left"));
		AddOverlayWindow(Inkeys::Window::WindowRole::PptBottomRight,
			L"Inkeys4.BottomRight;", L"Inkeys Ppt Bottom Right",
			Inkeys::UI::Ppt::WindowProc(), 0, touchRegisterFuc("bottom-right"));
		AddOverlayWindow(Inkeys::Window::WindowRole::PptMiddleLeft,
			L"Inkeys4.MiddleLeft;", L"Inkeys Ppt Middle Left",
			Inkeys::UI::Ppt::WindowProc(), 0, touchRegisterFuc("middle-left"));
		AddOverlayWindow(Inkeys::Window::WindowRole::PptMiddleRight,
			L"Inkeys4.MiddleRight;", L"Inkeys Ppt Middle Right",
			Inkeys::UI::Ppt::WindowProc(), 0, touchRegisterFuc("middle-right"));
		AddOverlayWindow(Inkeys::Window::WindowRole::Bar, L"Inkeys5;", L"Inkeys BarWindow",
			Inkeys::UI::Bar::WindowProc(), 0, touchRegisterFuc("bar"));


		Inkeys::Window::WindowSpec settingSpec;
		settingSpec.role = Inkeys::Window::WindowRole::Setting;
		settingSpec.className = L"Inkeys.Setting;" + ClassName;
		settingSpec.title = L"Inkeys Settings";
		settingSpec.x = SettingWindowX;
		settingSpec.y = SettingWindowY;
		settingSpec.width = SettingWindowWidth;
		settingSpec.height = SettingWindowHeight;
		settingSpec.style = Inkeys::Window::SettingWindowStyle;
		settingSpec.exStyle = Inkeys::Window::SettingWindowExStyle;
		settingSpec.windowProc = Inkeys::UI::Setting::WindowProc();
		settingSpec.largeIcon = applicationIcon;
		settingSpec.smallIcon = applicationIcon;
		settingSpec.cursor = LoadCursorW(nullptr, IDC_ARROW);
		// 与主栏一样经 HiMsg 子类过滤：触摸/笔派生的兼容鼠标不进入 ImGui（笔悬停除外）。
		// 设置没有队列消费者，Filter::None 不入队，其余消息 Discard 继续原窗口过程。
		settingSpec.bindMessages = true;
		settingSpec.messageOptions.filter = Inkeys::Message::Filter::None;
		settingSpec.messageCallback = [](HWND, UINT message, WPARAM wParam, LPARAM)
			{
				return Inkeys::UI::Setting::PointerInput::FilterChannelMouse(message, wParam)
					? Inkeys::Message::Reply{ Inkeys::Message::Action::Handled, 0 }
					: Inkeys::Message::Reply{ Inkeys::Message::Action::Discard, 0 };
			};
		windowSpecs.push_back(std::move(settingSpec));

		Inkeys::Window::WindowSpec displayObserver;
		displayObserver.role = Inkeys::Window::WindowRole::DisplayObserver;
		displayObserver.className = L"Inkeys.DisplayObserver;" + ClassName;
		displayObserver.title = L"Inkeys Display Observer";
		displayObserver.width = 1;
		displayObserver.height = 1;
		displayObserver.windowProc = Inkeys::Display::WindowProc();
		displayObserver.bindMessages = false;
		windowSpecs.push_back(std::move(displayObserver));
		if (isolatedStartupFailure)
		{
			// 私有启动故障child的所有窗口留在屏幕外，避免透明画布拦截真实桌面。
			for (auto& spec : windowSpecs)
			{
				spec.x = -32000;
				spec.y = -32000;
				spec.visible = false;
			}
		}

		auto& windowService = Inkeys::Window::GetService();
		// 窗口创建时的首次画布策略即按该偏好应用。
		windowService.SetDrawpadNonFullscreen(configOnce.UI.DesktopCanvasNonFullscreen.load());
		auto RefreshWindowHandles = [&]()
			{
				magnifierWindow = windowService.Handle(Inkeys::Window::WindowRole::MagnifierHost);
				magnifierChild = windowService.Handle(Inkeys::Window::WindowRole::MagnifierChild);
				drawpad_window = createdDrawpadHwnd->load(std::memory_order_acquire);
				floating_window = windowService.Handle(Inkeys::Window::WindowRole::Bar);
				setting_window = windowService.Handle(Inkeys::Window::WindowRole::Setting);
			};
		auto StartWindowService = [&]()
			{
				createdDrawpadHwnd->store(nullptr, std::memory_order_release);
				Inkeys::Shutdown::FailedCleanupDeadline windowCleanup(
					&Inkeys::Shutdown::PublishFatalFailedCleanupNoWait);
				windowCleanup.PrepareOrFatal();
				const bool started = windowService.Start(windowSpecs, windowCleanup.Signal());
				windowCleanup.CompleteOrFatal(); // owner清理及monitor均真实结束后才复用窗口链。
				if (started) RefreshWindowHandles();
				return started && drawpad_window && windowService.Handle(
					Inkeys::Window::WindowRole::DrawpadPresentation);
			};
		if (!StartWindowService())
		{
			// 启动失败也必须先建立退场监督，错误提示或窗口 join 不能阻塞 15 秒保护。
			SetOffSignal(1);
			Inkeys::Log::Critical(Inkeys::Log::Module::Main, "Win32 窗口服务启动失败");
			PublishFatalStartupFailure(0xD101u,
				L"窗口服务初始化失败，程序无法继续启动。");
			windowService.StopAndJoin();
			Inkeys::UI::RenderPipeline::Shutdown();
			return 1;
		}
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::WindowOverlayReady);
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::WindowSettingReady);
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::WindowServiceReady);
		// Draw3 只附着 Window Service 已创建的 HWND；样式变更仍回到 owner thread。
		Inkeys::Drawing::Draw3::HostStyleCallbacks draw3StyleCallbacks{
			&windowService,
			[](void* context, HWND primary, DWORD setMask, DWORD clearMask) -> bool
			{
				auto* service = static_cast<Inkeys::Window::Service*>(context);
				return service && primary == service->Handle(Inkeys::Window::WindowRole::Drawpad) &&
					service->SetExtendedStyleFlags(Inkeys::Window::WindowRole::Drawpad, setMask, clearMask);
			}
		};
		Inkeys::Drawing::Draw3::HostStartOptions draw3StartOptions{};
		draw3StartOptions.frameRate = configOnce.Drawing.FrameRate;
		draw3StartOptions.inputPreference = static_cast<Inkeys::Drawing::Draw3::InputPreference>(draw3Config.InputMode.load());
		draw3StartOptions.largeScreenTouchMode = config.Drawing.PaintDevice == 0;
		// 启动时捕获设备偏好；呈现回退和设备恢复沿用本代快照。
		{
			using AccelerationPreference = Inkeys::Draw3RenderAccelerationPreference;
			const auto acceleration = static_cast<AccelerationPreference>(
				configOnce.Experimental.Inkeys3.Draw3.RenderAcceleration.load());
			// 自动：硬件优先、失败回退 WARP；硬件加速：失败不回退；软件加速：直接 WARP。
			draw3StartOptions.enableHardwareAcceleration = acceleration != AccelerationPreference::Software;
			draw3StartOptions.allowWarpFallback = acceleration != AccelerationPreference::Hardware;
			// 适配器偏好只影响硬件尝试顺序；软件加速档直接 WARP，不读取它。
			draw3StartOptions.adapterPreference = static_cast<std::uint8_t>(
				configOnce.Experimental.Inkeys3.Draw3.AdapterPreference.load());
		}
		draw3StartOptions.enableZhaoxinCompatibility =
			configOnce.Experimental.Inkeys3.Draw3.EnableZhaoxinCompatibility;
		draw3StartOptions.enableWaitableWait =
			configOnce.Experimental.Inkeys3.Draw3.EnableWaitableWait;
		draw3StartOptions.enableUlwAsyncReadback =
			configOnce.Experimental.Inkeys3.Draw3.EnableUlwAsyncReadback;
		draw3StartOptions.enableUlwMultiStepCommit =
			configOnce.Experimental.Inkeys3.Draw3.EnableUlwMultiStepCommit;
		draw3StartOptions.enableUlwCompositionAlign =
			configOnce.Experimental.Inkeys3.Draw3.UlwCompositionAlign;
		draw3StartOptions.enableDcompCompositionAlign =
			configOnce.Experimental.Inkeys3.Draw3.DcompCompositionAlign;
		draw3StartOptions.enableWin7DwmCompositionAlign =
			configOnce.Experimental.Inkeys3.Draw3.Win7DwmCompositionAlign;
		const auto whiteboardDefault = config.Drawing.Whiteboard.DefaultTheme.load();
		draw3StartOptions.whiteboardDefaultTheme = { whiteboardDefault.backgroundRgb,
			static_cast<Inkeys::Drawing::Draw3::WhiteboardPattern>(whiteboardDefault.pattern) };
		draw3StartOptions.allowDirectComposition = preferDraw3DirectComposition;
	#ifndef IDT_RELEASE
		draw3StartOptions.enableRtsTrace = rtsTraceCommandLineEnabled;
	#endif
		draw3StartOptions.preferredPresentationMode = preferredMode;
		{
			// 程序目录取不到时只在内存记录，避免拼出盘符根路径。
			const std::wstring exeDirectory = GetCurrentExeDirectory();
			// 墨迹存储根为 Inkeys\Save\Ink；旧 Inkeys\AutoSave 不再访问也不清理。空根关闭持久化。
			if (!exeDirectory.empty())
			{
				draw3StartOptions.autoSaveRoot = exeDirectory + L"\\Inkeys\\Save\\Ink";
				// C1.6b：开关开启时建立崩溃恢复会话记录，三场景逐笔追加写入。
				draw3StartOptions.crashRecoverInk = Inkeys::config.Application.CrashRecoverInk;
				draw3StartOptions.recoveryPrompt = &PromptInkRecovery;
				draw3StartOptions.recoveryEnterWhiteboard = &RequestRecoveryEnterWhiteboard;
				draw3StartOptions.recoveryEnterDrawing = &RequestRecoveryEnterDrawing;
				// 静默重启档的崩溃拉起不弹窗；非正常结束后手动启动一律按规则弹窗。
				draw3StartOptions.recoverySkipPrompt = LaunchState::crashTry &&
					Inkeys::config.Application.TeachingSafetyMode.load() == 1;
				draw3StartOptions.devicePerformancePath = exeDirectory + L"\\Inkeys\\Memory\\device-performance.json";
			}
		}
		draw3StartOptions.startupMilestone = [](void*,
			Inkeys::Drawing::Draw3::HostStartupStage stage) noexcept
			{
				using Stage = Inkeys::Drawing::Draw3::HostStartupStage;
				using Milestone = Inkeys::Startup::Milestone;
				switch (stage)
				{
				case Stage::WindowAttached: (void)Inkeys::Startup::Report(
					Milestone::Draw3WindowAttached); break;
				case Stage::GraphicsReady: (void)Inkeys::Startup::Report(
					Milestone::Draw3GraphicsReady); break;
				case Stage::PresenterReady: (void)Inkeys::Startup::Report(
					Milestone::Draw3PresenterReady); break;
				case Stage::InputReady: (void)Inkeys::Startup::Report(
					Milestone::Draw3InputReady); break;
				case Stage::ControllerReady: (void)Inkeys::Startup::Report(
					Milestone::Draw3ControllerReady); break;
				case Stage::FirstFrameCommitted: (void)Inkeys::Startup::Report(
					Milestone::Draw3FirstFrameCommitted); break;
				default: break;
				}
			};
		Inkeys::Drawing::Draw3::HostRuntimeCallbacks draw3RuntimeCallbacks{
			nullptr,
			[](void*, bool active) noexcept
			{
				if (active) Inkeys::UI::Bar::NotifyCanvasDrawingStarted();
				else Inkeys::UI::Bar::NotifyCanvasDrawingEnded();
			},
			[](void*, const Inkeys::Business::PenWidth::Context& context) noexcept
			{
				// Host 同步发布实际绘制目标，Bar 与下一笔消费同代粗细。
				auto targetContext = context;
				targetContext.paintDevice = Inkeys::config.Drawing.PaintDevice;
				// Host.Reset 后即使目标未变，也重新发布已恢复的启动偏好。
				if (!ApplyPenWidthContext(targetContext)) SyncDraw3State();
			},
			[](void*, const Inkeys::Drawing::Draw3::Bridge::AcceptedStrokeBegin& accepted) noexcept
			{
				Inkeys::UI::Bar::NotifyCanvasStrokeAccepted(accepted);
			},
			[](void*, Inkeys::Drawing::Draw3::WhiteboardTheme theme) noexcept
			{
				if (config.SetWhiteboardThemeDefault(theme.backgroundRgb, static_cast<std::uint32_t>(theme.pattern)))
					Inkeys::UI::Setting::RequestConfigWrite(); // 仅冻结载荷入已有 FIFO，不在绘制线程执行文件 I/O。
			},
		};
		// 自动在 Win7 上会尝试 Win7Dwm，Host 内 Win7Dwm → ULW 都失败时与手选 Win7Dwm 一样重建窗口链再以 ULW 重试。
		const IdtSysVersionStruct draw3WindowsVersion = GetWindowsVersion();
		const bool automaticTriesWin7Dwm = preferredMode == HostMode::Automatic &&
			(draw3WindowsVersion.majorVersion < 6 || (draw3WindowsVersion.majorVersion == 6 && draw3WindowsVersion.minorVersion < 2));
		bool draw3Started = StartDraw3ProductWithFallback(windowService, windowSpecs,
			drawpad_window, draw3StyleCallbacks, draw3StartOptions, draw3RuntimeCallbacks,
			preferDraw3DirectComposition || preferredMode == HostMode::DwmBlurBehind || automaticTriesWin7Dwm, StartWindowService);
		if (!draw3Started)
		{
			// Host 初始化失败后的提示和窗口清理可能依赖已停止的绘制线程，先建立监督。
			SetOffSignal(1);
			Inkeys::Log::Critical(Inkeys::Log::Module::Main, "Draw3 Host 初始化失败");
			PublishFatalStartupFailure(0xD201u,
				L"Draw3 绘图服务初始化失败，程序无法继续启动。");
			windowService.StopAndJoin();
			Inkeys::UI::RenderPipeline::Shutdown();
			return 1;
		}
		if (!setting_window || !Inkeys::UI::Setting::Initialize())
		{
			SetOffSignal(1);
			Inkeys::Log::Critical(Inkeys::Log::Module::Main, "Setting 渲染客户端初始化失败");
			PublishFatalStartupFailure(0xD301u,
				L"设置界面初始化失败，程序无法继续启动。");
			Inkeys::Drawing::Draw3::StopProduct();
			windowService.StopAndJoin();
			Inkeys::UI::RenderPipeline::Shutdown();
			return 1;
		}
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::SettingReady);
		ReportStartupMilestoneForManualTest(
			Inkeys::Startup::Milestone::WhiteboardReady);
		// Host 启动会清空桥接队列；首帧前重新发布当前 UI 状态。
		SyncDraw3State();
		// 首帧完成后按“模式 + 当前页内容”决定显隐；初始空选择页保持隐藏。
		if (!Inkeys::Drawing::Draw3::ProductFirstFrameReady())
		{
			SetOffSignal(1);
			Inkeys::Log::Critical(Inkeys::Log::Module::Main, "Draw3 首帧准备失败");
			PublishFatalStartupFailure(0xD202u,
				L"Draw3 首帧提交失败，程序无法继续启动。");
			Inkeys::Drawing::Draw3::StopProduct();
			windowService.StopAndJoin();
			Inkeys::UI::RenderPipeline::Shutdown();
			return 1;
		}
		ReconcileDraw3Presentation();
		magnificationCreateReady = magnificationCreateReady &&
			magnifierWindow && magnifierChild;
		// 主栏在其后初始化，首帧即按此决定定格按钮是否保持禁用（WinPE/Wine 缺少放大 API 时为假）。
		Inkeys::UI::Freeze::SetSupported(magnificationCreateReady);

		// 只提升 owner 链根，由 Win32 维护其余覆盖层的相对 Z 序。
		windowService.SetTopmostRefreshObserver([]
			{
				// observer 不同步反调 Window Service，只向 Preview owner 异步 post。
				Inkeys::UI::StartupPreview::RevalidateTopmost();
				// 首帧后的同步刷新失败时，由之后首次成功的周期或异步刷新补报一次里程碑。
				if (initialTopmostMilestonePending.exchange(false, std::memory_order_acq_rel))
					(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::InitialTopmostRefresh);
			});
		if (windowService.RequestTopmostRefresh(Inkeys::Window::RootRaiseTrigger::FirstFrame))
			ReportStartupMilestoneForManualTest(
				Inkeys::Startup::Milestone::InitialTopmostRefresh);
		else
		{
			// 根置顶失败不阻止启动：原因已由窗口线程记入 [WindowTopmost]，交给周期刷新重试。
			initialTopmostMilestonePending.store(true, std::memory_order_release);
			Inkeys::Log::Warn(Inkeys::Log::Module::Window, "首帧后的窗口根置顶刷新未完成，继续启动");
		}

		Inkeys::Drawing::Draw3::SetShapeUiRefreshCallback(ShapeSnapshotPublished, nullptr);
		// fallback 重建和必需客户端就绪后只打开一次；用户关闭后没有重开入口。
		if (scrollFollowDebugWindow && !isolatedStartupFailure
			&& !Inkeys::UI::ScrollFollowDebug::Open(applicationIcon))
			Inkeys::Log::Warn(Inkeys::Log::Module::Main, "可选 Scroll Follow 诊断窗口创建失败");
		Inkeys::Log::Info(Inkeys::Log::Module::Main, "窗口初始化完成");
	}
	// Draw3 Host 已初始化唯一 RTS producer；不再启动 Draw2 RTS/速度线程。
	rtsWait = false;
#pragma region 线程

	jthread topWindowThread;
	jthread ui3InitializationThread;
	jthread stateMonitoringThread;
	if (!isolatedStartupFailure)
	{
		topWindowThread = jthread(TopWindow);
		ui3InitializationThread = jthread([startupPlacement]()
			{ Inkeys::UI::Bar::Initialization(startupPlacement); });
		stateMonitoringThread = jthread(StateMonitoring);
	}
	else if (Inkeys::Shutdown::IsAuthorizedStartupFailure(
		Inkeys::Shutdown::StartupFailureSite::BarState))
	{
		// 仅私有child发布真实状态，让Main处理B002；不冒充Bar Register自然失败。
		Inkeys::UI::StartupPreview::SetBarStartupState(
			Inkeys::UI::StartupPreview::BarStartupState::ClientRegistrationFailed);
		Inkeys::Shutdown::PublishAuthorizedStartupFailure(
			Inkeys::Shutdown::StartupFailureSite::BarState, 0xB002u, S_OK);
	}

	// 放大API
	// 即使 Magnification 资源创建失败也启动协调器，使开启请求能明确失败并条件回退。
	jthread magnifierThread;
	if (!isolatedStartupFailure) magnifierThread = jthread(MagnifierThread);

	// 启动 PPT 联动插件
	jthread pptLinkageThread;
	if (!isolatedStartupFailure) pptLinkageThread = jthread(PPTLinkageMain);

	Inkeys::Log::Info(Inkeys::Log::Module::Main, "线程初始化完成");

#pragma endregion

	Inkeys::Log::Info(Inkeys::Log::Module::Main, "开始等待关闭程序信号发出");

	int developerModeExitCode = 0;
	bool watchdogStarted = false;
	while (!offSignal)
	{
		Inkeys::Drawing::Draw3::ServiceInputOwnerRequests(chrono::milliseconds(100), [] { return offSignal.load() != 0; });
		SubmitShapeToolRestore();
		// Bar 可能异步发布 B001/B002；先接受退场意图，再进入配置写回等业务工作。
		const bool startupFailed = Inkeys::Startup::ActiveSnapshot().failed;
		if (offSignal || startupFailed) Inkeys::Drawing::Draw3::CancelInkRecoveryPrompts();
		if (startupFailed) SetOffSignal(1);
		if (!offSignal && !Inkeys::Drawing::Draw3::ProductRunning())
		{
			if (Inkeys::Fatal::RuntimeArmed())
			{
				// 运行期失去绘图消费者（设备恢复失败、Run 异常、内存不足等最终都汇到这里）：
				// 按教学安全模式交给崩溃处理核心重启或退出。不能先 SetOffSignal(1)，否则 Close 意图先占槽、无法重启。
				// 跳过下方的受控清理是有意的：进程随即结束，窗口、捕获与 RTS 由系统回收；墨迹靠逐笔持久化恢复。
				Inkeys::Log::TryFormat(Inkeys::Log::Level::Critical, Inkeys::Log::Module::Main,
					"Draw3 Host 运行期意外停止，交给教学安全模式处理");
				Inkeys::Fatal::RaiseNow(Inkeys::Fatal::Reason::Draw3Stopped);
			}
			// 意外失去绘图消费者时先阻断旧可见性请求，再由窗口 owner 成对撤下画布。
			Inkeys::Drawing::Draw3::CancelInkRecoveryPrompts();
			SetOffSignal(1);
			auto& service = Inkeys::Window::GetService();
			const bool pairedHidden = service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Hidden);
			const bool allHidden = service.HideAllUserWindows();
			const HWND primary = service.Handle(Inkeys::Window::WindowRole::Drawpad);
			const HWND presentation = service.Handle(
				Inkeys::Window::WindowRole::DrawpadPresentation);
			const bool surfacesHidden = (!primary || !IsWindow(primary) ||
				!IsWindowVisible(primary)) &&
				(!presentation || !IsWindow(presentation) ||
					!IsWindowVisible(presentation));
			GUITHREADINFO ownerInfo{ sizeof(GUITHREADINFO) };
			const DWORD ownerThread = service.OwnerThreadId(
				Inkeys::Window::WindowRole::Drawpad);
			const bool captureReleased = pairedHidden ||
				(ownerThread && GetGUIThreadInfo(ownerThread, &ownerInfo) &&
					ownerInfo.hwndCapture != primary);
			Inkeys::Log::Critical(Inkeys::Log::Module::Main,
				"Draw3 Host 意外停止，受控退出；成对切换={}，全窗口命令={}，双画布读回={}，捕获释放={}",
				pairedHidden, allHidden, surfacesHidden, captureReleased);
			developerModeExitCode = 6;
			break;
		}
		const auto whiteboardStartup = Inkeys::Startup::ActiveSnapshot();
		if (!watchdogStarted && !offSignal && !whiteboardStartup.failed && whiteboardStartup.totalUnits
			&& whiteboardStartup.completedUnits == whiteboardStartup.totalUnits)
		{
			// 启动门禁完成后才监督卡死与持续失败；启动期故障仍走启动失败提示。
			watchdogStarted = true;
			if (Inkeys::Fatal::StartWatchdog())
				Inkeys::Log::Info(Inkeys::Log::Module::Main, "教学安全模式看门狗已启动");
			else
				Inkeys::Log::Warn(Inkeys::Log::Module::Main, "教学安全模式看门狗启动失败，错误码={}", GetLastError());
		}
		if (!offSignal && !whiteboardStartup.failed && whiteboardStartup.totalUnits
			&& whiteboardStartup.completedUnits == whiteboardStartup.totalUnits
			&& Inkeys::Launch::CommandPipe::server.TakeReadyPending())
		{
			LaunchState::openWhiteboard = false;
			RequestWhiteboardFromShortcut();
		}
		if (!offSignal && !whiteboardStartup.failed && whiteboardStartup.totalUnits
			&& whiteboardStartup.completedUnits == whiteboardStartup.totalUnits
			&& g_recoveryEnterWhiteboard.exchange(false, std::memory_order_acq_rel))
			RequestWhiteboardFromShortcut(); // 恢复的白板停在记录的页（装入时已设当前页）
		// 只从“选择 / 穿透”切到画笔；已在画笔、橡皮、图形等绘制状态时保持不变。
		if (!offSignal && g_recoveryEnterDrawing.exchange(false, std::memory_order_acq_rel))
			(void)ChangeStateModeToPenIfIdle();
		// Bar 渲染线程只发布有限 DIP；主线程沿既有配置路径去重落盘。
		double committedStartupWidthDip = 0.0;
		// 首帧宽度写回首帧所在档位的缓存字段（档位与宽度同批发布），两种尺寸互不覆盖。
		bool committedStartupCompact = false;
		if (Inkeys::UI::StartupPreview::TakeCommittedStartupBarWidthDip(
			committedStartupWidthDip, &committedStartupCompact)
			&& Inkeys::UI::StartupPreview::ShouldWriteCachedStartupBarWidthDip(
				committedStartupCompact
					? config.Experimental.Inkeys3.UI3.StartupPreview.CachedStartupBarWidthDipCompact.load()
					: config.Experimental.Inkeys3.UI3.StartupPreview.CachedStartupBarWidthDip.load(),
				committedStartupWidthDip))
		{
			if (committedStartupCompact)
				config.Experimental.Inkeys3.UI3.StartupPreview.CachedStartupBarWidthDipCompact = committedStartupWidthDip;
			else
				config.Experimental.Inkeys3.UI3.StartupPreview.CachedStartupBarWidthDip = committedStartupWidthDip;
			if (!config.Write())
				Inkeys::Log::Warn(Inkeys::Log::Module::Config,
					"启动占位总宽度写回失败，本次启动继续运行");
		}
		if (startupPreviewSmokeRequested)
		{
			const auto preview = Inkeys::UI::StartupPreview::SnapshotDiagnostics();
			const auto alpha = Inkeys::UI::Bar::SnapshotPresentationAlphaDiagnostics();
			const bool completed = preview.firstFrameCommitted
				&& preview.previewFadeOutCommitted
				&& preview.barAlpha0Committed && preview.barAlpha255Committed
				&& alpha.transparentCommitted && alpha.opaqueCommitted
				&& preview.automaticStopPosted && preview.ownerThreadExited
				&& preview.previewInactive && alpha.committed == 255;
			const bool timedOut = chrono::steady_clock::now() - startupT0
				>= chrono::seconds(20);
			if (completed || timedOut)
			{
				if (timedOut && !completed)
				{
					developerModeExitCode = 5;
					Inkeys::Log::Error(Inkeys::Log::Module::Main,
						"StartupPreview smoke 超时");
				}
				Inkeys::Drawing::Draw3::CancelInkRecoveryPrompts();
				(void)WriteStartupPreviewSmokeReport(
					startupPreviewSmokePath, completed, preview, alpha);
				SetOffSignal(1);
				break;
			}
		}
		const auto startupSnapshot = Inkeys::Startup::ActiveSnapshot();
		if (!startupSnapshot.failed) continue;
		Inkeys::Drawing::Draw3::CancelInkRecoveryPrompts();
		SetOffSignal(1);
		Inkeys::UI::StartupPreview::RequestFailureFrame();
		(void)Inkeys::UI::StartupPreview::WaitForFailureFrame(
			chrono::milliseconds(350));
		const std::wstring message = L"启动阶段发生致命错误（代码 "
			+ std::to_wstring(startupSnapshot.failureCode)
			+ L"），程序将安全退出。";
		ShowStartupMessage(message.c_str());
		Inkeys::UI::StartupPreview::RequestFadeOutForExit();
		(void)Inkeys::UI::StartupPreview::WaitForFadeOut(
			chrono::milliseconds(500));
		Inkeys::UI::StartupPreview::Stop();
		break;
	}
	// 主循环接收退出后先关恢复询问，避免在后续收口期间继续占用弹窗准入。
	Inkeys::Drawing::Draw3::CancelInkRecoveryPrompts();
	// 退出已受理（意图槽非 0）时看门狗本就暂停；这里显式停止，退出卡住由 15 秒监督兜底。
	Inkeys::Fatal::StopWatchdog();
	ShutdownTrace::Scope shutdownTrace("main-shutdown");
	{ ShutdownTrace::Scope trace("main-command-pipe"); Inkeys::Launch::CommandPipe::server.Stop(); }
	// Preview 先停止接收 render callback，再注销并销毁 owner HWND。
	{ ShutdownTrace::Scope trace("main-topmost-observer"); Inkeys::Window::GetService().SetTopmostRefreshObserver({}); }
	{ ShutdownTrace::Scope trace("main-startup-preview"); Inkeys::UI::StartupPreview::Stop(); }
	Inkeys::Drawing::Draw3::SetShapeUiRefreshCallback(nullptr, nullptr);
	if (ui3InitializationThread.joinable()) { ShutdownTrace::Scope trace("main-join-ui3-initialization"); ui3InitializationThread.join(); }
	if (stateMonitoringThread.joinable()) { ShutdownTrace::Scope trace("main-join-state"); stateMonitoringThread.join(); }
	if (magnifierThread.joinable()) { ShutdownTrace::Scope trace("main-join-magnifier"); magnifierThread.join(); }
	if (pptLinkageThread.joinable()) { ShutdownTrace::Scope trace("main-join-ppt"); pptLinkageThread.join(); }
	if (topWindowThread.joinable()) { ShutdownTrace::Scope trace("main-join-top-window"); topWindowThread.join(); }
	// 先停止 Draw3 设备/RTS，再由 Window Service 销毁其拥有的 Drawpad HWND。
	{ ShutdownTrace::Scope trace("main-stop-draw3"); Inkeys::Drawing::Draw3::StopProduct(); }
	// 先停止主题变更生产者，再排空最后的配置 FIFO；窗口服务/渲染管线仍在，供 Setting 完成释放。
	{ ShutdownTrace::Scope trace("main-setting"); Inkeys::UI::Setting::Shutdown(); }
	{ ShutdownTrace::Scope trace("main-window"); Inkeys::Window::GetService().StopAndJoin(); }
	// 显式导出 worker 由进程退出路径归还，窗口关闭不阻塞 owner。
	{ ShutdownTrace::Scope trace("main-scroll-follow-debug"); Inkeys::UI::ScrollFollowDebug::ShutdownExports(); }
	{ ShutdownTrace::Scope trace("main-render-pipeline"); Inkeys::UI::RenderPipeline::Shutdown(); }
	// 上述UI3初始化/input、state、PPT已join，配置/窗口/渲染已排空；此前只保存数值。
	Inkeys::Business::PptWaitTrace::FlushAfterProducersJoined();
	{ ShutdownTrace::Scope trace("main-display-subscription"); displaySubscription.Reset(); }
	{ ShutdownTrace::Scope trace("main-display"); Inkeys::Display::Shutdown(); }
	Inkeys::Drawing::Draw3::SetCanvasPanDiagnosticsEnabled(false);
	{ ShutdownTrace::Scope trace("main-diagnostic-output"); (void)draw3DiagnosticOutput.Stop(); }

	{ ShutdownTrace::Scope trace("main-status-log"); Inkeys::Log::Info(Inkeys::Log::Module::Main, "等待各函数线程结束"); }

	{
		ShutdownTrace::Scope trace("main-thread-status-wait");
		using namespace Inkeys::Thread;

		int WaitingCount = 0;
		for (; WaitingCount < 20; WaitingCount++)
		{
			if (!GetStatus("NetUpdate") && !GetStatus("PPTLinkageMain")) break;
			this_thread::sleep_for(chrono::milliseconds(500));
		}
		if (WaitingCount >= 20) Inkeys::Log::Warn(Inkeys::Log::Module::Main, "结束函数线程超时并强制结束线程");
	}

	// 反初始化 COM 环境
	{
		ShutdownTrace::Scope trace("main-com-cleanup");
		if (pptComModule) { ShutdownTrace::Scope step("main-free-ppt-module"); FreeLibrary(pptComModule); }
		if (actCtxActivated) { ShutdownTrace::Scope step("main-deactivate-context"); DeactivateActCtx(0, ulCookie); }
		if (hActCtx != INVALID_HANDLE_VALUE) { ShutdownTrace::Scope step("main-release-context"); ReleaseActCtx(hActCtx); }
		if (SUCCEEDED(comInitializeResult)) { ShutdownTrace::Scope step("main-com-uninitialize"); CoUninitialize(); }

		{ ShutdownTrace::Scope step("main-com-log"); Inkeys::Log::Info(Inkeys::Log::Module::Main, "反初始化 COM 环境完成"); }
	}
	// 释放互斥体
	if (launchMutex)
	{
		// ReleaseMutex(hMutex); // 调用 CloseHandle 通常就够了，因为我们是创建者且未等待它
		ShutdownTrace::Scope trace("main-launch-mutex");
		CloseHandle(launchMutex);
		launchMutex = NULL;
	}

	{ ShutdownTrace::Scope trace("main-finished-log"); Inkeys::Log::Info(Inkeys::Log::Module::Main, "已结束智绘教所有线程并关闭程序"); }
	// 所有业务线程已 join、窗口/渲染/COM 已排空；仍可能残留的 detached 线程此后写入会被丢弃。
	{ ShutdownTrace::Scope trace("main-log-flush"); Inkeys::Log::FlushAndStop(); }

	return developerModeExitCode;
}

// 调测专用
#ifndef IDT_RELEASE
void Test()
{
	MessageBoxW(NULL, L"标记处", L"标记", MB_OK | MB_SYSTEMMODAL);
}
void Testb(bool t)
{
	MessageBoxW(NULL, t ? L"true" : L"false", L"真否标记", MB_OK | MB_SYSTEMMODAL);
}
void Testi(long long t)
{
	MessageBoxW(NULL, to_wstring(t).c_str(), L"数值标记", MB_OK | MB_SYSTEMMODAL);
}
void Testd(double t)
{
	MessageBoxW(NULL, to_wstring(t).c_str(), L"浮点标记", MB_OK | MB_SYSTEMMODAL);
}
void Testw(wstring t)
{
	MessageBoxW(NULL, t.c_str(), L"字符标记", MB_OK | MB_SYSTEMMODAL);
}
void Testa(string t)
{
	MessageBoxW(NULL, utf8ToUtf16(t).c_str(), L"字符标记", MB_OK | MB_SYSTEMMODAL);
}
#endif
