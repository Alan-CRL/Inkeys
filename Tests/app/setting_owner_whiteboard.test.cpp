#include "../support/Fixture.h"
#include "../support/SessionLog.h"

#include <atomic>
#include <memory>
#include <vector>

import Inkeys.Window;

namespace
{
	using namespace Inkeys::Window;

	bool Committed(const CommandReceipt& receipt)
	{
		return Inkeys::Testing::PumpUntil("window command retired", [&]
		{
			const auto phase = receipt.Phase();
			return phase != CommandPhase::Queued && phase != CommandPhase::Executing;
		}) && receipt.Phase() == CommandPhase::Committed;
	}

	// 超级置顶下跨窗口层改挂会报 87，普通权限测不到系统限制，只能锁定顺序：切换置顶时设置窗口必须没有 owner。
	std::atomic_int layerChanges = 0, layerChangesWhileOwned = 0;
	std::atomic_bool stallNextLayerChange = false; // 让下一次换层拖过命令的 1.5 秒时限

	bool Topmost(HWND hwnd)
	{
		return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
	}

	bool IsAbove(HWND upper, HWND lower)
	{
		for (HWND next = GetWindow(upper, GW_HWNDNEXT); next; next = GetWindow(next, GW_HWNDNEXT))
			if (next == lower) return true;
		return false;
	}

