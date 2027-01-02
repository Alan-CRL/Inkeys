module;

#include "../../../IdtMain.h"

#include "../../../IdtConfiguration.h"
#include "../../../IdtDraw.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include "../../../IdtState.h"
#include "../../Drawing/Draw3/Draw3.Product.h"
#include "../../Input/KeyboardShortcuts.h"
#include "../../Window/Window.Legacy.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <atomic>
#include <optional>


#include <algorithm>

module Inkeys.UI.Bar;
import :Main;
import :DrawAttribute;
import :Layout;
import :Zoom;
import :Theme;

import Inkeys.Conv.Color;
import Inkeys.Helper.Thread;
import Inkeys.Input.MouseHook;
import Inkeys.Other.Config;
import Inkeys.Window;
import Inkeys.UI.RenderPipeline;
import Inkeys.UI.StartupPreview;
import Inkeys.Startup.Progress;
import Inkeys.Display;
import Inkeys.Other.Config;
import Inkeys.UI.UI3.Material;
import Inkeys.UI.StartupPlacement;
import Inkeys.UI.Bar.LogoAppearance;
import Inkeys.Plugin.BarCatalog;
import Inkeys.Plugin.Policy;
import Inkeys.Plugin.Indicators;

using namespace Inkeys::UI::UI3;

// 初始化只读 Main 中的共享布局常量，保持 topology 与 Rendering 数值一致。
extern const double BarUiDividerRadius;
extern const double BarGeometryAttributeCompactWidth;
extern const double BarGeometryAttributeCompactScale;
extern const double BarGeometryAttributeCompactHeight;
extern const double BarGeometryAttributeThicknessButtonSize;
extern const double BarGeometryAttributeDividerCursorLightIntensity;
extern const double BarMorePanelCompactScale;
extern const double BarMorePanelCompactWidth;
extern const double BarMorePanelCompactHeight;

extern constexpr double BarGeometryAttributeShapeButtonSize = 50.0;

bool BarUISetClass::InitializeStartupPlacement(Inkeys::UI::StartupPlacement placement) noexcept
{
	// 只在渲染注册前调用，底部吸附状态通过类自身维护，不暴露 protected 字段。
	startupPlacement = Inkeys::UI::NormalizeStartupPlacement(static_cast<int>(placement));
	// floating 在此表示“折叠为单个主按钮”；居中顶栏是展开的 Floating 形态。
	const bool floating = Inkeys::UI::StartupPlacementIsFolded(startupPlacement);
	const bool docked = Inkeys::UI::StartupPlacementDocksToBottom(startupPlacement);
	barState.fold = floating;
	bottomDockMode.store(docked ? Inkeys::UI::Bar::BarBottomDockMode::BottomDocked
		: Inkeys::UI::Bar::BarBottomDockMode::Floating, memory_order_relaxed);
	bottomDockCenterMode.store(docked ? Inkeys::UI::Bar::BarBottomDockCenterMode::Centered
		: Inkeys::UI::Bar::BarBottomDockCenterMode::Free, memory_order_relaxed);
	return floating;
}

