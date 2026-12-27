module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Drawing/Draw3/Draw3.HapticRequest.h"
#include <windows.h>
#include <mutex>
#include <utility>

export module Inkeys.UI.Bar.Haptics;

export namespace Inkeys::UI::Bar::Haptics
{
	using Drawing::Draw3::Haptics::Click;
	using Drawing::Draw3::Haptics::Context;
	inline constexpr unsigned SlotCount = 8;
	inline constexpr short MarkerBase = -32768;
	inline bool IsMarker(UINT message, short value) noexcept
	{
		return (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_MOUSEMOVE) &&
			value >= MarkerBase && value < MarkerBase + static_cast<int>((SlotCount + 1) * 4);
	}
	inline unsigned Token(UINT message, short value) noexcept
	{
		return IsMarker(message, value) ? static_cast<unsigned>(value - MarkerBase) / 4 : 0;
	}
	inline short Marker(unsigned token, bool cancel, bool screen) noexcept
	{
		return static_cast<short>(MarkerBase + static_cast<int>(token <= SlotCount ? token : 0) * 4 +
			(cancel ? 1 : 0) + (screen ? 2 : 0));
	}

	struct PointerSample
	{
		UINT id = 0, cursor = 0;
		HANDLE device = nullptr;
		POINT point{};
		DWORD time = 0;
	};
	class ContactTokens
	{
	public:
		struct MatchDiagnostics
		{
			unsigned recent = 0, source = 0, time = 0, point = 0;
		};
		// 调用方串行锁只覆盖内存和入/出队记账，不跨业务回调或 WinRT。
		unsigned Invalidate(UINT pointer = 0, bool keepCompleted = false) noexcept
		{
			unsigned invalidated = 0;
			// 普通 Leave 可晚于 Up、早于业务消费；完成或已激活（按下即执行、长按成功）的凭据保留，
			// 仍受 Up 匹配、有效期与去重约束。真实取消（keepCompleted=false）一律失效。
			// 保留判定与撤销须原子（E3）：已 Up 的直接保留，其余只撤销未激活（与激活竞争时由状态 CAS 裁决）。
			for (auto& slot : slots_)
			{
				if (!slot.source || (pointer && slot.source->pointerId != pointer)) continue;
				if (keepCompleted)
				{
					if (!slot.source->upAt.load(std::memory_order_acquire)) invalidated += slot.source->RevokePending() ? 1u : 0u;
				}
				else invalidated += slot.source->RevokeHard() ? 1u : 0u;
			}
			return invalidated;
		}
		// 窗口级批量清理（取消模式、隐藏、销毁、捕获变化、整窗关闭输入）：只撤销未激活凭据（E3，design §10.6）。
		// 已激活意味着按钮动作已执行，其反馈保留，仍受有效期与去重约束。
		unsigned InvalidatePending(UINT pointer = 0) noexcept
		{
			unsigned invalidated = 0;
			for (auto& slot : slots_)
				if (slot.source && (!pointer || slot.source->pointerId == pointer))
					invalidated += slot.source->RevokePending() ? 1u : 0u;
			return invalidated;
		}
		void Observe(UINT phase, const PointerSample& sample, Context context,
			std::uint64_t now) noexcept
		{
			if (phase == WM_POINTERDOWN)
			{
				Invalidate(sample.id);
				for (auto& slot : slots_)
					if (slot.source && slot.down.time != sample.time) slot.source->RevokeHard();
				if (!context.run || !sample.id || !sample.device || !sample.cursor) return;
				for (auto& slot : slots_)
				{
					// wire token 仅在队列、按下 session 与 Host 都不再引用后复用。
					if (slot.queued || (slot.source && (slot.source.use_count() != 1 ||
						(slot.source->Valid() && now - slot.source->downAt <= Drawing::Draw3::Haptics::ContactLifetimeMs)))) continue;
					try { slot.source = std::make_shared<Drawing::Draw3::Haptics::ClickSource>(); }
					catch (...) { return; }
					slot.source->context = context;
					slot.source->pointerId = sample.id;
					slot.source->downAt = now;
					slot.down = sample;
					slot.up = {};
					slot.touch = 0;
					slot.bound = false;
					return;
				}
				return;
			}
			for (auto& slot : slots_)
			{
				if (!slot.source || slot.source->pointerId != sample.id || !slot.source->Valid()) continue;
				if (sample.device != slot.down.device || sample.cursor != slot.down.cursor)
					slot.source->RevokeHard();
				else if (phase == WM_POINTERUP)
				{
					slot.up = sample;
					slot.source->upAt.store(now, std::memory_order_release);
				}
			}
		}
		unsigned BindDown(const TOUCHINPUT& touch, POINT point, std::uint64_t now,
			const char** reason = nullptr, MatchDiagnostics* diagnostics = nullptr) noexcept
		{
			if (reason) *reason = "no_recent_pointer";
			if (!(touch.dwFlags & TOUCHEVENTF_PEN)) { if (reason) *reason = "non_pen"; return 0; }
			// 提供方时间也只做同阶段精确比较；新鲜度独立使用本进程单调时钟。
			unsigned result = 0;
			for (unsigned i = 0; i < slots_.size(); ++i)
			{
				auto& slot = slots_[i];
				if (!slot.source || !slot.source->Valid() || slot.bound || now < slot.source->downAt ||
					now - slot.source->downAt > 100) continue;
				if (diagnostics) ++diagnostics->recent;
				if (slot.down.device != touch.hSource) { if (reason) *reason = "source_mismatch"; continue; }
				if (diagnostics) ++diagnostics->source;
				if (slot.down.time != touch.dwTime) { if (reason) *reason = "time_mismatch"; continue; }
				if (diagnostics) ++diagnostics->time;
				if (slot.down.point.x != point.x || slot.down.point.y != point.y)
				{ if (reason) *reason = "point_mismatch"; continue; }
				if (diagnostics) ++diagnostics->point;
				if (result) { if (reason) *reason = "ambiguous"; return 0; } // 身份歧义时只省略触觉。
				result = i + 1;
			}
			if (result)
			{
				if (reason) *reason = "matched";
				auto& slot = slots_[result - 1];
				slot.touch = touch.dwID;
				slot.bound = true;
			}
			return result;
		}
		unsigned Touch(unsigned token, const TOUCHINPUT& touch, POINT point, bool up,
			const char** reason = nullptr) noexcept
		{
			if (reason) *reason = "no_token";
			if (!token || token > SlotCount) return 0;
			auto& slot = slots_[token - 1];
			if (!slot.source || !slot.source->Valid() || !slot.bound)
			{
				if (reason) *reason = !slot.source ? "missing_source" : !slot.source->Valid()
					? "invalid_source" : "unbound";
				return 0;
			}
			if (!(touch.dwFlags & TOUCHEVENTF_PEN) || slot.touch != touch.dwID ||
				slot.down.device != touch.hSource || (up && (!slot.source->upAt ||
				!Matches(slot.up, touch, point))))
			{
				// Up 必须与已观察到的同一 Pointer 终态精确匹配，不能用 Down 代替。
				if (reason)
					*reason = !(touch.dwFlags & TOUCHEVENTF_PEN) ? "non_pen"
					: slot.touch != touch.dwID ? "touch_id_mismatch"
					: slot.down.device != touch.hSource ? "source_mismatch"
					: !slot.source->upAt ? "no_pointer_up"
					: slot.up.device != touch.hSource ? "up_source_mismatch"
					: slot.up.time != touch.dwTime ? "up_time_mismatch" : "up_point_mismatch";
				// 普通终态关联失败只拒绝本次 Up 凭据；已激活（已执行、可能已入队）的反馈不撤销，真实取消另走 Cancel/Invalidate。
				// 设备身份不符（非笔、触摸 ID 或来源设备不同）是凭据级失效，一律 Hard（E3，design §10.6）。
				const bool identityMismatch = !(touch.dwFlags & TOUCHEVENTF_PEN) || slot.touch != touch.dwID || slot.down.device != touch.hSource;
				if (identityMismatch) slot.source->RevokeHard();
				else slot.source->RevokePending();
				return 0;
			}
			if (reason) *reason = up ? "matched_up" : "held";
			return token;
		}
		void Cancel(unsigned token) noexcept
		{
			if (token && token <= SlotCount && slots_[token - 1].source)
				slots_[token - 1].source->RevokeHard();
		}
		Click Hold(unsigned token) noexcept { return token && token <= SlotCount ? slots_[token - 1].source : Click{}; }
		void Enqueued(unsigned token) noexcept { if (token && token <= SlotCount) ++slots_[token - 1].queued; }
		Click Dequeued(unsigned token) noexcept
		{
			if (!token || token > SlotCount) return {};
			auto& slot = slots_[token - 1];
			if (!slot.queued) return {};
			--slot.queued;
			return slot.source;
		}
		void Cleared() noexcept
		{
			for (auto& slot : slots_) slot.queued = 0;
		}
	private:
		static bool Matches(const PointerSample& pointer, const TOUCHINPUT& touch, POINT point) noexcept
		{
			// WM_TOUCH ID 与 Pointer ID 没有等价保证；仅接受同源、同阶段时间值、同屏幕点。
			return pointer.device == touch.hSource && pointer.time == touch.dwTime &&
				pointer.point.x == point.x && pointer.point.y == point.y;
		}
		struct Slot
		{
			Click source;
			PointerSample down, up;
			DWORD touch = 0;
			unsigned queued = 0;
			bool bound = false;
		};
		std::array<Slot, SlotCount> slots_{};
	};
	// 主栏与 PPT 翻页窗口共用：在本窗 WndProc 内被动旁观笔 Pointer，按本窗锁与 token 表生成/失效接触凭据。
	// 不消费消息、不改 capture/光标/默认处理，保留 LastError；surface 只用于诊断事件名前缀。
	// 定义在仅产品工程编译的 Bar.Haptics.Pointer.cpp（需要 Draw3 产品 Host 的按钮代际）。
	void ObservePenHapticPointer(std::mutex& mutex, ContactTokens& tokens, UINT message, WPARAM wParam,
		const char* surface) noexcept;

	// 仅用于连续选色板的轻点反馈；普通按钮必须沿用业务点击判定，不能额外按像素否决。
	class ButtonMotionGate
	{
	public:
		void Begin(POINT point, LONG x, LONG y) noexcept { origin_ = point; x_ = x > 0 ? x : 1; y_ = y > 0 ? y : 1; click_ = true; }
		void Observe(POINT point) noexcept
		{
			const auto dx = static_cast<long long>(point.x) - origin_.x;
			const auto dy = static_cast<long long>(point.y) - origin_.y;
			if (dx > x_ || dx < -x_ || dy > y_ || dy < -y_) click_ = false;
		}
		void Cancel() noexcept { click_ = false; }
		bool IsClick() const noexcept { return click_; }
	private:
		POINT origin_{};
		LONG x_ = 1, y_ = 1;
		bool click_ = false;
	};
	// 按钮激活瞬间记录首个激活时刻；同一接触再次激活不推迟有效期，去重仍由 submitted 负责。
	inline bool Activate(const Click& source, std::uint64_t now) noexcept
	{
		return source && source->ActivateAt(now);
	}
}
