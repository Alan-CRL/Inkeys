#include <windows.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")

#include "../support/Fixture.h"
#include "../../Inkeys/Inkeys/Window/Window.External.h"

#include <array>
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

import Inkeys.Window;

using namespace Inkeys::Testing;
using namespace Inkeys::Window;

// 插件窗口挂接与定格排除（任务 01-01-plugin2-a-windows）。
namespace
{
	[[nodiscard]] HWND Fake(std::uintptr_t value) { return reinterpret_cast<HWND>(value); }

	// 用表格代替真实窗口，验证登记表自己的规则。
	struct FakeWindows
	{
		struct Item { std::uintptr_t tag = 0; HWND owner = nullptr; DWORD thread = 1; bool topmost = false, foreign = false; };
		std::map<HWND, Item> items;
		std::uintptr_t nextTag = 0;
		int splits = 0;
		DWORD splitError = 0;
		bool layered = false; // 模拟超级置顶：置顶与普通窗口在不同的系统窗口层，跨层改挂报 87
	};
	struct FakeOps
	{
		std::shared_ptr<FakeWindows> windows = std::make_shared<FakeWindows>();
		[[nodiscard]] std::uintptr_t Tag(HWND hwnd) const
		{
			const auto item = windows->items.find(hwnd);
			return item == windows->items.end() ? 0 : item->second.tag;
		}
		[[nodiscard]] std::uintptr_t EnsureTag(HWND hwnd)
		{
			const auto item = windows->items.find(hwnd);
			if (item == windows->items.end() || item->second.foreign) return 0;
			if (!item->second.tag) item->second.tag = ++windows->nextTag;
			return item->second.tag;
		}
		[[nodiscard]] DWORD Thread(HWND hwnd) const { return windows->items.contains(hwnd) ? windows->items[hwnd].thread : 0; }
		[[nodiscard]] HWND Owner(HWND hwnd) const { return windows->items.contains(hwnd) ? windows->items[hwnd].owner : nullptr; }
		[[nodiscard]] bool Topmost(HWND hwnd) const { return windows->items.contains(hwnd) && windows->items[hwnd].topmost; }
		[[nodiscard]] DWORD SetOwner(HWND hwnd, HWND owner)
		{
			if (!windows->items.contains(hwnd) || (owner && !windows->items.contains(owner))) return ERROR_INVALID_WINDOW_HANDLE;
			if (owner && windows->layered && windows->items[hwnd].topmost != windows->items[owner].topmost) return ERROR_INVALID_PARAMETER;
			windows->items[hwnd].owner = owner;
			return ERROR_SUCCESS;
		}
		[[nodiscard]] DWORD SplitInput(HWND, HWND) { ++windows->splits; return windows->splitError; }
	};

	// 模拟插件自己的界面线程：创建窗口、处理消息，也能按要求停住。
	class PluginThread
	{
	public:
		PluginThread()
		{
			std::promise<DWORD> ready;
			auto id = ready.get_future();
			thread_ = std::thread([this, desktop = GetThreadDesktop(GetCurrentThreadId()), &ready]
			{
				(void)SetThreadDesktop(desktop);
				// 隐藏桌面上系统加载输入法偶尔会永久卡住，与被测内容无关。
				(void)ImmDisableIME(0);
				MSG message{};
				(void)PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
				ready.set_value(GetCurrentThreadId());
				while (GetMessageW(&message, nullptr, 0, 0) > 0)
				{
					if (!message.hwnd && message.message == WM_APP)
					{
						const std::unique_ptr<std::function<void()>> work(reinterpret_cast<std::function<void()>*>(message.lParam));
						(*work)();
					}
					else DispatchMessageW(&message);
				}
			});
			id_ = id.get();
		}
		~PluginThread()
		{
			Resume();
			(void)PostThreadMessageW(id_, WM_QUIT, 0, 0);
			thread_.join();
		}
		void Post(std::function<void()> work)
		{
			(void)PostThreadMessageW(id_, WM_APP, 0, reinterpret_cast<LPARAM>(new std::function<void()>(std::move(work))));
		}
		void Run(std::function<void()> work)
		{
			std::promise<void> done;
			Post([&] { work(); done.set_value(); });
			done.get_future().get();
		}
		[[nodiscard]] HWND Create(DWORD exStyle = 0, HWND owner = nullptr)
		{
			HWND hwnd = nullptr;
			Run([&] { hwnd = CreateWindowExW(exStyle, L"Static", L"plugin window", WS_POPUP | WS_VISIBLE,
				40, 40, 80, 60, owner, nullptr, GetModuleHandleW(nullptr), nullptr); });
			return hwnd;
		}
		void Destroy(HWND hwnd) { Run([hwnd] { (void)DestroyWindow(hwnd); }); }
		void Stall()
		{
			std::promise<void> entered;
			release_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
			Post([&entered, release = release_] { entered.set_value(); (void)WaitForSingleObject(release, 20000); });
			entered.get_future().get();
		}
		void Resume()
		{
			if (!release_) return;
			(void)SetEvent(release_);
			Run([] {}); // 停住的那次调用返回之后才能关句柄
			(void)CloseHandle(release_);
			release_ = nullptr;
		}

	private:
		std::thread thread_;
		DWORD id_ = 0;
		HANDLE release_ = nullptr;
	};

	[[nodiscard]] bool Topmost(HWND hwnd) { return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }
	[[nodiscard]] HWND Owner(HWND hwnd) { return GetWindow(hwnd, GW_OWNER); }
	// left 是否在 right 之上。
	[[nodiscard]] bool Above(HWND left, HWND right)
	{
		struct Search { HWND left, right, first; } search{ left, right, nullptr };
		(void)EnumWindows([](HWND hwnd, LPARAM parameter) -> BOOL
			{
				auto& state = *reinterpret_cast<Search*>(parameter);
				if (hwnd != state.left && hwnd != state.right) return TRUE;
				state.first = hwnd;
				return FALSE;
			}, reinterpret_cast<LPARAM>(&search));
		return search.first == left;
	}

