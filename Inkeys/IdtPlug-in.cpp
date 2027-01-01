/*
 * @file		IdtPlug-in.cpp
 * @brief		IDT plugin linkage | 智绘教插件联动
 * @note		PPT linkage components and other plugins | PPT联动组件和其他插件等
 *
 * @author		AlanCRL
 * @qq			2685549821
 * @email		alan-crl@foxmail.com
*/

// INFO: This source file will take the lead in refactoring the code logic and optimizing the reading experience.
// 提示：这个源文件将率先重构代码逻辑，并优化阅读体验。

// 常问问题：一些注释后带有 '*' 号，它们的解释在下面。
//
// *1
//
// PptInfoStateBuffer 变量是 PptInfoState 变量的缓冲，当 DrawpadDrawing 函数加载完成 PPT 的画板后，缓冲变量中的值才会变为和 PptInfoState 一致。
// 一些函数获取 PptInfoStateBuffer 的值，必须要等到 PPT 画板初始化完毕后才会有所改变，并再做出反应。

import Inkeys.Conv.Color;
import Inkeys.Helper.Thread;
import Inkeys.Load;
import Inkeys.Message;
import Inkeys.Other.Inputs;
import Inkeys.Conv.Text;
import Inkeys.UI.Bar;
import Inkeys.UI.Ppt;
import Inkeys.UI.MessageBox;
import Inkeys.UI.Setting;
import Inkeys.UI.Freeze;
import Inkeys.Other.Config;
import Inkeys.Window;
import Inkeys.Startup.Progress;

#include "IdtPlug-in.h"
#include "resource.h"
#include "Inkeys/UI/Ppt/Ppt.Recovery.h"

#include "IdtConfiguration.h"
#include "IdtDraw.h"
#include "Inkeys/Business/LegacyDrawState.hpp"
#include "IdtMagnification.h"
#include "Inkeys/Window/Window.Legacy.hpp"
#include "IdtOther.h"
#include "IdtImage.h"
#include "IdtStart.h"
#include "IdtState.h"
#include "IdtI18n.h"
#include "IdtI18nKeys.g.h"
#include "Inkeys/Drawing/Draw3/Draw3.Presentation.h"
#include "Inkeys/Drawing/Draw3/Draw3.Product.h"
#include "Inkeys/Drawing/Draw3/Draw3.PptTiming.h"
#include "Inkeys/Business/PptSession.h"
#include "PptNavigationDiagnostics.h"
#include "ShutdownProgressTrace.h"

#ifdef MessageBox
#undef MessageBox
#endif

#include <objbase.h>
#include <psapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <condition_variable>
#include <cstdio>
#include <deque>
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "shell32.lib")

namespace
{
	using Inkeys::Business::PptSessionToken;
	using Inkeys::Business::PptFocusRequest;
	using Inkeys::Business::PptFocusForeground;
	using Inkeys::Business::PptFocusState;
	using Inkeys::Business::MatchesPptRepeatContext;
	using Inkeys::Business::MatchesPptRepeatPress;
	using Inkeys::Business::PptRepeatAdmission;
	namespace PptPerf = Inkeys::Business::PptPerf;
	void WritePptPerfEvent(const PptPerf::Event& value)
	{
		// 等级未开启时不格式化。
		if (!Inkeys::Log::Enabled(Inkeys::Log::Level::Info)) return;
		char line[512]{};
		const int count = PptPerf::Format(line, sizeof(line), value);
		if (count) Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "{}", std::string_view(line, static_cast<std::size_t>(count)));
	}
	PptPerf::Recorder& PptPerfRecorder() noexcept
	{
		static PptPerf::Recorder recorder(PptPerf::Enabled(), WritePptPerfEvent);
		return recorder;
	}
	// 仅初始化前生产探针使用，替换外部 HWND/COM 副作用；正常启动始终为空。
	struct PptFocusTestHooks
	{
		PptFocusState state;
		int activations = 0;
		int previous = 0;
		int next = 0;
	};
	PptFocusTestHooks* pptFocusTestHooks = nullptr;
	PptFocusForeground CapturePptForeground() noexcept
	{
		if (pptFocusTestHooks) return pptFocusTestHooks->state.foreground;
		const HWND window = GetForegroundWindow();
		DWORD processId = 0;
		if (window) GetWindowThreadProcessId(window, &processId);
		return { reinterpret_cast<std::uintptr_t>(window), processId };
	}
	mutex pptSessionMutex;
	PptSessionToken currentPptSession;
	std::optional<Inkeys::Drawing::Draw3::Bridge::PresentationTarget> expectedPptUiTarget;
	std::atomic_uint64_t pptComGeneration = 0;
	std::atomic_bool pptExitDialogActive = false;
	std::atomic_bool pptControlAvailable = false;
	std::atomic_bool pptWindowControlAvailable = false;

	PptSessionToken CapturePptSession()
	{
		lock_guard lock(pptSessionMutex);
		return currentPptSession;
	}
	bool IsCurrentPptSession(const PptSessionToken& token)
	{
		return pptControlAvailable.load(std::memory_order_acquire) &&
			token.serviceGeneration == pptComGeneration.load(std::memory_order_acquire) &&
			Inkeys::Business::MatchesPptSession(token, CapturePptSession());
	}
	enum class PptUiBusinessCommand : unsigned char
	{
		Previous, Next, ViewShow, ConfirmEndShow, PersistSettings, Focus, EndContinuous,
	};
	struct PptUiBusinessRequest
	{
		PptUiBusinessCommand command{};
		PptSessionToken session{};
		std::uint64_t requestId = 0;
		std::uint64_t navigationEpoch = 0;
		std::string settingsPayload;
		PptFocusForeground focusForeground;
		std::uint64_t inputWorkspaceEpoch = 0;
		PptPerf::Stamp perfRequest;
		PptPerf::Stamp perfQueue;
		std::uint64_t pressId = 0;
		bool repeat = false;
	};
	mutex pptUiBusinessMutex;
	condition_variable pptUiBusinessCondition;
	deque<PptUiBusinessRequest> pptUiBusinessCommands;
	atomic_bool pptUiPageCommandOutstanding = false;
	Inkeys::Business::PptRepeatSlot<PptUiBusinessRequest> pptRepeatSlot;
	atomic_uint64_t pptUiNavigationEpoch = 0;
	constexpr auto PptPageStateCheckInterval = chrono::milliseconds(16);
	constexpr auto PptIdleStateCheckInterval = chrono::milliseconds(100);
	constexpr auto PptVisibilityPublishInterval = chrono::milliseconds(500);
	struct PptContinuousPress
	{
		std::uint64_t id = 0;
		PptSessionToken session;
		bool entered = false;
		bool legacy = false;
		std::optional<chrono::steady_clock::time_point> lastAdmittedReadTime;
	};
	struct PptContinuousInkGate
	{
		std::uint64_t pressId = 0;
		PptSessionToken session;
		std::optional<Inkeys::Drawing::Draw3::Bridge::PresentationReadyIdentity> suspended;
	};
	mutex pptContinuousMutex;
	PptContinuousPress pptContinuousPress;
	PptContinuousInkGate pptContinuousInkGate;
	std::atomic_uint64_t pptContinuousInkSession = 0;
	std::uint64_t newestPptPressId = 0;

	PptPerf::Context PptPagePerfContext(const PptUiBusinessRequest& request) noexcept
	{
		return { 0, request.session.localSession, request.navigationEpoch,
			request.command == PptUiBusinessCommand::Next ? "Next" : "Previous" };
	}

	// 调用方持连续按压锁。Begin 返回 -2 后也可能需要归还托管准入。
	PptPerf::Event QueueContinuousEnd(const PptContinuousPress& press)
	{
		if (!press.id) return {};
		PptPerf::Event dropped;
		bool queuedEnd = false;
		{
			lock_guard lock(pptUiBusinessMutex);
			if (const auto pending = pptRepeatSlot.Take(press.id))
				dropped = { PptPerfRecorder().Capture("native-discard", PptPagePerfContext(*pending)),
					"instant", "defer-cancelled" };
			if (!press.legacy && !offSignal)
			{
				PptUiBusinessRequest request{ PptUiBusinessCommand::EndContinuous, press.session };
				request.pressId = press.id;
				pptUiBusinessCommands.push_back(std::move(request));
				queuedEnd = true;
			}
		}
		if (queuedEnd) pptUiBusinessCondition.notify_one();
		return dropped;
	}

	void RetireContinuousPress(std::uint64_t pressId)
	{
		PptPerf::Event dropped;
		{
			lock_guard lock(pptContinuousMutex);
			if (pptContinuousPress.id != pressId) return;
			dropped = QueueContinuousEnd(std::exchange(pptContinuousPress, {}));
		}
		PptPerfRecorder().Emit(dropped);
	}

	void RetireActiveContinuousPress()
	{
		PptPerf::Event dropped;
		{
			lock_guard lock(pptContinuousMutex);
			dropped = QueueContinuousEnd(std::exchange(pptContinuousPress, {}));
		}
		PptPerfRecorder().Emit(dropped);
	}

	void TracePptNavigation(const char* stage, std::uint64_t session,
		std::uint64_t epoch, const char* direction) noexcept
	{
		static const bool enabled = []
		{
			wchar_t value[8]{};
			return GetEnvironmentVariableW(L"INKEYS_PPT_TIMING", value, 8) > 0 && value[0] == L'1';
		}();
		if (enabled)
			Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "[PptNav] stage={} session={} epoch={} direction={}",
				stage, session, epoch, direction);
	}

	bool RepeatStillCurrent(const PptUiBusinessRequest& request)
	{
		return !offSignal && MatchesPptRepeatContext(IsCurrentPptSession(request.session),
			request.inputWorkspaceEpoch, PptInputWorkspaceEpoch());
	}

	struct PptRepeatEnqueueTrace
	{
		PptPerf::Context context;
		PptPerf::Stamp request;
		PptPerf::Stamp queue;
	};

	PptRepeatEnqueueTrace EnqueuePptRepeat(PptUiBusinessRequest&& request) noexcept
	{
		try { pptUiBusinessCommands.push_back(std::move(request)); }
		catch (...) { return {}; }
		auto& queued = pptUiBusinessCommands.back();
		queued.navigationEpoch = pptUiNavigationEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
		auto context = PptPagePerfContext(queued);
		queued.perfRequest = PptPerfRecorder().Capture("native-request", context);
		context.parent = queued.perfRequest.span;
		queued.perfQueue = PptPerfRecorder().Capture("native-queue", context, context.parent != 0);
		return { context, queued.perfRequest, queued.perfQueue };
	}

	void PublishPptRepeatEnqueue(const PptRepeatEnqueueTrace& trace) noexcept
	{
		if (!trace.context.epoch) return;
		PptPerfRecorder().Begin(trace.request);
		PptPerfRecorder().Begin(trace.queue);
		TracePptNavigation("enqueue", trace.context.localSession, trace.context.epoch,
			trace.context.operation[0] == 'N' ? "next" : "previous");
		pptUiBusinessCondition.notify_one();
	}

	void CompletePptPageCommand()
	{
		PptRepeatEnqueueTrace trace;
		PptPerf::Event dropped;
		{
			// 补发时持续占住 outstanding，单击的无锁 exchange 不能在交接途中抢占。
			lock_guard pressLock(pptContinuousMutex);
			lock_guard queueLock(pptUiBusinessMutex);
			if (auto pending = pptRepeatSlot.Take())
			{
				const char* reason = "defer-stale";
				// 会话与工作区 getter 仅取各自的状态锁，持这些锁的代码不会进入业务队列。
				if (MatchesPptRepeatPress(pending->pressId, pending->session,
					pptContinuousPress.id, pptContinuousPress.session) && RepeatStillCurrent(*pending))
				{
					trace = EnqueuePptRepeat(std::move(*pending));
					reason = "enqueue-error";
				}
				if (!trace.context.epoch)
					dropped = { PptPerfRecorder().Capture("native-discard", PptPagePerfContext(*pending)),
						"instant", reason };
			}
			if (!trace.context.epoch) pptUiPageCommandOutstanding = false;
		}
		PptPerfRecorder().Emit(dropped);
		PublishPptRepeatEnqueue(trace);
	}

	void QueuePptUiBusinessCommand(PptUiBusinessCommand command, std::uint64_t requestId = 0,
		const PptSessionToken* expected = nullptr, const PptFocusForeground* foreground = nullptr,
		std::optional<std::uint64_t> inputEpoch = std::nullopt)
	{
		if (command == PptUiBusinessCommand::ConfirmEndShow ||
			command == PptUiBusinessCommand::ViewShow) RetireActiveContinuousPress();
		const bool pageCommand = command == PptUiBusinessCommand::Previous ||
			command == PptUiBusinessCommand::Next;
		if (pageCommand && pptUiPageCommandOutstanding.exchange(true))
		{
			PptPerfRecorder().Instant("native-discard", { 0, 0, 0,
				command == PptUiBusinessCommand::Next ? "Next" : "Previous" }, "outstanding");
			return;
		}
		PptUiBusinessRequest request{ command, expected ? *expected : CapturePptSession(), requestId };
		request.focusForeground = foreground ? *foreground : CapturePptForeground();
		if(pageCommand)
		{
			request.inputWorkspaceEpoch = inputEpoch ? *inputEpoch : PptNavigationWorkspaceEpoch();
			request.navigationEpoch = pptUiNavigationEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
		}
		const auto navigationSession = request.session.localSession;
		const auto navigationEpoch = request.navigationEpoch;
		if (pageCommand)
		{
			const PptPerf::Context context{ 0, navigationSession, navigationEpoch,
				command == PptUiBusinessCommand::Next ? "Next" : "Previous" };
			request.perfRequest = PptPerfRecorder().Capture("native-request", context);
		}
		const auto perfRequest = request.perfRequest;
		PptPerf::Stamp perfQueue;
		try
		{
			lock_guard lock(pptUiBusinessMutex);
			pptUiBusinessCommands.push_back(std::move(request));
			if (perfRequest.span)
			{
				// 只在成功 push 后取入队时刻，生产者锁等待不能算成队列驻留；锁内不写日志。
				auto queued = perfRequest.context; queued.parent = perfRequest.span;
				perfQueue = PptPerfRecorder().Capture("native-queue", queued);
				pptUiBusinessCommands.back().perfQueue = perfQueue;
			}
		}
		catch (...)
		{
			if (pageCommand) CompletePptPageCommand();
			if (requestId) Inkeys::UI::Bar::CompleteEndShowRequest(requestId);
			PptPerfRecorder().Begin(perfRequest);
			PptPerfRecorder().End(perfRequest, "enqueue-error");
			return;
		}
		// 只保存纯值 begin 时刻；日志必须在释放业务锁后写，允许消费者先写出 end。
		PptPerfRecorder().Begin(perfRequest);
		PptPerfRecorder().Begin(perfQueue);
		// 只在成功入队且释放业务锁后发布纯值；重复点击不会替换原 epoch。
		if (pageCommand)
		{
			Inkeys::UI::Ppt::PublishNavigationWaiting(navigationSession, navigationEpoch,
				command == PptUiBusinessCommand::Next);
			TracePptNavigation("enqueue", navigationSession, navigationEpoch,
				command == PptUiBusinessCommand::Next ? "next" : "previous");
		}
		pptUiBusinessCondition.notify_one();
	}
	void QueuePptRepeat(bool next, std::uint64_t pressId, const PptSessionToken& session,
		std::uint64_t inputWorkspaceEpoch)
	{
		if (!pressId || offSignal || !IsCurrentPptSession(session) ||
			!inputWorkspaceEpoch || inputWorkspaceEpoch != PptInputWorkspaceEpoch())
		{
			RetireContinuousPress(pressId);
			return;
		}
		PptUiBusinessRequest request{ next ? PptUiBusinessCommand::Next : PptUiBusinessCommand::Previous, session };
		request.pressId = pressId;
		request.repeat = true;
		request.focusForeground = CapturePptForeground();
		request.inputWorkspaceEpoch = inputWorkspaceEpoch;
		PptRepeatEnqueueTrace trace;
		PptPerf::Event dropped;
		PptPerf::Event event;
		{
			lock_guard pressLock(pptContinuousMutex);
			if (offSignal) return;
			if (pptContinuousPress.id != pressId)
			{
				if (pressId <= newestPptPressId) return;
				const auto retired = std::exchange(pptContinuousPress, { pressId, session });
				newestPptPressId = pressId;
				dropped = QueueContinuousEnd(retired);
			}
			lock_guard queueLock(pptUiBusinessMutex);
			const auto enteredPressId = pptContinuousPress.entered && !pptContinuousPress.legacy &&
				MatchesPptRepeatPress(pressId, session, pptContinuousPress.id, pptContinuousPress.session)
				? pressId : 0;
			const auto context = PptPagePerfContext(request);
			const auto admission = pptRepeatSlot.Submit(std::move(request),
				pptUiPageCommandOutstanding.exchange(true), enteredPressId);
			switch (admission)
			{
			case PptRepeatAdmission::Enqueue:
				trace = EnqueuePptRepeat(std::move(request));
				if (!trace.context.epoch)
				{
					pptUiPageCommandOutstanding = false;
					event = { PptPerfRecorder().Capture("native-discard", context), "instant", "enqueue-error" };
				}
				break;
			case PptRepeatAdmission::Discard:
				event = { PptPerfRecorder().Capture("native-discard", context), "instant", "outstanding" };
				break;
			case PptRepeatAdmission::Defer:
			case PptRepeatAdmission::Overwrite:
				event = { PptPerfRecorder().Capture("native-defer", context), "instant",
					admission == PptRepeatAdmission::Overwrite ? "overwritten" : "parked" };
				break;
			}
		}
		PptPerfRecorder().Emit(dropped);
		PptPerfRecorder().Emit(event);
		PublishPptRepeatEnqueue(trace);
	}

	void QueuePptEntryFocus(bool entered, bool windowAvailable, bool visible,
		const PptSessionToken& session)
	{
		if (entered && windowAvailable && visible)
			QueuePptUiBusinessCommand(PptUiBusinessCommand::Focus, 0, &session);
	}
	void QueuePptUiSettingsPersistence(std::string payload)
	{
		PptUiBusinessRequest request{ PptUiBusinessCommand::PersistSettings };
		request.settingsPayload = std::move(payload);
		{
			lock_guard lock(pptUiBusinessMutex);
			pptUiBusinessCommands.push_back(std::move(request));
		}
		pptUiBusinessCondition.notify_one();
	}
	void RetryPptCanvasRecovery(Inkeys::UI::PptRecovery::State expected)
	{
		const auto epoch = PptInputWorkspaceEpoch();
		if (!epoch || !expected.retryAvailable || !expected.revision) return;
		const auto runtime = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot();
		const auto desired = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
		const auto current = Inkeys::UI::PptRecovery::Project(runtime.recovery, desired,
			expected.session, false, runtime.consumerFatal);
		if (!current.CanRetry(expected)) return;
		(void)Inkeys::Drawing::Draw3::RetryProductCanvasRecovery(runtime.recovery,
			[epoch]() noexcept { return PptInputWorkspaceEpoch() == epoch; });
	}

	void AcknowledgePptPageUi(std::uint64_t session, std::uint64_t revision, int page, int total)
	{
		std::optional<Inkeys::Drawing::Draw3::Bridge::PresentationReadyIdentity> ready;
		{
			lock_guard lock(pptSessionMutex);
			if (!currentPptSession.active || currentPptSession.localSession != session
				|| currentPptSession.serviceGeneration != pptComGeneration.load(std::memory_order_acquire)
				|| !expectedPptUiTarget || !Inkeys::Business::MatchesPptPageUi(
					*expectedPptUiTarget, session, revision, page, total)) return;
			ready = Inkeys::Drawing::Draw3::Bridge::ReadyIdentityFor(*expectedPptUiTarget);
		}
		// UI 回执持有 Ppt 状态锁；Draw3 会再次核对目标及实际挂起状态。
		if (pptContinuousInkSession.load(std::memory_order_acquire) == session) return;
		(void)Inkeys::Drawing::Draw3::PublishProductPresentationUiReady(*ready);
	}

	[[nodiscard]] bool IsInRect(long x, long y, const RECT& rect) noexcept
	{
		return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
	}
}

