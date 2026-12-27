module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../../Drawing/Draw3/Draw3.HapticRequest.h"
#include "../../Drawing/Draw3/Draw3.HapticDiagnostics.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include <cstdio>
#include <mutex>

module Inkeys.UI.Bar.Haptics;

// 仅产品工程编译：依赖 Draw3 产品 Host 取按钮代际；无窗口测试只编译接口，不调用本函数。
namespace Inkeys::UI::Bar::Haptics
{
	namespace
	{
		// 诊断事件名 = <surface>_<suffix>；主栏传 "bar"，与抽取前的 bar_pointer / bar_invalidate 完全一致。
		struct EventName
		{
			char text[64]{};
			EventName(const char* surface, const char* suffix) noexcept
			{
				std::snprintf(text, sizeof(text), "%s_%s", surface ? surface : "unknown", suffix);
			}
		};
	}

	void ObservePenHapticPointer(std::mutex& mutex, ContactTokens& tokens, UINT message, WPARAM wParam,
		const char* surface) noexcept
	{
		namespace Diagnostics = Inkeys::Drawing::Draw3::HapticDiagnostics;
		struct LastErrorScope { DWORD value = GetLastError(); ~LastErrorScope() { SetLastError(value); } } preserveError;
		const UINT id = LOWORD(wParam);
		if (message == WM_DESTROY || message == WM_CANCELMODE ||
			(message == WM_SHOWWINDOW && !wParam) ||
			message == WM_POINTERLEAVE || message == WM_POINTERCAPTURECHANGED)
		{
			// 只有普通（未取消）Leave 保留已完成/已激活凭据；带取消标志的 Leave 是真实取消（接触级，Hard）。
			// 取消模式、隐藏、销毁、捕获变化是窗口级批量清理：只撤销未激活凭据（E3，design §10.6）。
			const bool cancelledLeave = message == WM_POINTERLEAVE && IS_POINTER_CANCELED_WPARAM(wParam);
			unsigned invalidated = 0;
			{
				std::lock_guard lock(mutex);
				if (message == WM_POINTERLEAVE) invalidated = tokens.Invalidate(id, !cancelledLeave);
				else invalidated = tokens.InvalidatePending(message == WM_POINTERCAPTURECHANGED ? id : 0);
			}
			// 仅在有效凭据首次失效时输出，且必须离开 token 锁。
			if (invalidated && Diagnostics::Enabled())
				Diagnostics::Log(EventName(surface, "invalidate").text, "pointer=%u count=%u reason=%s", id, invalidated,
					cancelledLeave ? "cancelled_leave" : message == WM_POINTERLEAVE ? "leave" : message == WM_POINTERCAPTURECHANGED ? "capture_changed"
					: message == WM_DESTROY ? "destroy" : message == WM_CANCELMODE ? "cancel_mode" : "hidden");
			return;
		}
		if (message != WM_POINTERENTER && message != WM_POINTERDOWN &&
			message != WM_POINTERUPDATE && message != WM_POINTERUP) return;
		using Info = BOOL(WINAPI*)(UINT32, POINTER_INFO*);
		using Cursor = BOOL(WINAPI*)(UINT32, UINT32*);
		static const auto getInfo = reinterpret_cast<Info>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerInfo"));
		static const auto getCursor = reinterpret_cast<Cursor>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetPointerCursorId"));
		POINTER_INFO info{};
		UINT32 cursor = 0;
		const bool valid = getInfo && getCursor && getInfo(id, &info) && info.pointerType == PT_PEN &&
			getCursor(id, &cursor) && !(info.pointerFlags & POINTER_FLAG_CANCELED) &&
			(info.pointerFlags & POINTER_FLAG_INRANGE);
		// 取消标志（wParam 或查得的 POINTER_FLAG_CANCELED）是真实取消，不保留已完成/已激活凭据。
		const bool cancelled = IS_POINTER_CANCELED_WPARAM(wParam) || (info.pointerFlags & POINTER_FLAG_CANCELED) != 0;
		const auto context = valid && message == WM_POINTERDOWN
			? Inkeys::Drawing::Draw3::ProductHapticContext() : Context{};
		unsigned invalidated = 0;
		{
			std::lock_guard lock(mutex);
			// 笔抬起后紧接着离开感应范围的 UPDATE 不得作废已完成、尚待消费的点击凭据（与普通 Leave 一致）。
			// 取消标志无论来自 wParam 还是查询结果都是同一接触的真实取消，即使查询仍有效也 Hard 撤销（E3，design §10.6）。
			if (!valid || cancelled) invalidated = tokens.Invalidate(id, !cancelled);
			else tokens.Observe(message,
				{ id, cursor, info.sourceDevice, info.ptPixelLocationRaw, info.dwTime }, context, GetTickCount64());
		}
		if (!Diagnostics::Enabled()) return;
		if (invalidated)
			Diagnostics::Log(EventName(surface, "invalidate").text, "pointer=%u count=%u reason=%s phase=%u type=%u flags=0x%x cursor=%u", id, invalidated, cancelled ? "cancelled_pointer" : "invalid_pointer", message, info.pointerType, info.pointerFlags, cursor);
		if (message == WM_POINTERDOWN || message == WM_POINTERUP)
			Diagnostics::Log(EventName(surface, "pointer").text, "phase=%u pointer=%u type=%u valid=%d flags=0x%x cursor=%u source=%p time=%lu point=%ld,%ld run=%llu", message, id, info.pointerType, valid, info.pointerFlags, cursor, info.sourceDevice, info.dwTime, info.ptPixelLocationRaw.x, info.ptPixelLocationRaw.y, static_cast<unsigned long long>(context.run));
	}
}