void BarUISetClass::PublishDisplaySnapshot(
	Inkeys::Display::SnapshotPtr snapshot) noexcept
{
	const auto* monitor = snapshot
		? snapshot->Find(Inkeys::UI::Bar::PptSceneMonitor()) : nullptr;
	if (!monitor && snapshot) monitor = snapshot->Primary();
	if (!monitor) return;
	const double desktopDockLine = Inkeys::Display::ResolveDesktopBottomDockLine(*monitor);
	const bool protectBottomEdge = Inkeys::Display::ShouldProtectTaskbarBottomEdge(*monitor);
	{
		lock_guard lock(pendingDisplayPublishMutex);
		// 档位在发布锁内读取：渲染线程先写 applied 再发布，任何晚到的旧档计算都无法覆盖新档倍率。
		const auto& sizeMetrics = ResolveBarSizeMetrics(NormalizeBarSizeMode(
			barStyle.appliedSizeMode.load(memory_order_acquire)));
		const double uiBaseScale = Inkeys::Display::ResolveUiScaleBase(
			*snapshot, *monitor, static_cast<Inkeys::Display::UiScaleBaseMode>(
				Inkeys::config.UI.Bar.UseTaskbarHeightAsScaleBase.load()),
			sizeMetrics.barHeight, sizeMetrics.taskbarBasicQuantity);
		// 其他屏幕或 Shell 重复采样不能重启本栏的位置动画。
		const auto previous = PendingDisplaySnapshot();
		if (previous.serial != 0
			&& EqualRect(&previous.bounds, &monitor->bounds)
			&& EqualRect(&previous.workArea, &monitor->workArea)
			&& previous.dpi == (monitor->effectiveDpiX ? monitor->effectiveDpiX : USER_DEFAULT_SCREEN_DPI)
			&& previous.uiBaseScale == uiBaseScale
			&& previous.desktopDockLine == desktopDockLine
			&& previous.protectBottomEdge == protectBottomEdge) return;
		// 奇数 serial 表示发布中；读方只接受同一偶数 serial 的完整快照。
		pendingDisplaySerial.fetch_add(1, memory_order_acq_rel);
		std::atomic_thread_fence(memory_order_release);
		pendingDisplayLeft.store(monitor->bounds.left, memory_order_relaxed);
		pendingDisplayTop.store(monitor->bounds.top, memory_order_relaxed);
		pendingDisplayRight.store(monitor->bounds.right, memory_order_relaxed);
		pendingDisplayBottom.store(monitor->bounds.bottom, memory_order_relaxed);
		pendingWorkAreaLeft.store(monitor->workArea.left, memory_order_relaxed);
		pendingWorkAreaTop.store(monitor->workArea.top, memory_order_relaxed);
		pendingWorkAreaRight.store(monitor->workArea.right, memory_order_relaxed);
		pendingWorkAreaBottom.store(monitor->workArea.bottom, memory_order_relaxed);
		pendingDisplayDpi.store(monitor->effectiveDpiX ? monitor->effectiveDpiX :
			USER_DEFAULT_SCREEN_DPI, memory_order_relaxed);
		pendingDisplayUiBaseScale.store(uiBaseScale, memory_order_relaxed);
		pendingDesktopDockLine.store(desktopDockLine, memory_order_relaxed);
		pendingProtectBottomEdge.store(protectBottomEdge, memory_order_relaxed);
		pendingDisplaySerial.fetch_add(1, memory_order_release);
	}
	UpdateRendering(false);
}

void BarUISetClass::PublishWindowDpi(UINT dpi) noexcept
{
	if (!dpi) return;
	// DPI 与任务栏基准来自同一显示快照，避免局部更新拼出跨屏混合数据。
	(void)Inkeys::Display::Refresh(Inkeys::Display::ChangeReason::Display);
	PublishDisplaySnapshot(Inkeys::Display::GetSnapshot());
}

void BarUISetClass::StartDisplayTracking()
{
	displaySubscription.Reset();
	displaySubscription = Inkeys::Display::Subscribe(
		[this](Inkeys::Display::SnapshotPtr snapshot)
		{
			// 订阅线程只发布原子目标，布局与资源仍由共享渲染线程接管。
			PublishDisplaySnapshot(std::move(snapshot));
		});
}

void BarUISetClass::StopDisplayTracking() noexcept
{
	displaySubscription.Reset();
}

namespace Inkeys::UI::Bar
{
	WNDPROC WindowProc() noexcept
	{
		return barWindowMsgCallback;
	}