namespace Inkeys::Business
{
	PptFocusRequest CapturePptFocusRequest() noexcept
	{
		return { CapturePptSession(), CapturePptForeground() };
	}
	void QueuePptFocusRequest(const PptFocusRequest& request) noexcept
	{
		if (!request.session.active || request.session.showWindow == 0) return;
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Focus, 0,
			&request.session, &request.foreground);
	}
	PptSessionToken CapturePptInputSession() noexcept { return CapturePptSession(); }
	bool IsCurrentPptInputSession(const PptSessionToken& token) noexcept
	{
		return IsCurrentPptSession(token);
	}
	void QueuePptInputDirection(const PptSessionToken& token, bool next) noexcept
	{
		if (!IsCurrentPptSession(token)) return;
		// 结束图标只改变显示。滚轮也按方向发给宿主，不用上一帧页码决定是否退出。
		const auto command = next ? PptUiBusinessCommand::Next : PptUiBusinessCommand::Previous;
		// 捕获的 token 原样存入最终业务请求，入队时绝不重新认领当前放映。
		QueuePptUiBusinessCommand(command, 0, &token);
	}
}

using namespace Inkeys;

// --------------------------------------------------
// PPT 联动插件

#import "PptCOM.tlb" // C# 类库 PptCOM 项目库 (PptCOM. cs)
using namespace PptCOM;
IPptCOMServerPtr PptCOMPto;
mutex pptComSlotSm;

IPptCOMServerPtr GetPptComSnapshot()
{
	lock_guard<mutex> lg(pptComSlotSm);
	return PptCOMPto;
}
void SetPptComSnapshot(IPptCOMServerPtr pptCom)
{
	lock_guard<mutex> lg(pptComSlotSm);
	PptCOMPto = pptCom;
	pptComGeneration.fetch_add(1, std::memory_order_release);
}
void ResetPptComSnapshot()
{
	lock_guard<mutex> lg(pptComSlotSm);
	PptCOMPto = nullptr;
	pptComGeneration.fetch_add(1, std::memory_order_release);
}

// C# PptCOM 日志回调：托管 ManagedLog 经 IPptCOMLogging 注册本函数，记录进入统一日志。
// 与 PptCOM/ManagedLog.cs 共享的常量（两侧必须保持一致）：
//   level ：0=Debug 1=Info 2=Warn 3=Error 4=Critical
//   module：低 8 位为托管模块号（0=PptCOM）；0x100 位表示 PptCOM 调试通道记录（不受日志等级过滤）
namespace
{
	constexpr int kManagedLogChannelFlag = 0x100;
	// 2700 个 UTF-16 单元转 UTF-8 最多 8100 字节，可放入固定栈缓冲；更长的托管日志截断。
	constexpr int kManagedLogMaxChars = 2700;
}

extern "C" void __stdcall PptComLogCallback(int level, int module, const wchar_t* text, int length) noexcept
{
	// 可能在任意托管线程（含 Office 回调线程）调用：只做转码与非阻塞投递，不重入 COM、不等待。
	if (!text || length <= 0) return;
	Inkeys::Log::Level mapped = Inkeys::Log::Level::Debug;
	switch (level)
	{
	case 0: mapped = Inkeys::Log::Level::Debug; break;
	case 1: mapped = Inkeys::Log::Level::Info; break;
	case 2: mapped = Inkeys::Log::Level::Warn; break;
	case 3: mapped = Inkeys::Log::Level::Error; break;
	case 4: mapped = Inkeys::Log::Level::Critical; break;
	default: return;
	}
	// 托管模块号（module 低 8 位）目前只有 0=PptCOM；未知模块号同样归入 PptCOM，不丢弃诊断。
	const Inkeys::Log::Module mappedModule = Inkeys::Log::Module::PptCOM;
	const std::optional<Inkeys::Log::Channel> channel = (module & kManagedLogChannelFlag) != 0
		? std::optional<Inkeys::Log::Channel>(Inkeys::Log::Channel::PptCOM) : std::nullopt;
	char utf8[8192];
	const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, (std::min)(length, kManagedLogMaxChars),
		utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);
	if (bytes <= 0) return;
	std::size_t size = static_cast<std::size_t>(bytes);
	while (size && (utf8[size - 1] == '\n' || utf8[size - 1] == '\r')) --size;
	if (size) (void)Inkeys::Log::TryWrite(mapped, mappedModule, channel, std::string_view(utf8, size));
}

namespace
{
	// 注册/撤销托管日志回调；查询扩展接口失败只记一条 Warn，不影响 PPT 联动。
	void SetPptComLogCallback(const IPptCOMServerPtr& server, bool enable) noexcept
	{
		static std::atomic<bool> queryFailureLogged{ false };
		if (!server) return;
		try
		{
			IPptCOMLoggingPtr logging;
			const HRESULT result = server->QueryInterface(__uuidof(IPptCOMLogging),
				reinterpret_cast<void**>(&logging));
			if (FAILED(result) || !logging)
			{
				if (enable && !queryFailureLogged.exchange(true))
					Inkeys::Log::Warn(Inkeys::Log::Module::Ppt, "PptCOM logging interface unavailable hr=0x{:08X}",
						static_cast<unsigned int>(result));
				return;
			}
			// 回调地址按 64 位整数传递（托管侧 long），避免 IntPtr 在 TLB 中被导出为 32 位而截断。
			(void)logging->SetLogCallback(enable
				? static_cast<__int64>(reinterpret_cast<std::uintptr_t>(&PptComLogCallback)) : 0);
		}
		catch (...)
		{
			if (enable && !queryFailureLogged.exchange(true))
				Inkeys::Log::Warn(Inkeys::Log::Module::Ppt, "PptCOM logging callback registration failed");
		}
	}
}

// -------------------------
// UI 对象


// -------------------------
// ppt 信息

PptImgStruct PptImg = { false }; // 其存储幻灯片放映时产生的图像数据。
PptInfoStateStruct PptInfoState = { -1, -1 }; // 其存储幻灯片放映软件当前的状态，First 代表总幻灯片页数，Second 代表当前幻灯片编号。
PptInfoStateStruct PptInfoStateBuffer = { -1, -1 }; // PptInfoState 的缓冲变量。*1
HWND ppt_show;
wstring ppt_software;

// 版本串由 PPT 监测线程写、设置渲染线程读，统一经锁拷贝，避免读到正在改写的 wstring。
static std::mutex pptComVersionMutex;
static wstring pptComVersion;
static void SetPptComVersion(wstring value)
{
	std::scoped_lock lock(pptComVersionMutex);
	pptComVersion = std::move(value);
}
wstring GetPptComVersion()
{
	std::scoped_lock lock(pptComVersionMutex);
	return pptComVersion;
}
wstring pptComExtraWarning;

// _com_error 的 HRESULT 以真实 8 位十六进制显示（原写法只是在十进制数前拼接 0x）。
static wstring FormatHresultHex(HRESULT hr)
{
	wchar_t text[16]{};
	swprintf_s(text, L"%08X", static_cast<unsigned int>(hr));
	return text;
}

// -------------------------
// Ppt 状态

bool pptTakeoverConsumedInCurrentShow = false;

// -------------------------
// Ppt 主项

bool CheckPptCom()
{
	IPptCOMServerPtr pptCom;
	wstring version;
	wstring extraWarning;
	bool rel = false;

	try
	{
		_com_util::CheckError(pptCom.CreateInstance(_uuidof(PptCOMServer)));
		// 在任何 PptCOM 诊断输出前应用独立开关。
		pptCom->SetConsoleOutputEnabled(
			static_cast<bool>(Inkeys::config.Experimental.Inkeys3.ConsoleOutput.PptCOM));
	}
	catch (_com_error err)
	{
		SetPptComVersion(L"Error: 初始化异常1(C++) " + std::wstring(err.ErrorMessage()) +
			L" (0x" + FormatHresultHex(err.Error()) + L") " +
			std::wstring((wchar_t*)err.Description() ? (wchar_t*)err.Description() : L""));

		return false;
	}
	// 开关之后立即注册托管日志回调；本函数失败返回前撤销，成功时由 GetPptState 在释放对象前撤销。
	SetPptComLogCallback(pptCom, true);
	struct LogCallbackScope
	{
		const IPptCOMServerPtr& server;
		bool keep = false;
		~LogCallbackScope() { if (!keep) SetPptComLogCallback(server, false); }
	} logCallbackScope{ pptCom };

	try
	{
		version = pptCom->CheckCOM();
	}
	catch (_com_error err)
	{
		SetPptComVersion(L"Error: 初始化异常2(C++) " + std::wstring(err.ErrorMessage()) +
			L" (0x" + FormatHresultHex(err.Error()) + L") " +
			std::wstring((wchar_t*)err.Description() ? (wchar_t*)err.Description() : L""));

		return false;
	}

	if (version.find(L"\n") != version.npos)
	{
		extraWarning = version.substr(version.find('\n') + 1);
		version = version.substr(0, version.find('\n'));

		//Testw(pptComExtraWarning);
		//Testw(pptComVersion);

		// TODO ？
	}

	try
	{
		rel = pptCom->Initialization(reinterpret_cast<long*>(&PptInfoState.TotalPage),
			reinterpret_cast<long*>(&PptInfoState.CurrentPage),
			GetOffSignalInteropPointer());
	}
	catch (_com_error err)
	{
		SetPptComVersion(L"Error: 初始化异常3(C++) " + std::wstring(err.ErrorMessage()) +
			L" (0x" + FormatHresultHex(err.Error()) + L") " +
			std::wstring((wchar_t*)err.Description() ? (wchar_t*)err.Description() : L""));

		return false;
	}

	if (!rel)
	{
		SetPptComVersion(L"Error: 初始化异常3(C++) Initialization returned false");
		return false;
	}

	SetPptComVersion(version);
	pptComExtraWarning = extraWarning;
	logCallbackScope.keep = true;
	SetPptComSnapshot(pptCom);

	return true;
}


