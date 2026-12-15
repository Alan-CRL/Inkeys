module;

#include <objbase.h>
#include <shobjidl.h>
#include <windows.h>
#include <winternl.h>
#include <dwmapi.h>
#include "../UI/Setting/Setting.Layout.h"
#pragma comment(lib, "dwmapi.lib")

#include "../Helper/FailedCleanupDeadline.h"
#include "../Log/Log.h"
#include "../Drawing/Draw3/Draw3.DiagnosticOutput.h"
#include "Window.CommandCompletion.h"
#include "Window.CandidateMailbox.h"
#include "Window.PresentationLease.h"
#include "Window.NativeEventMailbox.h"
#include "Window.ZOrderPolicy.h"
#include "Window.SafetyOverride.h"
#include "Window.ShellFullscreen.h"
#include "Window.DiagnosticSnapshot.h"
#include "../../resource.h"
#include "Window.CanvasPolicy.h"
#include "Window.MessageDispatch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <optional>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

module Inkeys.Window;

import Inkeys.Display;

#include "Window.Whiteboard.inl"

namespace
{
	using Inkeys::Window::WindowRole;

	constexpr std::size_t RoleCount = static_cast<std::size_t>(WindowRole::Count);

	[[nodiscard]] constexpr std::size_t RoleIndex(WindowRole role) noexcept
	{
		return static_cast<std::size_t>(role);
	}

	[[nodiscard]] constexpr bool IsValidRole(WindowRole role) noexcept
	{
		return RoleIndex(role) < RoleCount;
	}

	[[nodiscard]] constexpr bool IsCanvas(WindowRole role) noexcept
	{
		return role == WindowRole::Drawpad || role == WindowRole::DrawpadPresentation;
	}

	[[nodiscard]] constexpr bool IsSetting(WindowRole role) noexcept
	{
		return role == WindowRole::Setting;
	}

	[[nodiscard]] constexpr bool IsDisplayObserver(WindowRole role) noexcept
	{
		return role == WindowRole::DisplayObserver;
	}

	[[nodiscard]] constexpr bool IsPpt(WindowRole role) noexcept
	{
		return role >= WindowRole::PptBottomLeft
			&& role <= WindowRole::PptMiddleRight;
	}

	[[nodiscard]] constexpr bool IsUiPopup(WindowRole role) noexcept
	{
		return IsPpt(role) || role == WindowRole::Bar;
	}

	[[nodiscard]] constexpr int OverlayChainPosition(WindowRole role) noexcept
	{
		switch (role)
		{
		case WindowRole::MagnifierHost: return 0;
		case WindowRole::DrawpadPresentation: return 1;
		case WindowRole::Drawpad: return 2;
		default: return -1;
		}
	}

	[[nodiscard]] const wchar_t* DrawpadSurfaceVisibilityName(
		Inkeys::Window::DrawpadSurfaceVisibility visibility) noexcept
	{
		switch (visibility)
		{
		case Inkeys::Window::DrawpadSurfaceVisibility::Primary: return L"primary";
		case Inkeys::Window::DrawpadSurfaceVisibility::Presentation: return L"presentation";
		case Inkeys::Window::DrawpadSurfaceVisibility::Hidden: return L"hidden";
		default: return L"unknown";
		}
	}

	// level 只用于日志模式（模块 Window）；标准流模式仍写 stderr。
	void WriteWindowDiagnostic(const wchar_t* diagnostic, bool mirror, Inkeys::Log::Level level) noexcept
	{
		const DWORD savedError = GetLastError();
		char utf8[2048]{};
		const int count = WideCharToMultiByte(CP_UTF8, 0, diagnostic, -1,
			utf8, static_cast<int>(sizeof(utf8)), nullptr, nullptr);
		// 窗口 owner 只做有界格式化和尝试入队；标准流/debugger 背压不可阻塞安全隐藏。
		if (count > 1) (void)Inkeys::Drawing::Draw3::DiagnosticOutput::Write(
			Inkeys::Drawing::Draw3::DiagnosticOutput::Target{ Inkeys::Drawing::Draw3::DiagnosticOutput::Stream::Error,
				level, Inkeys::Log::Module::Window }, utf8, static_cast<std::size_t>(count - 1), mirror);
		SetLastError(savedError);
	}

	void LogDrawpadSurfaceState(const wchar_t* eventName,
		Inkeys::Window::DrawpadSurfaceVisibility requested,
		DWORD error, HWND primary, HWND presentation) noexcept
	{
		const auto logWindow = [eventName, requested, error](
			const wchar_t* role, HWND hwnd) noexcept
		{
			const bool valid = hwnd && IsWindow(hwnd);
			RECT bounds{};
			const bool boundsValid = valid && GetWindowRect(hwnd, &bounds);
			const LONG_PTR exStyle = valid ? GetWindowLongPtrW(hwnd, GWL_EXSTYLE) : 0;
			wchar_t diagnostic[640]{};
			swprintf_s(diagnostic,
				L"[DrawpadSurface] event=%s requested=%s role=%s hwnd=0x%llX "
				L"owner=0x%llX previous=0x%llX valid=%u visible=%u topmost=%u "
				L"layered=%u transparent=%u error=%lu boundsOk=%u bounds=(%ld,%ld,%ld,%ld)\n",
				eventName, DrawpadSurfaceVisibilityName(requested), role,
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(hwnd)),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(
					valid ? GetWindow(hwnd, GW_OWNER) : nullptr)),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(
					valid ? GetWindow(hwnd, GW_HWNDPREV) : nullptr)),
				valid ? 1u : 0u, valid && IsWindowVisible(hwnd) ? 1u : 0u,
				(exStyle & WS_EX_TOPMOST) ? 1u : 0u,
				(exStyle & WS_EX_LAYERED) ? 1u : 0u,
				(exStyle & WS_EX_TRANSPARENT) ? 1u : 0u, error,
				boundsValid ? 1u : 0u,
				bounds.left, bounds.top, bounds.right, bounds.bottom);
			WriteWindowDiagnostic(diagnostic, false, Inkeys::Log::Level::Debug);
		};
		logWindow(L"Drawpad", primary);
		logWindow(L"DrawpadPresentation", presentation);
	}

	[[nodiscard]] const wchar_t* DefaultClassName(WindowRole role) noexcept
	{
		switch (role)
		{
		case WindowRole::MagnifierHost: return L"Inkeys.Window.MagnifierHost";
		case WindowRole::MagnifierChild: return L"Inkeys.Window.MagnifierChild";
		case WindowRole::DrawpadPresentation: return L"Inkeys.Window.DrawpadPresentation";
		case WindowRole::Drawpad: return L"Inkeys.Window.Drawpad";
		case WindowRole::PptBottomLeft: return L"Inkeys.Window.PptBottomLeft";
		case WindowRole::PptBottomRight: return L"Inkeys.Window.PptBottomRight";
		case WindowRole::PptMiddleLeft: return L"Inkeys.Window.PptMiddleLeft";
		case WindowRole::PptMiddleRight: return L"Inkeys.Window.PptMiddleRight";
		case WindowRole::Bar: return L"Inkeys.Window.Bar";
		case WindowRole::Setting: return L"Inkeys.Window.Setting";
		case WindowRole::DisplayObserver: return L"Inkeys.Window.DisplayObserver";
		case WindowRole::Whiteboard: return L"Inkeys.Window.Whiteboard";
		default: return L"Inkeys.Window.Unknown";
		}
	}

	[[nodiscard]] LRESULT CALLBACK DefaultWindowProc(
		HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (message == WM_CLOSE)
		{
			DestroyWindow(hwnd);
			return 0;
		}
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}
}

namespace Inkeys::Window
{
	namespace
	{
		Service processService{4096};
	}

	class Service::Impl
	{
		struct NativeEventPayload
		{
			WindowRole role = WindowRole::Bar;
			HWND hwnd = nullptr;
			std::uint64_t generation = 0;
			std::chrono::steady_clock::time_point deadline{};
			RootRaiseTrigger trigger = RootRaiseTrigger::Diagnostic;
		};
		using NativeEventMailbox = Detail::NativeEventMailbox<NativeEventPayload>;
	public:
		explicit Impl(std::size_t capacity) : messageCapacity_(capacity) {}

		~Impl()
		{
			Stop();
		}

		[[nodiscard]] bool Start(std::vector<WindowSpec> specs,
			Shutdown::FailedCleanupSignal failedCleanup)
		{
			std::scoped_lock lifecycleLock(lifecycleMutex_);
			if (shutdownRequested_.load(std::memory_order_acquire))
				return false;
			if (running_.load(std::memory_order_acquire))
				return false;

			try
			{
				ResetState();
				for (auto& spec : specs)
				{
					if (!IsValidRole(spec.role) || specs_[RoleIndex(spec.role)].has_value())
						return false;
					if (spec.width <= 0 || spec.height <= 0)
						return false;
					configured_[RoleIndex(spec.role)].store(true, std::memory_order_relaxed);
					specs_[RoleIndex(spec.role)] = std::move(spec);
				}

				{
					// 与跨线程唤醒共用句柄生命期锁（见 WakeOwner）。
					std::unique_lock eventLock(wakeEventMutex_);
					overlayEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
					settingEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
				}
				std::promise<bool> overlayPromise;
				std::promise<bool> settingPromise;
				auto overlayReady = overlayPromise.get_future();
				auto settingReady = settingPromise.get_future();
				running_.store(true, std::memory_order_release);

				shellFullscreen_ = Detail::StartShellFullscreen();
			overlayThread_ = std::jthread(
					[this, failedCleanup, promise = std::move(overlayPromise)](std::stop_token token) mutable
					{
						RunGroup(false, token, std::move(promise), failedCleanup);
					});
				settingThread_ = std::jthread(
					[this, failedCleanup, promise = std::move(settingPromise)](std::stop_token token) mutable
					{
						RunGroup(true, token, std::move(promise), failedCleanup);
					});

				const bool started = overlayReady.get() && settingReady.get();
				if (!started)
				{
					failedCleanup.BeginKnownFailure();
					StopUnlocked();
					return false;
				}
				return true;
			}
			catch (...)
			{
				// thread/promise 的部分启动失败仍先建立截止，再等待已创建 owner。
				failedCleanup.BeginKnownFailure();
				StopUnlocked();
				return false;
			}
		}

		void Stop() noexcept
		{
			std::scoped_lock lifecycleLock(lifecycleMutex_);
			StopUnlocked();
		}

		[[nodiscard]] bool Running() const noexcept
		{
			return running_.load(std::memory_order_acquire);
		}

		void SuspendTopmostRefresh() noexcept
		{
			topmostRefreshSuspended_.store(true, std::memory_order_release);
		}

		void BeginShutdown() noexcept
		{
			// 正式退出意图一经接受就不可撤销；此处不得等待可能已卡住的 HWND owner。
			shutdownRequested_.store(true, std::memory_order_release);
			promoteEvents_.Invalidate(); refreshEvents_.Invalidate();
			workspaceNativeRevision_->fetch_add(1, std::memory_order_acq_rel);
			candidateMailbox_.InvalidateRoles((std::uint64_t{1} << RoleCount) - 1);
		}

		[[nodiscard]] HWND Handle(WindowRole role) const noexcept
		{
			return Record(role) ? Record(role)->hwnd.load(std::memory_order_acquire) : nullptr;
		}

		[[nodiscard]] bool Ready(WindowRole role) const noexcept
		{
			const auto* record = Record(role);
			return record && record->ready.load(std::memory_order_acquire);
		}

		[[nodiscard]] bool AllReady() const noexcept
		{
			return OverlayReady();
		}

		[[nodiscard]] bool OverlayReady() const noexcept
		{
			constexpr WindowRole overlayRoles[] = {
				WindowRole::MagnifierHost,
				WindowRole::MagnifierChild,
				WindowRole::DrawpadPresentation,
				WindowRole::Drawpad,
				WindowRole::PptBottomLeft,
				WindowRole::PptBottomRight,
				WindowRole::PptMiddleLeft,
				WindowRole::PptMiddleRight,
				WindowRole::Bar,
				WindowRole::DisplayObserver,
			};
			for (const auto role : overlayRoles)
			{
				const auto index = RoleIndex(role);
				if (configured_[index].load(std::memory_order_acquire) &&
					!records_[index].ready.load(std::memory_order_acquire))
					return false;
			}
			return running_.load(std::memory_order_acquire);
		}

		[[nodiscard]] bool SettingReady() const noexcept
		{
			return Ready(WindowRole::Setting);
		}

		[[nodiscard]] DWORD OwnerThreadId(WindowRole role) const noexcept
		{
			const auto* record = Record(role);
			return record ? record->threadId.load(std::memory_order_acquire) : 0;
		}

		[[nodiscard]] std::uint64_t WindowGeneration(WindowRole role) const noexcept
		{
			const auto* record = Record(role);
			return record ? record->generation.load(std::memory_order_acquire) : 0;
		}

		[[nodiscard]] HWND OverlayRoot() const noexcept
		{
			return Handle(OverlayRootRole());
		}

		[[nodiscard]] WindowRole OverlayRootRole() const noexcept
		{
			constexpr WindowRole order[] = {
				WindowRole::MagnifierHost,
				WindowRole::DrawpadPresentation,
				WindowRole::Drawpad,
				WindowRole::Bar,
			};
			for (const auto role : order)
				if (Handle(role)) return role;
			return WindowRole::Count;
		}

		[[nodiscard]] CommandReceipt RequestEnvironmentWindowSnapshot(std::shared_ptr<EnvironmentWindowSnapshot> snapshot)
		{
			if (!snapshot) return {};
			Command command;
			command.role = WindowRole::Whiteboard;
			command.type = CommandType::CaptureEnvironmentSnapshot;
			command.environmentSnapshot = std::move(snapshot);
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] CommandReceipt RequestDesktopGroupVisibility(std::shared_ptr<EnvironmentWindowSnapshot> snapshot,
			bool hide, std::function<bool()> stillDesired)
		{
			if (!snapshot) return {};
			Command command;
			command.type = CommandType::DesktopGroupVisibility;
			command.role = WindowRole::Drawpad;
			command.environmentSnapshot = std::move(snapshot);
			command.enabled = hide;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] CommandReceipt RequestDestroyWhiteboardWindow(WhiteboardWindowIdentity identity, WhiteboardWindowLogContext log)
		{
			if (!identity.hwnd || !identity.generation) return {};
			Command command;
			command.type = CommandType::DestroyWhiteboard;
			command.whiteboardLog = log;
			command.role = WindowRole::Whiteboard;
			command.identityWindow = identity.hwnd;
			command.identityGeneration = identity.generation;
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] std::optional<WindowDiagnosticSnapshot> CaptureDiagnosticSnapshot()
		{
			if (shutdownRequested_.load(std::memory_order_acquire)) return std::nullopt;
			try
			{
				Command command;
				command.type = CommandType::CaptureDiagnosticSnapshot;
				const auto result = std::make_shared<WindowDiagnosticSnapshot>();
				command.diagnosticSnapshot = result;
				if (Submit(std::move(command))) return std::move(*result);
			}
			catch (...) {}
			return std::nullopt;
		}

		[[nodiscard]] std::wstring Title(WindowRole role) const
		{
			const auto hwnd = Handle(role);
			if (!hwnd)
				return {};
			const int length = GetWindowTextLengthW(hwnd);
			if (length <= 0)
				return {};
			std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
			const int copied = GetWindowTextW(hwnd, title.data(), length + 1);
			title.resize(copied > 0 ? static_cast<std::size_t>(copied) : 0);
			return title;
		}

		[[nodiscard]] bool Show(WindowRole role, std::function<bool()> stillDesired = {})
		{
			// 已加入画布链的设置在显示前同步抬升根；选择态保留普通窗口语义。
			if (IsSetting(role) && !PrepareSettingZOrder(true)) return false;
			Command command; command.type = CommandType::Show; command.role = role;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command));
		}

		[[nodiscard]] std::optional<WhiteboardWindowIdentity> EnsureWhiteboardWindow(WhiteboardWindowOptions options)
		{
			Command command;
			command.role = WindowRole::Whiteboard;
			command.type = CommandType::Create;
			command.enabled = options.noRedirectionBitmap;
			const auto identity = std::make_shared<WhiteboardWindowIdentity>();
			command.whiteboardIdentity = identity;
			if (!Submit(std::move(command))) return std::nullopt;
			return *identity;
		}

		[[nodiscard]] CommandReceipt RequestWhiteboardTransition(WhiteboardWindowIdentity identity,
			std::uint64_t transaction, WhiteboardTransitionAction action, std::function<bool()> guard)
		{
			if (!identity.hwnd || !identity.generation || !transaction) return {};
			Command command;
			command.type = CommandType::WhiteboardTransition;
			command.role = WindowRole::Whiteboard;
			command.identityWindow = identity.hwnd;
			command.identityGeneration = identity.generation;
			command.workspacePolicy.revision = transaction;
			command.whiteboardAction = action;
			command.stillDesired = std::move(guard);
			if (!Submit(std::move(command), false)) return {};
			return LastCommandReceipt();
		}

		[[nodiscard]] CommandReceipt RequestEnsureWhiteboardWindow(WhiteboardWindowOptions options,
			std::shared_ptr<WhiteboardWindowIdentity> identity, WhiteboardWindowLogContext log)
		{
			if (!identity) return {};
			Command command;
			command.role = WindowRole::Whiteboard;
			command.type = CommandType::Create;
			command.enabled = options.noRedirectionBitmap;
			command.whiteboardIdentity = std::move(identity);
			command.whiteboardLog = log;
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] CommandReceipt RequestCreateWhiteboardCandidate(std::uint64_t transaction, std::shared_ptr<WhiteboardWindowIdentity> identity)
		{
			if (!identity || !transaction) return {};
			Command command;
			command.type = CommandType::WhiteboardCandidate;
			command.role = WindowRole::Whiteboard;
			command.workspacePolicy.revision = transaction;
			command.whiteboardIdentity = std::move(identity);
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] CommandReceipt RequestWhiteboardCandidateAction(WhiteboardWindowIdentity identity, std::uint64_t transaction, WhiteboardCandidateAction action)
		{
			if (!identity.hwnd || !identity.generation || !transaction) return {};
			Command command;
			command.type = CommandType::WhiteboardCandidate;
			command.role = WindowRole::Whiteboard;
			command.workspacePolicy.revision = transaction;
			command.identityWindow = identity.hwnd;
			command.identityGeneration = identity.generation;
			command.candidateAction = action;
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] WhiteboardDestroyResult DestroyWhiteboardWindow()
		{
			Command command;
			command.role = WindowRole::Whiteboard;
			command.type = CommandType::Destroy;
			command.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
			const auto completion = std::make_shared<Detail::CommandCompletion>(command.deadline);
			command.completion = completion;
			if (Submit(std::move(command))) return WhiteboardDestroyResult::Destroyed;
			return completion->NativeError() == ERROR_BUSY
				? WhiteboardDestroyResult::SettingStillOwned : WhiteboardDestroyResult::Failed;
		}

		[[nodiscard]] bool Create(WindowSpec spec)
		{
			if (!IsValidRole(spec.role) || spec.role == WindowRole::Whiteboard || spec.width <= 0 || spec.height <= 0)
				return false;
			Command command;
			command.type = CommandType::Create;
			command.role = spec.role;
			command.spec = std::move(spec);
			return Submit(std::move(command));
		}

		[[nodiscard]] bool Destroy(WindowRole role)
		{
			return Submit(role, CommandType::Destroy);
		}

		[[nodiscard]] bool Hide(WindowRole role, std::function<bool()> stillDesired = {})
		{
			Command command; command.type = CommandType::Hide; command.role = role;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command));
		}

		[[nodiscard]] bool HideAllUserWindows()
		{
			// 两组窗口分别在自己的 owner thread 隐藏，避免跨线程直接操作 HWND。
			const bool overlayHidden = Submit(WindowRole::Bar, CommandType::HideAll);
			const bool settingHidden = Submit(WindowRole::Setting, CommandType::HideAll);
			return overlayHidden && settingHidden;
		}

		[[nodiscard]] bool RequestHideAllUserWindows()
		{
			const bool overlayQueued = SubmitNoWait(WindowRole::Bar, CommandType::HideAll);
			const bool settingQueued = SubmitNoWait(WindowRole::Setting, CommandType::HideAll);
			return overlayQueued && settingQueued;
		}

		[[nodiscard]] bool SetBounds(WindowRole role, const RECT& bounds, std::function<bool()> stillDesired = {}, bool wait = true)
		{
			Command command;
			command.type = CommandType::SetBounds;
			command.role = role;
			command.bounds = bounds;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command), wait);
		}

		[[nodiscard]] CommandReceipt RequestSecondaryCanvasPairs(std::vector<SecondaryCanvasRequest> desired)
		{
			try
			{
				Command command;
				command.type = CommandType::ReconcileSecondaryCanvases;
				command.role = WindowRole::Drawpad;
				command.secondaryCanvases = std::make_shared<const std::vector<SecondaryCanvasRequest>>(std::move(desired));
				return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
			}
			catch (...) { return {}; }
		}
		[[nodiscard]] std::vector<SecondaryCanvasPair> SecondaryCanvasPairs() const
		{
			std::scoped_lock lock(secondarySnapshotMutex_);
			return secondarySnapshot_;
		}
		void SetSecondaryCanvasesSuppressed(bool suppressed) noexcept
		{
			if (secondarySuppressed_.exchange(suppressed, std::memory_order_acq_rel) != suppressed) RequestSecondarySync();
		}
		void SetSecondaryCanvasPresented(HWND drawpad, std::uint64_t generation, bool presented) noexcept
		{
			if (!drawpad) return;
			try
			{
				// 可在 Draw3 绘制线程调用：只接受当前快照中的副屏 Drawpad，未知或已退休的 HWND 忽略；
				// 快照发布时同步剔除已不在旁表中的记录，迟到的回报不会留给复用同值 HWND 的新窗口。
				std::scoped_lock lock(secondarySnapshotMutex_, secondaryPresentedMutex_);
				// 按（句柄, 窗口代次）匹配：句柄值复用后旧会话的迟到通知不影响新窗口。
				const std::pair<HWND, std::uint64_t> entry{ drawpad, generation };
				const auto found = std::find(secondaryPresented_.begin(), secondaryPresented_.end(), entry);
				if ((found != secondaryPresented_.end()) == presented) return;
				if (!presented) secondaryPresented_.erase(found);
				else if (std::any_of(secondarySnapshot_.begin(), secondarySnapshot_.end(),
					[&](const SecondaryCanvasPair& pair) { return pair.drawpad == drawpad && pair.generation == generation; }))
					secondaryPresented_.push_back(entry);
				else return;
			}
			catch (...) { return; }
			RequestSecondarySync();
		}
		[[nodiscard]] bool SetSecondaryExtendedStyleFlags(HWND drawpad, DWORD setMask, DWORD clearMask)
		{
			if (!drawpad || (setMask & clearMask) != 0) return false;
			Command command;
			command.type = CommandType::SecondaryCanvasStyle;
			command.role = WindowRole::Drawpad;
			// 只作载荷：不设 identityRole，身份由 owner 线程在副屏旁表中核对。
			command.identityWindow = drawpad;
			command.setMask = setMask;
			command.clearMask = clearMask;
			return Submit(std::move(command));
		}
		[[nodiscard]] bool SetSecondaryMagnifierVisible(HWND host, std::uint64_t generation, bool visible)
		{
			if (!host || !generation) return false;
			Command command;
			command.type = CommandType::SecondaryMagnifierVisibility;
			command.role = WindowRole::Drawpad;
			// 只作载荷：身份（宿主, 代次）由 owner 线程在副屏旁表中核对。
			command.identityWindow = host;
			command.identityGeneration = generation;
			command.enabled = visible;
			return Submit(std::move(command));
		}
		[[nodiscard]] bool RunSecondaryMagnifierStep(HWND host, std::uint64_t generation, std::function<bool(HWND, HWND)> operation)
		{
			if (!host || !generation || !operation) return false;
			Command command;
			command.type = CommandType::SecondaryMagnifierStep;
			command.role = WindowRole::Drawpad;
			command.identityWindow = host;
			command.identityGeneration = generation;
			command.magnifierStep = std::move(operation);
			return Submit(std::move(command));
		}
		void RequestSecondarySync() noexcept
		{
			secondarySyncRequested_.store(true, std::memory_order_release);
			WakeOwner(false);
		}
		[[nodiscard]] CommandReceipt RequestSecondaryWhiteboards(std::vector<SecondaryCanvasRequest> desired)
		{
			try
			{
				Command command;
				command.type = CommandType::ReconcileSecondaryWhiteboards;
				command.role = WindowRole::Whiteboard;
				command.secondaryCanvases = std::make_shared<const std::vector<SecondaryCanvasRequest>>(std::move(desired));
				return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
			}
			catch (...) { return {}; }
		}
		[[nodiscard]] std::vector<SecondaryWhiteboardWindow> SecondaryWhiteboards() const
		{
			std::scoped_lock lock(whiteboardSnapshotMutex_);
			return whiteboardSnapshot_;
		}
		void SetSecondaryWhiteboardPresented(HWND hwnd, std::uint64_t generation, bool presented) noexcept
		{
			if (!hwnd) return;
			// 接受首帧前核对原生身份：句柄属于窗口 owner 线程且其原生代次属性就是通知的代次。主白板意外销毁后，
			// 副屏句柄可能在清理前被复用而快照仍是旧值；不符时拒绝，并请 owner 同步清理失效记录与快照。
			const bool native = !presented || (GetWindowThreadProcessId(hwnd, nullptr) == overlayThreadId_.load(std::memory_order_acquire)
				&& reinterpret_cast<UINT_PTR>(GetPropW(hwnd, Detail::WindowGenerationProperty)) == static_cast<UINT_PTR>(generation));
			try
			{
				// 可在 Draw3 绘制线程调用：只接受当前快照中的（句柄, 代次），快照发布时剔除已退休的记录。
				std::scoped_lock lock(whiteboardSnapshotMutex_, whiteboardPresentedMutex_);
				const std::pair<HWND, std::uint64_t> entry{ hwnd, generation };
				const auto found = std::find(whiteboardPresented_.begin(), whiteboardPresented_.end(), entry);
				if (!native)
				{
					// 原生身份不符：不接受，撤掉可能残留的同值记录，下面请 owner 同步清理。
					if (found != whiteboardPresented_.end()) whiteboardPresented_.erase(found);
				}
				else
				{
					if ((found != whiteboardPresented_.end()) == presented) return;
					if (!presented) whiteboardPresented_.erase(found);
					else if (std::any_of(whiteboardSnapshot_.begin(), whiteboardSnapshot_.end(),
						[&](const SecondaryWhiteboardWindow& window) { return window.hwnd == hwnd && window.generation == generation; }))
						whiteboardPresented_.push_back(entry);
					else return;
				}
			}
			catch (...) { return; }
			whiteboardSyncRequested_.store(true, std::memory_order_release);
			WakeOwner(false);
		}
		// 任意线程唤醒 owner：与 Start/Stop 的建立、关闭事件句柄共用一把锁，
		// 显示回调、Draw3 回调等在服务停止过程中投递时不会对已关闭（可能被复用）的句柄发信号。
		void WakeOwner(bool setting) const noexcept
		{
			std::shared_lock eventLock(wakeEventMutex_);
			if (const HANDLE handle = setting ? settingEvent_ : overlayEvent_) SetEvent(handle);
		}

		[[nodiscard]] SurfacePresentationLease TryAcquirePresentationLease(WindowRole first, WindowRole second) noexcept
		{
			if (!running_.load(std::memory_order_acquire) || shutdownRequested_.load(std::memory_order_acquire) || !IsValidRole(first)
				|| !IsUiPopup(first)
				|| (second != WindowRole::Count && (!IsValidRole(second) || !IsUiPopup(second)))) return {};
			const auto mask = (std::uint64_t{1} << RoleIndex(first))
				| (second == WindowRole::Count ? 0 : std::uint64_t{1} << RoleIndex(second));
			return AcquirePresentationLeaseMask(mask);
		}

		[[nodiscard]] std::uint64_t PublishCandidate(const WindowCandidate& candidate)
		{
			if (!running_.load(std::memory_order_acquire) || candidate.count == 0 || candidate.count > candidate.targets.size()) return 0;
			std::uint64_t mask = 0;
			for (std::size_t i = 0; i < candidate.count; ++i)
			{
				const auto& target = candidate.targets[i];
				if (shutdownRequested_.load(std::memory_order_acquire)
					&& (target.applyBounds || target.promote || target.visibility != WindowCandidateVisibility::Hide)) return 0;
				if (!IsUiPopup(target.role) || !target.hwnd || !target.generation
					|| (mask & (std::uint64_t{1} << RoleIndex(target.role)))) return 0;
				mask |= std::uint64_t{1} << RoleIndex(target.role);
			}
			CandidatePayload payload{ candidate, std::chrono::steady_clock::now(), candidateDiagnosticsEnabled_.load(std::memory_order_relaxed) };
			const auto publication = candidateMailbox_.Publish(RoleIndex(candidate.targets[0].role), mask, payload);
			if (!publication.revision) return 0;
			if (payload.measured)
			{
				candidatesPublished_.fetch_add(1, std::memory_order_relaxed);
				if (publication.coalesced) candidatesCoalesced_.fetch_add(1, std::memory_order_relaxed);
				auto maximum = candidateMaxQueueDepth_.load(std::memory_order_relaxed);
				while (maximum < publication.depth && !candidateMaxQueueDepth_.compare_exchange_weak(maximum, publication.depth, std::memory_order_relaxed)) {}
			}
			WakeOwner(false);
			return publication.revision;
		}

		[[nodiscard]] std::optional<WindowCandidateReceipt> TryReadCandidateReceipt(WindowRole role, std::uint64_t revision) const
		{
			return candidateMailbox_.TryRead(RoleIndex(role), revision);
		}
		void RequestCancelCandidatePreservingReceipt(WindowRole role, std::uint64_t revision) noexcept
		{
			candidateMailbox_.RequestCancel(RoleIndex(role), revision);
			WakeOwner(false);
		}
		[[nodiscard]] std::optional<WindowCandidateReceipt> TryReadCandidateRetirement(WindowRole role, std::uint64_t revision) const
		{
			auto receipt = candidateMailbox_.TryReadRetirement(RoleIndex(role), revision);
			if (!receipt || receipt->phase == CommandPhase::Queued || receipt->phase == CommandPhase::Executing) return {};
			// 退休读回只用来协调真实几何；旧语义不能凭此开放输入或确认新 UI-ready。
			if (!candidateMailbox_.Current(RoleIndex(role), revision) && receipt->phase == CommandPhase::Committed)
			{ receipt->phase = CommandPhase::Cancelled; receipt->completedMask = 0; }
			return receipt;
		}
		[[nodiscard]] bool CandidateCurrent(WindowRole role, std::uint64_t revision) const noexcept
		{
			return candidateMailbox_.Current(RoleIndex(role), revision);
		}
		void CancelCandidate(WindowRole role, std::uint64_t revision) noexcept
		{
			candidateMailbox_.Cancel(RoleIndex(role), revision);
			WakeOwner(false);
		}
		[[nodiscard]] std::optional<WindowSurfaceState> SurfaceSnapshot(WindowRole role) const
		{
			if (!IsValidRole(role)) return {};
			std::unique_lock lock(surfaceSnapshotsMutex_, std::try_to_lock);
			if (!lock.owns_lock()) return {};
			return surfaceSnapshots_[RoleIndex(role)];
		}
		void SetCandidateDiagnosticsEnabled(bool enabled) noexcept { candidateDiagnosticsEnabled_.store(enabled, std::memory_order_relaxed); }
		[[nodiscard]] WindowCandidateDiagnostics CandidateDiagnostics() const noexcept
		{
			return { candidatesPublished_.load(std::memory_order_relaxed), candidatesCoalesced_.load(std::memory_order_relaxed),
				candidatesStale_.load(std::memory_order_relaxed), candidatesExecuted_.load(std::memory_order_relaxed),
				candidateBoundsChanges_.load(std::memory_order_relaxed), candidateVisibilityChanges_.load(std::memory_order_relaxed),
				candidatePromotes_.load(std::memory_order_relaxed), candidateMailbox_.Depth(), candidateMaxQueueDepth_.load(std::memory_order_relaxed) };
		}

		[[nodiscard]] std::optional<WorkspaceWindowPrepared> PrepareWorkspaceWindowPolicy(
			WorkspaceWindowPolicy policy, std::function<bool()> stillDesired)
		{
			Command command; command.type = CommandType::PrepareWorkspacePolicy; command.role = WindowRole::Drawpad;
			command.workspacePolicy = policy; command.stillDesired = std::move(stillDesired);
			command.workspaceResult = std::make_shared<std::optional<WorkspaceWindowPrepared>>();
			const auto result = command.workspaceResult;
			return Submit(std::move(command)) ? *result : std::nullopt;
		}
		[[nodiscard]] bool CompleteWorkspaceWindowPolicy(WorkspaceWindowPolicy policy,
			const WorkspaceWindowPrepared& prepared, std::function<bool()> stillDesired)
		{
			Command command; command.type = CommandType::CompleteWorkspacePolicy; command.role = WindowRole::Drawpad;
			command.workspacePolicy = policy; command.workspacePrepared = prepared;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command));
		}

		[[nodiscard]] WorkspaceWindowReceipt RequestPrepareWorkspaceWindowPolicy(WorkspaceWindowPolicy policy, std::function<bool()> stillDesired)
		{
			try
			{
				Command command; command.type = CommandType::PrepareWorkspacePolicy; command.role = WindowRole::Drawpad;
				command.workspacePolicy = policy; command.stillDesired = std::move(stillDesired);
				command.workspaceResult = std::make_shared<std::optional<WorkspaceWindowPrepared>>();
				command.workspaceRequest = std::make_shared<WorkspaceRequestState>();
				return SubmitWorkspaceRequest(std::move(command));
			}
			catch (...) { return {}; }
		}
		[[nodiscard]] WorkspaceWindowReceipt RequestCompleteWorkspaceWindowPolicy(WorkspaceWindowPolicy policy,
			const WorkspaceWindowPrepared& prepared, std::function<bool()> stillDesired)
		{
			try
			{
				Command command; command.type = CommandType::CompleteWorkspacePolicy; command.role = WindowRole::Drawpad;
				command.workspacePolicy = policy; command.workspacePrepared = prepared; command.stillDesired = std::move(stillDesired);
				command.workspaceRequest = std::make_shared<WorkspaceRequestState>();
				return SubmitWorkspaceRequest(std::move(command));
			}
			catch (...) { return {}; }
		}
		void SetWorkspaceProgressObserver(std::function<void()> callback)
		{
			std::unique_lock lock(workspaceObserverMutex_);
			workspaceProgressObserver_ = {};
			if (!workspaceObserverExecuting_) workspaceObserverCondition_.wait(lock, [this] { return workspaceObserverActiveCalls_ == 0; });
			workspaceProgressObserver_ = std::move(callback);
		}

		[[nodiscard]] bool SetDrawpadSurfaceVisibility(
			DrawpadSurfaceVisibility visibility,
			std::function<bool()> stillDesired, std::optional<DrawpadSurfaceHandoff> handoff)
		{
			Command command;
			command.type = CommandType::SetDrawpadSurfaceVisibility;
			command.role = WindowRole::Drawpad;
			command.drawpadHandoff = handoff;
			command.drawpadVisibility = visibility;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command));
		}

		[[nodiscard]] bool SetClickThrough(WindowRole role, bool enabled,
			std::function<bool()> stillDesired)
		{
			Command command;
			command.type = CommandType::SetClickThrough;
			command.role = role;
			command.enabled = enabled;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command));
		}

		[[nodiscard]] bool SetSettingOwnedByDrawpad(bool enabled)
		{
			Command command;
			command.type = CommandType::SetSettingOwnedByDrawpad;
			command.role = WindowRole::Setting;
			command.enabled = enabled;
			const HWND setting = Handle(WindowRole::Setting);
			const HWND previousOwner = setting ? GetWindow(setting, GW_OWNER) : nullptr;
			if (!Submit(std::move(command))) return false;
			if (!enabled) return true;
			if (!PrepareSettingZOrder(previousOwner != Handle(WindowRole::Drawpad)))
			{
				// 层级准备失败时在 Setting 线程恢复原 owner，避免留下半完成的归属。
				if (previousOwner != Handle(WindowRole::Drawpad))
				{
					Command rollback;
					rollback.type = CommandType::SetSettingOwnedByDrawpad;
					rollback.role = WindowRole::Setting;
					rollback.enabled = previousOwner != nullptr;
					rollback.settingOwner = previousOwner;
					(void)Submit(std::move(rollback));
				}
				return false;
			}
			return setting && setting == Handle(WindowRole::Setting)
				&& IsWindow(setting) && GetWindow(setting, GW_OWNER) == Handle(WindowRole::Drawpad)
				&& Handle(WindowRole::Drawpad) != nullptr;
		}

		[[nodiscard]] CommandReceipt RequestSettingOwner(SettingOwnerIntent owner)
		{
			Command command;
			command.type = CommandType::SetSettingOwnedByDrawpad;
			command.role = WindowRole::Setting;
			command.enabled = owner.target != SettingOwnerTarget::None;
			if (command.enabled)
			{
				const auto role = owner.target == SettingOwnerTarget::Whiteboard ? WindowRole::Whiteboard : WindowRole::Drawpad;
				command.identityRole = role;
				command.identityWindow = Handle(role);
				command.identityGeneration = owner.generation;
				if (role == WindowRole::Whiteboard && owner.generation > WindowGeneration(role) &&
					candidateRecord_.generation.load() == owner.generation)
					command.identityWindow = candidateRecord_.hwnd.load();
				if (!command.identityWindow || !owner.generation) return {};
				command.settingOwner = command.identityWindow;
			}
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] bool PrepareSettingZOrder(bool forceRefresh)
		{
			const HWND setting = Handle(WindowRole::Setting);
			if (!setting || !IsWindow(setting)) return false;
			const HWND owner = GetWindow(setting, GW_OWNER);
			if (!owner) return true;
			if (owner == Handle(WindowRole::Whiteboard) || owner == candidateRecord_.hwnd.load()) return IsWindow(owner) != FALSE;
			if (owner != Handle(WindowRole::Drawpad) || !IsWindow(owner)) return false;
			if (forceRefresh)
			{
				// 根操作可能同步向 owned 窗口发消息；设置线程不能等待 overlay 线程。
				if (GetCurrentThreadId() == settingThreadId_.load(std::memory_order_acquire))
					return false;
				(void)RequestTopmostRefresh(RootRaiseTrigger::Setting);
			}
			return true;
		}

		[[nodiscard]] bool SetExtendedStyleFlags(WindowRole role, DWORD setMask, DWORD clearMask)
		{
			if ((setMask & clearMask) != 0) return false;
			Command command;
			command.type = CommandType::SetExtendedStyleFlags;
			command.role = role;
			command.setMask = setMask;
			command.clearMask = clearMask;
			return Submit(std::move(command));
		}

		[[nodiscard]] bool WhiteboardWindowMode() const noexcept
		{
			return desktopGroupHidden_.load(std::memory_order_acquire);
		}

		[[nodiscard]] bool WhiteboardWindowMinimized() const noexcept
		{
			const HWND board = Handle(WindowRole::Whiteboard);
			return board && IsIconic(board);
		}

		[[nodiscard]] bool CancelPointerCapture()
		{
			return Submit(WindowRole::Drawpad, CommandType::CancelPointerCapture);
		}

		[[nodiscard]] bool RequestTopmostRefresh(RootRaiseTrigger trigger, DWORD timeoutMilliseconds = 1500)
		{
			Command command;
			command.role = WindowRole::MagnifierHost;
			command.type = CommandType::RefreshTopmost;
			command.trigger = trigger;
			if (timeoutMilliseconds != INFINITE)
				command.deadline = std::chrono::steady_clock::now()
					+ std::chrono::milliseconds(timeoutMilliseconds);
			const bool refreshed = Submit(std::move(command));
			if (refreshed) NotifyTopmostRefresh();
			return refreshed;
		}

		void NotifyTopmostRefresh()
		{
			std::function<void()> callback;
			{
				std::scoped_lock lock(topmostObserverMutex_);
				if (topmostRefreshSuspended_.load(std::memory_order_acquire)) return;
				callback = topmostRefreshObserver_;
				if (callback) ++topmostObserverActiveCalls_;
			}
			if (callback)
			{
				topmostObserverExecuting_ = true;
				// 同步、异步刷新共用此入口；崩溃提示期间预览也不能重新置顶。
				try { if (!topmostRefreshSuspended_.load(std::memory_order_acquire)) callback(); }
				catch (...) {}
				topmostObserverExecuting_ = false;
				{
					std::scoped_lock lock(topmostObserverMutex_);
					--topmostObserverActiveCalls_;
				}
				topmostObserverCondition_.notify_all();
			}
		}

		void SetTopmostRefreshObserver(std::function<void()> callback)
		{
			std::unique_lock lock(topmostObserverMutex_);
			topmostRefreshObserver_ = {};
			if (!topmostObserverExecuting_)
				(void)topmostObserverCondition_.wait_for(lock,
					std::chrono::milliseconds(1500), [this]
					{ return topmostObserverActiveCalls_ == 0; });
			topmostRefreshObserver_ = std::move(callback);
		}

			[[nodiscard]] bool SetOverlayTopmost(bool topmost, std::function<bool()> stillDesired)
			{
				if (!running_.load(std::memory_order_acquire))
				{
					if (stillDesired && !stillDesired()) return false;
					overlayTopmost_.store(topmost, std::memory_order_release);
					return true;
				}
				Command command;
				command.role = WindowRole::MagnifierHost;
				command.type = CommandType::SetOverlayTopmost;
				command.enabled = topmost;
				command.stillDesired = std::move(stillDesired);
				const bool refreshed = Submit(std::move(command));
				if (refreshed) NotifyTopmostRefresh();
				return refreshed;
			}

			[[nodiscard]] bool OverlayTopmost() const noexcept
			{
				return overlayTopmost_.load(std::memory_order_acquire);
			}

			[[nodiscard]] bool SetOverlayFullscreen(bool fullscreen, std::function<bool()> stillDesired)
			{
				if (!running_.load(std::memory_order_acquire))
				{
					if (stillDesired && !stillDesired()) return false;
					overlayFullscreen_.store(fullscreen, std::memory_order_release);
					return true;
				}
				Command command;
				command.role = WindowRole::MagnifierHost;
				command.type = CommandType::SetOverlayFullscreen;
				command.enabled = fullscreen;
				command.stillDesired = std::move(stillDesired);
				const bool refreshed = Submit(std::move(command));
				if (refreshed) NotifyTopmostRefresh();
				return refreshed;
			}

			[[nodiscard]] bool OverlayFullscreen() const noexcept
			{
				return overlayFullscreen_.load(std::memory_order_acquire);
			}

			void SetDrawpadSelectionNonFullscreen(bool enabled) noexcept
			{
				if (drawpadSelectionNonFullscreen_.exchange(enabled, std::memory_order_acq_rel) == enabled) return;
				canvasPolicyRefreshRequested_.store(true, std::memory_order_release);
				WakeOwner(false);
			}

			void SetDrawpadNonFullscreen(bool enabled) noexcept
			{
				if (drawpadNonFullscreen_.exchange(enabled, std::memory_order_acq_rel) == enabled) return;
				// 启动前只记值，创建时的首次策略即按此应用；运行中唤醒 overlay owner 重算。
				canvasPolicyRefreshRequested_.store(true, std::memory_order_release);
				WakeOwner(false);
			}

		[[nodiscard]] bool PublishNativeEvent(NativeEventMailbox& mailbox, WindowRole role,
			RootRaiseTrigger trigger = RootRaiseTrigger::Diagnostic)
		{
			if (!running_.load(std::memory_order_acquire) || shutdownRequested_.load(std::memory_order_acquire)) return false;
			if (!IsValidRole(role)) return false;
			const auto generation = records_[RoleIndex(role)].generation.load(std::memory_order_acquire);
			const HWND hwnd = Handle(role);
			if (!hwnd || !generation || generation != records_[RoleIndex(role)].generation.load(std::memory_order_acquire)) return false;
			const auto revision = mailbox.Publish({ role, hwnd, generation,
				std::chrono::steady_clock::now() + std::chrono::milliseconds(1500), trigger });
			if (revision) WakeOwner(false);
			return revision != 0;
		}
		[[nodiscard]] bool RequestPromotePptWindow(WindowRole role)
		{
			return IsPpt(role) && PublishNativeEvent(promoteEvents_, role);
		}
		[[nodiscard]] CommandReceipt RequestWorkspaceRootRaise(bool presentation, std::uint64_t transaction,
			std::function<bool()> stillDesired)
		{
			if (!transaction) return {};
			Command command;
			command.type = CommandType::WorkspaceRootRaise;
			command.role = WindowRole::Drawpad;
			command.trigger = RootRaiseTrigger::Workspace;
			command.workspacePolicy.revision = transaction;
			command.enabled = presentation;
			command.stillDesired = std::move(stillDesired);
			return Submit(std::move(command), false) ? LastCommandReceipt() : CommandReceipt{};
		}

		[[nodiscard]] bool RequestTopmostRefreshAsync(RootRaiseTrigger trigger)
		{
			return PublishNativeEvent(refreshEvents_, OverlayRootRole(), trigger);
		}

		[[nodiscard]] bool PromotePptWindow(WindowRole role)
		{
			if (!IsPpt(role)) return false;
			return Submit(role, CommandType::PromotePpt);
		}

		[[nodiscard]] bool BindMessages(WindowRole role, const Message::BindOptions& options)
		{
			Command command;
			command.type = CommandType::BindMessages;
			command.role = role;
			command.bindOptions = options;
			return Submit(std::move(command));
		}

		[[nodiscard]] bool UnbindMessages(WindowRole role)
		{
			return Submit(role, CommandType::UnbindMessages);
		}

		[[nodiscard]] Message::Channel* Channel(WindowRole role) noexcept
		{
			auto* record = Record(role);
			return record && record->channel ? record->channel.get() : nullptr;
		}

		[[nodiscard]] const Message::Channel* Channel(WindowRole role) const noexcept
		{
			const auto* record = Record(role);
			return record && record->channel ? record->channel.get() : nullptr;
		}

	private:
		enum class CommandType
		{
			Create,
			Destroy,
			Show,
			Hide,
			HideAll,
			SetDrawpadSurfaceVisibility,
			SetBounds,
			SetClickThrough,
			SetSettingOwnedByDrawpad,
			SetExtendedStyleFlags,
			PrepareWorkspacePolicy,
			CompleteWorkspacePolicy,
			DesktopGroupVisibility,
			SetOverlayTopmost,
			SetOverlayFullscreen,
			DestroyWhiteboard,
			WhiteboardCandidate,
			WhiteboardTransition,
			CancelPointerCapture,
			WorkspaceRootRaise,
			RefreshTopmost,
			PromotePpt,
			ApplyCandidate,
			BindMessages,
			UnbindMessages,
			CaptureDiagnosticSnapshot,
			CaptureEnvironmentSnapshot,
			ReconcileSecondaryCanvases,
			SecondaryCanvasStyle,
			SecondaryMagnifierVisibility,
			ReconcileSecondaryWhiteboards,
			SecondaryMagnifierStep,
			Count,
		};

		static constexpr std::size_t CommandCount =
			static_cast<std::size_t>(CommandType::Count);

		struct CandidatePayload
		{
			WindowCandidate value;
			std::chrono::steady_clock::time_point submittedAt{};
			bool measured = false;
		};
		using CandidateMailbox = Detail::CandidateMailbox<CandidatePayload, WindowCandidateReceipt, RoleCount>;
		using CandidateWork = CandidateMailbox::Work;


		struct WorkspaceRequestState
		{
			std::optional<WorkspaceWindowPrepared> prepared;
			std::uint64_t nativeRevision = 0;
		};

		struct Command
		{
			CommandType type = CommandType::Show;
			WindowRole role = WindowRole::Bar;
			RECT bounds{};
			bool enabled = false;
			std::optional<HWND> settingOwner;
			std::optional<DrawpadSurfaceHandoff> drawpadHandoff;
			DrawpadSurfaceVisibility drawpadVisibility =
				DrawpadSurfaceVisibility::Hidden;
			std::function<bool()> stillDesired;
			DWORD setMask = 0;
			DWORD clearMask = 0;
			WorkspaceWindowPolicy workspacePolicy;
			WorkspaceWindowPrepared workspacePrepared;
			std::shared_ptr<std::optional<WorkspaceWindowPrepared>> workspaceResult;
			std::shared_ptr<WorkspaceRequestState> workspaceRequest;
			std::shared_ptr<WindowDiagnosticSnapshot> diagnosticSnapshot;
			std::shared_ptr<EnvironmentWindowSnapshot> environmentSnapshot;
			WhiteboardCandidateAction candidateAction = WhiteboardCandidateAction::Show;
			std::shared_ptr<WhiteboardWindowIdentity> whiteboardIdentity;
			WhiteboardWindowLogContext whiteboardLog;
			WhiteboardTransitionAction whiteboardAction = WhiteboardTransitionAction::BeginShow;
			WindowRole identityRole = WindowRole::Count;
			HWND identityWindow = nullptr;
			std::uint64_t identityGeneration = 0;
			RootRaiseTrigger trigger = RootRaiseTrigger::Diagnostic;
			bool notifyTopmost = false;
			unsigned nativeEventKind = 0;
			std::uint64_t nativeEventRevision = 0;
			Message::BindOptions bindOptions{};
			std::optional<WindowSpec> spec;
			std::shared_ptr<Detail::CommandCompletion> completion;
			std::uint64_t intentVersion = 0;
			Detail::CommandDeadline deadline;
			std::optional<CandidateWork> candidate;
			std::shared_ptr<const std::vector<SecondaryCanvasRequest>> secondaryCanvases;
			std::function<bool(HWND, HWND)> magnifierStep;
		};

		struct CandidateRetirement
		{
			CandidateWork work;
			std::shared_ptr<Detail::CommandCompletion> completion;
			DWORD error = ERROR_SUCCESS;
			SurfacePresentationLease lease;
		};

		struct CommandQueue
		{
			std::mutex mutex;
			std::deque<Command> commands;
		};

		struct CanvasWindowPolicy
		{
			Detail::CanvasRegion originalRegion;
			HANDLE originalNonRude = nullptr;
			bool initialized = false;
			std::optional<Detail::CanvasPolicyKey> applied;
			std::optional<bool> recoveryVisible;
			bool recoveryIconic = false;
		};

		struct WindowRecord
		{
			std::atomic<HWND> hwnd = nullptr;
			std::atomic<std::uint64_t> generation = 0;
			std::atomic_bool ready = false;
			std::atomic<DWORD> threadId = 0;
			std::unique_ptr<Message::Channel> channel;
			std::optional<WindowSpec> activeSpec;
			bool messagesBound = false;
			bool classRegistered = false;
			bool lifecycleActive = false;
			std::wstring className;
			CanvasWindowPolicy canvasPolicy;
			bool clickThroughFramePending = false; // 仅本窗口 owner 使用，不缓存期望值。
			bool clickThroughApplying = false;
		};

		[[nodiscard]] WindowRecord* Record(WindowRole role) noexcept
		{
			return IsValidRole(role) ? &records_[RoleIndex(role)] : nullptr;
		}

		[[nodiscard]] const WindowRecord* Record(WindowRole role) const noexcept
		{
			return IsValidRole(role) ? &records_[RoleIndex(role)] : nullptr;
		}

		[[nodiscard]] static bool ShouldReportCommandFailure(
			CommandType type) noexcept
		{
			return type == CommandType::Show || type == CommandType::Hide ||
				type == CommandType::SetDrawpadSurfaceVisibility ||
				type == CommandType::SetBounds || type == CommandType::SetClickThrough ||
				type == CommandType::SetSettingOwnedByDrawpad ||
				type == CommandType::RefreshTopmost ||
				type == CommandType::PromotePpt;
		}

		[[nodiscard]] static const wchar_t* CommandName(
			CommandType type) noexcept
		{
			switch (type)
			{
			case CommandType::Show: return L"Show";
			case CommandType::Hide: return L"Hide";
			case CommandType::SetDrawpadSurfaceVisibility:
				return L"SetDrawpadSurfaceVisibility";
			case CommandType::SetBounds: return L"SetBounds";
			case CommandType::SetClickThrough: return L"SetClickThrough";
			case CommandType::SetSettingOwnedByDrawpad:
				return L"SetSettingOwnedByDrawpad";
			case CommandType::RefreshTopmost: return L"RefreshTopmost";
			case CommandType::PromotePpt: return L"PromotePpt";
			default: return L"Other";
			}
		}

		void ReportCommandResult(const Command& command, bool succeeded,
			DWORD error, HWND hwnd) noexcept
		{
			if (!ShouldReportCommandFailure(command.type) ||
				!IsValidRole(command.role)) return;
			auto& failureActive = commandFailureActive_[
				static_cast<std::size_t>(command.type)][RoleIndex(command.role)];
			const bool recovered = succeeded && failureActive;
			if (succeeded)
			{
				if (!recovered) return;
				failureActive = false;
			}
			else
			{
				if (failureActive) return;
				failureActive = true;
			}

			if (command.type == CommandType::SetClickThrough)
			{
				// 穿透失败/恢复不能在窗口 owner 同步写标准流，否则会阻塞下一次样式收敛。
				using namespace Inkeys::Drawing::Draw3;
				DiagnosticOutput::Line(DiagnosticOutput::Target{ DiagnosticOutput::Stream::Error,
					recovered ? Inkeys::Log::Level::Info : Inkeys::Log::Level::Warn, Inkeys::Log::Module::Window }, true)
					<< "[Window.ClickThrough] result=" << (recovered ? "recovered" : "failed")
					<< " role=" << static_cast<unsigned>(command.role) << " error=" << error
					<< " requested=" << command.enabled << " actual="
					<< (hwnd && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0) << '\n';
				return;
			}
			RECT bounds{};
			if (hwnd) (void)GetWindowRect(hwnd, &bounds);
			const HWND owner = hwnd ? GetWindow(hwnd, GW_OWNER) : nullptr;
			const LONG_PTR exStyle = hwnd
				? GetWindowLongPtrW(hwnd, GWL_EXSTYLE) : 0;
			wchar_t diagnostic[640]{};
			swprintf_s(diagnostic,
				L"Inkeys.Window command %s: operation=%s role=%u error=%lu "
				L"hwnd=0x%llX owner=0x%llX valid=%d visible=%d topmost=%d "
				L"bounds=(%ld,%ld,%ld,%ld)\n",
				recovered ? L"recovered" : L"failed", CommandName(command.type),
				static_cast<unsigned>(command.role),
				error,
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(hwnd)),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(owner)),
				hwnd && IsWindow(hwnd) ? 1 : 0,
				hwnd && IsWindowVisible(hwnd) ? 1 : 0,
				(exStyle & WS_EX_TOPMOST) != 0 ? 1 : 0,
				bounds.left, bounds.top, bounds.right, bounds.bottom);
			WriteWindowDiagnostic(diagnostic, true,
				recovered ? Inkeys::Log::Level::Info : Inkeys::Log::Level::Warn);
		}

			void ResetState()
			{
				overlayTopmost_.store(true, std::memory_order_release);
				overlayFullscreen_.store(false, std::memory_order_release);
			desktopGroupHidden_.store(false, std::memory_order_release);
			workspaceNativeRevision_->fetch_add(1, std::memory_order_acq_rel);
			workspaceProgressPending_ = false;
			promoteEvents_.Invalidate(); refreshEvents_.Invalidate();
			pendingPromote_.reset(); pendingRefresh_.reset(); nativeEventRetryAt_.reset();
			candidateMailbox_.Reset();
			for (auto& retirement : candidateRetirements_) retirement.reset();
			{
				std::scoped_lock lock(surfaceSnapshotsMutex_);
				for (std::size_t i = 0; i < RoleCount; ++i)
				{ surfaceSnapshots_[i] = {}; surfaceSnapshots_[i].role = static_cast<WindowRole>(i); surfaceSnapshots_[i].known = true; }
			}
			canvasPolicyDirty_ = false;
			canvasPolicyApplying_ = false;
			canvasPolicyRetry_ = false;
			// 副屏画布对随上一轮 owner 的 DestroyGroup 一并销毁；新一轮从空旁表开始。
			secondaryCanvases_.clear();
			{
				std::scoped_lock lock(secondarySnapshotMutex_, secondaryPresentedMutex_);
				secondarySnapshot_.clear();
				secondaryPresented_.clear();
			}
			secondarySuppressed_.store(false, std::memory_order_release);
			secondarySyncRequested_.store(false, std::memory_order_release);
			secondarySyncPending_ = false;
			secondaryApplying_ = false;
			secondaryRetryAt_.reset();
			secondarySyncedKey_.reset();
			secondaryWhiteboards_.clear();
			{
				std::scoped_lock lock(whiteboardSnapshotMutex_, whiteboardPresentedMutex_);
				whiteboardSnapshot_.clear();
				whiteboardPresented_.clear();
			}
			whiteboardSyncRequested_.store(false, std::memory_order_release);
			whiteboardSyncPending_ = false;
			whiteboardApplying_ = false;
			whiteboardRetryAt_.reset();
			whiteboardSyncedKey_.reset();
			commandApplying_.fill(false);
			safetyCleanupRetry_.fill(false);
			safetyOverrides_.fill({});
			for (auto& recovery : commandRecovery_) recovery.reset();
			overlayRecoveryActive_.store(false, std::memory_order_release);
			for (auto& spec : specs_)
				spec.reset();
			for (auto& configured : configured_)
				configured.store(false, std::memory_order_relaxed);
			for (auto& record : records_)
			{
				record.hwnd.store(nullptr, std::memory_order_relaxed);
				record.ready.store(false, std::memory_order_relaxed);
				record.threadId.store(0, std::memory_order_relaxed);
				record.channel.reset();
				record.activeSpec.reset();
				record.messagesBound = false;
				record.classRegistered = false;
				record.lifecycleActive = false;
				record.className.clear();
				record.canvasPolicy = {};
				record.clickThroughFramePending = false;
				record.clickThroughApplying = false;
			}
			rootRaiseEdges_ = {};
			lastRootRaise_ = {};
			for (auto& commandFailures : commandFailureActive_)
				commandFailures.fill(false);
			{
				std::scoped_lock lock(overlayCommands_.mutex, settingCommands_.mutex);
				overlayCommands_.commands.clear();
				settingCommands_.commands.clear();
			}
		}

		void StopUnlocked() noexcept
		{
			if (!running_.exchange(false, std::memory_order_acq_rel) &&
				!overlayThread_.joinable() && !settingThread_.joinable() &&
				!overlayEvent_ && !settingEvent_)
				return;

			overlayThread_.request_stop();
			settingThread_.request_stop();
			if (overlayEvent_) SetEvent(overlayEvent_);
			if (settingEvent_) SetEvent(settingEvent_);
			WakeSettingModalLoop(); // stop 后不再接收命令，但仍须唤醒 USER32 的嵌套移动循环。
			if (overlayThread_.joinable()) overlayThread_.join();
			if (settingThread_.joinable()) settingThread_.join();

			Detail::StopShellFullscreen(shellFullscreen_);
			shellFullscreen_.reset();
			workspaceNativeRevision_->fetch_add(1, std::memory_order_acq_rel);
			candidateMailbox_.Reset();
			for (auto& retirement : candidateRetirements_) retirement.reset(); // 关闭 wake HANDLE 前释放 owner 持有的租约。
			FailPendingCommands(overlayCommands_);
			FailPendingCommands(settingCommands_);
			// 关闭与外部线程的 SetEvent 互斥：显示回调、Draw3 等不能在句柄关闭后被复用时误信号。
			std::unique_lock eventLock(wakeEventMutex_);
			if (overlayEvent_)
			{
				CloseHandle(overlayEvent_);
				overlayEvent_ = nullptr;
			}
			if (settingEvent_)
			{
				CloseHandle(settingEvent_);
				settingEvent_ = nullptr;
			}
		}

		static void FailPendingCommands(CommandQueue& queue) noexcept
		{
			std::deque<Command> pending;
			{
				std::scoped_lock lock(queue.mutex);
				pending.swap(queue.commands);
			}
			for (auto& command : pending)
			{
				if (!command.completion) continue;
				command.completion->Cancel();
				command.completion->Retired();
			}
		}

			void RunGroup(bool settingGroup, std::stop_token token, std::promise<bool> readyPromise,
				Shutdown::FailedCleanupSignal failedCleanup)
			{
				const DWORD threadId = GetCurrentThreadId();
				(settingGroup ? settingThreadId_ : overlayThreadId_).store(
					threadId, std::memory_order_release);
				const HRESULT comInit = settingGroup ? E_FAIL : CoInitializeEx(
					nullptr, COINIT_APARTMENTTHREADED);
				const bool comOwned = !settingGroup &&
					(comInit == S_OK || comInit == S_FALSE);
				bool created = false;
				try
				{
					created = CreateGroup(settingGroup, threadId, failedCleanup);
					PublishNativeSnapshots(settingGroup);
					if (!created) failedCleanup.BeginKnownFailure();
					readyPromise.set_value(created);
				}
				catch (...)
				{
					failedCleanup.BeginKnownFailure();
					created = false;
					try { readyPromise.set_value(false); }
					catch (...) {}
				}
				if (!created)
				{
					failedCleanup.BeginKnownFailure();
					DestroyGroup(settingGroup);
					(settingGroup ? settingThreadId_ : overlayThreadId_).store(
						0, std::memory_order_release);
					if (comOwned) CoUninitialize();
					return;
				}

			HANDLE eventHandle = settingGroup ? settingEvent_ : overlayEvent_;
			std::stop_callback stopCallback(token, [eventHandle]
				{
					if (eventHandle) SetEvent(eventHandle);
				});
			CommandQueue& queue = settingGroup ? settingCommands_ : overlayCommands_;
			MSG message{};
			while (!token.stop_requested())
			{
				// 仅失败后的画布策略使用有界重试；正常静止仍保持无限等待。
				const auto now = std::chrono::steady_clock::now();
				const bool needsRecovery = commandRecovery_[settingGroup ? 1 : 0].has_value() || safetyCleanupRetry_[settingGroup ? 1 : 0];
				DWORD timeout = needsRecovery ? 250 : (!settingGroup && canvasPolicyRetry_
					&& !shutdownRequested_.load(std::memory_order_acquire)
					? (canvasPolicyRetryAt_ <= now ? 0 : static_cast<DWORD>(
						std::chrono::duration_cast<std::chrono::milliseconds>(canvasPolicyRetryAt_ - now).count() + 1))
					: INFINITE);
				if (!settingGroup)
					for (const auto& deadline : { leaseDeferredDeadline_, candidateLeaseDeadline_, nativeEventRetryAt_, secondaryRetryAt_, whiteboardRetryAt_ })
						if (deadline)
						{
							const DWORD leaseTimeout = *deadline <= now ? 0 : static_cast<DWORD>(
								std::chrono::duration_cast<std::chrono::milliseconds>(*deadline - now).count() + 1);
							timeout = (std::min)(timeout, leaseTimeout);
						}
				const DWORD waitResult = eventHandle
					? MsgWaitForMultipleObjectsEx(
						1, &eventHandle, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE)
					: MsgWaitForMultipleObjectsEx(
						0, nullptr, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

				if (eventHandle && waitResult == WAIT_OBJECT_0)
				{
					ResetEvent(eventHandle);
					DrainCommands(queue);
					if (!settingGroup) { DrainNativeEvents(); DrainCandidates(); }
				}
				else if (waitResult == WAIT_TIMEOUT && !settingGroup)
				{
					const auto expiredAt = std::chrono::steady_clock::now();
					if (leaseDeferredDeadline_ && expiredAt >= *leaseDeferredDeadline_) DrainCommands(queue);
					if (candidateLeaseDeadline_ && expiredAt >= *candidateLeaseDeadline_) DrainCandidates();
					if (nativeEventRetryAt_ && expiredAt >= *nativeEventRetryAt_) DrainNativeEvents();
				}
				else if (waitResult == WAIT_FAILED)
				{
					break;
				}

				while (!token.stop_requested() &&
					PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
				{
					if (message.message == WM_QUIT)
						break;
					TranslateMessage(&message);
					{
						const MessageDispatch::Scope dispatchScope(message);
						const bool changesNativeState = message.message == WM_SYSCOMMAND || message.message == WM_SIZE
							|| message.message == WM_WINDOWPOSCHANGED || message.message == WM_SHOWWINDOW
							|| message.message == WM_DPICHANGED || message.message == WM_DESTROY;
						if (changesNativeState && !settingGroup) { candidateMailbox_.InvalidateRoles((std::uint64_t{1} << RoleCount) - 1); workspaceNativeRevision_->fetch_add(1, std::memory_order_acq_rel); }
						DispatchMessageW(&message);
						if (changesNativeState) PublishNativeSnapshots(settingGroup);
					}
					// 私有 wake 可能先于 native loop 被消费；退栈后先排空隐藏，再取下一条鼠标消息。
					if (settingGroup && eventHandle && WaitForSingleObject(eventHandle, 0) == WAIT_OBJECT_0)
					{
						ResetEvent(eventHandle);
						if (!token.stop_requested()) DrainCommands(queue);
					}
				}
				if (!eventHandle)
					DrainCommands(queue);
				if (commandRecovery_[settingGroup ? 1 : 0])
				{
					commandApplying_[settingGroup ? 1 : 0] = true;
					(void)RetryCommandRecovery(settingGroup);
					PublishNativeSnapshots(settingGroup);
					commandApplying_[settingGroup ? 1 : 0] = false;
				}
				if (safetyCleanupRetry_[settingGroup ? 1 : 0])
				{
					commandApplying_[settingGroup ? 1 : 0] = true;
					(void)RetrySafetyCleanup(settingGroup);
					PublishNativeSnapshots(settingGroup);
					commandApplying_[settingGroup ? 1 : 0] = false;
				}
				if (!settingGroup)
				{
					RefreshCandidateRetirements();
					DrainWorkspaceProgress();
					std::uint64_t retiring = 0;
					for (std::size_t slot = 0; slot < RoleCount; ++slot)
						if (candidateRetirements_[slot]) retiring |= std::uint64_t{1} << slot;
					// 在途回滚的槽等既有 250ms 期限；不能因其最新候选仍排队而自唤醒忙转。
					if (Detail::CandidatePumpHasWork(candidateMailbox_.PendingMask(), retiring | candidateLeaseBlocked_) && overlayEvent_) SetEvent(overlayEvent_);
				}
				// 偏好变化只改策略键；按键差异重算，不置 canvasPolicyDirty_（它会连带重做激活样式）。
				// 刷新责任保留到真正成功；工作区恢复期间推迟，避免随后的快照恢复覆盖新策略。
				if (!settingGroup && canvasPolicyRefreshRequested_.exchange(false, std::memory_order_acq_rel))
					canvasPolicyRefreshPending_ = true;
				if (!settingGroup && canvasPolicyRefreshPending_ && !commandRecovery_[0].has_value()
					&& !token.stop_requested() && !shutdownRequested_.load(std::memory_order_acquire)
					&& (!canvasPolicyRetry_ || std::chrono::steady_clock::now() >= canvasPolicyRetryAt_))
				{
					if (EnsureCanvasPolicy())
						canvasPolicyRefreshPending_ = false;
					else
					{
						// 完整事务成功回滚时会停止内部重试；这里继续以既有 250ms 退避重试最新偏好。
						canvasPolicyRetry_ = true;
						canvasPolicyRetryAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
					}
				}
				if (!settingGroup && canvasPolicyRetry_ && !token.stop_requested()
					&& !shutdownRequested_.load(std::memory_order_acquire)
					&& std::chrono::steady_clock::now() >= canvasPolicyRetryAt_
					&& EnsureCanvasPolicy())
					canvasPolicyRefreshPending_ = false; // 成功即已按最新偏好应用，两个入口共用清账。
				// 多屏 5：副屏画布跟随主画布对的实际显隐与穿透。主画布对只在本线程改变，
				// 每轮末尾比较一次输入键，变化、外部请求或重试到期时统一收敛。
				if (!settingGroup && !token.stop_requested())
				{
					if (secondarySyncRequested_.exchange(false, std::memory_order_acq_rel)) secondarySyncPending_ = true;
					if (secondaryRetryAt_ && std::chrono::steady_clock::now() >= *secondaryRetryAt_) secondarySyncPending_ = true;
					if (!secondaryCanvases_.empty() && !secondarySyncPending_ && secondarySyncedKey_ != ReadSecondarySyncKey())
						secondarySyncPending_ = true;
					if (secondarySyncPending_) SyncSecondaryCanvases();
					// 多屏 6：副屏白板随主白板显隐（同样在每轮末尾比较输入键）。
					if (whiteboardSyncRequested_.exchange(false, std::memory_order_acq_rel)) whiteboardSyncPending_ = true;
					if (whiteboardRetryAt_ && std::chrono::steady_clock::now() >= *whiteboardRetryAt_) whiteboardSyncPending_ = true;
					if (!secondaryWhiteboards_.empty() && !whiteboardSyncPending_ && whiteboardSyncedKey_ != ReadWhiteboardSyncKey())
						whiteboardSyncPending_ = true;
					if (whiteboardSyncPending_) SyncSecondaryWhiteboards();
				}
			}

				FailPendingCommands(queue);
				if (auto& recovery = commandRecovery_[settingGroup ? 1 : 0]; recovery)
				{
					if (recovery->completion) { recovery->completion->Cancel(); recovery->completion->Retired(); }
					recovery.reset();
				}
				if (!settingGroup)
				{
					overlayFullscreen_.store(false, std::memory_order_release);
				}
				DestroyGroup(settingGroup);
				PublishNativeSnapshots(settingGroup);
				(settingGroup ? settingThreadId_ : overlayThreadId_).store(
					0, std::memory_order_release);
				if (comOwned) CoUninitialize();
			}

		[[nodiscard]] bool CreateGroup(bool settingGroup, DWORD threadId,
			Shutdown::FailedCleanupSignal failedCleanup)
		{
			constexpr WindowRole overlayCreationOrder[] = {
				WindowRole::MagnifierHost,
				WindowRole::MagnifierChild,
				WindowRole::DrawpadPresentation,
				WindowRole::Drawpad,
				WindowRole::PptBottomLeft,
				WindowRole::PptBottomRight,
				WindowRole::PptMiddleLeft,
				WindowRole::PptMiddleRight,
				WindowRole::Bar,
				WindowRole::DisplayObserver,
			};

			if (settingGroup)
			{
				const auto& spec = specs_[RoleIndex(WindowRole::Setting)];
				if (!spec || CreateStartupWindowFor(*spec, nullptr, threadId, failedCleanup)) return true;
				if (spec->optional)
				{
					configured_[RoleIndex(WindowRole::Setting)].store(
						false, std::memory_order_release);
					return true;
				}
				failedCleanup.BeginKnownFailure();
				return false;
			}

			HWND owner = nullptr;
			for (const auto role : overlayCreationOrder)
			{
				const auto& spec = specs_[RoleIndex(role)];
				if (!spec) continue;
				if (role == WindowRole::MagnifierChild && !Handle(WindowRole::MagnifierHost))
				{
					configured_[RoleIndex(role)].store(false, std::memory_order_release);
					continue;
				}
				HWND roleOwner = owner;
				if (role == WindowRole::MagnifierChild)
					roleOwner = Handle(WindowRole::MagnifierHost);
				else if (role == WindowRole::DisplayObserver)
					roleOwner = nullptr;
				else if (role == WindowRole::DrawpadPresentation)
					roleOwner = Handle(WindowRole::MagnifierHost);
				else if (role == WindowRole::Drawpad)
				{
					// 主 Drawpad 挂到 presentation surface 下，Bar/PPT 才会稳定高于两块画布。
					roleOwner = Handle(WindowRole::DrawpadPresentation);
					if (!roleOwner)
					{
						if (!spec->optional)
						{
							failedCleanup.BeginKnownFailure();
							return false;
						}
						configured_[RoleIndex(role)].store(false, std::memory_order_release);
						continue;
					}
				}
				else if (IsUiPopup(role))
					roleOwner = Handle(WindowRole::Drawpad);
				if (!CreateStartupWindowFor(*spec, roleOwner, threadId, failedCleanup))
				{
					if (!spec->optional)
					{
						failedCleanup.BeginKnownFailure();
						return false;
					}
					configured_[RoleIndex(role)].store(false, std::memory_order_release);
					continue;
				}
				if (role != WindowRole::MagnifierChild &&
					role != WindowRole::DisplayObserver && !IsUiPopup(role) &&
					role != WindowRole::DrawpadPresentation)
					owner = Handle(role);
			}
			return true;
		}

		[[nodiscard]] bool CreateStartupWindowFor(const WindowSpec& spec, HWND owner,
			DWORD threadId, Shutdown::FailedCleanupSignal failedCleanup)
		{
			if (!spec.optional || !failedCleanup.HasPublisher())
				return CreateWindowFor(spec, owner, threadId, failedCleanup);
			// optional 的失败只约束本次 rollback，真 join 后才继续下一普通创建。
			Shutdown::FailedCleanupDeadline optionalCleanup(failedCleanup.Publisher());
			optionalCleanup.PrepareOrFatal();
			const auto optionalSignal = optionalCleanup.Signal();
			bool created = false;
			try
			{
				created = CreateWindowFor(spec, owner, threadId, optionalSignal);
			}
			catch (...)
			{
				// 未处理异常将使整个 group 失败，后续 DestroyGroup 继承同一原 tick。
				failedCleanup.BeginKnownFailure(optionalSignal.BeginKnownFailure());
				throw;
			}
			optionalCleanup.CompleteOrFatal();
			return created;
		}

		[[nodiscard]] bool CreateWindowFor(
			const WindowSpec& spec,
			HWND owner,
			DWORD threadId,
			Shutdown::FailedCleanupSignal failedCleanup = {}, bool candidate = false, WhiteboardWindowLogContext log = {},
			WindowRecord* alternate = nullptr)
		{
			// alternate：多屏 5 副屏画布窗口写入旁表记录，不占角色槽，也不参与主画布的首次策略与日志。
			auto& record = alternate ? *alternate : candidate ? candidateRecord_ : records_[RoleIndex(spec.role)];
			auto* board = candidate ? candidateNative_.get() : whiteboardNative_.get();
			const bool whiteboard = spec.role == WindowRole::Whiteboard;
			const auto started = whiteboard ? WhiteboardLogClock::now() : WhiteboardLogClock::time_point{};
			const auto logCreation = [&](DWORD error)
			{
				if (whiteboard) LogWhiteboardLifecycle("create", log, error, started, nullptr,
					error ? CurrentWhiteboardLogState() : board->machine.Current());
			};
			// 每次创建都绑定自己的生命周期描述，动态重建不会误用旧回调。
			record.activeSpec = spec;
			if (spec.beforeCreate)
			{
				bool prepared = false;
				try { prepared = spec.beforeCreate(); }
				catch (...) { failedCleanup.BeginKnownFailure(); }
				if (!prepared)
				{
					RollbackCreation(record, failedCleanup);
					logCreation(ERROR_CANCELLED);
					return false;
				}
				record.lifecycleActive = true;
			}
			if (!record.channel)
				record.channel = std::make_unique<Message::Channel>(messageCapacity_);
			if (spec.messageCallback)
				record.channel->SetCallback(spec.messageCallback);
			else
				record.channel->ClearCallback();
			record.className = spec.className.empty() ? DefaultClassName(spec.role) : spec.className;

			const HINSTANCE instance = GetModuleHandleW(nullptr);
			WNDCLASSEXW windowClass{};
			windowClass.cbSize = sizeof(windowClass);
			windowClass.style = spec.classStyle;
			windowClass.lpfnWndProc = whiteboard ? WhiteboardWindowProc : (spec.windowProc ? spec.windowProc : DefaultWindowProc);
			windowClass.hInstance = instance;
			windowClass.hIcon = spec.largeIcon ? spec.largeIcon : LoadIconW(nullptr, IDI_APPLICATION);
			windowClass.hIconSm = spec.smallIcon ? spec.smallIcon : windowClass.hIcon;
			windowClass.hCursor = spec.cursor ? spec.cursor : LoadCursorW(nullptr, IDC_ARROW);
			windowClass.hbrBackground = spec.background;
			windowClass.lpszClassName = record.className.c_str();
			const bool systemClass = spec.role == WindowRole::MagnifierChild;
			if (!systemClass)
			{
				if (RegisterClassExW(&windowClass))
					record.classRegistered = true;
				else if (const DWORD error = GetLastError(); error != ERROR_CLASS_ALREADY_EXISTS)
				{
					RollbackCreation(record, failedCleanup);
					logCreation(error ? error : ERROR_GEN_FAILURE);
					return false;
				}
			}

			DWORD style = spec.style;
			DWORD exStyle = spec.exStyle;
			int windowX = spec.x;
			int windowY = spec.y;
			int windowWidth = spec.width;
			int windowHeight = spec.height;
			if (IsSetting(spec.role))
			{
				// Windows 拥有 sizing frame，Setting 只在客户区绘制 caption。
				style = SettingWindowStyle;
				exStyle = (exStyle | SettingWindowExStyle) &
					~(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW);
				owner = nullptr;

				// 自绘标题栏已属于客户区，只外扩系统 sizing frame，不重复预留原生 caption。
				const RECT frame = QuerySettingClientFrameInsets();
				const RECT adjusted{ -frame.left, -frame.top,
					spec.width + frame.right, spec.height + frame.bottom };
				{
					windowWidth = adjusted.right - adjusted.left;
					windowHeight = adjusted.bottom - adjusted.top;
					const POINT center{
						spec.x + spec.width / 2,
						spec.y + spec.height / 2 };
					windowX = center.x - windowWidth / 2;
					windowY = center.y - windowHeight / 2;

					const HMONITOR monitor = MonitorFromPoint(
						center, MONITOR_DEFAULTTONEAREST);
					MONITORINFO monitorInfo{ sizeof(monitorInfo) };
					if (monitor && GetMonitorInfoW(monitor, &monitorInfo))
					{
						const int workWidth = monitorInfo.rcWork.right
							- monitorInfo.rcWork.left;
						const int workHeight = monitorInfo.rcWork.bottom
							- monitorInfo.rcWork.top;
						if (windowWidth > workWidth) windowWidth = workWidth;
						if (windowHeight > workHeight) windowHeight = workHeight;
						windowX = center.x - windowWidth / 2;
						windowY = center.y - windowHeight / 2;
						if (windowX < monitorInfo.rcWork.left)
							windowX = monitorInfo.rcWork.left;
						if (windowY < monitorInfo.rcWork.top)
							windowY = monitorInfo.rcWork.top;
						if (windowX + windowWidth > monitorInfo.rcWork.right)
							windowX = monitorInfo.rcWork.right - windowWidth;
						if (windowY + windowHeight > monitorInfo.rcWork.bottom)
							windowY = monitorInfo.rcWork.bottom - windowHeight;
					}
				}
			}
			else if (IsDisplayObserver(spec.role))
			{
				// 隐藏的无主顶层工具窗口：message-only 窗口收不到显示器变化广播；从不显示、不进任务栏与 Alt+Tab。
				style = WS_POPUP;
				exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
				owner = nullptr;
			}
			else if (spec.role == WindowRole::MagnifierChild)
			{
				style = style ? style : WS_CHILD | WS_CLIPCHILDREN;
				exStyle |= WS_EX_NOACTIVATE;
			}
			else
			{
				style = style ? style : WS_POPUP | WS_CLIPCHILDREN;
				exStyle = exStyle ? exStyle :
					WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
			}
			exStyle = EnvironmentWindowExStyle(spec.role, exStyle);

			// NonRude 必须在首次显示前设置，不能让调用者的 WS_VISIBLE 提前揭开画布。
			if (IsCanvas(spec.role)) style &= ~WS_VISIBLE;
			if (whiteboard)
			{
				board->spec = &*record.activeSpec;
				if (!candidate) board->fullscreen = shellFullscreen_;
			}
			const HWND hwnd = CreateWindowExW(
				exStyle,
				record.className.c_str(),
				spec.title.c_str(),
				style,
				windowX,
				windowY,
				windowWidth,
				windowHeight,
				owner,
				nullptr,
				instance,
				whiteboard ? board : nullptr);
			if (!hwnd)
			{
				const DWORD createError = GetLastError();
				if (!alternate && (spec.role == WindowRole::Drawpad ||
					spec.role == WindowRole::DrawpadPresentation))
					LogDrawpadSurfaceState(L"window-create-failed",
						DrawpadSurfaceVisibility::Hidden, createError,
						Handle(WindowRole::Drawpad),
						Handle(WindowRole::DrawpadPresentation));
				failedCleanup.BeginKnownFailure();
				wchar_t diagnostic[256]{};
				swprintf_s(diagnostic, L"Inkeys.Window create failed: role=%u error=%lu class=%s\n",
					static_cast<unsigned>(spec.role), createError, record.className.c_str());
				if (!whiteboard) WriteWindowDiagnostic(diagnostic, true, Inkeys::Log::Level::Error);
				RollbackCreation(record, failedCleanup);
				logCreation(createError ? createError : ERROR_GEN_FAILURE);
				return false;
			}
			if (!record.lifecycleActive)
				record.lifecycleActive = true;

			record.generation.store(Detail::NextWindowGeneration.fetch_add(1, std::memory_order_acq_rel) + 1, std::memory_order_release);
			(void)SetPropW(hwnd, Detail::WindowGenerationProperty, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(record.generation.load(std::memory_order_acquire))));
			record.hwnd.store(hwnd, std::memory_order_release);
			record.threadId.store(threadId, std::memory_order_release);
			if (IsSetting(spec.role) && UsesLegacySettingFrame())
			{
				// 隐藏态先按标准 caption 建立 HWND 自有系统菜单，再去掉旧 Aero 原生标题栏。
				// 保留 sizing/min/max/sysmenu；后续统一 FRAMECHANGED 校正，不改变现代 DWM 样式。
				SetLastError(ERROR_SUCCESS);
				const HMENU menu = GetSystemMenu(hwnd, FALSE);
				DWORD frameError = menu ? ERROR_SUCCESS : GetLastError();
				if (menu)
				{
					const LONG_PTR frameStyle = GetWindowLongPtrW(hwnd, GWL_STYLE)
						& ~static_cast<LONG_PTR>(WS_CAPTION);
					SetLastError(ERROR_SUCCESS);
					if (!SetWindowLongPtrW(hwnd, GWL_STYLE, frameStyle))
						frameError = GetLastError();
				}
				if (!menu || frameError != ERROR_SUCCESS)
				{
					if (frameError == ERROR_SUCCESS) frameError = ERROR_INVALID_MENU_HANDLE;
					wchar_t diagnostic[128]{};
					swprintf_s(diagnostic, L"Inkeys.Window legacy setting frame failed: error=%lu\n", frameError);
					// 与其它创建失败一致走有界非阻塞诊断；frameError 已在此前锁存。
					WriteWindowDiagnostic(diagnostic, true, Inkeys::Log::Level::Error);
					RollbackCreation(record, failedCleanup);
					return false;
				}
			}
			if (spec.bindMessages && record.channel)
			{
				record.messagesBound = record.channel->Bind(hwnd, spec.messageOptions);
				if (!record.messagesBound)
				{
					const DWORD error = whiteboard ? GetLastError() : ERROR_SUCCESS;
					RollbackCreation(record, failedCleanup);
					logCreation(error ? error : ERROR_GEN_FAILURE);
					return false;
				}
			}

			if (IsCanvas(spec.role))
			{
				auto& policy = record.canvasPolicy;
				policy = {};
				if (!ReadCanvasRegion(hwnd, policy.originalRegion))
				{
					RollbackCreation(record, failedCleanup);
					return false;
				}
				policy.originalNonRude = GetPropW(hwnd, Detail::CanvasNonRudeProperty);
				policy.initialized = true;
				if (!(alternate ? ApplySecondaryCanvasPolicy(record, spec.role == WindowRole::DrawpadPresentation)
					: EnsureCanvasPolicy(false, &record)))
				{
					RollbackCreation(record, failedCleanup);
					return false;
				}
			}
			if (IsSetting(spec.role) || whiteboard)
			{
				if (IsSetting(spec.role))
				{
					// 创建后重新计算一次自定义非客户区，避免首帧保留系统 caption 的旧几何。
					SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
						SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
					RECT actualOuter{}, actualClient{};
					if (GetWindowRect(hwnd, &actualOuter) && GetClientRect(hwnd, &actualClient))
					{
						// DWM 的真实描边在创建后才可查询；仍按原请求中心和当前工作区只校正一次。
						MONITORINFO monitorInfo{ sizeof(monitorInfo) };
						const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
						if (!monitor || !GetMonitorInfoW(monitor, &monitorInfo))
							monitorInfo.rcWork = {};
						const auto corrected = Inkeys::UI::Setting::ResolveWindowFrameCreationCorrection(
							{ spec.x, spec.y, spec.x + spec.width, spec.y + spec.height },
							{ static_cast<int>(actualOuter.left), static_cast<int>(actualOuter.top),
								static_cast<int>(actualOuter.right), static_cast<int>(actualOuter.bottom) },
							{ static_cast<int>(actualClient.right - actualClient.left),
								static_cast<int>(actualClient.bottom - actualClient.top) },
							{ static_cast<int>(monitorInfo.rcWork.left), static_cast<int>(monitorInfo.rcWork.top),
								static_cast<int>(monitorInfo.rcWork.right), static_cast<int>(monitorInfo.rcWork.bottom) });
						if (corrected.Width() != actualOuter.right - actualOuter.left
							|| corrected.Height() != actualOuter.bottom - actualOuter.top)
							SetWindowPos(hwnd, nullptr, corrected.left, corrected.top,
								corrected.Width(), corrected.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
					}
				}
				SendMessageW(hwnd, WM_SETICON, ICON_BIG,
					reinterpret_cast<LPARAM>(windowClass.hIcon));
				SendMessageW(hwnd, WM_SETICON, ICON_SMALL,
					reinterpret_cast<LPARAM>(windowClass.hIconSm));
			}
			ShowWindow(hwnd, spec.visible &&
				!shutdownRequested_.load(std::memory_order_acquire)
				? (IsSetting(spec.role) ? SW_SHOW : SW_SHOWNOACTIVATE)
				: SW_HIDE);
			if (!alternate && (spec.role == WindowRole::Drawpad ||
				spec.role == WindowRole::DrawpadPresentation))
			{
				const auto initialSurface = !spec.visible
					? DrawpadSurfaceVisibility::Hidden
					: spec.role == WindowRole::Drawpad
						? DrawpadSurfaceVisibility::Primary
						: DrawpadSurfaceVisibility::Presentation;
				LogDrawpadSurfaceState(L"window-created", initialSurface,
					ERROR_SUCCESS, Handle(WindowRole::Drawpad),
					Handle(WindowRole::DrawpadPresentation));
			}
			record.ready.store(true, std::memory_order_release);
			if (spec.created)
			{
				try { spec.created(hwnd); }
				catch (...)
				{
					RollbackCreation(record, failedCleanup);
					logCreation(ERROR_GEN_FAILURE);
					return false;
				}
			}
			logCreation(ERROR_SUCCESS);
			return true;
		}

		void DestroyGroup(bool settingGroup) noexcept
		{
			constexpr WindowRole overlayDestructionOrder[] = {
				WindowRole::Bar,
				WindowRole::PptMiddleRight,
				WindowRole::PptMiddleLeft,
				WindowRole::PptBottomRight,
				WindowRole::PptBottomLeft,
				WindowRole::Drawpad,
				WindowRole::DrawpadPresentation,
				WindowRole::MagnifierChild,
				WindowRole::MagnifierHost,
				WindowRole::DisplayObserver,
			};
			if (settingGroup)
			{
				DestroyWindowFor(WindowRole::Setting);
				return;
			}
			// 副屏画布以主 DrawpadPresentation 为 owner，须先于主画布链销毁并清掉旁表记录。
			DestroySecondaryCanvases();
			if (candidateRecord_.hwnd.load()) DestroyWindowFor(WindowRole::Whiteboard, &candidateRecord_);
			candidateMachine_ = {};
			if (Handle(WindowRole::Whiteboard)) DestroyWindowFor(WindowRole::Whiteboard);
			for (const auto role : overlayDestructionOrder)
				DestroyWindowFor(role);
		}

		void DestroyWindowFor(WindowRole role, WindowRecord* alternate = nullptr, WhiteboardWindowLogContext log = {}) noexcept
		{
			// 多屏 6：副屏白板以主白板为 owner，系统会连带销毁；先按旁表退休（DestroyDynamic、DestroyGroup 都经过这里）。
			if (role == WindowRole::Whiteboard && !alternate) DestroySecondaryWhiteboards();
			auto& record = alternate ? *alternate : records_[RoleIndex(role)];
			const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
			const bool whiteboard = role == WindowRole::Whiteboard && hwnd;
			const auto started = whiteboard ? WhiteboardLogClock::now() : WhiteboardLogClock::time_point{};
			EnvironmentWindowSnapshot before;
			if (whiteboard && !alternate && Log::Enabled(Log::Level::Info)) ReadEnvironmentWindowSurfaces(before);
			record.ready.store(false, std::memory_order_release);
			if (hwnd && record.messagesBound && record.channel)
			{
				(void)record.channel->Unbind(hwnd);
				record.messagesBound = false;
			}
			if (!alternate && (role == WindowRole::Drawpad ||
				role == WindowRole::DrawpadPresentation) && hwnd)
				LogDrawpadSurfaceState(L"window-destroying",
					DrawpadSurfaceVisibility::Hidden, ERROR_SUCCESS,
					Handle(WindowRole::Drawpad),
					Handle(WindowRole::DrawpadPresentation));
			CleanupCanvasPolicy(record);
			if (hwnd && IsWindow(hwnd) && !DestroyWindow(hwnd) && role == WindowRole::Whiteboard)
			{
				const DWORD error = GetLastError();
				LogWhiteboardLifecycle("destroy", log, error ? error : ERROR_GEN_FAILURE, started, nullptr,
					CurrentWhiteboardLogState());
				return; // 保留代次和 HWND，提交后的销毁失败由协调器重试。
			}
			if (!alternate && (role == WindowRole::Drawpad ||
				role == WindowRole::DrawpadPresentation))
				LogDrawpadSurfaceState(L"window-destroyed",
					DrawpadSurfaceVisibility::Hidden, ERROR_SUCCESS,
					role == WindowRole::Drawpad ? nullptr : Handle(WindowRole::Drawpad),
					role == WindowRole::DrawpadPresentation
						? nullptr : Handle(WindowRole::DrawpadPresentation));
			record.hwnd.store(nullptr, std::memory_order_release);
			record.clickThroughFramePending = false;
			record.threadId.store(0, std::memory_order_release);
			if (record.channel)
			{
				record.channel->Shutdown();
				record.channel.reset();
			}
			if (record.classRegistered && !record.className.empty())
				UnregisterClassW(record.className.c_str(), GetModuleHandleW(nullptr));
			record.classRegistered = false;
			CleanupLifecycle(record);
			record.activeSpec.reset();
			record.className.clear();
			if (whiteboard) LogWhiteboardLifecycle("destroy", log, ERROR_SUCCESS, started,
				alternate ? nullptr : &before, CurrentWhiteboardLogState());
		}

		static void RollbackCreation(WindowRecord& record,
			Shutdown::FailedCleanupSignal failedCleanup) noexcept
		{
			// 已知失败必须先激活，再进入 channel/DestroyWindow/lifecycle 清理。
			failedCleanup.BeginKnownFailure();
			record.ready.store(false, std::memory_order_release);
			const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
			if (hwnd && record.messagesBound && record.channel)
			{
				(void)record.channel->Unbind(hwnd);
				record.messagesBound = false;
			}
			CleanupCanvasPolicy(record);
			if (hwnd && IsWindow(hwnd))
			{
				(void)RemovePropW(hwnd, Detail::WindowGenerationProperty);
				(void)DestroyWindow(hwnd);
			}
			record.hwnd.store(nullptr, std::memory_order_release);
			record.clickThroughFramePending = false;
			record.threadId.store(0, std::memory_order_release);
			if (record.channel)
			{
				record.channel->Shutdown();
				record.channel.reset();
			}
			if (record.classRegistered && !record.className.empty())
				(void)UnregisterClassW(
					record.className.c_str(), GetModuleHandleW(nullptr));
			record.classRegistered = false;
			CleanupLifecycle(record);
			record.activeSpec.reset();
			record.className.clear();
		}

		static void CleanupLifecycle(WindowRecord& record) noexcept
		{
			if (!record.lifecycleActive) return;
			record.lifecycleActive = false;
			if (!record.activeSpec || !record.activeSpec->destroyed) return;
			try { record.activeSpec->destroyed(); }
			catch (...) {}
		}

		[[nodiscard]] bool Submit(WindowRole role, CommandType type)
		{
			Command command;
			command.type = type;
			command.role = role;
			return Submit(std::move(command));
		}

		void WakeSettingModalLoop() noexcept
		{
			const auto& record = records_[RoleIndex(WindowRole::Setting)];
			const auto generation = record.generation.load(std::memory_order_acquire);
			const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
			if (hwnd && generation && generation == record.generation.load(std::memory_order_acquire))
				(void)PostMessageW(hwnd, MessageDispatch::SettingCancelModalMessage,
					static_cast<WPARAM>(generation), 0);
		}

		[[nodiscard]] bool SubmitNoWait(WindowRole role, CommandType type)
		{
			Command command;
			command.type = type;
			command.role = role;
			if (!running_.load(std::memory_order_acquire) || !IsValidRole(role))
				return false;
			CommandQueue& queue = IsSetting(role) ? settingCommands_ : overlayCommands_;
			const DWORD ownerThreadId = (IsSetting(role)
				? settingThreadId_ : overlayThreadId_).load(std::memory_order_acquire);
			if (ownerThreadId && ownerThreadId == GetCurrentThreadId())
				return ExecuteTracked(command);
			{
				std::scoped_lock lock(queue.mutex);
				if (!running_.load(std::memory_order_acquire)) return false;
				queue.commands.push_back(std::move(command));
			}
			WakeOwner(IsSetting(role));
			if (IsSetting(role) && (type == CommandType::Hide || type == CommandType::HideAll))
				WakeSettingModalLoop();
			return true;
		}

		[[nodiscard]] std::size_t IntentIndex(CommandType type) const noexcept
		{
			if (type == CommandType::Hide) type = CommandType::Show;
			if (type == CommandType::CompleteWorkspacePolicy) type = CommandType::PrepareWorkspacePolicy;
			return static_cast<std::size_t>(type);
		}

		[[nodiscard]] SurfacePresentationLease AcquirePresentationLeaseMask(std::uint64_t mask) noexcept
		{
			if (!Detail::TryAcquirePresentationBits(presentationLeaseBits_, mask)) return {};
			return SurfacePresentationLease(&presentationLeaseBits_, presentationRevisions_.data(), mask, overlayEvent_);
		}
		[[nodiscard]] std::uint64_t CommandPresentationMask(const Command& command) const noexcept
		{
			if (command.candidate)
			{
				std::uint64_t mask = 0;
				for (std::size_t i = 0; i < command.candidate->candidate.value.count; ++i)
					if (command.candidate->candidate.value.targets[i].applyBounds)
						mask |= std::uint64_t{1} << RoleIndex(command.candidate->candidate.value.targets[i].role);
				return mask;
			}
			if (command.type == CommandType::DesktopGroupVisibility)
			{
				// ULW 定位和显隐共用桌面窗口；等待已取得的租约归还后再执行整组切换。
				std::uint64_t mask = 0;
				for (const auto role : GroupRoles) mask |= std::uint64_t{1} << RoleIndex(role);
				return mask;
			}
			if (command.type == CommandType::SetBounds && IsUiPopup(command.role))
				return std::uint64_t{1} << RoleIndex(command.role);
			return 0;
		}

		[[nodiscard]] bool CandidateIdentityCurrent(const CandidateWork& work) const noexcept
		{
			if (!candidateMailbox_.Current(work)) return false;
			// 安全 Hide 也必须先核对代际，不能让旧候选锁存到重建后的 HWND。
			for (std::size_t i = 0; i < work.candidate.value.count; ++i)
			{
				const auto& target = work.candidate.value.targets[i];
				if (Handle(target.role) != target.hwnd || records_[RoleIndex(target.role)].generation.load(std::memory_order_acquire) != target.generation) return false;
			}
			return true;
		}

		[[nodiscard]] bool CommandCurrent(const Command& command) const noexcept
		{
			try
			{
				return (!command.completion || (running_.load(std::memory_order_acquire) && command.completion->Current()))
					&& (!command.drawpadHandoff ||
						(records_[RoleIndex(WindowRole::Drawpad)].generation.load() == command.drawpadHandoff->primaryGeneration &&
						records_[RoleIndex(WindowRole::DrawpadPresentation)].generation.load() == command.drawpadHandoff->auxiliaryGeneration))
					&& (!command.candidate || CandidateIdentityCurrent(*command.candidate))
					&& (!command.nativeEventKind || (command.nativeEventKind == 1 ? promoteEvents_ : refreshEvents_).Current(command.nativeEventRevision))
					&& (command.identityRole == WindowRole::Count || (Handle(command.identityRole) == command.identityWindow
						&& records_[RoleIndex(command.identityRole)].generation.load(std::memory_order_acquire) == command.identityGeneration) ||
						(command.type == CommandType::SetSettingOwnedByDrawpad && command.identityRole == WindowRole::Whiteboard &&
						 command.identityGeneration > WindowGeneration(WindowRole::Whiteboard) && candidateRecord_.hwnd.load() == command.identityWindow &&
						 candidateRecord_.generation.load() == command.identityGeneration))
					&& (command.type != CommandType::SetSettingOwnedByDrawpad || command.identityRole != WindowRole::Whiteboard ||
						reinterpret_cast<UINT_PTR>(GetPropW(command.identityWindow, Detail::WindowGenerationProperty)) == command.identityGeneration)
					&& (!command.intentVersion || command.intentVersion ==
						intentVersions_[IntentIndex(command.type)][RoleIndex(command.role)].load(std::memory_order_acquire))
					&& (!command.stillDesired || command.stillDesired());
			}
			catch (...) { return false; }
		}

	public:
		[[nodiscard]] CommandReceipt LastCommandReceipt() const
		{
			const auto completion = receiptOwner_ == this ? lastReceipt_ : nullptr;
			if (!completion) return {};
			return { [completion] { return static_cast<CommandPhase>(completion->Phase()); },
				[completion] { completion->Cancel(); } };
		}

	private:
		[[nodiscard]] bool Submit(Command command, bool wait = true)
		{
			if (!running_.load(std::memory_order_acquire) || !IsValidRole(command.role)) return false;
			CommandQueue& queue = IsSetting(command.role) ? settingCommands_ : overlayCommands_;
			const DWORD ownerThreadId = (IsSetting(command.role)
				? settingThreadId_ : overlayThreadId_).load(std::memory_order_acquire);
			if (!command.deadline) command.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
			if (!command.completion) command.completion = std::make_shared<Detail::CommandCompletion>(command.deadline);
			receiptOwner_ = this;
			lastReceipt_ = command.completion;
			const auto completion = command.completion;
			{
				// 队列锁只被短临界区持有；try_lock 失败不能当作拒绝（会被协调器计为 API 故障或吞掉激活意图）。
				std::scoped_lock lock(queue.mutex);
				if (!running_.load(std::memory_order_acquire)) { completion->Cancel(); return false; }
				// 并发 Ensure 在 owner 队列内依次读取同一代，不互相撤销。
				if (!command.whiteboardIdentity) command.intentVersion = intentVersions_[IntentIndex(command.type)][RoleIndex(command.role)]
					.fetch_add(1, std::memory_order_acq_rel) + 1;
				// 周期刷新只保留最新一份排队责任；在途操作不能伪装成已经取消。
				if (command.type == CommandType::RefreshTopmost || command.type == CommandType::PromotePpt)
					for (auto it = queue.commands.begin(); it != queue.commands.end(); )
						if (it->type == command.type && (command.type == CommandType::RefreshTopmost || it->role == command.role))
						{
							if (it->completion) it->completion->Cancel();
							it = queue.commands.erase(it);
						}
						else ++it;
				if (!wait || !ownerThreadId || ownerThreadId != GetCurrentThreadId()) queue.commands.push_back(command);
			}
			// WndProc 重入不能越过尚未退栈的原生写入并提前报告新意图成功。
			if (wait && ownerThreadId && ownerThreadId == GetCurrentThreadId()) return ExecuteTracked(command);
			WakeOwner(IsSetting(command.role));
			if (IsSetting(command.role)
				&& (command.type == CommandType::Hide || command.type == CommandType::HideAll))
				WakeSettingModalLoop();
			return wait ? completion->Wait() : true;
		}

		[[nodiscard]] WorkspaceWindowReceipt SubmitWorkspaceRequest(Command command)
		{
			const auto state = command.workspaceRequest;
			const auto truth = workspaceNativeRevision_;
			const auto revision = command.workspacePolicy.revision;
			if (!revision) return {};
			command.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
			command.completion = std::make_shared<Detail::CommandCompletion>(command.deadline);
			const auto completion = command.completion;
			WorkspaceWindowReceipt receipt{ revision,
				CommandReceipt([completion] { return static_cast<CommandPhase>(completion->Phase()); }, [completion] { completion->Cancel(); }),
				[state] { return state->prepared; },
				[state, truth] { return state->nativeRevision != 0 && state->nativeRevision == truth->load(std::memory_order_acquire); } };
			if (!Submit(std::move(command), false)) return {};
			return receipt;
		}
		void NotifyWorkspaceProgress()
		{
			std::function<void()> callback;
			try
			{
				std::scoped_lock lock(workspaceObserverMutex_);
				callback = workspaceProgressObserver_;
				if (callback) ++workspaceObserverActiveCalls_;
			}
			catch (...) { return; }
			if (!callback) return;
			workspaceObserverExecuting_ = true;
			try { callback(); } catch (...) {}
			workspaceObserverExecuting_ = false;
			{ std::scoped_lock lock(workspaceObserverMutex_); --workspaceObserverActiveCalls_; }
			workspaceObserverCondition_.notify_all();
		}
		void DrainWorkspaceProgress()
		{
			if (!workspaceProgressPending_) return;
			workspaceProgressPending_ = false;
			NotifyWorkspaceProgress();
		}
		// 白板交接协调器逐个等待这些回执；终态必须唤醒它，否则每一步都要等满一次轮询。
		[[nodiscard]] static bool ReportsWorkspaceProgress(const Command& command) noexcept
		{
			switch (command.type)
			{
			case CommandType::WhiteboardTransition:
			case CommandType::WhiteboardCandidate:
			case CommandType::DesktopGroupVisibility:
			case CommandType::WorkspaceRootRaise:
			case CommandType::DestroyWhiteboard:
			case CommandType::SetSettingOwnedByDrawpad: return true;
			// 多屏 5：副屏增删、移屏完成后唤醒状态线程，及时向 Draw3 发布新的附属目标集合。
			case CommandType::ReconcileSecondaryCanvases: return true;
			case CommandType::ReconcileSecondaryWhiteboards: return true;
			case CommandType::CaptureEnvironmentSnapshot: return command.environmentSnapshot != nullptr;
			case CommandType::Create: return command.role == WindowRole::Whiteboard || command.workspaceRequest;
			default: return command.workspaceRequest != nullptr;
			}
		}
		// Settings 线程不碰 owner 线程的待通知标记，直接通知；观察者执行标记是 thread_local。
		void NoteWorkspaceProgress(const Command& command)
		{
			if (IsSetting(command.role)) NotifyWorkspaceProgress();
			else workspaceProgressPending_ = true;
		}
		[[nodiscard]] bool TouchesWorkspaceTruth(const Command& command) const noexcept
		{
			if (command.type == CommandType::PrepareWorkspacePolicy || command.type == CommandType::CompleteWorkspacePolicy
				|| command.type == CommandType::DesktopGroupVisibility || command.type == CommandType::HideAll
				|| ((command.type == CommandType::Create || command.type == CommandType::Destroy) && !IsSetting(command.role) && !IsDisplayObserver(command.role)
					&& command.role != WindowRole::Whiteboard)) return true;
			return IsCanvas(command.role)
				&& command.type != CommandType::RefreshTopmost && command.type != CommandType::SetOverlayTopmost
				&& command.type != CommandType::SetOverlayFullscreen
				&& !IsSecondaryCanvasCommand(command.type);
		}
		// 多屏 5：副屏命令只写旁表窗口，不改主画布对、工作区凭据与 UI 候选，也不建立主画布的恢复事务。
		[[nodiscard]] static bool IsSecondaryCanvasCommand(CommandType type) noexcept
		{
			return type == CommandType::ReconcileSecondaryCanvases || type == CommandType::SecondaryCanvasStyle
				|| type == CommandType::SecondaryMagnifierVisibility || type == CommandType::ReconcileSecondaryWhiteboards
				|| type == CommandType::SecondaryMagnifierStep;
		}

		[[nodiscard]] WindowSurfaceState ReadNativeSurface(WindowRole role) const noexcept
		{
			WindowSurfaceState state;
			state.role = role;
			state.hwnd = Handle(role);
			state.generation = records_[RoleIndex(role)].generation.load(std::memory_order_acquire);
			state.presentationRevision = presentationRevisions_[RoleIndex(role)].load(std::memory_order_acquire);
			state.known = !state.hwnd;
			if (state.hwnd && IsWindow(state.hwnd))
			{
				state.known = GetWindowRect(state.hwnd, &state.bounds) != FALSE;
				state.visible = IsWindowVisible(state.hwnd) != FALSE;
				state.iconic = IsIconic(state.hwnd) != FALSE;
			}
			return state;
		}
		void InvalidateNativeSnapshots(bool setting)
		{
			std::scoped_lock lock(surfaceSnapshotsMutex_);
			for (std::size_t i = 0; i < RoleCount; ++i)
				if (IsSetting(static_cast<WindowRole>(i)) == setting) surfaceSnapshots_[i].known = false;
		}
		void PublishNativeSnapshots(bool setting)
		{
			std::array<WindowSurfaceState, RoleCount> actual{};
			for (std::size_t i = 0; i < RoleCount; ++i)
				if (IsSetting(static_cast<WindowRole>(i)) == setting) actual[i] = ReadNativeSurface(static_cast<WindowRole>(i));
			std::scoped_lock lock(surfaceSnapshotsMutex_);
			for (std::size_t i = 0; i < RoleCount; ++i)
				if (IsSetting(static_cast<WindowRole>(i)) == setting) surfaceSnapshots_[i] = actual[i];
		}
		void PublishCandidateSnapshots(const WindowCandidate& candidate, bool invalidating = false)
		{
			std::array<WindowSurfaceState, 2> actual{};
			if (!invalidating)
				for (std::size_t i = 0; i < candidate.count; ++i) actual[i] = ReadNativeSurface(candidate.targets[i].role);
			std::scoped_lock lock(surfaceSnapshotsMutex_);
			for (std::size_t i = 0; i < candidate.count; ++i)
				if (invalidating) surfaceSnapshots_[RoleIndex(candidate.targets[i].role)].known = false;
				else surfaceSnapshots_[RoleIndex(candidate.targets[i].role)] = actual[i];
		}
		void PublishCandidateReceipt(const CandidateRetirement& retirement)
		{
			const auto& work = retirement.work;
			const auto& candidate = work.candidate.value;
			WindowCandidateReceipt receipt;
			receipt.revision = work.revision;
			receipt.frameSerial = candidate.frameSerial;
			receipt.workspaceRevision = candidate.workspaceRevision;
			receipt.phase = static_cast<CommandPhase>(retirement.completion->Phase());
			receipt.count = candidate.count;
			receipt.error = retirement.completion->NativeError() ? retirement.completion->NativeError() : retirement.error;
			receipt.rollbackError = retirement.completion->RollbackError();
			for (std::size_t i = 0; i < candidate.count; ++i) receipt.actual[i] = ReadNativeSurface(candidate.targets[i].role);
			if (receipt.phase == CommandPhase::Committed && candidateMailbox_.Current(work))
				receipt.completedMask = (1u << candidate.count) - 1u;
			else if (receipt.phase == CommandPhase::Committed) receipt.phase = CommandPhase::Cancelled;
			if (work.candidate.measured)
			{
				const auto completedAt = std::chrono::steady_clock::now();
				receipt.completedTicks = completedAt.time_since_epoch().count();
				receipt.latencyMicroseconds = std::chrono::duration<double, std::micro>(completedAt - work.candidate.submittedAt).count();
			}
			(void)candidateMailbox_.Complete(work, receipt);
		}
		void RefreshCandidateRetirements()
		{
			for (auto& retirement : candidateRetirements_)
				if (retirement && retirement->completion->Phase() != Detail::CommandPhase::Executing)
				{ PublishCandidateReceipt(*retirement); retirement.reset(); }
		}
		void DrainCandidates()
		{
			RefreshCandidateRetirements();
			candidateLeaseBlocked_ = 0;
			candidateLeaseDeadline_.reset();
			// 每次泵最多消费各固定槽一次；持续输入不能饿死 Win32 消息。
			for (std::size_t slot = 0; slot < RoleCount; ++slot)
			{
				if (candidateRetirements_[slot]) continue;
				auto work = candidateMailbox_.Take(slot);
				if (!work) continue;
				Command command;
				command.type = CommandType::ApplyCandidate;
				command.role = work->candidate.value.targets[0].role;
				command.candidate = *work;
				command.deadline = work->candidate.submittedAt + std::chrono::milliseconds(1500);
				const auto leaseMask = CommandPresentationMask(command);
				auto lease = leaseMask ? AcquirePresentationLeaseMask(leaseMask) : SurfacePresentationLease{};
				if (leaseMask && !lease && CandidateIdentityCurrent(*work) && !Detail::CommandExpired(command.deadline)
					&& candidateMailbox_.Defer(*work))
				{
					if (!candidateLeaseDeadline_ || *command.deadline < *candidateLeaseDeadline_) candidateLeaseDeadline_ = command.deadline;
					candidateLeaseBlocked_ |= std::uint64_t{1} << slot;
					continue;
				}
				try { command.completion = std::make_shared<Detail::CommandCompletion>(command.deadline); }
				catch (...)
				{
					// 接纳后尚未触及 HWND 的分配失败也必须有终态，不能逃出 owner 消息循环。
					WindowCandidateReceipt rejected;
					rejected.revision = work->revision;
					rejected.frameSerial = work->candidate.value.frameSerial;
					rejected.workspaceRevision = work->candidate.value.workspaceRevision;
					rejected.phase = CommandPhase::Rejected;
					rejected.count = work->candidate.value.count;
					rejected.error = ERROR_NOT_ENOUGH_MEMORY;
					for (std::size_t i = 0; i < rejected.count; ++i) rejected.actual[i] = ReadNativeSurface(work->candidate.value.targets[i].role);
					(void)candidateMailbox_.Complete(*work, rejected);
					continue;
				}
				if (work->candidate.measured)
				{
					candidatesExecuted_.fetch_add(1, std::memory_order_relaxed);
					if (!candidateMailbox_.Current(*work)) candidatesStale_.fetch_add(1, std::memory_order_relaxed);
				}
				candidateRetirements_[slot].emplace(CandidateRetirement{ *work, command.completion, ERROR_SUCCESS, std::move(lease) });
				SetLastError(ERROR_SUCCESS);
				const bool success = ExecuteTracked(command, {}, static_cast<bool>(candidateRetirements_[slot]->lease));
				candidateRetirements_[slot]->error = success ? ERROR_SUCCESS : (GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
				if (command.completion->Phase() != Detail::CommandPhase::Executing)
				{ PublishCandidateReceipt(*candidateRetirements_[slot]); candidateRetirements_[slot].reset(); }
			}
		}

		void DrainNativeEvents()
		{
			const auto now = std::chrono::steady_clock::now();
			const auto previousRetry = nativeEventRetryAt_;
			nativeEventRetryAt_.reset();
			const auto retryAt = [&](std::chrono::steady_clock::time_point value)
			{ if (!nativeEventRetryAt_ || value < *nativeEventRetryAt_) nativeEventRetryAt_ = value; };
			const auto drain = [&](NativeEventMailbox& mailbox, std::optional<NativeEventMailbox::Work>& pending, unsigned kind)
			{
				const auto latest = mailbox.Take();
				if (latest) pending = latest;
				if (!pending) return;
				Command command; command.type = kind == 1 ? CommandType::PromotePpt : CommandType::RefreshTopmost;
				command.role = kind == 1 ? pending->payload.role : WindowRole::Bar;
				command.identityRole = pending->payload.role; command.identityWindow = pending->payload.hwnd;
				command.identityGeneration = pending->payload.generation;
				command.deadline = pending->payload.deadline; command.nativeEventKind = kind;
				command.nativeEventRevision = pending->revision; command.notifyTopmost = kind == 2;
				command.trigger = pending->payload.trigger;
				if (!mailbox.Current(pending->revision) || now >= pending->payload.deadline)
				{
					// 只有真正过期的刷新才记“未执行”；被新请求取代的由新请求执行。此处不触碰窗口。
					if (command.notifyTopmost && now >= pending->payload.deadline)
						RecordRootRaiseSkipped(command.trigger, Detail::RootRaiseState::Stale);
					pending.reset();
					return;
				}
				if (!latest && previousRetry && now < *previousRetry) { retryAt(*previousRetry); return; }
				try
				{
					command.completion = std::make_shared<Detail::CommandCompletion>(command.deadline);
					if (ExecuteTracked(command)) { pending.reset(); return; }
				}
				catch (...) {} // 尚未接触 HWND 的资源失败保留原期限，不在 UI 线程重试窗口政策。
				if (!mailbox.Current(pending->revision)) { pending.reset(); return; }
				retryAt((std::min)(pending->payload.deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(250)));
			};
			drain(promoteEvents_, pendingPromote_, 1);
			drain(refreshEvents_, pendingRefresh_, 2);
		}

		void DrainCommands(CommandQueue& queue)
		{
			if (&queue == &overlayCommands_) leaseDeferredDeadline_.reset();
			std::deque<Command> commands;
			{
				std::scoped_lock lock(queue.mutex);
				commands.swap(queue.commands);
			}
			for (auto& command : commands)
			{
				const auto mask = CommandPresentationMask(command);
				auto lease = mask ? AcquirePresentationLeaseMask(mask) : SurfacePresentationLease{};
				if (mask && !lease && CommandCurrent(command))
				{
					if (command.deadline && (!leaseDeferredDeadline_ || *command.deadline < *leaseDeferredDeadline_)) leaseDeferredDeadline_ = command.deadline;
					try { std::scoped_lock lock(queue.mutex); queue.commands.push_back(std::move(command)); }
					catch (...) { if (command.completion) { command.completion->Cancel(); command.completion->Retired(); } }
					continue;
				}
				(void)ExecuteTracked(command, std::move(lease));
			}
		}

		static constexpr std::array GroupRoles{ WindowRole::MagnifierHost,
			WindowRole::DrawpadPresentation, WindowRole::Drawpad, WindowRole::PptBottomLeft,
			WindowRole::PptBottomRight, WindowRole::PptMiddleLeft, WindowRole::PptMiddleRight, WindowRole::Bar };
		struct GroupIdentity
		{
			std::array<HWND, GroupRoles.size()> windows{};
			std::array<std::uint64_t, GroupRoles.size()> generations{};
		};

		[[nodiscard]] GroupIdentity CaptureGroupIdentity() const noexcept
		{
			GroupIdentity identity;
			for (std::size_t i = 0; i < GroupRoles.size(); ++i)
			{
				identity.windows[i] = Handle(GroupRoles[i]);
				identity.generations[i] = records_[RoleIndex(GroupRoles[i])].generation.load(std::memory_order_acquire);
			}
			return identity;
		}

		[[nodiscard]] bool GroupIdentityCurrent(const GroupIdentity& identity) const noexcept
		{
			for (std::size_t i = 0; i < GroupRoles.size(); ++i)
				if (identity.windows[i] != Handle(GroupRoles[i]) || (identity.windows[i] &&
					(identity.generations[i] != records_[RoleIndex(GroupRoles[i])].generation.load(std::memory_order_acquire)
						|| !IsWindow(identity.windows[i])))) return false;
			return true;
		}

		[[nodiscard]] bool IndependentWhiteboardShown() const noexcept
		{
			if (!Handle(WindowRole::Whiteboard)) return false;
			const auto& board = *whiteboardNative_;
			return board.machine.Current() == WhiteboardWindowState::Shown || (board.transaction &&
				((board.priorVisible && !board.priorIconic) || (board.target == WhiteboardWindowState::Shown && board.applied)));
		}

		[[nodiscard]] Detail::RootRaiseEnvironment CurrentRootRaiseEnvironment() const noexcept
		{
			using Environment = Detail::RootRaiseEnvironment;
			// 独立白板提交后，即使失去前台也不能再抬桌面根。
			if (IndependentWhiteboardShown())
				return Environment::Whiteboard;
			const auto& drawpad = records_[RoleIndex(WindowRole::Drawpad)].activeSpec;
			if (!drawpad || !drawpad->pptPresentationActive) return Environment::Overlay;
			return drawpad->pptPresentationActive() ? Environment::Ppt : Environment::Desktop;
		}

		void ReadEnvironmentWindowSurfaces(EnvironmentWindowSnapshot& snapshot) const noexcept
		{
			// 只采集本进程窗口。外部放映 HWND 不属于可回滚的显隐集合。
			const auto capture = [&](WindowRole role)
			{
				auto& surface = snapshot.surfaces[RoleIndex(role)];
				surface.role = role;
				surface.hwnd = Handle(role);
				surface.generation = WindowGeneration(role);
				surface.known = surface.hwnd != nullptr;
				surface.visible = surface.hwnd && IsWindowVisible(surface.hwnd);
				surface.iconic = surface.hwnd && IsIconic(surface.hwnd);
				if (surface.hwnd) GetWindowRect(surface.hwnd, &surface.bounds);
			};
			for (const auto role : GroupRoles) capture(role);
			capture(WindowRole::Setting);
			capture(WindowRole::Whiteboard);
			const HWND setting = snapshot.surfaces[RoleIndex(WindowRole::Setting)].hwnd;
			snapshot.settingOwner = setting ? GetWindow(setting, GW_OWNER) : nullptr;
		}

		[[nodiscard]] WhiteboardWindowState CurrentWhiteboardLogState() const noexcept
		{
			return Handle(WindowRole::Whiteboard) ? whiteboardNative_->machine.Current() : WhiteboardWindowState::Closed;
		}

		void ReadEnvironmentWindowSnapshot(EnvironmentWindowSnapshot& snapshot) const
		{
			ReadEnvironmentWindowSurfaces(snapshot);
			const auto& board = snapshot.surfaces[RoleIndex(WindowRole::Whiteboard)];
			snapshot.whiteboardState = CurrentWhiteboardLogState();
			snapshot.whiteboardFullscreen = board.visible && !board.iconic && snapshot.whiteboardState == WhiteboardWindowState::Shown;
		}

	public:
		void LogWhiteboardEvent(std::string_view event, std::uint64_t tx, std::string_view result,
			SettingOwnerEnvironment from, SettingOwnerEnvironment to, WhiteboardWindowState state,
			const EnvironmentWindowSnapshot* before, std::int64_t elapsedMs, bool ownerThread = false) const noexcept
		{
			if (!Log::Enabled(Log::Level::Info)) return;
			const DWORD savedError = GetLastError();
			try
			{
				constexpr std::array<std::string_view, RoleCount> roles{
					"MagnifierHost", "MagnifierChild", "DrawpadPresentation", "Drawpad", "PptBottomLeft",
					"PptBottomRight", "PptMiddleLeft", "PptMiddleRight", "Bar", "Setting", "DisplayObserver", "Whiteboard"
				};
				constexpr std::array states{ "closed", "opening", "shown", "minimized", "restoring", "closing" };
				constexpr std::array environments{ "desktop", "ppt", "whiteboard" };
				EnvironmentWindowSnapshot after;
				ReadEnvironmentWindowSurfaces(after);
				std::string shown, hidden;
				std::string_view settingOwner;
				const auto append = [](std::string& list, std::string_view role)
				{
					if (!list.empty()) list += ',';
					list += role;
				};
				for (std::size_t i = 0; i < roles.size(); ++i)
				{
					const auto& current = after.surfaces[i];
					if (current.hwnd && current.hwnd == after.settingOwner) settingOwner = roles[i];
					if (!before) continue;
					const auto& old = before->surfaces[i];
					// 最小化仍具有 WS_VISIBLE，但画布已退场；换窗时同一角色可同时入场和退场。
					const bool wasShown = old.visible && !old.iconic;
					const bool isShown = current.visible && !current.iconic;
					const bool replaced = old.generation != current.generation;
					if (isShown && (!wasShown || replaced)) append(shown, roles[i]);
					if (wasShown && (!isShown || replaced)) append(hidden, roles[i]);
				}
				const auto& board = after.surfaces[RoleIndex(WindowRole::Whiteboard)];
				const bool taskbar = board.visible && (GetWindowLongPtrW(board.hwnd, GWL_EXSTYLE) & WS_EX_APPWINDOW);
				// Shell 异步应用发布的全屏意图，事件日志读取结算时的窗口策略。
				const bool boardShown = state == WhiteboardWindowState::Shown || (event == "create" && from == SettingOwnerEnvironment::Whiteboard);
				const bool fullscreen = boardShown && board.visible && !board.iconic;
				const auto line = Detail::FormatWhiteboardWindowEvent({
					event, tx, states[static_cast<std::size_t>(state)], result, environments[static_cast<std::size_t>(from)],
					environments[static_cast<std::size_t>(to)], shown, hidden, taskbar, fullscreen, settingOwner, elapsedMs });
				if (ownerThread) Log::TryFormat(Log::Level::Info, Log::Module::Window, "{}", line);
				else Log::Info(Log::Module::Window, "{}", line);
			}
			catch (...) { Log::RecordDropped(Log::Level::Info); }
			SetLastError(savedError);
		}

	private:
		using WhiteboardLogClock = std::chrono::steady_clock;
		void LogWhiteboardLifecycle(std::string_view event, WhiteboardWindowLogContext log, DWORD error,
			WhiteboardLogClock::time_point started, const EnvironmentWindowSnapshot* before, WhiteboardWindowState state) noexcept
		{
			const DWORD savedError = GetLastError();
			auto& failed = event == "create" ? whiteboardCreateFailed_ : whiteboardDestroyFailed_;
			const auto edge = Detail::RecordFailureEdge(failed, error != ERROR_SUCCESS);
			if (edge != Detail::FailureEdge::None)
				Log::TryFormat(error ? Log::Level::Warn : Log::Level::Info, Log::Module::Window,
					"[WhiteboardWindow] operation={} tx={} result={} error={}",
					event, log.tx, error ? "failed" : "recovered", error);
			if (error) { SetLastError(savedError); return; }
			if (!log.tx)
			{
				const auto environment = CurrentRootRaiseEnvironment();
				log.environment = environment == Detail::RootRaiseEnvironment::Whiteboard ? SettingOwnerEnvironment::Whiteboard
					: environment == Detail::RootRaiseEnvironment::Ppt ? SettingOwnerEnvironment::Presentation : SettingOwnerEnvironment::Desktop;
			}
			LogWhiteboardEvent(event, log.tx, "committed", log.environment,
				log.environment, state, before,
				std::chrono::duration_cast<std::chrono::milliseconds>(WhiteboardLogClock::now() - started).count(), true);
			SetLastError(savedError);
		}

		[[nodiscard]] WindowDiagnosticSnapshot ReadDiagnosticSnapshot() const
		{
			const auto readWindow = [this](WindowRole role)
			{
				WindowDiagnosticEntry window;
				window.hwnd = Handle(role);
				window.generation = WindowGeneration(role);
				if (window.hwnd)
				{
					window.owner = GetWindow(window.hwnd, GW_OWNER);
					window.visible = IsWindowVisible(window.hwnd) != FALSE;
					window.iconic = IsIconic(window.hwnd) != FALSE;
					window.topmost = (GetWindowLongPtrW(window.hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
					(void)GetWindowRect(window.hwnd, &window.bounds);
				}
				return window;
			};
			const auto readTarget = [](HWND hwnd)
			{
				WindowDiagnosticTarget target;
				target.hwnd = hwnd;
				if (hwnd)
				{
					wchar_t className[256]{};
					const int size = GetClassNameW(hwnd, className, 256);
					target.className.assign(className, static_cast<std::size_t>(size));
					(void)GetWindowThreadProcessId(hwnd, &target.processId);
				}
				return target;
			};

			WindowDiagnosticSnapshot snapshot;
			snapshot.lastRootRaise = lastRootRaise_;
			snapshot.root = readWindow(OverlayRootRole());
			snapshot.bar = readWindow(WindowRole::Bar);
			snapshot.drawpad = readWindow(WindowRole::Drawpad);
			snapshot.drawpadPresentation = readWindow(WindowRole::DrawpadPresentation);
			snapshot.whiteboard = readWindow(WindowRole::Whiteboard);
			snapshot.magnifierHost = readWindow(WindowRole::MagnifierHost);
			snapshot.foreground = readTarget(GetForegroundWindow());
			snapshot.foregroundIsCurrentProcess = snapshot.foreground.processId == GetCurrentProcessId();
			snapshot.cursorPositionValid = GetCursorPos(&snapshot.cursor) != FALSE;
			if (snapshot.cursorPositionValid)
				snapshot.hit = readTarget(WindowFromPoint(snapshot.cursor));
			if (snapshot.hit.hwnd)
				snapshot.hitRootOwner = GetAncestor(snapshot.hit.hwnd, GA_ROOTOWNER);

			using Environment = Detail::RootRaiseEnvironment;
			const auto environment = CurrentRootRaiseEnvironment();
			snapshot.environment = environment == Environment::Whiteboard ? "whiteboard"
				: environment == Environment::Ppt ? "ppt"
				: environment == Environment::Desktop ? "desktop" : "overlay";
			snapshot.overlayTopmost = OverlayTopmost();
			snapshot.whiteboardMode = WhiteboardWindowMode();
			snapshot.minimized = WhiteboardWindowMinimized();
			return snapshot;
		}

		[[nodiscard]] Detail::RootRaiseOutcome RaiseEnvironmentRoot(
			Detail::RootRaiseEnvironment environment, RootRaiseTrigger trigger,
			std::optional<std::uint64_t> txId = {}, const Command* command = nullptr)
		{
			using namespace Detail;
			const auto role = OverlayRootRole();
			const HWND root = Handle(role);
			const auto generation = root ? records_[RoleIndex(role)].generation.load(std::memory_order_acquire) : 0;
			const HWND band = RootRaiseBand(environment, OverlayTopmost());

			RootRaiseOutcome outcome{RootRaiseState::Executed, ERROR_SUCCESS, root};
			if (topmostRefreshSuspended_.load(std::memory_order_acquire))
				outcome.state = RootRaiseState::Suspended;
			else if (environment == RootRaiseEnvironment::Inactive || environment == RootRaiseEnvironment::Whiteboard)
				outcome.state = RootRaiseState::EnvironmentInactive;
			else if (!root)
				outcome.state = RootRaiseState::NoRoot;
			else if (command && (CommandExpired(command->deadline) || !CommandCurrent(*command)))
				outcome.state = RootRaiseState::Stale;
			else
			{
				// 只抬根，保留 Win32 对 owned 窗口的联动。错误码在窗口线程立即锁存。
				const bool bandChanged = ((GetWindowLongPtrW(root, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0)
					!= (band == HWND_TOPMOST);
				SetLastError(0);
				BOOL executed = SetWindowPos(root, band,
					0, 0, 0, 0, RootRaiseFlags);
				DWORD error = GetLastError();
				// 带切换或 Setting 刚改挂时对根补一次相同调用，让系统规整 owned 窗口顺序；
				// 仍只作用于根，不逐窗抬升、不读回层级（原因见 RootRaiseNeedsSettle）。
				if (executed && RootRaiseNeedsSettle(bandChanged, trigger == RootRaiseTrigger::Setting))
				{
					SetLastError(0);
					executed = SetWindowPos(root, band, 0, 0, 0, 0, RootRaiseFlags);
					error = GetLastError();
				}
				if (!executed) outcome = {RootRaiseState::Failed, error, root};
				else PlaceSecondaryCanvases();
			}
			RecordRootRaise(role, environment, trigger, generation, band, txId, outcome);
			return outcome;
		}

		void RecordRootRaise(WindowRole role, Detail::RootRaiseEnvironment environment,
			RootRaiseTrigger trigger, std::uint64_t generation, HWND band,
			std::optional<std::uint64_t> txId, Detail::RootRaiseOutcome outcome) noexcept
		{
			using namespace Detail;
			const auto triggerIndex = static_cast<std::size_t>(trigger);
			constexpr std::array triggerNames{ "Startup", "StartupRebuild", "FirstFrame", "Periodic",
				"PptEnter", "PptExit", "FreezeEnable", "Workspace", "Setting", "Recovery", "Diagnostic" };
			static_assert(triggerNames.size() == static_cast<std::size_t>(RootRaiseTrigger::Count));
			// 成功的重复调用不会产生边沿日志，快照仍须记录这次实际结果。
			constexpr std::array stateNames{ "Suspended", "NoRoot", "Stale", "EnvironmentInactive", "Executed", "Failed" };
			static_assert(stateNames.size() == static_cast<std::size_t>(RootRaiseState::Failed) + 1);
			lastRootRaise_ = { stateNames[static_cast<std::size_t>(outcome.state)], triggerNames[triggerIndex], band };
			const auto edge = RecordRootRaiseEdge(rootRaiseEdges_[RoleIndex(role)][triggerIndex], outcome);
			if (edge == RootRaiseEdge::None) return;

			constexpr std::array rootNames{ "MagnifierHost", "MagnifierChild",
				"DrawpadPresentation", "Drawpad", "PptBottomLeft", "PptBottomRight", "PptMiddleLeft",
				"PptMiddleRight", "Bar", "Setting", "DisplayObserver", "Whiteboard", "none" };
			static_assert(rootNames.size() == RoleCount + 1);
			const char* env = environment == RootRaiseEnvironment::Whiteboard ? "whiteboard"
				: environment == RootRaiseEnvironment::Ppt ? "ppt"
				: environment == RootRaiseEnvironment::Desktop ? "desktop" : "overlay";
			const auto level = edge == RootRaiseEdge::Failed ? Log::Level::Warn
				: edge == RootRaiseEdge::Recovered ? Log::Level::Info : Log::Level::Debug;
			const char* result = edge == RootRaiseEdge::Failed ? "failed"
				: edge == RootRaiseEdge::Recovered ? "recovered" : "not-executed";
			const char* reason = outcome.state == RootRaiseState::Suspended ? "suspended"
				: outcome.state == RootRaiseState::NoRoot ? "no-root"
				: outcome.state == RootRaiseState::Stale ? "stale"
				: outcome.state == RootRaiseState::EnvironmentInactive ? "environment-inactive" : "none";
			Log::TryFormat(level, Log::Module::Window,
				"[WindowTopmost] result={} error={} env={} rootRole={} hwnd=0x{:X} generation={} trigger={} after={} flags=0x{:X} tx={} reason={}",
				result, outcome.error, env, rootNames[RoleIndex(role)], reinterpret_cast<UINT_PTR>(outcome.root),
				generation, triggerNames[triggerIndex], band == HWND_TOPMOST ? "TOPMOST" : "NOTOPMOST", RootRaiseFlags, txId.value_or(0), reason);
		}

		// 未进入原语就被丢弃的请求（例如异步刷新已过期）只记边沿日志，不调用 SetWindowPos。
		void RecordRootRaiseSkipped(RootRaiseTrigger trigger, Detail::RootRaiseState state) noexcept
		{
			const auto environment = CurrentRootRaiseEnvironment();
			const auto role = OverlayRootRole();
			const HWND root = Handle(role);
			const auto generation = root ? records_[RoleIndex(role)].generation.load(std::memory_order_acquire) : 0;
			RecordRootRaise(role, environment, trigger, generation,
				Detail::RootRaiseBand(environment, OverlayTopmost()), {}, {state, ERROR_SUCCESS, root});
		}

		[[nodiscard]] static bool RootRaiseSucceeded(Detail::RootRaiseOutcome outcome) noexcept
		{
			using State = Detail::RootRaiseState;
			if (outcome.state == State::Executed || outcome.state == State::Suspended ||
				outcome.state == State::EnvironmentInactive) return true;
			SetLastError(outcome.state == State::Failed ? outcome.error
				: outcome.state == State::NoRoot ? ERROR_INVALID_WINDOW_HANDLE : ERROR_CANCELLED);
			return false;
		}

		[[nodiscard]] bool RefreshOverlayGroup(RootRaiseTrigger trigger, const Command* command = nullptr)
		{
			const auto outcome = RaiseEnvironmentRoot(CurrentRootRaiseEnvironment(), trigger, {}, command);
			if (outcome.state != Detail::RootRaiseState::Executed) return RootRaiseSucceeded(outcome);
			return !command || CommandCurrent(*command);
		}

		[[nodiscard]] bool PlacePptBelowBar(HWND ppt)
		{
			if (topmostRefreshSuspended_.load(std::memory_order_acquire)) return true;
			const HWND bar = Handle(WindowRole::Bar);
			if (!bar)
			{
				SetLastError(ERROR_INVALID_WINDOW_HANDLE);
				return false;
			}
			return SetWindowPos(ppt, bar, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
		}

		[[nodiscard]] static bool ReadCanvasRegion(HWND hwnd, Detail::CanvasRegion& region) noexcept
		{
			region.Reset(CreateRectRgn(0, 0, 0, 0));
			if (!region.Get()) return false;
			// GetWindowRgn 对“未设 region”也返回 ERROR；空 region 的返回值是 NULLREGION。
			if (GetWindowRgn(hwnd, region.Get()) == ERROR) region.Reset();
			return true;
		}

		[[nodiscard]] static bool SetCanvasRegion(HWND hwnd, HRGN source) noexcept
		{
			Detail::CanvasRegion copy;
			if (!Detail::CopyCanvasRegion(source, copy)) return false;
			if (!SetWindowRgn(hwnd, copy.Get(), TRUE)) return false;
			// USER32 成功后接管 HRGN，快照仍由本方持有，回滚时另复制一份。
			(void)copy.Release();
			Detail::CanvasRegion actual;
			return ReadCanvasRegion(hwnd, actual) && (source
				? actual.Get() && EqualRgn(source, actual.Get())
				: !actual.Get());
		}

		[[nodiscard]] static bool SetCanvasNonRude(HWND hwnd, HANDLE value) noexcept
		{
			if (GetPropW(hwnd, Detail::CanvasNonRudeProperty) == value) return true;
			if (value)
			{
				if (!SetPropW(hwnd, Detail::CanvasNonRudeProperty, value)) return false;
			}
			else (void)RemovePropW(hwnd, Detail::CanvasNonRudeProperty);
			return GetPropW(hwnd, Detail::CanvasNonRudeProperty) == value;
		}

		static void CleanupCanvasPolicy(WindowRecord& record) noexcept
		{
			auto& policy = record.canvasPolicy;
			const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
			if (policy.initialized && hwnd && IsWindow(hwnd)
				&& policy.originalNonRude != reinterpret_cast<HANDLE>(TRUE)
				&& GetPropW(hwnd, Detail::CanvasNonRudeProperty) == reinterpret_cast<HANDLE>(TRUE))
				(void)SetCanvasNonRude(hwnd, policy.originalNonRude);
			policy = {};
		}

		[[nodiscard]] bool EnsureCanvasPolicy(bool force = false,
			WindowRecord* only = nullptr, std::function<bool()> stillCurrent = {}) noexcept
		{
			if (stillCurrent && !stillCurrent()) return false;
			if (canvasPolicyApplying_) return false;
			struct ApplyingGuard
			{
				bool& active;
				explicit ApplyingGuard(bool& value) noexcept : active(value) { active = true; }
				~ApplyingGuard() { active = false; }
			} applying(canvasPolicyApplying_);
			force |= canvasPolicyDirty_;
			// SetBounds 的调用者不一定会重发；失败由本 owner 的既有消息循环收敛。
			canvasPolicyRetry_ = true;
			canvasPolicyRetryAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
			struct Snapshot
			{
				Detail::CanvasRegion region;
				HANDLE property = nullptr;
				bool visible = false;
				bool iconic = false;
			};
			struct Operations
			{
				Impl& owner;
				std::function<bool()> current;
				bool Current() const { return !current || current(); }
				std::array<WindowRecord*, 2> records{};
				std::array<Detail::CanvasPolicyKey, 2> keys{};
				std::array<Snapshot, 2> snapshots{};
				DWORD error = ERROR_SUCCESS;

				bool Checked(bool result) noexcept
				{
					if (!result && error == ERROR_SUCCESS)
					{
						error = GetLastError();
						if (error == ERROR_SUCCESS) error = ERROR_GEN_FAILURE;
					}
					return result;
				}
				bool Capture(std::size_t i) noexcept
				{
					if (!Current()) return false;
					const HWND hwnd = keys[i].hwnd;
					const auto& policy = records[i]->canvasPolicy;
					auto& snapshot = snapshots[i];
					snapshot.property = GetPropW(hwnd, Detail::CanvasNonRudeProperty);
					snapshot.visible = policy.recoveryVisible.value_or(IsWindowVisible(hwnd) != FALSE);
					snapshot.iconic = policy.recoveryVisible ? policy.recoveryIconic : IsIconic(hwnd) != FALSE;
					return Checked(ReadCanvasRegion(hwnd, snapshot.region));
				}
				bool Hide(std::size_t i) noexcept
				{
					if (!Current()) return false;
					ShowWindow(keys[i].hwnd, SW_HIDE);
					return Checked(!IsWindowVisible(keys[i].hwnd));
				}
				bool Apply(std::size_t i) noexcept
				{
					if (!Current()) return false;
					const auto& policy = records[i]->canvasPolicy;
					Detail::CanvasRegion region;
					return Checked(Detail::BuildCanvasRegion(keys[i], policy.originalRegion.Get(), region)
						&& SetCanvasNonRude(keys[i].hwnd,
							Detail::CanvasNonRudeValue(keys[i].keepNonFullscreen, policy.originalNonRude))
						&& Current() && SetCanvasRegion(keys[i].hwnd, region.Get()));
				}
				bool ApplyScene() const { return Current(); }
				bool RollbackScene() const { return Current(); }
				bool Restore(std::size_t i) noexcept
				{
					if (!Current()) return false;
					const bool property = SetCanvasNonRude(keys[i].hwnd, snapshots[i].property);
					const bool region = Current() && SetCanvasRegion(keys[i].hwnd, snapshots[i].region.Get());
					return Checked(property && region);
				}
				bool RestoreVisibility(std::size_t i) noexcept
				{
					if (!Current()) return false;
					const bool visible = snapshots[i].visible
						&& !owner.shutdownRequested_.load(std::memory_order_acquire)
						&& !owner.SafetyHidden(keys[i].hwnd) && !owner.WhiteboardWindowMode();
					ShowWindow(keys[i].hwnd, visible
						? (snapshots[i].iconic ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE) : SW_HIDE);
					return Checked((IsWindowVisible(keys[i].hwnd) != FALSE) == visible);
				}
			} operations{ *this, stillCurrent };

			const auto failClosed = [this, &stillCurrent](DWORD error) noexcept
			{
				if (stillCurrent && !stillCurrent()) return false;
				// 查询失败时无法证明旧 region 仍适用；成对隐藏并保留显隐意图供 owner 重试。
				for (const auto role : { WindowRole::DrawpadPresentation, WindowRole::Drawpad })
				{
					auto& record = records_[RoleIndex(role)];
					const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
					if (!hwnd || !IsWindow(hwnd)) continue;
					auto& policy = record.canvasPolicy;
					if (!policy.recoveryVisible)
					{
						policy.recoveryVisible = IsWindowVisible(hwnd) != FALSE;
						policy.recoveryIconic = IsIconic(hwnd) != FALSE;
					}
					policy.applied.reset();
				}
				for (const auto role : { WindowRole::DrawpadPresentation, WindowRole::Drawpad })
					if (const HWND hwnd = Handle(role); hwnd && IsWindow(hwnd)) ShowWindow(hwnd, SW_HIDE);
				SetLastError(error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
				return false;
			};
			std::size_t count = 0;
			bool changed = force;
			bool geometryChanged = false;
			for (const auto role : { WindowRole::DrawpadPresentation, WindowRole::Drawpad })
			{
				if (stillCurrent && !stillCurrent()) return false;
				auto& record = records_[RoleIndex(role)];
				if (only && only != &record) continue;
				const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
				if (!hwnd) continue;
				if (!record.canvasPolicy.initialized || !IsWindow(hwnd))
					return failClosed(ERROR_INVALID_WINDOW_HANDLE);
				Detail::CanvasPolicyKey key{ .hwnd = hwnd, .whiteboard = false,
					.keepNonFullscreen = Detail::ResolveCanvasKeepNonFullscreen(false,
						role == WindowRole::DrawpadPresentation, drawpadNonFullscreen_.load(std::memory_order_acquire)
						|| drawpadSelectionNonFullscreen_.load(std::memory_order_acquire)) };
				MONITORINFO monitor{ sizeof(monitor) };
				if (!GetWindowRect(hwnd, &key.bounds)
					|| !GetMonitorInfoW(MonitorFromRect(&key.bounds, MONITOR_DEFAULTTONEAREST), &monitor))
					return failClosed(GetLastError());
				key.monitor = monitor.rcMonitor;
				operations.records[count] = &record;
				operations.snapshots[count].visible = record.canvasPolicy.recoveryVisible.value_or(
					IsWindowVisible(hwnd) != FALSE);
				operations.snapshots[count].iconic = record.canvasPolicy.recoveryVisible
					? record.canvasPolicy.recoveryIconic : IsIconic(hwnd) != FALSE;
				operations.keys[count++] = key;
				changed |= Detail::CanvasPolicyNeedsUpdate(record.canvasPolicy.applied, key);
				// 故障隐藏后 applied 已清除，后续再失败也不能揭开旧 region。
				geometryChanged |= record.canvasPolicy.recoveryVisible.has_value();
				if (record.canvasPolicy.applied)
					geometryChanged |= !EqualRect(&record.canvasPolicy.applied->bounds, &key.bounds)
						|| !EqualRect(&record.canvasPolicy.applied->monitor, &key.monitor);
			}
			if (!changed)
			{
				canvasPolicyRetry_ = false;
				return true;
			}
			// 只有全屏意图变化（非全屏开关、ULW 单窗口选择态）时原位改 region/NonRude，
			// 不走下方先双窗隐藏的事务，避免切换闪烁；任一步失败再回退到完整事务。
			if (!geometryChanged && !force)
			{
				bool inPlace = true;
				for (std::size_t i = 0; inPlace && i < count; ++i)
				{
					const auto& applied = operations.records[i]->canvasPolicy.applied;
					inPlace = !Detail::CanvasPolicyNeedsUpdate(applied, operations.keys[i])
						|| Detail::CanvasPolicyDiffersOnlyInFullscreen(applied, operations.keys[i]);
				}
				bool appliedInPlace = inPlace;
				for (std::size_t i = 0; appliedInPlace && i < count; ++i)
				{
					auto& policy = operations.records[i]->canvasPolicy;
					if (!Detail::CanvasPolicyNeedsUpdate(policy.applied, operations.keys[i])) continue;
					if (!operations.Capture(i)) appliedInPlace = false;
					else if (operations.Apply(i)) policy.applied = operations.keys[i];
					else
					{
						// 属性与区域可能只改了一半；回滚也失败时旧状态不可信：清空 applied，并按“几何已变”走完整事务，
						// 失败时保持隐藏与原显隐意图并重试，不能把半应用状态当回滚基线重新显示。
						if (!operations.Restore(i))
						{
							policy.applied.reset();
							geometryChanged = true;
						}
						appliedInPlace = false;
					}
				}
				if (appliedInPlace)
				{
					canvasPolicyRetry_ = false;
					SetLastError(ERROR_SUCCESS);
					return true;
				}
				operations.error = ERROR_SUCCESS;
			}
			// 已有 dirty 时旧样式同样不可信，回滚期间也不能短暂揭开画布。
			const auto result = Detail::ApplyCanvasPairTransaction(count, operations,
				!geometryChanged && !canvasPolicyDirty_);
			const auto completion = Detail::ResolveCanvasPolicyCompletion(
				result, geometryChanged, canvasPolicyDirty_);
			for (std::size_t i = 0; i < count; ++i)
			{
				auto& policy = operations.records[i]->canvasPolicy;
				completion.UpdateApplied(policy.applied, operations.keys[i]);
				if (result.succeeded) policy.recoveryVisible.reset();
				else if (completion.retry)
				{
					// 旧区域或样式不可信；回滚不揭开画布，重试成功后再恢复原显隐。
					(void)operations.Hide(i);
					policy.recoveryVisible = operations.snapshots[i].visible;
					policy.recoveryIconic = operations.snapshots[i].iconic;
				}
			}
			canvasPolicyDirty_ = completion.dirty;
			canvasPolicyRetry_ = completion.retry;
			SetLastError(result.succeeded ? ERROR_SUCCESS : operations.error);
			return result.succeeded;
		}

		[[nodiscard]] bool ApplyDesktopGroupVisibility(const Command& command)
		{
			if (command.enabled && whiteboardNative_->machine.RestoringWithCloseQueued()) return false;
			const auto& surfaces = command.environmentSnapshot->surfaces;
			// 先核对全部代次，再按 T0 的组成员逐个应用。设置窗口由 Settings 线程单独确认。
			for (const auto role : GroupRoles)
			{
				const auto& surface = surfaces[RoleIndex(role)];
				if (Handle(role) != surface.hwnd || (surface.hwnd && WindowGeneration(role) != surface.generation))
					return false;
			}
			desktopGroupHidden_.store(command.enabled, std::memory_order_release);
			for (const auto role : GroupRoles)
			{
				if (!CommandCurrent(command)) return false;
				const auto& surface = surfaces[RoleIndex(role)];
				if (!surface.hwnd) continue;
				const bool show = !command.enabled && surface.visible;
				if ((IsWindowVisible(surface.hwnd) != FALSE) != show &&
					!SetWindowPos(surface.hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE |
						SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW)))
					return false;
			}
			return true;
		}

		[[nodiscard]] bool ApplyCancelPointerCapture() noexcept
		{
			constexpr WindowRole roles[] = {
				WindowRole::Drawpad, WindowRole::PptBottomLeft,
				WindowRole::PptBottomRight, WindowRole::PptMiddleLeft,
				WindowRole::PptMiddleRight, WindowRole::Bar,
			};
			for (const WindowRole role : roles)
			{
				const HWND hwnd = Handle(role);
				if (!hwnd || !IsWindow(hwnd)) continue;
				SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
				if (GetCapture() == hwnd) ReleaseCapture();
			}
			// 多屏 5：副屏 Drawpad 同样可能持有落笔捕获。
			for (const auto& pair : secondaryCanvases_)
			{
				const HWND hwnd = pair->drawpad.hwnd.load(std::memory_order_acquire);
				if (!hwnd || !IsWindow(hwnd)) continue;
				SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
				if (GetCapture() == hwnd) ReleaseCapture();
			}
			return true;
		}

		[[nodiscard]] WorkspaceWindowSurface CaptureWorkspaceSurface(WindowRole role) const
		{
			WorkspaceWindowSurface surface;
			surface.hwnd = Handle(role);
			surface.generation = records_[RoleIndex(role)].generation.load(std::memory_order_acquire);
			if (!surface.hwnd || !GetWindowRect(surface.hwnd, &surface.bounds)) throw std::runtime_error("workspace surface");
			return surface;
		}
		[[nodiscard]] bool WorkspaceSurfaceMatches(WindowRole role, const WorkspaceWindowSurface& surface) const noexcept
		{
			RECT bounds{};
			return surface.hwnd && Handle(role) == surface.hwnd
				&& records_[RoleIndex(role)].generation.load(std::memory_order_acquire) == surface.generation
				&& GetWindowRect(surface.hwnd, &bounds) && EqualRect(&bounds, &surface.bounds);
		}
		[[nodiscard]] bool WorkspacePreparedMatches(const WorkspaceWindowPolicy& policy,
			const WorkspaceWindowPrepared& prepared) const noexcept
		{
			const auto display = Inkeys::Display::GetSnapshot();
			const auto* monitor = display ? display->Find(prepared.targetMonitor) : nullptr;
			return preparedWorkspace_ && preparedWorkspace_->policy == policy && prepared.policy == policy
				&& prepared.safetyRevision == overlaySafetyRevision_
				&& monitor
				&& EqualRect(&monitor->bounds, &prepared.monitorBounds)
				&& monitor->effectiveDpiX == prepared.dpiX && monitor->effectiveDpiY == prepared.dpiY
				&& WorkspaceSurfaceMatches(WindowRole::Drawpad, prepared.primary)
				&& WorkspaceSurfaceMatches(WindowRole::DrawpadPresentation, prepared.presentation);
		}
		[[nodiscard]] bool WorkspaceInput(const Command& command, bool preparing, std::function<bool()> current)
		{
			for (const auto role : {WindowRole::DrawpadPresentation, WindowRole::Drawpad})
			{
				Command input; input.type = CommandType::SetClickThrough; input.role = role;
				input.enabled = preparing || role == WindowRole::DrawpadPresentation || command.workspacePolicy.hideDrawpad
					|| command.workspacePolicy.minimized || command.workspacePolicy.selectionMode;
				input.stillDesired = current;
				if (!Execute(input)) return false;
			}
			return true;
		}
		[[nodiscard]] bool ApplyPrepareWorkspacePolicy(const Command& command)
		{
			if (!command.workspacePolicy.revision || !command.workspaceResult || command.workspacePolicy.whiteboard || WhiteboardWindowMode()) return false;
			if (preparedWorkspace_ && WorkspacePreparedMatches(command.workspacePolicy, *preparedWorkspace_) && !canvasPolicyDirty_)
			{ *command.workspaceResult = *preparedWorkspace_; return CommandCurrent(command); }
			const auto identity = CaptureGroupIdentity();
			const auto display = Inkeys::Display::GetSnapshot();
			RECT outputBounds{};
			// 指定了宿主屏时按目标几何取显示器（准备阶段会把画布移过去），否则沿用画布当前所在屏。
			if (!command.workspacePolicy.canvasBounds.Empty()) outputBounds = command.workspacePolicy.canvasBounds.Rect();
			else if (!GetWindowRect(Handle(WindowRole::Drawpad), &outputBounds)) return false;
			const auto* monitor = display ? display->Find(MonitorFromRect(&outputBounds, MONITOR_DEFAULTTONEAREST)) : nullptr;
			if (!monitor) return false;
			struct Operations
			{
				Impl& owner; const Command& command; const GroupIdentity& identity;
				const RECT bounds; const std::uint64_t displayGeneration;
				HMONITOR targetMonitor; UINT dpiX, dpiY;
				const std::uint64_t safetyRevision;
				bool Current() const
				{
					const auto display = Inkeys::Display::GetSnapshot();
					const auto* monitor = display ? display->Find(targetMonitor) : nullptr;
					const bool physical = !owner.shutdownRequested_.load(std::memory_order_acquire) && safetyRevision == owner.overlaySafetyRevision_ && owner.GroupIdentityCurrent(identity) && monitor
						&& EqualRect(&monitor->bounds, &bounds) && monitor->effectiveDpiX == dpiX && monitor->effectiveDpiY == dpiY;
					if (!physical && command.completion) command.completion->Cancel();
					return physical && owner.CommandCurrent(command);
				}
				bool WithdrawFullscreen()
				{
					owner.overlayFullscreen_.store(false, std::memory_order_release);
					return true;
				}
				bool PrepareGeometry()
				{
					const auto& canvas = command.workspacePolicy.canvasBounds;
					if (!canvas.Empty())
					{
						// 宿主屏变化（进入/退出放映、主屏或分辨率变化）：先把画布窗口对移到目标屏再继续准备。
						RECT primary{}, presentation{};
						const RECT target = canvas.Rect();
						if (!Current() || !GetWindowRect(owner.Handle(WindowRole::Drawpad), &primary)
							|| !GetWindowRect(owner.Handle(WindowRole::DrawpadPresentation), &presentation)) return false;
						// 两窗须同处目标矩形：只核对主画布会漏掉上次被打断、只移动了一半的画布对。
						if ((!EqualRect(&primary, &target) || !EqualRect(&presentation, &target))
							&& !owner.ApplyDrawpadBounds(target)) return false;
					}
					if (command.workspacePolicy.hideDrawpad)
						for (const auto role : {WindowRole::DrawpadPresentation, WindowRole::Drawpad})
						{
							if (!Current()) return false;
							const HWND hwnd = owner.Handle(role);
							if (!hwnd || !SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE |
								SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW)) return false;
						}
					return true;
				}
				bool ApplyMode()
				{
					const bool result = owner.EnsureCanvasPolicy(owner.canvasPolicyDirty_, nullptr, [this] { return Current(); });
					// 本请求的失败由捕获身份快照负责；旧自动策略重试不能转移到新 pair。
					if (!result) owner.canvasPolicyRetry_ = false;
					return result;
				}
				bool ApplyBand()
				{
					owner.overlayTopmost_.store(true, std::memory_order_release);
					return RootRaiseSucceeded(owner.RaiseEnvironmentRoot(owner.CurrentRootRaiseEnvironment(),
						RootRaiseTrigger::Workspace, {}, &command));
				}
				bool BlockInput() { return owner.WorkspaceInput(command, true, [this] { return Current(); }); }
				bool CapturePrepared()
				{
					WorkspaceWindowPrepared prepared{command.workspacePolicy,
						owner.CaptureWorkspaceSurface(WindowRole::Drawpad),
						owner.CaptureWorkspaceSurface(WindowRole::DrawpadPresentation), displayGeneration, targetMonitor, bounds, dpiX, dpiY, safetyRevision};
					if (!Current()) return false;
					owner.preparedWorkspace_ = prepared; *command.workspaceResult = prepared; return true;
				}
			} operations{*this, command, identity, monitor->bounds, display->generation, monitor->handle, monitor->effectiveDpiX, monitor->effectiveDpiY, overlaySafetyRevision_};
			return Detail::PrepareWorkspacePolicy(operations);
		}
		[[nodiscard]] bool ApplyCompleteWorkspacePolicy(const Command& command)
		{
			struct Operations
			{
				Impl& owner; const Command& command; const std::uint64_t safetyRevision;
				bool Current() const
				{
					if (safetyRevision != owner.overlaySafetyRevision_ || owner.shutdownRequested_.load(std::memory_order_acquire))
					{ if (command.completion) command.completion->Cancel(); return false; }
					return owner.CommandCurrent(command) && owner.WorkspacePreparedMatches(command.workspacePolicy, command.workspacePrepared);
				}
				bool ValidatePrepared() const { return Current() && !owner.canvasPolicyDirty_; }
				bool ApplyInput() { return owner.WorkspaceInput(command, false, [this] { return Current(); }); }
				bool ApplyVisibility()
				{
					const auto& policy = command.workspacePolicy;
					const auto desired = policy.hideDrawpad || policy.minimized ? DrawpadSurfaceVisibility::Hidden
						: (policy.selectionMode && policy.auxiliarySelection
							? DrawpadSurfaceVisibility::Presentation : DrawpadSurfaceVisibility::Primary);
					for (const auto role : {WindowRole::DrawpadPresentation, WindowRole::Drawpad})
					{
						if (!Current()) return false;
						const HWND hwnd = role == WindowRole::Drawpad ? command.workspacePrepared.primary.hwnd : command.workspacePrepared.presentation.hwnd;
						const bool show = role == WindowRole::Drawpad ? desired == DrawpadSurfaceVisibility::Primary : desired == DrawpadSurfaceVisibility::Presentation;
						if ((IsWindowVisible(hwnd) != FALSE) != show) ShowWindow(hwnd, show ? SW_SHOWNOACTIVATE : SW_HIDE);
						if (!Current() || (IsWindowVisible(hwnd) != FALSE) != show) return false;
					}
					return Current();
				}
				bool PublishFullscreen()
				{
					owner.overlayFullscreen_.store(false, std::memory_order_release);
					return ValidatePrepared();
				}
			} operations{*this, command, overlaySafetyRevision_};
			return Detail::CompleteWorkspacePolicy(operations);
		}

		struct CommandSnapshot
		{
			struct Native
			{
				WindowRole role{};
				HWND hwnd = nullptr;
				std::uint64_t generation = 0;
				HWND owner = nullptr;
				RECT bounds{};
				LONG_PTR style = 0;
				bool visible = false;
				bool iconic = false;
				bool viewOnly = false;
				bool restoreBounds = true, restoreVisibility = true;
				std::shared_ptr<Detail::CanvasRegion> region;
				HANDLE nonRude = nullptr;
				std::optional<Detail::CanvasPolicyKey> applied;
			};
			std::vector<Native> windows;
			bool topmost = false;
			bool fullscreen = false;
			bool group = false;
			bool canvas = false;
			bool workspace = false;
			bool visibilityOnly = false;
			bool candidate = false;
			std::optional<WindowSpec> destroyedSpec;
			HWND originalWindow = nullptr;
		};
		struct Recovery
		{
			std::function<bool()> restore;
			std::shared_ptr<Detail::CommandCompletion> completion;
			bool independentUi = false;
			SurfacePresentationLease presentationLease;
			bool workspace = false;
		};

		[[nodiscard]] static bool IsZOrderOnlyCommand(CommandType type) noexcept
		{
			return type == CommandType::SetOverlayTopmost || type == CommandType::SetOverlayFullscreen;
		}

		[[nodiscard]] CommandSnapshot CaptureCommandSnapshot(const Command& command)
		{
			CommandSnapshot snapshot;
			snapshot.originalWindow = Handle(command.role);
			snapshot.visibilityOnly = command.drawpadHandoff.has_value();
			snapshot.candidate = command.type == CommandType::ApplyCandidate;
			snapshot.workspace = command.type == CommandType::PrepareWorkspacePolicy || command.type == CommandType::CompleteWorkspacePolicy;
			snapshot.topmost = OverlayTopmost();
			snapshot.fullscreen = OverlayFullscreen();
			snapshot.group = IsZOrderOnlyCommand(command.type);
			snapshot.canvas = (snapshot.group && !IsZOrderOnlyCommand(command.type)) || command.type == CommandType::SetDrawpadSurfaceVisibility
				|| (command.type == CommandType::SetBounds && IsCanvas(command.role));
			if (IsZOrderOnlyCommand(command.type)) return snapshot;
			const auto capture = [&](WindowRole role)
			{
				const HWND hwnd = Handle(role);
				if (!hwnd || !IsWindow(hwnd)) return;
				CommandSnapshot::Native native;
				native.role = role;
				native.viewOnly = snapshot.workspace && !IsCanvas(role);
				native.hwnd = hwnd;
				native.restoreBounds = !snapshot.visibilityOnly;
				native.generation = records_[RoleIndex(role)].generation.load(std::memory_order_acquire);
				if (command.candidate)
					for (std::size_t i = 0; i < command.candidate->candidate.value.count; ++i)
					{
						const auto& target = command.candidate->candidate.value.targets[i];
						if (target.role == role) { native.restoreBounds = target.applyBounds; native.restoreVisibility = target.visibility != WindowCandidateVisibility::Preserve; }
					}
				native.owner = GetWindow(hwnd, GW_OWNER);
				if (!GetWindowRect(hwnd, &native.bounds)) throw std::runtime_error("window snapshot");
				native.style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
				native.visible = IsWindowVisible(hwnd) != FALSE;
				native.iconic = IsIconic(hwnd) != FALSE;
				if (snapshot.workspace && IsCanvas(role))
				{
					native.region = std::make_shared<Detail::CanvasRegion>();
					if (!ReadCanvasRegion(hwnd, *native.region)) throw std::runtime_error("workspace region");
					native.nonRude = GetPropW(hwnd, Detail::CanvasNonRudeProperty);
					native.applied = records_[RoleIndex(role)].canvasPolicy.applied;
				}
				snapshot.windows.push_back(native);
			};
			if (command.candidate)
			{
				for (std::size_t i = 0; i < command.candidate->candidate.value.count; ++i)
				{
					const auto& target = command.candidate->candidate.value.targets[i];
					capture(target.role);
				}
			}
			else if (command.drawpadHandoff)
			{
				const bool primary = command.drawpadVisibility == DrawpadSurfaceVisibility::Primary;
				const bool retire = command.drawpadHandoff->step == DrawpadHandoffStep::RetireSource;
				capture(primary != retire ? WindowRole::Drawpad : WindowRole::DrawpadPresentation);
			}
			else if (snapshot.workspace)
			{
				capture(WindowRole::DrawpadPresentation); capture(WindowRole::Drawpad);
			}
			else if (snapshot.group) for (const auto role : GroupRoles) capture(role);
			else if (command.type == CommandType::SetDrawpadSurfaceVisibility
				|| (command.type == CommandType::SetBounds && command.role == WindowRole::Drawpad))
			{ capture(WindowRole::DrawpadPresentation); capture(WindowRole::Drawpad); }
			else if (command.type != CommandType::Create && command.type != CommandType::Destroy
				&& command.type != CommandType::BindMessages && command.type != CommandType::UnbindMessages
				&& command.type != CommandType::HideAll && command.type != CommandType::CancelPointerCapture)
				capture(command.role);
			if (command.type == CommandType::Destroy) snapshot.destroyedSpec = records_[RoleIndex(command.role)].activeSpec;
			return snapshot;
		}

		[[nodiscard]] bool RestoreWorkspaceSnapshot(const CommandSnapshot& snapshot)
		{
			preparedWorkspace_.reset();
			canvasPolicyRetry_ = false;
			overlayTopmost_.store(snapshot.topmost, std::memory_order_release);
			overlayFullscreen_.store(snapshot.fullscreen, std::memory_order_release);
			const auto alive = [this](const CommandSnapshot::Native& native)
			{
				return native.hwnd == Handle(native.role)
					&& native.generation == records_[RoleIndex(native.role)].generation.load(std::memory_order_acquire)
					&& IsWindow(native.hwnd);
			};
			bool restored = true;
			for (const auto& native : snapshot.windows)
			{
				if (!alive(native) || native.viewOnly) continue;
				const LONG_PTR actual = GetWindowLongPtrW(native.hwnd, GWL_EXSTYLE);
				const LONG_PTR style = (safetyOverrides_[RoleIndex(native.role)].Style(native.generation, native.style) & ~static_cast<LONG_PTR>(WS_EX_TOPMOST)) | (actual & WS_EX_TOPMOST);
				RECT bounds{};
				if (!GetWindowRect(native.hwnd, &bounds)) { restored = false; continue; }
				Detail::CanvasRegion actualRegion;
				const bool regionRead = !native.region || ReadCanvasRegion(native.hwnd, actualRegion);
				const bool regionChanged = native.region && (!regionRead || (native.region->Get()
					? !actualRegion.Get() || !EqualRgn(native.region->Get(), actualRegion.Get()) : actualRegion.Get() != nullptr)
					|| GetPropW(native.hwnd, Detail::CanvasNonRudeProperty) != native.nonRude);
				const bool framePending = records_[RoleIndex(native.role)].clickThroughFramePending;
				const bool changed = actual != style || !EqualRect(&bounds, &native.bounds) || regionChanged || framePending;
				if (!changed) continue;
				ShowWindow(native.hwnd, SW_HIDE);
				if (!alive(native)) continue;
				if (actual != style)
				{ SetLastError(ERROR_SUCCESS); if (!SetWindowLongPtrW(native.hwnd, GWL_EXSTYLE, style) && GetLastError()) restored = false; }
				if (!alive(native)) continue;
				if (!SetWindowPos(native.hwnd, nullptr, native.bounds.left, native.bounds.top,
					native.bounds.right-native.bounds.left, native.bounds.bottom-native.bounds.top,
					SWP_NOZORDER | SWP_NOACTIVATE | ((actual != style || framePending) ? SWP_FRAMECHANGED : 0))) restored = false;
				if (!alive(native)) continue;
				if (regionChanged && (!SetCanvasNonRude(native.hwnd, native.nonRude) || !alive(native) || !SetCanvasRegion(native.hwnd, native.region->Get()))) restored = false;
				if (native.region && alive(native)) records_[RoleIndex(native.role)].canvasPolicy.applied = native.applied;
				if (restored) records_[RoleIndex(native.role)].clickThroughFramePending = false;
			}
			if (!RootRaiseSucceeded(RaiseEnvironmentRoot(CurrentRootRaiseEnvironment(), RootRaiseTrigger::Recovery)))
				restored = false;
			if (!restored) return false;
			for (const auto& native : snapshot.windows)
			{
				if (!alive(native)) continue;
				const bool visible = safetyOverrides_[RoleIndex(native.role)].Visible(native.generation, native.visible)
					&& !shutdownRequested_.load(std::memory_order_acquire);
				if ((IsWindowVisible(native.hwnd) != FALSE) != visible) ShowWindow(native.hwnd, visible ? (native.iconic ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE) : SW_HIDE);
				RECT bounds{};
				if (alive(native) && ((!native.viewOnly && (!GetWindowRect(native.hwnd, &bounds) || !EqualRect(&bounds, &native.bounds)))
					|| (IsWindowVisible(native.hwnd) != FALSE) != visible
					|| (!native.viewOnly && ((GetWindowLongPtrW(native.hwnd, GWL_EXSTYLE) ^ safetyOverrides_[RoleIndex(native.role)].Style(native.generation, native.style)) & ~static_cast<LONG_PTR>(WS_EX_TOPMOST))))) restored = false;
			}
			if (restored) canvasPolicyDirty_ = false;
			return restored;
		}

		[[nodiscard]] bool RestoreZOrderSnapshot(const CommandSnapshot& snapshot, CommandType type)
		{
			if (shutdownRequested_.load(std::memory_order_acquire)) return false;
			if (type == CommandType::SetOverlayTopmost) overlayTopmost_.store(snapshot.topmost, std::memory_order_release);
			if (type == CommandType::SetOverlayFullscreen) overlayFullscreen_.store(snapshot.fullscreen, std::memory_order_release);
			const auto outcome = RaiseEnvironmentRoot(CurrentRootRaiseEnvironment(), RootRaiseTrigger::Recovery);
			if (!RootRaiseSucceeded(outcome)) return false;
			return true;
		}

		[[nodiscard]] bool RestoreCommandSnapshot(const CommandSnapshot& snapshot, CommandType type, WindowRole role)
		{
			// 在途提升超时也可能走回滚，暂停后不再用旧快照抬窗。
			if (IsTopmostRaiseSuspended(type)) return true;
			if (snapshot.candidate || snapshot.visibilityOnly)
			{
				bool restored = true;
				for (const auto& native : snapshot.windows)
				{
					if (Handle(native.role) != native.hwnd || records_[RoleIndex(native.role)].generation.load(std::memory_order_acquire) != native.generation) continue;
					if (!IsWindow(native.hwnd)) { restored = false; continue; }
					// verify-only ULW 候选未写几何；撤回不能把新帧搬回旧坐标。
					if (native.restoreBounds)
					{
						RECT actual{};
						if (!GetWindowRect(native.hwnd, &actual)) restored = false;
						else if (!EqualRect(&actual, &native.bounds))
						{
							presentationRevisions_[RoleIndex(native.role)].fetch_add(1, std::memory_order_acq_rel);
							if (!SetWindowPos(native.hwnd, nullptr, native.bounds.left, native.bounds.top,
								native.bounds.right-native.bounds.left, native.bounds.bottom-native.bounds.top, SWP_NOZORDER | SWP_NOACTIVATE)) restored = false;
						}
						if (!GetWindowRect(native.hwnd, &actual) || !EqualRect(&actual, &native.bounds)) restored = false;
					}
					if (native.restoreVisibility)
					{
						const bool visible = safetyOverrides_[RoleIndex(native.role)].Visible(native.generation, native.visible) && !shutdownRequested_.load(std::memory_order_acquire);
						// 显示命令撤回时若对侧已消失，普通交接不能把仅剩的可见窗也撤下。
						if (snapshot.visibilityOnly && !visible && !SafetyHidden(native.hwnd) &&
							!shutdownRequested_.load() && IsWindowVisible(native.hwnd) &&
							!IsWindowVisible(Handle(native.role == WindowRole::Drawpad ?
								WindowRole::DrawpadPresentation : WindowRole::Drawpad))) continue;
						if ((IsWindowVisible(native.hwnd) != FALSE) != visible) ShowWindow(native.hwnd, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
						if ((IsWindowVisible(native.hwnd) != FALSE) != visible) restored = false;
					}
				}
				return restored;
			}
			// 场景恢复只写捕获的背景/画布；不能按当前 role 把旧策略应用到新 pair。
			if (snapshot.workspace) return RestoreWorkspaceSnapshot(snapshot);
			// 纯层级命令从未写画布/几何/显隐，必须在公共 FRAMECHANGED/Show 路径之前分流。
			if (IsZOrderOnlyCommand(type)) return RestoreZOrderSnapshot(snapshot, type);
			if (type == CommandType::Create) return snapshot.originalWindow || !Handle(role) || DestroyDynamic(role);
			if (type == CommandType::Destroy)
				return Handle(role) || !snapshot.destroyedSpec || CreateDynamic(*snapshot.destroyedSpec);
			if (snapshot.group)
			{
				overlayTopmost_.store(snapshot.topmost, std::memory_order_release);
				overlayFullscreen_.store(snapshot.fullscreen, std::memory_order_release);
			}
			bool restored = true;
			for (const auto& native : snapshot.windows)
			{
				if (Handle(native.role) != native.hwnd || records_[RoleIndex(native.role)].generation.load(std::memory_order_acquire) != native.generation)
					continue; // 已销毁的一代不再拥有任何写回权限。
				if (!IsWindow(native.hwnd)) { restored = false; continue; }
				// TOPMOST 只能通过窗口组政策恢复；完整写回其余样式，保留原来的动态穿透位。
				const LONG_PTR actual = GetWindowLongPtrW(native.hwnd, GWL_EXSTYLE);
				const LONG_PTR expectedStyle = safetyOverrides_[RoleIndex(native.role)].Style(native.generation, native.style);
				const LONG_PTR style = (expectedStyle & ~static_cast<LONG_PTR>(WS_EX_TOPMOST)) | (actual & WS_EX_TOPMOST);
				if (GetWindow(native.hwnd, GW_OWNER) != native.owner)
				{
					SetLastError(ERROR_SUCCESS);
					if (IsTopmostRaiseSuspended(type)) return true;
					if (!SetWindowLongPtrW(native.hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(native.owner)) && GetLastError()) restored = false;
				}
				if (actual != style)
				{
					SetLastError(ERROR_SUCCESS);
					if (!SetWindowLongPtrW(native.hwnd, GWL_EXSTYLE, style) && GetLastError()) restored = false;
				}
				if (!SetWindowPos(native.hwnd, nullptr, native.bounds.left, native.bounds.top,
					native.bounds.right-native.bounds.left, native.bounds.bottom-native.bounds.top,
					SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED)) restored = false;
			}
			if (snapshot.canvas)
			{
				canvasPolicyDirty_ = true;
				if (!EnsureCanvasPolicy(true)) restored = false;
			}
			if (snapshot.group && !RefreshOverlayGroup(RootRaiseTrigger::Recovery)) restored = false;
			for (const auto& native : snapshot.windows)
			{
				if (Handle(native.role) != native.hwnd || records_[RoleIndex(native.role)].generation.load(std::memory_order_acquire) != native.generation) continue;
				if (!restored && snapshot.canvas && IsCanvas(native.role)) continue;
				const bool visible = safetyOverrides_[RoleIndex(native.role)].Visible(native.generation, native.visible)
					&& !shutdownRequested_.load(std::memory_order_acquire);
				if (IsTopmostRaiseSuspended(type)) return true;
				ShowWindow(native.hwnd, visible ? (native.iconic ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE) : SW_HIDE);
				RECT actual{};
				if (!GetWindowRect(native.hwnd, &actual) || !EqualRect(&actual, &native.bounds)
					|| (IsWindowVisible(native.hwnd) != FALSE) != visible
					|| (!snapshot.group && GetWindow(native.hwnd, GW_OWNER) != native.owner)
					|| ((GetWindowLongPtrW(native.hwnd, GWL_EXSTYLE) ^ safetyOverrides_[RoleIndex(native.role)].Style(native.generation, native.style)) & ~static_cast<LONG_PTR>(WS_EX_TOPMOST))) restored = false;
			}
			return restored;
		}

		[[nodiscard]] bool RetryCommandRecovery(bool setting)
		{
			auto& recovery = commandRecovery_[setting ? 1 : 0];
			if (!recovery) return true;
			bool restored = false;
			SetLastError(ERROR_SUCCESS);
			try { restored = recovery->restore(); } catch (...) {}
			if (!restored)
			{
				if (recovery->completion) recovery->completion->RecordRollbackFailure(GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
				return false;
			}
			PublishNativeSnapshots(setting); // 物理恢复快照先于失败终态，异步协调器随后才能恢复源场景。
			if (recovery->completion)
			{
				if (!recovery->completion->Current()) recovery->completion->Retired();
				else if (!recovery->completion->Commit(false)) recovery->completion->Retired();
			}
			if (recovery->workspace) workspaceProgressPending_ = true;
			recovery.reset();
			if (!setting) overlayRecoveryActive_.store(false, std::memory_order_release);
			return true;
		}

		[[nodiscard]] bool SafetyHidden(HWND hwnd) const noexcept
		{
			for (std::size_t i = 0; i < RoleCount; ++i)
				if (records_[i].hwnd.load(std::memory_order_acquire) == hwnd && hwnd)
					return safetyOverrides_[i].Hidden(records_[i].generation.load(std::memory_order_acquire));
			return false;
		}

		[[nodiscard]] static bool IsSafetyCleanup(const Command& command) noexcept
		{
			if (command.candidate)
			{
				for (std::size_t i = 0; i < command.candidate->candidate.value.count; ++i)
				{
					const auto& target = command.candidate->candidate.value.targets[i];
					if (target.visibility != WindowCandidateVisibility::Hide || target.applyBounds || target.promote) return false;
				}
				return true;
			}
			return command.type == CommandType::HideAll || command.type == CommandType::Hide
				|| (command.type == CommandType::SetDrawpadSurfaceVisibility && command.drawpadVisibility == DrawpadSurfaceVisibility::Hidden)
				|| (command.type == CommandType::SetClickThrough && command.enabled);
		}

		void LatchSafetyCleanup(const Command& command) noexcept
		{
			bool changed = false;
			const auto latch = [&](WindowRole role, bool hidden, bool transparent)
			{
				auto& record = records_[RoleIndex(role)];
				const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
				if (!hwnd) return;
				changed = safetyOverrides_[RoleIndex(role)].Latch(record.generation.load(std::memory_order_acquire), hidden, transparent) || changed;
				// 重复且已满足的安全意图不改变工作区凭据；实际漂移仍建立新的补偿屏障。
				changed = (hidden && IsWindowVisible(hwnd))
					|| (transparent && !(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT)) || changed;
				if (hidden && IsCanvas(role)) Detail::NoteCanvasRecoveryHidden(record.canvasPolicy.recoveryVisible, record.canvasPolicy.recoveryIconic);
			};
			if (command.candidate)
			{
				for (std::size_t i = 0; i < command.candidate->candidate.value.count; ++i)
					latch(command.candidate->candidate.value.targets[i].role, true, false);
			}
			else if (command.type == CommandType::HideAll)
				for (std::size_t i = 0; i < RoleCount; ++i)
				{
					const auto role = static_cast<WindowRole>(i);
					if (IsSetting(role) == IsSetting(command.role) && !IsDisplayObserver(role)) latch(role, true, false);
				}
			else if (command.type == CommandType::SetDrawpadSurfaceVisibility)
			{
				latch(WindowRole::Drawpad, true, false);
				latch(WindowRole::DrawpadPresentation, true, false);
			}
			else latch(command.role, command.type == CommandType::Hide, command.type == CommandType::SetClickThrough);
			if (changed && !IsSetting(command.role)) { ++overlaySafetyRevision_; workspaceNativeRevision_->fetch_add(1, std::memory_order_acq_rel); }
			safetyCleanupRetry_[IsSetting(command.role) ? 1 : 0] = true;
		}

		[[nodiscard]] bool RetrySafetyCleanup(bool setting)
		{
			bool succeeded = true;
			try
			{
			for (std::size_t i = 0; i < RoleCount; ++i)
			{
				const auto role = static_cast<WindowRole>(i);
				if (IsSetting(role) != setting) continue;
				const auto generation = records_[i].generation.load(std::memory_order_acquire);
				const auto& safety = safetyOverrides_[i];
				const HWND hwnd = Handle(role);
				if (!hwnd || !IsWindow(hwnd) || safety.generation != generation) continue;
				if (safety.hidden)
				{
					if (IsSetting(role)) succeeded = HideSettingWindow(hwnd) && succeeded;
					else { if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE); succeeded = !IsWindowVisible(hwnd) && succeeded; }
				}
				if (safety.clickThrough)
				{
					Command protect;
					protect.type = CommandType::SetClickThrough;
					protect.role = role;
					protect.enabled = true;
					protect.stillDesired = [this, i, generation] { return records_[i].generation.load(std::memory_order_acquire) == generation
						&& safetyOverrides_[i].ClickThrough(generation); };
					succeeded = Execute(protect) && succeeded;
				}
			}
			}
			catch (...) { succeeded = false; }
			safetyCleanupRetry_[setting ? 1 : 0] = !succeeded;
			return succeeded;
		}

		void ClearSafetyAfterCommit(const Command& command) noexcept
		{
			const auto allowShow = [&](WindowRole role)
			{
				safetyOverrides_[RoleIndex(role)].AllowShow(records_[RoleIndex(role)].generation.load(std::memory_order_acquire));
			};
			if (command.type == CommandType::DesktopGroupVisibility && !command.enabled)
			{
				for (const auto role : GroupRoles)
					if (command.environmentSnapshot->surfaces[RoleIndex(role)].visible) allowShow(role);
			}
			else if (command.type == CommandType::CompleteWorkspacePolicy)
			{
				if (!command.workspacePolicy.hideDrawpad && !command.workspacePolicy.minimized)
				{
					allowShow(command.workspacePolicy.selectionMode
						&& command.workspacePolicy.auxiliarySelection ? WindowRole::DrawpadPresentation : WindowRole::Drawpad);
					if (!command.workspacePolicy.selectionMode)
						safetyOverrides_[RoleIndex(WindowRole::Drawpad)].AllowInput(command.workspacePrepared.primary.generation);
				}
			}
			else if (command.candidate)
			{
				for (std::size_t i = 0; i < command.candidate->candidate.value.count; ++i)
				{
					const auto& target = command.candidate->candidate.value.targets[i];
					if (target.visibility == WindowCandidateVisibility::Show) allowShow(target.role);
				}
			}
			else if (command.type == CommandType::Show) allowShow(command.role);
			else if (command.type == CommandType::SetDrawpadSurfaceVisibility)
			{
				if (command.drawpadVisibility == DrawpadSurfaceVisibility::Primary) allowShow(WindowRole::Drawpad);
				if (command.drawpadVisibility == DrawpadSurfaceVisibility::Presentation) allowShow(WindowRole::DrawpadPresentation);
			}
			else if (command.type == CommandType::SetClickThrough && !command.enabled)
				safetyOverrides_[RoleIndex(command.role)].AllowInput(records_[RoleIndex(command.role)].generation.load(std::memory_order_acquire));
		}

		[[nodiscard]] bool IsTopmostRaiseSuspended(CommandType type) const noexcept
		{
			return (type == CommandType::RefreshTopmost || type == CommandType::PromotePpt)
				&& topmostRefreshSuspended_.load(std::memory_order_acquire);
		}

		[[nodiscard]] bool ExecuteTracked(const Command& command, SurfacePresentationLease lease = {}, bool externalLeaseHeld = false)
		{
			// 诊断只读，不经过恢复、候选失效与原生快照发布。
			if (command.type == CommandType::CaptureDiagnosticSnapshot || command.type == CommandType::CaptureEnvironmentSnapshot)
			{
				const auto& completion = command.completion;
				if (!completion->Begin()) return false;
				bool captured = false;
				try
				{
					if (CommandCurrent(command) && !shutdownRequested_.load(std::memory_order_acquire))
					{
						if (command.environmentSnapshot)
							ReadEnvironmentWindowSnapshot(*command.environmentSnapshot);
						else
							*command.diagnosticSnapshot = ReadDiagnosticSnapshot();
						captured = CommandCurrent(command) && !shutdownRequested_.load(std::memory_order_acquire);
					}
				}
				catch (...) {}
				const bool committed = completion->Commit(captured);
				if (!committed) completion->Retired();
				if (command.environmentSnapshot)
				{
					// 环境快照是白板交接 T0 的回执，完成即唤醒协调器。
					workspaceProgressPending_ = true;
					if (!commandApplying_[0]) DrainWorkspaceProgress();
				}
				return committed && captured;
			}
			// 旧命令连缓存失效权也没有；先退休自身，不能伤及后来已提交的窗口凭据。
			if (!CommandCurrent(command))
			{
				if (command.completion) { command.completion->Cancel(); command.completion->Retired(); }
				if (command.type == CommandType::RefreshTopmost)
					(void)RaiseEnvironmentRoot(CurrentRootRaiseEnvironment(), command.trigger, {}, &command);
				if (ReportsWorkspaceProgress(command))
				{
					NoteWorkspaceProgress(command);
					if (!IsSetting(command.role) && !commandApplying_[0]) DrainWorkspaceProgress();
				}
				SetLastError(Detail::CommandExpired(command.deadline) ? ERROR_TIMEOUT : ERROR_CANCELLED);
				return false;
			}
			if (IsTopmostRaiseSuspended(command.type))
			{
				if (command.type == CommandType::RefreshTopmost)
					(void)RaiseEnvironmentRoot(CurrentRootRaiseEnvironment(), command.trigger, {}, &command);
				// 仅完成回执，避免取快照、重试旧事务或把暂停记成原生恢复。
				if (!command.completion) return true;
				if (!command.completion->Begin()) return false;
				// Begin 后意图可能已被替代，旧回执应按取消路径退休。
				if (!CommandCurrent(command))
				{
					command.completion->Cancel();
					command.completion->Retired();
					return false;
				}
				if (command.completion->Commit(true)) return true;
				command.completion->Retired();
				return false;
			}
			const auto leaseMask = CommandPresentationMask(command);
			if (leaseMask && !lease && !externalLeaseHeld && CommandCurrent(command))
			{
				lease = AcquirePresentationLeaseMask(leaseMask);
				if (!lease)
				{
					if (command.completion && command.completion->Begin()) (void)command.completion->Commit(false);
					return false; // 同 owner 重入不能等待 UI 的 ULW 租约。
				}
			}
			if (!command.candidate && command.type != CommandType::RefreshTopmost && command.type != CommandType::PromotePpt
				&& command.type != CommandType::SetOverlayTopmost && command.type != CommandType::SetOverlayFullscreen
				&& command.type != CommandType::BindMessages && command.type != CommandType::UnbindMessages
				&& command.type != CommandType::CancelPointerCapture && !IsSecondaryCanvasCommand(command.type))
			{
				const bool group = command.type == CommandType::HideAll || command.type == CommandType::PrepareWorkspacePolicy
					|| command.type == CommandType::CompleteWorkspacePolicy || command.type == CommandType::DesktopGroupVisibility
					|| command.type == CommandType::SetDrawpadSurfaceVisibility || IsCanvas(command.role)
					|| command.role == WindowRole::MagnifierHost;
				candidateMailbox_.InvalidateRoles(group ? (std::uint64_t{1} << RoleCount) - 1
					: std::uint64_t{1} << RoleIndex(command.role));
			}
			if (TouchesWorkspaceTruth(command)) workspaceNativeRevision_->fetch_add(1, std::memory_order_acq_rel);
			if (command.candidate) PublishCandidateSnapshots(command.candidate->candidate.value, true);
			else InvalidateNativeSnapshots(IsSetting(command.role));
			bool snapshotPublished = false;
			const bool result = ExecuteTrackedNative(command, snapshotPublished, std::move(lease));
			// 失败可能在早先读回后又进行了回滚；成功路径已在终态唤醒前发布，无须重复扫描。
			if (!result || !snapshotPublished)
			{
				if (command.candidate) PublishCandidateSnapshots(command.candidate->candidate.value);
				else PublishNativeSnapshots(IsSetting(command.role));
			}
			if (ReportsWorkspaceProgress(command) && command.completion
				&& command.completion->Phase() != Detail::CommandPhase::Executing
				&& command.completion->Phase() != Detail::CommandPhase::Queued) NoteWorkspaceProgress(command);
			if (!IsSetting(command.role)) DrainWorkspaceProgress();
			if (result && command.notifyTopmost) NotifyTopmostRefresh();
			return result;
		}

		[[nodiscard]] bool ExecuteTrackedNative(const Command& command, bool& snapshotPublished, SurfacePresentationLease lease)
		{
			const bool setting = IsSetting(command.role);
			const auto commitResult = [&](bool result)
			{
				// 实际快照先于完成 phase/条件变量唤醒，消费者不能读到终态配旧 native 状态。
				if (command.candidate) PublishCandidateSnapshots(command.candidate->candidate.value);
				else PublishNativeSnapshots(setting);
				snapshotPublished = true;
				if (result && command.workspaceRequest)
				{
					command.workspaceRequest->prepared = command.workspaceResult ? *command.workspaceResult : std::optional<WorkspaceWindowPrepared>(command.workspacePrepared);
					command.workspaceRequest->nativeRevision = workspaceNativeRevision_->load(std::memory_order_acquire);
				}
				if (!CommandCurrent(command)) return false;
				if (result && command.candidate)
					return candidateMailbox_.TryCommit(*command.candidate, [&]
					{ return !command.completion || command.completion->Commit(true); });
				return !command.completion || command.completion->Commit(result);
			};
			bool& applying = commandApplying_[setting ? 1 : 0];
			if (applying)
			{
				if (IsSafetyCleanup(command) && CommandCurrent(command))
				{
					LatchSafetyCleanup(command); // 同步重入只锁存，外层退栈后由既有安全重试执行。
					if (command.completion && command.completion->Begin() && !command.completion->Commit(false)) command.completion->Retired();
					return false;
				}
				if (command.completion) { command.completion->Cancel(); command.completion->Retired(); }
				return false;
			}
			struct Scope { bool& applying; Scope(bool& value) : applying(value) { applying = true; } ~Scope() { applying = false; } } scope(applying);
			if (command.completion && !command.completion->Begin()) return false;
			if (setting && command.type == CommandType::SetSettingOwnedByDrawpad && overlayRecoveryActive_.load(std::memory_order_acquire))
			{
				if (command.completion && !command.completion->Commit(false)) command.completion->Retired();
				return false; // Setting 独立内容可继续，但 owner attach/detach 不能穿过 overlay 的物理恢复责任。
			}
			const bool cleanup = IsSafetyCleanup(command);
			const bool independentUi = commandRecovery_[setting ? 1 : 0] && commandRecovery_[setting ? 1 : 0]->independentUi
				&& (command.type == CommandType::CancelPointerCapture || (command.type == CommandType::SetBounds && IsUiPopup(command.role)));
			if (independentUi)
			{
				bool result = false; try { result = CommandCurrent(command) && Execute(command); } catch (...) {}
				if (command.completion && !commitResult(result))
				{ command.completion->Cancel(); command.completion->Retired(); }
				return result && CommandCurrent(command);
			}
			if (cleanup && CommandCurrent(command)) LatchSafetyCleanup(command);
			if ((!RetryCommandRecovery(setting) && !cleanup) || !CommandCurrent(command))
			{
				if (command.completion)
				{
					if (!CommandCurrent(command)) { command.completion->Cancel(); command.completion->Retired(); }
					else if (!command.completion->Commit(false)) command.completion->Retired();
				}
				return false;
			}
			if (cleanup)
			{
				// 安全覆盖是单调操作；保留旧恢复责任，绝不能用其旧快照撤销新隐藏/穿透。
				bool result = false;
				try { result = Execute(command); result = RetrySafetyCleanup(setting) && result; } catch (...) {}
				if (command.completion)
				{
					if (commitResult(result)) return result;
					command.completion->Cancel();
					command.completion->Retired();
				}
				return result && CommandCurrent(command);
			}
			if (command.type == CommandType::CompleteWorkspacePolicy && !WorkspacePreparedMatches(command.workspacePolicy, command.workspacePrepared))
			{
				if (command.completion) { command.completion->Cancel(); command.completion->Retired(); }
				return false; // 几何/代际已变：尚未写入，不制造恢复事务，调用方重准备真实帧。
			}
			std::optional<Recovery> prepared;
			bool result = false;
			try
			{
				// 刷新与 PPT 局部放置不改 band 策略，也没有需要撤回的兄弟顺序。
				if (command.type != CommandType::RefreshTopmost && command.type != CommandType::PromotePpt &&
					command.type != CommandType::WhiteboardTransition && command.type != CommandType::WorkspaceRootRaise &&
					command.type != CommandType::DesktopGroupVisibility && command.type != CommandType::DestroyWhiteboard &&
					command.type != CommandType::WhiteboardCandidate && !IsSecondaryCanvasCommand(command.type))
				{
					prepared = Recovery{
						[this, snapshot = CaptureCommandSnapshot(command), type = command.type, role = command.role]
						{ return RestoreCommandSnapshot(snapshot, type, role); }, command.completion,
						command.type == CommandType::PrepareWorkspacePolicy || command.type == CommandType::CompleteWorkspacePolicy || IsZOrderOnlyCommand(command.type), std::move(lease), command.workspaceRequest != nullptr };
				}
				SetLastError(ERROR_SUCCESS);
				result = Execute(command);
				if (!result && command.completion) command.completion->RecordNativeFailure(GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
			}
			catch (...) { if (command.completion) command.completion->RecordNativeFailure(ERROR_NOT_ENOUGH_MEMORY); }
			if (command.type == CommandType::CompleteWorkspacePolicy && !WorkspacePreparedMatches(command.workspacePolicy, command.workspacePrepared)
				&& command.completion) command.completion->Cancel();
			const bool current = CommandCurrent(command);
			if (result && current && commitResult(true))
			{
				ClearSafetyAfterCommit(command);
				return true;
			}
			// 原生写入可能在超时/重入前已发生。先撤回；失败则由 owner 持有恢复责任并拒绝新事务越过。
			if (!current && command.completion) { command.completion->RecordNativeFailure(ERROR_CANCELLED); command.completion->Cancel(); }
			if (command.type == CommandType::WhiteboardCandidate && command.whiteboardIdentity && command.whiteboardIdentity->created && result &&
				candidateMachine_.Allows(command.workspacePolicy.revision, WhiteboardCandidateAction::Discard))
			{
				// 创建已发生但结果未交付，产品还无法登记这个隐藏 HWND。
				DestroyWindowFor(WindowRole::Whiteboard, &candidateRecord_,
					{ command.workspacePolicy.revision, SettingOwnerEnvironment::Whiteboard });
				if (!candidateRecord_.hwnd.load())
				{
					retiredCandidateTransaction_ = command.workspacePolicy.revision;
					retiredCandidate_ = *command.whiteboardIdentity;
					retiredCandidateAction_ = WhiteboardCandidateAction::Discard;
					candidateMachine_ = {};
				}
			}
			if (command.type == CommandType::WhiteboardTransition && whiteboardNative_->transaction == command.workspacePolicy.revision &&
				(command.whiteboardAction == WhiteboardTransitionAction::BeginShow ||
					command.whiteboardAction == WhiteboardTransitionAction::BeginClose ||
					command.whiteboardAction == WhiteboardTransitionAction::BeginMinimize))
			{
				// Begin 不改显隐。撤销未交付的 Begin，使已有的最小化白板还能再次接受请求。
				(void)whiteboardNative_->FinishTransition(command.identityWindow, command.workspacePolicy.revision, false);
			}
			if (prepared)
			{
				commandRecovery_[setting ? 1 : 0] = std::move(prepared);
				if (!setting) overlayRecoveryActive_.store(true, std::memory_order_release);
				(void)RetryCommandRecovery(setting);
			}
			else if (command.completion)
			{
				if (!current) { command.completion->Cancel(); command.completion->Retired(); }
				else if (!command.completion->Commit(false)) command.completion->Retired();
			}

			return false;
		}

		[[nodiscard]] bool ApplyCandidate(const Command& command)
		{
			if (!command.candidate) return false;
			const auto& work = *command.candidate;
			const auto& candidate = work.candidate.value;
			for (std::size_t i = 0; i < candidate.count; ++i)
			{
				const auto& target = candidate.targets[i];
				if (target.requirePresentationMatch && presentationRevisions_[RoleIndex(target.role)].load(std::memory_order_acquire) != target.presentationRevision)
				{ SetLastError(ERROR_CANCELLED); return false; }
			}
			const auto identityMatches = [&](const WindowCandidateTarget& target)
			{
				return CommandCurrent(command) && Handle(target.role) == target.hwnd
					&& records_[RoleIndex(target.role)].generation.load(std::memory_order_acquire) == target.generation
					&& IsWindow(target.hwnd);
			};
			for (std::size_t i = 0; i < candidate.count; ++i)
			{
				const auto& target = candidate.targets[i];
				if (!identityMatches(target)) { SetLastError(ERROR_CANCELLED); return false; }
				if (WhiteboardWindowMode() && target.visibility == WindowCandidateVisibility::Show) return false;
				if (shutdownRequested_.load(std::memory_order_acquire)
					&& (target.applyBounds || target.promote || target.visibility != WindowCandidateVisibility::Hide)) return false;
				Command operation;
				operation.role = target.role;
				operation.stillDesired = [&] { return identityMatches(target); };
				RECT before{};
				if (!GetWindowRect(target.hwnd, &before)) return false;
				if (target.applyBounds && !EqualRect(&before, &target.bounds))
				{
					operation.type = CommandType::SetBounds;
					operation.bounds = target.bounds;
					if (!Execute(operation)) return false;
					if (work.candidate.measured) candidateBoundsChanges_.fetch_add(1, std::memory_order_relaxed);
				}
				if (!identityMatches(target)) return false;
				if (target.visibility != WindowCandidateVisibility::Preserve)
				{
					const bool visible = target.visibility == WindowCandidateVisibility::Show;
					if ((IsWindowVisible(target.hwnd) != FALSE) != visible)
					{
						operation.type = visible ? CommandType::Show : CommandType::Hide;
						if (!Execute(operation)) return false;
						if (work.candidate.measured) candidateVisibilityChanges_.fetch_add(1, std::memory_order_relaxed);
					}
				}
				if (target.promote)
				{
					if (!identityMatches(target) || !IsPpt(target.role) || !PlacePptBelowBar(target.hwnd)) return false;
					if (work.candidate.measured) candidatePromotes_.fetch_add(1, std::memory_order_relaxed);
				}
			}
			// pair 两个成员全部真实读回后才确认；半完成留给既有恢复事务撤回。
			for (std::size_t i = 0; i < candidate.count; ++i)
			{
				const auto& target = candidate.targets[i];
				if (!identityMatches(target)) return false;
				const auto actual = ReadNativeSurface(target.role);
				if (!actual.known || ((target.applyBounds || target.verifyBounds) && !EqualRect(&actual.bounds, &target.bounds))
					|| (target.visibility != WindowCandidateVisibility::Preserve
						&& actual.visible != (target.visibility == WindowCandidateVisibility::Show))
					|| (target.visibility == WindowCandidateVisibility::Show && actual.iconic))
				{ SetLastError(ERROR_GEN_FAILURE); return false; }
			}
			return CommandCurrent(command);
		}

		[[nodiscard]] bool ApplyWhiteboardCandidate(const Command& command)
		{
			using Action = WhiteboardCandidateAction;
			const auto id = command.workspacePolicy.revision;
			const WhiteboardWindowLogContext log{ id, SettingOwnerEnvironment::Whiteboard };
			auto& current = records_[RoleIndex(WindowRole::Whiteboard)];
			const HWND old = current.hwnd.load();
			auto& next = candidateRecord_;
			const HWND hwnd = next.hwnd.load();
			if (command.whiteboardIdentity)
			{
				if (shutdownRequested_.load() || !old || !IsWindowVisible(old) || IsIconic(old)) return false;
				if (!hwnd)
				{
					if (!current.activeSpec) return false;
					auto spec = *current.activeSpec;
					spec.exStyle &= ~WS_EX_NOREDIRECTIONBITMAP;
					spec.visible = false;
					RECT bounds{};
					const auto started = WhiteboardLogClock::now();
					if (!WhiteboardMonitorBounds(bounds))
					{
						const DWORD error = GetLastError();
						LogWhiteboardLifecycle("create", log, error ? error : ERROR_GEN_FAILURE, started, nullptr, CurrentWhiteboardLogState());
						return false;
					}
					if (!candidateMachine_.Begin(id)) return false;
					spec.x = bounds.left;
					spec.y = bounds.top;
					spec.width = bounds.right - bounds.left;
					spec.height = bounds.bottom - bounds.top;
					bool created = false;
					try { created = CreateWindowFor(spec, nullptr, GetCurrentThreadId(), {}, true, log); }
					catch (...)
					{
						LogWhiteboardLifecycle("create", log, ERROR_NOT_ENOUGH_MEMORY, started, nullptr, CurrentWhiteboardLogState());
					}
					if (!created || !candidateNative_->BeginTransition(next.hwnd.load(), id, WhiteboardWindowState::Shown))
					{
						DestroyWindowFor(WindowRole::Whiteboard, &next, log);
						candidateMachine_ = {};
						return false;
					}
				}
				if (!candidateMachine_.Allows(id, Action::Show)) return false;
				*command.whiteboardIdentity = { next.hwnd.load(), next.generation.load(), !hwnd };
				return true;
			}

			const auto action = command.candidateAction;
			if (id == retiredCandidateTransaction_ && action == retiredCandidateAction_ &&
				command.identityWindow == retiredCandidate_.hwnd && command.identityGeneration == retiredCandidate_.generation)
			{
				// 提交后的销毁可重试。此槽随后可能已被新候选使用，不能误销毁下一代。
				if (action == Action::Commit && hwnd && current.hwnd.load() == retiredCandidate_.hwnd &&
					next.generation.load() < retiredCandidate_.generation)
					DestroyWindowFor(WindowRole::Whiteboard, &next, log);
				return !next.hwnd.load() || next.generation.load() > retiredCandidate_.generation;
			}
			if (!hwnd || !old || command.identityWindow != hwnd || command.identityGeneration != next.generation.load() ||
				!candidateMachine_.Allows(id, action)) return false;
			const HWND setting = Handle(WindowRole::Setting);
			const HWND owner = setting ? GetWindow(setting, GW_OWNER) : nullptr;
			switch (action)
			{
			case Action::Show:
				if (!candidateNative_->ApplyTransition(hwnd, id)) return false;
				break;
			case Action::PrepareCommit:
				if (owner == old || !IsWindowVisible(hwnd)) return false;
				// 设置已改挂，保留旧 HWND 到绘制线程退休旧会话。
				whiteboardNative_->fullscreen.reset();
				whiteboardNative_->SetView(old, false, false, id);
				if (IsWindowVisible(old)) return false;
				candidateNative_->fullscreen = shellFullscreen_;
				candidateNative_->PublishFullscreen(hwnd);
				break;
			case Action::Restore:
				candidateNative_->fullscreen.reset();
				whiteboardNative_->fullscreen = shellFullscreen_;
				whiteboardNative_->SetView(old, true, false, id);
				whiteboardNative_->PublishFullscreen(old);
				if (!IsWindowVisible(old) || IsIconic(old)) return false;
				break;
			case Action::Hide:
				if (!IsWindowVisible(old) || owner == hwnd) return false;
				candidateNative_->SetView(hwnd, false, false, id);
				if (IsWindowVisible(hwnd)) return false;
				candidateNative_->applied = false;
				break;
			case Action::Commit:
			{
				if (owner == old || IsWindowVisible(old) || !IsWindowVisible(hwnd)) return false;
				// 多屏 6：旧白板随后销毁，挂在它下面的副屏白板一并退休；新白板的副屏由产品按新 owner 重新请求
				// （无重定向位可能不同，不能改挂复用）。
				DestroySecondaryWhiteboards();
				// 消息通道、光标和 WndProc 上下文都随原 HWND 存活；窗口类的注销责任属于当前角色。
				std::swap(whiteboardNative_, candidateNative_);
				current.activeSpec.swap(next.activeSpec);
				whiteboardNative_->spec = &*current.activeSpec;
				candidateNative_->spec = &*next.activeSpec;
				current.channel.swap(next.channel);
				std::swap(current.messagesBound, next.messagesBound);
				std::swap(current.lifecycleActive, next.lifecycleActive);
				const auto oldGeneration = current.generation.exchange(next.generation.load());
				current.hwnd.store(hwnd);
				next.hwnd.store(old);
				next.generation.store(oldGeneration);
				(void)whiteboardNative_->FinishTransition(hwnd, id, true);
				break;
			}
			case Action::Discard:
				if (owner == hwnd || !IsWindowVisible(old)) return false;
				break;
			}
			if (action == Action::Commit || action == Action::Discard)
			{
				DestroyWindowFor(WindowRole::Whiteboard, &next, log);
				if (next.hwnd.load() && action == Action::Discard) return false;
				retiredCandidateTransaction_ = id;
				retiredCandidate_ = { command.identityWindow, command.identityGeneration };
				retiredCandidateAction_ = action;
			}
			candidateMachine_.Applied(action);
			return action != Action::Commit || !next.hwnd.load();
		}

		[[nodiscard]] bool Execute(const Command& command)
		{
			// 启动调用已超时的排队刷新不能在 owner 恢复后重新修改窗口层级。
			if (!CommandCurrent(command)) return false;
			if (IsTopmostRaiseSuspended(command.type)) return true;
			if (command.type == CommandType::HideAll)
				return HideUserWindowsInGroup(IsSetting(command.role));
			if (shutdownRequested_.load(std::memory_order_acquire))
			{
				// 旧队列中的显示事务不能越过正式退出；隐藏和销毁仍可排空。
				if (command.type == CommandType::Show ||
					command.type == CommandType::Create ||
					command.type == CommandType::PrepareWorkspacePolicy || command.type == CommandType::CompleteWorkspacePolicy ||
					command.type == CommandType::DesktopGroupVisibility || command.type == CommandType::WhiteboardTransition ||
					(command.type == CommandType::SetDrawpadSurfaceVisibility &&
						command.drawpadVisibility != DrawpadSurfaceVisibility::Hidden))
					return false;
			}
			// 这些事务可能需要处理一组 HWND，不能被单角色 HWND 前置检查短路。
			if (command.type == CommandType::WorkspaceRootRaise)
			{
				// 离开白板时活动环境还未提交，只能使用本次事务明确指定的目的环境。
				const auto destination = command.enabled ? Detail::RootRaiseEnvironment::Ppt : Detail::RootRaiseEnvironment::Desktop;
				return RootRaiseSucceeded(RaiseEnvironmentRoot(destination, command.trigger, command.workspacePolicy.revision, &command));
			}
			if (command.type == CommandType::ApplyCandidate) return ApplyCandidate(command);
			if (command.type == CommandType::PrepareWorkspacePolicy) return ApplyPrepareWorkspacePolicy(command);
			if (command.type == CommandType::CompleteWorkspacePolicy) return ApplyCompleteWorkspacePolicy(command);
			if (command.type == CommandType::DesktopGroupVisibility)
				return ApplyDesktopGroupVisibility(command);
			if (command.type == CommandType::SetOverlayTopmost)
			{
				overlayTopmost_.store(command.enabled, std::memory_order_release);
				return RefreshOverlayGroup(command.trigger, &command);
			}
			if (command.type == CommandType::SetOverlayFullscreen)
			{
				overlayFullscreen_.store(command.enabled, std::memory_order_release);
				return RefreshOverlayGroup(command.trigger, &command);
			}
			if (command.type == CommandType::CancelPointerCapture)
				return ApplyCancelPointerCapture();
			if (command.type == CommandType::ReconcileSecondaryCanvases)
				return ApplySecondaryCanvasPairs(command);
			if (command.type == CommandType::SecondaryCanvasStyle)
				return ApplySecondaryCanvasStyle(command);
			if (command.type == CommandType::SecondaryMagnifierVisibility)
				return ApplySecondaryMagnifierVisibility(command);
			if (command.type == CommandType::SecondaryMagnifierStep)
				return ApplySecondaryMagnifierStep(command);
			if (command.type == CommandType::ReconcileSecondaryWhiteboards)
				return ApplySecondaryWhiteboards(command);
			auto* record = Record(command.role);
			const HWND hwnd = record ? record->hwnd.load(std::memory_order_acquire) : nullptr;
			if (command.type == CommandType::WhiteboardTransition)
			{
				using Action = WhiteboardTransitionAction;
				using State = WhiteboardWindowState;
				if (!hwnd || hwnd != command.identityWindow || WindowGeneration(command.role) != command.identityGeneration)
					return false;
				const auto id = command.workspacePolicy.revision;
				switch (command.whiteboardAction)
				{
				case Action::BeginShow: return whiteboardNative_->BeginTransition(hwnd, id, State::Shown);
				case Action::BeginMinimize: return whiteboardNative_->BeginTransition(hwnd, id, State::Minimized);
				case Action::BeginClose: return whiteboardNative_->BeginTransition(hwnd, id, State::Closed);
				case Action::Apply: return whiteboardNative_->ApplyTransition(hwnd, id);
				case Action::Rollback: return whiteboardNative_->FinishTransition(hwnd, id, false);
				case Action::Commit: return whiteboardNative_->FinishTransition(hwnd, id, true);
				}
				return false;
			}
			if (command.type == CommandType::WhiteboardCandidate) return ApplyWhiteboardCandidate(command);
			if (command.type == CommandType::DestroyWhiteboard)
				return !hwnd || (hwnd == command.identityWindow && WindowGeneration(command.role) == command.identityGeneration &&
					DestroyDynamic(command.role, command.whiteboardLog));
			if (command.whiteboardIdentity)
			{
				if (!hwnd)
				{
					auto spec = specs_[RoleIndex(WindowRole::Whiteboard)].value_or(WindowSpec{});
					spec.role = WindowRole::Whiteboard;
					spec.style = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX;
					spec.exStyle = WS_EX_APPWINDOW | (command.enabled ? WS_EX_NOREDIRECTIONBITMAP : 0);
					spec.background = nullptr;
					spec.visible = false;
					RECT bounds{};
					const auto started = WhiteboardLogClock::now();
					if (!WhiteboardMonitorBounds(bounds))
					{
						const DWORD error = GetLastError();
						LogWhiteboardLifecycle("create", command.whiteboardLog, error ? error : ERROR_GEN_FAILURE,
							started, nullptr, CurrentWhiteboardLogState());
						return false;
					}
					spec.x = bounds.left;
					spec.y = bounds.top;
					spec.width = bounds.right - bounds.left;
					spec.height = bounds.bottom - bounds.top;
					try { if (!CreateDynamic(spec, command.whiteboardLog)) return false; }
					catch (...)
					{
						LogWhiteboardLifecycle("create", command.whiteboardLog, ERROR_NOT_ENOUGH_MEMORY,
							started, nullptr, CurrentWhiteboardLogState());
						throw;
					}
				}
				*command.whiteboardIdentity = { Handle(command.role), WindowGeneration(command.role), !hwnd };
				return true;
			}
			if (command.type == CommandType::Create)
				return command.spec && CreateDynamic(*command.spec);
			if (command.type == CommandType::Destroy)
				return DestroyDynamic(command.role);
			if (command.type != CommandType::RefreshTopmost
				&& (!record || !hwnd || !IsWindow(hwnd)))
			{
				ReportCommandResult(command, false,
					ERROR_INVALID_WINDOW_HANDLE, hwnd);
				return false;
			}

			switch (command.type)
			{
			case CommandType::Create:
			case CommandType::Destroy:
			case CommandType::SetOverlayTopmost:
			case CommandType::SetOverlayFullscreen:
				return false;
			case CommandType::Show:
			{
				if (WhiteboardWindowMode() && command.role != WindowRole::Whiteboard && !IsSetting(command.role))
					return false;
				if (IsCanvas(command.role) && !EnsureCanvasPolicy()) return false;
				bool succeeded = true;
				DWORD error = ERROR_SUCCESS;
				if (IsSetting(command.role))
				{
					ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
					if (GetWindow(hwnd, GW_OWNER)
						&& GetWindow(hwnd, GW_OWNER) == Handle(WindowRole::Drawpad))
					{
						// 只调整当前继承窗口带内的顺序，不独立设置 TOPMOST。
						SetLastError(ERROR_SUCCESS);
						succeeded = SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
							SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE;
						if (!succeeded)
						{
							error = GetLastError();
							if (error == ERROR_SUCCESS) error = ERROR_GEN_FAILURE;
						}
					}
					// Setting 是普通应用窗口；每次打开都交还键盘焦点。
					(void)SetForegroundWindow(hwnd);
					(void)SetActiveWindow(hwnd);
					(void)SetFocus(hwnd);
				}
				else
				{
					if (!IsWindowVisible(hwnd))
					{
						ShowWindow(hwnd, SW_SHOWNOACTIVATE);
						// 首次显示只维护目标与 Bar 的相对位置；普通 Show 不是整组 promote。
						const HWND bar = Handle(WindowRole::Bar);
						if (IsPpt(command.role) && bar && IsWindow(bar))
							succeeded = SetWindowPos(hwnd, bar, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE;
						if (!succeeded) error = GetLastError();
					}

					if (succeeded && IsPpt(command.role) && !IsWindowVisible(hwnd))
					{
						succeeded = false;
						error = ERROR_GEN_FAILURE;
					}
				}
				if (shutdownRequested_.load(std::memory_order_acquire))
				{
					if (IsSetting(command.role)) (void)HideSettingWindow(hwnd);
					else ShowWindow(hwnd, SW_HIDE);
					return false;
				}
				ReportCommandResult(command, succeeded,
					error == ERROR_SUCCESS && !succeeded ? ERROR_GEN_FAILURE : error,
					hwnd);
				return succeeded;
			}
			case CommandType::Hide:
				if (IsCanvas(command.role))
					Detail::NoteCanvasRecoveryHidden(record->canvasPolicy.recoveryVisible,
						record->canvasPolicy.recoveryIconic);
				if (IsSetting(command.role))
				{
					const bool hidden = HideSettingWindow(hwnd);
					const DWORD error = hidden ? ERROR_SUCCESS : GetLastError();
					ReportCommandResult(command, hidden, error, hwnd);
					return hidden;
				}
				if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
				if (IsWindowVisible(hwnd))
				{
					ReportCommandResult(command, false, ERROR_GEN_FAILURE, hwnd);
					return false;
				}
				ReportCommandResult(command, true, ERROR_SUCCESS, hwnd);
				return true;
			case CommandType::HideAll:
				return false;
			case CommandType::SetDrawpadSurfaceVisibility:
			{
				// 提交前在窗口 owner thread 复核版本，过期退出不能撤销新笔的 capture。
				if (command.stillDesired && !command.stillDesired()) return false;
				if (command.drawpadVisibility != DrawpadSurfaceVisibility::Hidden &&
					shutdownRequested_.load(std::memory_order_acquire)) return false;
				SetLastError(ERROR_SUCCESS);
				const bool succeeded = command.drawpadHandoff ? ApplyDrawpadHandoff(command) :
					ApplyDrawpadSurfaceVisibility(command.drawpadVisibility);
				DWORD error = succeeded ? ERROR_SUCCESS : GetLastError();
				if (!succeeded && error == ERROR_SUCCESS) error = ERROR_GEN_FAILURE;
				ReportCommandResult(command, succeeded, error, hwnd);
				return succeeded;
			}
			case CommandType::SetBounds:
			{
				RECT before{};
				if (command.role != WindowRole::Drawpad && GetWindowRect(hwnd, &before) && EqualRect(&before, &command.bounds)) return true;
				SetLastError(ERROR_SUCCESS);
				if (IsUiPopup(command.role))
					presentationRevisions_[RoleIndex(command.role)].fetch_add(1, std::memory_order_acq_rel);
				const bool succeeded = command.role == WindowRole::Drawpad
					? ApplyDrawpadBounds(command.bounds)
					: SetWindowPos(hwnd, nullptr, command.bounds.left,
						command.bounds.top, command.bounds.right - command.bounds.left,
						command.bounds.bottom - command.bounds.top,
						SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
				DWORD error = succeeded ? ERROR_SUCCESS : GetLastError();
				bool applied = succeeded;
				if (applied && IsPpt(command.role))
				{
					RECT actual{};
					applied = GetWindowRect(hwnd, &actual) != FALSE
						&& EqualRect(&actual, &command.bounds) != FALSE;
					if (!applied) error = ERROR_GEN_FAILURE;
				}
				if (!applied && error == ERROR_SUCCESS) error = ERROR_GEN_FAILURE;
				ReportCommandResult(command, applied, error, hwnd);
				return applied;
			}
			case CommandType::SetClickThrough:
			{
				struct Operations
				{
					HWND hwnd;
					const Command& command;
					const Impl& owner;
					bool StillDesired() const
					{
						if (owner.CommandCurrent(command)) return true;
						SetLastError(ERROR_CANCELLED);
						return false;
					}
					bool ReadStyle(LONG_PTR& style) const noexcept
					{
						SetLastError(ERROR_SUCCESS);
						style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
						return style != 0 || GetLastError() == ERROR_SUCCESS;
					}
					bool WriteStyle(LONG_PTR style) const noexcept
					{
						SetLastError(ERROR_SUCCESS);
						return SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style) != 0
							|| GetLastError() == ERROR_SUCCESS;
					}
					bool CommitStyle() const noexcept
					{
						return SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
							SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
							SWP_NOACTIVATE | SWP_FRAMECHANGED) != FALSE;
					}
				} operations{ hwnd, command, *this };
				const bool applied = Detail::ApplyCanvasClickThrough(command.enabled,
					record->clickThroughFramePending, record->clickThroughApplying, operations);
				const DWORD error = applied ? ERROR_SUCCESS : GetLastError();
				ReportCommandResult(command, applied, !applied && !error ? ERROR_GEN_FAILURE : error, hwnd);
				return applied;
			}
			case CommandType::SetSettingOwnedByDrawpad:
			{
				const HWND drawpad = Handle(WindowRole::Drawpad);
				if (command.enabled && !command.settingOwner && (!drawpad || !IsWindow(drawpad)))
				{
					ReportCommandResult(command, false,
						ERROR_INVALID_WINDOW_HANDLE, hwnd);
					return false;
				}

				const HWND desiredOwner = command.settingOwner.value_or(
					command.enabled ? drawpad : nullptr);
				const HWND previousOwner = GetWindow(hwnd, GW_OWNER);
				bool succeeded = true;
				DWORD error = ERROR_SUCCESS;
				if (previousOwner != desiredOwner)
				{
					// GWLP_HWNDPARENT 对顶层窗口修改的是 owner，保留 Fluent frame；命令在 Setting 线程执行。
					SetLastError(ERROR_SUCCESS);
					const LONG_PTR previous = SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT,
						reinterpret_cast<LONG_PTR>(desiredOwner));
					error = GetLastError();
					succeeded = previous != 0 || error == ERROR_SUCCESS;
					if (succeeded && GetWindow(hwnd, GW_OWNER) != desiredOwner)
					{
						succeeded = false;
						error = ERROR_GEN_FAILURE;
					}
				}

				// 从桌面置顶树改挂独立白板时，设置随新 owner 回到普通窗口层级。
				const bool leaveTopmost = command.identityRole == WindowRole::Whiteboard
					&& (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST);
				if (succeeded && (!command.enabled || leaveTopmost))
				{
					SetLastError(ERROR_SUCCESS);
					succeeded = SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
						SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) != FALSE;
					if (!succeeded)
					{
						error = GetLastError();
						if (error == ERROR_SUCCESS) error = ERROR_GEN_FAILURE;
					}
				}

				if (!succeeded && GetWindow(hwnd, GW_OWNER) != previousOwner)
				{
					// 后半段失败时恢复原 owner，禁止留下只完成一半的窗口关系。
					SetLastError(ERROR_SUCCESS);
					const LONG_PTR restored = SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT,
						reinterpret_cast<LONG_PTR>(previousOwner));
					const DWORD rollbackError = GetLastError();
					if ((restored == 0 && rollbackError != ERROR_SUCCESS) ||
						GetWindow(hwnd, GW_OWNER) != previousOwner)
						error = rollbackError == ERROR_SUCCESS
							? ERROR_GEN_FAILURE : rollbackError;
				}
				ReportCommandResult(command, succeeded, error, hwnd);
				return succeeded;
			}
			case CommandType::SetExtendedStyleFlags:
			{
				LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
				exStyle |= static_cast<LONG_PTR>(command.setMask);
				exStyle &= ~static_cast<LONG_PTR>(command.clearMask);
				SetLastError(ERROR_SUCCESS);
				const LONG_PTR previous = SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);
				if (!previous && GetLastError() != ERROR_SUCCESS) return false;
				if (!SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
					SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
					SWP_NOACTIVATE | SWP_FRAMECHANGED)) return false;
				// 某些 DComp HWND 会拒绝清除 NOREDIRECTIONBITMAP；写后核对，禁止误报后端切换成功。
				SetLastError(ERROR_SUCCESS);
				const LONG_PTR applied = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
				if (!applied && GetLastError() != ERROR_SUCCESS) return false;
				return (applied & static_cast<LONG_PTR>(command.setMask)) ==
					static_cast<LONG_PTR>(command.setMask) &&
					(applied & static_cast<LONG_PTR>(command.clearMask)) == 0;
			}
			case CommandType::RefreshTopmost:
			case CommandType::PromotePpt:
			{
				const bool promote = command.type == CommandType::PromotePpt;
				if (promote && !IsPpt(command.role)) return false;
				SetLastError(ERROR_SUCCESS);
				const bool succeeded = promote ? PlacePptBelowBar(hwnd)
					: RefreshOverlayGroup(command.trigger, &command);
				const DWORD error = succeeded ? ERROR_SUCCESS : GetLastError();
				if (topmostRefreshSuspended_.load(std::memory_order_acquire)) return true;
				ReportCommandResult(command, succeeded, error, hwnd);
				SetLastError(error);
				return succeeded;
			}

			case CommandType::BindMessages:
				if (!record->channel) return false;
				if (record->messagesBound)
					(void)record->channel->Unbind(hwnd);
				record->messagesBound = record->channel->Bind(hwnd, command.bindOptions);
				return record->messagesBound;
			case CommandType::UnbindMessages:
				if (!record->channel || !record->messagesBound) return false;
				record->messagesBound = !record->channel->Unbind(hwnd);
				return !record->messagesBound;
			case CommandType::CaptureEnvironmentSnapshot:
			case CommandType::CaptureDiagnosticSnapshot: // 由 ExecuteTracked 的只读分支处理。
			case CommandType::Count:
				return false;
			}
			return false;
		}

		[[nodiscard]] bool HideSettingWindow(HWND hwnd) noexcept
		{
			DWORD error = ERROR_SUCCESS;
			// 仅在 HWND owner thread 收束设置自己的捕获，不影响已转交给主栏/画布的输入。
			if (GetCapture() == hwnd)
			{
				SetLastError(ERROR_SUCCESS);
				const bool released = ReleaseCapture() != FALSE;
				const DWORD releaseError = released ? ERROR_SUCCESS : GetLastError();
				if (GetCapture() == hwnd)
					error = releaseError == ERROR_SUCCESS ? ERROR_GEN_FAILURE : releaseError;
			}
			ShowWindow(hwnd, SW_HIDE);
			if (IsWindowVisible(hwnd) && error == ERROR_SUCCESS) error = ERROR_GEN_FAILURE;
			SetLastError(error);
			return error == ERROR_SUCCESS;
		}

		[[nodiscard]] bool HideUserWindowsInGroup(bool settingGroup) noexcept
		{
			if (settingGroup)
			{
				if (const HWND hwnd = Handle(WindowRole::Setting); hwnd && IsWindow(hwnd))
					return HideSettingWindow(hwnd);
				return true;
			}

			constexpr WindowRole overlayRoles[] = {
				WindowRole::MagnifierHost,
				WindowRole::MagnifierChild,
				WindowRole::DrawpadPresentation,
				WindowRole::Drawpad,
				WindowRole::PptBottomLeft,
				WindowRole::PptBottomRight,
				WindowRole::PptMiddleLeft,
				WindowRole::PptMiddleRight,
				WindowRole::Bar,
				WindowRole::Whiteboard,
			};
			bool hidden = true;
			const HWND captured = GetCapture();
			if (captured)
			{
				for (const auto role : overlayRoles)
				{
					if (Handle(role) != captured) continue;
					// 隐藏透明画布前撤销本 owner 的 capture，避免退出期继续吞掉桌面输入。
					if (!ReleaseCapture() && GetCapture() == captured)
						hidden = false;
					break;
				}
			}
			// 多屏 6：副屏白板同样立即撤下（句柄已不是原窗口的记录不碰，留给同步清理）。
			for (const auto& board : secondaryWhiteboards_)
				if (const HWND hwnd = board->window.hwnd.load(std::memory_order_acquire); RecordWindowCurrent(board->window))
				{
					if (GetCapture() == hwnd && !ReleaseCapture() && GetCapture() == hwnd) hidden = false;
					ShowWindow(hwnd, SW_HIDE);
					if (IsWindowVisible(hwnd)) hidden = false;
				}
			// 多屏 9：先撤下全部副屏放大镜（控件与宿主），再撤画布，避免先露出没有墨迹的冻结画面。
			for (const auto& pair : secondaryCanvases_)
				for (const HWND hwnd : { pair->magnifierChild.hwnd.load(std::memory_order_acquire), pair->magnifierHost.hwnd.load(std::memory_order_acquire) })
				{
					if (!hwnd || !IsWindow(hwnd)) continue;
					ShowWindow(hwnd, SW_HIDE);
					if (IsWindowVisible(hwnd)) hidden = false;
				}
			// 多屏 5：副屏画布对同样立即撤下并释放捕获；之后的同步因主画布已隐藏而保持隐藏。
			for (const auto& pair : secondaryCanvases_)
				for (const HWND hwnd : { pair->drawpad.hwnd.load(std::memory_order_acquire), pair->presentation.hwnd.load(std::memory_order_acquire) })
				{
					if (!hwnd || !IsWindow(hwnd)) continue;
					if (GetCapture() == hwnd && !ReleaseCapture() && GetCapture() == hwnd) hidden = false;
					ShowWindow(hwnd, SW_HIDE);
					if (IsWindowVisible(hwnd)) hidden = false;
				}
			for (const auto role : overlayRoles)
			{
				if (IsCanvas(role))
					Detail::NoteCanvasRecoveryHidden(records_[RoleIndex(role)].canvasPolicy.recoveryVisible,
						records_[RoleIndex(role)].canvasPolicy.recoveryIconic);
				if (const HWND hwnd = Handle(role); hwnd && IsWindow(hwnd))
				{
					ShowWindow(hwnd, SW_HIDE);
					if (IsWindowVisible(hwnd)) hidden = false;
				}
			}
			return hidden;
		}

		[[nodiscard]] bool ApplyDrawpadHandoff(const Command& command) noexcept
		{
			if (WhiteboardWindowMode() ||
				canvasPolicyDirty_ || canvasPolicyRetry_ || canvasPolicyApplying_ ||
				command.drawpadVisibility == DrawpadSurfaceVisibility::Hidden) return false;
			const bool primary = command.drawpadVisibility == DrawpadSurfaceVisibility::Primary;
			const HWND target = Handle(primary ? WindowRole::Drawpad : WindowRole::DrawpadPresentation);
			const HWND source = Handle(primary ? WindowRole::DrawpadPresentation : WindowRole::Drawpad);
			const bool retire = command.drawpadHandoff->step == DrawpadHandoffStep::RetireSource;
			const bool show = !retire;
			const HWND changed = retire ? source : target;
			const HWND retained = retire ? target : source;
			if (!IsWindowVisible(retained)) return false;
			if (retire && !primary && GetCapture() == source && !ReleaseCapture() && GetCapture() == source)
				return false;
			// 释放 capture 可能发生重入。只对这一步的窗口操作，失败回滚也只恢复这个 HWND。
			if (!CommandCurrent(command) || !IsWindowVisible(retained)) return false;
			if ((IsWindowVisible(changed) != FALSE) != show)
			{
				if (!SetWindowPos(changed, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE |
					SWP_NOZORDER | SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW))) return false;
			}
			return IsWindowVisible(retained) && (IsWindowVisible(changed) != FALSE) == show;
		}

		[[nodiscard]] bool ApplyDrawpadSurfaceVisibility(
			DrawpadSurfaceVisibility visibility) noexcept
		{
			if (WhiteboardWindowMode() && visibility != DrawpadSurfaceVisibility::Hidden) return false;
			const HWND primary = Handle(WindowRole::Drawpad);
			const HWND presentation = Handle(WindowRole::DrawpadPresentation);
			const bool wasPrimaryVisible = primary && IsWindowVisible(primary);
			const bool wasPresentationVisible = presentation && IsWindowVisible(presentation);
			const auto complete = [&](bool succeeded, DWORD error) noexcept
			{
				// 只在可见性变化或失败时采样窗口快照，并恢复 Win32 错误供命令层记录。
				const bool changed = wasPrimaryVisible !=
					(primary && IsWindowVisible(primary)) || wasPresentationVisible !=
					(presentation && IsWindowVisible(presentation));
				if (!succeeded || changed)
					LogDrawpadSurfaceState(succeeded ? L"visibility-applied"
						: L"visibility-failed", visibility, error, primary, presentation);
				SetLastError(error);
				return succeeded;
			};
			if (!primary || !presentation || !IsWindow(primary) || !IsWindow(presentation))
			{
				return complete(false, ERROR_INVALID_WINDOW_HANDLE);
			}
			if (visibility == DrawpadSurfaceVisibility::Hidden)
				for (const auto role : { WindowRole::DrawpadPresentation, WindowRole::Drawpad })
					Detail::NoteCanvasRecoveryHidden(records_[RoleIndex(role)].canvasPolicy.recoveryVisible,
						records_[RoleIndex(role)].canvasPolicy.recoveryIconic);
			if (visibility != DrawpadSurfaceVisibility::Hidden && !EnsureCanvasPolicy())
				return complete(false, GetLastError());
			// ULW 单窗口选择态主画布保持可见但已穿透：WS_EX_TRANSPARENT 不会解除既有捕获，同样要释放。
			const bool primaryPassesThrough = visibility == DrawpadSurfaceVisibility::Primary
				&& (GetWindowLongPtrW(primary, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0;
			// 窗口保持可见时 Pointer 隐式捕获仍会递交按住中的 Move；在 owner 线程同步取消画布接触（并释放鼠标捕获）。
			if (primaryPassesThrough) (void)SendMessageW(primary, WM_CANCELMODE, 0, 0);
			if ((visibility != DrawpadSurfaceVisibility::Primary || primaryPassesThrough) && GetCapture() == primary)
			{
				// 仅释放本次要撤下（或转为穿透）的主画布捕获，不向主栏或分页控件广播取消消息。
				if (!ReleaseCapture() && GetCapture() == primary)
				{
					const DWORD error = GetLastError();
					ShowWindow(primary, SW_HIDE);
					ShowWindow(presentation, SW_HIDE);
					return complete(false,
						error == ERROR_SUCCESS ? ERROR_GEN_FAILURE : error);
				}
			}

			const auto matchesVisibility = [&]() noexcept
			{
				return (IsWindowVisible(primary) != FALSE) ==
					(visibility == DrawpadSurfaceVisibility::Primary) &&
					(IsWindowVisible(presentation) != FALSE) ==
					(visibility == DrawpadSurfaceVisibility::Presentation);
			};
			DWORD deferredError = ERROR_SUCCESS;
			HDWP positions = BeginDeferWindowPos(2);
			if (positions)
			{
				const UINT primaryFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
					SWP_NOACTIVATE | (visibility == DrawpadSurfaceVisibility::Primary
						? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
				const UINT presentationFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
					SWP_NOACTIVATE | (visibility == DrawpadSurfaceVisibility::Presentation
						? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
				positions = DeferWindowPos(positions, primary, nullptr,
					0, 0, 0, 0, primaryFlags);
				if (!positions)
					deferredError = GetLastError();
				else
				{
					positions = DeferWindowPos(positions, presentation, nullptr,
						0, 0, 0, 0, presentationFlags);
					if (!positions) deferredError = GetLastError();
				}
			}
			else deferredError = GetLastError();
			if (positions)
			{
				if (EndDeferWindowPos(positions))
				{
					if (visibility != DrawpadSurfaceVisibility::Hidden &&
						shutdownRequested_.load(std::memory_order_acquire))
					{
						ShowWindow(primary, SW_HIDE);
						ShowWindow(presentation, SW_HIDE);
						return complete(false, ERROR_OPERATION_ABORTED);
					}
					// USER32 返回成功后仍读回两窗；旧主窗可见会继续拦截桌面输入。
					if (matchesVisibility()) return complete(true, ERROR_SUCCESS);
					deferredError = ERROR_GEN_FAILURE;
				}
				else deferredError = GetLastError();
			}

			// 批量切换失败时先清空两窗可见性，再显示唯一目标，禁止 alpha 叠加。
			ShowWindow(primary, SW_HIDE);
			ShowWindow(presentation, SW_HIDE);
			if (visibility != DrawpadSurfaceVisibility::Hidden &&
				shutdownRequested_.load(std::memory_order_acquire))
			{
				return complete(false, ERROR_OPERATION_ABORTED);
			}
			if (visibility == DrawpadSurfaceVisibility::Primary)
				ShowWindow(primary, SW_SHOWNOACTIVATE);
			else if (visibility == DrawpadSurfaceVisibility::Presentation)
				ShowWindow(presentation, SW_SHOWNOACTIVATE);
			if (matchesVisibility())
			{
				return complete(true, ERROR_SUCCESS);
			}
			// 目标表面失败时保留安全的双隐藏状态，由状态线程按最新版本重试。
			ShowWindow(primary, SW_HIDE);
			ShowWindow(presentation, SW_HIDE);
			return complete(false, deferredError == ERROR_SUCCESS
				? ERROR_GEN_FAILURE : deferredError);
		}

		[[nodiscard]] bool ApplyDrawpadBounds(const RECT& bounds) noexcept
		{
			const HWND primary = Handle(WindowRole::Drawpad);
			const HWND presentation = Handle(WindowRole::DrawpadPresentation);
			if (!primary || !presentation || !IsWindow(primary) || !IsWindow(presentation))
			{
				SetLastError(ERROR_INVALID_WINDOW_HANDLE);
				return false;
			}
			const int width = bounds.right - bounds.left;
			const int height = bounds.bottom - bounds.top;
			HDWP positions = BeginDeferWindowPos(2);
			if (!positions) return false;
			positions = DeferWindowPos(positions, primary, nullptr,
				bounds.left, bounds.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
			if (positions)
				positions = DeferWindowPos(positions, presentation, nullptr,
					bounds.left, bounds.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
			const bool positioned = positions && EndDeferWindowPos(positions) != FALSE;
			const DWORD positionError = positioned ? ERROR_SUCCESS : GetLastError();
			if (positioned)
			{
				// 多屏 2/9：定格放大镜随主画布窗口对的宿主屏（如 PPT 在副屏放映），沿用“底部保留 1 像素”的约定；尽力而为，不影响画布移屏结果。
				const HWND host = Handle(WindowRole::MagnifierHost);
				const HWND child = Handle(WindowRole::MagnifierChild);
				if (host && IsWindow(host))
					(void)SetWindowPos(host, nullptr, bounds.left, bounds.top, width, (std::max)(1, height - 1),
						SWP_NOZORDER | SWP_NOACTIVATE);
				if (child && IsWindow(child))
					(void)SetWindowPos(child, nullptr, 0, 0, width, (std::max)(1, height - 1), SWP_NOZORDER | SWP_NOACTIVATE);
			}
			// USER32 批量移动可能部分失败，仍按两窗真实 RECT 重新计算裁剪。
			const bool policyApplied = EnsureCanvasPolicy();
			if (!positioned) SetLastError(positionError);
			return positioned && policyApplied;
		}

		[[nodiscard]] bool CreateDynamic(const WindowSpec& spec, WhiteboardWindowLogContext log = {})
		{
			if (Handle(spec.role) || !CanChangeChainRole(spec.role))
				return false;

			HWND owner = nullptr;
			if (spec.role == WindowRole::MagnifierChild)
			{
				owner = Handle(WindowRole::MagnifierHost);
				if (!owner) return false;
			}
			else if (spec.role == WindowRole::DisplayObserver)
			{
				owner = nullptr;
			}
			else if (IsUiPopup(spec.role))
			{
				owner = Handle(WindowRole::Drawpad);
				if (!owner) return false;
			}
			else if (spec.role == WindowRole::DrawpadPresentation)
			{
				owner = Handle(WindowRole::MagnifierHost);
			}
			else if (spec.role == WindowRole::Drawpad)
			{
				owner = Handle(WindowRole::DrawpadPresentation);
				if (!owner) return false;
			}
			else if (!IsSetting(spec.role) && spec.role != WindowRole::Whiteboard)
			{
				constexpr WindowRole chain[] = {
					WindowRole::MagnifierHost,
					WindowRole::DrawpadPresentation,
					WindowRole::Drawpad,
				};
				const int position = OverlayChainPosition(spec.role);
				for (int index = position - 1; index >= 0; --index)
				{
					if ((owner = Handle(chain[index]))) break;
				}
			}

			if (!CreateWindowFor(spec, owner, GetCurrentThreadId(), {}, false, log))
				return false;
			if (spec.role != WindowRole::Whiteboard) specs_[RoleIndex(spec.role)] = spec;
			configured_[RoleIndex(spec.role)].store(true, std::memory_order_release);
			return true;
		}

		[[nodiscard]] bool DestroyDynamic(WindowRole role, WhiteboardWindowLogContext log = {})
		{
			if (!Handle(role) || !CanChangeChainRole(role))
				return false;
			// 多屏 5：副屏画布对以主 DrawpadPresentation 为 owner，系统会连带销毁；先按旁表正常退休。
			if (role == WindowRole::DrawpadPresentation) DestroySecondaryCanvases();
			if (role == WindowRole::Whiteboard)
			{
				const auto started = WhiteboardLogClock::now();
				const HWND setting = Handle(WindowRole::Setting);
				if (setting && GetWindow(setting, GW_OWNER) == Handle(role))
				{
					LogWhiteboardLifecycle("destroy", log, ERROR_BUSY, started, nullptr, CurrentWhiteboardLogState());
					SetLastError(ERROR_BUSY);
					return false;
				}
			}
			DestroyWindowFor(role, nullptr, log);
			if (Handle(role)) return false;
			configured_[RoleIndex(role)].store(false, std::memory_order_release);
			return true;
		}

			[[nodiscard]] bool CanChangeChainRole(WindowRole role) const noexcept
			{
			const int position = OverlayChainPosition(role);
			if (position < 0)
				return true;
			constexpr WindowRole chain[] = {
				WindowRole::MagnifierHost,
				WindowRole::DrawpadPresentation,
				WindowRole::Drawpad,
			};
			for (int index = position + 1; index < static_cast<int>(std::size(chain)); ++index)
			{
				if (Handle(chain[index])) return false;
			}
			if (role == WindowRole::Drawpad)
			{
				for (auto popup = WindowRole::PptBottomLeft;
					popup <= WindowRole::Bar;
					popup = static_cast<WindowRole>(static_cast<unsigned>(popup) + 1))
					if (Handle(popup)) return false;
			}
			if (role == WindowRole::MagnifierHost && Handle(WindowRole::MagnifierChild))
				return false;
			return true;
		}

		// ---- 多屏 5：副屏画布窗口对（旁表，仿白板候选 candidateRecord_，不占角色槽） ----
		// 层级决定：副屏两窗都以主屏 DrawpadPresentation 为 owner（与主 Drawpad 同为它的 owned 窗口），并显式排在
		// 主 Drawpad 之下。主栏、翻页窗与挂入画布链的设置窗都以主 Drawpad 为 owner，恒在主 Drawpad 之上，因而也在
		// 全部副屏画布之上（主栏拖到副屏时同样成立）。根置顶只抬根，owned 窗口之间的相对次序可能被系统重排，
		// 所以建窗后与每次成功抬根后都重新排一次；置顶带随 owner 链继承，不单独设 TOPMOST。
		struct SecondaryCanvasRecord
		{
			std::wstring identity;
			RECT bounds{};
			WindowRecord presentation, drawpad;
			// 多屏 9：该屏定格放大镜。宿主以主 MagnifierHost 为 owner、排在主 DrawpadPresentation 之下
			// （即该屏画布对之下，与主屏 Mag -> 画布对的关系一致）；控件是宿主的子窗口。
			WindowRecord magnifierHost, magnifierChild;
			// 退休中或移屏失败的窗口对只保留、不显示（见 SecondaryCanvasRequest::retiring），等产品确认 Draw3 已释放后销毁。
			bool retiring = false, geometryFailed = false;
		};
		// 副屏显隐与穿透只跟随这些输入；每轮消息循环末尾比较，变化时才收敛。
		struct SecondarySyncKey
		{
			bool primaryShown = false, presentationShown = false;
			bool primaryTransparent = true, presentationTransparent = true;
			LONG left = 0, top = 0, right = 0, bottom = 0;
			bool suppressed = true, keepNonFullscreen = false;
			bool operator==(const SecondarySyncKey&) const = default;
		};
		struct SecondaryClickThroughOperations
		{
			HWND hwnd;
			bool StillDesired() const noexcept { return IsWindow(hwnd) != FALSE; }
			bool ReadStyle(LONG_PTR& style) const noexcept
			{
				SetLastError(ERROR_SUCCESS);
				style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
				return style != 0 || GetLastError() == ERROR_SUCCESS;
			}
			bool WriteStyle(LONG_PTR style) const noexcept
			{
				SetLastError(ERROR_SUCCESS);
				return SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style) != 0 || GetLastError() == ERROR_SUCCESS;
			}
			bool CommitStyle() const noexcept
			{
				return SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
					SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) != FALSE;
			}
		};

		static void LogSecondaryCanvas(const wchar_t* operation, const std::wstring& identity, const RECT& bounds,
			HWND drawpad, HWND presentation, std::uint64_t generation, DWORD error = ERROR_SUCCESS) noexcept
		{
			wchar_t diagnostic[512]{};
			swprintf_s(diagnostic, L"[SecondaryCanvas] op=%s identity=%.200s drawpad=0x%llX presentation=0x%llX "
				L"generation=%llu bounds=(%ld,%ld,%ld,%ld) error=%lu\n", operation, identity.c_str(),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(drawpad)),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(presentation)),
				static_cast<unsigned long long>(generation), bounds.left, bounds.top, bounds.right, bounds.bottom, error);
			WriteWindowDiagnostic(diagnostic, false, error ? Inkeys::Log::Level::Warn : Inkeys::Log::Level::Info);
		}
		static void LogSecondaryCanvas(const wchar_t* operation, const SecondaryCanvasRecord& pair, DWORD error = ERROR_SUCCESS) noexcept
		{
			LogSecondaryCanvas(operation, pair.identity, pair.bounds, pair.drawpad.hwnd.load(std::memory_order_acquire),
				pair.presentation.hwnd.load(std::memory_order_acquire), pair.drawpad.generation.load(std::memory_order_acquire), error);
		}

		void PublishSecondaryCanvasSnapshot() noexcept
		{
			std::vector<SecondaryCanvasPair> pairs;
			try
			{
				pairs.reserve(secondaryCanvases_.size());
				for (const auto& pair : secondaryCanvases_)
					pairs.push_back({ pair->identity, pair->bounds, pair->drawpad.hwnd.load(std::memory_order_acquire),
						pair->presentation.hwnd.load(std::memory_order_acquire), pair->drawpad.generation.load(std::memory_order_acquire),
						pair->magnifierHost.hwnd.load(std::memory_order_acquire), pair->magnifierChild.hwnd.load(std::memory_order_acquire),
						pair->magnifierHost.generation.load(std::memory_order_acquire), pair->retiring, pair->geometryFailed });
			}
			catch (...) { pairs.clear(); } // 分配失败时宁可发布空集合（Draw3 只保留主目标），不发布半份。
			std::scoped_lock lock(secondarySnapshotMutex_, secondaryPresentedMutex_);
			secondarySnapshot_.swap(pairs);
			// 首帧回报只对仍在旁表中的副屏 Drawpad 有效。
			std::erase_if(secondaryPresented_, [this](const std::pair<HWND, std::uint64_t>& entry)
			{
				return std::none_of(secondarySnapshot_.begin(), secondarySnapshot_.end(),
					[&](const SecondaryCanvasPair& pair) { return pair.drawpad == entry.first && pair.generation == entry.second; });
			});
		}

		void PlaceSecondaryCanvases() noexcept
		{
			if (secondaryCanvases_.empty() || topmostRefreshSuspended_.load(std::memory_order_acquire)) return;
			const HWND anchor = Handle(WindowRole::Drawpad);
			if (!anchor || !IsWindow(anchor)) return;
			// 先放辅助窗再放 Drawpad，结果为 主 Drawpad > 副屏 Drawpad > 副屏辅助窗 > 主 DrawpadPresentation。
			// 不加 SWP_NOOWNERZORDER：窗口专项中带此标志的两次运行，之后对根的 HWND_TOPMOST 抬升都只把 owned 窗口带进置顶带、
			// 根本身留在非置顶带底部；去掉后多次运行未复现，相对次序断言照常成立（该现象在本机无副屏时也偶发，属系统层面）。
			for (const auto& pair : secondaryCanvases_)
				for (const HWND hwnd : { pair->presentation.hwnd.load(std::memory_order_acquire), pair->drawpad.hwnd.load(std::memory_order_acquire) })
					if (hwnd && IsWindow(hwnd))
						(void)SetWindowPos(hwnd, anchor, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			// 多屏 9：副屏放大镜宿主排在本屏画布对的下层窗口（辅助窗）之下、主放大镜之上：在该屏画布之下、其他应用之上。
			// 显示宿主时还会再排一次并核对（ApplySecondaryMagnifierVisibility）。
			for (const auto& pair : secondaryCanvases_)
			{
				const HWND host = pair->magnifierHost.hwnd.load(std::memory_order_acquire);
				const HWND lower = pair->presentation.hwnd.load(std::memory_order_acquire);
				if (host && lower && IsWindow(host) && IsWindow(lower))
					(void)SetWindowPos(host, lower, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			}
		}

		[[nodiscard]] bool ApplySecondaryCanvasPolicy(WindowRecord& record, bool presentation) noexcept
		{
			auto& policy = record.canvasPolicy;
			const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
			if (!hwnd || !IsWindow(hwnd) || !policy.initialized) return false;
			// 与主画布同一规则（NonRude 与底行裁剪），但每窗按自身所在屏取 rcMonitor；失败由调用方保持隐藏并重试。
			Detail::CanvasPolicyKey key{ .hwnd = hwnd, .whiteboard = false,
				.keepNonFullscreen = Detail::ResolveCanvasKeepNonFullscreen(false, presentation,
					drawpadNonFullscreen_.load(std::memory_order_acquire)
					|| drawpadSelectionNonFullscreen_.load(std::memory_order_acquire)) };
			MONITORINFO monitor{ sizeof(monitor) };
			if (!GetWindowRect(hwnd, &key.bounds)
				|| !GetMonitorInfoW(MonitorFromRect(&key.bounds, MONITOR_DEFAULTTONEAREST), &monitor))
				return false;
			key.monitor = monitor.rcMonitor;
			if (!Detail::CanvasPolicyNeedsUpdate(policy.applied, key)) return true;
			Detail::CanvasRegion region;
			if (Detail::BuildCanvasRegion(key, policy.originalRegion.Get(), region)
				&& SetCanvasNonRude(hwnd, Detail::CanvasNonRudeValue(key.keepNonFullscreen, policy.originalNonRude))
				&& SetCanvasRegion(hwnd, region.Get()))
			{
				policy.applied = key;
				return true;
			}
			policy.applied.reset();
			return false;
		}

		void DestroySecondaryCanvas(SecondaryCanvasRecord& pair) noexcept
		{
			LogSecondaryCanvas(L"destroy", pair);
			const HWND drawpad = pair.drawpad.hwnd.load(std::memory_order_acquire);
			for (auto* record : { &pair.drawpad, &pair.presentation })
				if (const HWND hwnd = record->hwnd.load(std::memory_order_acquire); hwnd && GetCapture() == hwnd)
					(void)ReleaseCapture();
			// 多屏 9：先退休该屏放大镜（控件随宿主销毁，仍按记录逐个清理）。
			DestroyWindowFor(WindowRole::MagnifierChild, &pair.magnifierChild);
			DestroyWindowFor(WindowRole::MagnifierHost, &pair.magnifierHost);
			DestroyWindowFor(WindowRole::Drawpad, &pair.drawpad);
			DestroyWindowFor(WindowRole::DrawpadPresentation, &pair.presentation);
			try
			{
				std::scoped_lock lock(secondaryPresentedMutex_);
				std::erase_if(secondaryPresented_, [drawpad](const std::pair<HWND, std::uint64_t>& entry) { return entry.first == drawpad; });
			}
			catch (...) {}
		}

		void DestroySecondaryCanvases() noexcept
		{
			if (secondaryCanvases_.empty()) return;
			for (auto& pair : secondaryCanvases_) DestroySecondaryCanvas(*pair);
			secondaryCanvases_.clear();
			secondarySyncedKey_.reset();
			PublishSecondaryCanvasSnapshot();
		}

		[[nodiscard]] std::unique_ptr<SecondaryCanvasRecord> CreateSecondaryCanvas(const SecondaryCanvasRequest& request, HWND owner)
		{
			const auto& drawpadSpec = records_[RoleIndex(WindowRole::Drawpad)].activeSpec;
			const auto& presentationSpec = records_[RoleIndex(WindowRole::DrawpadPresentation)].activeSpec;
			if (!drawpadSpec || !presentationSpec) return {};
			// 照抄主画布对规格（窗口类、样式、窗口过程与消息绑定），只换几何与创建回调：不运行 beforeCreate/destroyed，
			// 也不触发主 Drawpad 的句柄发布。两份规格先备好，建窗之后不再分配。
			const auto prepare = [&request](WindowSpec spec)
			{
				spec.x = request.bounds.left;
				spec.y = request.bounds.top;
				spec.width = request.bounds.right - request.bounds.left;
				spec.height = request.bounds.bottom - request.bounds.top;
				spec.visible = false;
				spec.beforeCreate = {};
				spec.created = std::move(spec.secondaryCanvasCreated);
				spec.secondaryCanvasCreated = {};
				spec.destroyed = {};
				return spec;
			};
			auto pair = std::make_unique<SecondaryCanvasRecord>();
			pair->identity = request.identity;
			pair->bounds = request.bounds;
			const auto presentation = prepare(*presentationSpec);
			const auto drawpad = prepare(*drawpadSpec);
			const DWORD thread = GetCurrentThreadId();
			bool created = false;
			try { created = CreateWindowFor(presentation, owner, thread, {}, false, {}, &pair->presentation); }
			catch (...) {}
			if (!created) return {};
			created = false;
			try { created = CreateWindowFor(drawpad, owner, thread, {}, false, {}, &pair->drawpad); }
			catch (...) {}
			if (!created)
			{
				DestroyWindowFor(WindowRole::DrawpadPresentation, &pair->presentation);
				return {};
			}
			(void)CreateSecondaryMagnifier(*pair);
			return pair;
		}

		// 多屏 9：主放大镜存在时为该屏建一组定格放大镜（规格照抄主放大镜，只换几何与创建回调）。
		// 失败只记日志并留空：该屏画布照常工作，定格事务因宿主组不完整而整体拒绝进入。
		// 返回 true 表示该屏放大镜齐全，或主放大镜不可用而无需建（Magnification 不可用时不阻塞画布）。
		[[nodiscard]] bool SecondaryMagnifierExpected() const noexcept
		{
			const HWND rootHost = Handle(WindowRole::MagnifierHost);
			return rootHost && IsWindow(rootHost) && Handle(WindowRole::MagnifierChild)
				&& records_[RoleIndex(WindowRole::MagnifierHost)].activeSpec && records_[RoleIndex(WindowRole::MagnifierChild)].activeSpec;
		}
		[[nodiscard]] static bool SecondaryMagnifierPresent(const SecondaryCanvasRecord& pair) noexcept
		{
			const HWND host = pair.magnifierHost.hwnd.load(std::memory_order_acquire);
			const HWND child = pair.magnifierChild.hwnd.load(std::memory_order_acquire);
			return host && child && IsWindow(host) && IsWindow(child) && GetParent(child) == host;
		}
		[[nodiscard]] bool CreateSecondaryMagnifier(SecondaryCanvasRecord& pair) noexcept
		{
			if (!SecondaryMagnifierExpected()) return true;
			if (SecondaryMagnifierPresent(pair)) return true;
			// 残缺的旧记录（只剩宿主或控件）先清理再重建。
			DestroyWindowFor(WindowRole::MagnifierChild, &pair.magnifierChild);
			DestroyWindowFor(WindowRole::MagnifierHost, &pair.magnifierHost);
			const HWND rootHost = Handle(WindowRole::MagnifierHost);
			const auto& hostSpec = records_[RoleIndex(WindowRole::MagnifierHost)].activeSpec;
			const auto& childSpec = records_[RoleIndex(WindowRole::MagnifierChild)].activeSpec;
			const int width = pair.bounds.right - pair.bounds.left;
			// 与主放大镜相同：宿主比屏幕少 1 像素高，源矩形为 {L, T, R-1, B-1}。
			const int height = (std::max)(1, static_cast<int>(pair.bounds.bottom - pair.bounds.top) - 1);
			try
			{
				const auto prepare = [width, height](WindowSpec spec, int x, int y)
				{
					spec.x = x;
					spec.y = y;
					spec.width = width;
					spec.height = height;
					spec.visible = false;
					spec.beforeCreate = {};
					spec.created = std::move(spec.secondaryCanvasCreated);
					spec.secondaryCanvasCreated = {};
					spec.destroyed = {};
					return spec;
				};
				const auto host = prepare(*hostSpec, pair.bounds.left, pair.bounds.top);
				const auto child = prepare(*childSpec, 0, 0);
				const DWORD thread = GetCurrentThreadId();
				if (CreateWindowFor(host, rootHost, thread, {}, false, {}, &pair.magnifierHost)
					&& CreateWindowFor(child, pair.magnifierHost.hwnd.load(std::memory_order_acquire), thread, {}, false, {}, &pair.magnifierChild))
					return true;
			}
			catch (...) {}
			LogSecondaryCanvas(L"magnifier-create-failed", pair, GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
			DestroyWindowFor(WindowRole::MagnifierChild, &pair.magnifierChild);
			DestroyWindowFor(WindowRole::MagnifierHost, &pair.magnifierHost);
			return false;
		}

		[[nodiscard]] bool MoveSecondaryCanvas(SecondaryCanvasRecord& pair, const RECT& bounds) noexcept
		{
			const HWND drawpad = pair.drawpad.hwnd.load(std::memory_order_acquire);
			const HWND presentation = pair.presentation.hwnd.load(std::memory_order_acquire);
			if (!drawpad || !presentation || !IsWindow(drawpad) || !IsWindow(presentation)) return false;
			// 先撤下再移屏：旧裁剪区与新几何不一致时不能露出；随后由同步按主画布状态重新显示。
			for (const HWND hwnd : { drawpad, presentation })
			{
				if (GetCapture() == hwnd) (void)ReleaseCapture();
				ShowWindow(hwnd, SW_HIDE);
			}
			const int width = bounds.right - bounds.left;
			const int height = bounds.bottom - bounds.top;
			HDWP positions = BeginDeferWindowPos(2);
			if (positions)
				positions = DeferWindowPos(positions, drawpad, nullptr, bounds.left, bounds.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
			if (positions)
				positions = DeferWindowPos(positions, presentation, nullptr, bounds.left, bounds.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
			if (!positions || !EndDeferWindowPos(positions)) return false;
			// 多屏 9：放大镜宿主随屏移动；先撤下，旧帧不得出现在新位置（定格已由产品侧先退出）。
			// 宿主或控件任一移屏失败都按失败返回，由调用方保留旧窗口并标记移屏失败（销毁重建由产品在 Draw3 释放后发起）。
			if (const HWND host = pair.magnifierHost.hwnd.load(std::memory_order_acquire); host && IsWindow(host))
			{
				ShowWindow(host, SW_HIDE);
				const int magnifierHeight = (std::max)(1, height - 1);
				if (!SetWindowPos(host, nullptr, bounds.left, bounds.top, width, magnifierHeight, SWP_NOZORDER | SWP_NOACTIVATE))
					return false;
				const HWND child = pair.magnifierChild.hwnd.load(std::memory_order_acquire);
				if (!child || !IsWindow(child) || !SetWindowPos(child, nullptr, 0, 0, width, magnifierHeight, SWP_NOZORDER | SWP_NOACTIVATE))
					return false;
			}
			pair.bounds = bounds;
			return true;
		}

		[[nodiscard]] bool ApplySecondaryCanvasPairs(const Command& command)
		{
			if (!command.secondaryCanvases || secondaryApplying_) { SetLastError(ERROR_BUSY); return false; }
			struct Scope { bool& active; explicit Scope(bool& value) noexcept : active(value) { active = true; } ~Scope() { active = false; } } scope(secondaryApplying_);
			const auto& desired = *command.secondaryCanvases;
			const HWND owner = Handle(WindowRole::DrawpadPresentation);
			// 主画布对齐全且不在退出时才新建或保留；否则只销毁（主画布链重建后由下一次请求重建）。
			// 退休项例外：窗口仍存活就原样保留，等产品确认 Draw3 已释放其会话后再从请求中去掉、销毁。
			const bool available = owner && IsWindow(owner) && Handle(WindowRole::Drawpad)
				&& !shutdownRequested_.load(std::memory_order_acquire);
			std::vector<const SecondaryCanvasRequest*> wanted;
			for (const auto& item : desired)
				if ((available || item.retiring) && !item.identity.empty() && !IsRectEmpty(&item.bounds) && std::none_of(wanted.begin(), wanted.end(),
					[&](const SecondaryCanvasRequest* other) { return other->identity == item.identity; }))
					wanted.push_back(&item); // 重复身份只认第一项。
			// 先预留容量：建窗之后的 push_back 不能因分配失败丢掉已创建的 HWND。
			secondaryCanvases_.reserve(secondaryCanvases_.size() + wanted.size());
			bool succeeded = true, changed = false;
			for (auto it = secondaryCanvases_.begin(); it != secondaryCanvases_.end();)
			{
				auto& pair = **it;
				const HWND drawpad = pair.drawpad.hwnd.load(std::memory_order_acquire);
				const HWND presentation = pair.presentation.hwnd.load(std::memory_order_acquire);
				const auto request = std::find_if(wanted.begin(), wanted.end(),
					[&](const SecondaryCanvasRequest* item) { return item->identity == pair.identity; });
				const bool keep = request != wanted.end()
					&& drawpad && presentation && IsWindow(drawpad) && IsWindow(presentation)
					&& ((*request)->retiring || (GetWindow(drawpad, GW_OWNER) == owner && GetWindow(presentation, GW_OWNER) == owner));
				if (keep) { ++it; continue; }
				DestroySecondaryCanvas(pair);
				it = secondaryCanvases_.erase(it);
				changed = true;
			}
			for (const auto* request : wanted)
			{
				if (!CommandCurrent(command)) break; // 已被新请求取代：剩余部分交给新请求。
				const auto existing = std::find_if(secondaryCanvases_.begin(), secondaryCanvases_.end(),
					[&](const auto& pair) { return pair->identity == request->identity; });
				if (request->retiring)
				{
					// 退休：保留并由本轮末尾的同步撤下；不移屏、不补建放大镜，不存在时也不新建。
					if (existing != secondaryCanvases_.end() && !(*existing)->retiring)
					{
						(*existing)->retiring = true;
						changed = true;
						LogSecondaryCanvas(L"retire", **existing);
					}
					continue;
				}
				if (existing != secondaryCanvases_.end())
				{
					// 请求即完整期望：产品不会撤回退休，万一收到普通项就按它复用。
					if ((*existing)->retiring) { (*existing)->retiring = false; changed = true; }
					if (EqualRect(&(*existing)->bounds, &request->bounds) && !(*existing)->geometryFailed)
					{
						// 多屏 9：放大镜曾建窗失败（或被连带销毁）的屏，在同一拓扑下补建；成功后重新发布快照。
						if (SecondaryMagnifierExpected() && !SecondaryMagnifierPresent(**existing))
						{
							if (CreateSecondaryMagnifier(**existing)) { changed = true; LogSecondaryCanvas(L"magnifier-recreate", **existing); }
							else succeeded = false;
						}
						continue;
					}
					changed = true;
					if (MoveSecondaryCanvas(**existing, request->bounds))
					{
						(*existing)->geometryFailed = false;
						LogSecondaryCanvas(L"move", **existing);
						// 放大镜移屏后仍缺失时只记失败（画布照常可用），由同期望重发补建。
						if (!CreateSecondaryMagnifier(**existing)) succeeded = false;
						continue;
					}
					// 移屏失败：Draw3 可能仍持有这对窗口的会话，不能在这里销毁。保留旧窗口并标记（同步按失败隐藏），
					// 回执失败；产品据快照撤出发布、等 Draw3 确认释放后再销毁重建。
					(*existing)->geometryFailed = true;
					LogSecondaryCanvas(L"move-failed", **existing, GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
					succeeded = false;
					continue;
				}
				std::unique_ptr<SecondaryCanvasRecord> created;
				try { created = CreateSecondaryCanvas(*request, owner); }
				catch (...) {}
				if (!created)
				{
					LogSecondaryCanvas(L"create-failed", request->identity, request->bounds, nullptr, nullptr, 0,
						GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
					succeeded = false;
					continue;
				}
				LogSecondaryCanvas(L"create", *created);
				secondaryCanvases_.push_back(std::move(created));
				changed = true;
			}
			if (changed)
			{
				PublishSecondaryCanvasSnapshot();
				PlaceSecondaryCanvases();
			}
			// 新建与移屏后的窗口都先隐藏，由本轮消息循环末尾的同步按主画布状态显示。
			secondarySyncPending_ = true;
			if (!succeeded) SetLastError(ERROR_GEN_FAILURE);
			return succeeded && CommandCurrent(command);
		}

		// 多屏 9：按（宿主, 代次）找当前副屏放大镜；宿主与控件都须存活且控件仍是宿主的子窗口，否则视为已退休或被复用。
		[[nodiscard]] SecondaryCanvasRecord* FindSecondaryMagnifier(const Command& command) const noexcept
		{
			for (const auto& pair : secondaryCanvases_)
			{
				const HWND host = pair->magnifierHost.hwnd.load(std::memory_order_acquire);
				const HWND child = pair->magnifierChild.hwnd.load(std::memory_order_acquire);
				if (!host || host != command.identityWindow
					|| pair->magnifierHost.generation.load(std::memory_order_acquire) != command.identityGeneration) continue;
				if (!IsWindow(host) || !child || !IsWindow(child) || GetParent(child) != host) return nullptr;
				return pair.get();
			}
			return nullptr;
		}
		// hwnd 是否在 anchor 之下（沿 Z 序从 anchor 往下找）。
		[[nodiscard]] static bool IsBelowInZOrder(HWND hwnd, HWND anchor) noexcept
		{
			int steps = 0;
			for (HWND next = GetWindow(anchor, GW_HWNDNEXT); next && steps < 4096; next = GetWindow(next, GW_HWNDNEXT), ++steps)
				if (next == hwnd) return true;
			return false;
		}

		[[nodiscard]] bool ApplySecondaryMagnifierVisibility(const Command& command)
		{
			auto* pair = FindSecondaryMagnifier(command);
			if (!pair) { SetLastError(ERROR_INVALID_WINDOW_HANDLE); return false; }
			const HWND host = pair->magnifierHost.hwnd.load(std::memory_order_acquire);
			const HWND child = pair->magnifierChild.hwnd.load(std::memory_order_acquire);
			const bool show = command.enabled;
			if (!show)
			{
				ShowWindow(child, SW_HIDE);
				ShowWindow(host, SW_HIDE);
				if (IsWindowVisible(host)) { SetLastError(ERROR_GEN_FAILURE); return false; }
				return true;
			}
			// 与主放大镜的 Show 一致：白板或退出期间不显示；退休中或移屏失败的屏同样不显示。
			if (WhiteboardWindowMode() || shutdownRequested_.load(std::memory_order_acquire) || pair->retiring || pair->geometryFailed)
			{ SetLastError(ERROR_CANCELLED); return false; }
			// 显示前把宿主排在该屏画布对的下层窗口（辅助窗）之下并核对；做不到就保持隐藏并失败，
			// 不能让冻结画面盖住该屏画布。
			const HWND lower = pair->presentation.hwnd.load(std::memory_order_acquire);
			const auto ordered = [&] { return lower && IsWindow(lower) && IsBelowInZOrder(host, lower); };
			if (lower && IsWindow(lower) && !topmostRefreshSuspended_.load(std::memory_order_acquire))
				(void)SetWindowPos(host, lower, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
			if (!ordered()) { ShowWindow(host, SW_HIDE); SetLastError(ERROR_INVALID_WINDOW_HANDLE); return false; }
			ShowWindow(host, SW_SHOWNOACTIVATE);
			ShowWindow(child, SW_SHOWNOACTIVATE);
			if (!IsWindowVisible(host) || !IsWindowVisible(child) || !ordered())
			{
				ShowWindow(host, SW_HIDE);
				SetLastError(ERROR_GEN_FAILURE);
				return false;
			}
			return true;
		}

		[[nodiscard]] bool ApplySecondaryMagnifierStep(const Command& command)
		{
			auto* pair = FindSecondaryMagnifier(command);
			if (!pair || !command.magnifierStep) { SetLastError(ERROR_INVALID_WINDOW_HANDLE); return false; }
			try
			{
				return command.magnifierStep(pair->magnifierHost.hwnd.load(std::memory_order_acquire),
					pair->magnifierChild.hwnd.load(std::memory_order_acquire));
			}
			catch (...) { SetLastError(ERROR_GEN_FAILURE); return false; }
		}

		[[nodiscard]] bool ApplySecondaryCanvasStyle(const Command& command)
		{
			// 只接受旁表中的副屏 Drawpad；写法与主 Drawpad 的 SetExtendedStyleFlags 相同，写后核对。
			const bool known = std::any_of(secondaryCanvases_.begin(), secondaryCanvases_.end(), [&](const auto& pair)
				{ return pair->drawpad.hwnd.load(std::memory_order_acquire) == command.identityWindow; });
			const HWND hwnd = known ? command.identityWindow : nullptr;
			if (!hwnd || !IsWindow(hwnd)) { SetLastError(ERROR_INVALID_WINDOW_HANDLE); return false; }
			LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
			exStyle |= static_cast<LONG_PTR>(command.setMask);
			exStyle &= ~static_cast<LONG_PTR>(command.clearMask);
			SetLastError(ERROR_SUCCESS);
			const LONG_PTR previous = SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);
			if (!previous && GetLastError() != ERROR_SUCCESS) return false;
			// 分层/重定向位决定能否安全显示，变化后重新收敛一次显隐。
			secondarySyncPending_ = true;
			if (!SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED)) return false;
			SetLastError(ERROR_SUCCESS);
			const LONG_PTR applied = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
			if (!applied && GetLastError() != ERROR_SUCCESS) return false;
			return (applied & static_cast<LONG_PTR>(command.setMask)) == static_cast<LONG_PTR>(command.setMask)
				&& (applied & static_cast<LONG_PTR>(command.clearMask)) == 0;
		}

		[[nodiscard]] SecondarySyncKey ReadSecondarySyncKey() const noexcept
		{
			SecondarySyncKey key;
			const HWND primary = Handle(WindowRole::Drawpad);
			const HWND presentation = Handle(WindowRole::DrawpadPresentation);
			const auto shown = [](HWND hwnd) noexcept { return hwnd && IsWindowVisible(hwnd) && !IsIconic(hwnd); };
			// 主窗缺失按穿透处理，副屏不能因此拦截输入。
			const auto transparent = [](HWND hwnd) noexcept
			{ return !hwnd || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0; };
			key.primaryShown = shown(primary);
			key.presentationShown = shown(presentation);
			key.primaryTransparent = transparent(primary);
			key.presentationTransparent = transparent(presentation);
			RECT bounds{};
			if (primary && GetWindowRect(primary, &bounds))
			{
				key.left = bounds.left; key.top = bounds.top;
				key.right = bounds.right; key.bottom = bounds.bottom;
			}
			key.suppressed = secondarySuppressed_.load(std::memory_order_acquire) || WhiteboardWindowMode()
				|| shutdownRequested_.load(std::memory_order_acquire);
			key.keepNonFullscreen = drawpadNonFullscreen_.load(std::memory_order_acquire)
				|| drawpadSelectionNonFullscreen_.load(std::memory_order_acquire);
			return key;
		}

		// 副屏画布跟随主画布对的实际状态：主 Drawpad / DrawpadPresentation 的显隐与穿透原样作用到每一对
		// （Primary / Presentation / Hidden 与选择态穿透一致）；PPT、白板、退出期间或与主画布对同屏时一律隐藏。
		void SyncSecondaryCanvases() noexcept
		{
			if (secondaryApplying_) return; // 重入时保留 pending，由外层结束后的下一轮收敛。
			secondarySyncPending_ = false;
			secondaryRetryAt_.reset();
			if (secondaryCanvases_.empty()) { secondarySyncedKey_.reset(); return; }
			struct Scope { bool& active; explicit Scope(bool& value) noexcept : active(value) { active = true; } ~Scope() { active = false; } } scope(secondaryApplying_);
			const auto key = ReadSecondarySyncKey();
			const RECT primaryBounds{ key.left, key.top, key.right, key.bottom };
			std::vector<std::pair<HWND, std::uint64_t>> presented;
			try
			{
				std::scoped_lock lock(secondaryPresentedMutex_);
				presented = secondaryPresented_;
			}
			catch (...) {}
			bool retry = false, lost = false;
			for (const auto& pair : secondaryCanvases_)
			{
				RECT overlap{};
				// 退休中或移屏失败的窗口对一律隐藏（不再发布给 Draw3，等销毁）。
				const bool hidden = key.suppressed || pair->retiring || pair->geometryFailed
					|| IntersectRect(&overlap, &pair->bounds, &primaryBounds) != FALSE;
				for (const bool drawpad : { false, true })
				{
					auto& record = drawpad ? pair->drawpad : pair->presentation;
					const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
					if (!hwnd || !IsWindow(hwnd)) { lost = true; continue; }
					const bool wasVisible = IsWindowVisible(hwnd) != FALSE;
					const bool wasTransparent = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0;
					// 先同步穿透再收敛显隐：转为穿透或撤下时不留下仍吞输入的窗口。
					// 穿透状态未确认（写样式或 FRAMECHANGED 失败、重入）时一律隐藏，重试成功后再显示。
					SecondaryClickThroughOperations operations{ hwnd };
					const bool inputConfirmed = Detail::ApplyCanvasClickThrough(drawpad ? key.primaryTransparent : key.presentationTransparent,
						record.clickThroughFramePending, record.clickThroughApplying, operations);
					if (!inputConfirmed) retry = true;
					const bool policy = ApplySecondaryCanvasPolicy(record, !drawpad);
					if (!policy) retry = true;
					const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
					// 带重定向表面的 Drawpad 在 Draw3 首帧前没有内容，显示会露出整屏未绘制底色；分层或无重定向表面的窗口不受影响。
					const bool paintable = !drawpad || (style & (WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP)) != 0
						|| std::find(presented.begin(), presented.end(),
							std::pair<HWND, std::uint64_t>{ hwnd, record.generation.load(std::memory_order_acquire) }) != presented.end();
					const bool visible = !hidden && inputConfirmed && policy && paintable
						&& (drawpad ? key.primaryShown : key.presentationShown);
					const bool passThrough = (style & WS_EX_TRANSPARENT) != 0;
					// 与主画布一致：撤下或转为穿透时取消按住中的接触，并释放本窗口持有的鼠标捕获。
					if (wasVisible && !wasTransparent && (!visible || passThrough))
						(void)SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
					if ((!visible || passThrough) && GetCapture() == hwnd) (void)ReleaseCapture();
					if (wasVisible != visible)
						(void)SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
							| (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
					if ((IsWindowVisible(hwnd) != FALSE) != visible)
					{
						if (!visible) ShowWindow(hwnd, SW_HIDE);
						retry = true;
					}
				}
			}
			if (lost)
			{
				// 窗口被系统连带销毁（如 owner 意外退场）：退休记录并发布，产品据快照不符重新请求。
				std::erase_if(secondaryCanvases_, [this](const std::unique_ptr<SecondaryCanvasRecord>& pair)
				{
					const HWND drawpad = pair->drawpad.hwnd.load(std::memory_order_acquire);
					const HWND presentation = pair->presentation.hwnd.load(std::memory_order_acquire);
					if (drawpad && presentation && IsWindow(drawpad) && IsWindow(presentation)) return false;
					DestroySecondaryCanvas(*pair);
					return true;
				});
				PublishSecondaryCanvasSnapshot();
			}
			secondarySyncedKey_ = key;
			if (retry) secondaryRetryAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
		}

		// ---- 多屏 6：副屏白板窗口（旁表，不占角色槽，不走白板角色的窗口过程，也不套用画布策略） ----
		// 以主白板为 owner：任务栏与 Alt+Tab 只有主白板。系统行为：owner 最小化时隐藏 owned 窗口，owner 被 SW_HIDE 时不会，
		// owner 销毁时连带销毁。因此显隐在每轮消息循环末尾按主白板状态显式收敛，主白板销毁或候选提交前先退休。
		struct SecondaryWhiteboardRecord
		{
			std::wstring identity;
			RECT bounds{};
			WindowRecord window;
			bool retiring = false, geometryFailed = false; // 同 SecondaryCanvasRecord
		};
		struct WhiteboardSyncKey
		{
			HWND primary = nullptr;
			bool shown = false;
			bool stale = false; // 有副屏记录已失效（随 owner 销毁、被关闭或句柄被复用）
			bool operator==(const WhiteboardSyncKey&) const = default;
		};
		// 通用建窗路径按角色决定默认类名与少数特殊样式；MagnifierHost 在 CreateWindowFor/DestroyWindowFor 中没有特殊处理，
		// 副屏白板借用其值走通用路径（类名、样式与窗口过程都在规格里显式给出，不进入角色槽）。
		static constexpr WindowRole SecondaryWhiteboardRole = WindowRole::MagnifierHost;

		// 句柄仍是该记录创建的那个窗口：存活、属于记录的 owner 线程，且原生代次属性（建窗时写入）与记录一致。
		// 主白板意外销毁会连带销毁副屏，清理前句柄值可能已被别的窗口复用而 IsWindow 仍成立；不符时只能清理记录，不得再操作该句柄。
		[[nodiscard]] static bool RecordWindowCurrent(const WindowRecord& record) noexcept
		{
			const HWND hwnd = record.hwnd.load(std::memory_order_acquire);
			const auto generation = record.generation.load(std::memory_order_acquire);
			return hwnd && generation && IsWindow(hwnd)
				&& GetWindowThreadProcessId(hwnd, nullptr) == record.threadId.load(std::memory_order_acquire)
				&& reinterpret_cast<UINT_PTR>(GetPropW(hwnd, Detail::WindowGenerationProperty)) == static_cast<UINT_PTR>(generation);
		}

		// 主白板可见、非最小化，且状态机已显示或本次显示事务已应用（T3 起）时副屏才可显示；隐藏准备阶段主白板仍隐藏。
		// 主白板失效（含隐藏时被意外销毁）给出空的 primary，任一副屏记录失效置 stale：键值变化即触发一次同步，
		// 由同步清理失效记录并重新发布快照，不会一直发布已死的句柄。
		[[nodiscard]] WhiteboardSyncKey ReadWhiteboardSyncKey() const noexcept
		{
			WhiteboardSyncKey key;
			key.stale = std::any_of(secondaryWhiteboards_.begin(), secondaryWhiteboards_.end(),
				[](const std::unique_ptr<SecondaryWhiteboardRecord>& record) { return !RecordWindowCurrent(record->window); });
			const auto& primary = records_[RoleIndex(WindowRole::Whiteboard)];
			if (!RecordWindowCurrent(primary)) return key;
			key.primary = primary.hwnd.load(std::memory_order_acquire);
			if (!IsWindowVisible(key.primary) || IsIconic(key.primary)
				|| shutdownRequested_.load(std::memory_order_acquire)) return key;
			const auto& board = *whiteboardNative_;
			key.shown = board.machine.Current() == WhiteboardWindowState::Shown
				|| (board.transaction && board.applied && board.target == WhiteboardWindowState::Shown);
			return key;
		}

		static void LogSecondaryWhiteboard(const wchar_t* operation, const std::wstring& identity, const RECT& bounds,
			HWND hwnd, std::uint64_t generation, DWORD error = ERROR_SUCCESS) noexcept
		{
			wchar_t diagnostic[512]{};
			swprintf_s(diagnostic, L"[SecondaryWhiteboard] op=%s identity=%.200s hwnd=0x%llX generation=%llu "
				L"bounds=(%ld,%ld,%ld,%ld) error=%lu\n", operation, identity.c_str(),
				static_cast<unsigned long long>(reinterpret_cast<UINT_PTR>(hwnd)), static_cast<unsigned long long>(generation),
				bounds.left, bounds.top, bounds.right, bounds.bottom, error);
			WriteWindowDiagnostic(diagnostic, false, error ? Inkeys::Log::Level::Warn : Inkeys::Log::Level::Info);
		}
		static void LogSecondaryWhiteboard(const wchar_t* operation, const SecondaryWhiteboardRecord& record, DWORD error = ERROR_SUCCESS) noexcept
		{
			LogSecondaryWhiteboard(operation, record.identity, record.bounds, record.window.hwnd.load(std::memory_order_acquire),
				record.window.generation.load(std::memory_order_acquire), error);
		}

		void PublishSecondaryWhiteboardSnapshot() noexcept
		{
			std::vector<SecondaryWhiteboardWindow> windows;
			try
			{
				windows.reserve(secondaryWhiteboards_.size());
				for (const auto& board : secondaryWhiteboards_)
					windows.push_back({ board->identity, board->bounds, board->window.hwnd.load(std::memory_order_acquire),
						board->window.generation.load(std::memory_order_acquire), board->retiring, board->geometryFailed });
			}
			catch (...) { windows.clear(); } // 宁可发布空集合，不发布半份。
			std::scoped_lock lock(whiteboardSnapshotMutex_, whiteboardPresentedMutex_);
			whiteboardSnapshot_.swap(windows);
			std::erase_if(whiteboardPresented_, [this](const std::pair<HWND, std::uint64_t>& entry)
			{
				return std::none_of(whiteboardSnapshot_.begin(), whiteboardSnapshot_.end(),
					[&](const SecondaryWhiteboardWindow& window) { return window.hwnd == entry.first && window.generation == entry.second; });
			});
		}

		// 创建或接回设置窗后，副屏白板排在挂到主白板下的设置窗之下（二者同为主白板的 owned 窗口，次序本无保证）。
		void PlaceSecondaryWhiteboards() noexcept
		{
			const HWND board = Handle(WindowRole::Whiteboard);
			const HWND setting = Handle(WindowRole::Setting);
			if (!board || !setting || !IsWindow(setting) || GetWindow(setting, GW_OWNER) != board) return;
			for (const auto& record : secondaryWhiteboards_)
				if (RecordWindowCurrent(record->window))
					(void)SetWindowPos(record->window.hwnd.load(std::memory_order_acquire), setting, 0, 0, 0, 0,
						SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
		}

		void DestroySecondaryWhiteboard(SecondaryWhiteboardRecord& record) noexcept
		{
			const HWND hwnd = record.window.hwnd.load(std::memory_order_acquire);
			const auto generation = record.window.generation.load(std::memory_order_acquire);
			// 句柄已不是本记录的窗口（随 owner 销毁，或已被复用）：只清理记录，不对该句柄做任何原生操作。
			const bool current = RecordWindowCurrent(record.window);
			LogSecondaryWhiteboard(current ? L"destroy" : L"forget-stale", record);
			if (!current) record.window.hwnd.store(nullptr, std::memory_order_release);
			else if (GetCapture() == hwnd) (void)ReleaseCapture();
			DestroyWindowFor(SecondaryWhiteboardRole, &record.window);
			try
			{
				std::scoped_lock lock(whiteboardPresentedMutex_);
				std::erase_if(whiteboardPresented_, [hwnd, generation](const std::pair<HWND, std::uint64_t>& entry)
					{ return entry.first == hwnd && entry.second == generation; });
			}
			catch (...) {}
		}

		void DestroySecondaryWhiteboards() noexcept
		{
			if (secondaryWhiteboards_.empty()) return;
			for (auto& record : secondaryWhiteboards_) DestroySecondaryWhiteboard(*record);
			secondaryWhiteboards_.clear();
			whiteboardSyncedKey_.reset();
			PublishSecondaryWhiteboardSnapshot();
		}

		[[nodiscard]] std::unique_ptr<SecondaryWhiteboardRecord> CreateSecondaryWhiteboard(const SecondaryCanvasRequest& request, HWND owner)
		{
			const auto& boardSpec = records_[RoleIndex(WindowRole::Whiteboard)].activeSpec;
			if (!boardSpec) return {};
			WindowSpec spec;
			spec.role = SecondaryWhiteboardRole;
			spec.className = (boardSpec->className.empty() ? std::wstring(DefaultClassName(WindowRole::Whiteboard))
				: boardSpec->className) + L".Secondary";
			spec.title = boardSpec->title;
			spec.x = request.bounds.left;
			spec.y = request.bounds.top;
			spec.width = request.bounds.right - request.bounds.left;
			spec.height = request.bounds.bottom - request.bounds.top;
			spec.style = WS_POPUP;
			// 无任务栏按钮、点击不激活；无重定向位必须与主白板一致（建窗后不可改，Draw3 按它选呈现路线）。
			spec.exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE
				| (static_cast<DWORD>(GetWindowLongPtrW(owner, GWL_EXSTYLE)) & WS_EX_NOREDIRECTIONBITMAP);
			// 与主白板规格相同的产品窗口过程（转发给 Draw3）；消息不入队，没有队列消费者。
			spec.windowProc = boardSpec->windowProc;
			spec.cursor = boardSpec->cursor;
			spec.visible = false;
			spec.bindMessages = false;
			auto record = std::make_unique<SecondaryWhiteboardRecord>();
			record->identity = request.identity;
			record->bounds = request.bounds;
			bool created = false;
			try { created = CreateWindowFor(spec, owner, GetCurrentThreadId(), {}, false, {}, &record->window); }
			catch (...) {}
			if (!created) return {};
			return record;
		}

		[[nodiscard]] bool MoveSecondaryWhiteboard(SecondaryWhiteboardRecord& record, const RECT& bounds) noexcept
		{
			const HWND hwnd = record.window.hwnd.load(std::memory_order_acquire);
			if (!RecordWindowCurrent(record.window)) return false;
			// 先撤下再移屏，随后由同步按主白板状态重新显示。
			if (GetCapture() == hwnd) (void)ReleaseCapture();
			ShowWindow(hwnd, SW_HIDE);
			if (!SetWindowPos(hwnd, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
				SWP_NOZORDER | SWP_NOACTIVATE)) return false;
			record.bounds = bounds;
			return true;
		}

		[[nodiscard]] bool ApplySecondaryWhiteboards(const Command& command)
		{
			if (!command.secondaryCanvases || whiteboardApplying_) { SetLastError(ERROR_BUSY); return false; }
			struct Scope { bool& active; explicit Scope(bool& value) noexcept : active(value) { active = true; } ~Scope() { active = false; } } scope(whiteboardApplying_);
			const auto& desired = *command.secondaryCanvases;
			const HWND owner = Handle(WindowRole::Whiteboard);
			// 主白板存在且不在退出时才新建或保留；否则只销毁。退休项例外：窗口仍存活就保留到产品确认 Draw3 已释放。
			const bool available = owner && IsWindow(owner) && !shutdownRequested_.load(std::memory_order_acquire);
			const DWORD ownerRedirection = available
				? static_cast<DWORD>(GetWindowLongPtrW(owner, GWL_EXSTYLE)) & WS_EX_NOREDIRECTIONBITMAP : 0;
			std::vector<const SecondaryCanvasRequest*> wanted;
			for (const auto& item : desired)
				if ((available || item.retiring) && !item.identity.empty() && !IsRectEmpty(&item.bounds) && std::none_of(wanted.begin(), wanted.end(),
					[&](const SecondaryCanvasRequest* other) { return other->identity == item.identity; }))
					wanted.push_back(&item); // 重复身份只认第一项。
			secondaryWhiteboards_.reserve(secondaryWhiteboards_.size() + wanted.size());
			bool succeeded = true, changed = false;
			for (auto it = secondaryWhiteboards_.begin(); it != secondaryWhiteboards_.end();)
			{
				auto& record = **it;
				const HWND hwnd = record.window.hwnd.load(std::memory_order_acquire);
				const auto request = std::find_if(wanted.begin(), wanted.end(),
					[&](const SecondaryCanvasRequest* item) { return item->identity == record.identity; });
				// owner 换代（候选提交、重建）或无重定向位与主白板不一致时不能复用（退休项只需仍是原窗口）。
				const bool keep = request != wanted.end() && RecordWindowCurrent(record.window)
					&& ((*request)->retiring || (GetWindow(hwnd, GW_OWNER) == owner
						&& (static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)) & WS_EX_NOREDIRECTIONBITMAP) == ownerRedirection));
				if (keep) { ++it; continue; }
				DestroySecondaryWhiteboard(record);
				it = secondaryWhiteboards_.erase(it);
				changed = true;
			}
			for (const auto* request : wanted)
			{
				if (!CommandCurrent(command)) break; // 已被新请求取代：剩余部分交给新请求。
				const auto existing = std::find_if(secondaryWhiteboards_.begin(), secondaryWhiteboards_.end(),
					[&](const auto& record) { return record->identity == request->identity; });
				if (request->retiring)
				{
					// 退休：保留并由本轮末尾的同步撤下；不移屏，不存在时也不新建。
					if (existing != secondaryWhiteboards_.end() && !(*existing)->retiring)
					{
						(*existing)->retiring = true;
						changed = true;
						LogSecondaryWhiteboard(L"retire", **existing);
					}
					continue;
				}
				if (existing != secondaryWhiteboards_.end())
				{
					if ((*existing)->retiring) { (*existing)->retiring = false; changed = true; }
					if (EqualRect(&(*existing)->bounds, &request->bounds) && !(*existing)->geometryFailed) continue;
					changed = true;
					if (MoveSecondaryWhiteboard(**existing, request->bounds))
					{
						(*existing)->geometryFailed = false;
						LogSecondaryWhiteboard(L"move", **existing);
						continue;
					}
					// 移屏失败：Draw3 可能仍持有其会话，保留旧窗口并标记（同步按失败隐藏），由产品撤出发布、确认释放后销毁重建。
					(*existing)->geometryFailed = true;
					LogSecondaryWhiteboard(L"move-failed", **existing, GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
					succeeded = false;
					continue;
				}
				std::unique_ptr<SecondaryWhiteboardRecord> created;
				try { created = CreateSecondaryWhiteboard(*request, owner); }
				catch (...) {}
				if (!created)
				{
					LogSecondaryWhiteboard(L"create-failed", request->identity, request->bounds, nullptr, 0,
						GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
					succeeded = false;
					continue;
				}
				LogSecondaryWhiteboard(L"create", *created);
				secondaryWhiteboards_.push_back(std::move(created));
				changed = true;
			}
			if (changed)
			{
				PublishSecondaryWhiteboardSnapshot();
				PlaceSecondaryWhiteboards();
			}
			// 新建与移屏后的窗口都先隐藏，等首帧回报后由本轮末尾的同步按主白板状态显示。
			whiteboardSyncPending_ = true;
			if (!succeeded) SetLastError(ERROR_GEN_FAILURE);
			return succeeded && CommandCurrent(command);
		}

		// 副屏白板显示 = 主白板已显示 + 本窗口当前代次已有 Draw3 首帧（不豁免无重定向表面的窗口：DComp 白板副屏在会话建立前没有内容）。
		void SyncSecondaryWhiteboards() noexcept
		{
			if (whiteboardApplying_) return; // 重入时保留 pending。
			whiteboardSyncPending_ = false;
			whiteboardRetryAt_.reset();
			if (secondaryWhiteboards_.empty()) { whiteboardSyncedKey_.reset(); return; }
			struct Scope { bool& active; explicit Scope(bool& value) noexcept : active(value) { active = true; } ~Scope() { active = false; } } scope(whiteboardApplying_);
			const auto key = ReadWhiteboardSyncKey();
			std::vector<std::pair<HWND, std::uint64_t>> presented;
			try
			{
				std::scoped_lock lock(whiteboardPresentedMutex_);
				presented = whiteboardPresented_;
			}
			catch (...) {}
			bool retry = false, lost = false;
			for (const auto& record : secondaryWhiteboards_)
			{
				const HWND hwnd = record->window.hwnd.load(std::memory_order_acquire);
				// 先核对句柄仍是本记录的窗口（线程与原生代次），不符时不做任何原生操作，留给下面清理。
				if (!RecordWindowCurrent(record->window)) { lost = true; continue; }
				const std::pair<HWND, std::uint64_t> entry{ hwnd, record->window.generation.load(std::memory_order_acquire) };
				const bool firstFrame = std::find(presented.begin(), presented.end(), entry) != presented.end();
				const bool visible = key.shown && firstFrame && GetWindow(hwnd, GW_OWNER) == key.primary
					&& !record->retiring && !record->geometryFailed; // 退休中或移屏失败的一律隐藏
				const bool wasVisible = IsWindowVisible(hwnd) != FALSE;
				if (!visible)
				{
					// 撤下时取消按住中的接触并释放本窗口的鼠标捕获。
					if (wasVisible) (void)SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
					if (GetCapture() == hwnd) (void)ReleaseCapture();
				}
				if (wasVisible != visible)
					(void)SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
						| (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
				if ((IsWindowVisible(hwnd) != FALSE) != visible)
				{
					if (!visible) ShowWindow(hwnd, SW_HIDE);
					retry = true;
				}
			}
			if (lost)
			{
				// 被系统连带销毁（owner 意外退场）或句柄已被复用：只清理记录并发布，产品据快照不符重新请求。
				std::erase_if(secondaryWhiteboards_, [this](const std::unique_ptr<SecondaryWhiteboardRecord>& record)
				{
					if (RecordWindowCurrent(record->window)) return false;
					DestroySecondaryWhiteboard(*record);
					return true;
				});
				PublishSecondaryWhiteboardSnapshot();
			}
			// 本次同步后旁表里已没有失效记录：记为 stale=false，之后任何记录再失效都会使键值不同而再触发同步
			// （若照原样记下 stale=true，第二次失效时键值不变，死句柄会一直留在快照里）。
			whiteboardSyncedKey_ = key;
			whiteboardSyncedKey_->stale = false;
			if (retry) whiteboardRetryAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
		}

		NativeEventMailbox promoteEvents_, refreshEvents_;
		std::optional<NativeEventMailbox::Work> pendingPromote_, pendingRefresh_;
		Detail::CommandDeadline nativeEventRetryAt_;
		std::shared_ptr<std::atomic<std::uint64_t>> workspaceNativeRevision_ = std::make_shared<std::atomic<std::uint64_t>>(1);
		bool workspaceProgressPending_ = false;
		std::mutex workspaceObserverMutex_;
		std::condition_variable workspaceObserverCondition_;
		std::function<void()> workspaceProgressObserver_;
		std::size_t workspaceObserverActiveCalls_ = 0;
		static thread_local bool workspaceObserverExecuting_;
		std::atomic<std::uint64_t> presentationLeaseBits_ = 0;
		std::array<std::atomic<std::uint64_t>, RoleCount> presentationRevisions_{};
		std::uint64_t candidateLeaseBlocked_ = 0;
		Detail::CommandDeadline leaseDeferredDeadline_, candidateLeaseDeadline_;
		CandidateMailbox candidateMailbox_;
		std::array<std::optional<CandidateRetirement>, RoleCount> candidateRetirements_{};
		mutable std::mutex surfaceSnapshotsMutex_;
		std::array<WindowSurfaceState, RoleCount> surfaceSnapshots_{};
		std::atomic_bool candidateDiagnosticsEnabled_ = false;
		std::atomic<std::uint64_t> candidatesPublished_ = 0, candidatesCoalesced_ = 0, candidatesStale_ = 0, candidatesExecuted_ = 0;
		std::atomic<std::uint64_t> candidateBoundsChanges_ = 0, candidateVisibilityChanges_ = 0, candidatePromotes_ = 0;
		std::atomic<std::size_t> candidateMaxQueueDepth_ = 0;
		std::size_t messageCapacity_ = 63;
		std::array<std::optional<WindowSpec>, RoleCount> specs_{};
		std::array<std::atomic_bool, RoleCount> configured_{};
		std::unique_ptr<WhiteboardNative> whiteboardNative_ = std::make_unique<WhiteboardNative>();
		std::unique_ptr<WhiteboardNative> candidateNative_ = std::make_unique<WhiteboardNative>();
		WindowRecord candidateRecord_;
		WhiteboardCandidateMachine candidateMachine_;
		WhiteboardWindowIdentity retiredCandidate_{};
		std::uint64_t retiredCandidateTransaction_ = 0;
		WhiteboardCandidateAction retiredCandidateAction_ = WhiteboardCandidateAction::Discard;
		std::array<WindowRecord, RoleCount> records_{};
		std::atomic_bool running_ = false;
		std::atomic_bool shutdownRequested_ = false;
		WindowDiagnosticSnapshot::RootRaise lastRootRaise_;
		std::array<std::array<std::optional<Detail::RootRaiseOutcome>,
			static_cast<std::size_t>(RootRaiseTrigger::Count)>, RoleCount + 1> rootRaiseEdges_{};
		std::atomic_bool topmostRefreshSuspended_ = false; // 崩溃提示期间不再抬升程序窗口（见 SuspendTopmostRefresh）
		std::shared_ptr<Detail::ShellFullscreenState> shellFullscreen_;
		bool whiteboardCreateFailed_ = false, whiteboardDestroyFailed_ = false;
		std::jthread overlayThread_;
		std::jthread settingThread_;
		std::atomic<DWORD> overlayThreadId_ = 0;
		std::atomic<DWORD> settingThreadId_ = 0;
		HANDLE overlayEvent_ = nullptr;
		HANDLE settingEvent_ = nullptr;
		mutable std::shared_mutex wakeEventMutex_; // 保护上面两个事件句柄的建立与关闭（见 WakeOwner）。
		CommandQueue overlayCommands_;
		CommandQueue settingCommands_;
		std::array<bool, 2> commandApplying_{};
		std::array<Detail::WindowSafetyOverride, RoleCount> safetyOverrides_{};
		std::array<bool, 2> safetyCleanupRetry_{};
		std::array<std::optional<Recovery>, 2> commandRecovery_{};
		std::atomic_bool overlayRecoveryActive_ = false;
		std::uint64_t overlaySafetyRevision_ = 0; // owner 内同步安全覆盖序号，不是业务场景版本。
		std::optional<WorkspaceWindowPrepared> preparedWorkspace_;
		std::mutex lifecycleMutex_;
		std::array<std::array<std::atomic<std::uint64_t>, RoleCount>, CommandCount> intentVersions_{};
		static thread_local const Impl* receiptOwner_;
		static thread_local std::shared_ptr<Detail::CommandCompletion> lastReceipt_;
		std::array<std::array<bool, RoleCount>, CommandCount>
			commandFailureActive_{};
			std::atomic_bool overlayTopmost_ = true;
			std::mutex topmostObserverMutex_;
			std::condition_variable topmostObserverCondition_;
			std::function<void()> topmostRefreshObserver_;
			std::size_t topmostObserverActiveCalls_ = 0;
			static thread_local bool topmostObserverExecuting_;
			std::atomic_bool overlayFullscreen_ = false;
			std::atomic_bool desktopGroupHidden_ = false;
			bool canvasPolicyDirty_ = false; // 仅 overlay owner thread 使用。
			bool canvasPolicyApplying_ = false;
			bool canvasPolicyRetry_ = false;
			std::chrono::steady_clock::time_point canvasPolicyRetryAt_{};
			std::atomic_bool drawpadNonFullscreen_ = false; // 设置“桌面画布绘制时使用非全屏窗口”。
			std::atomic_bool drawpadSelectionNonFullscreen_ = false; // ULW 单窗口选择态由 Drawpad 承担穿透。
			std::atomic_bool canvasPolicyRefreshRequested_ = false;
			bool canvasPolicyRefreshPending_ = false; // 仅 overlay owner thread 使用。
			// 多屏 5：副屏画布窗口对旁表只在 overlay owner thread 增删与读写；快照另加锁供任意线程读取。
			std::vector<std::unique_ptr<SecondaryCanvasRecord>> secondaryCanvases_;
			mutable std::mutex secondarySnapshotMutex_;
			std::vector<SecondaryCanvasPair> secondarySnapshot_;
			std::mutex secondaryPresentedMutex_;
			std::vector<std::pair<HWND, std::uint64_t>> secondaryPresented_; // （副屏 Drawpad, 窗口代次）
			std::atomic_bool secondarySuppressed_ = false;
			std::atomic_bool secondarySyncRequested_ = false;
			bool secondarySyncPending_ = false; // 以下仅 overlay owner thread 使用。
			bool secondaryApplying_ = false;
			Detail::CommandDeadline secondaryRetryAt_;
			std::optional<SecondarySyncKey> secondarySyncedKey_;
			// 多屏 6：副屏白板旁表只在 overlay owner thread 增删与读写；快照与首帧登记另加锁供任意线程使用。
			std::vector<std::unique_ptr<SecondaryWhiteboardRecord>> secondaryWhiteboards_;
			mutable std::mutex whiteboardSnapshotMutex_;
			std::vector<SecondaryWhiteboardWindow> whiteboardSnapshot_;
			std::mutex whiteboardPresentedMutex_;
			std::vector<std::pair<HWND, std::uint64_t>> whiteboardPresented_; // （副屏白板, 窗口代次）
			std::atomic_bool whiteboardSyncRequested_ = false;
			bool whiteboardSyncPending_ = false; // 以下仅 overlay owner thread 使用。
			bool whiteboardApplying_ = false;
			Detail::CommandDeadline whiteboardRetryAt_;
			std::optional<WhiteboardSyncKey> whiteboardSyncedKey_;
		};

	thread_local bool Service::Impl::workspaceObserverExecuting_ = false;
	thread_local bool Service::Impl::topmostObserverExecuting_ = false;
	thread_local const Service::Impl* Service::Impl::receiptOwner_ = nullptr;
	thread_local std::shared_ptr<Detail::CommandCompletion> Service::Impl::lastReceipt_;

	SurfacePresentationLease::SurfacePresentationLease(SurfacePresentationLease&& other) noexcept
		: active_(std::exchange(other.active_, nullptr)), revisions_(std::exchange(other.revisions_, nullptr)),
		mask_(std::exchange(other.mask_, 0)), wake_(std::exchange(other.wake_, nullptr)) {}
	SurfacePresentationLease& SurfacePresentationLease::operator=(SurfacePresentationLease&& other) noexcept
	{
		if (this != &other)
		{
			Reset(); active_ = std::exchange(other.active_, nullptr); revisions_ = std::exchange(other.revisions_, nullptr);
			mask_ = std::exchange(other.mask_, 0); wake_ = std::exchange(other.wake_, nullptr);
		}
		return *this;
	}
	void SurfacePresentationLease::Reset() noexcept
	{
		if (mask_ && active_)
		{
			Detail::ReleasePresentationBits(*active_, mask_);
			if (wake_) SetEvent(wake_);
		}
		active_ = nullptr; revisions_ = nullptr; mask_ = 0; wake_ = nullptr;
	}
	std::uint64_t SurfacePresentationLease::Revision(WindowRole role) const noexcept
	{
		return IsValidRole(role) && (mask_ & (std::uint64_t{1} << RoleIndex(role))) && revisions_
			? revisions_[RoleIndex(role)].load(std::memory_order_acquire) : 0;
	}
	std::uint64_t SurfacePresentationLease::PixelsChanged(WindowRole role) noexcept
	{
		return IsValidRole(role) && (mask_ & (std::uint64_t{1} << RoleIndex(role))) && revisions_
			? revisions_[RoleIndex(role)].fetch_add(1, std::memory_order_acq_rel) + 1 : 0;
	}

	SIZE QuerySettingFrameThickness(UINT dpi) noexcept
	{
		if (!dpi)
		{
			HDC screen = GetDC(nullptr);
			dpi = screen ? static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)) : 96U;
			if (screen) ReleaseDC(nullptr, screen);
		}
		using AdjustForDpiProc = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
		static const auto adjustForDpi = reinterpret_cast<AdjustForDpiProc>(
			GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
		RECT frame{};
		// 去掉 caption 后只查询四周 resize frame；不使用用户 UI 缩放倍率。
		const DWORD sizingStyle = SettingWindowStyle & ~WS_CAPTION;
		const BOOL adjusted = adjustForDpi
			? adjustForDpi(&frame, sizingStyle, FALSE, SettingWindowExStyle, dpi ? dpi : 96U)
			: AdjustWindowRectEx(&frame, sizingStyle, FALSE, SettingWindowExStyle);
		if (adjusted && frame.left < 0 && frame.top < 0)
			return { -frame.left, -frame.top };
		return { GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER),
			GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER) };
	}

	SettingPlatformCapabilities QuerySettingPlatformCapabilities() noexcept
	{
		static const auto platform = []() noexcept -> SettingPlatformCapabilities
		{
			// 不依赖兼容性清单；Win8+ 的 DWM 查询可能为旧程序返回兼容 FALSE。
			using RtlGetVersionProc = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
			const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
			const auto rtlGetVersion = ntdll
				? reinterpret_cast<RtlGetVersionProc>(GetProcAddress(ntdll, "RtlGetVersion"))
				: nullptr;
			RTL_OSVERSIONINFOW version{};
			version.dwOSVersionInfoSize = sizeof(version);
			if (!rtlGetVersion || rtlGetVersion(&version) != 0) return {};
			return ResolveSettingPlatformCapabilities(version.dwMajorVersion,
				version.dwMinorVersion, version.dwBuildNumber);
		}();
		return platform;
	}

	bool UsesLegacySettingFrame() noexcept
	{
		return QuerySettingPlatformCapabilities().legacyFrame;
	}

	bool IsSettingCompositionEnabled() noexcept
	{
		const auto platform = QuerySettingPlatformCapabilities();
		if (platform.compositionAlwaysEnabled) return true;
		BOOL enabled = FALSE;
		const HRESULT result = DwmIsCompositionEnabled(&enabled);
		return ResolveSettingCompositionEnabled(platform, SUCCEEDED(result), enabled != FALSE);
	}

	bool UsesSettingOutsideResize() noexcept
	{
		// 只看平台能力：高对比度或 accent 调用失败时几何不变，NCCALCSIZE 不读跨线程状态。
		return QuerySettingPlatformCapabilities().acrylic && IsSettingCompositionEnabled();
	}

	RECT QuerySettingClientFrameInsets(HWND hwnd, bool maximized, UINT dpi) noexcept
	{
		if (!dpi && hwnd)
		{
			using GetDpiForWindowProc = UINT(WINAPI*)(HWND);
			static const auto getDpi = reinterpret_cast<GetDpiForWindowProc>(
				GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
			if (getDpi) dpi = getDpi(hwnd);
		}
		if (!dpi)
		{
			HDC screen = GetDC(nullptr);
			dpi = screen ? static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSX)) : 96U;
			if (screen) ReleaseDC(nullptr, screen);
		}
		const SIZE sizing = QuerySettingFrameThickness(dpi);
		const bool compositionEnabled = IsSettingCompositionEnabled();
		// Win10 不支持可见边框属性；保留非零顶部会让 DWM 在自绘窗口外重画系统标题栏。
		UINT visibleBorder = 0;
		if (hwnd && compositionEnabled && !IsZoomed(hwnd))
		{
			UINT dwmBorder = 0;
			if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_VISIBLE_FRAME_BORDER_THICKNESS,
				&dwmBorder, sizeof(dwmBorder))) && dwmBorder > 0)
				visibleBorder = dwmBorder;
		}
		// Win7 Aero 保留四周 sizing frame；现代 DWM 只在恢复态收薄顶部，经典外框保持原样。
		// accent 平台恢复态左/右/下为 0，HWND 矩形与可见内容对齐，缩放热区移到窗外边框窗口。
		const auto frame = Inkeys::UI::Setting::ResolveVisibleWindowFrameInsets(
			{ static_cast<int>(sizing.cx), static_cast<int>(sizing.cy),
				static_cast<int>(sizing.cx), static_cast<int>(sizing.cy) },
			maximized, compositionEnabled != FALSE, static_cast<int>(visibleBorder), !UsesLegacySettingFrame(),
			UsesSettingOutsideResize());
		return { frame.left, frame.top, frame.right, frame.bottom };
	}

	bool IsSettingModalWakeCurrent(HWND hwnd, std::uintptr_t generation) noexcept
	{
		// Handle 读取实际记录，不依赖 running；Stop 的 wake 也必须通过代际验证。
		return MessageDispatch::MatchesSettingModalWake(
			hwnd && hwnd == GetService().Handle(WindowRole::Setting),
			hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId(), generation,
			hwnd ? reinterpret_cast<std::uintptr_t>(GetPropW(hwnd, Detail::WindowGenerationProperty)) : 0);
	}

	Service::Service(std::size_t messageCapacity)
		: impl_(std::make_unique<Impl>(messageCapacity))
	{
	}

	Service::~Service() = default;
	CommandReceipt Service::LastCommandReceipt() const { return impl_->LastCommandReceipt(); }

	bool Service::Start(std::vector<WindowSpec> specs,
		Shutdown::FailedCleanupSignal failedCleanup)
	{
		return impl_->Start(std::move(specs), std::move(failedCleanup));
	}

	void Service::StopAndJoin() noexcept { impl_->Stop(); }
	void Service::Stop() noexcept { StopAndJoin(); }
	bool Service::Running() const noexcept { return impl_->Running(); }
	void Service::BeginShutdown() noexcept { impl_->BeginShutdown(); }
	void Service::SuspendTopmostRefresh() noexcept { impl_->SuspendTopmostRefresh(); }
	HWND Service::Handle(WindowRole role) const noexcept { return impl_->Handle(role); }
	std::uint64_t Service::WindowGeneration(WindowRole role) const noexcept { return impl_->WindowGeneration(role); }
	bool Service::Ready(WindowRole role) const noexcept { return impl_->Ready(role); }
	bool Service::AllReady() const noexcept { return impl_->AllReady(); }
	bool Service::OverlayReady() const noexcept { return impl_->OverlayReady(); }
	bool Service::SettingReady() const noexcept { return impl_->SettingReady(); }
	DWORD Service::OwnerThreadId(WindowRole role) const noexcept { return impl_->OwnerThreadId(role); }
	HWND Service::OverlayRoot() const noexcept { return impl_->OverlayRoot(); }
	CommandReceipt Service::RequestEnvironmentWindowSnapshot(std::shared_ptr<EnvironmentWindowSnapshot> snapshot)
	{
		return impl_->RequestEnvironmentWindowSnapshot(std::move(snapshot));
	}
	std::optional<WindowDiagnosticSnapshot> Service::CaptureDiagnosticSnapshot() { return impl_->CaptureDiagnosticSnapshot(); }
	std::wstring Service::Title(WindowRole role) const { return impl_->Title(role); }

	HWND Service::LastFocusWindow() noexcept
	{
		GUITHREADINFO information{};
		information.cbSize = sizeof(information);
		return GetGUIThreadInfo(0, &information) ? information.hwndFocus : nullptr;
	}

	std::optional<WhiteboardWindowIdentity> Service::EnsureWhiteboardWindow(WhiteboardWindowOptions options)
	{
		return impl_->EnsureWhiteboardWindow(options);
	}
	CommandReceipt Service::RequestWhiteboardTransition(WhiteboardWindowIdentity identity, std::uint64_t transaction,
		WhiteboardTransitionAction action, std::function<bool()> guard)
	{
		return impl_->RequestWhiteboardTransition(identity, transaction, action, std::move(guard));
	}
	CommandReceipt Service::RequestEnsureWhiteboardWindow(WhiteboardWindowOptions options,
		std::shared_ptr<WhiteboardWindowIdentity> identity, WhiteboardWindowLogContext log)
	{
		return impl_->RequestEnsureWhiteboardWindow(options, std::move(identity), log);
	}

	CommandReceipt Service::RequestDesktopGroupVisibility(std::shared_ptr<EnvironmentWindowSnapshot> snapshot,
		bool hide, std::function<bool()> stillDesired)
	{
		return impl_->RequestDesktopGroupVisibility(std::move(snapshot), hide, std::move(stillDesired));
	}
	CommandReceipt Service::RequestDestroyWhiteboardWindow(WhiteboardWindowIdentity identity, WhiteboardWindowLogContext log)
	{
		return impl_->RequestDestroyWhiteboardWindow(identity, log);
	}
	CommandReceipt Service::RequestCreateWhiteboardCandidate(std::uint64_t transaction, std::shared_ptr<WhiteboardWindowIdentity> identity)
	{
		return impl_->RequestCreateWhiteboardCandidate(transaction, std::move(identity));
	}
	CommandReceipt Service::RequestWhiteboardCandidateAction(WhiteboardWindowIdentity identity, std::uint64_t transaction, WhiteboardCandidateAction action)
	{
		return impl_->RequestWhiteboardCandidateAction(identity, transaction, action);
	}
	void Service::LogWhiteboardEvent(std::string_view event, std::uint64_t tx, std::string_view result,
		SettingOwnerEnvironment from, SettingOwnerEnvironment to, WhiteboardWindowState state,
		const EnvironmentWindowSnapshot* before, std::int64_t elapsedMs) const noexcept
	{
		impl_->LogWhiteboardEvent(event, tx, result, from, to, state, before, elapsedMs);
	}
	WhiteboardDestroyResult Service::DestroyWhiteboardWindow() { return impl_->DestroyWhiteboardWindow(); }
	void Service::RequestWhiteboardCursorRefresh() noexcept
	{
		if (const HWND hwnd = Handle(WindowRole::Whiteboard))
			(void)PostMessageW(hwnd, WhiteboardRefreshCursorMessage, static_cast<WPARAM>(WindowGeneration(WindowRole::Whiteboard)), 0);
	}
	bool Service::Create(WindowSpec spec) { return impl_->Create(std::move(spec)); }
	bool Service::Destroy(WindowRole role) { return impl_->Destroy(role); }
	bool Service::Show(WindowRole role, std::function<bool()> stillDesired) { return impl_->Show(role, std::move(stillDesired)); }
	bool Service::Hide(WindowRole role, std::function<bool()> stillDesired) { return impl_->Hide(role, std::move(stillDesired)); }
	bool Service::HideAllUserWindows() { return impl_->HideAllUserWindows(); }
	bool Service::RequestHideAllUserWindows() { return impl_->RequestHideAllUserWindows(); }
	bool Service::SetDrawpadSurfaceVisibility(DrawpadSurfaceVisibility visibility,
		std::function<bool()> stillDesired, std::optional<DrawpadSurfaceHandoff> handoff)
	{
		return impl_->SetDrawpadSurfaceVisibility(visibility, std::move(stillDesired), handoff);
	}
	bool Service::SetBounds(WindowRole role, const RECT& bounds, std::function<bool()> stillDesired) { return impl_->SetBounds(role, bounds, std::move(stillDesired)); }
	bool Service::RequestSetBounds(WindowRole role, const RECT& bounds, std::function<bool()> stillDesired) { return impl_->SetBounds(role, bounds, std::move(stillDesired), false); }
	CommandReceipt Service::RequestSecondaryCanvasPairs(std::vector<SecondaryCanvasRequest> desired) { return impl_->RequestSecondaryCanvasPairs(std::move(desired)); }
	std::vector<SecondaryCanvasPair> Service::SecondaryCanvasPairs() const { return impl_->SecondaryCanvasPairs(); }
	void Service::SetSecondaryCanvasesSuppressed(bool suppressed) noexcept { impl_->SetSecondaryCanvasesSuppressed(suppressed); }
	void Service::SetSecondaryCanvasPresented(HWND drawpad, std::uint64_t generation, bool presented) noexcept { impl_->SetSecondaryCanvasPresented(drawpad, generation, presented); }
	bool Service::SetSecondaryExtendedStyleFlags(HWND drawpad, DWORD setMask, DWORD clearMask) { return impl_->SetSecondaryExtendedStyleFlags(drawpad, setMask, clearMask); }
	bool Service::SetSecondaryMagnifierVisible(HWND host, std::uint64_t generation, bool visible) { return impl_->SetSecondaryMagnifierVisible(host, generation, visible); }
	bool Service::RunSecondaryMagnifierStep(HWND host, std::uint64_t generation, std::function<bool(HWND, HWND)> operation)
	{ return impl_->RunSecondaryMagnifierStep(host, generation, std::move(operation)); }
	CommandReceipt Service::RequestSecondaryWhiteboards(std::vector<SecondaryCanvasRequest> desired) { return impl_->RequestSecondaryWhiteboards(std::move(desired)); }
	std::vector<SecondaryWhiteboardWindow> Service::SecondaryWhiteboards() const { return impl_->SecondaryWhiteboards(); }
	void Service::SetSecondaryWhiteboardPresented(HWND hwnd, std::uint64_t generation, bool presented) noexcept { impl_->SetSecondaryWhiteboardPresented(hwnd, generation, presented); }
	SurfacePresentationLease Service::TryAcquirePresentationLease(WindowRole first, WindowRole second) noexcept { return impl_->TryAcquirePresentationLease(first, second); }
	WorkspaceWindowReceipt Service::RequestPrepareWorkspaceWindowPolicy(WorkspaceWindowPolicy policy, std::function<bool()> guard) { return impl_->RequestPrepareWorkspaceWindowPolicy(policy, std::move(guard)); }
	WorkspaceWindowReceipt Service::RequestCompleteWorkspaceWindowPolicy(WorkspaceWindowPolicy policy, const WorkspaceWindowPrepared& prepared, std::function<bool()> guard) { return impl_->RequestCompleteWorkspaceWindowPolicy(policy, prepared, std::move(guard)); }
	void Service::SetWorkspaceProgressObserver(std::function<void()> callback) { impl_->SetWorkspaceProgressObserver(std::move(callback)); }
	bool Service::RequestPromotePptWindow(WindowRole role) { return impl_->RequestPromotePptWindow(role); }
	CommandReceipt Service::RequestWorkspaceRootRaise(bool presentation, std::uint64_t transaction,
		std::function<bool()> stillDesired)
	{
		return impl_->RequestWorkspaceRootRaise(presentation, transaction, std::move(stillDesired));
	}
	bool Service::RequestTopmostRefreshAsync(RootRaiseTrigger trigger) { return impl_->RequestTopmostRefreshAsync(trigger); }
	std::uint64_t Service::PublishCandidate(const WindowCandidate& candidate) { return impl_->PublishCandidate(candidate); }
	std::optional<WindowCandidateReceipt> Service::TryReadCandidateReceipt(WindowRole role, std::uint64_t revision) const { return impl_->TryReadCandidateReceipt(role, revision); }
	void Service::RequestCancelCandidatePreservingReceipt(WindowRole role, std::uint64_t revision) noexcept { impl_->RequestCancelCandidatePreservingReceipt(role, revision); }
	std::optional<WindowCandidateReceipt> Service::TryReadCandidateRetirement(WindowRole role, std::uint64_t revision) const { return impl_->TryReadCandidateRetirement(role, revision); }
	bool Service::CandidateCurrent(WindowRole role, std::uint64_t revision) const noexcept { return impl_->CandidateCurrent(role, revision); }
	void Service::CancelCandidate(WindowRole role, std::uint64_t revision) noexcept { impl_->CancelCandidate(role, revision); }
	std::optional<WindowSurfaceState> Service::SurfaceSnapshot(WindowRole role) const { return impl_->SurfaceSnapshot(role); }
	void Service::SetCandidateDiagnosticsEnabled(bool enabled) noexcept { impl_->SetCandidateDiagnosticsEnabled(enabled); }
	WindowCandidateDiagnostics Service::CandidateDiagnostics() const noexcept { return impl_->CandidateDiagnostics(); }

	bool Service::SetClickThrough(WindowRole role, bool enabled,
		std::function<bool()> stillDesired)
	{ return impl_->SetClickThrough(role, enabled, std::move(stillDesired)); }
	CommandReceipt Service::RequestSettingOwner(SettingOwnerIntent owner)
	{
		return impl_->RequestSettingOwner(owner);
	}

	bool Service::SetSettingOwnedByDrawpad(bool enabled)
	{
		return impl_->SetSettingOwnedByDrawpad(enabled);
	}
		bool Service::SetExtendedStyleFlags(WindowRole role, DWORD setMask, DWORD clearMask)
		{
			return impl_->SetExtendedStyleFlags(role, setMask, clearMask);
		}
	std::optional<WorkspaceWindowPrepared> Service::PrepareWorkspaceWindowPolicy(
		WorkspaceWindowPolicy policy, std::function<bool()> stillDesired)
	{ return impl_->PrepareWorkspaceWindowPolicy(policy, std::move(stillDesired)); }
	bool Service::CompleteWorkspaceWindowPolicy(WorkspaceWindowPolicy policy,
		const WorkspaceWindowPrepared& prepared, std::function<bool()> stillDesired)
	{ return impl_->CompleteWorkspaceWindowPolicy(policy, prepared, std::move(stillDesired)); }
		bool Service::WhiteboardWindowMode() const noexcept
		{
			return impl_->WhiteboardWindowMode();
		}
		bool Service::WhiteboardWindowMinimized() const noexcept
		{
			return impl_->WhiteboardWindowMinimized();
		}
		bool Service::WhiteboardWindowGroupMinimized() const noexcept
		{
			// 桌面活动时，停放的白板按钮不能关闭桌面形状编辑器。
			return WhiteboardWindowMode() && WhiteboardWindowMinimized();
		}
		bool Service::CancelPointerCapture()
		{
			return impl_->CancelPointerCapture();
		}
		bool Service::RequestTopmostRefresh(RootRaiseTrigger trigger, DWORD timeoutMilliseconds)
		{ return impl_->RequestTopmostRefresh(trigger, timeoutMilliseconds); }
		void Service::SetTopmostRefreshObserver(std::function<void()> callback)
		{
			impl_->SetTopmostRefreshObserver(std::move(callback));
		}
		bool Service::SetOverlayTopmost(bool topmost, std::function<bool()> stillDesired) { return impl_->SetOverlayTopmost(topmost, std::move(stillDesired)); }
		bool Service::OverlayTopmost() const noexcept { return impl_->OverlayTopmost(); }
		bool Service::SetOverlayFullscreen(bool fullscreen, std::function<bool()> stillDesired)
		{
			return impl_->SetOverlayFullscreen(fullscreen, std::move(stillDesired));
		}
		bool Service::OverlayFullscreen() const noexcept { return impl_->OverlayFullscreen(); }
		void Service::SetDrawpadNonFullscreen(bool enabled) noexcept { impl_->SetDrawpadNonFullscreen(enabled); }
		void Service::SetDrawpadSelectionNonFullscreen(bool enabled) noexcept { impl_->SetDrawpadSelectionNonFullscreen(enabled); }
		bool Service::PromotePptWindow(WindowRole role) { return impl_->PromotePptWindow(role); }
		bool Service::BindMessages(WindowRole role, const Message::BindOptions& options) { return impl_->BindMessages(role, options); }
	bool Service::UnbindMessages(WindowRole role) { return impl_->UnbindMessages(role); }

	bool Service::Enqueue(WindowRole role, Message::Message message)
	{
		auto* channel = impl_->Channel(role);
		return channel && channel->Enqueue(message);
	}

	bool Service::Get(
		WindowRole role,
		Message::Message& message,
		Message::Filter filter,
		DWORD timeoutMilliseconds)
	{
		auto* channel = impl_->Channel(role);
		return channel && channel->Get(message, filter, timeoutMilliseconds);
	}

	bool Service::TryGet(WindowRole role, Message::Message& message, Message::Filter filter)
	{
		auto* channel = impl_->Channel(role);
		return channel && channel->TryGet(message, filter);
	}

	std::size_t Service::Clear(WindowRole role, Message::Filter filter)
	{
		auto* channel = impl_->Channel(role);
		return channel ? channel->Clear(filter) : 0;
	}

	std::size_t Service::MessageCount(WindowRole role) const noexcept
	{
		const auto* channel = impl_->Channel(role);
		return channel ? channel->Size() : 0;
	}

	std::uint64_t Service::DroppedMessageCount(WindowRole role) const noexcept
	{
		const auto* channel = impl_->Channel(role);
		return channel ? channel->DroppedCount() : 0;
	}

	Service& GetService() noexcept
	{
		return processService;
	}

	WindowRole RoleFromHandle(HWND hwnd) noexcept
	{
		if (!hwnd) return WindowRole::Count;
		for (std::size_t index = 0; index < RoleCount; ++index)
		{
			const auto role = static_cast<WindowRole>(index);
			if (processService.Handle(role) == hwnd) return role;
		}
		return WindowRole::Count;
	}

	bool Enqueue(HWND hwnd, Message::Message message)
	{
		const auto role = RoleFromHandle(hwnd);
		if (role == WindowRole::Count) return false;
		message.hwnd = hwnd;
		return processService.Enqueue(role, message);
	}

	bool Get(HWND hwnd, Message::Message& message, Message::Filter filter,
		DWORD timeoutMilliseconds)
	{
		const auto role = RoleFromHandle(hwnd);
		return role != WindowRole::Count && processService.Get(
			role, message, filter, timeoutMilliseconds);
	}

	bool TryGet(HWND hwnd, Message::Message& message, Message::Filter filter)
	{
		const auto role = RoleFromHandle(hwnd);
		return role != WindowRole::Count && processService.TryGet(role, message, filter);
	}

	std::size_t Clear(HWND hwnd, Message::Filter filter)
	{
		const auto role = RoleFromHandle(hwnd);
		return role == WindowRole::Count ? 0 : processService.Clear(role, filter);
	}
}
