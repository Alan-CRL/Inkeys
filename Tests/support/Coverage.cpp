#include "Coverage.h"

#ifdef INKEYS_COVERAGE
#include <windows.h>
#include <dbghelp.h>
#include <intrin.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

// 编译器给 x64 附带了一个登记库，ARM64 没有；这里直接读取链接器合并好的段，两种架构通用。
// 每个分支有一个 32 位标记。为 0 时回调立即返回；用例开始时全部置 1，首次执行到就清零并记下位置。
extern "C"
{
	int _SancovPcGuardUsed = 0;
	extern std::uint32_t __sancov$TracePCGuardStart[];
	extern std::uint32_t __sancov$TracePCGuardEnd[];
}

namespace
{
	std::uint32_t* Begin() { return __sancov$TracePCGuardStart; }
	std::size_t Count() { return static_cast<std::size_t>(__sancov$TracePCGuardEnd - __sancov$TracePCGuardStart); }

	// 每个标记首次执行时的代码位置（相对模块起点）。用虚拟内存直接分配，回调里不能申请堆内存。
	std::uint32_t* places = nullptr;
	std::uintptr_t image = 0;

	std::wstring Variable(const wchar_t* name)
	{
		wchar_t value[1024]{};
		const DWORD length = GetEnvironmentVariableW(name, value, ARRAYSIZE(value));
		return length < ARRAYSIZE(value) ? std::wstring(value, length) : std::wstring{};
	}

	// 用例名可以含中文和标点，文件名用它的十六进制字节。
	std::wstring Encode(const std::string& text)
	{
		std::wstring result;
		for (const unsigned char c : text) { wchar_t hex[3]{}; swprintf_s(hex, L"%02x", c); result += hex; }
		return result;
	}

	void Arm()
	{
		if (!places)
		{
			image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
			places = static_cast<std::uint32_t*>(VirtualAlloc(nullptr, Count() * sizeof(std::uint32_t), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
			if (!places) return;
		}
		std::fill_n(places, Count(), 0u);
		std::fill_n(Begin(), Count(), 1u);
	}

	void Write(const std::wstring& name)
	{
		const auto folder = Variable(L"INKEYS_TEST_COVERAGE");
		if (folder.empty() || name.empty() || !places) return;
		std::vector<std::uint32_t> executed;
		std::copy_if(places, places + Count(), std::back_inserter(executed), [](std::uint32_t place) { return place != 0; });
		std::ofstream file(std::filesystem::path(folder) / (name + L"." + std::to_wstring(GetCurrentProcessId()) + L".hits"), std::ios::binary);
		file.write(reinterpret_cast<const char*>(executed.data()), static_cast<std::streamsize>(executed.size() * sizeof(executed[0])));
	}

	struct Function
	{
		std::uint32_t begin, size;
		std::int32_t file, line;
	};

	struct Collector
	{
		std::vector<Function> functions;
		std::vector<std::wstring> files;
		HANDLE process = nullptr;
	};

	BOOL CALLBACK Collect(SYMBOL_INFOW* symbol, ULONG, void* context)
	{
		auto& collector = *static_cast<Collector*>(context);
		constexpr ULONG function = 5; // SymTagFunction
		if (symbol->Tag != function || !symbol->Size) return TRUE;
		IMAGEHLP_LINEW64 line{ sizeof(line) };
		DWORD offset = 0;
		if (!SymGetLineFromAddrW64(collector.process, symbol->Address, &offset, &line)) return TRUE;
		const std::wstring name = line.FileName;
		// 同一文件的函数通常连在一起，倒着找最快。
		auto found = std::find(collector.files.rbegin(), collector.files.rend(), name);
		if (found == collector.files.rend()) { collector.files.push_back(name); found = collector.files.rbegin(); }
		collector.functions.push_back({ static_cast<std::uint32_t>(symbol->Address - symbol->ModBase), symbol->Size,
			static_cast<std::int32_t>(collector.files.rend() - found - 1), static_cast<std::int32_t>(line.LineNumber) });
		return TRUE;
	}
}

extern "C" void __cdecl __sanitizer_cov_trace_pc_guard(std::uint32_t* guard)
{
	// 个别函数在插入回调后会传来错误的标记地址（编译器缺陷），忽略即可，最多少记一处。
	if (guard < __sancov$TracePCGuardStart || guard >= __sancov$TracePCGuardEnd || !*guard) return;
	*guard = 0;
	places[guard - __sancov$TracePCGuardStart] = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(_ReturnAddress()) - image);
}

namespace Inkeys::Testing
{
	void BeginCoverage(const std::string& caseName)
	{
		SetEnvironmentVariableW(L"INKEYS_TEST_COVERAGE_CASE", Encode(caseName).c_str());
		Arm();
	}

	void WriteCoverage(const std::string& caseName) { Write(Encode(caseName)); }

	void BeginChildCoverage() { if (!Variable(L"INKEYS_TEST_COVERAGE_CASE").empty()) Arm(); }
	void WriteChildCoverage() { Write(Variable(L"INKEYS_TEST_COVERAGE_CASE")); }

	int WriteFunctionTable(const std::filesystem::path& path)
	{
		Collector collector;
		collector.process = GetCurrentProcess();
		SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
		if (!SymInitializeW(collector.process, nullptr, TRUE)) return 4;
		if (!SymEnumSymbolsW(collector.process, reinterpret_cast<ULONG64>(GetModuleHandleW(nullptr)), L"*", Collect, &collector)) return 5;
		std::ofstream file(path, std::ios::binary);
		const auto count = static_cast<std::uint32_t>(collector.functions.size());
		file.write(reinterpret_cast<const char*>(&count), sizeof(count));
		file.write(reinterpret_cast<const char*>(collector.functions.data()), static_cast<std::streamsize>(count * sizeof(Function)));
		for (const auto& name : collector.files)
		{
			const int length = WideCharToMultiByte(CP_UTF8, 0, name.c_str(), static_cast<int>(name.size()), nullptr, 0, nullptr, nullptr);
			std::string text(static_cast<std::size_t>(length), '\0');
			WideCharToMultiByte(CP_UTF8, 0, name.c_str(), static_cast<int>(name.size()), text.data(), length, nullptr, nullptr);
			file << text << '\n';
		}
		return file.good() ? 0 : 6;
	}
}
#endif
