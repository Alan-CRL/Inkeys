module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <functional>
#include <future>
#include <string>
#include <thread>
#include <utility>

export module Inkeys.Helper.SessionEndGuard;

export namespace Inkeys::Helper
{
	// Windows 关机、注销时拦住系统，直到程序保存完并退出。
	// 用独立线程上的隐藏顶层窗口接收：等待期间画布、主栏和设置的窗口线程仍要配合退出，不能在它们的窗口过程里等。
	// 不能改成 HWND_MESSAGE 窗口，它收不到会话结束消息。
	class SessionEndGuard
	{
	public:
		struct Callbacks
		{
			std::function<void()> end;            // 系统确认结束：发起正常退出，不在回调里等待
			std::function<std::wstring()> reason; // 等待过久时，关机界面上显示的原因
		};

		SessionEndGuard() = default;
		~SessionEndGuard() { Finish(); }
		SessionEndGuard(const SessionEndGuard&) = delete;
		SessionEndGuard& operator=(const SessionEndGuard&) = delete;

		bool Start(Callbacks callbacks)
		{
			if (thread_.joinable()) return false;
			callbacks_ = std::move(callbacks);
			finished_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			if (!finished_) return false;
			std::promise<Created> ready;
			auto created = ready.get_future();
			try { thread_ = std::thread([this, &ready] { Run(ready); }); }
			catch (...) { CloseHandle(finished_); finished_ = nullptr; return false; }
			const auto [window, error] = created.get();
			window_ = window;
			if (window_) return true;
			Finish();
			SetLastError(error); // 窗口在守护线程创建，错误码要带回调用线程
			return false;
		}

		// 退出流程全部完成后调用：放行仍在等待的系统消息并结束线程。
		void Finish() noexcept
		{
			if (!thread_.joinable()) return;
			SetEvent(finished_);
			if (window_) PostMessageW(window_, WM_CLOSE, 0, 0);
			thread_.join();
			window_ = nullptr;
			CloseHandle(finished_);
			finished_ = nullptr;
		}

		HWND Window() const noexcept { return window_; }

	private:
		struct Created { HWND window = nullptr; DWORD error = ERROR_SUCCESS; };

		static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept
		{
			if (message == WM_NCCREATE)
				SetWindowLongPtrW(hwnd, GWLP_USERDATA,
					reinterpret_cast<LONG_PTR>(reinterpret_cast<const CREATESTRUCTW*>(lParam)->lpCreateParams));
			auto* self = reinterpret_cast<SessionEndGuard*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
			// CLOSEAPP 是安装程序要求关闭程序，不是关机，沿用原来的行为。
			const bool sessionEnd = self && !(lParam & ENDSESSION_CLOSEAPP);
			switch (message)
			{
			case WM_QUERYENDSESSION:
				if (sessionEnd)
				{
					try { if (self->callbacks_.reason) (void)ShutdownBlockReasonCreate(hwnd, self->callbacks_.reason().c_str()); }
					catch (...) {}
				}
				// 这里拒绝会直接取消关机；同意后在 WM_ENDSESSION 里等保存完成。
				return TRUE;
			case WM_ENDSESSION:
				if (!wParam) (void)ShutdownBlockReasonDestroy(hwnd);
				else if (sessionEnd)
				{
					try { if (self->callbacks_.end) self->callbacks_.end(); }
					catch (...) {}
					// 返回后系统就会结束进程。上限由正常退出自带的 15 秒强制结束保证。
					(void)WaitForSingleObject(self->finished_, INFINITE);
				}
				return 0;
			case WM_CLOSE:
				// 外部程序也可能发来关闭消息（例如不带 /F 的 taskkill）；只有 Finish 能销毁守护窗口。
				if (self && WaitForSingleObject(self->finished_, 0) == WAIT_OBJECT_0) DestroyWindow(hwnd);
				return 0;
			case WM_DESTROY:
				PostQuitMessage(0);
				return 0;
			default: return DefWindowProcW(hwnd, message, wParam, lParam);
			}
		}

		void Run(std::promise<Created>& ready) noexcept
		{
			constexpr wchar_t className[] = L"Inkeys.SessionEndGuard";
			const HINSTANCE instance = GetModuleHandleW(nullptr);
			WNDCLASSEXW windowClass{ sizeof(windowClass) };
			windowClass.lpfnWndProc = &WindowProc;
			windowClass.hInstance = instance;
			windowClass.lpszClassName = className;
			const bool registered = RegisterClassExW(&windowClass) != 0;
			const HWND window = registered ? CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, className, L"Inkeys",
				WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this) : nullptr;
			ready.set_value({ window, window ? ERROR_SUCCESS : GetLastError() });
			MSG message{};
			while (window && GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
			if (registered) UnregisterClassW(className, instance);
		}

		Callbacks callbacks_;
		HANDLE finished_ = nullptr;
		HWND window_ = nullptr;
		std::thread thread_;
	};
}
