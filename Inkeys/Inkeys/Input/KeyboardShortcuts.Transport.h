#pragma once

#include "KeyboardShortcuts.Bindings.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <utility>

namespace Inkeys::Input::KeyboardShortcuts::Transport
{
	static_assert(std::atomic_uint64_t::is_always_lock_free);
	static_assert(std::atomic_size_t::is_always_lock_free);
	inline constexpr std::uint32_t OwnerLeaseMilliseconds = 250;
	inline constexpr auto BootstrapKeys = []
	{
		std::array<unsigned, 256> keys{};
		for (unsigned i = 0; i < keys.size(); ++i) keys[i] = i;
		return keys;
	}();
	// 同 tick 的新消息宁可舍弃，也不能把配置切换前的全局动作重新认领。
	[[nodiscard]] constexpr bool HotkeyAfterConfiguration(std::uint32_t eventTime, std::uint32_t configuredAt) noexcept
	{ return static_cast<std::int32_t>(eventTime - configuredAt) > 0; }

	template<class T, std::size_t Capacity>
	class SpscRing
	{
		static_assert(Capacity > 1);
		std::array<T, Capacity> entries{};
		std::atomic_size_t read = 0, write = 0;
	public:
		[[nodiscard]] bool TryPush(const T& value) noexcept
		{
			const auto position = write.load(std::memory_order_relaxed);
			const auto next = (position + 1) % Capacity;
			if (next == read.load(std::memory_order_acquire)) return false;
			entries[position] = value;
			write.store(next, std::memory_order_release);
			return true;
		}
		[[nodiscard]] bool TryPop(T& value) noexcept
		{
			const auto position = read.load(std::memory_order_relaxed);
			if (position == write.load(std::memory_order_acquire)) return false;
			value = entries[position];
			read.store((position + 1) % Capacity, std::memory_order_release);
			return true;
		}
	};

	// 载荷也是原子；读方只作一次一致性尝试，绝不等待发布线程。
	class RoutePublisher
	{
		std::atomic_uint64_t serial = 0;
		std::atomic_uint64_t lifecycle = 0, mode = 0, scene = 0, context = 0, foreground = 0;
		std::atomic_uint32_t heartbeat = 0, flags = 0;
	public:
		void Publish(const RouteSnapshot& value) noexcept
		{
			serial.fetch_add(1, std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_release);
			lifecycle.store(value.lifecycle, std::memory_order_relaxed);
			mode.store(value.modeRevision, std::memory_order_relaxed);
			scene.store(value.sceneScope, std::memory_order_relaxed);
			context.store(value.contextGeneration, std::memory_order_relaxed);
			foreground.store(value.foreground, std::memory_order_relaxed);
			heartbeat.store(value.heartbeatTick, std::memory_order_relaxed);
			flags.store((value.annotation ? 1U : 0U) | (value.textInput ? 2U : 0U)
				| (value.modal ? 4U : 0U) | (value.businessReady ? 8U : 0U), std::memory_order_relaxed);
			serial.fetch_add(1, std::memory_order_release);
		}
		[[nodiscard]] bool TryRead(RouteSnapshot& value) const noexcept
		{
			const auto before = serial.load(std::memory_order_acquire);
			if (before & 1U) return false;
			value.lifecycle = lifecycle.load(std::memory_order_relaxed);
			value.modeRevision = mode.load(std::memory_order_relaxed);
			value.sceneScope = scene.load(std::memory_order_relaxed);
			value.contextGeneration = context.load(std::memory_order_relaxed);
			value.foreground = foreground.load(std::memory_order_relaxed);
			value.heartbeatTick = heartbeat.load(std::memory_order_relaxed);
			const auto bits = flags.load(std::memory_order_relaxed);
			value.annotation = (bits & 1U) != 0;
			value.textInput = (bits & 2U) != 0;
			value.modal = (bits & 4U) != 0;
			value.businessReady = (bits & 8U) != 0;
			std::atomic_thread_fence(std::memory_order_acquire);
			return before == serial.load(std::memory_order_acquire);
		}
	};