	struct Overlay
	{
		Service service;
		Overlay()
		{
			std::vector<WindowSpec> specs;
			for (const auto role : { WindowRole::MagnifierHost, WindowRole::DrawpadPresentation, WindowRole::Drawpad,
				WindowRole::PptBottomLeft, WindowRole::PptBottomRight, WindowRole::Bar, WindowRole::Setting, WindowRole::Whiteboard })
				specs.push_back(Spec(role));
			REQUIRE(service.Start(std::move(specs)));
			REQUIRE(service.RequestTopmostRefresh(RootRaiseTrigger::Startup));
		}
		[[nodiscard]] static WindowSpec Spec(WindowRole role)
		{
			WindowSpec spec;
			spec.role = role;
			spec.className = L"Inkeys.ExternalWindow.Tests." + std::to_wstring(static_cast<unsigned>(role));
			spec.title = L"External window test";
			spec.width = 120;
			spec.height = 80;
			spec.visible = role != WindowRole::Setting && role != WindowRole::Whiteboard;
			// 白板显示时窗口线程首次激活，会加载整套文字输入组件；冷启动时能超过 1.5 秒的命令时限。
			spec.beforeCreate = [] { (void)ImmDisableIME(0); return true; };
			return spec;
		}
		[[nodiscard]] bool Committed(const CommandReceipt& receipt)
		{
			return WaitUntil("窗口命令完成", [&]
				{ return receipt.Phase() != CommandPhase::Queued && receipt.Phase() != CommandPhase::Executing; })
				&& receipt.Phase() == CommandPhase::Committed;
		}
		[[nodiscard]] std::uint64_t Attach(HWND hwnd, ExternalAnchor anchor, std::string_view plugin = "test.plugin")
		{
			std::uint64_t token = 0;
			REQUIRE(service.AttachExternalWindow(plugin, hwnd, anchor, token) == ExternalResult::Ok);
			REQUIRE(token != 0);
			return token;
		}
		[[nodiscard]] std::uint64_t Generation(WindowRole role) { return service.WindowGeneration(role); }
	};
}

