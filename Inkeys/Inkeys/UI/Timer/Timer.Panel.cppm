// 计时器面板：正式集成的那扇窗口。绘制全在 Timer.Scene.cppm，这里只剩
// "什么时候画什么"——消息循环、排帧、状态机、命中、窗口尺寸、全屏换窗。
//
// 这份代码的前身是 C:\InkeysTimer 里的独立预览程序：先在预览里把动画和交互逐帧验证完，
// 再原样搬进仓库，所以这里不是"重写一遍"，是同一份。搬动只做了三件事：
// 改名、拆掉拍摄用的钩子（慢放系数、窗口探针属性、主题切换热键）、接上线程生命周期。
//
// 一扇面板 = 一条自己的线程：DComp 的 device、swapchain 和消息循环都归它
// （宿主的 D3D device 不能跨线程用），对外只有 Open/Close/IsOpen/Toggle 四个函数。
module;

#include <atomic>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wrl/client.h>

#include "../Bar/Bar.ThemeMaterial.h"
#include "Timer.Host.h"

export module Inkeys.UI.Timer.Panel;

import Inkeys.UI.Timer.Layout;
import Inkeys.UI.Timer.Model;
import Inkeys.UI.Timer.Surface;
import Inkeys.UI.Timer.Scene;
import Inkeys.UI.Wheel.Picker;

using Microsoft::WRL::ComPtr;

namespace L = Inkeys::UI::Timer::Layout;
namespace M = Inkeys::UI::Timer;
namespace W = Inkeys::UI::Wheel;
namespace S = Inkeys::UI::Timer::Scene;

namespace Inkeys::UI::Timer::Panel
{
	// 面板外面留给阴影/描边的空白（DIP）。窗口比面板大这么多，绘制原点也在这上面。
	constexpr double PanelMarginDip = 28.0;

	// 命中的动作表在 Scene 里：按钮点了算不算数由绘制侧那张 Modes 决定，两处共用一份。
	using Action = S::Action;
	using Modes = S::Modes;
	using S::ActionEnabled;
	using S::FullscreenBox;
	using S::ModesFor;

