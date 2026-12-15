#include <windows.h>
#include "../Inkeys/Inkeys/UI/Setting/Setting.Layout.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#include <cstddef>
#include <cstdint>
#include <future>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../Inkeys/Inkeys/Window/Window.CommandCompletion.h"
#include "../Inkeys/Inkeys/Window/Window.CandidateMailbox.h"
#include "../Inkeys/Inkeys/Window/Window.PresentationLease.h"
#include "../Inkeys/Inkeys/Window/Window.NativeEventMailbox.h"
#include "../Inkeys/Inkeys/Window/Window.ZOrderPolicy.h"
#include "../Inkeys/Inkeys/Window/Window.DiagnosticSnapshot.h"
#include "../Inkeys/Inkeys/Window/Window.SafetyOverride.h"
#include "../Inkeys/Inkeys/Window/Window.ShellFullscreen.h"
#include "../Inkeys/Inkeys/Window/Window.CanvasPolicy.h"

import Inkeys.Window;
import Inkeys.Startup.Progress;

namespace
{
	thread_local SIZE settingNativeMinimumTrack{};
	constexpr UINT kSettingOwnerProbe = WM_APP + 74;

	LRESULT CALLBACK SettingFrameTestProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (message == kSettingOwnerProbe)
		{
			auto* service = reinterpret_cast<Inkeys::Window::Service*>(lParam);
			return service->SetSettingOwnedByDrawpad(wParam != 0);
		}
		if (message == WM_GETMINMAXINFO && lParam)
		{
			auto& limits = *reinterpret_cast<MINMAXINFO*>(lParam);
			settingNativeMinimumTrack = { limits.ptMinTrackSize.x, limits.ptMinTrackSize.y };
			// 此小窗口只测客户区创建合同，隔离原生 caption 的最小宽度；产品最小尺寸不变。
			Inkeys::UI::Setting::ApplyWindowFrameMinimumTrack(limits, { 1, 1 });
			return 0;
		}
		if (message == WM_NCCALCSIZE && lParam)
		{
			// 测试复用产品 frame 度量，不能让默认原生 caption 再占一次客户区高度。
			RECT& rect = wParam ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0]
				: *reinterpret_cast<RECT*>(lParam);
			const RECT frame = Inkeys::Window::QuerySettingClientFrameInsets(hwnd, IsZoomed(hwnd) != FALSE);
			const auto client = Inkeys::UI::Setting::InsetWindowFrameRect(
				{ static_cast<int>(rect.left), static_cast<int>(rect.top),
					static_cast<int>(rect.right), static_cast<int>(rect.bottom) },
				{ static_cast<int>(frame.left), static_cast<int>(frame.top),
					static_cast<int>(frame.right), static_cast<int>(frame.bottom) });
			rect = { client.left, client.top, client.right, client.bottom };
			return 0;
		}
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}

	constexpr UINT kExitGateBlockOwner = WM_APP + 71;
	constexpr UINT kExitGateCapture = WM_APP + 72;
	constexpr UINT kExitGateReadCapture = WM_APP + 73;
	HANDLE exitGateEntered = nullptr;
	HANDLE exitGateRelease = nullptr;

	LRESULT CALLBACK ExitGateWindowProc(HWND hwnd, UINT message,
		WPARAM wParam, LPARAM lParam)
	{
		if (message == kExitGateBlockOwner)
		{
			if (exitGateEntered) SetEvent(exitGateEntered);
			if (exitGateRelease) (void)WaitForSingleObject(exitGateRelease, 5000);
			return 0;
		}
		if (message == kExitGateCapture)
		{
			(void)SetCapture(hwnd);
			return GetCapture() == hwnd;
		}
		if (message == kExitGateReadCapture)
			return reinterpret_cast<LRESULT>(GetCapture());
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}

	constexpr UINT kSettingShutdownOnShow = WM_APP + 75;
	constexpr UINT kSettingNativeHide = WM_APP + 76;
	thread_local Inkeys::Window::Service* settingShutdownOnShow = nullptr;

	LRESULT CALLBACK SettingCaptureProbeProc(HWND hwnd, UINT message,
		WPARAM wParam, LPARAM lParam)
	{
		if (message == kSettingNativeHide)
		{
			ShowWindow(hwnd, SW_HIDE);
			return !IsWindowVisible(hwnd);
		}
		if (message == kSettingShutdownOnShow)
		{
			settingShutdownOnShow = reinterpret_cast<Inkeys::Window::Service*>(lParam);
			return 0;
		}
		if (message == WM_SHOWWINDOW && wParam && settingShutdownOnShow)
		{
			auto* service = settingShutdownOnShow;
			settingShutdownOnShow = nullptr;
			(void)SetCapture(hwnd);
			service->BeginShutdown();
		}
		// 此测试窗口只核验 WindowService，不模拟完整 Setting/ImGui 会话。
		if (message == WM_CAPTURECHANGED) return 0;
		return ExitGateWindowProc(hwnd, message, wParam, lParam);
	}

	template<std::size_t WindowCount>
	[[nodiscard]] bool ContainsWindow(
		const std::array<HWND, WindowCount>& windows, HWND candidate) noexcept
	{
		for (const HWND hwnd : windows)
			if (hwnd == candidate) return true;
		return false;
	}

	[[nodiscard]] int ZOrderIndex(HWND target) noexcept
	{
		int index = 0;
		for (HWND hwnd = GetTopWindow(nullptr); hwnd;
			hwnd = GetWindow(hwnd, GW_HWNDNEXT), ++index)
		{
			if (hwnd == target) return index;
		}
		return -1;
	}

	template<std::size_t WindowCount>
	[[nodiscard]] bool HasConsistentOwnerBand(
		const std::array<HWND, WindowCount>& windows, bool topmost) noexcept
	{
		for (const HWND hwnd : windows)
		{
			if (!hwnd || !IsWindow(hwnd)
				|| ((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) != topmost)
				return false;
			const HWND owner = GetWindow(hwnd, GW_OWNER);
			if (ContainsWindow(windows, owner)
				&& (ZOrderIndex(hwnd) < 0 || ZOrderIndex(hwnd) >= ZOrderIndex(owner)))
				return false;
		}
		return true;
	}

	[[nodiscard]] bool IsAbove(HWND hwnd, HWND reference) noexcept
	{
		const int index = ZOrderIndex(hwnd);
		return index >= 0 && index < ZOrderIndex(reference);
	}

	template<std::size_t WindowCount>
	[[nodiscard]] bool IsOwnerTreeBelow(
		const std::array<HWND, WindowCount>& windows, HWND reference) noexcept
	{
		const int referenceIndex = ZOrderIndex(reference);
		if (referenceIndex < 0) return false;
		for (const HWND hwnd : windows)
		{
			const int index = ZOrderIndex(hwnd);
			if (index <= referenceIndex) return false;
		}
		return true;
	}
}


int RunCanvasPolicyTests()
{
	using namespace Inkeys::Window::Detail;
	int failures = 0;
	auto check = [&](bool passed, const char* name)
	{
		if (!passed) { ++failures; std::cerr << "FAIL canvas policy: " << name << '\n'; }
	};
	// 不创建 HWND，故障点与 owner 执行的是同一个实际样式事务。
	struct ClickThroughState
	{
		LONG_PTR style = WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
		bool pending = false, applying = false;
		std::uint64_t epoch = 1;
	};
	struct ClickThroughOperations
	{
		ClickThroughState& state;
		std::uint64_t epoch = 1;
		bool failRead = false, failWrite = false, failCommit = false;
		unsigned writes = 0, commits = 0;
		std::function<void()> beforeWrite;
		std::function<void()> afterWrite;
		std::function<void()> afterCommit;
		bool StillDesired() const { return epoch == state.epoch; }
		bool ReadStyle(LONG_PTR& value) const { value = state.style; return !failRead; }
		bool WriteStyle(LONG_PTR value)
		{
			++writes;
			if (failWrite) return false;
			if (beforeWrite) beforeWrite();
			state.style = value;
			if (afterWrite) afterWrite();
			return true;
		}
		bool CommitStyle()
		{
			++commits;
			if (afterCommit) afterCommit();
			return !failCommit;
		}
	};
	ClickThroughState clickState;
	ClickThroughOperations click{ clickState };
	check(ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click) && !click.writes && !click.commits,
		"same actual style performs no redundant Win32 mutation");
	check(ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, click) && click.writes == 1
		&& click.commits == 1 && clickState.style == WS_EX_NOACTIVATE && !clickState.pending,
		"clear click-through preserves unrelated extended styles");
	clickState.style |= WS_EX_TRANSPARENT;
	check(ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, click) && click.writes == 2,
		"external style drift is repaired without stale HWND or bool cache");
	click.failRead = true;
	check(!ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click) && click.writes == 2,
		"failed actual style read never fabricates success");
	click.failRead = false; click.failWrite = true;
	check(!ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click) && clickState.pending,
		"failed style write retains retry responsibility");
	click.failWrite = false; click.failCommit = true;
	check(!ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click) && clickState.pending,
		"failed FRAMECHANGED retains retry responsibility after style bit changed");
	const auto writesBeforeRetry = click.writes;
	const auto commitsBeforeRetry = click.commits;
	click.failCommit = false;
	check(ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click) && !clickState.pending
		&& click.writes == writesBeforeRetry && click.commits == commitsBeforeRetry + 1,
		"same-valued retry completes previously failed FRAMECHANGED");
	++clickState.epoch;
	check(!ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, click)
		&& (clickState.style & WS_EX_TRANSPARENT) && click.writes == writesBeforeRetry,
		"retired tool or whiteboard request cannot mutate current owner style");
	click.epoch = clickState.epoch;
	click.afterCommit = [&] { clickState.style |= WS_EX_TRANSPARENT; };
	check(!ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, click) && clickState.pending,
		"successful APIs with mismatched actual style keep retry pending");
	click.afterCommit = {};
	check(ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, click) && !clickState.pending,
		"later retry verifies and completes actual writable state");
	// 三个真实同步重入窗口：WM_STYLECHANGING、WM_STYLECHANGED、FRAMECHANGED。
	for (int boundary = 0; boundary < 3; ++boundary)
	{
		click.epoch = clickState.epoch;
		bool nestedApplied = true;
		const auto reenter = [&]
		{
			++clickState.epoch;
			ClickThroughOperations latest{ clickState, clickState.epoch };
			nestedApplied = ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, latest);
		};
		if (boundary == 0) click.beforeWrite = reenter;
		else if (boundary == 1) click.afterWrite = reenter;
		else click.afterCommit = reenter;
		check(!ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click)
			&& !nestedApplied && !clickState.applying && clickState.pending,
			"nested owner request cannot acknowledge before outer style API returns");
		click.beforeWrite = {}; click.afterWrite = {}; click.afterCommit = {};
		ClickThroughOperations latest{ clickState, clickState.epoch };
		check(ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, latest)
			&& !(clickState.style & WS_EX_TRANSPARENT) && !clickState.pending && !clickState.applying,
			"latest writable intent retries after outer owner frame retires");
	}
	click.epoch = clickState.epoch;
	click.afterWrite = [] { throw 1; };
	bool interrupted = false;
	try { (void)ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click); }
	catch (...) { interrupted = true; }
	check(interrupted && !clickState.applying && clickState.pending,
		"owner exception clears applying scope while preserving unfinished style responsibility");
	click.afterWrite = {};
	check(ApplyCanvasClickThrough(false, clickState.pending, clickState.applying, click),
		"owner can retry after exception without a permanently latched applying flag");
	ClickThroughState otherRole;
	ClickThroughOperations other{ otherRole };
	bool otherApplied = false;
	click.beforeWrite = [&]
	{ otherApplied = ApplyCanvasClickThrough(false, otherRole.pending, otherRole.applying, other); };
	check(ApplyCanvasClickThrough(true, clickState.pending, clickState.applying, click) && otherApplied,
		"independent HWND roles do not share a global reentry gate");
	// 原生意图只属于独立白板 HWND。解码后交给同一状态机，放映中也允许最小化。
	{
		using namespace Inkeys::Window;
		WhiteboardWindowMachine machine;
		machine.CreatedHidden();
		check(machine.Begin(1, WhiteboardWindowState::Shown), "prepare independent whiteboard for native commands");
		(void)machine.Finish(1, true);
		const auto minimize = DecodeWhiteboardIntent(WM_SYSCOMMAND, SC_MINIMIZE, false);
		const auto close = DecodeWhiteboardIntent(WM_CLOSE, 0, false);
		check(minimize && machine.Request(*minimize) == minimize && machine.Current() == WhiteboardWindowState::Shown,
			"system minimize publishes intent and preserves the shown board pending commit");
		check(close && machine.Request(*close) == close && machine.Current() == WhiteboardWindowState::Shown,
			"window close publishes intent and preserves the independent window pending commit");
	}
	const RECT screen{ -1920, -1080, 0, 0 };
	const HWND generation = reinterpret_cast<HWND>(static_cast<UINT_PTR>(1));
	CanvasPolicyKey key{ generation, screen, screen, false };
	const RECT originalBounds = key.bounds;
	// 角色 × 开关：白板恒全屏；辅助前置窗恒保留底行；Drawpad 仅在“非全屏”开关开启时保留。
	for (const bool whiteboard : { false, true })
		for (const bool presentationSurface : { false, true })
			for (const bool drawpadNonFullscreen : { false, true })
			{
				const bool keep = ResolveCanvasKeepNonFullscreen(whiteboard, presentationSurface, drawpadNonFullscreen);
				check(keep == (!whiteboard && (presentationSurface || drawpadNonFullscreen)),
					"canvas keep-non-fullscreen matrix");
				key.whiteboard = whiteboard;
				key.keepNonFullscreen = keep;
				CanvasRegion region;
				check(BuildCanvasRegion(key, nullptr, region), "build scene region");
				check(!region.Get() || PtInRegion(region.Get(), 17, 1078), "penultimate physical row retained");
				check(keep ? !PtInRegion(region.Get(), 17, 1079) : !region.Get(),
					"only non-fullscreen canvases exclude last physical row");
				check(CanvasNonRudeValue(keep, nullptr) ==
					(keep ? reinterpret_cast<HANDLE>(TRUE) : nullptr), "scene NonRude intent");
				check(EqualRect(&key.bounds, &originalBounds), "policy preserves full HWND/client geometry");
			}
	check(!ResolveCanvasKeepNonFullscreen(false, false, false),
		"desktop/ppt Drawpad defaults to fullscreen so edge gestures can be suppressed");
	key.whiteboard = false;
	key.keepNonFullscreen = true;
	auto fullscreenKey = key;
	fullscreenKey.keepNonFullscreen = false;
	check(fullscreenKey != key, "toggling the non-fullscreen preference invalidates the applied policy");
	check(CanvasPolicyDiffersOnlyInFullscreen(std::optional<CanvasPolicyKey>(key), fullscreenKey)
		&& !CanvasPolicyDiffersOnlyInFullscreen(std::optional<CanvasPolicyKey>(key), key)
		&& !CanvasPolicyDiffersOnlyInFullscreen(std::nullopt, fullscreenKey),
		"only a fullscreen-intent change qualifies for the in-place policy update");
	{
		auto moved = fullscreenKey;
		moved.bounds.top -= 40;
		check(!CanvasPolicyDiffersOnlyInFullscreen(std::optional<CanvasPolicyKey>(key), moved),
			"geometry changes still use the hidden pair transaction");
	}
	const RECT expected{ 0, 1079, 1920, 1080 };
	const RECT excluded = CanvasBottomExclusion(key);
	check(EqualRect(&excluded, &expected), "negative monitor origin uses window-local physical row");
	const auto sameKey = key;
	check(sameKey == key, "desktop/ppt same policy key is idempotent");
	key.hwnd = reinterpret_cast<HWND>(static_cast<UINT_PTR>(2));
	check(key != sameKey, "recreated HWND never reuses prior applied generation");
	key = sameKey;
	key.bounds.top -= 40;
	check(key != sameKey && CanvasBottomExclusion(key).top == 1119,
		"real moved bounds invalidate applied policy without DIP scaling");
	key = sameKey;
	key.bounds.bottom = -1;
	const RECT alreadyExcluded = CanvasBottomExclusion(key);
	check(IsRectEmpty(&alreadyExcluded), "window already above edge needs no clipping");

	// 原有自定义形状在白板与失败回滚时均保留，不能将其误清成矩形。
	key = sameKey;
	CanvasRegion original(CreateRectRgn(8, 12, 1900, 1080));
	DWORD regionCount = 0;
	// 先完整预热相同批次，避免 GDI 的延迟初始化/回收使冷启动总数误报。
	for (int batch = 0; batch < 2; ++batch)
	{
		for (int repeat = 0; repeat < 64; ++repeat)
		{
			CanvasRegion clipped;
			check(BuildCanvasRegion(key, original.Get(), clipped)
				&& !PtInRegion(clipped.Get(), 0, 40) && PtInRegion(clipped.Get(), 16, 1078)
				&& !PtInRegion(clipped.Get(), 16, 1079), "clip intersects original custom region");
			CanvasRegion restored;
			auto whiteboardKey = key;
			whiteboardKey.whiteboard = true;
			whiteboardKey.keepNonFullscreen = false;
			check(BuildCanvasRegion(whiteboardKey, original.Get(), restored)
				&& EqualRgn(restored.Get(), original.Get()), "whiteboard copies original shape");
		}
		const DWORD currentCount = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
		if (batch == 0) regionCount = currentCount;
		else check(currentCount == regionCount,
			"region construction and snapshots release owned GDI resources");
	}
	key.bounds = { -2000, -1080, 80, 0 };
	CanvasRegion spanning;
	check(BuildCanvasRegion(key, nullptr, spanning)
		&& PtInRegion(spanning.Get(), 40, 1079)
		&& !PtInRegion(spanning.Get(), 80, 1079)
		&& PtInRegion(spanning.Get(), 2000, 1079), "only target monitor row intersection is excluded");

	struct PairOperations
	{
		struct WindowState
		{
			bool property = true;
			bool gap = true;
			bool visible = false;
			bool operator==(const WindowState&) const = default;
		};
		std::array<WindowState, 2> windows{ WindowState{ true, true, true }, WindowState{} };
		std::array<WindowState, 2> before{};
		std::vector<int> restoredOrder;
		int call = 0;
		int failCall = 0;
		bool failRollback = false;
		bool scene = false;
		bool target = true;
		bool enteredRollback = false;
		bool changedWhileVisible = false;
		int rollbackVisibilityRestores = 0;
		bool Passed() { return ++call != failCall; }
		bool Capture(std::size_t i)
		{
			before[i] = windows[i];
			return Passed();
		}
		bool Hide(std::size_t i)
		{
			if (!Passed()) return false;
			windows[i].visible = false;
			return true;
		}
		bool Apply(std::size_t i)
		{
			changedWhileVisible |= windows[0].visible || windows[1].visible;
			if (!Passed()) return false;
			windows[i].property = !target;
			if (!Passed()) return false;
			windows[i].gap = !target;
			return true;
		}
		bool ApplyScene()
		{
			if (!Passed()) return false;
			scene = target;
			return true;
		}
		bool RollbackScene() { scene = !target; return true; }
		bool RestoreVisibility(std::size_t i)
		{
			if (!Passed()) return false;
			if (enteredRollback) ++rollbackVisibilityRestores;
			windows[i].visible = before[i].visible;
			return true;
		}
		bool Restore(std::size_t i)
		{
			enteredRollback = true;
			restoredOrder.push_back(static_cast<int>(i));
			if (failRollback) return false;
			windows[i].property = before[i].property;
			windows[i].gap = before[i].gap;
			return true;
		}
	};
	PairOperations success;
	check(ApplyCanvasPairTransaction(2, success).succeeded && success.scene
		&& !success.windows[0].gap && !success.windows[1].gap
		&& !success.windows[0].property && !success.windows[1].property
		&& success.windows[0].visible && !success.windows[1].visible && !success.changedWhileVisible,
		"whiteboard commits both shapes/properties before restoring exclusive visibility");
	const int forwardCalls = success.call;
	auto whiteboardPolicyKey = sameKey;
	whiteboardPolicyKey.whiteboard = true;
	for (int failCall = 1; failCall <= forwardCalls; ++failCall)
	{
		PairOperations failure;
		const auto before = failure.windows;
		failure.failCall = failCall;
		const auto result = ApplyCanvasPairTransaction(2, failure);
		check(!result.succeeded && result.rollbackSucceeded && failure.windows == before && !failure.scene && !failure.changedWhileVisible,
			"any capture/hide/property/region/style/show step failure restores both canvases");
		if (failure.enteredRollback)
			check(failure.restoredOrder == std::vector<int>{ 1, 0 }
				&& failure.rollbackVisibilityRestores == 2, "trusted pair rollback restores in reverse order and then restores both visibility intents");
		// 完整恢复旧场景后，owner 的同场景检查必须跳过事务，不能周期性双隐藏/显示。
		std::optional<CanvasPolicyKey> applied = sameKey;
		const auto completion = ResolveCanvasPolicyCompletion(result, false, false);
		completion.UpdateApplied(applied, whiteboardPolicyKey);
		check(applied && *applied == sameKey && !completion.retry && !completion.dirty
			&& !CanvasPolicyNeedsUpdate(applied, sameKey),
			"same-geometry full rollback retains old policy and needs no owner retry or old-scene transaction");
	}
	// 首次应用失败不能将从未生效的目标登记为 applied；后续显式请求仍可重新应用。
	PairOperations firstApplication;
	firstApplication.failCall = 8;
	const auto firstResult = ApplyCanvasPairTransaction(2, firstApplication);
	std::optional<CanvasPolicyKey> initiallyEmpty;
	const auto firstCompletion = ResolveCanvasPolicyCompletion(firstResult, false, false);
	firstCompletion.UpdateApplied(initiallyEmpty, whiteboardPolicyKey);
	check(!initiallyEmpty && !firstCompletion.retry && !firstCompletion.dirty
		&& CanvasPolicyNeedsUpdate(initiallyEmpty, whiteboardPolicyKey),
		"initial full rollback keeps empty applied state eligible for a later explicit application");
	PairOperations changedBounds;
	changedBounds.failCall = 8;
	const auto boundsRollback = ApplyCanvasPairTransaction(2, changedBounds, false);
	check(!boundsRollback.succeeded && boundsRollback.rollbackSucceeded
		&& !changedBounds.windows[0].visible && !changedBounds.windows[1].visible,
		"old region rollback after changed bounds stays hidden until new geometry converges");
	std::optional<CanvasPolicyKey> movedApplied = sameKey;
	const auto movedCompletion = ResolveCanvasPolicyCompletion(boundsRollback, true, false);
	movedCompletion.UpdateApplied(movedApplied, whiteboardPolicyKey);
	check(!movedApplied && movedCompletion.retry && !movedCompletion.dirty
		&& CanvasPolicyNeedsUpdate(movedApplied, sameKey),
		"changed bounds invalidate old applied key and retain recovery retry after complete rollback");
	PairOperations rollbackFailure;
	rollbackFailure.failCall = 8; // 第二窗 property 已更新、region 失败。
	rollbackFailure.failRollback = true;
	const auto failedRollback = ApplyCanvasPairTransaction(2, rollbackFailure);
	check(!failedRollback.succeeded && !failedRollback.rollbackSucceeded
		&& !rollbackFailure.windows[0].visible && !rollbackFailure.windows[1].visible,
		"incomplete rollback never reveals mixed canvas policies");
	std::optional<CanvasPolicyKey> failedApplied = sameKey;
	const auto failedCompletion = ResolveCanvasPolicyCompletion(failedRollback, false, false);
	failedCompletion.UpdateApplied(failedApplied, whiteboardPolicyKey);
	check(!failedApplied && failedCompletion.retry && failedCompletion.dirty,
		"incomplete rollback clears applied key and retains scene repair plus owner retry");
	// 验证回滚过程本身不恢复可见性，不能只在末尾再次 Hide 后检查最终状态。
	PairOperations dirtyRollback;
	dirtyRollback.failCall = 8;
	const auto dirtyResult = ApplyCanvasPairTransaction(2, dirtyRollback, false);
	check(!dirtyResult.succeeded && dirtyResult.rollbackSucceeded
		&& dirtyRollback.enteredRollback && dirtyRollback.rollbackVisibilityRestores == 0
		&& !dirtyRollback.windows[0].visible && !dirtyRollback.windows[1].visible,
		"untrusted dirty canvas rollback never restores visibility even before owner retry");
	std::optional<CanvasPolicyKey> dirtyApplied = sameKey;
	const auto dirtyCompletion = ResolveCanvasPolicyCompletion(dirtyResult, false, true);
	dirtyCompletion.UpdateApplied(dirtyApplied, whiteboardPolicyKey);
	check(!dirtyApplied && dirtyCompletion.retry && dirtyCompletion.dirty,
		"previously dirty scene still needs owner repair after same-geometry complete rollback");
	// 已在故障隐藏中的旧 region 不可信；捕获失败也不能因未发生写入而停止恢复。
	PairOperations recoveryCapture;
	recoveryCapture.failCall = 1;
	const auto recoveryCaptureResult = ApplyCanvasPairTransaction(2, recoveryCapture, false);
	check(!recoveryCaptureResult.succeeded && recoveryCaptureResult.rollbackSucceeded,
		"recovery capture failure leaves transaction unmodified");
	const auto recoveryCompletion = ResolveCanvasPolicyCompletion(recoveryCaptureResult, true, true);
	recoveryCompletion.UpdateApplied(failedApplied, whiteboardPolicyKey);
	check(!failedApplied && recoveryCompletion.retry && recoveryCompletion.dirty,
		"recovery-hidden or capture-failed state keeps retry and unresolved style until real success");
	const auto recoveredCompletion = ResolveCanvasPolicyCompletion({ true, true }, true, true);
	recoveredCompletion.UpdateApplied(failedApplied, whiteboardPolicyKey);
	check(failedApplied && *failedApplied == whiteboardPolicyKey
		&& !recoveredCompletion.retry && !recoveredCompletion.dirty
		&& !CanvasPolicyNeedsUpdate(failedApplied, whiteboardPolicyKey),
		"successful recovery commits target policy and clears retry plus stale style repair");
	// 新的隐藏请求覆盖故障前的主表面快照；重试成功也不能重新揭开旧画布。
	std::optional<bool> recoveryVisible = true;
	bool recoveryIconic = true;
	NoteCanvasRecoveryHidden(recoveryVisible, recoveryIconic);
	PairOperations hiddenRetry;
	hiddenRetry.windows = rollbackFailure.windows;
	hiddenRetry.windows[0].visible = recoveryVisible.value_or(false);
	check(ApplyCanvasPairTransaction(2, hiddenRetry).succeeded
		&& !hiddenRetry.windows[0].visible && !hiddenRetry.windows[1].visible
		&& !recoveryIconic, "later Hidden request prevents failed-policy retry revealing old surface");
	std::optional<bool> noRecovery;
	NoteCanvasRecoveryHidden(noRecovery, recoveryIconic);
	check(!noRecovery, "ordinary hide does not fabricate pending recovery visibility");
	rollbackFailure.failRollback = false;
	rollbackFailure.before = {};
	rollbackFailure.windows[0].visible = true;
	check(ApplyCanvasPairTransaction(2, rollbackFailure).succeeded,
		"same scene request can reconcile after failed rollback");
	success.target = false;
	check(ApplyCanvasPairTransaction(2, success).succeeded && !success.scene
		&& success.windows[0].gap && success.windows[1].gap
		&& success.windows[0].property && success.windows[1].property,
		"whiteboard exit restores desktop/ppt gap and NonRude together");
	std::cout << "[CanvasPolicy] failures=" << failures << '\n';
	return failures;
}

