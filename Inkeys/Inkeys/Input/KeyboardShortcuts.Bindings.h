#pragma once

#include "KeyboardShortcuts.h"

namespace Inkeys::Input::KeyboardShortcuts::Transport
{
	using Bindings::Action;
	using Bindings::Source;
	using Bindings::Trigger;

	struct Entry
	{
		Trigger trigger;
		std::uint64_t id = 0;
		Action action = Action::Pen;
		bool global = false;
		std::uint8_t devices = 0;
		Bindings::PenKind pen = Bindings::PenKind::Recent;

		[[nodiscard]] Command GetCommand() const noexcept
		{
			switch (action)
			{
			case Action::ToggleAnnotation: return Command::ToggleAnnotation;
			case Action::Undo: return Command::Undo;
			case Action::Redo: return trigger == Trigger{ Source::Keyboard, 'Z', 6 } ? Command::RedoShiftZ : Command::RedoY;
			case Action::ClearOrSelect: return Command::Clear;
			case Action::Clear: return Command::ClearOnly;
			case Action::Freeze: return Command::Freeze;
			default: return Command::Custom;
			}
		}
		[[nodiscard]] bool Repeatable() const noexcept { return action == Action::Undo || action == Action::Redo; }
		[[nodiscard]] bool RegisteredKey() const noexcept { return global && trigger.source == Source::Keyboard; }
		bool operator==(const Entry&) const = default;
	};