	LRESULT CALLBACK SettingLayerProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		// 系统转发的 WINDOWPOS 不保留 HWND_TOPMOST，改为比较前后的实际标志。
		if (message == WM_WINDOWPOSCHANGED)
		{
			thread_local bool previous = false;
			if (const bool current = Topmost(hwnd); current != previous)
			{
				previous = current;
				++layerChanges;
				if (GetWindow(hwnd, GW_OWNER)) ++layerChangesWhileOwned;
				if (stallNextLayerChange.exchange(false)) Sleep(1700);
			}
		}
		return DefWindowProcW(hwnd, message, wParam, lParam);
	}

	void StartWindows(Service& service)
	{
		using Role = WindowRole;
		std::vector<WindowSpec> specs;
		for (const auto role : { Role::MagnifierHost, Role::DrawpadPresentation, Role::Drawpad,
			Role::PptBottomLeft, Role::Bar, Role::Setting, Role::Whiteboard })
		{
			WindowSpec spec;
			spec.role = role;
			spec.width = spec.height = 128;
			spec.bindMessages = false;
			// 测试进程没有主程序的 DPI 初始化，仅在两条专用窗口线程建首窗前对齐现场。
			if (role == Role::MagnifierHost || role == Role::Setting)
			{
				spec.beforeCreate = []
				{
					using SetContext = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
					const auto set = reinterpret_cast<SetContext>(GetProcAddress(
						GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
					return !set || set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE) != nullptr;
				};
			}
			if (role == Role::Drawpad) spec.exStyle = WS_EX_NOREDIRECTIONBITMAP;
			if (role == Role::Setting) spec.windowProc = SettingLayerProc;
			specs.push_back(std::move(spec));
		}
		REQUIRE(service.Start(std::move(specs)));
		REQUIRE(service.SetOverlayTopmost(true));
	}

	void CheckRoundTrip(bool ppt, bool minimize, bool visible, bool cycle, bool drawing = true)
	{
		using Role = WindowRole;
		using Environment = SettingOwnerEnvironment;
		using Action = WhiteboardTransitionAction;
		using Phase = WhiteboardHandoffPhase;
		using Op = WhiteboardWindowOperation;

		CAPTURE(ppt, minimize, visible, cycle, drawing);
		Inkeys::Log::Info(Inkeys::Log::Module::Window,
			"[OwnerScenario] ppt={} minimize={} visible={} injectedCycle={} drawing={}", ppt, minimize, visible, cycle, drawing);
		Service service;
		StartWindows(service);
		const HWND setting = service.Handle(Role::Setting);
		const HWND canvas = service.Handle(Role::Drawpad);
		const HWND root = service.OverlayRoot();
		const HWND pager = service.Handle(Role::PptBottomLeft);
		const HWND bar = service.Handle(Role::Bar);
		REQUIRE(IsWindow(setting));
		REQUIRE(IsWindow(canvas));
		REQUIRE(IsWindow(root));
		REQUIRE(IsWindow(pager));
		// 与白板快捷方式冷启动一致：主栏窗口已创建，但还没有首次显示。
		REQUIRE(IsWindow(bar));
		REQUIRE_FALSE(IsWindowVisible(bar));
		REQUIRE(service.OwnerThreadId(Role::Setting) != service.OwnerThreadId(Role::Drawpad));
		if (visible)
		{
			// 隐藏桌面只需要已显示的设置窗口，避开常规打开时的前台焦点请求。
			REQUIRE(ShowWindowAsync(setting, SW_SHOWNOACTIVATE));
			REQUIRE(Inkeys::Testing::PumpUntil("settings visible", [&] { return IsWindowVisible(setting) != FALSE; }));
		}
		if (ppt) REQUIRE(service.Show(Role::PptBottomLeft));
		REQUIRE(Topmost(canvas));
		layerChanges = layerChangesWhileOwned = 0;
		// 改挂命令完成时就要与新 owner 同层，不能等随后的根刷新补齐。
		const auto layerMatchesOwner = [&]
		{
			const HWND owner = GetWindow(setting, GW_OWNER);
			return Topmost(setting) == (owner && Topmost(owner));
		};

		SettingOwnerPolicy policy;
		const SettingOwnerScene primary{ ppt ? Environment::Presentation : Environment::Desktop,
			service.WindowGeneration(Role::Drawpad) };
		policy.PublishTool(false);
		REQUIRE(Committed(service.RequestSettingOwner(policy.Resolve(primary))));
		REQUIRE(GetWindow(setting, GW_OWNER) == nullptr);
		policy.PublishTool(drawing);
		REQUIRE(service.Show(Role::Drawpad));
		// 现场即使绘制时改挂失败，仍能进入白板。记录首次失败并继续检查返回路径。
		CHECK(Committed(service.RequestSettingOwner(policy.Resolve(primary))));
		const HWND primaryOwner = drawing ? canvas : nullptr;
		CHECK(GetWindow(setting, GW_OWNER) == primaryOwner);
		CHECK(layerMatchesOwner());
		REQUIRE((IsWindowVisible(setting) != FALSE) == visible);

		auto desktop = std::make_shared<EnvironmentWindowSnapshot>();
		REQUIRE(Committed(service.RequestEnvironmentWindowSnapshot(desktop)));
		KeepBarVisibleOnDesktop(*desktop);
		const auto board = service.EnsureWhiteboardWindow({ true });
		REQUIRE(board.has_value());
		const SettingOwnerScene whiteboard{ Environment::Whiteboard, board->generation };
		const auto transition = [&](std::uint64_t id, Action action)
		{
			const auto request = [&] { return service.RequestWhiteboardTransition(*board, id, action); };
			const auto receipt = request();
			if (Committed(receipt)) return true;
			// 隐藏桌面没有前台窗口，SetForegroundWindow 可能卡约 2 秒，超过命令的 1.5 秒时限；动作本身已生效。
			// 只对 Apply 过期重发一次：已生效的会直接确认，没生效的仍会失败。与 platform/window 的处理相同。
			return action == Action::Apply && receipt.Phase() == CommandPhase::Expired && Committed(request());
		};

		// 仅模拟绘制端的阶段推进，窗口顺序、实际归属与显隐都由产品服务执行。
		// 最小化后再还原一次，原窗口会重新显示到最前。
		std::uint64_t id = 0;
		for (const int step : minimize ? std::vector{ 1, 0, 1, 0 } : std::vector{ 1, 0 })
		{
			const bool entering = step != 0;
			++id;
			CAPTURE(entering, id);
			const auto previous = entering && !desktop->settingOwner ? SettingOwnerIntent{} :
				policy.Resolve(entering ? primary : whiteboard);
			REQUIRE(policy.Begin(id, entering ? whiteboard : primary, previous));
			REQUIRE(transition(id, entering ? Action::BeginShow : minimize ? Action::BeginMinimize : Action::BeginClose));

			const auto run = [&](Phase phase)
			{
				for (const auto op : PlanWhiteboardWindowOperations(phase, entering))
				{
					CAPTURE(phase, op);
					switch (op)
					{
					case Op::MoveSetting:
					case Op::RestoreSetting:
					{
						const auto target = policy.Requested(id, op == Op::RestoreSetting);
						REQUIRE(target.has_value());
						const bool committed = Committed(service.RequestSettingOwner(*target));
						CHECK(layerMatchesOwner());
						if (!committed) return false;
						break;
					}
					case Op::ApplyBoard: REQUIRE(transition(id, Action::Apply)); break;
					case Op::RaiseBoard: REQUIRE(transition(id, Action::Raise)); break;
					case Op::RestoreBoard: REQUIRE(transition(id, Action::Rollback)); break;
					case Op::HideDesktop: REQUIRE(Committed(service.RequestDesktopGroupVisibility(desktop, true))); break;
					case Op::ShowDesktop:
					case Op::RestoreDesktop: REQUIRE(Committed(service.RequestDesktopGroupVisibility(desktop, false))); break;
					case Op::RaiseDesktop: REQUIRE(Committed(service.RequestWorkspaceRootRaise(ppt, id))); break;
					}
				}
				return true;
			};

			// 成环只用于触发真实 87 后检查回滚，单独标记，不能当作跨层复现。
			const bool inject = cycle && !entering;
			if (inject)
			{
				SetWindowLongPtrW(root, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(setting));
				REQUIRE(GetWindow(root, GW_OWNER) == setting);
			}
			const bool shown = run(Phase::ShowDestination);
			if (inject)
			{
				SetWindowLongPtrW(root, GWLP_HWNDPARENT, 0);
				REQUIRE(GetWindow(root, GW_OWNER) == nullptr);
				CHECK_FALSE(shown);
			}
			if (!shown)
			{
				CHECK(inject);
				CHECK(GetWindow(setting, GW_OWNER) == board->hwnd);
				REQUIRE(run(Phase::Restore));
				policy.Finish(id, false);
				CHECK(IsWindowVisible(board->hwnd));
				CHECK_FALSE(IsIconic(board->hwnd));
				CHECK_FALSE(IsWindowVisible(canvas));
				CHECK(GetWindow(setting, GW_OWNER) == board->hwnd);
				CHECK((IsWindowVisible(setting) != FALSE) == visible);
				CHECK_FALSE(Topmost(setting));
				CHECK(layerChangesWhileOwned == 0);
				return;
			}
			REQUIRE(run(Phase::PrepareCommit));
			REQUIRE(transition(id, Action::Commit));
			policy.Finish(id, true);
			REQUIRE(GetWindow(setting, GW_OWNER) == (entering ? board->hwnd : primaryOwner));
			if (entering && visible) CHECK(IsAbove(setting, board->hwnd));
			// 迟到的首次显示在白板期间会被拒绝，离开时必须由环境切换补上。
			if (entering) CHECK_FALSE(service.Show(Role::Bar));
			CHECK((IsWindowVisible(bar) != FALSE) == !entering);
			CHECK((IsWindowVisible(setting) != FALSE) == visible);
			CHECK((IsWindowVisible(canvas) != FALSE) == !entering);
			CHECK((IsWindowVisible(pager) != FALSE) == (ppt && !entering));
			CHECK((IsWindowVisible(board->hwnd) != FALSE) == (entering || minimize));
			CHECK((IsIconic(board->hwnd) != FALSE) == (!entering && minimize));
		}
		// 回到选择后没有 owner，也不再置顶。
		policy.PublishTool(false);
		REQUIRE(Committed(service.RequestSettingOwner(policy.Resolve(primary))));
		CHECK(GetWindow(setting, GW_OWNER) == nullptr);
		CHECK_FALSE(Topmost(setting));
		policy.PublishTool(true);
		REQUIRE(Committed(service.RequestSettingOwner(policy.Resolve(primary))));
		CHECK(layerMatchesOwner());
		CHECK(layerChanges > 0);
		CHECK(layerChangesWhileOwned == 0);
		if (!minimize)
		{
			// 隐藏桌面上销毁窗口偶尔会卡约 2 秒，超过命令时限而窗口其实已销毁。与产品一样只对过期重发一次，真正失败仍会报错。
			const auto destroy = service.RequestDestroyWhiteboardWindow(*board);
			REQUIRE((Committed(destroy) || (destroy.Phase() == CommandPhase::Expired &&
				Committed(service.RequestDestroyWhiteboardWindow(*board)))));
			CHECK_FALSE(IsWindow(board->hwnd));
			CHECK(IsWindow(setting));
			CHECK(GetWindow(setting, GW_OWNER) == canvas);
		}
	}
}