TEST_CASE("external-window-registry", "[pure][platform][window-service][plugin]")
{
	FakeOps ops;
	auto& items = ops.windows->items;
	const HWND bar = Fake(1), canvas = Fake(2), whiteboard = Fake(3), first = Fake(10), second = Fake(11), parent = Fake(20);
	for (const HWND hwnd : { bar, canvas, whiteboard, first, second, parent }) items[hwnd] = {};
	Detail::ExternalWindowRegistry<FakeOps> registry(ops);
	std::uint64_t token = 0;
	// 换层请求提交之后先放着，执行时才生效，用来模拟迟到的请求。
	std::vector<Detail::ExternalLayerRequest> queue;
	const auto submit = [&] { (void)registry.Refresh(); auto taken = registry.TakeLayerRequests(); queue.insert(queue.end(), taken.begin(), taken.end()); return taken.size(); };
	const auto execute = [&] { for (const auto& request : std::exchange(queue, {})) items[request.hwnd].topmost = request.topmost; (void)registry.Refresh(); };
	// 维护直到没有待办。
	const auto finish = [&] { for (int round = 0; round < 8; ++round) { (void)submit(); execute(); } };
	// 模拟窗口线程的一次排位。
	const auto place = [&](const Detail::ExternalEntryView& view, bool topmost)
	{
		const auto serial = registry.BeginPlace(view);
		if (!serial) return false;
		items[view.hwnd].topmost = topmost;
		return registry.EndPlace(serial, view, true);
	};

	SECTION("目标建好之前等待，建好后自动挂上，销毁前自动解除")
	{
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(registry.State(token) == ExternalState::Suspended);
		registry.PublishBar(bar);
		CHECK(items[first].owner == bar);
		CHECK(registry.State(token) == ExternalState::Active);
		registry.Retire(bar);
		CHECK(items[first].owner == nullptr);
		CHECK(registry.State(token) == ExternalState::Suspended);
		items[Fake(4)] = {};
		registry.PublishBar(Fake(4));
		CHECK(items[first].owner == Fake(4));
	}
	SECTION("每次挂上都拆开输入队列，没有变化时不重复")
	{
		const auto splits = [&] { return std::exchange(ops.windows->splits, 0); };
		registry.PublishBar(bar);
		items[second].owner = bar; // 插件事先自己挂到了主栏上
		std::uint64_t other = 0;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(splits() == 1);
		REQUIRE(registry.Attach("p", second, ExternalAnchor::Bar, other) == ExternalResult::Ok);
		CHECK(splits() == 1);
		(void)registry.Refresh();
		CHECK(splits() == 0);
		(void)registry.SetResponsive(token, false);
		CHECK(splits() == 0);
		(void)registry.SetResponsive(token, true);
		CHECK(splits() == 1);
		items[first].owner = parent; // 归属被外部改过，重新挂好时也要拆
		(void)registry.Refresh();
		CHECK(splits() == 1);
		registry.Retire(bar);
		CHECK(splits() == 0);
		items[Fake(4)] = {};
		ops.windows->splitError = 5;
		registry.PublishBar(Fake(4));
		CHECK(splits() == 2);
		// 拆不开不影响挂接，错误码只交出一次。
		CHECK(registry.State(token) == ExternalState::Active);
		CHECK(registry.TakeSplitError() == 5);
		CHECK(registry.TakeSplitError() == 0);
	}
	SECTION("绘制点位只跟随设置窗口的实际 owner")
	{
		registry.PublishCanvas(canvas);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Drawing, token) == ExternalResult::Ok);
		CHECK(registry.State(token) == ExternalState::Free);
		for (const HWND owner : { canvas, whiteboard })
		{
			registry.PublishSettingOwner(owner);
			CHECK(items[first].owner == owner);
			CHECK(registry.State(token) == ExternalState::Active);
		}
		const auto views = registry.Refresh();
		REQUIRE(views.size() == 1);
		CHECK_FALSE(views[0].inOverlay);
		registry.PublishSettingOwner(nullptr);
		CHECK(items[first].owner == nullptr);
		CHECK(registry.State(token) == ExternalState::Free);
	}
	SECTION("解除后恢复原来的 owner 与置顶标志")
	{
		registry.PublishBar(bar);
		items[first].owner = parent;
		items[second].topmost = true;
		std::uint64_t other = 0;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		REQUIRE(registry.Attach("p", second, ExternalAnchor::Bar, other) == ExternalResult::Ok);
		for (const auto& view : registry.Refresh()) CHECK(place(view, true));
		CHECK(registry.Detach(token));
		CHECK(items[first].owner == parent); // 归属当场恢复
		CHECK(registry.State(token) == ExternalState::Ended);
		CHECK_FALSE(registry.Detach(token));
		registry.DetachPlugin("p");
		CHECK(submit() == 1); // 第二个本来就是置顶，现在也是，不用动
		execute();
		CHECK_FALSE(items[first].topmost);
		CHECK(items[second].topmost);
		CHECK(registry.Empty());
	}
	SECTION("原本置顶、挂接期间被取消置顶的窗口，解除后恢复置顶")
	{
		items[first].topmost = true;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Drawing, token) == ExternalResult::Ok);
		CHECK(place(registry.Refresh().front(), false));
		CHECK(registry.Detach(token));
		finish();
		CHECK(items[first].topmost);
		CHECK(registry.Empty());
	}
	SECTION("原 owner 已经销毁或句柄已给了别的窗口时，退到没有 owner")
	{
		const bool reused = GENERATE(false, true);
		CAPTURE(reused);
		registry.PublishBar(bar);
		items[first].owner = parent;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		if (reused) items[parent] = {};
		else items.erase(parent);
		CHECK(registry.Detach(token));
		CHECK(items[first].owner == nullptr);
		CHECK(registry.Empty());
	}
	SECTION("插件事先自己挂在即将销毁的 Inkeys 窗口上，解除时不会挂回去")
	{
		registry.PublishBar(bar);
		items[first].owner = whiteboard;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		SECTION("先销毁")
		{
			registry.Retire(whiteboard);
			CHECK(registry.Detach(token));
		}
		SECTION("先解除：归属已经挂回、置顶还没恢复时销毁")
		{
			CHECK(place(registry.Refresh().front(), true));
			CHECK(registry.Detach(token));
			REQUIRE(items[first].owner == whiteboard);
			registry.Retire(whiteboard);
			CHECK(items[first].owner == nullptr);
			finish();
			CHECK_FALSE(items[first].topmost);
		}
		CHECK(items[first].owner == nullptr);
	}
	SECTION("原 owner 打不上标记（例如属于别的进程）：不挂回，免得挂到别的窗口上")
	{
		registry.PublishBar(bar);
		items[parent].foreign = true;
		items[first].owner = parent;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(registry.Detach(token));
		CHECK(items[first].owner == nullptr);
		CHECK(registry.Empty());
	}
	SECTION("没有挂上过的窗口，解除时不动它的置顶标志")
	{
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		items[first].topmost = true; // 插件自己改的
		CHECK(registry.Detach(token));
		CHECK(submit() == 0);
		CHECK(registry.Empty());
	}
	SECTION("插件停止后不再接受它的挂接，正在进行中的调用也一样；别的插件不受影响")
	{
		registry.PublishBar(bar);
		registry.DetachPlugin("p"); // 插件的另一条线程此时刚通过外层检查，正要登记
		CHECK(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Stopped);
		CHECK(items[first].owner == nullptr);
		CHECK(registry.Attach("q", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
	}
	SECTION("无响应时解除，恢复后挂回，状态只在变化时报告")
	{
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK_FALSE(registry.SetResponsive(token, true));
		CHECK(registry.SetResponsive(token, false));
		CHECK_FALSE(registry.SetResponsive(token, false));
		CHECK(items[first].owner == nullptr);
		CHECK(registry.State(token) == ExternalState::Suspended);
		CHECK(registry.SetResponsive(token, true));
		CHECK(items[first].owner == bar);
	}
	SECTION("句柄被系统重新分配后不会碰到新窗口")
	{
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		REQUIRE(registry.SetFreezeExcluded("p", first, true) == ExternalResult::Ok);
		items[first] = { .tag = 0, .owner = parent, .topmost = true };
		CHECK(registry.State(token) == ExternalState::Ended);
		registry.Retire(bar);
		CHECK_FALSE(registry.Detach(token));
		CHECK(items[first].owner == parent);
		CHECK(registry.FreezeWindows().empty());
	}
	SECTION("归属被外部改动后重新挂好，层级要重新整理")
	{
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK_FALSE(registry.Refresh().front().settled);
		CHECK(place(registry.Refresh().front(), true));
		CHECK(registry.Refresh().front().settled);
		items[first].owner = parent;
		CHECK(registry.Refresh().front().owner == bar);
		CHECK(items[first].owner == bar);
		registry.PublishCanvas(canvas);
		REQUIRE(registry.SetAnchor(token, ExternalAnchor::Canvas) == ExternalResult::Ok);
		CHECK_FALSE(registry.Refresh().front().settled);
	}
	SECTION("重复挂接与数量上限；上限按插件计算，已销毁的不占名额")
	{
		std::uint64_t last = 0;
		for (std::uintptr_t index = 0; index < Detail::ExternalWindowLimit; ++index)
		{
			items[Fake(100 + index)] = {};
			REQUIRE(registry.Attach("p", Fake(100 + index), ExternalAnchor::Bar, last) == ExternalResult::Ok);
			REQUIRE(registry.SetFreezeExcluded("p", Fake(100 + index), true) == ExternalResult::Ok);
		}
		CHECK(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::LimitReached);
		CHECK(registry.SetFreezeExcluded("p", first, true) == ExternalResult::LimitReached);
		CHECK(registry.Attach("q", Fake(100), ExternalAnchor::Bar, token) == ExternalResult::AlreadyAttached);
		CHECK(registry.Attach("q", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		items.erase(Fake(100));
		CHECK(registry.Attach("p", second, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(registry.SetFreezeExcluded("p", second, true) == ExternalResult::Ok);
	}
	SECTION("排位期间换了点位：旧的结果不算数，即使归属没变")
	{
		// 画布与绘制点位在绘制时都挂在画布上，只看归属分不出新旧。
		registry.PublishCanvas(canvas);
		registry.PublishSettingOwner(canvas);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Canvas, token) == ExternalResult::Ok);
		const auto view = registry.Refresh().front();
		const auto serial = registry.BeginPlace(view);
		REQUIRE(serial);
		REQUIRE(registry.SetAnchor(token, ExternalAnchor::Drawing) == ExternalResult::Ok);
		CHECK_FALSE(registry.EndPlace(serial, view, true));
		CHECK_FALSE(registry.Refresh().front().settled);
		CHECK_FALSE(registry.BeginPlace(view)); // 迟到的旧快照也不能再开始
		CHECK(place(registry.Refresh().front(), true));
		// 换走又换回来，同样要重排。
		const auto again = registry.Refresh().front();
		for (const auto anchor : { ExternalAnchor::Canvas, ExternalAnchor::Drawing })
			REQUIRE(registry.SetAnchor(token, anchor) == ExternalResult::Ok);
		CHECK_FALSE(registry.BeginPlace(again));
		CHECK_FALSE(registry.Refresh().front().settled);
	}
	SECTION("排位期间解除：排完才恢复，不会留在置顶层")
	{
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		const auto view = registry.Refresh().front();
		const auto serial = registry.BeginPlace(view);
		REQUIRE(serial);
		CHECK(registry.Detach(token));
		CHECK(submit() == 0);
		CHECK_FALSE(registry.Empty());
		SECTION("之后没有再挂")
		{
			items[first].topmost = true; // 旧的排位这时才落下
			CHECK_FALSE(registry.EndPlace(serial, view, true));
			finish();
			CHECK_FALSE(items[first].topmost);
			CHECK(registry.Empty());
		}
		SECTION("之后又挂上：由新的登记重新排")
		{
			REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
			items[first].topmost = true;
			CHECK_FALSE(registry.EndPlace(serial, view, true));
			CHECK_FALSE(registry.Refresh().front().settled);
			CHECK(registry.Detach(token));
			finish();
			CHECK_FALSE(items[first].topmost);
		}
	}
	SECTION("排位期间停止服务：旧的排位落下之后仍会恢复")
	{
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		const auto view = registry.Refresh().front();
		const auto serial = registry.BeginPlace(view);
		REQUIRE(serial);
		registry.Close();
		CHECK(items[first].owner == nullptr);
		CHECK_FALSE(registry.BeginPlace(view));
		CHECK(registry.Attach("q", second, ExternalAnchor::Bar, token) == ExternalResult::Stopped);
		CHECK(registry.Restoring());
		items[first].topmost = true;
		CHECK_FALSE(registry.EndPlace(serial, view, true));
		finish();
		CHECK_FALSE(items[first].topmost);
		CHECK(registry.Empty());
		registry.Reset(); // 服务可以重新启动
		CHECK(registry.Attach("q", second, ExternalAnchor::Bar, token) == ExternalResult::Ok);
	}
	SECTION("维护线程被别的窗口占住很久才轮到：恢复请求照样提交")
	{
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(place(registry.Refresh().front(), true));
		CHECK(registry.Detach(token));
		Sleep(2100);
		CHECK(submit() == 1);
		execute();
		CHECK_FALSE(items[first].topmost);
		CHECK(registry.Empty());
	}
	SECTION("解除后立即重新挂上：仍记得最初的置顶状态")
	{
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(place(registry.Refresh().front(), true));
		CHECK(registry.Detach(token));
		CHECK(submit() == 1); // 取消置顶的请求已提交，还没执行
		const auto old = token;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(registry.State(old) == ExternalState::Ended);
		CHECK_FALSE(registry.BeginPlace(registry.Refresh().front())); // 请求没执行完不排位
		execute();
		CHECK(items[first].owner == bar);
		CHECK(place(registry.Refresh().front(), true));
		CHECK(registry.Detach(token));
		finish();
		CHECK_FALSE(items[first].topmost);
		CHECK(registry.Empty());
	}
	SECTION("跨层：先换层再挂上，期间算暂时解除，不重复请求")
	{
		ops.windows->layered = true;
		items[bar].topmost = true;
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(registry.State(token) == ExternalState::Suspended);
		CHECK(registry.Pending());
		CHECK(registry.Refresh().front().waiting);
		CHECK(submit() == 1);
		CHECK(submit() == 0);
		CHECK(registry.Refresh().front().waiting);
		execute();
		CHECK(items[first].owner == bar);
		CHECK_FALSE(registry.Refresh().front().waiting);
		CHECK(registry.State(token) == ExternalState::Active);
		CHECK_FALSE(registry.Pending());
		CHECK(registry.TakeLinkReports().empty()); // 很快就挂上了，不算失败
	}
	SECTION("跨层：画布与白板之间来回切换，任何时候都不留在旧目标上")
	{
		ops.windows->layered = true;
		items[canvas].topmost = true;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Drawing, token) == ExternalResult::Ok);
		for (const HWND owner : { canvas, whiteboard, canvas })
		{
			registry.PublishSettingOwner(owner);
			CHECK(items[first].owner == nullptr);
			CHECK(registry.State(token) == ExternalState::Suspended);
			finish();
			CHECK(items[first].owner == owner);
			CHECK(items[first].topmost == items[owner].topmost);
		}
	}
	SECTION("跨层：请求还没执行场景又变了，迟到的请求不会留下错误的层")
	{
		ops.windows->layered = true;
		items[canvas].topmost = true;
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Drawing, token) == ExternalResult::Ok);
		registry.PublishSettingOwner(canvas);
		CHECK(submit() == 1);
		SECTION("变成白板")
		{
			registry.PublishSettingOwner(whiteboard);
			CHECK(registry.State(token) == ExternalState::Suspended); // 同层也先等请求执行完
			execute();
			finish();
			CHECK(items[first].owner == whiteboard);
			CHECK_FALSE(items[first].topmost);
		}
		SECTION("变成选择状态")
		{
			registry.PublishSettingOwner(nullptr);
			CHECK(registry.Refresh().front().waiting);
			execute();
			const auto view = registry.Refresh().front();
			CHECK_FALSE((view.waiting || view.settled)); // 接下来按普通窗口排位
			CHECK(place(view, false));
			CHECK(registry.State(token) == ExternalState::Free);
		}
		SECTION("解除：等没等过一秒，都紧接着提交最初的方向")
		{
			if (GENERATE(false, true)) Sleep(1100);
			CHECK(registry.Detach(token));
			CHECK_FALSE(items[first].topmost); // 迟到的请求还没执行，看上去已经是原状
			CHECK(submit() == 1);
			(void)registry.Refresh();
			CHECK_FALSE(registry.Restoring()); // 读回相符，但登记多留一会儿
			CHECK_FALSE(registry.Empty());
			execute(); // 两个请求按先后执行
			CHECK_FALSE(items[first].topmost);
			Sleep(2100);
			(void)registry.Refresh();
			CHECK(registry.Empty());
		}
		SECTION("解除后马上又挂上：迟到的请求不会被当成最初的状态")
		{
			CHECK(registry.Detach(token));
			CHECK(submit() == 1);
			items[first].topmost = true; // 第一个请求执行了，第二个还没有
			queue.erase(queue.begin());
			REQUIRE(registry.Attach("p", first, ExternalAnchor::Drawing, token) == ExternalResult::Ok);
			finish();
			CHECK(items[first].owner == canvas);
			CHECK(registry.Detach(token));
			finish();
			CHECK_FALSE(items[first].topmost);
		}
		SECTION("停止服务")
		{
			registry.Close();
			finish();
			CHECK_FALSE(items[first].topmost);
			CHECK_FALSE(registry.Restoring());
		}
	}
	SECTION("跨层：解除后换回原来的层，再把原 owner 挂回去")
	{
		ops.windows->layered = true;
		items[bar].topmost = true;
		items[first].owner = parent;
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		finish();
		REQUIRE(items[first].owner == bar);
		CHECK(registry.Detach(token));
		CHECK(items[first].owner == nullptr); // 当场离开 Inkeys 的窗口
		CHECK(registry.State(token) == ExternalState::Ended);
		CHECK(registry.Refresh().empty());
		CHECK(registry.Pending());
		finish();
		CHECK(items[first].owner == parent);
		CHECK_FALSE(items[first].topmost);
		CHECK(registry.Empty());
	}
	SECTION("停住的窗口不算超时，恢复响应后才重新计时")
	{
		ops.windows->layered = true;
		items[bar].topmost = true;
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(submit() == 1);
		CHECK(registry.SetResponsive(token, false));
		CHECK_FALSE(registry.Pending()); // 停住期间不频繁检查
		Sleep(1100);
		CHECK(submit() == 0);
		CHECK(registry.SetResponsive(token, true));
		CHECK(submit() == 0); // 旧请求即将执行，不再重复
		execute();
		CHECK(items[first].owner == bar);
	}
	SECTION("一直挂不上：过一秒报告一次并重新请求，恢复时再报告一次")
	{
		ops.windows->layered = true;
		items[bar].topmost = true;
		registry.PublishBar(bar);
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(submit() == 1);
		CHECK(registry.Pending());
		Sleep(1100); // 请求一直没有执行
		CHECK(submit() == 1);
		CHECK(submit() == 0);
		CHECK_FALSE(registry.Pending()); // 重新提交之后也不再频繁检查
		auto reports = registry.TakeLinkReports();
		REQUIRE(reports.size() == 1);
		CHECK((reports[0].hwnd == first && reports[0].error == ERROR_INVALID_PARAMETER));
		execute();
		reports = registry.TakeLinkReports();
		REQUIRE(reports.size() == 1);
		CHECK(reports[0].error == 0);
	}
	SECTION("定格排除与挂接互不影响，任意一个插件登记即排除")
	{
		REQUIRE(registry.Attach("p", first, ExternalAnchor::Bar, token) == ExternalResult::Ok);
		CHECK(registry.FreezeWindows().empty());
		CHECK(registry.SetFreezeExcluded("p", second, true) == ExternalResult::Ok);
		CHECK(registry.SetFreezeExcluded("p", second, true) == ExternalResult::Ok);
		CHECK(registry.SetFreezeExcluded("q", second, true) == ExternalResult::Ok);
		registry.RemoveFreezePlugin("p");
		CHECK(registry.FreezeWindows() == std::vector<HWND>{ second });
		CHECK(registry.SetFreezeExcluded("q", second, false) == ExternalResult::Ok);
		CHECK(registry.SetFreezeExcluded("q", second, false) == ExternalResult::Ok);
		CHECK(registry.FreezeWindows().empty());
		CHECK(registry.State(token) == ExternalState::Suspended);
	}
}

