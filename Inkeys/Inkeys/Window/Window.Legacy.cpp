import Inkeys.Helper.CrashHandler;
import Inkeys.Window;
import Inkeys.UI.MessageBox;
import Inkeys.UI.StartupPreview;
import Inkeys.Startup.Progress;
import Inkeys.Other.Config;

#include "Window.Legacy.hpp"

#include "../../IdtConfiguration.h"
#include "../../IdtI18n.h"
#include "../../IdtI18nKeys.g.h"
#include "../../IdtMain.h"
#include "../../IdtOther.h"
#include "../../Launch/IdtLaunchState.h"

#ifdef MessageBox
#undef MessageBox
#endif

HWND floating_window = nullptr;
HWND drawpad_window = nullptr;
HWND setting_window = nullptr;

IdtWindowsIsVisibleStruct IdtWindowsIsVisible;
bool rtsWait = true;
bool topWindowNow = false;

HWND GetLastFocusWindow()
{
	return Inkeys::Window::Service::LastFocusWindow();
}

std::wstring GetWindowTitle(HWND hwnd)
{
	const int length = GetWindowTextLengthW(hwnd);
	if (length <= 0) return {};
	std::wstring title(static_cast<std::size_t>(length) + 1, L'\0');
	const int copied = GetWindowTextW(hwnd, title.data(), length + 1);
	title.resize(copied > 0 ? static_cast<std::size_t>(copied) : 0);
	return title;
}

void TopWindow()
{
	auto& service = Inkeys::Window::GetService();
	Inkeys::Log::Info(Inkeys::Log::Module::Window, "等待覆盖层首帧");
	for (int index = 0; index < 40 && !offSignal; ++index)
	{
		const auto startup = Inkeys::Startup::ActiveSnapshot();
		const auto barState = Inkeys::UI::StartupPreview::GetBarStartupState();
		if (startup.failed
			|| Inkeys::UI::StartupPreview::IsBarStartupFailure(barState))
		{
			Inkeys::Log::Warn(Inkeys::Log::Module::Window, "启动生产者已报告失败，停止等待覆盖层");
			return;
		}
		if (Inkeys::UI::StartupPreview::IsBarStartupReady(barState)
			&& IdtWindowsIsVisible.pptWindow)
		{
			IdtWindowsIsVisible.allCompleted = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
	}

	if (!IdtWindowsIsVisible.allCompleted)
	{
		Inkeys::Log::Warn(Inkeys::Log::Module::Window, "等待覆盖层首帧超时");
		// 统一交给主线程的 red-frame + popup 流程；只有无 tracker 时保留旧兜底。
		if (Inkeys::Startup::ReportFailure(0xF201u)
			|| Inkeys::Startup::ActiveSnapshot().failed) return;
		if (LaunchState::warnTry)
		{
			I18n::TextSnapshot localized;
			if (!I18n::capture({ I18nKey.Dialogs.Common.TipsTitle, I18nKey.Dialogs.WindowCreationFailed.Body,
				I18nKey.Dialogs.Common.OK }, localized))
				localized.text = { L"Inkeys Tips", L"Inkeys exited unexpectedly because a program window could not be created or was blocked. Restart Inkeys and try again. (#5)", L"OK" };
			const auto& title = localized.text[0]; const auto& body = localized.text[1];
			const auto& okLabel = localized.text[2];
			auto request = Inkeys::UI::MessageBox::MakeOkRequest(
				title.c_str(), body.c_str());
			request.language = localized.language;
			request.labels.ok = okLabel.c_str();
			request.ownerlessTopmostAtCreation = true;
			request.fallback.modality =
				Inkeys::UI::MessageBox::SystemModality::System;
			(void)Inkeys::UI::MessageBox::Show(request);
		}
		else
			ShellExecuteW(nullptr, nullptr, GetCurrentExePath().c_str(), L"-WarnTry", nullptr, SW_SHOWNORMAL);
		SetOffSignal(1);
		return;
	}

	// Drawpad 已由 Draw3 首帧握手确认，显隐只能交给选择/内容状态机。
	// 分页窗口由 PageControl 在布局和呈现提交后决定显隐；
	// 启动阶段不能直接显示，否则初始矩形可能滞留在左上角。
	(void)service.Show(Inkeys::Window::WindowRole::Bar);
	while (rtsWait && !offSignal)
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	while (!offSignal)
	{
		(void)service.RequestTopmostRefresh(Inkeys::Window::RootRaiseTrigger::Periodic);
		int ticks = 300;
		switch (Inkeys::config.UI.TopSleepTime.load())
		{
		case 0: ticks = 10; break;
		case 1: ticks = 50; break;
		case 2: ticks = 100; break;
		case 4: ticks = 500; break;
		case 5: ticks = 1000; break;
		case 6: ticks = 3000; break;
		default: break;
		}
		for (int index = 0; index < ticks && !offSignal; ++index)
		{
			if (topWindowNow)
			{
				topWindowNow = false;
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	}
}
