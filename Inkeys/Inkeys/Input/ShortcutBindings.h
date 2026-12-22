#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Inkeys::Input::Bindings
{
	enum class Action : std::uint8_t
	{
		ToggleAnnotation, Select, PassThrough, Pen, Eraser, ToggleEraser, Shape, SoftPen, HardPen,
		Highlighter, Laser, Undo, Redo, ClearOrSelect, Clear, Freeze, ShapePreset, Component,
		HoldEraser, HoldPen, HoldLaser, Navigate
	};
	enum class Source : std::uint8_t { Keyboard, Mouse, Pen };
	enum class PenKind : std::uint8_t { Recent, Soft, Hard, Highlighter };
	inline constexpr std::uint8_t Mouse = 1, Touch = 2, Pen = 4;

	struct Trigger
	{
		Source source = Source::Keyboard;
		std::uint32_t key = 0, modifiers = 0;
		bool operator==(const Trigger&) const = default;
	};
	struct Binding
	{
		std::uint64_t id = 0;
		Action action = Action::Pen;
		std::string target;
		Trigger trigger;
		bool enabled = true, global = false;
		std::uint8_t devices = 0;
		PenKind pen = PenKind::Recent;
		bool operator==(const Binding&) const = default;
	};
	struct Config
	{
		bool navigation = true;
		std::vector<Binding> bindings;
		bool operator==(const Config&) const = default;
	};
	struct Component
	{
		std::string id, name, category;
		bool enabled = true;
		bool operator==(const Component&) const = default;
	};
	struct Held
	{
		Action action = Action::HoldEraser;
		PenKind pen = PenKind::Recent;
		bool active = false;
		std::uint32_t releasedFor = 0; // 落笔前已抬起的毫秒数，仍按着时为 0。
	};

	inline constexpr bool IsHold(Action action) noexcept
	{
		return action == Action::HoldEraser || action == Action::HoldPen || action == Action::HoldLaser;
	}

	// 预设标识不依赖面板顺序、翻译或插件布局。
	inline constexpr std::array<std::string_view, 20> ShapeIds{
		"line", "arrow", "rectangle", "circle", "ellipse", "triangle", "parallelogram",
		"rhombus", "trapezoid", "regular-polygon", "polygon", "polyline", "arc", "sector",
		"cuboid", "cube", "cylinder", "cone", "prism", "pyramid"
	};
	inline constexpr std::string_view ShapeId(std::size_t index) noexcept
	{
		return index < ShapeIds.size() ? ShapeIds[index] : std::string_view{};
	}

	inline Config Defaults(std::uint32_t legacyMask = 63)
	{
		Config result;
		const auto add = [&](Action action, std::uint32_t key, std::uint32_t mods = 2)
		{
			const auto i = result.bindings.size();
			result.bindings.push_back({ static_cast<std::uint64_t>(i + 1), action, {}, { Source::Keyboard, key, mods },
				i >= 6 || (legacyMask & (1u << i)) != 0, action == Action::ToggleAnnotation });
		};
		add(Action::ToggleAnnotation, 'X', 3);
		add(Action::Undo, 'Z');
		add(Action::Redo, 'Y');
		add(Action::Redo, 'Z', 6);
		add(Action::ClearOrSelect, 0x2e);
		add(Action::Freeze, 'Q');
		add(Action::Pen, 'P');
		add(Action::Eraser, 'E');
		result.bindings.push_back({ 9, Action::HoldEraser, {}, { Source::Mouse, 2, 0 }, true, false, Mouse });
		return result;
	}

	inline bool Reserved(const Trigger& t) noexcept
	{
		return t.source == Source::Keyboard && t.modifiers == 1 && t.key >= '0' && t.key <= '9';
	}

	inline bool Valid(const Binding& b, bool navigation) noexcept
	{
		const auto& t = b.trigger;
		if (b.action >= Action::Navigate || t.source > Source::Pen || !t.key ||
			(t.modifiers & ~15u) || (navigation && b.enabled && Reserved(t))) return false;
		if (b.action == Action::ShapePreset &&
			std::find(ShapeIds.begin(), ShapeIds.end(), b.target) == ShapeIds.end()) return false;
		if (b.action == Action::Component && b.target.empty()) return false;
		if (b.action != Action::Component && b.action != Action::ShapePreset && !b.target.empty()) return false;
		if (b.pen > PenKind::Highlighter || (b.action != Action::HoldPen && b.pen != PenKind::Recent)) return false;
		if (IsHold(b.action) ? (b.global || !b.devices || (b.devices & ~7)) : b.devices != 0) return false;
		if (t.source == Source::Mouse)
		{
			if (t.key == 2) return b.action == Action::HoldEraser && b.devices == Mouse && !t.modifiers;
			return t.key == 5 || t.key == 6;
		}
		if (t.source == Source::Pen) return true;
		if (t.key >= 255 || t.key < 7 || (t.key >= 0x10 && t.key <= 0x12) ||
			(t.key >= 0xa0 && t.key <= 0xa5) || t.key == 0x5b || t.key == 0x5c) return false;
		const bool simple = (t.key >= '0' && t.key <= '9') || (t.key >= 'A' && t.key <= 'Z') ||
			(t.key >= 0x60 && t.key <= 0x69);
		return !b.global || !simple || (t.modifiers & 11u) != 0;
	}

	Config ReadConfig();
	bool SaveConfig(const Config&);
	void Configure(const Config&);
	Binding Lookup(std::uint64_t id);
	std::string Error(std::uint64_t id);
	void BeginCapture();
	void EndCapture();
	bool TakeCapture(Trigger&);
	Held CurrentHold(std::uint8_t device) noexcept;
	void PenButton(std::uint32_t key, bool down) noexcept;
	void PenAvailable(bool available) noexcept;
	void NotifyShortcutCompletion() noexcept;
	bool AltVisible() noexcept;
	void Navigate(unsigned digit);
	void Execute(Action, const std::string& target);
	void RefreshComponents();
	void RefreshActiveBar();

	namespace Detail
	{
		inline std::mutex catalogMutex;
		inline std::vector<Component> catalog;
		inline std::atomic<bool> rightEraser{ true };
		inline std::atomic_uint64_t settingsKeyWindow{ 0 };
	}
	// 设置窗口在前台也可继续批注，只有它正在接收文字、录入或显示弹窗时才让出按键。
	// 保存窗口身份，钩子可直接与当前前台比较，不必等主栏下一次发布路由。
	inline void SetSettingsKeyInput(std::uint64_t window) noexcept { Detail::settingsKeyWindow.store(window); }
	inline bool SettingsOwnKeys(std::uint64_t foreground) noexcept
	{
		return foreground && Detail::settingsKeyWindow.load() == foreground;
	}
	inline bool RightEraserEnabled() noexcept { return Detail::rightEraser.load(); }
	inline void UpdateRightEraser(const Config& config) noexcept
	{
		Detail::rightEraser.store(std::any_of(config.bindings.begin(), config.bindings.end(),
			[](const Binding& b) { return b.enabled && b.action == Action::HoldEraser &&
				b.trigger.source == Source::Mouse && b.trigger.key == 2 && (b.devices & Mouse); }));
	}
	inline std::vector<Component> Components()
	{
		std::scoped_lock lock(Detail::catalogMutex);
		return Detail::catalog;
	}
	inline bool Unavailable(const Binding& b)
	{
		if (b.action != Action::Component) return false;
		std::scoped_lock lock(Detail::catalogMutex);
		return std::none_of(Detail::catalog.begin(), Detail::catalog.end(),
			[&](const Component& c) { return c.id == b.target && c.enabled; });
	}
	inline void PublishComponents(std::vector<Component> next)
	{
		{
			std::scoped_lock lock(Detail::catalogMutex);
			if (next == Detail::catalog) return;
			Detail::catalog = std::move(next);
		}
		// 释放目录锁后再刷新键位，避免输入配置读取同一把锁。
		Configure(ReadConfig());
	}
	inline bool Overlaps(const Binding& old, const Binding& next)
	{
		return old.enabled && next.enabled && (!next.id || old.id != next.id) && old.trigger == next.trigger &&
			(!IsHold(old.action) || !IsHold(next.action) || (old.devices & next.devices)) &&
			!Unavailable(old) && !Unavailable(next);
	}
	inline std::vector<std::uint64_t> Conflicts(const Config& config, const Binding& next)
	{
		std::vector<std::uint64_t> result;
		for (const auto& old : config.bindings)
			if (Overlaps(old, next)) result.push_back(old.id);
		return result;
	}
	inline void Replace(Config& config, Binding next)
	{
		if (!Valid(next, config.navigation)) return;
		if (!next.id)
		{
			next.id = 1;
			for (const auto& old : config.bindings)
				if (old.id >= next.id) next.id = old.id + 1;
			while (!next.id || std::any_of(config.bindings.begin(), config.bindings.end(),
				[&](const Binding& b) { return b.id == next.id; })) ++next.id;
		}
		// 按住操作仅让出交集设备，旧记录的其余设备与标识保持不变。
		for (auto& old : config.bindings)
			if (IsHold(old.action) && IsHold(next.action) && Overlaps(old, next))
				old.devices &= static_cast<std::uint8_t>(~next.devices);
		std::erase_if(config.bindings, [&](const Binding& old)
		{
			return (IsHold(old.action) && !old.devices) || Overlaps(old, next);
		});
		// 记录标识不表示修改时间。若改用了缺失组件的键位，把新归属放到旧记录之后并随配置保存。
		const bool claimsReleasedKey = next.enabled && !Unavailable(next) &&
			std::any_of(config.bindings.begin(), config.bindings.end(), [&](const Binding& old)
			{ return old.id != next.id && old.enabled && old.trigger == next.trigger && Unavailable(old); });
		const auto existing = std::find_if(config.bindings.begin(), config.bindings.end(),
			[&](const Binding& b) { return b.id == next.id; });
		if (existing == config.bindings.end()) config.bindings.push_back(std::move(next));
		else
		{
			*existing = std::move(next);
			if (claimsReleasedKey) std::rotate(existing, existing + 1, config.bindings.end());
		}
	}
}
