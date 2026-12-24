#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "../support/Record.h"

#include <cmath>
#include <iostream>
#include <string_view>
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.WhiteboardModel.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.PresentationLayers.h"

import Inkeys.UI.Bar.MainLayoutPolicy;
import Inkeys.UI.Bar.SurfaceLayout;
import Inkeys.UI.Bar.BottomDock;
import Inkeys.UI.Whiteboard;
import Inkeys.UI.PageControl;
import Inkeys.Window;

using namespace Inkeys::UI::UI3;

namespace
{
	int failureCount = 0;

	void Check(bool condition, std::string_view name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		if (condition) return;
		++failureCount;
		std::cerr << "FAIL whiteboard: " << name << '\n';
	}

	void TestBackgroundColorClassification()
	{
		using namespace Inkeys::Drawing::Draw3;
		struct BackgroundCase { std::uint32_t rgb; bool light; std::string_view name; };
		constexpr BackgroundCase backgrounds[]{
			{0x123B32, false, "dark green background selects the dark color memory"},
			{0x172A46, false, "dark blue background selects the dark color memory"},
			{0x000000, false, "black background selects the dark color memory"},
			{0xFFFFFF, true, "white background selects the light color memory"},
			{0xE5E7EB, true, "light gray background selects the light color memory"},
			{0xF5F1E6, true, "cream background selects the light color memory"},
			{0x808080, false, "the exact luminance threshold belongs to the dark class"},
			{0x818181, true, "gray above the luminance threshold belongs to the light class"},
			{0x00FF00, true, "green luminance is evaluated in the RGB channel order"},
			{0xFF0000, false, "red luminance is evaluated in the RGB channel order"}};
		constexpr WhiteboardPattern patterns[]{WhiteboardPattern::Blank,
			WhiteboardPattern::Dots, WhiteboardPattern::Grid};
		// 直接调用生产分类；主题纹理只影响背景绘制，不改变颜色记忆所属类别。
		for (const auto& background : backgrounds)
		for (const auto pattern : patterns)
		{
			const WhiteboardTheme theme{background.rgb, pattern};
			Check(ValidWhiteboardTheme(theme), "background classification fixtures are valid themes");
			Check(IsLightWhiteboardBackground(theme.backgroundRgb) == background.light, background.name);
		}
	}

	void TestWhiteboardBarPolicy()
	{
		using namespace Inkeys::UI::Bar;
		const auto policy = BarInstancePolicy::Whiteboard();
		Check(!policy.showMainButton && policy.layoutMode == BarLayoutMode::FixedBottomCenter
			&& !policy.draggable && !policy.dockable && policy.workspaceTrim == BarWorkspaceTrim::Whiteboard
			&& policy.actionsLive, "whiteboard toolbar has fixed geometry and live actions");
	}

	void TestWhiteboardRouteLogEdges()
	{
		using Inkeys::UI::Bar::BarRouteLogEdge;
		using Inkeys::UI::Bar::BarRouteLogState;
		BarRouteLogState state;
		constexpr struct { bool missing; BarRouteLogEdge expected; } observations[]{
			{false, BarRouteLogEdge::None}, {true, BarRouteLogEdge::Failed},
			{true, BarRouteLogEdge::None}, {true, BarRouteLogEdge::None},
			{false, BarRouteLogEdge::Recovered}, {false, BarRouteLogEdge::None}
		};
		unsigned failures = 0, recoveries = 0;
		for (const auto& sample : observations)
		{
			const auto edge = state.Observe(sample.missing);
			Check(edge == sample.expected, "route snapshot log matches the observed state edge");
			failures += edge == BarRouteLogEdge::Failed;
			recoveries += edge == BarRouteLogEdge::Recovered;
		}
		Check(failures == 1 && recoveries == 1, "one failure and one recovery across a sustained missing snapshot");
		Check(state.Observe(true) == BarRouteLogEdge::Failed, "a new route outage is logged after recovery");
	}

	void TestWhiteboardPresentationFaultLog()
	{
		const auto text = Inkeys::UI::Bar::FormatWhiteboardBarFault("Draw3 presenter runtime", 0x887A0005u);
		Check(std::string_view{text.data()} ==
			"instance=whiteboard env=whiteboard Draw3 presenter runtime failed. HRESULT=0x887A0005\n",
			"device removal log carries whiteboard instance, environment and HRESULT");
	}

