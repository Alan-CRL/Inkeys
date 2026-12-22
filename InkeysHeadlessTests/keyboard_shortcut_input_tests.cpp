#include "../Inkeys/Inkeys/Input/KeyboardShortcuts.Transport.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

namespace
{
	namespace K = Inkeys::Input::KeyboardShortcuts;
	namespace T = K::Transport;
	namespace B = Inkeys::Input::Bindings;
	T::KeyEvent Key(unsigned key, bool down, bool injected = false)
	{
		T::KeyEvent event;
		event.virtualKey = key;
		event.down = down;
		event.injected = injected;
		return event;
	}
	K::RouteSnapshot Route()
	{
		K::RouteSnapshot route;
		route.lifecycle = 3;
		route.modeRevision = 7;
		route.sceneScope = 11;
		route.contextGeneration = 13;
		route.foreground = 17;
		route.heartbeatTick = 100;
		route.annotation = true;
		route.businessReady = true;
		return route;
	}
	struct Fixture
	{
		std::unique_ptr<T::Bridge> storage = std::make_unique<T::Bridge>();
		T::Bridge& bridge = *storage;
		T::Table table{ B::Defaults() };
		K::RouteSnapshot route = Route();
		std::uint32_t enabled = K::AllEnabled;
		std::uint64_t config = 5, service = 9;
		Fixture()
		{
			bridge.PublishRoute(route);
			bridge.Changed(table.navigation, config);
			// 直接调用生产启动校准入口；无窗口测试用已验证的全 Up 值模拟权限保护后的快照。
			bridge.SeedInitialState({});
		}
		bool Send(unsigned key, bool down, bool injected = false)
		{
			return bridge.HandleKey(Key(key, down, injected), route.foreground, route.heartbeatTick,
				enabled, config, service, &table);
		}
		void Configure(const B::Config& next)
		{
			table = T::Table(next);
			++config;
			bridge.Changed(next.navigation, config);
		}
		void Pen(unsigned key, bool down)
		{
			bridge.HandlePen(key, down, route.foreground, route.heartbeatTick, config, service, table);
		}
		bool Mouse(unsigned key, bool down)
		{
			auto event = Key(key, down);
			event.source = B::Source::Mouse;
			return bridge.HandleKey(event, route.foreground, route.heartbeatTick, enabled, config, service, &table);
		}
		B::Held Held(std::uint8_t device)
		{
			return bridge.CurrentHold(device, route.heartbeatTick + 150); // 越过笔的抬键宽限，路由仍有效。
		}
		void Publish() { bridge.PublishRoute(route); }
	};
}

