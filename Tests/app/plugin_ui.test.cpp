// 插件界面服务（inkeys.ui、inkeys.state、inkeys.indicators）的运行时链路：真实的插件运行时，
// 插件用宿主内置插件的入口形式直接写在这里；界面一侧由用例自己充当执行者与发布者。
// 主栏一侧的真实点击与移动见 bar-bottom-dock-transition，中心与登记表的规则见 platform/plugin-ui-*。
#include <windows.h>

#include "../../Inkeys/Inkeys/Plugin/abi.h"
#include "../support/Fixture.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

import Inkeys.Plugin.Builtin;
import Inkeys.Plugin.Runtime;
import Inkeys.Plugin.UiCenter;
import Inkeys.Plugin.Indicators;

using namespace Inkeys::Testing;

namespace
{
	using namespace Inkeys::Plugin;
	constexpr const char* PluginId = "test.ui";
	constexpr const char* FaultyId = "test.ui.faulty";

	template <typename Interface>
	class Object : public Interface
	{
	public:
		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
		{
			if (!object) return E_POINTER;
			*object = IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(Interface)) ? static_cast<Interface*>(this) : nullptr;
			if (*object) AddRef();
			return *object ? S_OK : E_NOINTERFACE;
		}
		ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
		ULONG STDMETHODCALLTYPE Release() override { if (onRelease) onRelease(); return --references; } // 由用例持有，只数引用
		std::function<void()> onRelease;
		std::atomic<ULONG> references{ 1 };
	};

	class TestPlugin final : public Object<IInkeysPlugin>
	{
	public:
		HRESULT STDMETHODCALLTYPE OnStage(std::uint32_t stage) override
		{
			if (stage != INKEYS_STAGE_STARTUP) return S_OK;
			if (onStartup) onStartup();
			return startupResult;
		}
		HRESULT STDMETHODCALLTYPE OnShutdown(std::uint32_t) override { return S_OK; }
		std::function<void()> onStartup;
		HRESULT startupResult = S_OK;
		IInkeysHost* host = nullptr;
	};
	TestPlugin plugin, faulty, broken;

	class ResultSink final : public Object<IInkeysUiResultSink>
	{
	public:
		HRESULT STDMETHODCALLTYPE OnResult(HRESULT value) override
		{
			if (onResult) onResult();
			std::scoped_lock lock(mutex);
			results.push_back(value);
			thread = GetCurrentThreadId();
			return S_OK;
		}
		std::vector<HRESULT> Take() { std::scoped_lock lock(mutex); return std::exchange(results, {}); }
		std::function<void()> onResult;
		std::mutex mutex;
		std::vector<HRESULT> results;
		DWORD thread = 0;
	};
	class StateSink final : public Object<IInkeysStateSink>
	{
	public:
		HRESULT STDMETHODCALLTYPE OnChanged(std::uint32_t changes) override
		{
			if (onChanged) onChanged();
			std::scoped_lock lock(mutex);
			notices.push_back(changes);
			return S_OK;
		}
		std::vector<std::uint32_t> Take() { std::scoped_lock lock(mutex); return std::exchange(notices, {}); }
		std::function<void()> onChanged;
		std::mutex mutex;
		std::vector<std::uint32_t> notices;
	};

	void __cdecl AbiVersion(InkeysPluginAbiVersion* version)
	{
		version->major = INKEYS_PLUGIN_ABI_MAJOR;
		version->minor = INKEYS_PLUGIN_ABI_MINOR;
		version->patch = INKEYS_PLUGIN_ABI_PATCH;
	}
	HRESULT __cdecl CreateMain(IInkeysHost* host, IInkeysPlugin** out) { plugin.host = host; *out = &plugin; return S_OK; }
	HRESULT __cdecl CreateFaulty(IInkeysHost* host, IInkeysPlugin** out) { faulty.host = host; *out = &faulty; return S_OK; }
	HRESULT __cdecl CreateBroken(IInkeysHost* host, IInkeysPlugin** out) { broken.host = host; *out = &broken; return S_OK; }
	const BuiltinPlugin brokenEntry{ "test.ui.broken", nullptr, {}, AbiVersion, CreateBroken };
	const BuiltinPlugin mainEntry{ PluginId, nullptr, {}, AbiVersion, CreateMain };
	const BuiltinPlugin faultyEntry{ FaultyId, nullptr, {}, AbiVersion, CreateFaulty };

	// 等插件工作线程把排在前面的事都做完。
	void Drain(const char* id)
	{
		std::promise<void> done;
		REQUIRE(PostEvent(id, [&] { done.set_value(); }));
		REQUIRE(done.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
	}

	template <typename Service>
	Service* Query(TestPlugin& target, const wchar_t* name)
	{
		Service* service = nullptr;
		CHECK(target.host->QueryService(name, 1, __uuidof(Service), reinterpret_cast<void**>(&service)) == S_OK);
		REQUIRE(service);
		return service;
	}
	template <typename Value>
	Value Sized() { Value value{}; value.size = sizeof(value); return value; }

	[[nodiscard]] UiSample Sample()
	{
		UiSample sample;
		sample.desktop.openPanels = UiPanelDraw;
		sample.desktop.elements = {
			{ "Inkeys.Bar.Draw", "bar", L"绘制", UiElementVisible | UiElementEnabled | UiElementFixed },
			{ "geometry.regular/circle", "geometry.regular", L"圆", UiElementEnabled | UiElementLongPress },
			{ "Inkeys.Bar.Redo", "bar", L"重做", 0 } };
		sample.tool = { UiTool::HardPen, 0xFF112233, 3.5 };
		sample.presentation = { true, false, 3, 12 };
		sample.bar = UiBarState{ true, UiBarPlacement::BottomDocked, 700, 1040, { 0, 0, 1920, 1080 } };
		sample.appearance = { true, false, 1.5, L"zh-CN" };
		return sample;
	}
}

