module;

#include <windows.h>

#include "../Helper/FailedCleanupDeadline.h"
#include "Window.External.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module Inkeys.Window;

export import Inkeys.Message;

export namespace Inkeys::Window
{
	enum class WindowRole : std::uint8_t
	{
		MagnifierHost,
		MagnifierChild,
		DrawpadPresentation,
		Drawpad,
		PptBottomLeft,
		PptBottomRight,
		PptMiddleLeft,
		PptMiddleRight,
		Bar,
		Setting,
		DisplayObserver,
		Whiteboard,
		Count,
	};

	// 插件窗口的挂接点位、状态与结果（登记表见 Window.External.h）。
	using Detail::ExternalAnchor;
	using Detail::ExternalState;
	using Detail::ExternalResult;

	// 窗口服务管理的一个顶层窗口。id 是稳定名称，不承诺每个名称永远存在。
	struct ManagedWindowInfo
	{
		std::wstring id;
		std::wstring title;
		HWND hwnd = nullptr;
		HWND owner = nullptr;
		RECT bounds{};
		bool visible = false, topmost = false, minimized = false;
		std::uint32_t zOrder = 0; // 0 为最上，只在同一次列表内比较
	};

	enum class SettingOwnerTarget { None, Drawpad, Whiteboard };
	struct SettingOwnerIntent
	{
		SettingOwnerTarget target = SettingOwnerTarget::None;
		std::uint64_t generation = 0;
		bool operator==(const SettingOwnerIntent&) const = default;
	};

	// 桌面与放映共享 Drawpad，但 owner 意图仍保留各自的环境身份。
	enum class SettingOwnerEnvironment { Desktop, Presentation, Whiteboard };
	struct SettingOwnerScene
	{
		SettingOwnerEnvironment environment = SettingOwnerEnvironment::Desktop;
		std::uint64_t generation = 0;
	};

	class SettingOwnerPolicy
	{
	public:
		void PublishTool(bool drawing) noexcept { drawing_ = drawing; }
		[[nodiscard]] SettingOwnerIntent Resolve(SettingOwnerScene scene) const noexcept
		{
			if (scene.environment == SettingOwnerEnvironment::Whiteboard)
				return { SettingOwnerTarget::Whiteboard, scene.generation };
			return drawing_ ? SettingOwnerIntent{ SettingOwnerTarget::Drawpad, scene.generation } : SettingOwnerIntent{};
		}
		[[nodiscard]] bool Begin(std::uint64_t id, SettingOwnerScene destination, SettingOwnerIntent previous) noexcept
		{
			if (!id || transaction_ || !destination.generation) return false;
			transaction_ = id;
			destination_ = destination;
			previous_ = previous;
			return true;
		}
		void PresentationEnded(std::uint64_t id) noexcept
		{
			if (id && transaction_ == id && destination_.environment == SettingOwnerEnvironment::Presentation)
				destination_.environment = SettingOwnerEnvironment::Desktop;
		}
		[[nodiscard]] std::optional<SettingOwnerIntent> Requested(std::uint64_t id, bool rollback) const noexcept
		{
			if (!id || id != transaction_) return std::nullopt;
			return rollback ? previous_ : Resolve(destination_);
		}
		void Finish(std::uint64_t id, bool committed) noexcept
		{
			if (!id || id != transaction_) return;
			if (committed) active_ = destination_;
			transaction_ = 0;
		}
		[[nodiscard]] SettingOwnerScene Active() const noexcept { return active_; }
		[[nodiscard]] bool Switching() const noexcept { return transaction_ != 0; }
	private:
		SettingOwnerScene active_, destination_;
		SettingOwnerIntent previous_;
		std::uint64_t transaction_ = 0;
		bool drawing_ = false;
	};

	enum class RootRaiseTrigger : std::uint8_t
	{
		Startup, StartupRebuild, FirstFrame, Periodic, PptEnter, PptExit, FreezeEnable,
		Workspace, Setting, Recovery, Diagnostic, Count,
	};

	struct WindowDiagnosticEntry
	{
		HWND hwnd = nullptr;
		std::uint64_t generation = 0;
		HWND owner = nullptr;
		bool visible = false;
		bool iconic = false;
		bool topmost = false;
		RECT bounds{};
	};

	struct WindowDiagnosticTarget
	{
		HWND hwnd = nullptr;
		std::wstring className;
		DWORD processId = 0;
	};

	struct WindowDiagnosticSnapshot
	{
		struct RootRaise
		{
			const char* state = "none";
			const char* trigger = "none";
			HWND band = nullptr;
		};
		RootRaise lastRootRaise;

		WindowDiagnosticEntry root, bar, drawpad, drawpadPresentation, magnifierHost, whiteboard;
		WindowDiagnosticTarget foreground, hit;
		bool foregroundIsCurrentProcess = false;
		POINT cursor{};
		bool cursorPositionValid = false;
		HWND hitRootOwner = nullptr;
		std::string environment;
		bool overlayTopmost = false;
		bool whiteboardMode = false;
		bool minimized = false;
	};

