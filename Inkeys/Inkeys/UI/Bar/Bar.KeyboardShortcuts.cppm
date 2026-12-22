module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../../IdtMain.h"
#include "../../../IdtState.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <type_traits>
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
		static auto Now() { return GetTickCount64(); }
		static void Report(bool uncertain)
		{
			using namespace Inkeys::UI::Bar;
			StatusIndicatorSpec spec;
			spec.key = 0x4b42000000000001ULL;
			spec.kind = StatusIndicatorKind::Shortcut;
			spec.lifetime = StatusIndicatorLifetime::Notification;
			spec.accentArgb = 0xffffb749u;
			spec.text = IW(I18nKey.SettingsUI.HotKey.N) + std::wstring(L" · ") +
				(uncertain ? IW(I18nKey.UI.Bar.Components.UnknownLabel) : IW(I18nKey.SettingsUI.HotKey.KeyUnavailable));
			PublishStatusIndicator(spec);
		}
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
			ShortcutBindings::RefreshActiveBar();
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
			std::uint64_t deadline = 0;
		} pending;
		std::deque<Keyboard::Intent> queue;
		Context context{};
		std::uint64_t scene = 1, generation = 1, ownRevision = 0;
		std::uint64_t chainSourceRevision = 0, handoffDeadline = 0;
		std::uint64_t ownFrom = 0; // [ownFrom, ownRevision] 全由快捷键推进，期间按下的键仍有效。
		std::uint64_t foreground = 0, configGeneration = 0, lifecycle = 0;
		bool textInput = false, modal = false, initialized = false;
		std::uint64_t queueDropped = 0, reportedInputDrops = 0, reportedOwnerDrops = 0;
		std::uint32_t lastDropReportTick = 0, lastHeartbeat = 0, maxHeartbeatGap = 0;
		std::uint64_t rejected = 0, lastNotice = 0, timedOut = 0, discarded = 0;
		static constexpr std::uint64_t RequestTimeout = 2000;
		void Report(bool uncertain = false)
		{
			const auto now = Backend::Now();
			if (lastNotice && now - lastNotice < 3000) return;
			lastNotice = now;
			Backend::Report(uncertain);
		}

		static bool Success(const Completion& completion) noexcept
		{
			return completion.result == ShortcutCanvas::Shortcuts::Result::Applied ||
				completion.result == ShortcutCanvas::Shortcuts::Result::NoContent;
		}
		// 撤销和重做由画布核对页面，切换工具不影响它们。
		static bool PageOnly(Command command) noexcept
		{
			return command == Command::Undo || command == Command::RedoY || command == Command::RedoShiftZ;
		}
		static constexpr std::size_t None = static_cast<std::size_t>(-1);
		// 画布要等抬笔才撤销。无关的工具和导航可先执行，清空与往返仍按顺序等待。
		std::size_t NextReady() const noexcept
		{
			if (!pending.request) return queue.empty() ? None : 0;
			if (!PageOnly(pending.intent.command)) return None;
			using Action = ShortcutBindings::Action;
			bool history = false;
			for (std::size_t i = 0; i < queue.size(); ++i)
			{
				const auto& item = queue[i];
				// 离开批注的操作须等此前的撤销完成。组件和导航也可能离开，只在后面还排着撤销时等待。
				const bool leaves = item.action == Action::Select || item.action == Action::PassThrough || item.action == Action::ToggleEraser ||
					(history && (item.action == Action::Component || item.action == Action::Navigate));
				if ((item.command == Command::Custom && !leaves) || item.command == Command::Freeze) return i;
				if (!PageOnly(item.command)) return None;
				history = true;
			}
			return None;
		}
		void AcceptOwnChange(const StateModeVersionedSnapshot& mode, ShortcutBindings::Action action)
		{
			using Action = ShortcutBindings::Action;
			using Mode = StateModeSelectEnum;
			const auto result = GetStateModeVersionedSnapshot();
			const auto before = mode.revision, after = result.revision;
			// 图形预设从其他工具进入时先切到图形，再选预设。
			const std::uint64_t steps = action == Action::ShapePreset && mode.state.StateModeSelect != Mode::IdtShape ? 2 : 1;
			// 增量或最终工具不符，说明期间另有修改，留给下一轮 Poll 按外部变化处理。组件可改动任意状态，不认作自有切换。
			if (after == before || ownRevision != before || after - before > steps || action == Action::Component) return;
			if (action != Action::ToggleEraser)
			{
				const auto expected = action == Action::Eraser ? Mode::IdtEraser :
					action == Action::Shape || action == Action::ShapePreset ? Mode::IdtShape :
					action == Action::Select ? Mode::IdtSelection :
					action == Action::PassThrough ? Mode::IdtClickThrough : Mode::IdtPen;
				if (result.state.StateModeSelect != expected) return;
			}
			if (!ownFrom) ownFrom = before;
			ownRevision = after;
		}
		void CancelPending()
		{
			if (pending.request) Backend::Retire(pending.request);
			if (pending.lease) Backend::Release(pending.lease);
			pending = {};
		}
		void Timeout()
		{
			++timedOut;
			const bool dependent = !pending.request || !PageOnly(pending.intent.command);
			CancelPending();
			// 清空失败后不能补切选择，保留不依赖这次回执的工具和导航，由 Dispatch 再核对身份。
			std::erase_if(queue, [dependent](const Keyboard::Intent& item)
			{
				// 撤销超时只带走后续撤销和重做。独立清空仍会重新核对页面。
				return PageOnly(item.command) || (dependent && (Keyboard::History(item.command) || item.command == Command::ToggleAnnotation));
			});
			handoffDeadline = chainSourceRevision = 0;
			Report(true);
		}
		void Retire()
		{
			CancelPending();
			queue.clear();
			handoffDeadline = chainSourceRevision = ownFrom = 0;
		}
		void RetireForTool()
		{
			if (pending.request && !PageOnly(pending.intent.command)) CancelPending();
			std::erase_if(queue, [](const Keyboard::Intent& item) { return !PageOnly(item.command); });
			handoffDeadline = chainSourceRevision = ownFrom = 0;
		}
		bool Current(const Keyboard::Intent& intent, bool allowToggleChain = false,
			bool requireAvailable = true) const
		{
			if (intent.lifecycle != lifecycle || intent.sceneScope != scene ||
				intent.contextGeneration != generation || intent.foreground != foreground ||
				intent.configGeneration != configGeneration || intent.serviceGeneration != lifecycle || modal ||
				(requireAvailable && !context.available))
				return false;
			if (PageOnly(intent.command)) return true;
			const auto revision = StateModeTransitionRevision();
			if (ownFrom && ownRevision == revision && intent.modeRevision >= ownFrom && intent.modeRevision <= revision) return true;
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
			pending.deadline = Backend::Now() + RequestTimeout;
			pending.lease = lease;
			pending.freezeRevision = Inkeys::UI::Freeze::Snapshot().revision;
			pending.select = true;
			return true;
		}

		void CompletePending()
		{
			if (!pending.request) return;
			Completion completion;
			if (!Backend::Take(pending.request, completion))
			{
				if (Backend::Now() < pending.deadline) return;
				// 先收同号回执，超时只退休，不重发可能已执行的清空或撤销。
				Timeout();
				return;
			}
			const auto completed = pending;
			pending = {};
			const bool valid = Success(completion) && Current(completed.intent) &&
				completion.resultContext.scope == context.scope;
			if (!Success(completion)) Report();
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
			if (!pending.request) { CancelPending(); Report(); return false; }
			pending.deadline = Backend::Now() + RequestTimeout;
			return true;
		}
		void Dispatch(Keyboard::Intent intent)
		{
			const bool toggle = intent.command == Command::ToggleAnnotation;
			if (!Current(intent, toggle, false) || (textInput && !(toggle && intent.global)))
			{
				++discarded;
				return;
			}
			if (Keyboard::History(intent.command) && !context.available) { Report(); return; }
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
			intent.modeRevision = mode.revision; // 已通过准入。清空后的选择要核对执行时的工具，不能沿用按键时的旧修订。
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
					AcceptOwnChange(mode, binding.action);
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
			if (pending.request) pending.deadline = Backend::Now() + RequestTimeout;
			else { pending = {}; Report(); }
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
				if (NextReady() == None) break;
				RefreshCanvas();
				// Selection 的 Host 交接尚未完成时保留后继 X，等同一作用域重新开放。
				const auto next = NextReady();
				if (next == None) break;
				if (!context.available && chainSourceRevision && queue[next].command == Command::ToggleAnnotation)
				{
					// 清空的回执已到，仍须等绘制线程接管选择模式。超时后不再补做相依的往返。
					if (!handoffDeadline) handoffDeadline = Backend::Now() + RequestTimeout;
					if (Backend::Now() < handoffDeadline) break;
					Timeout();
					break;
				}
				handoffDeadline = 0;
				intent = queue[next];
				queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(next));
				Dispatch(intent);
			}
			if (!pending.request && queue.empty()) chainSourceRevision = 0;
		}

	public:
		// 共享线程每轮续租。只有队列中确有新动作时才需要控件让出执行点。
		bool Poll(bool dispatch)
		{
			if constexpr (std::is_same_v<Backend, BarShortcutBackend>)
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
			const bool nextTextInput = ShortcutBindings::SettingsOwnKeys(nextForeground);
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
				if (changedScene || changedRoute) Retire();
				// 离开批注后不能再撤销，留在批注内的切换只作废依赖旧工具的操作。
				else if (IsComputerInteractionMode(mode.state.StateModeSelect)) Retire();
				else RetireForTool();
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
			const auto now = GetTickCount();
			if (lastHeartbeat) maxHeartbeatGap = (std::max)(maxHeartbeatGap, static_cast<std::uint32_t>(now - lastHeartbeat));
			lastHeartbeat = now;
			Keyboard::PublishRoute({ lifecycle, mode.revision, scene, generation, foreground,
				now, !IsComputerInteractionMode(mode.state.StateModeSelect), textInput,
				modal, context.available && !offSignal });
			Keyboard::Intent intent;
			for (unsigned i = 0; i < 16 && Keyboard::TryPop(intent); ++i)
				if (Current(intent, intent.command == Command::ToggleAnnotation, false))
				{
					if (queue.size() < 128) queue.push_back(intent);
					else { ++queueDropped; if (Keyboard::History(intent.command)) Report(); }
				}
				else ++discarded;
			if (status.historyRejected != rejected)
			{
				rejected = status.historyRejected;
				Report();
			}
			if constexpr (std::is_same_v<Backend, BarShortcutBackend>)
			{
				// 仅在调试环境显式请求时采样；不记录键值或窗口内容。
				static const bool trace = GetEnvironmentVariableW(L"INKEYS_SHORTCUT_TRACE", nullptr, 0) != 0;
				static DWORD lastTrace = 0;
				if (trace && now - lastTrace >= 1000)
				{
					lastTrace = now;
					Inkeys::Log::TryFormat(Inkeys::Log::Level::Info, Inkeys::Log::Module::Input,
						"Shortcut hook={} last={} injected={} global={} accepted={} syncPending={} consumed={} paused={} submitted={} dropped={} retired={} unknown={} untrusted={} stale={} unavailable={} discard={} timeout={} late={} maxGap={} host={} canvas={} holdStart={} holdPause={} holdResume={} holdEnd={} holdEndReason={} modifierFix={} hookMaxUs={}",
						status.callbacks, status.lastCallback, status.injected, status.hotkeys, status.acceptedHotkeys, status.synchronizationPending,
						status.consumed, status.paused, status.submitted, status.dropped, status.retired,
						status.unknown, status.untrusted, status.stale, status.unavailable, discarded, timedOut,
						context.lateCompletions, maxHeartbeatGap, context.blocked, context.controllerBlocked,
						status.holdStarts, status.holdPauses, status.holdResumes, status.holdEnds, static_cast<unsigned>(status.lastHoldEnd), status.releasedModifiers, status.longestCallback);
				}
			}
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
			if (dispatch) Drain();
			else if (pending.request && Backend::Now() >= pending.deadline)
			{
				// 仍在控件手势中时，只能退休超时请求，不能在这里切换模式或发起下一步。
				Timeout();
			}
			return NextReady() != None && (!handoffDeadline || context.available);
		}
		unsigned WaitMilliseconds() const
		{
			const auto deadline = pending.request ? pending.deadline : handoffDeadline;
			if (!deadline) return 100;
			const auto now = Backend::Now();
			return now >= deadline ? 0u : static_cast<unsigned>((std::min)(deadline - now, std::uint64_t{100}));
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
		inline static std::uint64_t clock = 100;
		static auto Now() { return clock; }
		static void Report(bool) {}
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
				Backend::clock += RequestTimeout;
				owner.Drain();
				require(owner.timedOut == 1 && owner.queue.empty() && !owner.chainSourceRevision &&
					!Backend::state.Lease(), "selection-handoff-cannot-stall-later-input");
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
			{
				// 默认 Ctrl+E、Ctrl+Z、Ctrl+P 同批到达，再让画布迟迟不执行撤销。
				BarKeyboardShortcutOwner owner;
				seed(owner);
				require(Keyboard::RunInputProbe([](bool (*send)(unsigned, bool), void* ptr)
				{
					auto& worker = *static_cast<BarKeyboardShortcutOwner*>(ptr);
					const auto tap = [&](unsigned key)
					{
						(void)send(0xa2, true);
						const bool owned = send(key, true) && send(key, false);
						(void)send(0xa2, false);
						return owned;
					};
					worker.Poll(true);
					if (!tap('E') || !tap('Z') || !tap('P')) return false;
					worker.Poll(true);
					if (Backend::undos != 1 || !worker.pending.request ||
						GetStateModeSnapshot().StateModeSelect != StateModeSelectEnum::IdtPen) return false;
					// 等待期间再按两次，撤销保持顺序，工具先行。
					if (!tap('Z') || !tap('E')) return false;
					worker.Poll(true);
					if (Backend::undos != 1 || worker.queue.size() != 1 ||
						GetStateModeSnapshot().StateModeSelect != StateModeSelectEnum::IdtEraser) return false;
					// 主栏按钮等外部切换不撤回页面历史操作。
					ChangeStateModeToPen();
					worker.Poll(true);
					if (!worker.pending.request || worker.queue.size() != 1) return false;
					Backend::Finish(Result::Applied);
					worker.Poll(true);
					if (Backend::undos != 2 || !worker.pending.request || !worker.queue.empty()) return false;
					// 等待撤销超时，独立的清空仍保留。
					(void)send(0xa2, true);
					const bool cleared = send(0x2e, true) && send(0x2e, false);
					(void)send(0xa2, false);
					Backend::clock += RequestTimeout;
					worker.Poll(true);
					if (!cleared || Backend::clears != 1 || !worker.pending.request) return false;
					Backend::Finish(Result::Applied);
					worker.Poll(true);
					// 定格与撤销无关，不能挡住后面的工具。
					if (!tap('Z')) return false;
					worker.Poll(true);
					if (!tap('Q') || !tap('E')) return false;
					worker.Poll(true);
					if (Backend::undos != 3 || !worker.pending.request || !worker.queue.empty() ||
						GetStateModeSnapshot().StateModeSelect != StateModeSelectEnum::IdtEraser) return false;
					Backend::Finish(Result::Applied);
					worker.Poll(true);
					// 等待撤销时退出批注，撤销不再执行。
					if (!tap('Z')) return false;
					worker.Poll(true);
					if (Backend::undos != 4 || !worker.pending.request) return false;
					const auto abandoned = Backend::request;
					(void)ChangeStateModeToSelectionFromButton();
					worker.Poll(true);
					ShortcutCanvas::Shortcuts::Request late{ abandoned, Backend::Capture().scope };
					if (worker.pending.request || Backend::state.Authorize(late, Backend::Capture()) != Result::Stale) return false;
					ChangeStateModeToPen();
					worker.Poll(true);
					// 空页上同批切工具和清空，仍可进入选择。
					if (!tap('E')) return false;
					(void)send(0xa2, true);
					(void)send(0x2e, true);
					(void)send(0x2e, false);
					(void)send(0xa2, false);
					worker.Poll(true);
					Backend::Finish(Result::NoContent);
					worker.Poll(true);
					Backend::Finish(Result::NoContent);
					worker.Poll(true);
					if (GetStateModeSnapshot().StateModeSelect != StateModeSelectEnum::IdtSelection) return false;
					ChangeStateModeToPen();
					worker.Poll(true);
					// 切页后旧撤销和其后的操作都不能执行。
					if (!tap('Z')) return false;
					auto changed = Backend::Capture();
					++changed.scope.pageEpoch;
					Backend::state.Publish(changed, changed.scope.intentEpoch);
					worker.Poll(true);
					return !worker.pending.request && worker.queue.empty() && Backend::undos == 4;
				}, &owner), "rapid-shortcuts-keep-order-without-blocking-tools");
			}
			{
				BarKeyboardShortcutOwner owner;
				seed(owner);
				require(Keyboard::RunInputProbe([](bool (*send)(unsigned, bool), void* ptr)
				{
					auto& worker = *static_cast<BarKeyboardShortcutOwner*>(ptr);
					worker.Poll(true);
					(void)send(0xa2, true);
					if (!send('Z', true) || !send('Z', false)) return false;
					(void)send(0xa2, false);
					if (!worker.Poll(false)) return false;
					worker.Poll(true);
					if (!worker.pending.request || Backend::undos != 1 || worker.Poll(false)) return false;
					(void)send(0xa2, true);
					if (!send('E', true) || !send('E', false)) return false;
					(void)send(0xa2, false);
					Backend::clock += RequestTimeout;
					if (!worker.Poll(false) || worker.queue.size() != 1 ||
						worker.queue.front().action != ShortcutBindings::Action::Eraser) return false;
					worker.queue.clear();
					if (worker.pending.request || worker.timedOut != 1) return false;
					Backend::Finish(Result::Applied);
					(void)send(0xa2, true);
					(void)send('Z', true);
					worker.Poll(true);
					if (Backend::undos != 2 || !send('Z', false)) return false;
					Backend::clock += RequestTimeout;
					Backend::Finish(Result::Applied);
					worker.Poll(true);
					if (worker.pending.request || worker.timedOut != 1 || !worker.queue.empty()) return false;
					const auto retired = Keyboard::GetStatus().retired;
					if (!send('Z', true) || !send('Z', false)) return false;
					ShortcutBindings::BeginCapture();
					worker.Poll(true);
					ShortcutBindings::EndCapture();
					return Keyboard::GetStatus().retired == retired + 1 && Backend::undos == 2;
				}, &owner), "module-to-owner-undo-timeout-recovery");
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
