module;

#include <windows.h>
#include <exdisp.h>
#include <shldisp.h>

#include <atomic>
#include <mutex>
#include <thread>

module Inkeys.Business.ComponentActions;
import Inkeys.Helper.SecRandom;
import Inkeys.Helper.IslandCaller;

namespace
{
	// 每种外部 IPC 最多一个在途请求；退出取消和 join 不占用状态锁。
	class AsyncComponentAction
	{
		std::mutex mutex_;
		std::atomic_bool running_ = false;
		bool stopping_ = false;
		std::jthread thread_;
	public:
		void Start(void (*action)(std::stop_token)) noexcept
		{
			try
			{
				std::jthread retired;
				{
					std::scoped_lock lock(mutex_);
					if (stopping_ || running_.load(std::memory_order_acquire)) return;
					retired = std::move(thread_);
					running_.store(true, std::memory_order_release);
					try
					{
						thread_ = std::jthread([this, action](std::stop_token token)
						{
							try { action(token); }
							catch (...) {} // 外部组件失败不能终止主程序。
							running_.store(false, std::memory_order_release);
						});
					}
					catch (...) { running_.store(false, std::memory_order_release); }
				}
				if (retired.joinable()) retired.join();
			}
			catch (...) {} // 包括线程创建失败，均不向主栏调用者传播。
		}

		void Shutdown()
		{
			std::jthread stopping;
			{
				std::scoped_lock lock(mutex_);
				stopping_ = true;
				stopping = std::move(thread_);
			}
			stopping.request_stop();
			if (stopping.joinable()) stopping.join();
			running_.store(false, std::memory_order_release);
		}
	};

	AsyncComponentAction quickDraw;
	AsyncComponentAction islandCaller;

	void OpenComponentUri(const wchar_t* uri)
	{
		SHELLEXECUTEINFO info{ sizeof(info) };
		info.fMask = SEE_MASK_NOASYNC;
		info.lpVerb = L"open";
		info.lpFile = uri;
		info.nShow = SW_SHOWNORMAL;
		ShellExecuteExW(&info);
	}

}

namespace Inkeys::Business
{
	void ExecuteBuiltInComponentAction(BuiltInComponentAction action)
	{
		switch (action)
		{
		case BuiltInComponentAction::Explorer:
			ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
			return;
		case BuiltInComponentAction::TaskManager:
			ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
			return;
		case BuiltInComponentAction::ControlPanel:
			ShellExecuteW(nullptr, L"open", L"control.exe", nullptr, nullptr, SW_SHOWNORMAL);
			return;
		case BuiltInComponentAction::ShowDesktop:
		{
			// Bar 交互线程不保证已初始化 COM，调用 Shell 前局部建立 STA。
			const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
			IShellDispatch4* shell = nullptr;
			if (SUCCEEDED(CoCreateInstance(
				CLSID_Shell, nullptr, CLSCTX_INPROC_SERVER, IID_IShellDispatch4,
				reinterpret_cast<void**>(&shell))) && shell)
			{
				shell->ToggleDesktop();
				shell->Release();
			}
			if (SUCCEEDED(initialized))
				CoUninitialize();
			return;
		}
		case BuiltInComponentAction::LockWorkStation:
			LockWorkStation();
			return;
		case BuiltInComponentAction::Escape:
			keybd_event(VK_ESCAPE, 0, 0, 0);
			keybd_event(VK_ESCAPE, 0, KEYEVENTF_KEYUP, 0);
			return;
		case BuiltInComponentAction::AltF4:
			keybd_event(VK_MENU, 0, 0, 0);
			keybd_event(VK_F4, 0, 0, 0);
			keybd_event(VK_F4, 0, KEYEVENTF_KEYUP, 0);
			keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
			return;
		case BuiltInComponentAction::IslandCallerIpcLite:
			islandCaller.Start([](std::stop_token token) { Inkeys::IslandCaller::Call(token); });
			return;
		case BuiltInComponentAction::SecRandomDirect:
			OpenComponentUri(L"secrandom://direct_extraction");
			return;
		case BuiltInComponentAction::SecRandomQuickDraw:
			quickDraw.Start([](std::stop_token token) { (void)Inkeys::SecRandom::OpenQuickDraw(nullptr, 5000, token); });
			return;
		case BuiltInComponentAction::SecRandomQuickDrawCompat:
			OpenComponentUri(L"secrandom://roll_call/quick_draw");
			return;
		case BuiltInComponentAction::NamePicker:
			OpenComponentUri(L"namepicker://");
			return;
		case BuiltInComponentAction::ClassIslandSettings:
			OpenComponentUri(L"classisland://app/settings/");
			return;
		case BuiltInComponentAction::ClassIslandProfile:
			OpenComponentUri(L"classisland://app/profile/");
			return;
		case BuiltInComponentAction::ClassIslandClassSwap:
			OpenComponentUri(L"classisland://app/class-swap");
			return;
		}
	}

	void ShutdownComponentActions()
	{
		islandCaller.Shutdown();
		quickDraw.Shutdown();
	}
}
