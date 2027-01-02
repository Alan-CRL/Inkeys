// 真机压力探测：快速来回切换工具与白板，让设置窗口的改挂命令在执行途中过期或意图改变，触发回滚。
// 先做定点触发：临时接管设置窗口的窗口过程（仅诊断用），让它在换层时拖过命令的 1.5 秒时限，必定走到回滚。
// 每步之后核对设置窗口的归属与置顶，并确认白板还能进出。沿用 01-02-plugin2-window-layer-fixes 的 run.py 方式启动。
#include <inkeys/plugin/plugin.hpp>
#include <atomic>
#include <chrono>
#include <thread>
#pragma comment(lib, "user32.lib")
using Clock = std::chrono::steady_clock;
class StressProbe final : public inkeys::plugin::PluginBase
{
	void OnReady() override { script_ = std::thread([this] { try { Script(); } catch (...) {} }); }
	void OnShutdown(const ShutdownContext&) override { stop_ = true; if (script_.joinable()) script_.join(); }
	static bool Top(HWND w) { return w && (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }
	HWND Host(const wchar_t* id) const { for (const auto& w : GetInkeysWindows()) if (w.id == id) return w.hwnd; return nullptr; }
	template <class F> bool Wait(F&& ok, int ms) { const auto end = Clock::now() + std::chrono::milliseconds(ms); while (!stop_ && Clock::now() < end) { if (ok()) return true; ::Sleep(5); } return ok(); }
	void Fire(const wchar_t* id, uint32_t env = INKEYS_BAR_ENVIRONMENT_DESKTOP) { if (SUCCEEDED(ClickUiElement(id, env))) ++sent_; }
	bool Whiteboard() const { const auto s = GetSceneState(); return s && s->scene == INKEYS_SCENE_WHITEBOARD; }
	bool Settled() const { const auto s = GetSceneState(); return s && !s->switching; }
	void Check(const wchar_t* step)
	{
		const HWND setting = Host(L"settings");
		const auto expected = [&]() -> HWND
		{
			if (Whiteboard()) return Host(L"whiteboard");
			const auto tool = GetToolState();
			return tool && tool->tool != INKEYS_TOOL_SELECTION && tool->tool != INKEYS_TOOL_CLICK_THROUGH ? Host(L"canvas") : nullptr;
		};
		const bool ok = Wait([&] { const HWND owner = expected(); return Settled() && GetWindow(setting, GW_OWNER) == owner && Top(setting) == Top(owner); }, 6000);
		if (!ok) ++failures_;
		wchar_t b[300]; swprintf_s(b, L"%s %s：设置窗口 owner=0x%llX 期望=0x%llX 置顶=%d 白板=%d", ok ? L"符合" : L"不符", step,
			(unsigned long long)GetWindow(setting, GW_OWNER), (unsigned long long)expected(), Top(setting), Whiteboard()); Log().Info(b);
	}
	void LeaveWhiteboard()
	{
		for (int i = 0; i < 12 && !stop_ && Whiteboard(); ++i)
		{
			Fire(L"pager.whiteboard/More", INKEYS_BAR_ENVIRONMENT_WHITEBOARD); ::Sleep(150);
			Fire(L"pager.whiteboard.menu/Close", INKEYS_BAR_ENVIRONMENT_WHITEBOARD); Wait([&] { return !Whiteboard() && Settled(); }, 2500);
		}
		if (Whiteboard()) { ++failures_; Log().Warn(L"不符 白板退不出来"); }
	}
	static LRESULT CALLBACK StallProc(HWND w, UINT m, WPARAM a, LPARAM b)
	{
		if (m == WM_WINDOWPOSCHANGED) { const bool now = Top(w); if (now != last_.exchange(now) && stall_.exchange(false)) { ++stalled_; ::Sleep(1700); } }
		return CallWindowProcW(original_, w, m, a, b);
	}
	void StallOnce(const wchar_t* step, const wchar_t* id, uint32_t env = INKEYS_BAR_ENVIRONMENT_DESKTOP)
	{
		const int before = stalled_; stall_ = true; Fire(id, env);
		if (!Wait([&] { return stalled_ > before; }, 3000)) Log().Warn(std::wstring(L"没有触发拖延 ") + step);
		stall_ = false; ::Sleep(2200); Check(step);
	}
	void Stalls()
	{
		const HWND setting = Host(L"settings"); last_ = Top(setting);
		original_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(setting, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&StallProc)));
		StallOnce(L"选择到绘制时超时", L"Inkeys.Bar.Draw");
		StallOnce(L"绘制到选择时超时", L"Inkeys.Bar.Select");
		Fire(L"Inkeys.Bar.Draw"); Check(L"准备绘制");
		StallOnce(L"绘制到白板时超时", L"Inkeys.Bar.Whiteboard");
		if (!Whiteboard()) { Fire(L"Inkeys.Bar.Whiteboard"); Wait([&] { return Whiteboard() && Settled(); }, 4000); }
		Check(L"再次进入白板");
		Fire(L"pager.whiteboard/More", INKEYS_BAR_ENVIRONMENT_WHITEBOARD); ::Sleep(300);
		StallOnce(L"离开白板时超时", L"pager.whiteboard.menu/Close", INKEYS_BAR_ENVIRONMENT_WHITEBOARD);
		LeaveWhiteboard(); Check(L"离开白板");
		SetWindowLongPtrW(setting, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_));
	}
	void Script()
	{
		::Sleep(1500); SubscribeState(INKEYS_STATE_ALL); ::Sleep(800);
		Stalls();
		for (int round = 0; round < 1 && !stop_; ++round)
		{
			for (int i = 0; i < 60 && !stop_; ++i) { Fire(i % 2 ? L"Inkeys.Bar.Select" : L"Inkeys.Bar.Draw"); ::Sleep(3 + (i * 7) % 23); }
			Check(L"快速切换工具之后");
			for (int i = 0; i < 6 && !stop_; ++i)
			{
				Fire(L"Inkeys.Bar.Draw"); Fire(L"Inkeys.Bar.Whiteboard"); ::Sleep(20 + i * 40);
				Wait([&] { return Whiteboard() && Settled(); }, 2500); LeaveWhiteboard(); Fire(i % 2 ? L"Inkeys.Bar.Select" : L"Inkeys.Bar.Eraser");
			}
			Check(L"反复进出白板之后");
		}
		Log().Info(L"完成 不符=" + std::to_wstring(failures_) + L" 触发拖延=" + std::to_wstring(stalled_) + L" 已受理点击=" + std::to_wstring(sent_));
	}
	std::thread script_; std::atomic<bool> stop_{ false }; int failures_ = 0, sent_ = 0;
	static inline std::atomic<bool> stall_{ false }, last_{ false }; static inline std::atomic<int> stalled_{ 0 }; static inline WNDPROC original_ = nullptr;
};
INKEYS_PLUGIN_ENTRY(StressProbe)