int RunKeyboardShortcutInputTests()
{
	int failures = 0;
	auto check = [&](bool condition, const char* description)
	{
		if (!condition) { ++failures; std::cerr << "[KeyboardShortcutInput] FAIL " << description << '\n'; }
	};
	{
		Fixture f;
		K::Intent intent;
		(void)f.Send(0xa2, true);
		for (const unsigned key : { 'P', 'E' })
		{
			check(f.Send(key, true) && f.bridge.TryPop(intent) && intent.command == K::Command::Custom &&
				intent.action == (key == 'P' ? B::Action::Pen : B::Action::Eraser) && intent.bindingId && !intent.global,
				"default Ctrl P/E selects a specific tool");
			check(f.Send(key, true) && !f.bridge.TryPop(intent) && f.Send(key, false), "tool repeat is consumed only");
		}
	}
	{
		Fixture f;
		K::Intent intent;
		(void)f.Send(0xa4, true);
		check(f.bridge.AltVisible(100), "annotation Alt exposes navigation");
		for (const unsigned key : { '4', '4', '0' })
		{
			check(f.Send(key, true) && f.bridge.TryPop(intent) && intent.action == B::Action::Navigate &&
				intent.digit == key - '0' && !intent.global && !intent.bindingId, "Alt navigation preserves each independent digit");
			check(f.Send(key, true) && !f.bridge.TryPop(intent) && f.Send(key, false), "Alt repeat cannot activate a button");
		}
		f.route.annotation = false;
		f.Publish();
		check(!f.bridge.AltVisible(100) && !f.Send('4', true) && !f.Send('4', false), "selection releases Alt navigation");
		f.route.annotation = true;
		f.Publish();
		f.Configure({ false, { { 20, B::Action::Clear, {}, { B::Source::Keyboard, '4', 1 } } } });
		check(!f.bridge.AltVisible(100) && f.Send('4', true) && f.bridge.TryPop(intent) &&
			intent.command == K::Command::ClearOnly && intent.bindingId == 20, "custom Alt digit replaces disabled navigation");
		check(f.Send('4', true) && !f.bridge.TryPop(intent), "clear only never repeats");
	}
	{
		Fixture f;
		K::Intent intent;
		f.Configure({ true, {
			{ 31, B::Action::ToggleEraser, {}, { B::Source::Pen, 0x12345678 } },
			{ 32, B::Action::ClearOrSelect, {}, { B::Source::Mouse, 5 }, true, true },
			{ 33, B::Action::ShapePreset, "cone", { B::Source::Keyboard, 'G', 2 }, true, true }
		} });
		f.Pen(0x12345678, true);
		f.Pen(0x12345678, true);
		check(f.bridge.TryPop(intent) && intent.bindingId == 31 && !f.bridge.TryPop(intent), "pen button toggles once");
		f.Pen(0x12345678, false);
		f.route.annotation = false;
		f.Publish();
		f.Pen(0x12345678, true);
		check(!f.bridge.TryPop(intent), "annotation pen binding pauses outside annotation");
		check(f.Mouse(5, true) && f.bridge.TryPop(intent) && intent.command == K::Command::Clear &&
			intent.global && intent.bindingId == 32 && f.Mouse(5, false), "global mouse button supports selection");
		check(!f.Mouse(2, true) && !f.Mouse(2, false), "right click reaches the canvas");
		(void)f.Send(0xa2, true);
		check(!f.Send('G', true) && !f.bridge.TryPop(intent), "registered keyboard shortcut has no hook fallback");
		f.bridge.HandleHotkey(17, 100, f.enabled, f.config, f.service, f.table.Find({ B::Source::Keyboard, 'G', 2 }));
		check(f.bridge.TryPop(intent) && intent.global && intent.action == B::Action::ShapePreset &&
			intent.bindingId == 33, "registered action preserves stable binding ID");
	}
	{
		Fixture f;
		K::Intent intent;
		B::Trigger trigger;
		f.bridge.BeginCapture();
		check(f.Send(0xa2, true) && f.Send('Z', true) && f.bridge.TakeCapture(trigger) &&
			trigger == B::Trigger{ B::Source::Keyboard, 'Z', 2 }, "capture owns exact keyboard chord");
		f.bridge.HandleHotkey(17, 100, f.enabled, 5, 9);
		check(!f.bridge.TryPop(intent) && !f.bridge.TakeCapture(trigger), "capture suppresses local and registered actions");
		f.bridge.EndCapture();
		check(f.Send('Z', true) && f.Send('Z', false) && f.Send(0xa2, false) && !f.bridge.TryPop(intent),
			"closing capture cannot leak a held key");
		f.bridge.BeginCapture();
		check(f.Mouse(6, true) && f.bridge.TakeCapture(trigger) && trigger == B::Trigger{ B::Source::Mouse, 6 },
			"capture distinguishes mouse buttons");
		f.Pen(2, true);
		check(f.bridge.TakeCapture(trigger) && trigger == B::Trigger{ B::Source::Pen, 2 }, "native pen capture");
		(void)f.Send(0x1b, true);
		f.bridge.EndCapture();
		f.bridge.BeginCapture();
		check(!f.bridge.TakeCapture(trigger), "stale capture discarded");
	}
	{
		Fixture f;
		f.Configure({ true, {
			{ 41, B::Action::HoldEraser, {}, { B::Source::Keyboard, 'B' }, true, false, B::Pen },
			{ 42, B::Action::HoldPen, {}, { B::Source::Keyboard, 'B' }, true, false, B::Touch, B::PenKind::Hard },
			{ 43, B::Action::HoldLaser, {}, { B::Source::Mouse, 6 }, true, false, B::Pen },
			{ 44, B::Action::HoldPen, {}, { B::Source::Pen, 15 }, true, false, B::Pen }
		} });
		check(!f.Send('B', true, true) && !f.Held(B::Pen).active, "simulated key cannot start hold");
		check(f.Send('B', true) && f.Held(B::Pen).active && f.Held(B::Pen).action == B::Action::HoldEraser &&
			f.Held(B::Touch).pen == B::PenKind::Hard && !f.Held(B::Mouse).active, "same key routes by drawing device");
		check(f.Mouse(6, true) && f.Send('B', true) && f.Held(B::Pen).action == B::Action::HoldLaser,
			"repeat cannot overtake the newer mouse button");
		f.Pen(15, true);
		check(f.Held(B::Pen).action == B::Action::HoldPen && f.Held(B::Pen).pen == B::PenKind::Recent,
			"native pen participates in shared press order");
		f.bridge.DisconnectPen();
		check(f.Held(B::Pen).action == B::Action::HoldLaser && f.Mouse(6, false) &&
			f.Held(B::Pen).action == B::Action::HoldEraser, "disconnect and release restore previous eligible holds");
		f.Configure({});
		check(!f.Held(B::Pen).active && f.Send('B', false), "configuration cancels holds but owns the release");
	}
	{
		Fixture f;
		f.Configure({ true, { { 45, B::Action::HoldPen, {}, { B::Source::Keyboard, 'H', 2 },
			true, false, B::Mouse, B::PenKind::Soft } } });
		(void)f.Send(0xa2, true);
		check(f.Send('H', true) && f.Held(B::Mouse).active, "modified hold activates on exact chord");
		(void)f.Send(0xa2, false);
		(void)f.Send(0xa2, true);
		check(!f.Held(B::Mouse).active && f.Send('H', false), "modifier release ends hold until fresh key down");
		(void)f.Send('H', true);
		(void)f.Send(0xa2, false);
		(void)f.Send(0xa2, true);
		check(f.Send('H', true) && !f.Held(B::Mouse).active && f.Send('H', false), "repeat cannot revive a hold after its modifier was released");
		(void)f.Send('H', true);
		f.route.annotation = false;
		f.Publish();
		f.route.annotation = true;
		f.Publish();
		check(!f.Held(B::Mouse).active, "return to annotation never revives an earlier hold");
		check(f.Send('H', true) && !f.Held(B::Mouse).active && f.Send('H', false),
			"repeat after leaving annotation still needs a fresh press");
	}
	{
		// 前台短暂变化不等于松键。真实重复按下可以恢复，注入和未重复的状态不可以。
		Fixture f;
		f.Configure({ true, {
			{ 46, B::Action::HoldEraser, {}, { B::Source::Keyboard, 'B' }, true, false, B::Pen },
			{ 47, B::Action::HoldLaser, {}, { B::Source::Keyboard, 'L' }, true, false, B::Pen }
		} });
		check(f.Send('B', true) && f.Held(B::Pen).active, "hold starts before foreground change");
		f.route.foreground = 18;
		f.Publish();
		check(!f.Held(B::Pen).active, "foreground change suspends hold");
		check(!f.Send('B', true, true) && !f.Held(B::Pen).active, "injected repeat cannot resume hold");
		check(f.Send('B', true) && f.Held(B::Pen).active, "physical repeat resumes hold");
		check(f.Send('L', true) && f.Held(B::Pen).action == B::Action::HoldLaser && f.Send('B', true) &&
			f.Held(B::Pen).action == B::Action::HoldLaser, "active repeat never reorders holds");
		f.route.foreground = 17;
		f.Publish();
		check(f.Send('L', true) && f.Send('B', true) && f.Held(B::Pen).action == B::Action::HoldLaser,
			"resumed hold keeps its original press order");
		check(f.Send('L', false) && f.Held(B::Pen).action == B::Action::HoldEraser && f.Send('B', false) &&
			!f.Held(B::Pen).active, "resumed holds end on release");
	}
	{
		Fixture f;
		f.Configure({ true, { { 48, B::Action::HoldEraser, {}, { B::Source::Keyboard, 'B' }, true, false, B::Mouse } } });
		const auto at = [&](std::uint32_t now) { return f.bridge.HandleKey(Key('B', true), f.route.foreground, now,
			f.enabled, f.config, f.service, &f.table); };
		check(at(400) && !f.Held(B::Mouse).active, "stale route owns the key without starting a hold");
		f.route.heartbeatTick = 410;
		f.Publish();
		check(at(420) && f.Held(B::Mouse).active, "repeat after a fresh route starts the hold");
		f.bridge.BeginCapture();
		f.bridge.EndCapture();
		check(at(430) && !f.Held(B::Mouse).active, "capture ends the hold for this press");
	}
	{
		// 数位板驱动在笔尖落下时抬起映射键，只对笔保留短暂宽限。
		Fixture f;
		f.Configure({ true, { { 51, B::Action::HoldEraser, {}, { B::Source::Keyboard, 'B' }, true, false, 7 } } });
		const auto held = [&](std::uint8_t device, std::uint32_t after) { return f.bridge.CurrentHold(device, f.route.heartbeatTick + after); };
		(void)f.Send('B', true);
		(void)f.Send('B', false);
		check(held(B::Pen, 100).active && held(B::Pen, 20).releasedFor == 20, "pen contact accepts a key released on landing");
		check(!held(B::Pen, 101).active && !held(B::Mouse, 0).active && !held(B::Touch, 0).active,
			"grace expires and never applies to mouse or touch");
		f.route.annotation = false;
		f.Publish();
		f.route.annotation = true;
		f.Publish();
		check(!held(B::Pen, 0).active, "leaving annotation also clears the grace");
		(void)f.Send('B', true);
		f.Configure({ true, {} });
		(void)f.Send('B', false);
		check(!held(B::Pen, 0).active, "a rebound key leaves no grace");
	}
	{
		// 系统切到更高权限窗口或锁屏时可能收不到修饰键抬起。
		Fixture f;
		std::array<bool, 256> sampled{};
		(void)f.Send(0xa4, true);
		check(!f.Send('Z', true) && !f.Send('Z', false), "stuck modifier changes the chord");
		sampled[0xa4] = true;
		f.bridge.ReconcileModifiers(sampled);
		check(f.bridge.AltVisible(100), "confirmed modifier stays down");
		sampled[0xa4] = false;
		f.bridge.ReconcileModifiers(sampled);
		check(f.bridge.AltVisible(100), "one missing sample may race with a new press");
		(void)f.Send(0xa4, true);
		f.bridge.ReconcileModifiers(sampled);
		check(f.bridge.AltVisible(100), "a real edge restarts confirmation");
		f.bridge.ReconcileModifiers(sampled);
		check(!f.bridge.AltVisible(100), "missed modifier release is cleared");
		(void)f.Send(0xa2, true);
		check(f.Send('Z', true) && f.Send('Z', false), "shortcuts match after the missed release");
	}
	{
		T::Bridge bridge;
		bridge.PublishRoute(Route());
		std::array<bool, 256> held{};
		held[0xa0] = true;
		bridge.SeedInitialState(held);
		held[0xa0] = false;
		bridge.ReconcileModifiers(held);
		bridge.ReconcileModifiers(held);
		(void)bridge.HandleKey(Key(0xa2, true), 17, 100, K::AllEnabled, 5, 9);
		check(bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9), "startup modifier can also miss its release");
	}
	{
		// 主栏尚未发布新路由，设置已开始接收文字。
		Fixture f;
		(void)f.Send(0xa2, true);
		B::SetSettingsKeyInput(f.route.foreground);
		check(!f.Send('Z', true) && !f.Send('Z', false), "settings text input wins before the next route");
		B::SetSettingsKeyInput(f.route.foreground + 1);
		check(f.Send('Z', true) && f.Send('Z', false), "input in another window does not block shortcuts");
		B::SetSettingsKeyInput(0);
		(void)f.Send(0xa2, false);
		f.Configure({ true, { { 50, B::Action::HoldEraser, {}, { B::Source::Keyboard, 'B' }, true, false, B::Mouse } } });
		check(f.Send('B', true) && f.Held(B::Mouse).active, "hold active before settings input");
		B::SetSettingsKeyInput(f.route.foreground);
		check(!f.Held(B::Mouse).active && f.Send('B', false), "settings input disables an existing hold at once");
		B::SetSettingsKeyInput(0);
	}
	{
		// 模拟按键线程读完旧代次后，主栏才换路由。
		auto holds = std::make_unique<T::Holds>();
		const T::Table table({ true, { { 49, B::Action::HoldEraser, {}, { B::Source::Keyboard, 'B' }, true, false, B::Mouse } } });
		const auto* entry = table.Find({ B::Source::Keyboard, 'B' });
		const auto before = holds->Now();
		holds->Pause();
		holds->Press('B', table, entry, before, 5, holds->NextOrder());
		check(!holds->Current(B::Mouse, 5, 0).active, "press from the old foreground stays paused");
		holds->Press('B', table, entry, holds->Now(), 5, holds->NextOrder());
		check(holds->Current(B::Mouse, 5, 0).active, "current era activates the hold");
		const auto stale = holds->Now();
		holds->Cancel();
		holds->Press('B', table, entry, stale, 5, holds->NextOrder());
		check(!holds->Current(B::Mouse, 5, 0).active, "press from an ended route cannot enter the new era");
	}
	check(T::HotkeyAfterConfiguration(101, 100) && !T::HotkeyAfterConfiguration(100, 100)
		&& !T::HotkeyAfterConfiguration(99, 100) && T::HotkeyAfterConfiguration(20, 0xfffffff0U),
		"global hotkey gate rejects old and same-tick messages across configuration and tick wrap");
	{
		Fixture f;
		check(f.bridge.Synchronized(), "guarded all-Up bootstrap makes first-use functional keys ready");
		(void)f.Send(0xa2, true);
		check(f.Send('Z', true), "first CtrlZ after trusted bootstrap is owned without sacrificial keypress");
		K::Intent intent;
		check(f.bridge.TryPop(intent) && intent.command == K::Command::Undo, "first CtrlZ executes Inkeys Undo");
	}
	{
		T::Bridge bridge;
		bridge.PublishRoute(Route());
		std::array<bool, 256> held{};
		held[0xa2] = held['Z'] = true;
		bridge.SeedInitialState(held);
		check(!bridge.Synchronized(), "startup held keys remain pending until actual Up");
		check(!bridge.HandleKey(Key(0xa2, true), 17, 100, K::AllEnabled, 5, 9)
			&& !bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9),
			"guarded positive startup held keys stay Forward through repeat");
		(void)bridge.HandleKey(Key('Z', false), 17, 100, K::AllEnabled, 5, 9);
		(void)bridge.HandleKey(Key(0xa2, false), 17, 100, K::AllEnabled, 5, 9);
		check(bridge.Synchronized(), "physical Up completes held startup synchronization");
		(void)bridge.HandleKey(Key(0xa2, true), 17, 100, K::AllEnabled, 5, 9);
		check(bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9), "fresh press after held bootstrap works");
	}
	{
		T::Bridge bridge;
		bridge.PublishRoute(Route());
		(void)bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9);
		(void)bridge.HandleKey(Key(0xa2, false), 17, 100, K::AllEnabled, 5, 9);
		std::array<bool, 256> held{};
		held[0xa2] = true;
		bridge.SeedInitialState(held);
		(void)bridge.HandleKey(Key(0xa2, true), 17, 100, K::AllEnabled, 5, 9);
		check(!bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9),
			"bootstrap cannot seize Forward key already observed during sampling");
		(void)bridge.HandleKey(Key('Z', false), 17, 100, K::AllEnabled, 5, 9);
		check(bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9),
			"bootstrap cannot overwrite actual Ctrl Up observed during sampling");
	}
	{
		Fixture f;
		K::Intent intent;
		(void)f.Send(0xa2, true, true);
		(void)f.Send(0xa2, false);
		(void)f.Send(0xa2, true);
		check(f.Send('Z', true) && f.bridge.TryPop(intent) && intent.command == K::Command::Undo,
			"same-side physical release recovers an unmatched injected modifier");
	}
	{
		Fixture f;
		K::Intent intent;
		f.route.businessReady = false;
		f.Publish();
		(void)f.Send(0xa2, true);
		check(f.Send('Z', true) && !f.bridge.TryPop(intent), "blocked canvas owns undo");
		f.route.businessReady = true;
		f.Publish();
		check(f.Send('Z', true) && !f.bridge.TryPop(intent) && f.Send('Z', false),
			"recovery never replays a blocked undo through autorepeat");
		f.route.businessReady = false;
		f.Publish();
		check(f.Send('Q', true) && f.bridge.TryPop(intent) && intent.command == K::Command::Freeze &&
			f.Send('Q', true) && !f.bridge.TryPop(intent) && f.Send('Q', false),
			"freeze availability is checked outside the hook and the whole press stays owned");
		check(f.Send('E', true) && f.bridge.TryPop(intent) && intent.action == B::Action::Eraser,
			"unavailable history does not suppress a tool selection");
		(void)f.Send('E', false);
		(void)f.Send(0xa2, false);
		(void)f.Send(0xa4, true);
		check(f.bridge.AltVisible(100) && f.Send('4', true) && f.bridge.TryPop(intent) &&
			intent.action == B::Action::Navigate, "Alt navigation is independent of canvas history");
	}
	for (unsigned age : { 249u, 250u, 251u })
	{
		Fixture f;
		K::Intent intent;
		K::Status status;
		(void)f.Send(0xa2, true);
		const bool owned = f.bridge.HandleKey(Key('Z', true), f.route.foreground,
			f.route.heartbeatTick + age, f.enabled, f.config, f.service, &f.table);
		f.bridge.ReadCounters(status);
		check(owned && f.bridge.TryPop(intent) == (age <= 250) && status.stale == (age > 250) &&
			f.Send('Z', false), "lease boundary protects ownership and counts only stale Down");
	}
	for (const bool ready : { false, true })
	{
		Fixture f;
		f.route.businessReady = ready;
		f.Publish();
		K::Intent intent;
		// 放映翻页笔通常发送 PageUp/PageDown。未绑定的按下、重复和抬起必须完整放行。
		for (unsigned key : { 0x21, 0x22, 0x25, 0x26, 0x27, 0x28, 0x08, 0x0d, 0x20, 0x1b, 0x23, 0x24,
			int('P'), int('N'), int('B'), int('W'), int('1'), int('0') })
			check(!f.Send(key, true) && !f.Send(key, true) && !f.Send(key, false) && !f.bridge.TryPop(intent),
				"unbound slideshow keys pass through even when history is unavailable");
	}
	for (const unsigned injectedModifier : { 0xa0U, 0xa2U, 0xa4U, 0x5bU })
	{
		Fixture f;
		(void)f.Send(0xa2, true);
		(void)f.Send(injectedModifier, true, true);
		check(!f.Send('Z', true), "injected modifier blocks new physical shortcut without synthesizing one");
		(void)f.Send(injectedModifier, false, true);
		check(!f.Send('Z', true), "injected modifier release cannot seize already Forward terminal");
		(void)f.Send('Z', false);
		check(f.Send('Z', true), "physical Ctrl state survives injected Ctrl Up and permits fresh terminal");
		K::Intent intent;
		check(f.bridge.TryPop(intent) && intent.command == K::Command::Undo, "fresh terminal after injected interleave emits physical Undo");
	}
	for (const auto command : { K::Command::Undo, K::Command::RedoY, K::Command::RedoShiftZ,
		K::Command::Clear, K::Command::Freeze })
	{
		Fixture f;
		const unsigned terminal = command == K::Command::RedoY ? 'Y' : command == K::Command::Clear ? 0x2e
			: command == K::Command::Freeze ? 'Q' : 'Z';
		check(!f.Send(0xa2, true), "control itself always forwards");
		if (command == K::Command::RedoShiftZ) check(!f.Send(0xa1, true), "right shift forwards");
		check(f.Send(terminal, true), "exact enabled combination owns terminal Down");
		K::Intent intent;
		check(f.bridge.TryPop(intent) && intent.command == command && !intent.repeat
			&& intent.sceneScope == 11 && intent.lifecycle == 3 && intent.configGeneration == 5
			&& intent.serviceGeneration == 9 && intent.pressId && intent.ctrlSessionId,
			"intent captures exact identity and selected command");
		check(f.Send(terminal, true), "owned repeat stays consumed");
		const bool repeats = command == K::Command::Undo || command == K::Command::RedoY || command == K::Command::RedoShiftZ;
		const bool hasRepeat = f.bridge.TryPop(intent);
		check(hasRepeat == repeats && (!hasRepeat || intent.repeat), "only Undo/Redo follow system repeat");
		check(f.Send(terminal, false), "owned Up stays consumed");
		check(!f.Send(terminal, false), "duplicate Up is never owned");
	}
	{
		Fixture f;
		(void)f.Send(0xa3, true);
		(void)f.Send('Z', true);
		K::Intent intent;
		check(f.bridge.TryPop(intent) && intent.command == K::Command::Undo, "right Ctrl supports Undo");
		f.route.annotation = false;
		++f.route.modeRevision;
		f.enabled = 0;
		++f.config;
		f.Publish();
		(void)f.Send(0xa3, false);
		check(f.Send('Z', true) && !f.bridge.TryPop(intent), "config/mode/Ctrl change pauses business but preserves repeat ownership");
		check(f.Send('Z', false), "owned Up remains consumed after all route changes");
	}
	{
		Fixture f;
		check(!f.Send('Z', true), "terminal before Ctrl forwards");
		(void)f.Send(0xa2, true);
		check(!f.Send('Z', true), "Forward press cannot be seized halfway through repeat");
		check(!f.Send('Z', false), "Forward Up remains forwarded");
		check(f.Send('Z', true), "new physical press can then acquire ownership");
		K::Intent intent;
		check(f.bridge.TryPop(intent), "new ownership creates exactly one intent");
		check(!f.Send('Z', false, true), "injected Up forwards");
		check(f.Send('Z', true) && f.bridge.TryPop(intent) && intent.repeat,
			"injected Up cannot clear physical ownership");
		check(f.Send('Z', false), "physical Up after injected interleave remains consumed");
		check(!f.Send('Q', true, true) && !f.bridge.TryPop(intent), "injected Down never creates a shortcut");
	}
	for (const unsigned extra : { 0xa0U, 0xa4U, 0xa5U, 0x5bU, 0x5cU })
	{
		Fixture f;
		(void)f.Send(0xa2, true);
		(void)f.Send(extra, true);
		check(!f.Send('Y', true), "additional Shift/Alt/Win prevents CtrlY matching");
		K::Intent intent;
		check(!f.bridge.TryPop(intent), "extra modifiers produce no intent");
	}
	for (const unsigned gate : { 0U, 1U, 2U, 3U })
	{
		Fixture f;
		if (gate == 0) f.route.annotation = false;
		if (gate == 1) f.route.textInput = true;
		if (gate == 2) f.route.modal = true;
		if (gate == 3) f.enabled &= ~K::Flag(K::Command::Undo);
		f.Publish();
		(void)f.Send(0xa2, true);
		check(!f.Send('Z', true) && !f.Send('Z', false), "normal input, modal, Selection or disabled combination forwards whole press");
		K::Intent intent;
		check(!f.bridge.TryPop(intent), "priority gates cannot leave a business copy");
	}
	{
		Fixture f;
		(void)f.Send(0xa2, true);
		(void)f.Send(0x2e, true);
		K::Intent first, second;
		check(f.bridge.TryPop(first), "first Delete intent committed");
		for (unsigned repeat = 0; repeat < 4; ++repeat) check(f.Send(0x2e, true), "Delete auto-repeat remains consumed");
		check(!f.bridge.TryPop(second), "Delete repeats never become second press");
		(void)f.Send(0x2e, false);
		(void)f.Send(0xa2, false);
		(void)f.Send(0xa3, true);
		(void)f.Send(0x2e, true);
		check(f.bridge.TryPop(second) && second.pressId != first.pressId &&
			first.action == B::Action::ClearOrSelect && second.action == first.action &&
			second.ctrlSessionId != first.ctrlSessionId, "clear or select is independent of the Ctrl session");
	}
	{
		Fixture f;
		(void)f.Send(0xa2, true);
		K::Intent intent;
		check(f.bridge.HandleKey(Key('Z', true), f.route.foreground, 351, f.enabled, 5, 9)
			&& !f.bridge.TryPop(intent), "stale known annotation keeps ownership but pauses new business");
		(void)f.Send('Z', false);
		check(!f.bridge.HandleKey(Key('Z', true), 99, 100, f.enabled, 5, 9),
			"different foreground without trusted route cannot acquire ownership");
		(void)f.Send('Z', false);
		f.route.heartbeatTick = 0xfffffff0U;
		f.Publish();
		check(f.bridge.HandleKey(Key('Z', true), f.route.foreground, 20, f.enabled, 5, 9)
			&& f.bridge.TryPop(intent), "DWORD heartbeat wrap preserves valid lease");
	}
	{
		T::Bridge bridge;
		auto route = Route();
		bridge.PublishRoute(route);
		check(!bridge.HandleKey(Key(0xa2, true), 17, 100, K::AllEnabled, 5, 9), "unknown startup Ctrl Down forwards");
		check(!bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9), "unknown startup terminal is never mistaken for fresh Down");
		check(!bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9), "held-before-start repeated Z remains forwarded");
		(void)bridge.HandleKey(Key('Z', false), 17, 100, K::AllEnabled, 5, 9);
		(void)bridge.HandleKey(Key(0xa2, false), 17, 100, K::AllEnabled, 5, 9);
		(void)bridge.HandleKey(Key(0xa2, true), 17, 100, K::AllEnabled, 5, 9);
		check(bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9), "observed Up/newDown enables startup key safely");
		K::Intent intent;
		check(bridge.TryPop(intent) && !bridge.TryPop(intent), "startup held keys leave no delayed shortcut");
	}
	{
		Fixture f;
		f.route.annotation = false;
		f.route.textInput = true;
		f.Publish();
		check(!f.Send('X', true), "LL never owns global X");
		K::Intent intent;
		check(!f.bridge.TryPop(intent), "LL X never duplicates registered hotkey");
		f.bridge.HandleHotkey(17, 100, f.enabled, 5, 9);
		check(f.bridge.TryPop(intent) && intent.command == K::Command::ToggleAnnotation,
			"global X works immediately and during ordinary setting input");
		f.route.modal = true;
		f.Publish();
		f.bridge.HandleHotkey(17, 100, f.enabled, 5, 9);
		check(!f.bridge.TryPop(intent), "modal blocks hotkey business without claiming system passthrough");
	}
	{
		Fixture f;
		(void)f.Send(0xa2, true);
		(void)f.Send('Z', true);
		K::Intent intent;
		check(f.bridge.TryPop(intent), "owned press starts before foreground change");
		check(f.bridge.HandleKey(Key('Z', true), 99, 100, f.enabled, 5, 9)
			&& !f.bridge.TryPop(intent), "owned repeat after foreground change is consumed without execution");
		check(f.bridge.HandleKey(Key('Z', false), 99, 100, f.enabled, 5, 9),
			"owned Up follows press identity across foreground changes");
	}
	{
		T::Bridge bridge;
		bridge.PublishRoute(Route());
		(void)bridge.HandleKey(Key(0xa0, true), 17, 100, K::AllEnabled, 5, 9);
		(void)bridge.HandleKey(Key(0xa2, false), 17, 100, K::AllEnabled, 5, 9);
		(void)bridge.HandleKey(Key(0xa2, true), 17, 100, K::AllEnabled, 5, 9);
		(void)bridge.HandleKey(Key('Z', false), 17, 100, K::AllEnabled, 5, 9);
		check(!bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9),
			"observed unknown startup Shift prevents pretending modifiers are exactly Ctrl");
		(void)bridge.HandleKey(Key(0xa0, false), 17, 100, K::AllEnabled, 5, 9);
		check(!bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9),
			"releasing unknown modifier cannot seize an already Forward terminal");
		(void)bridge.HandleKey(Key('Z', false), 17, 100, K::AllEnabled, 5, 9);
		check(bridge.HandleKey(Key('Z', true), 17, 100, K::AllEnabled, 5, 9),
			"fresh terminal works once unknown held modifier has released");
	}
	{
		Fixture f;
		(void)f.Send(0xa2, true);
		std::vector<long long> elapsed;
		elapsed.reserve(30000);
		for (unsigned index = 0; index < 30000; ++index)
		{
			const auto before = std::chrono::steady_clock::now();
			const bool consumed = f.Send('Z', true);
			elapsed.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(
				std::chrono::steady_clock::now() - before).count());
			check(consumed, "saturated owned Undo does not leak into foreground document");
		}
		K::Status status;
		f.bridge.ReadCounters(status);
		check(status.submitted == 255 && status.dropped == 30000 - 255 && status.consumed == 30000,
			"consumer pause uses exactly 255 fixed slots and accounts drops");
		K::Intent intent;
		unsigned count = 0;
		while (f.bridge.TryPop(intent)) ++count;
		check(count == 255, "failed enqueue never becomes a ghost command");
		std::sort(elapsed.begin(), elapsed.end());
		std::cout << "[KeyboardShortcutInput] paused consumer ns P50=" << elapsed[elapsed.size() / 2]
			<< " P95=" << elapsed[elapsed.size() * 95 / 100] << " P99=" << elapsed[elapsed.size() * 99 / 100]
			<< " max=" << elapsed.back() << " submitted=" << status.submitted << " dropped=" << status.dropped << '\n';
	}
	{
		T::RoutePublisher publisher;
		std::atomic_bool stop = false;
		std::thread writer([&]
		{
			for (std::uint64_t id = 1; id <= 30000; ++id)
			{
				auto route = Route();
				route.lifecycle = route.modeRevision = route.sceneScope = route.contextGeneration = route.foreground = id;
				publisher.Publish(route);
			}
			stop.store(true, std::memory_order_release);
		});
		bool coherent = true;
		do
		{
			K::RouteSnapshot route;
			if (publisher.TryRead(route)) coherent = coherent && route.lifecycle == route.modeRevision
				&& route.lifecycle == route.sceneScope && route.lifecycle == route.contextGeneration
				&& route.lifecycle == route.foreground;
		} while (!stop.load(std::memory_order_acquire));
		writer.join();
		check(coherent, "single-attempt atomic route cannot publish torn identities");
	}
	{
		T::SpscRing<unsigned, 8> ring;
		std::thread producer([&]
		{
			for (unsigned value = 0; value < 20000; ++value)
				while (!ring.TryPush(value)) std::this_thread::yield();
		});
		bool ordered = true;
		for (unsigned expected = 0; expected < 20000; ++expected)
		{
			unsigned value = 0;
			while (!ring.TryPop(value)) std::this_thread::yield();
			ordered = ordered && value == expected;
		}
		producer.join();
		check(ordered, "single producer/consumer wrap preserves FIFO under concurrent pressure");
	}
	return failures;
}
