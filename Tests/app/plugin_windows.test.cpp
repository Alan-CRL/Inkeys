// 插件窗口层级服务（inkeys.windows）的完整链路：真实的插件运行时、宿主胶合层与窗口服务，
// 插件用宿主内置插件的入口形式直接写在这里。登记表与层级本身的规则见 platform/external-window*。
#include <windows.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")

#include "../../Inkeys/Inkeys/Plugin/abi.h"
#include "../support/Fixture.h"

#include <array>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

import Inkeys.Plugin.Builtin;
import Inkeys.Plugin.Host;
import Inkeys.Plugin.Runtime;
import Inkeys.Window;

using namespace Inkeys::Testing;

namespace
{
	using namespace Inkeys::Plugin;
	using Inkeys::Window::WindowRole;

	constexpr const char* MainPlugin = "test.windows";
	constexpr const char* FaultyPlugin = "test.windows.faulty";
	const HRESULT InvalidState = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);

	class TestPlugin final : public IInkeysPlugin
	{
	public:
		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
		{
			if (!object) return E_POINTER;
			*object = IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysPlugin)) ? this : nullptr;
			return *object ? S_OK : E_NOINTERFACE;
		}
		ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
		ULONG STDMETHODCALLTYPE Release() override { return 1; }
		HRESULT STDMETHODCALLTYPE OnStage(std::uint32_t) override { return S_OK; }
		HRESULT STDMETHODCALLTYPE OnShutdown(std::uint32_t) override
		{
			if (onShutdown) onShutdown();
			return S_OK;
		}
		HRESULT Create(IInkeysHost* host, IInkeysPlugin** plugin)
		{
			*plugin = this;
			return host->QueryService(INKEYS_SERVICE_WINDOWS, INKEYS_SERVICE_WINDOWS_VERSION,
				__uuidof(IInkeysWindows), reinterpret_cast<void**>(&windows));
		}
		IInkeysWindows* windows = nullptr;
		std::function<void()> onShutdown;
	};
	TestPlugin mainPlugin, faultyPlugin;

	void __cdecl AbiVersion(InkeysPluginAbiVersion* version)
	{
		version->major = INKEYS_PLUGIN_ABI_MAJOR;
		version->minor = INKEYS_PLUGIN_ABI_MINOR;
		version->patch = INKEYS_PLUGIN_ABI_PATCH;
	}
	HRESULT __cdecl CreateMain(IInkeysHost* host, IInkeysPlugin** plugin) { return mainPlugin.Create(host, plugin); }
	HRESULT __cdecl CreateFaulty(IInkeysHost* host, IInkeysPlugin** plugin) { return faultyPlugin.Create(host, plugin); }
	const BuiltinPlugin mainEntry{ MainPlugin, nullptr, {}, AbiVersion, CreateMain };
	const BuiltinPlugin faultyEntry{ FaultyPlugin, nullptr, {}, AbiVersion, CreateFaulty };

	[[nodiscard]] HWND CreatePopup()
	{
		return CreateWindowExW(0, L"Static", L"plugin window", WS_POPUP | WS_VISIBLE, 40, 40, 80, 60,
			nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
	}

	// 在插件的工作线程上执行一段代码并等它完成。
	void OnWorker(const char* id, std::function<void()> work)
	{
		std::promise<void> done;
		REQUIRE(PostEvent(id, [&] { work(); done.set_value(); }));
		REQUIRE(done.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
	}

	[[nodiscard]] HWND Owner(HWND hwnd) { return GetWindow(hwnd, GW_OWNER); }

	// 插件自己的界面线程，持有一批窗口。
	class UiThread
	{
	public:
		explicit UiThread(std::size_t count)
		{
			std::promise<void> ready;
			thread_ = std::thread([this, count, desktop = GetThreadDesktop(GetCurrentThreadId()), &ready]
			{
				(void)SetThreadDesktop(desktop);
				(void)ImmDisableIME(0); // 隐藏桌面上系统加载输入法偶尔会永久卡住
				for (std::size_t index = 0; index < count; ++index) windows.push_back(CreatePopup());
				id_ = GetCurrentThreadId();
				ready.set_value();
				MSG message{};
				while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
				for (const HWND hwnd : windows) if (IsWindow(hwnd)) (void)DestroyWindow(hwnd);
			});
			ready.get_future().get();
		}
		~UiThread() { (void)PostThreadMessageW(id_, WM_QUIT, 0, 0); thread_.join(); }
		std::vector<HWND> windows;

	private:
		std::thread thread_;
		DWORD id_ = 0;
	};
}

// 运行时在一个进程里只能启动、停止一次，所以写成一条流程并独占进程。
TEST_CASE("plugin-windows", "[window][app][plugin][window-service][alone]")
{
	(void)ImmDisableIME(0);
	auto& service = Inkeys::Window::GetService();
	std::vector<Inkeys::Window::WindowSpec> specs;
	for (const auto role : { WindowRole::MagnifierHost, WindowRole::DrawpadPresentation, WindowRole::Drawpad, WindowRole::Bar, WindowRole::Setting })
	{
		Inkeys::Window::WindowSpec spec;
		spec.role = role;
		spec.className = L"Inkeys.PluginWindows.Tests." + std::to_wstring(static_cast<unsigned>(role));
		spec.title = L"Plugin windows test";
		spec.width = 100;
		spec.height = 60;
		spec.visible = role != WindowRole::Setting;
		spec.beforeCreate = [] { (void)ImmDisableIME(0); return true; }; // 理由同 UiThread
		specs.push_back(std::move(spec));
	}
	REQUIRE(service.Start(std::move(specs)));

	RuntimeOptions options;
	options.root = ArtifactDirectory();
	options.windows = Host::WindowFunctions();
	std::vector<LoadRequest> requests(2);
	requests[0].id = MainPlugin;
	requests[0].builtin = &mainEntry;
	requests[1].id = FaultyPlugin;
	requests[1].builtin = &faultyEntry;
	for (auto& request : requests) request.directory = options.root / request.id;
	StartRuntime(options, requests);
	for (const auto& status : RuntimeSnapshot()) REQUIRE(status.state == RunState::Loaded);
	auto* const windows = mainPlugin.windows;
	auto* const faulty = faultyPlugin.windows;
	REQUIRE(windows);
	REQUIRE(faulty);

	UiThread ui(20);
	const HWND bar = service.Handle(WindowRole::Bar), canvas = service.Handle(WindowRole::Drawpad);
	IInkeysWindowAttachment* attachment = nullptr;
	std::uint32_t state = 0;

	Step("列出窗口");
	{
		IInkeysWindowList* list = nullptr;
		REQUIRE(windows->GetWindows(&list) == S_OK);
		std::uint32_t count = 0;
		REQUIRE(list->GetCount(&count) == S_OK);
		CHECK(count == 5);
		bool found = false;
		for (std::uint32_t index = 0; index < count; ++index)
		{
			InkeysWindowInfo info{};
			CHECK(list->GetAt(index, &info) == E_INVALIDARG); // 没有填 size
			info.size = sizeof(info);
			REQUIRE(list->GetAt(index, &info) == S_OK);
			CHECK(info.zOrder == index);
			if (std::wstring(info.id) != L"bar") continue;
			found = true;
			CHECK(info.hwnd == bar);
			CHECK(info.owner == canvas);
			CHECK((info.flags & INKEYS_WINDOW_VISIBLE) != 0);
			CHECK(std::wstring(info.title) == L"Plugin windows test");
		}
		CHECK(found);
		InkeysWindowInfo info{ sizeof(InkeysWindowInfo) };
		CHECK(list->GetAt(count, &info) == E_INVALIDARG);
		CHECK(list->Release() == 0);
		CHECK(windows->GetWindows(nullptr) == E_POINTER);
	}

	Step("参数与线程检查");
	CHECK(windows->Attach(ui.windows[0], nullptr, &attachment) == E_POINTER);
	CHECK(windows->Attach(ui.windows[0], INKEYS_WINDOW_ANCHOR_BAR, nullptr) == E_POINTER);
	CHECK(windows->Attach(ui.windows[0], L"nowhere", &attachment) == HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
	CHECK(windows->Attach(nullptr, INKEYS_WINDOW_ANCHOR_BAR, &attachment) == E_INVALIDARG);
	CHECK(windows->Attach(bar, INKEYS_WINDOW_ANCHOR_BAR, &attachment) == E_INVALIDARG);
	CHECK(windows->SetFreezeExcluded(bar, TRUE) == E_INVALIDARG);
	{
		// 任何一个插件的工作线程都不处理窗口消息，无论由谁来挂接。
		HWND onWorker = nullptr;
		OnWorker(MainPlugin, [&] { (void)ImmDisableIME(0); onWorker = CreatePopup(); });
		REQUIRE(onWorker);
		for (auto* const caller : { windows, faulty })
			CHECK(caller->Attach(onWorker, INKEYS_WINDOW_ANCHOR_BAR, &attachment) == HRESULT_FROM_WIN32(ERROR_INVALID_THREAD_ID));
		CHECK(windows->SetFreezeExcluded(onWorker, TRUE) == S_OK);
		CHECK(windows->SetFreezeExcluded(onWorker, FALSE) == S_OK);
		OnWorker(MainPlugin, [&] { (void)DestroyWindow(onWorker); });
	}
	CHECK(attachment == nullptr);

	Step("挂接、换点位、解除");
	REQUIRE(windows->Attach(ui.windows[0], INKEYS_WINDOW_ANCHOR_BAR, &attachment) == S_OK);
	CHECK(Owner(ui.windows[0]) == bar);
	CHECK(attachment->GetState(&state) == S_OK);
	CHECK(state == INKEYS_ATTACH_ACTIVE);
	{
		IInkeysWindowAttachment* again = nullptr;
		CHECK(windows->Attach(ui.windows[0], INKEYS_WINDOW_ANCHOR_BAR, &again) == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
		CHECK(again == nullptr);
	}
	CHECK(attachment->SetAnchor(L"nowhere") == HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
	CHECK(attachment->SetAnchor(INKEYS_WINDOW_ANCHOR_CANVAS) == S_OK);
	CHECK(Owner(ui.windows[0]) == canvas);
	CHECK(attachment->SetAnchor(INKEYS_WINDOW_ANCHOR_DRAWING) == S_OK);
	CHECK((attachment->GetState(&state) == S_OK && state == INKEYS_ATTACH_FREE));
	CHECK(attachment->Detach() == S_OK);
	CHECK(attachment->Detach() == S_FALSE);
	CHECK((attachment->GetState(&state) == S_OK && state == INKEYS_ATTACH_ENDED));
	CHECK(attachment->SetAnchor(INKEYS_WINDOW_ANCHOR_BAR) == InvalidState);
	CHECK(attachment->Release() == 0);
	REQUIRE(windows->Attach(ui.windows[0], INKEYS_WINDOW_ANCHOR_BAR, &attachment) == S_OK);
	CHECK(attachment->Release() == 0); // 最后一次 Release 等同 Detach
	CHECK(Owner(ui.windows[0]) == nullptr);

	Step("数量上限");
	std::vector<IInkeysWindowAttachment*> held;
	for (std::size_t index = 0; index < 16; ++index)
	{
		CAPTURE(index);
		REQUIRE(windows->Attach(ui.windows[index], INKEYS_WINDOW_ANCHOR_BAR, &attachment) == S_OK);
		held.push_back(attachment);
		REQUIRE(windows->SetFreezeExcluded(ui.windows[index], TRUE) == S_OK);
	}
	CHECK(windows->Attach(ui.windows[16], INKEYS_WINDOW_ANCHOR_BAR, &attachment) == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA));
	CHECK(windows->SetFreezeExcluded(ui.windows[16], TRUE) == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA));

	Step("另一个插件出错停用");
	const HWND faultyWindow = ui.windows[17];
	IInkeysWindowAttachment* faultyAttachment = nullptr;
	REQUIRE(faulty->Attach(faultyWindow, INKEYS_WINDOW_ANCHOR_CANVAS, &faultyAttachment) == S_OK);
	REQUIRE(faulty->SetFreezeExcluded(faultyWindow, TRUE) == S_OK);
	CHECK(service.FreezeExcludedWindows().size() == 17);
	REQUIRE(PostEvent(FaultyPlugin, [] { throw 1; }));
	CHECK(WaitUntil("出错的插件被收回", [&] { return Owner(faultyWindow) == nullptr && service.FreezeExcludedWindows().size() == 16; }));
	CHECK((IsWindow(faultyWindow) && IsWindowVisible(faultyWindow)));
	CHECK(faultyAttachment->GetState(&state) == InvalidState);
	CHECK(faultyAttachment->Detach() == InvalidState);
	CHECK(faulty->Attach(faultyWindow, INKEYS_WINDOW_ANCHOR_BAR, &attachment) == InvalidState);
	CHECK(faulty->SetFreezeExcluded(faultyWindow, TRUE) == InvalidState);
	(void)faultyAttachment->Release();
	CHECK(Owner(ui.windows[0]) == bar);

	Step("宿主退出：先解除，再通知插件");
	std::atomic<int> attachedAtShutdown = -1;
	std::atomic<HRESULT> attachAtShutdown = S_OK;
	mainPlugin.onShutdown = [&]
	{
		int attached = 0;
		for (std::size_t index = 0; index < 16; ++index) if (Owner(ui.windows[index])) ++attached;
		attachedAtShutdown = attached;
		IInkeysWindowAttachment* late = nullptr;
		attachAtShutdown = windows->Attach(ui.windows[18], INKEYS_WINDOW_ANCHOR_BAR, &late);
	};
	ShutdownRuntime(3000);
	CHECK(attachedAtShutdown == 0);
	CHECK(attachAtShutdown == InvalidState);
	CHECK(service.FreezeExcludedWindows().empty());
	for (std::size_t index = 0; index < 16; ++index) CHECK(IsWindow(ui.windows[index]));
	CHECK(held[0]->Detach() == E_ABORT);
	CHECK(windows->Attach(ui.windows[0], INKEYS_WINDOW_ANCHOR_BAR, &attachment) == E_ABORT);
	for (auto* const item : held) (void)item->Release();
	service.StopAndJoin();
}