namespace
{
	template<class Check>
	void CheckWhiteboardWindowState(const Check& check)
	{
		using namespace Inkeys::Window;
		using State = WhiteboardWindowState;
		using Source = WhiteboardIntentSource;
		using Intent = WhiteboardIntent;
		const WhiteboardIntentEvent minimize{ Intent::Minimize, Source::SystemCommand };
		const WhiteboardIntentEvent restore{ Intent::Restore, Source::SystemCommand };
		const WhiteboardIntentEvent close{ Intent::Close, Source::CloseMessage };
		const WhiteboardIntentEvent shellMin{ Intent::Minimize, Source::Size };
		const WhiteboardIntentEvent shellRestore{ Intent::Restore, Source::Size };
		check(DecodeWhiteboardIntent(WM_SYSCOMMAND, SC_MINIMIZE | 2, false) == minimize
			&& DecodeWhiteboardIntent(WM_SYSCOMMAND, SC_RESTORE, true) == restore
			&& DecodeWhiteboardIntent(WM_SYSCOMMAND, SC_CLOSE, true) == WhiteboardIntentEvent{ Intent::Close, Source::SystemCommand }
			&& DecodeWhiteboardIntent(WM_CLOSE, 0, false) == close, "whiteboard maps system commands and close source");
		check(DecodeWhiteboardIntent(WM_SIZE, SIZE_MINIMIZED, true) == shellMin
			&& DecodeWhiteboardIntent(WM_SIZE, SIZE_RESTORED, false) == shellRestore
			&& !DecodeWhiteboardIntent(WM_SIZE, SIZE_MINIMIZED, false)
			&& !DecodeWhiteboardIntent(WM_SIZE, SIZE_RESTORED, true)
			&& !DecodeWhiteboardIntent(WM_SIZE, SIZE_MAXIMIZED, false)
			&& !DecodeWhiteboardIntent(WM_ACTIVATE, WA_INACTIVE, false), "whiteboard verifies shell size and ignores deactivation");

		SettingOwnerPolicy owners;
		const SettingOwnerScene desktop{ SettingOwnerEnvironment::Desktop, 8 };
		const SettingOwnerIntent drawpad{ SettingOwnerTarget::Drawpad, 8 };
		const SettingOwnerIntent board{ SettingOwnerTarget::Whiteboard, 10 };
		const SettingOwnerIntent rebuilt{ SettingOwnerTarget::Whiteboard, 11 };
		owners.PublishTool(true);
		check(owners.Resolve(desktop) == drawpad && owners.Begin(1, { SettingOwnerEnvironment::Whiteboard, 10 }, drawpad)
			&& owners.Active().environment == SettingOwnerEnvironment::Desktop && owners.Requested(1, false) == board,
			"setting owner stages whiteboard without changing active environment");
		owners.PublishTool(false);
		check(owners.Requested(1, false) == board && owners.Requested(1, true) == drawpad,
			"selection tool cannot supersede staged owner or T0 snapshot");
		owners.Finish(1, true);
		check(owners.Resolve(owners.Active()) == board && owners.Begin(2, { SettingOwnerEnvironment::Whiteboard, 11 }, board)
			&& owners.Requested(2, false) == rebuilt && owners.Requested(2, true) == board && !owners.Requested(1, false),
			"same-environment replacement distinguishes owner generations");
		owners.Finish(2, false);
		check(owners.Resolve(owners.Active()) == board && owners.Begin(3, { SettingOwnerEnvironment::Presentation, 8 }, board)
			&& owners.Requested(3, false) == SettingOwnerIntent{}, "rollback keeps old generation and PPT selection detaches");
		owners.Finish(3, true);
		owners.PublishTool(true);
		check(owners.Resolve(owners.Active()) == drawpad, "PPT drawing attaches to current drawpad generation");
		owners.PublishTool(false);
		check(owners.Begin(4, {SettingOwnerEnvironment::Presentation, 8}, board) &&
			owners.Requested(4, false) == SettingOwnerIntent{}, "return to slide show stages selection owner");
		owners.PresentationEnded(4);
		owners.PublishTool(true);
		check(owners.Requested(4, false) == drawpad && owners.Requested(4, true) == board,
			"slide show end uses desktop tool for T5a and preserves original rollback owner");
		owners.Finish(4, true);
		check(owners.Active().environment == SettingOwnerEnvironment::Desktop, "slide show end commits desktop owner scene");

		using Candidate = WhiteboardCandidateAction;
		WhiteboardCandidateMachine candidate;
		check(candidate.Begin(51) && !candidate.Begin(52) && !candidate.Allows(52, Candidate::Show)
			&& !candidate.Allows(51, Candidate::PrepareCommit) && !candidate.Allows(51, Candidate::Commit)
			&& candidate.Allows(51, Candidate::Discard), "hidden replacement accepts only its transaction");
		candidate.Applied(Candidate::Discard);
		check(candidate.Begin(52) && candidate.Allows(52, Candidate::Show), "discard releases the candidate slot");
		candidate.Applied(Candidate::Show);
		check(candidate.Allows(52, Candidate::PrepareCommit), "shown replacement can prepare handoff");
		candidate.Applied(Candidate::PrepareCommit);
		check(candidate.Allows(52, Candidate::Commit) && !candidate.Allows(52, Candidate::Hide)
			&& !candidate.Allows(52, Candidate::Discard), "prepared replacement cannot remove the only visible window");
		candidate.Applied(Candidate::Restore);
		check(candidate.Allows(52, Candidate::Hide) && !candidate.Allows(52, Candidate::Commit), "rollback restores the old generation first");
		candidate.Applied(Candidate::Hide);
		check(!candidate.Allows(52, Candidate::PrepareCommit) && candidate.Allows(52, Candidate::Discard),
			"hidden rolled back replacement can retire");
		candidate.Applied(Candidate::Discard);
		check(!candidate.Allows(52, Candidate::Show), "retired transaction cannot reshow replacement");

		WhiteboardWindowMachine machine;
		check(machine.Current() == State::Closed && !machine.Request(close), "closed whiteboard ignores requests");
		machine.CreatedHidden();
		check(machine.Current() == State::Opening && machine.Begin(1, State::Shown)
			&& machine.MatchesNativeReceipt(1, shellRestore) && !machine.Finish(1, true)
			&& machine.Current() == State::Shown, "whiteboard commits opening once");
		check(machine.Request(minimize) == minimize && machine.Request(close) == close
			&& machine.Current() == State::Shown, "unconsumed whiteboard intents preserve shown state");
		check(machine.Begin(2, State::Minimized) && machine.MatchesNativeReceipt(2, shellMin)
			&& !machine.MatchesNativeReceipt(1, close) && !machine.MatchesNativeReceipt(2, close) && !machine.Finish(1, true)
			&& !machine.Finish(2, true) && machine.Current() == State::Minimized,
			"whiteboard native transaction acknowledgements and stale ids do not emit intents");
		auto minimized = machine;
		check(machine.Request(close) == close && machine.Begin(3, State::Closed)
			&& machine.Current() == State::Closing && !machine.Finish(3, true)
			&& machine.Current() == State::Closed, "whiteboard closes from minimized without restoring");

		machine = minimized;
		check(machine.Request(restore) == restore && machine.Begin(4, State::Shown)
			&& machine.Current() == State::Restoring && !machine.Request(restore)
			&& !machine.Request(close) && machine.RestoringWithCloseQueued() && !machine.Request(minimize)
			&& machine.RestoringWithCloseQueued() && machine.Finish(4, false) == close
			&& !machine.RestoringWithCloseQueued()
			&& machine.Current() == State::Minimized, "whiteboard close takes priority during restore rollback");
		check(machine.Begin(5, State::Shown) && !machine.Request(minimize)
			&& !machine.Request(restore) && !machine.Finish(5, true) && machine.Current() == State::Shown,
			"whiteboard drops a superseded minimize when latest intent is already satisfied");
		check(machine.Begin(6, State::Minimized) && !machine.Request(minimize)
			&& !machine.Request(shellRestore) && machine.Finish(6, true) == shellRestore
			&& machine.Current() == State::Minimized, "whiteboard emits latest queued intent and source after commit");
		machine = minimized;
		check(machine.Begin(7, State::Shown) && !machine.Request(minimize) && !machine.Request(close)
			&& !machine.Request(restore) && machine.Finish(7, true) == close && machine.Current() == State::Shown,
			"late close follows committed restore and targets the shown board");
		check(machine.Begin(8, State::Shown) && !machine.Finish(8, true)
			&& machine.Begin(9, State::Minimized) && !machine.Request(close)
			&& machine.Finish(9, true) == close && machine.Current() == State::Minimized,
			"whiteboard pending minimize delivers close directly");
	}

	template<class Check>
	void CheckWhiteboardCursorPolicy(const Check& check)
	{
		using namespace Inkeys::Window;
		using Cursor = WhiteboardCursor;
		constexpr std::array sources{ WhiteboardPointer::Mouse, WhiteboardPointer::Pen, WhiteboardPointer::Touch };
		constexpr std::array resting{ Cursor::SystemHandOpen, Cursor::SystemDefault, Cursor::None };
		constexpr std::array dragging{ Cursor::SystemHandGrab, Cursor::SystemDefault, Cursor::None };
		for (std::size_t i = 0; i < sources.size(); ++i)
		{
			for (bool whiteboard : { false, true })
				for (bool selection : { false, true })
				{
					const bool moveMode = whiteboard && selection;
					check(ResolveWhiteboardCursor(whiteboard, selection, sources[i], false) == (moveMode ? resting[i] : Cursor::CanvasCursor)
						&& ResolveWhiteboardCursor(whiteboard, selection, sources[i], true) == (moveMode ? dragging[i] : Cursor::CanvasCursor),
						"whiteboard cursor policy matrix");
				}
		}
		using MetricsForDpi = int (WINAPI*)(int, UINT);
		const auto metrics = reinterpret_cast<MetricsForDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi"));
		for (UINT dpi : { 96u, 144u, 192u })
		{
			const SIZE actual = QueryWhiteboardCursorSize(dpi);
			check(actual.cx == (metrics ? metrics(SM_CXCURSOR, dpi) : GetSystemMetrics(SM_CXCURSOR))
				&& actual.cy == (metrics ? metrics(SM_CYCURSOR, dpi) : GetSystemMetrics(SM_CYCURSOR)),
				"whiteboard cursor uses system metrics at requested dpi");
		}
	}
}

