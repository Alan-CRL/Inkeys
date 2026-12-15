#include "Inkeys/Drawing/Draw3/Draw3.ShapeInteraction.h"
#include "IdtState.h"

#include "IdtConfiguration.h"
#include "IdtDraw.h"
#include "IdtPlug-in.h"
#include "IdtMagnification.h"
#include "Inkeys/Business/LegacyDrawState.hpp"
#include "Inkeys/Business/PenToolState.hpp"
#include "Inkeys/Business/PptSession.h"
#include "Inkeys/Drawing/Draw3/Draw3.Product.h"
#include "Inkeys/Drawing/Draw3/Draw3.HiddenWindowTest.h"
#include "Inkeys/Drawing/Draw3/Draw3.PresentationState.h"
#include "Inkeys/Window/Window.Legacy.hpp"
#include "Inkeys/Window/Window.DiagnosticSnapshot.h"
#include "Inkeys/Helper/ShutdownSupervisor.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <limits>
#include <optional>
#include <thread>
#include <vector>

import Inkeys.Other.Config;
import Inkeys.UI.Bar;
import Inkeys.UI.PageControl;
import Inkeys.UI.Setting;
import Inkeys.UI.Ppt;
import Inkeys.UI.Freeze;
import Inkeys.Window;
import Inkeys.Display;
import Inkeys.UI.Bar.A2;
import Inkeys.Plugin.Policy;

StateModeClass stateMode;

namespace
{
	using Inkeys::Drawing::Draw3::Bridge::ProductState;
	using Inkeys::Drawing::Draw3::Bridge::Tool;
	using Inkeys::Drawing::Draw3::Bridge::Workspace;
	std::mutex draw3PresentationMutex;
	std::mutex stateModeTransitionMutex;
	std::optional<StateModeSelectEnum> shapeReturnMode;
	Workspace shapeReturnWorkspace = Workspace::Desktop;
	std::uint64_t shapeReturnEntryEpoch = 0;
	Workspace stateModeWorkspace = Workspace::Desktop;
	std::array<std::optional<StateModeClass>, 3> workspaceStateModes;
	// 工具身份按工作区保存，样式独立拥有；旧工作区不得反写全局宽色。
	StateModeClass sharedStyleState;
	std::array<COLORREF, 3> brushColors{ RGB(255,16,0), RGB(255,16,0), RGB(255,255,255) };
	std::uint32_t whiteboardStyleBackground = 0x123B32;
	Inkeys::Drawing::Draw3::Bridge::WhiteboardStyleToken whiteboardStyleToken;
	std::size_t BrushColorScope(Workspace workspace) noexcept
	{
		return workspace == Workspace::Whiteboard
			? (Inkeys::Drawing::Draw3::IsLightWhiteboardBackground(whiteboardStyleBackground) ? 1 : 2) : 0;
	}
	void ProjectSharedStyles(StateModeClass& target, Workspace workspace)
	{
		using namespace Inkeys::Business::PenWidth;
		const auto penMode = target.Pen.ModeSelect;
		target.Pen = sharedStyleState.Pen;
		target.Pen.ModeSelect = penMode;
		target.Pen.Brush1.color = brushColors[BrushColorScope(workspace)];
		auto resolve = [&](auto& slot, Family family) { slot.width = static_cast<float>(Resolve(slot.widthSelection, family, target.penWidthContext).resolvedWidthDip); };
		resolve(target.Pen.Brush1, Family::Brush);
		resolve(target.Pen.Highlighter1, Family::Highlighter);
		resolve(target.Pen.Laser, Family::Laser);
		target.Pen.Brush1.widthPreset = static_cast<float>(PresetDip(Preset::Medium, Family::Brush, target.penWidthContext));
		target.Pen.Highlighter1.widthPreset = static_cast<float>(PresetDip(Preset::Medium, Family::Highlighter, target.penWidthContext));
		for (int i=0; i<3; ++i) target.Pen.Laser.widthPreset[i] = static_cast<float>(PresetDip(static_cast<Preset>(i), Family::Laser, target.penWidthContext));
		// 形状旧字段仅保留值型快照投影，不再独立拥有有效属性。
		target.Shape.StraightLine1.widthSelection = target.Shape.Rectangle1.widthSelection = target.Pen.Brush1.widthSelection;
		target.Shape.StraightLine1.width = target.Shape.Rectangle1.width = target.Pen.Brush1.width;
		target.Shape.StraightLine1.color = target.Shape.Rectangle1.color = target.Pen.Brush1.color;
	}
	void CaptureSharedStylesLocked()
	{
		sharedStyleState.Pen = stateMode.Pen;
		brushColors[BrushColorScope(stateModeWorkspace)] = stateMode.Pen.Brush1.color;
	}
	std::atomic_uint64_t stateModeTransitionRevision = 0;
	// 进入可视化调试时的模式修订；0 表示未进入。任何后续修订变化都使该位自动失效。
	std::atomic_uint64_t canvasDebugVisualRevision = 0;
	// 画布调试开关只在本次运行有效，不进入配置；每次启动都是关闭。
	std::atomic_bool canvasDebugEnabled = false;
	std::atomic_uint64_t draw3ExitSelectionModeRevision = 0;
	std::mutex eraserPreferencesMutex;
	std::mutex palmEraserPreferencesMutex;
	Inkeys::Drawing::Draw3::PalmEraser::Settings ReadPalmEraserPreferencesLocked()
	{
		auto& saved = Inkeys::config.Drawing.PalmEraser;
		Inkeys::Drawing::Draw3::PalmEraser::Settings result;
		result.enabled = saved.Enabled.load();
		result.thresholdPercent = saved.ThresholdPercent.load();
		result.recognitionWindowMs = saved.RecognitionWindowMs.load();
		result.parallelWriting = saved.ParallelWriting.load();
		result.shape = saved.Shape.load();
		result.sizeMode = saved.SizeMode.load();
		result.sizeMethods = { saved.SizeMethodCircle.load(), saved.SizeMethodRectangle.load(), saved.SizeMethodSquare.load() };
		result.sizeMultiplierPercent = saved.SizeMultiplierPercent.load();
		const std::array fields{ &saved.Tools.Pen, &saved.Tools.HardPen, &saved.Tools.Highlighter,
			&saved.Tools.Laser, &saved.Tools.Eraser, &saved.Tools.Shape, &saved.Tools.Brush };
		for (size_t index = 0; index < fields.size(); ++index) result.tools[index] = fields[index]->load();
		return Inkeys::Drawing::Draw3::PalmEraser::NormalizeSettings(result);
	}
	Inkeys::Drawing::Draw3::SpeedEraser::InputSettings ReadEraserPreferences()
	{
		using namespace Inkeys::Drawing::Draw3::SpeedEraser;
		std::scoped_lock lock(eraserPreferencesMutex);
		auto& saved=Inkeys::config.Drawing.Eraser;
		const std::array fields{&saved.MouseLeft,&saved.MouseRight,&saved.Touch,&saved.PenTip,&saved.PenTail};
		InputSettings result;result.automaticEnabled=saved.Automatic.load();
		result.automaticPenSupported=AutomaticPenResponseAvailable();
		result.baseSize=RestoreBaseSize(saved.BaseDiameterDip.load());
		result.sensitivity=RestoreSensitivity(saved.Sensitivity.load());
		using namespace Inkeys::Drawing::Draw3;
		const int shape = saved.Shape.load(), pattern = saved.CursorPattern.load(), theme = saved.CursorTheme.load();
		result.shape = static_cast<EraserShape>(shape >= 0 && shape <= 2 ? shape : 0);
		result.cursorPattern = static_cast<EraserCursorPattern>(pattern >= 0 && pattern <= 2 ? pattern : 0);
		result.cursorTheme = static_cast<EraserCursorTheme>(theme >= 0 && theme <= 1 ? theme : 0);
		for(size_t i=0;i<fields.size();++i)
			result.entries[i].kind=RestoreEraserKind(fields[i]->load(),-1,static_cast<InputEntry>(i));
		result.entries[3].penResponse=RestorePenResponse(saved.PenTipResponse.load(),result.automaticPenSupported);
		result.entries[4].penResponse=RestorePenResponse(saved.PenTailResponse.load(),result.automaticPenSupported);
		return result;
	}
	bool ExitSelectionHandoffPending() noexcept
	{
		const auto revision = draw3ExitSelectionModeRevision.load(
			std::memory_order_acquire);
		return revision != 0 && revision == stateModeTransitionRevision.load(
			std::memory_order_acquire);
	}
	std::atomic_bool draw3PresentationRetryPending = false;
	bool draw3PresentationFailureActive = false;
	bool draw3SelectionWaitActive = false;
	bool draw3PresentationExitRefreshPending = false;
	enum class Draw3PresentationGateWaitReason : std::uint8_t
	{
		None,
		BridgeModeMismatch,
		SelectionHandoff,
		FirstFrame,
		SelectionOutput,
	};
	Draw3PresentationGateWaitReason draw3PresentationGateWaitReason =
		Draw3PresentationGateWaitReason::None;
	using Inkeys::Window::SettingOwnerEnvironment;
	using Inkeys::Window::SettingOwnerIntent;
	using Inkeys::Window::SettingOwnerTarget;
	std::mutex settingOwnerMutex;
	Inkeys::Window::SettingOwnerPolicy settingOwnerPolicy;
	std::optional<SettingOwnerIntent> appliedSettingOwner, submittedSettingOwner;
	std::optional<Inkeys::Window::CommandReceipt> toolOwnerReceipt;
	bool raiseRootAfterOwnerAttach = false;

	void PublishSettingOwnerDesiredState(bool drawing) noexcept
	{
		std::scoped_lock lock(settingOwnerMutex);
		settingOwnerPolicy.PublishTool(drawing);
	}

	// 调用者持有协调锁。只有 Settings 线程的终态回执才允许覆盖已应用记录。
	bool RetireToolOwnerRequest()
	{
		using Inkeys::Window::CommandPhase;
		if (!toolOwnerReceipt) return true;
		const auto phase = toolOwnerReceipt->Phase();
		if (phase == CommandPhase::Queued || phase == CommandPhase::Executing) return false;
		if (phase == CommandPhase::Committed)
		{
			appliedSettingOwner = submittedSettingOwner;
			if (raiseRootAfterOwnerAttach)
				(void)Inkeys::Window::GetService().RequestTopmostRefreshAsync(Inkeys::Window::RootRaiseTrigger::Setting);
		}
		else appliedSettingOwner.reset();
		toolOwnerReceipt.reset();
		return true;
	}

	bool StageSettingOwnerSwitch(std::uint64_t id, Workspace destination, std::uint64_t generation,
		const Inkeys::Window::EnvironmentWindowSnapshot& before)
	{
		using namespace Inkeys::Window;
		std::scoped_lock lock(settingOwnerMutex);
		if (!RetireToolOwnerRequest() || settingOwnerPolicy.Switching()) return false;
		auto& service = GetService();
		const HWND setting = service.Handle(WindowRole::Setting);
		if (!setting) return false;
		const HWND previous = before.settingOwner;
		SettingOwnerIntent snapshot;
		if (previous)
		{
			const auto role = RoleFromHandle(previous);
			if (role != WindowRole::Whiteboard && role != WindowRole::Drawpad) return false;
			snapshot = { role == WindowRole::Whiteboard ? SettingOwnerTarget::Whiteboard : SettingOwnerTarget::Drawpad,
				before.surfaces[static_cast<std::size_t>(role)].generation };
		}
		const auto environment = destination == Workspace::Whiteboard ? SettingOwnerEnvironment::Whiteboard
			: destination == Workspace::Presentation ? SettingOwnerEnvironment::Presentation : SettingOwnerEnvironment::Desktop;
		return settingOwnerPolicy.Begin(id, { environment, generation }, snapshot);
	}

	Inkeys::Window::CommandReceipt RequestSettingOwnerSwitch(std::uint64_t id, bool rollback = false, bool presentationEnded = false)
	{
		std::scoped_lock lock(settingOwnerMutex);
		if (presentationEnded) settingOwnerPolicy.PresentationEnded(id);
		const auto desired = settingOwnerPolicy.Requested(id, rollback);
		if (!desired) return {};
		submittedSettingOwner = desired;
		return Inkeys::Window::GetService().RequestSettingOwner(*desired);
	}

	void FinishSettingOwnerSwitch(std::uint64_t id, bool committed)
	{
		std::scoped_lock lock(settingOwnerMutex);
		if (!settingOwnerPolicy.Requested(id, false)) return;
		settingOwnerPolicy.Finish(id, committed);
		// A/B 可能从未应用候选，C 恢复的是 T0 的物理 owner；让下次工具协调重新核对意图。
		if (committed) appliedSettingOwner = submittedSettingOwner;
		else appliedSettingOwner.reset();
	}

	void ReconcileSettingOwnerDesiredState()
	{
		using namespace Inkeys::Window;
		std::scoped_lock lock(settingOwnerMutex);
		if (settingOwnerPolicy.Switching() || !RetireToolOwnerRequest()) return;
		auto& service = GetService();
		auto scene = settingOwnerPolicy.Active();
		if (scene.environment != SettingOwnerEnvironment::Whiteboard)
			scene.generation = service.WindowGeneration(WindowRole::Drawpad);
		const auto desired = settingOwnerPolicy.Resolve(scene);
		if (appliedSettingOwner == desired) return;
		const HWND setting = service.Handle(WindowRole::Setting);
		if (!setting) return;
		raiseRootAfterOwnerAttach = desired.target == SettingOwnerTarget::Drawpad
			&& GetWindow(setting, GW_OWNER) != service.Handle(WindowRole::Drawpad);
		submittedSettingOwner = desired;
		toolOwnerReceipt = service.RequestSettingOwner(desired);
	}

	Workspace CurrentPrimaryWorkspace() noexcept
	{
		return PptSessionActive()
			? Workspace::Presentation : Workspace::Desktop;
	}

	enum class Draw3PresentationReconcileResult : std::uint8_t
	{
		Waiting,
		Applied,
		Retry,
	};

	enum class WhiteboardPhase : std::uint8_t
	{
		Inactive,
		Entering,
		Active,
		Exiting,
	};


	std::atomic_bool whiteboardDesired = false;
	// 偶数属于可返回的 PPT 意图；奇数先于 desired 发布，封住进入白板时的并发准入缝隙。
	std::atomic_uint64_t whiteboardInputEpoch = 2;
	std::atomic_bool whiteboardPreviousRequested = false;
	std::atomic_bool whiteboardNextRequested = false;
	std::atomic<WhiteboardPhase> whiteboardPhase = WhiteboardPhase::Inactive;
	// 进入白板的环境事务从开始到结束一直置位。期间即使新请求已把意图改回 PPT（phase=Exiting），
	// 场景仍归 Draw3 事务所有，PPT 轮询不得直接发布场景或工具，否则 T2 永远等不到白板帧。
	std::atomic_bool whiteboardEnteringInFlight = false;
	// 失败按类别独立计时：一类的进展不能清零另一类，避免 Prepare 成功/Complete 反复失败时无限重复显示/隐藏。
	enum class WorkspaceFailureKind : std::uint8_t { Wait, NativePrepare, NativeComplete, Count };
	inline constexpr auto WorkspaceNoProgressBudget = std::chrono::seconds(15);
	inline constexpr auto WorkspaceRetryBackoffCap = std::chrono::seconds(2);
	struct WorkspaceFailureClock
	{
		std::optional<std::chrono::steady_clock::time_point> failingSince; // 本类别自上次进展后的首次失败
		unsigned attempts = 0;
	};
	// 只有本协调快照决定稳定工作区；旧 phase/desired 是对外兼容投影。
	struct WorkspaceHandoff
	{
		using Clock = std::chrono::steady_clock;
		Workspace desired = Workspace::Desktop;
		Workspace committed = Workspace::Desktop;
		std::uint64_t revision = 2;
		std::uint64_t hostGeneration = 0;
		bool pending = false;
		bool minimized = false;
		bool committedMinimized = false;
		bool whiteboardInvolved = false;
		std::array<WorkspaceFailureClock, static_cast<std::size_t>(WorkspaceFailureKind::Count)> failureClocks{};
		Clock::time_point retryAt{};
		bool failed = false;
		bool activate = false;

		bool Request(Workspace target, bool viewMinimized = false, bool force = false, bool allowActivation = true) noexcept
		{
			// 最小化后的活动工作区是桌面或放映，独立白板仍保留任务栏入口。
			if (!force && desired == target && minimized == viewMinimized) return false;
			whiteboardInvolved = whiteboardInvolved || desired == Workspace::Whiteboard ||
				committed == Workspace::Whiteboard || target == Workspace::Whiteboard;
			activate = allowActivation && target == Workspace::Whiteboard && !viewMinimized &&
				((pending && activate && desired == target) || desired != Workspace::Whiteboard || minimized);
			desired = target;
			minimized = viewMinimized;
			revision = ((revision + 2) & ~std::uint64_t{ 1 }) |
				(target == Workspace::Whiteboard ? 1U : 0U);
			hostGeneration = 0;
			pending = true; // 取消回到 committed 也仍欠旧物理操作的退休。
			failureClocks = {};
			retryAt = {};
			failed = false;
			return true;
		}
		bool Commit(std::uint64_t expected, bool targetReady, bool nativeReady) noexcept
		{
			if (!pending || failed || revision != expected || !targetReady || !nativeReady) return false;
			committed = desired;
			committedMinimized = minimized;
			whiteboardInvolved = committed == Workspace::Whiteboard;
			pending = false;
			return true;
		}
		bool Fail(std::uint64_t expected, WorkspaceFailureKind kind, Clock::time_point now) noexcept
		{
			if (!pending || revision != expected || failed) return false;
			auto& clock = failureClocks[static_cast<std::size_t>(kind)];
			if (!clock.failingSince) clock.failingSince = now;
			++clock.attempts;
			const Clock::time_point deadline = *clock.failingSince + WorkspaceNoProgressBudget;
			if (now >= deadline) { failed = true; return true; }
			// 退避 250ms 起翻倍、上限 2s，并夹紧到本类别判定时刻，避免退避把判死推迟到 15 秒之后。
			const auto backoff = std::min<Clock::duration>(
				std::chrono::milliseconds(250U << (std::min)(clock.attempts - 1, 3U)), WorkspaceRetryBackoffCap);
			retryAt = std::min<Clock::time_point>(now + backoff, deadline);
			return false;
		}
		// 真实进展只清零对应类别；不动 retryAt，进展通知不加速已安排的退避。
		void NoteProgress(std::uint64_t expected, WorkspaceFailureKind kind) noexcept
		{
			if (!pending || revision != expected || failed) return;
			failureClocks[static_cast<std::size_t>(kind)] = {};
		}
		// 只读：该类别是否已连续无进展失败满 15 秒（供不再重复调用 Fail 的等待分支判死）。
		bool Exhausted(WorkspaceFailureKind kind, Clock::time_point now) const noexcept
		{
			const auto& clock = failureClocks[static_cast<std::size_t>(kind)];
			return clock.failingSince && now >= *clock.failingSince + WorkspaceNoProgressBudget;
		}
		bool Ready(Clock::time_point now) const noexcept { return pending && !failed && now >= retryAt; }
		bool Retry(std::uint64_t expected) noexcept
		{
			if (!pending || !failed || revision != expected) return false;
			// 显式重试是新请求；退休 fence 的旧版本不能再次打开。
			return Request(desired, minimized, true);
		}
	};
	enum class WorkspaceWaitVerdict : std::uint8_t { Progressed, Waiting, Stalled };
	struct WorkspaceWaitTracker
	{
		using Clock = std::chrono::steady_clock;
		Clock::time_point checkedAt{};
		std::uint64_t outputRevision = 0;
		std::uint64_t contentRevision = 0;
		std::optional<Inkeys::Drawing::Draw3::Bridge::PresentationReadyIdentity> presentation;
		std::uint64_t requestRevision = 0;

		[[nodiscard]] WorkspaceWaitVerdict Stalled(
			const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
			std::uint64_t nextRequestRevision,
			Clock::time_point now = Clock::now()) noexcept
		{
			const bool changed = outputRevision != runtime.readyOutputRevision ||
				contentRevision != runtime.presentedContentRevision || presentation != runtime.presentationUiReady ||
				requestRevision != nextRequestRevision;
			if (changed)
			{
				outputRevision = runtime.readyOutputRevision;
				contentRevision = runtime.presentedContentRevision;
				presentation = runtime.presentationUiReady;
				requestRevision = nextRequestRevision;
				checkedAt = now;
				return WorkspaceWaitVerdict::Progressed;
			}
			// 异步完成可在一拍内多次唤醒；通知次数不能缩短原有 250ms 无进展预算。
			if (now < checkedAt + std::chrono::milliseconds(250)) return WorkspaceWaitVerdict::Waiting;
			checkedAt = now;
			return WorkspaceWaitVerdict::Stalled;
		}
	};
	[[nodiscard]] bool WorkspaceNativePending(Inkeys::Window::CommandPhase phase) noexcept
	{
		return phase == Inkeys::Window::CommandPhase::Queued || phase == Inkeys::Window::CommandPhase::Executing;
	}
	[[nodiscard]] bool CancelWorkspaceNativeAndRetired(const Inkeys::Window::WorkspaceWindowReceipt& receipt)
	{
		receipt.Cancel();
		return !WorkspaceNativePending(receipt.Phase());
	}
	struct WorkspaceNativeOperation
	{
		Inkeys::Window::WorkspaceWindowReceipt receipt;
		Inkeys::Window::WorkspaceWindowPolicy policy;
		std::function<bool()> stillDesired;
		bool completing = false;
		Inkeys::Business::PptFocusForeground focusBefore;
		bool focusMayFallBack = false;
		WorkspaceHandoff::Clock::time_point submittedAt = WorkspaceHandoff::Clock::now();
		bool timeoutNoted = false;

		[[nodiscard]] bool CanConsume(bool complete) const
		{ return completing == complete && stillDesired && stillDesired() && receipt.Current(); }
		bool NoteExecutingTimeout(WorkspaceHandoff::Clock::time_point now = WorkspaceHandoff::Clock::now())
		{
			if (timeoutNoted || !WorkspaceNativePending(receipt.Phase())
				|| now < submittedAt + std::chrono::milliseconds(1500)) return false;
			timeoutNoted = true;
			receipt.Cancel();
			// 与原同步期限一致：排队过期不计 API 故障，在途超时只计一次且继续保留恢复责任。
			return receipt.Phase() == Inkeys::Window::CommandPhase::Executing;
		}
	};
	std::mutex workspaceHandoffMutex;
	WorkspaceHandoff workspaceHandoff;
	// 事务已回滚时源环境恢复准入，失败通知另外保留原请求供用户重试。
	std::optional<WorkspaceHandoff> rolledBackWorkspaceRequest;
	enum class NativeWhiteboardRequest : std::uint64_t { Restore = 1, Minimize = 2, Close = 3 };
	std::atomic_uint64_t whiteboardNativeRequest = 0;
	std::atomic_uint64_t whiteboardNativeViewProjection = 2U << 1;
	std::optional<Inkeys::Business::PptSessionToken> basicControlSession;
	std::shared_ptr<const Inkeys::Drawing::Draw3::Bridge::PresentationTarget> returningPptPage;
	std::uint64_t returningPptEpoch = 0;

	WorkspaceHandoff ReadWorkspaceHandoff() noexcept
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		return workspaceHandoff;
	}
	// 主画布窗口对的宿主屏（多屏 2）：PPT 工作区为放映窗口所在屏，否则为主屏；其他屏的画布窗口对由每屏窗口
	// （多屏 5）各自覆盖所在屏。快照不可信（回退快照）或处于启动故障隔离子进程（窗口须留在屏外）时返回空，表示保持当前几何。
	[[nodiscard]] Inkeys::Window::WorkspaceCanvasBounds ResolveCanvasHostBounds(Workspace workspace,
		const std::optional<Inkeys::Business::PptSessionToken>& session) noexcept
	{
		if (Inkeys::Shutdown::IsAuthorizedStartupFailureChild()) return {};
		const auto snapshot = Inkeys::Display::GetSnapshot();
		if (!snapshot || snapshot->fallback) return {};
		const Inkeys::Display::MonitorInfo* monitor = nullptr;
		if (workspace == Workspace::Presentation && session && session->active && session->showWindow)
			if (const HWND show = reinterpret_cast<HWND>(session->showWindow); IsWindow(show))
				monitor = snapshot->Find(MonitorFromWindow(show, MONITOR_DEFAULTTONEAREST));
		if (!monitor) monitor = snapshot->Primary();
		if (!monitor) return {};
		return { monitor->bounds.left, monitor->bounds.top, monitor->bounds.right, monitor->bounds.bottom };
	}
	// 多屏 5：副屏画布只在桌面工作区使用；PPT 放映（D10）、白板以及离开桌面的切换途中只保留主画布对。
	[[nodiscard]] bool SecondaryCanvasesSuppressed(const WorkspaceHandoff& scene) noexcept
	{
		return scene.committed != Workspace::Desktop || (scene.pending && scene.desired != Workspace::Desktop)
			|| Inkeys::UI::Bar::PptPresentationActive();
	}
	// 主画布对宿主屏以外的每块在场屏一对（复制模式同矩形只算一块）；开关关闭、回退快照或启动故障隔离子进程时为空。
	[[nodiscard]] std::vector<Inkeys::Window::SecondaryCanvasRequest> ResolveSecondaryCanvasRequests(const WorkspaceHandoff& scene)
	{
		std::vector<Inkeys::Window::SecondaryCanvasRequest> desired;
		if (!Inkeys::MultiMonitorDrawingEnabled() || Inkeys::Shutdown::IsAuthorizedStartupFailureChild()) return desired;
		const auto snapshot = Inkeys::Display::GetSnapshot();
		if (!snapshot || snapshot->fallback || snapshot->monitors.size() < 2) return desired;
		// 切换途中取目的工作区的宿主屏（准备阶段会把主画布对移过去），否则取已提交工作区。
		const Workspace hostWorkspace = scene.pending ? scene.desired : scene.committed;
		std::optional<Inkeys::Business::PptSessionToken> session;
		if (hostWorkspace == Workspace::Presentation) session = Inkeys::Business::CapturePptInputSession();
		const auto host = ResolveCanvasHostBounds(hostWorkspace, session);
		if (host.Empty()) return desired;
		const RECT hostRect = host.Rect();
		for (const auto& monitor : snapshot->monitors)
		{
			RECT overlap{};
			if (monitor.identity.empty() || IntersectRect(&overlap, &monitor.bounds, &hostRect)) continue;
			if (std::any_of(desired.begin(), desired.end(), [&](const Inkeys::Window::SecondaryCanvasRequest& item)
				{ return EqualRect(&item.bounds, &monitor.bounds) != FALSE; })) continue;
			desired.push_back({ monitor.identity, monitor.bounds });
		}
		return desired;
	}
	[[nodiscard]] bool SameSecondaryCanvasRequests(const std::vector<Inkeys::Window::SecondaryCanvasRequest>& left,
		const std::vector<Inkeys::Window::SecondaryCanvasRequest>& right) noexcept
	{
		return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(),
			[](const auto& a, const auto& b) { return a.identity == b.identity && EqualRect(&a.bounds, &b.bounds) && a.retiring == b.retiring; });
	}
	struct SecondaryCanvasRequestState
	{
		std::mutex mutex;
		std::vector<Inkeys::Window::SecondaryCanvasRequest> requested;
		Inkeys::Window::CommandReceipt receipt;
		std::chrono::steady_clock::time_point requestedAt{};
		bool requestedOnce = false;
	} secondaryCanvasRequests;
	// 最近一次成功发布给 Draw3 的附属目标。
	struct PublishedSecondaryTarget
	{
		std::wstring identity;
		RECT bounds{};
		HWND primary = nullptr, auxiliary = nullptr;
		std::uint64_t generation = 0;
		bool whiteboard = false;
		[[nodiscard]] bool operator==(const PublishedSecondaryTarget& other) const noexcept
		{
			return identity == other.identity && EqualRect(&bounds, &other.bounds) && primary == other.primary
				&& auxiliary == other.auxiliary && generation == other.generation && whiteboard == other.whiteboard;
		}
	};
	// 多屏 6 跟进：附属窗口（副屏画布对的 Drawpad、副屏白板）退休记账。窗口先从 Draw3 发布中撤出，记下撤出它的发布版本 R；
	// Draw3 已生效版本追上 R（撤下的会话都已释放）且不在同一轮时才从请求中去掉、销毁。退休中的（HWND, 代次）不再发布，
	// 同身份的新窗口要等旧窗口从窗口快照消失（销毁命令完成）后才请求创建。
	struct SecondaryRetirement
	{
		std::wstring identity;
		RECT bounds{};
		HWND hwnd = nullptr;
		std::uint64_t generation = 0;
		bool whiteboard = false;
		bool withdrawn = false;      // 已有不含它的发布（revision 有效）；否则仍在当前发布中，等下一次发布撤出
		std::uint64_t revision = 0;
		std::uint64_t iteration = 0; // 取得 revision 时的状态线程轮次
	};
	// 以下全部受 secondaryCanvasRequests.mutex 保护（显示回调、PPT 轮询与状态线程都会规划副屏画布对）。
	struct SecondaryPublicationState
	{
		std::vector<PublishedSecondaryTarget> targets;
		std::uint64_t host = 0;
		bool valid = false;
		std::uint64_t iteration = 0; // 状态线程每轮开头递增
		std::vector<SecondaryRetirement> retirements;
	} secondaryPublication;
	[[nodiscard]] HWND SecondaryWindowHandle(const Inkeys::Window::SecondaryCanvasPair& pair) noexcept { return pair.drawpad; }
	[[nodiscard]] HWND SecondaryWindowHandle(const Inkeys::Window::SecondaryWhiteboardWindow& window) noexcept { return window.hwnd; }
	[[nodiscard]] bool SecondaryRetiring(HWND hwnd, std::uint64_t generation) noexcept
	{
		const auto& entries = secondaryPublication.retirements;
		return std::any_of(entries.begin(), entries.end(),
			[&](const SecondaryRetirement& item) { return item.hwnd == hwnd && item.generation == generation; });
	}
	[[nodiscard]] bool SecondaryReleased(const SecondaryRetirement& item) noexcept
	{
		return item.withdrawn && item.iteration < secondaryPublication.iteration
			&& Inkeys::Drawing::Draw3::SecondaryCanvasTargetsAppliedRevision() >= item.revision;
	}
	// 由期望集合与窗口快照得出发给窗口服务的请求：不再期望或移屏失败的窗口转入退休；未释放的退休窗口以 retiring 项
	// 原样留住（隐藏、不移屏），已释放的从请求中去掉（销毁）；身份仍被旧窗口占着的期望项本轮不建。
	template <typename Window>
	[[nodiscard]] std::vector<Inkeys::Window::SecondaryCanvasRequest> PlanSecondaryRequests(bool whiteboard,
		const std::vector<Inkeys::Window::SecondaryCanvasRequest>& desired, const std::vector<Window>& windows)
	{
		auto& state = secondaryPublication;
		auto& retirements = state.retirements;
		// 旧窗口已从快照消失（销毁完成，或窗口服务兜底退休）：出列，同身份此后可以新建。
		std::erase_if(retirements, [&](const SecondaryRetirement& item)
		{
			return item.whiteboard == whiteboard && std::none_of(windows.begin(), windows.end(), [&](const Window& window)
				{ return SecondaryWindowHandle(window) == item.hwnd && window.generation == item.generation; });
		});
		for (const auto& window : windows)
		{
			const HWND hwnd = SecondaryWindowHandle(window);
			if (SecondaryRetiring(hwnd, window.generation)) continue;
			if (!window.geometryFailed && std::any_of(desired.begin(), desired.end(),
				[&](const Inkeys::Window::SecondaryCanvasRequest& item) { return item.identity == window.identity; })) continue;
			// 不在当前发布中：最近一次发布已不含它（或从未发布），以当前发布版本为 R。
			const bool published = std::any_of(state.targets.begin(), state.targets.end(),
				[&](const PublishedSecondaryTarget& target) { return target.primary == hwnd && target.generation == window.generation; });
			retirements.push_back({ window.identity, window.bounds, hwnd, window.generation, whiteboard, !published,
				published ? 0 : Inkeys::Drawing::Draw3::SecondaryCanvasTargetsPublishedRevision(), state.iteration });
		}
		std::vector<Inkeys::Window::SecondaryCanvasRequest> request;
		for (const auto& item : retirements)
			if (item.whiteboard == whiteboard && !SecondaryReleased(item))
				request.push_back({ item.identity, item.bounds, true });
		for (const auto& item : desired)
			if (std::none_of(retirements.begin(), retirements.end(),
				[&](const SecondaryRetirement& old) { return old.whiteboard == whiteboard && old.identity == item.identity; }))
				request.push_back(item);
		return request;
	}
	// 多屏 5：按当前显示快照与工作区请求副屏画布窗口对；只入队不等待，可在显示快照回调中调用。
	// 期望未变且已达成（或仍在执行）时不重发；同一期望失败或未达成时每秒最多重发一次。
	void UpdateSecondaryCanvasPairs() noexcept
	{
		try
		{
			// 显示回调、PPT 轮询与状态线程都会调用：读工作区、更新抑制、发出期望集合放在同一临界区，
			// 先读到旧工作区的调用不能在后读到新工作区的调用之后覆盖抑制状态或期望集合。
			std::scoped_lock lock(secondaryCanvasRequests.mutex);
			const auto scene = ReadWorkspaceHandoff();
			auto& service = Inkeys::Window::GetService();
			service.SetSecondaryCanvasesSuppressed(SecondaryCanvasesSuppressed(scene));
			const auto pairs = service.SecondaryCanvasPairs();
			// 多屏 6 跟进：不再期望或移屏失败的窗口对先退休（隐藏并撤出发布），Draw3 确认释放后才销毁。
			auto desired = PlanSecondaryRequests(false, ResolveSecondaryCanvasRequests(scene), pairs);
			auto& state = secondaryCanvasRequests;
			const auto phase = state.receipt.Phase();
			const bool pending = phase == Inkeys::Window::CommandPhase::Queued || phase == Inkeys::Window::CommandPhase::Executing;
			const bool same = state.requestedOnce && SameSecondaryCanvasRequests(desired, state.requested);
			if (same && pending) return;
			if (!pending)
			{
				// 多屏 9：主放大镜存在时，缺放大镜的副屏对也算未达成，按既有节奏重发让窗口服务补建。
				const bool magnifierExpected = service.Handle(Inkeys::Window::WindowRole::MagnifierHost) != nullptr;
				const bool satisfied = pairs.size() == desired.size() && std::all_of(desired.begin(), desired.end(),
					[&](const Inkeys::Window::SecondaryCanvasRequest& item)
					{
						return std::any_of(pairs.begin(), pairs.end(), [&](const Inkeys::Window::SecondaryCanvasPair& pair)
							{ return pair.identity == item.identity && EqualRect(&pair.bounds, &item.bounds) && pair.retiring == item.retiring
								&& (item.retiring || (!pair.geometryFailed && (!magnifierExpected || pair.magnifierHost))); });
					});
				if (satisfied)
				{
					state.requested = std::move(desired);
					state.requestedOnce = true;
					return;
				}
			}
			const auto now = std::chrono::steady_clock::now();
			if (same && now - state.requestedAt < std::chrono::seconds(1)) return;
			// 多屏 9：增删、移屏副屏窗口前定格必须完全退出——拓扑变化时先请求退出定格，再等协调线程处理完全部请求、
			// 确认各屏放大镜都已撤下后才发出请求，避免窗口线程销毁控件时协调线程仍向它提交源矩形。
			// 同一期望的重发同样要过这道检查（但不重复退出定格）。
			if (!same && Inkeys::UI::Freeze::IsActive())
				(void)Inkeys::UI::Freeze::DeactivateIfRevision(Inkeys::UI::Freeze::Snapshot().revision);
			if (Inkeys::UI::Freeze::IsActive() || !MagnifierGroupIdleAndConcealed()) return;
			state.receipt = service.RequestSecondaryCanvasPairs(desired);
			state.requested = std::move(desired);
			state.requestedAt = now;
			state.requestedOnce = true;
		}
		catch (...) {}
	}
	// 多屏 6：白板已提交且不在切换中时，副屏白板替代桌面画布对成为 Draw3 附属目标（二者从不同时发布）。
	[[nodiscard]] bool SecondaryWhiteboardsActive(const WorkspaceHandoff& scene) noexcept
	{
		return scene.committed == Workspace::Whiteboard && !scene.pending;
	}
	// 主白板所在屏（主屏）以外的每块在场屏一个副屏白板；开关关闭、单屏或回退快照时为空。
	[[nodiscard]] std::vector<Inkeys::Window::SecondaryCanvasRequest> ResolveSecondaryWhiteboardRequests(const WorkspaceHandoff& scene) noexcept
	{
		try { return SecondaryWhiteboardsActive(scene) ? ResolveSecondaryCanvasRequests(scene) : std::vector<Inkeys::Window::SecondaryCanvasRequest>{}; }
		catch (...) { return {}; }
	}
	// 多屏 5/6：把附属目标整体发布给 Draw3。白板期间发布期望集合内的副屏白板（Whiteboard/OpaqueWindow）；
	// 否则发布桌面画布对（PPT 与切换途中为空集合，与原来一致）。只由状态线程调用；内容或 Host 代次变化时才发布。
	// 多屏 6 跟进：退休中（含移屏失败）的（HWND, 代次）一律不发布；发布成功后给本次撤下的退休窗口记下发布版本 R。
	void PublishSecondaryCanvasTargets(std::uint64_t hostGeneration, const WorkspaceHandoff& scene,
		const std::vector<Inkeys::Window::SecondaryCanvasRequest>& whiteboardDesired) noexcept
	{
		try
		{
			// 与规划共用一把锁：标记退休与“撤出它的发布版本”必须对应同一份发布记录。
			std::scoped_lock lock(secondaryCanvasRequests.mutex);
			auto& state = secondaryPublication;
			auto& service = Inkeys::Window::GetService();
			const auto publishable = [](HWND hwnd, std::uint64_t generation, bool retiring, bool geometryFailed)
			{ return !retiring && !geometryFailed && !SecondaryRetiring(hwnd, generation); };
			std::vector<PublishedSecondaryTarget> next;
			if (SecondaryWhiteboardsActive(scene))
			{
				for (const auto& board : service.SecondaryWhiteboards())
					if (publishable(board.hwnd, board.generation, board.retiring, board.geometryFailed)
						&& std::any_of(whiteboardDesired.begin(), whiteboardDesired.end(),
							[&](const Inkeys::Window::SecondaryCanvasRequest& item) { return item.identity == board.identity; }))
						next.push_back({ board.identity, board.bounds, board.hwnd, nullptr, board.generation, true });
			}
			else if (!SecondaryCanvasesSuppressed(scene))
				for (const auto& pair : service.SecondaryCanvasPairs())
					if (publishable(pair.drawpad, pair.generation, pair.retiring, pair.geometryFailed))
						next.push_back({ pair.identity, pair.bounds, pair.drawpad, pair.presentation, pair.generation, false });
			if (state.valid && state.host == hostGeneration && next == state.targets) return;
			using namespace Inkeys::Drawing::Draw3;
			const auto stampWithdrawn = [&state]
			{
				const auto revision = SecondaryCanvasTargetsPublishedRevision();
				for (auto& item : state.retirements)
					if (!item.withdrawn) { item.withdrawn = true; item.revision = revision; item.iteration = state.iteration; }
			};
			std::vector<SecondaryCanvasTarget> targets;
			targets.reserve(next.size());
			for (const auto& item : next)
				targets.push_back({ item.identity, item.whiteboard
					? EnvironmentTarget{ Bridge::Workspace::Whiteboard, item.primary, nullptr, TargetPresentationKind::OpaqueWindow, item.generation }
					: EnvironmentTarget{ Bridge::Workspace::Desktop, item.primary, item.auxiliary, TargetPresentationKind::TransparentOverlay, item.generation },
					item.bounds });
			if (!SetSecondaryCanvasTargets(std::move(targets)))
			{
				// 下一轮重试发布。Host 未运行时不存在附属会话（已生效版本即发布版本）：按“已全部撤出”记账；
				// Host 仍在运行（产品正在停止）时 Draw3 可能仍持有上次发布的目标，记录保持不变，等它停下。
				state.valid = false;
				if (!ProductHost().Running())
				{
					state.targets.clear();
					stampWithdrawn();
				}
				return;
			}
			Inkeys::Log::Info(Inkeys::Log::Module::Window, "副屏附属目标已发布 kind={} count={} host={}",
				SecondaryWhiteboardsActive(scene) ? "whiteboard" : "desktop", next.size(), hostGeneration);
			state.targets = std::move(next);
			state.host = hostGeneration;
			state.valid = true;
			// 等待撤出的退休窗口都不在本次发布中：记下本次版本 R，Draw3 已生效版本追上 R 后才销毁。
			stampWithdrawn();
		}
		catch (...) {}
	}
	// 副屏白板请求记录（去重与重发节奏同副屏画布对；受 secondaryCanvasRequests.mutex 保护）。
	struct SecondaryWhiteboardRequestState
	{
		std::vector<Inkeys::Window::SecondaryCanvasRequest> requested;
		Inkeys::Window::CommandReceipt receipt;
		std::chrono::steady_clock::time_point requestedAt{};
		bool requestedOnce = false;
	} secondaryWhiteboardRequests;
	// 多屏 6：按期望集合请求副屏白板窗口（只入队不等待）。不再期望（离开白板、候选重建、拔屏）或移屏失败的窗口
	// 先退休：隐藏并撤出 Draw3 发布，Draw3 确认释放后才销毁（见 PlanSecondaryRequests）。
	void UpdateSecondaryWhiteboards(const std::vector<Inkeys::Window::SecondaryCanvasRequest>& desired) noexcept
	{
		try
		{
			std::scoped_lock lock(secondaryCanvasRequests.mutex);
			auto& state = secondaryWhiteboardRequests;
			auto& service = Inkeys::Window::GetService();
			const auto windows = service.SecondaryWhiteboards();
			const auto request = PlanSecondaryRequests(true, desired, windows);
			const auto phase = state.receipt.Phase();
			const bool pending = phase == Inkeys::Window::CommandPhase::Queued || phase == Inkeys::Window::CommandPhase::Executing;
			const bool same = state.requestedOnce && SameSecondaryCanvasRequests(request, state.requested);
			if (same && pending) return;
			if (!pending)
			{
				const bool satisfied = windows.size() == request.size() && std::all_of(request.begin(), request.end(),
					[&](const Inkeys::Window::SecondaryCanvasRequest& item)
					{
						return std::any_of(windows.begin(), windows.end(), [&](const Inkeys::Window::SecondaryWhiteboardWindow& window)
							{ return window.identity == item.identity && EqualRect(&window.bounds, &item.bounds)
								&& window.retiring == item.retiring && (item.retiring || !window.geometryFailed); });
					});
				if (satisfied)
				{
					state.requested = request;
					state.requestedOnce = true;
					return;
				}
			}
			const auto now = std::chrono::steady_clock::now();
			if (same && now - state.requestedAt < std::chrono::seconds(1)) return;
			state.receipt = service.RequestSecondaryWhiteboards(request);
			state.requested = request;
			state.requestedAt = now;
			state.requestedOnce = true;
		}
		catch (...) {}
	}
	// 状态线程每轮开头调用：推进退休判定的轮次（同一轮内撤出的窗口不会在该轮销毁）。
	void AdvanceSecondaryIteration() noexcept
	{
		try
		{
			std::scoped_lock lock(secondaryCanvasRequests.mutex);
			++secondaryPublication.iteration;
		}
		catch (...) {}
	}
	void ProjectWorkspaceHandoffLocked() noexcept
	{
		whiteboardInputEpoch.store(workspaceHandoff.revision, std::memory_order_release);
		whiteboardDesired.store(workspaceHandoff.desired == Workspace::Whiteboard, std::memory_order_release);
		const auto phase = workspaceHandoff.pending
			? (workspaceHandoff.desired == Workspace::Whiteboard ? WhiteboardPhase::Entering
				: workspaceHandoff.whiteboardInvolved ? WhiteboardPhase::Exiting : WhiteboardPhase::Inactive)
			: workspaceHandoff.committed == Workspace::Whiteboard ? WhiteboardPhase::Active : WhiteboardPhase::Inactive;
		whiteboardPhase.store(phase, std::memory_order_release);
		whiteboardNativeViewProjection.store((workspaceHandoff.revision << 1) | (workspaceHandoff.minimized ? 1U : 0U), std::memory_order_release);
	}
	WorkspaceHandoff RequestWorkspace(Workspace target, bool minimized = false, bool force = false, bool allowActivation = true) noexcept
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		if (workspaceHandoff.Request(target, minimized, force, allowActivation)) rolledBackWorkspaceRequest.reset();
		ProjectWorkspaceHandoffLocked();
		return workspaceHandoff;
	}
	std::optional<WorkspaceHandoff> RequestWorkspaceIfRevision(Workspace target, bool minimized,
		bool force, std::uint64_t expectedRevision) noexcept
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		if (workspaceHandoff.revision != expectedRevision) return std::nullopt;
		if (workspaceHandoff.Request(target, minimized, force)) rolledBackWorkspaceRequest.reset();
		ProjectWorkspaceHandoffLocked();
		return workspaceHandoff;
	}
	bool WorkspaceRequestCurrent(std::uint64_t revision) noexcept
	{
		const auto queued = whiteboardNativeRequest.load(std::memory_order_acquire);
		return whiteboardInputEpoch.load(std::memory_order_acquire) == revision && (!queued || (queued >> 2) != revision);
	}
	void RetireNativeWhiteboardRequest(std::uint64_t captured) noexcept
	{
		if (captured) (void)whiteboardNativeRequest.compare_exchange_strong(captured, 0,
			std::memory_order_acq_rel, std::memory_order_acquire);
	}
	void QueueNativeWhiteboardRequest(NativeWhiteboardRequest action) noexcept
	{
		const auto projected = whiteboardNativeViewProjection.load(std::memory_order_acquire);
		const auto epoch = projected >> 1;
		if ((!(epoch & 1U) && !(projected & 1U)) || whiteboardInputEpoch.load(std::memory_order_acquire) != epoch) return;
		auto queued = whiteboardNativeRequest.load(std::memory_order_acquire);
		for (;;)
		{
			const auto desiredAction = (projected & 1U) ? NativeWhiteboardRequest::Minimize : NativeWhiteboardRequest::Restore;
			// 同一工作区版本内关闭优先，稍后的尺寸通知不能把任务栏关闭改写成还原。
			if ((queued >> 2) == epoch && static_cast<NativeWhiteboardRequest>(queued & 3U) == NativeWhiteboardRequest::Close)
				return;
			const bool oppositeQueued = queued && (queued >> 2) == epoch &&
				static_cast<NativeWhiteboardRequest>(queued & 3U) != action;
			// 相同视图只在撤销尚未消费的相反意图时排队；普通重复 SC 保持幂等。
			if (action != NativeWhiteboardRequest::Close && action == desiredAction && !oppositeQueued) return;
			if (whiteboardNativeViewProjection.load(std::memory_order_acquire) != projected ||
				whiteboardInputEpoch.load(std::memory_order_acquire) != epoch) return;
			const auto next = (epoch << 2) | static_cast<std::uint64_t>(action);
			if (queued == next) return;
			if (whiteboardNativeRequest.compare_exchange_weak(queued, next,
				std::memory_order_acq_rel, std::memory_order_acquire))
			{ Inkeys::Drawing::Draw3::NotifyProductWorkspaceProgress(); return; }
		}
	}
	bool CloseWorkspaceAdmission(const WorkspaceHandoff& request) noexcept
	{
		if (!request.pending) return true;
		const auto hostGeneration = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot().hostGeneration;
		// 绝不持协调锁进入 Product；旧 run 的同数字 epoch 也没有新 Host 的开关权限。
		if (!Inkeys::Drawing::Draw3::SetProductWorkspaceTransitionPending(request.revision, true, hostGeneration)) return false;
		std::scoped_lock lock(workspaceHandoffMutex);
		if (workspaceHandoff.revision != request.revision || !workspaceHandoff.pending) return false;
		workspaceHandoff.hostGeneration = hostGeneration;
		return true;
	}

	template<class PublishNotice>
	void FailWorkspaceRequestImpl(std::uint64_t revision, WorkspaceFailureKind kind, PublishNotice&& publish,
		WorkspaceHandoff::Clock::time_point now = WorkspaceHandoff::Clock::now())
	{
		bool firstFailure = false;
		bool whiteboard = false, involved = false;
		{
			std::scoped_lock lock(workspaceHandoffMutex);
			firstFailure = workspaceHandoff.Fail(revision, kind, now);
			whiteboard = workspaceHandoff.desired == Workspace::Whiteboard;
			involved = workspaceHandoff.whiteboardInvolved;
		}
		// 通知仅当前故障边沿一次，且不能持协调锁进入既有 UI FIFO。
		if (firstFailure) publish(revision, whiteboard, involved);
	}
	void FailWorkspaceRequest(std::uint64_t revision, WorkspaceFailureKind kind) noexcept
	{
		try
		{
			FailWorkspaceRequestImpl(revision, kind, [](auto token, bool whiteboard, bool involved)
			{ Inkeys::UI::Setting::QueueWorkspaceTransitionFailureNotice(token, whiteboard, involved); });
		}
		catch (...) { Inkeys::Log::Warn(Inkeys::Log::Module::State, "workspace failure notice queue rejected"); }
	}
	// 仅持协调锁清零对应类别，不进入 UI。
	void NoteWorkspaceProgress(std::uint64_t revision, WorkspaceFailureKind kind) noexcept
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		workspaceHandoff.NoteProgress(revision, kind);
	}
	void ObserveWorkspaceWait(WorkspaceWaitVerdict verdict, std::uint64_t revision) noexcept
	{
		if (verdict == WorkspaceWaitVerdict::Progressed) NoteWorkspaceProgress(revision, WorkspaceFailureKind::Wait);
		else if (verdict == WorkspaceWaitVerdict::Stalled) FailWorkspaceRequest(revision, WorkspaceFailureKind::Wait);
	}

	std::mutex whiteboardReturnFocusMutex;
	Inkeys::Business::PptFocusHandoff whiteboardReturnFocus;

	WorkspaceHandoff ConsumeNativeWhiteboardRequests()
	{
		auto request = ReadWorkspaceHandoff();
		auto captured = whiteboardNativeRequest.load(std::memory_order_acquire);
		const auto sourceRevision = request.revision;
		if (!captured) return request;
		if ((captured >> 2) != sourceRevision || (request.desired != Workspace::Whiteboard && !request.minimized))
		{
			RetireNativeWhiteboardRequest(captured);
			return request;
		}
		for (;;)
		{
			const auto action = static_cast<NativeWhiteboardRequest>(captured & 3U);
			const bool close = action == NativeWhiteboardRequest::Close;
			const bool minimize = action == NativeWhiteboardRequest::Minimize;
			const auto target = (close || minimize) ? CurrentPrimaryWorkspace() : Workspace::Whiteboard;
			const bool targetMinimized = minimize;
			const auto next = RequestWorkspaceIfRevision(target, targetMinimized,
				target == request.desired && targetMinimized == request.minimized, request.revision);
			if (!next) return ReadWorkspaceHandoff(); // 并发 public 请求已胜出，旧批不能覆盖它。
			request = *next;
			if (close || minimize)
			{
				std::scoped_lock lock(whiteboardReturnFocusMutex);
				whiteboardReturnFocus.Begin(Inkeys::Business::CapturePptFocusRequest());
			}
			auto expected = captured;
			if (whiteboardNativeRequest.compare_exchange_strong(expected, 0,
				std::memory_order_acq_rel, std::memory_order_acquire)) return request;
			// 接受旧包期间到达的同来源新意图仍属本批；在任何窗口写入前合并它。
			// 不清新来源包，它由下一轮按自己的当前 epoch 消费。
			if (!expected || (expected >> 2) != sourceRevision) return ReadWorkspaceHandoff();
			captured = expected;
		}
	}

	bool ForegroundMatchesWindowRole(const Inkeys::Business::PptFocusForeground& foreground,
		Inkeys::Window::WindowRole role)
	{
		return foreground.window != 0 && foreground.processId == GetCurrentProcessId()
			&& foreground.window == reinterpret_cast<std::uintptr_t>(
				Inkeys::Window::GetService().Handle(role));
	}
	void RebaseWhiteboardReturnFocus(const Inkeys::Business::PptFocusForeground& before,
		bool allowForegroundFallback)
	{
		const auto after = Inkeys::Business::CapturePptFocusRequest().foreground;
		std::scoped_lock lock(whiteboardReturnFocusMutex);
		whiteboardReturnFocus.RebaseAfterWindowTransition(before, after, allowForegroundFallback);
	}

	template<class Queue>
	bool CompleteWhiteboardReturnFocus(Queue&& queue)
	{
		if (WhiteboardTransactionActive()) return false;
		std::optional<Inkeys::Business::PptFocusRequest> request;
		{
			std::scoped_lock lock(whiteboardReturnFocusMutex);
			request = whiteboardReturnFocus.Take();
		}
		if (!request) return false;
		queue(*request);
		return true;
	}

	std::uint32_t ColorRefToRgba(COLORREF color) noexcept
	{
		return (static_cast<std::uint32_t>(GetRValue(color)) << 24) |
			(static_cast<std::uint32_t>(GetGValue(color)) << 16) |
			(static_cast<std::uint32_t>(GetBValue(color)) << 8) | 0xffu;
	}

	Tool CurrentDraw3Tool() noexcept
	{
		if (IsLaserToolActive(stateMode)) return Tool::Laser;
		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtEraser)
		{
			return Tool::ConfiguredEraser;
		}

		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtShape)
		{
			const auto spec = GetShapeToolSpec(stateMode);
			const auto style = GetShapeStyle(stateMode);
			// 旧四类继续走像素兼容路径，其余样式交给通用 Shape renderer。
			if (spec.preset == draw3::shapes::PresetKind::Line)
			{
				if (style.linePattern == draw3::shapes::LinePattern::Solid) return Tool::SolidLine;
				if (style.linePattern == draw3::shapes::LinePattern::Dashed) return Tool::DashedLine;
			}
			if (spec.preset == draw3::shapes::PresetKind::Rectangle &&
				style.linePattern == draw3::shapes::LinePattern::Solid && style.auxiliary == draw3::shapes::Auxiliary::None)
			{
				if (style.stroke && !style.fill) return Tool::OutlineRectangle;
				if (!style.stroke && style.fill) return Tool::FilledRectangle;
			}
			return Tool::Shape;
		}

		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtPen &&
			stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1)
			return Tool::Highlighter;
		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtPen &&
			stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHardPen)
			return Tool::HardPen;
		return Tool::Pen;
	}

	bool ResolvePenToolMode(PenToolSelectionEnum tool, PenModeSelectEnum& penMode) noexcept
	{
		switch (tool)
		{
		case PenToolSelectionEnum::SoftPen: penMode = PenModeSelectEnum::IdtPenSoftPen; return true;
		case PenToolSelectionEnum::HardPen: penMode = PenModeSelectEnum::IdtPenHardPen; return true;
		case PenToolSelectionEnum::Highlighter: penMode = PenModeSelectEnum::IdtPenHighlighter1; return true;
		case PenToolSelectionEnum::Laser: return true;
		default: return false;
		}
	}

	bool PenToolSelectionWouldChangeLocked(PenToolSelectionEnum tool,
		PenModeSelectEnum penMode) noexcept
	{
		const bool laser = tool == PenToolSelectionEnum::Laser;
		return stateMode.StateModeSelect != StateModeSelectEnum::IdtPen ||
			stateMode.laserActive != laser ||
			(!laser && stateMode.Pen.ModeSelect != penMode);
	}

	void ApplyPenModeTransitionLocked()
	{
		// 笔型与顶层模式共用一次修订，PPT 的旧条件回调不能覆盖较新的用户选择。
		stateMode.StateModeSelectTarget = StateModeSelectEnum::IdtPen;
		stateMode.StateModeSelect = StateModeSelectEnum::IdtPen;
		stateMode.StateModeSelectEcho = StateModeSelectEnum::IdtPen;
		stateMode.lastAnnotationMode = StateModeSelectEnum::IdtPen;
		BackgroundColorMode = computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1;
		stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
	}

	void PublishDraw3StateLocked() noexcept
	{
		// 调用方持模式锁；这里只发布 bridge，窗口 owner 提交必须留在锁外。
		ProductState state{};
		state.tool = CurrentDraw3Tool();
		state.paintDevice = stateMode.penWidthContext.paintDevice;
		state.penWidthContext = stateMode.penWidthContext;
		state.eraserInputs = ReadEraserPreferences();
		// 光标偏好和当前工具一起发布；设置线程不直接访问绘制对象或 HWND。
		const auto& cursor = Inkeys::config.Drawing.Cursor;
		namespace CursorModel = Inkeys::Drawing::Draw3;
		const int legacyMouseStyle = cursor.MouseStyle.load(), legacyPenStyle = cursor.PenStyle.load();
		state.cursorSettings.mouse = CursorModel::RestoreDeviceCursorStyle(
			CursorModel::CursorDevice::Mouse, cursor.Mouse.load(), legacyMouseStyle, legacyPenStyle);
		state.cursorSettings.touch = CursorModel::RestoreDeviceCursorStyle(
			CursorModel::CursorDevice::Touch, cursor.Touch.load(), legacyMouseStyle, legacyPenStyle);
		state.cursorSettings.screenPen = CursorModel::RestoreDeviceCursorStyle(
			CursorModel::CursorDevice::ScreenPen, cursor.ScreenPen.load(), legacyMouseStyle, legacyPenStyle);
		state.cursorSettings.tablet = CursorModel::RestoreDeviceCursorStyle(
			CursorModel::CursorDevice::Tablet, cursor.Tablet.load(), legacyMouseStyle, legacyPenStyle);
		state.cursorSettings.injectedMouseAsTablet = cursor.InjectedMouseAsTablet.load();
		// 性能选项随光标设置即时下发：绘制时鼠标移动不受画布帧率限制。
		state.cursorSettings.unthrottledMouseMoveWhileDrawing =
			Inkeys::config.Experimental.Inkeys3.Draw3.UnthrottledMouseMoveWhileDrawing.load();
		state.cursorSettings.dotHideOnContact = CursorModel::RestoreDotCursorHideMode(cursor.DotHideOnContact.load());
		state.cursorSettings.penOpacity = CursorModel::NormalizeCursorOpacityPercent(
			CursorModel::CursorStyle::Pen, cursor.PenOpacity.load());
		state.cursorSettings.highlightPenFillOpacity = CursorModel::NormalizeCursorOpacityPercent(
			CursorModel::CursorStyle::HighlightPen, cursor.HighlightPenFillOpacity.load());
		state.cursorSettings.dotOpacity = CursorModel::NormalizeCursorOpacityPercent(
			CursorModel::CursorStyle::Dot, cursor.DotOpacity.load());
		state.cursorSettings.highlightDotFillOpacity = CursorModel::NormalizeCursorOpacityPercent(
			CursorModel::CursorStyle::HighlightDot, cursor.HighlightDotFillOpacity.load());
		state.widthDip = GetPenWidthMetrics(stateMode).resolvedWidthDip;
		// 多屏 5：同时下发笔宽选择与族别，Draw3 在跨屏画布上按落笔屏的上下文重新解析预设宽度。
		state.penWidthSelection = GetPenWidthSelection(stateMode);
		state.penWidthFamily = GetPenWidthFamily(stateMode);
		state.penWidthSelectionKnown = true;
		state.colorRgba = ColorRefToRgba(GetPenColor(stateMode));
		state.shapeTool = GetShapeToolSpec(stateMode);
		state.shapeStyle = GetShapeStyle(stateMode);
		state.whiteboardStyle = whiteboardStyleToken;
		state.selectionMode =
			IsComputerInteractionMode(stateMode.StateModeSelect);
		// 桌面画布始终保存（C1.6b 去掉了开关）；Bridge 字段保留给隐藏测试关闭持久化。
		state.autoSaveEnabled = true;
		state.crashRecoverInk = Inkeys::config.Application.CrashRecoverInk;
		state.shapeCorrection = Inkeys::config.Drawing.ShapeCorrection;
		state.lineStraightening = Inkeys::config.Drawing.LineStraightening;
		state.dwellCorrection = Inkeys::config.Drawing.DwellCorrection;
		state.recognitionPriority = Inkeys::config.Drawing.RecognitionPriority;
		Inkeys::Drawing::Draw3::PublishProductState(state);
		Inkeys::Drawing::Draw3::ProductHost().SetUlwMultiStepCommitEnabled(
			Inkeys::config.Experimental.Inkeys3.Draw3.EnableUlwMultiStepCommit.load());
		// 与工具同锁发布；可视化位由修订推导，因此每次工具变化都会同步更新 Draw3。
		Inkeys::Drawing::Draw3::ProductHost().SetCanvasDebugOptions(
			IsCanvasDebugEnabled(), IsCanvasDebugVisualActive());
	}

	void PublishDraw3State() noexcept
	{
		std::scoped_lock modeLock(stateModeTransitionMutex);
		PublishDraw3StateLocked();
	}

	[[nodiscard]] bool Draw3WorkspaceReady(
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		Workspace workspace) noexcept
	{
		if (!runtime.firstFrameReady || runtime.workspace != workspace)
			return false;
		const bool auxiliaryAvailable =
			Inkeys::Drawing::Draw3::HostModeUsesAuxiliarySelection(runtime.presentationMode);
		const auto expectedTarget =
			Inkeys::Drawing::Draw3::Bridge::SelectionUsesAuxiliaryOutput(
				runtime.selectionMode, workspace, auxiliaryAvailable)
			? Inkeys::Drawing::Draw3::HostOutputTarget::SelectionUlw
			: Inkeys::Drawing::Draw3::HostOutputTarget::PrimaryDrawpad;
		if (workspace != Workspace::Whiteboard && runtime.selectionMode && auxiliaryAvailable &&
			!Inkeys::Drawing::Draw3::DrawpadHasVisibleContent(runtime.currentPageHasContent, runtime.laserVisible) &&
			!runtime.auxiliaryFullFrameClean)
			return false;
		return runtime.requestedOutputTarget == expectedTarget &&
			runtime.readyOutputTarget == expectedTarget &&
			runtime.readyOutputRevision == runtime.requestedOutputRevision &&
			runtime.presentedContentRevision == runtime.contentRevision;
	}

	[[nodiscard]] bool Draw3RecoveryNeedsUiRelease(
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		const Inkeys::Drawing::Draw3::Bridge::ProductState& desired) noexcept
	{
		using namespace Inkeys::Drawing::Draw3;
		const auto status = runtime.recovery.status;
		return RecoveryMatchesDesired(runtime.recovery, desired) &&
			(status == CanvasRecoveryStatus::ProtectedConflict ||
				status == CanvasRecoveryStatus::ManualRetryRequired || status == CanvasRecoveryStatus::Failed);
	}

	[[nodiscard]] bool Draw3FatalRecoveryMatches(
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		const Inkeys::Drawing::Draw3::Bridge::ProductState& desired) noexcept
	{
		using namespace Inkeys::Drawing::Draw3;
		return runtime.consumerFatal && runtime.recovery.status == CanvasRecoveryStatus::Failed &&
			runtime.recovery.reason == CanvasRecoveryReason::ConsumerFatal &&
			RecoveryMatchesDesired(runtime.recovery, desired);
	}

	bool WorkspaceTargetReady(const WorkspaceHandoff& request, const ProductState& desired,
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime, bool basicControl,
		bool safeRelease, const RECT& output) noexcept
	{
		using namespace Inkeys::Drawing::Draw3;
		if (safeRelease)
			return request.desired != Workspace::Whiteboard && runtime.hostGeneration != 0 && runtime.recovery.revision != 0 &&
				Draw3RecoveryNeedsUiRelease(runtime, desired);
		if (!runtime.running || runtime.consumerFatal || desired.workspace != request.desired ||
			(request.hostGeneration != 0 && runtime.hostGeneration != request.hostGeneration)) return false;
		if (request.minimized && request.desired == Workspace::Whiteboard)
			return request.committed == Workspace::Whiteboard;
		if (basicControl)
			return request.desired == Workspace::Presentation && !desired.presentationTarget;
		return runtime.recovery.status == CanvasRecoveryStatus::None &&
			(request.desired != Workspace::Whiteboard || !runtime.whiteboardLoadPending) &&
			runtime.committedWidth == output.right - output.left && runtime.committedHeight == output.bottom - output.top &&
			Draw3WorkspaceReady(runtime, request.desired) && runtime.selectionMode == desired.selectionMode &&
			runtime.appliedProductRevision == desired.revision && runtime.appliedTool == desired.tool &&
			DrawpadPresentationReady(desired, runtime) &&
			(request.desired != Workspace::Presentation || (desired.presentationTarget &&
				runtime.presentationUiReady == Bridge::ReadyIdentityFor(*desired.presentationTarget) &&
				runtime.presentationSuspended != Bridge::ReadyIdentityFor(*desired.presentationTarget)));
	}

	bool WorkspacePrimaryIdentityMatches(const WorkspaceHandoff& request, const ProductState& desired,
		const std::optional<Inkeys::Business::PptSessionToken>& preparedSession,
		const Inkeys::Business::PptSessionToken& current) noexcept
	{
		if (request.desired == Workspace::Whiteboard) return true;
		if (request.desired != (current.active ? Workspace::Presentation : Workspace::Desktop)) return false;
		if (request.desired != Workspace::Presentation) return true;
		if (!preparedSession || !Inkeys::Business::MatchesPptSession(*preparedSession, current)) return false;
		// 可信墨迹 target 仍须属于当前场次；BasicControl 没有 target，使用完整控制 token。
		return desired.workspace != Workspace::Presentation || !desired.presentationTarget ||
			(desired.presentationTarget->sessionRevision == current.localSession &&
				desired.presentationTarget->bindingRevision == current.bindingRevision);
	}

	bool ReleaseFatalDraw3Surfaces(
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		const Inkeys::Drawing::Draw3::Bridge::ProductState& desired,
		std::function<bool()> stillDesired)
	{
		if (!Draw3FatalRecoveryMatches(runtime, desired)) return false;
		const auto guard = [expected = runtime.recovery, revision = desired.revision,
			outer = std::move(stillDesired)]() noexcept
		{
			const auto current = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot();
			const auto latest = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
			return current.recovery == expected && latest.revision == revision &&
				Draw3FatalRecoveryMatches(current, latest) && (!outer || outer());
		};
		// fatal 后消费者可能已结束；仅允许隐藏/穿透清理，不能依赖 Running 重新为真。
		// 精确故障令牌在 Reset 后失效，旧清理不能触碰新一轮 Host。
		auto& service = Inkeys::Window::GetService();
		const bool hidden = service.SetDrawpadSurfaceVisibility(
			Inkeys::Window::DrawpadSurfaceVisibility::Hidden, guard);
		const bool auxiliary = !service.Handle(Inkeys::Window::WindowRole::DrawpadPresentation) ||
			service.SetClickThrough(Inkeys::Window::WindowRole::DrawpadPresentation, true, guard);
		const bool primary = service.SetClickThrough(Inkeys::Window::WindowRole::Drawpad, true, guard);
		return hidden && auxiliary && primary;
	}

	[[nodiscard]] const char* OutputTargetName(
		Inkeys::Drawing::Draw3::HostOutputTarget target) noexcept
	{
		return target == Inkeys::Drawing::Draw3::HostOutputTarget::SelectionUlw
			? "selection-ulw" : "primary-drawpad";
	}

	[[nodiscard]] const char* SurfaceVisibilityName(
		Inkeys::Window::DrawpadSurfaceVisibility visibility) noexcept
	{
		switch (visibility)
		{
		case Inkeys::Window::DrawpadSurfaceVisibility::Primary:
			return "primary";
		case Inkeys::Window::DrawpadSurfaceVisibility::Presentation:
			return "presentation";
		case Inkeys::Window::DrawpadSurfaceVisibility::Hidden:
		default:
			return "hidden";
		}
	}

	[[nodiscard]] const char* Draw3PresentationGateWaitReasonName(
		Draw3PresentationGateWaitReason reason) noexcept
	{
		switch (reason)
		{
		case Draw3PresentationGateWaitReason::BridgeModeMismatch:
			return "bridge-mode-mismatch";
		case Draw3PresentationGateWaitReason::SelectionHandoff:
			return "selection-handoff";
		case Draw3PresentationGateWaitReason::FirstFrame:
			return "first-frame";
		case Draw3PresentationGateWaitReason::SelectionOutput:
			return "selection-output";
		case Draw3PresentationGateWaitReason::None:
		default:
			return "none";
		}
	}

	void LogDraw3PresentationGateWait(
		Draw3PresentationGateWaitReason reason,
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		std::uint64_t bridgeRevision, std::uint64_t modeRevision) noexcept
	{
		if (draw3PresentationGateWaitReason == reason) return;
		draw3PresentationGateWaitReason = reason;
		Inkeys::Log::Info(Inkeys::Log::Module::Draw3,
			"[Draw3Gate] state=wait reason={} bridgeRevision={} modeRevision={} "
			"workspace={} selection={} pageContent={} firstFrame={} output={}@{} ready={}@{} "
			"content={}/{} auxiliaryClean={} commandPending={} uiReady={} inputReady={}",
			Draw3PresentationGateWaitReasonName(reason), bridgeRevision, modeRevision,
			static_cast<unsigned>(runtime.workspace), runtime.selectionMode,
			runtime.currentPageHasContent, runtime.firstFrameReady,
			OutputTargetName(runtime.requestedOutputTarget), runtime.requestedOutputRevision,
			OutputTargetName(runtime.readyOutputTarget), runtime.readyOutputRevision,
			runtime.presentedContentRevision, runtime.contentRevision,
			runtime.auxiliaryFullFrameClean, runtime.commandScenePending,
			runtime.presentationUiReady.has_value(), runtime.presentationInputReady);
	}

	void LogDraw3PresentationGateReady(
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		std::uint64_t bridgeRevision, std::uint64_t modeRevision) noexcept
	{
		if (draw3PresentationGateWaitReason ==
			Draw3PresentationGateWaitReason::None) return;
		const auto previous = draw3PresentationGateWaitReason;
		draw3PresentationGateWaitReason =
			Draw3PresentationGateWaitReason::None;
		Inkeys::Log::Info(Inkeys::Log::Module::Draw3,
			"[Draw3Gate] state=ready wake=state-reconcile previousReason={} "
			"bridgeRevision={} modeRevision={} firstFrame={} output={}@{} ready={}@{} "
			"content={}/{}",
			Draw3PresentationGateWaitReasonName(previous), bridgeRevision, modeRevision,
			runtime.firstFrameReady, OutputTargetName(runtime.requestedOutputTarget),
			runtime.requestedOutputRevision, OutputTargetName(runtime.readyOutputTarget),
			runtime.readyOutputRevision, runtime.presentedContentRevision,
			runtime.contentRevision);
	}

	void LogDraw3PresentationFailure(
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		Inkeys::Window::DrawpadSurfaceVisibility visibility) noexcept
	{
		if (!Inkeys::Log::Enabled(Inkeys::Log::Level::Warn)) return;
		auto& service = Inkeys::Window::GetService();
		const HWND primary = service.Handle(Inkeys::Window::WindowRole::Drawpad);
		const HWND presentation = service.Handle(
			Inkeys::Window::WindowRole::DrawpadPresentation);
		RECT primaryBounds{};
		RECT presentationBounds{};
		if (primary) (void)GetWindowRect(primary, &primaryBounds);
		if (presentation) (void)GetWindowRect(presentation, &presentationBounds);
		const HWND primaryOwner = primary ? GetWindow(primary, GW_OWNER) : nullptr;
		const HWND presentationOwner = presentation
			? GetWindow(presentation, GW_OWNER) : nullptr;
		const LONG_PTR primaryExStyle = primary
			? GetWindowLongPtrW(primary, GWL_EXSTYLE) : 0;
		const LONG_PTR presentationExStyle = presentation
			? GetWindowLongPtrW(presentation, GWL_EXSTYLE) : 0;
		Inkeys::Log::Warn(Inkeys::Log::Module::Draw3,
			"presentation surface 切换失败, "
			"surface={}, requested={}@{}, ready={}@{}, content={}/{}, "
			"firstFrame={}, clean={}, primary={{hwnd=0x{:X},owner=0x{:X},visible={},topmost={},rect=({},{},{},{})}}, "
			"presentation={{hwnd=0x{:X},owner=0x{:X},visible={},topmost={},rect=({},{},{},{})}}",
			SurfaceVisibilityName(visibility),
			OutputTargetName(runtime.requestedOutputTarget),
			runtime.requestedOutputRevision,
			OutputTargetName(runtime.readyOutputTarget),
			runtime.readyOutputRevision,
			runtime.presentedContentRevision, runtime.contentRevision,
			runtime.firstFrameReady, runtime.auxiliaryFullFrameClean,
			static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(primary)),
			static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(primaryOwner)),
			primary && IsWindowVisible(primary),
			(primaryExStyle & WS_EX_TOPMOST) != 0,
			primaryBounds.left, primaryBounds.top,
			primaryBounds.right, primaryBounds.bottom,
			static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(presentation)),
			static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(presentationOwner)),
			presentation && IsWindowVisible(presentation),
			(presentationExStyle & WS_EX_TOPMOST) != 0,
			presentationBounds.left, presentationBounds.top,
			presentationBounds.right, presentationBounds.bottom);
	}

	void TraceSelectionWindowState(
		const Inkeys::Drawing::Draw3::Bridge::ProductState& desired,
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime,
		const char* reason, bool hidden, bool force = false) noexcept
	{
		static const bool enabled = []() noexcept
		{
			wchar_t value[8]{};
			return GetEnvironmentVariableW(L"INKEYS_PPT_EXIT_TRACE", value, 8) > 0 &&
				value[0] == L'1';
		}();
		if (!enabled || !Inkeys::Log::Enabled(Inkeys::Log::Level::Info)) return;
		// 等待期最多每两秒采一组真实 HWND，避免 250ms 重试刷屏。
		static auto last = std::chrono::steady_clock::time_point{};
		const auto now = std::chrono::steady_clock::now();
		if (!force && last != std::chrono::steady_clock::time_point{} &&
			now - last < std::chrono::seconds(2)) return;
		last = now;
		auto& service = Inkeys::Window::GetService();
		GUITHREADINFO threadInfo{ sizeof(GUITHREADINFO) };
		const DWORD ownerThread = service.OwnerThreadId(
			Inkeys::Window::WindowRole::Drawpad);
		const bool captureKnown = ownerThread &&
			GetGUIThreadInfo(ownerThread, &threadInfo) != FALSE;
		Inkeys::Log::Info(Inkeys::Log::Module::Ppt,
			"[PptExitSurface] reason={} hidden={} desired={} selection={} bridgeRev={} "
			"runtime={} selection={} runtimeRev={} first={} presentOk={} inputReady={} "
			"session={} target={} output={}@{}/{}@{} content={}/{} "
			"clean={} captureKnown={} capture=0x{:X}",
			reason, hidden, static_cast<int>(desired.workspace), desired.selectionMode,
			desired.revision, static_cast<int>(runtime.workspace), runtime.selectionMode,
			runtime.runtimeRevision, runtime.firstFrameReady,
			runtime.lastPresentSucceeded, runtime.presentationInputReady,
			desired.presentationTarget ? desired.presentationTarget->sessionRevision : 0,
			desired.presentationTarget ? desired.presentationTarget->targetRevision : 0,
			OutputTargetName(runtime.requestedOutputTarget),
			runtime.requestedOutputRevision,
			OutputTargetName(runtime.readyOutputTarget),
			runtime.readyOutputRevision, runtime.presentedContentRevision,
			runtime.contentRevision, runtime.auxiliaryFullFrameClean, captureKnown,
			static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(
				captureKnown ? threadInfo.hwndCapture : nullptr)));
		Inkeys::Log::Info(Inkeys::Log::Module::Ppt,
			"[PptExitSurface] ready={}@{} uiReady={}@{} suspended={}@{} commandPending={}",
			runtime.presentationReady ? runtime.presentationReady->sessionRevision : 0,
			runtime.presentationReady ? runtime.presentationReady->targetRevision : 0,
			runtime.presentationUiReady ? runtime.presentationUiReady->sessionRevision : 0,
			runtime.presentationUiReady ? runtime.presentationUiReady->targetRevision : 0,
			runtime.presentationSuspended ? runtime.presentationSuspended->sessionRevision : 0,
			runtime.presentationSuspended ? runtime.presentationSuspended->targetRevision : 0,
			runtime.commandScenePending);
		constexpr Inkeys::Window::WindowRole roles[] = {
			Inkeys::Window::WindowRole::Drawpad,
			Inkeys::Window::WindowRole::DrawpadPresentation,
			Inkeys::Window::WindowRole::Bar,
			Inkeys::Window::WindowRole::MagnifierHost,
		};
		for (const auto role : roles)
		{
			const HWND hwnd = service.Handle(role);
			const HWND owner = hwnd ? GetWindow(hwnd, GW_OWNER) : nullptr;
			const LONG_PTR exStyle = hwnd ? GetWindowLongPtrW(hwnd, GWL_EXSTYLE) : 0;
			Inkeys::Log::Info(Inkeys::Log::Module::Ppt,
				"[PptExitSurface] role={} hwnd=0x{:X} owner=0x{:X} valid={} "
				"visible={} enabled={} exStyle=0x{:X}",
				static_cast<int>(role),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(hwnd)),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(owner)),
				hwnd && IsWindow(hwnd), hwnd && IsWindowVisible(hwnd),
				hwnd && IsWindowEnabled(hwnd),
				static_cast<unsigned long long>(exStyle));
		}
	}

	std::function<bool()> WhiteboardTransitionGuard(WhiteboardPhase phase, std::uint64_t epoch)
	{
		return [phase, epoch]() noexcept
		{
			return whiteboardPhase.load(std::memory_order_acquire) == phase &&
				whiteboardInputEpoch.load(std::memory_order_acquire) == epoch &&
				whiteboardDesired.load(std::memory_order_acquire) == ((epoch & 1U) != 0);
		};
	}

	std::function<bool()> WhiteboardActivationGuard(std::uint64_t epoch)
	{
		return [epoch]() noexcept
		{
			const auto phase = whiteboardPhase.load(std::memory_order_acquire);
			// 激活异步执行时，真实就绪可能已从 Entering 提交到 Active；退出或新意图仍必须失效。
			return (phase == WhiteboardPhase::Entering || phase == WhiteboardPhase::Active) &&
				WorkspaceRequestCurrent(epoch) &&
				whiteboardDesired.load(std::memory_order_acquire) && (epoch & 1U) != 0;
		};
	}

	// 样式去重属于窗口 owner；调用方只提交带当前事务身份的意图，不共享 HWND/布尔缓存。
	bool SyncDrawpadClickThrough(bool primaryClickThrough, std::function<bool()> stillDesired)
	{
		const auto board = Inkeys::Drawing::Draw3::ProductSceneFacts().Read(
			Inkeys::Drawing::Draw3::Bridge::SceneEnvironment::Whiteboard);
		// 独立白板只有主输出，桌面侧保留自己上次的穿透状态。
		if (board.active) return true;
		auto& service = Inkeys::Window::GetService();
		const bool auxiliary = !service.Handle(Inkeys::Window::WindowRole::DrawpadPresentation) ||
			service.SetClickThrough(Inkeys::Window::WindowRole::DrawpadPresentation, true);
		const bool primary = service.SetClickThrough(Inkeys::Window::WindowRole::Drawpad,
			primaryClickThrough, [guard = std::move(stillDesired)]() noexcept
			{ return Inkeys::Drawing::Draw3::ProductRunning() && (!guard || guard()); });
		return auxiliary && primary;
	}

	// 调用方持有 draw3PresentationMutex。窗口命令返回后才向绘制 owner 发请求，跨帧等待靠 runtime wake。
	Draw3PresentationReconcileResult ApplyReadyDrawpadSurface(
		Inkeys::Window::DrawpadSurfaceVisibility visibility, const ProductState& desired,
		const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& runtime, std::uint64_t modeRevision,
		const WorkspaceHandoff& scene, std::function<bool()> guard)
	{
		using namespace Inkeys::Drawing::Draw3;
		using namespace Inkeys::Window;
		using Result = Draw3PresentationReconcileResult;
		static std::optional<ShownFrameKey> settled, attempting;
		static std::shared_ptr<ShownFrameRequest> receipt;
		static unsigned attempts = 0, retireFailures = 0;
		auto& service = GetService();
		const bool inkPair = UsesDrawpadInkHandoff(runtime);
		auto key = DrawpadShownFrameKey(runtime, modeRevision, scene.revision, 0, 0);
		// 新工作区已经过自己的窗口事务；同一工作区内的换页沿用原先的显隐路径。
		const bool knownWorkspace = settled && settled->hostGeneration == key.hostGeneration &&
			settled->workspaceRevision == scene.revision;
		const bool sameScene = scene.committed == key.workspace && (!knownWorkspace ||
			(settled->workspace == key.workspace && settled->page == key.page && settled->pageIndex == key.pageIndex));
		if (inkPair && sameScene)
		{
			const auto primary = service.SurfaceSnapshot(WindowRole::Drawpad);
			const auto auxiliary = service.SurfaceSnapshot(WindowRole::DrawpadPresentation);
			if (!primary || !auxiliary || !primary->known || !auxiliary->known) return Result::Retry;
			const bool toPrimary = visibility == DrawpadSurfaceVisibility::Primary;
			if (toPrimary ? auxiliary->visible : primary->visible)
			{
				if (key.productRevision != desired.revision || !runtime.lastPresentSucceeded) return Result::Waiting;
				key.primaryGeneration = primary->generation;
				key.auxiliaryGeneration = auxiliary->generation;
				if (attempting != key)
				{
					if (receipt) receipt->status.store(ShownFrameStatus::Failed);
					receipt.reset();
					attempting = key;
					attempts = retireFailures = 0;
				}
				const auto action = PlanInkHandoff(key, toPrimary ? primary->visible : auxiliary->visible,
					receipt.get(), attempts, receipt && std::chrono::steady_clock::now() >= receipt->deadline);
				if (action == InkHandoffAction::Wait) return Result::Waiting;
				// 上屏确认或退旧连续失败（持续遮挡、合成等待失败等）：不能停在“模式已切、窗口没切”，
				// 退回下方原先的直接成对切换，最坏情况与改动前一致。
				const bool exhausted = action == InkHandoffAction::Exhausted || retireFailures >= 3;
				const auto current = [guard, key]() noexcept
				{
					if (!guard() || !WorkspaceRequestCurrent(key.workspaceRevision)) return false;
					const auto state = ProductRuntimeSnapshot();
					const auto wanted = ProductHost().ProductBridge().Snapshot();
					return wanted.revision == key.productRevision && state.running && !state.consumerFatal &&
						state.lastPresentSucceeded && UsesDrawpadInkHandoff(state) && !Draw3RecoveryNeedsUiRelease(state, wanted) &&
						DrawpadPresentationReady(wanted, state) && key == DrawpadShownFrameKey(state,
							key.modeRevision, key.workspaceRevision, key.primaryGeneration, key.auxiliaryGeneration);
				};
				if (!exhausted)
				{
					const auto step = action == InkHandoffAction::RetireSource
						? DrawpadHandoffStep::RetireSource : DrawpadHandoffStep::ShowTarget;
					if (step == DrawpadHandoffStep::ShowTarget)
					{
						++attempts;
						if (receipt) receipt->status.store(ShownFrameStatus::Failed);
						receipt.reset();
					}
					if (!service.SetDrawpadSurfaceVisibility(visibility, current,
						DrawpadSurfaceHandoff{ step, primary->generation, auxiliary->generation }))
					{
						if (step == DrawpadHandoffStep::RetireSource) ++retireFailures;
						return Result::Retry;
					}
					if (step == DrawpadHandoffStep::ShowTarget)
					{
						if (!current()) return Result::Retry;
						receipt = std::make_shared<ShownFrameRequest>(key);
						ProductHost().RequestShownFrame(receipt);
						return Result::Waiting;
					}
					settled = key;
					attempting.reset();
					receipt.reset();
					return Result::Applied;
				}
				// 耗尽：保留 attempting 与计数，直接切换失败后重入仍走直接切换，不重新开始两段交接。
				// 命令排队期间场景、内容或窗口代际变了就不执行（与分步命令同一复核），下次按新键重新开始。
				if (receipt) receipt->status.store(ShownFrameStatus::Failed);
				receipt.reset();
				if (!service.SetDrawpadSurfaceVisibility(visibility, current)) return Result::Retry;
				settled = key;
				return Result::Applied;
			}
		}
		if (receipt) receipt->status.store(ShownFrameStatus::Failed);
		receipt.reset();
		attempting.reset();
		if (!service.SetDrawpadSurfaceVisibility(visibility, std::move(guard))) return Result::Retry;
		settled = key;
		return Result::Applied;
	}

	[[nodiscard]] Draw3PresentationReconcileResult
		ReconcileDraw3PresentationState()
	{
		const auto scene = ReadWorkspaceHandoff();
		if (scene.pending || scene.committed == Workspace::Whiteboard)
			return Draw3PresentationReconcileResult::Waiting;
		const auto failure = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot();
		const auto failureDesired = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
		if (Draw3FatalRecoveryMatches(failure, failureDesired) && !WhiteboardTransactionActive())
		{
			std::scoped_lock lock(draw3PresentationMutex);
			const bool released = ReleaseFatalDraw3Surfaces(failure, failureDesired,
				[]() noexcept { return !WhiteboardTransactionActive(); });
			draw3PresentationRetryPending.store(!released, std::memory_order_release);
			return released ? Draw3PresentationReconcileResult::Applied : Draw3PresentationReconcileResult::Retry;
		}
		// 绘图宿主已停时，旧 ready/revision 不得让异步窗口命令重新显示拦截面。
		if (!Inkeys::Drawing::Draw3::ProductRunning())
		{
			draw3PresentationRetryPending.store(false, std::memory_order_release);
			return Draw3PresentationReconcileResult::Waiting;
		}
		std::uint64_t modeRevision = 0;
		bool modeSelection = false;
		{
			std::scoped_lock modeLock(stateModeTransitionMutex);
			modeRevision = stateModeTransitionRevision.load(std::memory_order_relaxed);
			modeSelection = IsComputerInteractionMode(stateMode.StateModeSelect);
		}
		std::scoped_lock lock(draw3PresentationMutex);
		const auto desired =
			Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
		const auto runtime = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot();
		// 曾观测到放映后，桌面就绪交接必须恢复根层级；不绑定旧退出工具版本。
		if (desired.workspace == Workspace::Presentation ||
			runtime.workspace == Workspace::Presentation)
			draw3PresentationExitRefreshPending = true;
		// 新工具已选中但 bridge 尚未发布时，不提交旧画布可见性。
		if (modeRevision != stateModeTransitionRevision.load(std::memory_order_acquire) ||
			modeSelection != desired.selectionMode)
		{
			LogDraw3PresentationGateWait(
				Draw3PresentationGateWaitReason::BridgeModeMismatch, runtime,
				desired.revision, modeRevision);
			draw3PresentationRetryPending.store(true, std::memory_order_release);
			return Draw3PresentationReconcileResult::Retry;
		}
		if (!WhiteboardTransactionActive() && Draw3RecoveryNeedsUiRelease(runtime, desired))
		{
			// 受保护的失败不是 ready。隐藏旧场景的拦截面，保留工具栏/分页的恢复入口。
			const auto guard = [revision = desired.revision, modeRevision, expected = runtime.recovery]() noexcept
			{
				return Inkeys::Drawing::Draw3::ProductRunning() && !WhiteboardTransactionActive()
					&& Inkeys::Drawing::Draw3::ProductRuntimeSnapshot().recovery == expected
					&& stateModeTransitionRevision.load(std::memory_order_acquire) == modeRevision
					&& Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().revision == revision;
			};
			auto& service = Inkeys::Window::GetService();
			const bool hidden = service.SetDrawpadSurfaceVisibility(
				Inkeys::Window::DrawpadSurfaceVisibility::Hidden, guard);
			const bool clickThrough = SyncDrawpadClickThrough(true, guard);
			const bool released = hidden && clickThrough;
			draw3PresentationRetryPending.store(!released, std::memory_order_release);
			return released ? Draw3PresentationReconcileResult::Applied : Draw3PresentationReconcileResult::Retry;
		}
		// 回到绘制态时先撤销 ULW 单窗口选择态的底行策略，再关闭穿透（进入选择态的挖底行在显隐提交后发布）。
		if (!desired.selectionMode && !WhiteboardTransactionActive())
			Inkeys::Window::GetService().SetDrawpadSelectionNonFullscreen(false);
		// 白板进出期间由相位机暂时改穿透；稳定态必须跟当前选择模式，不能停在离场时的那一次。
		if (!WhiteboardTransactionActive() && !SyncDrawpadClickThrough(desired.selectionMode,
			[revision = desired.revision, modeRevision]() noexcept
			{
				return !WhiteboardTransactionActive() &&
					stateModeTransitionRevision.load(std::memory_order_acquire) == modeRevision &&
					Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().revision == revision;
			}))
		{
			// 样式失败也保留 250ms 重试；没有新 runtime revision 时仍能恢复窗口命中。
			draw3PresentationRetryPending.store(true, std::memory_order_release);
			return Draw3PresentationReconcileResult::Retry;
		}
		const auto exitSelectionRevision = draw3ExitSelectionModeRevision.load(
			std::memory_order_acquire);
		const bool selectionMode = runtime.selectionMode;
		const bool whiteboard = runtime.workspace ==
			Inkeys::Drawing::Draw3::Bridge::Workspace::Whiteboard;
		const auto bridgeGuard = [](std::uint64_t revision, bool requireSelection,
			std::uint64_t expectedModeRevision)
		{
			return [revision, requireSelection, expectedModeRevision]() noexcept
			{
				const auto current = Inkeys::Drawing::Draw3::ProductHost()
					.ProductBridge().Snapshot();
				return Inkeys::Drawing::Draw3::ProductRunning() &&
					current.revision == revision &&
					(!requireSelection || (current.selectionMode &&
						current.workspace != Workspace::Whiteboard)) &&
					(current.workspace == Workspace::Whiteboard ||
						(!whiteboardDesired.load(std::memory_order_acquire) &&
						whiteboardPhase.load(std::memory_order_acquire) ==
							WhiteboardPhase::Inactive)) &&
					stateModeTransitionRevision.load(std::memory_order_acquire) ==
						expectedModeRevision;
			};
		};
		auto& service = Inkeys::Window::GetService();
		using Inkeys::Window::WindowRole;

		Inkeys::UI::Bar::RefreshDesktopSceneFacts();
		const bool targetReady = Inkeys::Drawing::Draw3::DrawpadPresentationReady(
			desired, runtime);
		if (!targetReady)
		{
			const bool exitWaiting = ExitSelectionHandoffPending() &&
				desired.selectionMode && desired.workspace == Workspace::Desktop;
			LogDraw3PresentationGateWait(
				exitWaiting ? Draw3PresentationGateWaitReason::SelectionHandoff :
				!runtime.firstFrameReady ? Draw3PresentationGateWaitReason::FirstFrame :
				Draw3PresentationGateWaitReason::SelectionOutput,
				runtime, desired.revision, modeRevision);
			// 保留已呈现的表面，直到目标工作区/模式的完整帧就绪再成对切换。
			// 旧 DComp 主窗在此期间不保证系统穿透，不能把输入门关闭当成穿透。
			draw3PresentationRetryPending.store(true, std::memory_order_release);
			draw3PresentationFailureActive = false;
			if (exitWaiting)
			{
				draw3SelectionWaitActive = true;
				TraceSelectionWindowState(desired, runtime, "selection-output-not-ready", false);
			}
			return Draw3PresentationReconcileResult::Waiting;
		}

		Inkeys::Window::DrawpadSurfaceVisibility visibility;
		if (whiteboard)
		{
			visibility = Inkeys::Window::DrawpadSurfaceVisibility::Primary;
		}
		else switch (Inkeys::Drawing::Draw3::ResolveDrawpadPresentationSurface(
			selectionMode, runtime.currentPageHasContent, runtime.laserVisible,
			runtime.auxiliaryFullFrameClean,
			Inkeys::Drawing::Draw3::HostModeUsesAuxiliarySelection(runtime.presentationMode)))
		{
		case Inkeys::Drawing::Draw3::DrawpadPresentationSurface::Primary:
			visibility = Inkeys::Window::DrawpadSurfaceVisibility::Primary; break;
		case Inkeys::Drawing::Draw3::DrawpadPresentationSurface::Presentation:
			visibility = Inkeys::Window::DrawpadSurfaceVisibility::Presentation; break;
		case Inkeys::Drawing::Draw3::DrawpadPresentationSurface::Hidden:
		default:
			visibility = Inkeys::Window::DrawpadSurfaceVisibility::Hidden; break;
		}

		// 等待窗口提交期间若期望场景已变，旧 ready 不得重新显示主拦截窗。
		const auto latest =
			Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
		if (latest.revision != desired.revision)
		{
			draw3PresentationRetryPending.store(true, std::memory_order_release);
			return Draw3PresentationReconcileResult::Retry;
		}
		const auto applied = ApplyReadyDrawpadSurface(visibility, desired, runtime, modeRevision,
			scene, bridgeGuard(desired.revision, false, modeRevision));
		if (applied != Draw3PresentationReconcileResult::Applied)
		{
			draw3PresentationRetryPending.store(true, std::memory_order_release);
			if (applied == Draw3PresentationReconcileResult::Waiting) return applied;
			const auto current = Inkeys::Drawing::Draw3::ProductHost()
				.ProductBridge().Snapshot();
			if (current.revision != desired.revision ||
				modeRevision != stateModeTransitionRevision.load(std::memory_order_acquire))
			{
				return Draw3PresentationReconcileResult::Retry;
			}
			if (!draw3PresentationFailureActive)
				LogDraw3PresentationFailure(runtime, visibility);
			draw3PresentationFailureActive = true;
			return Draw3PresentationReconcileResult::Retry;
		}

		const auto after =
			Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
		if (after.revision != desired.revision ||
			modeRevision != stateModeTransitionRevision.load(std::memory_order_acquire))
		{
			// 提交期间目标改变时保留现有画面，下次仅提交最新目标的就绪帧。
			draw3PresentationRetryPending.store(true, std::memory_order_release);
			return Draw3PresentationReconcileResult::Retry;
		}
		if (draw3PresentationExitRefreshPending && desired.workspace == Workspace::Desktop)
		{
			// 用户退出后选择新工具也立即恢复根层级；失败按最新目标继续重试。
			if (!service.RequestTopmostRefresh(Inkeys::Window::RootRaiseTrigger::PptExit))
			{
				draw3PresentationRetryPending.store(true, std::memory_order_release);
				return Draw3PresentationReconcileResult::Retry;
			}
			draw3PresentationExitRefreshPending = false;
		}
		// ULW 单窗口选择态：Drawpad 保留底行与 NonRude，兼容自动隐藏任务栏升起；绘制态恢复全屏策略。
		service.SetDrawpadSelectionNonFullscreen(!whiteboard && selectionMode &&
			!Inkeys::Drawing::Draw3::HostModeUsesAuxiliarySelection(runtime.presentationMode));
		// 仅原生 owner 成对显隐成功且场景仍匹配后，通知绘制 owner 回收隐藏辅助窗的读回像素。
		if (visibility != Inkeys::Window::DrawpadSurfaceVisibility::Presentation &&
			runtime.auxiliaryReadbackPayloadBytes != 0)
			Inkeys::Drawing::Draw3::ProductHost().AcknowledgeAuxiliarySurfaceHidden(runtime);
		LogDraw3PresentationGateReady(runtime, desired.revision, modeRevision);
		draw3PresentationRetryPending.store(false, std::memory_order_release);
		if (ExitSelectionHandoffPending() && desired.selectionMode &&
			desired.workspace == Workspace::Desktop)
		{
			auto handoffRevision = exitSelectionRevision;
			(void)draw3ExitSelectionModeRevision.compare_exchange_strong(
				handoffRevision, 0, std::memory_order_release,
				std::memory_order_relaxed);
		}
		if (draw3SelectionWaitActive)
		{
			TraceSelectionWindowState(desired, runtime, "ready-applied",
				visibility == Inkeys::Window::DrawpadSurfaceVisibility::Hidden, true);
			draw3SelectionWaitActive = false;
		}
		if (draw3PresentationFailureActive)
			Inkeys::Log::Info(Inkeys::Log::Module::Draw3,
				"presentation surface 切换已恢复, surface={}",
				SurfaceVisibilityName(visibility));
		draw3PresentationFailureActive = false;
		const HWND drawpad = service.Handle(WindowRole::Drawpad);
		const HWND presentation = service.Handle(WindowRole::DrawpadPresentation);
		IdtWindowsIsVisible.drawpadWindow = drawpad && presentation &&
			service.Ready(WindowRole::Drawpad) &&
			service.Ready(WindowRole::DrawpadPresentation) &&
			runtime.firstFrameReady;
		return Draw3PresentationReconcileResult::Applied;
	}
}

bool AutomaticPenResponseAvailable() noexcept
{
	static const bool available=GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetPointerType")!=nullptr;
	return available;
}
void InitializeEraserInputPreferences()
{
	using namespace Inkeys::Drawing::Draw3::SpeedEraser;
	std::scoped_lock lock(eraserPreferencesMutex);
	auto& saved=Inkeys::config.Drawing.Eraser;
	const std::array fields{&saved.MouseLeft,&saved.MouseRight,&saved.Touch,&saved.PenTip,&saved.PenTail};
	for(size_t i=0;i<fields.size();++i)
		*fields[i]=static_cast<int>(RestoreEraserKind(fields[i]->load(),
			-1,static_cast<InputEntry>(i)));
	saved.BaseDiameterDip=static_cast<int>(RestoreBaseSize(saved.BaseDiameterDip.load()));
	saved.Sensitivity=static_cast<int>(RestoreSensitivity(saved.Sensitivity.load()));
	if(saved.PenTipResponse.load()==-1)saved.PenTipResponse=AutomaticPenResponseAvailable()?0:2;
	if(saved.PenTailResponse.load()==-1)saved.PenTailResponse=AutomaticPenResponseAvailable()?0:2;
}
int EraserWidthPreference(int entry)
{
	const auto prefs=ReadEraserPreferences();
	return entry>=0 && entry<5?static_cast<int>(prefs.entries[entry].kind):1;
}
int EraserPenResponsePreference(int entry)
{
	const auto prefs=ReadEraserPreferences();
	return static_cast<int>(prefs.entries[entry==4?4:3].penResponse);
}
void SetEraserInputPreference(int entry,int kind,int penResponse)
{
	if(entry<0 || entry>=5)return;
	{
		std::scoped_lock lock(eraserPreferencesMutex);
		auto& saved=Inkeys::config.Drawing.Eraser;
		const std::array fields{&saved.MouseLeft,&saved.MouseRight,&saved.Touch,&saved.PenTip,&saved.PenTail};
		*fields[entry]=kind==0?0:1;
		if(penResponse>=0 && (entry==3 || entry==4))
			(entry==3?saved.PenTipResponse:saved.PenTailResponse)=static_cast<int>(
				Inkeys::Drawing::Draw3::SpeedEraser::RestorePenResponse(penResponse,AutomaticPenResponseAvailable()));
	}
	SyncDraw3State(); // 写盘仍由设置页的既有合并队列负责。
	DesktopBarInstance().UpdateRendering(false);
}

Inkeys::Drawing::Draw3::SpeedEraser::InputSettings EraserPreferencesSnapshot()
{
	return ReadEraserPreferences();
}
void SetGlobalEraserPreference(int baseDiameterDip, int sensitivity, int automatic)
{
	using namespace Inkeys::Drawing::Draw3::SpeedEraser;
	bool changed = false;
	{
		std::scoped_lock lock(eraserPreferencesMutex);
		auto& saved = Inkeys::config.Drawing.Eraser;
		if (baseDiameterDip != -1)
		{
			const int value = static_cast<int>(RestoreBaseSize(baseDiameterDip));
			changed |= saved.BaseDiameterDip.load() != value;
			saved.BaseDiameterDip = value;
		}
		if (sensitivity != -1)
		{
			const int value = static_cast<int>(RestoreSensitivity(sensitivity));
			changed |= saved.Sensitivity.load() != value;
			saved.Sensitivity = value;
		}
		if (automatic != -1)
		{
			// 总开关只门控解析，不销毁五入口各自保存的 Fixed/Speed 偏好。
			const bool value = automatic != 0;
			changed |= saved.Automatic.load() != value;
			saved.Automatic = value;
		}
		if (changed) Inkeys::UI::Setting::RequestConfigWrite();
	}
	if (!changed) return;
	SyncDraw3State();
	DesktopBarInstance().UpdateRendering(false);
}

void SetEraserCursorPreference(int shape, int pattern, int theme)
{
	bool changed = false;
	{
		std::scoped_lock lock(eraserPreferencesMutex);
		auto& saved = Inkeys::config.Drawing.Eraser;
		const std::array fields{ &saved.Shape, &saved.CursorPattern, &saved.CursorTheme };
		const std::array values{ shape, pattern, theme };
		for (size_t index = 0; index < fields.size(); ++index)
		{
			if (values[index] == -1) continue;
			const int value = values[index] >= 0 && values[index] <= (index == 2 ? 1 : 2) ? values[index] : 0;
			changed |= fields[index]->load() != value;
			*fields[index] = value;
		}
		// 与普通橡皮偏好同一冻结保存队列，页面不再重复排队。
		if (changed) Inkeys::UI::Setting::RequestConfigWrite();
	}
	if (!changed) return;
	SyncDraw3State();
	DesktopBarInstance().UpdateRendering(false);
}

Inkeys::Drawing::Draw3::PalmEraser::Settings PalmEraserPreferencesSnapshot()
{
	std::scoped_lock lock(palmEraserPreferencesMutex);
	return ReadPalmEraserPreferencesLocked();
}
bool SetPalmEraserPreference(const Inkeys::Drawing::Draw3::PalmEraser::Settings& options)
{
	const auto normalized = Inkeys::Drawing::Draw3::PalmEraser::NormalizeSettings(options);
	{
		std::scoped_lock lock(palmEraserPreferencesMutex);
		if (ReadPalmEraserPreferencesLocked() == normalized) return false;
		auto& saved = Inkeys::config.Drawing.PalmEraser;
		saved.Enabled = normalized.enabled;
		saved.ThresholdPercent = normalized.thresholdPercent;
		saved.RecognitionWindowMs = normalized.recognitionWindowMs;
		saved.ParallelWriting = normalized.parallelWriting;
		saved.Shape = normalized.shape;
		saved.SizeMode = normalized.sizeMode;
		saved.SizeMethodCircle = normalized.sizeMethods[0];
		saved.SizeMethodRectangle = normalized.sizeMethods[1];
		saved.SizeMethodSquare = normalized.sizeMethods[2];
		saved.SizeMultiplierPercent = normalized.sizeMultiplierPercent;
		const std::array fields{ &saved.Tools.Pen, &saved.Tools.HardPen, &saved.Tools.Highlighter,
			&saved.Tools.Laser, &saved.Tools.Eraser, &saved.Tools.Shape, &saved.Tools.Brush };
		for (size_t index = 0; index < fields.size(); ++index) *fields[index] = normalized.tools[index];
		// 与既有橡皮相同，在短锁内捕获并排队保存；不执行磁盘或窗口调用。
		Inkeys::UI::Setting::RequestConfigWrite();
		// 偏好更新与 Host 发布同锁排序，避免旧快照覆盖较新的设置。
		Inkeys::Drawing::Draw3::ProductHost().SetPalmEraserOptions(normalized);
	}
	return true;
}

namespace { void ResolveWidthSlotsLocked(); }

void SyncDraw3State()
{
	if (Inkeys::UI::Setting::DeferDraw3SyncIfRendering()) return;
	{
		// 读取到发布期间保持偏好锁，与设置线程的更新使用同一顺序。
		std::scoped_lock lock(palmEraserPreferencesMutex);
		Inkeys::Drawing::Draw3::ProductHost().SetPalmEraserOptions(ReadPalmEraserPreferencesLocked());
	}
    // 设备更新必须在同锁内只改设备字段，避免用旧显示快照覆盖新的目标 DPI。
    {
        std::scoped_lock lock(stateModeTransitionMutex);
        const int paintDevice = Inkeys::config.Drawing.PaintDevice.load();
        if (stateMode.penWidthContext.paintDevice != paintDevice)
        {
            stateMode.penWidthContext.paintDevice = paintDevice;
            ResolveWidthSlotsLocked();
            stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
        }
    }
	// 输入只提交最新业务/owner 期望；原生调用由既有协调线程消费，不能阻塞共享 UI worker。
	{
		std::scoped_lock modeLock(stateModeTransitionMutex);
		(void)PublishSettingOwnerDesiredState(!IsComputerInteractionMode(stateMode.StateModeSelect));
		PublishDraw3StateLocked();
	}
	draw3PresentationRetryPending.store(true, std::memory_order_release);
	Inkeys::Drawing::Draw3::NotifyProductWorkspaceProgress();
}

namespace
{
	void AcceptWhiteboardStyle(const Inkeys::Drawing::Draw3::HostRuntimeSnapshot& snapshot)
	{
		if (!snapshot.running || snapshot.workspace != Workspace::Whiteboard || snapshot.whiteboardLoadPending || !snapshot.whiteboardStyle.hostGeneration) return;
		{
			std::scoped_lock lock(stateModeTransitionMutex);
			if (stateModeWorkspace != Workspace::Whiteboard || whiteboardStyleToken == snapshot.whiteboardStyle) return;
			if (snapshot.whiteboardStyle.hostGeneration < whiteboardStyleToken.hostGeneration ||
				(snapshot.whiteboardStyle.hostGeneration == whiteboardStyleToken.hostGeneration && snapshot.whiteboardStyle.serial < whiteboardStyleToken.serial)) return;
			whiteboardStyleToken = snapshot.whiteboardStyle;
			whiteboardStyleBackground = snapshot.whiteboardTheme.backgroundRgb;
			ProjectSharedStyles(stateMode, stateModeWorkspace);
			BackgroundColorMode = IsComputerInteractionMode(stateMode.StateModeSelect) ||
				stateMode.StateModeSelect == StateModeSelectEnum::IdtEraser ? 0 :
				(computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1);
			stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
			PublishDraw3StateLocked();
		}
		// 主栏可能已静置；样式回执也要刷新色块和预览，窗口/UI请求留在模式锁外。
		Inkeys::UI::Bar::RefreshToolState();
	}
}

void ReconcileDraw3Presentation()
{
	(void)ReconcileDraw3PresentationState();
}

StateModeClass GetStateModeSnapshot()
{
	std::scoped_lock lock(stateModeTransitionMutex);
	auto result = stateMode; ProjectSharedStyles(result, stateModeWorkspace); return result;
}

bool TryGetDesktopStateModeSnapshot(StateModeClass& snapshot)
{
	std::scoped_lock lock(stateModeTransitionMutex);
	// 工作区身份与值同锁读取；不得把白板/PPT 工具写入无工作区字段的全局 memory。
	if (stateModeWorkspace != Workspace::Desktop) return false;
	snapshot = stateMode; ProjectSharedStyles(snapshot, stateModeWorkspace);
	return true;
}

StateModeVersionedSnapshot GetStateModeVersionedSnapshot()
{
	std::scoped_lock lock(stateModeTransitionMutex);
	auto result = stateMode; ProjectSharedStyles(result, stateModeWorkspace); return { result, stateModeTransitionRevision.load(std::memory_order_relaxed) };
}

bool IsLaserPenSelected() noexcept
{
	return GetStateModeSnapshot().laserActive;
}

bool IsLaserToolActive(const StateModeClass& snapshot) noexcept
{
	return Inkeys::Business::IsLaserToolActive(
		snapshot.StateModeSelect == StateModeSelectEnum::IdtPen,
		snapshot.laserActive);
}

bool IsLaserToolActive() noexcept
{
	return IsLaserToolActive(GetStateModeSnapshot());
}

WorkspaceSceneSnapshot GetWorkspaceSceneSnapshot() noexcept
{
	const auto scene = ReadWorkspaceHandoff();
	const auto project = [](Workspace workspace) noexcept
	{
		return workspace == Workspace::Whiteboard ? WorkspaceScene::Whiteboard :
			workspace == Workspace::Presentation ? WorkspaceScene::Presentation : WorkspaceScene::Desktop;
	};
	return { project(scene.desired), project(scene.committed),
		scene.revision, scene.pending, scene.minimized, scene.committedMinimized };
}

void RequestCanvasHostFollow() noexcept
{
	// 多屏 5：显示变化与 PPT 轮询同时让副屏画布窗口对跟随（只入队，不在回调里操作 HWND）。
	UpdateSecondaryCanvasPairs();
	// 显示快照回调只投递请求：按已提交工作区计算宿主屏，与画布当前几何不同时异步移屏，执行前再核对目标未变。
	// 工作区切换进行中不跟随：切换每轮按最新快照重算策略里的宿主屏，由准备阶段移屏。
	try
	{
		const auto resolve = []
		{
			const auto scene = ReadWorkspaceHandoff();
			if (scene.pending) return Inkeys::Window::WorkspaceCanvasBounds{};
			std::optional<Inkeys::Business::PptSessionToken> session;
			if (scene.committed == Workspace::Presentation) session = Inkeys::Business::CapturePptInputSession();
			return ResolveCanvasHostBounds(scene.committed, session);
		};
		const auto target = resolve();
		if (target.Empty()) return;
		auto& service = Inkeys::Window::GetService();
		// 定格画面来自移屏前的取景范围：几何将变化时先退出定格，避免旧画面显示在新位置。
		const auto deactivateFreezeIfMoving = [&]
		{
			if (Inkeys::UI::Freeze::IsActive())
				(void)Inkeys::UI::Freeze::DeactivateIfRevision(Inkeys::UI::Freeze::Snapshot().revision);
		};
		const HWND drawpad = service.Handle(Inkeys::Window::WindowRole::Drawpad);
		const HWND presentation = service.Handle(Inkeys::Window::WindowRole::DrawpadPresentation);
		const RECT bounds = target.Rect();
		RECT current{}, auxiliary{};
		if (!drawpad || !GetWindowRect(drawpad, &current)) return;
		const bool auxiliaryMatches = !presentation || (GetWindowRect(presentation, &auxiliary) && EqualRect(&auxiliary, &bounds));
		if (EqualRect(&current, &bounds) && auxiliaryMatches) return;
		deactivateFreezeIfMoving();
		(void)service.RequestSetBounds(Inkeys::Window::WindowRole::Drawpad, bounds,
			[resolve, target] { return resolve() == target; });
	}
	catch (...) {}
}

CommittedWorkspaceStateSnapshot GetCommittedWorkspaceStateSnapshot()
{
	const auto scene = GetWorkspaceSceneSnapshot();
	const auto committed = scene.committed == WorkspaceScene::Whiteboard ? Workspace::Whiteboard :
		scene.committed == WorkspaceScene::Presentation ? Workspace::Presentation : Workspace::Desktop;
	// 不跨两个锁：工具锁下读取指定已提交工作区的现有记忆，同一渲染帧沿用这份场景身份。
	std::scoped_lock lock(stateModeTransitionMutex);
	if (stateModeWorkspace == committed) { auto result = stateMode; ProjectSharedStyles(result, committed); return { scene, result }; }
	const auto& saved = workspaceStateModes[static_cast<std::size_t>(committed)];
	auto result = saved ? *saved : stateMode; ProjectSharedStyles(result, committed); return { scene, result };
}

StateModeClass GetCommittedStateModeSnapshot()
{
	return GetCommittedWorkspaceStateSnapshot().state;
}

std::uint64_t WorkspaceTransitionFailureRevision() noexcept
{
	std::scoped_lock lock(workspaceHandoffMutex);
	if (rolledBackWorkspaceRequest) return rolledBackWorkspaceRequest->revision;
	return workspaceHandoff.pending && workspaceHandoff.failed ? workspaceHandoff.revision : 0;
}

bool RetryWorkspaceTransitionIfRevision(std::uint64_t revision) noexcept
{
	WorkspaceHandoff request;
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		if (rolledBackWorkspaceRequest && rolledBackWorkspaceRequest->revision == revision)
		{
			workspaceHandoff.Request(rolledBackWorkspaceRequest->desired, rolledBackWorkspaceRequest->minimized, true);
			rolledBackWorkspaceRequest.reset();
		}
		else if (!workspaceHandoff.Retry(revision)) return false;
		ProjectWorkspaceHandoffLocked();
		request = workspaceHandoff;
	}
	(void)CloseWorkspaceAdmission(request);
	Inkeys::UI::Bar::RefreshToolState();
	return true;
}

bool CancelFailedWhiteboardTransitionIfRevision(std::uint64_t revision) noexcept
{
	const auto captured = whiteboardNativeRequest.load(std::memory_order_acquire);
	const auto primary = CurrentPrimaryWorkspace();
	WorkspaceHandoff request;
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		if (rolledBackWorkspaceRequest && rolledBackWorkspaceRequest->revision == revision &&
			rolledBackWorkspaceRequest->desired == Workspace::Whiteboard)
		{
			rolledBackWorkspaceRequest.reset();
			return true;
		}
		if (!revision || workspaceHandoff.revision != revision || !workspaceHandoff.pending ||
			!workspaceHandoff.failed || workspaceHandoff.desired != Workspace::Whiteboard) return false;
		workspaceHandoff.Request(primary);
		ProjectWorkspaceHandoffLocked();
		request = workspaceHandoff;
	}
	RetireNativeWhiteboardRequest(captured);
	{ std::scoped_lock lock(whiteboardReturnFocusMutex); whiteboardReturnFocus.Begin(Inkeys::Business::CapturePptFocusRequest()); }
	whiteboardPreviousRequested.store(false, std::memory_order_release);
	whiteboardNextRequested.store(false, std::memory_order_release);
	(void)CloseWorkspaceAdmission(request);
	return true;
}

bool Inkeys::Drawing::Draw3::ConsumeHostedWindowRequestForTest(const std::function<bool()>& invoke,
	bool& minimize, bool& presentation)
{
	// 此夹具直接驱动窗口协调器，没有 StateMonitoring；只在已有真实白板帧后同步其源场景。
	if (ProductRuntimeSnapshot().workspace != Workspace::Whiteboard || whiteboardNativeRequest.load()) return false;
	const auto previous = ReadWorkspaceHandoff();
	Inkeys::Business::PptFocusHandoff focus;
	{ std::scoped_lock lock(whiteboardReturnFocusMutex); focus = whiteboardReturnFocus; }
	std::uint64_t sourceRevision;
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		workspaceHandoff.Request(Workspace::Whiteboard);
		sourceRevision = workspaceHandoff.revision;
		if (workspaceHandoff.pending) (void)workspaceHandoff.Commit(sourceRevision, true, true);
		ProjectWorkspaceHandoffLocked();
	}
	const bool dispatched = invoke();
	const auto packet = whiteboardNativeRequest.load(std::memory_order_acquire);
	const auto accepted = ConsumeNativeWhiteboardRequests();
	const bool consumed = dispatched && packet && (packet >> 2) == sourceRevision
		&& !whiteboardNativeRequest.load() && accepted.revision != sourceRevision
		&& accepted.pending && accepted.desired != Workspace::Whiteboard;
	minimize = accepted.minimized;
	presentation = accepted.desired == Workspace::Presentation;
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		workspaceHandoff = previous;
		ProjectWorkspaceHandoffLocked();
	}
	{ std::scoped_lock lock(whiteboardReturnFocusMutex); whiteboardReturnFocus = focus; }
	return consumed;
}

void NotifyWhiteboardWindowViewRequested(bool minimized) noexcept
{
	QueueNativeWhiteboardRequest(minimized ? NativeWhiteboardRequest::Minimize : NativeWhiteboardRequest::Restore);
}

void NotifyWhiteboardWindowCloseRequested() noexcept
{
	QueueNativeWhiteboardRequest(NativeWhiteboardRequest::Close);
}

bool RequestWhiteboardWindowView(bool minimized) noexcept
{
	const auto captured = whiteboardNativeRequest.load(std::memory_order_acquire);
	const auto before = ReadWorkspaceHandoff();
	if (before.desired != Workspace::Whiteboard && !before.minimized) return false;
	const bool cancelQueued = captured && (captured >> 2) == before.revision;
	if (minimized)
	{
		std::scoped_lock lock(whiteboardReturnFocusMutex);
		whiteboardReturnFocus.Begin(Inkeys::Business::CapturePptFocusRequest());
	}
	const auto request = RequestWorkspace(minimized ? CurrentPrimaryWorkspace() : Workspace::Whiteboard, minimized, cancelQueued);
	// 先发布新版本再清捕获的旧投递，旧 guard 中间也不能复活；新投递不被覆盖。
	RetireNativeWhiteboardRequest(captured);
	return CloseWorkspaceAdmission(request);
}

void RequestWhiteboardFromShortcut() noexcept
{
	if (offSignal || !IsWhiteboardFeatureEnabled()) return;
	const auto before = ReadWorkspaceHandoff();
	if (before.desired == Workspace::Whiteboard) return;
	RequestWhiteboardActive(true);
}

bool PptScenePreparationAllowed() noexcept
{
	return ReadWorkspaceHandoff().desired != Workspace::Whiteboard;
}

void PublishPptWorkspaceControlState(const Inkeys::Business::PptSessionToken& session,
	bool basicControl) noexcept
{
	if (!Inkeys::Business::MatchesPptSession(session, Inkeys::Business::CapturePptInputSession())) return;
	std::scoped_lock lock(workspaceHandoffMutex);
	basicControlSession = basicControl ? std::optional(session) : std::nullopt;
}

void RequestWhiteboardActive(bool active) noexcept
{
	const auto captured = whiteboardNativeRequest.load(std::memory_order_acquire);
	if (!IsWhiteboardFeatureEnabled()) active = false;
	const auto before = ReadWorkspaceHandoff();
	{
		std::scoped_lock lock(whiteboardReturnFocusMutex);
		if (active && before.desired != Workspace::Whiteboard) whiteboardReturnFocus.Reset();
		else if (!active && before.desired == Workspace::Whiteboard)
			whiteboardReturnFocus.Begin(Inkeys::Business::CapturePptFocusRequest());
	}
	const auto request = RequestWorkspace(active ? Workspace::Whiteboard : CurrentPrimaryWorkspace(),
		false,
		captured && (captured >> 2) == before.revision);
	RetireNativeWhiteboardRequest(captured);
	// 请求先真正关 Host Down，再允许监视线程发布任何目标和工具。
	(void)CloseWorkspaceAdmission(request);
	if (!active)
	{
		whiteboardPreviousRequested.store(false, std::memory_order_release);
		whiteboardNextRequested.store(false, std::memory_order_release);
	}
}

bool WhiteboardRequested() noexcept
{
	return IsWhiteboardFeatureEnabled() &&
		whiteboardDesired.load(std::memory_order_acquire);
}

bool WhiteboardActive() noexcept
{
	return IsWhiteboardFeatureEnabled() &&
		whiteboardPhase.load(std::memory_order_acquire) ==
		WhiteboardPhase::Active;
}

bool WhiteboardTransactionActive() noexcept
{
	return IsWhiteboardFeatureEnabled() &&
		(whiteboardDesired.load(std::memory_order_acquire) ||
		whiteboardPhase.load(std::memory_order_acquire) !=
		WhiteboardPhase::Inactive);
}

bool WhiteboardSwitching() noexcept
{
	if (!IsWhiteboardFeatureEnabled()) return false;
	const auto phase = whiteboardPhase.load(std::memory_order_acquire);
	const bool desired = whiteboardDesired.load(std::memory_order_acquire);
	return phase == WhiteboardPhase::Entering || phase == WhiteboardPhase::Exiting
		|| desired != (phase == WhiteboardPhase::Active);
}

std::uint64_t PptInputWorkspaceEpoch() noexcept
{
	const auto epoch=whiteboardInputEpoch.load(std::memory_order_acquire);
	return (epoch&1U)==0 && !ReadWorkspaceHandoff().pending && !WhiteboardTransactionActive() ? epoch : 0;
}

std::uint64_t PptSceneWorkspaceEpoch() noexcept
{
	const auto epoch = whiteboardInputEpoch.load(std::memory_order_acquire);
	const auto phase = whiteboardPhase.load(std::memory_order_acquire);
	return (epoch & 1U) == 0 && !whiteboardDesired.load(std::memory_order_acquire) &&
		!whiteboardEnteringInFlight.load(std::memory_order_acquire) &&
		(phase == WhiteboardPhase::Inactive || phase == WhiteboardPhase::Exiting) ? epoch : 0;
}

void RequestWhiteboardTheme(unsigned int rgb, int pattern, std::uint64_t generation, int currentPage) noexcept
{
	if (!WhiteboardActive() || pattern < 0 || pattern > 2) return;
	const auto snapshot = Inkeys::Drawing::Draw3::ProductRuntimeSnapshot();
	if (snapshot.whiteboardLoadPending || currentPage < 1
		|| snapshot.whiteboardGeneration != generation
		|| snapshot.currentPageIndex != static_cast<std::size_t>(currentPage - 1)) return;
	// 页面身份随主题请求一起投递，迟到的菜单动作不能改写下一页。
	(void)Inkeys::Drawing::Draw3::RequestWhiteboardTheme(
		{ rgb, static_cast<Inkeys::Drawing::Draw3::WhiteboardPattern>(pattern) },
		snapshot.whiteboardGeneration, snapshot.currentPageIndex);
}

void RequestWhiteboardPreviousPage() noexcept
{
	if (WhiteboardActive())
	{
		whiteboardPreviousRequested.store(true, std::memory_order_release);
		Inkeys::Drawing::Draw3::NotifyProductWorkspaceProgress();
	}
}

void RequestWhiteboardNextPage() noexcept
{
	if (WhiteboardActive())
	{
		whiteboardNextRequested.store(true, std::memory_order_release);
		Inkeys::Drawing::Draw3::NotifyProductWorkspaceProgress();
	}
}

namespace
{
    using namespace Inkeys::Business::PenWidth;
    void ResolveWidthSlotsLocked()
    {
        const auto resolve = [&](auto& slot, Family family)
        {
            slot.width = static_cast<float>(Resolve(slot.widthSelection, family,
                stateMode.penWidthContext).resolvedWidthDip);
        };
        resolve(stateMode.Pen.Brush1, Family::Brush);
        resolve(stateMode.Pen.Highlighter1, Family::Highlighter);
        resolve(stateMode.Pen.Laser, Family::Laser);
        resolve(stateMode.Shape.StraightLine1, Family::Brush);
        resolve(stateMode.Shape.Rectangle1, Family::Brush);
        stateMode.Pen.Brush1.widthPreset = static_cast<float>(PresetDip(Preset::Medium, Family::Brush, stateMode.penWidthContext));
        stateMode.Pen.Highlighter1.widthPreset = static_cast<float>(PresetDip(Preset::Medium, Family::Highlighter, stateMode.penWidthContext));
    }
	void ApplyExitSelectionLocked()
	{
		// 版本比较与模式赋值串行；窗口 owner 提交在锁外执行，避免互等。
		stateMode.StateModeSelectTarget = StateModeSelectEnum::IdtSelection;
		if (state == 1.1) state = 1;
		stateMode.StateModeSelect = StateModeSelectEnum::IdtSelection;
		stateMode.StateModeSelectEcho = StateModeSelectEnum::IdtSelection;
		BackgroundColorMode = 0;
		// 先登记真退出版本，避免并发协调线程把普通 Selection 当成退出交接。
		const auto nextRevision = stateModeTransitionRevision.load(
			std::memory_order_relaxed) + 1;
		draw3ExitSelectionModeRevision.store(nextRevision, std::memory_order_release);
		stateModeTransitionRevision.store(nextRevision, std::memory_order_release);
	}
	// 调用方持模式锁；这里只迁移工具记忆/所属工作区，不发布 Bridge 或执行窗口同步。
	bool RestoreWorkspaceStateModeLocked(Workspace workspace)
	{
		if (stateModeWorkspace == workspace) return false;
		workspaceStateModes[static_cast<std::size_t>(stateModeWorkspace)] = stateMode;
		auto& saved = workspaceStateModes[static_cast<std::size_t>(workspace)];
		if (!saved)
		{
			// 新工作区沿用宽色偏好；白板默认绘制，其他工作区默认选择/拖拽。
			saved = stateMode;
			const auto defaultMode = workspace == Workspace::Whiteboard
				? StateModeSelectEnum::IdtPen : StateModeSelectEnum::IdtSelection;
			saved->StateModeSelect = defaultMode;
			saved->StateModeSelectTarget = defaultMode;
			saved->StateModeSelectEcho = defaultMode;
			saved->lastAnnotationMode = StateModeSelectEnum::IdtPen;
			saved->laserActive = false;
			saved->Pen.ModeSelect = PenModeSelectEnum::IdtPenSoftPen;
			saved->Shape.ModeSelect = ShapeModeSelectEnum::IdtShapeStraightLine1;
			saved->Shape.pinnedPreset.reset();
		}
		const bool exitSelectionPending = ExitSelectionHandoffPending();
		const auto widthContext = stateMode.penWidthContext;
		stateMode = *saved;
		// 合成式设置生效后，旧工作区记忆中的独立穿透态也要回落选择。
		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtClickThrough &&
			GetSelectAndClickThroughMode() == 0)
		{
			stateMode.StateModeSelect = StateModeSelectEnum::IdtSelection;
			stateMode.StateModeSelectTarget = StateModeSelectEnum::IdtSelection;
			stateMode.StateModeSelectEcho = StateModeSelectEnum::IdtSelection;
		}
		// 显示器和设备属于当前环境，不能随旧工具快照退回旧 DPI。
		stateMode.penWidthContext = widthContext;
		ProjectSharedStyles(stateMode, workspace);
		ResolveWidthSlotsLocked();
		stateModeWorkspace = workspace;
		if (IsComputerInteractionMode(stateMode.StateModeSelect) && state == 1.1) state = 1;
		BackgroundColorMode = IsComputerInteractionMode(stateMode.StateModeSelect) ||
			stateMode.StateModeSelect == StateModeSelectEnum::IdtEraser ? 0 :
			(computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1);
		const auto revision = stateModeTransitionRevision.load(std::memory_order_relaxed) + 1;
		if (exitSelectionPending && workspace == Workspace::Desktop &&
			IsComputerInteractionMode(stateMode.StateModeSelect))
			draw3ExitSelectionModeRevision.store(revision, std::memory_order_release);
		stateModeTransitionRevision.store(revision, std::memory_order_release);
		return true;
	}

	bool CommitWorkspaceHandoffLocked(std::uint64_t revision, bool targetReady,
		bool nativeReady, bool restoreToolOwner)
	{
		// 调用方已持模式锁；安全退场必须在同一逻辑提交里迁移真实工具 owner。
		// Bridge 和当前完整故障身份继续保留给 Host 恢复，不能用 Sync 伪造目标已应用。
		std::scoped_lock lock(workspaceHandoffMutex);
		if (!WorkspaceRequestCurrent(revision) || !workspaceHandoff.pending || workspaceHandoff.failed ||
			workspaceHandoff.revision != revision || !targetReady || !nativeReady) return false;
		if (restoreToolOwner)
		{
			(void)RestoreWorkspaceStateModeLocked(workspaceHandoff.desired);
			(void)PublishSettingOwnerDesiredState(!IsComputerInteractionMode(stateMode.StateModeSelect));
		}
		if (!workspaceHandoff.Commit(revision, targetReady, nativeReady)) return false;
		ProjectWorkspaceHandoffLocked();
		return true;
	}

	bool SwitchWorkspaceStateMode(Workspace workspace, bool primaryOnly = false,
		const std::uint64_t* exitRevision = nullptr, bool* exitSelected = nullptr,
		const std::function<bool()>& stillDesired = {}, std::uint64_t expectedPptWorkspaceEpoch = 0)
	{
		{
			// 意图、工具和场景提交按此顺序串行；窗口同步仍在两锁之外。
			std::scoped_lock workspaceLock(whiteboardReturnFocusMutex);
			std::scoped_lock lock(stateModeTransitionMutex);
			if ((stillDesired && !stillDesired()) ||
				(expectedPptWorkspaceEpoch != 0 && PptInputWorkspaceEpoch() != expectedPptWorkspaceEpoch))
				return false;
			// PPT 后台场次变化不能改写正在进入、使用或退出的白板工具。
			if ((primaryOnly && WhiteboardTransactionActive()) ||
				(exitRevision && CurrentPrimaryWorkspace() != Workspace::Desktop))
				return false;
			// 退出版本校验、原工具记忆与 Desktop 选择收尾必须是同一事务。
			const bool selectOnExit = exitRevision &&
				stateModeTransitionRevision.load(std::memory_order_relaxed) == *exitRevision;
			const bool changed = stateModeWorkspace != workspace || selectOnExit;
			(void)RestoreWorkspaceStateModeLocked(workspace);
			if (selectOnExit)
			{
				ApplyExitSelectionLocked();
				if (exitSelected) *exitSelected = true;
			}
			// 门控、工具恢复与工作区发布同锁完成，PPT 旧快照不能夹在白板交接中间。
			if (changed) PublishDraw3StateLocked();
			// Presentation 必须随完整 target 发布，先恢复工具不能制造无身份场景。
			if (workspace != Workspace::Presentation)
				Inkeys::Drawing::Draw3::PublishProductWorkspace(workspace, stillDesired);
			if (!changed) return false;
		}
		SyncDraw3State();
		// 恢复工具后必须走主栏 update，重新计算高亮、图标和粗细文字。
		Inkeys::UI::Bar::RefreshToolState();
		return true;
	}

    bool SetPenWidthSelectionImpl(Selection selection, bool setMemory,
        const std::uint64_t* expectedRevision)
    {
        // 显式粗细写入前量化到 0.1 DIP，选择身份与解析结果保持同一网格。
        if (selection.source == Source::ExplicitDip) selection.explicitDip = QuantizeDip(selection.explicitDip);
        if (!IsValidSelection(selection)) return false;
        std::unique_lock lock(stateModeTransitionMutex);
        if (expectedRevision && stateModeTransitionRevision.load(std::memory_order_relaxed) != *expectedRevision)
            return false;
        if (IsLaserToolActive(stateMode)) stateMode.Pen.Laser.widthSelection = selection;
        else if (stateMode.StateModeSelect == StateModeSelectEnum::IdtPen)
        {
            if (stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1)
                stateMode.Pen.Highlighter1.widthSelection = selection;
            else if (stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenSoftPen ||
                stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHardPen)
                stateMode.Pen.Brush1.widthSelection = selection;
            else return false;
        }
        else if (stateMode.StateModeSelect == StateModeSelectEnum::IdtShape)
        {
            // 所有图形沿用全局画笔宽度；旧 Shape 槽仅作快照投影。
            stateMode.Pen.Brush1.widthSelection = selection;
        }
        else return false;
        CaptureSharedStylesLocked();
        ProjectSharedStyles(stateMode, stateModeWorkspace);
        ResolveWidthSlotsLocked();
        stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
        lock.unlock();
        // 磁盘和 bridge 副作用始终放在状态锁外。
        if (setMemory) SetMemory();
        PublishDraw3State();
        return true;
    }
}

void SyncPrimaryWorkspaceStateMode(std::uint64_t expectedWorkspaceEpoch)
{
	if (expectedWorkspaceEpoch == 0) expectedWorkspaceEpoch = PptSceneWorkspaceEpoch();
	if (expectedWorkspaceEpoch == 0 || PptSceneWorkspaceEpoch() != expectedWorkspaceEpoch) return;
	const auto before = ReadWorkspaceHandoff();
	if (before.desired == Workspace::Whiteboard || (before.pending && before.committed == Workspace::Whiteboard)) return;
	const auto request = RequestWorkspace(CurrentPrimaryWorkspace(), before.minimized);
	if (!CloseWorkspaceAdmission(request) || request.revision != expectedWorkspaceEpoch) return;
	(void)SwitchWorkspaceStateMode(request.desired, false, nullptr, nullptr,
		[expectedWorkspaceEpoch]() noexcept { return PptSceneWorkspaceEpoch() == expectedWorkspaceEpoch; });
}

std::optional<std::uint64_t> PublishPrimaryPresentationTarget(
	const Inkeys::Drawing::Draw3::Bridge::PresentationTarget* target, std::uint64_t expectedWorkspaceEpoch)
{
	if (expectedWorkspaceEpoch == 0) expectedWorkspaceEpoch = PptSceneWorkspaceEpoch();
	const auto stillDesired = [expectedWorkspaceEpoch]() noexcept
	{ return expectedWorkspaceEpoch != 0 && PptSceneWorkspaceEpoch() == expectedWorkspaceEpoch; };
	const auto handoff = ReadWorkspaceHandoff();
	if (handoff.pending && handoff.committed == Workspace::Whiteboard)
	{
		if (!stillDesired()) return std::nullopt;
		{
			std::scoped_lock lock(workspaceHandoffMutex);
			if (workspaceHandoff.revision != expectedWorkspaceEpoch) return std::nullopt;
			returningPptEpoch = expectedWorkspaceEpoch;
			if (!target) returningPptPage.reset();
			else if (!returningPptPage || *returningPptPage != *target)
				returningPptPage = std::make_shared<Inkeys::Drawing::Draw3::Bridge::PresentationTarget>(*target);
		}
		const auto applied = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().presentationTarget;
		if (!target || !applied) return std::nullopt;
		auto candidate = *target;
		candidate.targetRevision = applied->targetRevision;
		return candidate == *applied ? std::optional(applied->targetRevision) : std::nullopt;
	}
	if (handoff.pending && !CloseWorkspaceAdmission(handoff)) return std::nullopt;
	std::scoped_lock workspaceLock(whiteboardReturnFocusMutex);
	std::scoped_lock lock(stateModeTransitionMutex);
	// Exiting 可以恢复场景；完整往返后的旧 epoch 仍不得发布或清除目标。
	if (!stillDesired() || stateModeWorkspace != Workspace::Presentation)
		return std::nullopt;
	if (target) return Inkeys::Drawing::Draw3::PublishProductPresentationTarget(*target, stillDesired);
	Inkeys::Drawing::Draw3::ClearProductPresentationTarget(stillDesired);
	return std::nullopt;
}

bool CompletePresentationExitStateMode(std::uint64_t expectedRevision, std::uint64_t expectedPptWorkspaceEpoch)
{
	if (expectedPptWorkspaceEpoch != 0 && PptInputWorkspaceEpoch() != expectedPptWorkspaceEpoch) return false;
	if (WhiteboardTransactionActive() || CurrentPrimaryWorkspace() != Workspace::Desktop) return false;
	const auto request = RequestWorkspace(Workspace::Desktop, ReadWorkspaceHandoff().minimized);
	if (!CloseWorkspaceAdmission(request)) return false;
	bool selected = false;
	(void)SwitchWorkspaceStateMode(Workspace::Desktop, true, &expectedRevision, &selected,
		[revision = request.revision]() noexcept { return WorkspaceRequestCurrent(revision); });
	return selected;
}

bool SetPenWidth(double targetWidth, bool setMemory)
{
    return SetPenWidthSelectionImpl({ Inkeys::Business::PenWidth::Source::ExplicitDip,
        Inkeys::Business::PenWidth::Preset::Medium, targetWidth }, setMemory, nullptr);
}
bool SetPenWidthIfRevision(double targetWidth, std::uint64_t expectedRevision, bool setMemory)
{
    return SetPenWidthSelectionImpl({ Inkeys::Business::PenWidth::Source::ExplicitDip,
        Inkeys::Business::PenWidth::Preset::Medium, targetWidth }, setMemory, &expectedRevision);
}
bool SetPenWidthPresetIfRevision(int index, std::uint64_t expectedRevision, bool setMemory)
{
    if (index < 0 || index > 2) return false;
    return SetPenWidthSelectionImpl({ Inkeys::Business::PenWidth::Source::Preset,
        static_cast<Inkeys::Business::PenWidth::Preset>(index), 3.0 }, setMemory, &expectedRevision);
}
Inkeys::Business::PenWidth::Selection GetPenWidthSelection(const StateModeClass& snapshot) noexcept
{
    if (IsLaserToolActive(snapshot)) return snapshot.Pen.Laser.widthSelection;
    if (snapshot.StateModeSelect == StateModeSelectEnum::IdtShape)
        return snapshot.Pen.Brush1.widthSelection;
    return snapshot.StateModeSelect == StateModeSelectEnum::IdtPen &&
        snapshot.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1
        ? snapshot.Pen.Highlighter1.widthSelection : snapshot.Pen.Brush1.widthSelection;
}
Inkeys::Business::PenWidth::Family GetPenWidthFamily(const StateModeClass& snapshot) noexcept
{
    using namespace Inkeys::Business::PenWidth;
    if (IsLaserToolActive(snapshot)) return Family::Laser;
    return snapshot.StateModeSelect == StateModeSelectEnum::IdtPen &&
        snapshot.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1 ? Family::Highlighter : Family::Brush;
}
Inkeys::Business::PenWidth::Metrics GetPenWidthMetrics(const StateModeClass& snapshot) noexcept
{
    return Inkeys::Business::PenWidth::Resolve(GetPenWidthSelection(snapshot),
        GetPenWidthFamily(snapshot), snapshot.penWidthContext);
}
Inkeys::Business::PenWidth::Context GetPenWidthContext()
{
    return GetStateModeSnapshot().penWidthContext;
}
Inkeys::Business::PenWidth::Context ReadPenWidthContext()
{
	// 预览只借用显示与设备上下文，不读取工作区画笔偏好。
	std::scoped_lock lock(stateModeTransitionMutex);
	return stateMode.penWidthContext;
}
bool ApplyPenWidthContext(Inkeys::Business::PenWidth::Context context)
{
    {
        std::scoped_lock lock(stateModeTransitionMutex);
        if (Inkeys::Business::PenWidth::EquivalentContext(context, stateMode.penWidthContext)) return false;
        stateMode.penWidthContext = context;
        ResolveWidthSlotsLocked();
        // 显示/设备变化也使旧滑条手势失效，但不写盘或重置显式 DIP。
        stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
    }
    PublishDraw3State();
    return true;
}
void RestorePenWidthSelections(Inkeys::Business::PenWidth::Selection brush,
    Inkeys::Business::PenWidth::Selection highlighter, Inkeys::Business::PenWidth::Selection laser,
    const COLORREF* brushColor, const COLORREF* highlighterColor)
{
    {
        std::scoped_lock lock(stateModeTransitionMutex);
        using namespace Inkeys::Business::PenWidth;
        if (!IsValidSelection(brush)) brush = {};
        if (!IsValidSelection(highlighter)) highlighter = {};
        if (!IsValidSelection(laser)) laser = {};
        // 恢复的显式值同样落到 0.1 DIP 网格，读数、预设高亮与再次保存保持一致。
        for (auto* selection : { &brush, &highlighter, &laser })
            if (selection->source == Source::ExplicitDip) selection->explicitDip = QuantizeDip(selection->explicitDip);
        stateMode.Pen.Brush1.widthSelection = brush;
        stateMode.Pen.Highlighter1.widthSelection = highlighter;
        stateMode.Pen.Laser.widthSelection = laser;
        if (brushColor) stateMode.Pen.Brush1.color = *brushColor;
        if (highlighterColor) stateMode.Pen.Highlighter1.color = *highlighterColor;
        CaptureSharedStylesLocked();
        ProjectSharedStyles(stateMode, stateModeWorkspace);
        ResolveWidthSlotsLocked();
        stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
    }
    PublishDraw3State();
}

static bool SetPenColorImpl(COLORREF targetColor, bool setMemory, const std::uint64_t* expectedRevision)
{
	std::unique_lock lock(stateModeTransitionMutex);
	if (expectedRevision && stateModeTransitionRevision.load(std::memory_order_relaxed) != *expectedRevision) return false;
	if (stateMode.StateModeSelect == StateModeSelectEnum::IdtPen)
	{
		const auto colorSlot = Inkeys::Business::ResolvePenColorStateSlot(
			IsLaserToolActive(stateMode),
			stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1);
		if (colorSlot == Inkeys::Business::PenColorStateSlot::Laser)
			stateMode.Pen.Laser.color = targetColor;
		else if (colorSlot == Inkeys::Business::PenColorStateSlot::Brush)
			stateMode.Pen.Brush1.color = targetColor;
		else if (colorSlot == Inkeys::Business::PenColorStateSlot::Highlighter)
			stateMode.Pen.Highlighter1.color = targetColor;
		else
			return false;
	}
	else if (stateMode.StateModeSelect == StateModeSelectEnum::IdtShape)
	{
		stateMode.Pen.Brush1.color = targetColor;
	}
	else
		return false;

	CaptureSharedStylesLocked();
	ProjectSharedStyles(stateMode, stateModeWorkspace);
	BackgroundColorMode = computeContrast(targetColor, RGB(255, 255, 255)) >= 3 ? 0 : 1;
	lock.unlock();
	if (setMemory) SetMemory();
	PublishDraw3State();
	return true;
}

bool SetPenColor(COLORREF targetColor, bool setMemory)
{
	return SetPenColorImpl(targetColor, setMemory, nullptr);
}
bool SetPenColorIfRevision(COLORREF targetColor, std::uint64_t revision, bool setMemory)
{
	return SetPenColorImpl(targetColor, setMemory, &revision);
}

float GetPenWidth()
{
	return GetPenWidth(GetStateModeSnapshot());
}

float GetPenWidth(const StateModeClass& snapshot) noexcept
{
	if (IsLaserToolActive(snapshot)) return snapshot.Pen.Laser.width;
	if (snapshot.StateModeSelect == StateModeSelectEnum::IdtPen)
	{
		return snapshot.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1
			? snapshot.Pen.Highlighter1.width
			: snapshot.Pen.Brush1.width;
	}
	if (snapshot.StateModeSelect == StateModeSelectEnum::IdtShape)
	{
		return snapshot.Pen.Brush1.width;
	}
	return snapshot.Pen.Brush1.width;
}

COLORREF GetPenColor()
{
	return GetPenColor(GetStateModeSnapshot());
}

COLORREF GetPenColor(const StateModeClass& snapshot) noexcept
{
	if (snapshot.StateModeSelect == StateModeSelectEnum::IdtPen)
	{
		const auto colorSlot = Inkeys::Business::ResolvePenColorStateSlot(
			IsLaserToolActive(snapshot),
			snapshot.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1);
		if (colorSlot == Inkeys::Business::PenColorStateSlot::Laser)
			return snapshot.Pen.Laser.color;
		return colorSlot == Inkeys::Business::PenColorStateSlot::Highlighter
			? snapshot.Pen.Highlighter1.color : snapshot.Pen.Brush1.color;
	}
	if (snapshot.StateModeSelect == StateModeSelectEnum::IdtShape)
	{
		return snapshot.Pen.Brush1.color;
	}
	return snapshot.Pen.Brush1.color;
}

float GetEffectivePenOpacity()
{
	return GetEffectivePenOpacity(GetStateModeSnapshot());
}

float GetEffectivePenOpacity(const StateModeClass& snapshot) noexcept
{
	// Laser 不复用已记忆的 Pen.ModeSelect；当前只有荧光笔使用固定半透明合成。
	return !IsLaserToolActive(snapshot) &&
		snapshot.StateModeSelect == StateModeSelectEnum::IdtPen &&
		snapshot.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1
		? Inkeys::Drawing::Draw3::Bridge::kHighlighterCompositeOpacity : 1.0f;
}

namespace
{
	// 持 stateModeTransitionMutex。插件策略开关“进入批注”（annotation.enter，用户 2026-12-13 裁定）：
	// 禁用期间顶层工具只能保持不变或退到选择、穿透，不能变成另一个批注工具。所以只拒绝
	// “目标是批注类工具、且与当前工具不同”的切换；工作区恢复（白板进出、放映场次变化）不经过这里，按“保持不变”放行。
	// 标志是策略中心的原子量，锁内读取不会再取别的锁。
	bool AnnotationEntryDeniedLocked(StateModeSelectEnum target) noexcept
	{
		if (IsComputerInteractionMode(target)) return false;
		if (!Inkeys::Plugin::GlobalPolicyCenter().AnnotationEntryDenied()) return false;
		// 不作用于白板（已裁定）：白板默认就是批注，它的“选择”是平移画布。
		if (stateModeWorkspace == Workspace::Whiteboard) return false;
		// 画布调试借用的批注工具身份也算当前工具，与 Draw3 实际接收接触的工具一致。
		return stateMode.StateModeSelect != target;
	}

	void ApplySelectionTransitionLocked()
	{
		stateMode.StateModeSelectTarget = StateModeSelectEnum::IdtSelection;
		if (state == 1.1) state = 1;
		stateMode.StateModeSelect = StateModeSelectEnum::IdtSelection;
		stateMode.StateModeSelectEcho = StateModeSelectEnum::IdtSelection;
		BackgroundColorMode = 0;
		stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
	}

	template<class ReadContent>
	bool SetSelectAndClickThroughModeImpl(int mode, ReadContent readContent)
	{
		mode = mode == 1 ? 1 : 0;
		{
			std::scoped_lock lock(stateModeTransitionMutex);
			if (GetSelectAndClickThroughMode() == mode) return false;
			Inkeys::config.UI.Bar.SelectAndClickThroughMode = mode;
			// 内容由 Host 独立发布；等模式锁之后再采样，避免使用排队前的旧值。
			// 设置变更只改工具身份，不发布 Clear，因此已有墨迹和历史不会丢失。
			if (mode == 1 && !WhiteboardActive() && !WhiteboardRequested() &&
				stateMode.StateModeSelect == StateModeSelectEnum::IdtSelection && readContent())
				stateMode.StateModeSelect = StateModeSelectEnum::IdtClickThrough;
			else if (mode == 0 && stateMode.StateModeSelect == StateModeSelectEnum::IdtClickThrough)
				stateMode.StateModeSelect = StateModeSelectEnum::IdtSelection;
			stateMode.StateModeSelectTarget = stateMode.StateModeSelect;
			stateMode.StateModeSelectEcho = stateMode.StateModeSelect;
			stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
		}
		if (GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtClickThrough)
			(void)Inkeys::UI::Freeze::DeactivateIfRevision(Inkeys::UI::Freeze::Snapshot().revision);
		SyncDraw3State();
		Inkeys::UI::Bar::RefreshToolState();
		return true;
	}

	template<class PublishClear>
	bool ChangeStateModeToSelectionFromButtonImpl(bool hasContent, PublishClear publishClear)
	{
		const auto expected = GetStateModeVersionedSnapshot();
		if (GetSelectAndClickThroughMode() == 1 && !WhiteboardActive() && hasContent)
		{
			// 必须先进入 Draw3 FIFO；拒绝时保留原工具，不能假装已经清空。
			if (publishClear() != Inkeys::Drawing::Draw3::Bridge::CommandResult::Accepted)
				return false;
		}
		{
			std::scoped_lock lock(stateModeTransitionMutex);
			// Clear 发布期间若用户已选新工具，旧请求不得再覆盖新意图。
			if (stateModeTransitionRevision.load(std::memory_order_relaxed) != expected.revision)
				return false;
			ApplySelectionTransitionLocked();
		}
		SyncDraw3State();
		return true;
	}
}

int GetSelectAndClickThroughMode() noexcept
{
	return Inkeys::config.UI.Bar.SelectAndClickThroughMode.load() == 1 ? 1 : 0;
}

bool SetSelectAndClickThroughMode(int mode)
{
	return SetSelectAndClickThroughModeImpl(mode, []
	{
		return Inkeys::Drawing::Draw3::ProductRuntimeSnapshot().currentPageHasContent;
	});
}

bool ChangeStateModeToSelectionFromButton()
{
	return ChangeStateModeToSelectionFromButtonImpl(
		Inkeys::Drawing::Draw3::ProductRuntimeSnapshot().currentPageHasContent, []
		{
			return Inkeys::Drawing::Draw3::PublishProductCommand(
				Inkeys::Drawing::Draw3::Bridge::CommandType::Clear);
		});
}

static bool ChangeStateModeToClickThroughImpl(bool toggle)
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (GetSelectAndClickThroughMode() != 1 || WhiteboardActive() || WhiteboardRequested() ||
			WhiteboardTransactionActive()) return false;
		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtClickThrough)
		{
			if (!toggle) return false;
			// 从穿透恢复批注工具属于“进入批注”：被插件禁用时保持穿透。
			if (AnnotationEntryDeniedLocked(stateMode.lastAnnotationMode)) return false;
			// 再点按钮才恢复记忆工具；锁内决定方向，避免旧快照覆盖较新的用户选择。
			stateMode.StateModeSelect = stateMode.lastAnnotationMode;
			BackgroundColorMode = stateMode.StateModeSelect == StateModeSelectEnum::IdtEraser ? 0 :
				(computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1);
		}
		else
		{
			stateMode.StateModeSelect = StateModeSelectEnum::IdtClickThrough;
			BackgroundColorMode = 0;
		}
		stateMode.StateModeSelectTarget = stateMode.StateModeSelect;
		stateMode.StateModeSelectEcho = stateMode.StateModeSelect;
		stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
	}
	// 退出也保持定格关闭，不恢复进入穿透前的定格状态。
	(void)Inkeys::UI::Freeze::DeactivateIfRevision(Inkeys::UI::Freeze::Snapshot().revision);
	SyncDraw3State();
	return true;
}

bool ChangeStateModeToClickThrough()
{
	return ChangeStateModeToClickThroughImpl(false);
}

bool ToggleClickThroughFromButton()
{
	return ChangeStateModeToClickThroughImpl(true);
}

bool ToggleFreezeFromButton()
{
	// 放大 API 不可用（如 WinPE 缺少 Magnification.dll）时按钮保持禁用，也不退出穿透等任何模式。
	if (!Inkeys::UI::Freeze::IsAvailable() || !Inkeys::UI::Freeze::IsSupported()) return false;
	bool restored = false;
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (stateMode.StateModeSelect == StateModeSelectEnum::IdtClickThrough)
		{
			// 穿透下按定格要先恢复批注工具；“进入批注”被插件禁用时整次不做（穿透下本来就没有定格）。
			if (AnnotationEntryDeniedLocked(stateMode.lastAnnotationMode)) return false;
			stateMode.StateModeSelect = stateMode.lastAnnotationMode;
			stateMode.StateModeSelectTarget = stateMode.StateModeSelect;
			stateMode.StateModeSelectEcho = stateMode.StateModeSelect;
			BackgroundColorMode = stateMode.StateModeSelect == StateModeSelectEnum::IdtEraser ? 0 :
				(computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1);
			stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
			restored = true;
		}
	}
	if (restored) SyncDraw3State();
	const bool wasActive = Inkeys::UI::Freeze::IsActive();
	Inkeys::UI::Freeze::Toggle();
	const bool isActive = Inkeys::UI::Freeze::IsActive();
	if (!wasActive && isActive)
		(void)Inkeys::Window::GetService().RequestTopmostRefreshAsync(Inkeys::Window::RootRaiseTrigger::FreezeEnable);
	// 按下后工作区可能使冻结不可用，仅为真正生效的按钮动作确认反馈。
	return wasActive != isActive;
}

bool IsCanvasDebugEnabled() noexcept
{
	return canvasDebugEnabled.load(std::memory_order_acquire);
}

bool IsCanvasDebugVisualActive() noexcept
{
	const auto entered = canvasDebugVisualRevision.load(std::memory_order_acquire);
	return entered != 0 && IsCanvasDebugEnabled() &&
		entered == stateModeTransitionRevision.load(std::memory_order_acquire);
}

void PublishCanvasDebugOptions() noexcept
{
	Inkeys::Drawing::Draw3::ProductHost().SetCanvasDebugOptions(
		IsCanvasDebugEnabled(), IsCanvasDebugVisualActive());
}

// 持有 stateModeTransitionMutex。可视化是独立于所有工具的互斥模式：
// 底层仍借用一个标注工具身份让 Draw3 收到接触，但主栏对外只高亮可视化按钮。
static bool EnterCanvasDebugVisualLocked()
{
	if (IsComputerInteractionMode(stateMode.StateModeSelect))
	{
		// 选择/穿透下 Draw3 不接收接触；先恢复最近的标注工具身份（不改笔型、宽度和颜色记忆）。
		auto mode = stateMode.lastAnnotationMode;
		if (mode != StateModeSelectEnum::IdtPen && mode != StateModeSelectEnum::IdtShape &&
			mode != StateModeSelectEnum::IdtEraser) mode = StateModeSelectEnum::IdtPen;
		// 借用批注工具身份等于进入批注：被插件禁用时不进入可视化，状态保持不变。
		if (AnnotationEntryDeniedLocked(mode)) return false;
		stateMode.StateModeSelect = mode;
		stateMode.StateModeSelectTarget = mode;
		stateMode.StateModeSelectEcho = mode;
		BackgroundColorMode = mode == StateModeSelectEnum::IdtEraser ? 0 :
			(computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1);
	}
	const auto revision = stateModeTransitionRevision.fetch_add(
		1, std::memory_order_release) + 1;
	canvasDebugVisualRevision.store(revision, std::memory_order_release);
	return true;
}

void SetCanvasDebugEnabled(bool enabled)
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		const bool wasEnabled = IsCanvasDebugEnabled();
		canvasDebugEnabled.store(enabled, std::memory_order_release);
		// 关闭等于退出一切画布调试；打开则自动进入可视化，要测试绘制等需自行切换工具。
		canvasDebugVisualRevision.store(0, std::memory_order_release);
		if (enabled && !wasEnabled && !WhiteboardSwitching() && !WhiteboardTransactionActive())
			(void)EnterCanvasDebugVisualLocked();
		PublishCanvasDebugOptions();
	}
	SyncDraw3State();
	Inkeys::UI::Bar::RefreshToolState();
}

bool ToggleCanvasDebugVisualFromButton()
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (!IsCanvasDebugEnabled() || WhiteboardSwitching() || WhiteboardTransactionActive())
			return false;
		if (IsCanvasDebugVisualActive())
		{
			// 退出只取消可视化，当前工具与属性保持不变。
			canvasDebugVisualRevision.store(0, std::memory_order_release);
			stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
		}
		else if (!EnterCanvasDebugVisualLocked()) return false;
	}
	SyncDraw3State();
	Inkeys::UI::Bar::RefreshToolState();
	return true;
}

bool ChangeStateModeToSelection()
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		ApplySelectionTransitionLocked();
	}
	SyncDraw3State();
	return true;
}

std::uint64_t StateModeTransitionRevision() noexcept
{
	return stateModeTransitionRevision.load(std::memory_order_acquire);
}

bool ChangeStateModeForShortcutIfRevision(bool restoreAnnotation,
	std::uint64_t expectedRevision, std::uint64_t freezeRevision)
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		// 稳定白板与主栏按钮一致允许往返；只在进入/退出过渡中拒绝。
		if (stateModeTransitionRevision.load(std::memory_order_acquire) != expectedRevision ||
			WhiteboardSwitching()) return false;
		if (restoreAnnotation)
		{
			if (!IsComputerInteractionMode(stateMode.StateModeSelect)) return false;
			auto mode = stateMode.lastAnnotationMode;
			if (mode != StateModeSelectEnum::IdtPen && mode != StateModeSelectEnum::IdtShape &&
				mode != StateModeSelectEnum::IdtEraser) mode = StateModeSelectEnum::IdtPen;
			if (AnnotationEntryDeniedLocked(mode)) return false;
			// 只恢复工具身份，Pen/Shape 子型、激光及宽色记忆均保持原值。
			stateMode.StateModeSelect = mode;
			stateMode.StateModeSelectTarget = mode;
			stateMode.StateModeSelectEcho = mode;
			BackgroundColorMode = mode == StateModeSelectEnum::IdtEraser ? 0 :
				(computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1);
			stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
		}
		else ApplySelectionTransitionLocked();
	}
	// 不覆盖等待清空期间由其它意图建立的新定格。
	(void)Inkeys::UI::Freeze::DeactivateIfRevision(freezeRevision);
	SyncDraw3State();
	Inkeys::UI::Bar::RefreshToolState();
	return true;
}

bool ToggleFreezeForShortcutIfRevision(std::uint64_t expectedRevision)
{
	const auto before = GetStateModeVersionedSnapshot();
	if (before.revision != expectedRevision ||
		IsComputerInteractionMode(before.state.StateModeSelect) ||
		!Inkeys::UI::Freeze::IsAvailable() || !Inkeys::UI::Freeze::IsSupported()) return false;
	Inkeys::UI::Freeze::Toggle();
	const auto toggled = Inkeys::UI::Freeze::Snapshot();
	if (StateModeTransitionRevision() != expectedRevision)
	{
		(void)Inkeys::UI::Freeze::DeactivateIfRevision(toggled.revision);
		return false;
	}
	if (toggled.active) (void)Inkeys::Window::GetService().RequestTopmostRefreshAsync(Inkeys::Window::RootRaiseTrigger::FreezeEnable);
	return true;
}

bool ChangeStateModeToSelectionIfRevision(std::uint64_t expectedRevision,
	std::uint64_t expectedPptWorkspaceEpoch)
{
	{
		// 与白板新意图共锁确认业务权限；只锁短状态提交，不能跨锁调用窗口/产品同步。
		std::unique_lock workspaceLock(whiteboardReturnFocusMutex, std::defer_lock);
		if (expectedPptWorkspaceEpoch != 0) workspaceLock.lock();
		std::scoped_lock lock(stateModeTransitionMutex);
		if ((expectedPptWorkspaceEpoch != 0 && PptInputWorkspaceEpoch() != expectedPptWorkspaceEpoch) ||
			stateModeTransitionRevision.load(std::memory_order_acquire) != expectedRevision)
			return false;
		ApplyExitSelectionLocked();
	}
	SyncDraw3State();
	return true;
}

bool IsAnnotationEntryDenied(StateModeSelectEnum target)
{
	// 没有插件禁用时不取锁。
	if (!Inkeys::Plugin::GlobalPolicyCenter().AnnotationEntryDenied()) return false;
	std::scoped_lock lock(stateModeTransitionMutex);
	return AnnotationEntryDeniedLocked(target);
}

bool ChangeStateModeToPen()
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (AnnotationEntryDeniedLocked(StateModeSelectEnum::IdtPen)) return false;
		ApplyPenModeTransitionLocked();
	}
	SyncDraw3State();
	return true;
}

bool ChangeStateModeToPenIfIdle()
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (stateMode.StateModeSelect != StateModeSelectEnum::IdtSelection &&
			stateMode.StateModeSelect != StateModeSelectEnum::IdtClickThrough) return false;
		// 唯一调用方是崩溃恢复后回到绘制：按“工作区恢复”放行，不受插件的“进入批注”禁用约束（用户裁定）。
		ApplyPenModeTransitionLocked();
	}
	SyncDraw3State();
	return true;
}

bool PenToolSelectionWouldChange(PenToolSelectionEnum tool)
{
	PenModeSelectEnum penMode = PenModeSelectEnum::IdtPenSoftPen;
	if (!ResolvePenToolMode(tool, penMode)) return false;
	std::scoped_lock lock(stateModeTransitionMutex);
	return PenToolSelectionWouldChangeLocked(tool, penMode);
}

bool ChangeStateModeToPenTool(PenToolSelectionEnum tool)
{
	PenModeSelectEnum penMode = PenModeSelectEnum::IdtPenSoftPen;
	if (!ResolvePenToolMode(tool, penMode)) return false;
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		const bool laser = tool == PenToolSelectionEnum::Laser;
		if (!PenToolSelectionWouldChangeLocked(tool, penMode))
		{
			// 重复点击仍是较新的用户意图，但没有视觉变化时不重复发布 Draw3 命令。
			stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
			// 修订变化会使画布调试可视化位失效，单独同步该位。
			PublishCanvasDebugOptions();
			return false;
		}
		// 已在画笔时换笔型、激光属于改属性；从别的批注工具切过来才受“进入批注”禁用约束。
		if (AnnotationEntryDeniedLocked(StateModeSelectEnum::IdtPen)) return false;
		stateMode.laserActive = laser;
		if (!laser) stateMode.Pen.ModeSelect = penMode;
		ApplyPenModeTransitionLocked();
	}
	SyncDraw3State();
	return true;
}

bool ChangeStateModeToPptAnnotation(PptAnnotationTool tool, std::uint64_t expectedRevision)
{
	if (tool != PptAnnotationTool::Pen && tool != PptAnnotationTool::Laser &&
		tool != PptAnnotationTool::Highlighter) return false;
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (stateModeTransitionRevision.load(std::memory_order_acquire) != expectedRevision ||
			WhiteboardTransactionActive() || stateModeWorkspace == Workspace::Whiteboard ||
			AnnotationEntryDeniedLocked(StateModeSelectEnum::IdtPen))
			return false;
		// PPT 接管的笔型和模式在同一次修订中发布，Draw3 不会读到旧工具。
		stateMode.laserActive = tool == PptAnnotationTool::Laser;
		if (tool == PptAnnotationTool::Pen)
			stateMode.Pen.ModeSelect = PenModeSelectEnum::IdtPenBrush1;
		else if (tool == PptAnnotationTool::Highlighter)
			stateMode.Pen.ModeSelect = PenModeSelectEnum::IdtPenHighlighter1;
		ApplyPenModeTransitionLocked();
	}
	SyncDraw3State();
	return true;
}

bool ChangeStateModeToShape()
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (AnnotationEntryDeniedLocked(StateModeSelectEnum::IdtShape)) return false;
		if (stateMode.StateModeSelect != StateModeSelectEnum::IdtShape)
		{
			shapeReturnMode = stateMode.StateModeSelect == StateModeSelectEnum::IdtClickThrough ? StateModeSelectEnum::IdtPen : stateMode.StateModeSelect;
			shapeReturnWorkspace = stateModeWorkspace;
			shapeReturnEntryEpoch = Inkeys::Drawing::Draw3::ShapeToolEntryEpoch().fetch_add(1,std::memory_order_acq_rel)+1;
		}
		stateMode.StateModeSelectTarget = StateModeSelectEnum::IdtShape;
		stateMode.StateModeSelect = StateModeSelectEnum::IdtShape;
		stateMode.StateModeSelectEcho = StateModeSelectEnum::IdtShape;
		stateMode.lastAnnotationMode = StateModeSelectEnum::IdtShape;
		BackgroundColorMode = computeContrast(GetPenColor(stateMode), RGB(255, 255, 255)) >= 3 ? 0 : 1;
		stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
	}
	SyncDraw3State();
	return true;
}

bool RestoreToolAfterShapeEditing(std::uint8_t workspace, std::uint64_t entryEpoch)
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		// 旧编辑完成通知不能覆盖新工作区、新一轮几何或用户主动选择的新工具。
		if (!shapeReturnMode || entryEpoch != shapeReturnEntryEpoch || workspace != static_cast<std::uint8_t>(shapeReturnWorkspace) ||
			stateModeWorkspace != shapeReturnWorkspace || stateMode.StateModeSelect != StateModeSelectEnum::IdtShape) return false;
		// 已固定的图形：编辑结束仍保持当前图形工具；保留入口记录，取消固定后的下次结束编辑仍能恢复入口工具。
		if (IsShapeToolPinned(stateMode)) return false;
		// 回到入口的画笔或橡皮等于在批注工具之间切换：被插件禁用时保持形状，入口记录留着，解除后下次结束编辑仍能恢复。
		if (AnnotationEntryDeniedLocked(*shapeReturnMode)) return false;
		const auto mode = *shapeReturnMode; shapeReturnMode.reset();
		if (mode == StateModeSelectEnum::IdtSelection) ApplySelectionTransitionLocked();
		else
		{
			stateMode.StateModeSelect = stateMode.StateModeSelectTarget = stateMode.StateModeSelectEcho = mode;
			stateMode.lastAnnotationMode = mode;
			BackgroundColorMode = mode == StateModeSelectEnum::IdtEraser ? 0 : computeContrast(GetPenColor(stateMode),RGB(255,255,255)) >= 3 ? 0 : 1;
			stateModeTransitionRevision.fetch_add(1,std::memory_order_release);
		}
	}
	SyncDraw3State();
	Inkeys::UI::Bar::RefreshToolState();
	return true;
}

static bool SetShapeModeSelectImpl(ShapeModeSelectEnum shape,
	const std::uint64_t* expectedRevision)
{
	if (static_cast<unsigned>(shape) > static_cast<unsigned>(ShapeModeSelectEnum::IdtShapePyramid1))
		return false;
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (expectedRevision && stateModeTransitionRevision.load(
			std::memory_order_relaxed) != *expectedRevision)
			return false;
		// 旧入口中的直线/虚线同时指定线型；重复点击仍推进意图，但不能漏掉独立线型变化。
		stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
		auto pattern = stateMode.Shape.openPattern;
		if (shape == ShapeModeSelectEnum::IdtShapeStraightLine1)
			pattern = draw3::shapes::LinePattern::Solid;
		else if (shape == ShapeModeSelectEnum::IdtShapeDashedLine1)
			pattern = draw3::shapes::LinePattern::Dashed;
		if (stateMode.Shape.ModeSelect == shape && stateMode.Shape.openPattern == pattern)
		{
			PublishCanvasDebugOptions(); // 工具意图修订后同步调试可视化状态。
			return false;
		}
		stateMode.Shape.ModeSelect = shape;
		stateMode.Shape.openPattern = pattern;
		// 换成其他图形即清除长按固定。
		if (stateMode.Shape.pinnedPreset != GetShapeToolSpec(stateMode).preset) stateMode.Shape.pinnedPreset.reset();
	}
	SyncDraw3State();
	return true;
}

bool SetShapeModeSelect(ShapeModeSelectEnum shape)
{
	return SetShapeModeSelectImpl(shape, nullptr);
}

bool SetShapeModeSelectIfRevision(ShapeModeSelectEnum shape,
	std::uint64_t expectedRevision)
{
	return SetShapeModeSelectImpl(shape, &expectedRevision);
}

draw3::shapes::ToolSpec GetShapeToolSpec(const StateModeClass& snapshot) noexcept
{
	using namespace draw3::shapes;
	ToolSpec result;
	switch (snapshot.Shape.ModeSelect)
	{
	case ShapeModeSelectEnum::IdtShapeArrow1: result.preset = PresetKind::Arrow; break;
	case ShapeModeSelectEnum::IdtShapeRectangle1: result.preset = PresetKind::Rectangle; break;
	// 只归一化下一笔工具，文件中的圆角矩形枚举及展开路径仍保留。
	case ShapeModeSelectEnum::IdtShapeRoundedRectangle1: result.preset = PresetKind::Rectangle; break;
	case ShapeModeSelectEnum::IdtShapeCircle1: result.preset = PresetKind::Circle; break;
	case ShapeModeSelectEnum::IdtShapeEllipse1: result.preset = PresetKind::Ellipse; break;
	case ShapeModeSelectEnum::IdtShapeTriangle1: result.preset = PresetKind::Triangle; break;
	case ShapeModeSelectEnum::IdtShapeParallelogram1: result.preset = PresetKind::Parallelogram; break;
	case ShapeModeSelectEnum::IdtShapeRhombus1: result.preset = PresetKind::Rhombus; break;
	case ShapeModeSelectEnum::IdtShapeTrapezoid1: result.preset = PresetKind::Trapezoid; break;
	case ShapeModeSelectEnum::IdtShapeRegularPolygon1: result.preset = PresetKind::RegularPolygon; break;
	case ShapeModeSelectEnum::IdtShapePolyline1: result.preset = PresetKind::Polyline; break;
	case ShapeModeSelectEnum::IdtShapePolygon1: result.preset = PresetKind::Polygon; break;
	case ShapeModeSelectEnum::IdtShapeArc1: result.preset = PresetKind::Arc; break;
	case ShapeModeSelectEnum::IdtShapeSector1: result.preset = PresetKind::Sector; break;
	case ShapeModeSelectEnum::IdtShapeCuboid1: result.preset = PresetKind::Cuboid; break;
	case ShapeModeSelectEnum::IdtShapeCube1: result.preset = PresetKind::Cube; break;
	case ShapeModeSelectEnum::IdtShapeCylinder1: result.preset = PresetKind::Cylinder; break;
	case ShapeModeSelectEnum::IdtShapeCone1: result.preset = PresetKind::Cone; break;
	case ShapeModeSelectEnum::IdtShapePrism1: result.preset = PresetKind::Prism; break;
	case ShapeModeSelectEnum::IdtShapePyramid1: result.preset = PresetKind::Pyramid; break;
	default: result.preset = PresetKind::Line; break;
	}
	result.rightSolid = result.preset == PresetKind::Prism ? snapshot.Shape.prismRight : result.preset == PresetKind::Pyramid ? snapshot.Shape.pyramidRight : false;
	if (result.preset == PresetKind::Triangle) result.constraint = snapshot.Shape.triangleConstraint;
	else if (result.preset == PresetKind::Trapezoid) result.constraint = snapshot.Shape.trapezoidConstraint;
	if (static_cast<uint32_t>(result.constraint) > static_cast<uint32_t>(PlanarConstraint::Equilateral) ||
		(result.preset == PresetKind::Trapezoid && result.constraint == PlanarConstraint::Equilateral)) result.constraint = PlanarConstraint::Free;
	result.creationMode = result.preset == PresetKind::Circle ? snapshot.Shape.circleMode :
		result.preset == PresetKind::Triangle && result.constraint == PlanarConstraint::Equilateral ? CreationMode::CenterRadius :
		DefaultCreationMode(result.preset);
	result.sides = result.preset == draw3::shapes::PresetKind::Prism ? snapshot.Shape.prismSides : result.preset == draw3::shapes::PresetKind::Pyramid ? snapshot.Shape.pyramidSides : snapshot.Shape.polygonSides;
	return result;
}

bool IsOpenShapeTool(const StateModeClass& snapshot) noexcept
{
	const auto kind = GetShapeToolSpec(snapshot).preset;
	return kind == draw3::shapes::PresetKind::Line || kind == draw3::shapes::PresetKind::Arrow ||
		kind == draw3::shapes::PresetKind::Polyline || kind == draw3::shapes::PresetKind::Arc;
}

draw3::shapes::FillMode GetShapeFillMode(const StateModeClass& snapshot) noexcept
{
	return !draw3::shapes::GetToolCapabilities(GetShapeToolSpec(snapshot).preset).fill
		? draw3::shapes::FillMode::Outline : snapshot.Shape.fillMode;
}

draw3::shapes::Auxiliary GetShapeAuxiliary(const StateModeClass& snapshot) noexcept
{
	using namespace draw3::shapes;
	const auto preset = GetShapeToolSpec(snapshot).preset;
	const auto choices = static_cast<uint8_t>(snapshot.Shape.auxiliaryChoices);
	const auto bits = (static_cast<uint8_t>(DefaultAuxiliary(preset)) & ~choices) |
		(static_cast<uint8_t>(snapshot.Shape.auxiliary) & choices);
	return static_cast<Auxiliary>(bits) & SupportedAuxiliary(preset);
}

draw3::shapes::ShapeStyle GetShapeStyle(const StateModeClass& snapshot) noexcept
{
	using namespace draw3::shapes;
	ShapeStyle style;
	style.auxiliary = GetShapeAuxiliary(snapshot);
	const auto fill = GetShapeFillMode(snapshot);
	style.stroke = fill != draw3::shapes::FillMode::Fill;
	style.fill = fill != draw3::shapes::FillMode::Outline;
	const COLORREF color = GetPenColor(snapshot);
	style.strokeRgb = style.fillRgb = (static_cast<uint32_t>(GetRValue(color)) << 16) |
		(static_cast<uint32_t>(GetGValue(color)) << 8) | GetBValue(color);
	style.strokeOpacity = style.fillOpacity = GetEffectivePenOpacity(snapshot);
	style.width = static_cast<float>(GetPenWidthMetrics(snapshot).resolvedWidthDip);
	style.linePattern = IsOpenShapeTool(snapshot) ? snapshot.Shape.openPattern : snapshot.Shape.closedPattern;
	if (snapshot.Shape.ModeSelect == ShapeModeSelectEnum::IdtShapeDashedLine1)
		style.linePattern = LinePattern::Dashed;
	return style;
}

namespace
{
	template<class Change> bool ChangeShapeProperty(std::uint64_t expected, Change change)
	{
		bool changed = false;
		{
			std::scoped_lock lock(stateModeTransitionMutex);
			if (stateMode.StateModeSelect != StateModeSelectEnum::IdtShape ||
				stateModeTransitionRevision.load(std::memory_order_relaxed) != expected) return false;
			changed = change();
			// 重复有效点击仍记录用户意图，过期的属性手势不得覆盖较新选择。
			stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
		}
		if (changed) SyncDraw3State();
		return changed;
	}
}

bool SetShapeAuxiliaryIfRevision(draw3::shapes::Auxiliary bit, bool enabled, std::uint64_t expected)
{
	using namespace draw3::shapes;
	if (bit != Auxiliary::Center && bit != Auxiliary::Foci && bit != Auxiliary::Diagonals) return false;
	return ChangeShapeProperty(expected, [&] {
		if ((SupportedAuxiliary(GetShapeToolSpec(stateMode).preset) & bit) == Auxiliary::None) return false;
		const auto before = stateMode.Shape.auxiliary;
		const auto choices = stateMode.Shape.auxiliaryChoices;
		const auto value = static_cast<uint8_t>(before), mask = static_cast<uint8_t>(bit);
		stateMode.Shape.auxiliary = static_cast<Auxiliary>(enabled ? value | mask : value & ~mask);
		stateMode.Shape.auxiliaryChoices = choices | bit;
		return before != stateMode.Shape.auxiliary || choices != stateMode.Shape.auxiliaryChoices;
	});
}

static std::optional<ShapeModeSelectEnum> ShapeModeForPreset(draw3::shapes::PresetKind preset) noexcept
{
	using namespace draw3::shapes;
	ShapeModeSelectEnum mode;
	switch (preset)
	{
	case PresetKind::Line: mode = ShapeModeSelectEnum::IdtShapeStraightLine1; break;
	case PresetKind::Arrow: mode = ShapeModeSelectEnum::IdtShapeArrow1; break;
	case PresetKind::Rectangle: mode = ShapeModeSelectEnum::IdtShapeRectangle1; break;
	case PresetKind::RoundedRectangle: mode = ShapeModeSelectEnum::IdtShapeRoundedRectangle1; break;
	case PresetKind::Circle: mode = ShapeModeSelectEnum::IdtShapeCircle1; break;
	case PresetKind::Ellipse: mode = ShapeModeSelectEnum::IdtShapeEllipse1; break;
	case PresetKind::Triangle: mode = ShapeModeSelectEnum::IdtShapeTriangle1; break;
	case PresetKind::Parallelogram: mode = ShapeModeSelectEnum::IdtShapeParallelogram1; break;
	case PresetKind::Rhombus: mode = ShapeModeSelectEnum::IdtShapeRhombus1; break;
	case PresetKind::Trapezoid: mode = ShapeModeSelectEnum::IdtShapeTrapezoid1; break;
	case PresetKind::RegularPolygon: mode = ShapeModeSelectEnum::IdtShapeRegularPolygon1; break;
	case PresetKind::Polyline: mode = ShapeModeSelectEnum::IdtShapePolyline1; break;
	case PresetKind::Polygon: mode = ShapeModeSelectEnum::IdtShapePolygon1; break;
	case PresetKind::Arc: mode = ShapeModeSelectEnum::IdtShapeArc1; break;
	case PresetKind::Sector: mode = ShapeModeSelectEnum::IdtShapeSector1; break;
	case PresetKind::Cuboid: mode = ShapeModeSelectEnum::IdtShapeCuboid1; break;
	case PresetKind::Cube: mode = ShapeModeSelectEnum::IdtShapeCube1; break;
	case PresetKind::Cylinder: mode = ShapeModeSelectEnum::IdtShapeCylinder1; break;
	case PresetKind::Cone: mode = ShapeModeSelectEnum::IdtShapeCone1; break;
	case PresetKind::Prism: mode = ShapeModeSelectEnum::IdtShapePrism1; break;
	case PresetKind::Pyramid: mode = ShapeModeSelectEnum::IdtShapePyramid1; break;
	default: return std::nullopt;
	}
	return mode;
}

bool SetShapeToolPresetIfRevision(draw3::shapes::PresetKind preset, std::uint64_t expected)
{
	const auto mode = ShapeModeForPreset(preset);
	if (!mode) return false;
	return ChangeShapeProperty(expected, [&] {
		const bool changed = stateMode.Shape.ModeSelect != *mode;
		stateMode.Shape.ModeSelect = *mode;
		// 固定只属于当前选择：换到其他图形即清除，同一图形的参数变化保留。
		const bool unpinned = stateMode.Shape.pinnedPreset && *stateMode.Shape.pinnedPreset != GetShapeToolSpec(stateMode).preset;
		if (unpinned) stateMode.Shape.pinnedPreset.reset();
		return changed || unpinned;
	});
}

bool IsShapeToolPinned(const StateModeClass& snapshot) noexcept
{
	const auto preset = GetShapeToolSpec(snapshot).preset;
	return IsAlwaysPinnedShapePreset(preset) || snapshot.Shape.pinnedPreset == preset;
}

bool ToggleShapeToolPinIfRevision(draw3::shapes::PresetKind preset, std::uint64_t expected)
{
	const auto mode = ShapeModeForPreset(preset);
	if (!mode) return false;
	return ChangeShapeProperty(expected, [&] {
		const auto beforeMode = stateMode.Shape.ModeSelect;
		const auto beforePin = stateMode.Shape.pinnedPreset;
		stateMode.Shape.ModeSelect = *mode;
		const auto selected = GetShapeToolSpec(stateMode).preset;
		// 直线/箭头恒为固定，不记录手动位；已手动固定的同一图形再次长按取消固定。
		if (IsAlwaysPinnedShapePreset(selected) || beforePin == selected) stateMode.Shape.pinnedPreset.reset();
		else stateMode.Shape.pinnedPreset = selected;
		return beforeMode != stateMode.Shape.ModeSelect || beforePin != stateMode.Shape.pinnedPreset;
	});
}

bool SetShapeFillModeIfRevision(draw3::shapes::FillMode mode, std::uint64_t expected)
{
	if (static_cast<unsigned>(mode) > static_cast<unsigned>(draw3::shapes::FillMode::OutlineAndFill)) return false;
	return ChangeShapeProperty(expected, [&] {
		if (!draw3::shapes::GetToolCapabilities(GetShapeToolSpec(stateMode).preset).fill) return false;
		const bool changed = stateMode.Shape.fillMode != mode;
		stateMode.Shape.fillMode = mode; return changed;
	});
}
bool SetShapeLinePatternIfRevision(draw3::shapes::LinePattern pattern, std::uint64_t expected)
{
	if (static_cast<unsigned>(pattern) > static_cast<unsigned>(draw3::shapes::LinePattern::DashDot)) return false;
	return ChangeShapeProperty(expected, [&] {
		auto& current = IsOpenShapeTool(stateMode) ? stateMode.Shape.openPattern : stateMode.Shape.closedPattern;
		const bool changed = current != pattern || stateMode.Shape.ModeSelect == ShapeModeSelectEnum::IdtShapeDashedLine1;
		current = pattern;
		if (stateMode.Shape.ModeSelect == ShapeModeSelectEnum::IdtShapeDashedLine1)
			stateMode.Shape.ModeSelect = ShapeModeSelectEnum::IdtShapeStraightLine1;
		return changed;
	});
}
bool SetShapeCircleModeIfRevision(draw3::shapes::CreationMode mode, std::uint64_t expected)
{
	if (mode != draw3::shapes::CreationMode::CenterRadius && mode != draw3::shapes::CreationMode::Drag) return false;
	return ChangeShapeProperty(expected, [&] {
		if (GetShapeToolSpec(stateMode).preset != draw3::shapes::PresetKind::Circle) return false;
		const bool changed = stateMode.Shape.circleMode != mode;
		stateMode.Shape.circleMode = mode; return changed;
	});
}
bool SetShapeRightSolidIfRevision(bool right, std::uint64_t expected)
{
	using namespace draw3::shapes;
	return ChangeShapeProperty(expected, [&] {
		const auto preset = GetShapeToolSpec(stateMode).preset;
		auto* current = preset == PresetKind::Prism ? &stateMode.Shape.prismRight : preset == PresetKind::Pyramid ? &stateMode.Shape.pyramidRight : nullptr;
		if (!current || *current == right) return false;
		*current = right; return true;
	});
}
bool SetShapePlanarConstraintIfRevision(draw3::shapes::PlanarConstraint constraint, std::uint64_t expected)
{
	using namespace draw3::shapes;
	if (static_cast<uint32_t>(constraint) > static_cast<uint32_t>(PlanarConstraint::Equilateral)) return false;
	return ChangeShapeProperty(expected, [&] {
		const auto preset = GetShapeToolSpec(stateMode).preset;
		auto* current = preset == PresetKind::Triangle ? &stateMode.Shape.triangleConstraint :
			preset == PresetKind::Trapezoid ? &stateMode.Shape.trapezoidConstraint : nullptr;
		if (!current || (preset == PresetKind::Trapezoid && constraint == PlanarConstraint::Equilateral)) return false;
		const bool changed = *current != constraint;
		*current = constraint; return changed;
	});
}
bool SetShapePolygonSidesIfRevision(std::uint32_t sides, std::uint64_t expected)
{
	if (sides < draw3::shapes::kMinRegularSides || sides > draw3::shapes::kMaxRegularSides) return false;
	return ChangeShapeProperty(expected, [&] {
		if (!draw3::shapes::GetToolCapabilities(GetShapeToolSpec(stateMode).preset).regularSides) return false;
		const auto preset = GetShapeToolSpec(stateMode).preset;
		if (preset != draw3::shapes::PresetKind::RegularPolygon && sides > 8) return false;
		// 三种工具只在当前进程内分别记忆边数。
		auto& value = preset == draw3::shapes::PresetKind::Prism ? stateMode.Shape.prismSides : preset == draw3::shapes::PresetKind::Pyramid ? stateMode.Shape.pyramidSides : stateMode.Shape.polygonSides;
		const bool changed = value != sides; value = sides; return changed;
	});
}

bool ChangeStateModeToEraser()
{
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		if (AnnotationEntryDeniedLocked(StateModeSelectEnum::IdtEraser)) return false;
		stateMode.StateModeSelectTarget = StateModeSelectEnum::IdtEraser;
		stateMode.StateModeSelect = StateModeSelectEnum::IdtEraser;
		stateMode.StateModeSelectEcho = StateModeSelectEnum::IdtEraser;
		stateMode.lastAnnotationMode = StateModeSelectEnum::IdtEraser;
		BackgroundColorMode = 0;
		stateModeTransitionRevision.fetch_add(1, std::memory_order_release);
	}
	SyncDraw3State();
	return true;
}

bool ChangeStateModeToTouchTest()
{
	// 输入测试尚未接入 Draw3，入口由设置页隐藏。
	return false;
}

int RunShapeToolStateProductionTest() noexcept
{
	using namespace draw3::shapes;
	using Inkeys::Drawing::Draw3::Bridge::Tool;
	if (Inkeys::Drawing::Draw3::ProductRunning() || Inkeys::Window::GetService().Running()) return 2;
	int failures = 0;
	const auto check = [&](bool ok, const char* name) {
		if (!ok) { ++failures; std::fprintf(stderr, "[ShapeToolState] FAIL %s\n", name); }
	};
	try
	{
		ChangeStateModeToShape();
		const auto defaults = GetStateModeSnapshot();
		check(defaults.Shape.circleMode == CreationMode::CenterRadius && defaults.Shape.polygonSides == 6 && defaults.Shape.prismSides == 6 && defaults.Shape.pyramidSides == 6 &&
			defaults.Shape.triangleConstraint == PlanarConstraint::Free && defaults.Shape.trapezoidConstraint == PlanarConstraint::Free &&
			defaults.Shape.fillMode == draw3::shapes::FillMode::Outline, "session defaults");
		{
			auto initial = defaults;
			initial.Shape.auxiliary = initial.Shape.auxiliaryChoices = Auxiliary::None;
			initial.Shape.ModeSelect = ShapeModeSelectEnum::IdtShapeCircle1;
			check(GetShapeStyle(initial).auxiliary == Auxiliary::Center,"circle defaults to visible center");
			initial.Shape.ModeSelect = ShapeModeSelectEnum::IdtShapeEllipse1;
			check(GetShapeStyle(initial).auxiliary == Auxiliary::Foci,"ellipse defaults to visible foci");
			for (const auto mode : {ShapeModeSelectEnum::IdtShapeRegularPolygon1,ShapeModeSelectEnum::IdtShapeArc1,
				ShapeModeSelectEnum::IdtShapeSector1,ShapeModeSelectEnum::IdtShapeRectangle1})
			{ initial.Shape.ModeSelect = mode; check(GetShapeAuxiliary(initial) == Auxiliary::None,"other auxiliary bits initially off"); }
			initial.Shape.ModeSelect = ShapeModeSelectEnum::IdtShapeRoundedRectangle1;
			check(GetShapeToolSpec(initial).preset == PresetKind::Rectangle,"old rounded snapshot projects rectangle without rewriting stored mode");
		}
		for (unsigned i = 0; i <= static_cast<unsigned>(PresetKind::Pyramid); ++i)
		{
			const auto preset = static_cast<PresetKind>(i);
			(void)SetShapeToolPresetIfRevision(preset, StateModeTransitionRevision());
			const auto snapshot = GetStateModeVersionedSnapshot();
			const auto bridge = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
			const auto projected = preset == PresetKind::RoundedRectangle ? PresetKind::Rectangle : preset;
			check(GetShapeToolSpec(snapshot.state).preset == projected && bridge.shapeTool == GetShapeToolSpec(snapshot.state), "legacy rounded tool falls back; other presets projected");
			check(bridge.shapeStyle == GetShapeStyle(snapshot.state), "atomic style projection");
			const auto caps = GetToolCapabilities(preset);
			check(caps.enabled && GetShapeToolSpec(snapshot.state).creationMode == DefaultCreationMode(preset), "enabled tool publishes correct creation mode");
			check(caps.fill || (!bridge.shapeStyle.fill && bridge.shapeStyle.stroke), "open paths and solids remain outline only");
			check(SetPenWidthIfRevision(7.25, snapshot.revision, false), "shape explicit DIP accepted");
			const auto width = GetStateModeSnapshot();
			check(GetPenWidth(width) == 7.3f && width.Pen.Brush1.width == 7.3f &&
				width.Shape.Rectangle1.width == 7.3f && width.Shape.StraightLine1.width == 7.3f,
				"all shape presets share the brush width");
			check(SetPenColor(RGB(19, 37, 61), false) && GetPenColor() == RGB(19, 37, 61), "shape color uses existing slot");
		}
		(void)SetShapeToolPresetIfRevision(PresetKind::Circle, StateModeTransitionRevision());
		const auto auxiliaryRevision = StateModeTransitionRevision();
		check(SetShapeAuxiliaryIfRevision(Auxiliary::Center,false,auxiliaryRevision) && GetShapeAuxiliary(GetStateModeSnapshot()) == Auxiliary::None,"remember center off for next stroke");
		check(!SetShapeAuxiliaryIfRevision(Auxiliary::Center,true,auxiliaryRevision) && GetShapeAuxiliary(GetStateModeSnapshot()) == Auxiliary::None,"stale auxiliary toggle rejected");
		(void)SetShapeToolPresetIfRevision(PresetKind::Arc, StateModeTransitionRevision());
		check(GetShapeAuxiliary(GetStateModeSnapshot()) == Auxiliary::None,"center choice shared across supported presets");
		(void)SetShapeToolPresetIfRevision(PresetKind::Ellipse, StateModeTransitionRevision());
		check(GetShapeAuxiliary(GetStateModeSnapshot()) == Auxiliary::Foci && SetShapeAuxiliaryIfRevision(Auxiliary::Foci,false,StateModeTransitionRevision()),"foci remembered independently");
		(void)SetShapeToolPresetIfRevision(PresetKind::Rectangle, StateModeTransitionRevision());
		check(GetShapeAuxiliary(GetStateModeSnapshot()) == Auxiliary::None && SetShapeAuxiliaryIfRevision(Auxiliary::Diagonals,true,StateModeTransitionRevision()),"diagonals default off and remember on");
		check(Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().tool == Tool::Shape,"rectangle auxiliary uses generic renderer instead of legacy primitive");
		(void)SetShapeToolPresetIfRevision(PresetKind::Rhombus, StateModeTransitionRevision());
		check(GetShapeStyle(GetStateModeSnapshot()).auxiliary == Auxiliary::Diagonals,"next preset receives remembered diagonal bit");
		(void)SetShapeToolPresetIfRevision(PresetKind::Circle, StateModeTransitionRevision());
		check(GetShapeAuxiliary(GetStateModeSnapshot()) == Auxiliary::None && !SetShapeAuxiliaryIfRevision(Auxiliary::Foci,true,StateModeTransitionRevision()),"unsupported bits masked without changing center memory");
		check(SetShapeAuxiliaryIfRevision(Auxiliary::Center,true,StateModeTransitionRevision()),"center can be enabled again");
		check(SetShapeCircleModeIfRevision(CreationMode::Drag, StateModeTransitionRevision()), "circle bbox selected");
		const auto stale = StateModeTransitionRevision();
		check(SetShapeCircleModeIfRevision(CreationMode::CenterRadius, stale), "circle center selected");
		check(!SetShapeCircleModeIfRevision(CreationMode::Drag, stale) && GetShapeToolSpec(GetStateModeSnapshot()).creationMode == CreationMode::CenterRadius,
			"stale mode cannot overwrite new mode");
		(void)SetShapeToolPresetIfRevision(PresetKind::Triangle, StateModeTransitionRevision());
		check(GetShapeToolSpec(GetStateModeSnapshot()).constraint == PlanarConstraint::Free &&
			SetShapePlanarConstraintIfRevision(PlanarConstraint::Isosceles,StateModeTransitionRevision()) &&
			GetShapeToolSpec(GetStateModeSnapshot()).creationMode == CreationMode::Drag,"triangle isosceles keeps bounding construction");
		const auto constraintStale = StateModeTransitionRevision();
		check(SetShapePlanarConstraintIfRevision(PlanarConstraint::Equilateral,constraintStale) &&
			GetShapeToolSpec(GetStateModeSnapshot()).creationMode == CreationMode::CenterRadius &&
			!SetShapePlanarConstraintIfRevision(PlanarConstraint::Free,constraintStale),"triangle equilateral uses center construction and rejects stale mode");
		(void)SetShapeToolPresetIfRevision(PresetKind::Trapezoid, StateModeTransitionRevision());
		check(GetShapeToolSpec(GetStateModeSnapshot()).constraint == PlanarConstraint::Free &&
			!SetShapePlanarConstraintIfRevision(PlanarConstraint::Equilateral,StateModeTransitionRevision()) &&
			SetShapePlanarConstraintIfRevision(PlanarConstraint::Isosceles,StateModeTransitionRevision()),"trapezoid supports only free and isosceles");
		(void)SetShapeToolPresetIfRevision(PresetKind::Triangle, StateModeTransitionRevision());
		check(GetShapeToolSpec(GetStateModeSnapshot()).constraint == PlanarConstraint::Equilateral,"triangle and trapezoid remember independent constraints");
		(void)SetShapePlanarConstraintIfRevision(PlanarConstraint::Free,StateModeTransitionRevision());
		(void)SetShapeToolPresetIfRevision(PresetKind::RegularPolygon, StateModeTransitionRevision());
		for (unsigned n = 3; n <= 14; ++n)
		{
			(void)SetShapePolygonSidesIfRevision(n, StateModeTransitionRevision());
			check(GetShapeToolSpec(GetStateModeSnapshot()).sides == n, "3 to14 sides");
		}
		// 棱柱和棱锥独立记忆边数，描边限制不应覆盖平面图形记住的填充。
		(void)SetShapeFillModeIfRevision(draw3::shapes::FillMode::OutlineAndFill, StateModeTransitionRevision());
		for (const auto solid : { PresetKind::Prism, PresetKind::Pyramid })
		{
			(void)SetShapeToolPresetIfRevision(solid, StateModeTransitionRevision());
			check(GetShapeToolSpec(GetStateModeSnapshot()).sides == 6,"each solid starts with six independent sides");
			check(!SetShapePolygonSidesIfRevision(9,StateModeTransitionRevision()),"solid side count stops at eight");
			for (unsigned sides = 3; sides <= 8; ++sides)
			{
				(void)SetShapePolygonSidesIfRevision(sides, StateModeTransitionRevision());
				check(GetShapeToolSpec(GetStateModeSnapshot()).sides == sides, "solid base sides projected");
			}
			check(!SetShapeFillModeIfRevision(draw3::shapes::FillMode::Fill, StateModeTransitionRevision()) &&
				GetShapeFillMode(GetStateModeSnapshot()) == draw3::shapes::FillMode::Outline,
				"solid rejects fill mutation");
		}
		(void)SetShapeToolPresetIfRevision(PresetKind::RegularPolygon, StateModeTransitionRevision());
		check(GetShapeToolSpec(GetStateModeSnapshot()).sides == 14,"polygon remembers fourteen across both solid tools");
		check(GetShapeFillMode(GetStateModeSnapshot()) == draw3::shapes::FillMode::OutlineAndFill,
			"solid outline restriction retains closed fill memory");
		const auto before = GetStateModeVersionedSnapshot();
		check(!SetShapePolygonSidesIfRevision(2, before.revision) && !SetShapePolygonSidesIfRevision(15, before.revision) &&
			StateModeTransitionRevision() == before.revision, "invalid parameters do not mutate state");
		for (unsigned p = 0; p <= static_cast<unsigned>(LinePattern::DashDot); ++p)
		{
			(void)SetShapeLinePatternIfRevision(static_cast<LinePattern>(p), StateModeTransitionRevision());
			for (unsigned f = 0; f <= static_cast<unsigned>(draw3::shapes::FillMode::OutlineAndFill); ++f)
			{
				(void)SetShapeFillModeIfRevision(static_cast<draw3::shapes::FillMode>(f), StateModeTransitionRevision());
				const auto snapshot = GetStateModeSnapshot();
				const auto style = GetShapeStyle(snapshot);
				check(style.linePattern == static_cast<LinePattern>(p) && style.stroke == (f != 1) && style.fill == (f != 0), "independent styles and patterns");
			}
		}
		(void)SetShapeToolPresetIfRevision(PresetKind::Arrow, StateModeTransitionRevision());
		check(IsOpenShapeTool(GetStateModeSnapshot()) && !GetShapeStyle(GetStateModeSnapshot()).fill, "open tools hide retained fill");
		(void)SetShapeLinePatternIfRevision(LinePattern::Dotted, StateModeTransitionRevision());
		(void)SetShapeToolPresetIfRevision(PresetKind::Circle, StateModeTransitionRevision());
		check(GetShapeFillMode(GetStateModeSnapshot()) == draw3::shapes::FillMode::OutlineAndFill && GetShapeStyle(GetStateModeSnapshot()).linePattern == LinePattern::DashDot,
			"closed style memory independent of open tool");
		(void)SetShapeToolPresetIfRevision(PresetKind::Line, StateModeTransitionRevision());
		check(Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().tool == Tool::Shape, "dotted line uses generic renderer");
		(void)SetShapeLinePatternIfRevision(LinePattern::Solid, StateModeTransitionRevision());
		check(Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().tool == Tool::SolidLine, "solid line retains compatibility path");
		(void)SetShapeLinePatternIfRevision(LinePattern::Dashed, StateModeTransitionRevision());
		check(Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().tool == Tool::DashedLine, "dashed line retains compatibility path");
		(void)SetShapeLinePatternIfRevision(LinePattern::Dotted, StateModeTransitionRevision());
		check(SetShapeModeSelectIfRevision(ShapeModeSelectEnum::IdtShapeStraightLine1, StateModeTransitionRevision()) &&
			GetShapeStyle(GetStateModeSnapshot()).linePattern == LinePattern::Solid &&
			Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().tool == Tool::SolidLine,
			"legacy same Line selection restores its specified solid pattern");
		const auto sameLineIntent = StateModeTransitionRevision();
		const auto sameLineBridge = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().revision;
		check(!SetShapeModeSelectIfRevision(ShapeModeSelectEnum::IdtShapeStraightLine1, sameLineIntent) &&
			StateModeTransitionRevision() == sameLineIntent + 1 &&
			Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot().revision == sameLineBridge,
			"unchanged legacy click updates user intent without duplicate publication");
		// 长按固定只属于当前选择：换图形清除，同图形参数与临时切笔保留；直线/箭头恒为固定。
		{
			const auto pinned = [] { return IsShapeToolPinned(GetStateModeSnapshot()); };
			const auto manual = [] { return GetStateModeSnapshot().Shape.pinnedPreset; };
			(void)SetShapeToolPresetIfRevision(PresetKind::Line, StateModeTransitionRevision());
			check(pinned() && !manual(), "line is always pinned without a manual bit");
			(void)ToggleShapeToolPinIfRevision(PresetKind::Arrow, StateModeTransitionRevision());
			check(GetShapeToolSpec(GetStateModeSnapshot()).preset == PresetKind::Arrow && pinned() && !manual(), "long press on arrow selects it and keeps it pinned");
			(void)ToggleShapeToolPinIfRevision(PresetKind::Arrow, StateModeTransitionRevision());
			check(pinned() && !manual(), "repeated long press cannot unpin arrow");
			check(ToggleShapeToolPinIfRevision(PresetKind::RegularPolygon, StateModeTransitionRevision()) &&
				GetShapeToolSpec(GetStateModeSnapshot()).preset == PresetKind::RegularPolygon && pinned() && manual() == PresetKind::RegularPolygon,
				"long press selects and pins another preset");
			(void)SetShapePolygonSidesIfRevision(5, StateModeTransitionRevision());
			check(pinned(), "same preset parameter change keeps pin");
			ChangeStateModeToPen(); ChangeStateModeToShape();
			check(pinned(), "temporary pen switch keeps pinned selection");
			const auto stale = StateModeTransitionRevision();
			check(ToggleShapeToolPinIfRevision(PresetKind::RegularPolygon, stale) && !pinned() && !manual(), "second long press unpins");
			check(!ToggleShapeToolPinIfRevision(PresetKind::RegularPolygon, stale) && !pinned(), "stale long press rejected");
			(void)ToggleShapeToolPinIfRevision(PresetKind::Circle, StateModeTransitionRevision());
			check(pinned() && manual() == PresetKind::Circle, "circle pinned");
			(void)SetShapeToolPresetIfRevision(PresetKind::Rectangle, StateModeTransitionRevision());
			check(!pinned() && !manual(), "switching preset clears pin");
			(void)SetShapeToolPresetIfRevision(PresetKind::Circle, StateModeTransitionRevision());
			check(!pinned(), "returning to the old preset does not resurrect pin");
			// 编辑结束：已固定保持当前图形工具并消费入口记录；未固定恢复入口工具。
			ChangeStateModeToPen(); ChangeStateModeToShape();
			(void)ToggleShapeToolPinIfRevision(PresetKind::Ellipse, StateModeTransitionRevision());
			const auto pinnedEntry = Inkeys::Drawing::Draw3::ShapeToolEntryEpoch().load();
			const auto workspace = static_cast<std::uint8_t>(stateModeWorkspace);
			check(!RestoreToolAfterShapeEditing(workspace, pinnedEntry) && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtShape &&
				GetShapeToolSpec(GetStateModeSnapshot()).preset == PresetKind::Ellipse && pinned(), "pinned shape stays after editing ends");
			(void)ToggleShapeToolPinIfRevision(PresetKind::Ellipse, StateModeTransitionRevision());
			check(!pinned() && RestoreToolAfterShapeEditing(workspace, pinnedEntry) && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen,
				"pinned finish keeps the entry record so a later unpinned finish restores it");
			ChangeStateModeToPen(); ChangeStateModeToShape();
			const auto unpinnedEntry = Inkeys::Drawing::Draw3::ShapeToolEntryEpoch().load();
			check(RestoreToolAfterShapeEditing(workspace, unpinnedEntry) && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen,
				"unpinned shape restores entry tool");
			ChangeStateModeToShape();
			(void)SetShapeToolPresetIfRevision(PresetKind::Line, StateModeTransitionRevision());
		}
		// UI 手势必须携带发布当时的完整身份，队列中的快照不能被发布者随后改写。
		{
			using namespace Inkeys::Drawing::Draw3;
			Bridge::StateBridge queue(2);
			Bridge::ProductState target;
			target.workspace = Bridge::Workspace::Whiteboard;
			queue.PublishState(target);
			ShapeUiAction action;
			action.kind = ShapeUiActionKind::PreviewEdit;
			action.identity.workspace = static_cast<std::uint8_t>(target.workspace);
			action.identity.session = 17;
			action.identity.objectRevision = 9;
			action.identity.pageIndex = 3;
			action.point = {21, 34};
			check(queue.PublishShapeAction(action) == Bridge::CommandResult::Accepted, "shape action accepted");
			action.kind = ShapeUiActionKind::CommitEdit;
			action.point = {55, 89};
			check(queue.PublishShapeAction(action) == Bridge::CommandResult::Accepted &&
				queue.PublishShapeAction(action) == Bridge::CommandResult::QueueFull, "commit barrier respects queue capacity");
			Bridge::Command first, last;
			check(queue.TryConsume(first) && queue.TryConsume(last) && first.shapeAction && last.shapeAction &&
				first.sequence < last.sequence && first.shapeAction->kind == ShapeUiActionKind::PreviewEdit &&
				first.shapeAction->point == Vec2{21, 34} && last.shapeAction->point == Vec2{55, 89} &&
				first.shapeAction->identity == action.identity, "shape action immutable identity and ordered commit");
			action.identity.workspace = static_cast<std::uint8_t>(Bridge::Workspace::Desktop);
			check(queue.PublishShapeAction(action) == Bridge::CommandResult::Unsupported &&
				queue.Publish(Bridge::CommandType::ShapeInteraction) == Bridge::CommandResult::Unsupported,
				"shape action rejects wrong workspace or missing payload");
		}
		ChangeStateModeToSelection();
		check(!SetShapePolygonSidesIfRevision(6, StateModeTransitionRevision()), "inactive tool rejects properties");
	}
	catch (...) { ++failures; std::fprintf(stderr, "[ShapeToolState] unexpected exception\n"); }
	std::fprintf(stderr, "Shape tool state: %d failure(s)\n", failures);
	return failures ? 1 : 0;
}

struct Inkeys::Testing::WorkspaceSceneScope::Impl
{
	WorkspaceHandoff coordinator = ReadWorkspaceHandoff();
	StateModeClass mode;
	StateModeClass styles;
	std::array<COLORREF,3> colors;
	std::uint32_t background;
	Inkeys::Drawing::Draw3::Bridge::WhiteboardStyleToken styleToken;
	Workspace workspace;
	std::array<std::optional<StateModeClass>, 3> memories;
	std::uint64_t modeRevision;
	std::uint64_t exitRevision;
	ProductState bridge;
	Impl()
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		mode = stateMode; workspace = stateModeWorkspace; memories = workspaceStateModes;
		styles = sharedStyleState; colors = brushColors; background = whiteboardStyleBackground; styleToken = whiteboardStyleToken;
		modeRevision = stateModeTransitionRevision.load(std::memory_order_acquire);
		exitRevision = draw3ExitSelectionModeRevision.load(std::memory_order_acquire);
		bridge = Inkeys::Drawing::Draw3::ProductHost().ProductBridge().Snapshot();
	}
};

Inkeys::Testing::WorkspaceSceneScope::WorkspaceSceneScope(WorkspaceScene scene)
{
	if (Inkeys::Drawing::Draw3::ProductRunning() || Inkeys::Window::GetService().Running()) return;
	impl_ = std::make_unique<Impl>();
	(void)Set(scene);
}

Inkeys::Testing::WorkspaceSceneScope::~WorkspaceSceneScope()
{
	if (!impl_ || Inkeys::Drawing::Draw3::ProductRunning() || Inkeys::Window::GetService().Running()) return;
	{
		std::scoped_lock lock(stateModeTransitionMutex);
		stateMode = impl_->mode; stateModeWorkspace = impl_->workspace; workspaceStateModes = impl_->memories;
		sharedStyleState = impl_->styles; brushColors = impl_->colors; whiteboardStyleBackground = impl_->background; whiteboardStyleToken = impl_->styleToken;
		stateModeTransitionRevision.store(impl_->modeRevision, std::memory_order_release);
		draw3ExitSelectionModeRevision.store(impl_->exitRevision, std::memory_order_release);
	}
	{ std::scoped_lock lock(workspaceHandoffMutex); workspaceHandoff = impl_->coordinator; ProjectWorkspaceHandoffLocked(); }
	Inkeys::Drawing::Draw3::ProductHost().ProductBridge().PublishState(impl_->bridge);
}

Inkeys::Testing::WorkspaceSceneScope::operator bool() const noexcept { return impl_ != nullptr; }

bool Inkeys::Testing::WorkspaceSceneScope::Set(WorkspaceScene scene)
{
	if (!impl_ || Inkeys::Drawing::Draw3::ProductRunning() || Inkeys::Window::GetService().Running()) return false;
	const auto target = scene == WorkspaceScene::Whiteboard ? Workspace::Whiteboard :
		scene == WorkspaceScene::Presentation ? Workspace::Presentation : Workspace::Desktop;
	const auto request = RequestWorkspace(target);
	(void)SwitchWorkspaceStateMode(target);
	{
		std::scoped_lock lock(workspaceHandoffMutex);
		// 这是明确无 HWND/Host 的 fixture 布置，不作为真实窗口或帧验证的成功凭据。
		if (workspaceHandoff.pending) (void)workspaceHandoff.Commit(request.revision, true, true);
		ProjectWorkspaceHandoffLocked();
	}
	return true;
}

int RunStateModeProductionTest() noexcept
{
	const char* stage = "startup-isolation";
	try
	{
		using namespace Inkeys::Drawing::Draw3;
		// 此入口只属于独立的早期测试进程；未启动的 owner 自然拒绝 HWND 副作用。
		if (ProductRunning() || Inkeys::Window::GetService().Running()) return 2;
		auto& bridge = ProductHost().ProductBridge();
		const auto require = [](bool passed, const char* check)
		{
			if (!passed) throw check;
		};
		const auto setProbePhase = [](WhiteboardPhase phase)
		{
			// 无窗口工具/焦点用例只布置 canonical fixture；物理完成由下列真实协调 helper 另测。
			std::scoped_lock lock(workspaceHandoffMutex);
			const bool whiteboard = phase == WhiteboardPhase::Entering || phase == WhiteboardPhase::Active;
			const auto target = whiteboard ? Workspace::Whiteboard : CurrentPrimaryWorkspace();
			workspaceHandoff.Request(target);
			if (phase == WhiteboardPhase::Entering || phase == WhiteboardPhase::Exiting)
			{
				workspaceHandoff.pending = true;
				workspaceHandoff.whiteboardInvolved = true;
			}
			else
			{
				workspaceHandoff.committed = target;
				workspaceHandoff.pending = false;
				workspaceHandoff.whiteboardInvolved = whiteboard;
			}
			ProjectWorkspaceHandoffLocked();
		};
		const auto sameState = [](const StateModeClass& a, const StateModeClass& b)
		{
			return a.StateModeSelect == b.StateModeSelect &&
				a.StateModeSelectTarget == b.StateModeSelectTarget &&
				a.StateModeSelectEcho == b.StateModeSelectEcho &&
				a.lastAnnotationMode == b.lastAnnotationMode &&
				a.laserActive == b.laserActive && a.Pen.ModeSelect == b.Pen.ModeSelect &&
				a.Pen.Brush1.width == b.Pen.Brush1.width && a.Pen.Brush1.color == b.Pen.Brush1.color &&
				a.Pen.Highlighter1.width == b.Pen.Highlighter1.width && a.Pen.Highlighter1.color == b.Pen.Highlighter1.color &&
				a.Pen.Laser.width == b.Pen.Laser.width && a.Pen.Laser.color == b.Pen.Laser.color &&
				a.Pen.Brush1.widthPreset == b.Pen.Brush1.widthPreset &&
				a.Pen.Highlighter1.widthPreset == b.Pen.Highlighter1.widthPreset &&
				a.Pen.Laser.widthPreset[0] == b.Pen.Laser.widthPreset[0] &&
				a.Pen.Laser.widthPreset[1] == b.Pen.Laser.widthPreset[1] &&
				a.Pen.Laser.widthPreset[2] == b.Pen.Laser.widthPreset[2] &&
				a.Shape.ModeSelect == b.Shape.ModeSelect &&
				a.Shape.StraightLine1.width == b.Shape.StraightLine1.width && a.Shape.StraightLine1.color == b.Shape.StraightLine1.color &&
				a.Shape.Rectangle1.width == b.Shape.Rectangle1.width && a.Shape.Rectangle1.color == b.Shape.Rectangle1.color;
		};
		const auto sameTool = [](const StateModeClass& a, const StateModeClass& b) {
			return a.StateModeSelect == b.StateModeSelect && a.Pen.ModeSelect == b.Pen.ModeSelect &&
				a.Shape.ModeSelect == b.Shape.ModeSelect && a.laserActive == b.laserActive && a.lastAnnotationMode == b.lastAnnotationMode;
		};
		const auto sameProjection = [](const Bridge::ProductState& a, const Bridge::ProductState& b)
		{
			return a.tool == b.tool && a.colorRgba == b.colorRgba && a.widthDip == b.widthDip &&
				a.shapeTool == b.shapeTool && a.shapeStyle == b.shapeStyle &&
				a.paintDevice == b.paintDevice && a.eraserInputs == b.eraserInputs && a.cursorSettings == b.cursorSettings &&
				a.selectionMode == b.selectionMode && a.autoSaveEnabled == b.autoSaveEnabled &&
				a.crashRecoverInk == b.crashRecoverInk && a.shapeCorrection == b.shapeCorrection &&
				a.lineStraightening == b.lineStraightening && a.dwellCorrection == b.dwellCorrection &&
				a.recognitionPriority == b.recognitionPriority &&
				a.page == b.page && a.hasPage == b.hasPage && a.workspace == b.workspace &&
				a.presentationTarget == b.presentationTarget;
		};
		const auto checkProjection = [&](Bridge::Tool tool)
		{
			const auto snapshot = GetStateModeVersionedSnapshot();
			const auto published = bridge.Snapshot();
			require(published.tool == tool, "bridge-tool");
			require(published.widthDip == GetPenWidthMetrics(snapshot.state).resolvedWidthDip, "bridge-width");
			require(published.colorRgba == ColorRefToRgba(GetPenColor(snapshot.state)), "bridge-color");
			require(published.selectionMode == IsComputerInteractionMode(snapshot.state.StateModeSelect), "bridge-selection");
			require(snapshot.state.StateModeSelect == snapshot.state.StateModeSelectTarget &&
				snapshot.state.StateModeSelect == snapshot.state.StateModeSelectEcho, "mode-projection");
		};

		stage = "workspace-handoff-production";
		{
			for (const auto source : { Workspace::Desktop, Workspace::Presentation, Workspace::Whiteboard })
			for (const auto target : { Workspace::Desktop, Workspace::Presentation, Workspace::Whiteboard })
			{
				WorkspaceHandoff handoff;
				handoff.desired = handoff.committed = source;
				handoff.revision = source == Workspace::Whiteboard ? 3 : 2;
				const auto old = handoff.revision;
				const bool changed = handoff.Request(target);
				require(changed == (source != target), "three-workspace-directed-and-same-target-requests");
				if (!changed) { require(!handoff.pending && handoff.revision == old, "same-target-no-new-handoff"); continue; }
				const auto current = handoff.revision;
				require(handoff.committed == source && handoff.pending && !handoff.Request(target) && handoff.revision == current,
					"pending-keeps-source-and-repeated-request-is-idempotent");
				require(!handoff.Commit(old, true, true) && !handoff.Commit(current, false, true) &&
					!handoff.Commit(current, true, false),
					"old-ack-or-missing-real-owner-receipt-cannot-commit");
				require(handoff.Commit(current, true, true) && handoff.committed == target && !handoff.pending &&
					!handoff.Commit(current, true, true), "complete-once-without-next-input");
			}
			WorkspaceHandoff cancel;
			cancel.Request(Workspace::Whiteboard); const auto entering = cancel.revision;
			cancel.Request(Workspace::Desktop);
			require(cancel.desired == cancel.committed && cancel.pending && cancel.whiteboardInvolved &&
				!cancel.Commit(entering, true, true), "cancel-to-source-retains-old-native-obligation");
			require(cancel.Commit(cancel.revision, true, true), "cancel-retires-only-after-real-completion");
			WorkspaceHandoff view;
			view.Request(Workspace::Whiteboard); view.Commit(view.revision, true, true);
			view.Request(Workspace::Desktop, true); const auto hidden = view.revision;
			require(!(hidden & 1U) && view.Commit(hidden, true, true) && view.committed == Workspace::Desktop &&
				view.committedMinimized && !view.pending, "minimized-whiteboard-returns-to-desktop-with-taskbar-entry");
			view.Request(Workspace::Whiteboard, false);
			require(view.revision != hidden && (view.revision & 1U) && !view.Commit(hidden, true, true) && view.activate,
				"restore-gets-new-view-version-and-rejects-old-hide");
			for (const auto target : { Workspace::Whiteboard, Workspace::Desktop })
			{
				WorkspaceHandoff failed;
				if (target == Workspace::Desktop) { failed.Request(Workspace::Whiteboard); failed.Commit(failed.revision, true, true); }
				failed.Request(target); const auto ticket = failed.revision;
				const auto start = WorkspaceHandoff::Clock::time_point{};
				auto now = start;
				for (unsigned attempt = 0; ; ++attempt)
				{
					require(failed.Ready(now), "entry-and-exit-retry-until-15s-no-progress-budget");
					const bool edge = failed.Fail(ticket, WorkspaceFailureKind::NativeComplete, now);
					if (now - start >= WorkspaceNoProgressBudget)
					{
						require(edge && failed.failed, "category-fails-exactly-at-15s-without-progress");
						break;
					}
					require(!edge && !failed.failed, "category-keeps-retrying-before-15s");
					require(failed.retryAt <= start + WorkspaceNoProgressBudget, "native-backoff-never-exceeds-judgment-deadline");
					if (attempt == 0) require(!failed.Ready(now + std::chrono::milliseconds(249)) &&
						failed.Ready(now + std::chrono::milliseconds(250)), "first-native-backoff-remains-250ms");
					require(!failed.Ready(now + std::chrono::milliseconds(249)), "native-backoff-ignores-early-runtime-wake");
					now += std::chrono::seconds(2);
				}
				require(failed.failed && failed.pending && !failed.Ready(now) && !failed.Commit(ticket, true, true),
					"budget-exhaustion-retains-responsibility-without-repeating-native-show-hide");
				require(!failed.Retry(ticket - 2) && failed.Retry(ticket) && failed.revision != ticket && !failed.failed,
					"only-current-failure-token-retries-as-new-request");
			}
			{
				// Wait 在接近 15 秒时取得进展：需重新连续 15 秒无进展才判死。
				WorkspaceHandoff waiting; waiting.Request(Workspace::Whiteboard); const auto ticket = waiting.revision;
				const auto t0 = WorkspaceHandoff::Clock::time_point{};
				require(!waiting.Fail(ticket, WorkspaceFailureKind::Wait, t0) &&
					!waiting.Fail(ticket, WorkspaceFailureKind::Wait, t0 + std::chrono::seconds(14)), "wait-before-budget-keeps-retrying");
				waiting.NoteProgress(ticket - 2, WorkspaceFailureKind::Wait);
				require(waiting.Fail(ticket, WorkspaceFailureKind::Wait, t0 + std::chrono::seconds(15)) && waiting.failed,
					"stale-progress-token-does-not-reset-wait-clock");
				WorkspaceHandoff progressed; progressed.Request(Workspace::Whiteboard); const auto current = progressed.revision;
				require(!progressed.Fail(current, WorkspaceFailureKind::Wait, t0) &&
					!progressed.Fail(current, WorkspaceFailureKind::Wait, t0 + std::chrono::seconds(14)), "wait-fixture-before-progress");
				progressed.NoteProgress(current, WorkspaceFailureKind::Wait);
				require(!progressed.Fail(current, WorkspaceFailureKind::Wait, t0 + std::chrono::seconds(16)) &&
					!progressed.Fail(current, WorkspaceFailureKind::Wait, t0 + std::chrono::milliseconds(30999)) && !progressed.failed,
					"wait-progress-restarts-full-15s-budget");
				require(progressed.Fail(current, WorkspaceFailureKind::Wait, t0 + std::chrono::seconds(31)) && progressed.failed,
					"wait-fails-after-new-continuous-15s-without-progress");

				// Prepare 进展不清零 Complete：Prepare 成功/Complete 反复失败仍在 15 秒判死，避免无限显示/隐藏。
				WorkspaceHandoff split; split.Request(Workspace::Whiteboard); const auto splitTicket = split.revision;
				bool splitFailed = false;
				for (int second = 0; second <= 16 && !splitFailed; second += 2)
				{
					split.NoteProgress(splitTicket, WorkspaceFailureKind::NativePrepare);
					splitFailed = split.Fail(splitTicket, WorkspaceFailureKind::NativeComplete, t0 + std::chrono::seconds(second));
					require(splitFailed == (second >= 15), "prepare-progress-does-not-reset-complete-budget");
				}
				require(splitFailed && split.failed, "complete-category-fails-at-15s-despite-prepare-progress");

				// 超时只登记一次后卡在 Executing：Exhausted 在 15 秒到期，此时 Fail 直接判死且不推迟 retryAt。
				WorkspaceHandoff stuck; stuck.Request(Workspace::Whiteboard); const auto stuckTicket = stuck.revision;
				require(!stuck.Exhausted(WorkspaceFailureKind::NativePrepare, t0) &&
					!stuck.Fail(stuckTicket, WorkspaceFailureKind::NativePrepare, t0), "executing-timeout-records-once");
				const auto stuckRetryAt = stuck.retryAt;
				require(!stuck.Exhausted(WorkspaceFailureKind::NativePrepare, t0 + std::chrono::milliseconds(14999)) &&
					!stuck.Exhausted(WorkspaceFailureKind::NativeComplete, t0 + std::chrono::seconds(20)),
					"stuck-executing-not-exhausted-before-15s-or-in-other-category");
				require(stuck.Exhausted(WorkspaceFailureKind::NativePrepare, t0 + std::chrono::seconds(15)) &&
					stuck.Fail(stuckTicket, WorkspaceFailureKind::NativePrepare, t0 + std::chrono::seconds(15)) &&
					stuck.failed && stuck.retryAt == stuckRetryAt, "stuck-executing-fails-at-15s");
			}
			WorkspaceHandoff ink; ink.Request(Workspace::Whiteboard); ink.hostGeneration = 7;
			ProductState inkDesired; inkDesired.workspace = Workspace::Whiteboard; inkDesired.revision = 12;
			inkDesired.selectionMode = false; inkDesired.tool = Tool::HardPen;
			HostRuntimeSnapshot inkReady; inkReady.running = true; inkReady.hostGeneration = 7; inkReady.workspace = Workspace::Whiteboard;
			inkReady.selectionMode = false; inkReady.firstFrameReady = true;
			inkReady.committedWidth = 800; inkReady.committedHeight = 600;
			inkReady.appliedProductRevision = 12; inkReady.appliedTool = Tool::HardPen;
			inkReady.requestedOutputRevision = inkReady.readyOutputRevision = 8;
			inkReady.contentRevision = inkReady.presentedContentRevision = 5;
			const RECT inkOutput{0, 0, 800, 600};
			require(WorkspaceTargetReady(ink, inkDesired, inkReady, false, false, inkOutput), "actual-tool-frame-and-host-ready-without-input");
			inkReady.appliedTool = Tool::Pen;
			require(!WorkspaceTargetReady(ink, inkDesired, inkReady, false, false, inkOutput), "bridge-tool-does-not-stand-in-for-owner-applied-tool");
			inkReady.appliedTool = Tool::HardPen; --inkReady.appliedProductRevision;
			require(!WorkspaceTargetReady(ink, inkDesired, inkReady, false, false, inkOutput), "old-applied-product-revision-rejected");
			++inkReady.appliedProductRevision; ++inkReady.hostGeneration;
			require(!WorkspaceTargetReady(ink, inkDesired, inkReady, false, false, inkOutput), "old-host-run-frame-rejected");
			--inkReady.hostGeneration; --inkReady.presentedContentRevision;
			require(!WorkspaceTargetReady(ink, inkDesired, inkReady, false, false, inkOutput), "terminal-contact-content-needs-current-present");
			++inkReady.presentedContentRevision;
			ink.desired = Workspace::Presentation; inkDesired.workspace = inkReady.workspace = Workspace::Presentation;
			auto inkTarget = std::make_shared<Bridge::PresentationTarget>();
			inkTarget->sessionRevision = 2;
			inkTarget->targetRevision = 3;
			inkDesired.presentationTarget = std::move(inkTarget);
			inkReady.presentationReady = Bridge::ReadyIdentityFor(*inkDesired.presentationTarget);
			require(!WorkspaceTargetReady(ink, inkDesired, inkReady, false, false, inkOutput), "ppt-pending-prepares-ui-before-committed-scene");
			inkReady.presentationUiReady = inkReady.presentationReady;
			require(WorkspaceTargetReady(ink, inkDesired, inkReady, false, false, inkOutput), "ppt-real-ui-ready-completes-without-scene-wait-cycle");
			WorkspaceHandoff controls; controls.Request(Workspace::Presentation);
			ProductState desired; desired.workspace = Workspace::Presentation;
			HostRuntimeSnapshot unavailable; unavailable.running = true;
			const RECT output{0, 0, 800, 600};
			require(!WorkspaceTargetReady(controls, desired, unavailable, false, false, output) &&
				WorkspaceTargetReady(controls, desired, unavailable, true, false, output) &&
				!controls.Commit(controls.revision, true, false),
				"basic-control-needs-real-hidden-native-ack-not-nonexistent-inkready");
			unavailable.consumerFatal = true; unavailable.hostGeneration = 1;
			unavailable.recovery.revision = 1;
			unavailable.recovery.workspace = desired.workspace;
			unavailable.recovery.status = CanvasRecoveryStatus::Failed;
			unavailable.recovery.reason = CanvasRecoveryReason::ConsumerFatal;
			require(WorkspaceTargetReady(controls, desired, unavailable, false, true, output), "matching-fatal-may-safe-exit-without-running-frame");
			unavailable.recovery.workspace = Workspace::Whiteboard;
			require(!WorkspaceTargetReady(controls, desired, unavailable, false, true, output), "stale-fault-never-authorizes-safe-exit");
			Inkeys::Business::PptSessionToken controlToken{11, 12, 13, 14, 15, 16, true, true, 17};
			const std::optional preparedControl = controlToken;
			require(WorkspacePrimaryIdentityMatches(controls, desired, preparedControl, controlToken), "basic-control-terminal-identity-matches-current-session");
			auto replacedControl = controlToken; ++replacedControl.localSession;
			require(!WorkspacePrimaryIdentityMatches(controls, desired, preparedControl, replacedControl), "old-basic-control-native-complete-rejects-replaced-session");
			auto endedControl = controlToken; endedControl.active = false;
			require(!WorkspacePrimaryIdentityMatches(controls, desired, preparedControl, endedControl), "old-basic-control-native-complete-rejects-ended-primary");
			WorkspaceHandoff desktopPrimary;
			require(!WorkspacePrimaryIdentityMatches(desktopPrimary, desired, {}, controlToken), "desktop-final-commit-rejects-newly-active-presentation");
			const auto savedCoordinator = ReadWorkspaceHandoff();
			const auto injected = RequestWorkspace(Workspace::Whiteboard);
			int noticeEdges = 0;
			const auto notice = [&](auto token, bool target, bool involved) { require(token == injected.revision && target && involved, "failure-notice-captures-exact-scene"); ++noticeEdges; };
			const auto noticeStart = WorkspaceHandoff::Clock::now();
			for (int second = 0; second <= 16; second += 2)
				FailWorkspaceRequestImpl(injected.revision, WorkspaceFailureKind::Wait, notice, noticeStart + std::chrono::seconds(second));
			require(noticeEdges == 1, "failure-notice-edge-published-once-after-15s-budget");
			for (unsigned i = 0; i != 4; ++i)
				FailWorkspaceRequestImpl(injected.revision, WorkspaceFailureKind::NativeComplete, notice, noticeStart + std::chrono::seconds(30));
			require(noticeEdges == 1, "failure-notice-edge-deduplicates-after-real-failure");
			require(WorkspaceTransitionFailureRevision() == injected.revision &&
				!RetryWorkspaceTransitionIfRevision(injected.revision - 2) && RetryWorkspaceTransitionIfRevision(injected.revision) &&
				WorkspaceTransitionFailureRevision() == 0 && ReadWorkspaceHandoff().pending,
				"settings-business-retry-captures-and-revalidates-visible-failure-token");
			const auto latestShow = ReadWorkspaceHandoff().revision;
			const auto oldActivation = WhiteboardActivationGuard(latestShow);
			NotifyWhiteboardWindowViewRequested(true);
			require(!WorkspaceRequestCurrent(latestShow) && !oldActivation(), "queued-system-min-cancels-old-show-and-activation");
			const auto queuedView = whiteboardNativeRequest.load();
			(void)RequestWorkspace(Workspace::Desktop, true);
			require(!oldActivation(), "old-guard-stays-false-before-native-packet-retirement");
			NotifyWhiteboardWindowViewRequested(false); // 新 epoch 的新包先到，清理旧包不能覆盖它。
			const auto newerView = whiteboardNativeRequest.load();
			RetireNativeWhiteboardRequest(queuedView);
			require(whiteboardNativeRequest.load() == newerView && !oldActivation(), "cas-retirement-preserves-new-packet-and-never-revives-old-guard");
			(void)ConsumeNativeWhiteboardRequests();
			const auto showing = ReadWorkspaceHandoff();
			require(!showing.minimized && whiteboardNativeRequest.load() == 0 && !oldActivation(), "new-view-consumes-without-clearing-before-new-revision");
			NotifyWhiteboardWindowViewRequested(false);
			require(whiteboardNativeRequest.load() == 0 && ReadWorkspaceHandoff().revision == showing.revision, "same-desired-system-view-is-idempotent");
			for (bool initialMinimized : {false, true})
			{
				(void)RequestWorkspace(initialMinimized ? Workspace::Desktop : Workspace::Whiteboard, initialMinimized);
				const auto beforeCancel = ReadWorkspaceHandoff().revision;
				NotifyWhiteboardWindowViewRequested(!initialMinimized);
				NotifyWhiteboardWindowViewRequested(initialMinimized);
				(void)ConsumeNativeWhiteboardRequests();
				require(ReadWorkspaceHandoff().minimized == initialMinimized && ReadWorkspaceHandoff().revision != beforeCancel &&
					!WorkspaceRequestCurrent(beforeCancel), "latest-opposite-system-intent-cancels-unconsumed-min-or-restore");
			}
			(void)RequestWorkspace(Workspace::Whiteboard, false);
			const auto publicCancel = ReadWorkspaceHandoff().revision;
			NotifyWhiteboardWindowViewRequested(true);
			RequestWhiteboardActive(true);
			require(!WorkspaceRequestCurrent(publicCancel) && whiteboardNativeRequest.load() == 0 && !ReadWorkspaceHandoff().minimized,
				"public-same-target-cancel-retires-queued-opposite-before-cas-cleanup");
			const auto publicViewCancel = ReadWorkspaceHandoff().revision;
			NotifyWhiteboardWindowViewRequested(true);
			(void)RequestWhiteboardWindowView(false);
			require(!WorkspaceRequestCurrent(publicViewCancel) && whiteboardNativeRequest.load() == 0, "public-view-cancel-does-not-open-aba-gap");
			const auto shortcutShowing = ReadWorkspaceHandoff().revision;
			RequestWhiteboardFromShortcut();
			require(ReadWorkspaceHandoff().revision == shortcutShowing, "shortcut-visible-whiteboard-is-idempotent");
			(void)RequestWorkspace(Workspace::Desktop, true);
			RequestWhiteboardFromShortcut();
			require(!ReadWorkspaceHandoff().minimized && ReadWorkspaceHandoff().desired == Workspace::Whiteboard,
				"shortcut-restores-same-whiteboard-without-exit");
			NotifyWhiteboardWindowCloseRequested();
			const auto closeIntent = whiteboardNativeRequest.load();
			NotifyWhiteboardWindowViewRequested(false);
			NotifyWhiteboardWindowViewRequested(true);
			require(closeIntent != 0 && whiteboardNativeRequest.load() == closeIntent,
				"queued-close-survives-following-restore-and-minimize");
			(void)ConsumeNativeWhiteboardRequests();
			require(ReadWorkspaceHandoff().desired == Workspace::Desktop, "window-close-only-queues-until-coordinator-accepts");
			RequestWhiteboardFromShortcut();
			require(ReadWorkspaceHandoff().desired == Workspace::Whiteboard, "shortcut-primary-uses-existing-whiteboard-entry");
			(void)RequestWorkspace(Workspace::Desktop);
			NotifyWhiteboardWindowViewRequested(true);
			require(whiteboardNativeRequest.load() == 0, "native-view-callback-rejects-even-primary-epoch");
			{ std::scoped_lock lock(workspaceHandoffMutex); workspaceHandoff = savedCoordinator; ProjectWorkspaceHandoffLocked(); }
			WorkspaceHandoff background; background.Request(Workspace::Whiteboard); background.Commit(background.revision, true, true);
			const auto wbRevision = background.revision;
			require(!background.Request(Workspace::Whiteboard) && background.revision == wbRevision,
				"background-ppt-facts-cannot-retire-active-whiteboard");
		}

		stage = "whiteboard-button-failed-restore-cancel";
		{
			Inkeys::Testing::WorkspaceSceneScope fixture(WorkspaceScene::Whiteboard);
			const auto minimized = RequestWorkspace(Workspace::Desktop, true);
			{ std::scoped_lock lock(stateModeTransitionMutex); require(CommitWorkspaceHandoffLocked(minimized.revision, true, true, false), "button-minimized-fixture"); }
			const auto restoring = RequestWorkspace(Workspace::Whiteboard, false);
			const auto silentNotice = [](auto, bool, bool) {};
			// 注入首败与满 15 秒两次失败，直接到达判死边沿。
			const auto exhaust = [&](std::uint64_t revision)
			{
				const auto failStart = WorkspaceHandoff::Clock::now();
				FailWorkspaceRequestImpl(revision, WorkspaceFailureKind::Wait, silentNotice, failStart);
				FailWorkspaceRequestImpl(revision, WorkspaceFailureKind::Wait, silentNotice, failStart + WorkspaceNoProgressBudget);
			};
			exhaust(restoring.revision);
			int restores = 0, requests = 0, cancels = 0;
			const auto restore = [&] { ++restores; };
			const auto request = [&](bool) { ++requests; };
			const auto cancel = [&](std::uint64_t token) { if (CancelFailedWhiteboardTransitionIfRevision(token)) ++cancels; };
			Inkeys::UI::Bar::DispatchBarWhiteboardButtonAction(true, true, restoring.revision, restore, request, cancel);
			require(cancels == 1 && restores == 0 && requests == 0 && ReadWorkspaceHandoff().desired != Workspace::Whiteboard,
				"failed-restore-button-cancels-exact-ticket-before-physical-min-resume");
			const auto newer = RequestWorkspace(Workspace::Whiteboard, false);
			exhaust(newer.revision);
			cancel(restoring.revision);
			require(cancels == 1 && WorkspaceTransitionFailureRevision() == newer.revision, "stale-button-failure-token-cannot-cancel-new-transition");
			const auto stableMin = RequestWorkspace(Workspace::Desktop, true);
			{ std::scoped_lock lock(stateModeTransitionMutex); require(CommitWorkspaceHandoffLocked(stableMin.revision, true, true, false), "button-stable-minimized-fixture"); }
			Inkeys::UI::Bar::DispatchBarWhiteboardButtonAction(false, true, WorkspaceTransitionFailureRevision(), restore, request, cancel);
			require(restores == 1 && requests == 0 && cancels == 1, "stable-minimized-button-keeps-normal-resume-contract");
		}

		stage = "workspace-protected-commit-tool-owner";
		for (const auto target : {Workspace::Desktop, Workspace::Presentation})
		{
			Inkeys::Testing::WorkspaceSceneScope fixture;
			require(static_cast<bool>(fixture), "safe-commit-fixture-requires-no-host-or-window");
			ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
			require(SetPenWidth(7.0, false), "safe-source-desktop-width-memory");
			(void)SetPenColor(RGB(37, 71, 109), false);
			const auto desktopMemory = GetStateModeSnapshot();
			require(fixture.Set(WorkspaceScene::Whiteboard), "safe-commit-source-whiteboard");
			ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
			require(SetPenWidth(18.0, false), "safe-source-whiteboard-width-memory");
			(void)SetPenColor(RGB(101, 53, 19), false);
			const auto whiteboardMemory = GetStateModeSnapshot();
			if (target == Workspace::Presentation)
			{
				std::scoped_lock lock(stateModeTransitionMutex);
				workspaceStateModes[static_cast<std::size_t>(target)].reset();
			}
			const auto bridgeBefore = bridge.Snapshot();
			const auto runtimeBefore = ProductRuntimeSnapshot();
			const auto request = RequestWorkspace(target);
			HostRuntimeSnapshot fatal;
			fatal.hostGeneration = 1; fatal.consumerFatal = true;
			fatal.recovery = {CanvasRecoveryStatus::Failed, CanvasRecoveryReason::ConsumerFatal,
				bridgeBefore.workspace, {}, 0, false, 7};
			const RECT hiddenOutput{};
			require(WorkspaceTargetReady(request, bridgeBefore, fatal, false, true, hiddenOutput),
				"matching-fatal-token-allows-safe-retirement-without-normal-frame");
			{
				std::scoped_lock lock(stateModeTransitionMutex);
				require(!CommitWorkspaceHandoffLocked(request.revision, true, false, true) &&
					stateModeWorkspace == Workspace::Whiteboard, "missing-native-safety-ack-keeps-source-tool-owner");
				require(CommitWorkspaceHandoffLocked(request.revision, true, true, true),
					"safe-final-commit-moves-real-tool-owner-under-mode-lock");
			}
			const auto after = GetStateModeSnapshot();
			require(stateModeWorkspace == target && !ReadWorkspaceHandoff().pending &&
				ReadWorkspaceHandoff().committed == target, "committed-and-real-tool-owner-match-after-safe-exit");
			require((target == Workspace::Desktop ? sameTool(after, desktopMemory) :
				after.StateModeSelect == StateModeSelectEnum::IdtSelection) &&
				after.StateModeSelectTarget == after.StateModeSelect && after.StateModeSelectEcho == after.StateModeSelect,
				"safe-exit-restores-tool-or-new-target-default-selection");
			const auto sameStyleSlot = [](const auto& actual, const auto& expected)
			{
				return actual.width == expected.width && actual.color == expected.color &&
					actual.widthSelection.source == expected.widthSelection.source &&
					actual.widthSelection.preset == expected.widthSelection.preset &&
					actual.widthSelection.explicitDip == expected.widthSelection.explicitDip;
			};
			// 安全退场恢复工具身份；全局荧光属性不能被旧桌面副本回滚，Brush仍用Primary颜色。
			require(sameStyleSlot(after.Pen.Brush1, desktopMemory.Pen.Brush1) &&
				sameStyleSlot(after.Pen.Highlighter1, whiteboardMemory.Pen.Highlighter1) &&
				sameStyleSlot(after.Pen.Laser, whiteboardMemory.Pen.Laser),
				"safe-exit-projects-current-shared-styles-with-primary-brush-color");
			require(bridge.Snapshot().revision == bridgeBefore.revision && sameProjection(bridge.Snapshot(), bridgeBefore) &&
				ProductRuntimeSnapshot().recovery == runtimeBefore.recovery &&
				ProductRuntimeSnapshot().consumerFatal == runtimeBefore.consumerFatal &&
				ProductRuntimeSnapshot().hostGeneration == runtimeBefore.hostGeneration,
				"pure-safe-commit-preserves-bridge-and-full-host-recovery-identity");
			require(settingOwnerPolicy.Resolve({ SettingOwnerEnvironment::Desktop, 1 }).target ==
				(IsComputerInteractionMode(after.StateModeSelect) ? SettingOwnerTarget::None : SettingOwnerTarget::Drawpad),
				"safe-tool-owner-migration-recomputes-setting-owner-intent-without-window-sync");
			StateModeClass desktop;
			require(TryGetDesktopStateModeSnapshot(desktop) == (target == Workspace::Desktop),
				"safe-desktop-commit-restores-real-save-eligibility");
			ChangeStateModeToPen();
			require(stateModeWorkspace == target, "following-tool-change-belongs-to-returned-workspace");
			require(fixture.Set(WorkspaceScene::Whiteboard) && sameState(GetStateModeSnapshot(), whiteboardMemory),
				"following-target-tool-change-cannot-overwrite-whiteboard-memory");
		}

		stage = "ppt-focus-business";
		require(RunPptFocusProductionTest() == 0, "ppt-focus-business-dispatch");
		{std::scoped_lock lock(whiteboardReturnFocusMutex);whiteboardReturnFocus.Reset();}
		{
			const Inkeys::Business::PptFocusRequest expected{
				{ 1, 2, 3, 4, 5, 6, true, true, 7 }, { 11, 12 } };
			int queued = 0;
			const auto queue = [&](const Inkeys::Business::PptFocusRequest& request)
			{
				require(Inkeys::Business::MatchesPptSession(request.session, expected.session),
					"whiteboard-return-keeps-original-session");
				++queued;
			};
			whiteboardReturnFocus.Begin(expected);
			setProbePhase(WhiteboardPhase::Exiting);
			require(!CompleteWhiteboardReturnFocus(queue) && queued == 0,
				"whiteboard-return-waits-for-inactive");
			setProbePhase(WhiteboardPhase::Inactive);
			require(CompleteWhiteboardReturnFocus(queue) && queued == 1
				&& !CompleteWhiteboardReturnFocus(queue), "whiteboard-return-one-queue");
			auto inactive = expected;
			inactive.session.active = false;
			whiteboardReturnFocus.Begin(inactive);
			require(!CompleteWhiteboardReturnFocus(queue) && queued == 1,
				"whiteboard-return-without-ppt-does-not-queue");
			const Inkeys::Business::PptFocusForeground externalA{ 21, 22 }, externalB{ 31, 32 };
			whiteboardReturnFocus.Begin(expected);
			whiteboardReturnFocus.RebaseAfterWindowTransition(expected.foreground, externalA, false);
			require(!CompleteWhiteboardReturnFocus(queue), "external-foreground-cannot-change-during-return");
			whiteboardReturnFocus.Begin(expected);
			whiteboardReturnFocus.RebaseAfterWindowTransition(expected.foreground, externalA, true);
			whiteboardReturnFocus.RebaseAfterWindowTransition(externalA, externalB, false);
			require(!CompleteWhiteboardReturnFocus(queue), "controlled-hide-cannot-authorize-later-external-switch");
			whiteboardReturnFocus.Begin(expected);
			whiteboardReturnFocus.RebaseAfterWindowTransition(expected.foreground, externalA, true);
			whiteboardReturnFocus.RebaseAfterWindowTransition(externalA, externalA, false);
			require(CompleteWhiteboardReturnFocus(queue) && queued == 2,
				"controlled-hide-with-unchanged-external-foreground-queues-once");
			whiteboardReturnFocus.Begin(expected);
			RequestWhiteboardActive(true);
			RequestWhiteboardActive(false);
			require(!CompleteWhiteboardReturnFocus(queue), "whiteboard-reentry-cancels-old-return");
			setProbePhase(WhiteboardPhase::Inactive);
		}

		stage = "global-styles-and-background-color-scopes";
		{
			Inkeys::Testing::WorkspaceSceneScope fixture(WorkspaceScene::Desktop);
			ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
			require(SetPenWidth(7.375, false) && SetPenColor(RGB(19,29,39), false), "shared-brush-seed");
			fixture.Set(WorkspaceScene::Presentation); ChangeStateModeToShape();
			require(GetPenColor() == RGB(19,29,39) && GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 7.4, "ppt-shape-shares-primary-brush");
			require(SetPenColor(RGB(44,55,66),false) && SetPenWidth(8.625,false), "shape-writes-shared-brush");
			fixture.Set(WorkspaceScene::Desktop); ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
			require(GetPenColor() == RGB(44,55,66) && GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 8.6, "desktop-sees-ppt-shape-edit");
			fixture.Set(WorkspaceScene::Whiteboard); ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
			HostRuntimeSnapshot theme; theme.running = true; theme.workspace = Workspace::Whiteboard;
			theme.whiteboardTheme.backgroundRgb = 0; theme.whiteboardStyle = { 99, 1, 0, 0 }; AcceptWhiteboardStyle(theme);
			require(GetPenColor() == RGB(255,255,255) && BackgroundColorMode == 1, "dark-board-initial-white-and-contrast");
			require(SetPenColor(RGB(120,130,140),false), "dark-board-custom-color");
			const auto darkRevision = StateModeTransitionRevision();
			theme.whiteboardTheme.backgroundRgb = 0xffffff; theme.whiteboardStyle.backgroundRgb = 0xffffff; AcceptWhiteboardStyle(theme);
			require(GetPenColor() == RGB(255,16,0) && BackgroundColorMode == 0 && !SetPenColorIfRevision(RGB(1,2,3),darkRevision,false), "light-board-default-contrast-and-stale-color-rejected");
			require(SetPenColor(RGB(70,80,90),false) && SetPenWidth(9.125,false), "light-board-custom-style");
			theme.whiteboardTheme.backgroundRgb = 0; theme.whiteboardStyle.backgroundRgb = 0; AcceptWhiteboardStyle(theme);
			require(GetPenColor() == RGB(120,130,140), "dark-board-remembers-custom");
			ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
			require(SetPenColor(RGB(6,7,8),false) && SetPenWidth(25.25,false), "global-highlighter-seed");
			ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
			require(SetPenColor(RGB(9,10,11),false) && SetPenWidth(5.75,false), "global-laser-seed");
			fixture.Set(WorkspaceScene::Desktop);
			ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
			require(GetPenColor() == RGB(6,7,8) && GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 25.3, "highlighter-global-without-merging");
			ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
			require(GetPenColor() == RGB(9,10,11) && GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 5.8, "laser-global-without-merging");
			ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
			require(GetPenColor() == RGB(44,55,66) && GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 9.1, "board-width-global-primary-color-isolated");
		}
		stage = "workspace-tool-isolation";
		ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
		require(SetPenWidth(7.0f, false) && SetPenColor(RGB(17, 31, 47), false), "desktop-tool-memory");
		const auto desktopTool = GetStateModeVersionedSnapshot();
		require(SwitchWorkspaceStateMode(Workspace::Whiteboard) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen &&
			GetStateModeSnapshot().Pen.ModeSelect == PenModeSelectEnum::IdtPenSoftPen,
			"first-whiteboard-defaults-to-soft-pen-without-inheriting-desktop-tool");
		require(!ChangeStateModeToPptAnnotation(PptAnnotationTool::Laser, desktopTool.revision) &&
			!ChangeStateModeToPptAnnotation(PptAnnotationTool::Laser, StateModeTransitionRevision()) &&
			!SetPenWidthIfRevision(30.0, desktopTool.revision, false), "whiteboard-rejects-old-tool-and-ppt");
		ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
		require(SetPenWidth(18.0f, false) && SetPenColor(RGB(61, 79, 97), false), "whiteboard-tool-memory");
		const auto whiteboardTool = GetStateModeSnapshot();
		require(SwitchWorkspaceStateMode(Workspace::Desktop) &&
			sameTool(desktopTool.state, GetStateModeSnapshot()), "whiteboard-restores-desktop-tool");
		require(SwitchWorkspaceStateMode(Workspace::Presentation) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection &&
			bridge.Snapshot().workspace == Workspace::Desktop,
			"first-ppt-restores-tool-without-publishing-incomplete-scene");
		ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
		require(SetPenWidth(6.0f, false) && SetPenColor(RGB(113, 131, 149), false), "ppt-tool-memory");
		const auto presentationTool = GetStateModeSnapshot();
		for (int index = 0; index < 16; ++index)
		{
			require(SwitchWorkspaceStateMode(Workspace::Whiteboard) &&
				sameTool(whiteboardTool, GetStateModeSnapshot()), "rapid-reentry-restores-whiteboard");
			const auto revision = StateModeTransitionRevision();
			require(!SwitchWorkspaceStateMode(Workspace::Whiteboard) &&
				StateModeTransitionRevision() == revision, "same-workspace-does-not-resnapshot");
			require(SwitchWorkspaceStateMode(Workspace::Presentation) &&
				sameTool(presentationTool, GetStateModeSnapshot()), "whiteboard-restores-ppt-tool");
		}
		require(SwitchWorkspaceStateMode(Workspace::Whiteboard), "whiteboard-before-background-ppt-end");
		setProbePhase(WhiteboardPhase::Active);
		SyncPrimaryWorkspaceStateMode();
		require(sameTool(whiteboardTool, GetStateModeSnapshot()), "background-ppt-end-preserves-whiteboard-tool");
		setProbePhase(WhiteboardPhase::Exiting);
		require(SwitchWorkspaceStateMode(Workspace::Desktop) &&
			sameTool(desktopTool.state, GetStateModeSnapshot()), "ppt-ended-whiteboard-returns-desktop-tool");
		setProbePhase(WhiteboardPhase::Inactive);
		const auto cancelledEntry = GetStateModeVersionedSnapshot();
		RequestWhiteboardActive(true);
		SyncPrimaryWorkspaceStateMode();
		RequestWhiteboardActive(false);
		require(sameState(cancelledEntry.state, GetStateModeSnapshot()) &&
			StateModeTransitionRevision() == cancelledEntry.revision,
			"cancel-before-whiteboard-entry-preserves-tool");
		setProbePhase(WhiteboardPhase::Inactive);
		// 旧快照只恢复工具偏好，跨屏/设备上下文继续使用当前值。
		auto changedWidthContext = GetPenWidthContext();
		changedWidthContext.effectiveDpi = changedWidthContext.effectiveDpi == 144.0 ? 192.0 : 144.0;
		require(ApplyPenWidthContext(changedWidthContext) &&
			SwitchWorkspaceStateMode(Workspace::Whiteboard) &&
			Inkeys::Business::PenWidth::EquivalentContext(GetPenWidthContext(), changedWidthContext),
			"whiteboard-restore-keeps-current-display");
		require(SwitchWorkspaceStateMode(Workspace::Desktop) &&
			Inkeys::Business::PenWidth::EquivalentContext(GetPenWidthContext(), changedWidthContext) &&
			GetPenWidth() == 7.0f, "desktop-restore-keeps-width-selection-and-current-display");
		ChangeStateModeToSelection();
		require(SwitchWorkspaceStateMode(Workspace::Presentation), "ppt-before-exit");
		const auto beforeExit = GetStateModeSnapshot();
		require(CompletePresentationExitStateMode(StateModeTransitionRevision()) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection &&
			ExitSelectionHandoffPending() && bridge.Snapshot().workspace == Workspace::Desktop &&
			bridge.Snapshot().selectionMode, "ppt-exit-keeps-selection-surface-handoff");
		require(SwitchWorkspaceStateMode(Workspace::Presentation) &&
			sameState(beforeExit, GetStateModeSnapshot()), "ppt-exit-retains-presentation-tool");
		const auto staleExit = StateModeTransitionRevision();
		ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
		const auto newPresentationTool = GetStateModeSnapshot();
		require(!CompletePresentationExitStateMode(staleExit) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection &&
			bridge.Snapshot().workspace == Workspace::Desktop,
			"old-exit-restores-desktop-without-selection-write");
		ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
		const auto newDesktopTool = GetStateModeVersionedSnapshot();
		require(!CompletePresentationExitStateMode(staleExit) &&
			sameState(newDesktopTool.state, GetStateModeSnapshot()) &&
			StateModeTransitionRevision() == newDesktopTool.revision, "old-exit-preserves-new-desktop-tool");
		require(SwitchWorkspaceStateMode(Workspace::Presentation) &&
			sameState(newPresentationTool, GetStateModeSnapshot()), "old-exit-keeps-new-ppt-tool");
		require(SwitchWorkspaceStateMode(Workspace::Whiteboard), "whiteboard-before-exit-callback");
		setProbePhase(WhiteboardPhase::Active);
		const auto protectedWhiteboard = GetStateModeVersionedSnapshot();
		require(!CompletePresentationExitStateMode(protectedWhiteboard.revision) &&
			sameState(protectedWhiteboard.state, GetStateModeSnapshot()) &&
			StateModeTransitionRevision() == protectedWhiteboard.revision, "ppt-exit-preserves-whiteboard-transaction");
		setProbePhase(WhiteboardPhase::Inactive);
		require(SwitchWorkspaceStateMode(Workspace::Desktop), "restore-desktop-after-exit-tests");

		stage = "workspace-publication-race";
		for (const auto phase : { WhiteboardPhase::Entering, WhiteboardPhase::Active, WhiteboardPhase::Exiting })
		{
			require(SwitchWorkspaceStateMode(Workspace::Presentation), "presentation-before-publish-race");
			const bool staleWhiteboard = WhiteboardTransactionActive();
			const auto staleSceneEpoch = PptSceneWorkspaceEpoch();
			const auto exitRevision = StateModeTransitionRevision();
			Bridge::PresentationTarget target{};
			target.key.bytes[0] = 1;
			target.sourceIdentity = "process-local:workspace-publication-test";
			target.totalPages = 1;
			require(bridge.PublishPresentationTarget(target).has_value(), "seed-presentation-before-clear");
			(void)PublishPrimaryPresentationTarget(nullptr);
			require(bridge.Snapshot().workspace == Workspace::Presentation &&
				!bridge.Snapshot().presentationTarget && !bridge.Snapshot().hasPage,
				"primary-presentation-clear-remains-available");
			RequestWhiteboardActive(true);
			require(!staleWhiteboard && SwitchWorkspaceStateMode(Workspace::Whiteboard),
				"whiteboard-after-ppt-snapshot");
			setProbePhase(phase);
			if (phase == WhiteboardPhase::Exiting) RequestWhiteboardActive(false);
			const auto protectedState = GetStateModeVersionedSnapshot();
			const auto protectedBridge = bridge.Snapshot();
			bool selected = false;
			// 模拟 PPT 已读到非白板快照，发布前另一线程完成了白板切换。
			std::thread pending([&]
			{
				if (staleWhiteboard) return;
				SyncPrimaryWorkspaceStateMode(staleSceneEpoch);
				(void)PublishPrimaryPresentationTarget(nullptr, staleSceneEpoch);
				(void)PublishPrimaryPresentationTarget(&target, staleSceneEpoch);
				selected = CompletePresentationExitStateMode(exitRevision, staleSceneEpoch);
			});
			pending.join();
			require(!selected && sameState(protectedState.state, GetStateModeSnapshot()) &&
				StateModeTransitionRevision() == protectedState.revision &&
				protectedBridge.workspace == Workspace::Whiteboard &&
				bridge.Snapshot().revision == protectedBridge.revision,
				"stale-ppt-publish-cannot-overwrite-whiteboard");
			RequestWhiteboardActive(false);
			setProbePhase(WhiteboardPhase::Inactive);
			require(SwitchWorkspaceStateMode(Workspace::Desktop), "restore-desktop-after-publish-race");
		}

		stage = "workspace-global-memory-isolation";
		{
			// 独立临时根覆盖真实 SetMemory 调用；异常退出也必须恢复路径并回收本次目录。
			struct MemoryScope
			{
				std::wstring savedPath = globalPath;
				std::filesystem::path directory;
				StateModeClass savedState = GetStateModeSnapshot();
				Workspace savedWorkspace = stateModeWorkspace;
				decltype(workspaceStateModes) savedWorkspaces = workspaceStateModes;
				StateModeClass savedStyles = sharedStyleState;
				decltype(brushColors) savedColors = brushColors;
				~MemoryScope()
				{
					globalPath = savedPath;
					{
						std::scoped_lock lock(stateModeTransitionMutex);
						stateMode = savedState;
						stateModeWorkspace = savedWorkspace;
						workspaceStateModes = savedWorkspaces;
						sharedStyleState = savedStyles; brushColors = savedColors;
					}
					if (!directory.empty())
					{
						std::error_code error;
						std::filesystem::remove_all(directory, error);
					}
				}
			} memoryScope;
			const auto temporary = std::filesystem::temp_directory_path() /
				(L"InkeysWorkspaceMemoryTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
			require(std::filesystem::create_directory(temporary), "create-private-memory-root");
			memoryScope.directory = temporary;
			globalPath = temporary.wstring();
			const auto memory = temporary / L"Inkeys" / L"Memory" / L"memory.json";
			std::filesystem::create_directories(memory.parent_path());
			require(Inkeys::PptSettings::WriteAtomically(memory, "{}"), "seed-private-memory");
			const auto readMemory = [&]
			{
				std::ifstream input(memory, std::ios::binary);
				require(input.is_open(), "read-private-memory");
				return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
			};
			StateModeClass desktopSnapshot;
			require(TryGetDesktopStateModeSnapshot(desktopSnapshot) && SetMemory(), "desktop-memory-write");
			const auto desktopMemory = readMemory();
			for (const auto workspace : { Workspace::Whiteboard, Workspace::Presentation })
			{
				require(SwitchWorkspaceStateMode(workspace), "enter-private-memory-workspace");
				ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
				require(!TryGetDesktopStateModeSnapshot(desktopSnapshot) &&
					SetPenColor(RGB(201, 102, 53), false) && SetPenWidth(21.0, false) && SetMemory() &&
					readMemory() == desktopMemory, "non-desktop-global-memory-unchanged");
			}
			require(SwitchWorkspaceStateMode(Workspace::Desktop) &&
				SetPenColor(RGB(202, 103, 54)) && readMemory() != desktopMemory, "desktop-memory-still-updates");
		}

		stage = "cross-entry-equivalence";
		ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
		require(SetPenWidth(7.0f, false) && SetPenColor(RGB(17, 31, 47), false), "seed-soft-memory");
		ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
		require(SetPenWidth(15.0f, false) && SetPenColor(RGB(61, 79, 97), false), "seed-highlighter-memory");
		ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
		require(SetPenWidth(6.0f, false) && SetPenColor(RGB(113, 131, 149), false), "seed-laser-memory");
		struct EquivalentEntry
		{
			PenToolSelectionEnum pen;
			PptAnnotationTool ppt;
			Bridge::Tool tool;
		};
		const EquivalentEntry entries[]{
			{ PenToolSelectionEnum::SoftPen, PptAnnotationTool::Pen, Bridge::Tool::Pen },
			{ PenToolSelectionEnum::Highlighter, PptAnnotationTool::Highlighter, Bridge::Tool::Highlighter },
			{ PenToolSelectionEnum::Laser, PptAnnotationTool::Laser, Bridge::Tool::Laser },
		};
		for (const auto& entry : entries)
		{
			// Laser 保留最后普通笔记忆；两条入口从相同 Highlighter 记忆出发。
			ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
			ChangeStateModeToSelection();
			const auto revision = StateModeTransitionRevision();
			require(ChangeStateModeToPenTool(entry.pen), "pen-entry-accepted");
			require(StateModeTransitionRevision() == revision + 1, "pen-entry-revision");
			const auto direct = GetStateModeSnapshot();
			const auto directBridge = bridge.Snapshot();
			checkProjection(entry.tool);
			ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter);
			ChangeStateModeToSelection();
			const auto pptRevision = StateModeTransitionRevision();
			require(ChangeStateModeToPptAnnotation(entry.ppt, pptRevision), "ppt-entry-accepted");
			require(StateModeTransitionRevision() == pptRevision + 1, "ppt-entry-revision");
			require(sameState(direct, GetStateModeSnapshot()) &&
				sameProjection(directBridge, bridge.Snapshot()), "cross-entry-equivalence");
		}

		stage = "repeated-intent-and-rapid-switch";
		const PenToolSelectionEnum tools[]{ PenToolSelectionEnum::SoftPen,
			PenToolSelectionEnum::HardPen, PenToolSelectionEnum::Highlighter, PenToolSelectionEnum::Laser };
		const Bridge::Tool projectedTools[]{ Bridge::Tool::Pen, Bridge::Tool::HardPen,
			Bridge::Tool::Highlighter, Bridge::Tool::Laser };
		for (int index = 0; index < 32; ++index)
		{
			const int slot = index % 4;
			const auto before = StateModeTransitionRevision();
			require(ChangeStateModeToPenTool(tools[slot]), "rapid-tool-accepted");
			require(StateModeTransitionRevision() == before + 1, "rapid-tool-revision");
			checkProjection(projectedTools[slot]);
			const auto stable = GetStateModeVersionedSnapshot();
			const auto stableBridge = bridge.Snapshot();
			require(!ChangeStateModeToPenTool(tools[slot]), "repeated-tool-no-visual-change");
			require(StateModeTransitionRevision() == stable.revision + 1 &&
				sameState(stable.state, GetStateModeSnapshot()), "repeated-intent-revision");
			require(bridge.Snapshot().revision == stableBridge.revision &&
				sameProjection(stableBridge, bridge.Snapshot()), "repeated-tool-no-bridge-publication");
			require(!ChangeStateModeToPptAnnotation(PptAnnotationTool::Pen, stable.revision), "repeated-intent-rejects-old-ppt");
		}

		stage = "late-callback-rejection";
		ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
		const auto old = GetStateModeVersionedSnapshot();
		std::mutex gateMutex;
		std::condition_variable gate;
		bool release = false;
		bool rejected = false;
		// 确定性排队旧回调，再提交新选择；不靠 Sleep 猜测线程交错。
		std::thread late([&]
		{
			std::unique_lock lock(gateMutex);
			gate.wait(lock, [&] { return release; });
			lock.unlock();
			const bool width = SetPenWidthIfRevision(99.0f, old.revision, false);
			const bool shape = SetShapeModeSelectIfRevision(ShapeModeSelectEnum::IdtShapeRectangle1, old.revision);
			const bool selection = ChangeStateModeToSelectionIfRevision(old.revision);
			const bool ppt = ChangeStateModeToPptAnnotation(PptAnnotationTool::Highlighter, old.revision);
			rejected = !width && !shape && !selection && !ppt;
		});
		ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
		const auto current = GetStateModeVersionedSnapshot();
		const auto currentBridge = bridge.Snapshot();
		{
			std::scoped_lock lock(gateMutex);
			release = true;
		}
		gate.notify_one();
		late.join();
		require(rejected && current.revision == StateModeTransitionRevision() &&
			sameState(current.state, GetStateModeSnapshot()) &&
			currentBridge.revision == bridge.Snapshot().revision &&
			sameProjection(currentBridge, bridge.Snapshot()), "late-callbacks-preserve-new-state");
		require(old.state.Pen.ModeSelect == PenModeSelectEnum::IdtPenSoftPen &&
			current.state.Pen.ModeSelect == PenModeSelectEnum::IdtPenHardPen, "value-snapshot-remains-frozen");

		stage = "valid-revision-and-slot-isolation";
		require(SetPenWidthIfRevision(11.0f, current.revision, false), "valid-width-accepted");
		const auto widths = GetStateModeSnapshot();
		require(widths.Pen.Brush1.width == 11.0f && widths.Pen.Highlighter1.width == 15.0f &&
			widths.Pen.Laser.width == 6.0f, "valid-width-only-target-slot");
		checkProjection(Bridge::Tool::HardPen);
		ChangeStateModeToShape();
		require(SetShapeModeSelectIfRevision(ShapeModeSelectEnum::IdtShapeRectangle1,
			StateModeTransitionRevision()), "valid-shape-accepted");
		const auto rectangle = GetStateModeVersionedSnapshot();
		require(SetPenWidthIfRevision(13.0f, rectangle.revision, false), "valid-shape-width-accepted");
		require(GetStateModeSnapshot().Shape.Rectangle1.width == 13.0f &&
			GetStateModeSnapshot().Shape.StraightLine1.width == 13.0f && GetStateModeSnapshot().Pen.Brush1.width == 13.0f,
			"shape-width-only-target-slot");
		checkProjection(Bridge::Tool::OutlineRectangle);
		const auto shapeRevision = StateModeTransitionRevision();
		const auto shapeBridgeRevision = bridge.Snapshot().revision;
		require(!SetShapeModeSelectIfRevision(ShapeModeSelectEnum::IdtShapeRectangle1,
			shapeRevision) && StateModeTransitionRevision() == shapeRevision + 1 &&
			bridge.Snapshot().revision == shapeBridgeRevision, "repeated-shape-intent-no-publication");
		require(ChangeStateModeToSelectionIfRevision(StateModeTransitionRevision()), "valid-selection-accepted");
		checkProjection(Bridge::Tool::Pen);

		stage = "shape-finish-restores-entry-tool";
		ChangeStateModeToSelection(); ChangeStateModeToShape();
		const auto shapeEntry = Inkeys::Drawing::Draw3::ShapeToolEntryEpoch().load();
		ChangeStateModeToShape(); // 重开几何属性不覆盖来源。
		require(RestoreToolAfterShapeEditing(static_cast<std::uint8_t>(stateModeWorkspace),shapeEntry) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,"shape-finish-restores-selection");
		ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen); ChangeStateModeToShape();
		const auto nextShapeEntry = Inkeys::Drawing::Draw3::ShapeToolEntryEpoch().load();
		require(!RestoreToolAfterShapeEditing(static_cast<std::uint8_t>(stateModeWorkspace),shapeEntry),"old-shape-finish-does-not-restore-new-entry");
		require(RestoreToolAfterShapeEditing(static_cast<std::uint8_t>(stateModeWorkspace),nextShapeEntry) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen && GetStateModeSnapshot().Pen.ModeSelect == PenModeSelectEnum::IdtPenHardPen,
			"shape-finish-retains-original-pen-subtype");

		stage = "laser-memory-and-top-level-mode";
		ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
		ChangeStateModeToEraser();
		require(GetStateModeSnapshot().laserActive && !IsLaserToolActive(), "eraser-overrides-laser-memory");
		checkProjection(Bridge::Tool::ConfiguredEraser);
		ChangeStateModeToShape();
		checkProjection(Bridge::Tool::OutlineRectangle);
		ChangeStateModeToSelection();
		checkProjection(Bridge::Tool::Pen);
		ChangeStateModeToPen();
		require(IsLaserToolActive(), "pen-restores-laser-memory");
		checkProjection(Bridge::Tool::Laser);
		stage = "select-and-clickthrough-modes";
		require(GetSelectAndClickThroughMode() == 0 && !ChangeStateModeToClickThrough() &&
			!ToggleClickThroughFromButton(), "combined-default-no-clickthrough");
		ChangeStateModeToSelection();
		const auto beforeSeparate = bridge.Snapshot();
		require(SetSelectAndClickThroughModeImpl(1, [] { return true; }) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtClickThrough,
			"separate-maps-retained-selection");
		require(bridge.Snapshot().selectionMode && sameProjection(beforeSeparate, bridge.Snapshot()),
			"mode-mapping-preserves-bridge-and-ink");
		const auto repeated = GetStateModeVersionedSnapshot();
		require(!ChangeStateModeToClickThrough() && StateModeTransitionRevision() == repeated.revision &&
			!SetSelectAndClickThroughMode(1), "explicit-clickthrough-and-mode-remain-idempotent");
		require(SetSelectAndClickThroughMode(0) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,
			"combined-restores-selection");
		require(SetSelectAndClickThroughModeImpl(1, [] { return false; }) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,
			"separate-empty-selection-remains-selection");
		stage = "mode-switch-content-after-lock-wait";
		const auto checkQueuedContent = [&](bool before, bool after)
		{
			SetSelectAndClickThroughMode(0);
			ChangeStateModeToSelection();
			const auto initial = GetStateModeVersionedSnapshot();
			const auto initialBridge = bridge.Snapshot();
			std::atomic_bool content = before;
			std::mutex queueMutex;
			std::condition_variable queueReady;
			bool queued = false;
			bool accepted = false;
			bool sampledContent = before;
			int sampledMode = -1;
			int readCount = 0;
			std::unique_lock modeLock(stateModeTransitionMutex);
			std::thread pending([&]
			{
				{
					std::scoped_lock queueLock(queueMutex);
					queued = true;
				}
				queueReady.notify_one();
				accepted = SetSelectAndClickThroughModeImpl(1, [&]
				{
					++readCount;
					sampledMode = GetSelectAndClickThroughMode();
					sampledContent = content.load(std::memory_order_acquire);
					return sampledContent;
				});
			});
			{
				std::unique_lock queueLock(queueMutex);
				queueReady.wait(queueLock, [&] { return queued; });
			}
			// 模拟 Host 不持模式锁的内容发布；设置请求只能在解锁后读取新值。
			content.store(after, std::memory_order_release);
			modeLock.unlock();
			pending.join();
			require(accepted && readCount == 1 && sampledContent == after && sampledMode == 1,
				"queued-mode-switch-samples-current-content-in-transaction");
			require(StateModeTransitionRevision() == initial.revision + 1 &&
				GetStateModeSnapshot().StateModeSelect == (after ?
					StateModeSelectEnum::IdtClickThrough : StateModeSelectEnum::IdtSelection) &&
				sameProjection(initialBridge, bridge.Snapshot()), "queued-mode-switch-maps-latest-content");
			require(!SetSelectAndClickThroughModeImpl(1, [&] { ++readCount; return before; }) &&
				readCount == 1, "unchanged-mode-does-not-sample-content");
		};
		checkQueuedContent(true, false);
		checkQueuedContent(false, true);
		// 真实公开入口仍读取未启动 Host 的空页；不为测试启动画布或写配置。
		require(SetSelectAndClickThroughMode(0) && SetSelectAndClickThroughMode(1) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,
			"public-mode-switch-samples-empty-host");
		{
			// 放大 API 不可用：按钮与快捷键都不生效，工具状态与版本不变。快捷键从批注模式、按钮从穿透模式验证，
			// 这两处本来都会改变状态，能分别证明入口级拒绝（而非靠 Toggle 内部兜底）。
			Inkeys::UI::Freeze::SetSupported(false);
			ChangeStateModeToEraser();
			const auto unsupportedAnnotation = GetStateModeVersionedSnapshot();
			require(!ToggleFreezeForShortcutIfRevision(unsupportedAnnotation.revision) && !Inkeys::UI::Freeze::IsActive() &&
				StateModeTransitionRevision() == unsupportedAnnotation.revision &&
				GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtEraser,
				"freeze-unsupported-rejects-shortcut-from-annotation");
			require(ChangeStateModeToClickThrough(), "freeze-unsupported-enters-clickthrough");
			const auto unsupportedClickThrough = GetStateModeVersionedSnapshot();
			require(!ToggleFreezeFromButton() && !Inkeys::UI::Freeze::IsActive() &&
				StateModeTransitionRevision() == unsupportedClickThrough.revision &&
				GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtClickThrough,
				"freeze-unsupported-button-keeps-clickthrough-mode-and-revision");
			Inkeys::UI::Freeze::Toggle();
			require(!Inkeys::UI::Freeze::IsActive(), "freeze-unsupported-toggle-cannot-activate");
			require(ChangeStateModeToSelection() &&
				GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection, "freeze-unsupported-restores-selection");
			// 自检进程不创建放大镜窗口，以下用例按“支持”验证原有状态机。
			Inkeys::UI::Freeze::SetSupported(true);
		}
		const StateModeSelectEnum rememberedTools[]{StateModeSelectEnum::IdtPen,
			StateModeSelectEnum::IdtShape, StateModeSelectEnum::IdtEraser};
		for (const auto tool : rememberedTools)
		{
			if (tool == StateModeSelectEnum::IdtPen) ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
			else if (tool == StateModeSelectEnum::IdtShape) ChangeStateModeToShape();
			else ChangeStateModeToEraser();
			const auto annotation = GetStateModeSnapshot();
			ToggleFreezeFromButton();
			require(Inkeys::UI::Freeze::IsActive() && ChangeStateModeToClickThrough() &&
				!Inkeys::UI::Freeze::IsActive() && bridge.Snapshot().selectionMode,
				"clickthrough-cancels-freeze-for-all-tools");
			ToggleFreezeFromButton();
			require(Inkeys::UI::Freeze::IsActive() && sameState(annotation, GetStateModeSnapshot()) &&
				!bridge.Snapshot().selectionMode, "freeze-restores-tool-and-all-attributes");
			ToggleFreezeFromButton();
			require(!Inkeys::UI::Freeze::IsActive(), "freeze-second-click-deactivates");

			const auto annotationVersion = GetStateModeVersionedSnapshot();
			const auto annotationBridge = bridge.Snapshot();
			const auto runtimeBefore = ProductRuntimeSnapshot();
			Bridge::Command historyCommand;
			require(!bridge.TryConsume(historyCommand) &&
				bridge.Publish(Bridge::CommandType::Undo) == Bridge::CommandResult::Accepted &&
				bridge.Publish(Bridge::CommandType::Redo) == Bridge::CommandResult::Accepted,
				"seed-history-fifo-before-clickthrough-toggle");
			ToggleFreezeFromButton();
			require(ToggleClickThroughFromButton() &&
				StateModeTransitionRevision() == annotationVersion.revision + 1 &&
				GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtClickThrough &&
				bridge.Snapshot().selectionMode && !Inkeys::UI::Freeze::IsActive(),
				"button-enters-clickthrough-and-cancels-freeze");
			const auto clickthroughVersion = GetStateModeVersionedSnapshot();
			const auto clickthroughBridge = bridge.Snapshot();
			require(!ChangeStateModeToClickThrough() &&
				StateModeTransitionRevision() == clickthroughVersion.revision &&
				bridge.Snapshot().revision == clickthroughBridge.revision,
				"explicit-entry-does-not-toggle-selected-clickthrough");
			require(ToggleClickThroughFromButton() &&
				StateModeTransitionRevision() == clickthroughVersion.revision + 1 &&
				sameState(annotation, GetStateModeSnapshot()) &&
				sameProjection(annotationBridge, bridge.Snapshot()) &&
				!bridge.Snapshot().selectionMode && !Inkeys::UI::Freeze::IsActive(),
				"button-exits-to-remembered-tool-and-all-attributes-without-freeze");
			require(!ChangeStateModeToSelectionIfRevision(clickthroughVersion.revision) &&
				!ChangeStateModeToPptAnnotation(PptAnnotationTool::Pen, annotationVersion.revision),
				"toggle-rejects-old-selection-and-ppt-callbacks");
			require(ToggleClickThroughFromButton() && bridge.Snapshot().selectionMode &&
				ToggleClickThroughFromButton() && sameState(annotation, GetStateModeSnapshot()) &&
				sameProjection(annotationBridge, bridge.Snapshot()) && !Inkeys::UI::Freeze::IsActive(),
				"button-reenters-and-exits-same-remembered-tool");
			const auto runtimeAfter = ProductRuntimeSnapshot();
			require(runtimeBefore.currentPageHasContent == runtimeAfter.currentPageHasContent &&
				runtimeBefore.canUndo == runtimeAfter.canUndo && runtimeBefore.canRedo == runtimeAfter.canRedo &&
				runtimeBefore.contentRevision == runtimeAfter.contentRevision &&
				bridge.TryConsume(historyCommand) && historyCommand.type == Bridge::CommandType::Undo &&
				bridge.TryConsume(historyCommand) && historyCommand.type == Bridge::CommandType::Redo &&
				!bridge.TryConsume(historyCommand), "toggle-preserves-content-and-history-fifo-without-clear");
		}
		stage = "shortcut-conditional-roundtrip";
		for (int style = 0; style < 2; ++style)
		{
			(void)SetSelectAndClickThroughMode(style);
			for (const auto tool : rememberedTools)
			{
				if (tool == StateModeSelectEnum::IdtPen) ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
				else if (tool == StateModeSelectEnum::IdtShape) ChangeStateModeToShape();
				else ChangeStateModeToEraser();
				const auto annotation = GetStateModeVersionedSnapshot();
				const auto exitMarker = draw3ExitSelectionModeRevision.load(std::memory_order_acquire);
				require(ToggleFreezeForShortcutIfRevision(annotation.revision), "shortcut-freeze-annotation");
				const auto freeze = Inkeys::UI::Freeze::Snapshot();
				require(freeze.active && ChangeStateModeForShortcutIfRevision(false,
					annotation.revision, freeze.revision) && !Inkeys::UI::Freeze::IsActive() &&
					GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,
					"shortcut-selection-turns-off-captured-freeze");
				require(draw3ExitSelectionModeRevision.load(std::memory_order_acquire) == exitMarker,
					"shortcut-selection-is-not-ppt-exit-marker");
				require(!ToggleFreezeForShortcutIfRevision(StateModeTransitionRevision()),
					"shortcut-freeze-refuses-selection");
				require(ChangeStateModeForShortcutIfRevision(true, StateModeTransitionRevision(),
					Inkeys::UI::Freeze::Snapshot().revision) && sameState(annotation.state, GetStateModeSnapshot()) &&
					!Inkeys::UI::Freeze::IsActive(), "shortcut-restores-all-tool-attributes-without-freeze");
				require(!ChangeStateModeForShortcutIfRevision(false, annotation.revision, freeze.revision),
					"shortcut-rejects-stale-mode");
				const auto capturedFreeze = Inkeys::UI::Freeze::Snapshot();
				require(ToggleFreezeForShortcutIfRevision(StateModeTransitionRevision()), "shortcut-new-freeze");
				require(ChangeStateModeForShortcutIfRevision(false, StateModeTransitionRevision(), capturedFreeze.revision) &&
					Inkeys::UI::Freeze::IsActive(), "shortcut-old-freeze-ticket-preserves-new-intent");
				(void)Inkeys::UI::Freeze::DeactivateIfRevision(Inkeys::UI::Freeze::Snapshot().revision);
			}
		}
		require(Inkeys::UI::Bar::RunKeyboardShortcutBusinessProductionTest() == 0, "shortcut-business-owner");
		stage = "shortcut-whiteboard";
		{
			// 稳定白板与主栏按钮一致允许往返；进入/退出过渡仍拒绝。
			setProbePhase(WhiteboardPhase::Active);
			require(WhiteboardTransactionActive() && !WhiteboardSwitching(), "stable-whiteboard-is-not-switching");
			ChangeStateModeToPen();
			auto board = GetStateModeVersionedSnapshot();
			require(ChangeStateModeForShortcutIfRevision(false, board.revision, Inkeys::UI::Freeze::Snapshot().revision)
				&& GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,
				"stable-whiteboard-shortcut-selects");
			require(ChangeStateModeForShortcutIfRevision(true, StateModeTransitionRevision(),
				Inkeys::UI::Freeze::Snapshot().revision)
				&& GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen,
				"stable-whiteboard-shortcut-restores");
			require(Inkeys::UI::Bar::RunKeyboardShortcutWhiteboardProductionTest() == 0, "shortcut-whiteboard-owner");
			for (const auto phase : { WhiteboardPhase::Entering, WhiteboardPhase::Exiting })
			{
				setProbePhase(phase);
				board = GetStateModeVersionedSnapshot();
				require(WhiteboardSwitching() && !ChangeStateModeForShortcutIfRevision(false, board.revision,
					Inkeys::UI::Freeze::Snapshot().revision) && StateModeTransitionRevision() == board.revision,
					"whiteboard-transition-rejects-shortcut");
			}
			setProbePhase(WhiteboardPhase::Inactive);
			require(!WhiteboardSwitching(), "inactive-whiteboard-is-not-switching");
		}
		(void)SetSelectAndClickThroughMode(1);
		Inkeys::UI::Freeze::SetPresentationActive(true);
		require(ChangeStateModeToClickThrough(), "ppt-clickthrough-still-available");
		const auto pptClickthrough = GetStateModeVersionedSnapshot();
		require(!ToggleFreezeFromButton(), "ppt-freeze-unavailable-rejects-button-feedback");
		require(StateModeTransitionRevision() == pptClickthrough.revision &&
			!Inkeys::UI::Freeze::IsActive(), "ppt-freeze-unavailable-no-tool-change");
		require(ToggleClickThroughFromButton() && !bridge.Snapshot().selectionMode &&
			!Inkeys::UI::Freeze::IsActive() && ToggleClickThroughFromButton(),
			"ppt-clickthrough-button-exits-and-reenters-with-freeze-unavailable");
		Inkeys::UI::Freeze::SetPresentationActive(false);
		RequestWhiteboardActive(true);
		ChangeStateModeToPen();
		// 功能关闭时真实请求会被拒绝，不能把不存在的白板事务当作穿透门禁。
		if (IsWhiteboardFeatureEnabled())
			require(WhiteboardRequested() && !ChangeStateModeToClickThrough() && !ToggleClickThroughFromButton(),
				"whiteboard-request-rejects-clickthrough");
		else
			require(!WhiteboardRequested() && !WhiteboardTransactionActive() && ChangeStateModeToClickThrough(),
				"closed-whiteboard-gate-preserves-desktop-clickthrough");
		RequestWhiteboardActive(false);
		setProbePhase(WhiteboardPhase::Inactive);
		ChangeStateModeToClickThrough();
		const auto clearRejected = GetStateModeVersionedSnapshot();
		require(!ChangeStateModeToSelectionFromButtonImpl(true, [] { return Bridge::CommandResult::QueueFull; }) &&
			StateModeTransitionRevision() == clearRejected.revision &&
			sameState(clearRejected.state, GetStateModeSnapshot()), "selection-clear-rejection-preserves-tool");
		Bridge::Command queued;
		while (bridge.TryConsume(queued)) {}
		require(ChangeStateModeToSelectionFromButtonImpl(true, [&] { return bridge.Publish(Bridge::CommandType::Clear); }) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection &&
			bridge.TryConsume(queued) && queued.type == Bridge::CommandType::Clear &&
			!bridge.TryConsume(queued), "selection-clear-accepted-one-fifo-command");
		ChangeStateModeToPen();
		require(!ChangeStateModeToSelectionFromButtonImpl(true, []
			{
				ChangeStateModeToShape();
				return Bridge::CommandResult::Accepted;
			}) && GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtShape,
			"selection-clear-late-result-preserves-new-tool");
		require(ChangeStateModeToSelectionFromButtonImpl(false, [] { return Bridge::CommandResult::NotRunning; }),
			"empty-selection-does-not-publish-clear");
		require(SetSelectAndClickThroughMode(0), "restore-default-mode");
		stage = "plugin-annotation-entry-policy";
		{
			// 插件策略开关 annotation.enter：逐个入口确认“只能保持或退到选择、穿透，不能变成另一个批注工具”。
			auto& policy = Inkeys::Plugin::GlobalPolicyCenter();
			constexpr std::string_view owner = "selftest.policy";
			struct PolicyCleanup { ~PolicyCleanup() { (void)Inkeys::Plugin::GlobalPolicyCenter().RemovePlugin("selftest.policy"); } } cleanup;
			const auto deny = [&]
			{
				require(policy.Deny(owner, Inkeys::Plugin::PolicyFeatureAnnotationEnter, L"自检") == Inkeys::Plugin::PolicyResult::Ok
					&& policy.AnnotationEntryDenied(), "policy-deny-annotation");
			};
			const auto release = [&] { (void)policy.RemovePlugin(owner); require(!policy.AnnotationEntryDenied(), "policy-release"); };
			const auto mode = [] { return GetStateModeSnapshot().StateModeSelect; };
			(void)SetSelectAndClickThroughMode(1);
			ChangeStateModeToEraser();
			ChangeStateModeToSelection();
			deny();
			// 从选择：按钮、笔型面板、PPT 接管、快捷键、画布调试都不能进入批注，状态与修订号不变。
			auto idle = GetStateModeVersionedSnapshot();
			require(IsAnnotationEntryDenied(StateModeSelectEnum::IdtPen) && !IsAnnotationEntryDenied(StateModeSelectEnum::IdtSelection)
				&& !ChangeStateModeToPen() && !ChangeStateModeToEraser() && !ChangeStateModeToShape()
				&& !ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter)
				&& !ChangeStateModeToPptAnnotation(PptAnnotationTool::Pen, idle.revision)
				&& !ChangeStateModeForShortcutIfRevision(true, idle.revision, Inkeys::UI::Freeze::Snapshot().revision)
				&& StateModeTransitionRevision() == idle.revision && mode() == StateModeSelectEnum::IdtSelection,
				"selection-cannot-enter-annotation");
			SetCanvasDebugEnabled(true);
			require(!IsCanvasDebugVisualActive() && !ToggleCanvasDebugVisualFromButton() && mode() == StateModeSelectEnum::IdtSelection,
				"canvas-debug-cannot-borrow-annotation-tool");
			SetCanvasDebugEnabled(false);
			// 从穿透：穿透与定格按钮都不能带回批注工具；可以退到选择。
			require(ChangeStateModeToClickThrough() && mode() == StateModeSelectEnum::IdtClickThrough, "clickthrough-allowed");
			idle = GetStateModeVersionedSnapshot();
			require(!ToggleClickThroughFromButton() && !ToggleFreezeFromButton() && !Inkeys::UI::Freeze::IsActive()
				&& !ChangeStateModeForShortcutIfRevision(true, idle.revision, Inkeys::UI::Freeze::Snapshot().revision)
				&& StateModeTransitionRevision() == idle.revision && mode() == StateModeSelectEnum::IdtClickThrough,
				"clickthrough-cannot-restore-annotation");
			require(ChangeStateModeToSelection() && mode() == StateModeSelectEnum::IdtSelection, "clickthrough-to-selection-allowed");
			// 崩溃恢复回到绘制按“工作区恢复”放行。
			require(ChangeStateModeToPenIfIdle() && mode() == StateModeSelectEnum::IdtPen, "crash-recovery-drawing-allowed");
			// 已在画笔：可继续用并改笔型、激光、宽色；不能切到别的批注工具；可退出，退出后不能再进。
			require(ChangeStateModeToPen() && ChangeStateModeToPenTool(PenToolSelectionEnum::Highlighter)
				&& ChangeStateModeToPenTool(PenToolSelectionEnum::Laser) && ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen)
				&& SetPenWidth(9.0f, false) && SetPenColor(RGB(23, 45, 67), false)
				&& ChangeStateModeToPptAnnotation(PptAnnotationTool::Highlighter, StateModeTransitionRevision())
				&& mode() == StateModeSelectEnum::IdtPen, "current-pen-keeps-properties-editable");
			idle = GetStateModeVersionedSnapshot();
			require(!ChangeStateModeToEraser() && !ChangeStateModeToShape() && StateModeTransitionRevision() == idle.revision
				&& mode() == StateModeSelectEnum::IdtPen, "current-pen-cannot-switch-annotation-tool");
			require(ChangeStateModeToSelection() && !ChangeStateModeToPen() && mode() == StateModeSelectEnum::IdtSelection,
				"exit-then-cannot-reenter");
			// 形状编辑结束回到入口的画笔：属于批注工具之间切换，保持形状；解除后同一次入口仍能恢复。
			release();
			ChangeStateModeToPen();
			ChangeStateModeToShape();
			// 已是矩形时 SetShapeModeSelect 返回假，这里只要求结果是未固定的图形。
			(void)SetShapeModeSelect(ShapeModeSelectEnum::IdtShapeRectangle1);
			if (const auto preset = GetShapeToolSpec(GetStateModeSnapshot()).preset;
				IsShapeToolPinned(GetStateModeSnapshot()) && !IsAlwaysPinnedShapePreset(preset))
				(void)ToggleShapeToolPinIfRevision(preset, StateModeTransitionRevision()); // 前面的用例可能留下了手动固定
			require(!IsShapeToolPinned(GetStateModeSnapshot()), "shape-entry-not-pinned");
			const auto entry = Inkeys::Drawing::Draw3::ShapeToolEntryEpoch().load();
			deny();
			require(!RestoreToolAfterShapeEditing(static_cast<std::uint8_t>(stateModeWorkspace), entry) && mode() == StateModeSelectEnum::IdtShape,
				"shape-finish-cannot-return-to-pen");
			release();
			require(RestoreToolAfterShapeEditing(static_cast<std::uint8_t>(stateModeWorkspace), entry) && mode() == StateModeSelectEnum::IdtPen,
				"shape-finish-returns-after-release");
			// 工作区恢复放行；白板不受影响。
			deny();
			require(SwitchWorkspaceStateMode(Workspace::Whiteboard), "policy-enter-whiteboard-workspace");
			require(!IsAnnotationEntryDenied(StateModeSelectEnum::IdtEraser) && ChangeStateModeToEraser() && ChangeStateModeToShape()
				&& ChangeStateModeToSelection() && ChangeStateModeToPen() && mode() == StateModeSelectEnum::IdtPen,
				"whiteboard-ignores-annotation-policy");
			require(SwitchWorkspaceStateMode(Workspace::Desktop) && mode() == StateModeSelectEnum::IdtPen,
				"workspace-restore-keeps-desktop-tool");
			release();
			require(ChangeStateModeToEraser() && ChangeStateModeToSelection(), "policy-released-restores-entries");
			require(SetSelectAndClickThroughMode(0), "policy-restore-default-mode");
		}
		stage = "canvas-recovery-ui-release";
		{
			HostRuntimeSnapshot failed;
			Bridge::ProductState desired;
			desired.workspace = Bridge::Workspace::Desktop;
			failed.recovery.workspace = desired.workspace;
			failed.recovery.status = CanvasRecoveryStatus::ProtectedConflict;
			require(Draw3RecoveryNeedsUiRelease(failed, desired), "terminal-scene-failure-can-release-window-handoff-without-ready");
			failed.recovery.status = CanvasRecoveryStatus::Retrying;
			require(!Draw3RecoveryNeedsUiRelease(failed, desired), "normal-retry-retains-ready-handoff");
			failed.recovery.status = CanvasRecoveryStatus::ManualRetryRequired;
			failed.recovery.reason = CanvasRecoveryReason::ConsumerFatal;
			failed.recovery.status = CanvasRecoveryStatus::Failed;
			failed.consumerFatal = true;
			require(Draw3FatalRecoveryMatches(failed, desired), "stopped-fatal-consumer-allows-only-safe-surface-release");
			failed.consumerFatal = false;
			require(!Draw3FatalRecoveryMatches(failed, desired), "normal-stopped-host-is-not-a-fatal-cleanup-ticket");
			failed.consumerFatal = true;
			failed.recovery.workspace = Bridge::Workspace::Whiteboard;
			require(!Draw3RecoveryNeedsUiRelease(failed, desired), "old-workspace-error-cannot-release-current-window-transaction");
		}
		stage = "whiteboard-background-readiness";
		{
			HostRuntimeSnapshot ready;
			ready.workspace = Workspace::Whiteboard;
			ready.firstFrameReady = true;
			ready.requestedOutputTarget = ready.readyOutputTarget = HostOutputTarget::PrimaryDrawpad;
			ready.requestedOutputRevision = ready.readyOutputRevision = 7;
			ready.contentRevision = ready.presentedContentRevision = 9;
			require(Inkeys::Window::GetService().RequestWhiteboardTransition({}, 1,
				Inkeys::Window::WhiteboardTransitionAction::Apply).Phase() == Inkeys::Window::CommandPhase::Rejected &&
				Draw3WorkspaceReady(ready, Workspace::Whiteboard),
				"activation-request-rejection-does-not-revoke-real-frame-readiness");
			ready.selectionMode = true;
			require(Draw3WorkspaceReady(ready, Workspace::Whiteboard),
				"background-whiteboard-selection-still-uses-presented-primary-surface");
			ready.firstFrameReady = false;
			require(!Draw3WorkspaceReady(ready, Workspace::Whiteboard), "background-entry-still-waits-real-first-frame");
			ready.firstFrameReady = true;
			--ready.readyOutputRevision;
			require(!Draw3WorkspaceReady(ready, Workspace::Whiteboard), "background-entry-rejects-old-output");
			++ready.readyOutputRevision;
			--ready.presentedContentRevision;
			require(!Draw3WorkspaceReady(ready, Workspace::Whiteboard), "background-entry-rejects-old-content");
		}
		stage = "scene-publication-ownership";
		ChangeStateModeToPen();
		const auto primaryTool = GetStateModeVersionedSnapshot();
		const auto primaryEpoch = PptSceneWorkspaceEpoch();
		require(primaryEpoch != 0 && primaryEpoch == PptInputWorkspaceEpoch(),
			"primary-input-and-scene-share-stable-epoch");
		const auto oldPrimaryGuard = [primaryEpoch]() noexcept
		{ return PptSceneWorkspaceEpoch() == primaryEpoch; };
		RequestWhiteboardActive(true);
		const auto enteringEpoch = whiteboardInputEpoch.load(std::memory_order_acquire);
		setProbePhase(WhiteboardPhase::Entering);
		require(!ChangeStateModeToSelectionIfRevision(primaryTool.revision, primaryEpoch) &&
			StateModeTransitionRevision() == primaryTool.revision &&
			sameState(GetStateModeSnapshot(), primaryTool.state),
			"late-ppt-exit-cannot-change-tool-after-whiteboard-intent");
		require(PptSceneWorkspaceEpoch() == 0 && PptInputWorkspaceEpoch() == 0,
			"whiteboard-entering-retires-primary-scene-and-input");
		PublishProductWorkspace(Bridge::Workspace::Whiteboard,
			WhiteboardTransitionGuard(WhiteboardPhase::Entering, enteringEpoch));
		PublishProductWorkspace(Bridge::Workspace::Desktop, oldPrimaryGuard);
		ClearProductPresentationTarget(oldPrimaryGuard);
		require(bridge.Snapshot().workspace == Bridge::Workspace::Whiteboard,
			"late-desktop-and-clear-cannot-overwrite-whiteboard-at-product-commit");
		const auto oldWhiteboardGuard = WhiteboardTransitionGuard(WhiteboardPhase::Entering, enteringEpoch);
		const auto activationGuard = WhiteboardActivationGuard(enteringEpoch);
		require(activationGuard(), "current-entry-accepts-its-activation-intent");
		setProbePhase(WhiteboardPhase::Active);
		require(!oldWhiteboardGuard() && activationGuard() && PptSceneWorkspaceEpoch() == 0,
			"active-whiteboard-keeps-queued-activation-without-reviving-entering-command");
		RequestWhiteboardActive(false);
		require(!activationGuard(), "close-intent-rejects-queued-activation-before-phase-handoff");
		RequestWhiteboardActive(true);
		require(!activationGuard() && WhiteboardActivationGuard(
			whiteboardInputEpoch.load(std::memory_order_acquire))(),
			"new-whiteboard-epoch-cannot-revive-old-activation");
		RequestWhiteboardActive(false);
		setProbePhase(WhiteboardPhase::Exiting);
		require(!activationGuard() && !WhiteboardActivationGuard(
			whiteboardInputEpoch.load(std::memory_order_acquire))(), "exiting-whiteboard-rejects-activation");
		const auto returningEpoch = PptSceneWorkspaceEpoch();
		require(returningEpoch != 0 && returningEpoch != primaryEpoch && PptInputWorkspaceEpoch() == 0,
			"exiting-accepts-current-primary-scene-while-business-input-remains-closed");
		require(!CompletePresentationExitStateMode(primaryTool.revision, returningEpoch) &&
			!ChangeStateModeToSelectionIfRevision(primaryTool.revision, returningEpoch) &&
			StateModeTransitionRevision() == primaryTool.revision &&
			sameState(GetStateModeSnapshot(), primaryTool.state),
			"exiting-scene-authority-does-not-authorize-ppt-tool-tail");
		PublishProductWorkspace(Bridge::Workspace::Desktop, [returningEpoch]() noexcept
		{ return PptSceneWorkspaceEpoch() == returningEpoch; });
		PublishProductWorkspace(Bridge::Workspace::Whiteboard, oldWhiteboardGuard);
		require(bridge.Snapshot().workspace == Bridge::Workspace::Desktop,
			"retired-whiteboard-publication-cannot-overwrite-current-return");
		setProbePhase(WhiteboardPhase::Inactive);
		require(PptSceneWorkspaceEpoch() == returningEpoch && PptInputWorkspaceEpoch() == returningEpoch
			&& !oldPrimaryGuard(), "whiteboard-roundtrip-never-revives-old-primary-publisher");
		require(!CompletePresentationExitStateMode(primaryTool.revision, primaryEpoch) &&
			!ChangeStateModeToSelectionIfRevision(primaryTool.revision, primaryEpoch) &&
			StateModeTransitionRevision() == primaryTool.revision,
			"whiteboard-roundtrip-retires-ppt-exit-tool-effect-with-unchanged-mode-revision");
		ChangeStateModeToShape();
		require(!ChangeStateModeToSelectionIfRevision(primaryTool.revision, returningEpoch) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtShape,
			"current-workspace-does-not-authorize-stale-ppt-exit-tool-revision");
		require(CompletePresentationExitStateMode(StateModeTransitionRevision(), returningEpoch) &&
			GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection,
			"current-primary-ppt-exit-retains-normal-selection-tail");
		// 返回 PPT 时先恢复工具，再由带当前场景身份的 target/clear 提交 Presentation。
		setProbePhase(WhiteboardPhase::Exiting);
		require(SwitchWorkspaceStateMode(Workspace::Presentation, false, nullptr, nullptr,
			[returningEpoch]() noexcept { return PptSceneWorkspaceEpoch() == returningEpoch; }) &&
			bridge.Snapshot().workspace == Workspace::Desktop,
			"exiting-restores-ppt-tool-before-complete-scene");
		(void)PublishPrimaryPresentationTarget(nullptr, returningEpoch);
		require(bridge.Snapshot().workspace == Workspace::Desktop &&
			!bridge.Snapshot().presentationTarget, "stopped-host-cannot-publish-target-without-real-transition-fence");
		stage = "workspace-failure-wait-and-window-rollback";
		{
			using Inkeys::Window::PlanWhiteboardWindowOperations;
			using Inkeys::Window::WhiteboardHandoffPhase;
			using enum Inkeys::Window::WhiteboardWindowOperation;
			const auto restoreBoard = PlanWhiteboardWindowOperations(WhiteboardHandoffPhase::Restore, false);
			require(restoreBoard == std::vector{RestoreBoard, RestoreSetting, HideDesktop},
				"restore-original-board-and-owner-before-hiding-new-desktop");
			const auto restoreDesktop = PlanWhiteboardWindowOperations(WhiteboardHandoffPhase::Restore, true);
			require(std::find(restoreDesktop.begin(), restoreDesktop.end(), ApplyBoard) == restoreDesktop.end(),
				"rollback-to-iconic-board-never-requests-show");
			require(restoreDesktop == std::vector{RestoreDesktop, RestoreSetting, RestoreBoard},
				"restore-old-desktop-and-owner-before-retiring-board");
			require(PlanWhiteboardWindowOperations(WhiteboardHandoffPhase::ShowDestination, true) == std::vector{HideDesktop, ApplyBoard} &&
				PlanWhiteboardWindowOperations(WhiteboardHandoffPhase::ShowDestination, false) == std::vector{MoveSetting, ApplyBoard, ShowDesktop},
				"handoff-hides-old-group-right-before-showing-new-group");

			HostRuntimeSnapshot progress;
			progress.readyOutputRevision = 4;
			progress.presentedContentRevision = 7;
			WorkspaceWaitTracker tracker;
			const auto start = WorkspaceWaitTracker::Clock::time_point{};
			const auto at = [start](int ms) { return start + std::chrono::milliseconds(ms); };
			using enum WorkspaceWaitVerdict;
			require(tracker.Stalled(progress, 12, at(0)) == Progressed &&
				tracker.Stalled(progress, 12, at(0)) == Waiting &&
				tracker.Stalled(progress, 12, at(249)) == Waiting &&
				tracker.Stalled(progress, 12, at(250)) == Stalled,
				"extra-native-wakes-preserve-250ms-no-progress-budget");
			++progress.presentedContentRevision;
			require(tracker.Stalled(progress, 12, at(300)) == Progressed &&
				tracker.Stalled(progress, 12, at(549)) == Waiting,
				"new-presented-content-resets-wait-progress");
			require(tracker.Stalled(progress, 12, at(550)) == Stalled,
				"same-new-content-remains-stalled-at-original-cadence");
			progress.presentationUiReady = Bridge::PresentationReadyIdentity{};
			progress.presentationUiReady->targetRevision = 9;
			require(tracker.Stalled(progress, 12, at(600)) == Progressed,
				"ppt-ui-ready-identity-is-real-progress");
			require(tracker.Stalled(progress, 14, at(600)) == Progressed &&
				tracker.Stalled(progress, 14, at(849)) == Waiting && tracker.Stalled(progress, 14, at(850)) == Stalled,
				"new-workspace-request-restarts-target-wait-budget");
		}
		stage = "workspace-async-native-and-progress";
		{
			using namespace Inkeys::Window;
			CommandPhase phase = CommandPhase::Queued;
			bool physicalCurrent = true;
			unsigned cancels = 0;
			WorkspaceWindowPrepared payload;
			payload.policy.revision = 17;
			WorkspaceWindowReceipt receipt{17, CommandReceipt{[&] { return phase; }, [&]
			{
				++cancels;
				if (phase == CommandPhase::Queued) phase = CommandPhase::Cancelled;
			}}, [&] { return std::optional(payload); }, [&] { return physicalCurrent; }};
			require(receipt && !receipt.Prepared() && !receipt.Current() && WorkspaceNativePending(receipt.Phase()),
				"queued-prepare-receipt-is-not-native-ready");
			phase = CommandPhase::Executing;
			require(!CancelWorkspaceNativeAndRetired(receipt) && cancels == 1 && !receipt.Prepared(),
				"cancelled-executing-receipt-retains-native-rollback-responsibility");
			std::uint64_t currentPolicy = 17, currentProduct = 3, currentHost = 4;
			WorkspaceNativeOperation operation{receipt, payload.policy, [&]
			{ return currentPolicy == 17 && currentProduct == 3 && currentHost == 4; }, true};
			operation.submittedAt = WorkspaceHandoff::Clock::time_point{};
			require(!operation.NoteExecutingTimeout(operation.submittedAt + std::chrono::milliseconds(1499)) &&
				operation.NoteExecutingTimeout(operation.submittedAt + std::chrono::milliseconds(1500)) &&
				!operation.NoteExecutingTimeout(operation.submittedAt + std::chrono::milliseconds(5000)) &&
				receipt.Phase() == CommandPhase::Executing,
				"executing-timeout-charges-once-at-1500ms-without-dropping-owner-responsibility");
			phase = CommandPhase::Committed;
			require(operation.CanConsume(true) && !operation.CanConsume(false),
				"complete-receipt-cannot-be-consumed-as-prepare");
			++currentProduct;
			require(!operation.CanConsume(true), "product-change-rejects-late-complete");
			--currentProduct; ++currentHost;
			require(!operation.CanConsume(true), "host-generation-change-rejects-late-complete");
			--currentHost; ++currentPolicy;
			require(!operation.CanConsume(true), "workspace-policy-change-rejects-late-complete");
			phase = CommandPhase::Rejected;
			require(CancelWorkspaceNativeAndRetired(receipt) && !receipt.Current() && !receipt.Prepared(),
				"only-terminal-retirement-permits-replacement-after-native-failure");
			phase = CommandPhase::Committed;
			require(receipt.Current() && receipt.Prepared()->policy.revision == 17,
				"committed-prepare-publishes-exact-captured-payload");
			physicalCurrent = false;
			require(!receipt.Current(), "late-native-receipt-cannot-confirm-new-hwnd-or-safety-generation");
			WorkspaceHandoff handoff;
			(void)handoff.Request(Workspace::Whiteboard);
			require(!handoff.Commit(handoff.revision, true, receipt.Current()) && handoff.pending,
				"full-ui-and-host-ready-still-require-current-native-complete");
			const auto before = ProductRuntimeSnapshot();
			const auto beforeBridge = bridge.Snapshot();
			NotifyProductWorkspaceProgress();
			const auto after = ProductRuntimeSnapshot();
			require(after.runtimeRevision != before.runtimeRevision && !after.running &&
				after.firstFrameReady == before.firstFrameReady && after.readyOutputRevision == before.readyOutputRevision &&
				after.presentedContentRevision == before.presentedContentRevision && after.presentationUiReady == before.presentationUiReady &&
				bridge.Snapshot().revision == beforeBridge.revision,
				"external-workspace-progress-wakes-without-fabricating-host-or-ui-ready");
			require(WaitForProductRuntimeRevision(before.runtimeRevision, 0, true) &&
				!WaitForProductRuntimeRevision(after.runtimeRevision, 0, true),
				"stopped-host-workspace-wait-retains-completion-before-wait");
			const auto applied = appliedSettingOwner;
			SyncDraw3State();
			require(appliedSettingOwner == applied &&
				draw3PresentationRetryPending.load(std::memory_order_acquire) &&
				ProductRuntimeSnapshot().runtimeRevision != after.runtimeRevision,
				"ui-tool-sync-publishes-native-intent-without-synchronous-window-application");
		}
		setProbePhase(WhiteboardPhase::Inactive);
		require(SwitchWorkspaceStateMode(Workspace::Desktop), "restore-desktop-after-scene-tests");
		require(!ProductRunning() && !Inkeys::Window::GetService().Running(), "startup-stays-isolated");
		std::fputs("[StateModeProduction] PASS: workspace tool isolation, cross-entry, repeated intent, rapid switch, late callbacks, slot isolation, laser memory, operation modes, clickthrough toggle/freezing, shortcut roundtrip, clear transaction\n", stderr);
		return 0;
	}
	catch (const char* check)
	{
		std::fprintf(stderr, "[StateModeProduction] FAIL: stage=%s check=%s\n", stage, check);
	}
	catch (...)
	{
		std::fprintf(stderr, "[StateModeProduction] FAIL: stage=%s exception\n", stage);
	}
	return 1;
}

namespace Inkeys::Drawing::Draw3
{
	using namespace Inkeys::Window;

	struct WhiteboardEnvironmentSwitch::Impl
	{
		using Action = WhiteboardTransitionAction;
		using Step = Retarget::Step;
		using Operation = std::function<CommandReceipt()>;
		Service& service = GetService();
		EnvironmentSwitchRequest request;
		std::function<bool(EnvironmentSwitchRequest)> start;
		std::function<bool(const EnvironmentSwitchStatus&, bool)> sendReply;
		std::shared_ptr<EnvironmentWindowSnapshot> before, desktop;
		std::shared_ptr<WhiteboardWindowIdentity> board;
		std::vector<Operation> operations;
		std::function<void(bool)> finished;
		std::optional<CommandReceipt> receipt;
		std::size_t index = 0;
		Result result = Result::Failed;
		std::optional<EnvironmentTarget> recreate;
		bool entering = false, minimize = false, native = false, staged = false, registered = false;
		bool hostStarted = false, restored = false, directClose = false, finalizing = false;
		bool retryDestroy = false, retryUnregister = false, externalFreezeClosed = false;
		bool settleWindows = false;
		std::chrono::steady_clock::time_point retryWindowAt{};
		bool retryPlainWindow = false, plainWindow = false, waitingForTool = false;
		std::optional<EnvironmentSwitchStatus> windowStep;
		Inkeys::Business::PptFocusForeground focusBefore;
		bool focusMayFallBack = false;
		std::optional<std::size_t> optionalRootRaise;
		WhiteboardWindowIdentity retired;
		std::uint64_t replied = 0;
		std::optional<WorkspaceHandoff> recreationRetry;
		// 多屏 6 跟进：提交前等副屏白板退休的截止时刻（见 PollHost 的 Committed 分支）。
		std::optional<std::chrono::steady_clock::time_point> secondaryRetireDeadline;
		using LogClock = std::chrono::steady_clock;
		LogClock::time_point logStarted;
		Bridge::Workspace logSource = Bridge::Workspace::Desktop;
		Retarget::Rollback logRollback = Retarget::Rollback::None;
		const char* logRejection = "rejected:unknown";
		std::optional<EnvironmentWindowSnapshot> logBefore;
		bool rebuildFailed = false, unregisterFailed = false;
		WhiteboardWindowLogContext retiredLog;

		static SettingOwnerEnvironment LogEnvironment(Bridge::Workspace workspace) noexcept
		{
			return workspace == Bridge::Workspace::Whiteboard ? SettingOwnerEnvironment::Whiteboard
				: workspace == Bridge::Workspace::Presentation ? SettingOwnerEnvironment::Presentation : SettingOwnerEnvironment::Desktop;
		}

		void LogEnd(bool committed) noexcept
		{
			using State = WhiteboardWindowState;
			using Rollback = Retarget::Rollback;
			const auto previous = logBefore ? logBefore->whiteboardState : State::Closed;
			const bool restoring = previous == State::Minimized;
			const char* event = recreate ? "rebuild" : entering ? (restoring ? "restore" : "enter")
				: minimize ? "minimize" : "close";
			const char* outcome = committed ? "committed" : logRollback == Rollback::A ? "rolled-back-A"
				: logRollback == Rollback::B ? "rolled-back-B" : logRollback == Rollback::C ? "rolled-back-C" : logRejection;
			State state = previous;
			if (committed) state = entering ? State::Shown : minimize ? State::Minimized : State::Closed;
			else if (board->created && service.Handle(WindowRole::Whiteboard) == board->hwnd && !recreate &&
				previous == State::Closed) state = State::Opening;
			if (recreate && Inkeys::Window::Detail::RecordFailureEdge(rebuildFailed, !committed)
				!= Inkeys::Window::Detail::FailureEdge::None)
			{
				// S2 终态只携带回滚阶段，整体重建失败沿用窗口命令的通用 Win32 错误码。
				Log::Write(committed ? Log::Level::Info : Log::Level::Warn, Log::Module::Window,
					"[WhiteboardWindow] operation=rebuild tx={} result={} error={} reason={}", request.id,
					committed ? "recovered" : "failed", committed ? ERROR_SUCCESS : ERROR_GEN_FAILURE, outcome);
			}
			service.LogWhiteboardEvent(event, request.id, outcome, LogEnvironment(logSource),
				LogEnvironment(request.destination), state, logBefore ? &*logBefore : nullptr,
				std::chrono::duration_cast<std::chrono::milliseconds>(LogClock::now() - logStarted).count());
		}

		void Complete(bool committed) noexcept
		{
			LogEnd(committed);
			result = committed ? Result::Committed : Result::Failed;
		}
		EnvironmentTarget Target(const WhiteboardWindowIdentity& identity) const
		{
			return {Bridge::Workspace::Whiteboard, identity.hwnd, nullptr,
				TargetPresentationKind::OpaqueWindow, identity.generation};
		}
		Operation Native(Action action)
		{
			return [this, action] { return service.RequestWhiteboardTransition(*board, request.id, action); };
		}
		Operation Candidate(WhiteboardCandidateAction action)
		{
			return [this, action] { return service.RequestWhiteboardCandidateAction(*board, request.id, action); };
		}
		Operation Group(std::shared_ptr<EnvironmentWindowSnapshot> snapshot, bool hide)
		{
			return [this, snapshot, hide] { return service.RequestDesktopGroupVisibility(snapshot, hide); };
		}
		void Dispatch(std::vector<Operation> steps, std::function<void(bool)> done)
		{
			operations = std::move(steps);
			index = 0;
			optionalRootRaise.reset();
			settleWindows = false;
			retryWindowAt = {};
			finished = std::move(done);
		}
		void LogRetiredUnregister(bool failed) noexcept
		{
			using namespace Inkeys::Window::Detail;
			if (RecordFailureEdge(unregisterFailed, failed) == FailureEdge::None) return;
			Log::Write(failed ? Log::Level::Warn : Log::Level::Info, Log::Module::Window,
				"[WhiteboardWindow] operation=unregister tx={} result={} error={}",
				retiredLog.tx, failed ? "failed" : "recovered", failed ? ERROR_BUSY : ERROR_SUCCESS);
		}

		void ReleaseBoard(bool committed)
		{
			retired = *board;
			retiredLog = { request.id, LogEnvironment(committed ? request.destination : logSource) };
			retryUnregister = registered && ProductRunning() && !UnregisterEnvironmentTarget(Target(retired));
			LogRetiredUnregister(retryUnregister);
			retryDestroy = true;
			if (retryUnregister)
			{
				Complete(committed);
				return;
			}
			Dispatch({[this] { return service.RequestDestroyWhiteboardWindow(retired, retiredLog); }}, [this, committed](bool ok)
			{
				retryDestroy = !ok;
				if (ok && retryPlainWindow)
				{
					// 首次创建的 DComp 窗口不能在线修改不可变样式。先记录旧事务，再重走隐藏建窗。
					LogEnd(false);
					logStarted = LogClock::now();
					logRollback = Retarget::Rollback::None;
					logBefore.reset();
					request.id ^= (std::uint64_t{1} << 63);
					plainWindow = true;
					retryPlainWindow = native = staged = registered = hostStarted = restored = finalizing = false;
					replied = 0;
					board = std::make_shared<WhiteboardWindowIdentity>();
					Prepare();
				}
				else Complete(committed);
			});
		}
		void End(bool committed)
		{
			finalizing = true;
			if (staged) FinishSettingOwnerSwitch(request.id, committed);
			if (recreate)
			{
				const auto leaveTarget = WhiteboardEnvironmentSwitch::AfterRecreation(
					committed ? Result::Committed : Result::Failed, CurrentPrimaryWorkspace());
				if (!leaveTarget) { Complete(true); return; }
				// 已转交 Host 的暂存登记由回滚退休，启动前的失败由产品撤销登记。
				if (registered && !hostStarted) (void)UnregisterEnvironmentTarget(Target(*board));
				std::vector<Operation> cleanup;
				if (board->hwnd) cleanup.push_back(Candidate(WhiteboardCandidateAction::Discard));
				Dispatch(std::move(cleanup), [this, leaveTarget](bool)
				{
					// 旧白板只有最后一帧可见；通过普通离开流程等桌面/PPT 上屏后再关闭它。
					{
						std::scoped_lock lock(whiteboardReturnFocusMutex);
						whiteboardReturnFocus.Begin(Inkeys::Business::CapturePptFocusRequest());
					}
					WorkspaceHandoff leave;
					{
						std::scoped_lock lock(workspaceHandoffMutex);
						workspaceHandoff.Request(*leaveTarget, false, true);
						ProjectWorkspaceHandoffLocked();
						leave = workspaceHandoff;
						recreationRetry = leave;
						recreationRetry->desired = Workspace::Whiteboard;
						recreationRetry->revision = request.id;
					}
					(void)CloseWorkspaceAdmission(leave);
					Complete(false);
				});
				settleWindows = true;
				return;
			}
			if (committed && entering)
			{
				desktop = before;
				// 定格退场会撤下 MagnifierHost。
				if (externalFreezeClosed) desktop->surfaces[static_cast<std::size_t>(WindowRole::MagnifierHost)].visible = false;
			}
			if (!entering && recreationRetry)
			{
				// 离开已在 T5b 提交后才能开放重试，避免用户把仍挂起的旧白板当作重复进入。
				if (committed)
				{
					{
						std::scoped_lock lock(workspaceHandoffMutex);
						rolledBackWorkspaceRequest = recreationRetry;
					}
					Inkeys::UI::Setting::QueueWorkspaceTransitionFailureNotice(recreationRetry->revision, true, true);
				}
				recreationRetry.reset();
			}
			if (committed && !entering && !directClose) RebaseWhiteboardReturnFocus(focusBefore, focusMayFallBack);
			if ((committed && !entering && !minimize) || (!committed && board->created))
				ReleaseBoard(committed);
			else Complete(committed);
		}
		std::vector<Operation> WindowSteps(WhiteboardHandoffPhase phase, const EnvironmentSwitchStatus& status = {})
		{
			using enum WhiteboardWindowOperation;
			std::vector<Operation> steps;
			if (recreate)
			{
				using enum WhiteboardCandidateAction;
				if (phase == WhiteboardHandoffPhase::ShowDestination) return { Candidate(Show) };
				if (phase == WhiteboardHandoffPhase::PrepareCommit)
					return { [this] { return RequestSettingOwnerSwitch(request.id); }, Candidate(PrepareCommit) };
				// 先恢复旧窗，直到设置线程确认已改挂，才允许隐藏候选。
				if (native) steps.push_back(Candidate(Restore));
				if (staged) steps.push_back([this] { return RequestSettingOwnerSwitch(request.id, true); });
				if (native) steps.push_back(Candidate(Hide));
				return steps;
			}
			for (auto action : PlanWhiteboardWindowOperations(phase, entering))
			{
				switch (action)
				{
				case ShowDesktop:
				{
					auto shown = std::make_shared<EnvironmentWindowSnapshot>(*desktop);
					// 放映可能在白板打开后才开始，分页窗口按当前放映和两组按钮设置入场。
					const bool slideShow = status.destination == Bridge::Workspace::Presentation;
					const auto& ppt = Inkeys::config.PlugIn.PPTHelper;
					for (auto role : {WindowRole::PptBottomLeft, WindowRole::PptBottomRight})
						shown->surfaces[static_cast<std::size_t>(role)].visible = slideShow && ppt.ShowBottomBoth;
					for (auto role : {WindowRole::PptMiddleLeft, WindowRole::PptMiddleRight})
						shown->surfaces[static_cast<std::size_t>(role)].visible = slideShow && ppt.ShowMiddleBoth;
					shown->surfaces[static_cast<std::size_t>(WindowRole::Drawpad)].visible = !status.frame.auxiliary;
					shown->surfaces[static_cast<std::size_t>(WindowRole::DrawpadPresentation)].visible = status.frame.auxiliary;
					steps.push_back(Group(shown, false));
					break;
				}
				case ApplyBoard:
					steps.push_back([this]
					{
						if (!entering)
						{
							focusBefore = Inkeys::Business::CapturePptFocusRequest().foreground;
							focusMayFallBack = ForegroundMatchesWindowRole(focusBefore, WindowRole::Whiteboard);
						}
						return service.RequestWhiteboardTransition(*board, request.id, Action::Apply);
					});
					break;
				case MoveSetting:
					steps.push_back([this, status] { return RequestSettingOwnerSwitch(request.id, false,
						request.destination == Bridge::Workspace::Presentation && status.destination == Bridge::Workspace::Desktop); });
					break;
				case RaiseDesktop:
					steps.push_back([this, status] { return service.RequestWorkspaceRootRaise(
						status.destination == Bridge::Workspace::Presentation, request.id); });
					break;
				case HideDesktop:
					if (native && !directClose) steps.push_back([this]
					{
						if (entering && Inkeys::UI::Freeze::IsActive())
						{
							if (!Inkeys::UI::Freeze::DeactivateIfRevision(Inkeys::UI::Freeze::Snapshot().revision))
								return CommandReceipt{};
							externalFreezeClosed = true;
						}
						return service.RequestDesktopGroupVisibility(before, true);
					});
					break;
				case RestoreDesktop: if (native) steps.push_back(Group(before, false)); break;
				case RestoreSetting: if (staged) steps.push_back([this] { return RequestSettingOwnerSwitch(request.id, true); }); break;
				case RestoreBoard: if (native) steps.push_back(Native(Action::Rollback)); break;
				}
			}
			return steps;
		}
		void Restore(std::function<void(bool)> done)
		{
			Dispatch(WindowSteps(WhiteboardHandoffPhase::Restore), [this, done = std::move(done)](bool ok)
			{
				restored = ok;
				if (ok) native = false;
				done(ok);
			});
			settleWindows = true;
		}
		void Failed(const char* reason)
		{
			logRejection = reason;
			if ((native || staged) && !restored)
				Restore([this](bool) { End(false); });
			else End(false);
		}
		void StartHost()
		{
			const auto generation = entering ? board->generation : service.WindowGeneration(WindowRole::Drawpad);
			PublishSettingOwnerDesiredState(!ProductHost().ProductBridge().Snapshot().selectionMode);
			staged = StageSettingOwnerSwitch(request.id, request.destination, generation, *before);
			if (!staged) { Failed("rejected:setting-owner"); return; }
			request.windowSnapshot = before;
			hostStarted = start(request);
			if (!hostStarted) Failed("rejected:host-start");
		}
		void StartNative()
		{
			if (!board->hwnd) { Failed("rejected:missing-window"); return; }
			if (entering)
			{
				registered = RegisterEnvironmentTarget(Target(*board));
				if (!registered) { Failed("rejected:target-registration"); return; }
			}
			else registered = true;
			if (recreate)
			{
				native = true;
				StartHost();
				return;
			}
			Dispatch({Native(entering ? Action::BeginShow : minimize ? Action::BeginMinimize : Action::BeginClose)}, [this](bool ok)
			{
				native = ok;
				if (!ok) { Failed("rejected:native-begin"); return; }
				if (directClose)
				{
					Dispatch({Native(Action::Apply), Native(Action::Commit)}, [this](bool applied)
					{ if (applied) End(true); else Failed("rejected:native-close"); });
					return;
				}
				StartHost();
			});
		}
		void Prepare()
		{
			Dispatch({[this] { return service.RequestEnvironmentWindowSnapshot(before); }}, [this](bool ok)
			{
				if (!ok) { Failed("rejected:window-snapshot"); return; }
				// 桌面复用快照会在提交时更新放大镜显隐，日志保留原始 T0 值。
				logBefore = *before;
				if (recreate)
				{
					const auto& old = before->surfaces[static_cast<std::size_t>(WindowRole::Whiteboard)];
					if (old.hwnd != recreate->primary || old.generation != recreate->generation) { Failed("rejected:stale-window"); return; }
					Dispatch({[this] { return service.RequestCreateWhiteboardCandidate(request.id, board); }},
						[this](bool created) { if (created) StartNative(); else Failed("rejected:window-create"); });
				}
				else if (entering)
				{
					const auto route = ProductHost().InitialWhiteboardRoute();
					Dispatch({[this, route] { return service.RequestEnsureWhiteboardWindow(
						{!plainWindow && route == Targets::WhiteboardRoute::Composition}, board,
						{ request.id, LogEnvironment(logSource) }); }},
						[this](bool created) { if (created) StartNative(); else Failed("rejected:window-create"); });
				}
				else
				{
					const auto& old = before->surfaces[static_cast<std::size_t>(WindowRole::Whiteboard)];
					*board = {old.hwnd, old.generation, false};
					directClose = old.iconic && !minimize && ProductRuntimeSnapshot().environmentTarget.workspace != Bridge::Workspace::Whiteboard;
					if (!directClose && !desktop) { Failed("rejected:missing-desktop-snapshot"); return; }
					StartNative();
				}
			});
		}
		void PollHost()
		{
			const auto status = QueryEnvironmentSwitch();
			if (status.id != request.id || status.sequence == replied) return;
			const auto reply = [this, status](bool ok)
			{
				windowStep.reset();
				if (sendReply(status, ok)) replied = status.sequence;
			};
			switch (status.step)
			{
			case Step::WaitShown:
				windowStep = status;
				Dispatch(WindowSteps(WhiteboardHandoffPhase::ShowDestination, status), reply);
				break;
			case Step::WaitWindowReady:
				windowStep = status;
				Dispatch(WindowSteps(WhiteboardHandoffPhase::PrepareCommit, status), reply);
				if (!entering) optionalRootRaise = 1;
				break;
			case Step::HideNewWindow:
			case Step::RestoreWindowSnapshot:
				Restore(reply);
				break;
			case Step::SafeFailure:
				if (!service.Running() || offSignal) { logRejection = "rejected:window-service-stopped"; Complete(false); break; }
				if (!ProductRunning() && ProductHost().Running()) break; // 等停止线程释放候选 HWND。
				[[fallthrough]];
			case Step::RolledBack:
				if (status.step == Step::RolledBack) logRollback = status.rollback;
				retryPlainWindow = !recreate && status.step == Step::RolledBack && board->created && !plainWindow &&
					status.whiteboardRoute == Targets::WhiteboardRoute::RecreateWithoutRedirectionStyle;
				Failed("rejected:host-stopped");
				break;
			case Step::Committed:
				if (!status.retirementPending)
				{
					// 多屏 6 跟进：候选提交与关闭都会连带销毁挂在旧主白板下的副屏白板。此时期望集合已为空（重建中或离开途中），
					// 状态线程每轮先撤出发布、待 Draw3 确认释放后销毁；这里等它们全部退休再提交，超时才交给窗口层兜底销毁。
					if ((recreate || (!entering && !minimize)) && !service.SecondaryWhiteboards().empty())
					{
						const auto now = std::chrono::steady_clock::now();
						if (!secondaryRetireDeadline) secondaryRetireDeadline = now + std::chrono::seconds(2);
						if (now < *secondaryRetireDeadline) break;
						Log::Warn(Log::Module::Window, "[WhiteboardWindow] secondary whiteboards not retired before commit tx={} count={}",
							request.id, service.SecondaryWhiteboards().size());
					}
					secondaryRetireDeadline.reset();
					request.destination = status.destination;
					Dispatch({recreate ? Candidate(WhiteboardCandidateAction::Commit) : Native(Action::Commit)}, [this](bool ok)
					{
						End(ok);
					});
					settleWindows = true;
				}
				break;
			default: break;
			}
		}
		Result Tick()
		{
			if (result != Result::Pending) return result;
			if (waitingForTool)
			{
				// T0 必须在旧工具的 Settings 命令退休后采样，不能读到改挂中途的 owner。
				{
					std::scoped_lock lock(settingOwnerMutex);
					if (!RetireToolOwnerRequest()) return result;
				}
				waitingForTool = false;
				Prepare();
			}
			if (!finished)
			{
				if (hostStarted && !finalizing) PollHost();
				// PollHost 新派发的窗口动作本轮直接提交，不等下一次唤醒。
				if (!finished) return result;
			}
			for (;;)
			{
				if (settleWindows)
				{
					// T5b 后不能再回滚，T0 恢复也不能在中间一项失败时提前宣布结算。
					if (offSignal || !service.Running())
					{
						logRollback = Retarget::Rollback::None;
						logRejection = "rejected:window-settlement-stopped";
						Complete(false);
						return result;
					}
					if (std::chrono::steady_clock::now() < retryWindowAt) return result;
				}
				bool ok = true;
				while (index < operations.size())
				{
					if (!receipt && windowStep)
					{
						const auto current = QueryEnvironmentSwitch();
						if (current.id != windowStep->id || current.sequence != windowStep->sequence)
						{
							// PPT 更新或停止会撤销 T5a 的旧回执；已派发的 owner 操作先退休。
							ok = false;
							break;
						}
					}
					if (!receipt) receipt = operations[index]();
					const auto phase = receipt->Phase();
					if (WorkspaceNativePending(phase)) return result;
					receipt.reset();
					// 根置顶是尽力操作，失败已经由 S1 记录。
					ok = phase == CommandPhase::Committed || optionalRootRaise == index;
					if (!ok && settleWindows)
					{
						if (retryWindowAt == std::chrono::steady_clock::time_point{} && !(recreate && finalizing))
							Log::Warn(Log::Module::Window, "[WhiteboardWindow] retry window settlement tx={} step={}", request.id, index);
						retryWindowAt = std::chrono::steady_clock::now() + WorkspaceRetryBackoffCap;
						return result;
					}
					if (!ok) break;
					retryWindowAt = {};
					++index;
				}
				auto done = std::move(finished);
				finished = {};
				operations.clear();
				done(ok);
				// 回调又派发了下一批时本轮继续提交；只回复 Host 时交还主循环，避免回复被拒时空转。
				if (result != Result::Pending || !finished) return result;
			}
		}
	};

	WhiteboardEnvironmentSwitch::WhiteboardEnvironmentSwitch() : impl_(std::make_unique<Impl>()) {}
	WhiteboardEnvironmentSwitch::~WhiteboardEnvironmentSwitch() = default;
	bool WhiteboardEnvironmentSwitch::Begin(EnvironmentSwitchRequest request, bool minimize,
		std::function<bool(EnvironmentSwitchRequest)> start,
		std::function<bool(const EnvironmentSwitchStatus&, bool)> sendReply)
	{
		auto& s = *impl_;
		if (s.result == Result::Pending || !request.id || !start || !sendReply) return false;
		s.recreate.reset();
		s.request = std::move(request);
		s.logStarted = Impl::LogClock::now();
		s.logSource = ProductRuntimeSnapshot().workspace;
		s.logRollback = Retarget::Rollback::None;
		s.logRejection = "rejected:unknown";
		s.logBefore.reset();
		s.start = std::move(start);
		s.sendReply = std::move(sendReply);
		s.before = std::make_shared<EnvironmentWindowSnapshot>();
		s.board = std::make_shared<WhiteboardWindowIdentity>();
		s.entering = s.request.destination == Bridge::Workspace::Whiteboard;
		s.minimize = minimize;
		s.native = s.staged = s.registered = s.hostStarted = s.restored = s.directClose = s.finalizing = false;
		s.replied = 0;
		s.retryPlainWindow = s.plainWindow = s.externalFreezeClosed = false;
		s.windowStep.reset();
		s.secondaryRetireDeadline.reset();
		s.result = Result::Pending;
		if (s.retryDestroy && s.entering)
		{
			if (s.retryUnregister && ProductRunning() && !UnregisterEnvironmentTarget(s.Target(s.retired)))
			{ s.logRejection = "rejected:target-unregister"; s.Complete(false); return false; }
			if (s.retryUnregister) s.LogRetiredUnregister(false);
			s.retryUnregister = false;
			s.Dispatch({[&s] { return s.service.RequestDestroyWhiteboardWindow(s.retired, s.retiredLog); }}, [&s](bool ok)
			{
				s.retryDestroy = !ok;
				if (ok) s.waitingForTool = true;
				else { s.logRejection = "rejected:window-destroy"; s.Complete(false); }
			});
		}
		else s.waitingForTool = true;
		return true;
	}
	bool WhiteboardEnvironmentSwitch::BeginRecreationIfRequested(EnvironmentSwitchRequest request)
	{
		if (impl_->result == Result::Pending) return false;
		const auto target = TakeWhiteboardRecreationRequest();
		if (!target || !SameEnvironmentTarget(*target, ProductRuntimeSnapshot().environmentTarget)) return false;
		// 独立于工作区请求修订；每个失效的物理代次只会发布一次。
		request.id = (std::uint64_t{1} << 62) | target->generation;
		request.destination = Bridge::Workspace::Whiteboard;
		if (!Begin(std::move(request))) return false;
		impl_->recreate = target;
		return true;
	}
	WhiteboardEnvironmentSwitch::Result WhiteboardEnvironmentSwitch::Tick() { return impl_->Tick(); }
}

void StateMonitoring()
{
	using namespace Inkeys::Drawing::Draw3;
	using namespace Inkeys::Window;
	auto& service = GetService();
	service.SetWorkspaceProgressObserver(NotifyProductWorkspaceProgress);
	struct ProgressSubscription
	{
		Service& service;
		~ProgressSubscription() { service.SetWorkspaceProgressObserver({}); }
	} progressSubscription{service};
	auto snapshot = ProductRuntimeSnapshot();
	std::uint64_t runtimeRevision = snapshot.runtimeRevision;
	std::uint64_t observedHostGeneration = 0;
	std::uint64_t preparedRevision = 0;
	std::uint64_t preparedProductRevision = 0;
	std::uint64_t preparedHostGeneration = 0;
	std::uint64_t uiPreparedRevision = 0;
	std::optional<WorkspaceWindowPrepared> prepared;
	std::optional<WorkspaceNativeOperation> nativeOperation;
	std::optional<WorkspaceWindowReceipt> completedNative;
	WorkspaceWaitTracker waitTracker;
	WhiteboardEnvironmentSwitch whiteboardSwitch;
	std::optional<WorkspaceHandoff> whiteboardOperation;
	std::shared_ptr<const Bridge::PresentationTarget> sentPage;
	bool rebuildingBoard = false;
	bool pptEnded = false;
	bool pageSwitching = false;
	bool requestedPreviousPage = false;
	std::size_t requestedPageIndex = 0;
	std::uint64_t pageCommandCountBeforeRequest = 0;
	bool tickNow = false; // 刚开始白板事务时立即推进第一步，不等一轮唤醒。
	while (!offSignal)
	{
		// 同一通知版本覆盖 Host、背景与原生回执，停止态安全退场也能被真实完成即时唤醒。
		if (!std::exchange(tickNow, false)) (void)WaitForProductRuntimeRevision(runtimeRevision, 250, true);
		if (offSignal) break;
		if (!ReadWorkspaceHandoff().pending) ReconcileSettingOwnerDesiredState();
		snapshot = ProductRuntimeSnapshot();
		const bool runtimeChanged = snapshot.runtimeRevision != runtimeRevision;
		runtimeRevision = snapshot.runtimeRevision;
		// 多屏 5：工作区或宿主屏变化后副屏画布窗口对随之增删（PPT/白板期间隐藏），再把当前集合发布给 Draw3。
		// 放在各分支之前：切换开始的这一轮即标记隐藏，窗口 owner 在执行准备命令的同一轮末尾收敛。
		// 多屏 6 跟进：每轮先规划（转入退休、销毁已确认释放的窗口），再发布（撤出退休窗口并记下版本）；
		// 撤出与销毁至少相隔一轮，且销毁要等 Draw3 已生效版本追上撤出它的版本。
		AdvanceSecondaryIteration();
		UpdateSecondaryCanvasPairs();
		{
			// 多屏 6：白板已提交时副屏白板替代桌面画布对。
			// 白板候选重建（换掉无重定向位）期间先撤出并退休挂在旧白板下的副屏，重建完成后按新白板重新请求。
			const auto scene = ReadWorkspaceHandoff();
			const auto whiteboardDesired = rebuildingBoard ? std::vector<Inkeys::Window::SecondaryCanvasRequest>{}
				: ResolveSecondaryWhiteboardRequests(scene);
			UpdateSecondaryWhiteboards(whiteboardDesired);
			PublishSecondaryCanvasTargets(snapshot.hostGeneration, scene, whiteboardDesired);
		}
		if (rebuildingBoard)
		{
			rebuildingBoard = whiteboardSwitch.Tick() == WhiteboardEnvironmentSwitch::Result::Pending;
			continue;
		}
		if (whiteboardOperation)
		{
			auto& active = *whiteboardOperation;
			if (active.desired == Workspace::Presentation && !pptEnded)
			{
				const auto status = QueryEnvironmentSwitch();
				std::shared_ptr<const Bridge::PresentationTarget> page;
				{
					std::scoped_lock lock(workspaceHandoffMutex);
					if (returningPptEpoch == active.revision) page = returningPptPage;
				}
				const bool ended = CurrentPrimaryWorkspace() == Workspace::Desktop;
				if ((status.id == active.revision) && (ended != pptEnded || (page && page != sentPage)) &&
					UpdateEnvironmentPresentation(status.id, ended ? nullptr : page))
				{
					pptEnded = ended;
					sentPage = page;
					if (ended)
					{
						// T2 将重新准备桌面帧，选择输出与 T5a 的设置 owner 须使用桌面记忆中的工具。
						std::scoped_lock lock(stateModeTransitionMutex);
						(void)RestoreWorkspaceStateModeLocked(Workspace::Desktop);
						PublishDraw3StateLocked();
						PublishSettingOwnerDesiredState(!IsComputerInteractionMode(stateMode.StateModeSelect));
					}
				}
			}
			const auto result = whiteboardSwitch.Tick();
			if (result == WhiteboardEnvironmentSwitch::Result::Pending) continue;
			const bool committed = result == WhiteboardEnvironmentSwitch::Result::Committed;
			auto actual = committed ? active.desired : active.committed;
			if (committed && actual == Workspace::Presentation && pptEnded) actual = Workspace::Desktop;
			bool notice = false;
			{
				std::scoped_lock modeLock(stateModeTransitionMutex);
				(void)RestoreWorkspaceStateModeLocked(actual);
				PublishDraw3StateLocked();
				PublishSettingOwnerDesiredState(!IsComputerInteractionMode(stateMode.StateModeSelect));
				std::scoped_lock lock(workspaceHandoffMutex);
				if (committed)
				{
					workspaceHandoff.committed = actual;
					workspaceHandoff.committedMinimized = active.minimized;
					if (workspaceHandoff.revision == active.revision)
					{
						workspaceHandoff.desired = actual;
						(void)workspaceHandoff.Commit(active.revision, true, true);
					}
				}
				else if (workspaceHandoff.revision == active.revision &&
					(whiteboardNativeRequest.load(std::memory_order_acquire) >> 2) != active.revision)
				{
					rolledBackWorkspaceRequest = active;
					workspaceHandoff.Request(actual, active.committedMinimized, true);
					(void)workspaceHandoff.Commit(workspaceHandoff.revision, true, true);
					notice = true;
				}
				ProjectWorkspaceHandoffLocked();
			}
			// committed 已写回后再放开 PPT 场景发布：进入成功时 PPT 轮询走“返回 PPT 暂存页”分支。
			whiteboardEnteringInFlight.store(false, std::memory_order_release);
			(void)SetProductWorkspaceTransitionPending(active.revision, false, active.hostGeneration);
			if (notice) Inkeys::UI::Setting::QueueWorkspaceTransitionFailureNotice(active.revision,
				active.desired == Workspace::Whiteboard, true);
			Inkeys::UI::Bar::SetWhiteboardActive(actual == Workspace::Whiteboard);
			Inkeys::UI::Bar::RefreshToolState();
			Inkeys::UI::Freeze::SetWhiteboardActive(actual == Workspace::Whiteboard);
			Inkeys::UI::Ppt::PublishPresentationVisible(actual == Workspace::Presentation);
			SetProductActivationAllowed(actual == Workspace::Whiteboard);
			if (committed && actual != Workspace::Whiteboard)
				(void)CompleteWhiteboardReturnFocus(Inkeys::Business::QueuePptFocusRequest);
			whiteboardOperation.reset();
			continue;
		}
		auto request = ConsumeNativeWhiteboardRequests();
		// Host 重启不能继承旧消费者的 Frame/工具/fence 回执。
		if (ProductRunning() && snapshot.hostGeneration != observedHostGeneration)
		{
			observedHostGeneration = snapshot.hostGeneration;
			request = RequestWorkspace(request.desired, request.minimized, true);
		}
		if (request.desired != Workspace::Whiteboard && request.desired != CurrentPrimaryWorkspace())
			request = RequestWorkspace(CurrentPrimaryWorkspace(), request.minimized);

		if (nativeOperation && (!request.pending || request.failed || !nativeOperation->stillDesired()))
		{
			// Cancel 只撤意图；Executing 仍持有真实恢复责任，必须先等其退休再开始新窗口事务。
			if (!CancelWorkspaceNativeAndRetired(nativeOperation->receipt)) continue;
			nativeOperation.reset(); prepared.reset(); completedNative.reset();
		}
		if (nativeOperation && nativeOperation->NoteExecutingTimeout())
		{
			FailWorkspaceRequest(request.revision, nativeOperation->completing
				? WorkspaceFailureKind::NativeComplete : WorkspaceFailureKind::NativePrepare);
			request = ReadWorkspaceHandoff();
		}
		else if (nativeOperation && nativeOperation->timeoutNoted && !request.failed &&
			nativeOperation->receipt.Phase() == CommandPhase::Executing &&
			request.Exhausted(nativeOperation->completing ? WorkspaceFailureKind::NativeComplete
				: WorkspaceFailureKind::NativePrepare, WorkspaceHandoff::Clock::now()))
		{
			// 超时后仍卡在 Executing 时等待分支不再调用 Fail；到期在此判死并发通知，在途操作仍由上方等其退休后清理。
			FailWorkspaceRequest(request.revision, nativeOperation->completing
				? WorkspaceFailureKind::NativeComplete : WorkspaceFailureKind::NativePrepare);
			request = ReadWorkspaceHandoff();
		}
		if (completedNative && !completedNative->Current())
		{ completedNative.reset(); prepared.reset(); }

		if (request.pending && request.desired == Workspace::Whiteboard && request.committed == request.desired &&
			snapshot.environmentTarget.workspace == Workspace::Whiteboard && !service.WhiteboardWindowMinimized())
		{
			// 在上一笔提交前排队的重复进入已由同一独立目标满足。
			std::scoped_lock lock(stateModeTransitionMutex);
			if (CommitWorkspaceHandoffLocked(request.revision, true, true, false))
				(void)SetProductWorkspaceTransitionPending(request.revision, false, snapshot.hostGeneration);
			continue;
		}
		const bool closeMinimized = request.committedMinimized && !request.minimized &&
			request.desired != Workspace::Whiteboard && service.WhiteboardWindowMinimized();
		if (request.pending && (request.desired == Workspace::Whiteboard ||
			request.committed == Workspace::Whiteboard || closeMinimized))
		{
			if (!request.Ready(WorkspaceHandoff::Clock::now()) || !ProductRunning() || !CloseWorkspaceAdmission(request)) continue;
			request.hostGeneration = snapshot.hostGeneration;
			EnvironmentSwitchRequest switchRequest;
			switchRequest.id = request.revision;
			switchRequest.destination = request.desired;
			if (request.desired == Workspace::Presentation && !closeMinimized)
			{
				std::scoped_lock lock(workspaceHandoffMutex);
				if (returningPptEpoch != request.revision) continue;
				switchRequest.presentation = returningPptPage;
			}
			if (request.desired != Workspace::Whiteboard)
			{
				// 多屏 2：离开白板前先把（隐藏中的）画布窗口对移到目标工作区的宿主屏（PPT 为放映屏），
				// 目标首帧按新几何准备；SetBounds 自带成对回滚，失败时本轮重试。
				std::optional<Inkeys::Business::PptSessionToken> session;
				if (request.desired == Workspace::Presentation) session = Inkeys::Business::CapturePptInputSession();
				const auto host = ResolveCanvasHostBounds(request.desired, session);
				const HWND drawpad = service.Handle(WindowRole::Drawpad);
				const HWND auxiliary = service.Handle(WindowRole::DrawpadPresentation);
				RECT primary{}, presentation{};
				const RECT target = host.Rect();
				if (!host.Empty() && drawpad && auxiliary && GetWindowRect(drawpad, &primary) && GetWindowRect(auxiliary, &presentation)
					&& (!EqualRect(&primary, &target) || !EqualRect(&presentation, &target))
					&& !service.SetBounds(WindowRole::Drawpad, target))
				{
					// 计入原生准备的退避与失败预算，持续失败时按既有通知与重试处理，不让返回请求无限挂起。
					FailWorkspaceRequest(request.revision, WorkspaceFailureKind::NativePrepare);
					continue;
				}
			}
			{
				// 只恢复工具，工作区及页面由 S2 绘制线程在 T2 发布。
				std::scoped_lock lock(stateModeTransitionMutex);
				(void)RestoreWorkspaceStateModeLocked(request.desired);
				PublishDraw3StateLocked();
			}
			Inkeys::UI::PageControl::CancelPointerCapture();
			Inkeys::UI::Bar::CollapseAuxiliaryPanels(true);
			SetProductActivationAllowed(false);
			pageSwitching = false;
			sentPage = switchRequest.presentation;
			pptEnded = false;
			// 先于事务开始置位，避免 Begin 之后、置位之前被 PPT 发布插入。
			const bool entering = request.desired == Workspace::Whiteboard;
			if (entering) whiteboardEnteringInFlight.store(true, std::memory_order_release);
			if (whiteboardSwitch.Begin(std::move(switchRequest), request.minimized))
			{
				whiteboardOperation = request;
				tickNow = true;
			}
			else
			{
				if (entering) whiteboardEnteringInFlight.store(false, std::memory_order_release);
				FailWorkspaceRequest(request.revision, WorkspaceFailureKind::NativePrepare);
			}
			continue;
		}

		if (!request.pending)
		{
			if (request.committed == Workspace::Whiteboard && whiteboardSwitch.BeginRecreationIfRequested())
			{
				rebuildingBoard = true;
				tickNow = true;
				continue;
			}
			if (runtimeChanged || draw3PresentationRetryPending.load(std::memory_order_acquire))
				ReconcileDraw3Presentation();
			if (request.committed != Workspace::Whiteboard || request.committedMinimized) continue;
			if (pageSwitching)
			{
				const std::uint64_t completed = requestedPreviousPage
					? snapshot.previousPageCommandCount
					: snapshot.nextPageCommandCount;
				if (snapshot.currentPageIndex == requestedPageIndex ||
					completed != pageCommandCountBeforeRequest)
					pageSwitching = false;
			}
			if (!pageSwitching && !snapshot.commandScenePending && snapshot.workspace == Workspace::Whiteboard)
			{
				const bool previous = whiteboardPreviousRequested.exchange(
					false, std::memory_order_acq_rel);
				const bool next = whiteboardNextRequested.exchange(
					false, std::memory_order_acq_rel);
				if (previous && snapshot.currentPageIndex > 0)
				{
					requestedPageIndex = snapshot.currentPageIndex - 1;
					requestedPreviousPage = true;
					pageCommandCountBeforeRequest = snapshot.previousPageCommandCount;
					pageSwitching = Inkeys::Drawing::Draw3::PublishProductCommand(
						Inkeys::Drawing::Draw3::Bridge::CommandType::PreviousPage) ==
						Inkeys::Drawing::Draw3::Bridge::CommandResult::Accepted;
				}
				else if (next)
				{
					requestedPageIndex = snapshot.currentPageIndex + 1;
					requestedPreviousPage = false;
					pageCommandCountBeforeRequest = snapshot.nextPageCommandCount;
					pageSwitching = Inkeys::Drawing::Draw3::PublishProductCommand(
						Inkeys::Drawing::Draw3::Bridge::CommandType::NextPage) ==
						Inkeys::Drawing::Draw3::Bridge::CommandResult::Accepted;
				}
			}
			AcceptWhiteboardStyle(snapshot);
			continue;
		}

		const auto guard = [epoch = request.revision]() noexcept { return WorkspaceRequestCurrent(epoch); };
		if (!request.Ready(WorkspaceHandoff::Clock::now())) continue;
		if (preparedRevision != request.revision)
		{
			prepared.reset(); completedNative.reset();
			preparedRevision = request.revision;
			preparedProductRevision = 0;
		}
		// fatal 消费者可能已停：当前完整故障 token 允许安全隐藏退场，不能假装 normal ready。
		auto desired = ProductHost().ProductBridge().Snapshot();
		const bool currentFault = request.desired != Workspace::Whiteboard && snapshot.hostGeneration != 0 && snapshot.recovery.revision != 0;
		const bool fatalSafetyExit = currentFault && Draw3FatalRecoveryMatches(snapshot, desired);
		const bool stoppedSafetyExit = currentFault && !ProductRunning() && Draw3RecoveryNeedsUiRelease(snapshot, desired);
		const bool stoppedOrFatalSafetyExit = fatalSafetyExit || stoppedSafetyExit;
		if (!CloseWorkspaceAdmission(request) && !stoppedOrFatalSafetyExit) continue;
		const auto admitted = ReadWorkspaceHandoff();
		if (admitted.revision != request.revision) continue;
		request.hostGeneration = admitted.hostGeneration;
		if (!stoppedOrFatalSafetyExit && (request.hostGeneration == 0 || snapshot.hostGeneration != request.hostGeneration)) continue;
		if (preparedHostGeneration != request.hostGeneration)
		{
			prepared.reset(); completedNative.reset();
			preparedHostGeneration = request.hostGeneration;
		}
		if (!guard()) continue;

		if (uiPreparedRevision != request.revision)
		{
			// 新意图只收尾一次；同 ticket 的原生失败不反复折叠用户打开的面板。
			Inkeys::UI::PageControl::CancelPointerCapture();
			Inkeys::UI::Bar::CollapseAuxiliaryPanels(true);
			SetProductActivationAllowed(false);
			pageSwitching = false;
			uiPreparedRevision = request.revision;
		}
		if (!stoppedOrFatalSafetyExit)
		{
			(void)SwitchWorkspaceStateMode(request.desired, false, nullptr, nullptr, guard);
			desired = ProductHost().ProductBridge().Snapshot();
			if (desired.workspace != request.desired) continue; // PPT 由可信 session/target 发布。
		}
		bool basicControl = false;
		std::optional<Inkeys::Business::PptSessionToken> preparedSession;
		if (request.desired == Workspace::Presentation) preparedSession = Inkeys::Business::CapturePptInputSession();
		if (request.desired == Workspace::Presentation && !desired.presentationTarget)
		{
			std::optional<Inkeys::Business::PptSessionToken> control;
			{ std::scoped_lock lock(workspaceHandoffMutex); control = basicControlSession; }
			basicControl = control && preparedSession && Inkeys::Business::MatchesPptSession(*control, *preparedSession);
			if (basicControl) preparedSession = control;
		}
		const bool protectedExit = request.desired != Workspace::Whiteboard &&
			Draw3RecoveryNeedsUiRelease(snapshot, desired);
		const bool safeRelease = stoppedOrFatalSafetyExit || protectedExit;
		WorkspaceWindowPolicy policy{ request.revision, false,
			desired.selectionMode, basicControl || safeRelease || (
				desired.selectionMode && snapshot.workspace == request.desired &&
				!Inkeys::Drawing::Draw3::DrawpadHasVisibleContent(snapshot.currentPageHasContent, snapshot.laserVisible) &&
				snapshot.auxiliaryFullFrameClean
				&& Inkeys::Drawing::Draw3::HostModeUsesAuxiliarySelection(snapshot.presentationMode)), false,
			Inkeys::Drawing::Draw3::HostModeUsesAuxiliarySelection(snapshot.presentationMode) };
		// 准备阶段把画布窗口对移到目标工作区的宿主屏（PPT 为放映屏）；显示变化使策略不同，会取消并重新准备。
		policy.canvasBounds = ResolveCanvasHostBounds(request.desired, preparedSession);
		const auto nativeGuard = [epoch = request.revision, safeRelease, expected = snapshot.recovery,
			revision = desired.revision, generation = snapshot.hostGeneration, request, desired, preparedSession]() noexcept
		{
			if (!WorkspaceRequestCurrent(epoch)) return false;
			if (request.desired != Workspace::Whiteboard && !WorkspacePrimaryIdentityMatches(request, desired, preparedSession,
				Inkeys::Business::CapturePptInputSession())) return false;
			const auto current = ProductRuntimeSnapshot();
			return current.hostGeneration == generation && current.recovery == expected &&
				(safeRelease || (current.running && !current.consumerFatal)) &&
				ProductHost().ProductBridge().Snapshot().revision == revision;
		};
		const auto nativeFailed = [&](CommandPhase phase, WorkspaceFailureKind kind)
		{
			if (!guard()) return;
			// 取消/真实几何变化只欠重新准备，不属于当前 Native API 故障预算。
			if (phase != CommandPhase::Cancelled && phase != CommandPhase::Expired)
				FailWorkspaceRequest(request.revision, kind);
			prepared.reset(); completedNative.reset();
		};
		if (nativeOperation && (nativeOperation->policy != policy || !nativeOperation->stillDesired()))
		{
			if (!CancelWorkspaceNativeAndRetired(nativeOperation->receipt)) continue;
			nativeOperation.reset(); prepared.reset(); completedNative.reset();
		}
		if (prepared && (prepared->policy != policy || preparedProductRevision != desired.revision))
		{ prepared.reset(); completedNative.reset(); }
		if (!prepared)
		{
			if (!nativeOperation)
			{
				auto receipt = service.RequestPrepareWorkspaceWindowPolicy(policy, nativeGuard);
				if (!receipt) { nativeFailed(CommandPhase::Rejected, WorkspaceFailureKind::NativePrepare); continue; }
				nativeOperation = WorkspaceNativeOperation{std::move(receipt), policy, nativeGuard};
			}
			const auto phase = nativeOperation->receipt.Phase();
			if (WorkspaceNativePending(phase)) continue;
			auto operation = std::move(*nativeOperation); nativeOperation.reset();
			if (phase != CommandPhase::Committed) { nativeFailed(phase, WorkspaceFailureKind::NativePrepare); continue; }
			if (!operation.CanConsume(false)) continue;
			prepared = operation.receipt.Prepared();
			if (!prepared) { nativeFailed(CommandPhase::Rejected, WorkspaceFailureKind::NativePrepare); continue; }
			preparedProductRevision = desired.revision;
			// Prepare 真实提交并被消费才算本类别进展，不清零 Complete/Wait。
			NoteWorkspaceProgress(request.revision, WorkspaceFailureKind::NativePrepare);
			// Prepare 回执之后才读取实际目标 geometry；owner 从不等待 Host/背景/UI。
		}
		if (!guard()) continue;

		const auto& output = Bridge::SelectionUsesAuxiliaryOutput(desired.selectionMode, request.desired,
			Inkeys::Drawing::Draw3::HostModeUsesAuxiliarySelection(snapshot.presentationMode))
			? prepared->presentation.bounds : prepared->primary.bounds;
		if (!WorkspaceTargetReady(request, desired, snapshot, basicControl, safeRelease, output))
		{
			ObserveWorkspaceWait(waitTracker.Stalled(snapshot, request.revision),
				request.revision);
			continue;
		}

		if (!completedNative)
		{
			if (!nativeOperation)
			{
				const auto focusBefore = Inkeys::Business::CapturePptFocusRequest().foreground;
				const bool focusMayFallBack = false;
				auto receipt = service.RequestCompleteWorkspaceWindowPolicy(policy, *prepared, nativeGuard);
				if (!receipt) { nativeFailed(CommandPhase::Rejected, WorkspaceFailureKind::NativeComplete); continue; }
				nativeOperation = WorkspaceNativeOperation{std::move(receipt), policy, nativeGuard, true, focusBefore, focusMayFallBack};
			}
			const auto phase = nativeOperation->receipt.Phase();
			if (WorkspaceNativePending(phase)) continue;
			auto operation = std::move(*nativeOperation); nativeOperation.reset();
			if (phase != CommandPhase::Committed) { nativeFailed(phase, WorkspaceFailureKind::NativeComplete); continue; }
			if (!operation.CanConsume(true)) { prepared.reset(); continue; }
			completedNative = std::move(operation.receipt);
			NoteWorkspaceProgress(request.revision, WorkspaceFailureKind::NativeComplete);
			// 前台基线在本次 Complete 入队前捕获，仅其真实提交回执允许一次受控 fallback。
			if (!policy.whiteboard) RebaseWhiteboardReturnFocus(operation.focusBefore, operation.focusMayFallBack);
		}
		std::unique_lock finalModeLock(stateModeTransitionMutex);
		if (!nativeGuard() || !completedNative->Current()
			|| (!safeRelease && ProductHost().ProductBridge().Snapshot().revision != desired.revision)) continue;
		const auto completedRuntime = ProductRuntimeSnapshot();
		const bool completedTargetReady = (request.desired == Workspace::Whiteboard ||
			WorkspacePrimaryIdentityMatches(request, desired, preparedSession, Inkeys::Business::CapturePptInputSession())) &&
			WorkspaceTargetReady(request, desired, completedRuntime, basicControl, safeRelease, output);
		// 一个提交点：Bar/工具/基线观察同一版本；新请求在锁外继续保留其自己的 fence。
		if (!CommitWorkspaceHandoffLocked(request.revision, completedTargetReady, true,
			stoppedOrFatalSafetyExit)) continue;
		finalModeLock.unlock();
		Inkeys::UI::Bar::SetWhiteboardActive(policy.whiteboard);
		Inkeys::UI::Bar::RefreshToolState();
		Inkeys::UI::Freeze::SetWhiteboardActive(policy.whiteboard);
		Inkeys::UI::Ppt::PublishPresentationVisible(request.desired == Workspace::Presentation);
		SetProductActivationAllowed(policy.whiteboard && !request.minimized);
		(void)SetProductWorkspaceTransitionPending(request.revision, false, request.hostGeneration);
		if (!policy.whiteboard)
			(void)CompleteWhiteboardReturnFocus(Inkeys::Business::QueuePptFocusRequest);
		prepared.reset(); completedNative.reset();
	}
	// 退出后恢复责任仍由 Window owner 保留，不能在状态线程析构时伪造退休。
	if (nativeOperation) nativeOperation->receipt.Cancel();
}

bool GetStateMode_Discard(StateModeStruct_Discard* stateModeInfo)
{
	if (!stateModeInfo) return false;
	const auto stateMode = GetStateModeSnapshot();
	stateModeInfo->brushWidth = GetPenWidth(stateMode);
	stateModeInfo->brushColor = GetPenColor(stateMode);
	if (stateMode.StateModeSelect == StateModeSelectEnum::IdtPen)
		stateModeInfo->brushMode = stateMode.Pen.ModeSelect == PenModeSelectEnum::IdtPenHighlighter1 ? 2.0f : 1.0f;
	else if (stateMode.StateModeSelect == StateModeSelectEnum::IdtShape)
		stateModeInfo->brushMode = !IsOpenShapeTool(stateMode) ? 4.0f : 3.0f;
	else
		return false;
	return true;
}

int RunPenWidthStateProductionTest() noexcept
{
    try
    {
        using namespace Inkeys::Business::PenWidth;
        const auto require = [](bool ok) { if (!ok) throw 1; };
        Inkeys::config.Drawing.PaintDevice = 0;
        Context large{ 1, 0, 264.0, 2560, 1440 };
        ApplyPenWidthContext(large);
        RestorePenWidthSelections({}, {}, {});
        ChangeStateModeToPenTool(PenToolSelectionEnum::SoftPen);
        // 大屏中档 1.939 DIP 量化为 1.9 DIP；显式写入同样量化。
        require(std::abs(GetPenWidthMetrics(GetStateModeSnapshot()).idealCanvasWidthPx - 1.9 * 2.75) < 1e-9);
        auto revision = StateModeTransitionRevision();
        require(SetPenWidthPresetIfRevision(1, revision, false));
        require(GetPenWidthSelection(GetStateModeSnapshot()).source == Source::Preset);
        require(!SetPenWidthIfRevision(9.0, revision, false));
        require(SetPenWidth(1.9393939393939394, false));
        require(GetPenWidthSelection(GetStateModeSnapshot()).explicitDip == 1.9);
        const auto explicitState = GetStateModeSnapshot();
        const auto enteringDisplayRevision = StateModeTransitionRevision();
        large.effectiveDpi = 96.0;
        require(ApplyPenWidthContext(large));
        require(!SetPenWidthIfRevision(42.0, enteringDisplayRevision, false));
        require(explicitState.penWidthContext.effectiveDpi == 264.0
            && GetStateModeSnapshot().penWidthContext.effectiveDpi == 96.0);
        require(GetPenWidthSelection(GetStateModeSnapshot()).explicitDip == GetPenWidthSelection(explicitState).explicitDip);
        revision = StateModeTransitionRevision();
        require(!ApplyPenWidthContext(large) && revision == StateModeTransitionRevision());
        require(!SetPenWidth(0.0, false) && !SetPenWidth(-1.0, false) &&
            !SetPenWidth(std::numeric_limits<double>::quiet_NaN(), false) &&
            !SetPenWidth(std::numeric_limits<double>::infinity(), false) && !SetPenWidth(MaximumDip + 1, false));
        ChangeStateModeToPenTool(PenToolSelectionEnum::HardPen);
        require(GetPenWidthSelection(GetStateModeSnapshot()).explicitDip == GetPenWidthSelection(explicitState).explicitDip);
        ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
        require(GetPenWidthMetrics(GetStateModeSnapshot()).resolvedWidthDip == 5.0);
        std::puts("pen-width-state-production-test: PASS");
        return 0;
    }
    catch (...) { std::puts("pen-width-state-production-test: FAIL"); return 1; }
}