	// 先按标准桌面样式创建；旧 Aero 建立系统菜单后仅移除 caption，现代 DWM 保持原样。
	inline constexpr DWORD SettingWindowStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
	inline constexpr DWORD SettingWindowExStyle = WS_EX_APPWINDOW;
	[[nodiscard]] SIZE QuerySettingFrameThickness(UINT dpi = 0) noexcept;
	[[nodiscard]] bool UsesLegacySettingFrame() noexcept;
	struct SettingPlatformCapabilities
	{
		bool legacyFrame = true;
		bool compositionAlwaysEnabled = false;
		bool acrylic = false;
		// Win11 默认圆角；仅用于 resize 边框窗口挖空主窗口外角。
		bool roundedCorners = false;
	};
	[[nodiscard]] constexpr SettingPlatformCapabilities ResolveSettingPlatformCapabilities(
		DWORD major, DWORD minor, DWORD build) noexcept
	{
		const bool modernDwm = major > 6 || (major == 6 && minor >= 2);
		return { !modernDwm, modernDwm, major > 10 || (major == 10 && build >= 17134),
			major > 10 || (major == 10 && build >= 22000) };
	}
	[[nodiscard]] constexpr bool ResolveSettingCompositionEnabled(
		SettingPlatformCapabilities platform, bool querySucceeded, bool queriedEnabled) noexcept
	{
		return platform.compositionAlwaysEnabled || (querySucceeded && queriedEnabled);
	}
	[[nodiscard]] SettingPlatformCapabilities QuerySettingPlatformCapabilities() noexcept;
	[[nodiscard]] bool IsSettingCompositionEnabled() noexcept;
	// accent 平台（Win10 RS4+/Win11 且 composition 开启）：零侧边 frame，缩放热区只在窗外。
	[[nodiscard]] bool UsesSettingOutsideResize() noexcept;
	[[nodiscard]] bool IsSettingModalWakeCurrent(HWND hwnd, std::uintptr_t generation) noexcept;
	// RECT 四字段表示正向 inset；客户区和 resize 热区分别使用各自的度量。
	[[nodiscard]] RECT QuerySettingClientFrameInsets(HWND hwnd = nullptr,
		bool maximized = false, UINT dpi = 0) noexcept;
	enum class DrawpadSurfaceVisibility : std::uint8_t
	{
		Primary,
		Presentation,
		Hidden,
	};

	// 分步交接只写一个 HWND；两窗代际在执行和提交时都须有效。
	enum class DrawpadHandoffStep { ShowTarget, RetireSource };
	struct DrawpadSurfaceHandoff
	{
		DrawpadHandoffStep step;
		std::uint64_t primaryGeneration, auxiliaryGeneration;
	};

	struct WorkspaceWindowPolicy
	{
		std::uint64_t revision = 0;
		bool whiteboard = false;
		bool selectionMode = true;
		bool hideDrawpad = false;
		bool minimized = false;
		// 主呈现实际为 ULW 时为 false：桌面/PPT 选择态由穿透的 Drawpad 承担，交接不显示辅助前置窗。
		bool auxiliarySelection = true;
		bool operator==(const WorkspaceWindowPolicy&) const = default;
	};
	struct WorkspaceWindowSurface
	{
		HWND hwnd = nullptr;
		std::uint64_t generation = 0;
		RECT bounds{};
	};
	struct WorkspaceWindowPrepared
	{
		WorkspaceWindowPolicy policy;
		WorkspaceWindowSurface primary, presentation;
		std::uint64_t displayGeneration = 0;
		HMONITOR targetMonitor = nullptr;
		RECT monitorBounds{};
		UINT dpiX = 96, dpiY = 96;
		std::uint64_t safetyRevision = 0;
	};