	void TestCommittedWhiteboardBarObstacle()
	{
		using namespace Inkeys::Drawing::Draw3::Layers;
		LayerTable table;
		auto& controls = table.Ensure(LayerKind::Controls);
		controls.tiles.push_back({{10, 30, 100, 110}, {128, 128}});
		controls.tiles.front().mainBarBody = {20, 80, 90, 100};
		const POINT origin{-500, 100};
		const auto submit = [&](bool accept) {
			return table.Submit([](const auto&, bool) { return true; }, [accept] { return accept; });
		};
		Check(submit(true) == SubmitResult::Accepted, "initial toolbar bounds committed");
		const RECT expected{-480, 180, -410, 200};
		auto obstacle = table.CommittedWhiteboardBarOnScreen(origin);
		Check(EqualRect(&obstacle, &expected), "shape obstacle uses visible toolbar extent and window origin");
		controls.tiles.front().visible = false;
		Check(submit(false) == SubmitResult::Retry, "toolbar withdrawal rejected");
		obstacle = table.CommittedWhiteboardBarOnScreen(origin);
		Check(EqualRect(&obstacle, &expected), "rejected toolbar withdrawal preserves shape obstacle");
		Check(submit(true) == SubmitResult::Accepted, "toolbar withdrawal committed");
		obstacle = table.CommittedWhiteboardBarOnScreen(origin);
		Check(IsRectEmpty(&obstacle), "committed withdrawal clears shape obstacle");
	}

	void TestWhiteboardControlsLayout()
	{
		using Inkeys::UI::Bar::ResolveWhiteboardControlsLayout;
		for (const auto mode : {BarSizeMode::Compact, BarSizeMode::Large})
		for (const double scale : {1.0, 1.5})
		for (const LONG width : {160L, 400L, 900L})
		{
			const LONG leftEdge = std::lround(ButtonGapDip * scale) + std::lround(BarWhiteboardPaginationLeftWidth(mode) * scale);
			const LONG gap = std::lround(ButtonGapDip * scale);
			const LONG threshold = 2 * (leftEdge + gap) + width;
			const auto layout = [&](LONG screen) {
				return ResolveWhiteboardControlsLayout({screen, 720}, {width, 80}, mode, 1.0, scale);
			};
			const auto wide = layout(threshold + 100);
			Check(wide.showRightPager && wide.mainBar.left == leftEdge + gap + 50
				&& wide.leftPager.left == std::lround(ButtonGapDip * scale)
				&& wide.rightPager.right == threshold + 100 - wide.leftPager.left,
				"wide client centers toolbar between corner-anchored pagers");
			const auto highDpi = ResolveWhiteboardControlsLayout({threshold, 720}, {width, 80}, mode, 2.0, scale);
			Check(highDpi.mainBar.bottom == 710 && highDpi.leftPager.top == wide.leftPager.top - 5,
				"physical bottom inset follows screen DPI independently of UI scale");
			const auto touching = layout(threshold);
			Check(touching.showRightPager && touching.mainBar.left == leftEdge + gap,
				"toolbar with exactly one gap stays centered");
			const auto narrow = layout(threshold - 1);
			Check(!narrow.showRightPager && narrow.mainBar.left == touching.mainBar.left,
				"one pixel below the threshold reserves the left pager and hides the right pager");
			const auto overflow = layout(width);
			Check(!overflow.showRightPager && overflow.mainBar.right > width && overflow.mainBar.bottom == 715,
				"toolbar may extend past the right edge while remaining bottom anchored");
		}
	}