TEST_CASE("external-window-list", "[window][platform][window-service][plugin]")
{
	Overlay overlay;
	auto& service = overlay.service;
	const auto windows = service.ManagedWindows();
	std::map<std::wstring, ManagedWindowInfo> named;
	for (const auto& window : windows) named[window.id] = window;
	// 白板窗口还没创建，不出现在列表里。
	CHECK(named.size() == 7);
	CHECK_FALSE(named.contains(L"whiteboard"));
	const std::array expected{ std::pair{ L"magnifier", WindowRole::MagnifierHost }, std::pair{ L"canvas.presentation", WindowRole::DrawpadPresentation },
		std::pair{ L"canvas", WindowRole::Drawpad }, std::pair{ L"pager.bottom.left", WindowRole::PptBottomLeft },
		std::pair{ L"pager.bottom.right", WindowRole::PptBottomRight }, std::pair{ L"bar", WindowRole::Bar }, std::pair{ L"settings", WindowRole::Setting } };
	for (const auto& [id, role] : expected)
	{
		CAPTURE(static_cast<unsigned>(role));
		REQUIRE(named.contains(id));
		const auto& window = named[id];
		RECT bounds{};
		(void)GetWindowRect(window.hwnd, &bounds);
		CHECK(window.hwnd == service.Handle(role));
		CHECK(window.owner == Owner(window.hwnd));
		CHECK(EqualRect(&window.bounds, &bounds));
		CHECK(window.visible == (IsWindowVisible(window.hwnd) != FALSE));
		CHECK(window.topmost == Topmost(window.hwnd));
		CHECK_FALSE(window.minimized);
		CHECK(window.title == L"External window test");
	}
	for (std::size_t index = 0; index < windows.size(); ++index)
	{
		CHECK(windows[index].zOrder == index);
		if (index) CHECK(Above(windows[index - 1].hwnd, windows[index].hwnd));
	}
}