	// 桌面组使用原有附加样式；任务栏入口和前台激活只属于白板 HWND。
	[[nodiscard]] constexpr DWORD EnvironmentWindowExStyle(WindowRole role, DWORD style) noexcept
	{
		if (role == WindowRole::Whiteboard)
			return (style | WS_EX_APPWINDOW) & ~(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST);
		if (role == WindowRole::Drawpad || role == WindowRole::DrawpadPresentation)
			return (style | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW;
		return style;
	}

	enum class WhiteboardWindowState { Closed, Opening, Shown, Minimized, Restoring, Closing };
	enum class WhiteboardHandoffPhase { ShowDestination, PrepareCommit, Restore };
	enum class WhiteboardWindowOperation { ShowDesktop, ApplyBoard, MoveSetting, RaiseBoard, RaiseDesktop, HideDesktop, RestoreDesktop, RestoreBoard, RestoreSetting };

	// S2 决定何时进入各阶段。这里排列窗口动作，调用方逐个等待 owner 线程的回执。
	[[nodiscard]] inline std::vector<WhiteboardWindowOperation> PlanWhiteboardWindowOperations(
		WhiteboardHandoffPhase phase, bool entering)
	{
		using enum WhiteboardWindowOperation;
		// 先撤旧组再显示新组，同一批紧接执行，避免两组长时间叠在一起；上屏确认在这之后。
		// 离开时设置窗口必须先改挂，否则会随白板最小化被系统藏起；T5a 再按最终目的地核定一次。
		if (phase == WhiteboardHandoffPhase::ShowDestination)
		{
			if (entering) return { HideDesktop, ApplyBoard };
			return { MoveSetting, ApplyBoard, ShowDesktop };
		}
		if (phase == WhiteboardHandoffPhase::PrepareCommit)
		{
			// 改挂不会重排已有顺序，抬一次白板才能把原本无 owner 的设置窗口带到它上面。
			if (entering) return { MoveSetting, RaiseBoard };
			return { MoveSetting, RaiseDesktop };
		}
		// 恢复时先让旧画布可见，再改挂设置，最后退下新组。
		if (entering) return { RestoreDesktop, RestoreSetting, RestoreBoard };
		return { RestoreBoard, RestoreSetting, HideDesktop };
	}

	enum class WhiteboardTransitionAction { BeginShow, BeginMinimize, BeginClose, Apply, Raise, Commit, Rollback };
	enum class WhiteboardIntent { Minimize, Restore, Close };
	enum class WhiteboardIntentSource { SystemCommand, Size, CloseMessage };
	struct WhiteboardIntentEvent
	{
		WhiteboardIntent intent;
		WhiteboardIntentSource source;
		bool operator==(const WhiteboardIntentEvent&) const = default;
	};

	[[nodiscard]] constexpr std::optional<WhiteboardIntentEvent> DecodeWhiteboardIntent(
		UINT message, WPARAM value, bool iconic) noexcept
	{
		using enum WhiteboardIntent;
		using Source = WhiteboardIntentSource;
		if (message == WM_CLOSE) return WhiteboardIntentEvent{ Close, Source::CloseMessage };
		if (message == WM_SYSCOMMAND)
		{
			switch (value & 0xfff0)
			{
			case SC_CLOSE: return WhiteboardIntentEvent{ Close, Source::SystemCommand };
			case SC_MINIMIZE: return WhiteboardIntentEvent{ Minimize, Source::SystemCommand };
			case SC_RESTORE: return WhiteboardIntentEvent{ Restore, Source::SystemCommand };
			}
		}
		if (message == WM_SIZE)
		{
			if (value == SIZE_MINIMIZED && iconic) return WhiteboardIntentEvent{ Minimize, Source::Size };
			if (value == SIZE_RESTORED && !iconic) return WhiteboardIntentEvent{ Restore, Source::Size };
		}
		return std::nullopt;
	}

	// 原生窗口状态独立于活动环境。只有事务提交才改变稳定状态。
	class WhiteboardWindowMachine
	{
		using State = WhiteboardWindowState;
	public:
		[[nodiscard]] State Current() const noexcept { return state_; }
		[[nodiscard]] bool RestoringWithCloseQueued() const noexcept
		{
			return state_ == State::Restoring && queued_ && queued_->intent == WhiteboardIntent::Close;
		}
		void CreatedHidden() noexcept { state_ = State::Opening; }
		bool Begin(std::uint64_t id, State target) noexcept
		{
			if (!id || transaction_) return false;
			previous_ = state_;
			switch (target)
			{
			case State::Shown:
				if (state_ == State::Minimized) state_ = State::Restoring;
				else if (state_ != State::Opening && state_ != State::Closed && state_ != State::Shown) return false;
				else if (state_ == State::Closed) state_ = State::Opening;
				break;
			case State::Closed:
				if (state_ == State::Closed) return false;
				state_ = State::Closing;
				break;
			case State::Minimized:
				if (state_ != State::Shown && state_ != State::Minimized) return false;
				break;
			default: return false;
			}
			transaction_ = id;
			target_ = target;
			return true;
		}

		[[nodiscard]] bool MatchesNativeReceipt(std::uint64_t id, WhiteboardIntentEvent event) const noexcept
		{
			return id && id == transaction_
				&& ((target_ == State::Minimized && event.intent == WhiteboardIntent::Minimize)
					|| (target_ == State::Shown && event.intent == WhiteboardIntent::Restore)
					|| (target_ == State::Closed && event.intent == WhiteboardIntent::Close));
		}

		[[nodiscard]] std::optional<WhiteboardIntentEvent> Request(WhiteboardIntentEvent event) noexcept
		{
			if (state_ == State::Closed) return std::nullopt;
			if (transaction_)
			{
				if (!queued_ || queued_->intent != WhiteboardIntent::Close) queued_ = event;
				return std::nullopt;
			}
			if ((event.intent == WhiteboardIntent::Restore && state_ != State::Minimized)
				|| (event.intent == WhiteboardIntent::Minimize && state_ == State::Minimized)) return std::nullopt;
			return event;
		}

		[[nodiscard]] std::optional<WhiteboardIntentEvent> Finish(std::uint64_t id, bool committed) noexcept
		{
			if (!id || id != transaction_) return std::nullopt;
			// T5b 的提交结果为准；迟到的关闭按最终状态交给下一次事务。
			state_ = committed ? target_ : previous_;
			transaction_ = 0;
			const auto queued = std::exchange(queued_, std::nullopt);
			return queued ? Request(*queued) : std::nullopt;
		}
	private:
		State state_ = State::Closed, previous_ = State::Closed, target_ = State::Closed;
		std::uint64_t transaction_ = 0;
		std::optional<WhiteboardIntentEvent> queued_;
	};

	enum class WhiteboardPointer { Mouse, Pen, Touch };
	enum class WhiteboardCursor { CanvasCursor, SystemHandOpen, SystemHandGrab, SystemDefault, None };
	[[nodiscard]] constexpr WhiteboardCursor ResolveWhiteboardCursor(bool whiteboard, bool selection,
		WhiteboardPointer pointer, bool dragging) noexcept
	{
		using enum WhiteboardCursor;
		if (!whiteboard || !selection) return CanvasCursor;
		if (pointer == WhiteboardPointer::Pen) return SystemDefault;
		if (pointer == WhiteboardPointer::Touch) return None;
		return dragging ? SystemHandGrab : SystemHandOpen;
	}

	// Draw3.WindowControl 的工具／输入变化已经通过该 owner 消息合并。
	inline constexpr UINT Draw3SystemCursorRefreshMessage = WM_APP + 1;
	[[nodiscard]] SIZE QueryWhiteboardCursorSize(UINT dpi) noexcept;
	struct WhiteboardWindowOptions { bool noRedirectionBitmap = false; };
	struct WhiteboardWindowIdentity { HWND hwnd = nullptr; std::uint64_t generation = 0; bool created = false; };
	enum class WhiteboardCandidateAction { Show, PrepareCommit, Restore, Hide, Commit, Discard };

	// 代次标识窗口，事务号标识这次切换；迟到的回执不能操作下一个候选。
	class WhiteboardCandidateMachine
	{
	public:
		bool Begin(std::uint64_t id) noexcept
		{
			if (!id || transaction_) return false;
			transaction_ = id;
			return true;
		}
		bool Allows(std::uint64_t id, WhiteboardCandidateAction action) const noexcept
		{
			// 不用 using enum：Restore 与本命名空间里已有的同名声明冲突（MSVC C2874）。
			using Action = WhiteboardCandidateAction;
			if (!id || id != transaction_) return false;
			if (action == Action::PrepareCommit) return shown_;
			if (action == Action::Commit) return prepared_;
			return (action != Action::Discard && action != Action::Hide) || !prepared_;
		}
		void Applied(WhiteboardCandidateAction action) noexcept
		{
			using Action = WhiteboardCandidateAction;
			switch (action)
			{
			case Action::Show: shown_ = true; break;
			case Action::PrepareCommit: prepared_ = true; break;
			case Action::Restore: prepared_ = false; break;
			case Action::Hide: shown_ = false; break;
			case Action::Commit: case Action::Discard: *this = {}; break;
			}
		}
	private:
		std::uint64_t transaction_ = 0;
		bool shown_ = false, prepared_ = false;
	};
	enum class WhiteboardDestroyResult { Destroyed, SettingStillOwned, Failed };

	struct WindowSpec
	{
		WindowRole role = WindowRole::Bar;
		std::wstring className;
		std::wstring title;
		int x = 0;
		int y = 0;
		int width = 1;
		int height = 1;
		DWORD style = 0;
		DWORD exStyle = 0;
		UINT classStyle = CS_HREDRAW | CS_VREDRAW;
		WNDPROC windowProc = nullptr;
		HICON largeIcon = nullptr;
		HICON smallIcon = nullptr;
		HCURSOR cursor = nullptr;
		HBRUSH background = nullptr;
		bool visible = false;
		bool bindMessages = true;
		bool optional = false;
		Message::BindOptions messageOptions{};
		Message::Channel::Callback messageCallback;
		std::function<bool()> beforeCreate;
		std::function<void(HWND)> created;
		std::function<void()> destroyed;
		bool (*pptPresentationActive)() noexcept = nullptr;
		std::function<WhiteboardCursor(WhiteboardPointer, bool)> whiteboardCursor;
		std::function<void(HWND, RECT, UINT)> whiteboardGeometryChanged;
		std::function<void(WhiteboardIntentEvent)> whiteboardIntent;
	};

	enum class CommandPhase { Queued, Executing, Committed, Rejected, Expired, Cancelled };

	// 固定候选只描述原生写集；像素已经由 ULW 定位时只核验 bounds，不能再搬旧位图。
	enum class WindowCandidateVisibility : std::uint8_t { Preserve, Show, Hide };
	struct WindowSurfaceState
	{
		WindowRole role = WindowRole::Bar;
		HWND hwnd = nullptr;
		std::uint64_t generation = 0;
		RECT bounds{};
		bool visible = false, iconic = false, known = false;
		std::uint64_t presentationRevision = 0;
	};
	// 仅供白板窗口日志关联原生建窗／销毁与环境事务。
	struct WhiteboardWindowLogContext
	{
		std::uint64_t tx = 0;
		SettingOwnerEnvironment environment = SettingOwnerEnvironment::Desktop;
	};
	struct EnvironmentWindowSnapshot
	{
		std::array<WindowSurfaceState, static_cast<std::size_t>(WindowRole::Count)> surfaces{};
		HWND settingOwner = nullptr;
		bool whiteboardFullscreen = false;
		WhiteboardWindowState whiteboardState = WhiteboardWindowState::Closed;
	};
	// 主栏在桌面和 PPT 环境下始终显示。启动时可能先进入白板，快照会记下尚未首次显示的主栏，不能照此恢复。
	void KeepBarVisibleOnDesktop(EnvironmentWindowSnapshot& snapshot) noexcept;
	struct WindowCandidateTarget
	{
		WindowRole role = WindowRole::Bar;
		HWND hwnd = nullptr;
		std::uint64_t generation = 0;
		RECT bounds{};
		bool applyBounds = true, verifyBounds = false;
		WindowCandidateVisibility visibility = WindowCandidateVisibility::Preserve;
		bool promote = false;
		std::uint64_t presentationRevision = 0;
		bool requirePresentationMatch = false;
	};
	struct WindowCandidate
	{
		std::uint64_t frameSerial = 0, workspaceRevision = 0;
		std::size_t count = 1;
		std::array<WindowCandidateTarget, 2> targets{};
	};
	struct WindowCandidateReceipt
	{
		std::uint64_t revision = 0, frameSerial = 0, workspaceRevision = 0;
		CommandPhase phase = CommandPhase::Queued;
		std::size_t count = 0;
		std::array<WindowSurfaceState, 2> actual{};
		unsigned completedMask = 0;
		DWORD error = ERROR_SUCCESS;
		DWORD rollbackError = ERROR_SUCCESS;
		double latencyMicroseconds = 0.0;
		std::int64_t completedTicks = 0;
	};
	struct WindowCandidateDiagnostics
	{
		std::uint64_t published = 0, coalesced = 0, stale = 0, executed = 0;
		std::uint64_t boundsChanges = 0, visibilityChanges = 0, promotes = 0;
		std::size_t queueDepth = 0, maxQueueDepth = 0;
	};

	// 回执只持有独立完成状态；Service 停止后仍可确认超时命令是否已经退休。
	class CommandReceipt
	{
	public:
		CommandReceipt() = default;
		CommandReceipt(std::function<CommandPhase()> phase, std::function<void()> cancel)
			: phase_(std::move(phase)), cancel_(std::move(cancel)) {}
		[[nodiscard]] CommandPhase Phase() const { return phase_ ? phase_() : CommandPhase::Rejected; }
		void Cancel() const { if (cancel_) cancel_(); }
	private:
		std::function<CommandPhase()> phase_;
		std::function<void()> cancel_;
	};

	class WorkspaceWindowReceipt
	{
	public:
		WorkspaceWindowReceipt() = default;
		WorkspaceWindowReceipt(std::uint64_t revision, CommandReceipt command,
			std::function<std::optional<WorkspaceWindowPrepared>()> prepared, std::function<bool()> current)
			: revision_(revision), command_(std::move(command)), prepared_(std::move(prepared)), current_(std::move(current)) {}
		[[nodiscard]] explicit operator bool() const noexcept { return revision_ != 0; }
		[[nodiscard]] std::uint64_t Revision() const noexcept { return revision_; }
		[[nodiscard]] CommandPhase Phase() const { return command_.Phase(); }
		void Cancel() const { command_.Cancel(); }
		[[nodiscard]] bool Current() const { return Phase() == CommandPhase::Committed && current_ && current_(); }
		[[nodiscard]] std::optional<WorkspaceWindowPrepared> Prepared() const
		{ return Phase() == CommandPhase::Committed && prepared_ ? prepared_() : std::nullopt; }
	private:
		std::uint64_t revision_ = 0;
		CommandReceipt command_;
		std::function<std::optional<WorkspaceWindowPrepared>()> prepared_;
		std::function<bool()> current_;
	};

	// ULW 与 native bounds 共用一次 CAS 租约；原生回滚未退休时仍持有对应角色。
	class SurfacePresentationLease
	{
	public:
		SurfacePresentationLease() = default;
		~SurfacePresentationLease() { Reset(); }
		SurfacePresentationLease(const SurfacePresentationLease&) = delete;
		SurfacePresentationLease& operator=(const SurfacePresentationLease&) = delete;
		SurfacePresentationLease(SurfacePresentationLease&& other) noexcept;
		SurfacePresentationLease& operator=(SurfacePresentationLease&& other) noexcept;
		[[nodiscard]] explicit operator bool() const noexcept { return mask_ != 0; }
		[[nodiscard]] std::uint64_t Revision(WindowRole role) const noexcept;
		[[nodiscard]] std::uint64_t PixelsChanged(WindowRole role) noexcept;
		void Reset() noexcept;
	private:
		friend class Service;
		SurfacePresentationLease(std::atomic<std::uint64_t>* active, std::atomic<std::uint64_t>* revisions,
			std::uint64_t mask, HANDLE wake) : active_(active), revisions_(revisions), mask_(mask), wake_(wake) {}
		std::atomic<std::uint64_t>* active_ = nullptr;
		std::atomic<std::uint64_t>* revisions_ = nullptr;
		std::uint64_t mask_ = 0;
		HANDLE wake_ = nullptr;
	};

	class Service
	{
	public:
		explicit Service(std::size_t messageCapacity = 63);
		~Service();
		Service(const Service&) = delete;
		Service& operator=(const Service&) = delete;
		Service(Service&&) = delete;
		Service& operator=(Service&&) = delete;

		[[nodiscard]] bool Start(std::vector<WindowSpec> specs,
			Shutdown::FailedCleanupSignal failedCleanup = {});
		void StopAndJoin() noexcept;
		void Stop() noexcept;
		[[nodiscard]] bool Running() const noexcept;
		void BeginShutdown() noexcept;
		// 崩溃提示前调用（只写原子量，崩溃处理路径可用）：之后置顶刷新与 PPT 提升按成功空操作处理，
		// 程序窗口不再周期抬到最上层，避免盖住无所有者的崩溃提示框。进程随后结束，不提供恢复。
		void SuspendTopmostRefresh() noexcept;

		[[nodiscard]] HWND Handle(WindowRole role) const noexcept;
		[[nodiscard]] std::uint64_t WindowGeneration(WindowRole role) const noexcept;
		[[nodiscard]] bool Ready(WindowRole role) const noexcept;
		// Overlay ready 不包含独立生命周期的 Setting 窗口。
		[[nodiscard]] bool AllReady() const noexcept;
		[[nodiscard]] bool OverlayReady() const noexcept;
		[[nodiscard]] bool SettingReady() const noexcept;
		[[nodiscard]] DWORD OwnerThreadId(WindowRole role) const noexcept;
		[[nodiscard]] HWND OverlayRoot() const noexcept;
		[[nodiscard]] std::optional<WindowDiagnosticSnapshot> CaptureDiagnosticSnapshot();
		[[nodiscard]] CommandReceipt RequestEnvironmentWindowSnapshot(std::shared_ptr<EnvironmentWindowSnapshot> snapshot);
		[[nodiscard]] CommandReceipt RequestDesktopGroupVisibility(std::shared_ptr<EnvironmentWindowSnapshot> snapshot,
			bool hide, std::function<bool()> stillDesired = {});
		[[nodiscard]] CommandReceipt RequestDestroyWhiteboardWindow(WhiteboardWindowIdentity identity, WhiteboardWindowLogContext log = {});
		[[nodiscard]] std::wstring Title(WindowRole role) const;

		// ---- 插件窗口 ----
		// 以下方法可从任意线程调用，都不等待窗口线程或插件窗口所在的线程。
		// 当前存在的 Inkeys 顶层窗口，由上到下排列；不含子窗口与只收消息的窗口。
		[[nodiscard]] std::vector<ManagedWindowInfo> ManagedWindows() const;
		// 归属当场改好，层级随后由维护线程整理。目标窗口还不存在时先等着，建好后自动挂上。
		[[nodiscard]] ExternalResult AttachExternalWindow(std::string_view plugin, HWND hwnd, ExternalAnchor anchor, std::uint64_t& token);
		[[nodiscard]] ExternalResult SetExternalWindowAnchor(std::uint64_t token, ExternalAnchor anchor);
		[[nodiscard]] ExternalState ExternalWindowState(std::uint64_t token);
		void DetachExternalWindow(std::uint64_t token) noexcept;
		void DetachExternalWindows(std::string_view plugin) noexcept;
		// 不出现在定格画面里；与挂接无关，从下一次定格起生效。
		[[nodiscard]] ExternalResult SetFreezeExcluded(std::string_view plugin, HWND hwnd, bool excluded);
		void RemoveFreezeExcluded(std::string_view plugin) noexcept;
		[[nodiscard]] std::vector<HWND> FreezeExcludedWindows();
		[[nodiscard]] static HWND LastFocusWindow() noexcept;

		[[nodiscard]] std::optional<WhiteboardWindowIdentity> EnsureWhiteboardWindow(WhiteboardWindowOptions options = {});
		// 回执提交后才读取 identity；created 区分回滚时应销毁还是恢复。
		[[nodiscard]] CommandReceipt RequestEnsureWhiteboardWindow(WhiteboardWindowOptions options,
			std::shared_ptr<WhiteboardWindowIdentity> identity, WhiteboardWindowLogContext log = {});
		[[nodiscard]] CommandReceipt RequestCreateWhiteboardCandidate(std::uint64_t transaction, std::shared_ptr<WhiteboardWindowIdentity> identity);
		[[nodiscard]] CommandReceipt RequestWhiteboardCandidateAction(WhiteboardWindowIdentity identity, std::uint64_t transaction, WhiteboardCandidateAction action);
		[[nodiscard]] WhiteboardDestroyResult DestroyWhiteboardWindow();
		[[nodiscard]] CommandReceipt RequestWhiteboardTransition(WhiteboardWindowIdentity identity,
			std::uint64_t transaction, WhiteboardTransitionAction action, std::function<bool()> stillDesired = {});
		void RequestWhiteboardCursorRefresh() noexcept;
		void LogWhiteboardEvent(std::string_view event, std::uint64_t tx, std::string_view result,
			SettingOwnerEnvironment from, SettingOwnerEnvironment to, WhiteboardWindowState state,
			const EnvironmentWindowSnapshot* before, std::int64_t elapsedMs) const noexcept;
		[[nodiscard]] bool Create(WindowSpec spec);
		[[nodiscard]] bool Destroy(WindowRole role);
		[[nodiscard]] bool Show(WindowRole role, std::function<bool()> stillDesired = {});
		[[nodiscard]] bool Hide(WindowRole role, std::function<bool()> stillDesired = {});
		[[nodiscard]] bool HideAllUserWindows();
		// 受控退出用：只投递给各 HWND owner，不等待可能已经卡住的 owner 完成。
		[[nodiscard]] bool RequestHideAllUserWindows();
		[[nodiscard]] bool SetDrawpadSurfaceVisibility(
			DrawpadSurfaceVisibility visibility,
			std::function<bool()> stillDesired = {}, std::optional<DrawpadSurfaceHandoff> handoff = {});
		[[nodiscard]] bool SetBounds(WindowRole role, const RECT& bounds, std::function<bool()> stillDesired = {});
		// 这些入口仅 try-copy 固定快照，返回 0/nullopt 时调用方保留候选并 Retry。
		[[nodiscard]] SurfacePresentationLease TryAcquirePresentationLease(WindowRole first, WindowRole second = WindowRole::Count) noexcept;
		[[nodiscard]] std::uint64_t PublishCandidate(const WindowCandidate& candidate);
		[[nodiscard]] std::optional<WindowCandidateReceipt> TryReadCandidateReceipt(
			WindowRole primaryRole, std::uint64_t revision) const;
		void CancelCandidate(WindowRole primaryRole, std::uint64_t revision) noexcept;
		void RequestCancelCandidatePreservingReceipt(WindowRole primaryRole, std::uint64_t revision) noexcept;
		[[nodiscard]] std::optional<WindowCandidateReceipt> TryReadCandidateRetirement(WindowRole primaryRole, std::uint64_t revision) const;
		[[nodiscard]] bool CandidateCurrent(WindowRole primaryRole, std::uint64_t revision) const noexcept;
		[[nodiscard]] std::optional<WindowSurfaceState> SurfaceSnapshot(WindowRole role) const;
		void SetCandidateDiagnosticsEnabled(bool enabled) noexcept;
		[[nodiscard]] WindowCandidateDiagnostics CandidateDiagnostics() const noexcept;
		[[nodiscard]] bool SetClickThrough(WindowRole role, bool enabled,
			std::function<bool()> stillDesired = {});
		// Setting 保持顶层应用窗口，只在自身 owner thread 动态加入或离开 Drawpad owner 链。
		[[nodiscard]] bool SetSettingOwnedByDrawpad(bool enabled);
		[[nodiscard]] CommandReceipt RequestSettingOwner(SettingOwnerIntent owner);
		// 只在窗口所属 owner thread 修改扩展样式；调用方不得直接触碰 HWND 样式。
		[[nodiscard]] bool SetExtendedStyleFlags(
			WindowRole role, DWORD setMask, DWORD clearMask);
		// 同一请求分两次轻量 owner 回执；准备后返回消息循环，绝不等待 Render/Host。
		[[nodiscard]] std::optional<WorkspaceWindowPrepared> PrepareWorkspaceWindowPolicy(
			WorkspaceWindowPolicy policy, std::function<bool()> stillDesired = {});
		[[nodiscard]] bool CompleteWorkspaceWindowPolicy(WorkspaceWindowPolicy policy,
			const WorkspaceWindowPrepared& prepared, std::function<bool()> stillDesired = {});
		[[nodiscard]] WorkspaceWindowReceipt RequestPrepareWorkspaceWindowPolicy(
			WorkspaceWindowPolicy policy, std::function<bool()> stillDesired = {});
		[[nodiscard]] WorkspaceWindowReceipt RequestCompleteWorkspaceWindowPolicy(WorkspaceWindowPolicy policy,
			const WorkspaceWindowPrepared& prepared, std::function<bool()> stillDesired = {});
		void SetWorkspaceProgressObserver(std::function<void()> callback);
		[[nodiscard]] bool WhiteboardWindowMode() const noexcept;
		[[nodiscard]] bool WhiteboardWindowMinimized() const noexcept;
		[[nodiscard]] bool WhiteboardWindowGroupMinimized() const noexcept;
		[[nodiscard]] bool CancelPointerCapture();
			// 所有跨线程命令默认有限等待；false 后可由回执区分仍在撤回的在途操作。
			[[nodiscard]] bool RequestTopmostRefresh(RootRaiseTrigger trigger, DWORD timeoutMilliseconds = 1500);
			[[nodiscard]] CommandReceipt LastCommandReceipt() const;
			// 成功 refresh 后在内部锁外调用；传空函数可注销并 drain 正在执行的回调。
			void SetTopmostRefreshObserver(std::function<void()> callback);
			[[nodiscard]] bool SetOverlayTopmost(bool topmost, std::function<bool()> stillDesired = {});
			[[nodiscard]] bool OverlayTopmost() const noexcept;
			// 无焦点 overlay 不会被 Explorer 当成普通全屏窗；显式标记后任务栏才会让出。
			[[nodiscard]] bool SetOverlayFullscreen(bool fullscreen, std::function<bool()> stillDesired = {});
			[[nodiscard]] bool OverlayFullscreen() const noexcept;
			// 桌面/PPT 的 Drawpad 默认全屏（屏蔽边缘手势）；开启后保留底行与 NonRude，兼容自动隐藏任务栏升起。
			void SetDrawpadNonFullscreen(bool enabled) noexcept;
			// ULW 单窗口下 Drawpad 自己承担选择态时，同样保留底行与 NonRude（由 Draw3 呈现协调按实际后端发布）。
			void SetDrawpadSelectionNonFullscreen(bool enabled) noexcept;
			[[nodiscard]] bool PromotePptWindow(WindowRole role);
		[[nodiscard]] bool RequestPromotePptWindow(WindowRole role);
		[[nodiscard]] bool RequestTopmostRefreshAsync(RootRaiseTrigger trigger);
		[[nodiscard]] CommandReceipt RequestWorkspaceRootRaise(bool presentation, std::uint64_t transaction,
			std::function<bool()> stillDesired = {});

		[[nodiscard]] bool BindMessages(
			WindowRole role,
			const Message::BindOptions& options = {});
		[[nodiscard]] bool UnbindMessages(WindowRole role);
		[[nodiscard]] bool Enqueue(WindowRole role, Message::Message message);
		[[nodiscard]] bool Get(
			WindowRole role,
			Message::Message& message,
			Message::Filter filter = Message::Filter::All,
			DWORD timeoutMilliseconds = INFINITE);
		[[nodiscard]] bool TryGet(
			WindowRole role,
			Message::Message& message,
			Message::Filter filter = Message::Filter::All);
		std::size_t Clear(
			WindowRole role,
			Message::Filter filter = Message::Filter::All);
		[[nodiscard]] std::size_t MessageCount(WindowRole role) const noexcept;
		[[nodiscard]] std::uint64_t DroppedMessageCount(WindowRole role) const noexcept;

	private:
		class Impl;
		std::unique_ptr<Impl> impl_;
	};

	// 生产代码共享一个进程级窗口服务；旧交互代码按 HWND 映射到角色队列。
	[[nodiscard]] Service& GetService() noexcept;
	[[nodiscard]] WindowRole RoleFromHandle(HWND hwnd) noexcept;
	[[nodiscard]] bool Enqueue(HWND hwnd, Message::Message message);
	[[nodiscard]] bool Get(
		HWND hwnd,
		Message::Message& message,
		Message::Filter filter = Message::Filter::All,
		DWORD timeoutMilliseconds = INFINITE);
	[[nodiscard]] bool TryGet(
		HWND hwnd,
		Message::Message& message,
		Message::Filter filter = Message::Filter::All);
	std::size_t Clear(
		HWND hwnd,
		Message::Filter filter = Message::Filter::All);
}