// 隐藏桌面上连续激活多组白板会使 SetForegroundWindow 阻塞。每种退出路径使用独立桌面。
static void CheckVisibilityCases(bool ppt, bool minimize, bool drawing = true)
{
	Inkeys::Testing::StartSessionLog();
	for (const bool visible : { false, true })
		CheckRoundTrip(ppt, minimize, visible, false, drawing);
	const auto log = Inkeys::Testing::StopSessionLog();
	CHECK(log.find("[SettingOwnerProbe]") != std::string::npos);
}

TEST_CASE("setting-owner-whiteboard-desktop-close", "[window][whiteboard][alone]")
{
	CheckVisibilityCases(false, false);
}

TEST_CASE("setting-owner-whiteboard-desktop-minimize", "[window][whiteboard][alone]")
{
	CheckVisibilityCases(false, true);
}

TEST_CASE("setting-owner-whiteboard-ppt-close", "[window][whiteboard][ppt][alone]")
{
	CheckVisibilityCases(true, false);
}

TEST_CASE("setting-owner-whiteboard-ppt-minimize", "[window][whiteboard][ppt][alone]")
{
	CheckVisibilityCases(true, true);
}

TEST_CASE("setting-owner-whiteboard-selection-close", "[window][whiteboard][alone]")
{
	CheckVisibilityCases(false, false, false);
}