	struct KeyEvent
	{
		std::uint32_t virtualKey = 0, scanCode = 0, flags = 0, time = 0;
		std::uintptr_t extraInfo = 0;
		bool down = false, injected = false, extended = false;
		Source source = Source::Keyboard;
	};
	struct Decision
	{
		bool consume = false, submit = false, holdStarted = false, holdResumed = false;
		HoldEnd holdEnded = HoldEnd::None;
		enum class Rejection { None, Unknown, Untrusted, Stale, Unavailable } rejected = Rejection::None;
		Intent intent;
	};

	class Matcher
	{
		struct Press
		{
			bool down = false, known = false, owned = false, repeatAllowed = false;
			Entry entry;
			std::uint64_t id = 0, config = 0, context = 0, mode = 0, scene = 0, foreground = 0;
			std::uint32_t holdEpoch = 0, holdOrder = 0;
		};
		std::array<Press, 256> keys{};
		std::array<bool, 256> injectedModifiers{};
		std::array<bool, 256> absentModifiers{};
		// 修饰键松开后，依赖它的按住操作须重新按下，不能由后续重复恢复。代次从 1 开始，0 表示已撤销资格。
		bool ReleaseModifiers(unsigned released, Holds& holds) noexcept
		{
			if (!released) return false;
			bool ended = false;
			for (auto& press : keys)
				if (press.down && press.holdEpoch && (press.entry.trigger.modifiers & released))
				{
					press.holdEpoch = 0;
					ended = true;
				}
			holds.ReleaseModifiers(released);
			return ended;
		}
		std::uint64_t nextPress = 0, ctrlSession = 0, gesture = 1, interruption = 1, lastForeground = 0;
		[[nodiscard]] bool Down(unsigned key) const noexcept { return keys[key].down && keys[key].known; }
		[[nodiscard]] bool Ctrl() const noexcept { return Down(0xa2) || Down(0xa3); }
		[[nodiscard]] bool Shift() const noexcept { return Down(0xa0) || Down(0xa1); }
		[[nodiscard]] bool Alt() const noexcept { return Down(0xa4) || Down(0xa5); }
		[[nodiscard]] bool Win() const noexcept { return Down(0x5b) || Down(0x5c); }
		[[nodiscard]] static unsigned Normalize(const KeyEvent& event) noexcept
		{
			if (event.virtualKey == 0x11) return event.extended ? 0xa3 : 0xa2;
			if (event.virtualKey == 0x12) return event.extended ? 0xa5 : 0xa4;
			if (event.virtualKey == 0x10) return event.scanCode == 0x36 ? 0xa1 : 0xa0;
			return event.virtualKey;
		}
		[[nodiscard]] static bool Modifier(unsigned key) noexcept
		{
			return (key >= 0xa0 && key <= 0xa5) || key == 0x5b || key == 0x5c;
		}
	public:
		[[nodiscard]] unsigned Modifiers() const noexcept
		{
			for (const unsigned key : { 0xa0U, 0xa1U, 0xa2U, 0xa3U, 0xa4U, 0xa5U, 0x5bU, 0x5cU })
				if ((keys[key].down && !keys[key].known) || injectedModifiers[key]) return 16;
			return PhysicalModifiers();
		}
		[[nodiscard]] unsigned PhysicalModifiers() const noexcept
		{
			return (Alt() ? 1U : 0U) | (Ctrl() ? 2U : 0U) | (Shift() ? 4U : 0U) | (Win() ? 8U : 0U);
		}
		[[nodiscard]] static Intent MakeIntent(const Entry& entry, const RouteSnapshot& route,
			std::uint64_t config, std::uint64_t service, std::uint64_t press, bool repeat) noexcept
		{
			Intent intent;
			intent.command = entry.GetCommand();
			intent.action = entry.action;
			intent.bindingId = entry.id;
			intent.global = entry.global;
			if (entry.action == Action::Navigate) intent.digit = entry.trigger.key - '0';
			intent.lifecycle = route.lifecycle;
			intent.modeRevision = route.modeRevision;
			intent.sceneScope = route.sceneScope;
			intent.contextGeneration = route.contextGeneration;
			intent.foreground = route.foreground;
			intent.configGeneration = config;
			intent.serviceGeneration = service;
			intent.pressId = press;
			intent.repeat = repeat;
			return intent;
		}
		void Reset() noexcept { *this = Matcher{}; }
		[[nodiscard]] bool ModifierDown() const noexcept
		{
			for (const unsigned key : { 0xa0U, 0xa1U, 0xa2U, 0xa3U, 0xa4U, 0xa5U, 0x5bU, 0x5cU })
				if (keys[key].down || injectedModifiers[key]) return true;
			return false;
		}
		// 锁屏或前台权限更高时钩子收不到抬键。采样须由调用方确认可信，连续两次都已抬起才清理，
		// 以免把钩子刚看到、系统状态尚未更新的新按压当成遗漏。
		[[nodiscard]] unsigned ReconcileModifiers(const std::array<bool, 256>& held, Holds& holds) noexcept
		{
			unsigned count = 0;
			const auto before = PhysicalModifiers();
			for (const unsigned key : { 0xa0U, 0xa1U, 0xa2U, 0xa3U, 0xa4U, 0xa5U, 0x5bU, 0x5cU })
			{
				auto& press = keys[key];
				// 录入期间拦截的修饰键不会更新系统状态，只能等真实抬起。启动时已按住的键同样可能错过抬起。
				const bool tracked = (press.down && !press.owned) || injectedModifiers[key];
				if (!tracked || press.owned || held[key]) { absentModifiers[key] = false; continue; }
				if (!std::exchange(absentModifiers[key], true)) continue;
				absentModifiers[key] = injectedModifiers[key] = false;
				press = Press{};
				press.known = true;
				++count;
			}
			if (count)
			{
				++gesture;
				++interruption;
				(void)ReleaseModifiers(before & ~PhysicalModifiers(), holds);
			}
			return count;
		}
		void SeedInitialState(const std::array<bool, 256>& held) noexcept
		{
			// 仅受保护的启动快照可调用；不覆盖采样期间已由 Hook 观察到的任何边沿。
			for (const auto key : BootstrapKeys) if (!keys[key].known && !keys[key].down)
			{
				keys[key].down = held[key];
				keys[key].known = !held[key]; // 启动时已按住的键仍等真实 Up，不能接管其 repeat。
			}
		}
		[[nodiscard]] bool Synchronized() const noexcept
		{
			for (const auto key : BootstrapKeys)
				if ((key == 2 || key == 5 || key == 6 || (key >= 7 && key < 255 && (key < 16 || key > 18))) &&
					!keys[key].known) return false;
			return true;
		}
		[[nodiscard]] GestureState GetGestureState() const noexcept { return { ctrlSession, gesture, interruption, Ctrl(), true }; }
		[[nodiscard]] Decision Handle(const KeyEvent& event, const RouteSnapshot& route, bool trusted,
			bool fresh, std::uint32_t enabled, std::uint64_t config, std::uint64_t service,
			const Table& table, Capture& capture, Holds& holds, Holds::Era era, std::uint32_t now) noexcept
		{
			Decision result;
			if (event.virtualKey >= keys.size() || event.source == Source::Pen) return result;
			if (event.source == Source::Mouse && event.virtualKey != 2 && event.virtualKey != 5 && event.virtualKey != 6) return result;
			if (event.source == Source::Keyboard && event.virtualKey < 7) return result;
			const auto key = Normalize(event);
			absentModifiers[key] = false;
			if (event.injected)
			{
				// 注入修饰键只能阻止新的精确组合，不建立物理动作、也不清理物理按压所有权。
				if (Modifier(key))
				{
					injectedModifiers[key] = event.down;
					++gesture;
					++interruption;
				}
				return result;
			}
			auto& press = keys[key];
			if (route.foreground != lastForeground) { lastForeground = route.foreground; ++gesture; ++interruption; }
			if (!event.down)
			{
				result.consume = press.down && press.owned;
				const bool wasCtrl = Ctrl();
				if (press.down && holds.Active(key, holds.Now())) result.holdEnded = HoldEnd::KeyUp;
				holds.Release(key, now);
				const auto oldMods = PhysicalModifiers();
				// 同侧真实抬起也结束缺少配对 Up 的模拟阻断，绝不由模拟 Up 清掉物理按压。
				if (Modifier(key)) injectedModifiers[key] = false;
				press = Press{};
				press.known = true;
				if (Modifier(key) && ReleaseModifiers(oldMods & ~PhysicalModifiers(), holds)) result.holdEnded = HoldEnd::Modifier;
				if (wasCtrl && !Ctrl()) ++gesture;
				return result;
			}
			const bool repeat = press.down;
			const auto mods = Modifiers();
			const Trigger trigger{ event.source, key, mods };
			if (repeat)
			{
				result.consume = press.owned;
				if (press.owned && press.entry.devices)
				{
					// 退出批注、录入、改绑等会换代，这次按压不再恢复。前台变化和按下时路由过期可以恢复。
					if (fresh && trusted && route.annotation && !route.textInput && !route.modal && !capture.Active() &&
						press.config == config && press.holdEpoch == era.end && press.entry.trigger == trigger && !holds.Active(key, era))
						if (const auto* held = table.Find(trigger); held && held->devices)
						{
							holds.Press(key, table, held, era, config, press.holdOrder);
							result.holdResumed = true;
						}
					return result;
				}
				if (!press.repeatAllowed || !press.entry.Repeatable() || event.source != Source::Keyboard ||
					!fresh || !trusted || !route.businessReady || !route.annotation || capture.Active() ||
					route.textInput || route.modal || press.config != config || press.mode != route.modeRevision ||
					press.scene != route.sceneScope || press.context != route.contextGeneration ||
					press.foreground != route.foreground || press.entry.trigger != trigger ||
					!(enabled & Flag(press.entry.GetCommand()))) return result;
			}
			else
			{
				const bool wasCtrl = Ctrl();
				press.down = true;
				press.id = ++nextPress;
				if (Modifier(key))
				{
					if (!wasCtrl && Ctrl()) ++ctrlSession;
					if (key != 0xa2 && key != 0xa3) { ++gesture; ++interruption; }
					press.owned = press.known && capture.Active();
					result.consume = press.owned;
					return result;
				}
				if (key != 0x2e) { ++gesture; ++interruption; }
				if (!press.known || mods > 15)
				{
					result.rejected = Decision::Rejection::Unknown;
					return result;
				}
				if (capture.Record(trigger))
				{
					press.owned = result.consume = true;
					return result;
				}
				const Entry navigation{ trigger, 0, Action::Navigate };
				const auto* match = table.navigation && Bindings::Reserved(trigger) ? &navigation : table.Find(trigger);
				// 已注册的全局组合只由 WM_HOTKEY 交付。注册失败也不能在此抢占。
				if (!trusted && match && !match->RegisteredKey()) result.rejected = Decision::Rejection::Untrusted;
				if (!trusted || route.modal || !match || match->RegisteredKey() ||
					(!match->global && (!route.annotation || route.textInput))) return result;
				const auto command = match->GetCommand();
				if (command <= Command::Freeze && !(enabled & Flag(command))) return result;
				// 归属先于功能准入。即使暂不可用，也不能把这次按压的任何后续边沿交给下层。
				press.owned = result.consume = true;
				press.repeatAllowed = fresh && route.businessReady;
				press.entry = *match;
				press.config = config;
				press.context = route.contextGeneration;
				press.mode = route.modeRevision;
				press.scene = route.sceneScope;
				press.foreground = route.foreground;
				if (match->devices)
				{
					press.holdEpoch = era.end;
					press.holdOrder = holds.NextOrder();
					result.holdStarted = fresh;
					if (fresh) holds.Press(key, table, match, era, config, press.holdOrder);
					else result.rejected = Decision::Rejection::Stale;
					return result;
				}
			}
			result.submit = fresh && (route.businessReady || !History(press.entry.GetCommand()));
			if (!result.submit)
				result.rejected = fresh ? Decision::Rejection::Unavailable : Decision::Rejection::Stale;
			result.intent = MakeIntent(press.entry, route, config, service, press.id, repeat);
			result.intent.ctrlSessionId = ctrlSession;
			result.intent.gestureGeneration = gesture;
			result.intent.interruptionGeneration = interruption;
			return result;
		}
		[[nodiscard]] Decision Hotkey(const Entry& entry, const RouteSnapshot& route, bool trusted, bool fresh,
			std::uint32_t enabled, std::uint64_t config, std::uint64_t service) noexcept
		{
			Decision result;
			if (!trusted || route.modal ||
				(entry.GetCommand() <= Command::Freeze && !(enabled & Flag(entry.GetCommand())))) return result;
			result.submit = fresh && (route.businessReady || !History(entry.GetCommand()));
			if (!result.submit)
				result.rejected = fresh ? Decision::Rejection::Unavailable : Decision::Rejection::Stale;
			result.intent = MakeIntent(entry, route, config, service, ++nextPress, false);
			return result;
		}
	};