TEST_CASE("external-window-fixed-anchors", "[window][platform][window-service][plugin]")
{
	Overlay overlay;
	auto& service = overlay.service;
	PluginThread plugin;
	const HWND window = plugin.Create();
	const HWND bar = service.Handle(WindowRole::Bar), canvas = service.Handle(WindowRole::Drawpad);

	SECTION("主栏：排在主栏之上并随覆盖层置顶，解除后复原")
	{
		const auto token = overlay.Attach(window, ExternalAnchor::Bar);
		CHECK(Owner(window) == bar);
		CHECK(service.ExternalWindowState(token) == ExternalState::Active);
		CHECK(WaitUntil("排到主栏之上", [&] { return Topmost(window) && Above(window, bar) && Above(bar, canvas); }));
		service.DetachExternalWindow(token);
		CHECK(Owner(window) == nullptr);
		CHECK(WaitUntil("取消置顶", [&] { return !Topmost(window); }));
		CHECK(service.ExternalWindowState(token) == ExternalState::Ended);
	}
	SECTION("画布：在画布之上、主栏之下")
	{
		const auto token = overlay.Attach(window, ExternalAnchor::Canvas);
		CHECK(Owner(window) == canvas);
		CHECK(WaitUntil("排到画布与主栏之间", [&] { return Topmost(window) && Above(window, canvas) && Above(bar, window); }));
		REQUIRE(service.SetExternalWindowAnchor(token, ExternalAnchor::Bar) == ExternalResult::Ok);
		CHECK(Owner(window) == bar);
		CHECK(WaitUntil("换到主栏之上", [&] { return Above(window, bar); }));
	}
	SECTION("已经置顶的窗口换点位，也要当场换到新位置")
	{
		// 用户点了插件窗口上的按钮：此时它是激活窗口，并且已经在置顶层里。
		const auto token = overlay.Attach(window, ExternalAnchor::Bar);
		REQUIRE(WaitUntil("先到位", [&] { return Topmost(window) && Above(window, bar); }));
		REQUIRE(service.SetSettingOwnedByDrawpad(true));
		const auto press = [&](ExternalAnchor anchor)
		{
			plugin.Run([&]
			{
				(void)SetActiveWindow(window);
				(void)SetWindowPos(window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
				REQUIRE(service.SetExternalWindowAnchor(token, anchor) == ExternalResult::Ok);
			});
		};
		for (int round = 0; round < 2; ++round)
		{
			CAPTURE(round);
			press(ExternalAnchor::Canvas);
			CHECK(WaitUntil("换到画布：落到主栏之下、画布之上", [&] { return Topmost(window) && Above(bar, window) && Above(window, canvas); }, std::chrono::seconds(1)));
			press(ExternalAnchor::Bar);
			CHECK(WaitUntil("换到主栏：回到主栏之上", [&] { return Topmost(window) && Above(window, bar); }, std::chrono::seconds(1)));
			press(ExternalAnchor::Canvas);
			CHECK(WaitUntil("再换到画布", [&] { return Above(bar, window) && Above(window, canvas); }, std::chrono::seconds(1)));
			press(ExternalAnchor::Canvas);
			CHECK(WaitUntil("对当前点位再按一次也重新排", [&] { return Above(bar, window) && Above(window, canvas); }, std::chrono::seconds(1)));
			// 换到“绘制”时与设置窗口一样排到最上面，归属虽然没变（都是画布）也要重新排。
			REQUIRE(service.SetExternalWindowAnchor(token, ExternalAnchor::Drawing) == ExternalResult::Ok);
			CHECK(WaitUntil("换到绘制：在主栏之上", [&] { return Topmost(window) && Above(window, bar); }, std::chrono::seconds(1)));
		}
	}
	SECTION("插件窗口处理得慢：抬根先完成、位置调整后到，最终次序仍然正确")
	{
		// 每次层级变化都拖 25 毫秒（低于无响应的时限），让异步的位置调整晚于同时进行的抬根。
		static std::atomic<WNDPROC> original{ nullptr };
		static std::atomic_int changes{ 0 };
		changes = 0;
		plugin.Run([&]
		{
			original = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));
			(void)SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(static_cast<WNDPROC>(
				[](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT
				{
					if (message == WM_WINDOWPOSCHANGING) { ++changes; Sleep(25); }
					return CallWindowProcW(original, hwnd, message, wParam, lParam);
				})));
		});
		const auto token = overlay.Attach(window, ExternalAnchor::Bar);
		REQUIRE(WaitUntil("先到位", [&] { return Topmost(window) && Above(window, bar); }));
		std::atomic_bool stop = false;
		std::thread raiser([&] { while (!stop) { (void)service.RequestTopmostRefreshAsync(RootRaiseTrigger::Periodic); Sleep(3); } });
		for (int round = 0; round < 6; ++round)
		{
			CAPTURE(round);
			// 连续快速切换，只看最后一次。
			const bool toCanvas = round % 2 == 0;
			for (const auto anchor : { ExternalAnchor::Canvas, ExternalAnchor::Bar, toCanvas ? ExternalAnchor::Canvas : ExternalAnchor::Bar })
				CHECK(service.SetExternalWindowAnchor(token, anchor) == ExternalResult::Ok);
			const auto correct = [&]
			{ return Topmost(window) && Above(window, canvas) && (toCanvas ? Above(bar, window) : Above(window, bar)); };
			CHECK(WaitUntil("到达最后一次指定的位置", correct, std::chrono::seconds(3)));
			for (int step = 0; step < 10; ++step) { Sleep(20); CHECK(correct()); } // 之后不再变回去
		}
		stop = true;
		raiser.join();
		// 停止外部抬根后应当完全静止，不会反复调整。
		Sleep(200);
		const int settled = changes;
		Sleep(1200);
		CHECK(changes == settled);
	}
	SECTION("掉出置顶层后自动补回")
	{
		(void)overlay.Attach(window, ExternalAnchor::Bar);
		REQUIRE(WaitUntil("先到位", [&] { return Topmost(window) && Above(window, bar); }));
		for (int round = 0; round < 3; ++round)
		{
			CAPTURE(round);
			// 中间夹一个普通窗口，再把插件窗口单独踢出置顶层。
			plugin.Run([&] { (void)SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER); });
			CHECK(WaitUntil("补回置顶", [&] { return Topmost(window) && Above(window, bar); }));
		}
	}
	SECTION("关闭覆盖层置顶时一起取消")
	{
		(void)overlay.Attach(window, ExternalAnchor::Bar);
		REQUIRE(WaitUntil("先到位", [&] { return Topmost(window); }));
		REQUIRE(service.SetOverlayTopmost(false));
		CHECK(WaitUntil("一起取消", [&] { return !Topmost(window) && Above(window, bar); }));
		REQUIRE(service.SetOverlayTopmost(true));
		CHECK(WaitUntil("一起恢复", [&] { return Topmost(window) && Above(window, bar); }));
	}
	SECTION("原本就置顶的窗口：绘制点位取消过它的置顶，解除后恢复")
	{
		const HWND topmost = plugin.Create(WS_EX_TOPMOST);
		const auto token = overlay.Attach(topmost, ExternalAnchor::Drawing);
		REQUIRE(WaitUntil("选择状态当普通窗口", [&] { return !Topmost(topmost); }));
		service.DetachExternalWindow(token);
		CHECK(WaitUntil("恢复置顶", [&] { return Topmost(topmost); }));
	}
	SECTION("在插件自己的窗口线程上挂接，窗口过程里又调用挂接接口，不会卡死")
	{
		// 测试进程没有 UIAccess，这里只覆盖同层；跨层由真机探测覆盖（任务 01-02-plugin2-window-layer-fixes）。
		static Service* current = nullptr;
		static std::uint64_t held = 0;
		static std::atomic<WNDPROC> original{ nullptr };
		static std::atomic_int reentered = 0;
		current = &service;
		reentered = 0;
		plugin.Run([&]
		{
			held = overlay.Attach(window, ExternalAnchor::Drawing);
			original = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(window, GWLP_WNDPROC));
			(void)SetWindowLongPtrW(window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(static_cast<WNDPROC>(
				[](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT
				{
					if (message == WM_WINDOWPOSCHANGING) { (void)current->ExternalWindowState(held); ++reentered; }
					return CallWindowProcW(original, hwnd, message, wParam, lParam);
				})));
			REQUIRE(service.SetExternalWindowAnchor(held, ExternalAnchor::Bar) == ExternalResult::Ok);
		});
		CHECK(WaitUntil("到位", [&] { return Topmost(window) && Above(window, bar); }));
		plugin.Run([&] { service.DetachExternalWindow(held); });
		CHECK(WaitUntil("恢复", [&] { return !Topmost(window) && !Owner(window); }));
		CHECK(reentered > 0);
	}
	SECTION("不合适的窗口被拒绝")
	{
		std::uint64_t token = 1;
		HWND child = nullptr, messageOnly = nullptr;
		plugin.Run([&]
		{
			child = CreateWindowExW(0, L"Static", L"", WS_CHILD, 0, 0, 1, 1, window, nullptr, nullptr, nullptr);
			messageOnly = CreateWindowExW(0, L"Static", L"", 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, nullptr, nullptr);
		});
		for (const HWND hwnd : { static_cast<HWND>(nullptr), reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x7FFFFFF0)), child, messageOnly, bar, GetDesktopWindow() })
		{
			CAPTURE(hwnd);
			CHECK(service.AttachExternalWindow("test.plugin", hwnd, ExternalAnchor::Bar, token) == ExternalResult::InvalidWindow);
			CHECK(token == 0);
			CHECK(service.SetFreezeExcluded("test.plugin", hwnd, true) == ExternalResult::InvalidWindow);
		}
		plugin.Destroy(messageOnly);
	}
	SECTION("插件自己销毁窗口后登记随之结束，覆盖层不受影响")
	{
		const auto token = overlay.Attach(window, ExternalAnchor::Bar);
		plugin.Destroy(window);
		CHECK(service.ExternalWindowState(token) == ExternalState::Ended);
		CHECK(service.RequestTopmostRefresh(RootRaiseTrigger::Periodic));
		CHECK((Topmost(bar) && Above(bar, canvas)));
	}
	SECTION("定格排除列表只含单独登记的窗口")
	{
		(void)overlay.Attach(window, ExternalAnchor::Bar);
		CHECK(service.FreezeExcludedWindows().empty());
		CHECK(service.SetFreezeExcluded("test.plugin", window, true) == ExternalResult::Ok);
		CHECK(service.FreezeExcludedWindows() == std::vector<HWND>{ window });
		service.RemoveFreezeExcluded("test.plugin");
		CHECK(service.FreezeExcludedWindows().empty());
	}
}

