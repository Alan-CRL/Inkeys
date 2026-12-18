#include "../Inkeys/Inkeys/Input/ShortcutBindings.h"
#include "../Inkeys/Inkeys/Input/KeyboardShortcuts.Bindings.h"
#include <iostream>

int RunShortcutBindingTests()
{
	using namespace Inkeys::Input::Bindings;
	int failures = 0;
	const auto check = [&](bool pass, const char* name)
	{
		if (!pass) { ++failures; std::cerr << "[ShortcutBindings] FAIL " << name << '\n'; }
	};
	auto config = Defaults(0x3b);
	check(config.bindings.size() == 9 && !config.bindings[2].enabled && config.bindings[3].enabled &&
		config.bindings[4].action == Action::ClearOrSelect, "independent-legacy-redo-and-clear");
	for (const auto& entry : config.bindings)
		check(Valid(entry, true) && Conflicts(config, entry).empty(), "default-binding");
	Binding key{ 0, Action::Eraser, {}, { Source::Keyboard, 'E', 0 } };
	check(Valid(key, false), "local-single-letter");
	key.global = true;
	for (const auto mod : { 0u, 4u, 1u, 2u, 8u, 6u })
	{
		key.trigger.modifiers = mod;
		check(Valid(key, false) == (mod != 0 && mod != 4), "global-modifier");
	}
	key.trigger = { Source::Keyboard, '4', 1 };
	check(!Valid(key, true) && Valid(key, false), "alt-navigation-reservation");
	key.trigger = { Source::Keyboard, 'E', 2 };
	check(Conflicts(config, key) == std::vector<std::uint64_t>{8}, "global-intersects-local");
	key.action = Action::Pen;
	Replace(config, key);
	check(config.bindings.size() == 9 && config.bindings.back().global &&
		config.bindings.back().action == Action::Pen, "replace-one-of-many");
	auto right = Defaults().bindings.back();
	right.action = Action::ToggleEraser;
	right.devices = 0;
	check(!Valid(right, false), "right-click-never-toggles");
	Binding hold{ 0, Action::HoldEraser, {}, { Source::Keyboard, 'B' }, true, false, Touch | Pen };
	Config devices;
	Replace(devices, hold);
	hold.devices = Mouse;
	check(Conflicts(devices, hold).empty(), "separate-devices");
	Replace(devices, hold);
	hold.devices = Pen;
	hold.action = Action::HoldPen;
	hold.pen = PenKind::Hard;
	check(Conflicts(devices, hold).size() == 1, "partial-device-conflict");
	Replace(devices, hold);
	check(devices.bindings.size() == 3 && devices.bindings.front().devices == Touch &&
		devices.bindings.back().pen == PenKind::Hard, "keep-touch-on-replace");
	auto edit = devices.bindings.back();
	edit.devices = Pen | Mouse;
	check(Conflicts(devices, edit).size() == 1, "exclude-edited-id");
	Replace(devices, edit);
	check(devices.bindings.size() == 2 && devices.bindings.back().id == edit.id, "remove-empty-mask-only");
	Binding single{ 0, Action::Undo, {}, hold.trigger };
	check(Conflicts(devices, single).size() == 2, "cross-tab-conflicts");
	Replace(devices, single);
	check(devices.bindings.size() == 1 && devices.bindings.front().action == Action::Undo, "one-press-one-action");
	Binding plugin{ 0, Action::Component, "absent.plugin/action", single.trigger };
	check(Unavailable(plugin) && Conflicts(devices, plugin).empty(), "missing-component-releases-key");
	// 先存在的普通记录改用了插件释放的键，恢复后其旧 id 仍须胜出。
	Config restored;
	single.id = 1;
	single.trigger.key = 'A';
	plugin.id = 9;
	restored.bindings = { single, plugin };
	single.trigger = plugin.trigger;
	Replace(restored, single);
	{
		std::scoped_lock lock(Detail::catalogMutex);
		Detail::catalog.push_back({ plugin.target, "Plugin", "Test", false });
	}
	check(Unavailable(plugin) && Conflicts(devices, plugin).empty(), "disabled-component-releases-key");
	{
		std::scoped_lock lock(Detail::catalogMutex);
		Detail::catalog.back().enabled = true;
	}
	const Inkeys::Input::KeyboardShortcuts::Transport::Table table(restored);
	const auto* chosen = table.Find(single.trigger);
	check(chosen && chosen->id == single.id && table.conflicts == std::vector<std::uint64_t>{plugin.id},
		"restored-component-does-not-steal-edited-binding");
	{
		std::scoped_lock lock(Detail::catalogMutex);
		Detail::catalog.pop_back();
	}
	Binding shape{ 0, Action::ShapePreset, "invalid", single.trigger };
	check(!Valid(shape, false), "reject-unknown-preset");
	for (std::size_t i = 0; i < 20; ++i)
	{
		shape.target = ShapeId(i);
		check(Valid(shape, true) && std::count(ShapeIds.begin(), ShapeIds.end(), shape.target) == 1,
			"stable-unique-shape");
	}
	return failures;
}
