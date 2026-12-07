// 计时器面板：正式集成的那扇窗口。绘制全在 Timer.Scene.cppm，这里只剩
// "什么时候画什么"——消息循环、排帧、状态机、命中、窗口区域（哪些像素归这扇窗）。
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
#include <cmath>
#include <cstdint>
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
#include <dwmapi.h>
#include <mmsystem.h>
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
	// 投影糊出去的余量（DIP）：脏矩形得按它算，不然画面被切一刀。
	// 跟 Scene 里那两段带的半径对齐（key 6 / ambient 12），改一边就得改另一边。
	constexpr double ShadowExtentDip = 12.0;
	// 窗口区域只比面板大这么多（DIP）。区域同时是"输入区"和"裁剪区"，
	// 收小就等于把阴影尾巴裁掉——12 DIP 处的覆盖率只有 1.3%，裁了看不出来；
	// 收小换回来的是那圈空白不再吃点击。
	constexpr double RegionMarginDip = 8.0;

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

	// GetDpiForWindow 是 Windows 10 1607 才有的导出：直接调用就等于给进程挂一条加载期导入，
	// Win7/8 上启动即失败——而 README 写着支持 Win7 SP1。Window.cpp 与 Setting.cpp 早就是
	// 动态取它的，这里同一套：取不到就退回 GetDeviceCaps 那个老接口。
	inline double DpiScaleFor(HWND hwnd) noexcept
	{
		using GetDpiForWindowProc = UINT(WINAPI*)(HWND);
		static const auto getDpi = reinterpret_cast<GetDpiForWindowProc>(
			GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
		if (getDpi)
		{
			const UINT dpi = getDpi(hwnd);
			if (dpi) return dpi / 96.0;
		}
		const HDC dc = GetDC(hwnd);
		const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
		if (dc) ReleaseDC(hwnd, dc);
		return dpi > 0 ? dpi / 96.0 : 1.0;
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
		bool Present(const RECT* dirtyPx = nullptr) { return surface.Present(dirtyPx); }
		int WidthPx() const noexcept { return surface.WidthPx(); }
		int HeightPx() const noexcept { return surface.HeightPx(); }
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
		double lightWeight = 0.0;   // 当前渲染用的权重（追着 lightTarget 走）
		double lightTarget = 0.0;   // 宿主给的权重
		bool lightPrimed = false;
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
		double ringAt = 0.0;        // 归零响铃那一刻
		double lastRingAt = 0.0;    // 最近一次响（含重复响）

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
		// 整块屏那面缓冲区什么时候是"全脏"的：刚建好、刚重建过 target。
		bool needFullClear = true;
		bool stageWindow = false;
		double stageWDip = 0.0, stageHDip = 0.0;
		HWND stageReturnFocus = nullptr;

		void Render();
		void Frame();
		void RaiseIfCovered();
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
	// 同进程里换 z 序的窗口收不到 WinEvent（实测：同进程的置顶窗抬到面板上面之后，
	// 面板 300 ms 都没反应），所以宿主自己动过 z 序就顺手叫一声。
	// 跨进程那条路仍然靠那两个事件钩子；这里只是补上"同一进程看不见自己"的盲区。
	export void Raise() noexcept;

	// 响铃：不依赖系统声音方案。
	// 上一版是 MessageBeep(MB_ICONASTERISK)，在这台机器上彻底没声——HKCU\AppEvents\Schemes
	// 整个键都不存在，"Asterisk"这个事件压根没挂 wav，MessageBeep 就静默返回。
	// 现在自带一段提示音：内存里现生成 44.1 kHz/16 bit 单声道 WAV，PlaySoundW(SND_MEMORY)
	// 直接出声，跟声音方案无关。两声（880 → 1175 Hz）各 150 ms，5 ms 淡入 + 指数衰减，
	// 是"敲一下"而不是电子"滴滴"。
	inline void RingOnce() noexcept
	{
		static const std::vector<BYTE> wave = []() noexcept
		{
			constexpr std::uint32_t rate = 44100;
			constexpr std::uint32_t perNote = rate * 15 / 100;
			constexpr std::uint32_t pitch[2] = { 880, 1175 };
			const std::uint32_t dataBytes = perNote * 2 * 2;
			std::vector<BYTE> data(44 + dataBytes, 0);
			const auto put32 = [&data](std::size_t at, std::uint32_t value) noexcept
			{
				for (int i = 0; i < 4; ++i) data[at + i] = static_cast<BYTE>(value >> (8 * i));
			};
			const auto put16 = [&data](std::size_t at, std::uint32_t value) noexcept
			{
				data[at] = static_cast<BYTE>(value & 0xFF);
				data[at + 1] = static_cast<BYTE>((value >> 8) & 0xFF);
			};
			put32(0, 0x46464952);   // RIFF
			put32(4, 36 + dataBytes);
			put32(8, 0x45564157);   // WAVE
			put32(12, 0x20746D66);  // fmt
			put32(16, 16);
			put16(20, 1);           // PCM
			put16(22, 1);           // 单声道
			put32(24, rate);
			put32(28, rate * 2);
			put16(32, 2);
			put16(34, 16);
			put32(36, 0x61746164);  // data
			put32(40, dataBytes);
			for (std::uint32_t note = 0; note < 2; ++note)
			{
				for (std::uint32_t i = 0; i < perNote; ++i)
				{
					const double seconds = static_cast<double>(i) / rate;
					const double attack = std::min(1.0, seconds / 0.005);
					const double decay = std::exp(-6.5 * seconds / 0.15);
					const double value = std::sin(6.283185307179586 * pitch[note] * seconds)
						* attack * decay * 0.45;
					put16(44 + (note * perNote + i) * 2,
						static_cast<std::uint32_t>(static_cast<std::int16_t>(value * 32767.0)) & 0xFFFF);
				}
			}
			return data;
		}();
		// SND_MEMORY 期间缓冲必须一直活着：上面那个 static 一直到进程退出都有效。
		if (!PlaySoundW(reinterpret_cast<LPCWSTR>(wave.data()), nullptr,
			SND_MEMORY | SND_ASYNC | SND_NODEFAULT))
			MessageBeep(MB_ICONASTERISK);
	}

	namespace
	{
		// 跨线程只走这几个原子 + 一个句柄：Window 里的字段全在面板线程上，宿主不去读。
		std::atomic<HWND> g_windowHandle{ nullptr };
		std::atomic<bool> g_open{ false };
		// 线程已起、窗口还没露面。g_open 要等建窗成功才为真，这段空窗期里再点一次入口
		// 就会穿过 g_open 的判断，等在旧线程上两秒再把它当尸体关掉——两扇窗同时活着。
		std::atomic<bool> g_starting{ false };
		// 层级钩子：前台变化 + 窗口重排两个，装完就不再有定时器摸底。
		HWINEVENTHOOK g_foregroundHook = nullptr;
		HWINEVENTHOOK g_reorderHook = nullptr;
		// 一串重排事件会连着来，排一次就够，别把消息队列塞满。
		std::atomic<bool> g_raiseQueued{ false };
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

	// 窗口从建起来那一刻就是整块显示器那么大、摆在显示器原点，之后一个像素都不动。
	// 收起 / 展开 / 进出全屏变的是"哪块像素归这扇窗"（窗口区域），不是窗口本身：
	// 画什么由 Scene 按 app.card 逐帧决定，窗口只负责说"这块是我的、那块穿过去"。
	//
	// 以前是反过来的——窗口跟着表面尺寸走，每帧一次 SetWindowPos + 尺寸变了就是一次
	// ResizeBuffers，全屏那一下更是当场把窗口撑到整屏。那几次缓冲重建就是看得见的抖动。
	void Window::SyncWindow()
	{
		// 全屏：整块屏都归这扇窗（点一下就是退出），区域整个撤掉，也没有透明的边要穿透。
		if (app.stage)
		{
			if (!stageWindow)
			{
				// 撤区域失败就别记成"已经在全屏"：下一帧再试。没撤下来的话，全屏画面
				// 会被旧的圆角区域裁掉一圈，而且区域外还继续穿透。
				if (!SetWindowRgn(hwnd, nullptr, TRUE)) return;
				stageWindow = true;
				stageWDip = windowW / scale;
				stageHDip = windowH / scale;
				regionValid = false;
			}
			return;
		}
		if (stageWindow)
		{
			stageWindow = false;
			regionValid = false;
		}
		UpdateRegion(MorphSurface(app.card));
	}

	// 留白里除了那圈投影，别的像素本来就不归这扇窗。用窗口区域把它裁掉：
	// 区域之外系统根本不认为这是这扇窗，点上去直接落到下面那个进程。
	// （WM_NCHITTEST 返 HTTRANSPARENT 只在同线程里往下转发，跨进程穿不过去，所以只能靠区域。）
	void Window::UpdateRegion(const L::Box& surface)
	{
		if (!hwnd) return;
		if (regionValid
			&& std::abs(surface.x - regionBox.x) < 0.01 && std::abs(surface.y - regionBox.y) < 0.01
			&& std::abs(surface.w - regionBox.w) < 0.01 && std::abs(surface.h - regionBox.h) < 0.01
			&& std::abs(scale - regionScale) < 1e-9)
			return;
		const double eased = SmoothStep(app.card);
		const double radius = (L::PanelCornerRadiusDip
			+ (L::CardCornerRadiusDip - L::PanelCornerRadiusDip) * eased + RegionMarginDip) * scale;
		const int left = static_cast<int>(std::lround(
			(PanelMarginDip + shiftX + surface.x - RegionMarginDip) * scale));
		const int top = static_cast<int>(std::lround(
			(PanelMarginDip + shiftY + surface.y - RegionMarginDip) * scale));
		const int right = static_cast<int>(std::lround(
			(PanelMarginDip + shiftX + surface.Right() + RegionMarginDip) * scale));
		const int bottom = static_cast<int>(std::lround(
			(PanelMarginDip + shiftY + surface.Bottom() + RegionMarginDip) * scale));
		HRGN region = CreateRoundRectRgn(left, top, right + 1, bottom + 1,
			static_cast<int>(std::lround(2.0 * radius)),
			static_cast<int>(std::lround(2.0 * radius)));
		if (!region) return;
		// SetWindowRgn 成功后系统接管 HRGN，不要自己 DeleteObject。失败时缓存也不许改成
		// "已设置"——否则下一帧同尺寸直接跳过重试，区域永远停在上一份，点外面还是被吃掉。
		if (!SetWindowRgn(hwnd, region, TRUE))
		{
			DeleteObject(region);
			regionValid = false;
			return;
		}
		regionBox = surface;
		regionScale = scale;
		regionValid = true;
	}


	void Window::Frame()
	{
		const double now = NowSeconds();
		// 主题不归面板管：每帧问宿主一次，Bar 切深浅色跟着变。
		// 但"跟着变"不能是当场跳：宿主给的是目标，渲染权重自己追过去，
		// 否则 Bar 一切深浅，这块背景就是啪一下换色。
		if (g_host.lightWeight) app.lightTarget = g_host.lightWeight();
		double dt = now - lastNow;
		lastNow = now;
		if (!(dt > 0.0)) dt = 0.0;
		dt = (std::min)(dt, 0.032);
		if (!app.lightPrimed)
		{
			app.lightWeight = app.lightTarget;
			app.lightPrimed = true;
		}
		else if (app.lightWeight != app.lightTarget)
		{
			// 一阶低通，时间常数 0.14 s：够快，看不出延迟，又没有跳变。
			app.lightWeight += (app.lightTarget - app.lightWeight)
				* (1.0 - std::exp(-dt / 0.14));
			if (std::abs(app.lightTarget - app.lightWeight) < 0.004)
				app.lightWeight = app.lightTarget;
		}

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
			app.ringAt = now;
			app.lastRingAt = now;
		}
		else if (app.model.State() == M::RunState::Ringing)
		{
			// 没人确认就再响：两秒一次，只响前八秒。模型那边 Ringing 能挂 90 秒，
			// 一路响到底就成了噪音；八秒足够听见并走过来点它。
			if (now - app.lastRingAt >= 2.0 && now - app.ringAt <= 8.0)
			{
				RingOnce();
				app.lastRingAt = now;
			}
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
			|| sliding || Chasing(app.card, app.cardVelocity, cardTarget)
			|| app.lightWeight != app.lightTarget;
		// 全屏过渡里也不能停针：第一段（等卡片落位）和第二段（stageMix 走 0↔1）都要满帧。
		active = active || app.stageWant != app.stage
			|| (app.stageMix > 0.0 && app.stageMix < 1.0);
		bool wheelCommitted = false;
		for (auto& column : app.columns)
		{
			const auto advanced = column.Advance(dt, true);
			active |= advanced.active;
			wheelCommitted |= advanced.committed.has_value();
		}
		// 惯性滑行期间落点一直在变，得跟着写回模型，否则松手滑动那一秒模型还停在旧值。
		if (wheelCommitted) app.SyncModelFromColumns(now);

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
		// 一步到位：窗口不动（它就是整块屏），面板就地一边收成卡片、一边放大到屏心。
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
			// 窗口要是被拖到别处（甚至拖到另一块屏上），先把它挪回这块屏：
			// 同尺寸的纯移动，不动缓冲；shift 补上同样的量，卡片在屏幕上一动不动。
			// 只有换了一块分辨率不同的屏，这里才会顺带重建一次缓冲——而那时看得见的
			// 还只是那张小卡片，重建完立刻重画，眼睛看不见。
			const int w = monitor.right - monitor.left;
			const int h = monitor.bottom - monitor.top;
			if (windowRect.left != monitor.left || windowRect.top != monitor.top
				|| w != windowW || h != windowH)
			{
				shiftX += (windowRect.left - monitor.left) / scale;
				shiftY += (windowRect.top - monitor.top) / scale;
				windowW = w;
				windowH = h;
				SetWindowPos(hwnd, HWND_TOPMOST, monitor.left, monitor.top, w, h, SWP_NOACTIVATE);
			}
			app.stage = true;
			app.stageMix = 0.0;
		}
		// 撤区域（整屏都归我们）并在这一帧就把 stageMix=0 画出来，下一帧就是全屏画面。
		SyncWindow();
		// Esc 要能退出来，所以舞台得拿键盘；退出时把焦点还回去。
		stageReturnFocus = GetForegroundWindow();
		SetForegroundWindow(hwnd);
		app.model.NotifyActivity(now);
		EnsureTick(true);
		Render();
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

	// 计时器必须压在工具栏和画布之上。它们都是置顶窗口，置顶组里谁最后被激活谁在上面，
	// 所以"建窗时设一次 HWND_TOPMOST"不够——点一下 Bar 就翻过去了。这里每 150 ms
	// 看一次：真有置顶窗口压在我们身上，才把自己抬回置顶组最上面，平时不动 z 序。
	void Window::RaiseIfCovered()
	{
		if (!hwnd || !IsWindowVisible(hwnd)) return;
		// 自己被别人顺手改了置顶（SetWindowPos 不带 HWND_TOPMOST 就会掉），直接补回来：
		// 掉出置顶组之后往上找是找不到"置顶窗口"的，那个循环会当场放弃。
		if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
		{
			SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
			return;
		}
		RECT self{};
		if (!GetWindowRect(hwnd, &self)) return;
		// 只关心"面板/卡片真的占着的那块"，透明留白被盖住不算。
		RECT hot = self;
		if (!(app.stage && stageWindow))
		{
			const int left = static_cast<int>(std::lround((PanelMarginDip + shiftX) * scale));
			const int top = static_cast<int>(std::lround((PanelMarginDip + shiftY) * scale));
			hot.left = self.left + left;
			hot.top = self.top + top;
			hot.right = hot.left + static_cast<int>(std::lround(L::PanelWidthDip * scale));
			hot.bottom = hot.top + static_cast<int>(std::lround(L::PanelHeightDip * scale));
		}
		for (HWND above = GetWindow(hwnd, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV))
		{
			if (!IsWindowVisible(above)) continue;
			// DWM 屏蔽的窗（挂起的 UWP、被系统藏起来的壳窗）IsWindowVisible 照样是真，
			// 只是不在屏幕上；不跳过就会为一扇看不见的窗反复抬自己。
			int cloaked = 0;
			if (SUCCEEDED(DwmGetWindowAttribute(above, DWMWA_CLOAKED, &cloaked, sizeof cloaked))
				&& cloaked != 0) continue;
			const LONG_PTR ex = GetWindowLongPtrW(above, GWL_EXSTYLE);
			// 置顶组里再往上都不是置顶的，那就盖不住我们。
			if (!(ex & WS_EX_TOPMOST)) break;
			RECT other{};
			if (!GetWindowRect(above, &other)) continue;
			RECT overlap{};
			if (!IntersectRect(&overlap, &hot, &other)) continue;
			SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
			return;
		}
	}

	void Window::Render()
	{
		if (!app.device.Resize(hwnd)) return;
		auto* ctx = app.device.Context();
		if (!ctx) return;
		const auto palette = S::ResolvePalette(app.lightWeight);

		// 全屏那条路原来先把 fade 归 1：整屏画不吃收起过渡的那层淡出。
		// 画什么全交给 Scene："决定画什么"只剩下面这张表。
		const bool stage = app.stage && stageWindow;
		if (stage) app.fade = 1.0;

		// 窗口是整块屏，但这一帧真的会变的只有面板那一片。整屏 Clear + 整屏 Present
		// 在 4K 上等于每帧白搬 800 万像素——这就是"4K 上还是不够顺"的那一半。
		// 面板态：变的都在面板盒 + 投影余量里（收起过渡也不会跑出去）。
		// 全屏态：底板整屏都在，不冒险，整屏。
		const int surfaceW = app.device.WidthPx();
		const int surfaceH = app.device.HeightPx();
		RECT dirty{ 0, 0, surfaceW, surfaceH };
		if (!needFullClear && !stage)
		{
			const double originX = (PanelMarginDip + shiftX - ShadowExtentDip) * scale;
			const double originY = (PanelMarginDip + shiftY - ShadowExtentDip) * scale;
			dirty.left = static_cast<LONG>(std::floor(originX));
			dirty.top = static_cast<LONG>(std::floor(originY));
			dirty.right = static_cast<LONG>(std::ceil((PanelMarginDip + shiftX
				+ L::PanelWidthDip + ShadowExtentDip) * scale));
			dirty.bottom = static_cast<LONG>(std::ceil((PanelMarginDip + shiftY
				+ L::PanelHeightDip + ShadowExtentDip) * scale));
			dirty.left = (std::max)(dirty.left, 0L);
			dirty.top = (std::max)(dirty.top, 0L);
			dirty.right = (std::min)(dirty.right, static_cast<LONG>(surfaceW));
			dirty.bottom = (std::min)(dirty.bottom, static_cast<LONG>(surfaceH));
			if (dirty.right <= dirty.left || dirty.bottom <= dirty.top)
				dirty = RECT{ 0, 0, surfaceW, surfaceH };
		}
		// 整面脏只留一帧：缓冲刚建好时里面是上次的残影。
		needFullClear = false;
		const D2D1_RECT_F clip = D2D1::RectF(static_cast<float>(dirty.left),
			static_cast<float>(dirty.top), static_cast<float>(dirty.right),
			static_cast<float>(dirty.bottom));

		ctx->BeginDraw();
		// 合成模式下整窗透明：只有面板自己那层材质有 alpha，圆角外真的透出桌面。
		// 只擦脏的那块，别的像素留着上一帧的原样（本来就一样）。
		ctx->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
		// Clear 只能清整面。只擦脏块就用 COPY 混合填这一块：语义与 Clear 等价，
		// 写出去的像素个数却只有面板那么大（4K 上整面是 800 万像素）。
		const D2D1_COLOR_F clearColor = app.device.Composition()
			? D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f)
			: palette.backdrop;
		ComPtr<ID2D1SolidColorBrush> clearBrush;
		if (SUCCEEDED(ctx->CreateSolidColorBrush(clearColor, clearBrush.GetAddressOf())))
		{
			ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
			ctx->FillRectangle(clip, clearBrush.Get());
			ctx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
		}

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

		ctx->PopAxisAlignedClip();
		ctx->SetTransform(D2D1::IdentityMatrix());
		const HRESULT hr = ctx->EndDraw();
		if (hr == D2DERR_RECREATE_TARGET)
		{
			needFullClear = true;
			(void)app.device.RecreateTarget();
			return;
		}
		(void)app.device.Present(&dirty);
	}

	// 层级：用事件，不轮询。
	//
	// Windows 不会主动告诉我们"有人抬到你上面了"，但抢置顶组的动作只有两种，两种都有信号：
	//   1) 那扇窗被激活（用户点了它）→ EVENT_SYSTEM_FOREGROUND；
	//   2) 那扇窗自己也 SetWindowPos(HWND_TOPMOST)，不激活地抬自己 → EVENT_OBJECT_REORDER。
	// app/ZOrderProbe.cpp 对着这两点实测过：不激活地抬，面板仍在最上面；一激活就翻过去，
	// 同时收到 FOREGROUND。重排事件两次动作都收到（obj=OBJID_WINDOW）。
	// 所以"抬回来"有事件可等，不必按固定间隔去摸底——没有事件的时候本来就什么都没发生。
	constexpr UINT kRaiseMessage = WM_APP + 7;

	void QueueRaise() noexcept
	{
		if (g_raiseQueued.exchange(true)) return;
		HWND window = g_windowHandle.load();
		if (!window || !PostMessageW(window, kRaiseMessage, 0, 0)) g_raiseQueued = false;
	}

	void CALLBACK ZOrderEventProc(HWINEVENTHOOK, DWORD event, HWND, LONG idObject, LONG, DWORD, DWORD)
	{
		// 重排事件是系统级的：只认窗口这一层，菜单/光标那些对象重排跟我们无关。
		if (event == EVENT_OBJECT_REORDER && idObject != OBJID_WINDOW) return;
		QueueRaise();
	}

	LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
	{
		auto* window = g_window;
		if (!window) return DefWindowProcW(hwnd, message, wParam, lParam);

		switch (message)
		{
		case kRaiseMessage:
			g_raiseQueued = false;
			window->RaiseIfCovered();
			return 0;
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
			// 滚轮也得过 ActionEnabled：时钟段/正计时段把轮子藏了，命中框却还在原处，
			// 只判 edit 的话等于让人对着看不见的轮子改倒计时设定，切回去发现时长变了。
			if (hit.action == Action::Wheel
				&& ActionEnabled(ModesFor(window->app.model), Action::Wheel))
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
		{
			const double now = NowSeconds();
			window->app.model.NotifyActivity(now);
			// 响铃优先：这会儿空格/Esc 是"我知道了"，不是开始、也不是退出。放到后面就会被
			// Start 抢走——它接着上一轮的累计，下一帧立刻再响，看着像按键根本没反应。
			if (window->app.model.State() == M::RunState::Ringing
				&& (wParam == VK_SPACE || wParam == VK_ESCAPE))
			{
				window->app.showCard = false;
				(void)window->app.model.Acknowledge(now);
				window->app.SyncColumnsFromModel(true);
				window->EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
				return 0;
			}
			switch (wParam)
			{
			case VK_ESCAPE:
				if (window->app.stage || window->app.stageWant) window->ExitStage(now);
				else DestroyWindow(hwnd);
				return 0;
			case VK_SPACE:
				// 时钟段把播放按钮藏了，快捷键不能还留着：按下去就跑起来、标签页跟着锁，
				// 界面上又找不到能停的地方。跟鼠标共用同一张 ActionEnabled 表。
				if (!ActionEnabled(ModesFor(window->app.model), Action::Play)) return 0;
				if (window->app.model.IsRunning()) (void)window->app.model.Pause(now);
				else (void)window->app.model.Start(now);
				// 这一下暂停刚好撞在到点上：模型已经进响铃，卡片叫出来。
				if (window->app.model.State() == M::RunState::Ringing) window->app.showCard = true;
				window->EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
				return 0;
			case 'R':
				(void)window->app.model.Reset(now);
				window->app.SyncColumnsFromModel(true);
				window->EnsureTick(true);
				InvalidateRect(hwnd, nullptr, FALSE);
				return 0;
			default:
				return 0;
			}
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
		DWORD RunPanel() noexcept
		{
			WNDCLASSEXW cls{};
			cls.cbSize = sizeof(cls);
			cls.style = CS_HREDRAW | CS_VREDRAW;
			cls.lpfnWndProc = WndProc;
			cls.hInstance = GetModuleHandleW(nullptr);
			cls.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
			cls.lpszClassName = L"Inkeys.Timer.Panel";
			if (!RegisterClassExW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 1;

			// 无边框 + 不出重定向位图：客户端区域整个交给 DComp。
			// 窗口一次就建成整块显示器大小、摆在显示器原点，之后再也不改几何——
			// 面板"在哪儿"记在 shiftX/shiftY 里（窗口内 DIP），窗口不动它照样能拖。
			HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW,
				cls.lpszClassName, L"", WS_POPUP, 0, 0, 800, 800,
				nullptr, nullptr, cls.hInstance, nullptr);
			if (!hwnd) return 2;

			auto window = std::make_unique<Window>();
			g_window = window.get();
			window->hwnd = hwnd;
			window->scale = DpiScaleFor(hwnd);
			MONITORINFO monitor{};
			monitor.cbSize = sizeof(monitor);
			GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
			const RECT& screen = monitor.rcMonitor;
			RECT work{};
			SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
			const int w = screen.right - screen.left;
			const int h = screen.bottom - screen.top;
			window->windowW = w;
			window->windowH = h;
			// 面板照旧居中摆在工作区：算的是它在窗口里的位置，不是窗口的位置。
			window->shiftX = (work.left - screen.left) / window->scale
				+ ((work.right - work.left) / window->scale - L::PanelWidthDip) / 2.0
				- PanelMarginDip;
			window->shiftY = (work.top - screen.top) / window->scale
				+ ((work.bottom - work.top) / window->scale - L::PanelHeightDip) / 2.0
				- PanelMarginDip;
			SetWindowPos(hwnd, HWND_TOPMOST, screen.left, screen.top, w, h, SWP_NOACTIVATE);

			if (!window->app.device.Create(hwnd, true))
			{
				DestroyWindow(hwnd);
				return 3;
			}
			window->app.Initialization();
			window->lastNow = NowSeconds();
			g_windowHandle = hwnd;
			g_open = true;
			// 先算好区域再露面：这么大一扇窗在设区域之前会把整块屏的点击全吃掉。
			window->SyncWindow();
			window->Render();
			ShowWindow(hwnd, SW_SHOW);
			// 层级这件事不能只在建窗时做一次：工具栏/画布被激活就会翻到我们上面。
			// 两个钩子各管一条路，装完之后这扇窗上没有任何定时器在摸底。
			g_foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
				nullptr, ZOrderEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
			g_reorderHook = SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER,
				nullptr, ZOrderEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
			window->EnsureTick(true);

			MSG msg{};
			while (GetMessageW(&msg, nullptr, 0, 0) > 0)
			{
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
			if (g_foregroundHook)
			{
				UnhookWinEvent(g_foregroundHook);
				g_foregroundHook = nullptr;
			}
			if (g_reorderHook)
			{
				UnhookWinEvent(g_reorderHook);
				g_reorderHook = nullptr;
			}
			g_raiseQueued = false;
			g_window = nullptr;
			g_windowHandle = nullptr;
			g_open = false;
			return 0;
		}

		// 线程入口：启动标记统一在这里收，别散在四条 return 上——漏一条面板就再也开不了第二次。
		DWORD WINAPI PanelThread(void*) noexcept
		{
			const DWORD code = RunPanel();
			g_starting = false;
			return code;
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
		// 启动中就把第二下挡掉：g_open 此刻还是 false，放过去就会开第二扇窗。
		if (g_starting.exchange(true)) return;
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
		if (!g_thread)
		{
			g_starting = false;
			g_host = HostServices{};
		}
	}

	void Close() noexcept
	{
		// 正在启动：窗口还没出来，WM_CLOSE 没处发。等它落定再关，
		// 否则线程后面照样把窗建出来，而宿主以为已经关了。
		for (int i = 0; i < 2000 && g_starting.load(); ++i) Sleep(1);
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

	void Raise() noexcept
	{
		QueueRaise();
	}
}