	void TestWhiteboardLegacyOutlines()
	{
		using namespace Inkeys::UI::Bar;
		struct Case
		{
			BarSizeMode mode;
			double scale;
			LONG barTop, pageTop, bottomGap, sideGap, leftWidth, rightWidth;
		};
		// 336de54b，屏幕 DPI 与 UI 倍率相同，可见像素按描边半开包络取整。
		constexpr Case cases[]{
			{BarSizeMode::Large,1,86,87,5,4,305,230}, {BarSizeMode::Large,1.5,130,130,8,7,458,345},
			{BarSizeMode::Compact,1,49,49,5,4,193,155}, {BarSizeMode::Compact,1.5,74,74,8,7,289,233}};
		for (const auto& c : cases)
		{
			const SIZE client{1600,640};
			const auto height = ResolveBarSizeMetrics(c.mode).barHeight;
			const auto center = ResolveBarBottomDockCenterScreenY(client.cy-c.bottomGap,height,1,c.scale);
			const auto outline = WhiteboardStrokeBounds(0,center/c.scale-height/2,320,height,1,c.scale);
			const auto docked = WhiteboardDockedBodyBounds(0,client.cy-c.bottomGap,320,height,1,c.scale);
			Check(EqualRect(&outline,&docked), "docked bounds preserve the legacy stroke outline");
			const auto layout = ResolveWhiteboardControlsLayout(client,
				{docked.right-docked.left,docked.bottom-docked.top},c.mode,c.scale,c.scale);
			Check(client.cy-layout.mainBar.top==c.barTop && client.cy-layout.mainBar.bottom==c.bottomGap,
				"toolbar stroke uses legacy dock edges at both DPIs and sizes");
			for (bool right : {false,true})
			{
				const auto& logical=right ? layout.rightPager : layout.leftPager;
				const double width=right ? BarWhiteboardPaginationWidth(c.mode) : BarWhiteboardPaginationLeftWidth(c.mode);
				auto pixels=WhiteboardStrokeBounds(0,0,width,height,1,c.scale);
				OffsetRect(&pixels,logical.left,logical.top);
				Check(client.cy-pixels.top==c.pageTop && client.cy-pixels.bottom==c.bottomGap &&
					(right ? client.cx-pixels.right : pixels.left)==c.sideGap &&
					logical.right-logical.left==(right ? c.rightWidth : c.leftWidth),
					"pager stroke uses legacy bottom, side and size metrics");
			}
		}
		// 1.2 倍 UI、150% 屏幕 DPI 的底线为 632；先除倍率再乘回会得到 632.0000000000001。
		const RECT regular = WhiteboardDockedBodyBounds(0,632,320,80,1,1.2);
		const RECT compact = WhiteboardDockedBodyBounds(0,632,320,42.5,1,1.2);
		Check(regular.top == 534 && compact.top == 579 && regular.bottom == 632 && compact.bottom == 632,
			"fractional UI scale keeps the exact integer dock line for both sizes");
	}

	void TestPageState()
	{
		using Inkeys::UI::Whiteboard::PageStateTransaction;
		using Inkeys::UI::Whiteboard::ResolvePageState;
		const auto first = ResolvePageState(1, 1, false);
		Check(first.currentPage == 1 && first.totalPage == 1
			&& !first.previousEnabled && first.pageEnabled && first.nextEnabled
			&& first.nextIsAdd,
			"first page disables previous while page and append buttons remain enabled");
		const auto changing = ResolvePageState(3, 5, true);
		Check(changing.previousEnabled && changing.pageEnabled
			&& changing.nextEnabled && !changing.previousInteractive
			&& !changing.pageInteractive && !changing.nextInteractive
			&& !changing.nextIsAdd,
			"switching locks input without changing page button visuals");
		const auto appending = ResolvePageState(1, 1, true);
		Check(appending.nextEnabled && !appending.nextInteractive
			&& appending.nextIsAdd,
			"appending keeps the add-page content while the request is in flight");
		const auto latchedArrow = ResolvePageState(3, 3, true, false);
		Check(latchedArrow.nextIsAdd == false,
			"latched next visual stays an arrow during a page transaction");
		const auto latchedAdd = ResolvePageState(3, 4, true, true);
		Check(latchedAdd.nextIsAdd,
			"latched add visual ignores intermediate page totals");
		const auto clamped = ResolvePageState(9, 4, false);
		Check(clamped.currentPage == 4 && clamped.totalPage == 4
			&& clamped.previousEnabled && clamped.nextEnabled
			&& clamped.nextIsAdd,
			"page state clamps invalid runtime values");

		PageStateTransaction append;
		(void)append.Publish(3, 3, false);
		const auto appendStart = append.Publish(3, 4, true);
		const auto appendMoved = append.Publish(4, 4, true);
		const auto appendDone = append.Publish(4, 4, false);
		Check(appendStart.nextIsAdd && appendMoved.nextIsAdd && appendDone.nextIsAdd,
			"append visual stays stable through a page transaction");

		PageStateTransaction toLast;
		(void)toLast.Publish(2, 3, false);
		const auto arrowDuringSwitch = toLast.Publish(3, 3, true);
		const auto addAfterSwitch = toLast.Publish(3, 3, false);
		Check(!arrowDuringSwitch.nextIsAdd && addAfterSwitch.nextIsAdd,
			"last-page arrow changes to add only after switching settles");

		PageStateTransaction fromFirst;
		(void)fromFirst.Publish(1, 3, false);
		const auto disabledDuringSwitch = fromFirst.Publish(2, 3, true);
		const auto enabledAfterSwitch = fromFirst.Publish(2, 3, false);
		Check(!disabledDuringSwitch.previousEnabled &&
			enabledAfterSwitch.previousEnabled,
			"previous visual stays disabled while leaving the first page");

		PageStateTransaction initialSwitch;
		const auto firstSwitch = initialSwitch.Publish(2, 5, true);
		Check(firstSwitch.currentPage == 2 && firstSwitch.totalPage == 5 &&
			firstSwitch.previousEnabled && !firstSwitch.nextIsAdd &&
			!firstSwitch.previousInteractive && !firstSwitch.pageInteractive &&
			!firstSwitch.nextInteractive,
			"first switching publish uses the real page instead of 1/1");
	}

