// Inkeys 书写延迟诊断工具（手动使用，不进解决方案、CI 或自动测试）。
// 在低性能设备（Win7 SP1 / Win10，x86/x64）上自动测量 Inkeys 的可见书写延迟：
// 环境报告 → 用户把 Inkeys 切到绘制模式 → 按“负载 × GPU 调度档位 × 电源节流”矩阵画同心圆环并截屏 → 收集日志 → 恢复原状。
// 约束：不修改 Inkeys 配置、不写注册表、不安装任何东西；输出只写到工具所在目录；Win8+ 才有的接口全部动态获取。
// 不使用 std::filesystem：新版 MSVC STL 静态库会因此导入 CreateFile2/CopyFile2（Win8+），Win7 无法加载。
// 构建：Scripts/LatencyDiag/Start-LatencyDiag.ps1（cl /std:c++20 /O2 /EHsc /MT /utf-8，_WIN32_WINNT=0x0601）。

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <shellapi.h>
#include <dxgi.h>
#include <dwmapi.h>
#include <powrprof.h>
#include <mmsystem.h>
#include <wincrypt.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "crypt32.lib")

// STL 静态库在 x86 上直接导入 GetSystemTimePreciseAsFileTime（Win8+）：与 Inkeys 的 Draw3.Win7Compat.cpp 相同，
// 用同名导入指针转到兼容实现，Win7 上退回 GetSystemTimeAsFileTime。
namespace
{
	using PreciseTimeFn = void(WINAPI*)(LPFILETIME);
}
extern "C" void WINAPI InkeysCompatSystemTimePrecise(LPFILETIME value) noexcept
{
	if (!value) return;
	static const PreciseTimeFn precise = reinterpret_cast<PreciseTimeFn>(
		GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemTimePreciseAsFileTime"));
	if (precise) precise(value);
	else GetSystemTimeAsFileTime(value);
}
#if !defined(_M_IX86)
extern "C" PreciseTimeFn __imp_GetSystemTimePreciseAsFileTime = InkeysCompatSystemTimePrecise;
#endif
// x86 的导入指针符号带 @4 修饰（__imp__GetSystemTimePreciseAsFileTime@4），C++ 无法定义，且 /alternatename
// 在 kernel32.lib 已能解析时不生效：由 Scripts/LatencyDiag/Win7CompatX86.asm 定义并指向上面的函数。

namespace
{
	constexpr double kPi = 3.14159265358979323846;
	// 进程级 GPU 调度类（d3dkmthk.h 的 D3DKMT_SCHEDULINGPRIORITYCLASS）：与 Inkeys 设置页三档一致。
	constexpr int kClassNormal = 2, kClassHigh = 4, kClassRealtime = 5;
	// PROCESS_POWER_THROTTLING_STATE（自行声明以便按 Win7 头文件编译）。
	struct PowerThrottlingState { ULONG Version, ControlMask, StateMask; };
	constexpr ULONG kThrottleExecutionSpeed = 0x1;
	constexpr int kProcessPowerThrottlingClass = 4; // PROCESS_INFORMATION_CLASS::ProcessPowerThrottling

	using SetSchedulingClassFn = LONG(APIENTRY*)(HANDLE, int);
	using GetSchedulingClassFn = LONG(APIENTRY*)(HANDLE, int*);
	using SetProcessInformationFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
	using GetProcessInformationFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);

	struct Api
	{
		SetSchedulingClassFn setClass = nullptr;
		GetSchedulingClassFn getClass = nullptr;
		SetProcessInformationFn setInfo = nullptr;
		GetProcessInformationFn getInfo = nullptr;
	} g_api;

	std::atomic<bool> g_abort = false;
	std::ofstream* g_console = nullptr; // 控制台输出同步写入 console.txt（UTF-8）

	// ---------- 字符串与文件 ----------
	std::string Utf8(const std::wstring& text)
	{
		if (text.empty()) return {};
		const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
		std::string result(static_cast<size_t>(bytes), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), bytes, nullptr, nullptr);
		return result;
	}

	std::wstring Widen(const std::string& text)
	{
		if (text.empty()) return {};
		const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
		std::wstring result(static_cast<size_t>(count), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(), count);
		return result;
	}

	std::wstring Format(const wchar_t* format, ...)
	{
		wchar_t buffer[2048] = {};
		va_list args;
		va_start(args, format);
		_vsnwprintf_s(buffer, _TRUNCATE, format, args);
		va_end(args);
		return buffer;
	}

	std::wstring Join(const std::wstring& directory, const std::wstring& name)
	{
		if (directory.empty()) return name;
		return directory.back() == L'\\' ? directory + name : directory + L"\\" + name;
	}

	std::wstring ParentOf(const std::wstring& path)
	{
		const size_t slash = path.find_last_of(L"\\/");
		return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
	}

	std::wstring FileNameOf(const std::wstring& path)
	{
		const size_t slash = path.find_last_of(L"\\/");
		return slash == std::wstring::npos ? path : path.substr(slash + 1);
	}

	bool FileExists(const std::wstring& path)
	{
		const DWORD attributes = GetFileAttributesW(path.c_str());
		return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
	}

	void WriteUtf8File(const std::wstring& path, const std::wstring& text, bool bom = true)
	{
		std::ofstream file(path.c_str(), std::ios::binary);
		if (bom) file << "\xEF\xBB\xBF";
		file << Utf8(text);
	}

	std::string ReadFileBytes(const std::wstring& path)
	{
		std::ifstream file(path.c_str(), std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	}

	std::optional<ULONGLONG> FileSize(const std::wstring& path)
	{
		WIN32_FILE_ATTRIBUTE_DATA data{};
		if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) || (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
			return std::nullopt;
		return (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
	}

	// 只用“共享读”打开：仍有进程持有写权限（WPR 收尾等）时失败。打包前据此等待文件写完。
	bool NoWritersOpen(const std::wstring& path)
	{
		const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE) return false;
		CloseHandle(file);
		return true;
	}

	// 读 key=value 文本（StressLoad 状态快照）：UTF-8，按第一个 '=' 拆分。
	std::map<std::wstring, std::wstring> ReadKeyValues(const std::wstring& path)
	{
		std::map<std::wstring, std::wstring> values;
		const std::wstring text = Widen(ReadFileBytes(path));
		size_t begin = 0;
		while (begin < text.size())
		{
			size_t end = text.find(L'\n', begin);
			if (end == std::wstring::npos) end = text.size();
			std::wstring line = text.substr(begin, end - begin);
			if (!line.empty() && line.back() == L'\r') line.pop_back();
			const size_t equal = line.find(L'=');
			if (equal != std::wstring::npos) values[line.substr(0, equal)] = line.substr(equal + 1);
			begin = end + 1;
		}
		return values;
	}

	std::wstring ValueOr(const std::map<std::wstring, std::wstring>& values, const wchar_t* key, const wchar_t* fallback = L"?")
	{
		const auto found = values.find(key);
		return found == values.end() ? std::wstring(fallback) : found->second;
	}

	// 已排序样本的分位数（最近秩）。
	double Percentile(const std::vector<double>& sorted, double q)
	{
		if (sorted.empty()) return NAN;
		const size_t index = (std::min)(sorted.size() - 1, static_cast<size_t>(std::ceil(q * static_cast<double>(sorted.size()))) - (q > 0.0 ? 1 : 0));
		return sorted[index];
	}

	// ---------- 输出 ----------
	void Out(const std::wstring& text)
	{
		const std::wstring line = text + L"\r\n";
		DWORD written = 0;
		const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
		if (!WriteConsoleW(output, line.c_str(), static_cast<DWORD>(line.size()), &written, nullptr))
		{
			const std::string utf8 = Utf8(line);
			WriteFile(output, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
		}
		if (g_console) { *g_console << Utf8(text) << "\n"; g_console->flush(); }
	}

	std::wstring ReadLine()
	{
		wchar_t buffer[128] = {};
		DWORD read = 0;
		if (!ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), buffer, 127, &read, nullptr)) return {};
		std::wstring answer(buffer, read);
		while (!answer.empty() && (answer.back() == L'\r' || answer.back() == L'\n' || answer.back() == L' ')) answer.pop_back();
		return answer;
	}

	bool AskYesNo(const std::wstring& question, bool defaultYes)
	{
		Out(question + (defaultYes ? L" [Y/n]" : L" [y/N]"));
		const std::wstring answer = ReadLine();
		if (answer.empty()) return defaultYes;
		return answer[0] == L'y' || answer[0] == L'Y';
	}

	void WaitEnter(const std::wstring& prompt)
	{
		Out(prompt);
		(void)ReadLine();
	}

	double NowMs()
	{
		static const LARGE_INTEGER frequency = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return f; }();
		LARGE_INTEGER counter{};
		QueryPerformanceCounter(&counter);
		return static_cast<double>(counter.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart);
	}

	void SleepUntil(double targetMs)
	{
		for (;;)
		{
			const double remaining = targetMs - NowMs();
			if (remaining <= 0.0) return;
			if (remaining > 2.0) Sleep(1);
			else std::this_thread::yield();
		}
	}

	std::wstring ModuleDirectory()
	{
		wchar_t path[MAX_PATH * 2] = {};
		GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
		return ParentOf(path);
	}

	// ---------- 环境 ----------
	struct OsVersion { DWORD major = 0, minor = 0, build = 0; };
	OsVersion QueryOs()
	{
		using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
		const auto rtl = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
		RTL_OSVERSIONINFOW info{};
		info.dwOSVersionInfoSize = sizeof(info);
		if (!rtl || rtl(&info) != 0) return {};
		return { info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber };
	}

	std::wstring RegistryString(HKEY root, const wchar_t* key, const wchar_t* value)
	{
		wchar_t buffer[512] = {};
		DWORD size = sizeof(buffer);
		if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return L"?";
		return buffer;
	}

	std::optional<DWORD> RegistryDword(HKEY root, const wchar_t* key, const wchar_t* value)
	{
		DWORD data = 0, size = sizeof(data);
		if (RegGetValueW(root, key, value, RRF_RT_REG_DWORD, nullptr, &data, &size) != ERROR_SUCCESS) return std::nullopt;
		return data;
	}

	// ---------- 适配器内核能力（D3DKMT） ----------
	// 结构按 d3dkmthk.h / d3dkmdt.h 的 Windows 布局自行声明（按 Win7 头文件编译时这些定义不可见），接口全部动态获取。
	struct KmtOpenAdapterFromLuid { LUID AdapterLuid; UINT hAdapter; };
	struct KmtOpenAdapterFromGdiDisplayName { WCHAR DeviceName[32]; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; };
	struct KmtQueryAdapterInfo { UINT hAdapter; int Type; void* pPrivateDriverData; UINT PrivateDriverDataSize; };
	struct KmtCloseAdapter { UINT hAdapter; };
	struct KmtWddm12Caps { int GraphicsPreemptionGranularity; int ComputePreemptionGranularity; UINT Flags; };
	constexpr int kKmtQueryDriverVersion = 13, kKmtQueryWddm12Caps = 17, kKmtQueryWddm27Caps = 70; // KMTQUERYADAPTERINFOTYPE
	using KmtOpenFromLuidFn = LONG(APIENTRY*)(KmtOpenAdapterFromLuid*);
	using KmtOpenFromGdiFn = LONG(APIENTRY*)(KmtOpenAdapterFromGdiDisplayName*);
	using KmtQueryFn = LONG(APIENTRY*)(const KmtQueryAdapterInfo*);
	using KmtCloseFn = LONG(APIENTRY*)(const KmtCloseAdapter*);

	const wchar_t* GraphicsPreemptionName(int value)
	{
		switch (value)
		{
		case 0: return L"none";
		case 100: return L"dma-buffer";
		case 200: return L"primitive";
		case 300: return L"triangle";
		case 400: return L"pixel";
		case 500: return L"shader";
		default: return L"?";
		}
	}

	const wchar_t* ComputePreemptionName(int value)
	{
		switch (value)
		{
		case 0: return L"none";
		case 100: return L"dma-buffer";
		case 200: return L"dispatch";
		case 300: return L"thread-group";
		case 400: return L"thread";
		case 500: return L"shader";
		default: return L"?";
		}
	}

	// WDDM 版本、GPU 抢占粒度、硬件加速 GPU 调度（HAGS）实际状态。抢占粒度决定 Inkeys 的帧最多要等竞争程序多久：
	// dma-buffer 级只能等对方整个命令包执行完（2026-11-20 UHD 730 轨迹中约 36–70 ms）。
	std::wstring QueryKmtCaps(IDXGIAdapter1* adapter, const LUID& luid)
	{
		const HMODULE gdi32 = GetModuleHandleW(L"gdi32.dll");
		const auto openFromLuid = reinterpret_cast<KmtOpenFromLuidFn>(GetProcAddress(gdi32, "D3DKMTOpenAdapterFromLuid"));
		const auto openFromGdi = reinterpret_cast<KmtOpenFromGdiFn>(GetProcAddress(gdi32, "D3DKMTOpenAdapterFromGdiDisplayName"));
		const auto query = reinterpret_cast<KmtQueryFn>(GetProcAddress(gdi32, "D3DKMTQueryAdapterInfo"));
		const auto close = reinterpret_cast<KmtCloseFn>(GetProcAddress(gdi32, "D3DKMTCloseAdapter"));
		if (!query || !close) return L"kmt=unavailable";
		UINT handle = 0;
		if (openFromLuid)
		{
			KmtOpenAdapterFromLuid open{ luid, 0 };
			if (openFromLuid(&open) == 0) handle = open.hAdapter;
		}
		if (!handle && openFromGdi)
		{
			// Win7 没有按 LUID 打开的接口：改用该适配器第一个输出的 GDI 设备名（无输出的适配器查不到）。
			IDXGIOutput* output = nullptr;
			if (SUCCEEDED(adapter->EnumOutputs(0, &output)) && output)
			{
				DXGI_OUTPUT_DESC desc{};
				if (SUCCEEDED(output->GetDesc(&desc)))
				{
					KmtOpenAdapterFromGdiDisplayName open{};
					wcsncpy_s(open.DeviceName, desc.DeviceName, _TRUNCATE);
					if (openFromGdi(&open) == 0) handle = open.hAdapter;
				}
				output->Release();
			}
		}
		if (!handle) return L"kmt=open-failed";
		std::wstring text;
		UINT driverVersion = 0;
		KmtQueryAdapterInfo info{ handle, kKmtQueryDriverVersion, &driverVersion, sizeof(driverVersion) };
		text += query(&info) == 0 ? Format(L"wddm=%u.%u", driverVersion / 1000, driverVersion % 1000 / 100) : std::wstring(L"wddm=?");
		KmtWddm12Caps caps{};
		info = { handle, kKmtQueryWddm12Caps, &caps, sizeof(caps) };
		text += query(&info) == 0
			? Format(L" preemption=graphics:%s,compute:%s", GraphicsPreemptionName(caps.GraphicsPreemptionGranularity),
				ComputePreemptionName(caps.ComputePreemptionGranularity))
			: std::wstring(L" preemption=n/a");
		UINT hardwareScheduling = 0; // D3DKMT_WDDM_2_7_CAPS：bit0 支持、bit1 已启用、bit2 系统默认启用
		info = { handle, kKmtQueryWddm27Caps, &hardwareScheduling, sizeof(hardwareScheduling) };
		text += query(&info) == 0
			? Format(L" hags=supported:%u,enabled:%u,defaultOn:%u", hardwareScheduling & 1u, (hardwareScheduling >> 1) & 1u, (hardwareScheduling >> 2) & 1u)
			: std::wstring(L" hags=n/a");
		const KmtCloseAdapter closeInfo{ handle };
		close(&closeInfo);
		return text;
	}

	// 虚拟显卡厂商：结果只反映宿主显卡经虚拟化后的表现，不能代表真机。
	const wchar_t* VirtualAdapterVendor(UINT vendor, UINT device)
	{
		switch (vendor)
		{
		case 0x15AD: return L"VMware";
		case 0x80EE: return L"VirtualBox";
		case 0x1AB8: return L"Parallels";
		case 0x1234: return L"QEMU";
		case 0x1AF4: return L"virtio";
		case 0x1B36: return L"QXL";
		case 0x1414: return device == 0x5353 ? L"Hyper-V" : nullptr;
		default: return nullptr;
		}
	}

	std::wstring JsonEscape(const std::wstring& text)
	{
		std::wstring result;
		for (const wchar_t ch : text)
		{
			if (ch == L'"' || ch == L'\\') { result += L'\\'; result += ch; }
			else if (ch < 0x20) result += Format(L"\\u%04x", static_cast<unsigned>(ch));
			else result += ch;
		}
		return result;
	}

	struct EnvReport
	{
		std::wstring text;                                    // report.txt 段落
		std::vector<std::pair<std::wstring, std::wstring>> kv; // env.json
		void Add(const std::wstring& key, const std::wstring& value)
		{
			text += key + L": " + value + L"\r\n";
			kv.emplace_back(key, value);
		}
	};

	void CollectEnvironment(EnvReport& env, const OsVersion& os, std::wstring& virtualMachine)
	{
		wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1] = {};
		DWORD computerSize = ARRAYSIZE(computer);
		GetComputerNameW(computer, &computerSize);
		env.Add(L"computer", computer);
		const wchar_t* versionKey = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
		const std::optional<DWORD> ubr = RegistryDword(HKEY_LOCAL_MACHINE, versionKey, L"UBR");
		env.Add(L"os", ubr ? Format(L"%lu.%lu.%lu.%lu", os.major, os.minor, os.build, *ubr) : Format(L"%lu.%lu.%lu", os.major, os.minor, os.build));
		// Win11 的注册表 ProductName 仍写“Windows 10 …”，按版本号（22000 起为 Win11）更正。
		std::wstring osName = RegistryString(HKEY_LOCAL_MACHINE, versionKey, L"ProductName");
		if (os.major == 10 && os.build >= 22000 && osName.rfind(L"Windows 10", 0) == 0) osName.replace(0, 10, L"Windows 11");
		env.Add(L"osName", osName);
		std::wstring displayVersion = RegistryString(HKEY_LOCAL_MACHINE, versionKey, L"DisplayVersion");
		if (displayVersion == L"?") displayVersion = RegistryString(HKEY_LOCAL_MACHINE, versionKey, L"ReleaseId");
		if (displayVersion == L"?") displayVersion = RegistryString(HKEY_LOCAL_MACHINE, versionKey, L"CSDVersion");
		env.Add(L"osVersion", displayVersion);
		SYSTEM_INFO system{};
		GetNativeSystemInfo(&system);
		env.Add(L"cpu", RegistryString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString"));
		env.Add(L"logicalProcessors", std::to_wstring(system.dwNumberOfProcessors));
		env.Add(L"nativeArch", system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? L"x64" :
			system.wProcessorArchitecture == 12 /* PROCESSOR_ARCHITECTURE_ARM64 */ ? L"arm64" :
			system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL ? L"x86" : L"other");
		MEMORYSTATUSEX memory{ sizeof(memory) };
		GlobalMemoryStatusEx(&memory);
		env.Add(L"memoryMiB", std::to_wstring(memory.ullTotalPhys / (1024 * 1024)));
		const wchar_t* biosKey = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
		const std::wstring systemModel = RegistryString(HKEY_LOCAL_MACHINE, biosKey, L"SystemManufacturer") + L" / " +
			RegistryString(HKEY_LOCAL_MACHINE, biosKey, L"SystemProductName");
		env.Add(L"systemModel", systemModel);
		for (const wchar_t* marker : { L"VMware", L"VirtualBox", L"Virtual Machine", L"KVM", L"QEMU", L"Parallels", L"Xen" })
			if (virtualMachine.empty() && systemModel.find(marker) != std::wstring::npos) virtualMachine = std::wstring(L"system=") + marker;

		IDXGIFactory1* factory = nullptr;
		if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory)
		{
			IDXGIAdapter1* adapter = nullptr;
			for (UINT index = 0; factory->EnumAdapters1(index, &adapter) != DXGI_ERROR_NOT_FOUND; ++index)
			{
				DXGI_ADAPTER_DESC1 desc{};
				adapter->GetDesc1(&desc);
				LARGE_INTEGER umd{};
				std::wstring driver = L"?";
				if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
					driver = Format(L"%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart), HIWORD(umd.LowPart), LOWORD(umd.LowPart));
				env.Add(Format(L"adapter%u", index), Format(L"%s vendor=0x%04X device=0x%04X dedicatedMiB=%llu sharedMiB=%llu driver=%s flags=0x%X %s",
					desc.Description, desc.VendorId, desc.DeviceId,
					static_cast<unsigned long long>(desc.DedicatedVideoMemory / (1024 * 1024)),
					static_cast<unsigned long long>(desc.SharedSystemMemory / (1024 * 1024)), driver.c_str(), desc.Flags,
					QueryKmtCaps(adapter, desc.AdapterLuid).c_str()));
				if (const wchar_t* vendor = VirtualAdapterVendor(desc.VendorId, desc.DeviceId); vendor && virtualMachine.empty())
					virtualMachine = std::wstring(L"adapter=") + vendor;
				adapter->Release();
			}
			factory->Release();
		}
		// HAGS 的用户/系统策略（实际是否生效以各适配器的 hags=…enabled 为准）。
		const std::optional<DWORD> hwSchMode = RegistryDword(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"HwSchMode");
		env.Add(L"hagsPolicy", !hwSchMode ? L"default (HwSchMode absent)" : *hwSchMode == 2 ? L"on (HwSchMode=2)" :
			*hwSchMode == 1 ? L"off (HwSchMode=1)" : Format(L"HwSchMode=%lu", *hwSchMode));
		env.Add(L"virtualMachine", virtualMachine.empty() ? L"no" : L"yes (" + virtualMachine + L")");

		DEVMODEW mode{};
		mode.dmSize = sizeof(mode);
		if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode))
			env.Add(L"display", Format(L"%lux%lu@%luHz", mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency));
		if (HDC screen = GetDC(nullptr))
		{
			env.Add(L"dpi", std::to_wstring(GetDeviceCaps(screen, LOGPIXELSX)));
			ReleaseDC(nullptr, screen);
		}
		env.Add(L"monitors", std::to_wstring(GetSystemMetrics(SM_CMONITORS)));
		BOOL composition = FALSE;
		env.Add(L"dwmComposition", SUCCEEDED(DwmIsCompositionEnabled(&composition)) ? (composition ? L"on" : L"off") : L"?");

		GUID* scheme = nullptr;
		if (PowerGetActiveScheme(nullptr, &scheme) == ERROR_SUCCESS && scheme)
		{
			wchar_t name[256] = {};
			DWORD size = sizeof(name);
			if (PowerReadFriendlyName(nullptr, scheme, nullptr, nullptr, reinterpret_cast<UCHAR*>(name), &size) == ERROR_SUCCESS)
				env.Add(L"powerPlan", name);
			LocalFree(scheme);
		}
		SYSTEM_POWER_STATUS power{};
		if (GetSystemPowerStatus(&power))
			env.Add(L"power", Format(L"ac=%u battery=%u%% saver=%u", power.ACLineStatus,
				power.BatteryLifePercent, power.SystemStatusFlag));
		env.Add(L"api.D3DKMTSetProcessSchedulingPriorityClass", g_api.setClass ? L"yes" : L"no");
		env.Add(L"api.SetProcessInformation", g_api.setInfo ? L"yes" : L"no");
	}

	std::wstring FileVersion(const std::wstring& path)
	{
		DWORD handle = 0;
		const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
		if (!size) return L"?";
		std::vector<BYTE> data(size);
		if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return L"?";
		VS_FIXEDFILEINFO* info = nullptr;
		UINT length = 0;
		if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info) return L"?";
		return Format(L"%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
			HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
	}

	// 只做文本查找：报告相关配置键的原样取值，不解析也不修改配置文件。
	std::wstring ConfigValue(const std::string& json, const char* key)
	{
		const std::string needle = std::string("\"") + key + "\"";
		const size_t at = json.find(needle);
		if (at == std::string::npos) return L"(absent)";
		const size_t colon = json.find(':', at + needle.size());
		if (colon == std::string::npos) return L"?";
		const size_t end = json.find_first_of(",}\r\n", colon + 1);
		std::string value = json.substr(colon + 1, end == std::string::npos ? std::string::npos : end - colon - 1);
		while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
		while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.pop_back();
		return Widen(value);
	}

	// ---------- Inkeys 日志 ----------
	// PID 会复用，正文里也可能提到别的进程。只认本进程启动后创建且会话头匹配的统一日志。
	std::wstring FindSessionLog(const std::wstring& logsDir, DWORD pid, const FILETIME& processStart)
	{
		if (logsDir.empty() || (!processStart.dwLowDateTime && !processStart.dwHighDateTime)) return {};
		const std::string needle = " pid=" + std::to_string(pid) + " userId=";
		WIN32_FIND_DATAW data{};
		const HANDLE find = FindFirstFileW(Join(logsDir, L"*.log").c_str(), &data);
		if (find == INVALID_HANDLE_VALUE) return {};
		std::wstring result;
		do
		{
			if ((data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
				CompareFileTime(&data.ftCreationTime, &processStart) < 0) continue;
			const std::wstring path = Join(logsDir, data.cFileName);
			std::ifstream file(path.c_str(), std::ios::binary);
			char line[4096]{};
			if (!file.getline(line, sizeof(line)) || std::string(line).find("==== Inkeys session start ====") != 0) continue;
			// 第四行是 arch/targetArch/os/pid/userId。出现多个候选时不猜测归属。
			if (!file.getline(line, sizeof(line)) || !file.getline(line, sizeof(line)) || !file.getline(line, sizeof(line)) ||
				std::strncmp(line, "arch=", 5) != 0 || !std::strstr(line, needle.c_str())) continue;
			if (!result.empty()) { result.clear(); break; }
			result = path;
		} while (FindNextFileW(find, &data));
		FindClose(find);
		return result;
	}

	struct InkeysLogInfo { std::wstring threshold = L"unknown", device, presentMode, input; };

	std::string TokenAfter(const std::string& line, const char* key)
	{
		const size_t at = line.find(key);
		if (at == std::string::npos) return {};
		const size_t begin = at + std::strlen(key);
		const size_t end = line.find_first_of(" \r\n", begin);
		return line.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
	}

	// 从会话日志提取：日志等级（以最后一次 session.config 为准，设置修改后会重写）、Draw3 设备（硬件/WARP）、
	// 实际呈现模式与输入后端。硬件设备成功只在 Draw3 诊断通道开启时记录，没有失败记录即视为硬件。
	InkeysLogInfo ParseInkeysLog(const std::wstring& path)
	{
		InkeysLogInfo info;
		if (path.empty()) return info;
		const std::string text = ReadFileBytes(path);
		std::string hardwareFailure, finalFailure, succeededDriver;
		size_t begin = 0;
		while (begin < text.size())
		{
			size_t end = text.find('\n', begin);
			if (end == std::string::npos) end = text.size();
			const std::string line = text.substr(begin, end - begin);
			begin = end + 1;
			if (line.find("session.config threshold=") != std::string::npos)
				info.threshold = Widen(TokenAfter(line, "threshold="));
			else if (line.find("[Draw3Diag][device]") != std::string::npos)
			{
				if (line.find("final=failed") != std::string::npos) finalFailure = line.substr(line.find("final=failed"));
				const std::string driver = TokenAfter(line, "driver=");
				const std::string result = TokenAfter(line, "hresult=");
				if (result == "0x0")
				{
					succeededDriver = driver;
					finalFailure.clear();
					if (driver == "Hardware") hardwareFailure.clear(); // 以最近一次成功为准（设备重建后恢复硬件）
				}
				else if (driver == "Hardware" && !result.empty()) hardwareFailure = result;
			}
			else if (line.find("Active transparent present mode: ") != std::string::npos)
				info.presentMode = Widen(TokenAfter(line, "Active transparent present mode: "));
			else if (line.find("Input initialization result=") != std::string::npos)
				info.input = Widen(TokenAfter(line, "resolved="));
		}
		if (!finalFailure.empty()) info.device = L"failed (" + Widen(finalFailure) + L")";
		else if (!succeededDriver.empty())
			info.device = Widen(succeededDriver) + (hardwareFailure.empty() ? std::wstring() : L" (hardware hresult=" + Widen(hardwareFailure) + L")");
		else info.device = hardwareFailure.empty() ? L"Hardware (assumed: no failure logged)" : L"? (hardware hresult=" + Widen(hardwareFailure) + L")";
		while (!info.presentMode.empty() && (info.presentMode.back() == L'\r')) info.presentMode.pop_back();
		return info;
	}

	// ---------- Inkeys 进程 ----------
	struct WindowSearch { DWORD pid; bool visible; std::vector<RECT>* rects; };

	BOOL CALLBACK EnumProcessWindows(HWND hwnd, LPARAM parameter)
	{
		auto& search = *reinterpret_cast<WindowSearch*>(parameter);
		DWORD pid = 0;
		GetWindowThreadProcessId(hwnd, &pid);
		if (pid != search.pid || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
		search.visible = true;
		RECT rect{};
		if (search.rects && GetWindowRect(hwnd, &rect)) search.rects->push_back(rect);
		return TRUE;
	}

	bool ProcessHasVisibleWindow(DWORD pid, std::vector<RECT>* rects = nullptr)
	{
		WindowSearch search{ pid, false, rects };
		EnumWindows(EnumProcessWindows, reinterpret_cast<LPARAM>(&search));
		return search.visible;
	}

	struct InkeysProcess { DWORD pid = 0; std::wstring exe; FILETIME created{}; };

	// 只认拥有可见窗口的 Inkeys.exe（自检/离屏测试进程没有可见窗口）；多个时要求用户只保留一个。
	std::vector<InkeysProcess> FindInkeys()
	{
		std::vector<InkeysProcess> found;
		const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
		if (snapshot == INVALID_HANDLE_VALUE) return found;
		PROCESSENTRY32W entry{ sizeof(entry) };
		for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
		{
			if (_wcsicmp(entry.szExeFile, L"Inkeys.exe") != 0) continue;
			if (!ProcessHasVisibleWindow(entry.th32ProcessID)) continue;
			InkeysProcess process;
			process.pid = entry.th32ProcessID;
			if (HANDLE query = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.pid))
			{
				wchar_t path[MAX_PATH * 2] = {};
				DWORD size = ARRAYSIZE(path);
				if (QueryFullProcessImageNameW(query, 0, path, &size)) process.exe = path;
				FILETIME created{}, exited{}, kernel{}, user{};
				if (GetProcessTimes(query, &created, &exited, &kernel, &user)) process.created = created;
				CloseHandle(query);
			}
			found.push_back(process);
		}
		CloseHandle(snapshot);
		return found;
	}

	// ---------- 调度与节流 ----------
	int ReadClass(HANDLE process)
	{
		int value = -1;
		if (g_api.getClass && g_api.getClass(process, &value) == 0) return value;
		return -1;
	}

	std::optional<PowerThrottlingState> ReadThrottle(HANDLE process)
	{
		if (!g_api.getInfo) return std::nullopt;
		PowerThrottlingState state{ 1, 0, 0 };
		if (!g_api.getInfo(process, kProcessPowerThrottlingClass, &state, sizeof(state))) return std::nullopt;
		return state;
	}

	bool WriteThrottle(HANDLE process, PowerThrottlingState state, DWORD* error)
	{
		if (!g_api.setInfo) { if (error) *error = ERROR_PROC_NOT_FOUND; return false; }
		const bool ok = g_api.setInfo(process, kProcessPowerThrottlingClass, &state, sizeof(state)) != FALSE;
		if (!ok && error) *error = GetLastError();
		return ok;
	}

	struct ApplyResult
	{
		bool classRequested = false, throttleRequested = false;
		int requestedClass = -1;
		LONG classStatus = -1; bool throttleOk = false; DWORD throttleError = 0; int readBack = -1;
		// 调度类以读回为准：接口返回成功但读回不是目标档（有的系统静默不生效）也算切换失败。
		bool Ok() const { return (!classRequested || (classStatus == 0 && readBack == requestedClass)) && (!throttleRequested || throttleOk); }
	};

	// schedulingClass<0 表示不切档；throttle：-1 不切换，1 显式关闭执行速度节流，0 ControlMask=0 交还系统默认（与 Inkeys 设置项一致）。
	ApplyResult ApplyConfig(HANDLE process, int schedulingClass, int throttle)
	{
		ApplyResult result;
		if (schedulingClass >= 0 && g_api.setClass)
		{
			result.classRequested = true;
			result.requestedClass = schedulingClass;
			result.classStatus = g_api.setClass(process, schedulingClass);
		}
		if (throttle >= 0)
		{
			result.throttleRequested = true;
			result.throttleOk = WriteThrottle(process, { 1, throttle ? kThrottleExecutionSpeed : 0u, 0 }, &result.throttleError);
		}
		result.readBack = ReadClass(process);
		return result;
	}

	// ---------- 全局清理（Ctrl+C / 关闭控制台 / 正常结束共用） ----------
	std::mutex g_mouseMutex;
	bool g_mouseDown = false;

	std::mutex g_cleanupMutex;
	HANDLE g_inkeysHandle = nullptr;
	int g_originalClass = -1;                       // -1：未读到，不恢复（也不会切档）
	std::optional<PowerThrottlingState> g_originalThrottle;
	int g_fallbackThrottle = -1;                    // 原节流状态读不到时按配置恢复
	bool g_stateChanged = false;
	std::wstring g_restoreReport;
	HANDLE g_stressProcess = nullptr;
	std::wstring g_wprStopFlag; // 非空表示提权 WPR 脚本可能在等停止旗标

	void SendMouseButton(DWORD flag)
	{
		INPUT input{};
		input.type = INPUT_MOUSE;
		input.mi.dwFlags = flag;
		SendInput(1, &input, sizeof(input));
	}

	void ReleaseMouseIfDown()
	{
		std::lock_guard lock(g_mouseMutex);
		if (!g_mouseDown) return;
		SendMouseButton(MOUSEEVENTF_LEFTUP);
		g_mouseDown = false;
	}

	void RestoreInkeys()
	{
		std::lock_guard lock(g_cleanupMutex);
		if (!g_inkeysHandle || !g_stateChanged) return;
		std::wstring report;
		if (g_originalClass >= 0 && g_api.setClass)
		{
			const LONG status = g_api.setClass(g_inkeysHandle, g_originalClass);
			report += Format(L"class=%d status=0x%08lX readBack=%d", g_originalClass, static_cast<unsigned long>(status), ReadClass(g_inkeysHandle));
		}
		DWORD error = 0;
		if (g_originalThrottle)
			report += WriteThrottle(g_inkeysHandle, *g_originalThrottle, &error)
			? Format(L" throttle=restored(control=0x%lX state=0x%lX)", g_originalThrottle->ControlMask, g_originalThrottle->StateMask)
			: Format(L" throttle=FAILED error=%lu", error);
		else if (g_fallbackThrottle >= 0)
			report += WriteThrottle(g_inkeysHandle, { 1, g_fallbackThrottle ? kThrottleExecutionSpeed : 0u, 0 }, &error)
			? Format(L" throttle=fallback(%d)", g_fallbackThrottle) : Format(L" throttle=FAILED error=%lu", error);
		g_restoreReport = report;
		g_stateChanged = false;
	}

	void KillStress()
	{
		std::lock_guard lock(g_cleanupMutex);
		if (!g_stressProcess) return;
		TerminateProcess(g_stressProcess, 0);
		WaitForSingleObject(g_stressProcess, 3000);
	}

	BOOL WINAPI ConsoleHandler(DWORD event)
	{
		g_abort = true;
		ReleaseMouseIfDown();
		if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT)
		{
			// 关闭控制台/注销/关机：处理函数返回后进程即被结束（时限约 5 秒），必须在这里同步收尾。
			// 先发 WPR 停止信号（最便宜也最重要），再结束压力工具、恢复 Inkeys。WPR 助手也会因本进程退出而自行停止。
			{
				std::lock_guard lock(g_cleanupMutex);
				if (!g_wprStopFlag.empty()) std::ofstream(g_wprStopFlag.c_str()) << "stop";
			}
			KillStress();
			RestoreInkeys();
		}
		return TRUE;
	}

	// ---------- 输入注入与截屏 ----------
	RECT g_virtualScreen{};
	RECT g_workArea{};

	void SendMouseMove(double x, double y)
	{
		INPUT input{};
		input.type = INPUT_MOUSE;
		const double width = (std::max)(1L, g_virtualScreen.right - g_virtualScreen.left - 1);
		const double height = (std::max)(1L, g_virtualScreen.bottom - g_virtualScreen.top - 1);
		input.mi.dx = static_cast<LONG>(std::lround((x - g_virtualScreen.left) * 65535.0 / width));
		input.mi.dy = static_cast<LONG>(std::lround((y - g_virtualScreen.top) * 65535.0 / height));
		input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
		SendInput(1, &input, sizeof(input));
	}

	// 该点下方必须是 Inkeys 的大画布窗口：绘制模式下画布接收输入；非绘制模式画布对命中透明，会落到下层程序。
	bool InkeysCanvasAt(int x, int y, DWORD inkeysPid)
	{
		HWND hwnd = WindowFromPoint(POINT{ x, y });
		if (!hwnd) return false;
		HWND root = GetAncestor(hwnd, GA_ROOT);
		DWORD pid = 0;
		GetWindowThreadProcessId(root, &pid);
		if (pid != inkeysPid) return false;
		RECT rect{};
		if (!GetWindowRect(root, &rect)) return false;
		const long long area = static_cast<long long>(rect.right - rect.left) * (rect.bottom - rect.top);
		const long long workArea = static_cast<long long>(g_workArea.right - g_workArea.left) * (g_workArea.bottom - g_workArea.top);
		return area * 2 >= workArea; // 主栏等小窗口不算
	}

	struct Capture
	{
		int left = 0, top = 0, size = 0;
		std::vector<std::uint32_t> pixels; // BGRA，自上而下
		double midMs = 0.0;
	};

	bool CaptureRegion(int left, int top, int size, Capture& capture)
	{
		capture.left = left; capture.top = top; capture.size = size;
		HDC screen = GetDC(nullptr);
		if (!screen) return false;
		HDC memory = CreateCompatibleDC(screen);
		BITMAPINFO info{};
		info.bmiHeader.biSize = sizeof(info.bmiHeader);
		info.bmiHeader.biWidth = size;
		info.bmiHeader.biHeight = -size;
		info.bmiHeader.biPlanes = 1;
		info.bmiHeader.biBitCount = 32;
		void* bits = nullptr;
		HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
		bool ok = false;
		if (memory && bitmap && bits)
		{
			HGDIOBJ previous = SelectObject(memory, bitmap);
			const double startMs = NowMs();
			// CAPTUREBLT 才包含分层/合成窗口（Inkeys 画布）；不会截到系统鼠标光标。
			ok = BitBlt(memory, 0, 0, size, size, screen, left, top, SRCCOPY | CAPTUREBLT) != FALSE;
			const double endMs = NowMs();
			capture.midMs = (startMs + endMs) * 0.5;
			GdiFlush();
			if (ok) capture.pixels.assign(static_cast<const std::uint32_t*>(bits), static_cast<const std::uint32_t*>(bits) + size * size);
			SelectObject(memory, previous);
		}
		if (bitmap) DeleteObject(bitmap);
		if (memory) DeleteDC(memory);
		ReleaseDC(nullptr, screen);
		return ok;
	}

	struct Ring { int cx = 0, cy = 0; double radius = 0.0; double halfWidth = 0.0; };

	// noInk：起点附近没有墨迹（截屏时尚未上屏，或检测漏报）；captureFailed：截屏失败，不算样本。
	struct Shot { double elapsedMs = 0.0; double latencyMs = NAN; double tipDeg = -1.0; bool noInk = false; bool captureFailed = false; };

	struct RingResult
	{
		std::vector<Shot> shots;
		bool safetyStop = false;
		double inkThickness = 0.0; // 径向墨迹厚度（中位数）
	};

	// 墨迹检测：与落笔前的参考帧比较，在环带内统计变化像素的角度，从起点开始的连续段末端即笔尖。
	// 分格按半径自适应（每格弧长约 2.5 px，最多 0.5° 一格），小环也能满足“每格至少 2 个变化像素”。
	// 不依赖笔颜色；允许约 4° 的空隙（抗锯齿/截屏噪声）；起点约 3° 内没有变化视为墨迹尚未上屏。
	double FindTipProgress(const Capture& reference, const Capture& current, const Ring& ring, double startAngle,
		double maxProgress, double* thickness)
	{
		const int kBins = (std::clamp)(static_cast<int>(2.0 * kPi * ring.radius / 2.5), 72, 720);
		const int startBins = (std::max)(1, kBins * 3 / 360);
		const int maxGap = (std::max)(1, kBins * 4 / 360);
		std::vector<int> counts(kBins, 0);
		std::vector<float> minRadius(kBins, 1e9f), maxRadius(kBins, -1.0f);
		const double localCx = ring.cx - current.left, localCy = ring.cy - current.top;
		const double inner = ring.radius - ring.halfWidth, outer = ring.radius + ring.halfWidth;
		const int size = current.size;
		for (int y = 0; y < size; ++y)
		{
			const double dy = y - localCy;
			if (std::fabs(dy) > outer) continue;
			for (int x = 0; x < size; ++x)
			{
				const double dx = x - localCx;
				const double distance = std::sqrt(dx * dx + dy * dy);
				if (distance < inner || distance > outer) continue;
				const std::uint32_t a = reference.pixels[static_cast<size_t>(y) * size + x];
				const std::uint32_t b = current.pixels[static_cast<size_t>(y) * size + x];
				const int diff = std::abs(static_cast<int>(a & 0xFF) - static_cast<int>(b & 0xFF)) +
					std::abs(static_cast<int>((a >> 8) & 0xFF) - static_cast<int>((b >> 8) & 0xFF)) +
					std::abs(static_cast<int>((a >> 16) & 0xFF) - static_cast<int>((b >> 16) & 0xFF));
				if (diff < 48) continue;
				double progress = std::atan2(dy, dx) - startAngle; // 屏幕 y 向下：角度增大即顺时针，与注入方向一致
				while (progress < 0.0) progress += 2.0 * kPi;
				while (progress >= 2.0 * kPi) progress -= 2.0 * kPi;
				const int bin = (std::min)(kBins - 1, static_cast<int>(progress / (2.0 * kPi) * kBins));
				++counts[bin];
				minRadius[bin] = (std::min)(minRadius[bin], static_cast<float>(distance));
				maxRadius[bin] = (std::max)(maxRadius[bin], static_cast<float>(distance));
			}
		}
		const int limitBin = (std::min)(kBins - 1, static_cast<int>(maxProgress / (2.0 * kPi) * kBins) + 10);
		int first = -1;
		for (int bin = 0; bin <= startBins; ++bin) if (counts[bin] >= 2) { first = bin; break; }
		if (first < 0) return -1.0;
		int tip = first, gap = 0;
		for (int bin = first + 1; bin <= limitBin; ++bin)
		{
			if (counts[bin] >= 2) { tip = bin; gap = 0; }
			else if (++gap > maxGap) break;
		}
		if (thickness)
		{
			std::vector<float> widths;
			for (int bin = first; bin <= tip; ++bin)
				if (counts[bin] >= 2) widths.push_back(maxRadius[bin] - minRadius[bin] + 1.0f);
			if (!widths.empty())
			{
				std::nth_element(widths.begin(), widths.begin() + widths.size() / 2, widths.end());
				*thickness = widths[widths.size() / 2];
			}
		}
		return (tip + 1) * (2.0 * kPi / kBins);
	}

	// 画一个约 0.9 圈的圆弧（不闭合，避免首尾相接），按固定时刻截屏 5 次。
	RingResult DrawRing(const Ring& ring, DWORD inkeysPid, double revolutionMs)
	{
		RingResult result;
		if (g_abort) { result.safetyStop = true; return result; }
		const double startAngle = -kPi / 2.0;
		const double maxProgress = 2.0 * kPi * 0.9;
		const double durationMs = revolutionMs * 0.9;
		const int startX = ring.cx + static_cast<int>(std::lround(ring.radius * std::cos(startAngle)));
		const int startY = ring.cy + static_cast<int>(std::lround(ring.radius * std::sin(startAngle)));
		if (!InkeysCanvasAt(ring.cx, ring.cy, inkeysPid) || !InkeysCanvasAt(startX, startY, inkeysPid))
		{
			result.safetyStop = true;
			return result;
		}
		const int pad = static_cast<int>(ring.halfWidth) + 4;
		const int size = static_cast<int>(std::ceil(ring.radius)) * 2 + pad * 2;
		const int left = ring.cx - size / 2, top = ring.cy - size / 2;
		SendMouseMove(startX, startY);
		Sleep(60);
		Capture reference;
		if (!CaptureRegion(left, top, size, reference)) { result.safetyStop = true; return result; }

		struct Sample { double ms; double progress; };
		std::vector<Sample> samples;
		samples.reserve(512);
		std::atomic<double> downAt = 0.0;
		std::atomic<bool> refused = false;
		std::thread injector([&]
		{
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
			{
				// 按下前最后一刻再校验命中，且与 Ctrl+C 的抬起互斥：中止后不再按下。
				std::lock_guard lock(g_mouseMutex);
				// 还要确认光标确实在起点（用户可能在等待期间移动了鼠标）。
				SendMouseMove(startX, startY);
				POINT cursor{};
				const bool atStart = GetCursorPos(&cursor) && std::abs(cursor.x - startX) <= 2 && std::abs(cursor.y - startY) <= 2;
				if (g_abort || !atStart || !InkeysCanvasAt(startX, startY, inkeysPid)) { refused = true; downAt = -1.0; return; }
				SendMouseButton(MOUSEEVENTF_LEFTDOWN);
				g_mouseDown = true;
			}
			const double downMs = NowMs();
			samples.push_back({ downMs, 0.0 });
			downAt = downMs;
			constexpr double kStepMs = 8.0; // 125 Hz
			for (int step = 1; !g_abort; ++step)
			{
				SleepUntil(downMs + step * kStepMs);
				const double elapsed = NowMs() - downMs;
				const double progress = (std::min)(maxProgress, maxProgress * elapsed / durationMs);
				const double angle = startAngle + progress;
				SendMouseMove(ring.cx + ring.radius * std::cos(angle), ring.cy + ring.radius * std::sin(angle));
				samples.push_back({ NowMs(), progress });
				if (progress >= maxProgress) break;
			}
			Sleep(40);
			ReleaseMouseIfDown();
		});

		// 9 次截屏：时刻按 0.9 圈时长的 25%..85% 均匀分布（每环 9 个样本，屏幕空间有限时比加环更划算）。异常也必须先 join 再离开。
		constexpr int kCapturesPerRing = 9;
		std::vector<Capture> captures;
		std::vector<bool> captureOk;
		try
		{
			while (downAt.load() == 0.0) Sleep(0);
			const double downMs = downAt.load();
			for (int index = 0; downMs > 0.0 && index < kCapturesPerRing && !g_abort; ++index)
			{
				SleepUntil(downMs + durationMs * (0.25 + 0.6 * index / (kCapturesPerRing - 1)));
				Capture capture;
				captureOk.push_back(CaptureRegion(left, top, size, capture));
				captures.push_back(std::move(capture));
			}
		}
		catch (...) { g_abort = true; }
		injector.join();
		ReleaseMouseIfDown();
		if (refused) { result.safetyStop = true; return result; }

		const double downMs = downAt.load();
		for (size_t index = 0; index < captures.size(); ++index)
		{
			const Capture& capture = captures[index];
			Shot shot;
			shot.elapsedMs = capture.midMs - downMs;
			if (!captureOk[index]) { shot.captureFailed = true; result.shots.push_back(shot); continue; }
			const double tip = FindTipProgress(reference, capture, ring, startAngle, maxProgress, &result.inkThickness);
			if (tip < 0.0) { shot.noInk = true; result.shots.push_back(shot); continue; }
			shot.tipDeg = tip * 180.0 / kPi;
			// 笔尖位置被注入的时刻（按注入记录插值）；截屏时刻减去它即可见延迟。超出已注入范围（预测领先）时按计划进度外推。
			double injectedMs = downMs + durationMs * tip / maxProgress;
			for (size_t i = 1; i < samples.size(); ++i)
			{
				if (samples[i].progress < tip) continue;
				const Sample& a = samples[i - 1];
				const Sample& b = samples[i];
				const double t = b.progress > a.progress ? (tip - a.progress) / (b.progress - a.progress) : 1.0;
				injectedMs = a.ms + (b.ms - a.ms) * t;
				break;
			}
			shot.latencyMs = capture.midMs - injectedMs;
			result.shots.push_back(shot);
		}
		return result;
	}

	// ---------- 布局 ----------
	struct Layout
	{
		std::vector<POINT> centers;
		double minRadius = 40.0, maxRadius = 160.0, spacing = 16.0;
		size_t next = 0; // 已用的环数
		size_t RingsPerCenter() const { return maxRadius < minRadius ? 0 : static_cast<size_t>((maxRadius - minRadius) / spacing) + 1; }
		size_t Capacity() const { return centers.size() * RingsPerCenter(); }
		size_t Remaining() const { return Capacity() > next ? Capacity() - next : 0; }
		std::optional<Ring> Take()
		{
			if (next >= Capacity()) return std::nullopt;
			const size_t center = next / RingsPerCenter(), index = next % RingsPerCenter();
			++next;
			Ring ring;
			ring.cx = centers[center].x; ring.cy = centers[center].y;
			ring.radius = minRadius + spacing * static_cast<double>(index);
			ring.halfWidth = spacing / 2.0 - 1.0;
			return ring;
		}
	};

	bool Intersects(const RECT& a, const RECT& b)
	{
		return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
	}

	// 环心与外圈 16 个点下方都必须是 Inkeys 画布：避开盖在画布之上的其他置顶窗口（如系统验证框、课堂工具条）。
	bool RingAreaOnCanvas(int cx, int cy, double radius, DWORD inkeysPid)
	{
		if (!InkeysCanvasAt(cx, cy, inkeysPid)) return false;
		for (int index = 0; index < 16; ++index)
		{
			const double angle = index * kPi / 8.0;
			if (!InkeysCanvasAt(cx + static_cast<int>(std::lround(radius * std::cos(angle))),
				cy + static_cast<int>(std::lround(radius * std::sin(angle))), inkeysPid)) return false;
		}
		return true;
	}

	// 在工作区内放置环心（各环心的外接正方形互不重叠）：避开 Inkeys 的非全屏窗口（主栏等，落笔会误触按钮）、
	// 左下角预留给压力工具窗口的区域、试画环和被其他窗口遮挡的区域。按容量从大环到小环依次尝试。
	Layout PlanLayout(const RECT& work, const std::vector<RECT>& obstacles, size_t needed, double spacing, DWORD inkeysPid)
	{
		Layout best;
		for (const double maxRadius : { 320.0, 260.0, 200.0, 160.0, 130.0, 100.0 })
		{
			Layout layout;
			layout.maxRadius = maxRadius;
			layout.minRadius = 40.0;
			layout.spacing = spacing;
			const int extent = static_cast<int>(maxRadius + spacing) + 8;
			const int side = extent * 2;
			for (int y = work.top + extent; y + extent <= work.bottom; y += side)
				for (int x = work.left + extent; x + extent <= work.right; x += side)
				{
					const RECT square{ x - extent, y - extent, x + extent, y + extent };
					bool blocked = false;
					for (const RECT& obstacle : obstacles)
					{
						const RECT inflated{ obstacle.left - 24, obstacle.top - 24, obstacle.right + 24, obstacle.bottom + 24 };
						if (Intersects(square, inflated)) { blocked = true; break; }
					}
					if (!blocked && RingAreaOnCanvas(x, y, maxRadius + spacing / 2.0, inkeysPid)) layout.centers.push_back({ x, y });
				}
			if (layout.Capacity() >= needed) return layout;
			if (layout.Capacity() > best.Capacity()) best = layout;
		}
		return best;
	}

	// ---------- 负载 ----------
	struct LoadProcess { PROCESS_INFORMATION info{}; HWND window = nullptr; bool foreground = false; };

	BOOL CALLBACK FindStressWindow(HWND hwnd, LPARAM parameter)
	{
		auto& load = *reinterpret_cast<LoadProcess*>(parameter);
		DWORD pid = 0;
		GetWindowThreadProcessId(hwnd, &pid);
		wchar_t className[64] = {};
		GetClassNameW(hwnd, className, ARRAYSIZE(className));
		if (pid == load.info.dwProcessId && wcscmp(className, L"InkeysStressLoadWindow") == 0) { load.window = hwnd; return FALSE; }
		return TRUE;
	}

	void StopStress(LoadProcess& load)
	{
		if (!load.info.hProcess) return;
		if (load.window) PostMessageW(load.window, WM_CLOSE, 0, 0);
		if (WaitForSingleObject(load.info.hProcess, 5000) != WAIT_OBJECT_0) TerminateProcess(load.info.hProcess, 1);
		{
			std::lock_guard lock(g_cleanupMutex);
			g_stressProcess = nullptr;
		}
		CloseHandle(load.info.hProcess);
		CloseHandle(load.info.hThread);
		load = {};
	}

	// 压力工具置于前台（与课堂上 PPT/录屏占据前台的情形一致），窗口移到预留的左下角，不遮挡测量区域。
	// 只有进程仍在运行且窗口存在才接纳该负载；是否在前台写入报告（前台程序的 GPU 优先级更高）。
	// statusPath/frameLogPath：StressLoad 写出状态快照与逐帧 GPU 耗时（同一 QPC 时钟），用于确认压力确实加上。
	bool StartStress(const std::wstring& exe, int gpuLevel, const RECT& reserved, LoadProcess& load,
		const std::wstring& statusPath, const std::wstring& frameLogPath)
	{
		std::wstring command = L"\"" + exe + L"\" --cpu 0 --gpu " + std::to_wstring(gpuLevel) +
			L" --status-file \"" + statusPath + L"\" --frame-log \"" + frameLogPath + L"\"";
		STARTUPINFOW startup{ sizeof(startup) };
		const std::wstring directory = ParentOf(exe);
		{
			// 创建与登记在同一把锁内，关闭控制台的清理不会漏掉刚创建的压力进程。
			std::lock_guard lock(g_cleanupMutex);
			if (g_abort || !CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, directory.c_str(), &startup, &load.info))
				return false;
			g_stressProcess = load.info.hProcess;
		}
		for (int attempt = 0; attempt < 50 && !load.window; ++attempt)
		{
			Sleep(100);
			EnumWindows(FindStressWindow, reinterpret_cast<LPARAM>(&load));
		}
		if (load.window)
		{
			SetWindowPos(load.window, HWND_TOP, reserved.left, reserved.top, reserved.right - reserved.left,
				reserved.bottom - reserved.top, SWP_SHOWWINDOW);
			// 控制台窗口属于 conhost/终端进程，本进程不一定有前台权：先注入一次 Alt 解除前台锁再切换。
			INPUT alt[2] = {};
			alt[0].type = alt[1].type = INPUT_KEYBOARD;
			alt[0].ki.wVk = alt[1].ki.wVk = VK_MENU;
			alt[1].ki.dwFlags = KEYEVENTF_KEYUP;
			SendInput(2, alt, sizeof(INPUT));
			SetForegroundWindow(load.window);
		}
		Sleep(3000); // 让 GPU 负载与系统 QoS 判定稳定
		if (!load.window || WaitForSingleObject(load.info.hProcess, 0) == WAIT_OBJECT_0)
		{
			StopStress(load);
			return false;
		}
		load.foreground = GetForegroundWindow() == load.window;
		if (!load.foreground) Out(L"WARNING: the stress window could not be brought to the foreground; results may be optimistic (foreground apps get higher GPU priority).");
		// 确认 GPU 压力真的在运行：设备创建失败时 StressLoad 只剩 CPU 0 线程，等于没有负载。
		// 老机器上创建设备/编译着色器可能超过上面的 3 秒：仍在初始化时最多再等 10 秒。
		auto status = ReadKeyValues(statusPath);
		for (int i = 0; i < 40 && !status.empty() && ValueOr(status, L"gpuOk") != L"1" && ValueOr(status, L"gpuStatus") == L"initializing" &&
			WaitForSingleObject(load.info.hProcess, 0) != WAIT_OBJECT_0; ++i)
		{
			Sleep(250);
			status = ReadKeyValues(statusPath);
		}
		if (status.empty())
		{
			// 同包的 StressLoad 一定会写快照；读不到说明版本不配套或无法写入输出目录，压力是否生效无从确认，不采用该负载。
			Out(L"Cannot read the StressLoad status file (mismatched StressLoad version?); GPU load cannot be confirmed.");
			StopStress(load);
			return false;
		}
		if (ValueOr(status, L"gpuOk") != L"1")
		{
			Out(L"StressLoad GPU load is NOT running: " + ValueOr(status, L"gpuStatus"));
			StopStress(load);
			return false;
		}
		else
		{
			const double ema = _wtof(ValueOr(status, L"frameMsEma", L"0").c_str());
			Out(Format(L"StressLoad: %s, feature level %s, level %s, GPU time per frame ~%.1f ms.", ValueOr(status, L"adapter").c_str(),
				ValueOr(status, L"featureLevel").c_str(), ValueOr(status, L"gpuLevel").c_str(), ema));
			if (ema > 0.0 && ema < 8.0) Out(L"NOTE: the GPU load is light (< 8 ms per frame) on this GPU; consider rerunning with a higher --gpu-level.");
		}
		return true;
	}

	std::wstring ForegroundProcessName()
	{
		HWND window = GetForegroundWindow();
		DWORD pid = 0;
		if (window) GetWindowThreadProcessId(window, &pid);
		std::wstring name = L"?";
		if (HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
		{
			wchar_t path[MAX_PATH * 2] = {};
			DWORD size = ARRAYSIZE(path);
			if (QueryFullProcessImageNameW(process, 0, path, &size)) name = FileNameOf(path);
			CloseHandle(process);
		}
		return name;
	}

	// ---------- 统计 ----------
	struct CellResult
	{
		std::wstring load, tier, foreground;
		int schedulingClass = -1, throttle = -1;
		ApplyResult apply;
		std::vector<Shot> shots;
		double startMs = 0.0, endMs = 0.0; // 本组首环落笔前到末环结束（QPC 毫秒，与 StressLoad 帧日志同源）
		std::wstring stress;               // 本组时间窗内压力工具的 GPU 帧统计
	};

	// 统计帧日志中落在 [startMs, endMs] 的压力帧：确认这组测量期间 GPU 压力确实存在，以及单帧（≈单个命令包）多长。
	std::wstring StressStats(const std::wstring& frameLogPath, double startMs, double endMs)
	{
		const std::string text = ReadFileBytes(frameLogPath);
		if (text.empty()) return L"stressFrames=? (no frame log)";
		std::vector<double> frames;
		int minLevel = INT_MAX, maxLevel = 0;
		size_t begin = text.find('\n'); // 跳过表头
		while (begin != std::string::npos && begin + 1 < text.size())
		{
			const size_t end = text.find('\n', begin + 1);
			const std::string line = text.substr(begin + 1, end == std::string::npos ? std::string::npos : end - begin - 1);
			begin = end;
			double qpcMs = 0.0, frameMs = 0.0;
			int level = 0;
			if (sscanf_s(line.c_str(), "%lf,%lf,%d", &qpcMs, &frameMs, &level) != 3) continue;
			if (qpcMs < startMs || qpcMs > endMs) continue;
			frames.push_back(frameMs);
			minLevel = (std::min)(minLevel, level);
			maxLevel = (std::max)(maxLevel, level);
		}
		if (frames.empty()) return L"stressFrames=0 (StressLoad finished no GPU frame during this cell)";
		std::sort(frames.begin(), frames.end());
		return Format(L"stressFrames=%zu gpuMs p50=%.1f p90=%.1f max=%.1f level=%d%s", frames.size(),
			Percentile(frames, 0.5), Percentile(frames, 0.9), frames.back(), minLevel,
			minLevel != maxLevel ? Format(L"..%d", maxLevel).c_str() : L"");
	}

	std::wstring Summarize(const CellResult& cell)
	{
		std::vector<double> values;
		int noInk = 0, failed = 0;
		for (const Shot& shot : cell.shots)
		{
			if (shot.captureFailed) ++failed;
			else if (shot.noInk) ++noInk;
			else values.push_back(shot.latencyMs);
		}
		std::sort(values.begin(), values.end());
		const double maximum = values.empty() ? NAN : values.back();
		return Format(L"%-8s %-12s class=%d throttle=%-7s readBack=%-2d  p50=%7.1f ms  p90=%7.1f ms  max=%7.1f ms  samples=%zu noInk=%d captureFailed=%d  foreground=%s%s%s%s",
			cell.load.c_str(), cell.tier.c_str(), cell.schedulingClass,
			cell.throttle < 0 ? L"n/a" : cell.throttle ? L"off" : L"default", cell.apply.readBack,
			Percentile(values, 0.5), Percentile(values, 0.9), maximum, values.size(), noInk, failed,
			cell.foreground.c_str(), cell.apply.Ok() ? L"" : L"  [setting switch FAILED: not the target tier]",
			cell.stress.empty() ? L"" : L"  ", cell.stress.c_str());
	}

	const wchar_t* TierName(int schedulingClass)
	{
		return schedulingClass == kClassNormal ? L"standard" : schedulingClass == kClassHigh ? L"balanced" :
			schedulingClass == kClassRealtime ? L"performance" : L"current";
	}

	std::wstring PowerShellQuoted(const std::wstring& text)
	{
		std::wstring result = L"'";
		for (const wchar_t ch : text) { if (ch == L'\'') result += L"''"; else result += ch; }
		return result + L"'";
	}

	// PowerShell -EncodedCommand 需要 UTF-16LE 的 Base64；这样传脚本不受执行策略限制，也不用处理命令行转义。
	// 系统自带 PowerShell 的绝对路径：裸名会先在本工具目录/当前目录查找，同名程序可能被启动（提权时尤其危险）。
	// 32 位进程在 64 位系统上取到的是 SysWOW64 下的 32 位 PowerShell，助手内部自行处理 Sysnative。
	std::wstring PowerShellPath()
	{
		wchar_t system[MAX_PATH] = {};
		GetSystemDirectoryW(system, MAX_PATH);
		return Join(system, L"WindowsPowerShell\\v1.0\\powershell.exe");
	}

	std::wstring Base64Utf16(const std::wstring& text)
	{
		const BYTE* bytes = reinterpret_cast<const BYTE*>(text.data());
		const DWORD size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
		const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
		DWORD length = 0;
		if (!CryptBinaryToStringW(bytes, size, flags, nullptr, &length) || length == 0) return {};
		std::wstring result(length, L'\0');
		if (!CryptBinaryToStringW(bytes, size, flags, result.data(), &length)) return {};
		result.resize(length);
		return result;
	}

	// 提权 WPR 助手（PowerShell，经 -EncodedCommand 传入，ShellExecute 参数须短于约 2000 字符，因此写得紧凑）：
	// 等 wpr-begin.flag → wpr -start；等 wpr-stop.flag 或诊断进程退出 → wpr -stop 写出轨迹。开始前若先出现停止旗标或诊断进程已退出则直接结束。
	// wpr 路径由助手按自身位数解析（Sysnative 只对 32 位进程可见）；以退出码非 0 判失败（WPR 失败返回负 HRESULT，cmd 的 errorlevel 1 判不出）。
	// 不再先执行 wpr -cancel：那会丢弃用户自己正在录制的默认会话；已有会话时 -start 失败并记入日志。
	std::wstring WprHelperScript(const std::wstring& outDir, DWORD pid)
	{
		// -PSPath 即 -LiteralPath 的别名（Windows PowerShell 5.1 没有 -LP 别名）；ac/sc 为 Add-Content/Set-Content。
		return L"$d=" + PowerShellQuoted(outDir) + L";$o=" + std::to_wstring(pid) + L"\n"
			L"function F($n){Test-Path -PSPath \"$d\\wpr-$n.flag\"}\n"
			L"function A{!!(ps -Id $o -EA 0)}\n"
			L"function L($t){$t|ac -PSPath \"$d\\wpr-log.txt\"}\n"
			L"function M($n){sc -PSPath \"$d\\wpr-$n.flag\" x}\n"
			L"function X($t){L $t;M failed;exit}\n"
			L"$w=\"$env:windir\\Sysnative\\wpr.exe\";if(!(Test-Path $w)){$w=\"$env:windir\\System32\\wpr.exe\"}\n"
			L"while(!(F begin)){if((F stop) -or !(A)){exit};sleep 1}\n"
			L"if(!(Test-Path $w)){X \"no $w\"}\n"
			L"L(& $w -start GPU -filemode 2>&1);if($LASTEXITCODE -ne 0){X \"start $LASTEXITCODE\"}\n"
			L"M started\n"
			L"while(!(F stop) -and (A)){sleep 1}\n"
			L"L(& $w -stop \"$d\\trace-gpu.etl\" 2>&1);if($LASTEXITCODE -ne 0){X \"stop $LASTEXITCODE\"}\n"
			L"M done\n";
	}

	// 打包退出码：0 完整；1 失败（zip-log.txt 有异常文本）；2 条目数少于文件数；3 本机没有 .NET 4.5/PowerShell 3+（Win7 默认）；
	// -1 无法启动或超时。
	// 不用 Compress-Archive：它跳过隐藏文件；遇到被占用的文件时，若该文件排在第一个会被静默漏掉（以前 console.txt 每次都漏），
	// 排在后面则整体失败。ZipFile.CreateFromDirectory 包含隐藏文件，遇到占用直接报错，由调用方重试。
	int RunZip(const std::wstring& sourceDir, const std::wstring& zip, const std::wstring& log)
	{
		const std::wstring script =
			L"$ErrorActionPreference = 'Stop'\r\n"
			L"$src = " + PowerShellQuoted(sourceDir) + L"; $zip = " + PowerShellQuoted(zip) + L"; $log = " + PowerShellQuoted(log) + L"\r\n"
			L"try { Add-Type -AssemblyName System.IO.Compression.FileSystem } catch { ('no .NET 4.5: ' + $_.Exception.Message) | Out-File -LiteralPath $log -Encoding utf8; exit 3 }\r\n"
			L"try {\r\n"
			L"  if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }\r\n"
			L"  $files = @(Get-ChildItem -LiteralPath $src -Recurse -Force | Where-Object { -not $_.PSIsContainer }).Count\r\n"
			L"  [System.IO.Compression.ZipFile]::CreateFromDirectory($src, $zip, [System.IO.Compression.CompressionLevel]::Fastest, $true)\r\n"
			L"  $archive = [System.IO.Compression.ZipFile]::OpenRead($zip)\r\n"
			L"  try { $entries = @($archive.Entries | Where-Object { $_.Name -ne '' }).Count } finally { $archive.Dispose() }\r\n"
			L"  ('files=' + $files + ' entries=' + $entries) | Out-File -LiteralPath $log -Encoding utf8\r\n"
			L"  if ($entries -lt $files) { exit 2 }\r\n"
			L"  exit 0\r\n"
			L"} catch { ($_ | Out-String) | Out-File -LiteralPath $log -Encoding utf8; exit 1 }\r\n";
		const std::wstring encoded = Base64Utf16(script);
		if (encoded.empty()) return -1;
		std::wstring command = L"\"" + PowerShellPath() + L"\" -NoProfile -NonInteractive -EncodedCommand " + encoded;
		STARTUPINFOW startup{ sizeof(startup) };
		PROCESS_INFORMATION process{};
		if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
			return -1;
		// 老 CPU 压几百 MB 的 ETL 可能要几分钟：按退出码判定，不再“等 2 分钟后看到文件就算成功”（那时 zip 可能只写了一半）。
		DWORD exitCode = static_cast<DWORD>(-1);
		for (int waited = 0; ; waited += 30)
		{
			if (WaitForSingleObject(process.hProcess, 30000) == WAIT_OBJECT_0) { GetExitCodeProcess(process.hProcess, &exitCode); break; }
			if (waited + 30 >= 30 * 60)
			{
				TerminateProcess(process.hProcess, 1);
				WaitForSingleObject(process.hProcess, 5000);
				break;
			}
			Out(Format(L"  Still packaging... (%d s)", waited + 30));
		}
		CloseHandle(process.hProcess);
		CloseHandle(process.hThread);
		return static_cast<int>(exitCode);
	}

	void PackageOutput(const std::wstring& outDir)
	{
		const std::wstring zip = outDir + L".zip";
		const std::wstring log = Join(outDir, L"zip-log.txt");
		Out(L"Packaging zip...");
		int result = -1;
		for (int attempt = 0; attempt < 3; ++attempt)
		{
			result = RunZip(outDir, zip, log);
			if (result != 1) break;
			Sleep(5000); // 文件被短暂占用（杀毒扫描等）时稍后重试
		}
		if (result == 0) { Out(L"Packaged: " + zip); return; }
		DeleteFileW(zip.c_str()); // 不完整的 zip 不要留下，避免被误发回
		if (result == 3) Out(L"Automatic packaging is not available here (needs PowerShell 3+/.NET 4.5). Please zip the whole output folder manually.");
		else if (result == 2) Out(L"WARNING: the zip had fewer entries than files (see zip-log.txt) and was deleted. Please zip the whole output folder manually.");
		else Out(L"Automatic packaging failed or timed out (see zip-log.txt). Please zip the whole output folder manually.");
	}

	struct Config { int schedulingClass; int throttle; };
}