	class Bridge
	{
		RoutePublisher routes;
		SpscRing<Intent, 256> intents;
		Matcher matcher;
		Table defaults{ Bindings::Defaults() };
		Capture capture;
		Holds holds;
		std::atomic_uint32_t modifiers = 0;
		std::array<std::atomic_uint32_t, 16> penKeys{};
		std::atomic_uint64_t penPress = 1ULL << 63;
		std::atomic_flag submitting{};
		std::atomic_bool navigation = true;
		std::atomic_uint64_t holdConfig = 1;
		RouteSnapshot lastRoute;
		std::atomic_uint64_t gestureSerial = 0, gestureSession = 0, gestureRevision = 0, interruptionRevision = 0;
		std::atomic_bool controlDown = false, synchronized = false;
		std::atomic_uint64_t submitted = 0, dropped = 0, consumed = 0, paused = 0;
		std::atomic_uint64_t stale = 0, unavailable = 0, historyRejected = 0, unknown = 0, untrusted = 0;
		std::atomic_uint64_t holdStarts = 0, holdPauses = 0, holdResumes = 0, holdEnds = 0, releasedModifiers = 0;
		std::atomic<HoldEnd> lastHoldEnd = HoldEnd::None;
		void EndHolds(HoldEnd reason) noexcept
		{
			if (holds.Any()) { ++holdEnds; lastHoldEnd.store(reason); }
			holds.Cancel();
		}
		void PublishGesture() noexcept
		{
			const auto state = matcher.GetGestureState();
			if (!synchronized.load(std::memory_order_relaxed)) synchronized.store(matcher.Synchronized(), std::memory_order_release);
			modifiers.store(matcher.Modifiers());
			gestureSerial.fetch_add(1, std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_release);
			gestureSession.store(state.ctrlSessionId, std::memory_order_relaxed);
			controlDown.store(state.controlDown, std::memory_order_relaxed);
			gestureRevision.store(state.gestureGeneration, std::memory_order_relaxed);
			interruptionRevision.store(state.interruptionGeneration, std::memory_order_relaxed);
			gestureSerial.fetch_add(1, std::memory_order_release);
		}
		[[nodiscard]] bool ReadRoute(RouteSnapshot& route, std::uint64_t foreground,
			std::uint32_t now, bool& fresh) noexcept
		{
			RouteSnapshot next;
			if (routes.TryRead(next) && next.lifecycle && next.foreground == foreground)
			{
				route = next;
				lastRoute = next;
				fresh = now - route.heartbeatTick <= OwnerLeaseMilliseconds;
				return true;
			}
			// 发布碰撞时仅延续同前台最后可信归属，不提交新业务。
			route = lastRoute;
			fresh = false;
			return route.lifecycle && route.foreground == foreground;
		}
		void Submit(const Decision& decision) noexcept
		{
			using Reason = Decision::Rejection;
			if (decision.rejected == Reason::Unknown) ++unknown;
			if (decision.rejected == Reason::Untrusted) ++untrusted;
			if (decision.rejected == Reason::Stale) ++stale;
			if (decision.rejected == Reason::Unavailable) ++unavailable;
			if (decision.holdStarted) ++holdStarts;
			if (decision.holdResumed) ++holdResumes;
			if (decision.holdEnded != HoldEnd::None) { ++holdEnds; lastHoldEnd.store(decision.holdEnded); }
			const bool history = History(decision.intent.command);
			if (!decision.submit && history && !decision.intent.repeat) ++historyRejected;
			if (decision.consume) consumed.fetch_add(1, std::memory_order_relaxed);
			if (!decision.submit) { if (decision.consume) paused.fetch_add(1, std::memory_order_relaxed); return; }
			// RTS 与低级钩子可能同时提交，争用时按已有饱和策略丢弃，不等待另一线程。
			if (submitting.test_and_set(std::memory_order_acquire))
			{
				++dropped;
				if (history && !decision.intent.repeat) ++historyRejected;
				return;
			}
			const bool accepted = intents.TryPush(decision.intent);
			submitting.clear(std::memory_order_release);
			if (accepted) submitted.fetch_add(1, std::memory_order_relaxed);
			else
			{
				++dropped;
				if (history && !decision.intent.repeat) ++historyRejected;
			}
		}
	public:
		void ResetProducer() noexcept
		{
			matcher.Reset();
			synchronized.store(false);
			EndHolds(HoldEnd::Service);
			DisconnectPen();
			capture.End();
			lastRoute = {};
			PublishGesture();
		}
		void SeedInitialState(const std::array<bool, 256>& held) noexcept
		{
			matcher.SeedInitialState(held);
			PublishGesture();
		}
		[[nodiscard]] bool ModifierDown() const noexcept { return matcher.ModifierDown(); }
		void ReconcileModifiers(const std::array<bool, 256>& held) noexcept
		{
			const bool active = holds.Any();
			if (const auto count = matcher.ReconcileModifiers(held, holds))
			{
				if (active && !holds.Any()) { ++holdEnds; lastHoldEnd.store(HoldEnd::Modifier); }
				releasedModifiers.fetch_add(count);
				PublishGesture();
			}
		}
		[[nodiscard]] bool Synchronized() const noexcept { return synchronized.load(std::memory_order_acquire); }
		void PublishRoute(const RouteSnapshot& route) noexcept
		{
			RouteSnapshot old;
			const auto reason = !route.annotation ? HoldEnd::Annotation : route.modal ? HoldEnd::Modal :
				route.textInput ? HoldEnd::TextInput : !routes.TryRead(old) || old.lifecycle != route.lifecycle
				? HoldEnd::Service : HoldEnd::None;
			const bool pause = reason == HoldEnd::None && old.foreground != route.foreground;
			if (reason != HoldEnd::None) EndHolds(reason);
			else if (pause) { if (holds.Any()) ++holdPauses; holds.Pause(); }
			routes.Publish(route);
			// 钩子可能取得新代次却仍读到旧路由，换完后再推进一次，废掉这段时间写入的状态。
			if (reason != HoldEnd::None) holds.Cancel();
			else if (pause) holds.Pause();
		}
		void Changed(bool navigate, std::uint64_t config) noexcept
		{
			holdConfig.store(config);
			navigation.store(navigate);
			EndHolds(HoldEnd::Configuration);
		}
		void BeginCapture() noexcept { capture.Begin(); EndHolds(HoldEnd::Capture); }
		void EndCapture() noexcept { capture.End(); }
		bool TakeCapture(Trigger& trigger) noexcept { return capture.Take(trigger); }
		bool Capturing() const noexcept { return capture.Active(); }
		[[nodiscard]] bool Annotation(std::uint32_t now) const noexcept
		{
			RouteSnapshot route;
			return !capture.Active() && routes.TryRead(route) && route.lifecycle && route.annotation &&
				!Bindings::SettingsOwnKeys(route.foreground) &&
				!route.modal && !route.textInput && now - route.heartbeatTick <= OwnerLeaseMilliseconds;
		}
		[[nodiscard]] bool AltVisible(std::uint32_t now) const noexcept
		{
			return navigation.load() && modifiers.load() == 1 && Annotation(now);
		}
		[[nodiscard]] Bindings::Held CurrentHold(std::uint8_t device, std::uint32_t now) const noexcept
		{
			return Annotation(now) ? holds.Current(device, holdConfig.load(), now) : Bindings::Held{};
		}
		void ReleasePen(unsigned index, HoldEnd reason) noexcept
		{
			if (holds.Active(256 + index, holds.Now())) { ++holdEnds; lastHoldEnd.store(reason); }
			holds.Release(256 + index);
		}
		void DisconnectPen() noexcept
		{
			for (unsigned i = 0; i < penKeys.size(); ++i)
			{
				ReleasePen(i, HoldEnd::Service);
				penKeys[i].store(0);
			}
		}
		void HandlePen(std::uint32_t key, bool down, std::uint64_t foreground, std::uint32_t now,
			std::uint64_t config, std::uint64_t service, const Table& table) noexcept
		{
			if (!key) return;
			const auto era = holds.Now();
			unsigned slot = static_cast<unsigned>(penKeys.size());
			for (unsigned i = 0; i < penKeys.size(); ++i)
			{
				const auto held = penKeys[i].load();
				if (held == key)
				{
					if (!down)
					{
						ReleasePen(i, HoldEnd::KeyUp);
						penKeys[i].store(0);
					}
					return;
				}
				if (!held) slot = i;
			}
			if (!down || slot == penKeys.size()) return;
			unsigned empty = 0;
			if (!penKeys[slot].compare_exchange_strong(empty, key)) return;
			const Trigger trigger{ Source::Pen, key, modifiers.load() };
			if (trigger.modifiers > 15 || capture.Record(trigger)) return;
			RouteSnapshot route;
			if (!routes.TryRead(route) || !route.lifecycle || route.modal ||
				route.textInput || Bindings::SettingsOwnKeys(foreground) || !route.annotation || route.foreground != foreground ||
				now - route.heartbeatTick > OwnerLeaseMilliseconds) return;
			// 窗口级 RTS 没有全局覆盖，不能将仅在本窗口收到的事件当作全局绑定。
			const auto* match = table.Find(trigger);
			if (!match || match->global) return;
			if (match->devices)
			{
				holds.Press(256 + slot, table, match, era, config, holds.NextOrder());
				++holdStarts;
				if (penKeys[slot].load() != key) holds.Release(256 + slot);
				return;
			}
			Decision decision;
			decision.intent = Matcher::MakeIntent(*match, route, config, service, ++penPress, false);
			decision.submit = route.businessReady || !History(decision.intent.command);
			if (!decision.submit) decision.rejected = Decision::Rejection::Unavailable;
			Submit(decision);
		}
		[[nodiscard]] bool TryPop(Intent& intent) noexcept { return intents.TryPop(intent); }
		[[nodiscard]] bool HandleKey(const KeyEvent& event, std::uint64_t foreground, std::uint32_t now,
			std::uint32_t enabled, std::uint64_t config, std::uint64_t service, const Table* table = nullptr) noexcept
		{
			const auto era = holds.Now();
			RouteSnapshot route;
			bool fresh = false;
			const bool trusted = ReadRoute(route, foreground, now, fresh);
			if (!trusted) route.foreground = foreground;
			// 文本框刚获得焦点时主栏可能尚未发布新路由，前台设置直接优先。
			if (Bindings::SettingsOwnKeys(foreground)) route.textInput = true;
			const auto decision = matcher.Handle(event, route, trusted, fresh, enabled, config, service, table ? *table : defaults, capture, holds, era, now);
			PublishGesture();
			Submit(decision);
			return decision.consume;
		}
		void HandleHotkey(std::uint64_t foreground, std::uint32_t now, std::uint32_t enabled,
			std::uint64_t config, std::uint64_t service, const Entry* entry = nullptr) noexcept
		{
			if (capture.Active()) return;
			if (!entry) entry = defaults.Find({ Source::Keyboard, 'X', 3 });
			RouteSnapshot route;
			bool fresh = false;
			const bool trusted = ReadRoute(route, foreground, now, fresh);
			Submit(matcher.Hotkey(*entry, route, trusted, fresh, enabled, config, service));
		}
		[[nodiscard]] GestureState GetGestureState() const noexcept
		{
			GestureState state;
			const auto before = gestureSerial.load(std::memory_order_acquire);
			if (before & 1U) return state;
			state.gestureGeneration = gestureRevision.load(std::memory_order_relaxed);
			state.ctrlSessionId = gestureSession.load(std::memory_order_relaxed);
			state.interruptionGeneration = interruptionRevision.load(std::memory_order_relaxed);
			state.controlDown = controlDown.load(std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_acquire);
			state.valid = before == gestureSerial.load(std::memory_order_acquire);
			return state;
		}
		void ReadCounters(Status& status) const noexcept
		{
			status.stale = stale.load();
			status.holdStarts = holdStarts.load();
			status.holdPauses = holdPauses.load();
			status.holdResumes = holdResumes.load();
			status.holdEnds = holdEnds.load();
			status.lastHoldEnd = lastHoldEnd.load();
			status.releasedModifiers = releasedModifiers.load();
			status.unknown = unknown.load();
			status.untrusted = untrusted.load();
			status.unavailable = unavailable.load();
			status.historyRejected = historyRejected.load();
			status.submitted = submitted.load(std::memory_order_relaxed);
			status.dropped = dropped.load(std::memory_order_relaxed);
			status.consumed = consumed.load(std::memory_order_relaxed);
			status.paused = paused.load(std::memory_order_relaxed);
		}
	};
}