wstring GetPptTitle()
{
	wstring ret = L"";
	auto pptCom = GetPptComSnapshot();
	if (pptCom == nullptr) return ret;

	try
	{
		ret = bstrToWstring(pptCom->SlideNameIndex());
	}
	catch (_com_error)
	{
	}

	return ret;
}
HWND GetPptShow()
{
	HWND hWnd = NULL;
	auto pptCom = GetPptComSnapshot();
	if (pptCom == nullptr) return hWnd;

	try
	{
		_variant_t result = pptCom->GetPptHwnd();
		hWnd = (HWND)result.llVal;
	}
	catch (_com_error)
	{
	}

	return hWnd;
}
int GetPptSlideShowAnnotationTool(const IPptCOMServerPtr& pptCom)
{
	int toolType = 0;
	if (pptCom == nullptr) return toolType;

	try
	{
		toolType = pptCom->GetSlideShowAnnotationTool();
	}
	catch (_com_error)
	{
	}

	return toolType;
}
bool ExitPptSlideShowAnnotationTool(const IPptCOMServerPtr& pptCom)
{
	bool ret = false;
	if (pptCom == nullptr) return ret;

	try
	{
		ret = pptCom->ExitSlideShowAnnotationTool();
	}
	catch (_com_error)
	{
	}

	return ret;
}
namespace ShutdownTrace = Inkeys::Shutdown::ProgressTrace;

void GetPptState()
{
	Inkeys::Thread::StatusGuard guard("GetPptState");
	ShutdownTrace::Scope workerTrace("ppt-state-worker");

	while (!offSignal)
	{
		if (!CheckPptCom())
		{
			{
				ShutdownTrace::Scope trace("ppt-check-failed-reset");
				ResetPptComSnapshot();
			}
			PptInfoState.TotalPage = PptInfoState.CurrentPage = -1;

			for (int i = 0; i <= 20 && !offSignal; i++)
				this_thread::sleep_for(chrono::milliseconds(100));

			continue;
		}

		int tmp = -1;
		auto pptCom = GetPptComSnapshot();

		try
		{
			if (pptCom != nullptr)
			{
				ShutdownTrace::Scope trace("ppt-managed-service");
				tmp = pptCom->PptComService();
			}
		}
		catch (_com_error err)
		{
			SetPptComVersion(L"Error: 监测异常(C++) " + std::wstring(err.ErrorMessage()) +
				L" (0x" + FormatHresultHex(err.Error()) + L") " +
				std::wstring((wchar_t*)err.Description() ? (wchar_t*)err.Description() : L""));
		}

		PptInfoState.TotalPage = PptInfoState.CurrentPage = -1;
		// 释放本轮 PptCOM 对象前撤销托管日志回调（日志服务 FlushAndStop 在本线程 join 之后）。
		SetPptComLogCallback(pptCom, false);
		{
			ShutdownTrace::Scope trace("ppt-service-snapshot-reset");
			ResetPptComSnapshot();
		}

		if (tmp <= 0)
		{
			for (int i = 0; i <= 20 && !offSignal; i++)
				this_thread::sleep_for(chrono::milliseconds(100));
		}
	}
}

static void NavigatePptSlides(const PptSessionToken& session, bool next)
{
	Inkeys::Drawing::Draw3::RequestShapeEditorFocusLoss();
	const auto server = GetPptComSnapshot();
	if (!server || !IsCurrentPptSession(session)) return;
	try
	{
		PptPerf::Scope callTrace(PptPerfRecorder(), "native-com", PptPerf::current, PptPerf::current.parent != 0);
		IPptCOMSessionNavigationPtr navigation;
		const auto hr = server->QueryInterface(__uuidof(IPptCOMSessionNavigation),
			reinterpret_cast<void**>(&navigation));
		if (!IsCurrentPptSession(session)) return;
		if (navigation)
		{
			// 不能在托管入口重新认领已经切换的场次。拒绝或异常后均不重放。
			const auto result = navigation->NavigateIfSession(static_cast<__int64>(session.showSessionRevision),
				static_cast<__int64>(session.bindingRevision), next ? VARIANT_TRUE : VARIANT_FALSE);
			callTrace.Result(result == 1 ? "returned" : "rejected");
		}
		else if (hr == E_NOINTERFACE)
		{
			// 仅旧 DLL 保留原来的无参场次兼容路径。
			if (next) server->NextSlideShow(false);
			else server->PreviousSlideShow();
			callTrace.Result("returned");
		}
	}
	catch (const _com_error& error)
	{
		PptPerfRecorder().Instant("native-com-error", PptPerf::current, "com-error", error.Error());
	}
}
void EndPptShow()
{
	// 放映操作（含只推进动画的按键）先让图形编辑框失焦并落定，再执行放映命令。
	Inkeys::Drawing::Draw3::RequestShapeEditorFocusLoss();
	auto pptCom = GetPptComSnapshot();
	if (pptCom == nullptr) return;

	try
	{
		FocusPptShow();
		pptCom->EndSlideShow();
	}
	catch (_com_error)
	{
	}

	return;
}
void ViewPptShow()
{
	auto pptCom = GetPptComSnapshot();
	if (pptCom == nullptr) return;

	try
	{
		FocusPptShow();
		pptCom->ViewSlideShow();
	}
	catch (_com_error)
	{
	}

	return;
}
namespace
{
	IPptCOMNavigationPtr QueryPptNavigationApi(const IPptCOMServerPtr& server)
	{
		IPptCOMNavigationPtr result;
		if (server) (void)server->QueryInterface(__uuidof(IPptCOMNavigation),
			reinterpret_cast<void**>(&result));
		return result;
	}

	IPptCOMSessionStatePtr QueryPptSessionApi(const IPptCOMServerPtr& server)
	{
		IPptCOMSessionStatePtr result;
		if (server) (void)server->QueryInterface(__uuidof(IPptCOMSessionState),
			reinterpret_cast<void**>(&result));
		return result;
	}
	std::uint64_t PptProcessStartTime(DWORD processId)
	{
		if (!processId) return 0;
		const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
		if (!process) return 0;
		FILETIME created{}, exited{}, kernel{}, user{};
		const bool read = GetProcessTimes(process, &created, &exited, &kernel, &user) != 0;
		CloseHandle(process);
		return read ? (static_cast<std::uint64_t>(created.dwHighDateTime) << 32)
			| created.dwLowDateTime : 0;
	}
	PptFocusState CapturePptFocusState(const PptSessionToken& token)
	{
		if (pptFocusTestHooks) return pptFocusTestHooks->state;
		PptFocusState state;
		state.session = CapturePptSession();
		state.controlAvailable = pptControlAvailable.load(std::memory_order_acquire)
			&& pptWindowControlAvailable.load(std::memory_order_acquire)
			&& token.serviceGeneration == pptComGeneration.load(std::memory_order_acquire);
		state.workspaceAllowed = !WhiteboardTransactionActive()
			&& Inkeys::UI::Bar::PptBusinessFocusAllowed();
		const HWND settings = Inkeys::Window::GetService().Handle(Inkeys::Window::WindowRole::Setting);
		state.modalActive = pptExitDialogActive.load() || Inkeys::UI::MessageBox::IsShowing()
			|| Inkeys::UI::Setting::IsVisible() || (settings && IsWindowVisible(settings));
		const HWND target = reinterpret_cast<HWND>(token.showWindow);
		state.targetExists = target && IsWindow(target);
		state.targetVisible = state.targetExists && IsWindowVisible(target);
		DWORD processId = 0;
		if (state.targetExists) GetWindowThreadProcessId(target, &processId);
		state.targetProcessId = processId;
		state.targetProcessStartTime = PptProcessStartTime(processId);
		state.foreground = CapturePptForeground();
		return state;
	}
	bool FocusPptSession(const PptFocusRequest& request)
	{
		PptPerf::Scope focusTrace(PptPerfRecorder(), "native-focus", PptPerf::current, PptPerf::current.parent != 0);
		const auto state = CapturePptFocusState(request.session);
		if (!Inkeys::Business::CanFocusPptSession(request, state))
		{
			focusTrace.Result("not-allowed");
			return false;
		}
		if (state.foreground.window == request.session.showWindow)
		{
			focusTrace.Result("already-foreground");
			return true;
		}
		if (!IsCurrentPptSession(request.session))
		{
			focusTrace.Result("stale-session");
			return false;
		}
		if (pptFocusTestHooks)
		{
			++pptFocusTestHooks->activations;
			pptFocusTestHooks->state.foreground = {
				request.session.showWindow, request.session.processId };
			focusTrace.Result("test");
			return true;
		}
		const HWND target = reinterpret_cast<HWND>(request.session.showWindow);
		(void)SetForegroundWindow(target);
		const bool focused = GetForegroundWindow() == target;
		if (!focused) Inkeys::Log::Debug(Inkeys::Log::Module::Ppt, "foreground handoff denied session={}", request.session.localSession);
		focusTrace.Result(focused ? "focused" : "denied");
		return focused;
	}
	bool FocusPptSession(const PptSessionToken& token)
	{
		const auto foreground = CapturePptForeground();
		// 无入队上下文的旧入口仍只从本程序/当前 Office 交接，不扩大其前台权限。
		if (foreground.processId != GetCurrentProcessId() && foreground.processId != token.processId)
			return false;
		return FocusPptSession(PptFocusRequest{ token, foreground });
	}
	void SuspendContinuousInkTarget(const Inkeys::Drawing::Draw3::Bridge::PresentationTarget& target)
	{
		namespace D3 = Inkeys::Drawing::Draw3;
		const auto identity = D3::Bridge::ReadyIdentityFor(target);
		// 挂起会要求下次发布刷新目标版本，同一按压对同一页只挂起一次。
		if (pptContinuousInkGate.suspended &&
			pptContinuousInkGate.suspended->sessionRevision == identity.sessionRevision &&
			pptContinuousInkGate.suspended->targetRevision == identity.targetRevision) return;
		if (D3::SetProductPresentationInputSuspended(identity, true))
			pptContinuousInkGate.suspended = identity;
	}

	void DispatchContinuousEnd(const PptUiBusinessRequest& request)
	{
		if (offSignal || pptComGeneration.load(std::memory_order_acquire) != request.session.serviceGeneration) return;
		const auto api = QueryPptNavigationApi(GetPptComSnapshot());
		if (!api || offSignal || pptComGeneration.load(std::memory_order_acquire) != request.session.serviceGeneration) return;
		try { api->EndContinuousNavigation(static_cast<__int64>(request.pressId)); }
		catch (const _com_error& error)
		{
			PptPerfRecorder().Instant("native-com-error", PptPerf::current, "continuous-end", error.Error());
		}
	}

	void DispatchPptRepeat(const PptUiBusinessRequest& request, bool next)
	{
		auto readPress = [&]() -> PptContinuousPress
		{
			if (!RepeatStillCurrent(request))
			{
				RetireContinuousPress(request.pressId);
				return {};
			}
			lock_guard lock(pptContinuousMutex);
			return MatchesPptRepeatPress(request.pressId, request.session,
				pptContinuousPress.id, pptContinuousPress.session)
				? pptContinuousPress : PptContinuousPress{};
		};
		auto markLegacy = [&]
		{
			lock_guard lock(pptContinuousMutex);
			if (pptContinuousPress.id == request.pressId && !pptContinuousPress.entered)
				pptContinuousPress.legacy = true;
		};
		auto press = readPress();
		if (!press.id) return;
		const auto server = GetPptComSnapshot();
		if (!readPress().id) return;
		const auto api = press.legacy ? IPptCOMNavigationPtr{} : QueryPptNavigationApi(server);
		if (!api)
		{
			if (press.entered)
			{
				RetireContinuousPress(request.pressId);
				return;
			}
			markLegacy();
			if (!readPress().id) return;
			NavigatePptSlides(request.session, next);
			return;
		}
		if (!readPress().id) return;
		const auto session = static_cast<__int64>(request.session.showSessionRevision);
		const auto binding = static_cast<__int64>(request.session.bindingRevision);
		const auto pressId = static_cast<__int64>(request.pressId);
		try
		{
			PptPerf::Scope callTrace(PptPerfRecorder(), "native-com", PptPerf::current, PptPerf::current.parent != 0);
			if (!press.entered)
			{
				const auto result = api->BeginContinuousNavigation(session, binding, pressId);
				if (!readPress().id) return;
				if (result == -2) return;
				if (result != 1)
				{
					markLegacy();
					return;
				}
				lock_guard lock(pptContinuousMutex);
				if (pptContinuousPress.id != request.pressId) return;
				pptContinuousPress.entered = true;
				const auto suspended = Inkeys::Business::MatchesContinuousPptInkSession(
					pptContinuousInkGate.session, request.session)
					? pptContinuousInkGate.suspended : std::nullopt;
				pptContinuousInkGate = { request.pressId, request.session, suspended };
				pptContinuousInkSession.store(request.session.localSession, std::memory_order_release);
				const auto bridge = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
				if (bridge.presentationTarget && bridge.presentationTarget->sessionRevision == request.session.localSession &&
					bridge.presentationTarget->bindingRevision == request.session.bindingRevision)
					SuspendContinuousInkTarget(*bridge.presentationTarget);
			}
			Inkeys::Drawing::Draw3::RequestShapeEditorFocusLoss();
			press = readPress();
			if (!press.id) return;
			const auto now = chrono::steady_clock::now();
			const bool readPage = Inkeys::Business::ShouldReadContinuousPptPage(press.lastAdmittedReadTime, now);
			const auto result = api->NavigateContinuous(session, binding, pressId,
				next ? VARIANT_TRUE : VARIANT_FALSE, readPage ? VARIANT_TRUE : VARIANT_FALSE);
			if (result != 1) RetireContinuousPress(request.pressId);
			else if (readPage)
			{
				lock_guard lock(pptContinuousMutex);
				if (pptContinuousPress.id == request.pressId) pptContinuousPress.lastAdmittedReadTime = now;
			}
			callTrace.Result(result == 1 ? "returned" : "continuous-rejected");
		}
		catch (const _com_error& error)
		{
			RetireContinuousPress(request.pressId);
			PptPerfRecorder().Instant("native-com-error", PptPerf::current, "com-error", error.Error());
		}
	}