	void Initialization(Inkeys::UI::StartupPlacement startupPlacement)
	{
		auto& barUISet = DesktopBarInstance();
		Inkeys::Thread::StatusGuard guard("BarInitializationClass::BarInitialization");
		Inkeys::UI::StartupPreview::SetBarStartupState(
			Inkeys::UI::StartupPreview::BarStartupState::Initializing);
		if (offSignal)
		{
			Inkeys::UI::StartupPreview::SetBarStartupState(
				Inkeys::UI::StartupPreview::BarStartupState::StoppedBeforeReady);
			return;
		}
		// 在渲染注册前锁存位置及折叠状态，角落模式从第一帧就是主按钮。
		const bool floatingStartup = barUISet.InitializeStartupPlacement(startupPlacement);
		// 初始化
		if (!InitializeWindow(barUISet))
		{
			Inkeys::UI::StartupPreview::SetBarStartupState(
				Inkeys::UI::StartupPreview::BarStartupState::WindowMissing);
			return;
		}
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::BarWindowReady);
		barUISet.ConfigureLocalizedTypography();
		InitializeUI(barUISet);
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::BarUiGraphReady);
		barUISet.StartDisplayTracking();

		barUISet.barMedia.LoadFormat();
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::BarMediaReady);

		// 初始化 按钮 们
		barUISet.barButtonSet.PresetInitialization();
		barUISet.barButtonSet.RegisterBuiltInComponents();
		// 插件的启动回调早于本线程：先把目录里已有的组件登记进来，再装载布局。
		(void)barUISet.barButtonSet.SyncPluginComponents();
		// 此后目录每次变化都唤醒各主栏实例与设置页；主栏线程结束时撤掉。
		struct PluginCatalogListener
		{
			PluginCatalogListener() { Inkeys::Plugin::GlobalBarCatalog().SetChangeListener([] { NotifyPluginBarComponentsChanged(); }); }
			~PluginCatalogListener() { Clear(); }
			void Clear() { Inkeys::Plugin::GlobalBarCatalog().SetChangeListener({}); }
		} pluginCatalogListener;
		// 策略开关同理：变化时只唤醒，主栏线程结束时撤掉。
		struct PluginPolicyListener
		{
			PluginPolicyListener() { Inkeys::Plugin::GlobalPolicyCenter().SetChangeListener([] { NotifyPluginPolicyChanged(); }); }
			~PluginPolicyListener() { Clear(); }
			void Clear() { Inkeys::Plugin::GlobalPolicyCenter().SetChangeListener({}); }
		} pluginPolicyListener;
		// 插件的状态指示器：登记表经这三个函数显示，都只入队。
		struct PluginIndicatorDisplay
		{
			PluginIndicatorDisplay()
			{
				Inkeys::Plugin::GlobalIndicators().SetDisplay({
					[](std::uint64_t key, std::uint32_t icon, std::uint32_t color, const std::wstring& text) { PublishPluginStatusIndicator(key, icon, color, text); },
					[](std::uint64_t key) { RetireStatusIndicator(key); },
					[](std::uint64_t key, double progress) { PublishStatusIndicatorProgress(key, static_cast<float>(progress), progress >= 1.0); } });
			}
			~PluginIndicatorDisplay() { Clear(); }
			void Clear() { Inkeys::Plugin::GlobalIndicators().SetDisplay({}); }
		} pluginIndicatorDisplay;
		barUISet.barButtonSet.InitializeBarLayout();
		{
			barUISet.barButtonSet.Load();
			barUISet.barButtonSet.StateUpdate();
		}
		if (floatingStartup)
		{
			// 子控件的继承仅传位置、不传透明度；首帧直接设置折叠终态，不能先淡出图标。
			for (int id = 0; id < barUISet.barButtonSet.tot; ++id)
			{
				auto* button = barUISet.barButtonSet.buttonList.Get(id);
				if (!button) continue;
				button->button.x.SetDirect(40.0);
				button->button.y.SetDirect(40.0);
				button->button.pct.SetDirect(0.0);
				if (button->button.framePct) button->button.framePct->SetDirect(0.0);
				if (button->button.frameLightPct) button->button.frameLightPct->SetDirect(0.0);
				button->icon.pct.SetDirect(0.0);
				button->pngIcon.pct.SetDirect(0.0);
				button->name.pct.SetDirect(0.0);
			}
		}
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::BarComponentsReady);
		SetContentStateUpdatesReady(true);

		barUISet.barState.PositionUpdate(barUISet.barStyle.zoom);
		(void)Inkeys::Startup::Report(Inkeys::Startup::Milestone::BarStateReady);
		if (offSignal)
		{
			SetContentStateUpdatesReady(false);
			Inkeys::UI::StartupPreview::SetBarStartupState(
				Inkeys::UI::StartupPreview::BarStartupState::StoppedBeforeReady);
			return;
		}

		namespace Keyboard = Inkeys::Input::KeyboardShortcuts;
		const auto& keys = Inkeys::config.Input.Shortcuts;
		Keyboard::SetEnabled((keys.ToggleAnnotation.load() ? Keyboard::Flag(Keyboard::Command::ToggleAnnotation) : 0U) |
			(keys.Undo.load() ? Keyboard::Flag(Keyboard::Command::Undo) : 0U) |
			(keys.RedoY.load() ? Keyboard::Flag(Keyboard::Command::RedoY) : 0U) |
			(keys.RedoShiftZ.load() ? Keyboard::Flag(Keyboard::Command::RedoShiftZ) : 0U) |
			(keys.Clear.load() ? Keyboard::Flag(Keyboard::Command::Clear) : 0U) |
			(keys.Freeze.load() ? Keyboard::Flag(Keyboard::Command::Freeze) : 0U));
		const auto keyboardStatus = Keyboard::Start();
		if ((!keyboardStatus.hookInstalled ||
			((keyboardStatus.enabledMask & Keyboard::Flag(Keyboard::Command::ToggleAnnotation)) &&
				!keyboardStatus.hotkeyRegistered)))
			Inkeys::Log::Warn(Inkeys::Log::Module::Input, "快捷键输入服务状态: hook={}, hotkey={}, hookError={}, hotkeyError={}",
				keyboardStatus.hookInstalled, keyboardStatus.hotkeyRegistered,
				keyboardStatus.hookError, keyboardStatus.hotkeyError);
		if (!Inkeys::Input::MouseHook::Start())
			Inkeys::Log::Warn(Inkeys::Log::Module::Input, "鼠标钩子安装失败，全局滚轮和栏外点击暂不可用");
		// Bar 只注册单帧回调，唯一渲染线程由 RenderPipeline 持有。
		if (!barUISet.Rendering())
		{
			SetContentStateUpdatesReady(false);
			Keyboard::Stop();
			Inkeys::Input::MouseHook::Stop();
			barUISet.StopDisplayTracking();
			return;
		}
		thread interactionThread([&]() { barUISet.Interact(); });

		// 等待

		while (!offSignal) this_thread::sleep_for(chrono::milliseconds(100));
		SetContentStateUpdatesReady(false);
		// 退出阶段插件陆续撤掉组件，不再为它们唤醒正在收尾的界面线程。
		pluginCatalogListener.Clear();
		pluginPolicyListener.Clear();
		pluginIndicatorDisplay.Clear();
		// 先停止输入生产者，再由窗口线程撤销计时器、Raw Input 与 capture。
		Keyboard::Stop();
		Inkeys::Input::MouseHook::Stop();
		// 退出信号与普通渲染请求共用代次通知，唤醒真正休眠的渲染线程。
		barUISet.frameSignals.wait.Notify();
		Inkeys::UI::RenderPipeline::WakeForStop();

		// 输入 worker 在无手势时无限休眠；退出必须显式唤醒同一个事件邮箱。
		Inkeys::UI::UI3::WakeInteractionWorker();
		if (interactionThread.joinable()) interactionThread.join();
		barUISet.StopDisplayTracking();
		barUISet.StopRendering();
		if (Inkeys::UI::StartupPreview::GetBarStartupState()
			!= Inkeys::UI::StartupPreview::BarStartupState::FirstFrameCommitted)
			Inkeys::UI::StartupPreview::SetBarStartupState(
				Inkeys::UI::StartupPreview::BarStartupState::StoppedBeforeReady);

		return;
	}

	bool InitializeWindow(BarUISetClass& barUISet)
	{
		// 创建窗口失败时不能继续启动输入与渲染线程。
		HWND window = floating_window;
		if (!window || !IsWindow(window)) return false;

		barUISet.barWindow.x = 0;
		barUISet.barWindow.y = 0;
		const auto displaySnapshot = Inkeys::Display::GetSnapshot();
		const auto* monitor = displaySnapshot ? displaySnapshot->Primary() : nullptr;
		const RECT monitorBounds = monitor ? monitor->bounds :
			RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
		barUISet.barWindow.w = (std::max)(1L, monitorBounds.right - monitorBounds.left);
		barUISet.barWindow.h = (std::max)(1L, monitorBounds.bottom - monitorBounds.top);
		barUISet.barWindow.pct = 255;
		// 真实窗口范围由首帧 ULW 原子提交，初始化阶段不再短暂覆盖整张屏幕。
		RECT bounds{ monitorBounds.left, monitorBounds.top,
			monitorBounds.left + 1, monitorBounds.top + 1 };
		// 预缩放仅用于首帧前防闪；失败时仍由首帧 ULW 提交真实窗口范围。
		(void)Inkeys::Window::GetService().SetBounds(
			Inkeys::Window::WindowRole::Bar, bounds);

		return true;
	}
	void InitializeBarStyle(BarUISetClass& barUISet)
	{
		// 启动尺寸在缩放与首帧几何之前落地，任务栏基准和首帧布局都按同一档位解析。
		barUISet.barStyle.appliedSizeMode.store(static_cast<int>(NormalizeBarSizeMode(
			barUISet.barStyle.requestedSizeMode.load(std::memory_order_acquire))),
			std::memory_order_release);
		// 启动配置已在初始化线程之前发布，首帧直接采用该目标。
		const bool darkStyle = barUISet.barStyle.requestedDarkStyle.load(
			std::memory_order_acquire);
		barUISet.barStyle.darkStyle = darkStyle;
		barUISet.barStyle.backgroundOpacity = barUISet.barStyle.requestedBackgroundOpacity.load();
		barUISet.barStyle.contentOpacity = barUISet.barStyle.requestedContentOpacity.load();
		// 外部图元使用宿主缩放；不能把进程主题来源改绑到短寿命的外部实例。
		if (barUISet.specTarget.Kind() == FrameTargetKind::GdiCompatibleBitmap) SetThemeStyleSource(&barUISet.barStyle);
	}
	void InitializeUI(BarUISetClass& barUISet)
	{
		InitializeBarStyle(barUISet);
		if (barUISet.specTarget.Kind() == FrameTargetKind::GdiCompatibleBitmap)
			Inkeys::UI::Bar::Zoom::Initialize(barUISet);
		const bool darkStyle = barUISet.barStyle.darkStyle;
		// 首帧几何直接按已落地的界面尺寸构建，避免先显示大尺寸再收缩。
		const auto& startupSizeMetrics = ResolveBarSizeMetrics(NormalizeBarSizeMode(
			barUISet.barStyle.appliedSizeMode.load(std::memory_order_acquire)));
		// 定义主按钮的位置（Inkeys2 兼容模式）
		double mainX, mainY;
		{
			mainX = static_cast<double>(barUISet.barWindow.x + barUISet.barWindow.w - 80 - 50) / barUISet.barStyle.zoom;
			mainY = static_cast<double>(barUISet.barWindow.y + barUISet.barWindow.h - 80 - 200) / barUISet.barStyle.zoom;
		}
		if (Inkeys::UI::StartupPlacementIsFolded(barUISet.startupPlacement))
		{
			const auto snapshot = Inkeys::Display::GetSnapshot();
			const auto* monitor = snapshot ? snapshot->Primary() : nullptr;
			if (monitor)
			{
				const RECT visible = Inkeys::UI::ResolveStartupPlacementBounds(
					barUISet.startupPlacement, monitor->bounds, monitor->workArea,
					startupSizeMetrics.mainButtonSide + ButtonFrameThicknessDip,
					startupSizeMetrics.mainButtonSide + ButtonFrameThicknessDip,
					barUISet.barStyle.zoom, barUISet.barStyle.dpiZoom);
				mainX = ((static_cast<double>(visible.left) + visible.right) / 2.0
					- monitor->bounds.left) / barUISet.barStyle.zoom;
				mainY = ((static_cast<double>(visible.top) + visible.bottom) / 2.0
					- monitor->bounds.top) / barUISet.barStyle.zoom;
			}
		}
		// 定义 UI 控件
		{
			// 背景层
			{
				auto word = make_shared<UiWordClass>(700.0, 150.0, 1200.0, 300.0, L"", 30.0, GetThemeColor(ThemeColorEnum::TextPrimary));
				word->content.Initialization(IW(I18nKey.UI.Bar.Errors.TransparentBackgroundWarning));
				word->pct.Initialization(0.0);
				word->enable.Initialization(true);
				barUISet.wordMap[BarUISetWordEnum::BackgroundWarning] = word;
			}

			// 主按钮
			{
				auto superellipse = make_shared<UiSuperellipseClass>(mainX, mainY,
					startupSizeMetrics.mainButtonSide, startupSizeMetrics.mainButtonSide, 3.0, 1.0, GetThemeColor(ThemeColorEnum::Surface), GetThemeColor(ThemeColorEnum::SurfaceFrame));
				superellipse->pct.Initialization(BarMainButtonCollapsedFillOpacity);
				superellipse->framePct = UiPctClass(0.18);
				superellipse->frameRendering = UiFrameRenderingEnum::PointLight;
				superellipse->frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
				superellipse->enable.Initialization(true);
				barUISet.superellipseMap[BarUISetSuperellipseEnum::MainButton] = superellipse;

				{
					auto svg = make_shared<UiSVGClass>(0.0, 0.0, nullopt, nullopt);
					svg->InitializationFromResource(L"UI", L"logo1");
					barUISet.ConfigureLogoAppearance(*svg, BarLogoAppearance::Resolve(0.0, 0.0, 0));
					// Logo 与主按钮等高，小尺寸按 42.5/80 同比缩小。
					svg->SetWH(nullopt, startupSizeMetrics.mainButtonSide);
					svg->enable.Initialization(true);
					barUISet.svgMap[BarUISetSvgEnum::logo1] = svg;
				}
			}
			// 主栏
			{
				auto shape = make_shared<UiShapeClass>(0.0, 0.0,
					startupSizeMetrics.mainButtonSide, startupSizeMetrics.barHeight,
					startupSizeMetrics.barCornerRadius, startupSizeMetrics.barCornerRadius,
					ButtonFrameThicknessDip,
					GetThemeColor(ThemeColorEnum::Surface),
					GetThemeColor(ThemeColorEnum::SurfaceFrame));
				const bool foldedStartup = barUISet.barState.fold;
				shape->pct.Initialization(foldedStartup ? 0.0 : BarMainBarFillOpacity);
				shape->framePct = UiPctClass(foldedStartup ? 0.0 : BarMainBarFrameOpacity);
				shape->frameRendering = UiFrameRenderingEnum::PointLight;
				shape->frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
				shape->w.mod = UiValueModeEnum::Variable;
				shape->h.mod = UiValueModeEnum::Variable;
				shape->enable.Initialization(true);
				barUISet.shapeMap[BarUISetShapeEnum::MainBar] = shape;

				// 更多浮层沿用属性面板的 Surface、边框与点光风格。
				{
					auto panel = make_shared<UiShapeClass>(
						0.0, 0.0, BarMorePanelCompactWidth,
						BarMorePanelCompactHeight, 8.0 * BarMorePanelCompactScale,
						8.0 * BarMorePanelCompactScale, BarMorePanelCompactScale,
						GetThemeColor(ThemeColorEnum::Surface),
						GetThemeColor(ThemeColorEnum::SurfaceFrame));
					panel->pct.Initialization(0.0);
					panel->framePct = UiPctClass(0.0);
					panel->frameRendering = UiFrameRenderingEnum::PointLight;
					panel->frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
					panel->w.mod = UiValueModeEnum::Variable;
					panel->h.mod = UiValueModeEnum::Variable;
					panel->enable.Initialization(true);
					barUISet.shapeMap[BarUISetShapeEnum::MorePanel] = panel;

					auto divider = make_shared<UiShapeClass>(
						0.0, 0.0, 1.0, 1.0, 0.5, 0.5, 1.0,
						GetThemeColor(ThemeColorEnum::SurfaceFrame), nullopt);
					divider->pct.Initialization(0.0);
					divider->enable.Initialization(true);
					barUISet.shapeMap[BarUISetShapeEnum::MorePanelDivider] = divider;

					auto close = make_shared<UiShapeClass>(
						0.0, 0.0, 30.0, 30.0, 4.0, 4.0, 1.0,
						GetThemeColor(ThemeColorEnum::PressedFill), nullopt);
					close->pct.Initialization(0.0);
					close->framePct = UiPctClass(0.0);
					close->enable.Initialization(true);
					barUISet.shapeMap[BarUISetShapeEnum::MorePanelCloseHit] = close;

					auto closeSvg = make_shared<UiSVGClass>(
						0.0, 0.0, GetThemeColor(ThemeColorEnum::IconPrimary), nullopt);
					closeSvg->InitializationFromResource(L"UI", L"barCloseSmall");
					closeSvg->SetWH(18.0, 18.0);
					closeSvg->pct.Initialization(0.0);
					closeSvg->enable.Initialization(true);
					barUISet.svgMap[BarUISetSvgEnum::MorePanelClose] = closeSvg;
				}

				// 绘制属性（一级菜单）
				{
					Inkeys::UI::Bar::InitializeDrawAttribute({barUISet.shapeMap, barUISet.svgMap, barUISet.wordMap, barUISet.pngMap},
						{darkStyle, {}, [](ThemeColorEnum role) { return GetThemeColor(role); }}, GetPenColor(), [&]
						{
						barUISet.colorPicker.SetLabels({
							IW(I18nKey.UI.Bar.ColorPicker.RedChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.GreenChannelLabel),
							IW(I18nKey.UI.Bar.ColorPicker.BlueChannelLabel), IW(I18nKey.UI.Bar.ColorPicker.OpacityLabel)},
							IW(I18nKey.UI.Bar.ColorPicker.HoldColorLabel));
						});

					// 几何属性（一级菜单）
					{
						auto panel = make_shared<UiShapeClass>(
							0.0, 0.0,
							BarGeometryAttributeCompactWidth,
							BarGeometryAttributeCompactHeight,
							8.0 * BarGeometryAttributeCompactScale,
							8.0 * BarGeometryAttributeCompactScale,
							BarGeometryAttributeCompactScale,
							GetThemeColor(ThemeColorEnum::Surface),
							GetThemeColor(ThemeColorEnum::SurfaceFrame));
						panel->pct.Initialization(0.0);
						panel->framePct = UiPctClass(0.0);
						panel->frameRendering = UiFrameRenderingEnum::PointLight;
						panel->frameLightColor = UiFrameLightColorEnum::PenWhenDrawing;
						panel->w.mod = UiValueModeEnum::Variable;
						panel->h.mod = UiValueModeEnum::Variable;
						panel->enable.Initialization(true);
						barUISet.shapeMap[BarUISetShapeEnum::GeometryAttributeBar] = panel;

						auto InitializeGeometryButton = [&](BarUISetShapeEnum shapeType,
							BarUISetWordEnum wordType, const wstring& text,
							double size, double fontSize)
							{
								auto button = make_shared<UiShapeClass>(
									0.0, 0.0, size, size, 4.0, 4.0, 1.0,
									GetThemeColor(ThemeColorEnum::PressedFill),
									GetThemeColor(ThemeColorEnum::TextPrimary));
								button->pct.Initialization(0.0);
								button->framePct = UiPctClass(0.0);
								button->frameLightPct = UiPctClass(0.0);
								button->frameRendering = UiFrameRenderingEnum::PointLight;
								button->framePrimaryLightEnabled = false;
								button->frameCursorLightIntensityScale =
									ButtonCursorLightIntensity;
								button->frameLightCursorLightIntensityScale =
									ButtonLightCursorLightIntensity;
								button->enable.Initialization(true);
								barUISet.shapeMap[shapeType] = button;

								auto word = make_shared<UiWordClass>(
									0.0, 0.0, size, size, text, fontSize,
									GetThemeColor(ThemeColorEnum::TextPrimary));
								word->pct.Initialization(0.0);
								word->enable.Initialization(true);
								barUISet.wordMap[wordType] = word;
							};
						InitializeGeometryButton(
							BarUISetShapeEnum::GeometryAttributeBar_StraightLine,
							BarUISetWordEnum::GeometryAttributeBar_StraightLine,
							IW(I18nKey.UI.Bar.GeometryAttributes.StraightLineLabel),
							BarGeometryAttributeShapeButtonSize, 11.0);
						InitializeGeometryButton(
							BarUISetShapeEnum::GeometryAttributeBar_Rectangle,
							BarUISetWordEnum::GeometryAttributeBar_Rectangle,
							IW(I18nKey.UI.Bar.GeometryAttributes.RectangleLabel),
							BarGeometryAttributeShapeButtonSize, 11.0);

						auto InitializeGeometryShapeSvg = [&](BarUISetSvgEnum svgType,
							const wchar_t* resourceName)
							{
								auto icon = make_shared<UiSVGClass>(
									0.0, 0.0,
									GetThemeColor(ThemeColorEnum::IconPrimary),
									GetThemeColor(ThemeColorEnum::IconPrimary));
								icon->InitializationFromResource(L"UI", resourceName);
								icon->SetWH(28.0, 28.0);
								icon->pct.Initialization(0.0);
								icon->enable.Initialization(true);
								barUISet.svgMap[svgType] = icon;
							};
						InitializeGeometryShapeSvg(
							BarUISetSvgEnum::GeometryAttributeBar_StraightLine,
							L"barShapeStraightLine");
						InitializeGeometryShapeSvg(
							BarUISetSvgEnum::GeometryAttributeBar_Rectangle,
							L"barShapeRectangle");

						auto divider = make_shared<UiShapeClass>(
							0.0, 0.0, BarUiDividerWidth, BarUiDividerWidth,
							BarUiDividerRadius, BarUiDividerRadius, 1.0,
							GetThemeColor(ThemeColorEnum::SurfaceFrame),
							GetThemeColor(ThemeColorEnum::SurfaceFrame));
						divider->pct.Initialization(0.0);
						divider->framePct = UiPctClass(0.0);
						divider->frameLightPct = UiPctClass(0.0);
						divider->frameRendering = UiFrameRenderingEnum::PointLight;
						divider->frameLightColor = UiFrameLightColorEnum::Frame;
						divider->framePrimaryLightEnabled = false;
						divider->frameCursorLightIntensityScale =
							BarGeometryAttributeDividerCursorLightIntensity;
						divider->enable.Initialization(true);
						barUISet.shapeMap[
							BarUISetShapeEnum::GeometryAttributeBar_Divider] = divider;

						const BarUISetShapeEnum thicknessShapes[] =
						{
							BarUISetShapeEnum::GeometryAttributeBar_ThicknessFine,
							BarUISetShapeEnum::GeometryAttributeBar_ThicknessMedium,
							BarUISetShapeEnum::GeometryAttributeBar_ThicknessCoarse,
						};
						const BarUISetWordEnum thicknessWords[] =
						{
							BarUISetWordEnum::GeometryAttributeBar_ThicknessFineNumber,
							BarUISetWordEnum::GeometryAttributeBar_ThicknessMediumNumber,
							BarUISetWordEnum::GeometryAttributeBar_ThicknessCoarseNumber,
						};
						for (size_t index = 0; index < 3; ++index)
							InitializeGeometryButton(thicknessShapes[index],
								thicknessWords[index], L"",
								BarGeometryAttributeThicknessButtonSize, 10.0);

						// 关闭按钮与下排粗细按钮共用 30 DIP 交互尺寸和通用点光样式。
						{
							auto close = make_shared<UiShapeClass>(
								0.0, 0.0,
								BarGeometryAttributeThicknessButtonSize,
								BarGeometryAttributeThicknessButtonSize,
								4.0, 4.0, 1.0,
								GetThemeColor(ThemeColorEnum::PressedFill),
								nullopt);
							close->pct.Initialization(0.0);
							close->framePct = UiPctClass(0.0);
							close->frameLightPct = UiPctClass(0.0);
							close->frameRendering = UiFrameRenderingEnum::PointLight;
							close->framePrimaryLightEnabled = false;
							close->frameCursorLightIntensityScale =
								ButtonCursorLightIntensity;
							close->frameLightCursorLightIntensityScale =
								ButtonLightCursorLightIntensity;
							close->enable.Initialization(true);
							barUISet.shapeMap[
								BarUISetShapeEnum::GeometryAttributeBar_Close] = close;

							auto closeSvg = make_shared<UiSVGClass>(
								0.0, 0.0,
								GetThemeColor(ThemeColorEnum::IconPrimary),
								nullopt);
							closeSvg->InitializationFromResource(L"UI", L"barCloseSmall");
							closeSvg->SetWH(18.0, 18.0);
							closeSvg->pct.Initialization(0.0);
							closeSvg->enable.Initialization(true);
							barUISet.svgMap[
								BarUISetSvgEnum::GeometryAttributeBar_Close] = closeSvg;
						}
					}
				}
			}
		}
		const double lightMaterial = darkStyle ? 0.0 : 1.0;
		for (auto& [key, shape] : barUISet.shapeMap)
			shape->lightMaterial = lightMaterial;
		for (auto surface : {
			BarUISetShapeEnum::MainBar, BarUISetShapeEnum::MorePanel,
			BarUISetShapeEnum::DrawAttributeBar,
			BarUISetShapeEnum::DrawAttributeBar_PenTypeMenu,
			BarUISetShapeEnum::DrawAttributeBar_ThicknessPreviewPopupSurface,
			BarUISetShapeEnum::DrawAttributeBar_ThicknessAnnotationPopup,
			BarUISetShapeEnum::DrawAttributeBar_ThicknessOverflowPopup,
			BarUISetShapeEnum::GeometryAttributeBar })
		{
			auto shape = barUISet.shapeMap[surface];
			shape->themeSurface = true;
			shape->fill->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface));
			shape->frame->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::SurfaceFrame));
		}
		// 主栏与主按钮常驻在课件上方，浅色端提高填充透明度避免深色背景透出发灰；弹出面板保持原值。
		barUISet.shapeMap[BarUISetShapeEnum::MainBar]->lightFillOpacityScale =
			ThemeMaterial::LightResidentSurfaceOpacityScale;
		barUISet.shapeMap[BarUISetShapeEnum::MainBar]->residentSurface = true;
		auto mainButton = barUISet.superellipseMap[BarUISetSuperellipseEnum::MainButton];
		mainButton->themeSurface = true;
		mainButton->lightFillOpacityScale = ThemeMaterial::LightResidentSurfaceOpacityScale;
		mainButton->residentSurface = true;
		mainButton->lightMaterial = barUISet.barState.fold ? 0.0 : lightMaterial;
		mainButton->fill->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::Surface));
		mainButton->frame->SetDirect(GetThemeColor(ThemeModeEnum::Dark, ThemeColorEnum::SurfaceFrame));

	}
}
