// 真机探测插件：启动后自动走完场景，逐步记录插件窗口的归属、置顶与系统窗口层。
// 配合 run.py 使用，结果写进插件自己的日志。只用公开 SDK 接口；GetWindowBand 仅用于诊断。
#include <inkeys/plugin/plugin.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#pragma comment(lib, "user32.lib")
extern "C" IMAGE_DOS_HEADER __ImageBase;
using Clock = std::chrono::steady_clock;
class LayerProbe final : public inkeys::plugin::PluginBase
{
	enum { Bar, Canvas, Drawing, TopDrawing, OwnedBar, Self, Count }; // Self 在自己的窗口线程上挂接，窗口过程里再调用挂接接口
	static constexpr const wchar_t* Names[Count] = { L"bar", L"canvas", L"drawing", L"drawing(原置顶)", L"bar(原有owner)", L"自挂" };
	static constexpr const wchar_t* Anchors[Count] = { INKEYS_WINDOW_ANCHOR_BAR, INKEYS_WINDOW_ANCHOR_CANVAS, INKEYS_WINDOW_ANCHOR_DRAWING, INKEYS_WINDOW_ANCHOR_DRAWING, INKEYS_WINDOW_ANCHOR_BAR, INKEYS_WINDOW_ANCHOR_BAR };
	void OnReady() override
	{
		ui_ = std::thread([this] { try { Ui(); } catch (...) {} });
		script_ = std::thread([this] { try { Script(); } catch (...) {} });
	}
	void OnShutdown(const ShutdownContext&) override
	{
		stop_ = true;
		if (script_.joinable()) script_.join();
		if (uiThread_) PostThreadMessageW(uiThread_, WM_QUIT, 0, 0);
		if (ui_.joinable()) ui_.join();
	}
	void Ui()
	{
		const auto make = [](DWORD ex, int index, HWND owner)
		{ return CreateWindowExW(ex | WS_EX_TOOLWINDOW, L"Static", L"Layer probe", WS_POPUP | WS_BORDER | WS_VISIBLE, 60 + index * 130, 60, 120, 50, owner, nullptr, reinterpret_cast<HINSTANCE>(&__ImageBase), nullptr); };
		parent_ = make(0, 5, nullptr);
		for (int i = 0; i < Count; ++i) { windows_[i] = make(i == TopDrawing ? WS_EX_TOPMOST : 0, i, i == OwnedBar ? parent_ : nullptr); SetWindowTextW(windows_[i], Names[i]); }
		self_ = this;
		original_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(windows_[Self], GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&SelfProc)));
		uiThread_ = GetCurrentThreadId();
		MSG m{};
		while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
		for (HWND w : windows_) DestroyWindow(w);
		DestroyWindow(parent_);
	}
	// 1 挂到主栏，2 换到绘制，3 换回主栏，4 解除。都在窗口自己的线程上执行。
	static LRESULT CALLBACK SelfProc(HWND w, UINT m, WPARAM a, LPARAM b)
	{
		auto& handle = self_->attachments_[Self];
		if (m == WM_APP)
		{
			if (a == 1) handle = self_->AttachWindow(w, INKEYS_WINDOW_ANCHOR_BAR);
			else if (a == 4) handle.Detach();
			else return handle.SetAnchor(a == 2 ? INKEYS_WINDOW_ANCHOR_DRAWING : INKEYS_WINDOW_ANCHOR_BAR);
			return a == 4 || handle;
		}
		if (m == WM_WINDOWPOSCHANGING || m == WM_STYLECHANGING) { (void)handle.State(); ++self_->reentered_; }
		return CallWindowProcW(original_, w, m, a, b);
	}
	void SelfStep(int step)
	{
		DWORD_PTR result = 0;
		if (!SendMessageTimeoutW(windows_[Self], WM_APP, step, 0, SMTO_NORMAL, 5000, &result) || !result) { ++failures_; Log().Warn(L"不符 [自挂] 步骤 " + std::to_wstring(step) + L" 没有返回或失败"); }
	}
	static int Band(HWND w)
	{
		using Fn = BOOL(WINAPI*)(HWND, DWORD*);
		static const auto read = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetWindowBand"));
		DWORD v = 0; return read && read(w, &v) ? int(v) : -1;
	}
	static bool Top(HWND w) { return (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }
	static bool Above(HWND a, HWND b) { for (HWND w = GetWindow(a, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) if (w == b) return true; return false; }
	HWND Host(const wchar_t* id) const { for (const auto& w : GetInkeysWindows()) if (w.id == id) return w.hwnd; return nullptr; }
	std::wstring Id(HWND h) const { if (!h) return L"无"; if (h == parent_) return L"插件自己的窗口"; for (const auto& w : GetInkeysWindows()) if (w.hwnd == h) return w.id; return L"其他"; }
	bool Sleep(int ms) const { const auto end = Clock::now() + std::chrono::milliseconds(ms); while (!stop_ && Clock::now() < end) ::Sleep(20); return !stop_; }
	template <class F> int Wait(F&& ok, int ms) { const auto b = Clock::now(); while (!stop_) { const int e = int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - b).count()); if (ok()) return e; if (e > ms) return -1; ::Sleep(5); } return -1; }
	bool Click(const wchar_t* id, uint32_t env = INKEYS_BAR_ENVIRONMENT_DESKTOP)
	{
		std::atomic<int> done{ 0 }; HRESULT code = E_FAIL;
		// 受理后的结果在工作线程送达；脚本在自己的线程上等。
		auto shared = std::make_shared<std::pair<std::atomic<int>, std::atomic<HRESULT>>>();
		for (int attempt = 0; attempt < 20 && !stop_; ++attempt)
		{
			shared->first = 0;
			code = ClickUiElement(id, env, [shared](HRESULT r) { shared->second = r; shared->first = 1; });
			if (SUCCEEDED(code)) { Wait([&] { return shared->first.load() != 0; }, 4000); code = shared->first ? shared->second.load() : E_ABORT; }
			if (SUCCEEDED(code)) break;
			Sleep(250);
		}
		wchar_t b[200]; swprintf_s(b, L"点击 %s 结果 0x%08X", id, unsigned(code)); Log().Info(b);
		(void)done; return SUCCEEDED(code);
	}
	// 期望：owner 是谁、是否置顶；等到全部满足为止，报告用时。
	void Expect(const wchar_t* step, int i, const wchar_t* owner, bool top)
	{
		const HWND w = windows_[i], target = owner ? (std::wstring(owner) == L"parent" ? parent_ : Host(owner)) : nullptr;
		// 与主栏的先后：画布点位在主栏之下。绘制点位与主栏的先后没有约定，只记录。白板期间主栏隐藏，不比较。
		const HWND bar = Host(L"bar");
		const auto order = [&]
		{
			if (!target || target == parent_ || !IsWindowVisible(bar)) return true;
			return i == Bar || i == OwnedBar || i == Self ? Above(w, bar) : i != Canvas || Above(bar, w);
		};
		const auto ok = [&] { return GetWindow(w, GW_OWNER) == target && Top(w) == top && (!target || Above(w, target)) && order(); };
		int ms = Wait(ok, 1500);
		if (ms >= 0) { ::Sleep(60); if (!ok()) ms = -1; } // 到位之后不能再变回去
 if (ms < 0 && !stop_) ++failures_;
		wchar_t b[400]; swprintf_s(b, L"%s [%s] %s owner=%s(期望 %s) 置顶=%d(期望 %d) 层=%d 目标层=%d 状态=%u 在目标之上=%d 在主栏之上=%d 用时=%d", ms < 0 ? L"不符" : L"符合", step, Names[i],
			Id(GetWindow(w, GW_OWNER)).c_str(), owner ? owner : L"无", Top(w), top, Band(w), target ? Band(target) : 0, attachments_[i].State(), target ? Above(w, target) : 1, Above(w, bar), ms);
		Log().Info(b);
	}
	void All(const wchar_t* step, const wchar_t* drawing, bool top)
	{
		if (stop_) return;
		Expect(step, Bar, L"bar", true); Expect(step, Canvas, L"canvas", true); Expect(step, Drawing, drawing, top); Expect(step, TopDrawing, drawing, top); Expect(step, OwnedBar, L"bar", true); Expect(step, Self, L"bar", true);
	}
	void Script()
	{
		if (!Sleep(1500)) return;
		SubscribeState(INKEYS_STATE_ALL); Sleep(1000);
		const HWND bar = Host(L"bar"), canvas = Host(L"canvas");
		wchar_t b[200]; swprintf_s(b, L"主栏层=%d 画布层=%d 普通窗口层=%d 原置顶窗口层=%d", Band(bar), Band(canvas), Band(windows_[Bar]), Band(windows_[TopDrawing])); Log().Info(b);
		// 主栏窗口线程的响应：修复不能拖慢它。
		std::thread latency([&] { long long worst = 0; while (!stop_ && !finished_) { const auto t = Clock::now(); DWORD_PTR r; SendMessageTimeoutW(bar, WM_NULL, 0, 0, SMTO_NORMAL, 3000, &r); worst = (std::max)(worst, (long long)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count()); ::Sleep(5); } worst_ = worst; });
		SelfStep(1);
		for (int i = 0; i < Self; ++i) { HRESULT e = S_OK; attachments_[i] = AttachWindow(windows_[i], Anchors[i], &e); if (!attachments_[i]) { swprintf_s(b, L"挂接 %s 失败 0x%08X", Names[i], unsigned(e)); Log().Warn(b); ++failures_; } }
		All(L"选择", nullptr, false);
		Click(L"Inkeys.Bar.Draw"); All(L"绘制", L"canvas", true);
		Click(L"Inkeys.Bar.Select"); All(L"回到选择", nullptr, false);
		Click(L"Inkeys.Bar.Draw"); All(L"再次绘制", L"canvas", true);
		if (Click(L"Inkeys.Bar.Whiteboard"))
		{
			Wait([&] { const auto s = GetSceneState(); return s && s->scene == INKEYS_SCENE_WHITEBOARD && !s->switching; }, 8000); All(L"白板", L"whiteboard", false);
			Click(L"pager.whiteboard/More", INKEYS_BAR_ENVIRONMENT_WHITEBOARD); Sleep(500); Click(L"pager.whiteboard.menu/Close", INKEYS_BAR_ENVIRONMENT_WHITEBOARD);
			const int left = Wait([&] { const auto s = GetSceneState(); return s && s->scene != INKEYS_SCENE_WHITEBOARD && !s->switching; }, 8000);
			swprintf_s(b, L"离开白板用时 %d", left); Log().Info(b); if (left < 0) ++failures_;
			const auto tool = GetToolState(); const bool drawing = tool && tool->tool != INKEYS_TOOL_SELECTION;
			All(L"离开白板", drawing ? L"canvas" : nullptr, drawing);
		}
		Click(L"Inkeys.Bar.Select"); All(L"最后选择", nullptr, false);
		if (!stop_) { attachments_[Drawing].SetAnchor(INKEYS_WINDOW_ANCHOR_BAR); Expect(L"绘制换到主栏", Drawing, L"bar", true); attachments_[Drawing].SetAnchor(INKEYS_WINDOW_ANCHOR_DRAWING); Expect(L"主栏换回绘制", Drawing, nullptr, false); }
		if (!stop_) { SelfStep(2); Expect(L"自挂换到绘制", Self, nullptr, false); SelfStep(3); Expect(L"自挂换回主栏", Self, L"bar", true); }
		SelfStep(4);
		for (int i = 0; i < Self; ++i) attachments_[i].Detach();
		if (!stop_) { Expect(L"解除", Bar, nullptr, false); Expect(L"解除", Canvas, nullptr, false); Expect(L"解除", Drawing, nullptr, false); Expect(L"解除", TopDrawing, nullptr, true); Expect(L"解除", OwnedBar, L"parent", false); Expect(L"解除", Self, nullptr, false); }
		finished_ = true; latency.join();
		swprintf_s(b, L"完成 不符=%d 主栏最长响应=%lld毫秒 重入=%d%s", failures_, worst_, reentered_.load(), stop_ ? L"（中途停止）" : L""); Log().Info(b);
	}
	std::thread ui_, script_; std::atomic<DWORD> uiThread_{ 0 }; std::atomic<bool> stop_{ false }, finished_{ false };
	HWND windows_[Count]{}, parent_ = nullptr; inkeys::plugin::WindowAttachment attachments_[Count]; int failures_ = 0; long long worst_ = 0; std::atomic<int> reentered_{ 0 };
	static inline LayerProbe* self_ = nullptr; static inline WNDPROC original_ = nullptr;
};
INKEYS_PLUGIN_ENTRY(LayerProbe)