	bool DispatchPptFocusBusinessAction(const PptUiBusinessRequest& request)
	{
		const auto command = request.command;
		if (command != PptUiBusinessCommand::Focus && command != PptUiBusinessCommand::Previous
			&& command != PptUiBusinessCommand::Next) return false;
		if (!IsCurrentPptSession(request.session))
		{
			PptPerfRecorder().Instant("native-discard", PptPerf::current, "stale-session");
			return true;
		}
		// 已排队的翻页不能跨白板意图往返；只约束 page action，不误退有效的显式焦点请求。
		if(command!=PptUiBusinessCommand::Focus && (!request.inputWorkspaceEpoch
			|| request.inputWorkspaceEpoch!=(request.repeat ? PptInputWorkspaceEpoch() : PptNavigationWorkspaceEpoch())))
		{
			if (request.repeat) RetireContinuousPress(request.pressId);
			PptPerfRecorder().Instant("native-discard", PptPerf::current, "workspace-rejected");
			return true;
		}
		if (command == PptUiBusinessCommand::Previous)
		{
			if (pptFocusTestHooks) ++pptFocusTestHooks->previous;
			else if (request.repeat) DispatchPptRepeat(request, false);
			else NavigatePptSlides(request.session, false);
		}
		// 已核实场次和工作区即可手动尝试翻页。长按仍须有真实页，不能自动翻过结束页。
		else if (command == PptUiBusinessCommand::Next && (!request.repeat || PptInfoState.CurrentPage > 0))
		{
			if (pptFocusTestHooks) ++pptFocusTestHooks->next;
			else if (request.repeat) DispatchPptRepeat(request, true);
			else NavigatePptSlides(request.session, true);
		}
		else if (command == PptUiBusinessCommand::Next)
		{
			if (request.repeat) RetireContinuousPress(request.pressId);
			PptPerfRecorder().Instant("native-discard", PptPerf::current, "no-page");
		}
		// Down/Up、Move 与长按不会改变前台身份；不得用 LastInput 变化取消正常翻页交接。
		(void)FocusPptSession(PptFocusRequest{ request.session, request.focusForeground });
		return true;
	}
}
void FocusPptShow()
{
	(void)FocusPptSession(CapturePptSession());
}

int RunPptFocusProductionTest() noexcept
{
	try
	{
		if (Inkeys::Window::GetService().Running() || Inkeys::Drawing::Draw3::ProductRunning()
			|| pptFocusTestHooks || WhiteboardTransactionActive()) return 2;
		Inkeys::Testing::WorkspaceSceneScope sceneFixture;
		if (!sceneFixture) return 2;
		{
			lock_guard lock(pptUiBusinessMutex);
			if (!pptUiBusinessCommands.empty()) return 2;
		}
		struct Restore
		{
			PptSessionToken session = CapturePptSession();
			std::uint64_t generation = pptComGeneration.load();
			bool control = pptControlAvailable.load();
			bool window = pptWindowControlAvailable.load();
			bool outstanding = pptUiPageCommandOutstanding.load();
			PptInfoStateStruct page = PptInfoState;
			~Restore()
			{
				RequestWhiteboardActive(false);
				pptFocusTestHooks = nullptr;
				{ lock_guard lock(pptSessionMutex); currentPptSession = session; }
				pptComGeneration = generation;
				pptControlAvailable = control;
				pptWindowControlAvailable = window;
				pptUiPageCommandOutstanding = outstanding;
				PptInfoState = page;
				lock_guard lock(pptUiBusinessMutex);
				pptUiBusinessCommands.clear();
			}
		} restore;
		int failures = 0;
		const auto check = [&](bool ok, const char* label)
		{
			if (!ok) { ++failures; std::fprintf(stderr, "[PptFocusProduction] FAIL: %s\n", label); }
		};
		const PptSessionToken session{ 101, 202, 303, 404, 505, 606, true, true, 707 };
		const PptFocusForeground external{ 801, 802 };
		PptFocusTestHooks fake;
		fake.state = { session, external, true, true, false, true, true,
			session.processId, session.processStartTime };
		pptFocusTestHooks = &fake;
		{ lock_guard lock(pptSessionMutex); currentPptSession = session; }
		pptComGeneration = session.serviceGeneration;
		pptControlAvailable = true;
		pptWindowControlAvailable = true;
		PptInfoState = { 2, 3 };
		if (!sceneFixture.Set(WorkspaceScene::Presentation)) return 2;
		const auto pop = [&]
		{
			PptUiBusinessRequest request;
			{
				lock_guard lock(pptUiBusinessMutex);
				check(!pptUiBusinessCommands.empty(), "request-enqueued");
				if (pptUiBusinessCommands.empty()) return request;
				request = pptUiBusinessCommands.front();
				pptUiBusinessCommands.pop_front();
			}
			pptUiPageCommandOutstanding = false;
			return request;
		};
		// 真正的入队/消费分支，只有 HWND 和 COM sink 由探针替换。
		for (const auto command : { PptUiBusinessCommand::Previous, PptUiBusinessCommand::Next,
			PptUiBusinessCommand::Next })
		{
			fake.state.foreground = external;
			QueuePptUiBusinessCommand(command);
			const auto request = pop();
			check(request.focusForeground.window == external.window
				&& request.focusForeground.processId == external.processId,
				"noactivate-click-retains-enqueue-foreground");
			check(DispatchPptFocusBusinessAction(request), "page-dispatch-handled");
		}
		check(fake.previous == 1 && fake.next == 2 && fake.activations == 3,
			"normal-up-move-and-longpress-do-not-cancel-focus");
		fake.state.foreground = external;
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next);
		const auto switched = pop();
		fake.state.foreground = { 901, 902 };
		(void)DispatchPptFocusBusinessAction(switched);
		check(fake.next == 3 && fake.activations == 3,
			"queued-foreground-switch-blocks-focus-without-changing-com-command");
		fake.state.foreground = external;
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next);
		const auto stale = pop();
		{ lock_guard lock(pptSessionMutex); ++currentPptSession.localSession; }
		(void)DispatchPptFocusBusinessAction(stale);
		check(fake.next == 3 && fake.activations == 3, "old-session-does-not-dispatch-or-focus");
		{ lock_guard lock(pptSessionMutex); currentPptSession = session; }
		for (int state = 0; state != 2; ++state)
		{
			fake.state.modalActive = state == 0;
			fake.state.workspaceAllowed = state != 1;
			QueuePptUiBusinessCommand(PptUiBusinessCommand::Focus);
			(void)DispatchPptFocusBusinessAction(pop());
		}
		check(fake.activations == 3, "modal-and-whiteboard-block-focus");
		fake.state.modalActive = false;
		fake.state.workspaceAllowed = true;
		FocusPptShow();
		check(fake.activations == 3, "legacy-focus-does-not-gain-external-foreground-permission");
		QueuePptEntryFocus(true, true, false, session);
		for (int heartbeat = 0; heartbeat != 100; ++heartbeat)
			QueuePptEntryFocus(false, true, true, session);
		check(pptUiBusinessCommands.empty(), "hidden-entry-and-heartbeats-never-enqueue-focus");
		QueuePptEntryFocus(true, true, true, session);
		(void)DispatchPptFocusBusinessAction(pop());
		check(fake.activations == 4 && pptUiBusinessCommands.empty(), "visible-entry-focuses-once");
		auto windowless = session;
		windowless.showWindow = 0;
		fake.state.foreground = external;
		QueuePptEntryFocus(Inkeys::Business::IsFirstPptWindowAcquisition(windowless,
			session.showWindow), true, true, session);
		(void)DispatchPptFocusBusinessAction(pop());
		check(fake.activations == 5, "first-trusted-window-acquisition-focuses-once");
		fake.state.foreground = external;
		// ppt_show 可暂时清空，但保留的 session.showWindow 证明这不是首次取得窗口。
		for (int publication = 0; publication != 3; ++publication)
			QueuePptEntryFocus(Inkeys::Business::IsFirstPptWindowAcquisition(session,
				session.showWindow), true, true, session);
		check(fake.activations == 5 && pptUiBusinessCommands.empty(),
			"known-window-recovery-and-repeat-publication-do-not-refocus-background-show");
		// 读页失败后仍可回退。重复点击不积压，结束页前的待定单击仍可送达。
		PptInfoState = { -1, 3 };
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Previous);
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Previous);
		check(pptUiBusinessCommands.size() == 1, "waiting-previous-no-duplicate");
		(void)DispatchPptFocusBusinessAction(pop());
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next);
		(void)DispatchPptFocusBusinessAction(pop());
		check(fake.previous == 2 && fake.next == 4, "waiting-both-directions-reach-show");
		// 上一页在途时的前进不能另走退出队列。回退完成后旧图标也只投递方向。
		Inkeys::Business::QueuePptInputDirection(session, false);
		Inkeys::Business::QueuePptInputDirection(session, true);
		check(pptUiBusinessCommands.size() == 1, "end-screen-wheel-shares-navigation-gate");
		(void)DispatchPptFocusBusinessAction(pop());
		Inkeys::Business::QueuePptInputDirection(session, true);
		PptInfoState = { 2, 3 };
		const auto returnedPage = pop();
		check(returnedPage.command == PptUiBusinessCommand::Next &&
			DispatchPptFocusBusinessAction(returnedPage), "old-end-icon-never-forces-exit");
		PptInfoState = { -1, -1 };
		for (const bool next : { false, true })
		{
			Inkeys::Business::QueuePptInputDirection(session, next);
			(void)DispatchPptFocusBusinessAction(pop());
		}
		check(fake.previous == 4 && fake.next == 6, "same-show-without-count-allows-both-directions");
		pptControlAvailable = false;
		Inkeys::Business::QueuePptInputDirection(session, true);
		check(pptUiBusinessCommands.empty(), "unverified-show-rejects-wheel");
		pptControlAvailable = true;
		PptInfoState = { 2, 3 };
		const int previousBefore=fake.previous,nextBefore=fake.next,focusBefore=fake.activations;
		const auto initialWorkspace=PptInputWorkspaceEpoch();
		// 模拟点击通过 UI 检查后、业务入队前换场或工作区已失效。
		auto staleClick = session;
		++staleClick.localSession;
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next, 0, &staleClick, nullptr, initialWorkspace);
		(void)DispatchPptFocusBusinessAction(pop());
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next, 0, &session, nullptr, 0);
		(void)DispatchPptFocusBusinessAction(pop());
		check(fake.next == nextBefore, "single-click-does-not-recapture-show-or-workspace");
		fake.state.foreground=external;
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Previous);const auto beforeWhiteboard=pop();
		RequestWhiteboardActive(true);
		check(!PptInputWorkspaceEpoch(),"whiteboard-intent-closes-page-admission");
		(void)DispatchPptFocusBusinessAction(beforeWhiteboard);
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next);const auto duringWhiteboard=pop();
		RequestWhiteboardActive(true);
		RequestWhiteboardActive(false);
		check(sceneFixture.Set(WorkspaceScene::Presentation),"fixture-commits-primary-after-whiteboard-return");
		const auto returnedWorkspace=PptInputWorkspaceEpoch();
		check(returnedWorkspace && returnedWorkspace!=initialWorkspace,"whiteboard-return-advances-page-input-identity");
		(void)DispatchPptFocusBusinessAction(duringWhiteboard);
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next);const auto beforeRoundtrip=pop();
		RequestWhiteboardActive(true);RequestWhiteboardActive(false);
		check(sceneFixture.Set(WorkspaceScene::Presentation),"fixture-commits-primary-after-page-roundtrip");
		(void)DispatchPptFocusBusinessAction(beforeRoundtrip);
		check(fake.previous==previousBefore && fake.next==nextBefore && fake.activations==focusBefore,
			"queued-previous-next-cannot-run-during-or-across-whiteboard-roundtrip");
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Previous);const auto validPrevious=pop();
		const auto unchangedWorkspace=PptInputWorkspaceEpoch();RequestWhiteboardActive(false);
		check(PptInputWorkspaceEpoch()==unchangedWorkspace,"repeated-whiteboard-off-keeps-current-page-input");
		(void)DispatchPptFocusBusinessAction(validPrevious);
		fake.state.foreground=external;
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Next);(void)DispatchPptFocusBusinessAction(pop());
		check(fake.previous==previousBefore+1 && fake.next==nextBefore+1 && fake.activations==focusBefore+2,
			"same-session-page-actions-and-focus-remain-valid-after-return");
		fake.state.foreground=external;
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Focus);const auto focusRequest=pop();
		RequestWhiteboardActive(true);RequestWhiteboardActive(false);
		check(sceneFixture.Set(WorkspaceScene::Presentation),"fixture-commits-primary-after-focus-roundtrip");
		(void)DispatchPptFocusBusinessAction(focusRequest);
		check(fake.activations==focusBefore+3,"valid-explicit-focus-is-not-retired-by-page-only-epoch");
		std::fprintf(stderr, "[PptFocusProduction] failures=%d\n", failures);
		return failures == 0 ? 0 : 1;
	}
	catch (...) { std::fputs("[PptFocusProduction] FAIL: exception\n", stderr); return 1; }
}

bool StartPptTakeoverAnnotation(int toolType, std::uint64_t expectedRevision)
{
	if (toolType < static_cast<int>(PptAnnotationTool::Pen) ||
		toolType > static_cast<int>(PptAnnotationTool::Highlighter)) return false;
	if (!ChangeStateModeToPptAnnotation(
		static_cast<PptAnnotationTool>(toolType), expectedRevision)) return false;
	DesktopBarInstance().UpdateRendering();
	return true;
}

bool PptSessionActive()
{
	return CapturePptSession().active;
}