// 运行时在一个进程里只能启动、停止一次，所以写成一条流程并独占进程。
TEST_CASE("plugin-ui-service", "[pure][app][plugin][alone]")
{
	const auto Win32 = [](DWORD code) { return HRESULT_FROM_WIN32(code); };
	auto& center = GlobalUiCenter();
	RuntimeOptions options;
	options.root = ArtifactDirectory();
	std::vector<LoadRequest> requests(2);
	requests[0].id = PluginId;
	requests[0].builtin = &mainEntry;
	requests[1].id = FaultyId;
	requests[1].builtin = &faultyEntry;
	for (auto& request : requests) request.directory = options.root / request.id;
	StartRuntime(options, requests);
	for (const auto& status : RuntimeSnapshot()) REQUIRE(status.state == RunState::Loaded);

	// 只有真正取得界面或状态服务才开始采样，指示器服务不算。
	auto* const indicators = Query<IInkeysIndicators>(plugin, INKEYS_SERVICE_INDICATORS);
	CHECK(!center.Active());
	auto* const ui = Query<IInkeysUi>(plugin, INKEYS_SERVICE_UI);
	CHECK(center.Active());
	auto* const state = Query<IInkeysState>(plugin, INKEYS_SERVICE_STATE);

	// 还没有采样：读到默认值，返回 S_FALSE；列表为空。
	auto scene = Sized<InkeysSceneState>();
	CHECK((state->GetScene(&scene) == S_FALSE && scene.scene == INKEYS_SCENE_DESKTOP));
	IInkeysUiElementList* list = nullptr;
	std::uint32_t count = 9;
	CHECK((ui->GetElements(INKEYS_BAR_ENVIRONMENT_DESKTOP, &list) == S_OK && list->GetCount(&count) == S_OK && count == 0));
	CHECK(list->Release() == 0);
	CHECK(ui->GetElements(9, &list) == E_INVALIDARG);

	StateSink stateSink;
	CHECK(state->Subscribe(0x100, &stateSink) == E_INVALIDARG);
	CHECK((state->Subscribe(INKEYS_STATE_TOOL | INKEYS_STATE_PRESENTATION, &stateSink) == S_OK && stateSink.references == 2));
	(void)center.Publish(Sample());
	Drain(PluginId);
	CHECK(stateSink.Take() == std::vector<std::uint32_t>{ INKEYS_STATE_TOOL | INKEYS_STATE_PRESENTATION }); // 只收到订阅的类别

	// 各结构逐项对应。
	auto tool = Sized<InkeysToolState>();
	CHECK((state->GetTool(&tool) == S_OK && tool.tool == INKEYS_TOOL_HARD_PEN && tool.color == 0xFF112233 && tool.width == 3.5));
	auto show = Sized<InkeysPresentationState>();
	CHECK((state->GetPresentation(&show) == S_OK && show.active && !show.endPage && show.currentPage == 3 && show.totalPage == 12));
	auto bar = Sized<InkeysBarState>();
	CHECK((state->GetBar(&bar) == S_OK && bar.folded && bar.placement == INKEYS_BAR_BOTTOM_DOCKED && bar.x == 700 && bar.y == 1040 && bar.monitor.right == 1920));
	auto appearance = Sized<InkeysAppearanceState>();
	CHECK((state->GetAppearance(&appearance) == S_OK && appearance.dark && !appearance.animations && appearance.scale == 1.5));
	appearance.size = 4;
	CHECK(state->GetAppearance(&appearance) == E_INVALIDARG);
	REQUIRE(ui->GetElements(INKEYS_BAR_ENVIRONMENT_DESKTOP, &list) == S_OK);
	auto info = Sized<InkeysUiElementInfo>();
	CHECK((list->GetCount(&count) == S_OK && count == 3 && list->GetAt(3, &info) == E_INVALIDARG));
	CHECK((list->Find(L"geometry.regular/circle", &info) == S_OK && info.flags == (INKEYS_UI_ENABLED | INKEYS_UI_LONG_PRESS)
		&& std::wstring(info.list) == L"geometry.regular" && std::wstring(info.name) == L"圆"));
	CHECK(list->Find(L"none", &info) == Win32(ERROR_NOT_FOUND));
	(void)list->Release();
	std::uint32_t panels = 0;
	CHECK((ui->GetOpenPanels(INKEYS_BAR_ENVIRONMENT_DESKTOP, &panels) == S_OK && panels == INKEYS_PANEL_DRAW));

	// 能当场判定的失败不进队列，也不持有结果对象。
	ResultSink results;
	const auto invoke = [&](const wchar_t* id, std::uint32_t action = INKEYS_UI_ACTION_CLICK) { return ui->Invoke(INKEYS_BAR_ENVIRONMENT_DESKTOP, id, action, &results); };
	CHECK(invoke(L"none") == Win32(ERROR_NOT_FOUND));
	CHECK(invoke(L"Inkeys.Bar.Draw", INKEYS_UI_ACTION_LONG_PRESS) == Win32(ERROR_NOT_SUPPORTED));
	CHECK(invoke(L"Inkeys.Bar.Draw", 7) == E_INVALIDARG);
	CHECK(invoke(L"Inkeys.Bar.Draw") == Win32(ERROR_OPERATION_ABORTED)); // 主栏还没起来
	CHECK(results.references == 1);

	// 受理之后：执行者取走并回报，结果在插件的工作线程上到达，结果对象随之释放。
	std::atomic<int> wakes{ 0 };
	center.OpenOwner(UiActionOwner::Desktop, [&] { ++wakes; });
	center.OpenOwner(UiActionOwner::BarPlacement, {});
	CHECK((invoke(L"geometry.regular/circle", INKEYS_UI_ACTION_LONG_PRESS) == S_OK && wakes == 1 && results.references == 2));
	auto action = center.Take(UiActionOwner::Desktop);
	REQUIRE(action);
	CHECK((action->kind == UiActionKind::LongPress && action->element == "geometry.regular/circle" && action->pluginId == PluginId));
	CompleteUiAction(*action, UiActionResult::Ok);
	action.reset();
	Drain(PluginId);
	CHECK((results.Take() == std::vector{ S_OK } && results.references == 1 && results.thread != GetCurrentThreadId()));
	const std::vector<std::pair<UiActionResult, HRESULT>> codes{
		{ UiActionResult::NotFound, Win32(ERROR_NOT_FOUND) }, { UiActionResult::NotSupported, Win32(ERROR_NOT_SUPPORTED) },
		{ UiActionResult::Unavailable, Win32(ERROR_INVALID_STATE) }, { UiActionResult::Busy, Win32(ERROR_BUSY) },
		{ UiActionResult::OutOfScreen, E_BOUNDS }, { UiActionResult::Ended, Win32(ERROR_OPERATION_ABORTED) } };
	auto placement = Sized<InkeysBarPlacement>();
	placement.placement = INKEYS_BAR_FLOATING;
	placement.x = 10;
	placement.y = 20;
	for (const auto& [value, expected] : codes)
	{
		CHECK(ui->PlaceBar(&placement, &results) == S_OK);
		auto request = center.Take(UiActionOwner::BarPlacement);
		REQUIRE(request);
		CHECK((request->placement == UiBarPlacement::Floating && request->x == 10 && request->y == 20 && !request->moveInside));
		CompleteUiAction(*request, value);
		request.reset();
		Drain(PluginId);
		CHECK(results.Take() == std::vector{ expected });
	}
	CHECK(results.references == 1);
	// 不关心结果时 sink 可以为空；灰显的按钮不在提交时拒绝，由执行时的状态决定。
	CHECK(ui->Invoke(INKEYS_BAR_ENVIRONMENT_DESKTOP, L"Inkeys.Bar.Redo", INKEYS_UI_ACTION_CLICK, nullptr) == S_OK);
	CHECK(center.Take(UiActionOwner::Desktop));

	// 用户正在拖动：移动当场失败。白板里不能移动。
	center.SetBarDragging(true);
	CHECK(ui->PlaceBar(&placement, &results) == Win32(ERROR_BUSY));
	center.SetBarDragging(false);
	placement.placement = 4;
	CHECK(ui->PlaceBar(&placement, &results) == E_INVALIDARG);
	placement.placement = INKEYS_BAR_BOTTOM_CENTERED;
	auto sample = Sample();
	sample.scene.scene = UiScene::Whiteboard;
	(void)center.Publish(sample);
	CHECK(ui->PlaceBar(&placement, &results) == Win32(ERROR_NOT_SUPPORTED));
	(void)center.Publish(Sample());
	Drain(PluginId);
	CHECK(stateSink.Take().empty()); // 场景没有订阅

	// 插件来不及处理时，多次变化合并成一次通知。
	std::promise<void> release;
	auto gate = release.get_future().share();
	REQUIRE(PostEvent(PluginId, [gate] { gate.wait(); }));
	for (int page = 4; page < 9; ++page)
	{
		sample = Sample();
		sample.presentation.currentPage = page;
		if (page == 8) sample.tool.tool = UiTool::Eraser;
		(void)center.Publish(sample);
	}
	release.set_value();
	Drain(PluginId);
	CHECK(stateSink.Take() == std::vector<std::uint32_t>{ INKEYS_STATE_TOOL | INKEYS_STATE_PRESENTATION });
	CHECK((state->GetPresentation(&show) == S_OK && show.currentPage == 8));
	// 取消订阅之后不再通知，接收对象被释放。
	CHECK(state->Subscribe(0, nullptr) == S_OK);
	(void)center.Publish(Sample());
	Drain(PluginId);
	CHECK((stateSink.Take().empty() && stateSink.references == 1));

	// 指示器：注册、显示、用户关闭、注销。
	auto desc = Sized<InkeysIndicatorDesc>();
	desc.icon = INKEYS_INDICATOR_ICON_BELL;
	desc.localId = L"timer";
	desc.title = L"计时";
	IInkeysIndicator* indicator = nullptr;
	REQUIRE(indicators->Register(&desc, &indicator) == S_OK);
	IInkeysIndicator* duplicate = nullptr;
	CHECK((indicators->Register(&desc, &duplicate) == Win32(ERROR_ALREADY_EXISTS) && !duplicate));
	desc.localId = L"坏的";
	CHECK(indicators->Register(&desc, &duplicate) == E_INVALIDARG);
	CHECK((GlobalIndicators().Snapshot().size() == 1 && GlobalIndicators().Snapshot()[0].id == "test.ui.timer"));
	BOOL allowed = FALSE;
	CHECK((indicator->Hide() == S_FALSE && indicator->SetProgress(0.5) == Win32(ERROR_INVALID_STATE)));
	CHECK((indicator->Show(L"03:00", 0x33AA55) == S_OK && indicator->SetProgress(0.5) == S_OK && indicator->GetAllowed(&allowed) == S_OK && allowed));
	GlobalIndicators().SetEnabled("test.ui.timer", false);
	CHECK((indicator->Show(L"02:59", 0) == S_FALSE && indicator->GetAllowed(&allowed) == S_OK && !allowed));
	CHECK((indicator->Hide() == S_OK && indicator->Release() == 0 && GlobalIndicators().Snapshot().empty()));

	// 出错的插件：在通知里抛异常被隔离，它的点击、订阅、指示器随之收回，别的插件不受影响。
	auto* const faultyUi = Query<IInkeysUi>(faulty, INKEYS_SERVICE_UI);
	auto* const faultyState = Query<IInkeysState>(faulty, INKEYS_SERVICE_STATE);
	auto* const faultyIndicators = Query<IInkeysIndicators>(faulty, INKEYS_SERVICE_INDICATORS);
	StateSink faultySink;
	faultySink.onChanged = [] { RaiseException(0xE0000001, 0, 0, nullptr); };
	desc.localId = L"one";
	IInkeysIndicator* faultyIndicator = nullptr;
	CHECK((faultyIndicators->Register(&desc, &faultyIndicator) == S_OK && faultyIndicator->Show(L"x", 0) == S_OK));
	CHECK(faultyUi->Invoke(INKEYS_BAR_ENVIRONMENT_DESKTOP, L"Inkeys.Bar.Draw", INKEYS_UI_ACTION_CLICK, nullptr) == S_OK);
	CHECK(invoke(L"Inkeys.Bar.Draw") == S_OK);
	CHECK(faultyState->Subscribe(INKEYS_STATE_ALL, &faultySink) == S_OK);
	sample = Sample();
	sample.appearance.dark = false;
	(void)center.Publish(sample);
	REQUIRE(WaitUntil("faulty plugin is withdrawn", [] { return GlobalIndicators().Snapshot().empty(); }));
	action = center.Take(UiActionOwner::Desktop);
	REQUIRE(action);
	CHECK((action->pluginId == PluginId && !center.HasActions(UiActionOwner::Desktop)));
	CHECK(faultyUi->Invoke(INKEYS_BAR_ENVIRONMENT_DESKTOP, L"Inkeys.Bar.Draw", INKEYS_UI_ACTION_CLICK, nullptr) == Win32(ERROR_INVALID_STATE));
	CHECK(faultyIndicator->Show(L"x", 0) == Win32(ERROR_INVALID_STATE));

	// 退出：排队中的点击丢弃，之后不再受理。
	ShutdownRuntime(3000);
	CompleteUiAction(*action, UiActionResult::Ok); // 插件已停止，结果不再送达
	CHECK(results.Take().empty());
	CHECK(ui->GetElements(INKEYS_BAR_ENVIRONMENT_DESKTOP, &list) == E_ABORT);
	CHECK(state->GetScene(&scene) == E_ABORT);
}