TEST_CASE("external-window-lifetime", "[window][platform][window-service][plugin]")
{
	Overlay overlay;
	auto& service = overlay.service;
	PluginThread plugin;
	const HWND window = plugin.Create();
	const auto token = overlay.Attach(window, ExternalAnchor::Bar);
	REQUIRE(WaitUntil("先到位", [&] { return Topmost(window); }));

	SECTION("主栏销毁前先解除，重建后自动挂回")
	{
		REQUIRE(service.Destroy(WindowRole::Bar));
		CHECK(IsWindow(window));
		CHECK(Owner(window) == nullptr);
		CHECK(service.ExternalWindowState(token) == ExternalState::Suspended);
		REQUIRE(service.Create(Overlay::Spec(WindowRole::Bar)));
		CHECK(Owner(window) == service.Handle(WindowRole::Bar));
		CHECK(service.ExternalWindowState(token) == ExternalState::Active);
		CHECK(WaitUntil("重新排到主栏之上", [&] { return Topmost(window) && Above(window, service.Handle(WindowRole::Bar)); }));
	}
	SECTION("窗口服务停止时全部解除，插件窗口还在")
	{
		service.StopAndJoin();
		CHECK(IsWindow(window));
		CHECK(IsWindowVisible(window));
		CHECK(Owner(window) == nullptr);
		CHECK(service.ExternalWindowState(token) == ExternalState::Ended);
		CHECK(WaitUntil("取消置顶", [&] { return !Topmost(window); }));
	}
	SECTION("按插件解除，不影响别的插件")
	{
		const HWND other = plugin.Create();
		const auto otherToken = overlay.Attach(other, ExternalAnchor::Bar, "other.plugin");
		service.DetachExternalWindows("test.plugin");
		CHECK(Owner(window) == nullptr);
		CHECK(service.ExternalWindowState(token) == ExternalState::Ended);
		CHECK(service.ExternalWindowState(otherToken) == ExternalState::Active);
	}
	SECTION("插件窗口线程停住：窗口线程很快脱身，恢复后自动挂回")
	{
		plugin.Stall();
		const auto started = std::chrono::steady_clock::now();
		CHECK(service.RequestTopmostRefresh(RootRaiseTrigger::Periodic));
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
		CAPTURE(elapsed);
		CHECK(elapsed < 400); // 单次探测上限约 100 毫秒，其余是测试机的调度余量
		CHECK(Owner(window) == nullptr);
		CHECK(service.ExternalWindowState(token) == ExternalState::Suspended);
		plugin.Resume();
		CHECK(WaitUntil("恢复后挂回", [&] { return Owner(window) == service.Handle(WindowRole::Bar) && Topmost(window); }));
		CHECK(service.ExternalWindowState(token) == ExternalState::Active);
	}
	SECTION("插件窗口停住时，其他会动归属组的命令同样很快返回")
	{
		// 显示主栏、建白板窗口都不抬根，靠命令默认的保护脱身。
		const auto quick = [&](const char* name, const std::function<bool()>& command)
		{
			CAPTURE(name);
			REQUIRE(WaitUntil("已挂回", [&] { return Owner(window) != nullptr; }));
			plugin.Stall();
			const auto started = std::chrono::steady_clock::now();
			CHECK(command());
			CHECK(std::chrono::steady_clock::now() - started < std::chrono::milliseconds(400));
			plugin.Resume();
		};
		quick("show", [&] { return service.Show(WindowRole::Bar); });
		quick("create", [&] { return service.EnsureWhiteboardWindow().has_value(); });
		quick("destroy", [&] { return service.Destroy(WindowRole::PptBottomLeft); });
	}
	SECTION("没有任何刷新时，维护线程也会发现停住的窗口")
	{
		plugin.Stall();
		CHECK(WaitUntil("自动解除", [&] { return Owner(window) == nullptr; }, std::chrono::seconds(3)));
		// 停住期间解除、停止服务都不能等待插件。
		const auto started = std::chrono::steady_clock::now();
		service.DetachExternalWindow(token);
		service.StopAndJoin();
		CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(2));
	}
}

