module;

#include <windows.h>
#include <exdisp.h>
#include <shldisp.h>

module Inkeys.Business.ComponentActions;

namespace
{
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
}