	// 配置线程完成目录检查和冲突裁决。回调只读连续表，不复制字符串或查询组件目录。
	struct Table
	{
		std::vector<Entry> entries;
		std::vector<std::uint64_t> conflicts, unavailable;
		bool navigation = true;
		static constexpr std::uint64_t Code(Trigger t) noexcept
		{
			return (static_cast<std::uint64_t>(t.source) << 40) | (static_cast<std::uint64_t>(t.key) << 8) | t.modifiers;
		}
		explicit Table(const Bindings::Config& config) : navigation(config.navigation)
		{
			for (const auto& b : config.bindings)
			{
				if (!b.enabled) continue;
				if (Bindings::Unavailable(b)) { unavailable.push_back(b.id); continue; }
				if (!Bindings::Valid(b, navigation)) { conflicts.push_back(b.id); continue; }
				// 右键始终交给画布创建真实接触，录入时才由输入服务观察。
				if (b.trigger.source == Source::Mouse && b.trigger.key == 2) continue;
				entries.push_back({ b.trigger, b.id, b.action, b.global, b.devices, b.pen });
			}
			// 同一键位按配置内的归属顺序选取，已改绑的旧记录也优先于后来恢复的组件。
			std::reverse(entries.begin(), entries.end());
			std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b)
			{ return Code(a.trigger) < Code(b.trigger); });
			Trigger last{};
			unsigned occupied = 0;
			std::erase_if(entries, [&](const Entry& e)
			{
				if (last != e.trigger) { last = e.trigger; occupied = 0; }
				const unsigned mask = e.devices ? e.devices : 7;
				if (occupied & mask) { conflicts.push_back(e.id); return true; }
				occupied |= mask;
				return false;
			});
		}
		[[nodiscard]] const Entry* Find(Trigger t) const noexcept
		{
			std::size_t left = 0, right = entries.size();
			while (left < right)
			{
				const auto mid = left + (right - left) / 2;
				if (Code(entries.data()[mid].trigger) < Code(t)) left = mid + 1;
				else right = mid;
			}
			return left < entries.size() && entries.data()[left].trigger == t ? entries.data() + left : nullptr;
		}
		bool operator==(const Table&) const = default;
	};

	// 高位是录入会话，低位是一次完整的触发键。迟到的回调不能写入下一次录入。
	class Capture
	{
		static constexpr std::uint64_t Session = 1ULL << 40;
		std::atomic_uint64_t state = 0;
	public:
		void Begin() noexcept { state.store((state.load() & ~(2 * Session - 1)) + 3 * Session); }
		void End() noexcept { state.store(state.load() & ~(Session - 1) & ~Session); }
		[[nodiscard]] bool Active() const noexcept { return (state.load() & Session) != 0; }
		bool Record(Trigger t) noexcept
		{
			auto value = state.load();
			if (!(value & Session)) return false;
			const auto encoded = (static_cast<std::uint64_t>(t.source) << 36)
				| (static_cast<std::uint64_t>(t.modifiers) << 32) | t.key;
			(void)state.compare_exchange_strong(value, (value & ~(Session - 1)) | encoded);
			return true;
		}
		bool Take(Trigger& t) noexcept
		{
			auto value = state.load();
			if (!(value & Session) || !static_cast<std::uint32_t>(value)
				|| !state.compare_exchange_strong(value, value & ~(Session - 1))) return false;
			t = { static_cast<Source>((value >> 36) & 3), static_cast<std::uint32_t>(value),
				static_cast<std::uint32_t>((value >> 32) & 15) };
			return true;
		}
	};

	// 一个终键对应一个物理按压，三个设备可对应不同临时工具。按压顺序跨键盘、鼠标和 RTS 共享。
	class Holds
	{
		struct Slot
		{
			std::atomic_uint64_t stamp = 0;
			std::atomic_uint32_t tools = 0;
			std::atomic_uint64_t configuration = 0;
		};
		std::array<Slot, 272> slots{};
		std::atomic_uint32_t epoch = 1, order = 0;
	public:
		void Cancel() noexcept { ++epoch; }
		[[nodiscard]] std::uint32_t Epoch() const noexcept { return epoch.load(); }
		void Release(unsigned slot) noexcept { slots[slot].stamp.store(0); }
		void ReleaseModifiers(unsigned released) noexcept
		{
			if (!released) return;
			for (auto& slot : slots)
			{
				auto stamp = slot.stamp.load();
				if (stamp && ((slot.tools.load() >> 24) & released))
					(void)slot.stamp.compare_exchange_strong(stamp, 0);
			}
		}
		void Press(unsigned slot, const Table& table, const Entry* match, std::uint32_t generation,
			std::uint64_t config) noexcept
		{
			unsigned tools = match->trigger.modifiers << 24;
			for (auto e = match; e != table.entries.data() + table.entries.size() && e->trigger == match->trigger; ++e)
			{
				const unsigned tool = static_cast<unsigned>(e->action) | (static_cast<unsigned>(e->pen) << 5);
				for (unsigned i = 0; i < 3; ++i)
					if (e->devices & (1u << i)) tools |= tool << (8 * i);
			}
			slots[slot].configuration.store(config);
			slots[slot].tools.store(tools);
			slots[slot].stamp.store((static_cast<std::uint64_t>(generation) << 32) | ++order);
		}
		[[nodiscard]] Bindings::Held Current(std::uint8_t device, std::uint64_t config) const noexcept
		{
			unsigned shift = 0;
			if (device == Bindings::Touch) shift = 8;
			else if (device == Bindings::Pen) shift = 16;
			else if (device != Bindings::Mouse) return {};
			const auto generation = Epoch();
			unsigned latest = 0, selected = 0;
			for (const auto& slot : slots)
			{
				const auto stamp = slot.stamp.load();
				if (stamp >> 32 != generation || slot.configuration.load() != config) continue;
				const auto sequence = static_cast<unsigned>(stamp);
				const auto tool = (slot.tools.load() >> shift) & 255;
				if (tool && (!selected || static_cast<std::int32_t>(sequence - latest) > 0)
					&& stamp == slot.stamp.load()) { selected = tool; latest = sequence; }
			}
			if (!selected || generation != Epoch()) return {};
			return { static_cast<Action>(selected & 31), static_cast<Bindings::PenKind>(selected >> 5), true };
		}
	};
}