void PptInfo()
{
	Inkeys::Thread::StatusGuard guard("PptInfo");
	namespace D3 = Inkeys::Drawing::Draw3;
	using namespace Inkeys::Business;
	std::uint64_t localSessionSequence = 0;
	std::uint64_t observedServiceGeneration = UINT64_MAX;
	std::uint64_t observedStateRevision = 0;
	IPptCOMSessionStatePtr sessionApi;
	std::optional<PptSessionSnapshot> cachedState;
	PptTargetCache targetCache;
	auto& cachedTarget = targetCache.target;
	int lastRawPage = -2, lastRawTotal = -2;
	std::int64_t firstObservationQpc = 0, descriptorAcceptanceQpc = 0;
	std::uint64_t tracedTargetRevision = 0;
	std::uint64_t loggedDocumentReadyRevision = 0, loggedUiReadyRevision = 0;
	bool observationPending = false;
	int publishedPage = -2, publishedTotal = -2;
	std::uint64_t publishedTarget = UINT64_MAX, publishedSession = 0;
	auto publishedPageMode = Inkeys::UI::Ppt::PageStateMode::Pending;
	bool publishedContinuousInkClosed = false, publishedEndScreen = false;
	int publishedVisible = -1;
	auto nextVisibility = chrono::steady_clock::time_point::min();
	auto nextMaintenance = chrono::steady_clock::time_point::min();
	const char* inkBlockLogged = nullptr;
	auto inkBlockedSince = chrono::steady_clock::now();
	std::string lastIssue;
	auto ReportIssue = [&](std::string issue)
	{
		if (lastIssue == issue) return;
		lastIssue = std::move(issue);
		if (!lastIssue.empty())
			Inkeys::Log::Warn(Inkeys::Log::Module::Ppt, "session state unavailable: {}", lastIssue);
	};
	auto TraceTrueExit = [](const char* reason, const PptSessionToken& session)
	{
		static const bool enabled = []
		{
			wchar_t value[8]{};
			return GetEnvironmentVariableW(L"INKEYS_PPT_EXIT_TRACE", value, 8) > 0 &&
				value[0] == L'1';
		}();
		if (enabled)
			Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "[PptExitSurface] edge={} session={} service={} show={} binding={}",
				reason, session.localSession, session.serviceGeneration,
				session.showSessionRevision, session.bindingRevision);
	};
	auto EndSession = [&]
	{
		auto session = CapturePptSession();
		Inkeys::UI::Ppt::ClearNavigationWaiting(session.localSession);
		TracePptNavigation("session-clear", session.localSession, 0, "none");
		if (!session.active) return;
		pptControlAvailable.store(false, std::memory_order_release);
		pptWindowControlAvailable.store(false, std::memory_order_release);
		{
			lock_guard lock(pptSessionMutex);
			currentPptSession.active = false;
			expectedPptUiTarget.reset();
		}
		Inkeys::UI::Ppt::PublishSession(session.localSession, false, nullptr);
		// 真正结束放映才注销；打开白板不经过此处，状态保留。
		Inkeys::UI::Bar::RetirePptStatusIndicator(session.localSession);
		Inkeys::UI::Freeze::SetPresentationActive(false);
		pptTakeoverConsumedInCurrentShow = false;
		ppt_show = nullptr;
		ppt_software.clear();
		PptImg.IsSave = false;
		PptImg.IsSaved.clear();
		PptImg.Image.clear();
		PptInfoStateBuffer = { -1, -1 };
		cachedTarget.reset();
		DesktopBarInstance().UpdateRendering();
	};
	while (!offSignal)
	{
		// 先取得等待基准；判断 ready 以后不能换成一个刚更新的 revision。
		const auto runtimeBefore = D3::ProductRuntimeSnapshot();
		const int rawPage = PptInfoState.CurrentPage;
		const int rawTotal = PptInfoState.TotalPage;
		LARGE_INTEGER observationQpc{};
		QueryPerformanceCounter(&observationQpc);
		const bool rawChanged = rawPage != lastRawPage || rawTotal != lastRawTotal;
		if (rawChanged)
		{
			firstObservationQpc = observationQpc.QuadPart;
			observationPending = true;
			lastRawPage = rawPage; lastRawTotal = rawTotal;
		}
		const auto serviceGeneration = pptComGeneration.load(std::memory_order_acquire);
		const auto server = GetPptComSnapshot();
		if (serviceGeneration != observedServiceGeneration)
		{
			sessionApi = QueryPptSessionApi(server);
			observedServiceGeneration = serviceGeneration;
			observedStateRevision = 0;
			cachedState.reset();
			cachedTarget.reset();
		}
		bool stateReliable = false;
		bool exitedThisTick = false;
		std::uint64_t exitModeRevision = 0;
		std::uint64_t exitWorkspaceEpoch = 0;
		bool descriptorChanged = false;
		PptLifecycle lifecycle = PptLifecycle::Unknown;
		PptPageStatus pageStatus = PptPageStatus::Unknown;
		std::optional<D3::PresentationDescriptor> legacyDescriptor;
		try
		{
			if (sessionApi)
			{
				const auto json = bstrToWstring(sessionApi->GetSlideShowState(
					static_cast<__int64>(observedStateRevision)));
				if (!json.empty())
				{
					auto parsed = ParsePptSessionSnapshot(json);
					if (parsed.snapshot && parsed.snapshot->stateRevision >= observedStateRevision)
					{
						cachedState = std::move(parsed.snapshot);
						observedStateRevision = cachedState->stateRevision;
						descriptorChanged = true;
						if (!observationPending) firstObservationQpc = observationQpc.QuadPart;
						ReportIssue({});
					}
					else { ReportIssue(parsed.error); cachedState.reset(); }
				}
				stateReliable = cachedState.has_value();
				if (cachedState)
				{
					lifecycle = cachedState->lifecycle;
					pageStatus = cachedState->pageStatus;
				}
			}
			else if (server)
			{
				// 旧 DLL 保留既有可信 descriptor 路径；确认退出不会使用此降级身份。
				stateReliable = true;
				lifecycle = rawTotal > 0 ? PptLifecycle::Active : PptLifecycle::Inactive;
				if (rawPage > 0 && rawTotal > 0)
				{
					auto parsed = D3::ParsePresentationDescriptorJson(
						bstrToWstring(server->GetPresentationDescriptor()));
					legacyDescriptor = std::move(parsed.descriptor);
					pageStatus = legacyDescriptor ? PptPageStatus::Valid : PptPageStatus::Unknown;
					descriptorChanged = true;
				}
				else if (rawTotal > 0 && rawPage < 0) pageStatus = PptPageStatus::EndScreen;
			}
		}
		catch (const _com_error& error)
		{
			ReportIssue("com:" + std::to_string(static_cast<long>(error.Error())));
		}
		if (serviceGeneration != pptComGeneration.load(std::memory_order_acquire))
			stateReliable = false;
		const D3::PresentationDescriptor* descriptor = sessionApi
			? (cachedState ? &cachedState->descriptor : nullptr)
			: (legacyDescriptor ? &*legacyDescriptor : nullptr);
		if (stateReliable && lifecycle == PptLifecycle::Inactive)
		{
			const auto ending = CapturePptSession();
			exitedThisTick = ending.active;
			if (ending.active)
			{
				// 工具收尾固定退出边沿的权限，不能借稍后场景发布的新 epoch 跨越白板往返。
				exitWorkspaceEpoch = PptInputWorkspaceEpoch();
				exitModeRevision = StateModeTransitionRevision();
			}
			if (ending.active) TraceTrueExit("inactive", ending);
			EndSession();
		}
		const bool ownerActive = stateReliable && sessionApi && cachedState
			&& CanStartPptControlSession(*cachedState);
		auto controlPage = ownerActive
			? ResolvePptControlPage(*cachedState, rawPage, rawTotal) : PptControlPage{};
		bool trustedPage = stateReliable && lifecycle == PptLifecycle::Active
			&& pageStatus == PptPageStatus::Valid && descriptor
			&& rawPage > 0 && rawTotal > 0
			&& descriptor->currentPage == static_cast<std::uint32_t>(rawPage)
			&& descriptor->totalPage == static_cast<std::uint32_t>(rawTotal);
		bool trustedEndScreen = stateReliable && sessionApi &&
			lifecycle == PptLifecycle::Active && pageStatus == PptPageStatus::EndScreen &&
			descriptor && descriptor->status == D3::PresentationDescriptorStatus::StableSlideIds &&
			// raw 已回到真实页或总数已变时，旧结束页拓扑不能继续开放写入。
			controlPage.known && controlPage.currentPage == -1 &&
			descriptor->currentPage == 0 && descriptor->totalPage > 0;
		auto session = CapturePptSession();
		bool confirmedEnd = false;
		bool controlSessionAvailable = false;
		bool windowControlAvailable = false;
		bool focusAfterStart = false;
		if (session.active && session.showWindow != 0)
		{
			const HWND capturedWindow = reinterpret_cast<HWND>(session.showWindow);
			DWORD ownerProcess = 0;
			// COM/服务槽暂时不可用不是退出；已销毁或被别的进程复用的窗口才证明旧场次结束。
			const bool windowExists = IsWindow(capturedWindow) != 0;
			if (windowExists) GetWindowThreadProcessId(capturedWindow, &ownerProcess);
			if (IsPptWindowConfirmedEnded(session, windowExists, ownerProcess,
				PptProcessStartTime(ownerProcess)) && MatchesPptSession(session, CapturePptSession()))
			{
				confirmedEnd = true;
				exitedThisTick = true;
				exitWorkspaceEpoch = PptInputWorkspaceEpoch();
				exitModeRevision = StateModeTransitionRevision();
				TraceTrueExit(!windowExists ? "show-window-lost" : "show-window-reused", session);
				EndSession();
				session = CapturePptSession();
			}
		}
		else if (IsWindowlessPptServiceEnded(session, serviceGeneration))
		{
			// 服务清理可能快于本线程采样，错过 Inactive；没有窗口可查时画布不能因此留在桌面上。
			confirmedEnd = true;
			exitedThisTick = true;
			exitWorkspaceEpoch = PptInputWorkspaceEpoch();
			exitModeRevision = StateModeTransitionRevision();
			TraceTrueExit("service-ended", session);
			EndSession();
			session = CapturePptSession();
		}
		if (stateReliable && lifecycle == PptLifecycle::Active && descriptor
			&& (ownerActive || trustedPage || pageStatus == PptPageStatus::EndScreen))
		{
			const auto showRevision = sessionApi ? cachedState->showSessionRevision : 0;
			HWND showWindow = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(descriptor->slideShowHwnd));
			if (!showWindow && !sessionApi) showWindow = GetPptShow();
			DWORD processId = 0;
			if (showWindow && IsWindow(showWindow)) GetWindowThreadProcessId(showWindow, &processId);
			const bool descriptorWindowMatches = processId != 0 &&
				(descriptor->applicationProcessId == 0 ||
					processId == static_cast<DWORD>(descriptor->applicationProcessId));
			// 扩展会话一旦可靠结束，迟到的同场缓存不能以复用 HWND 再次开启。
			const bool endedSessionSnapshot = sessionApi && !session.active && session.localSession != 0 &&
				session.serviceGeneration == serviceGeneration && session.showSessionRevision == showRevision
				&& session.bindingRevision == descriptor->bindingRevision;
			// 窗口只授权焦点与主栏定位；书写和翻页由 COM 场次、文稿与页码决定。
			const auto admission = ResolvePptShowAdmission(ownerActive,
				descriptorWindowMatches, endedSessionSnapshot);
			if (!admission.ink)
			{
				trustedPage = false;
				trustedEndScreen = false;
			}
			const bool controlSessionAllowed = admission.control;
			if (!controlSessionAllowed) controlPage = {};
			if (controlSessionAllowed &&
				(!session.active || session.serviceGeneration != serviceGeneration
				|| session.showSessionRevision != showRevision
				|| session.bindingRevision != descriptor->bindingRevision
				|| (!sessionApi && session.showWindow != reinterpret_cast<std::uintptr_t>(showWindow))))
			{
				EndSession();
				session = { ++localSessionSequence, serviceGeneration, showRevision,
					descriptor->bindingRevision, descriptorWindowMatches
						? reinterpret_cast<std::uintptr_t>(showWindow) : 0,
					descriptorWindowMatches ? processId : 0, true, sessionApi != nullptr,
					descriptorWindowMatches ? PptProcessStartTime(processId) : 0 };
				{
					lock_guard lock(pptSessionMutex);
					currentPptSession = session;
				}
				ppt_show = reinterpret_cast<HWND>(session.showWindow);
				std::wstringstream title(GetPptTitle());
				wstring pptTitle;
				getline(title, pptTitle);
				getline(title, ppt_software);
				ppt_software = ppt_software.find(L"WPS") != std::wstring::npos ? L"WPS" : L"PowerPoint";
				pptTakeoverConsumedInCurrentShow = false;
				Inkeys::UI::Ppt::PublishSession(session.localSession, true, ppt_show);
				// 只在新场次开始边沿发布；同场窗口重新锚定不算新出现。
				Inkeys::UI::Bar::PublishPptStatusIndicator(session.localSession, ppt_software == L"WPS");
				Inkeys::UI::Freeze::SetPresentationActive(true);
				DesktopBarInstance().UpdateRendering();
				focusAfterStart = descriptorWindowMatches;
				descriptorChanged = true;
				Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "[PptShow] session={} provider={} window={}",
					session.localSession, descriptor->provider, descriptorWindowMatches ? "ready"
						: descriptor->slideShowHwnd ? "unverified" : "missing");
			}
			else if (controlSessionAllowed && descriptorWindowMatches &&
				(session.showWindow != reinterpret_cast<std::uintptr_t>(showWindow)
					|| session.processId != processId || ppt_show != showWindow))
			{
				// 同场由基础控制提升到可靠窗口，只更新锚点，避免伪造退出/重入。
				const bool firstTrustedWindow = IsFirstPptWindowAcquisition(
					session, reinterpret_cast<std::uintptr_t>(showWindow));
				session.showWindow = reinterpret_cast<std::uintptr_t>(showWindow);
				session.processId = processId;
				session.processStartTime = PptProcessStartTime(processId);
				{
					lock_guard lock(pptSessionMutex);
					currentPptSession = session;
				}
				ppt_show = showWindow;
				Inkeys::UI::Ppt::PublishSession(session.localSession, true, showWindow);
				focusAfterStart = firstTrustedWindow;
				descriptorChanged = true;
			}
			else if (controlSessionAllowed && !descriptorWindowMatches && controlPage.known && ppt_show)
			{
				// 仍保留历史锚用于检测销毁；当前基础控件布局/焦点不借用未知窗口。
				ppt_show = nullptr;
				Inkeys::UI::Ppt::PublishSession(session.localSession, true, nullptr);
			}
			controlSessionAvailable = controlSessionAllowed && session.active;
			windowControlAvailable = controlSessionAvailable && descriptorWindowMatches;
		}
		// 即使本轮不能接受 raw/descriptor，也记住尚未应用的 descriptor。
		if (targetCache.Update(descriptorChanged || legacyDescriptor.has_value(), descriptor,
			session.active && trustedPage, session.active && trustedEndScreen, session.localSession))
		{
			LARGE_INTEGER acceptedAt{};
			QueryPerformanceCounter(&acceptedAt);
			descriptorAcceptanceQpc = acceptedAt.QuadPart;
		}
		// COM getter 之后服务槽仍可能换代；旧缓存不能直接进入新的 Host/UI 交接。
		const bool currentService = serviceGeneration == pptComGeneration.load(std::memory_order_acquire);
		if (!currentService)
		{
			stateReliable = false;
			trustedPage = false;
			trustedEndScreen = false;
			pageStatus = PptPageStatus::Unknown;
			controlSessionAvailable = false;
			windowControlAvailable = false;
			controlPage = {};
		}
		pptControlAvailable.store(controlSessionAvailable, std::memory_order_release);
		pptWindowControlAvailable.store(windowControlAvailable, std::memory_order_release);
		if (cachedTarget && (session.serviceGeneration != serviceGeneration ||
			cachedTarget->sessionRevision != session.localSession ||
			cachedTarget->bindingRevision != session.bindingRevision))
		{
			trustedPage = false;
			trustedEndScreen = false;
		}
		const bool trustedTarget = targetCache.Current() &&
			((trustedPage && cachedTarget->pageKind == D3::Bridge::PresentationPageKind::Slide) ||
				(trustedEndScreen && cachedTarget->pageKind ==
					D3::Bridge::PresentationPageKind::EndScreen));
		const bool basicControl = controlSessionAvailable && controlPage.known && !trustedTarget;
		// 翻页时短暂没有目标属正常；持续 1 秒仍缺才记录，同场同一原因只写一次。
		if (const auto now = chrono::steady_clock::now();
			!sessionApi || !session.active || trustedTarget || pptContinuousInkSession.load(std::memory_order_acquire) != 0)
		{
			if (trustedTarget && inkBlockLogged)
				Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "[PptInk] state=ready session={}", session.localSession);
			inkBlockLogged = nullptr;
			inkBlockedSince = now;
		}
		else if (now - inkBlockedSince >= 1s)
		{
			const std::string_view reason = PptInkBlockReason(stateReliable && cachedState ? &*cachedState : nullptr,
				rawPage, rawTotal);
			if (!inkBlockLogged || reason != inkBlockLogged)
			{
				inkBlockLogged = reason.data();
				Inkeys::Log::Warn(Inkeys::Log::Module::Ppt,
					"[PptInk] state=blocked reason={} session={} lifecycle={} pageStatus={} raw={}/{} descStatus={} desc={}/{} ids={}",
					reason, session.localSession, static_cast<int>(lifecycle), static_cast<int>(pageStatus), rawPage, rawTotal,
					descriptor ? static_cast<int>(descriptor->status) : -1,
					descriptor ? descriptor->currentPage : 0, descriptor ? descriptor->totalPage : 0,
					descriptor ? descriptor->slideIds.size() : 0);
			}
		}
		if (!trustedTarget)
		{
			lock_guard lock(pptSessionMutex);
			expectedPptUiTarget.reset();
		}
		// 这里只决定目标准备呈现；墨迹/破坏性业务仍由 PptInputWorkspaceEpoch 门控。
		const bool whiteboard = !PptScenePreparationAllowed();
		// 初次进入或从白板返回时，即使只有 State=5、尚无页数，也能完成无画布的控制交接。
		// 已有目标的同场待定仍由下方分支暂停输入，不能把它当成基础页而撤掉目标。
		PublishPptWorkspaceControlState(session, controlSessionAvailable && !trustedTarget);
		const auto sceneWorkspaceEpoch = PptSceneWorkspaceEpoch();
		static const bool tracePptGate = []() noexcept
		{
			wchar_t value[8]{};
			return GetEnvironmentVariableW(L"INKEYS_PPT_TIMING", value, ARRAYSIZE(value)) > 0
				&& value[0] == L'1';
		}();
		// 复测时仅打开 PptCOM 日志也能核对原始页码、场次控制与画布准入。
		if ((tracePptGate || Inkeys::config.Experimental.Inkeys3.ConsoleOutput.PptCOM) && (descriptorChanged || rawChanged))
		{
			// 仅记录数值身份门，不把演示文稿路径或标题写入诊断。
			DWORD showOwner = 0;
			if (descriptor && descriptor->slideShowHwnd)
				GetWindowThreadProcessId(reinterpret_cast<HWND>(
					static_cast<std::uintptr_t>(descriptor->slideShowHwnd)), &showOwner);
			Inkeys::Log::Info(Inkeys::Log::Module::Ppt,
				"[PptGate] lifecycle={} pageStatus={} raw={}/{} descStatus={} desc={}/{} ids={} showOwner={} descPid={} sessionActive={} sessionId={} trustedTarget={} trustedPage={} trustedEnd={} control={} windowControl={} basic={} whiteboard={} hostRunning={}",
				static_cast<int>(lifecycle), static_cast<int>(pageStatus), rawPage, rawTotal,
				descriptor ? static_cast<int>(descriptor->status) : -1,
				descriptor ? descriptor->currentPage : 0,
				descriptor ? descriptor->totalPage : 0,
				descriptor ? descriptor->slideIds.size() : 0,
				showOwner, descriptor ? descriptor->applicationProcessId : 0,
				session.active, session.localSession, static_cast<bool>(trustedTarget), trustedPage,
				trustedEndScreen, controlSessionAvailable, windowControlAvailable, basicControl,
				whiteboard, D3::ProductRunning());
		}
		if (sceneWorkspaceEpoch != 0 && session.active) SyncPrimaryWorkspaceStateMode(sceneWorkspaceEpoch);
		const auto bridge = D3::ProductHost().ProductBridge().Snapshot();
		bool continuousInkClosed = false;
		auto refreshContinuousInkGate = [&]
		{
			const bool holding = pptContinuousPress.id == pptContinuousInkGate.pressId &&
				!pptContinuousPress.legacy;
			if (pptContinuousInkGate.pressId && Inkeys::Business::ShouldOpenContinuousPptInkGate(
				pptContinuousInkGate.pressId, pptContinuousInkGate.session, session,
				pptComGeneration.load(std::memory_order_acquire),
				!holding && stateReliable && cachedState ? &*cachedState : nullptr))
			{
				pptContinuousInkGate = {};
				pptContinuousInkSession.store(0, std::memory_order_release);
			}
			continuousInkClosed = pptContinuousInkGate.pressId != 0;
		};
		{
			lock_guard lock(pptContinuousMutex);
			refreshContinuousInkGate();
		}
		if (sceneWorkspaceEpoch != 0 && session.active && !trustedTarget)
		{
			const bool sameBinding = currentService && session.serviceGeneration == serviceGeneration
				&& (!cachedState || MatchesPptShowSession(session, serviceGeneration, *cachedState));
			if (!basicControl && sameBinding && bridge.presentationTarget
				&& bridge.presentationTarget->sessionRevision == session.localSession
				&& bridge.presentationTarget->bindingRevision == session.bindingRevision)
			{
				lock_guard lock(pptContinuousMutex);
				refreshContinuousInkGate();
				if (continuousInkClosed) SuspendContinuousInkTarget(*bridge.presentationTarget);
				else (void)D3::SetProductPresentationInputSuspended(
					D3::Bridge::ReadyIdentityFor(*bridge.presentationTarget), true);
			}
			else
			{
				// 新文稿/基础模式先撤销旧墨迹目标；原始数字不能把旧画布带到新场。
				(void)PublishPrimaryPresentationTarget(nullptr, sceneWorkspaceEpoch);
				cachedTarget.reset();
				PptInfoStateBuffer = { -1, -1 };
			}
		}
		std::uint64_t targetRevision = 0;
		if (sceneWorkspaceEpoch != 0 && !session.active && (confirmedEnd ||
			(stateReliable && lifecycle == PptLifecycle::Inactive)))
		{
			if (exitedThisTick)
			{
				// 可信退出只收尾一次；若此后用户主动换工具，旧退出不得覆盖它。
				if (!whiteboard && exitWorkspaceEpoch != 0 &&
					CompletePresentationExitStateMode(exitModeRevision, exitWorkspaceEpoch))
				{
					// EndSession 的刷新早于模式收尾；成功进入选择后重绘实际工具高亮。
					DesktopBarInstance().UpdateRendering();
				}
			}
			else SyncPrimaryWorkspaceStateMode(sceneWorkspaceEpoch);
		}
		else if (sceneWorkspaceEpoch != 0 && session.active && trustedTarget)
		{
			std::optional<std::uint64_t> accepted;
			{
				lock_guard lock(pptContinuousMutex);
				refreshContinuousInkGate();
				const auto current = D3::ProductHost().ProductBridge().Snapshot().presentationTarget;
				if (continuousInkClosed && current)
				{
					auto candidate = *cachedTarget;
					candidate.targetRevision = current->targetRevision;
					if (candidate == *current &&
						pptContinuousInkGate.suspended == D3::Bridge::ReadyIdentityFor(*current))
						accepted = current->targetRevision;
				}
				if (!accepted) accepted = PublishPrimaryPresentationTarget(&*cachedTarget, sceneWorkspaceEpoch);
				if (accepted)
				{
					cachedTarget->targetRevision = *accepted;
					if (continuousInkClosed) SuspendContinuousInkTarget(*cachedTarget);
					else (void)D3::SetProductPresentationInputSuspended(D3::Bridge::ReadyIdentityFor(*cachedTarget), false);
					lock_guard sessionLock(pptSessionMutex);
					if (continuousInkClosed) expectedPptUiTarget.reset();
					else expectedPptUiTarget = *cachedTarget;
				}
			}
			if (!accepted && tracePptGate && (descriptorChanged || rawChanged))
			{
				const auto observedBridge = D3::ProductHost().ProductBridge().Snapshot();
				Inkeys::Log::Warn(Inkeys::Log::Module::Ppt, "[PptGate] publish_rejected host={} bridgeWorkspace={} valid={} keyZero={} sourceEmpty={}",
					D3::ProductHost().Running(), static_cast<int>(observedBridge.workspace),
					D3::Bridge::ValidPresentationPage(*cachedTarget),
					cachedTarget->key.IsZero(), cachedTarget->sourceIdentity.empty());
			}
			if (accepted)
			{
				if (tracedTargetRevision != *accepted)
				{
					// 目标 revision 确定后补记原始 QPC，所有阶段使用同一关联键。
					D3::TracePptTiming("native_observed", session.localSession, *accepted, firstObservationQpc);
					D3::TracePptTiming("descriptor_accepted", session.localSession, *accepted, descriptorAcceptanceQpc);
					D3::TracePptTiming("target_published", session.localSession, *accepted);
					if (tracePptGate)
						Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "[PptGate] publish_accepted session={} revision={} pageKind={} pageIndex={} slideId={}",
							session.localSession, *accepted,
							static_cast<int>(cachedTarget->pageKind), cachedTarget->pageIndex,
							cachedTarget->slideId.value_or(0));
					tracedTargetRevision = *accepted;
					observationPending = false;
				}
				targetRevision = *accepted;
				const auto ready = D3::ProductRuntimeSnapshot();
				if (tracePptGate)
				{
					const auto expected = D3::Bridge::ReadyIdentityFor(*cachedTarget);
					if (ready.presentationReady && *ready.presentationReady == expected &&
						loggedDocumentReadyRevision != *accepted)
					{
						loggedDocumentReadyRevision = *accepted;
						Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "[PptGate] document_ready session={} revision={} presents={}",
							session.localSession, *accepted, ready.successfulPresentCount);
					}
					if (ready.presentationUiReady && *ready.presentationUiReady == expected &&
						loggedUiReadyRevision != *accepted)
					{
						loggedUiReadyRevision = *accepted;
						Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "[PptGate] page_ui_ready session={} revision={}",
							session.localSession, *accepted);
					}
				}
				if (ready.running && ready.workspace == D3::Bridge::Workspace::Presentation
					&& ready.presentationReady && *ready.presentationReady == D3::Bridge::ReadyIdentityFor(*cachedTarget))
					PptInfoStateBuffer = cachedTarget->pageKind ==
						D3::Bridge::PresentationPageKind::EndScreen
						? PptInfoStateStruct{ -1, static_cast<int>(cachedTarget->totalPages) }
						: PptInfoStateStruct{ static_cast<int>(cachedTarget->pageIndex + 1),
						static_cast<int>(cachedTarget->totalPages) };
				else targetRevision = 0;
			}
		}
		const auto now = chrono::steady_clock::now();
		const bool visible = session.active && !whiteboard;
		if (publishedVisible != static_cast<int>(visible) || now >= nextVisibility)
		{
			publishedVisible = visible;
			nextVisibility = now + PptVisibilityPublishInterval;
			Inkeys::UI::Ppt::PublishPresentationVisible(visible);
		}
		// 只在可信进入/首次取得窗口的边沿请求一次；白板覆盖和可见性心跳都不抢焦点。
		QueuePptEntryFocus(focusAfterStart, windowControlAvailable, visible, session);
		int page = PptInfoStateBuffer.CurrentPage, total = PptInfoStateBuffer.TotalPage;
		auto pageMode = Inkeys::UI::Ppt::PageStateMode::Pending;
		if (!session.active) { page = -1; total = -1; }
		else if (basicControl)
		{
			page = controlPage.currentPage;
			total = controlPage.totalPage;
			pageMode = Inkeys::UI::Ppt::PageStateMode::BasicControl;
		}
		else if (stateReliable && pageStatus == PptPageStatus::EndScreen &&
			trustedEndScreen && targetRevision != 0)
		{
			page = -1;
			total = static_cast<int>(cachedTarget->totalPages);
			pageMode = Inkeys::UI::Ppt::PageStateMode::InkReady;
		}
		else if (trustedPage && targetRevision != 0)
		{
			pageMode = Inkeys::UI::Ppt::PageStateMode::InkReady;
		}
		else if (currentService && publishedSession == session.localSession
			&& (!cachedState || MatchesPptShowSession(session, serviceGeneration, *cachedState)))
		{
			// Pending 的显示数字由 UI 单独保留。动作只认本轮页码，不能借旧结束页触发退出。
			page = controlPage.known ? controlPage.currentPage : -1;
			total = controlPage.known ? controlPage.totalPage : -1;
		}
		else { page = -1; total = -1; }
		const auto recoveryRuntime = D3::ProductRuntimeSnapshot();
		const auto recoveryDesired = D3::ProductHost().ProductBridge().Snapshot();
		const auto recoveryView = Inkeys::UI::PptRecovery::Project(recoveryRuntime.recovery,
			recoveryDesired, session.localSession, whiteboard, recoveryRuntime.consumerFatal);
		Inkeys::UI::Ppt::PublishCanvasRecovery(recoveryView);
		// 恢复目标可能落后于放映。它只能暂停墨迹，不得覆盖本轮控制页或沿用上次的结束图标。
		if (recoveryView.kind != Inkeys::UI::PptRecovery::Kind::None || (continuousInkClosed && session.active))
		{
			page = controlPage.known ? controlPage.currentPage : -1;
			total = controlPage.known ? controlPage.totalPage : -1;
			targetRevision = 0;
			pageMode = continuousInkClosed ? Inkeys::UI::Ppt::PageStateMode::BasicControl
				: Inkeys::UI::Ppt::PageStateMode::Pending;
		}
		// State=5 可独立于总数确认结束；此标记只决定图标和长按，不赋予画布写入权限。
		const bool endScreen = controlSessionAvailable && pageStatus == PptPageStatus::EndScreen
			&& rawPage == -1;
		if (!whiteboard && (page != publishedPage || total != publishedTotal
			|| targetRevision != publishedTarget || session.localSession != publishedSession
			|| pageMode != publishedPageMode || continuousInkClosed != publishedContinuousInkClosed
			|| endScreen != publishedEndScreen))
		{
			publishedPage = page; publishedTotal = total;
			publishedTarget = targetRevision; publishedSession = session.localSession;
			publishedPageMode = pageMode;
			publishedContinuousInkClosed = continuousInkClosed;
			publishedEndScreen = endScreen;
			Inkeys::UI::Ppt::PublishPageState(page, total, targetRevision, pageMode, continuousInkClosed, endScreen);
		}
		if (whiteboard) { publishedPage = -2; publishedTarget = UINT64_MAX; }
		if (now >= nextMaintenance)
		{
			nextMaintenance = now + PptVisibilityPublishInterval;
			if (session.active && !whiteboard && trustedTarget && targetRevision != 0
				&& currentService && server &&
				config.PlugIn.PPTHelper.AutoTakeOver &&
				!pptTakeoverConsumedInCurrentShow)
			{
				const int toolType = GetPptSlideShowAnnotationTool(server);
				const auto modeRevision = StateModeTransitionRevision();
				// 原生批注退出成功且仍是同一场放映，才让 Draw3 接管输入。
				// 插件禁用了“进入批注”时整段跳过：必须在让 PowerPoint 退出它自己的批注之前判断，
				// 否则对方的批注已被关掉、我们这边却进不了批注。
				if (toolType >= static_cast<int>(PptAnnotationTool::Pen) &&
					toolType <= static_cast<int>(PptAnnotationTool::Highlighter) &&
					!IsAnnotationEntryDenied(StateModeSelectEnum::IdtPen) &&
					MatchesPptSession(session, CapturePptSession()) &&
					ExitPptSlideShowAnnotationTool(server) &&
					serviceGeneration == pptComGeneration.load(std::memory_order_acquire) &&
					MatchesPptSession(session, CapturePptSession()) &&
					StartPptTakeoverAnnotation(toolType, modeRevision))
				{
					if (config.PlugIn.PPTHelper.AutoTakeOverOnce) pptTakeoverConsumedInCurrentShow = true;
					if (config.PlugIn.PPTHelper.AutoTakeOverExpand && DesktopBarInstance().barState.fold)
					{ DesktopBarInstance().barState.fold = false; DesktopBarInstance().UpdateRendering(); }
				}
			}
		}
		const auto interval = session.active
			? (sessionApi ? PptPageStateCheckInterval : chrono::milliseconds(50))
			: PptIdleStateCheckInterval;
		if (runtimeBefore.running)
			(void)D3::WaitForProductRuntimeRevision(runtimeBefore.runtimeRevision,
				static_cast<std::uint32_t>(interval.count()));
		else this_thread::sleep_for(interval);
	}
	EndSession();
}

