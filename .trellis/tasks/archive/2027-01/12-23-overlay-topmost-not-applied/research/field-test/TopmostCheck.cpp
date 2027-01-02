// Inkeys 置顶实机检查。单文件、静态链接，Win7 SP1 及以上与 Wine 可直接运行。
// 第一部分不需要 Inkeys：检查这台系统是否存在“断链后对根置顶无效”的规则，以及新办法能否救回。
// 第二部分针对正在运行的 Inkeys：主动把它的窗口链弄断并夹入一个普通窗口，计时看它多久自己恢复。
// 参数：/auto 不等待按键；/click 代替用户点一下主栏；/wait:秒 每种断法最长等待时间。
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <string>
#include <thread>
#include <vector>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "version.lib")

static constexpr UINT Plain = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
static constexpr UINT Single = Plain | SWP_NOOWNERZORDER;
static std::wstring g_report;
static bool g_auto = false, g_click = false;
static int g_wait = 12;

static void Say(const wchar_t* format, ...)
{
	wchar_t text[2048]{};
	va_list args; va_start(args, format); _vsnwprintf_s(text, _TRUNCATE, format, args); va_end(args);
	std::wstring line = text; line += L"\r\n"; g_report += line;
	DWORD written = 0; const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
	if (!WriteConsoleW(out, line.c_str(), static_cast<DWORD>(line.size()), &written, nullptr))
	{
		std::string utf8(line.size() * 3, 0);
		utf8.resize(WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()), utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr));
		WriteFile(out, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
	}
}
static void Pause(const wchar_t* text)
{
	Say(L"%s", text);
	if (g_auto) return;
	INPUT_RECORD record{}; DWORD read = 0; const HANDLE in = GetStdHandle(STD_INPUT_HANDLE); FlushConsoleInputBuffer(in);
	while (ReadConsoleInputW(in, &record, 1, &read) && !(record.EventType == KEY_EVENT && record.Event.KeyEvent.bKeyDown && record.Event.KeyEvent.wVirtualKeyCode == VK_RETURN));
}
static void Pump(DWORD milliseconds = 0)
{
	const DWORD start = GetTickCount();
	do
	{
		MSG message; while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
		if (milliseconds) Sleep(5);
	} while (GetTickCount() - start < milliseconds);
}
static bool Top(HWND hwnd) { return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0; }
static std::vector<HWND> Snapshot()
{
	std::vector<HWND> all; EnumWindows([](HWND hwnd, LPARAM p) -> BOOL { reinterpret_cast<std::vector<HWND>*>(p)->push_back(hwnd); return TRUE; }, reinterpret_cast<LPARAM>(&all)); return all;
}
static int Index(const std::vector<HWND>& all, HWND hwnd) { for (size_t i = 0; i < all.size(); ++i) if (all[i] == hwnd) return static_cast<int>(i); return -1; }
static std::wstring Title(HWND hwnd) { wchar_t text[256]{}; InternalGetWindowText(hwnd, text, 256); return text; }
// 掉队的成员逐个补进置顶层，再对根调用两次：与产品修复后的做法一致。
static void Rejoin(const std::vector<HWND>& members)
{
	for (HWND hwnd : members) if (!Top(hwnd)) SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, Single);
	SetWindowPos(members[0], HWND_TOPMOST, 0, 0, 0, 0, Plain); SetWindowPos(members[0], HWND_TOPMOST, 0, 0, 0, 0, Plain);
}
// 全部置顶、被拥有者在拥有者之上、根在夹层窗口之上。members[0] 为根。
static bool Healthy(const std::vector<HWND>& members, HWND cover)
{
	const auto all = Snapshot();
	for (HWND hwnd : members)
	{
		if (!Top(hwnd)) return false;
		const HWND owner = GetWindow(hwnd, GW_OWNER);
		if (owner && Index(all, hwnd) > Index(all, owner)) return false;
	}
	return Index(all, members[0]) < Index(all, cover);
}
// 让 strayed 中的窗口离开置顶层，并排到 cover 的正后方。
static bool Break(const std::vector<HWND>& strayed, HWND cover)
{
	for (HWND hwnd : strayed) if (!SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, Single)) return false;
	for (size_t i = 0; i < strayed.size(); ++i) if (!SetWindowPos(strayed[i], cover, 0, 0, 0, 0, Single)) return false;
	return true;
}
static LRESULT CALLBACK CoverProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	if (message == WM_CLOSE) return 0;
	if (message == WM_MOUSEACTIVATE && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE)) return MA_NOACTIVATE;
	if (message == WM_PAINT)
	{
		PAINTSTRUCT paint; const HDC dc = BeginPaint(hwnd, &paint); RECT area; GetClientRect(hwnd, &area);
		SetBkMode(dc, TRANSPARENT); const auto text = Title(hwnd); DrawTextW(dc, text.c_str(), -1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE); EndPaint(hwnd, &paint); return 0;
	}
	return DefWindowProcW(hwnd, message, wParam, lParam);
}
static HWND Create(const wchar_t* title, DWORD ex, DWORD style, int x, int y, int width, int height, HWND owner = nullptr)
{
	return CreateWindowExW(ex, L"Inkeys.TopmostCheck", title, style, x, y, width, height, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
}
static HWND CreateCover()
{
	RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0); const int width = (work.right - work.left) * 3 / 5, height = (work.bottom - work.top) * 3 / 5;
	const HWND cover = Create(L"模拟放映窗口（普通窗口，测试结束自动关闭）", WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW, work.left + width / 3, work.top + height / 3, width, height);
	ShowWindow(cover, SW_SHOW); SetForegroundWindow(cover); Pump(150); return cover;
}
static void Click(POINT point)
{
	POINT before{}; GetCursorPos(&before); SetCursorPos(point.x, point.y); Pump(40);
	INPUT input[2]{}; input[0].type = input[1].type = INPUT_MOUSE; input[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN; input[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
	SendInput(1, input, sizeof(INPUT)); Pump(40); SendInput(1, input + 1, sizeof(INPUT)); Pump(120); SetCursorPos(before.x, before.y);
}

static void CheckSystem()
{
	Say(L""); Say(L"【一】系统规则检查（不需要 Inkeys，约 3 秒，会闪过几个小窗口）");
	// 救不回的规则只在“置顶链所在线程不是前台线程”时出现，Inkeys 正是如此：前台窗口放在另一个线程，并先产生一次输入，消掉程序刚启动时的前台特权。
	const HWND pad = Create(L"pad", WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, 60, 60, 80, 80);
	ShowWindow(pad, SW_SHOWNOACTIVATE); Pump(80); Click({ 100, 100 }); DestroyWindow(pad); Pump();
	std::atomic<HWND> cover{ nullptr }; std::atomic<bool> quit{ false };
	std::thread front([&] { const HWND hwnd = CreateCover(); cover = hwnd; while (!quit) Pump(20); DestroyWindow(hwnd); });
	while (!cover) Pump(10);
	int oldStuck = 0, newStuck = 0;
	for (size_t strayed = 1; strayed <= 3; ++strayed)
	{
		bool ok[2]{};
		for (int fixed = 0; fixed < 2; ++fixed)
		{
			std::vector<HWND> chain;
			for (int i = 0; i < 4; ++i) chain.push_back(Create(L"chain", WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, WS_POPUP, 60 + i * 30, 60, 40, 40, i ? chain.back() : nullptr));
			for (HWND hwnd : chain) SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, Single);
			(void)Break({ chain.begin(), chain.begin() + strayed }, cover);
			if (fixed) Rejoin(chain); else for (int i = 0; i < 4; ++i) SetWindowPos(chain[0], HWND_TOPMOST, 0, 0, 0, 0, Plain);
			ok[fixed] = Healthy(chain, cover); DestroyWindow(chain[0]); Pump();
		}
		oldStuck += !ok[0]; newStuck += !ok[1];
		Say(L"  断开 %u 层：旧办法（只对根置顶 4 次）%s；新办法%s", static_cast<unsigned>(strayed), ok[0] ? L"恢复" : L"没恢复", ok[1] ? L"恢复" : L"没恢复");
	}
	quit = true; front.join(); Pump(50);
	Say(L"  结论：这台系统%s断链后救不回的规则；新办法%s。", oldStuck ? L"【存在】" : L"【没有出现】", newStuck ? L"【有救不回的情况，请把报告发回】" : L"全部救回");
}

struct Target { std::vector<HWND> members; std::vector<HWND> path; HWND bar = nullptr; DWORD process = 0; };
static Target FindInkeys()
{
	Target target; const auto all = Snapshot();
	for (HWND hwnd : all) if (Title(hwnd) == L"Inkeys BarWindow") { target.bar = hwnd; break; }
	if (!target.bar) return target;
	GetWindowThreadProcessId(target.bar, &target.process);
	for (HWND hwnd = target.bar; hwnd; hwnd = GetWindow(hwnd, GW_OWNER)) target.path.insert(target.path.begin(), hwnd);
	const HWND root = target.path[0]; target.members = target.path;
	for (HWND hwnd : all)
	{
		wchar_t name[64]{}; GetClassNameW(hwnd, name, 64); bool known = false; for (HWND member : target.members) known |= member == hwnd;
		if (known || !wcscmp(name, L"IME") || !wcscmp(name, L"MSCTFIME UI")) continue; // 系统附带的输入法窗口不归产品管
		if (wcsncmp(name, L"Inkeys", 6)) continue;
		HWND ancestor = hwnd; while (ancestor && ancestor != root) ancestor = GetWindow(ancestor, GW_OWNER);
		if (ancestor) target.members.push_back(hwnd);
	}
	return target;
}
static void CheckInkeys()
{
	Say(L""); Say(L"【二】Inkeys 实测（必定断链）");
	Pause(L"  请先打开 Inkeys，用鼠标或手点一下主栏，选中“画笔”。完成后回到这里按回车。");
	Target target = FindInkeys();
	if (!target.bar) { Say(L"  没有找到正在运行的 Inkeys，跳过。"); return; }
	if (g_click) { RECT area{}; GetWindowRect(target.bar, &area); Say(L"  （自动点一下主栏）"); Click({ (area.left + area.right) / 2, (area.top + area.bottom) / 2 }); Pump(600); target = FindInkeys(); }
	const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, target.process); wchar_t path[1024]{}; DWORD size = 1024;
	if (process && QueryFullProcessImageNameW(process, 0, path, &size))
	{
		DWORD unused = 0; std::vector<BYTE> info(GetFileVersionInfoSizeW(path, &unused)); VS_FIXEDFILEINFO* version = nullptr; UINT length = 0;
		if (!info.empty() && GetFileVersionInfoW(path, 0, static_cast<DWORD>(info.size()), info.data()) && VerQueryValueW(info.data(), L"\\", reinterpret_cast<void**>(&version), &length) && version)
			Say(L"  Inkeys 版本：%u.%u.%u.%u", HIWORD(version->dwFileVersionMS), LOWORD(version->dwFileVersionMS), HIWORD(version->dwFileVersionLS), LOWORD(version->dwFileVersionLS));
		WIN32_FILE_ATTRIBUTE_DATA file{}; SYSTEMTIME utc{}, local{};
		if (GetFileAttributesExW(path, GetFileExInfoStandard, &file) && FileTimeToSystemTime(&file.ftLastWriteTime, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
			Say(L"  程序文件时间：%04u-%02u-%02u %02u:%02u", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
	}
	if (process) CloseHandle(process);
	Say(L"  窗口链（从根到主栏）：");
	for (HWND hwnd : target.members) Say(L"    %s%s", Title(hwnd).c_str(), Top(hwnd) ? L"" : L"  （测试前就没有置顶）");

	struct Pattern { std::wstring name; std::vector<HWND> strayed; }; std::vector<Pattern> patterns;
	for (size_t count = 1; count < target.path.size(); ++count)
		patterns.push_back({ count + 1 == target.path.size() ? L"画布及以下全部掉队（主栏在上、画布在下）" : L"从根起 " + std::to_wstring(count) + L" 层掉队", { target.path.begin(), target.path.begin() + count } });
	for (HWND hwnd : target.members) { wchar_t name[64]{}; GetClassNameW(hwnd, name, 64); if (!wcsncmp(name, L"Inkeys.Setting", 14)) patterns.push_back({ L"设置窗口掉队", { hwnd } }); }

	const HWND cover = CreateCover(); int stuck = 0, done = 0;
	for (const auto& pattern : patterns)
	{
		SetLastError(0);
		if (!Break(pattern.strayed, cover))
		{
			const DWORD error = GetLastError();
			Say(L"  %s：无法操作 Inkeys 的窗口（错误 %lu）。%s", pattern.name.c_str(), error, error == ERROR_ACCESS_DENIED ? L"请右键本工具，以管理员身份运行。" : L""); Rejoin(target.members); continue;
		}
		bool broken = false; for (HWND hwnd : pattern.strayed) broken |= !Top(hwnd);
		const DWORD start = GetTickCount(); bool ok = false; DWORD elapsed = 0;
		while ((elapsed = GetTickCount() - start) < static_cast<DWORD>(g_wait) * 1000) { Pump(50); if (Healthy(target.members, cover)) { ok = true; break; } }
		++done; stuck += !ok;
		if (ok) Say(L"  %s：%s%.1f 秒后恢复", pattern.name.c_str(), broken ? L"" : L"（断开瞬间就被刷新补上）", (GetTickCount() - start) / 1000.0);
		else
		{
			Say(L"  %s：%d 秒内没有恢复", pattern.name.c_str(), g_wait);
			for (HWND hwnd : target.members) if (!Top(hwnd)) Say(L"      仍未置顶：%s", Title(hwnd).c_str());
			Rejoin(target.members); Pump(200);
			if (!Healthy(target.members, cover)) Say(L"      用新办法也没有救回，请把报告发回");
		}
	}
	DestroyWindow(cover); Pump(50);
	if (done) Say(L"  结论：%d 种断法中 %d 种没有自己恢复。%s", done, stuck, stuck ? L"这是【未修复】版本的表现。" : L"这是【已修复】版本的表现。");
	if (done && !stuck) Say(L"  如果测的是旧版本却显示已修复，多半是 Inkeys 刚启动、还没有任何操作，请点一下主栏再测。");
}

int wmain(int argc, wchar_t** argv)
{
	for (int i = 1; i < argc; ++i) { if (!_wcsicmp(argv[i], L"/auto")) g_auto = true; if (!_wcsicmp(argv[i], L"/click")) g_click = true; if (!_wcsnicmp(argv[i], L"/wait:", 6)) g_wait = _wtoi(argv[i] + 6); }
	WNDCLASSW type{}; type.lpfnWndProc = CoverProc; type.hInstance = GetModuleHandleW(nullptr); type.lpszClassName = L"Inkeys.TopmostCheck";
	type.hCursor = LoadCursorW(nullptr, IDC_ARROW); type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_APPWORKSPACE + 1); RegisterClassW(&type);
	Say(L"Inkeys 置顶实机检查 1.0");
	OSVERSIONINFOW os{ sizeof(os) }; const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
	if (auto get = reinterpret_cast<LONG(WINAPI*)(OSVERSIONINFOW*)>(GetProcAddress(nt, "RtlGetVersion"))) get(&os);
	const auto wine = reinterpret_cast<const char* (__cdecl*)()>(GetProcAddress(nt, "wine_get_version"));
	Say(L"系统：Windows %lu.%lu.%lu %s%hs%hs", os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber, os.szCSDVersion, wine ? " / Wine " : "", wine ? wine() : "");
	CheckSystem(); CheckInkeys();

	wchar_t path[MAX_PATH]{}; GetModuleFileNameW(nullptr, path, MAX_PATH); std::wstring file = path; SYSTEMTIME now{}; GetLocalTime(&now); wchar_t name[64]{};
	swprintf_s(name, L"置顶检查_%02u%02u_%02u%02u%02u.txt", now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond); file.resize(file.find_last_of(L'\\') + 1); file += name;
	std::string utf8(g_report.size() * 3 + 3, 0); utf8.resize(WideCharToMultiByte(CP_UTF8, 0, g_report.c_str(), static_cast<int>(g_report.size()), utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr)); utf8.insert(0, "\xEF\xBB\xBF");
	const HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); DWORD written = 0;
	if (out != INVALID_HANDLE_VALUE) { WriteFile(out, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr); CloseHandle(out); Say(L""); Say(L"报告已保存：%s", name); }
	else Say(L"报告保存失败，请截图。");
	Pause(L"按回车关闭。");
	return 0;
}
