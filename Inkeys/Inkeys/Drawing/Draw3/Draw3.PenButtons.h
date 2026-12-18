#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <guiddef.h>

namespace Inkeys::Drawing::Draw3::PenButtons
{
	// Windows StylusPointProperties 的标准标识。Tip 和 SecondaryTip 是接触信号，不能作为侧键。
	inline constexpr GUID barrel{ 0xf0720328, 0x663b, 0x418f, { 0x85, 0xa6, 0x95, 0x31, 0xae, 0x3e, 0xcd, 0xfa } };
	inline constexpr GUID tip{ 0x039143d3, 0x78cb, 0x449c, { 0xa8, 0xe7, 0x67, 0xd1, 0x88, 0x64, 0xc3, 0x32 } };
	inline constexpr GUID secondaryTip{ 0x67743782, 0x0ee5, 0x419a, { 0xa1, 0x2b, 0x27, 0x3a, 0x9e, 0xc0, 0x8f, 0x3d } };

	struct Layout
	{
		bool hasBarrel = false;
		std::array<GUID, 15> others{};
		std::size_t count = 0;

		void Add(const GUID& id) noexcept
		{
			if (id == GUID{} || id == tip || id == secondaryTip) return;
			if (id == barrel) { hasBarrel = true; return; }
			if (count == others.size() || Key(id)) return;
			// 1 永远留给标准笔杆键。其他键按同一游标的 GUID 排序，避免按首次按下顺序分配。
			others[count++] = id;
			std::sort(others.begin(), others.begin() + count, [](const GUID& a, const GUID& b)
			{
				return std::memcmp(&a, &b, sizeof(GUID)) < 0;
			});
		}

		std::uint32_t Key(const GUID& id) const noexcept
		{
			if (id == barrel) return 1;
			for (std::size_t i = 0; i < count; ++i)
				if (id == others[i]) return static_cast<std::uint32_t>(i + 2);
			return 0;
		}
	};

	class State
	{
		struct Press { std::uint32_t cursor = 0, key = 0; };
		std::array<Press, 32> pressed_{};

	public:
		template<class Emit>
		void Set(std::uint32_t cursor, std::uint32_t key, bool down, Emit emit) noexcept
		{
			if (!key) return;
			Press* slot = nullptr;
			bool heldByOther = false;
			for (auto& press : pressed_)
			{
				if (!press.key && !slot) slot = &press;
				if (press.key != key) continue;
				if (press.cursor != cursor) { heldByOther = true; continue; }
				if (down) return;
				press = {};
				// 只在最后一个持有者松开时通知输入服务。
				if (std::none_of(pressed_.begin(), pressed_.end(), [key](auto p) { return p.key == key; }))
					emit(key, false);
				return;
			}
			if (!down || !slot) return;
			*slot = { cursor, key };
			if (!heldByOther) emit(key, true);
		}

		template<class Emit>
		void Release(Emit emit, const std::uint32_t* cursor = nullptr) noexcept
		{
			for (auto& press : pressed_)
				if (press.key && (!cursor || *cursor == press.cursor))
					Set(press.cursor, press.key, false, emit);
		}
	};
}