TEST_CASE("external-window-input-queue", "[window][platform][window-service][plugin]")
{
	Overlay overlay;
	auto& service = overlay.service;
	PluginThread plugin;
	const HWND window = plugin.Create(), sibling = plugin.Create();
	const DWORD pluginThread = GetWindowThreadProcessId(window, nullptr);
	const DWORD overlayThread = service.OwnerThreadId(WindowRole::Bar), settingThread = service.OwnerThreadId(WindowRole::Setting);
	// 能拆开说明原来连着。检查本身会把它拆开，所以每条路径之后各查一次。
	const auto shared = [](DWORD left, DWORD right) { return AttachThreadInput(left, right, FALSE) != FALSE; };
	{
		// 先确认这个检查有效：直接改 owner 时系统确实会连上。
		(void)SetWindowLongPtrW(window, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(service.Handle(WindowRole::Bar)));
		REQUIRE(shared(pluginThread, overlayThread));
		(void)SetWindowLongPtrW(window, GWLP_HWNDPARENT, 0);
	}
	const auto token = overlay.Attach(window, ExternalAnchor::Bar);
	CHECK_FALSE(shared(pluginThread, overlayThread));

	SECTION("换点位、解除后再挂、同线程的第二个窗口")
	{
		REQUIRE(service.SetExternalWindowAnchor(token, ExternalAnchor::Canvas) == ExternalResult::Ok);
		CHECK_FALSE(shared(pluginThread, overlayThread));
		const auto other = overlay.Attach(sibling, ExternalAnchor::Bar);
		CHECK_FALSE(shared(pluginThread, overlayThread));
		service.DetachExternalWindow(token);
		service.DetachExternalWindow(other);
		(void)overlay.Attach(window, ExternalAnchor::Bar);
		CHECK_FALSE(shared(pluginThread, overlayThread));
	}
	SECTION("恢复响应、主栏重建")
	{
		plugin.Stall();
		CHECK(WaitUntil("自动解除", [&] { return Owner(window) == nullptr; }, std::chrono::seconds(3)));
		plugin.Resume();
		CHECK(WaitUntil("自动挂回", [&] { return Owner(window) != nullptr; }));
		CHECK_FALSE(shared(pluginThread, overlayThread));
		REQUIRE(service.Destroy(WindowRole::Bar));
		REQUIRE(service.Create(Overlay::Spec(WindowRole::Bar)));
		CHECK(Owner(window) == service.Handle(WindowRole::Bar));
		CHECK_FALSE(shared(pluginThread, overlayThread));
	}
	SECTION("绘制点位切换时拆开，设置窗口原有的连接不动")
	{
		REQUIRE(service.SetExternalWindowAnchor(token, ExternalAnchor::Drawing) == ExternalResult::Ok);
		REQUIRE(service.SetSettingOwnedByDrawpad(true));
		CHECK(Owner(window) == service.Handle(WindowRole::Drawpad));
		CHECK_FALSE(shared(pluginThread, overlayThread));
		CHECK_FALSE(shared(pluginThread, settingThread));
		CHECK(shared(settingThread, overlayThread));
	}
	SECTION("焦点、激活与捕获不受影响")
	{
		service.DetachExternalWindow(token);
		const auto holds = [&]
		{
			bool result = false;
			plugin.Run([&] { result = GetFocus() == window && GetActiveWindow() == window && GetCapture() == window; });
			return result;
		};
		plugin.Run([&] { (void)SetActiveWindow(window); (void)SetFocus(window); (void)SetCapture(window); });
		REQUIRE(holds());
		const auto again = overlay.Attach(window, ExternalAnchor::Bar);
		CHECK(holds());
		REQUIRE(service.SetExternalWindowAnchor(again, ExternalAnchor::Canvas) == ExternalResult::Ok);
		CHECK(holds());
		service.DetachExternalWindow(again);
		CHECK(holds());
	}
}