int RunWindowCommandCompletionTests()
{
	using namespace Inkeys::Window::Detail;
	int failures = 0;
	const auto check = [&](bool passed, const char* name)
	{
		if (!passed) { ++failures; std::cerr << "FAIL " << name << '\n'; }
	};
	CheckWhiteboardWindowState(check);
	CheckWhiteboardCursorPolicy(check);
	{
		const auto event = FormatWhiteboardWindowEvent({ "enter", 21, "shown", "committed", "desktop", "whiteboard",
			"Whiteboard", "Drawpad,Bar", true, true, "Whiteboard", 17 });
		check(event == "[WhiteboardWindow] event=enter tx=21 state=shown result=committed from=desktop to=whiteboard "
			"shown=[Whiteboard] hidden=[Drawpad,Bar] taskbar=present fullscreen=1 setting=owner:Whiteboard elapsedMs=17",
			"whiteboard event log formats every field in order");
		const auto rollback = FormatWhiteboardWindowEvent({ "enter", 0, "closed", "rolled-back-A", "ppt", "whiteboard",
			{}, {}, false, false, {}, 0 });
		check(rollback == "[WhiteboardWindow] event=enter tx=0 state=closed result=rolled-back-A from=ppt to=whiteboard "
			"shown=[] hidden=[] taskbar=absent fullscreen=0 setting=none elapsedMs=0",
			"whiteboard event log formats empty role lists and absent window state");
		bool active = false;
		check(RecordFailureEdge(active, false) == FailureEdge::None &&
			RecordFailureEdge(active, true) == FailureEdge::Failed &&
			RecordFailureEdge(active, true) == FailureEdge::None &&
			RecordFailureEdge(active, false) == FailureEdge::Recovered &&
			RecordFailureEdge(active, false) == FailureEdge::None &&
			RecordFailureEdge(active, true) == FailureEdge::Failed,
			"whiteboard failure logging deduplicates ongoing failures and records recovery");
	}
	{
		using Mailbox = Inkeys::Window::Detail::CandidateMailbox<int, int, 4>;
		Mailbox box;
		const auto a = box.Publish(0, 1, 10);
		const auto b = box.Publish(0, 1, 20);
		check(a.revision && b.revision > a.revision && b.coalesced && b.depth == 1, "coalescing keeps one fixed slot");
		const auto latest = box.Take(0);
		check(latest && latest->candidate == 20 && box.Current(*latest) && !box.Take(0), "latest wins instead of playing history");
		const auto newer = box.Publish(0, 1, 30);
		check(!box.Current(*latest) && !box.Complete(*latest, 20) && !box.TryRead(0, b.revision), "late completion cannot overwrite new candidate");
		const auto pair = box.Publish(1, 6, 40);
		const auto inFlightPair = box.Take(1);
		check(inFlightPair && box.Current(*inFlightPair), "pair begins with both role revisions");
		check(box.Publish(2, 4, 50).revision && !box.Current(*inFlightPair), "one newer member cancels entire pair");
		box.Cancel(0, newer.revision);
		const auto cancelled = box.Take(0);
		check(cancelled && !box.Current(*cancelled), "cancelled queued candidate cannot execute");
		box.Cancel(2, pair.revision);
		const auto surviving = box.Take(2);
		check(surviving && box.Current(*surviving), "old cancellation cannot cancel newer revision");
		check(box.Complete(*surviving, 50) && box.TryRead(2, surviving->revision) == 50, "exact receipt only");
		check(box.Publish(1, 6, 70).revision && !box.TryRead(2, surviving->revision), "new pair invalidates prior singleton receipt");
		const auto oldReceipt = box.Publish(3, 8, 80);
		const auto beforePolicy = box.Take(3);
		check(beforePolicy && box.Complete(*beforePolicy, 80), "native state begins with complete receipt");
		box.InvalidateRoles(8);
		check(!box.Current(*beforePolicy) && !box.TryRead(3, oldReceipt.revision), "policy native mutation retires prior candidate receipt");
		const auto afterPolicy = box.Publish(3, 8, 90);
		check(afterPolicy.revision && box.Current(3, afterPolicy.revision), "new candidate can reconcile changed policy state");
		check(!Inkeys::Window::Detail::CandidatePumpHasWork(2, 2), "blocked recovery slot does not self-wake");
		check(Inkeys::Window::Detail::CandidatePumpHasWork(6, 2), "another free candidate slot can drain during recovery");
		box.Reset();
		check(!box.Current(*surviving) && !box.TryRead(2, surviving->revision), "reset invalidates old epoch");
		check(box.Publish(2, 4, 60).revision > surviving->revision, "reset never reuses revision");
	}
	{
		std::atomic<std::uint64_t> leases = 0;
		check(TryAcquirePresentationBits(leases, 3), "pair lease acquires both roles atomically");
		check(!TryAcquirePresentationBits(leases, 1) && !TryAcquirePresentationBits(leases, 6), "UI/native overlap cannot acquire a half pair");
		check(TryAcquirePresentationBits(leases, 4), "unrelated render client continues while pair owner holds lease");
		ReleasePresentationBits(leases, 3);
		check(leases.load() == 4 && TryAcquirePresentationBits(leases, 3), "retired pair releases only its own roles");
		ReleasePresentationBits(leases, 7);
		check(leases.load() == 0, "all presentation leases retire without leaked role bits");
		CandidateMailbox<int, int, 4> mailbox;
		const auto first = mailbox.Publish(0, 3, 11);
		const auto blocked = mailbox.Take(0);
		check(first.revision && blocked.has_value(), "geometry candidate enters owner dispatch");
		mailbox.Defer(*blocked);
		const auto replacement = mailbox.Publish(0, 3, 22);
		mailbox.Defer(*blocked);
		const auto latest = mailbox.Take(0);
		check(replacement.coalesced && latest && latest->candidate == 22 && !mailbox.Take(0), "lease delay still executes only latest geometry");
	}
	{
		auto completion = std::make_shared<CommandCompletion>(std::chrono::steady_clock::now() + std::chrono::seconds(1));
		auto result = std::make_shared<std::optional<Inkeys::Window::WorkspaceWindowPrepared>>();
		auto truth = std::make_shared<std::atomic<std::uint64_t>>(7);
		Inkeys::Window::WorkspaceWindowReceipt receipt(41,
			Inkeys::Window::CommandReceipt([completion] { return static_cast<Inkeys::Window::CommandPhase>(completion->Phase()); }, [completion] { completion->Cancel(); }),
			[result] { return *result; }, [truth] { return truth->load() == 7; });
		check(static_cast<bool>(receipt) && receipt.Revision() == 41 && !receipt.Prepared() && !receipt.Current(), "queued workspace request cannot expose prepared data");
		check(completion->Begin(), "async workspace owner begins exact request");
		result->emplace(); (*result)->policy.revision = 41;
		check(!receipt.Prepared(), "payload written before native terminal phase remains unavailable");
		check(completion->Commit(true) && receipt.Prepared() && receipt.Prepared()->policy.revision == 41 && receipt.Current(), "committed explicit workspace receipt exposes matched result");
		truth->fetch_add(1);
		check(!receipt.Current(), "later native workspace truth invalidates old completion proof");
		CommandCompletion expired(std::chrono::steady_clock::now() - std::chrono::milliseconds(1));
		check(expired.Phase() == CommandPhase::Expired && !expired.Begin(), "queued async deadline expires without caller blocking or owner Begin");
		CommandCompletion errors({});
		errors.RecordNativeFailure(ERROR_ACCESS_DENIED); errors.RecordNativeFailure(ERROR_CANCELLED);
		errors.RecordRollbackFailure(ERROR_GEN_FAILURE);
		check(errors.NativeError() == ERROR_ACCESS_DENIED && errors.RollbackError() == ERROR_GEN_FAILURE, "pair preserves first native failure independently of rollback failure");
	}
	{
		using Events = Inkeys::Window::Detail::NativeEventMailbox<std::array<std::uint64_t, 3>>;
		Events events; std::uint64_t previous = 0;
		for (std::uint64_t i = 1; i <= 10000; ++i)
		{
			const auto revision = events.Publish({ i % 4, i, i ^ 0x5a5a });
			check(revision != 0, "owner-delayed event mailbox always admits serialized pointer down");
			if (previous) check(!events.Current(previous), "newest pointer down wins across role order");
			previous = revision;
		}
		const auto latestEvent = events.Take();
		check(latestEvent && latestEvent->payload[1] == 10000 && latestEvent->payload[2] == (10000 ^ 0x5a5a)
			&& !events.Take(), "owner receives exact latest fixed identity payload once");
		events.Invalidate(); check(!events.Current(previous), "shutdown invalidates accepted native event identity");
	}
	{
		CandidateMailbox<int, int, 4> retired;
		const auto request = retired.Publish(0, 1, 1); const auto work = retired.Take(0);
		retired.RequestCancel(0, request.revision);
		int nativeCommits = 0;
		check(!retired.TryCommit(*work, [&] { ++nativeCommits; return true; }) && nativeCommits == 0,
			"cancellation before commit forces owner retirement instead of success");
		check(!retired.Defer(*work), "cancellation during lease deferral cannot lose retirement responsibility");
		check(retired.Complete(*work, -1) && retired.TryReadRetirement(0, request.revision) == -1 && !retired.TryRead(0, request.revision),
			"cancelled terminal geometry is readable only through retirement API");
		const auto next = retired.Publish(0, 1, 2); const auto committed = retired.Take(0);
		check(retired.TryCommit(*committed, [] { return true; }), "native transaction wins atomic commit boundary");
		retired.Cancel(0, next.revision); retired.RequestCancel(0, next.revision);
		check(retired.Complete(*committed, 2) && retired.TryRead(0, next.revision) == 2,
			"late cancellation preserves physically committed unread move");
	}
	for (const bool value : { false, true })
	{
		std::promise<bool> completion;
		auto result = completion.get_future();
		completion.set_value(value);
		check(WaitForCommandResult(result, std::chrono::steady_clock::now()
			+ std::chrono::seconds(1)) == value, "bounded command preserves result");
	}
	std::promise<bool> pending;
	auto result = pending.get_future();
	const auto start = std::chrono::steady_clock::now();
	const CommandDeadline deadline = start + std::chrono::milliseconds(20);
	check(!WaitForCommandResult(result, deadline), "stalled owner command times out");
	check(std::chrono::steady_clock::now() - start < std::chrono::seconds(2),
		"stalled owner wait stays bounded");
	check(CommandExpired(deadline), "late queued command is rejected");
	// 调用方已失败返回，队列仍能安全完成 promise；迟到成功不改变超时结果。
	pending.set_value(true);
	check(result.get(), "late completion remains safe after timeout");
	check(!CommandExpired({}), "ordinary commands have no startup deadline");
	std::promise<bool> ordinary;
	auto ordinaryResult = ordinary.get_future();
	ordinary.set_value(true);
	check(WaitForCommandResult(ordinaryResult, {}), "ordinary completion unchanged");
	{
		CommandCompletion queued(std::chrono::steady_clock::now() - std::chrono::milliseconds(1));
		check(!queued.Begin() && queued.Phase() == CommandPhase::Expired,
			"expired queued command never enters native mutation");
		CommandCompletion cancelled(std::chrono::steady_clock::now() + std::chrono::seconds(1));
		cancelled.Cancel();
		check(!cancelled.Begin() && cancelled.Phase() == CommandPhase::Cancelled,
			"cancelled queued command never executes");
		CommandCompletion executing(std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
		check(executing.Begin(), "owner begins current command");
		check(!executing.Wait() && executing.Phase() == CommandPhase::Executing && !executing.Current(),
			"in-flight timeout retains owner retirement responsibility");
		check(!executing.Commit(true), "late native success cannot commit expired intent");
		// 模拟恢复失败：回执不能在物理恢复完成之前变成终态。
		check(executing.Phase() == CommandPhase::Executing, "failed rollback retains executing receipt");
		executing.Retired();
		check(executing.Phase() == CommandPhase::Expired, "successful rollback retires expired command");
		CommandCompletion normal(std::chrono::steady_clock::now() + std::chrono::seconds(1));
		check(normal.Begin() && normal.Commit(true) && normal.Wait(), "normal command commits once");
		normal.Cancel();
		check(normal.Phase() == CommandPhase::Committed, "cancel after commit cannot undo terminal receipt");
		CommandCompletion old(std::chrono::steady_clock::now() + std::chrono::seconds(1));
		check(old.Begin(), "old command starts before newer intent");
		old.Cancel();
		check(!old.Commit(true) && old.Phase() == CommandPhase::Executing,
			"superseded in-flight operation remains uncommitted until restored");
		old.Retired();
		check(old.Phase() == CommandPhase::Cancelled, "superseded operation reaches cancelled after restore");
	}
	{
		using Environment = RootRaiseEnvironment;
		using State = RootRaiseState;
		using Edge = RootRaiseEdge;
		check(RootRaiseBand(Environment::Desktop, true) == HWND_TOPMOST
			&& RootRaiseBand(Environment::Ppt, true) == HWND_TOPMOST
			&& RootRaiseBand(Environment::Whiteboard, true) == nullptr
			&& RootRaiseBand(Environment::Desktop, false) == HWND_NOTOPMOST,
			"root policy chooses the desktop/PPT band and leaves the desktop root inactive on whiteboard");
		check(RootRaiseFlags == (SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)
			&& !(RootRaiseFlags & SWP_NOOWNERZORDER), "root raise keeps owner propagation enabled");
		check(RootRaiseNeedsSettle(true, false) && RootRaiseNeedsSettle(false, true)
			&& !RootRaiseNeedsSettle(false, false),
			"root raise settles only after a band change or a newly owned window");
		std::optional<RootRaiseOutcome> previous;
		check(RecordRootRaiseEdge(previous, {State::Failed, ERROR_ACCESS_DENIED}) == Edge::Failed,
			"first root raise failure is logged");
		check(RecordRootRaiseEdge(previous, {State::Failed, ERROR_ACCESS_DENIED}) == Edge::None,
			"repeated root raise failure is suppressed");
		check(RecordRootRaiseEdge(previous, {State::Failed, ERROR_INVALID_WINDOW_HANDLE}) == Edge::Failed,
			"root raise error change is logged");
		check(RecordRootRaiseEdge(previous, {State::Executed}) == Edge::Recovered
			&& RecordRootRaiseEdge(previous, {State::Executed}) == Edge::None,
			"root raise recovery is logged once");
		for (const auto state : {State::Suspended, State::NoRoot, State::Stale, State::EnvironmentInactive})
			check(RecordRootRaiseEdge(previous, {state}) == Edge::NotExecuted
				&& RecordRootRaiseEdge(previous, {state}) == Edge::None,
				"root raise not-executed reason is logged on change");
		check(RecordRootRaiseEdge(previous, {State::Executed}) == Edge::None,
			"successful root raise after a skip stays quiet");

		unsigned refreshes = 0;
		const auto failRootRaise = [&] { ++refreshes; return false; };
		check(PrepareDraw3WindowIdentity(true, failRootRaise, [] { return true; }) == Draw3WindowIdentity::Ready
			&& refreshes == 1, "startup proceeds after a failed root raise");
		check(PrepareDraw3WindowIdentity(false, failRootRaise, [] { return true; }) == Draw3WindowIdentity::DrawpadMismatch
			&& refreshes == 1, "startup stops on mismatched Drawpad identity before raising");
		check(PrepareDraw3WindowIdentity(true, failRootRaise, [] { return false; }) == Draw3WindowIdentity::WindowGeneration
			&& refreshes == 2, "startup stops if a window generation changes during refresh");
	}
	{
		using namespace Inkeys::Window;
		WindowDiagnosticSnapshot snapshot;
		snapshot.environment = "ppt";
		snapshot.overlayTopmost = true;
		snapshot.whiteboardMode = false;
		snapshot.minimized = true;
		WindowDiagnosticEntry window{ reinterpret_cast<HWND>(UINT_PTR{0x12}), 1,
			reinterpret_cast<HWND>(UINT_PTR{0x34}), true, false, true, { -1, 2, 30, 40 } };
		const std::array entries{ &snapshot.root, &snapshot.bar, &snapshot.drawpad,
			&snapshot.drawpadPresentation, &snapshot.whiteboard, &snapshot.magnifierHost };
		for (auto* entry : entries)
		{
			*entry = window;
			++window.generation;
		}
		snapshot.foreground = { reinterpret_cast<HWND>(UINT_PTR{0x56}), L"Slide\nShow", 900 };
		snapshot.foregroundIsCurrentProcess = false;
		snapshot.cursorPositionValid = true;
		snapshot.cursor = { -20, 45 };
		snapshot.hit = { reinterpret_cast<HWND>(UINT_PTR{0x78}), L"Hit\"Class", 1000 };
		snapshot.hitRootOwner = reinterpret_cast<HWND>(UINT_PTR{0x90});
		const auto line = Detail::FormatDiagnosticSnapshot(snapshot, { L"ppt", L"Pointer", true, false, true, 6, 7, 8 });
		const std::array roleNames{ L"Root", L"Bar", L"Drawpad", L"DrawpadPresentation", L"Whiteboard", L"MagnifierHost" };
		bool allRoles = true;
		for (std::size_t i = 0; i < roleNames.size(); ++i)
		{
			const std::wstring token = std::wstring(L" ") + roleNames[i]
				+ L"={hwnd=0x12 generation=" + std::to_wstring(i + 1)
				+ L" owner=0x34 visible=true iconic=false topmost=true rect=(-1,2,30,40)}";
			allRoles &= line.find(token) != std::wstring::npos;
		}
		const std::array fields{ L"foreground.hwnd=0x56", L"foreground.pid=900", L"foreground.class=\"Slide\\nShow\"",
			L"foreground.sameProcess=false", L"cursor.valid=true", L"cursor.position=(-20,45)", L"hit.hwnd=0x78",
			L"hit.pid=1000", L"hit.class=\"Hit\\\"Class\"", L"hit.rootOwner=0x90", L"draw3.workspace=ppt",
			L"draw3.backend=Pointer", L"draw3.running=true", L"draw3.selectionMode=false", L"draw3.presentationInputReady=true",
			L"draw3.inputDownPublished=6", L"draw3.inputMovePublished=7", L"draw3.inputTerminalPublished=8" };
		check(allRoles && line.starts_with(L"[WindowSnapshot] env=ppt overlayTopmost=true whiteboardMode=false minimized=true")
			&& std::all_of(fields.begin(), fields.end(), [&](const wchar_t* field) { return line.find(field) != std::wstring::npos; })
			&& line.find_first_of(L"\r\n") == std::wstring::npos
			&& line.find(L"title=") == std::wstring::npos && line.find(L"Title=") == std::wstring::npos,
			"window snapshot log includes every field on one line without window titles");
	}
	{
		using namespace Inkeys::Startup;
		const auto plan = Plan::ForStartup(true);
		ProgressTracker tracker(plan);
		for (unsigned index = 0; index < static_cast<unsigned>(Milestone::Count); ++index)
		{
			const auto milestone = static_cast<Milestone>(index);
			if (milestone != Milestone::InitialTopmostRefresh) (void)tracker.Complete(milestone);
		}
		check(tracker.GetSnapshot().completedUnits == plan.totalUnits,
			"startup progress reaches completion without a successful root refresh");
		check(tracker.Complete(Milestone::InitialTopmostRefresh)
			&& !tracker.Complete(Milestone::InitialTopmostRefresh)
			&& tracker.GetSnapshot().completedUnits == plan.totalUnits,
			"first late successful root refresh records the milestone exactly once");
	}
	{
		// 生产两次 owner 调用的步骤编排；原生几何/region/显隐的 Service 接线仍由源码复审。
		struct WorkspaceSteps
		{
			std::uint64_t windowGeneration = 1;
			bool replaceWindowOnBand = false;
			std::vector<int> steps;
			int fail = -1;
			bool current = true;
			std::uint64_t safetyRevision = 0;
			std::optional<std::uint64_t> preparedSafety;
			bool Current() const { return current && windowGeneration == 1 && (!preparedSafety || *preparedSafety == safetyRevision); }
			bool Step(int step) { steps.push_back(step); return fail != step; }
			bool WithdrawFullscreen() { return Step(0); }
			bool PrepareGeometry() { return Step(1); }
			bool ApplyMode() { return Step(2); }
			bool ApplyBand()
			{
				if (!Step(3)) return false;
				if (replaceWindowOnBand) ++windowGeneration;
				return true;
			}
			bool BlockInput() { return Step(4); }
			bool CapturePrepared() { if (!Step(5)) return false; preparedSafety = safetyRevision; return true; }
			bool ValidatePrepared() { return Step(6); }
			bool ApplyInput() { return Step(7); }
			bool ApplyVisibility() { return Step(8); }
			bool PublishFullscreen() { return Step(9); }
		};
		WorkspaceSteps staged;
		check(PrepareWorkspacePolicy(staged) && staged.steps == std::vector<int>({0,1,2,3,4,5}),
			"owner preparation applies the band before capturing a receipt without showing");
		staged.steps.clear();
		check(CompleteWorkspacePolicy(staged) && staged.steps == std::vector<int>({6,7,8,9}),
			"same request completion validates before input/visibility and publishes fullscreen last");
		for (int failure = 0; failure < 10; ++failure)
		{
			WorkspaceSteps failing; failing.fail = failure;
			const bool succeeded = failure < 6 ? PrepareWorkspacePolicy(failing) : CompleteWorkspacePolicy(failing);
			check(!succeeded && !failing.steps.empty() && failing.steps.back() == failure,
				"failed native stage stops later owner writes and never fabricates a prepared/completed receipt");
		}
		WorkspaceSteps staleStage;
		staleStage.replaceWindowOnBand = true;
		check(!PrepareWorkspacePolicy(staleStage) && staleStage.steps.back() == 3,
			"replacement generation during preparation cannot reach capture or final visibility");
		for (int cleanup = 0; cleanup < 2; ++cleanup)
		{
			WorkspaceSteps oldPrepared;
			check(PrepareWorkspacePolicy(oldPrepared), "prepare captures safety coverage identity");
			oldPrepared.steps.clear(); ++oldPrepared.safetyRevision;
			check(!CompleteWorkspacePolicy(oldPrepared) && oldPrepared.steps.empty(),
				"Hide or transparency accepted after prepare rejects old completion before input, Show or coverage clearing");
		}
	}
	{
		WindowSafetyOverride safety;
		check(safety.Latch(7, true, false), "first safety hide creates a physical protection revision");
		check(!safety.Latch(7, true, false), "identical hidden safety intent preserves workspace prepared revision");
		check(safety.Latch(7, false, true), "new clickthrough protection advances safety revision");
		check(!safety.Latch(7, true, true), "equivalent combined safety intent is idempotent");
		check(!safety.Visible(7, true) && (safety.Style(7, 0) & WS_EX_TRANSPARENT),
			"later safe hide and transparency survive old visible/input snapshot");
		check(safety.Visible(8, true) && safety.Style(8, 0) == 0,
			"reused HWND generation does not inherit an old safety override");
		safety.AllowShow(7);
		check(safety.Visible(7, true) && safety.ClickThrough(7),
			"committed newer show clears only visibility protection");
		safety.AllowInput(8);
		check(safety.ClickThrough(7), "different generation cannot clear input protection");
		safety.AllowInput(7);
		check(!safety.ClickThrough(7), "committed newer input intent can clear matching protection");
	}
	{
		// 只驱动生产邮箱和固定目标策略；不创建窗口、不启动 Shell COM worker。
		using State = ShellFullscreenState;
		const State::Target board{ reinterpret_cast<HWND>(2), 12, 17, 23 };
		const auto fullscreen = State::WhiteboardTarget(board, true, true, false);
		check(fullscreen.enabled && fullscreen.hwnd == board.hwnd && fullscreen.generation == board.generation,
			"only the shown independent whiteboard owns the fullscreen mark");
		const auto disabled = State::WhiteboardTarget(board, false, true, false);
		check(!disabled.enabled && disabled.hwnd == board.hwnd,
			"opening and closing do not publish a fullscreen mark");
		check(!State::WhiteboardTarget({}, true, true, false).enabled,
			"no whiteboard target means no fullscreen mark for the desktop root or drawpad");
		const auto minimized = State::WhiteboardTarget(board, true, true, true);
		check(minimized == disabled && State::WhiteboardTarget(board, true, false, false) == disabled,
			"iconic and hidden whiteboards clear the mark on the same generation");
		State state;
		state.Publish(fullscreen);
		const auto entering = state.Snapshot();
		state.Publish(fullscreen);
		check(state.Snapshot().revision == entering.revision,
			"equivalent fullscreen publishes retain a stable mailbox revision");
		check(state.Complete(entering, S_OK) && state.confirmedRevision.load() == entering.revision,
			"current fullscreen batch records its own completion");
		state.Invalidate();
		const auto activated = state.Snapshot();
		check(activated.revision > entering.revision && activated.target == entering.target
			&& WaitForSingleObject(state.wake, 0) == WAIT_OBJECT_0,
			"activation edge wakes the same bounded batch even when values are unchanged");
		check(!state.Complete(entering, S_OK), "pre-activation completion cannot confirm a refreshed batch");
		state.Publish(minimized);
		const auto minimizedRequest = state.Snapshot();
		check(!state.Current(activated) && !state.Complete(activated, S_OK)
			&& state.confirmedRevision.load() == entering.revision,
			"late fullscreen TRUE cannot confirm newer whiteboard FALSE");
		check(state.Complete(minimizedRequest, E_FAIL) && state.lastResult.load() == E_FAIL
			&& state.confirmedRevision.load() == entering.revision,
			"failed clear keeps the current batch unconfirmed for bounded worker retry");
		state.Publish(fullscreen);
		const auto restored = state.Snapshot();
		check(restored.target == fullscreen && !state.Complete(minimizedRequest, S_OK)
			&& state.Complete(restored, S_OK), "restore supersedes late minimized completion with the current whiteboard");
		state.Publish(disabled);
		const auto leaving = state.Snapshot();
		check(!state.Complete(restored, S_OK) && state.Current(leaving) && leaving.target == disabled,
			"latest leave retains absolute FALSE compensation for the whiteboard");
		auto replacement = disabled;
		++replacement.generation;
		state.Publish(replacement);
		const auto recreated = state.Snapshot();
		check(!state.Current(leaving) && recreated.target.generation != leaving.target.generation
			&& !state.TargetAlive(recreated.target), "HWND identity changes retire old generation and reject dead targets");
		state.stopping.store(true);
		state.Invalidate();
		state.Publish(fullscreen);
		check(state.Snapshot().revision == recreated.revision && !state.Current(recreated)
			&& !state.Complete(recreated, S_OK), "stopping mailbox cannot accept or confirm a late fullscreen request");
	}
	std::cout << "[WindowCommandCompletion] failures=" << failures << '\n';
	return failures;
}

int RunWindowExitVisibilityTests()
{
	using namespace Inkeys::Window;
	using namespace std::chrono_literals;
	int failures = 0;
	auto check = [&](bool condition, const char* name)
	{
		if (!condition)
		{
			std::cerr << "FAILED exit visibility: " << name << '\n';
			++failures;
		}
	};
	auto specs = [](const wchar_t* suffix)
	{
		std::vector<WindowSpec> result;
		for (const auto role : { WindowRole::MagnifierHost,
			WindowRole::DrawpadPresentation, WindowRole::Drawpad })
		{
			WindowSpec spec;
			spec.role = role;
			spec.className = std::wstring(L"Inkeys.Window.ExitGate.") + suffix
				+ std::to_wstring(static_cast<unsigned>(role));
			spec.x = -25000;
			spec.y = -25000;
			spec.width = 16;
			spec.height = 16;
			spec.bindMessages = false;
			if (role == WindowRole::Drawpad)
				spec.windowProc = ExitGateWindowProc;
			result.push_back(std::move(spec));
		}
		return result;
	};

	// owner 停在自建消息中；HideAll 排在旧 Show 前，关闭后 Show 不得再显画布。
	{
		Service service(8);
		check(service.Start(specs(L"Queued")), "queued service starts");
		const HWND primary = service.Handle(WindowRole::Drawpad);
		const HWND presentation = service.Handle(WindowRole::DrawpadPresentation);
		if (primary && presentation)
		{
			check(service.SetDrawpadSurfaceVisibility(
				DrawpadSurfaceVisibility::Primary), "primary visible before shutdown");
			check(SendMessageW(primary, kExitGateCapture, 0, 0) != 0,
				"owner captures primary before shutdown");
			exitGateEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			exitGateRelease = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			check(exitGateEntered && exitGateRelease, "owner block events");
			if (exitGateEntered && exitGateRelease)
			{
				check(PostMessageW(primary, kExitGateBlockOwner, 0, 0) != FALSE,
					"owner block posted");
				const bool entered = WaitForSingleObject(exitGateEntered, 2000)
					== WAIT_OBJECT_0;
				check(entered, "owner blocked before queue");
				if (entered)
				{
					check(service.RequestHideAllUserWindows(), "hide queued first");
					auto lateShow = std::async(std::launch::async, [&]
						{ return service.Show(WindowRole::Drawpad); });
					check(lateShow.wait_for(50ms) == std::future_status::timeout,
						"late show waits behind owner");
					service.BeginShutdown();
					SetEvent(exitGateRelease);
					const bool shown = lateShow.get();
					const bool primaryVisible = IsWindowVisible(primary) != FALSE;
					const bool presentationVisible = IsWindowVisible(presentation) != FALSE;
					std::cout << "[ExitVisibilityQueued] show=" << shown
						<< " primaryVisible=" << primaryVisible
						<< " presentationVisible=" << presentationVisible << '\n';
					check(!shown && !primaryVisible && !presentationVisible,
						"late show cannot restore either surface");
					check(SendMessageW(primary, kExitGateReadCapture, 0, 0) == 0,
						"hide all releases owner primary capture");
				}
				else SetEvent(exitGateRelease);
			}
			if (exitGateEntered) CloseHandle(exitGateEntered);
			if (exitGateRelease) CloseHandle(exitGateRelease);
			exitGateEntered = nullptr;
			exitGateRelease = nullptr;
		}
		service.StopAndJoin();
	}

	// 旧 stillDesired 已进入回调时再关门；owner 返回后必须再次复核。
	{
		Service service(8);
		check(service.Start(specs(L"Callback")), "callback service starts");
		const HWND primary = service.Handle(WindowRole::Drawpad);
		const HWND presentation = service.Handle(WindowRole::DrawpadPresentation);
		if (primary && presentation)
		{
			const HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			const HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			check(entered && release, "callback block events");
			if (entered && release)
			{
				auto oldVisibility = std::async(std::launch::async, [&]
				{
					return service.SetDrawpadSurfaceVisibility(
						DrawpadSurfaceVisibility::Primary, [&]
						{
							SetEvent(entered);
							(void)WaitForSingleObject(release, 5000);
							return true;
						});
				});
				const bool enteredCallback = WaitForSingleObject(entered, 2000)
					== WAIT_OBJECT_0;
				check(enteredCallback, "old visibility callback entered");
				service.BeginShutdown();
				SetEvent(release);
				const bool applied = oldVisibility.get();
				const bool primaryVisible = IsWindowVisible(primary) != FALSE;
				const bool presentationVisible = IsWindowVisible(presentation) != FALSE;
				std::cout << "[ExitVisibilityCallback] applied=" << applied
					<< " primaryVisible=" << primaryVisible
					<< " presentationVisible=" << presentationVisible << '\n';
				check(!applied && !primaryVisible && !presentationVisible,
					"old callback cannot restore primary");
				check(!service.SetDrawpadSurfaceVisibility(
					DrawpadSurfaceVisibility::Presentation)
					&& !service.Show(WindowRole::DrawpadPresentation)
					&& !IsWindowVisible(primary) && !IsWindowVisible(presentation),
					"post-shutdown presentation requests fail closed");
				check(service.SetDrawpadSurfaceVisibility(
					DrawpadSurfaceVisibility::Hidden), "hidden remains allowed");
			}
			if (entered) CloseHandle(entered);
			if (release) CloseHandle(release);
		}
		service.StopAndJoin();
	}
	if (!failures)
		std::cout << "PASS exit visibility gate" << '\n';
	return failures;
}

int RunSettingCaptureTests()
{
	using namespace Inkeys::Window;
	int failures = 0;
	const auto check = [&](bool condition, const char* name)
	{
		if (!condition)
		{
			std::cerr << "FAILED setting capture: " << name << '\n';
			++failures;
		}
	};
	std::vector<WindowSpec> specs;
	for (const auto role : { WindowRole::DrawpadPresentation,
		WindowRole::Drawpad, WindowRole::PptBottomLeft, WindowRole::PptBottomRight,
		WindowRole::PptMiddleLeft, WindowRole::PptMiddleRight, WindowRole::Bar, WindowRole::Setting })
	{
		WindowSpec spec;
		spec.role = role;
		spec.className = L"Inkeys.Window.SettingCapture."
			+ std::to_wstring(static_cast<unsigned>(role));
		spec.x = -25000;
		spec.y = -25000;
		spec.width = 16;
		spec.height = 16;
		spec.bindMessages = false;
		if (role == WindowRole::Setting || role == WindowRole::Bar)
			spec.windowProc = SettingCaptureProbeProc;
		specs.push_back(std::move(spec));
	}

	Service service(8);
	const bool started = service.Start(std::move(specs));
	check(started, "service starts");
	if (!started) return failures;
	const HWND presentation = service.Handle(WindowRole::DrawpadPresentation);
	check(presentation && service.OverlayRoot() == presentation && !GetWindow(presentation, GW_OWNER)
		&& GetWindow(service.Handle(WindowRole::Drawpad), GW_OWNER) == presentation,
		"absent magnifier leaves presentation ownerless and makes it the overlay root");
	const HWND setting = service.Handle(WindowRole::Setting);
	const HWND bar = service.Handle(WindowRole::Bar);
	const auto captureFor = [&](WindowRole role)
	{
		GUITHREADINFO info{};
		info.cbSize = sizeof(info);
		const bool queried = GetGUIThreadInfo(service.OwnerThreadId(role), &info) != FALSE;
		check(queried, "query real owner capture");
		return queried ? info.hwndCapture : nullptr;
	};

	for (const bool owned : { false, true })
	{
		check(service.SetSettingOwnedByDrawpad(owned), "set setting owner");
		const std::array fallbackTree{
			service.Handle(WindowRole::DrawpadPresentation), service.Handle(WindowRole::Drawpad),
			service.Handle(WindowRole::PptBottomLeft), service.Handle(WindowRole::PptBottomRight),
			service.Handle(WindowRole::PptMiddleLeft), service.Handle(WindowRole::PptMiddleRight), bar, setting };
		const bool consistent = !owned || HasConsistentOwnerBand(fallbackTree, true);
		check(consistent, "fallback overlay and owned setting preserve full owner band and order");
		check(service.Show(WindowRole::Setting), "show setting before capture");
		check(SendMessageW(setting, kExitGateCapture, 0, 0) != 0
			&& captureFor(WindowRole::Setting) == setting,
			"setting captures on its owner thread");
		check(service.Hide(WindowRole::Setting) && !IsWindowVisible(setting)
			&& captureFor(WindowRole::Setting) == nullptr,
			"hide releases setting capture");

		check(SendMessageW(setting, kExitGateCapture, 0, 0) != 0,
			"hidden setting recaptures for repeated hide regression");
		check(service.Hide(WindowRole::Setting)
			&& captureFor(WindowRole::Setting) == nullptr,
			"repeated hide still releases setting capture");

		check(service.Show(WindowRole::Setting) && service.Show(WindowRole::Bar),
			"show setting and bar before capture transfer");
		check(SendMessageW(setting, kExitGateCapture, 0, 0) != 0
			&& SendMessageW(bar, kExitGateCapture, 0, 0) != 0
			&& captureFor(WindowRole::Bar) == bar,
			"capture transfers to a different window");
		if (owned)
			check(SendMessageW(setting, kExitGateReadCapture, 0, 0)
				== reinterpret_cast<LRESULT>(bar),
				"owned setting sees other window capture in attached input queue");
		const bool hiddenForTransfer = service.Hide(WindowRole::Setting);
		const HWND capturedAfterTransferHide = captureFor(WindowRole::Bar);
		check(hiddenForTransfer, "hide setting after capture transfer");
		(void)SendMessageW(bar, WM_CANCELMODE, 0, 0);
		check(captureFor(WindowRole::Bar) == nullptr, "release test bar capture");

		// 同条件仅执行原生 SW_HIDE，区分服务主动清理与系统激活切换带来的取消。
		check(service.Show(WindowRole::Setting) && service.Show(WindowRole::Bar)
			&& SendMessageW(setting, kExitGateCapture, 0, 0) != 0
			&& SendMessageW(bar, kExitGateCapture, 0, 0) != 0
			&& captureFor(WindowRole::Bar) == bar,
			"native hide control captures bar");
		const bool nativeHidden = SendMessageW(setting, kSettingNativeHide, 0, 0) != 0;
		const HWND nativeCapture = captureFor(WindowRole::Bar);
		std::cout << "[NativeCaptureHide] owned=" << owned << " hidden=" << nativeHidden
			<< " bar=" << bar << " capture=" << nativeCapture << '\n';
		check(nativeHidden, "native hide control hides setting");
		if (capturedAfterTransferHide != nativeCapture)
			std::cerr << "capture hide differs from native owned=" << owned
				<< " serviceCapture=" << capturedAfterTransferHide << " nativeCapture=" << nativeCapture << '\n';
		// 两次可见窗口隐藏的激活状态可能不同；仅记录原生对照，不将 capture 相等作为合同。
		(void)SendMessageW(bar, WM_CANCELMODE, 0, 0);

		// 已隐藏窗口不会触发新的激活切换，此时必须保留另一个 HWND 的新捕获。
		check(!IsWindowVisible(setting)
			&& SendMessageW(bar, kExitGateCapture, 0, 0) != 0
			&& captureFor(WindowRole::Bar) == bar, "hidden setting control captures bar");
		check(service.Hide(WindowRole::Setting)
			&& captureFor(WindowRole::Bar) == bar,
			"hiding setting preserves other window capture");
		(void)SendMessageW(bar, WM_CANCELMODE, 0, 0);
		check(captureFor(WindowRole::Bar) == nullptr, "release repeated hide bar capture");

		check(service.Show(WindowRole::Setting)
			&& SendMessageW(setting, kExitGateCapture, 0, 0) != 0,
			"setting captures before hide all");
		check(service.HideAllUserWindows() && !IsWindowVisible(setting)
			&& captureFor(WindowRole::Setting) == nullptr,
			"hide all releases setting capture");
	}

	// 在真实 ShowWindow 回调期间关门，覆盖 Execute(Show) 的退出隐藏回退。
	check(service.SetSettingOwnedByDrawpad(true), "attach before show shutdown race");
	(void)SendMessageW(setting, kSettingShutdownOnShow, 0,
		reinterpret_cast<LPARAM>(&service));
	check(!service.Show(WindowRole::Setting) && !IsWindowVisible(setting)
		&& captureFor(WindowRole::Setting) == nullptr,
		"shutdown during show hides and releases setting capture");
	check(SendMessageW(setting, kExitGateCapture, 0, 0) != 0,
		"hidden setting captures after shutdown gate");
	check(service.HideAllUserWindows()
		&& captureFor(WindowRole::Setting) == nullptr,
		"shutdown hide all still releases setting capture");
	service.StopAndJoin();
	check(!IsWindow(setting) && !IsWindow(bar), "capture test windows are destroyed");
	if (!failures) std::cout << "PASS setting capture ownership" << '\n';
	return failures;
}

namespace
{
	constexpr UINT WhiteboardCursorProbe = WM_APP + 0x650;
	constexpr UINT WhiteboardNativeMinimizeProbe = WM_APP + 0x652;
	constexpr UINT WhiteboardPositionProbe = WM_APP + 0x653;
	constexpr UINT WhiteboardReleaseCaptureProbe = WM_APP + 0x654;
	constexpr UINT WhiteboardDestroyProbe = WM_APP + 0x655; // 模拟主白板被意外销毁（不经窗口服务）
	thread_local unsigned whiteboardPositionChanges = 0;

	LRESULT CALLBACK WhiteboardTestForward(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (message == WhiteboardCursorProbe) return reinterpret_cast<LRESULT>(GetCursor());
		if (message == WhiteboardPositionProbe) return whiteboardPositionChanges;
		if (message == WM_WINDOWPOSCHANGING) ++whiteboardPositionChanges;
		if (message == WM_LBUTTONDOWN) { SetCapture(hwnd); return 0; }
		if (message == WM_LBUTTONUP) { ReleaseCapture(); return 0; }
		if (message == WhiteboardNativeMinimizeProbe) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
		if (message == WhiteboardReleaseCaptureProbe) return ReleaseCapture();
		if (message == WhiteboardDestroyProbe) return DestroyWindow(hwnd);
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}

	struct BoardTaskbarProbe { ULONG_PTR windowClass; unsigned count = 0; };
	BOOL CALLBACK CountVisibleBoardButton(HWND hwnd, LPARAM data)
	{
		auto& probe = *reinterpret_cast<BoardTaskbarProbe*>(data);
		DWORD process = 0;
		GetWindowThreadProcessId(hwnd, &process);
		if (process == GetCurrentProcessId() && GetClassLongPtrW(hwnd, GCW_ATOM) == probe.windowClass &&
			IsWindowVisible(hwnd) && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_APPWINDOW)) ++probe.count;
		return TRUE;
	}

	int RunIndependentWhiteboardWindowTests()
	{
		using namespace Inkeys::Window;
		int failures = 0;
		const auto check = [&](bool pass, const char* name)
		{
			if (!pass) { std::cerr << "FAILED whiteboard window: " << name << '\n'; ++failures; }
		};
		std::atomic cursor = WhiteboardCursor::SystemHandOpen;
		std::atomic_bool useInput = false;
		std::atomic_uint intents = 0, geometryDpi = 0;
		std::atomic lastIntent = WhiteboardIntent::Close;
		std::atomic lastSource = WhiteboardIntentSource::CloseMessage;
		WindowSpec board;
		board.role = WindowRole::Whiteboard;
		board.title = L"Whiteboard contract";
		board.windowProc = WhiteboardTestForward;
		board.whiteboardCursor = [&](WhiteboardPointer pointer, bool dragging)
		{
			return useInput.load() ? ResolveWhiteboardCursor(true, true, pointer, dragging) : cursor.load();
		};
		board.whiteboardGeometryChanged = [&](HWND, RECT, UINT dpi) { geometryDpi.store(dpi); };
		board.whiteboardIntent = [&](WhiteboardIntentEvent event)
		{
			lastIntent.store(event.intent);
			lastSource.store(event.source);
			++intents;
		};
		WindowSpec root;
		root.role = WindowRole::DrawpadPresentation;
		WindowSpec setting;
		setting.role = WindowRole::Setting;
		Service service;
		if (!service.Start({ root, setting, board })) { check(false, "fixture starts"); return failures; }
		check(service.OverlayReady() && !service.Handle(WindowRole::Whiteboard), "whiteboard absent at startup");
		const auto identity = service.EnsureWhiteboardWindow();
		if (!identity || !identity->hwnd) { check(false, "ensure creates window"); return failures; }
		const HWND hwnd = identity->hwnd;
		const auto again = service.EnsureWhiteboardWindow();
		check(again && again->hwnd == hwnd && identity->generation && again->generation == identity->generation
			&& !IsWindowVisible(hwnd) && service.OwnerThreadId(WindowRole::Whiteboard) == service.OwnerThreadId(WindowRole::DrawpadPresentation),
			"ensure is hidden and idempotent on overlay owner");
		const auto style = GetWindowLongPtrW(hwnd, GWL_STYLE), exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
		const DWORD required = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX;
		check((style & required) == required && !(style & WS_CAPTION) && (exStyle & WS_EX_APPWINDOW)
			&& !(exStyle & (WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP))
			&& !GetWindow(hwnd, GW_OWNER), "taskbar app window has independent ordinary band and system menu");
		check(service.Title(WindowRole::Whiteboard) == board.title && GetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND) == 0
			&& SendMessageW(hwnd, WM_ERASEBKGND, 0, 0) == 1, "whiteboard title and background erasure");
		const auto snapshot = service.CaptureDiagnosticSnapshot();
		check(snapshot && snapshot->whiteboard.hwnd == hwnd && snapshot->whiteboard.generation == identity->generation
			&& snapshot->drawpadPresentation.hwnd == service.OverlayRoot(), "diagnostic snapshot contains independent window and desktop root");
		RECT original{}, after{};
		MONITORINFO info{ sizeof(info) };
		check(GetMonitorInfoW(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &info) && GetWindowRect(hwnd, &original)
			&& EqualRect(&original, &info.rcMonitor), "initial geometry covers primary monitor");

		geometryDpi.store(0);
		SendMessageW(hwnd, WM_DISPLAYCHANGE, 32, 0);
		check(geometryDpi.load() && GetWindowRect(hwnd, &after) && EqualRect(&after, &info.rcMonitor),
			"display change publishes primary geometry");
		const auto currentCursor = [&] { return reinterpret_cast<HCURSOR>(SendMessageW(hwnd, WhiteboardCursorProbe, 0, 0)); };
		const auto setCursor = [&](WhiteboardCursor policy)
		{
			cursor.store(policy);
			check(SendMessageW(hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(hwnd), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE)) == TRUE,
				"whiteboard handles client cursor");
			return currentCursor();
		};
		for (UINT dpi : { 96u, 144u, 192u })
		{
			RECT suggested{ 10, 10, 60, 60 };
			SendMessageW(hwnd, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), reinterpret_cast<LPARAM>(&suggested));
			check(geometryDpi.load() == dpi && GetWindowRect(hwnd, &after) && EqualRect(&after, &info.rcMonitor),
				"dpi change resets primary bounds and publishes dpi");
			const HCURSOR open = setCursor(WhiteboardCursor::SystemHandOpen);
			const HCURSOR grab = setCursor(WhiteboardCursor::SystemHandGrab);
			check(open && grab && open != grab, "both hand cursor resources load for requested dpi");
			for (const HCURSOR hand : { open, grab })
			{
				ICONINFO icon{};
				BITMAP bitmap{};
				const SIZE size = QueryWhiteboardCursorSize(dpi);
				check(hand && GetIconInfo(hand, &icon) && !icon.fIcon && icon.hbmColor
					&& GetObjectW(icon.hbmColor, sizeof(bitmap), &bitmap)
					&& bitmap.bmWidth == size.cx && bitmap.bmHeight == size.cy, "hand cursor pixels match system dpi size");
				if (icon.hbmColor) DeleteObject(icon.hbmColor);
				if (icon.hbmMask) DeleteObject(icon.hbmMask);
			}
		}
		check(!setCursor(WhiteboardCursor::CanvasCursor) && !setCursor(WhiteboardCursor::None)
			&& setCursor(WhiteboardCursor::SystemDefault) == LoadCursorW(nullptr, IDC_ARROW),
			"canvas and touch hide the cursor and pen delegates to the class cursor");
		using Action = WhiteboardTransitionAction;
		const auto committed = [](CommandReceipt receipt)
		{
			const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			auto phase = receipt.Phase();
			while ((phase == CommandPhase::Queued || phase == CommandPhase::Executing) &&
				std::chrono::steady_clock::now() < limit)
			{
				Sleep(1);
				phase = receipt.Phase();
			}
			return phase == CommandPhase::Committed;
		};
		const auto transition = [&](std::uint64_t id, Action action)
		{ return committed(service.RequestWhiteboardTransition(*identity, id, action)); };
		check(transition(11, Action::BeginShow) && !IsWindowVisible(hwnd) && transition(11, Action::Apply)
			&& transition(11, Action::Commit) && IsWindowVisible(hwnd), "show whiteboard test window");
		const auto moves = SendMessageW(hwnd, WhiteboardPositionProbe, 0, 0);
		check(service.RequestTopmostRefresh(RootRaiseTrigger::Periodic) && GetWindowRect(hwnd, &after)
			&& EqualRect(&original, &after) && !(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)
			&& SendMessageW(hwnd, WhiteboardPositionProbe, 0, 0) == moves, "root refresh never repositions whiteboard");
		const auto open = setCursor(WhiteboardCursor::SystemHandOpen);
		useInput.store(true);
		SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
		const auto held = currentCursor();
		check(held && open && held != open, "mouse capture immediately selects closed hand");
		useInput.store(false);
		cursor.store(WhiteboardCursor::CanvasCursor);
		service.RequestWhiteboardCursorRefresh();
		// 已发送的探针会越过 PostMessage；在 owner 队列送达模式更新前有限等待。
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
		while (currentCursor() && std::chrono::steady_clock::now() < deadline) Sleep(1);
		check(!currentCursor(), "posted mode change refreshes cursor while captured");
		useInput.store(true);
		SendMessageW(hwnd, WM_LBUTTONUP, 0, 0);
		check(currentCursor() == open, "release restores the open hand");
		SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, 0);
		check(currentCursor() == held && SendMessageW(hwnd, WhiteboardReleaseCaptureProbe, 0, 0)
			&& setCursor(WhiteboardCursor::SystemHandOpen) == open, "capture loss ends mouse drag without button up");
		const auto before = intents.load();
		SendMessageW(hwnd, WM_ACTIVATE, WA_INACTIVE, 0);
		check(intents.load() == before, "deactivation emits no intent");
		SendMessageW(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
		check(intents.load() == before + 1 && lastIntent == WhiteboardIntent::Minimize
			&& lastSource == WhiteboardIntentSource::SystemCommand && !IsIconic(hwnd), "system minimize records and refuses intent");
		SendMessageW(hwnd, WhiteboardNativeMinimizeProbe, 0, 0);
		check(intents.load() == before + 2 && lastSource == WhiteboardIntentSource::Size
			&& !IsIconic(hwnd) && IsWindowVisible(hwnd), "shell size rollback preserves shown window without duplicate request");
		SendMessageW(hwnd, WM_CLOSE, 0, 0);
		check(lastIntent == WhiteboardIntent::Close && lastSource == WhiteboardIntentSource::CloseMessage
			&& IsWindow(hwnd) && IsWindowVisible(hwnd), "close request preserves the test window");
		check(committed(service.RequestWorkspaceRootRaise(true, 12)) &&
			!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST),
			"pending presentation raises the desktop root independently of the shown whiteboard");
		const auto beforeTransition = intents.load();
		check(transition(12, Action::BeginMinimize) && !IsIconic(hwnd) && transition(12, Action::Apply)
			&& transition(12, Action::Commit) && IsIconic(hwnd) && IsWindowVisible(hwnd)
			&& (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_APPWINDOW) && beforeTransition == intents.load(),
			"transaction minimize retains taskbar window without posting another request");
		check(transition(13, Action::BeginShow) && IsIconic(hwnd), "restore stays iconic during preparation");
		SendMessageW(hwnd, WM_CLOSE, 0, 0);
		SendMessageW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
		check(!transition(13, Action::Apply) && transition(13, Action::Rollback) && IsIconic(hwnd)
			&& intents.load() == beforeTransition + 1 && lastIntent == WhiteboardIntent::Close,
			"close supersedes pending restore and is delivered after rollback");
		check(transition(14, Action::BeginShow) && transition(14, Action::Apply) && !IsIconic(hwnd)
			&& transition(14, Action::Rollback) && IsIconic(hwnd), "restore rollback reinstates iconic window");
		const auto intentsBeforeLateClose = intents.load();
		check(transition(15, Action::BeginShow) && transition(15, Action::Apply), "T3 restores original whiteboard generation");
		SendMessageW(hwnd, WM_CLOSE, 0, 0);
		check(intents.load() == intentsBeforeLateClose && transition(15, Action::Commit) &&
			!IsIconic(hwnd) && IsWindowVisible(hwnd) && intents.load() == intentsBeforeLateClose + 1 &&
			lastIntent == WhiteboardIntent::Close, "close after successful T3 follows restore commit without undoing visibility");
		check(transition(15, Action::Commit) && !transition(15, Action::Rollback) &&
			intents.load() == intentsBeforeLateClose + 1 && IsWindowVisible(hwnd) && !IsIconic(hwnd),
			"repeated commit accepts the same receipt without dispatching a queued close twice");
		const HWND settingHwnd = service.Handle(WindowRole::Setting);
		RECT settingBefore{}, settingAfter{};
		check(service.Show(WindowRole::Setting) && GetWindowRect(settingHwnd, &settingBefore), "show settings before owner switch");
		const HWND foregroundBefore = GetForegroundWindow();
		check(committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, identity->generation }))
			&& GetWindow(settingHwnd, GW_OWNER) == hwnd && IsWindowVisible(settingHwnd)
			&& GetWindowRect(settingHwnd, &settingAfter) && EqualRect(&settingBefore, &settingAfter)
			&& GetForegroundWindow() == foregroundBefore
			&& service.DestroyWhiteboardWindow() == WhiteboardDestroyResult::SettingStillOwned && IsWindow(hwnd)
			&& IsWindow(settingHwnd), "attached setting refuses whiteboard destruction with reason");
		check(committed(service.RequestSettingOwner({})) && !GetWindow(settingHwnd, GW_OWNER)
			&& transition(16, Action::BeginClose) && transition(16, Action::Apply)
			&& IsWindow(hwnd) && !IsWindowVisible(hwnd) && transition(16, Action::Commit)
			&& IsWindow(hwnd) && committed(service.RequestDestroyWhiteboardWindow(*identity))
			&& !IsWindow(hwnd) && !service.Handle(WindowRole::Whiteboard), "detached whiteboard taskbar hwnd is destroyed after commit");
		const auto fresh = service.EnsureWhiteboardWindow({ true });
		check(fresh && fresh->generation != identity->generation && !IsWindowVisible(fresh->hwnd)
			&& (GetWindowLongPtrW(fresh->hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP),
			"recreated generation honors requested presentation style");
		check(!committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, identity->generation }))
			&& !GetWindow(settingHwnd, GW_OWNER) && fresh &&
			committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, fresh->generation }))
			&& GetWindow(settingHwnd, GW_OWNER) == fresh->hwnd && committed(service.RequestSettingOwner({})),
			"stale owner generation cannot reattach settings to replacement window");
		if (!fresh) return failures;
		const auto candidate = std::make_shared<WhiteboardWindowIdentity>();
		using Candidate = WhiteboardCandidateAction;
		const auto act = [&](std::uint64_t tx, Candidate action)
		{ return committed(service.RequestWhiteboardCandidateAction(*candidate, tx, action)); };
		check(committed(service.RequestWhiteboardTransition(*fresh, 17, Action::BeginShow))
			&& committed(service.RequestWhiteboardTransition(*fresh, 17, Action::Apply))
			&& committed(service.RequestWhiteboardTransition(*fresh, 17, Action::Commit)), "prepare shown board for replacement");
		const auto initialIntents = intents.load();
		check(committed(service.RequestCreateWhiteboardCandidate(18, candidate)) && candidate->hwnd != fresh->hwnd
			&& candidate->generation > fresh->generation && !IsWindowVisible(candidate->hwnd)
			&& !(GetWindowLongPtrW(candidate->hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP)
			&& service.Handle(WindowRole::Whiteboard) == fresh->hwnd && IsWindowVisible(fresh->hwnd),
			"hidden ordinary replacement preserves published role and shown old window");
		check(act(18, Candidate::Show) &&
			committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, candidate->generation }))
			&& act(18, Candidate::PrepareCommit) && !IsWindowVisible(fresh->hwnd) && IsWindowVisible(candidate->hwnd)
			&& act(18, Candidate::Restore) && IsWindowVisible(fresh->hwnd) && IsWindowVisible(candidate->hwnd)
			&& committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, fresh->generation }))
			&& act(18, Candidate::Hide) && act(18, Candidate::Discard) && !IsWindow(candidate->hwnd)
			&& IsWindowVisible(fresh->hwnd) && GetWindow(settingHwnd, GW_OWNER) == fresh->hwnd && IsWindowVisible(settingHwnd)
			&& service.Handle(WindowRole::Whiteboard) == fresh->hwnd, "rollback discards replacement and preserves old board");
		check(committed(service.RequestCreateWhiteboardCandidate(19, candidate)) && act(19, Candidate::Show)
			&& IsWindowVisible(fresh->hwnd) && IsWindowVisible(candidate->hwnd)
			&& service.Handle(WindowRole::Whiteboard) == fresh->hwnd, "T3 keeps both generations visible");
		check(committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, candidate->generation }))
			&& GetWindow(settingHwnd, GW_OWNER) == candidate->hwnd && IsWindowVisible(settingHwnd)
			&& act(19, Candidate::PrepareCommit) && IsWindow(fresh->hwnd) && !IsWindowVisible(fresh->hwnd)
			&& IsWindowVisible(candidate->hwnd) && service.Handle(WindowRole::Whiteboard) == fresh->hwnd,
			"T5a moves visible settings and hides old board before retirement");
		check(act(19, Candidate::Commit) && !IsWindow(fresh->hwnd) && service.Handle(WindowRole::Whiteboard) == candidate->hwnd
			&& service.WindowGeneration(WindowRole::Whiteboard) == candidate->generation && intents.load() == initialIntents
			&& GetWindow(settingHwnd, GW_OWNER) == candidate->hwnd && IsWindowVisible(settingHwnd),
			"commit retires old HWND without synthetic intents or losing settings");
		BoardTaskbarProbe buttons{ GetClassLongPtrW(candidate->hwnd, GCW_ATOM) };
		check(EnumWindows(CountVisibleBoardButton, reinterpret_cast<LPARAM>(&buttons)) && buttons.count == 1,
			"committed replacement owns exactly one visible process whiteboard APPWINDOW");
		check(committed(service.RequestSettingOwner({})), "detach settings after replacement");
		return failures;
	}

	// 多屏 6：副屏白板旁表——以主白板为 owner 的无任务栏、不激活窗口；随主白板显示、最小化、隐藏，
	// 只在本代次首帧回报后显示（不豁免无重定向表面）；主白板销毁与候选提交前退休。
	int RunSecondaryWhiteboardWindowTests()
	{
		using namespace Inkeys::Window;
		int failures = 0;
		const auto check = [&](bool pass, const char* name)
		{
			if (!pass) { std::cerr << "FAILED secondary whiteboard: " << name << '\n'; ++failures; }
		};
		const auto waitFor = [](auto&& condition)
		{
			for (int attempt = 0; attempt < 400; ++attempt)
			{
				if (condition()) return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		};
		const auto settle = [] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); };
		const auto committed = [&](CommandReceipt receipt)
		{
			return waitFor([&] { const auto phase = receipt.Phase(); return phase != CommandPhase::Queued && phase != CommandPhase::Executing; })
				&& receipt.Phase() == CommandPhase::Committed;
		};
		WindowSpec board;
		board.role = WindowRole::Whiteboard;
		board.title = L"Secondary whiteboard contract";
		board.windowProc = WhiteboardTestForward;
		WindowSpec root;
		root.role = WindowRole::DrawpadPresentation;
		WindowSpec setting;
		setting.role = WindowRole::Setting;
		Service service;
		if (!service.Start({ root, setting, board })) { check(false, "fixture starts"); return failures; }
		using Action = WhiteboardTransitionAction;
		const auto transition = [&](const WhiteboardWindowIdentity& id, std::uint64_t tx, Action action)
		{ return committed(service.RequestWhiteboardTransition(id, tx, action)); };
		const auto find = [&](const wchar_t* identity) -> std::optional<SecondaryWhiteboardWindow>
		{
			for (const auto& window : service.SecondaryWhiteboards())
				if (window.identity == identity) return window;
			return std::nullopt;
		};
		MONITORINFO info{ sizeof(info) };
		GetMonitorInfoW(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &info);
		const RECT first{ info.rcMonitor.right + 40, info.rcMonitor.top, info.rcMonitor.right + 240, info.rcMonitor.top + 150 };
		const RECT second{ first.right + 40, first.top, first.right + 240, first.bottom };
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first } })) && service.SecondaryWhiteboards().empty(),
			"no secondary whiteboard without a primary whiteboard");
		const auto primary = service.EnsureWhiteboardWindow();
		if (!primary || !primary->hwnd) { check(false, "primary whiteboard created"); return failures; }
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first }, { L"test:B", second }, { L"test:A", second } }))
			&& service.SecondaryWhiteboards().size() == 2, "one secondary whiteboard per identity");
		const auto a = find(L"test:A");
		const auto b = find(L"test:B");
		if (!a || !b) { check(false, "secondary whiteboard snapshot"); return failures; }
		RECT actual{};
		const auto style = GetWindowLongPtrW(a->hwnd, GWL_STYLE);
		const auto exStyle = GetWindowLongPtrW(a->hwnd, GWL_EXSTYLE);
		check(a->generation && b->generation && a->generation != b->generation && GetWindow(a->hwnd, GW_OWNER) == primary->hwnd
			&& (style & WS_POPUP) && !(style & WS_CAPTION) && (exStyle & WS_EX_TOOLWINDOW) && (exStyle & WS_EX_NOACTIVATE)
			&& !(exStyle & (WS_EX_APPWINDOW | WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP))
			&& GetWindowRect(a->hwnd, &actual) && EqualRect(&actual, &first) && !IsWindowVisible(a->hwnd),
			"secondary whiteboard is a hidden owned tool window covering its monitor");
		check(GetWindowLongPtrW(a->hwnd, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&WhiteboardTestForward),
			"secondary whiteboard uses the primary whiteboard window procedure");
		check(transition(*primary, 21, Action::BeginShow) && transition(*primary, 21, Action::Apply)
			&& transition(*primary, 21, Action::Commit) && IsWindowVisible(primary->hwnd), "show primary whiteboard");
		settle();
		check(!IsWindowVisible(a->hwnd) && !IsWindowVisible(b->hwnd), "secondary whiteboard waits for its first frame");
		service.SetSecondaryWhiteboardPresented(a->hwnd, a->generation + 100, true);
		service.SetSecondaryWhiteboardPresented(primary->hwnd, primary->generation, true);
		settle();
		check(!IsWindowVisible(a->hwnd), "stale or foreign first-frame notices are ignored");
		service.SetSecondaryWhiteboardPresented(a->hwnd, a->generation, true);
		service.SetSecondaryWhiteboardPresented(b->hwnd, b->generation, true);
		check(waitFor([&] { return IsWindowVisible(a->hwnd) && IsWindowVisible(b->hwnd); }), "secondary whiteboards show after first frame");
		check(transition(*primary, 22, Action::BeginMinimize) && transition(*primary, 22, Action::Apply)
			&& transition(*primary, 22, Action::Commit) && IsIconic(primary->hwnd)
			&& waitFor([&] { return !IsWindowVisible(a->hwnd) && !IsWindowVisible(b->hwnd); }), "minimized primary hides secondaries");
		check(transition(*primary, 23, Action::BeginShow) && transition(*primary, 23, Action::Apply)
			&& waitFor([&] { return IsWindowVisible(a->hwnd) && IsWindowVisible(b->hwnd); })
			&& transition(*primary, 23, Action::Commit), "restored primary shows secondaries again");
		service.SetSecondaryWhiteboardPresented(b->hwnd, b->generation, false);
		check(waitFor([&] { return !IsWindowVisible(b->hwnd); }) && IsWindowVisible(a->hwnd), "retired first frame hides only that window");
		service.SetSecondaryWhiteboardPresented(b->hwnd, b->generation, true);
		check(waitFor([&] { return IsWindowVisible(b->hwnd); }), "renewed first frame shows the window");
		// owner 被 SW_HIDE 时系统不会隐藏 owned 窗口，旁表必须显式跟随。
		check(transition(*primary, 24, Action::BeginClose) && transition(*primary, 24, Action::Apply) && !IsWindowVisible(primary->hwnd)
			&& waitFor([&] { return !IsWindowVisible(a->hwnd) && !IsWindowVisible(b->hwnd); }), "hidden primary hides owned secondaries");
		check(transition(*primary, 24, Action::Rollback) && IsWindowVisible(primary->hwnd)
			&& waitFor([&] { return IsWindowVisible(a->hwnd) && IsWindowVisible(b->hwnd); }), "rollback shows secondaries again");
		const RECT moved{ second.left + 10, second.top + 5, second.right + 10, second.bottom + 5 };
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first }, { L"test:B", moved } }))
			&& find(L"test:B") && find(L"test:B")->hwnd == b->hwnd && find(L"test:B")->generation == b->generation
			&& GetWindowRect(b->hwnd, &actual) && EqualRect(&actual, &moved)
			&& waitFor([&] { return IsWindowVisible(b->hwnd); }), "secondary whiteboard moves in place");
		// 多屏 6 跟进：退休项保留同一窗口并隐藏、不移屏；没有旧窗口的退休项不新建；从请求中去掉才销毁。
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first }, { L"test:B", second, true }, { L"test:C", second, true } }))
			&& service.SecondaryWhiteboards().size() == 2 && !find(L"test:C") && find(L"test:B") && find(L"test:B")->retiring
			&& find(L"test:B")->hwnd == b->hwnd && find(L"test:B")->generation == b->generation && !find(L"test:A")->retiring
			&& GetWindowRect(b->hwnd, &actual) && EqualRect(&actual, &moved)
			&& waitFor([&] { return !IsWindowVisible(b->hwnd); }) && IsWindowVisible(a->hwnd),
			"retiring secondary whiteboard is kept hidden in place");
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first } })) && !find(L"test:B") && !IsWindow(b->hwnd)
			&& IsWindowVisible(a->hwnd), "dropping a retiring secondary whiteboard destroys it");
		check(transition(*primary, 25, Action::BeginClose) && transition(*primary, 25, Action::Apply)
			&& transition(*primary, 25, Action::Commit) && committed(service.RequestDestroyWhiteboardWindow(*primary))
			&& !IsWindow(primary->hwnd) && !IsWindow(a->hwnd) && !IsWindow(b->hwnd) && service.SecondaryWhiteboards().empty(),
			"primary whiteboard destruction retires secondaries first");
		const auto composition = service.EnsureWhiteboardWindow({ true });
		if (!composition) { check(false, "composition whiteboard created"); return failures; }
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first } })) && find(L"test:A")
			&& (GetWindowLongPtrW(find(L"test:A")->hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP)
			&& GetWindow(find(L"test:A")->hwnd, GW_OWNER) == composition->hwnd, "no-redirection style matches the primary whiteboard");
		const auto c = find(L"test:A");
		check(transition(*composition, 26, Action::BeginShow) && transition(*composition, 26, Action::Apply)
			&& transition(*composition, 26, Action::Commit), "show composition whiteboard");
		settle();
		check(c && !IsWindowVisible(c->hwnd), "no-redirection secondary is not exempt from the first-frame gate");
		if (c) service.SetSecondaryWhiteboardPresented(c->hwnd, c->generation, true);
		check(c && waitFor([&] { return IsWindowVisible(c->hwnd); }), "no-redirection secondary shows after first frame");
		const auto candidate = std::make_shared<WhiteboardWindowIdentity>();
		using Candidate = WhiteboardCandidateAction;
		const auto act = [&](std::uint64_t tx, Candidate action)
		{ return committed(service.RequestWhiteboardCandidateAction(*candidate, tx, action)); };
		check(committed(service.RequestCreateWhiteboardCandidate(27, candidate)) && act(27, Candidate::Show)
			&& act(27, Candidate::PrepareCommit) && !IsWindowVisible(composition->hwnd)
			&& c && waitFor([&] { return !IsWindowVisible(c->hwnd); }), "secondary hides while the old board retires");
		check(act(27, Candidate::Commit) && service.Handle(WindowRole::Whiteboard) == candidate->hwnd
			&& c && !IsWindow(c->hwnd) && service.SecondaryWhiteboards().empty(), "candidate commit retires secondaries of the old board");
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first } })) && find(L"test:A")
			&& GetWindow(find(L"test:A")->hwnd, GW_OWNER) == candidate->hwnd
			&& !(GetWindowLongPtrW(find(L"test:A")->hwnd, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP),
			"replacement board gets secondaries with its own style");
		const auto last = find(L"test:A");
		check(committed(service.RequestSecondaryWhiteboards({})) && service.SecondaryWhiteboards().empty()
			&& last && !IsWindow(last->hwnd), "empty request destroys every secondary whiteboard");
		check(committed(service.RequestSecondaryWhiteboards({ { L"test:A", first }, { L"test:B", second } })) && find(L"test:A") && find(L"test:B"),
			"secondaries recreated for the stale-handle checks");
		const auto reused = find(L"test:A");
		const auto closed = find(L"test:B");
		if (reused && closed)
		{
			// 句柄被复用（改写原生代次属性模拟）：首帧通知被拒，owner 只清理记录与快照，不对该句柄做任何原生操作。
			(void)SetPropW(reused->hwnd, L"Inkeys.Window.Generation", reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(reused->generation + 1000)));
			service.SetSecondaryWhiteboardPresented(reused->hwnd, reused->generation, true);
			check(waitFor([&] { return !find(L"test:A"); }) && IsWindow(reused->hwnd) && find(L"test:B"),
				"native generation mismatch drops only the stale record and leaves the handle alone");
			// 副屏自身被关闭（主白板状态未变）：同步仍清理失效记录并重新发布快照。
			SendMessageW(closed->hwnd, WM_CLOSE, 0, 0);
			check(!IsWindow(closed->hwnd) && waitFor([&] { return service.SecondaryWhiteboards().empty(); }),
				"closed secondary whiteboard leaves the snapshot");
			// 主白板被意外销毁（系统连带销毁副屏）：空同步键触发同步，快照不再发布已死句柄。
			check(committed(service.RequestSecondaryWhiteboards({ { L"test:B", second } })) && find(L"test:B"), "secondary recreated");
			const auto owned = find(L"test:B");
			SendMessageW(candidate->hwnd, WhiteboardDestroyProbe, 0, 0);
			check(!IsWindow(candidate->hwnd) && owned && !IsWindow(owned->hwnd) && !IsWindow(reused->hwnd)
				&& waitFor([&] { return service.SecondaryWhiteboards().empty(); }),
				"unexpected primary destruction clears secondary records");
		}
		return failures;
	}
}

