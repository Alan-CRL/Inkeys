#include "../support/Fixture.h"
#include "../support/SessionLog.h"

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

	void CheckRoundTrip(bool ppt, bool minimize, bool visible, bool cycle)
	{
		using Role = WindowRole;
		using Environment = SettingOwnerEnvironment;
		using Action = WhiteboardTransitionAction;
		using Phase = WhiteboardHandoffPhase;
		using Op = WhiteboardWindowOperation;

		CAPTURE(ppt, minimize, visible, cycle);
		Inkeys::Log::Info(Inkeys::Log::Module::Window,
			"[OwnerScenario] ppt={} minimize={} visible={} injectedCycle={}", ppt, minimize, visible, cycle);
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
			specs.push_back(std::move(spec));
		}
		Service service;
		REQUIRE(service.Start(std::move(specs)));
		REQUIRE(service.SetOverlayTopmost(true));
		const HWND setting = service.Handle(Role::Setting);
		const HWND canvas = service.Handle(Role::Drawpad);
		const HWND root = service.OverlayRoot();
		const HWND pager = service.Handle(Role::PptBottomLeft);
		REQUIRE(IsWindow(setting));
		REQUIRE(IsWindow(canvas));
		REQUIRE(IsWindow(root));
		REQUIRE(IsWindow(pager));
		REQUIRE(service.OwnerThreadId(Role::Setting) != service.OwnerThreadId(Role::Drawpad));
		if (visible)
		{
			// 隐藏桌面只需要已显示的设置窗口，避开常规打开时的前台焦点请求。
			REQUIRE(ShowWindowAsync(setting, SW_SHOWNOACTIVATE));
			REQUIRE(Inkeys::Testing::PumpUntil("settings visible", [&] { return IsWindowVisible(setting) != FALSE; }));
		}
		if (ppt) REQUIRE(service.Show(Role::PptBottomLeft));

		SettingOwnerPolicy policy;
		const SettingOwnerScene primary{ ppt ? Environment::Presentation : Environment::Desktop,
			service.WindowGeneration(Role::Drawpad) };
		policy.PublishTool(false);
		REQUIRE(Committed(service.RequestSettingOwner(policy.Resolve(primary))));
		REQUIRE(GetWindow(setting, GW_OWNER) == nullptr);
		policy.PublishTool(true);
		REQUIRE(service.Show(Role::Drawpad));
		// 现场即使绘制时改挂失败，仍能进入白板。记录首次失败并继续检查返回路径。
		CHECK(Committed(service.RequestSettingOwner(policy.Resolve(primary))));
		CHECK(GetWindow(setting, GW_OWNER) == canvas);
		REQUIRE((IsWindowVisible(setting) != FALSE) == visible);

		auto desktop = std::make_shared<EnvironmentWindowSnapshot>();
		REQUIRE(Committed(service.RequestEnvironmentWindowSnapshot(desktop)));
		const auto board = service.EnsureWhiteboardWindow({ true });
		REQUIRE(board.has_value());
		const SettingOwnerScene whiteboard{ Environment::Whiteboard, board->generation };
		const auto transition = [&](std::uint64_t id, Action action)
		{
			return Committed(service.RequestWhiteboardTransition(*board, id, action));
		};

		// 仅模拟绘制端的阶段推进，窗口顺序、实际归属与显隐都由产品服务执行。
		for (const bool entering : { true, false })
		{
			CAPTURE(entering);
			const std::uint64_t id = entering ? 1 : 2;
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
						if (!Committed(service.RequestSettingOwner(*target))) return false;
						break;
					}
					case Op::ApplyBoard: REQUIRE(transition(id, Action::Apply)); break;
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
				return;
			}
			REQUIRE(run(Phase::PrepareCommit));
			REQUIRE(transition(id, Action::Commit));
			policy.Finish(id, true);
			REQUIRE(GetWindow(setting, GW_OWNER) == (entering ? board->hwnd : canvas));
			CHECK((IsWindowVisible(setting) != FALSE) == visible);
			CHECK((IsWindowVisible(canvas) != FALSE) == !entering);
			CHECK((IsWindowVisible(pager) != FALSE) == (ppt && !entering));
			CHECK((IsWindowVisible(board->hwnd) != FALSE) == (entering || minimize));
			CHECK((IsIconic(board->hwnd) != FALSE) == (!entering && minimize));
		}
		if (!minimize)
		{
			REQUIRE(Committed(service.RequestDestroyWhiteboardWindow(*board)));
			CHECK_FALSE(IsWindow(board->hwnd));
			CHECK(IsWindow(setting));
			CHECK(GetWindow(setting, GW_OWNER) == canvas);
		}
	}
}

// 隐藏桌面上连续激活多组白板会使 SetForegroundWindow 阻塞。每种退出路径使用独立桌面。
static void CheckVisibilityCases(bool ppt, bool minimize)
{
	Inkeys::Testing::StartSessionLog();
	for (const bool visible : { false, true })
		CheckRoundTrip(ppt, minimize, visible, false);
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

TEST_CASE("setting-owner-whiteboard-cycle", "[window][whiteboard][ppt][alone]")
{
	Inkeys::Testing::StartSessionLog();
	CheckRoundTrip(true, false, false, true);
	const auto log = Inkeys::Testing::StopSessionLog();
	const auto failed = log.find("[SettingOwner] result=failed error=87");
	REQUIRE(failed != std::string::npos);
	CHECK(log.find("cycle=true", failed) != std::string::npos);
}
