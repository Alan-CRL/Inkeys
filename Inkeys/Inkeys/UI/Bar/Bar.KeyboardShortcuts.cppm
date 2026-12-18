module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Drawing/Draw3/Draw3.Shortcut.h"
#include "../../Input/KeyboardShortcuts.h"
#include "../../Input/ShortcutBindings.h"
#include "../../Log/Log.h"
#include <cstdint>
#include <cstdio>
#include <deque>

#ifdef MessageBox
#undef MessageBox
#endif

// 内部分区：只供 Bar.Interaction.cpp 导入，不经主模块接口导出，
// 以免它全局片段里的 Draw3/输入头进入所有主栏导入方的依赖。
module Inkeys.UI.Bar:KeyboardShortcuts;

import :Main;
import Inkeys.Window;
import Inkeys.UI.MessageBox;
import Inkeys.UI.Freeze;

using namespace Inkeys::UI::UI3;

// 分区内声明不导出；所有业务状态仍归交互线程。
	namespace Keyboard = Inkeys::Input::KeyboardShortcuts;
	namespace ShortcutBindings = Inkeys::Input::Bindings;
	namespace ShortcutCanvas = Inkeys::Drawing::Draw3;

	struct BarShortcutBackend
	{
		static auto Capture() { return ShortcutCanvas::CaptureProductShortcutContext(); }
		static auto Publish(ShortcutCanvas::Bridge::CommandType type,
			const ShortcutCanvas::Shortcuts::Scope& scope, std::uint64_t lease = 0)
		{ return ShortcutCanvas::PublishProductShortcutCommand(type, scope, lease); }
		static auto Fence(const ShortcutCanvas::Shortcuts::Context& expected, std::uint64_t lease)
		{ return ShortcutCanvas::PublishProductShortcutFence(expected, lease); }
		static bool Take(std::uint64_t id, ShortcutCanvas::Shortcuts::Completion& result)
		{ return ShortcutCanvas::TryTakeProductShortcutCompletion(id, result); }
		static void Retire(std::uint64_t id) { ShortcutCanvas::RetireProductShortcutRequest(id); }
		static auto Acquire(const ShortcutCanvas::Shortcuts::Context& expected, bool content = false)
		{ return ShortcutCanvas::AcquireProductShortcutLease(expected, content); }
		static void Release(std::uint64_t id) { ShortcutCanvas::ReleaseProductShortcutLease(id); }
		static auto Foreground() { return reinterpret_cast<std::uint64_t>(GetForegroundWindow()); }
		static void UpdateUi()
		{
			DesktopBarInstance().CollapseAuxiliaryPanels(true);
			DesktopBarInstance().UpdateRendering();
		}
	};

	template<class Backend = BarShortcutBackend>
	class BarKeyboardShortcutOwner
	{
		using Context = ShortcutCanvas::Shortcuts::Context;
		using Completion = ShortcutCanvas::Shortcuts::Completion;
		using Command = Keyboard::Command;
		struct Pending
		{
			Keyboard::Intent intent{};
			std::uint64_t request = 0, lease = 0, freezeRevision = 0;
			bool select = false, toggle = false;
		} pending;
		std::deque<Keyboard::Intent> queue;
		Context context{};
		std::uint64_t scene = 1, generation = 1, ownRevision = 0;
		std::uint64_t chainSourceRevision = 0;
		std::uint64_t foreground = 0, configGeneration = 0, lifecycle = 0;
		bool textInput = false, modal = false, initialized = false;
		std::uint64_t queueDropped = 0, reportedInputDrops = 0, reportedOwnerDrops = 0;
		std::uint32_t lastDropReportTick = 0;

		static bool Success(const Completion& completion) noexcept
		{
			return completion.result == ShortcutCanvas::Shortcuts::Result::Applied ||
				completion.result == ShortcutCanvas::Shortcuts::Result::NoContent;
		}
		void CancelPending()
		{
			if (pending.request) Backend::Retire(pending.request);
			if (pending.lease) Backend::Release(pending.lease);
			pending = {};
		}
		void Retire()
		{
			CancelPending();
			queue.clear();
			chainSourceRevision = 0;
		}
		bool Current(const Keyboard::Intent& intent, bool allowToggleChain = false,
			bool requireAvailable = true) const
		{
			if (intent.lifecycle != lifecycle || intent.sceneScope != scene ||
				intent.contextGeneration != generation || intent.foreground != foreground ||
				intent.configGeneration != configGeneration || intent.serviceGeneration != lifecycle || modal ||
				(requireAvailable && !context.available))
				return false;
			const auto revision = StateModeTransitionRevision();
			return intent.modeRevision == revision || (allowToggleChain && chainSourceRevision &&
				intent.modeRevision == chainSourceRevision && ownRevision == revision);
		}
		bool Select(std::uint64_t revision, std::uint64_t freezeRevision)
		{
			if (!ChangeStateModeForShortcutIfRevision(false, revision, freezeRevision)) return false;
			ownRevision = StateModeTransitionRevision();
			Backend::UpdateUi();
			return true;
		}
		bool VerifyEmptyPage(const Context& cleared, const Keyboard::Intent& intent)
		{
			// NoContent 表示执行前就已空。交接前再次验证同一页，避免覆盖刚写入的笔迹。
			const auto lease = Backend::Acquire(cleared, true);
			if (!lease) return false;
			const auto request = Backend::Fence(cleared, lease);
			if (!request) { Backend::Release(lease); return false; }
			pending = {};
			pending.intent = intent;
			pending.request = request;
			pending.lease = lease;
			pending.freezeRevision = Inkeys::UI::Freeze::Snapshot().revision;
			pending.select = true;
			return true;
		}

		void CompletePending()
		{
			if (!pending.request) return;
			Completion completion;
			if (!Backend::Take(pending.request, completion)) return;
			const auto completed = pending;
			pending = {};
			const bool valid = Success(completion) && Current(completed.intent) &&
				completion.resultContext.scope == context.scope;
			bool selected = false;
			if (valid && completed.select)
				selected = Select(completed.intent.modeRevision, completed.freezeRevision);
			else if (valid && completed.intent.command == Command::Clear &&
				completion.result == ShortcutCanvas::Shortcuts::Result::NoContent)
				(void)VerifyEmptyPage(completion.resultContext, completed.intent);
			if (completed.lease) Backend::Release(completed.lease);
			if (completed.toggle && (!valid || !selected))
			{
				// 后续往返依赖这次退出完成；失败不能把后续 X 解释成又一次清空。
				queue.clear();
				chainSourceRevision = 0;
			}
		}
		bool BeginClear(const Keyboard::Intent& intent, bool toggle)
		{
			pending = {};
			pending.intent = intent;
			pending.select = toggle;
			pending.toggle = toggle;
			pending.freezeRevision = Inkeys::UI::Freeze::Snapshot().revision;
			if (toggle)
			{
				pending.lease = Backend::Acquire(context);
				if (!pending.lease) { pending = {}; return false; }
			}
			pending.request = Backend::Publish(
				ShortcutCanvas::Bridge::CommandType::Clear, context.scope, pending.lease);
			if (!pending.request) { CancelPending(); return false; }
			return true;
		}
		void Dispatch(Keyboard::Intent intent)
		{
			const bool toggle = intent.command == Command::ToggleAnnotation;
			if (!Current(intent, toggle) || textInput) return;
			const auto mode = GetStateModeVersionedSnapshot();
			if (toggle)
			{
				if (!chainSourceRevision) chainSourceRevision = intent.modeRevision;
				intent.modeRevision = mode.revision;
				const auto freeze = Inkeys::UI::Freeze::Snapshot();
				if (IsComputerInteractionMode(mode.state.StateModeSelect))
				{
					// 插件禁用了“进入批注”：快捷键不能从选择或穿透进入批注（白板除外）。没有禁用时只有一次原子读；
					// 不动路由的 modal 位与开关掩码，它们会连退出批注一起停掉。
					if (IsAnnotationEntryDenied(StateModeSelectEnum::IdtPen)) return;
					if (ChangeStateModeForShortcutIfRevision(true, mode.revision, freeze.revision))
					{
						ownRevision = StateModeTransitionRevision();
						Backend::UpdateUi();
					}
				}
				// 与主栏选择按钮一致：白板内分离式也不先清空。
				else if (GetSelectAndClickThroughMode() == 1 && !::WhiteboardActive())
				{
					if (!BeginClear(intent, true))
					{
						queue.clear();
						chainSourceRevision = 0;
					}
				}
				else (void)Select(mode.revision, freeze.revision);
				return;
			}
			if (!intent.global && IsComputerInteractionMode(mode.state.StateModeSelect)) return;
			chainSourceRevision = 0;
			if (intent.command == Command::Custom)
			{
				if (intent.action == ShortcutBindings::Action::Navigate)
				{
					if (!IsComputerInteractionMode(mode.state.StateModeSelect))
						ShortcutBindings::Navigate(intent.digit);
				}
				else
				{
					const auto binding = ShortcutBindings::Lookup(intent.bindingId);
					if (!binding.id || binding.action != intent.action || !binding.enabled ||
						Keyboard::GetStatus().configGeneration != intent.configGeneration) return;
					ShortcutBindings::Execute(binding.action, binding.target);
				}
				return;
			}
			if (intent.command == Command::Clear || intent.command == Command::ClearOnly)
			{
				if (!intent.repeat) (void)BeginClear(intent, false);
				return;
			}
			if (intent.command == Command::Freeze)
			{
				(void)ToggleFreezeForShortcutIfRevision(mode.revision);
				Backend::UpdateUi();
				return;
			}
			const auto command = intent.command == Command::Undo
				? ShortcutCanvas::Bridge::CommandType::Undo : ShortcutCanvas::Bridge::CommandType::Redo;
			pending.intent = intent;
			pending.request = Backend::Publish(command, context.scope);
		}

		void RefreshCanvas()
		{
			const auto next = Backend::Capture();
			if (next.scope != context.scope)
			{
				Retire();
				++scene;
			}
			context = next;
		}

		void Drain()
		{
			Keyboard::Intent intent;
			for (unsigned i = 0; i < 16; ++i)
			{
				RefreshCanvas();
				CompletePending();
				if (pending.request || queue.empty()) break;
				RefreshCanvas();
				// Selection 的 Host 交接尚未完成时保留后继 X，等同一作用域重新开放。
				if (!context.available || queue.empty()) break;
				intent = queue.front();
				queue.pop_front();
				Dispatch(intent);
			}
			if (!pending.request && queue.empty()) chainSourceRevision = 0;
		}

	public:
		// 嵌套等待只收包。切工具/关闭面板必须在 Run 顶层、旧手势退栈之后执行。
		bool Poll(bool dispatch)
		{
			if (dispatch)
			{
				static DWORD lastCatalog = 0;
				const auto now = GetTickCount();
				if (!lastCatalog || now - lastCatalog >= 250)
				{
					lastCatalog = now;
					ShortcutBindings::RefreshComponents();
				}
			}
			const auto next = Backend::Capture();
			const auto status = Keyboard::GetStatus();
			const auto mode = GetStateModeVersionedSnapshot();
			const auto nextForeground = Backend::Foreground();
			const HWND setting = Inkeys::Window::GetService().Handle(Inkeys::Window::WindowRole::Setting);
			const HWND active = reinterpret_cast<HWND>(nextForeground);
			const bool nextTextInput = setting && (active == setting || IsChild(setting, active));
			const bool hardModal = offSignal || Inkeys::UI::MessageBox::IsShowing();
			const bool whiteboardMinimized = ::WhiteboardActive()
				&& Inkeys::Window::GetService().WhiteboardWindowMinimized();
			// 稳定白板按普通批注处理；仅进入/退出过渡与最小化期间暂停并交还系统。
			const bool nextModal = hardModal || WhiteboardSwitching() || whiteboardMinimized;
			const bool changedScene = initialized && next.scope != context.scope;
			const bool changedRoute = initialized && (foreground != nextForeground ||
				textInput != nextTextInput || modal != nextModal ||
				configGeneration != status.configGeneration || lifecycle != status.lifecycleGeneration);
			const bool externalMode = initialized && ownRevision != mode.revision;
			if (changedScene || changedRoute || externalMode)
			{
				Retire();
				if (changedScene) ++scene;
				if (changedRoute) ++generation;
			}
			context = next;
			foreground = nextForeground;
			textInput = nextTextInput;
			modal = nextModal;
			configGeneration = status.configGeneration;
			lifecycle = status.lifecycleGeneration;
			ownRevision = mode.revision;
			initialized = true;
			Keyboard::PublishRoute({ lifecycle, mode.revision, scene, generation, foreground,
				GetTickCount(), !IsComputerInteractionMode(mode.state.StateModeSelect), textInput,
				modal, context.available && !offSignal });
			Keyboard::Intent intent;
			for (unsigned i = 0; i < 16 && Keyboard::TryPop(intent); ++i)
				if (Current(intent, intent.command == Command::ToggleAnnotation, false))
				{
					if (queue.size() < 128) queue.push_back(intent);
					else ++queueDropped;
				}
			const auto now = GetTickCount();
			if ((status.dropped != reportedInputDrops || queueDropped != reportedOwnerDrops) &&
				now - lastDropReportTick >= 1000)
			{
				// 交互 worker 限频汇总饱和诊断，只做非阻塞日志投递。
				Inkeys::Log::TryFormat(Inkeys::Log::Level::Warn, Inkeys::Log::Module::Input, "快捷键队列饱和: inputDropped={}, ownerDropped={}",
					status.dropped, queueDropped);
				reportedInputDrops = status.dropped;
				reportedOwnerDrops = queueDropped;
				lastDropReportTick = now;
			}
			if (!dispatch) return !queue.empty() || pending.request != 0;
			Drain();
			return !queue.empty() || pending.request != 0;
		}
		void Stop() { Retire(); initialized = false; }
		static int ProductionTest() noexcept;
		// 调用方先把白板布置为稳定 Active；验证 X 与按钮一致且分离式不清空。
		static int WhiteboardProductionTest() noexcept;
	};
	// 无窗口探针复用同一个 owner/回执槽，仅把 Host 异步边界替换为可控完成点。
	struct BarShortcutTestBackend
	{
		inline static ShortcutCanvas::Shortcuts::State state;
		inline static std::uint64_t request = 0;
		inline static unsigned clears = 0, undos = 0, redos = 0;
		inline static bool pauseOnRelease = false;
		inline static std::uint64_t foreground = 1;
		static void Reset()
		{
			state.BeginHost();
			ShortcutCanvas::Shortcuts::Context context;
			context.available = true;
			context.hasContent = true;
			context.scope.pageEpoch = 1;
			state.Publish(context, 1);
			request = 0;
			clears = undos = redos = 0;
			pauseOnRelease = false;
			foreground = 1;
		}
		static auto Capture() { return state.Snapshot(); }
		static auto Publish(ShortcutCanvas::Bridge::CommandType type,
			const ShortcutCanvas::Shortcuts::Scope& scope, std::uint64_t = 0)
		{
			request = state.Reserve(scope);
			if (request)
			{
				if (type == ShortcutCanvas::Bridge::CommandType::Clear) ++clears;
				else if (type == ShortcutCanvas::Bridge::CommandType::Undo) ++undos;
				else if (type == ShortcutCanvas::Bridge::CommandType::Redo) ++redos;
			}
			return request;
		}
		static auto Fence(const ShortcutCanvas::Shortcuts::Context& expected, std::uint64_t)
		{
			if (Capture().contentRevision != expected.contentRevision) return std::uint64_t{0};
			return request = state.Reserve(expected.scope);
		}
		static bool Take(std::uint64_t id, ShortcutCanvas::Shortcuts::Completion& result)
		{ return state.Take(id, result); }
		static void Retire(std::uint64_t id) { state.Retire(id); }
		static auto Acquire(const ShortcutCanvas::Shortcuts::Context& expected, bool content = false)
		{ return state.Acquire(expected, content); }
		static void Release(std::uint64_t id)
		{
			if (state.Release(id) && pauseOnRelease)
			{
				auto context = Capture();
				context.available = false;
				state.Publish(context, context.scope.intentEpoch);
			}
		}
		static auto Foreground() { return foreground; }
		static void UpdateUi() {}
		static void Finish(ShortcutCanvas::Shortcuts::Result result)
		{
			auto context = Capture();
			if (result == ShortcutCanvas::Shortcuts::Result::Applied ||
				result == ShortcutCanvas::Shortcuts::Result::NoContent)
			{
				if (result == ShortcutCanvas::Shortcuts::Result::Applied) ++context.contentRevision;
				context.hasContent = false;
				state.Publish(context, context.scope.intentEpoch);
			}
			state.Complete(request, result);
		}
	};

	template<class Backend>
	int BarKeyboardShortcutOwner<Backend>::ProductionTest() noexcept
	{
		try
		{
			const auto require = [](bool ok, const char* check) { if (!ok) throw check; };
			const auto seed = [](BarKeyboardShortcutOwner& owner)
			{
				Backend::Reset();
				ChangeStateModeToPenTool(PenToolSelectionEnum::Laser);
				owner.context = Backend::Capture();
				owner.lifecycle = owner.configGeneration = owner.foreground = 1;
				owner.ownRevision = StateModeTransitionRevision();
				owner.initialized = true;
			};
			const auto input = [](const BarKeyboardShortcutOwner& owner, Command command, std::uint64_t press)
			{
				Keyboard::Intent result;
				result.command = command;
				result.lifecycle = result.serviceGeneration = result.configGeneration = result.foreground = 1;
				result.modeRevision = StateModeTransitionRevision();
				result.sceneScope = owner.scene;
				result.contextGeneration = owner.generation;
				result.pressId = press;
				result.ctrlSessionId = result.gestureGeneration = result.interruptionGeneration = 1;
				return result;
			};
			using Result = ShortcutCanvas::Shortcuts::Result;
			(void)SetSelectAndClickThroughMode(0);
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				const auto first = input(owner, Command::ToggleAnnotation, 1);
				owner.queue.push_back(first);
				owner.queue.push_back(first);
				owner.Drain();
				require(GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen &&
					IsLaserToolActive() && Backend::clears == 0, "combined-two-x-restore-without-clear");
			}
			(void)SetSelectAndClickThroughMode(1);
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				auto first = input(owner, Command::ToggleAnnotation, 1);
				owner.queue.push_back(first);
				owner.Drain();
				require(owner.pending.request && Backend::state.Lease() && Backend::clears == 1 &&
					GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen,
					"separated-x-waits-for-real-clear");
				first.pressId = 2;
				owner.queue.push_back(first);
				Backend::Finish(Result::Applied);
				owner.Drain();
				require(!owner.pending.request && !Backend::state.Lease() && Backend::clears == 1 &&
					IsLaserToolActive(), "separated-two-x-serialize-clear-select-restore");
			}
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				const auto first = input(owner, Command::ToggleAnnotation, 1);
				owner.queue.push_back(first);
				owner.Drain();
				owner.queue.push_back(first);
				Backend::pauseOnRelease = true;
				Backend::Finish(Result::Applied);
				owner.Drain();
				require(GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection &&
					owner.queue.size() == 1, "dependent-x-waits-selection-handoff");
				auto ready = Backend::Capture();
				ready.available = true;
				Backend::state.Publish(ready, ready.scope.intentEpoch);
				owner.Drain();
				require(IsLaserToolActive() && owner.queue.empty() && Backend::clears == 1,
					"dependent-x-resumes-after-selection-handoff");
			}
			for (const auto command : { Command::Clear, Command::ClearOnly })
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				owner.queue.push_back(input(owner, command, 1));
				owner.Drain();
				require(owner.pending.request && !Backend::state.Lease(), "clear-does-not-block-drawing");
				Backend::Finish(Result::NoContent);
				owner.Drain();
				if (command == Command::Clear)
				{
					require(owner.pending.request && Backend::state.Lease() && IsLaserToolActive(),
						"empty-page-waits-for-fence");
					Backend::Finish(Result::NoContent);
					owner.Drain();
					require(GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection &&
						Backend::clears == 1 && !Backend::state.Lease(), "first-empty-clear-selects");
				}
				else require(!owner.pending.request && IsLaserToolActive(), "plain-empty-clear-keeps-tool");
			}
			for (const auto result : { Result::Blocked, Result::Stale, Result::Failed })
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				const auto first = input(owner, Command::ToggleAnnotation, 1);
				owner.queue.push_back(first);
				owner.Drain();
				owner.queue.push_back(first);
				Backend::Finish(result);
				owner.Drain();
				require(IsLaserToolActive() && Backend::clears == 1 && owner.queue.empty() &&
					!Backend::state.Lease(), "failed-x-retires-dependent-toggle-and-own-lease");
			}
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				auto first = input(owner, Command::Clear, 1);
				owner.queue.push_back(first);
				owner.Drain();
				Backend::Finish(Result::Applied);
				owner.Drain();
				auto changed = Backend::Capture();
				++changed.contentRevision;
				changed.hasContent = true;
				Backend::state.Publish(changed, changed.scope.intentEpoch);
				first.pressId = 2;
				owner.queue.push_back(first);
				owner.Drain();
				require(IsLaserToolActive() && Backend::clears == 2 && owner.pending.request &&
					!Backend::state.Lease(), "same-poll-new-ink-delete-starts-fresh-clear");
				Backend::Finish(Result::Applied);
				owner.Drain();
			}
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				auto first = input(owner, Command::Clear, 1);
				owner.queue.push_back(first);
				owner.Drain();
				first.pressId = 2;
				owner.queue.push_back(first);
				Backend::Finish(Result::Applied);
				owner.Drain();
				require(IsLaserToolActive() && Backend::clears == 2 && !Backend::state.Lease(),
					"queued-clear-checks-page-after-first-result");
				Backend::Finish(Result::NoContent);
				owner.Drain();
				require(Backend::state.Lease() && owner.pending.request, "queued-empty-fence");
				Backend::Finish(Result::Stale);
				owner.Drain();
				require(IsLaserToolActive() && !Backend::state.Lease(), "new-ink-during-fence-keeps-tool");
			}
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				owner.queue.push_back(input(owner, Command::Clear, 1));
				owner.Drain();
				owner.Drain();
				Backend::Finish(Result::Applied);
				owner.Drain();
				require(!owner.pending.request && IsLaserToolActive(), "applied-clear-keeps-tool");
				owner.queue.push_back(input(owner, Command::Undo, 2));
				owner.Drain();
				require(Backend::undos == 1 && owner.pending.request,
					"clear-then-undo-uses-stable-page-not-content-generation");
				Backend::Finish(Result::Applied);
				owner.Drain();
			}
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				owner.queue.push_back(input(owner, Command::ToggleAnnotation, 1));
				owner.Drain();
				ChangeStateModeToShape();
				Backend::Finish(Result::Applied);
				owner.Drain();
				require(GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtShape &&
					!Backend::state.Lease(), "late-clear-does-not-replace-new-tool");
			}
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				owner.queue.push_back(input(owner, Command::ToggleAnnotation, 1));
				owner.Drain();
				auto changed = Backend::Capture();
				++changed.scope.pageEpoch;
				Backend::state.Publish(changed, changed.scope.intentEpoch);
				owner.context = Backend::Capture();
				++owner.scene;
				Backend::Finish(Result::Applied);
				owner.Drain();
				require(IsLaserToolActive() && !Backend::state.Lease(), "late-clear-does-not-select-new-page");
			}
			std::fputs("[ShortcutBusinessProduction] PASS: owner roundtrip, clear and empty-page selection, leases, cancellation\n", stderr);
			return 0;
		}
		catch (const char* check)
		{ std::fprintf(stderr, "[ShortcutBusinessProduction] FAIL: %s\n", check); }
		catch (...) { std::fputs("[ShortcutBusinessProduction] FAIL: exception\n", stderr); }
		return 1;
	}

	template<class Backend>
	int BarKeyboardShortcutOwner<Backend>::WhiteboardProductionTest() noexcept
	{
		try
		{
			const auto require = [](bool ok, const char* check) { if (!ok) throw check; };
			require(::WhiteboardActive() && !WhiteboardSwitching(), "whiteboard-probe-is-stable-active");
			const auto previousStyle = GetSelectAndClickThroughMode();
			(void)SetSelectAndClickThroughMode(1);
			Backend::Reset();
			ChangeStateModeToPen();
			BarKeyboardShortcutOwner owner;
			owner.context = Backend::Capture();
			owner.lifecycle = owner.configGeneration = owner.foreground = 1;
			owner.ownRevision = StateModeTransitionRevision();
			owner.initialized = true;
			Keyboard::Intent intent;
			intent.command = Command::ToggleAnnotation;
			intent.lifecycle = intent.serviceGeneration = intent.configGeneration = intent.foreground = 1;
			intent.modeRevision = StateModeTransitionRevision();
			intent.sceneScope = owner.scene;
			intent.contextGeneration = owner.generation;
			intent.pressId = 1;
			intent.ctrlSessionId = intent.gestureGeneration = intent.interruptionGeneration = 1;
			owner.queue.push_back(intent);
			owner.Drain();
			require(GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtSelection
				&& Backend::clears == 0 && !owner.pending.request,
				"whiteboard-separated-x-selects-without-clear-like-button");
			intent.pressId = 2;
			intent.modeRevision = StateModeTransitionRevision();
			owner.queue.push_back(intent);
			owner.Drain();
			require(GetStateModeSnapshot().StateModeSelect == StateModeSelectEnum::IdtPen && Backend::clears == 0,
				"whiteboard-x-restores-annotation");
			(void)SetSelectAndClickThroughMode(previousStyle);
			std::fputs("[ShortcutBusinessProduction] PASS: whiteboard X roundtrip without clear\n", stderr);
			return 0;
		}
		catch (const char* check)
		{ std::fprintf(stderr, "[ShortcutBusinessProduction] FAIL: %s\n", check); }
		catch (...) { std::fputs("[ShortcutBusinessProduction] FAIL: exception\n", stderr); }
		return 1;
	}

	BarKeyboardShortcutOwner<> barKeyboardShortcuts;