int RunWindowTests()
{
	using namespace Inkeys::Window;
	int failures = RunIndependentWhiteboardWindowTests();
	failures += RunSecondaryWhiteboardWindowTests();
	auto check = [&](bool condition, const char* name)
		{
			if (!condition)
			{
				std::cerr << "FAILED window: " << name << '\n';
				++failures;
			}
		};

	std::array<std::atomic<DWORD>, static_cast<std::size_t>(WindowRole::Count)> callbackThreads{};
	auto makeSpec = [&](WindowRole role, const wchar_t* suffix)
		{
			WindowSpec spec;
			spec.role = role;
			spec.className = std::wstring(L"Inkeys.Window.Tests.") + suffix;
			spec.title = std::wstring(L"Window test ") + suffix;
			spec.x = 20;
			spec.y = 30;
			spec.width = 160;
			spec.height = 90;
			spec.created = [&, role](HWND)
				{
					callbackThreads[static_cast<std::size_t>(role)].store(
						GetCurrentThreadId(), std::memory_order_release);
				};
			return spec;
		};

	std::vector<WindowSpec> specs;
	specs.push_back(makeSpec(WindowRole::MagnifierHost, L"MagnifierHost"));
	auto magnifierChildSpec = makeSpec(WindowRole::MagnifierChild, L"MagnifierChild");
	// MagnifierChild 使用系统类，不经过服务注册测试类。
	magnifierChildSpec.className = L"Static";
	specs.push_back(std::move(magnifierChildSpec));
	specs.push_back(makeSpec(WindowRole::Whiteboard, L"Whiteboard"));
	specs.push_back(makeSpec(WindowRole::DrawpadPresentation, L"DrawpadPresentation"));
	specs.push_back(makeSpec(WindowRole::Drawpad, L"Drawpad"));
	specs.push_back(makeSpec(WindowRole::PptBottomLeft, L"PptBottomLeft"));
	specs.push_back(makeSpec(WindowRole::PptBottomRight, L"PptBottomRight"));
	specs.push_back(makeSpec(WindowRole::PptMiddleLeft, L"PptMiddleLeft"));
	specs.push_back(makeSpec(WindowRole::PptMiddleRight, L"PptMiddleRight"));
	specs.push_back(makeSpec(WindowRole::Bar, L"Bar"));
	RECT settingClient{}, settingOuter{};
	SIZE settingMinimumTrack{};
	UINT settingDpi = 0;
	bool settingClientMeasured = false;
	auto settingSpec = makeSpec(WindowRole::Setting, L"Setting");
	const auto settingCreated = settingSpec.created;
	settingSpec.created = [&, settingCreated](HWND hwnd)
		{
			settingCreated(hwnd);
			// 在创建线程量客户区，避免跨 DPI awareness 调用产生坐标虚拟化。
			settingClientMeasured = GetClientRect(hwnd, &settingClient) != FALSE;
			GetWindowRect(hwnd, &settingOuter);
			settingMinimumTrack = settingNativeMinimumTrack;
			using GetDpiForWindowProc = UINT(WINAPI*)(HWND);
			const auto getDpi = reinterpret_cast<GetDpiForWindowProc>(
				GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
			if (getDpi) settingDpi = getDpi(hwnd);
		};
	// 仅设置窗口的专用线程使用产品 DPI 模式，不改变其余测试窗口或测试进程。
	using SetThreadDpiContextProc = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
	const auto setThreadDpiContext = reinterpret_cast<SetThreadDpiContextProc>(
		GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
	DPI_AWARENESS_CONTEXT previousSettingDpiContext = nullptr;
	settingSpec.beforeCreate = [&]
		{
			if (!setThreadDpiContext) return true;
			previousSettingDpiContext = setThreadDpiContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
			return previousSettingDpiContext != nullptr;
		};
	settingSpec.destroyed = [&]
		{
			if (setThreadDpiContext && previousSettingDpiContext)
				setThreadDpiContext(previousSettingDpiContext);
		};
	// 故意传旧 popup 样式，确认 Setting 角色会恢复独立应用窗口合同。
	settingSpec.style = WS_POPUP;
	settingSpec.windowProc = SettingFrameTestProc;
	settingSpec.exStyle = WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
	specs.push_back(std::move(settingSpec));
	auto observerSpec = makeSpec(WindowRole::DisplayObserver, L"DisplayObserver");
	observerSpec.bindMessages = false;
	specs.push_back(std::move(observerSpec));

	Service service(8);
	check(service.Start(std::move(specs)), "start");
	check(service.Running() && service.AllReady() && service.OverlayReady()
		&& service.SettingReady(), "ready");

	constexpr WindowRole roles[] = {
		WindowRole::MagnifierHost,
		WindowRole::MagnifierChild,
		WindowRole::DrawpadPresentation,
		WindowRole::Drawpad,
		WindowRole::PptBottomLeft,
		WindowRole::PptBottomRight,
		WindowRole::PptMiddleLeft,
		WindowRole::PptMiddleRight,
		WindowRole::Bar,
		WindowRole::Setting,
		WindowRole::DisplayObserver,
	};
	for (const auto role : roles)
	{
		const auto index = static_cast<std::size_t>(role);
		check(service.Handle(role) && service.Ready(role), "role handle ready");
		check(service.OwnerThreadId(role) != 0
			&& service.OwnerThreadId(role) == callbackThreads[index].load(std::memory_order_acquire),
			"create callback owner thread");
	}

	const DWORD overlayThread = service.OwnerThreadId(WindowRole::MagnifierHost);
	check(service.OwnerThreadId(WindowRole::MagnifierChild) == overlayThread
		&& service.OwnerThreadId(WindowRole::DrawpadPresentation) == overlayThread
		&& service.OwnerThreadId(WindowRole::Drawpad) == overlayThread
		&& service.OwnerThreadId(WindowRole::PptBottomLeft) == overlayThread
		&& service.OwnerThreadId(WindowRole::PptBottomRight) == overlayThread
		&& service.OwnerThreadId(WindowRole::PptMiddleLeft) == overlayThread
		&& service.OwnerThreadId(WindowRole::PptMiddleRight) == overlayThread
		&& service.OwnerThreadId(WindowRole::Bar) == overlayThread
		&& service.OwnerThreadId(WindowRole::DisplayObserver) == overlayThread,
		"single overlay owner thread");
	check(service.OwnerThreadId(WindowRole::Setting) != overlayThread,
		"dedicated setting owner thread");

	const HWND magnifierHost = service.Handle(WindowRole::MagnifierHost);
	const HWND magnifierChild = service.Handle(WindowRole::MagnifierChild);
	const HWND drawpadPresentation = service.Handle(WindowRole::DrawpadPresentation);
	const HWND drawpad = service.Handle(WindowRole::Drawpad);
	const HWND pptBottomLeft = service.Handle(WindowRole::PptBottomLeft);
	const HWND pptBottomRight = service.Handle(WindowRole::PptBottomRight);
	const HWND pptMiddleLeft = service.Handle(WindowRole::PptMiddleLeft);
	const HWND pptMiddleRight = service.Handle(WindowRole::PptMiddleRight);
	const HWND bar = service.Handle(WindowRole::Bar);
	const HWND setting = service.Handle(WindowRole::Setting);
	const HWND observer = service.Handle(WindowRole::DisplayObserver);
	const std::array overlayOwnerTree{
		magnifierHost,
		drawpadPresentation,
		drawpad,
		pptBottomLeft,
		pptBottomRight,
		pptMiddleLeft,
		pptMiddleRight,
		bar,
	};
	const std::array nonRootOverlayWindows{
		drawpadPresentation,
		drawpad,
		pptBottomLeft,
		pptBottomRight,
		pptMiddleLeft,
		pptMiddleRight,
		bar,
	};
	check(service.OverlayRoot() == magnifierHost, "overlay root");
	check(GetParent(magnifierChild) == magnifierHost, "magnifier child parent");
	check(GetWindow(drawpadPresentation, GW_OWNER) == magnifierHost,
		"drawpad presentation magnifier host owner");
	check(GetWindow(drawpad, GW_OWNER) == drawpadPresentation,
		"drawpad presentation owner");
	check(GetWindow(pptBottomLeft, GW_OWNER) == drawpad
		&& GetWindow(pptBottomRight, GW_OWNER) == drawpad
		&& GetWindow(pptMiddleLeft, GW_OWNER) == drawpad
		&& GetWindow(pptMiddleRight, GW_OWNER) == drawpad, "four ppt drawpad owner");
	check(GetWindow(bar, GW_OWNER) == drawpad, "bar drawpad owner");
	check(GetWindow(setting, GW_OWNER) == nullptr, "setting no owner");
	check((GetWindowLongPtrW(drawpad, GWL_STYLE) & WS_CHILD) == 0,
		"drawpad remains a top-level owned popup");
	auto barAboveDrawpadSurfaces = [&]() noexcept
		{
			const int barIndex = ZOrderIndex(bar);
			return barIndex >= 0 && barIndex < ZOrderIndex(drawpad)
				&& barIndex < ZOrderIndex(drawpadPresentation);
		};
	check(service.Show(WindowRole::Bar), "show bar for drawpad surface ordering");
	check(service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Presentation)
		&& !IsWindowVisible(drawpad) && IsWindowVisible(drawpadPresentation)
		&& IsWindowVisible(bar) && barAboveDrawpadSurfaces(),
		"bar stays above both drawpad surfaces in presentation mode");
	check(service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Primary)
		&& IsWindowVisible(drawpad) && !IsWindowVisible(drawpadPresentation)
		&& IsWindowVisible(bar) && barAboveDrawpadSurfaces(),
		"bar stays above both drawpad surfaces in primary mode");
	check(service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Hidden)
		&& service.Hide(WindowRole::Bar)
		&& !IsWindowVisible(drawpad) && !IsWindowVisible(drawpadPresentation)
		&& !IsWindowVisible(bar),
		"drawpad surface test restores hidden owner tree");
	check(GetAncestor(observer, GA_PARENT) == GetDesktopWindow() && !GetWindow(observer, GW_OWNER)
		&& !IsWindowVisible(observer)
		&& (GetWindowLongPtrW(observer, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0,
		"observer hidden top-level tool window receives display broadcasts");
	{
		// 多屏 2：异步 RequestSetBounds 只入队，由 owner 线程把画布窗口对一起移到宿主屏矩形；stillDesired 为假时不执行。
		RECT original{};
		check(GetWindowRect(drawpad, &original) != FALSE, "drawpad bounds before host follow");
		const RECT moved{ original.left + 37, original.top + 23, original.right + 37 + 16, original.bottom + 23 + 8 };
		const auto waitBounds = [](HWND hwnd, const RECT& expected)
		{
			for (int attempt = 0; attempt < 200; ++attempt)
			{
				RECT actual{};
				if (GetWindowRect(hwnd, &actual) && EqualRect(&actual, &expected)) return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		};
		check(service.RequestSetBounds(WindowRole::Drawpad, moved, [] { return false; })
			&& !waitBounds(drawpad, moved), "host follow request is dropped once no longer desired");
		check(service.RequestSetBounds(WindowRole::Drawpad, moved)
			&& waitBounds(drawpad, moved) && waitBounds(drawpadPresentation, moved),
			"host follow request moves both drawpad surfaces asynchronously");
		check(service.SetBounds(WindowRole::Drawpad, original) && waitBounds(drawpad, original)
			&& waitBounds(drawpadPresentation, original), "host follow test restores drawpad bounds");
	}
	{
		// 多屏 5：副屏画布窗口对旁表——照抄主画布对、以主 DrawpadPresentation 为 owner 且排在主 Drawpad 之下；
		// 显隐与穿透跟随主画布对，抑制或与主画布同屏时隐藏；移屏保留窗口，空请求全部销毁。
		const auto waitFor = [](auto&& condition)
		{
			for (int attempt = 0; attempt < 400; ++attempt)
			{
				if (condition()) return true;
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return false;
		};
		const auto findPair = [&](const wchar_t* identity) -> std::optional<SecondaryCanvasPair>
		{
			for (const auto& pair : service.SecondaryCanvasPairs())
				if (pair.identity == identity) return pair;
			return std::nullopt;
		};
		const auto transparent = [](HWND hwnd) { return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0; };
		const auto committed = [&](const CommandReceipt& receipt)
		{ return waitFor([&] { return receipt.Phase() == Inkeys::Window::CommandPhase::Committed; }); };
		RECT primaryBounds{};
		check(GetWindowRect(drawpad, &primaryBounds) != FALSE && service.SecondaryCanvasPairs().empty(),
			"secondary canvas fixture starts without pairs");
		const LONG width = primaryBounds.right - primaryBounds.left;
		const RECT first{ primaryBounds.right + 40, primaryBounds.top, primaryBounds.right + 40 + width, primaryBounds.bottom };
		const RECT second{ first.right + 40, primaryBounds.top, first.right + 40 + width, primaryBounds.bottom };
		check(committed(service.RequestSecondaryCanvasPairs({ { L"test:A", first }, { L"test:B", second }, { L"test:A", second } }))
			&& service.SecondaryCanvasPairs().size() == 2, "secondary canvas request creates one pair per identity");
		const auto a = findPair(L"test:A");
		const auto b = findPair(L"test:B");
		check(a && b && a->drawpad && a->presentation && a->generation && b->generation && a->generation != b->generation
			&& EqualRect(&a->bounds, &first) && EqualRect(&b->bounds, &second), "secondary canvas snapshot");
		if (a && b)
		{
			RECT actual{};
			check(GetWindowRect(a->drawpad, &actual) && EqualRect(&actual, &first)
				&& GetWindowRect(a->presentation, &actual) && EqualRect(&actual, &first), "secondary canvas covers its monitor bounds");
			check(GetWindow(a->drawpad, GW_OWNER) == drawpadPresentation && GetWindow(a->presentation, GW_OWNER) == drawpadPresentation
				&& GetWindow(b->drawpad, GW_OWNER) == drawpadPresentation, "secondary canvas owned by primary presentation surface");
			// 多屏 9：每屏一组定格放大镜，宿主以主放大镜为 owner、比屏幕少 1 像素高，控件为其子窗口；排在本屏画布对下层窗口之下。
			RECT magnifierBounds{};
			check(a->magnifierHost && a->magnifierChild && b->magnifierHost && a->magnifierGeneration
				&& GetWindow(a->magnifierHost, GW_OWNER) == magnifierHost && GetParent(a->magnifierChild) == a->magnifierHost
				&& GetWindowRect(a->magnifierHost, &magnifierBounds) && magnifierBounds.left == first.left
				&& magnifierBounds.top == first.top && magnifierBounds.right == first.right && magnifierBounds.bottom == first.bottom - 1
				&& !IsWindowVisible(a->magnifierHost), "secondary magnifier group covers its monitor");
			check(ZOrderIndex(a->presentation) < ZOrderIndex(a->magnifierHost)
				&& ZOrderIndex(a->magnifierHost) < ZOrderIndex(magnifierHost), "secondary magnifier sits below its canvas pair");
			check(!service.SetSecondaryMagnifierVisible(drawpad, a->magnifierGeneration, true)
				&& !service.SetSecondaryMagnifierVisible(a->magnifierHost, a->magnifierGeneration + 100, true)
				&& !IsWindowVisible(a->magnifierHost), "secondary magnifier entry rejects other windows and stale generations");
			check(service.SetSecondaryMagnifierVisible(a->magnifierHost, a->magnifierGeneration, true) && IsWindowVisible(a->magnifierHost)
				&& IsWindowVisible(a->magnifierChild) && ZOrderIndex(a->presentation) < ZOrderIndex(a->magnifierHost),
				"secondary magnifier shows with its control below its canvas pair");
			check(service.SetSecondaryMagnifierVisible(a->magnifierHost, a->magnifierGeneration, false) && !IsWindowVisible(a->magnifierHost),
				"secondary magnifier hides");
			{
				// 定格步骤在窗口 owner 线程执行，身份不符时不调用。
				std::atomic<DWORD> stepThread = 0;
				HWND stepHost = nullptr, stepChild = nullptr;
				check(!service.RunSecondaryMagnifierStep(a->magnifierHost, a->magnifierGeneration + 100,
					[&](HWND, HWND) { stepThread = GetCurrentThreadId(); return true; }) && stepThread.load() == 0,
					"stale magnifier step is not executed");
				check(service.RunSecondaryMagnifierStep(a->magnifierHost, a->magnifierGeneration,
					[&](HWND host, HWND child) { stepThread = GetCurrentThreadId(); stepHost = host; stepChild = child; return true; })
					&& stepThread.load() == service.OwnerThreadId(WindowRole::Drawpad) && stepHost == a->magnifierHost
					&& stepChild == a->magnifierChild, "magnifier step runs on the window owner thread with current handles");
			}
			check(!IsWindowVisible(a->drawpad) && !IsWindowVisible(a->presentation), "secondary canvas hidden while primary is hidden");
			check(service.Show(WindowRole::Bar) && service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Primary)
				&& waitFor([&] { return IsWindowVisible(a->drawpad) && IsWindowVisible(b->drawpad)
					&& !IsWindowVisible(a->presentation) && !IsWindowVisible(b->presentation); }),
				"secondary canvas follows primary surface visibility");
			check(ZOrderIndex(bar) >= 0 && ZOrderIndex(bar) < ZOrderIndex(drawpad) && ZOrderIndex(drawpad) < ZOrderIndex(a->drawpad)
				&& ZOrderIndex(drawpad) < ZOrderIndex(b->drawpad) && ZOrderIndex(a->drawpad) < ZOrderIndex(a->presentation)
				&& ZOrderIndex(a->presentation) < ZOrderIndex(drawpadPresentation), "bar and primary drawpad stay above secondary canvases");
			check(service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Presentation)
				&& waitFor([&] { return !IsWindowVisible(a->drawpad) && IsWindowVisible(a->presentation) && IsWindowVisible(b->presentation); }),
				"secondary canvas follows presentation surface");
			check(service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Primary)
				&& service.SetClickThrough(WindowRole::Drawpad, true)
				&& waitFor([&] { return IsWindowVisible(a->drawpad) && transparent(a->drawpad) && transparent(b->drawpad); }),
				"secondary canvas follows primary click-through");
			check(service.SetClickThrough(WindowRole::Drawpad, false)
				&& waitFor([&] { return !transparent(a->drawpad) && !transparent(b->drawpad); }), "secondary canvas click-through restored");
			service.SetSecondaryCanvasesSuppressed(true);
			check(waitFor([&] { return !IsWindowVisible(a->drawpad) && !IsWindowVisible(b->drawpad); }), "suppressed secondary canvases hide");
			service.SetSecondaryCanvasesSuppressed(false);
			check(waitFor([&] { return IsWindowVisible(a->drawpad) && IsWindowVisible(b->drawpad); }), "secondary canvases reappear");
			check(!service.SetSecondaryExtendedStyleFlags(drawpad, WS_EX_LAYERED, 0), "secondary style entry rejects the primary drawpad");
			check(service.SetSecondaryExtendedStyleFlags(a->drawpad, 0, WS_EX_LAYERED)
				&& waitFor([&] { return !IsWindowVisible(a->drawpad) && IsWindowVisible(b->drawpad); }),
				"redirected secondary drawpad waits for its first frame");
			service.SetSecondaryCanvasPresented(a->drawpad, a->generation + 1, true); // 代次不符：忽略
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			check(!IsWindowVisible(a->drawpad), "stale-generation present notice is ignored");
			service.SetSecondaryCanvasPresented(a->drawpad, a->generation, true);
			check(waitFor([&] { return IsWindowVisible(a->drawpad); }), "presented secondary drawpad shows");
			check(service.SetSecondaryExtendedStyleFlags(a->drawpad, WS_EX_LAYERED, 0)
				&& (GetWindowLongPtrW(a->drawpad, GWL_EXSTYLE) & WS_EX_LAYERED) != 0, "secondary style entry restores layered");
			// 移到与主画布重叠的位置：保留同一窗口，但不能与主画布同屏显示。
			const RECT overlapping{ primaryBounds.left + 10, primaryBounds.top, primaryBounds.right + 10, primaryBounds.bottom };
			check(committed(service.RequestSecondaryCanvasPairs({ { L"test:A", overlapping }, { L"test:B", second } }))
				&& findPair(L"test:A") && findPair(L"test:A")->generation == a->generation
				&& GetWindowRect(a->drawpad, &actual) && EqualRect(&actual, &overlapping), "secondary canvas moves in place");
			check(GetWindowRect(a->magnifierHost, &magnifierBounds) && magnifierBounds.left == overlapping.left
				&& magnifierBounds.bottom == overlapping.bottom - 1 && !IsWindowVisible(a->magnifierHost),
				"secondary magnifier moves with its canvas pair");
			{
				// 多屏 9：放大镜被意外销毁后，同一拓扑的请求补建并重新发布快照。
				const HWND lostHost = a->magnifierHost;
				SendMessageW(lostHost, WM_CLOSE, 0, 0);
				check(waitFor([&] { return !IsWindow(lostHost); })
					&& committed(service.RequestSecondaryCanvasPairs({ { L"test:A", overlapping }, { L"test:B", second } }))
					&& findPair(L"test:A") && findPair(L"test:A")->magnifierHost && findPair(L"test:A")->magnifierHost != lostHost
					&& IsWindow(findPair(L"test:A")->magnifierHost) && findPair(L"test:A")->generation == a->generation,
					"missing secondary magnifier is recreated for the same topology");
			}
			check(waitFor([&] { return IsWindowVisible(b->drawpad); }) && !IsWindowVisible(a->drawpad),
				"secondary canvas overlapping the primary host stays hidden");
			{
				// 多屏 6 跟进：退休项保留同一窗口对（同句柄、同代次）并隐藏，不补建放大镜；没有旧窗口的退休项不新建。
				check(committed(service.RequestSecondaryCanvasPairs({ { L"test:A", overlapping }, { L"test:B", second, true },
					{ L"test:C", second, true } })) && service.SecondaryCanvasPairs().size() == 2 && !findPair(L"test:C")
					&& findPair(L"test:B") && findPair(L"test:B")->retiring && !findPair(L"test:A")->retiring
					&& findPair(L"test:B")->drawpad == b->drawpad && findPair(L"test:B")->generation == b->generation
					&& waitFor([&] { return !IsWindowVisible(b->drawpad) && !IsWindowVisible(b->presentation); }),
					"retiring secondary canvas is kept hidden until it is dropped");
				check(!service.SetSecondaryMagnifierVisible(b->magnifierHost, b->magnifierGeneration, true) && !IsWindowVisible(b->magnifierHost),
					"retiring secondary canvas rejects its magnifier");
			}
			check(service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Hidden) && service.Hide(WindowRole::Bar)
				&& waitFor([&] { return !IsWindowVisible(b->drawpad) && !IsWindowVisible(b->presentation); }),
				"secondary canvas hides with primary surface");
		}
		check(committed(service.RequestSecondaryCanvasPairs({})) && service.SecondaryCanvasPairs().empty()
			&& (!a || (!IsWindow(a->drawpad) && !IsWindow(a->presentation) && !IsWindow(a->magnifierHost)))
			&& (!b || (!IsWindow(b->drawpad) && !IsWindow(b->magnifierHost))),
			"empty secondary canvas request destroys all pairs");
	}

	const auto settingStyle = static_cast<DWORD>(GetWindowLongPtrW(setting, GWL_STYLE));
	const auto settingExStyle = static_cast<DWORD>(GetWindowLongPtrW(setting, GWL_EXSTYLE));
	const bool legacySettingFrame = UsesLegacySettingFrame();
	const DWORD expectedSettingStyle = legacySettingFrame
		? SettingWindowStyle & ~WS_CAPTION : SettingWindowStyle;
	check((settingStyle & expectedSettingStyle) == expectedSettingStyle
		&& (settingStyle & WS_CAPTION) == (legacySettingFrame ? 0U : WS_CAPTION)
		&& (settingStyle & WS_POPUP) == 0,
		"setting keeps native sizing semantics and only legacy Aero removes caption drawing");
	const HMENU settingSystemMenu = GetSystemMenu(setting, FALSE);
	check(settingSystemMenu && IsMenu(settingSystemMenu)
		&& GetMenuState(settingSystemMenu, SC_CLOSE, MF_BYCOMMAND) != static_cast<UINT>(-1)
		&& GetMenuState(settingSystemMenu, SC_MINIMIZE, MF_BYCOMMAND) != static_cast<UINT>(-1)
		&& GetMenuState(settingSystemMenu, SC_MAXIMIZE, MF_BYCOMMAND) != static_cast<UINT>(-1),
		"setting retains its HWND-owned native close/minimize/maximize system menu after caption policy");
	check((settingExStyle & WS_EX_APPWINDOW) != 0
		&& (settingExStyle & (WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) == 0,
		"setting app ex-style");
	const bool settingClientMatches = settingClientMeasured
		&& settingClient.right - settingClient.left == 160
		&& settingClient.bottom - settingClient.top == 90;
	if (!settingClientMatches)
		std::cerr << "Setting creation geometry: client="
			<< settingClient.right - settingClient.left << 'x' << settingClient.bottom - settingClient.top
			<< " outer=" << settingOuter.right - settingOuter.left << 'x' << settingOuter.bottom - settingOuter.top
			<< " dpi=" << settingDpi << " native-min-track="
			<< settingMinimumTrack.cx << 'x' << settingMinimumTrack.cy << '\n';
	check(settingClientMatches, "setting spec dimensions describe the client area");
	check(reinterpret_cast<HICON>(SendMessageW(setting, WM_GETICON, ICON_BIG, 0)) != nullptr,
		"setting icon");
	check(service.Title(WindowRole::Setting) == L"Window test Setting", "title helper");

	const RECT requestedBounds{ 110, 120, 310, 260 };
	check(service.SetBounds(WindowRole::Bar, requestedBounds), "set bounds command");
	RECT actualBounds{};
	GetWindowRect(bar, &actualBounds);
	check(actualBounds.left == requestedBounds.left && actualBounds.top == requestedBounds.top
		&& actualBounds.right == requestedBounds.right && actualBounds.bottom == requestedBounds.bottom,
		"bounds applied");
	check(service.SetClickThrough(WindowRole::Bar, true)
		&& (GetWindowLongPtrW(bar, GWL_EXSTYLE) & WS_EX_TRANSPARENT), "click through on");
	check(service.SetClickThrough(WindowRole::Bar, false)
		&& !(GetWindowLongPtrW(bar, GWL_EXSTYLE) & WS_EX_TRANSPARENT), "click through off");
	check(service.Show(WindowRole::Setting)
		&& (GetWindowLongPtrW(setting, GWL_STYLE) & WS_VISIBLE), "show command");
	check(service.Hide(WindowRole::Setting)
		&& !(GetWindowLongPtrW(setting, GWL_STYLE) & WS_VISIBLE), "hide command");
	bool nonRootTopmost = false;
	for (const HWND hwnd : nonRootOverlayWindows)
		nonRootTopmost = nonRootTopmost
			|| (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
	check(!nonRootTopmost,
		"non-root has no independent topmost before refresh");

	// 竞争窗保持隐藏，观察 Win32 是否把根带到竞争窗上方。
	const HWND competingTopmost = CreateWindowExW(
		WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
		L"Static", L"Window test competing topmost", WS_POPUP,
		400, 400, 120, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
	check(competingTopmost != nullptr, "create hidden competing topmost");
	if (competingTopmost)
	{
		check(SetWindowPos(competingTopmost, HWND_TOPMOST, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE,
			"position hidden competing topmost");
		check(!IsWindowVisible(magnifierHost)
			&& !IsWindowVisible(competingTopmost),
			"topmost ordering probe remains hidden");
		check(IsOwnerTreeBelow(overlayOwnerTree, competingTopmost),
			"competing topmost starts above owner tree");
	}
	auto logOwnerTree = [&](const char* phase)
		{
			std::cerr << "window owner order phase=" << phase
				<< " policy=" << service.OverlayTopmost()
				<< " whiteboard=" << service.WhiteboardWindowMode()
				<< " competitorZ=" << ZOrderIndex(competingTopmost) << '\n';
			for (const HWND member : overlayOwnerTree)
				std::cerr << " hwnd=" << member << " owner=" << GetWindow(member, GW_OWNER)
					<< " z=" << ZOrderIndex(member)
					<< " topmost=" << ((GetWindowLongPtrW(member, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0)
					<< " visible=" << IsWindowVisible(member) << '\n';
			const HWND foreground = GetForegroundWindow();
			DWORD foregroundProcess = 0;
			const DWORD foregroundThread = GetWindowThreadProcessId(foreground, &foregroundProcess);
			std::cerr << " foreground=" << foreground << " foregroundPid=" << foregroundProcess
				<< " foregroundTid=" << foregroundThread
				<< " overlayHkl=" << GetKeyboardLayout(overlayThread)
				<< " settingHkl=" << GetKeyboardLayout(service.OwnerThreadId(WindowRole::Setting))
				<< " foregroundHkl=" << GetKeyboardLayout(foregroundThread) << '\n';
			// 默认 IME 等系统辅助窗也可能进入 owner 链；失败时保留全部同进程事实。
			int z = 0;
			for (HWND candidate = GetTopWindow(nullptr); candidate;
				candidate = GetWindow(candidate, GW_HWNDNEXT), ++z)
			{
				DWORD process = 0;
				const DWORD thread = GetWindowThreadProcessId(candidate, &process);
				if (process != GetCurrentProcessId() || ContainsWindow(overlayOwnerTree, candidate))
					continue;
				wchar_t title[256]{};
				wchar_t className[256]{};
				GetWindowTextW(candidate, title, 256);
				GetClassNameW(candidate, className, 256);
				std::wcerr << L" auxiliary hwnd=" << candidate << L" owner=" << GetWindow(candidate, GW_OWNER)
					<< L" tid=" << thread << L" z=" << z
					<< L" style=" << GetWindowLongPtrW(candidate, GWL_STYLE)
					<< L" exstyle=" << GetWindowLongPtrW(candidate, GWL_EXSTYLE)
					<< L" visible=" << IsWindowVisible(candidate)
					<< L" class=[" << className << L"] title=[" << title << L"]\n";
			}
		};
	if (competingTopmost && !IsOwnerTreeBelow(overlayOwnerTree, competingTopmost))
		logOwnerTree("before-root-refresh");
	{
		const std::array windows{ magnifierHost, drawpadPresentation, drawpad, bar,
			pptBottomLeft, pptBottomRight, pptMiddleLeft, pptMiddleRight, setting, competingTopmost };
		const auto nativeState = [&]
		{
			struct State
			{
				std::vector<HWND> order;
				std::array<HWND, 10> owners{};
				std::array<BOOL, 10> visible{};
				bool operator==(const State&) const = default;
			} state;
			for (HWND hwnd = GetTopWindow(nullptr); hwnd; hwnd = GetWindow(hwnd, GW_HWNDNEXT))
				if (ContainsWindow(windows, hwnd)) state.order.push_back(hwnd);
			for (std::size_t i = 0; i < windows.size(); ++i)
			{
				if (!windows[i]) continue;
				state.owners[i] = GetWindow(windows[i], GW_OWNER);
				state.visible[i] = IsWindowVisible(windows[i]);
			}
			return state;
		};
		const auto before = nativeState();
		const auto snapshot = service.CaptureDiagnosticSnapshot();
		const auto after = nativeState();
		const auto matches = [&](const WindowDiagnosticEntry& entry, WindowRole role, HWND hwnd)
		{
			return entry.hwnd && entry.hwnd == hwnd && entry.generation != 0
				&& entry.generation == service.WindowGeneration(role);
		};
		check(snapshot && matches(snapshot->root, WindowRole::MagnifierHost, service.OverlayRoot())
			&& matches(snapshot->drawpad, WindowRole::Drawpad, drawpad)
			&& matches(snapshot->bar, WindowRole::Bar, bar)
			&& before.order.size() == windows.size() - (competingTopmost ? 0 : 1) && before == after,
			"diagnostic snapshot preserves window Z order, owners and visibility and reports live identities");
	}
	const auto drawpadGeneration = service.WindowGeneration(WindowRole::Drawpad);
	check(Detail::PrepareDraw3WindowIdentity(drawpad && IsWindow(drawpad),
		[] { return false; }, [&] { return service.Handle(WindowRole::Drawpad) == drawpad
			&& drawpadGeneration != 0 && service.WindowGeneration(WindowRole::Drawpad) == drawpadGeneration; })
		== Detail::Draw3WindowIdentity::Ready, "root raise failure does not reject a live Drawpad at startup");
	check(service.RequestTopmostRefresh(RootRaiseTrigger::Diagnostic), "root-only topmost refresh");
	if (!(GetWindowLongPtrW(magnifierHost, GWL_EXSTYLE) & WS_EX_TOPMOST)
		|| (competingTopmost && !IsAbove(magnifierHost, competingTopmost)))
		logOwnerTree("after-root-refresh");
	check((GetWindowLongPtrW(magnifierHost, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0,
		"overlay root receives topmost style");
	check(HasConsistentOwnerBand(overlayOwnerTree, true),
		"root topmost refresh propagates band and owner order to every overlay");
	if (competingTopmost)
	{
		check(IsAbove(magnifierHost, competingTopmost), "hidden root refresh raises root above competitor");
		check(SetWindowPos(competingTopmost, bar, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER)
			&& GetWindow(competingTopmost, GW_OWNER) == nullptr
			&& IsAbove(bar, competingTopmost) && IsAbove(competingTopmost, magnifierHost),
			"independent topmost window can interleave with the owner tree");
		check(service.RequestTopmostRefresh(RootRaiseTrigger::Diagnostic),
			"external interleaving does not cause root refresh to fail");
	}
	check(service.SetOverlayTopmost(false) && !service.OverlayTopmost()
		&& !(GetWindowLongPtrW(magnifierHost, GWL_EXSTYLE) & WS_EX_TOPMOST),
		"persistent overlay notopmost refresh");
	if (competingTopmost)
		check(IsOwnerTreeBelow(overlayOwnerTree, competingTopmost),
			"notopmost owner tree returns below competing topmost");
	check(HasConsistentOwnerBand(overlayOwnerTree, false),
		"root notopmost refresh propagates band and owner order to every overlay");
	check(!service.OverlayFullscreen(), "overlay defaults to non-fullscreen");
	check(service.SetOverlayFullscreen(true) && service.OverlayFullscreen()
		&& !(GetWindowLongPtrW(magnifierHost, GWL_EXSTYLE) & WS_EX_TOPMOST),
		"fullscreen mark persists independently of topmost");
	check(service.SetOverlayFullscreen(false) && !service.OverlayFullscreen(),
		"fullscreen mark clears without restoring topmost");
	check(service.SetOverlayTopmost(true) && service.OverlayTopmost()
		&& (GetWindowLongPtrW(magnifierHost, GWL_EXSTYLE) & WS_EX_TOPMOST),
		"persistent overlay topmost restore");
	// 四个检查各含一次实际操作；仅在这一次断言失败后采样，不重放操作。
	const auto logSettingOrder = [&](const char* phase)
	{
		const auto snapshot = service.CaptureDiagnosticSnapshot();
		std::cerr << "setting order phase=" << phase;
		const auto window = [](const char* name, HWND hwnd)
		{
			std::cerr << ' ' << name << '=' << hwnd << "(z=" << ZOrderIndex(hwnd)
				<< ",visible=" << IsWindowVisible(hwnd)
				<< ",topmost=" << ((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) << ')';
		};
		window("setting", setting);
		window("drawpad", drawpad);
		window("drawpadPresentation", drawpadPresentation);
		window("root", service.OverlayRoot());
		const HWND owner = GetWindow(setting, GW_OWNER);
		std::cerr << " settingOwner=" << owner << " ownerChain=";
		for (HWND hop = owner; hop; hop = GetWindow(hop, GW_OWNER))
			std::cerr << hop << "(visible=" << IsWindowVisible(hop) << ") ";
		if (snapshot)
		{
			const auto& raise = snapshot->lastRootRaise;
			std::cerr << " lastRaise=" << raise.state << " trigger=" << raise.trigger
				<< " band=" << (raise.band == HWND_TOPMOST ? "HWND_TOPMOST"
					: raise.band == HWND_NOTOPMOST ? "HWND_NOTOPMOST" : "none");
		}
		else std::cerr << " lastRaise=unavailable trigger=unavailable band=unavailable";
		std::cerr << '\n';
	};
	int beforeSettingCheck = failures;
	// 已置顶根 + 隐藏 Setting 的 attach 也必须立即收敛，不能靠 Show/激活补救。
	check(service.SetSettingOwnedByDrawpad(true)
		&& !IsWindowVisible(setting)
		&& GetWindow(setting, GW_OWNER) == drawpad
		&& ZOrderIndex(setting) >= 0
		&& ZOrderIndex(setting) < ZOrderIndex(drawpad)
		&& ZOrderIndex(setting) < ZOrderIndex(drawpadPresentation),
		"hidden setting attach to prepromoted root prepares ordering without show");
	if (failures != beforeSettingCheck) logSettingOrder("hidden-attach");
	check(service.SetSettingOwnedByDrawpad(false)
		&& service.RequestTopmostRefresh(RootRaiseTrigger::Diagnostic),
		"restore detached setting and promoted root before visible attach");
	check(service.Show(WindowRole::Setting),
		"show setting before owner attach");
	const DWORD settingOwnerThread = service.OwnerThreadId(WindowRole::Setting);
	const auto settingStyleBeforeOwner = GetWindowLongPtrW(setting, GWL_STYLE);
	const auto settingExStyleBeforeOwner = GetWindowLongPtrW(setting, GWL_EXSTYLE);
	const auto settingIconBeforeOwner =
		reinterpret_cast<HICON>(SendMessageW(setting, WM_GETICON, ICON_BIG, 0));
	std::atomic_int settingRefreshes = 0;
	service.SetTopmostRefreshObserver([&] { ++settingRefreshes; });
	// Setting 线程不能等待根刷新；attach 已成功但准备失败时必须回滚 owner。
	check(SendMessageW(setting, kSettingOwnerProbe, TRUE,
		reinterpret_cast<LPARAM>(&service)) == FALSE,
		"setting thread rejects attach requiring root refresh");
	check(GetWindow(setting, GW_OWNER) == nullptr,
		"failed setting preparation restores original owner");
	check(service.SetSettingOwnedByDrawpad(true), "setting attach owner");
	const int attachRefreshes = settingRefreshes.load();
	check(attachRefreshes == 1, "setting attach refreshes root exactly once");
	check(service.SetSettingOwnedByDrawpad(true) && settingRefreshes.load() == attachRefreshes,
		"unchanged correct setting owner avoids repeated root refresh");
	service.SetTopmostRefreshObserver({});
	check(GetWindow(setting, GW_OWNER) == drawpad,
		"setting joins drawpad owner chain");
	beforeSettingCheck = failures;
	check((GetWindowLongPtrW(setting, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0
		&& ZOrderIndex(setting) >= 0
		&& ZOrderIndex(setting) < ZOrderIndex(drawpad)
		&& ZOrderIndex(setting) < ZOrderIndex(drawpadPresentation),
		"visible selection setting immediately rises above both canvases on attach");
	if (failures != beforeSettingCheck) logSettingOrder("visible-attach");
	check(service.OwnerThreadId(WindowRole::Setting) == settingOwnerThread,
		"setting owner thread remains stable");
	check(settingOwnerThread != service.OwnerThreadId(WindowRole::Drawpad),
		"setting keeps dedicated owner thread");
	check(GetWindowLongPtrW(setting, GWL_STYLE) == settingStyleBeforeOwner
		&& (GetWindowLongPtrW(setting, GWL_EXSTYLE) & ~WS_EX_TOPMOST)
			== (settingExStyleBeforeOwner & ~WS_EX_TOPMOST)
		&& reinterpret_cast<HICON>(SendMessageW(
			setting, WM_GETICON, ICON_BIG, 0)) == settingIconBeforeOwner,
		"setting owner attach preserves app window contract");
	beforeSettingCheck = failures;
	check(service.Hide(WindowRole::Setting) && service.Show(WindowRole::Setting)
		&& IsWindowVisible(setting)
		&& ZOrderIndex(setting) >= 0
		&& ZOrderIndex(setting) < ZOrderIndex(drawpad)
		&& ZOrderIndex(setting) < ZOrderIndex(drawpadPresentation),
		"owned setting reshow immediately stays above both canvases");
	if (failures != beforeSettingCheck) logSettingOrder("reshow");
	// 周期根刷新也必须随Drawpad带起已显示的owned Setting，不能只验证Show瞬间。
	const std::array visibleSettingTree{ magnifierHost, drawpadPresentation, drawpad,
		pptBottomLeft, pptBottomRight, pptMiddleLeft, pptMiddleRight, bar, setting };
	const bool settingSurvivesRefresh = service.RequestTopmostRefresh(RootRaiseTrigger::Diagnostic)
		&& IsWindowVisible(setting) && GetWindow(setting, GW_OWNER) == drawpad
		&& HasConsistentOwnerBand(visibleSettingTree, true)
		&& ZOrderIndex(setting) >= 0 && ZOrderIndex(setting) < ZOrderIndex(drawpad)
		&& ZOrderIndex(setting) < ZOrderIndex(drawpadPresentation);
	if (!settingSurvivesRefresh) logSettingOrder("root-refresh");
	if (!settingSurvivesRefresh) logOwnerTree("visible-setting-after-root-refresh");
	check(settingSurvivesRefresh, "root refresh preserves visible owned setting above both canvases");
	check(service.SetOverlayTopmost(false)
		&& service.SetSettingOwnedByDrawpad(true)
		&& (GetWindowLongPtrW(setting, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0
		&& service.Show(WindowRole::Setting)
		&& ZOrderIndex(setting) >= 0
		&& ZOrderIndex(setting) < ZOrderIndex(drawpad)
		&& ZOrderIndex(setting) < ZOrderIndex(drawpadPresentation),
		"setting immediate ordering respects non-topmost root policy");
	check(service.SetOverlayTopmost(true), "restore root policy after setting show");
	check(barAboveDrawpadSurfaces(), "root policy restore keeps bar above both canvas owners");
	if (competingTopmost && !IsAbove(magnifierHost, competingTopmost))
		logOwnerTree("after-setting-root-restore");
	check(service.SetSettingOwnedByDrawpad(false)
		&& service.SetSettingOwnedByDrawpad(false),
		"setting detach owner idempotent");
	check(GetWindow(setting, GW_OWNER) == nullptr
		&& (GetWindowLongPtrW(setting, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0,
		"setting detach leaves topmost owner chain");
	if (competingTopmost)
		check(ZOrderIndex(setting) > ZOrderIndex(competingTopmost),
			"setting detach returns below competing topmost");
	if (competingTopmost && !IsAbove(magnifierHost, competingTopmost))
		logOwnerTree("after-setting-detach");
	if (competingTopmost)
		check(IsAbove(magnifierHost, competingTopmost) && HasConsistentOwnerBand(overlayOwnerTree, true),
			"topmost restore raises the root above its competitor and preserves owner ordering");
	const HWND focusBeforePromote = Service::LastFocusWindow();
	check(service.PromotePptWindow(WindowRole::PptMiddleRight), "promote ppt below bar");
	check(GetWindow(bar, GW_HWNDNEXT) == pptMiddleRight
		&& GetWindow(pptMiddleRight, GW_OWNER) == drawpad,
		"promoted ppt remains drawpad sibling below bar");
	check(Service::LastFocusWindow() == focusBeforePromote,
		"promote ppt does not activate");
	check(service.Hide(WindowRole::PptBottomLeft)
		&& service.Show(WindowRole::PptBottomLeft), "reshow ppt below bar");
	check(GetWindow(bar, GW_HWNDNEXT) == pptBottomLeft
		&& GetWindow(pptBottomLeft, GW_OWNER) == drawpad,
		"reshown ppt remains drawpad sibling below bar");
	check(Service::LastFocusWindow() == focusBeforePromote,
		"reshow ppt does not activate");
	check(service.RequestTopmostRefresh(RootRaiseTrigger::Diagnostic)
		&& HasConsistentOwnerBand(overlayOwnerTree, true),
		"root refresh keeps the expected bands and owned windows above their owners");
	if (competingTopmost)
		check(IsAbove(magnifierHost, competingTopmost),
			"overlay root remains above competing topmost");
	if (competingTopmost)
		check(DestroyWindow(competingTopmost) != FALSE,
			"destroy hidden competing topmost");

	// 交接阶段保留旧组直至新组已显示；终态按原显隐逐个检查所有桌面窗口。
	const auto waitCommand = [](const CommandReceipt& receipt)
	{
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		auto phase = receipt.Phase();
		while ((phase == CommandPhase::Queued || phase == CommandPhase::Executing) &&
			std::chrono::steady_clock::now() < deadline)
		{
			Sleep(1);
			phase = receipt.Phase();
		}
		return phase == CommandPhase::Committed;
	};
	const std::array desktopRoles{ WindowRole::MagnifierHost, WindowRole::DrawpadPresentation,
		WindowRole::Drawpad, WindowRole::PptBottomLeft, WindowRole::PptBottomRight,
		WindowRole::PptMiddleLeft, WindowRole::PptMiddleRight, WindowRole::Bar };
	for (const auto role : desktopRoles)
		if (role != WindowRole::DrawpadPresentation && role != WindowRole::Drawpad)
			check(service.Show(role), "prepare visible desktop overlay");
	check(service.SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility::Primary), "prepare primary desktop output");
	const auto desktopSnapshot = std::make_shared<EnvironmentWindowSnapshot>();
	check(waitCommand(service.RequestEnvironmentWindowSnapshot(desktopSnapshot)), "capture desktop visibility");
	const auto desktopMatches = [&](bool hidden)
	{
		return std::all_of(desktopRoles.begin(), desktopRoles.end(), [&](WindowRole role)
		{
			const auto& surface = desktopSnapshot->surfaces[static_cast<std::size_t>(role)];
			return surface.hwnd == service.Handle(role) && surface.hwnd &&
				(IsWindowVisible(surface.hwnd) != FALSE) == (!hidden && surface.visible) &&
				!(GetWindowLongPtrW(surface.hwnd, GWL_EXSTYLE) & WS_EX_APPWINDOW);
		});
	};
	const auto focusBeforeCandidate = Service::LastFocusWindow();
	const auto board = service.EnsureWhiteboardWindow();
	if (!board || !board->hwnd) { check(false, "create independent whiteboard"); return failures; }
	const HWND boardHwnd = board->hwnd;
	using Action = WhiteboardTransitionAction;
	const auto applyBoard = [&](std::uint64_t id, Action action)
	{ return waitCommand(service.RequestWhiteboardTransition(*board, id, action)); };
	// 设置自有任务栏按钮，单独统计本进程其余可见 APPWINDOW，能抓到重复代次泄漏。
	const auto canvasTaskbarButtons = [&]
	{
		unsigned count = 0;
		for (HWND window = GetTopWindow(nullptr); window; window = GetWindow(window, GW_HWNDNEXT))
		{
			DWORD process = 0;
			GetWindowThreadProcessId(window, &process);
			if (process == GetCurrentProcessId() && window != setting && IsWindowVisible(window) &&
				(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_APPWINDOW)) ++count;
		}
		return count;
	};
	const auto boardShown = [&]
	{
		const auto exStyle = GetWindowLongPtrW(boardHwnd, GWL_EXSTYLE);
		return IsWindowVisible(boardHwnd) && !IsIconic(boardHwnd) && (exStyle & WS_EX_APPWINDOW) &&
			!(exStyle & (WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) && !GetWindow(boardHwnd, GW_OWNER);
	};
	check(!IsWindowVisible(boardHwnd) && desktopMatches(false) && Service::LastFocusWindow() == focusBeforeCandidate,
		"hidden candidate preserves desktop focus and visibility before show");
	check(applyBoard(31, Action::BeginShow) && applyBoard(31, Action::Apply) && boardShown() &&
		desktopMatches(false), "new and old windows are both visible before entering T5a");
	check(waitCommand(service.RequestSettingOwner({SettingOwnerTarget::Whiteboard, board->generation})) &&
		waitCommand(service.RequestDesktopGroupVisibility(desktopSnapshot, true)) && applyBoard(31, Action::Commit) &&
		desktopMatches(true) && boardShown() && canvasTaskbarButtons() == 1 && IsWindowVisible(setting) && GetWindow(setting, GW_OWNER) == boardHwnd,
		"shown independent whiteboard is the only canvas taskbar window and owns visible settings");
	check(IsWindowVisible(setting) && IsAbove(setting, boardHwnd), "enter T5a keeps visible setting above whiteboard");
	GUITHREADINFO activeInfo{sizeof(GUITHREADINFO)};
	check(GetGUIThreadInfo(overlayThread, &activeInfo) && (GetForegroundWindow() != boardHwnd ||
		(activeInfo.hwndActive == boardHwnd && activeInfo.hwndFocus == boardHwnd)),
		"granted whiteboard activation and keyboard focus belong to independent window");
	check((GetWindowLongPtrW(drawpad, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) ==
		(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE), "hidden desktop canvas retains the overlay activation policy");
	check(applyBoard(32, Action::BeginMinimize) && waitCommand(service.RequestDesktopGroupVisibility(desktopSnapshot, false)) &&
		desktopMatches(false) && boardShown(), "desktop appears before the old whiteboard minimizes");
	check(waitCommand(service.RequestSettingOwner({SettingOwnerTarget::Drawpad, service.WindowGeneration(WindowRole::Drawpad)})) &&
		waitCommand(service.RequestWorkspaceRootRaise(true, 32)) && applyBoard(32, Action::Apply) &&
		applyBoard(32, Action::Commit) && desktopMatches(false) && canvasTaskbarButtons() == 1 && IsIconic(boardHwnd) && IsWindowVisible(boardHwnd) &&
		(GetWindowLongPtrW(boardHwnd, GWL_EXSTYLE) & WS_EX_APPWINDOW) && IsWindowVisible(setting) &&
		GetWindow(setting, GW_OWNER) == drawpad, "minimize returns to presentation and keeps one iconic board button");
	check(IsWindowVisible(setting) && IsAbove(setting, drawpad) && IsAbove(setting, drawpadPresentation),
		"leave T5a keeps visible drawpad-owned setting above both canvases");
	check(applyBoard(33, Action::BeginShow) && IsIconic(boardHwnd) && desktopMatches(false) &&
		applyBoard(33, Action::Apply) && boardShown() &&
		waitCommand(service.RequestSettingOwner({SettingOwnerTarget::Whiteboard, board->generation})) &&
		waitCommand(service.RequestDesktopGroupVisibility(desktopSnapshot, true)) && applyBoard(33, Action::Commit) &&
		desktopMatches(true), "restore preserves original HWND and hides desktop only after showing");
	check(IsWindowVisible(setting) && IsAbove(setting, boardHwnd), "restored whiteboard stays below visible setting");
	check(applyBoard(34, Action::BeginMinimize) && waitCommand(service.RequestDesktopGroupVisibility(desktopSnapshot, false)) &&
		waitCommand(service.RequestSettingOwner({})) && applyBoard(34, Action::Apply) && applyBoard(34, Action::Commit) &&
		IsIconic(boardHwnd), "minimize before taskbar close");
	check(applyBoard(35, Action::BeginClose) && applyBoard(35, Action::Apply) && !IsWindowVisible(boardHwnd) &&
		IsWindow(boardHwnd) && applyBoard(35, Action::Commit) && IsWindow(boardHwnd) &&
		waitCommand(service.RequestDestroyWhiteboardWindow(*board)) && !IsWindow(boardHwnd) &&
		!service.Handle(WindowRole::Whiteboard) && desktopMatches(false) && canvasTaskbarButtons() == 0 && !IsIconic(service.OverlayRoot()) &&
		IsWindowVisible(setting), "closing minimized whiteboard removes its button and preserves active desktop");
	check(service.RequestTopmostRefresh(RootRaiseTrigger::Diagnostic) && HasConsistentOwnerBand(overlayOwnerTree, true),
		"desktop root refresh after close preserves overlay band and owner order");

	for (const auto role : roles)
	{
		if (role != WindowRole::DisplayObserver)
			check(service.Show(role), "show before hide all");
	}
	check(service.HideAllUserWindows(), "hide all user windows");
	for (const auto role : roles)
	{
		const HWND hwnd = service.Handle(role);
		check(hwnd && IsWindow(hwnd), "hide all preserves window lifecycle");
		if (role != WindowRole::DisplayObserver)
			check(!IsWindowVisible(hwnd), "hide all removes visible ui");
	}

	Inkeys::Message::Message expected{};
	expected.message = WM_MOUSEMOVE;
	expected.x = 17;
	expected.y = 29;
	expected.lbutton = true;
	check(service.Enqueue(WindowRole::Bar, expected), "message enqueue");
	Inkeys::Message::Message actual{};
	check(service.TryGet(WindowRole::Bar, actual, Inkeys::Message::Filter::Mouse)
		&& actual.message == expected.message
		&& actual.x == expected.x && actual.y == expected.y
		&& actual.lbutton, "message roundtrip");
	check(service.UnbindMessages(WindowRole::Bar), "message unbind on owner thread");
	check(service.BindMessages(WindowRole::Bar), "message bind on owner thread");
	// 绑定 HWND 后队列也可能包含原生 window 消息，只断言目标类别的清除语义。
	service.Clear(WindowRole::Bar);
	check(service.Enqueue(WindowRole::Bar, expected)
		&& service.Clear(WindowRole::Bar, Inkeys::Message::Filter::Mouse) == 1
		&& !service.TryGet(WindowRole::Bar, actual, Inkeys::Message::Filter::Mouse),
		"message clear");

	// 基础 owner 链存在时只能按逆序动态销毁；UI popup 可独立销毁。
	check(!service.Destroy(WindowRole::DrawpadPresentation), "reject middle owner destruction");
	check(service.Destroy(WindowRole::Bar) && !IsWindow(bar), "destroy leaf on owner thread");
	auto replacementBar = makeSpec(WindowRole::Bar, L"ReplacementBar");
	check(service.Create(std::move(replacementBar))
		&& IsWindow(service.Handle(WindowRole::Bar)), "create leaf on owner thread");
	check(service.Destroy(WindowRole::Setting) && !IsWindow(setting),
		"destroy setting on owner thread");
	check(!service.SetSettingOwnedByDrawpad(true),
		"setting owner command rejects missing setting handle");

	std::array<HWND, static_cast<std::size_t>(WindowRole::Count)> handles{};
	for (const auto role : roles)
		handles[static_cast<std::size_t>(role)] = service.Handle(role);
	service.StopAndJoin();
	check(!service.Running() && !service.AllReady(), "stopped state");
	for (const auto role : roles)
	{
		const auto index = static_cast<std::size_t>(role);
		check(service.Handle(role) == nullptr && !service.Ready(role)
			&& service.OwnerThreadId(role) == 0 && !IsWindow(handles[index]),
			"reverse lifecycle cleanup");
	}

	std::vector<WindowSpec> incompleteSpecs;
	incompleteSpecs.push_back(makeSpec(WindowRole::Setting, L"IncompleteSetting"));
	check(service.Start(std::move(incompleteSpecs)), "start setting without drawpad");
	check(!service.SetSettingOwnedByDrawpad(true),
		"setting owner command rejects missing drawpad");
	check(service.SetSettingOwnedByDrawpad(false),
		"setting detach remains idempotent without drawpad");
	service.StopAndJoin();

	std::vector<WindowSpec> incompleteChainSpecs;
	incompleteChainSpecs.push_back(makeSpec(WindowRole::Drawpad, L"IncompleteDrawpad"));
	check(!service.Start(std::move(incompleteChainSpecs)),
		"static drawpad rejects missing presentation owner");

	std::vector<WindowSpec> dynamicChainSpecs;
	dynamicChainSpecs.push_back(makeSpec(WindowRole::MagnifierHost, L"DynamicMagnifier"));
	check(service.Start(std::move(dynamicChainSpecs)), "start dynamic drawpad chain");
	auto orphanDynamicDrawpad = makeSpec(WindowRole::Drawpad, L"OrphanDynamicDrawpad");
	check(!service.Create(std::move(orphanDynamicDrawpad)),
		"dynamic drawpad rejects missing presentation owner");
	auto dynamicPresentation = makeSpec(
		WindowRole::DrawpadPresentation, L"DynamicPresentation");
	auto dynamicDrawpad = makeSpec(WindowRole::Drawpad, L"DynamicDrawpad");
	check(service.Create(std::move(dynamicPresentation))
		&& service.Create(std::move(dynamicDrawpad)),
		"create dynamic drawpad surfaces");
	check(service.OverlayRoot() == service.Handle(WindowRole::MagnifierHost)
		&& GetWindow(service.Handle(WindowRole::DrawpadPresentation), GW_OWNER) == service.OverlayRoot()
		&& GetWindow(service.Handle(WindowRole::Drawpad), GW_OWNER) ==
		service.Handle(WindowRole::DrawpadPresentation),
		"dynamic drawpad surface owner chain");
	service.StopAndJoin();

	// stop 后可以重新创建新的 owner threads 和 channels。
	std::vector<WindowSpec> restartSpecs;
	restartSpecs.push_back(makeSpec(WindowRole::Bar, L"RestartBar"));
	check(service.Start(std::move(restartSpecs))
		&& service.Running() && service.Ready(WindowRole::Bar), "restart");
	service.StopAndJoin();
	failures += RunWindowExitVisibilityTests();
	failures += RunSettingCaptureTests();
	return failures;
}