void PPTLinkageMain()
{
	Inkeys::Thread::StatusGuard guard("PPTLinkageMain");

	// PPT 配置已随 main.json 在启动时读取。
	// 检查相关注册表项目
	pptRunAsAdminDetected = IsPowerPointRunAsAdminSet();

	const bool pptUiReady = Inkeys::UI::Ppt::Initialize({
		[](const auto& token, std::uint64_t epoch) {
			QueuePptUiBusinessCommand(PptUiBusinessCommand::Previous, 0, &token, nullptr, epoch);
		},
		[](const auto& token, std::uint64_t epoch) {
			QueuePptUiBusinessCommand(PptUiBusinessCommand::Next, 0, &token, nullptr, epoch);
		},
		[]() { QueuePptUiBusinessCommand(PptUiBusinessCommand::ViewShow); },
		[](std::string payload) { QueuePptUiSettingsPersistence(std::move(payload)); },
		AcknowledgePptPageUi,
		RetryPptCanvasRecovery,
		QueuePptRepeat,
		RetireContinuousPress,
	});
	if (pptUiReady)
	{
		// 未放映时四个 PPT 分页窗口不会提交首帧；客户端注册完成即代表启动门禁已就绪。
		IdtWindowsIsVisible.pptWindow = true;
		(void)Inkeys::Startup::Report(
			Inkeys::Startup::Milestone::PptUiClientsReady);
	}
	else
	{
		(void)Inkeys::Startup::ReportFailure(0xF101u);
		Inkeys::Log::Error(Inkeys::Log::Module::Ppt, "UI3 四窗口客户端注册失败");
	}

	// PPT 演示助手总开关只在启动时读取：关闭时不创建 PptCOM 监测线程，放映不会被识别。
	if (Inkeys::config.PlugIn.PPTHelper.Enable.load())
		thread(GetPptState).detach();
	else
		Inkeys::Log::Info(Inkeys::Log::Module::Ppt, "PPT 演示助手已关闭，不加载 PptCOM");
	thread infoThread(PptInfo);
	Inkeys::UI::Bar::SetEndShowRequestCallback([](std::uint64_t request)
	{
		QueuePptUiBusinessCommand(PptUiBusinessCommand::ConfirmEndShow, request);
	});
	Inkeys::UI::Bar::SetBusinessFocusCallback([]
	{
		QueuePptUiBusinessCommand(PptUiBusinessCommand::Focus);
	});

	while (!offSignal)
	{
		PptUiBusinessRequest request{};
		PptPerf::Event dequeued;
		{
			unique_lock lock(pptUiBusinessMutex);
			pptUiBusinessCondition.wait_for(lock, chrono::milliseconds(100), []
				{
					return offSignal || !pptUiBusinessCommands.empty();
				});
			if (offSignal) break;
			if (pptUiBusinessCommands.empty()) continue;
			request = pptUiBusinessCommands.front();
			pptUiBusinessCommands.pop_front();
			dequeued = PptPerfRecorder().CaptureEnd(request.perfQueue, "dequeued");
		}
		PptPerfRecorder().Emit(dequeued);
		PptPerf::Scope requestTrace(PptPerfRecorder(), request.perfRequest);
		requestTrace.Result("native-completed");
		PptPerf::Context context = request.perfRequest.context;
		context.parent = request.perfRequest.span;
		PptPerf::Scope businessTrace(PptPerfRecorder(), "native-business", context, request.perfRequest.span != 0);
		context.parent = businessTrace.Id();
		PptPerf::ContextScope perfContext(context);
		const auto command = request.command;

		// 模态框和 COM 在业务线程执行；不得持有渲染、Scene 或窗口提交锁。
		if (command == PptUiBusinessCommand::PersistSettings)
		{
			(void)WritePptComSettingJson(request.settingsPayload);
			continue;
		}
		if (command == PptUiBusinessCommand::EndContinuous)
		{
			DispatchContinuousEnd(request);
			continue;
		}
		struct CompleteRequest
		{
			PptUiBusinessCommand command;
			std::uint64_t request;
			PptSessionToken session;
			std::uint64_t navigationEpoch;
			bool repeat;
			~CompleteRequest()
			{
				if (command == PptUiBusinessCommand::Previous || command == PptUiBusinessCommand::Next)
				{
					CompletePptPageCommand();
					if (!repeat) Inkeys::UI::Ppt::CompleteNavigationWaiting(session.localSession, navigationEpoch);
					TracePptNavigation("complete", session.localSession, navigationEpoch,
						command == PptUiBusinessCommand::Next ? "next" : "previous");
					PptPerfRecorder().Instant("native-complete", PptPerf::current, "native-return");
				}
				if (request) Inkeys::UI::Bar::CompleteEndShowRequest(request);
			}
		} completion{ command, request.requestId, request.session, request.navigationEpoch, request.repeat };
		if (!IsCurrentPptSession(request.session))
		{
			if (request.repeat) RetireContinuousPress(request.pressId);
			PptPerfRecorder().Instant("native-discard", PptPerf::current, "stale-session");
			businessTrace.Result("discarded");
			continue;
		}
		if (DispatchPptFocusBusinessAction(request))
		{
			businessTrace.Result("handled");
			continue;
		}
		if (command == PptUiBusinessCommand::ViewShow)
		{
			ViewPptShow();
			continue;
		}
		if (command != PptUiBusinessCommand::ConfirmEndShow) continue;
		const auto server = GetPptComSnapshot();
		const auto sessionApi = QueryPptSessionApi(server);
		{
			if (!request.session.guardedExitAvailable || !sessionApi)
			{
				Inkeys::Log::Warn(Inkeys::Log::Module::Ppt, "confirmed exit unavailable: session capability missing");
				continue;
			}
			I18n::TextSnapshot localized;
			if (!I18n::capture({ I18nKey.Dialogs.Common.TipsTitle, I18nKey.Dialogs.EndPresentation.Body }, localized)) continue;
			const auto& title = localized.text[0];
			const auto& body = localized.text[1];
			auto dialog = Inkeys::UI::MessageBox::MakeOkCancelRequest(title.c_str(), body.c_str());
			dialog.defaultResult = Inkeys::UI::MessageBox::Result::Cancel;
			dialog.dismissResult = Inkeys::UI::MessageBox::Result::Cancel;
			dialog.language = localized.language;
			dialog.fallback.enabled = false;
			dialog.owner = Inkeys::Window::GetService().Handle(Inkeys::Window::WindowRole::Bar);
			dialog.requireOwner = true;
			pptExitDialogActive.store(true, std::memory_order_release);
			const auto result = Inkeys::UI::MessageBox::Show(dialog);
			pptExitDialogActive.store(false, std::memory_order_release);
			if (result != Inkeys::UI::MessageBox::Result::Ok)
			{
				(void)FocusPptSession(request.session);
				continue;
			}
		}
		if (!IsCurrentPptSession(request.session)
			|| request.session.serviceGeneration != pptComGeneration.load(std::memory_order_acquire)) continue;
		bool exited = false;
		try
		{
			exited = sessionApi->EndSlideShowIfSession(
				static_cast<__int64>(request.session.showSessionRevision)) == 1;
		}
		catch (const _com_error& error)
		{
			Inkeys::Log::Warn(Inkeys::Log::Module::Ppt, "exit failed: hr=0x{:08X}", static_cast<unsigned long>(error.Error()));
		}
		// 业务请求只发起退出；Selection 和窗口穿透由可信 EndSession 边沿统一收尾。
		if (!exited) Inkeys::Log::Warn(Inkeys::Log::Module::Ppt, "exit request was not accepted");

	}
	ShutdownTrace::Scope shutdownTrace("ppt-linkage-shutdown");
	{
		ShutdownTrace::Scope trace("ppt-clear-callbacks");
		Inkeys::UI::Bar::SetEndShowRequestCallback({});
		Inkeys::UI::Bar::SetBusinessFocusCallback({});
	}
	// 先让观察线程发布真实会话结束，再排空最终不可变保存请求。
	if (infoThread.joinable()) { ShutdownTrace::Scope trace("ppt-join-info"); infoThread.join(); }
	{ ShutdownTrace::Scope trace("ppt-ui-shutdown"); Inkeys::UI::Ppt::Shutdown(); }
	deque<PptUiBusinessRequest> remaining;
	{
		// 诊断输出在队列锁外，不能把日志 I/O 塞进业务临界区。
		ShutdownTrace::Scope trace("ppt-drain-business");
		PptPerf::Event dropped;
		{
			lock_guard lock(pptUiBusinessMutex);
			if (const auto pending = pptRepeatSlot.Take())
				dropped = { PptPerfRecorder().Capture("native-discard", PptPagePerfContext(*pending)),
					"instant", "defer-shutdown" };
			remaining.swap(pptUiBusinessCommands);
			pptUiPageCommandOutstanding = false;
		}
		PptPerfRecorder().Emit(dropped);
		for (const auto& request : remaining)
		{
			PptPerfRecorder().End(request.perfQueue, "shutdown");
			PptPerfRecorder().End(request.perfRequest, "shutdown");
			if (request.command == PptUiBusinessCommand::PersistSettings)
				(void)WritePptComSettingJson(request.settingsPayload);
		}
	}

	int i = 1;
	{
		ShutdownTrace::Scope trace("ppt-service-status-wait");
		for (; i <= 5; i++)
		{
			using namespace Inkeys::Thread;

			if (!GetStatus("GetPptState") && !GetStatus("PptInfo")) break;
			this_thread::sleep_for(chrono::milliseconds(500));
		}
	}
}