int wmain(int argc, wchar_t** argv)
{
	SetConsoleOutputCP(CP_UTF8);
	SetConsoleCtrlHandler(ConsoleHandler, TRUE);
	// DPI：Win10 1703+ 用 Per-Monitor V2，否则系统 DPI 感知；坐标与截屏均为物理像素。
	using SetDpiContextFn = BOOL(WINAPI*)(HANDLE);
	const auto setDpiContext = reinterpret_cast<SetDpiContextFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
	if (!setDpiContext || !setDpiContext(reinterpret_cast<HANDLE>(static_cast<LONG_PTR>(-4)))) SetProcessDPIAware();
	timeBeginPeriod(1);

	// 控制台文字一律英文：未安装中文语言包/字体的系统（如英文 Win7）控制台无法显示中文。
	// 交互全部放在开头（含 WPR 的管理员授权），之后无人值守运行（目标 20 分钟以内）。
	int gpuLevel = 8, ringsPerCell = 4; // 每组 4 环 × 9 次截屏 = 36 个样本；屏幕放不下时自动减少
	const double revolutionMs = 2000.0;
	constexpr DWORD kSettleMs = 5000; // 切档/切负载后等待：Win11 对后台窗口进程约 3 秒后才降 QoS，要测到降级后的稳态
	bool skipUserLoad = false, skipStress = false, skipWpr = false;
	for (int i = 1; i < argc; ++i)
	{
		const std::wstring key = argv[i];
		if (key == L"--gpu-level" && i + 1 < argc) gpuLevel = (std::clamp)(_wtoi(argv[++i]), 1, 64);
		else if (key == L"--rings" && i + 1 < argc) ringsPerCell = (std::clamp)(_wtoi(argv[++i]), 1, 6);
		else if (key == L"--no-user-load") skipUserLoad = true;
		else if (key == L"--no-stress") skipStress = true;
		else if (key == L"--no-wpr") skipWpr = true;
		else if (key == L"--help" || key == L"/?")
		{
			Out(L"Usage: LatencyDiag.exe [--gpu-level 1-64] [--rings 1-6] [--no-stress] [--no-user-load] [--no-wpr]");
			return 0;
		}
	}

	const HMODULE gdi32 = GetModuleHandleW(L"gdi32.dll");
	const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
	g_api.setClass = reinterpret_cast<SetSchedulingClassFn>(GetProcAddress(gdi32, "D3DKMTSetProcessSchedulingPriorityClass"));
	g_api.getClass = reinterpret_cast<GetSchedulingClassFn>(GetProcAddress(gdi32, "D3DKMTGetProcessSchedulingPriorityClass"));
	g_api.setInfo = reinterpret_cast<SetProcessInformationFn>(GetProcAddress(kernel32, "SetProcessInformation"));
	g_api.getInfo = reinterpret_cast<GetProcessInformationFn>(GetProcAddress(kernel32, "GetProcessInformation"));
	const OsVersion os = QueryOs();
	// 节流接口在 Win8 已导出，但 ProcessPowerThrottling 信息类从 Win10 1709（16299）起才有效。
	const bool throttleSupported = g_api.setInfo && (os.major > 10 || (os.major == 10 && os.build >= 16299));

	const std::wstring toolDir = ModuleDirectory();
	wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1] = {};
	DWORD computerSize = ARRAYSIZE(computer);
	GetComputerNameW(computer, &computerSize);
	SYSTEMTIME now{};
	GetLocalTime(&now);
	const std::wstring outDir = Join(toolDir, Format(L"LatencyDiag-%s-%04u%02u%02u-%02u%02u%02u", computer,
		now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond));
	CreateDirectoryW(outDir.c_str(), nullptr);
	CreateDirectoryW(Join(outDir, L"logs").c_str(), nullptr);
	std::ofstream consoleLog(Join(outDir, L"console.txt").c_str(), std::ios::binary);
	consoleLog << "\xEF\xBB\xBF";
	g_console = &consoleLog;

	Out(L"==== Inkeys handwriting latency diagnostic ====");
	Out(L"Output folder: " + outDir);
	EnvReport env;
	std::wstring virtualMachine;
	CollectEnvironment(env, os, virtualMachine);
	env.Add(L"throttleSupported", throttleSupported ? L"yes" : L"no");
	Out(env.text);
	if (!virtualMachine.empty())
		Out(L"WARNING: virtual machine detected (" + virtualMachine + L"). Virtual GPUs schedule work differently from real hardware: "
			L"results only verify compatibility, not real-device latency.");

	Out(L"Preparation:");
	Out(L"  1. Start Inkeys (keep only one Inkeys instance), switch to drawing mode and select the normal pen (not highlighter, eraser or shapes).");
	Out(L"  2. Close windows that cover the screen.");
	Out(L"  3. All questions are asked first; after that the test runs unattended. Do not move the mouse or touch the screen until it says DONE.");
	Out(L"  4. Clear the test ink on the Inkeys canvas afterwards. Press Ctrl+C at any time to abort (the mouse is released and settings restored).");
	WaitEnter(L"Press Enter when ready...");

	const std::vector<InkeysProcess> processes = FindInkeys();
	if (processes.size() != 1)
	{
		Out(processes.empty() ? L"No Inkeys.exe with a window was found. Please start Inkeys first." : L"Several Inkeys instances were found. Keep only one and retry.");
		WaitEnter(L"Press Enter to exit.");
		return 2;
	}
	const InkeysProcess inkeys = processes.front();
	HANDLE inkeysHandle = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, inkeys.pid);
	if (!inkeysHandle) inkeysHandle = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, inkeys.pid);
	const std::wstring inkeysDir = ParentOf(inkeys.exe);
	env.Add(L"inkeys.pid", std::to_wstring(inkeys.pid));
	env.Add(L"inkeys.exe", inkeys.exe);
	env.Add(L"inkeys.version", FileVersion(inkeys.exe));
	std::wstring configuredThrottle = L"(absent)";
	{
		const std::string json = ReadFileBytes(Join(Join(Join(inkeysDir, L"Inkeys"), L"Config"), L"main.json"));
		for (const char* key : { "PresentationMode", "RenderAcceleration", "InputMode", "EnableWaitableWait", "FrameRate",
			"GpuSchedulingPriority", "DisablePowerThrottling", "EnableZhaoxinCompatibility" })
			env.Add(Widen(std::string("config.") + key), json.empty() ? L"(config not found)" : ConfigValue(json, key));
		if (!json.empty()) configuredThrottle = ConfigValue(json, "DisablePowerThrottling");
	}
	// Inkeys 会话日志：Draw3 的 [latency] 等统计只在“调试”等级写入，开测前确认，避免白跑一轮。
	// 当前等级以配置为准（设置页修改后立即生效并写回 main.json；日志里的 session.config 只在启动时写一次）。
	const std::wstring logsDir = inkeysDir.empty() ? L"" : Join(Join(inkeysDir, L"Inkeys"), L"Logs");
	const std::wstring sessionLog = FindSessionLog(logsDir, inkeys.pid, inkeys.created);
	const InkeysLogInfo logInfo = ParseInkeysLog(sessionLog);
	const auto currentThreshold = [&]() -> std::wstring
	{
		const std::string json = ReadFileBytes(Join(Join(Join(inkeysDir, L"Inkeys"), L"Config"), L"main.json"));
		const std::wstring value = json.empty() ? L"(absent)" : ConfigValue(json, "Threshold");
		static const wchar_t* const names[] = { L"Debug", L"Info", L"Warn", L"Error", L"Off" };
		if (value == L"(absent)") return logInfo.threshold == L"unknown" ? L"Info" : logInfo.threshold; // 缺键即默认“信息”
		const int index = _wtoi(value.c_str());
		return index >= 0 && index <= 4 && !value.empty() && iswdigit(value[0]) ? names[index] : L"? (" + value + L")";
	};
	std::wstring threshold = currentThreshold();
	while (threshold != L"Debug" && !g_abort)
	{
		Out(L"Inkeys log level is \"" + threshold + L"\", not \"Debug\": the report will miss Draw3 frame-wait statistics.");
		Out(L"  In Inkeys: Settings > Logs and configuration > Log level, choose the first option (Debug). It applies immediately, no restart needed.");
		if (!AskYesNo(L"Changed it to Debug and check again? (n = continue with the current level)", true)) break;
		Sleep(2500); // 等 Inkeys 把配置写回 main.json
		threshold = currentThreshold();
	}
	env.Add(L"inkeys.log", sessionLog.empty() ? L"(session log not found)" : FileNameOf(sessionLog));
	env.Add(L"inkeys.logThreshold", threshold + L" (session start: " + logInfo.threshold + L")");
	env.Add(L"inkeys.d3dDevice", logInfo.device);
	env.Add(L"inkeys.presentMode", logInfo.presentMode.empty() ? L"?" : logInfo.presentMode);
	env.Add(L"inkeys.input", logInfo.input.empty() ? L"?" : logInfo.input);
	if (logInfo.device.rfind(L"WARP", 0) == 0)
		Out(L"WARNING: Inkeys renders with WARP (software, " + logInfo.device + L"); it does not use the GPU, so GPU load says nothing about it.");
	if (inkeysHandle)
	{
		g_originalClass = ReadClass(inkeysHandle);
		g_originalThrottle = ReadThrottle(inkeysHandle);
		// 读不到原节流状态时按配置恢复；缺键按 Inkeys 当前缺省（开启“关闭电源节流”）。
		if (!g_originalThrottle && throttleSupported) g_fallbackThrottle = configuredThrottle == L"false" ? 0 : 1;
	}
	env.Add(L"inkeys.originalClass", std::to_wstring(g_originalClass));
	env.Add(L"inkeys.originalThrottle", g_originalThrottle
		? Format(L"control=0x%lX state=0x%lX", g_originalThrottle->ControlMask, g_originalThrottle->StateMask)
		: Format(L"unknown (fallback=%d)", g_fallbackThrottle));
	{
		std::lock_guard lock(g_cleanupMutex);
		g_inkeysHandle = inkeysHandle;
	}
	// 原调度类读不到就无法恢复：不切档，只测当前状态；节流同理。
	const bool canSwitchClass = inkeysHandle && g_api.setClass && g_originalClass >= 0;
	const bool canSwitchThrottle = inkeysHandle && throttleSupported && (g_originalThrottle || g_fallbackThrottle >= 0);
	if (!inkeysHandle) Out(L"WARNING: cannot open the Inkeys process (access denied); only the current settings can be measured.");
	else if (!canSwitchClass) Out(L"WARNING: cannot read the current Inkeys GPU scheduling class; tiers are not switched so it can be restored.");
	// 先试设一次“高性能”（REALTIME）：Win7 等系统上非管理员会失败或读回不变，这时整档跳过，免得白测并占用屏幕空间。
	bool realtimeUsable = canSwitchClass;
	if (canSwitchClass)
	{
		std::lock_guard lock(g_cleanupMutex);
		g_stateChanged = true;
		const ApplyResult probe = ApplyConfig(inkeysHandle, kClassRealtime, -1);
		realtimeUsable = probe.Ok() && probe.readBack == kClassRealtime;
		const ApplyResult back = ApplyConfig(inkeysHandle, g_originalClass, -1);
		env.Add(L"probe.realtime", Format(L"status=0x%08lX readBack=%d restoreReadBack=%d", static_cast<unsigned long>(probe.classStatus),
			probe.readBack, back.readBack));
		if (!realtimeUsable) Out(L"NOTE: the \"performance\" tier (REALTIME) cannot be set here (may need administrator rights); it is skipped.");
	}

	// 屏幕与布局
	g_virtualScreen = { GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
		GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
		GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
	SystemParametersInfoW(SPI_GETWORKAREA, 0, &g_workArea, 0);
	const RECT work = g_workArea;
	const int workWidth = work.right - work.left, workHeight = work.bottom - work.top;
	std::vector<RECT> obstacles;
	{
		std::vector<RECT> windows;
		ProcessHasVisibleWindow(inkeys.pid, &windows);
		for (const RECT& rect : windows)
		{
			const long long area = static_cast<long long>(rect.right - rect.left) * (rect.bottom - rect.top);
			if (area * 2 < static_cast<long long>(workWidth) * workHeight) obstacles.push_back(rect); // 主栏等小窗口
		}
	}
	const RECT reserved{ work.left, work.bottom - (std::min)(260, workHeight / 3), work.left + (std::min)(460, workWidth / 2), work.bottom };
	obstacles.push_back(reserved);

	std::vector<Config> configs;
	for (const int schedulingClass : { kClassNormal, kClassHigh, kClassRealtime })
	{
		if (!canSwitchClass) break;
		if (schedulingClass == kClassRealtime && !realtimeUsable) continue;
		if (canSwitchThrottle) { configs.push_back({ schedulingClass, 0 }); configs.push_back({ schedulingClass, 1 }); }
		else configs.push_back({ schedulingClass, -1 });
	}
	if (configs.empty()) configs = { { -1, -1 } };
	const std::wstring stressExe = Join(toolDir, L"StressLoad.exe");
	const bool stressAvailable = !skipStress && FileExists(stressExe);
	if (!skipStress && !stressAvailable) Out(L"StressLoad.exe was not found next to this tool; the stress load is skipped.");

	// ---------- 所有询问集中在这里 ----------
	// 自备负载需要人在场打开/关闭，因此放在最前面测量；之后全部无人值守。
	const bool userLoad = !skipUserLoad && AskYesNo(
		L"Also measure your own load (e.g. PowerPoint slide show, screen recording)? It is measured first and needs you to open it.", false);
	wchar_t windowsDir[MAX_PATH] = {};
	GetWindowsDirectoryW(windowsDir, MAX_PATH);
	const std::wstring wprNative = Join(Join(windowsDir, L"Sysnative"), L"wpr.exe"); // 32 位进程在 64 位系统上访问真实 System32
	const std::wstring wprSystem = Join(Join(windowsDir, L"System32"), L"wpr.exe");
	const std::wstring wpr = FileExists(wprNative) ? wprNative : wprSystem;
	std::wstring wprResult = os.major < 10 ? L"unsupported (Windows 10+ only)" : !FileExists(wpr) ? L"unsupported (wpr.exe not found)" : L"not recorded";
	const bool wprPossible = !skipWpr && os.major >= 10 && FileExists(wpr) && canSwitchClass;
	bool wantWpr = wprPossible && AskYesNo(
		L"Record a WPR GPU trace at the end? (one administrator (UAC) approval is requested now; the file is several hundred MB)", false);
	// WPR 段：无负载 + 压力 × 三档（高性能仅在可设置时）；轨迹开头的状态快照与各段 ChangePriority 可直接对照档位映射。
	std::vector<Config> wprConfigs = { Config{ kClassHigh, canSwitchThrottle ? 1 : -1 }, Config{ kClassNormal, canSwitchThrottle ? 0 : -1 } };
	if (realtimeUsable) wprConfigs.push_back(Config{ kClassRealtime, canSwitchThrottle ? 1 : -1 });
	const size_t wprRings = wantWpr ? wprConfigs.size() * (stressAvailable ? 2 : 1) : 0;

	std::vector<std::wstring> loads;
	if (userLoad) loads.push_back(L"user");
	loads.push_back(L"none");
	if (stressAvailable) loads.push_back(L"stress");

	double spacing = 16.0;
	Layout layout = PlanLayout(work, obstacles, 1, spacing, inkeys.pid);
	if (layout.centers.empty()) { Out(L"Not enough free screen area for the test rings (or Inkeys is not in drawing mode / the canvas is covered)."); RestoreInkeys(); return 3; }

	// 试画（小环）：确认能检测到墨迹，并按墨迹厚度确定环间距。
	Out(L"Drawing a trial ring to check that ink can be detected...");
	const Ring trial{ layout.centers[0].x, layout.centers[0].y, 90.0, 20.0 };
	const RingResult trialResult = DrawRing(trial, inkeys.pid, revolutionMs);
	if (trialResult.safetyStop)
	{
		Out(L"The ring center is not on the Inkeys canvas: Inkeys may not be in drawing mode, or a window covers it. Stopped without clicking.");
		RestoreInkeys();
		WaitEnter(L"Press Enter to exit.");
		return 4;
	}
	const size_t trialInk = std::count_if(trialResult.shots.begin(), trialResult.shots.end(), [](const Shot& s) { return !s.noInk && !s.captureFailed; });
	if (trialInk == 0)
	{
		Out(L"No ink detected: make sure Inkeys is in drawing mode with the normal pen and the ink color differs from the background.");
		RestoreInkeys();
		WaitEnter(L"Press Enter to exit.");
		return 5;
	}
	spacing = (std::max)(16.0, std::ceil(trialResult.inkThickness) + 10.0);
	{
		const LONG extent = static_cast<LONG>(trial.radius + trial.halfWidth) + 4;
		obstacles.push_back({ trial.cx - extent, trial.cy - extent, trial.cx + extent, trial.cy + extent });
	}
	const size_t cellsCount = loads.size() * configs.size();
	layout = PlanLayout(work, obstacles, cellsCount * static_cast<size_t>(ringsPerCell) + wprRings, spacing, inkeys.pid);
	if (layout.Remaining() < cellsCount * static_cast<size_t>(ringsPerCell) + wprRings)
	{
		const size_t usable = layout.Remaining() > wprRings ? layout.Remaining() - wprRings : 0;
		const size_t perCell = usable / cellsCount;
		if (perCell == 0)
		{
			Out(Format(L"Not enough screen space: at most %zu rings for %zu measurement cells. Use a higher resolution / lower scaling, or add --no-stress / --no-wpr.",
				layout.Remaining(), cellsCount));
			RestoreInkeys();
			WaitEnter(L"Press Enter to exit.");
			return 3;
		}
		Out(Format(L"Limited screen space: rings per cell reduced from %d to %zu.", ringsPerCell, perCell));
		ringsPerCell = static_cast<int>(perCell);
	}
	env.Add(L"ink.thicknessPx", Format(L"%.1f", trialResult.inkThickness));
	env.Add(L"layout", Format(L"centers=%zu radius=%.0f..%.0f spacing=%.0f ringsPerCell=%d", layout.centers.size(),
		layout.minRadius, layout.maxRadius, layout.spacing, ringsPerCell));

	// WPR：现在（人在场时）就请求管理员授权；提权助手先等“开始”旗标，到无人值守的最后阶段才真正录制。
	// 停止旗标先于开始旗标出现（中止/异常）或本进程退出时助手直接结束，不会留下录制会话。
	const std::wstring wprBeginFlag = Join(outDir, L"wpr-begin.flag"), wprStartedFlag = Join(outDir, L"wpr-started.flag");
	const std::wstring wprStopFlag = Join(outDir, L"wpr-stop.flag"), wprDoneFlag = Join(outDir, L"wpr-done.flag");
	const std::wstring wprFailedFlag = Join(outDir, L"wpr-failed.flag"), etl = Join(outDir, L"trace-gpu.etl");
	HANDLE wprProcess = nullptr;
	if (wantWpr)
	{
		// 助手脚本经 -EncodedCommand 放在命令行里，不落成文件：以前的 .cmd 在用户可写目录中且会被提权的 cmd 边读边执行，
		// 等待期间被改写即可借管理员权限执行任意命令。旗标文件只能触发开始/停止，无此风险。
		const std::wstring encoded = Base64Utf16(WprHelperScript(outDir, GetCurrentProcessId()));
		const std::wstring parameters = L"-NoP -NonI -W Hidden -E " + encoded;
		SHELLEXECUTEINFOW execute{ sizeof(execute) };
		execute.fMask = SEE_MASK_NOCLOSEPROCESS;
		execute.lpVerb = L"runas";
		const std::wstring powerShell = PowerShellPath();
		execute.lpFile = powerShell.c_str();
		execute.lpParameters = parameters.c_str();
		execute.nShow = SW_HIDE;
		bool registered = false;
		{
			// 与关闭控制台的清理互斥：先查中止并登记停止旗标，再在锁外启动提权助手（UAC 期间不持锁）。
			// 登记之后的清理会写停止旗标，迟到启动的助手看到旗标即退出。
			std::lock_guard lock(g_cleanupMutex);
			if (!g_abort && !encoded.empty() && parameters.size() < 2000) { g_wprStopFlag = wprStopFlag; registered = true; }
		}
		Out(L"Requesting administrator approval for WPR...");
		if (registered && ShellExecuteExW(&execute) && execute.hProcess) wprProcess = execute.hProcess;
		else
		{
			wantWpr = false;
			wprResult = registered ? L"not started (UAC declined or launch failed)" : L"not started (output path too long for the helper)";
			Out(registered ? L"WPR was not approved or could not be launched; the trace is skipped."
				: L"WPR skipped: the output folder path is too long for the WPR helper; move the package to a shorter folder (e.g. C:\\Diag).");
		}
	}

	// 预计时长：每环约 2.4 s，每组另加切换等待；压力工具启动约 3.5 s；WPR 停止约 1–2 分钟，打包视轨迹大小而定。
	const double ringSeconds = revolutionMs * 0.9 / 1000.0 + 0.5;
	const double cellSeconds = kSettleMs / 1000.0 + ringsPerCell * ringSeconds + 0.5;
	double unattendedSeconds = (loads.size() - (userLoad ? 1 : 0)) * configs.size() * cellSeconds + (stressAvailable ? 4.0 : 0.0);
	if (wantWpr) unattendedSeconds += wprRings * (kSettleMs / 1000.0 + ringSeconds) + (stressAvailable ? 4.0 : 0.0) + 120.0 + 120.0; // 末项：压缩数百 MB 轨迹
	unattendedSeconds += 20.0; // 收集日志与打包（无轨迹时很快）
	env.Add(L"plan", Format(L"loads=%zu configs=%zu ringsPerCell=%d capturesPerRing=9 settleMs=%lu wpr=%d estimatedUnattendedMin=%.1f",
		loads.size(), configs.size(), ringsPerCell, kSettleMs, wantWpr ? 1 : 0, unattendedSeconds / 60.0));

	std::vector<CellResult> cells;
	bool stopped = false;
	const std::wstring stressStatus = Join(outDir, L"stress-status.txt"), stressFrames = Join(outDir, L"stress-frames.csv");
	// 测一个负载下的全部档位组合；load 为 stress 时同时统计压力工具在各组时间窗内的 GPU 帧。
	const auto measureLoad = [&](const std::wstring& load, HANDLE stressProcess)
	{
		for (const Config& config : configs)
		{
			if (g_abort || stopped) break;
			CellResult cell;
			cell.load = load;
			cell.tier = TierName(config.schedulingClass);
			cell.schedulingClass = config.schedulingClass;
			cell.throttle = config.throttle;
			if (inkeysHandle && (config.schedulingClass >= 0 || config.throttle >= 0))
			{
				std::lock_guard lock(g_cleanupMutex);
				if (g_abort) break;
				g_stateChanged = true;
				cell.apply = ApplyConfig(inkeysHandle, config.schedulingClass, config.throttle);
			}
			else if (inkeysHandle) cell.apply.readBack = ReadClass(inkeysHandle);
			Sleep(kSettleMs); // 等系统按新状态重新评估 QoS/调度优先级
			cell.foreground = ForegroundProcessName();
			cell.startMs = NowMs();
			for (int ringIndex = 0; ringIndex < ringsPerCell && !g_abort; ++ringIndex)
			{
				const auto ring = layout.Take();
				if (!ring) { stopped = true; Out(L"Out of test rings."); break; }
				const RingResult ringResult = DrawRing(*ring, inkeys.pid, revolutionMs);
				if (ringResult.safetyStop)
				{
					stopped = true;
					if (!g_abort) Out(L"The ring center is no longer on the Inkeys canvas (mode switched or a window covers it); measurement stopped.");
					break;
				}
				cell.shots.insert(cell.shots.end(), ringResult.shots.begin(), ringResult.shots.end());
				Sleep(300);
			}
			cell.endMs = NowMs();
			if (load == L"stress")
			{
				Sleep(400); // StressLoad 每 250 ms 把帧日志落盘一次
				cell.stress = StressStats(stressFrames, cell.startMs, cell.endMs);
				// 本组期间压力失效（进程退出、设备移除/TDR）时标为无效，避免把“无压力”误当成压力组结果。
				const auto status = ReadKeyValues(stressStatus);
				if (stressProcess && WaitForSingleObject(stressProcess, 0) == WAIT_OBJECT_0) cell.stress += L" INVALID(StressLoad exited)";
				else if (ValueOr(status, L"gpuOk") != L"1") cell.stress += L" INVALID(GPU load stopped: " + ValueOr(status, L"gpuStatus") + L")";
			}
			Out(Summarize(cell));
			cells.push_back(std::move(cell));
		}
	};

	if (userLoad && !g_abort)
	{
		WaitEnter(L"Open your load now (slide show, recording...), come back here and press Enter; then click the load window within 5 seconds.");
		for (int second = 5; second > 0 && !g_abort; --second) { Out(Format(L"  %d...", second)); Sleep(1000); }
		measureLoad(L"user", nullptr);
		ReleaseMouseIfDown();
		if (!g_abort && !stopped)
			WaitEnter(L"Close or minimize your load so the Inkeys canvas is visible again, then press Enter to start the unattended part.");
	}
	if (!g_abort && !stopped)
		Out(Format(L"Unattended part starts now and takes about %.0f minutes. Do not touch the mouse, keyboard or screen until DONE is shown.",
			std::ceil(unattendedSeconds / 60.0)));
	for (const std::wstring& load : { std::wstring(L"none"), std::wstring(L"stress") })
	{
		if (g_abort || stopped) break;
		if (load == L"stress" && !stressAvailable) continue;
		LoadProcess stress;
		if (load == L"stress")
		{
			Out(Format(L"Starting StressLoad (GPU level %d)...", gpuLevel));
			if (!StartStress(stressExe, gpuLevel, reserved, stress, stressStatus, stressFrames))
			{
				Out(L"StressLoad did not run (launch failed, exited, or GPU unavailable); the stress load is skipped.");
				continue;
			}
		}
		measureLoad(load, stress.info.hProcess);
		StopStress(stress);
		if (load == L"stress")
		{
			// 压力工具退出后的最终快照：TDR 保护降档、帧日志丢行等只在这里能看到。
			const auto status = ReadKeyValues(stressStatus);
			env.Add(L"stress", status.empty() ? std::wstring(L"(no status file)") :
				Format(L"adapter=%s featureLevel=%s level=%s frames=%s frameMsMax=%s tdrGuardDrops=%s frameLogDropped=%s state=%s",
					ValueOr(status, L"adapter").c_str(), ValueOr(status, L"featureLevel").c_str(), ValueOr(status, L"gpuLevel").c_str(),
					ValueOr(status, L"frames").c_str(), ValueOr(status, L"frameMsMax").c_str(), ValueOr(status, L"tdrGuardDrops").c_str(),
					ValueOr(status, L"frameLogDropped").c_str(), ValueOr(status, L"state").c_str()));
		}
	}
	ReleaseMouseIfDown();

	// 可选 WPR（Win10+，授权已在开头完成）：一段轨迹覆盖“无负载 + 压力”下的书写，供带回解析 ChangePriority 与包排队。
	if (wantWpr)
	{
		bool started = false;
		if (!g_abort && !stopped)
		{
			std::ofstream(wprBeginFlag.c_str()) << "begin";
			for (int i = 0; i < 120 && !started && !g_abort && !FileExists(wprFailedFlag); ++i) { Sleep(500); started = FileExists(wprStartedFlag); }
		}
		if (started)
		{
			Out(L"WPR recording started.");
			std::wstring markers;
			std::vector<std::wstring> segments = { L"none" };
			if (stressAvailable) segments.push_back(L"stress");
			bool wprStopped = false;
			const std::wstring wprStressStatus = Join(outDir, L"stress-wpr-status.txt"), wprStressFrames = Join(outDir, L"stress-wpr-frames.csv");
			for (const std::wstring& load : segments)
			{
				if (g_abort || wprStopped) break;
				LoadProcess stress;
				if (load == L"stress" && !StartStress(stressExe, gpuLevel, reserved, stress, wprStressStatus, wprStressFrames)) continue;
				for (const Config& config : wprConfigs)
				{
					if (g_abort || wprStopped) break;
					ApplyResult applied;
					{
						std::lock_guard lock(g_cleanupMutex);
						if (g_abort) break;
						g_stateChanged = true;
						applied = ApplyConfig(inkeysHandle, config.schedulingClass, config.throttle);
					}
					Sleep(kSettleMs);
					SYSTEMTIME mark{};
					GetLocalTime(&mark);
					markers += Format(L"%02u:%02u:%02u.%03u load=%s tier=%s throttle=%d applyOk=%d readBack=%d\r\n", mark.wHour, mark.wMinute, mark.wSecond,
						mark.wMilliseconds, load.c_str(), TierName(config.schedulingClass), config.throttle, applied.Ok() ? 1 : 0, applied.readBack);
					if (const auto ring = layout.Take()) wprStopped |= DrawRing(*ring, inkeys.pid, revolutionMs).safetyStop;
				}
				StopStress(stress);
			}
			WriteUtf8File(Join(outDir, L"wpr-markers.txt"), markers);
		}
		// 无论是否开始，都写停止旗标，并等助手进程结束（最多 5 分钟）：-start 迟到返回的助手也会随即停止并写出轨迹，
		// 必须等它写完才能检查和打包，否则 ETL 可能在打包中途才出现。
		std::ofstream(wprStopFlag.c_str()) << "stop";
		RestoreInkeys();
		if (started) Out(L"Stopping WPR and writing the trace (may take a minute or two)...");
		const bool helperExited = !wprProcess || WaitForSingleObject(wprProcess, 5 * 60 * 1000) == WAIT_OBJECT_0;
		// 轨迹写完前不能打包：再确认没有进程持有写权限（最多 60 秒）。
		for (int i = 0; i < 120 && FileExists(etl) && !NoWritersOpen(etl); ++i) Sleep(500);
		const std::optional<ULONGLONG> etlSize = FileSize(etl);
		if (started || etlSize)
		{
			const DWORD attributes = GetFileAttributesW(etl.c_str());
			wprResult = Format(L"%s%s; trace-gpu.etl %s", FileExists(wprDoneFlag) ? L"stop ok" : FileExists(wprFailedFlag) ? L"stop FAILED" : L"stop timeout",
				helperExited ? L"" : L" (helper still running)",
				etlSize ? Format(L"%.1f MiB attributes=0x%lX%s", static_cast<double>(*etlSize) / (1024.0 * 1024.0), attributes,
					NoWritersOpen(etl) ? L"" : L" STILL-LOCKED").c_str() : L"MISSING");
			if (!etlSize) Out(L"WARNING: trace-gpu.etl was not found (see wpr-log.txt for WPR output).");
			else Out(FileExists(wprDoneFlag) && helperExited ? L"WPR trace written." : L"WPR stop failed or timed out; the trace may be incomplete.");
		}
		else
		{
			wprResult = g_abort || stopped ? L"not started (measurement aborted)" : L"not started (wpr -start failed or timed out; see wpr-log.txt)";
			Out(L"WPR did not start; skipped.");
		}
		if (wprProcess) CloseHandle(wprProcess);
		ReleaseMouseIfDown();
	}

	KillStress();
	RestoreInkeys();
	env.Add(L"wpr", wprResult);
	if (!g_restoreReport.empty()) env.Add(L"restore", g_restoreReport);
	if (g_restoreReport.find(L"FAILED") != std::wstring::npos) Out(L"WARNING: restoring Inkeys settings failed: " + g_restoreReport + L" (restart Inkeys to restore).");
	if (inkeysHandle)
	{
		std::lock_guard lock(g_cleanupMutex);
		g_inkeysHandle = nullptr;
		CloseHandle(inkeysHandle);
	}

	// 测量可能持续数分钟。归档时复核同一会话，缺失或不匹配时不补收其他日志。
	std::wstring logCopy = L"session log missing or identity unconfirmed";
	if (!sessionLog.empty() && FindSessionLog(logsDir, inkeys.pid, inkeys.created) == sessionLog)
	{
		if (CopyFileW(sessionLog.c_str(), Join(Join(outDir, L"logs"), FileNameOf(sessionLog)).c_str(), TRUE))
			logCopy = L"copied";
		else logCopy = Format(L"copy failed (error=%lu)", GetLastError());
	}
	env.Add(L"inkeys.logCopy", logCopy);
	if (logCopy != L"copied") Out(L"WARNING: Inkeys log unavailable: " + logCopy);

	std::wstring csv = L"load,tier,class,throttle,applyOk,classStatus,throttleOk,throttleError,readBack,foreground,shot,elapsedMs,latencyMs,tipDeg,noInk,captureFailed\r\n";
	std::wstring summary;
	for (const CellResult& cell : cells)
	{
		summary += Summarize(cell) + L"\r\n";
		for (size_t i = 0; i < cell.shots.size(); ++i)
		{
			const Shot& shot = cell.shots[i];
			csv += Format(L"%s,%s,%d,%d,%d,0x%08lX,%d,%lu,%d,%s,%zu,%.1f,%.1f,%.1f,%d,%d\r\n", cell.load.c_str(), cell.tier.c_str(),
				cell.schedulingClass, cell.throttle, cell.apply.Ok() ? 1 : 0, static_cast<unsigned long>(cell.apply.classStatus),
				cell.apply.throttleOk ? 1 : 0, cell.apply.throttleError, cell.apply.readBack, cell.foreground.c_str(), i,
				shot.elapsedMs, shot.latencyMs, shot.tipDeg, shot.noInk ? 1 : 0, shot.captureFailed ? 1 : 0);
		}
	}
	WriteUtf8File(Join(outDir, L"results.csv"), csv);
	std::wstring json = L"{\r\n";
	for (size_t i = 0; i < env.kv.size(); ++i)
		json += L"  \"" + JsonEscape(env.kv[i].first) + L"\": \"" + JsonEscape(env.kv[i].second) + L"\"" + (i + 1 < env.kv.size() ? L",\r\n" : L"\r\n");
	json += L"}\r\n";
	WriteUtf8File(Join(outDir, L"env.json"), json);
	WriteUtf8File(Join(outDir, L"report.txt"), L"Inkeys handwriting latency diagnostic report\r\n\r\n[Environment]\r\n" + env.text +
		L"\r\n[Results] (visible latency = capture time - time the pen-tip position was injected; noInk = no ink near the start point at capture time, "
		L"i.e. not on screen yet or missed; stressFrames/gpuMs = StressLoad GPU frames finished during that cell)\r\n" + summary +
		(g_abort ? L"\r\n(aborted by user)\r\n" : L"") + (stopped ? L"\r\n(stopped early by a safety check or lack of screen space)\r\n" : L""));
	Out(L"\r\n" + summary);

	// 先关闭 console.txt 再打包：本进程仍以写方式打开时打包工具读不了它（以前的 zip 里因此总缺 console.txt）。
	// 之后的输出只显示在控制台。
	g_console = nullptr;
	consoleLog.close();
	PackageOutput(outDir);
	Out(L"DONE. Please send back the output folder (or the zip), and clear the test ink on the Inkeys canvas.");
	timeEndPeriod(1);
	WaitEnter(L"Press Enter to exit.");
	return 0;
}