	void TestHostedWhiteboardPageSnapshot()
	{
		using namespace Inkeys::UI::PageControl;
		PptState show;
		show.presentationActive = true;
		show.layout.showMiddlePair = true;
		Check(ResolvePptWindowMode(Surface::BottomLeft, show) == WorkspaceMode::PptCompact &&
			ResolvePptWindowMode(Surface::MiddleLeft, show) == WorkspaceMode::Hidden,
			"ordinary visibility delay keeps the active show bottom pair alive");
		show.whiteboardCovered = true;
		show.presentationVisible = true;
		for (auto role : {Surface::BottomLeft, Surface::BottomRight, Surface::MiddleLeft, Surface::MiddleRight})
			Check(ResolvePptWindowMode(role, show) == WorkspaceMode::Hidden,
				"whiteboard coverage hides every native PPT role");

		Inkeys::UI::Whiteboard::PageStateTransaction pages;
		auto first = ResolveHostedPageSnapshot({}, pages.Publish(1, 2, false), 0x123B32, 1, true, 7);
		Check(first.currentPage == 1 && first.totalPage == 2 && first.unsaved && first.generation == 7 &&
			first.backgroundRgb == 0x123B32 && first.pattern == 1 && !first.previousInteractive &&
			first.nextInteractive && !first.nextIsAdd, "host projects one consistent page and theme snapshot");
		first.menu = ResolveHostedPageMenu(0, 5, first.menu);
		first.menu = ResolveHostedPageMenu(0, 8, first.menu);
		Check(first.menu == 2 && ResolveHostedPageMenu(1, 5, first.menu) == 2 &&
			ResolveHostedPageMenu(0, 8, first.menu) == 1, "only the left pager owns More and Theme");
		const auto styled = ResolveHostedPageSnapshot(first, pages.Publish(1, 2, false), 0xFFFFFF, 2, false, 7);
		Check(styled.menu == 2 && styled.pattern == 2 && !styled.unsaved &&
			ResolveHostedPageMenu(0, 6, styled.menu) == 0 && ResolveHostedPageMenu(0, 7, styled.menu) == 0,
			"same-page style reply preserves the menu, close and minimize dismiss it");
		const auto busy = ResolveHostedPageSnapshot(styled, pages.Publish(2, 2, true), 0, 0, false, 8);
		Check(busy.menu == 0 && busy.currentPage == 2 && busy.switching && !busy.nextInteractive &&
			!busy.nextIsAdd, "changing page retires popup hits and latches its prior arrow");
	}