TEST_CASE("setting-owner-whiteboard-selection-minimize", "[window][whiteboard][alone]")
{
	CheckVisibilityCases(false, true, false);
}

// 主栏首次显示前进入白板失败，恢复桌面后也要能看到主栏。
TEST_CASE("whiteboard-enter-rollback-bar", "[window][whiteboard][alone]")
{
	using Role = WindowRole;
	using Action = WhiteboardTransitionAction;
	Service service;
	StartWindows(service);
	const HWND bar = service.Handle(Role::Bar);
	REQUIRE(service.Show(Role::Drawpad));
	REQUIRE_FALSE(IsWindowVisible(bar));
	auto desktop = std::make_shared<EnvironmentWindowSnapshot>();
	REQUIRE(Committed(service.RequestEnvironmentWindowSnapshot(desktop)));
	KeepBarVisibleOnDesktop(*desktop);
	const auto board = service.EnsureWhiteboardWindow({ true });
	REQUIRE(board.has_value());
	REQUIRE(Committed(service.RequestWhiteboardTransition(*board, 1, Action::BeginShow)));
	// 白板尚未显示时不能抬升。
	CHECK_FALSE(Committed(service.RequestWhiteboardTransition(*board, 1, Action::Raise)));
	REQUIRE(Committed(service.RequestDesktopGroupVisibility(desktop, true)));
	CHECK_FALSE(IsWindowVisible(bar));
	REQUIRE(Committed(service.RequestWhiteboardTransition(*board, 1, Action::Apply)));
	REQUIRE(Committed(service.RequestDesktopGroupVisibility(desktop, false)));
	REQUIRE(Committed(service.RequestWhiteboardTransition(*board, 1, Action::Rollback)));
	CHECK(IsWindowVisible(bar));
	CHECK_FALSE(IsWindowVisible(board->hwnd));
}