TEST_CASE("external-window-drawing-anchor", "[window][platform][window-service][plugin]")
{
	Overlay overlay;
	auto& service = overlay.service;
	PluginThread plugin;
	const HWND window = plugin.Create(), fixed = plugin.Create();
	const HWND setting = service.Handle(WindowRole::Setting), canvas = service.Handle(WindowRole::Drawpad);
	const auto token = overlay.Attach(window, ExternalAnchor::Drawing);
	const auto fixedToken = overlay.Attach(fixed, ExternalAnchor::Bar);
	const auto follows = [&](bool topmost)
	{
		return WaitUntil("归属与置顶和设置窗口一致", [&]
			{ return Owner(window) == Owner(setting) && Topmost(window) == topmost && Topmost(setting) == topmost; });
	};

	Step("选择状态");
	CHECK(service.ExternalWindowState(token) == ExternalState::Free);
	CHECK(follows(false));

	Step("绘制状态");
	REQUIRE(service.SetSettingOwnedByDrawpad(true));
	CHECK(Owner(window) == canvas);
	CHECK(service.ExternalWindowState(token) == ExternalState::Active);
	CHECK(follows(true));
	CHECK(WaitUntil("排到画布之上", [&] { return Above(window, canvas); }));

	Step("回到选择状态");
	REQUIRE(service.SetSettingOwnedByDrawpad(false));
	CHECK(Owner(window) == nullptr);
	CHECK(follows(false));

	Step("进入白板");
	REQUIRE(service.SetSettingOwnedByDrawpad(true));
	const auto board = service.EnsureWhiteboardWindow();
	REQUIRE(board);
	const auto snapshot = std::make_shared<EnvironmentWindowSnapshot>();
	REQUIRE(overlay.Committed(service.RequestEnvironmentWindowSnapshot(snapshot)));
	REQUIRE(overlay.Committed(service.RequestWhiteboardTransition(*board, 1, WhiteboardTransitionAction::BeginShow)));
	REQUIRE(overlay.Committed(service.RequestDesktopGroupVisibility(snapshot, true)));
	REQUIRE(overlay.Committed(service.RequestWhiteboardTransition(*board, 1, WhiteboardTransitionAction::Apply)));
	REQUIRE(overlay.Committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, board->generation })));
	// 回执返回时归属必须已经改好，关闭白板依赖这一点。
	CHECK(Owner(window) == board->hwnd);
	REQUIRE(overlay.Committed(service.RequestWhiteboardTransition(*board, 1, WhiteboardTransitionAction::Commit)));
	CHECK(follows(false));
	CHECK(WaitUntil("排到白板之上", [&] { return Above(window, board->hwnd); }));

	Step("白板期间固定点位继续显示并置顶");
	const HWND bar = service.Handle(WindowRole::Bar);
	CHECK((IsWindowVisible(fixed) && Owner(fixed) == bar));
	plugin.Run([&] { (void)SetWindowPos(fixed, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER); });
	CHECK(WaitUntil("白板期间补回置顶", [&] { return Topmost(fixed) && Above(fixed, board->hwnd); }));
	for (const auto role : { WindowRole::MagnifierHost, WindowRole::DrawpadPresentation, WindowRole::Drawpad, WindowRole::Bar })
		CHECK_FALSE(IsWindowVisible(service.Handle(role)));

	Step("白板最小化：先改挂再最小化");
	REQUIRE(overlay.Committed(service.RequestWhiteboardTransition(*board, 2, WhiteboardTransitionAction::BeginMinimize)));
	REQUIRE(overlay.Committed(service.RequestSettingOwner({})));
	CHECK(Owner(window) == nullptr);
	REQUIRE(overlay.Committed(service.RequestWhiteboardTransition(*board, 2, WhiteboardTransitionAction::Apply)));
	REQUIRE(overlay.Committed(service.RequestDesktopGroupVisibility(snapshot, false)));
	REQUIRE(overlay.Committed(service.RequestWhiteboardTransition(*board, 2, WhiteboardTransitionAction::Commit)));
	CHECK((IsWindowVisible(window) && IsWindowVisible(fixed)));
	CHECK(WaitUntil("固定点位仍置顶", [&] { return Topmost(fixed) && Above(fixed, bar); }));

	Step("白板销毁不影响插件窗口");
	REQUIRE(service.DestroyWhiteboardWindow() == WhiteboardDestroyResult::Destroyed);
	CHECK((IsWindow(window) && IsWindow(fixed)));
	CHECK(service.ExternalWindowState(token) == ExternalState::Free);
	CHECK(service.ExternalWindowState(fixedToken) == ExternalState::Active);

	Step("设置窗口改挂失败时一起保持原样");
	CHECK_FALSE(overlay.Committed(service.RequestSettingOwner({ SettingOwnerTarget::Whiteboard, board->generation })));
	CHECK(Owner(window) == Owner(setting));
}
