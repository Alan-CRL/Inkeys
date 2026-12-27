#include "../support/Record.h"
#include "../support/Artifacts.h"
#include "../support/Shard.h"
#include "../../Inkeys/Inkeys/Helper/ShutdownSupervisor.h"

#include <fstream>
#include <set>

// 退出监督：正常退出、重启、崩溃重启、各种失败与超期。每一项都启动真实的父子进程，多数时间在等真实的退出期限。
namespace
{
	constexpr wchar_t shardVariable[] = L"INKEYS_TEST_SHARD";

	bool RunChild(int& result)
	{
		wchar_t value[32]{};
		if (const DWORD length = GetEnvironmentVariableW(shardVariable, value, ARRAYSIZE(value)))
		{
			// 分片读错会变成重复执行或漏执行，宁可直接失败。
			int index = -1, count = 0;
			if (length >= ARRAYSIZE(value) || swscanf_s(value, L"%d/%d", &index, &count) != 2 || index < 0 || index >= count) { result = 71; return true; }
			Inkeys::Testing::shard = { index, count, 0 };
		}
		return Inkeys::Shutdown::TryRunShutdownSupervisorEarly(GetCommandLineW(), result);
	}

	// 自检只认名为 Inkeys.exe 的程序，并把数据写到「含 InkeysRepo.sln 与 .trellis 的当前目录」下。
	// 在产物目录里备好这两样，数据就留在本次运行里，不会散落到仓库根目录。
	// total 是这一组自检的总项数，用来核对本片该有的结果一条不少。
	int RunSupervisor(const wchar_t* option, int total)
	{
		using Inkeys::Testing::Record;
		const auto root = Inkeys::Testing::ArtifactDirectory() / L"shutdown";
		std::error_code error;
		std::filesystem::create_directories(root / L".trellis", error);
		{ std::ofstream marker(root / L"InkeysRepo.sln"); }
		const auto image = root / L"Inkeys.exe";
		wchar_t self[1024]{};
		if (!Record(GetModuleFileNameW(nullptr, self, ARRAYSIZE(self)) && CopyFileW(self, image.c_str(), FALSE), "copy the test program as Inkeys.exe")) return 1;

		const auto& shard = Inkeys::Testing::shard;
		if (!Record(SetEnvironmentVariableW(shardVariable, (std::to_wstring(shard.index) + L"/" + std::to_wstring(shard.count)).c_str()), "pass the shard to the self-test")) return 1;
#ifdef __SANITIZE_ADDRESS__
		// 副本不在原目录，靠 PATH 找到放在测试程序旁边的检查运行库。
		wchar_t path[32767]{};
		(void)GetEnvironmentVariableW(L"PATH", path, ARRAYSIZE(path));
		SetEnvironmentVariableW(L"PATH", (std::filesystem::path(self).parent_path().wstring() + L";" + path).c_str());
#endif
		SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
		HANDLE read = nullptr, write = nullptr;
		if (!Record(CreatePipe(&read, &write, &inherit, 0) && SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0), "create the output pipe")) return 1;
		STARTUPINFOW startup{ sizeof(startup) };
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdOutput = startup.hStdError = write;
		PROCESS_INFORMATION process{};
		std::wstring command = L"\"" + image.wstring() + L"\" --shutdown-supervisor-tests" + option;
		const bool started = CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, root.c_str(), &startup, &process);
		CloseHandle(write);
		SetEnvironmentVariableW(shardVariable, nullptr);
		if (!Record(started, "start the supervisor self-test")) { CloseHandle(read); return 1; }

		// 每行形如「shutdown-supervisor <名字> PASS|FAIL」，逐项记录；其余行是进程编号与耗时，原样留在输出里。
		constexpr std::string_view prefix = "shutdown-supervisor ";
		std::set<std::string, std::less<>> names;
		std::string pending;
		char buffer[512];
		for (DWORD size = 0; ReadFile(read, buffer, sizeof(buffer), &size, nullptr);)
		{
			pending.append(buffer, size);
			for (size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1))
			{
				std::string line = pending.substr(0, end);
				if (line.ends_with('\r')) line.pop_back();
				std::fprintf(stderr, "%s\n", line.c_str());
				const bool pass = line.ends_with(" PASS");
				if ((!pass && !line.ends_with(" FAIL")) || !line.starts_with(prefix)) continue;
				const auto name = line.substr(prefix.size(), line.size() - prefix.size() - 5);
				if (name == "failed-arm-cases") continue; // 前面各项的汇总，每一片都会打印
				(void)Record(pass && names.insert(name).second, line.substr(0, line.size() - 5));
			}
		}
		(void)Record(GetLastError() == ERROR_BROKEN_PIPE && pending.empty(), "read the self-test output to the end");
		CloseHandle(read);
		DWORD code = 1;
		WaitForSingleObject(process.hProcess, INFINITE);
		GetExitCodeProcess(process.hProcess, &code);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		int expected = 0;
		for (int item = 0; item < total; ++item) expected += item % shard.count == shard.index;
		(void)Record(static_cast<int>(names.size()) == expected, "every check of this shard reported a result: " + std::to_string(names.size()) + " of " + std::to_string(expected));
		return static_cast<int>(code);
	}
}

INKEYS_CHILD(RunChild);
INKEYS_SHARDED_SUITE("shutdown-supervisor", "[window][launch][shutdown][alone]", 12, [] { return RunSupervisor(L"", 31); });
// 超期类单项要连续等两段真实期限，约 35 秒，不能再拆。
INKEYS_SHARDED_SUITE("shutdown-cleanup", "[window][launch][shutdown][alone]", 12, [] { return RunSupervisor(L" --failed-cleanup-only", 12); });
INKEYS_SHARDED_SUITE("shutdown-fatal-entry", "[window][launch][shutdown][alone]", 4, [] { return RunSupervisor(L" --fatal-entry-only", 8); });
INKEYS_SUITE("shutdown-restart", "[window][launch][shutdown][alone]", [] { return RunSupervisor(L" --ordinary-restart-only", 5); });