// 附加
IdtAtomic<bool> pptRunAsAdminDetected = false;
bool IsPowerPointRunAsAdminSet()
{
	const std::wstring subKeys[] = {
		L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers"
	};

	HKEY hRoots[] = { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER };

	for (HKEY hRoot : hRoots)
	{
		for (const std::wstring& subKey : subKeys)
		{
			HKEY hKey;
			if (RegOpenKeyExW(hRoot, subKey.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS)
			{
				DWORD valueCount = 0;
				DWORD maxValueNameLen = 0;
				DWORD maxValueDataLen = 0;

				if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &valueCount, &maxValueNameLen, &maxValueDataLen, nullptr, nullptr) == ERROR_SUCCESS)
				{
					maxValueNameLen++;
					maxValueDataLen++;

					std::wstring valueName(maxValueNameLen, L'\0');
					std::vector<BYTE> data(maxValueDataLen);

					for (DWORD i = 0; i < valueCount; ++i)
					{
						DWORD valueNameLen = maxValueNameLen;
						DWORD dataSize = maxValueDataLen;
						DWORD type = 0;

						if (RegEnumValueW(hKey, i, &valueName[0], &valueNameLen, nullptr, &type, data.data(), &dataSize) == ERROR_SUCCESS)
						{
							valueName.resize(valueNameLen);

							std::wstring lowerValueName = valueName;
							std::transform(lowerValueName.begin(), lowerValueName.end(), lowerValueName.begin(), ::towlower);

							if (lowerValueName.find(L"powerpnt.exe") != std::wstring::npos || lowerValueName.find(L"ksolaunch.exe") != std::wstring::npos)
							{
								if (type == REG_SZ)
								{
									std::wstring dataStr(reinterpret_cast<WCHAR*>(data.data()), dataSize / sizeof(WCHAR) - 1);

									std::wstring lowerDataStr = dataStr;
									std::transform(lowerDataStr.begin(), lowerDataStr.end(), lowerDataStr.begin(), ::towlower);

									if (lowerDataStr.find(L"runasadmin") != std::wstring::npos)
									{
										RegCloseKey(hKey);
										return true;
									}
								}
							}

							valueName.assign(maxValueNameLen, L'\0');
							data.assign(maxValueDataLen, 0);
						}
					}
				}
				RegCloseKey(hKey);
			}
		}
	}
	return false;
}

// --------------------------------------------------
// 其他插件