// 生命周期的边界：启动回调里就发起的操作、主栏位置晚于其他状态、替换订阅、退出时还没有回报的操作。
TEST_CASE("plugin-ui-lifetime", "[pure][app][plugin][alone]")
{
	auto& center = GlobalUiCenter();
	center.Activate();
	center.OpenOwner(UiActionOwner::Desktop, {});
	auto sample = Sample();
	sample.bar.reset();
	(void)center.Publish(sample);

	IInkeysUi* ui = nullptr;
	IInkeysState* state = nullptr;
	ResultSink early, pending, stuck, orphan;
	bool revokedInTime = false;
	StateSink first, second;
	const auto invoke = [&](IInkeysUi* service, ResultSink& sink)
	{
		return service->Invoke(INKEYS_BAR_ENVIRONMENT_DESKTOP, L"Inkeys.Bar.Draw", INKEYS_UI_ACTION_CLICK, &sink);
	};
	const auto complete = [&]
	{
		auto action = center.Take(UiActionOwner::Desktop);
		if (action) CompleteUiAction(*action, UiActionResult::Ok);
		return action.has_value();
	};
	// 启动回调还没返回，界面一侧就已经执行完、状态也变了：都要在启动回调之后送达。
	bool submitted = false;
	plugin.onStartup = [&]
	{
		ui = Query<IInkeysUi>(plugin, INKEYS_SERVICE_UI);
		state = Query<IInkeysState>(plugin, INKEYS_SERVICE_STATE);
		submitted = state->Subscribe(INKEYS_STATE_TOOL | INKEYS_STATE_BAR, &first) == S_OK
			&& invoke(ui, early) == S_OK && invoke(ui, early) == S_OK && complete() && complete(); // 同一个结果对象可以用于多次操作
		sample.tool.tool = UiTool::Eraser;
		(void)center.Publish(sample);
	};
	// 启动回调返回失败的插件：已经执行完的操作不再回报，结果对象只释放。
	broken.startupResult = E_FAIL;
	broken.onStartup = [&] { submitted = invoke(Query<IInkeysUi>(broken, INKEYS_SERVICE_UI), orphan) == S_OK && complete() && submitted; };
	RuntimeOptions options;
	options.root = ArtifactDirectory();
	std::vector<LoadRequest> requests(3);
	requests[0].id = PluginId;
	requests[0].builtin = &mainEntry;
	requests[1].id = FaultyId;
	requests[1].builtin = &faultyEntry;
	requests[2].id = "test.ui.broken";
	requests[2].builtin = &brokenEntry;
	for (auto& request : requests) request.directory = options.root / request.id;
	StartRuntime(options, requests);
	for (const auto& status : RuntimeSnapshot()) REQUIRE(status.state == (status.id == "test.ui.broken" ? RunState::StartupFailed : RunState::Loaded));
	REQUIRE(submitted);
	Drain(PluginId);
	CHECK((early.Take() == std::vector{ S_OK, S_OK } && early.references == 1));
	REQUIRE(WaitUntil("failed plugin gives its result object back", [&] { return orphan.references == 1; }));
	CHECK(orphan.Take().empty());
	CHECK(first.Take() == std::vector<std::uint32_t>{ INKEYS_STATE_TOOL });

	// 主栏停稳之前只有它读不到，停稳后补一次通知。
	auto scene = Sized<InkeysSceneState>();
	auto bar = Sized<InkeysBarState>();
	CHECK((state->GetScene(&scene) == S_OK && state->GetBar(&bar) == S_FALSE));
	sample.bar = UiBarState{};
	(void)center.Publish(sample);
	Drain(PluginId);
	CHECK((state->GetBar(&bar) == S_OK && first.Take() == std::vector<std::uint32_t>{ INKEYS_STATE_BAR }));

	// 通知还在排队时替换订阅：新的接收对象收不到订阅之前的变化，之后的照常。
	std::promise<void> release;
	auto gate = release.get_future().share();
	REQUIRE(PostEvent(PluginId, [gate] { gate.wait(); }));
	sample.tool.tool = UiTool::Shape;
	(void)center.Publish(sample);
	CHECK(state->Subscribe(INKEYS_STATE_TOOL, &second) == S_OK);
	release.set_value();
	Drain(PluginId);
	CHECK((first.Take().empty() && second.Take().empty() && first.references == 1));
	sample.tool.tool = UiTool::Laser;
	(void)center.Publish(sample);
	Drain(PluginId);
	CHECK(second.Take() == std::vector<std::uint32_t>{ INKEYS_STATE_TOOL });

	// 退出：一个操作还没执行，另一个插件的结果回调卡到退出等待之后。
	auto* const slow = Query<IInkeysUi>(faulty, INKEYS_SERVICE_UI);
	std::promise<void> leave;
	auto leaving = leave.get_future().share();
	std::atomic<bool> entered{ false };
	HANDLE worker = nullptr;
	stuck.onResult = [&]
	{
		worker = OpenThread(SYNCHRONIZE, FALSE, GetCurrentThreadId());
		entered = true;
		leaving.wait();
	};
	REQUIRE((invoke(slow, stuck) == S_OK && complete()));
	REQUIRE(WaitUntil("result callback is running", [&] { return entered.load(); }));
	REQUIRE((invoke(ui, pending) == S_OK && pending.references == 2));
	// 已停止受理、正在释放它的对象、还没发出停止通知：排队中的操作此时就不能再执行了。
	pending.onRelease = [&] { revokedInTime = !center.Take(UiActionOwner::Desktop); };
	ShutdownRuntime(500);
	CHECK(revokedInTime);
	CHECK((pending.Take().empty() && pending.references == 1)); // 正常停止：不调用，只释放
	leave.set_value();
	REQUIRE((worker && WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0)); // 工作线程已经走完
	(void)CloseHandle(worker);
	CHECK((stuck.Take() == std::vector{ S_OK } && stuck.references == 2)); // 被放弃的线程不再调用插件的 Release
}