	void TestSceneLayout()
	{
		using namespace Inkeys::UI::Bar;
		constexpr RECT monitor{ -1920, 0, 0, 1080 };
		BarSurfaceHorizontalGroupSpec group;
		group.screenBounds = monitor;
		group.dpiScale = 1.0F;
		group.anchor = BarSurfaceHorizontalAnchor::Left;
		const auto left = ResolveBarSurfaceHorizontalGroupLayout(group, 3);
		group.anchor = BarSurfaceHorizontalAnchor::Right;
		const auto right = ResolveBarSurfaceHorizontalGroupLayout(group, 3);
		Check(left.logicalBounds.left == monitor.left + 5
			&& left.logicalBounds.bottom == monitor.bottom - 5
			&& left.logicalBounds.right - left.logicalBounds.left == 230
			&& left.logicalBounds.bottom - left.logicalBounds.top == 80,
			"UI3 group owns the standard twoTwo logical layout and anchoring");
		Check(right.logicalBounds.right == monitor.right - 5
			&& right.logicalBounds.top == left.logicalBounds.top,
			"right UI3 surface mirrors against the monitor edge");
		Check(left.widgets.size() == 3
			&& left.widgets[0].left == 5 && left.widgets[0].right == 75
			&& left.widgets[1].left == 80 && left.widgets[1].right == 150
			&& left.widgets[2].left == 155 && left.widgets[2].right == 225,
			"UI3 layout creates three equal twoTwo widget slots");
		group.dpiScale = 1.5F;
		const auto scaled = ResolveBarSurfaceHorizontalGroupLayout(group, 3);
		Check(scaled.logicalBounds.right - scaled.logicalBounds.left == 345
			&& scaled.logicalBounds.bottom - scaled.logicalBounds.top == 120,
			"shared DIP metrics resolve independently at target DPI");
	}

	void TestSurfaceLayoutContracts()
	{
		using namespace Inkeys::UI::Bar;
		BarSurfaceHorizontalGroupSpec group;
		Check(group.edgeMarginDip == ButtonGapDip
			&& group.bottomMarginDip == ButtonGapDip
			&& group.itemSizeDip == ButtonTwoSideDip
			&& group.gapDip == ButtonGapDip,
			"surface layout defaults to the shared Bar twoTwo metrics");
		Check(group.anchor == BarSurfaceHorizontalAnchor::Left,
			"surface anchor remains explicit instead of relying on Whiteboard-local geometry");
	}

	void TestWindowContracts()
	{
		using Inkeys::Window::WindowRole;
		using Inkeys::Window::EnvironmentWindowExStyle;
		Check(static_cast<unsigned>(WindowRole::PptBottomLeft)
			== static_cast<unsigned>(WindowRole::Drawpad) + 1
			&& static_cast<unsigned>(WindowRole::PptBottomRight)
			== static_cast<unsigned>(WindowRole::PptBottomLeft) + 1,
			"shared bottom page hosts follow drawpad without duplicate whiteboard roles");
		for (auto role : {WindowRole::Bar, WindowRole::PptBottomLeft})
		{
			const DWORD style = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
			Check(EnvironmentWindowExStyle(role, style) == style, "desktop controls retain their native styles");
		}
		Inkeys::Window::Service service;
		Check(service.OverlayTopmost() && !service.OverlayFullscreen(),
			"overlay defaults to topmost and non-fullscreen");
		(void)service.SetOverlayTopmost(false);
		(void)service.SetOverlayFullscreen(true);
		Check(service.OverlayFullscreen() && !service.OverlayTopmost(),
			"fullscreen mark persists independently of topmost");
		const DWORD board = EnvironmentWindowExStyle(WindowRole::Whiteboard, WS_EX_NOREDIRECTIONBITMAP);
		Check((board & WS_EX_APPWINDOW) && !(board & (WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW))
			&& (board & WS_EX_NOREDIRECTIONBITMAP), "independent whiteboard owns the taskbar button and can activate");
		for (auto role : {WindowRole::Drawpad, WindowRole::DrawpadPresentation})
		{
			const DWORD style = EnvironmentWindowExStyle(role, WS_EX_APPWINDOW | WS_EX_LAYERED);
			Check((style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) == (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)
				&& !(style & WS_EX_APPWINDOW) && (style & WS_EX_LAYERED), "desktop surfaces retain tool-window activation policy");
		}
	}
}

int RunWhiteboardUiTests()
{
	TestBackgroundColorClassification();
	TestWhiteboardBarPolicy();
	TestWhiteboardRouteLogEdges();
	TestWhiteboardPresentationFaultLog();
	TestCommittedWhiteboardBarObstacle();
	TestWhiteboardControlsLayout();
	TestWhiteboardLegacyOutlines();
	TestPageState();
	TestHostedWhiteboardPageSnapshot();
	TestSceneLayout();
	TestSurfaceLayoutContracts();
	TestWindowContracts();
	return failureCount;
}

INKEYS_SUITE("whiteboard-ui", "[pure][bar][whiteboard]", RunWhiteboardUiTests);