// DesktopDrawpadBlocker 插件
bool LaunchVerifiedDesktopDrawpadBlocker(bool runAsAdmin)
{
	const wstring directory = pluginPath + L"DesktopDrawpadBlocker";
	const wstring executable = directory + L"\\DesktopDrawpadBlocker.exe";
	const DWORD dirAttributes = GetFileAttributesW(directory.c_str());
	const DWORD exeAttributes = GetFileAttributesW(executable.c_str());
	if (dirAttributes == INVALID_FILE_ATTRIBUTES ||
		!(dirAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
		(dirAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
		exeAttributes == INVALID_FILE_ATTRIBUTES ||
		(exeAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
		return false;
	const HRSRC embedded = FindResourceW(nullptr, MAKEINTRESOURCE(237), L"EXE");
	if (!embedded) return false;
	const DWORD embeddedSize = SizeofResource(nullptr, embedded);
	error_code error;
	if (!embeddedSize || filesystem::file_size(executable, error) != embeddedSize || error)
		return false;
	try
	{
		sha256wrapper hash;
		if (hash.getHashFromFileW(executable) != ddbInteractionSetList.DdbSHA256)
			return false;
	}
	catch (...) { return false; }
	if (isProcessRunning(executable.c_str())) return false;
	const HINSTANCE launched = ShellExecuteW(nullptr,
		runAsAdmin ? L"runas" : nullptr, executable.c_str(),
		nullptr, nullptr, SW_SHOWNORMAL);
	return reinterpret_cast<INT_PTR>(launched) > 32;
}

void StartDesktopDrawpadBlocker()
{
	// 禁用时不清理命名目录：目录可能包含用户或其他组件文件。
	if (!Inkeys::config.PlugIn.DesktopDrawpadBlocker.Enable) return;
	if (Inkeys::config.PlugIn.DesktopDrawpadBlocker.Enable)
	{
		// 配置 json
		{
			// if (_waccess((pluginPath + L"\\DesktopDrawpadBlocker\\interaction_configuration.json").c_str(), 0) == 0) DdbReadInteraction();

			ddbInteractionSetList.hostPath = GetCurrentExePath();

			ddbInteractionSetList.mode = 1;
			ddbInteractionSetList.restartHost = true;
		}

		// 配置 EXE
		const wstring ddbDirectory = pluginPath + L"DesktopDrawpadBlocker";
		const wstring ddbExecutable = ddbDirectory + L"\\DesktopDrawpadBlocker.exe";
		DWORD directoryAttributes = GetFileAttributesW(ddbDirectory.c_str());
		if (directoryAttributes == INVALID_FILE_ATTRIBUTES)
		{
			error_code error;
			filesystem::create_directories(ddbDirectory, error);
			if (error) return;
			directoryAttributes = GetFileAttributesW(ddbDirectory.c_str());
		}
		if (directoryAttributes == INVALID_FILE_ATTRIBUTES ||
			!(directoryAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
			(directoryAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return;
		const DWORD executableAttributes = GetFileAttributesW(ddbExecutable.c_str());
		if (executableAttributes != INVALID_FILE_ATTRIBUTES &&
			(executableAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
			return;
		if (_waccess((pluginPath + L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe").c_str(), 0) == -1)
		{
			if (!Inkeys::Load::ExtractResourceFile(ddbExecutable, L"EXE", MAKEINTRESOURCE(237))) return;
		}
		else
		{
			string hash_sha256;
			{
				hashwrapper* myWrapper = new sha256wrapper();
				hash_sha256 = myWrapper->getHashFromFileW(pluginPath + L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe");
				delete myWrapper;
			}

			if (hash_sha256 != ddbInteractionSetList.DdbSHA256)
			{
				if (isProcessRunning((pluginPath + L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe").c_str()))
				{
					// 需要关闭旧版 DDB 并更新版本

					DdbWriteInteraction(true, true);
					for (int i = 1; i <= 20; i++)
					{
						if (!isProcessRunning((pluginPath + L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe").c_str()))
							break;
						this_thread::sleep_for(chrono::milliseconds(500));
					}
				}
				if (!Inkeys::Load::ExtractResourceFile(ddbExecutable, L"EXE", MAKEINTRESOURCE(237))) return;
			}
		}

		// 所有入口只经同一来源/普通文件/固定 hash 门启动。
		if (!isProcessRunning((pluginPath + L"DesktopDrawpadBlocker\\DesktopDrawpadBlocker.exe").c_str()))
		{
			DdbWriteInteraction(true, false);
			if (!LaunchVerifiedDesktopDrawpadBlocker(Inkeys::config.PlugIn.DesktopDrawpadBlocker.RunAsAdmin))
				Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "DesktopDrawpadBlocker 最终 EXE 校验或启动失败");
		}
	}
}

// 快捷方式保障助手 插件
ShortcutAssistantClass shortcutAssistant;
Inkeys::Business::DesktopShortcut::NameOptions CaptureDesktopShortcutNames(Inkeys::Business::DesktopShortcut::Kind kind)
{
	Inkeys::Business::DesktopShortcut::NameOptions options(kind);
	I18n::TextSnapshot snapshot;
	if (I18n::capture({ I18nKey.SettingsUI.DesktopShortcut.PresetAnnotation,
		I18nKey.SettingsUI.DesktopShortcut.PresetAnnotationTool, I18nKey.SettingsUI.DesktopShortcut.PresetWhiteboard }, snapshot) && snapshot.text.size() == 3)
	{
		options.simplifiedChinese = snapshot.language == MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
		if (kind == Inkeys::Business::DesktopShortcut::Kind::Whiteboard) options.presets[0] = std::move(snapshot.text[2]);
		else
		{
			options.presets[2] = std::move(snapshot.text[0]);
			options.presets[3] = std::move(snapshot.text[1]);
		}
	}
	return options;
}

std::wstring GetDesktopShortcutDirectory()
{
	wchar_t path[MAX_PATH]{};
	return SHGetSpecialFolderPathW(nullptr, path, CSIDL_DESKTOP, FALSE) ? path : L"";
}

namespace
{
	using DesktopShortcutKind = Inkeys::Business::DesktopShortcut::Kind;
	struct DesktopShortcutContents
	{
		std::wstring target, arguments, icon;
		int iconIndex = 0;
	};

	bool ReadDesktopShortcut(const std::wstring& path, DesktopShortcutContents& contents)
	{
		IShellLinkW* link = nullptr;
		HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link));
		if (FAILED(result)) return false;
		IPersistFile* file = nullptr;
		result = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file));
		if (SUCCEEDED(result))
		{
			result = file->Load(path.c_str(), STGM_READ);
			file->Release();
		}
		wchar_t target[MAX_PATH]{}, arguments[32768]{}, icon[MAX_PATH]{};
		if (SUCCEEDED(result)) result = link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH);
		if (SUCCEEDED(result)) result = link->GetArguments(arguments, static_cast<int>(std::size(arguments)));
		// 接近缓冲上限时拒绝分类，不能把截断的未知参数当白板请求。
		if (SUCCEEDED(result) && std::wcslen(arguments) == std::size(arguments) - 1) result = E_INVALIDARG;
		if (SUCCEEDED(result)) result = link->GetIconLocation(icon, MAX_PATH, &contents.iconIndex);
		link->Release();
		if (FAILED(result)) return false;
		contents.target = target; contents.arguments = arguments; contents.icon = icon;
		return true;
	}

	ShortcutAssistantClass::Classification ClassifyDesktopShortcut(const DesktopShortcutContents& contents, const std::wstring& target)
	{
		using Classification = ShortcutAssistantClass::Classification;
		using Inkeys::Business::DesktopShortcut::NamesCollide;
		if (!NamesCollide(contents.target, target)) return Classification::NotOurs;
		if (contents.arguments.empty()) return Classification::App;
		const auto begin = contents.arguments.find_first_not_of(L" \t\r\n");
		if (begin == std::wstring::npos) return Classification::NotOurs;
		const auto end = contents.arguments.find_last_not_of(L" \t\r\n");
		return NamesCollide(std::wstring_view(contents.arguments).substr(begin, end - begin + 1), L"-Whiteboard")
			? Classification::Whiteboard : Classification::NotOurs;
	}

	bool EnumerateDesktopShortcuts(const std::wstring& directory, std::vector<std::filesystem::path>& files)
	{
		std::error_code ec;
		std::filesystem::directory_iterator it(directory, ec), end;
		if (ec) return false;
		for (; it != end; it.increment(ec))
		{
			if (ec) return false;
			if (it->is_regular_file(ec) && Inkeys::Business::DesktopShortcut::NamesCollide(it->path().extension().wstring(), L".lnk")) files.push_back(it->path());
			if (ec) return false;
		}
		return !ec;
	}

	bool EnsureDesktopShortcut(ShortcutAssistantClass& assistant, const std::wstring& name, bool correct, bool create,
		const std::wstring& directory, DesktopShortcutKind kind, const std::wstring& target, const std::vector<std::filesystem::path>& files)
	{
		if (directory.empty() || !Inkeys::Business::DesktopShortcut::IsValidName(name, directory.size())) return false;
		const auto path = (std::filesystem::path(directory) / (name + L".lnk")).wstring();
		bool succeeded = true;
		if (correct)
		{
			if (_waccess(path.c_str(), 0) == 0 && !assistant.MatchesShortcut(path, target, kind))
				succeeded = assistant.CreateShortcut(path, target, kind);
			const auto classification = kind == DesktopShortcutKind::Whiteboard
				? ShortcutAssistantClass::Classification::Whiteboard : ShortcutAssistantClass::Classification::App;
			for (const auto& old : files)
			{
				if (!Inkeys::Business::DesktopShortcut::NamesCollide(old.wstring(), path)
					&& assistant.ClassifyShortcut(old.wstring(), target) == classification)
				{
					// 两类只统一同类旧名称；先保存新链接，成功后才能删除旧链接。
					if (assistant.CreateShortcut(path, target, kind))
					{
						std::error_code ec; std::filesystem::remove(old, ec);
						if (ec) succeeded = false;
					}
					else succeeded = false;
				}
			}
		}
		if (create && (_waccess(path.c_str(), 0) == -1 || !assistant.MatchesShortcut(path, target, kind)))
			succeeded = assistant.CreateShortcut(path, target, kind) && succeeded;
		return succeeded;
	}
}

bool ShortcutAssistantClass::SetShortcut()
{
	using namespace Inkeys::Business::DesktopShortcut;
	const auto desktopDirectory = GetDesktopShortcutDirectory();
	if (desktopDirectory.empty()) return false;
	std::vector<std::filesystem::path> files;
	if (!EnumerateDesktopShortcuts(desktopDirectory, files)) return false;
	const auto target = GetCurrentExePath();
	const auto applicationNames = CaptureDesktopShortcutNames(), whiteboardNames = CaptureDesktopShortcutNames(Kind::Whiteboard);
	auto [appPreset, appCustom] = Inkeys::config.GetShortcutNamePreference();
	auto [boardPreset, boardCustom] = Inkeys::config.GetWhiteboardShortcutNamePreference();
	appPreset = NormalizePreset(appPreset, appCustom, applicationNames.simplifiedChinese, desktopDirectory.size());
	boardPreset = NormalizePreset(boardPreset, boardCustom, whiteboardNames.simplifiedChinese, desktopDirectory.size(), Kind::Whiteboard);
	const auto appName = ResolveName(appPreset, appCustom, applicationNames);
	auto boardName = ResolveName(boardPreset, boardCustom, whiteboardNames);
	if (NamesCollide(appName, boardName))
	{
		boardPreset = Default; boardName = ResolveName(Default, boardCustom, whiteboardNames);
		Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "桌面快捷方式：白板名称与应用程序名称冲突，回退缺省白板名称");
	}
	const bool appChanged = Inkeys::config.SetShortcutNamePreference(appPreset, appCustom);
	const bool boardChanged = Inkeys::config.SetWhiteboardShortcutNamePreference(boardPreset, boardCustom);
	if (appChanged || boardChanged) Inkeys::config.Write();
	bool succeeded = EnsureDesktopShortcut(*this, appName, Inkeys::config.Application.Shortcut.CorrectLnk,
		Inkeys::config.Application.Shortcut.CreateLnk, desktopDirectory, Kind::App, target, files);
	// 手改配置仍冲突时跳过白板保障，不能覆盖应用链接。
	if (!NamesCollide(appName, boardName))
		succeeded = EnsureDesktopShortcut(*this, boardName, Inkeys::config.Application.WhiteboardShortcut.CorrectLnk,
			Inkeys::config.Application.WhiteboardShortcut.CreateLnk, desktopDirectory, Kind::Whiteboard, target, files) && succeeded;
	else Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "桌面快捷方式：缺省名称仍冲突，已跳过白板保障");
	SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
	return succeeded;
}

bool ShortcutAssistantClass::SetShortcut(const std::wstring& name, bool correct, bool create,
	const std::wstring& desktopDirectory, DesktopShortcutKind kind, const std::wstring& targetExePath)
{
	if (desktopDirectory.empty() || !Inkeys::Business::DesktopShortcut::IsValidName(name, desktopDirectory.size())) return false;
	std::vector<std::filesystem::path> files;
	if (correct && !EnumerateDesktopShortcuts(desktopDirectory, files)) return false;
	const bool succeeded = EnsureDesktopShortcut(*this, name, correct, create, desktopDirectory, kind,
		targetExePath.empty() ? GetCurrentExePath() : targetExePath, files);
	SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
	return succeeded;
}

ShortcutAssistantClass::Classification ShortcutAssistantClass::ClassifyShortcut(const std::wstring& path, const std::wstring& target)
{
	DesktopShortcutContents contents;
	return ReadDesktopShortcut(path, contents) ? ClassifyDesktopShortcut(contents, target) : Classification::NotOurs;
}

bool ShortcutAssistantClass::MatchesShortcut(const std::wstring& path, const std::wstring& target, DesktopShortcutKind kind)
{
	DesktopShortcutContents contents;
	if (!ReadDesktopShortcut(path, contents)) return false;
	const auto classification = ClassifyDesktopShortcut(contents, target);
	if (kind == DesktopShortcutKind::Whiteboard)
		return classification == Classification::Whiteboard && contents.arguments == L"-Whiteboard"
			&& Inkeys::Business::DesktopShortcut::NamesCollide(contents.icon, target) && contents.iconIndex == -IDI_ICON2;
	return classification == Classification::App && contents.arguments.empty()
		&& ((contents.icon.empty() && contents.iconIndex == 0)
			|| (Inkeys::Business::DesktopShortcut::NamesCollide(contents.icon, target) && (contents.iconIndex == 0 || contents.iconIndex == -IDI_ICON1)));
}

bool ShortcutAssistantClass::IsShortcutPointingToDirectory(const std::wstring& shortcutPath, const std::wstring& targetDirectory)
{
	DesktopShortcutContents contents;
	return ReadDesktopShortcut(shortcutPath, contents) && Inkeys::Business::DesktopShortcut::NamesCollide(contents.target, targetDirectory);
}

bool ShortcutAssistantClass::CreateShortcut(const std::wstring& shortcutPath, const std::wstring& targetExePath, DesktopShortcutKind kind)
{
	IShellLinkW* link = nullptr;
	HRESULT result = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link));
	if (FAILED(result)) return false;
	result = link->SetPath(targetExePath.c_str());
	if (SUCCEEDED(result)) result = link->SetArguments(kind == DesktopShortcutKind::Whiteboard ? L"-Whiteboard" : L"");
	if (SUCCEEDED(result) && kind == DesktopShortcutKind::Whiteboard) result = link->SetIconLocation(targetExePath.c_str(), -IDI_ICON2);
	IPersistFile* file = nullptr;
	if (SUCCEEDED(result)) result = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file));
	if (SUCCEEDED(result)) { result = file->Save(shortcutPath.c_str(), TRUE); file->Release(); }
	link->Release();
	return SUCCEEDED(result);
}