	inline double NowSeconds() noexcept
	{
		static LARGE_INTEGER frequency = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return f; }();
		LARGE_INTEGER counter{};
		QueryPerformanceCounter(&counter);
		return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
	}

	// 临界阻尼追赶：不过冲，dt 抖动也不发散。omega=18 与其他动画同一档，约 250 ms 落位。
	inline void Chase(double& value, double& velocity, double target, double dtSeconds,
		double omega = 18.0) noexcept
	{
		if (!(dtSeconds > 0.0)) return;
		const double accel = omega * omega * (target - value) - 2.0 * omega * velocity;
		velocity += accel * dtSeconds;
		value += velocity * dtSeconds;
	}

	inline bool Chasing(double value, double velocity, double target) noexcept
	{
		return std::abs(target - value) > 0.05 || std::abs(velocity) > 0.5;
	}

	inline double SmoothStep(double t) noexcept
	{
		t = std::clamp(t, 0.0, 1.0);
		return t * t * (3.0 - 2.0 * t);
	}

	inline L::Box LerpBox(const L::Box& from, const L::Box& to, double t) noexcept
	{
		return L::Box{ from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t,
			from.w + (to.w - from.w) * t, from.h + (to.h - from.h) * t };
	}

	// 收起通道上的当前表面：面板盒 → 卡片盒，走的是 DrawPanel 里同一条变换。
	// 窗口尺寸直接跟这条曲线走，就不会有"动画完了猛地一缩"的跳。
	inline L::Box MorphSurface(double cardProgress) noexcept
	{
		const auto panel = L::ComputePanel().surface;
		const auto card = L::ComputeCard().surface;
		const L::Box cardBox{ panel.x + (panel.w - card.w) / 2.0,
			panel.y + (panel.h - card.h) / 2.0, card.w, card.h };
		return LerpBox(panel, cardBox, SmoothStep(cardProgress));
	}

	// 呈现面已经搬到仓库里（UI/Timer/Timer.Surface.cppm）：预览这边只留一层转发，
	// 这样 run.bat + verify6 跑的就是正式集成要用的那份代码。
	struct DeviceResources
	{
		M::Surface surface;

		bool Create(HWND hwnd, bool useComposition = true)
		{
			RECT client{};
			GetClientRect(hwnd, &client);
			M::SurfaceDesc desc;
			desc.hwnd = hwnd;
			desc.device = nullptr;
			desc.widthPx = client.right - client.left;
			desc.heightPx = client.bottom - client.top;
			desc.composition = useComposition;
			return surface.Create(desc);
		}

		ID2D1Factory1* D2DFactory() const noexcept { return surface.D2DFactory(); }
		ID2D1DeviceContext* Context() const noexcept { return surface.Context(); }
		IDWriteFactory* Write() const noexcept { return surface.Write(); }
		bool Composition() const noexcept { return surface.Composition(); }
		bool Resize(HWND hwnd) { return surface.Resize(hwnd); }
		bool RecreateTarget() { return surface.RecreateTarget(); }
		bool Present() { return surface.Present(); }
		void ClearTransparent() { surface.ClearTransparent(); }
	};

	struct HitResult
	{
		Action action = Action::None;
		int index = -1;
	};

	// 选中态指示块：位置、透明度各一条弹簧。tab 与 chip 各一套，切换时整块滑过去。
	struct SlideIndicator
	{
		double position = 0.0;
		double velocity = 0.0;
		double alpha = 0.0;
		double alphaVelocity = 0.0;
		bool primed = false;
	};

	struct AppState
	{
		DeviceResources device;
		M::Model model;
		W::Column columns[L::WheelCount];
		double lightWeight = 0.0;
		bool showCard = false;
		// 全屏：整屏铺纯色，中间摆一张放大版的收起态卡片。没有暗化层、没有大号数字，
		// 就是"把卡片怼到脸上"这一件事。进出只有一段：换窗口的同时面板一边收成卡片、
		// 一边推到屏心（stageMix = SmoothStep(card)，跟静置收起同一条弹簧）。
		bool stage = false;
		bool stageWant = false;      // 想不想在全屏（点击立刻翻，窗口尺寸等卡片落位）
		double stageMix = 0.0;       // 0 = 卡片在原位，1 = 卡片在屏心
		double stageFromX = 0.0;     // 进全屏前卡片中心的屏幕坐标（相对显示器左上角，DIP）
		double stageFromY = 0.0;
		int stageMonitorX = 0;       // 那块显示器在桌面上的原点（像素），退全屏时把窗口放回去用
		int stageMonitorY = 0;
		// 收起形态：0 = 面板，1 = 三格卡。模型管"静置 6 秒"的判定，这条弹簧管形态，
		// 于是"点全屏"和"不碰自动收起"共用同一条通道。
		double card = 0.0;
		double cardVelocity = 0.0;
		// 全局透明度乘子：收起过渡时面板件淡出、卡片内容淡入，各自一个值。
		double fade = 1.0;
		SlideIndicator tabSlide;
		SlideIndicator chipSlide;
		bool dragging = false;
		int dragColumn = -1;
		L::ShapeId hotShape = L::ShapeId::None;
		M::TickResult lastTick{};
		bool anyActive = false;
		int lastDisplay = -1;

		void Initialization()
		{
			model.Initialization();
			columns[0].Initialization(99, 0);
			columns[1].Initialization(59, 5);
			columns[2].Initialization(59, 0);
			SyncColumnsFromModel(false);
			(void)model.NotifyActivity(NowSeconds());

			const auto panel = L::ComputePanel();
			const int segment = std::clamp(static_cast<int>(model.Segment()), 0, L::TabCount - 1);
			tabSlide.position = panel.tabs[segment].x;
			tabSlide.alpha = 1.0;
			tabSlide.primed = true;
			chipSlide.primed = true;
			const int preset = model.PresetIndex();
			if (preset >= 0 && preset < L::ChipCount)
			{
				chipSlide.position = panel.chips[preset].x;
				chipSlide.alpha = 1.0;
			}
		}

		void SyncColumnsFromModel(bool animate)
		{
			// 显示值随分段变化：倒计时看剩余，秒表看已用，时钟看墙上时间。
			const int total = model.DisplaySeconds();
			(void)columns[0].SetValue(total / 3600, animate);
			(void)columns[1].SetValue((total % 3600) / 60, animate);
			(void)columns[2].SetValue(total % 60, animate);
		}

		void SyncModelFromColumns(double now)
		{
			// 只有设定态才把滚轮位置写回模型：否则运行中的"剩余"会被当成新设定。
			if (model.State() != M::RunState::Setup) return;
			const int total = W::ComposeSeconds(columns[0].Target(), columns[1].Target(),
				columns[2].Target());
			(void)model.SetTotalSeconds(total <= 0 ? 0 : total, now);
		}
	};

	struct Window
	{
		AppState app;
		HWND hwnd = nullptr;
		double scale = 1.0;
		double lastNow = 0.0;
		bool ticking = false;
		bool idleTicking = false;
		// 窗口当前物理尺寸；收起/展开要跟着表面走，不能只缩画面。
		int windowW = 0, windowH = 0;
		// 窗口比"面板坐标系"小多少（DIP）：绘制时整体平移，命中检测反向减回来。
		double shiftX = 0.0, shiftY = 0.0;
		// 按下时记住光标，用来区分"点击"和"拖动"——拖动不算展开条件。
		bool pressActive = false;
		bool pressMovable = false;
		POINT pressScreen{};
		// 上一次设过的窗口区域，键是表面盒 + scale；没变就别每帧重建 HRGN。
		L::Box regionBox{};
		double regionScale = 0.0;
		bool regionValid = false;
		bool stageWindow = false;
		double stageWDip = 0.0, stageHDip = 0.0;
		HWND stageReturnFocus = nullptr;

		void Render();
		void Frame();
		void EnsureTick(bool need);
		void EnsureIdleTick(bool need);
		// 窗口跟着表面走：尺寸逐帧跟曲线，别在动画结束时一步到位。
		void SyncWindow();
		// 把窗口裁成"表面 + 投影外扩"，剩下的留白不属于这扇窗，点击直接落到下面那个进程。
		void UpdateRegion(const L::Box& surface);
		void OnPointer(int x, int y, bool down, bool up);
		void EnterStage(double now);
		void ExitStage(double now);
	};

	extern Window* g_window;
	LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

	// ---- 宿主入口 ----
	// 一扇面板 = 一条自己的线程：DComp 的 device、swapchain 和消息循环都归它，
	// 跟 StartupPreview 一个套路（宿主的 D3D device 不能跨线程用）。
	// 宿主线程只碰这四个函数，别的都在面板线程里。
	export void Open(const HostServices& host) noexcept;
	export void Close() noexcept;
	export [[nodiscard]] bool IsOpen() noexcept;
	export void Toggle(const HostServices& host) noexcept;

	// 响铃：仓库里没有音频设施，先用系统提示音。倒计时归零那一下响一次，
	// 没人确认就每秒再响一次（模型自己维护 Ringing 状态）。
	// 将来换主题音（打包 wav 资源、走 PlaySoundW）只改这一个函数。
	inline void RingOnce() noexcept
	{
		MessageBeep(MB_ICONASTERISK);
	}

	namespace
	{
		// 跨线程只走这几个原子 + 一个句柄：Window 里的字段全在面板线程上，宿主不去读。
		std::atomic<HWND> g_windowHandle{ nullptr };
		std::atomic<bool> g_open{ false };
		HostServices g_host{};
		HANDLE g_thread = nullptr;
		DWORD g_threadId = 0;
	}

	HitResult Classify(L::ShapeId id) noexcept
	{
		HitResult result;
		const int raw = static_cast<int>(id);
		const int tabBase = static_cast<int>(L::ShapeId::TabCountdown);
		const int chipBase = static_cast<int>(L::ShapeId::Chip0);
		const int wheelBase = static_cast<int>(L::ShapeId::Wheel0);
		if (raw >= tabBase && raw < tabBase + L::TabCount) { result.action = Action::Tab; result.index = raw - tabBase; }
		else if (raw >= chipBase && raw < chipBase + L::ChipCount) { result.action = Action::Chip; result.index = raw - chipBase; }
		else if (raw >= wheelBase && raw < wheelBase + L::WheelCount) { result.action = Action::Wheel; result.index = raw - wheelBase; }
		else if (id == L::ShapeId::Play) result.action = Action::Play;
		else if (id == L::ShapeId::Reset) result.action = Action::Reset;
		else if (id == L::ShapeId::Fullscreen) result.action = Action::Fullscreen;
		else if (id == L::ShapeId::Close) result.action = Action::Close;
		else if (id == L::ShapeId::Surface || id == L::ShapeId::Title) result.action = Action::Surface;
		return result;
	}

	int ToDip(int pixel, double scale, double shift) noexcept
	{
		return static_cast<int>(std::lround(pixel / scale - PanelMarginDip - shift));
	}

	void Window::EnsureTick(bool need)
	{
		if (need && !ticking)
		{
			SetTimer(hwnd, 1, 16, nullptr);
			ticking = true;
		}
		else if (!need && ticking)
		{
			KillTimer(hwnd, 1);
			ticking = false;
		}
	}

	// 静置判定得有个心跳去发现"已经 6 秒没人碰了"。250 ms 一根针，
	// 一旦开始收，Frame 会把它换回 16 ms 那根，动画照样是满帧。
	void Window::EnsureIdleTick(bool need)
	{
		if (need && !idleTicking)
		{
			SetTimer(hwnd, 2, 250, nullptr);
			idleTicking = true;
		}
		else if (!need && idleTicking)
		{
			KillTimer(hwnd, 2);
			idleTicking = false;
		}
	}

	// 窗口尺寸 = 当前表面尺寸 + 2 × 投影留白，锚在窗口中心。
	// 逐帧跟表面的动画曲线走（MorphSurface 与 DrawPanel 同一条），不等到动画结束才动窗口：
	// 一步到位那种"缩"就是用户看到的"跳"。
	void Window::SyncWindow()
	{
		// 全屏：窗口就是整块显示器，留白和 shift 都不存在。
		if (app.stage)
		{
			if (!stageWindow)
			{
				MONITORINFO info{};
				info.cbSize = sizeof(info);
				GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info);
				const auto& rc = info.rcMonitor;
				stageWindow = true;
				stageWDip = (rc.right - rc.left) / scale;
				stageHDip = (rc.bottom - rc.top) / scale;
				windowW = rc.right - rc.left;
				windowH = rc.bottom - rc.top;
				shiftX = 0.0;
				shiftY = 0.0;
				// 整屏都是我们的（点击用来退出），窗口区域整个撤掉。
				SetWindowRgn(hwnd, nullptr, TRUE);
				regionValid = false;
				SetWindowPos(hwnd, HWND_TOPMOST, rc.left, rc.top, windowW, windowH,
					SWP_NOACTIVATE);
			}
			return;
		}
		if (stageWindow)
		{
			stageWindow = false;
			windowW = 0;
			windowH = 0;
			// 换回面板窗口时把位置定在进全屏前那一眼（stageFrom），不能顺手保留当前的
			// 中心——现在那个中心是屏心，面板会掉到屏幕中间，下一帧才被拽回去。
			const auto surface = MorphSurface(0.0);
			const int w = static_cast<int>(
				std::lround((surface.w + PanelMarginDip * 2.0) * scale));
			const int h = static_cast<int>(
				std::lround((surface.h + PanelMarginDip * 2.0) * scale));
			windowW = w;
			windowH = h;
			shiftX = (surface.w - L::PanelWidthDip) / 2.0;
			shiftY = (surface.h - L::PanelHeightDip) / 2.0;
			SetWindowPos(hwnd, HWND_NOTOPMOST,
				app.stageMonitorX + static_cast<int>(std::lround(app.stageFromX * scale)) - w / 2,
				app.stageMonitorY + static_cast<int>(std::lround(app.stageFromY * scale)) - h / 2,
				w, h, SWP_NOACTIVATE);
		}

		const auto surface = MorphSurface(app.card);
		const int targetW = static_cast<int>(
			std::lround((surface.w + PanelMarginDip * 2.0) * scale));
		const int targetH = static_cast<int>(
			std::lround((surface.h + PanelMarginDip * 2.0) * scale));
		if (targetW != windowW || targetH != windowH)
		{
			RECT rc{};
			GetWindowRect(hwnd, &rc);
			const int cx = (rc.left + rc.right) / 2;
			const int cy = (rc.top + rc.bottom) / 2;
			windowW = targetW;
			windowH = targetH;
			// 表面在窗口里居中，所以面板坐标系要整体平移 (表面 - 面板)/2，
			// 画出来的东西才跟着窗口一起缩；命中检测反着减回来。
			shiftX = (surface.w - L::PanelWidthDip) / 2.0;
			shiftY = (surface.h - L::PanelHeightDip) / 2.0;
			SetWindowPos(hwnd, nullptr, cx - targetW / 2, cy - targetH / 2, targetW, targetH,
				SWP_NOZORDER | SWP_NOACTIVATE);
		}
		UpdateRegion(surface);
	}

	// 留白里除了那圈投影，别的像素本来就不归这扇窗。用窗口区域把它裁掉：
	// 区域之外系统根本不认为这是这扇窗，点上去直接落到下面那个进程。
	// （WM_NCHITTEST 返 HTTRANSPARENT 只在同线程里往下转发，跨进程穿不过去，所以只能靠区域。）
	void Window::UpdateRegion(const L::Box& surface)
	{
		if (!hwnd) return;
		constexpr double ShadowExtentDip = 16.0; // 10 层 × 1.5 外扩 + 竖向 0.55 偏移，留一点余量
		if (regionValid
			&& std::abs(surface.x - regionBox.x) < 0.01 && std::abs(surface.y - regionBox.y) < 0.01
			&& std::abs(surface.w - regionBox.w) < 0.01 && std::abs(surface.h - regionBox.h) < 0.01
			&& std::abs(scale - regionScale) < 1e-9)
			return;
		const double eased = SmoothStep(app.card);
		const double radius = (L::PanelCornerRadiusDip
			+ (L::CardCornerRadiusDip - L::PanelCornerRadiusDip) * eased + ShadowExtentDip) * scale;
		const int left = static_cast<int>(std::lround(
			(PanelMarginDip + shiftX + surface.x - ShadowExtentDip) * scale));
		const int top = static_cast<int>(std::lround(
			(PanelMarginDip + shiftY + surface.y - ShadowExtentDip) * scale));
		const int right = static_cast<int>(std::lround(
			(PanelMarginDip + shiftX + surface.Right() + ShadowExtentDip) * scale));
		const int bottom = static_cast<int>(std::lround(
			(PanelMarginDip + shiftY + surface.Bottom() + ShadowExtentDip) * scale));
		HRGN region = CreateRoundRectRgn(left, top, right + 1, bottom + 1,
			static_cast<int>(std::lround(2.0 * radius)),
			static_cast<int>(std::lround(2.0 * radius)));
		if (!region) return;
		// SetWindowRgn 成功后系统接管 HRGN，不要自己 DeleteObject。
		if (!SetWindowRgn(hwnd, region, TRUE)) DeleteObject(region);
		regionBox = surface;
		regionScale = scale;
		regionValid = true;
	}


	void Window::Frame()
	{
		const double now = NowSeconds();
		// 主题不归面板管：每帧问宿主一次，Bar 切深浅色跟着变。
		if (g_host.lightWeight) app.lightWeight = g_host.lightWeight();
		double dt = now - lastNow;
		lastNow = now;
		if (!(dt > 0.0)) dt = 0.0;
		dt = (std::min)(dt, 0.032);

		if (app.model.Segment() == M::SegmentKind::Clock)
		{
			SYSTEMTIME local{};
			GetLocalTime(&local);
			(void)app.model.SetClockSeconds(static_cast<int>(local.wHour) * 3600
				+ static_cast<int>(local.wMinute) * 60 + static_cast<int>(local.wSecond));
		}
		const auto tick = app.model.Tick(now);
		// 倒计时归零：直接亮全屏卡片（响铃的视觉部分），点一下就确认回到设定值。
		if (tick.ringStarted)
		{
			app.showCard = true;
			RingOnce();
		}
		bool columnsSettled = true;
		for (const auto& column : app.columns) columnsSettled &= column.IsSettled();
		if (app.dragColumn < 0 && columnsSettled)
		{
			const int display = app.model.DisplaySeconds();
			if (display != app.lastDisplay)
			{
				app.lastDisplay = display;
				app.SyncColumnsFromModel(true); // 读秒时滚轮走弹簧，不瞬变
			}
		}
		// 全屏里不收：整块屏只剩一张卡，收起没有意义，也不会有人在里面静置。
		const auto collapse = app.stage ? M::TickResult{} : app.model.AdvanceCollapse(dt, now);


		// 形态通道：模型管"静置 6 秒后收起"的判定，这条弹簧管 0→1 的过渡，
		// 于是"点全屏"和"不碰自动收起"走的是同一条动画。
		const bool wantCard = app.showCard
			|| app.model.Collapse() == M::CollapseState::Collapsing
			|| app.model.Collapse() == M::CollapseState::Collapsed;
		const double cardTarget = wantCard ? 1.0 : 0.0;
		Chase(app.card, app.cardVelocity, cardTarget, dt);
		if (!Chasing(app.card, app.cardVelocity, cardTarget))
		{
			app.card = cardTarget;
			app.cardVelocity = 0.0;
		}

		// 不再有第二条曲线：形状（card 弹簧）、缩放、位移、底板透明度全是同一个值。
		// 进也是它、退也是它，跟静置 6 秒收起那条动画同一条弹簧、同一条 SmoothStep。
		app.stageMix = SmoothStep(std::clamp(app.card, 0.0, 1.0));
		// 退到 0 的那一帧才换回面板窗口：早一帧换，内容就被窗口边裁掉了。
		if (app.stage && !app.stageWant && app.card <= 0.0005)
		{
			app.stage = false;
			if (stageReturnFocus && IsWindow(stageReturnFocus))
			{
				SetForegroundWindow(stageReturnFocus);
				stageReturnFocus = nullptr;
			}
			app.model.NotifyActivity(now);
		}

		// 收完（卡片落位）才把窗口缩到卡片大，展开则立刻长回去：生长那一下是透明的，看不见。
		SyncWindow();

		// 选中指示块（tab / chip）各自追当前选择：切段、点预设、拖到非预设值都走这里。
		const auto panel = L::ComputePanel();
		const int segment = std::clamp(static_cast<int>(app.model.Segment()), 0,
			L::TabCount - 1);
		const double tabX = panel.tabs[segment].x;
		const int preset = app.model.PresetIndex();
		const bool hasChip = preset >= 0 && preset < L::ChipCount;
		const double chipX = hasChip ? panel.chips[preset].x : app.chipSlide.position;
		const double chipAlpha = hasChip ? 1.0 : 0.0;
		if (!app.tabSlide.primed)
		{
			app.tabSlide.position = tabX;
			app.tabSlide.alpha = 1.0;
			app.tabSlide.primed = true;
		}
		if (!app.chipSlide.primed)
		{
			app.chipSlide.position = chipX;
			app.chipSlide.alpha = chipAlpha;
			app.chipSlide.primed = true;
		}
		Chase(app.tabSlide.position, app.tabSlide.velocity, tabX, dt);
		Chase(app.chipSlide.position, app.chipSlide.velocity, chipX, dt);
		Chase(app.chipSlide.alpha, app.chipSlide.alphaVelocity, chipAlpha, dt);
		bool sliding = Chasing(app.tabSlide.position, app.tabSlide.velocity, tabX)
			|| Chasing(app.chipSlide.position, app.chipSlide.velocity, chipX)
			|| Chasing(app.chipSlide.alpha, app.chipSlide.alphaVelocity, chipAlpha);
		if (!Chasing(app.tabSlide.position, app.tabSlide.velocity, tabX))
		{
			app.tabSlide.position = tabX;
			app.tabSlide.velocity = 0.0;
		}
		if (!Chasing(app.chipSlide.position, app.chipSlide.velocity, chipX))
		{
			app.chipSlide.position = chipX;
			app.chipSlide.velocity = 0.0;
		}
		if (!Chasing(app.chipSlide.alpha, app.chipSlide.alphaVelocity, chipAlpha))
		{
			app.chipSlide.alpha = chipAlpha;
			app.chipSlide.alphaVelocity = 0.0;
		}

		// 时钟段只在展开时吃满帧（读秒滚轮要 60 fps 才顺）；收起之后交给 250 ms 那根针：
		// 一秒一次发现新值，滚轮自己走弹簧，走完又回到低频。以前这里常驻 Clock，
		// 结果是收起来之后还在为一块静态卡片每秒刷 60 帧。
		const bool clockLive = app.model.Segment() == M::SegmentKind::Clock
			&& app.model.Collapse() != M::CollapseState::Collapsed;
		bool active = collapse.active || app.model.IsRunning()
			|| app.model.State() == M::RunState::Ringing
			|| clockLive
			|| sliding || Chasing(app.card, app.cardVelocity, cardTarget);
		// 全屏过渡里也不能停针：第一段（等卡片落位）和第二段（stageMix 走 0↔1）都要满帧。
		active = active || app.stageWant != app.stage
			|| (app.stageMix > 0.0 && app.stageMix < 1.0);
		for (auto& column : app.columns) active |= column.Advance(dt, true).active;

		EnsureTick(active);
		// 只有在"展开着、又没事干"的时候才留那根 250 ms 的针；收起后彻底静止（时钟除外，它得走秒）。
		EnsureIdleTick(!active && (app.model.Collapse() == M::CollapseState::Expanded
			|| app.model.Segment() == M::SegmentKind::Clock));
		if (active) InvalidateRect(hwnd, nullptr, FALSE);
	}

	void Window::OnPointer(int x, int y, bool down, bool up)
	{
		if (app.stage || app.stageWant)
		{
			// 全屏里点一下就是退出（响铃时那一下顺带算确认），跟卡片同一个手感。
			// 认"按下"不认"抬起"：进全屏这次点击是按下触发的，抬起要是也算，就会当场退出去。
			// 进全屏的第一段（stageWant 已置、窗口还没换）同样要挡住后面的事件：
			// 否则这次点击的"抬起"会落到下面"点卡片 = 展开"那条路上，把 showCard 又抹掉，
			// 卡片永远收不完，全屏就永远进不去。
			if (!down) return;
			const double now = NowSeconds();
			if (app.model.State() == M::RunState::Ringing) (void)app.model.Acknowledge(now);
			ExitStage(now);
			return;
		}
		const auto layout = L::ComputePanel();
		const double dipX = x / scale - PanelMarginDip - shiftX;
		const double dipY = y / scale - PanelMarginDip - shiftY;
		const double now = NowSeconds();

		// 按下 / 拖动 / 抬起先在门口算清楚。
		// **拖动不算展开条件**：拖着窗口走一路把面板弹开、拖滚轮顺手把面板叫回来，
		// 都是很恶心的行为。只有"按下到抬起几乎没位移"才算点击。
		const bool overCard = app.showCard || app.card > 0.5;
		if (down)
		{
			GetCursorPos(&pressScreen);
			pressActive = true;
			pressMovable = overCard
				|| Classify(L::HitTest(layout, dipX, dipY)).action == Action::Surface;
		}
		else if (pressActive && !up)
		{
			POINT cursor{};
			GetCursorPos(&cursor);
			if (pressMovable && (std::abs(cursor.x - pressScreen.x) > 4
				|| std::abs(cursor.y - pressScreen.y) > 4))
			{
				// 拖动 = 搬窗口，交给系统（贴边、分屏、双击不最大化都白送），
				// 自己算位移会把这些手感全丢掉。
				pressActive = false;
				app.dragColumn = -1;
				app.dragging = false;
				ReleaseCapture();
				SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION,
					MAKELPARAM(cursor.x, cursor.y));
				return;
			}
		}
		else if (up && pressActive)
		{
			pressActive = false;
			if (overCard)
			{
				// 收起态 / 全屏：干净的点击才展开（响铃时顺便"我知道了"）
				app.showCard = false;
				(void)app.model.Acknowledge(now);
				app.SyncColumnsFromModel(true);
				app.model.NotifyActivity(now);
				EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
			}
		}

		if (overCard) return;

		if (app.dragColumn >= 0)
		{
			if (up)
			{
				(void)app.columns[app.dragColumn].EndDrag(now);
				app.dragColumn = -1;
				app.dragging = false;
				ReleaseCapture();
				app.SyncModelFromColumns(now);
				app.model.NotifyActivity(now);
				EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			else
			{
				// 必须与 BeginDrag 用同一坐标系（视口局部 Y），否则位移基准错位，拖了等于没拖。
				(void)app.columns[app.dragColumn].DragTo(
					L::WheelLocalY(layout, app.dragColumn, dipY), now);
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			return;
		}

		auto hit = Classify(L::HitTest(layout, dipX, dipY));
		const auto modes = ModesFor(app.model);
		if (hit.action == Action::Fullscreen || !modes.play)
		{
			const auto solo = FullscreenBox(layout, modes);
			const double radius = solo.w / 2.0;
			const bool inside = (dipX - solo.CenterX()) * (dipX - solo.CenterX())
				+ (dipY - solo.CenterY()) * (dipY - solo.CenterY()) <= radius * radius;
			if (inside) hit = { Action::Fullscreen, -1 };
			else if (hit.action == Action::Fullscreen) hit = { Action::Surface, -1 };
		}
		const auto wheelHit = hit.action == Action::Wheel
			? hit : Classify(L::HitTest(layout, dipX, dipY));

		if (!down && !up)
		{
			// 鼠标移动**不**算展开条件（用户明确否掉了"飘进来就弹开"）：
			// 收起态只有点击能展开，移动只更新悬停态。
			// 锁住的按钮不给悬停态，否则"点不动但会亮"这种半死样子。
			const auto hovered = L::HitTest(layout, dipX, dipY);
			const auto target = ActionEnabled(modes, Classify(hovered).action)
				? hovered : L::ShapeId::Surface;
			if (target != app.hotShape)
			{
				app.hotShape = target;
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(wheelHit.action == Action::Wheel ? IDC_SIZENS : IDC_ARROW)));
			return;
		}

		if (!down) return;

		app.model.NotifyActivity(now);
		const bool allowed = ActionEnabled(modes, hit.action)
			|| hit.action == Action::Surface || hit.action == Action::None;
		if (!allowed) return;

		switch (hit.action)
		{
		case Action::Wheel:
			app.dragColumn = hit.index;
			app.dragging = true;
			app.columns[hit.index].BeginDrag(L::WheelLocalY(layout, hit.index, dipY), now);
			SetCapture(hwnd);
			break;
		case Action::Tab:
			(void)app.model.SetSegment(static_cast<M::SegmentKind>(hit.index), now);
			app.SyncColumnsFromModel(true);
			break;
		case Action::Chip:
			(void)app.model.ApplyPreset(hit.index, now);
			app.SyncColumnsFromModel(true);
			break;
		case Action::Play:
			if (app.model.IsRunning()) (void)app.model.Pause(now);
			else (void)app.model.Start(now);
			break;
		case Action::Reset:
			(void)app.model.Reset(now);
			app.SyncColumnsFromModel(true);
			break;
		case Action::Fullscreen:
			EnterStage(now);
			return;
		case Action::Close:
			// 无边框就一直没地方关，Esc 是暗门，明面上的退出只有这颗 ×。
			PostMessageW(hwnd, WM_CLOSE, 0, 0);
			return;
		case Action::Surface:
			break;
		default:
			break;
		}
		EnsureTick(true);
		InvalidateRect(hwnd, nullptr, FALSE);
	}

	void Window::EnterStage(double now)
	{
		// 一步到位：窗口当场换成整屏，面板就在原地一边收成卡片、一边放大到屏心。
		// 分两段（先收再飞）会看出"缩一下再长回来"，而且两段之间还要等弹簧落位。
		app.stageWant = true;
		app.showCard = true;
		{
			RECT windowRect{};
			GetWindowRect(hwnd, &windowRect);
			MONITORINFO info{};
			info.cbSize = sizeof(info);
			GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info);
			const RECT& monitor = info.rcMonitor;
			app.stageMonitorX = monitor.left;
			app.stageMonitorY = monitor.top;
			// 变形面此刻在屏幕上的中心（相对显示器左上角，DIP）。stageMix=0 那一帧就照
			// 这个点画，跟面板路径严丝合缝，眼睛看不出换过窗口。
			const auto morph = MorphSurface(app.card);
			app.stageFromX = (windowRect.left - monitor.left) / scale + PanelMarginDip + shiftX
				+ morph.CenterX();
			app.stageFromY = (windowRect.top - monitor.top) / scale + PanelMarginDip + shiftY
				+ morph.CenterY();
			app.stage = true;
			app.stageMix = 0.0;
		}
		// Esc 要能退出来，所以舞台得拿键盘；退出时把焦点还回去。
		stageReturnFocus = GetForegroundWindow();
		SetForegroundWindow(hwnd);
		app.model.NotifyActivity(now);
		EnsureTick(true);
		InvalidateRect(hwnd, nullptr, FALSE);
	}

	void Window::ExitStage(double now)
	{
		// 退出同样只拨开关：卡片跟着 stageMix 一起回卷（面板就地长回来），
		// 推到 0 的那一帧才换回面板窗口。
		app.stageWant = false;
		app.showCard = false;
		app.model.NotifyActivity(now);
		EnsureTick(true);
		InvalidateRect(hwnd, nullptr, FALSE);
	}

	void Window::Render()
	{
		if (!app.device.Resize(hwnd)) return;
		auto* ctx = app.device.Context();
		if (!ctx) return;
		const auto palette = S::ResolvePalette(app.lightWeight);

		ctx->BeginDraw();
		// 合成模式下整窗透明：只有面板自己那层材质有 alpha，圆角外真的透出桌面。
		if (app.device.Composition()) ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
		else ctx->Clear(palette.backdrop);

		// 全屏那条路原来先把 fade 归 1：整屏画不吃收起过渡的那层淡出。
		// 画什么全交给 Scene："决定画什么"只剩下面这张表。
		const bool stage = app.stage && stageWindow;
		if (stage) app.fade = 1.0;

		S::Frame frame{};
		frame.surface = &app.device.surface;
		frame.model = &app.model;
		frame.columns = app.columns;
		frame.card = app.card;
		frame.fade = app.fade;
		frame.hot = app.hotShape;
		frame.lightWeight = app.lightWeight;
		frame.stage = stage;
		frame.stageWidthDip = stageWDip;
		frame.stageHeightDip = stageHDip;
		frame.stageMix = app.stageMix;
		frame.stageFromXDip = app.stageFromX;
		frame.stageFromYDip = app.stageFromY;
		frame.deviceScale = scale;
		frame.originXDip = PanelMarginDip + shiftX;
		frame.originYDip = PanelMarginDip + shiftY;
		frame.tabPosition = app.tabSlide.position;
		frame.chipPosition = app.chipSlide.position;
		frame.chipAlpha = app.chipSlide.alpha;
		frame.dragColumn = app.dragColumn;
		S::Draw(frame);

		ctx->SetTransform(D2D1::IdentityMatrix());
		const HRESULT hr = ctx->EndDraw();
		if (hr == D2DERR_RECREATE_TARGET)
		{
			(void)app.device.RecreateTarget();
			return;
		}
		(void)app.device.Present();
	}

	LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		auto* window = g_window;
		if (!window) return DefWindowProcW(hwnd, message, wParam, lParam);

		switch (message)
		{
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT ps{};
			BeginPaint(hwnd, &ps);
			window->Render();
			EndPaint(hwnd, &ps);
			return 0;
		}
		case WM_TIMER:
			if (wParam == 1 || wParam == 2) { window->Frame(); window->Render(); }
			return 0;
		case WM_LBUTTONDOWN:
			window->OnPointer(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), true, false);
			return 0;
		case WM_LBUTTONUP:
			window->OnPointer(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), false, true);
			return 0;
		case WM_MOUSEMOVE:
		{
			TRACKMOUSEEVENT track{ sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0 };
			TrackMouseEvent(&track);
			window->OnPointer(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)), false, false);
			return 0;
		}
		case WM_MOUSELEAVE:
			window->app.hotShape = L::ShapeId::None;
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_MOUSEWHEEL:
		{
			POINT point{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
			ScreenToClient(hwnd, &point);
			const double dipX = point.x / window->scale - PanelMarginDip - window->shiftX;
			const double dipY = point.y / window->scale - PanelMarginDip - window->shiftY;
			const auto hit = Classify(L::HitTest(L::ComputePanel(), dipX, dipY));
			if (hit.action == Action::Wheel && ModesFor(window->app.model).edit)
			{
				const double now = NowSeconds();
				const int delta = GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? 1 : -1;
				(void)window->app.columns[hit.index].Step(delta, true);
				window->app.SyncModelFromColumns(now);
				window->app.model.NotifyActivity(now);
				window->EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			return 0;
		}
		case WM_KEYDOWN:
			window->app.model.NotifyActivity(NowSeconds());
			switch (wParam)
			{
			case VK_ESCAPE:
				if (window->app.stage || window->app.stageWant) window->ExitStage(NowSeconds());
				else DestroyWindow(hwnd);
				return 0;
			case VK_SPACE:
				if (window->app.model.IsRunning()) (void)window->app.model.Pause(NowSeconds());
				else (void)window->app.model.Start(NowSeconds());
				window->EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
				return 0;
			case 'R':
				(void)window->app.model.Reset(NowSeconds());
				window->app.SyncColumnsFromModel(true);
				window->EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
				return 0;
			default:
				return 0;
			}
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
		default:
			return DefWindowProcW(hwnd, message, wParam, lParam);
		}
	}

	Window* g_window = nullptr;

	namespace
	{
		DWORD WINAPI PanelThread(void*) noexcept
		{
			WNDCLASSEXW cls{};
			cls.cbSize = sizeof(cls);
			cls.style = CS_HREDRAW | CS_VREDRAW;
			cls.lpfnWndProc = WndProc;
			cls.hInstance = GetModuleHandleW(nullptr);
			cls.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
			cls.lpszClassName = L"Inkeys.Timer.Panel";
			if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 1;

			const auto panel = L::ComputePanel();
			const double dipW = panel.surface.w + PanelMarginDip * 2.0;
			const double dipH = panel.surface.h + PanelMarginDip * 2.0;

			// 无边框 + 不出重定向位图：客户端区域整个交给 DComp。
			// 尺寸 = 面板 + 一圈投影留白；先建窗再按这块屏的 DPI 定尺寸，125/150/175% 都落得准。
			HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW,
				cls.lpszClassName, L"", WS_POPUP, 0, 0, 800, 800,
				nullptr, nullptr, cls.hInstance, nullptr);
			if (!hwnd) return 2;

			auto window = std::make_unique<Window>();
			g_window = window.get();
			window->hwnd = hwnd;
			window->scale = GetDpiForWindow(hwnd) / 96.0;
			const int w = static_cast<int>(std::lround(dipW * window->scale));
			const int h = static_cast<int>(std::lround(dipH * window->scale));
			RECT work{};
			SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
			SetWindowPos(hwnd, HWND_TOPMOST,
				work.left + ((work.right - work.left) - w) / 2,
				work.top + ((work.bottom - work.top) - h) / 2,
				w, h, SWP_SHOWWINDOW);
			window->windowW = w;
			window->windowH = h;

			if (!window->app.device.Create(hwnd, true))
			{
				DestroyWindow(hwnd);
				return 3;
			}
			window->app.Initialization();
			window->lastNow = NowSeconds();
			g_windowHandle = hwnd;
			g_open = true;
			window->Render();
			window->EnsureTick(true);

			MSG msg{};
			while (GetMessageW(&msg, nullptr, 0, 0) > 0)
			{
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
			g_window = nullptr;
			g_windowHandle = nullptr;
			g_open = false;
			return 0;
		}
	}

	void Open(const HostServices& host) noexcept
	{
		if (g_open)
		{
			// 已经开着就把它提到最前，别开第二扇。
			if (HWND hwnd = g_windowHandle.load())
			{
				SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
					SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
				SetForegroundWindow(hwnd);
			}
			return;
		}
		g_host = host;
		// 上一扇是面板自己关掉的（×/Esc）：线程已经退干净，句柄得先收掉再开新的，
		// 否则每关一次漏一个 handle。
		if (g_thread)
		{
			WaitForSingleObject(g_thread, 2000);
			CloseHandle(g_thread);
			g_thread = nullptr;
			g_threadId = 0;
		}
		g_thread = CreateThread(nullptr, 0, PanelThread, nullptr, 0, &g_threadId);
		if (!g_thread) g_host = HostServices{};
	}

	void Close() noexcept
	{
		if (HWND hwnd = g_windowHandle.load()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
		if (g_thread)
		{
			WaitForSingleObject(g_thread, 2000);
			CloseHandle(g_thread);
			g_thread = nullptr;
			g_threadId = 0;
		}
		g_open = false;
		g_host = HostServices{};
	}

	bool IsOpen() noexcept
	{
		return g_open.load();
	}

	void Toggle(const HostServices& host) noexcept
	{
		if (g_open) Close();
		else Open(host);
	}
}