TEST_CASE("setting-owner-whiteboard-cycle", "[window][whiteboard][ppt][alone]")
{
	Inkeys::Testing::StartSessionLog();
	CheckRoundTrip(true, false, false, true);
	const auto log = Inkeys::Testing::StopSessionLog();
	const auto failed = log.find("[SettingOwner] result=failed error=87");
	REQUIRE(failed != std::string::npos);
	CHECK(log.find("cycle=true", failed) != std::string::npos);
}

// 命令在原生写入之后才发现已过期：由通用回滚撤回，归属与置顶都要复原，并且不挡住后面的命令。
// 超级置顶下直接跨层改归属会一直报 87；普通权限测不到系统限制，只能锁定换层顺序与最终状态。
TEST_CASE("setting-owner-expired-rollback", "[window][whiteboard][alone]")
{
	using Role = WindowRole;
	Service service;
	StartWindows(service);
	const HWND setting = service.Handle(Role::Setting), canvas = service.Handle(Role::Drawpad);
	REQUIRE(service.Show(Role::Drawpad));
	REQUIRE(Topmost(canvas));
	const auto board = service.EnsureWhiteboardWindow({ true });
	REQUIRE(board.has_value());
	const SettingOwnerIntent none{}, drawpad{ SettingOwnerTarget::Drawpad, service.WindowGeneration(Role::Drawpad) },
		whiteboard{ SettingOwnerTarget::Whiteboard, board->generation };
	struct Case { const char* name; SettingOwnerIntent from, to; HWND fromOwner, toOwner; };
	const Case cases[] = {
		{ "选择到绘制", none, drawpad, nullptr, canvas },
		{ "绘制到选择", drawpad, none, canvas, nullptr },
		{ "绘制到白板", drawpad, whiteboard, canvas, board->hwnd },
		{ "白板到绘制", whiteboard, drawpad, board->hwnd, canvas },
	};
	for (const auto& item : cases)
	{
		CAPTURE(item.name);
		REQUIRE(Committed(service.RequestSettingOwner(item.from)));
		REQUIRE(GetWindow(setting, GW_OWNER) == item.fromOwner);
		const bool topmost = Topmost(setting);
		REQUIRE(topmost == (item.fromOwner && Topmost(item.fromOwner)));
		layerChangesWhileOwned = 0;
		stallNextLayerChange = true;
		const auto expired = service.RequestSettingOwner(item.to);
		CHECK_FALSE(Committed(expired));
		CHECK(expired.Phase() == CommandPhase::Expired);
		CHECK_FALSE(stallNextLayerChange);
		CHECK(Inkeys::Testing::PumpUntil("归属与置顶复原", [&]
			{ return GetWindow(setting, GW_OWNER) == item.fromOwner && Topmost(setting) == topmost; }));
		CHECK(layerChangesWhileOwned == 0);
		// 回滚已经了结，不再挡住后面的改挂。
		CHECK(Committed(service.RequestSettingOwner(item.to)));
		CHECK(GetWindow(setting, GW_OWNER) == item.toOwner);
		CHECK(Topmost(setting) == (item.toOwner && Topmost(item.toOwner)));
	}
}
