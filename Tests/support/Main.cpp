#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Coverage.h"
#include "CrashHook.h"
#include "Events.h"
#include "Fixture.h"
#include "Shard.h"

#include <crtdbg.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <mutex>
#include <vector>

namespace
{
	std::string Escape(std::string_view text)
	{
		std::string result;
		for (const unsigned char c : text)
		{
			if (c == '"' || c == '\\') { result += '\\'; result += static_cast<char>(c); }
			else if (c == '\n') result += "\\n";
			else if (c < 0x20) result += ' ';
			else result += static_cast<char>(c);
		}
		return result;
	}

	std::string Quote(std::string_view text) { return '"' + Escape(text) + '"'; }

	template <class Items, class Text>
	std::string Array(const Items& items, Text text)
	{
		std::string result = "[";
		for (const auto& item : items) result += (result.size() > 1 ? "," : "") + Quote(text(item));
		return result + "]";
	}

	std::string Place(const Catch::SourceLineInfo& line)
	{
		// 只保留仓库内的相对位置，便于直接点开。
		std::string file = line.file;
		std::replace(file.begin(), file.end(), '\\', '/');
		for (const char* root : { "/InkeysHeadlessTests/", "/Tests/", "/Inkeys/Inkeys/" })
			if (const auto at = file.rfind(root); at != std::string::npos)
			{
				file = file.substr(at + 1);
				if (std::string_view(root) == "/Inkeys/Inkeys/" && file.starts_with("Inkeys/Inkeys/") == false) file = "Inkeys/" + file;
				break;
			}
		return file + ":" + std::to_string(line.line);
	}

	// 把进度逐行写进运行器指定的文件。每行单独落盘，进程崩溃后仍能知道停在哪里。
	class Events final : public Catch::EventListenerBase
	{
	public:
		using EventListenerBase::EventListenerBase;

		static void Step(std::string_view name)
		{
			std::scoped_lock lock(mutex);
			step = name;
			WriteStep();
		}

		static std::size_t Failures() { return failures.load(); }

		static void Visual(const Inkeys::Testing::VisualReport& report)
		{
			const auto text = [](const std::filesystem::path& path)
				{ const auto value = path.u8string(); return Quote({ reinterpret_cast<const char*>(value.data()), value.size() }); };
			std::scoped_lock lock(mutex);
			Write("{\"e\":\"visual\",\"name\":" + Quote(report.name) + ",\"importance\":\"" + (report.major ? "major" : "minor") + "\",\"different\":"
				+ std::to_string(report.different) + ",\"expected\":" + text(report.expected) + ",\"actual\":" + text(report.actual)
				+ ",\"diff\":" + text(report.difference) + "}");
		}

		void testRunStarting(const Catch::TestRunInfo&) override
		{
			wchar_t path[1024]{};
			if (const DWORD length = GetEnvironmentVariableW(L"INKEYS_TEST_EVENTS", path, ARRAYSIZE(path)); length && length < ARRAYSIZE(path))
				file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			// 用例启动的子进程不应写同一个文件。
			SetEnvironmentVariableW(L"INKEYS_TEST_EVENTS", nullptr);
			artifacts = Inkeys::Testing::ArtifactDirectory();
		}

		void testCaseStarting(const Catch::TestCaseInfo& info) override
		{
			std::scoped_lock lock(mutex);
			sections.clear();
			step.clear();
			failures = 0;
			LARGE_INTEGER now{};
			QueryPerformanceCounter(&now);
			started = now.QuadPart;
			// 一个进程可能依次运行多个用例，各用各的产物目录。
			const auto own = artifacts / std::to_wstring(++index);
			SetEnvironmentVariableW(L"INKEYS_TEST_ARTIFACTS", own.c_str());
			Write("{\"e\":\"start\",\"case\":" + Quote(info.name) + ",\"t\":" + std::to_string(UnixTime()) + ",\"artifacts\":\"" + std::to_string(index) + "\"}");
			Inkeys::Testing::BeginCoverage(info.name);
		}

		void sectionStarting(const Catch::SectionInfo& info) override
		{
			std::scoped_lock lock(mutex);
			// 最外层就是用例本身，不重复记。
			sections.push_back(info.name);
			step.clear();
			if (sections.size() > 1) WriteStep();
		}

		void sectionEnded(const Catch::SectionStats&) override
		{
			std::scoped_lock lock(mutex);
			if (!sections.empty()) sections.pop_back();
			step.clear();
		}

		void assertionEnded(const Catch::AssertionStats& stats) override
		{
			const auto& result = stats.assertionResult;
			if (result.isOk()) return;
			std::scoped_lock lock(mutex);
			++failures;
			std::string line = "{\"e\":\"fail\",\"place\":" + Quote(Place(result.getSourceInfo()));
			// Record 写入的检查以描述为主；CHECK 写入的以表达式为主。
			if (result.getTestMacroName() == "RECORD") line += ",\"message\":" + Quote(static_cast<std::string>(result.getMessage()));
			else
			{
				if (result.hasExpression())
				{
					line += ",\"expression\":" + Quote(result.getExpression());
					if (result.hasExpandedExpression()) line += ",\"actual\":" + Quote(result.getExpandedExpression());
				}
				if (result.hasMessage()) line += ",\"message\":" + Quote(static_cast<std::string>(result.getMessage()));
			}
			if (const auto path = Path(); !path.empty()) line += ",\"steps\":" + Array(path, [](const std::string& s) { return s; });
			std::vector<std::string> notes;
			for (const auto& message : stats.infoMessages)
				if (message.type == Catch::ResultWas::Info || message.type == Catch::ResultWas::Warning) notes.push_back(message.message);
			if (!notes.empty()) line += ",\"info\":" + Array(notes, [](const std::string& s) { return s; });
			Write(line + "}");
		}

		void testCaseEnded(const Catch::TestCaseStats& stats) override
		{
			std::scoped_lock lock(mutex);
			Inkeys::Testing::WriteCoverage(stats.testInfo->name);
			LARGE_INTEGER now{}, frequency{};
			QueryPerformanceCounter(&now);
			QueryPerformanceFrequency(&frequency);
			const auto& counts = stats.totals.assertions;
			Write("{\"e\":\"end\",\"case\":" + Quote(stats.testInfo->name) + ",\"passed\":" + std::to_string(counts.passed + counts.failedButOk)
				+ ",\"failed\":" + std::to_string(counts.failed) + ",\"skipped\":" + std::to_string(counts.skipped)
				+ ",\"seconds\":" + std::to_string(static_cast<double>(now.QuadPart - started) / static_cast<double>(frequency.QuadPart)) + "}");
		}

	private:
		static double UnixTime()
		{
			FILETIME time{};
			GetSystemTimePreciseAsFileTime(&time);
			return static_cast<double>((static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime) / 1e7 - 11644473600.0;
		}

		static std::vector<std::string> Path()
		{
			std::vector<std::string> path(sections.begin() + (sections.empty() ? 0 : 1), sections.end());
			if (!step.empty()) path.push_back(step);
			return path;
		}

		static void WriteStep() { Write("{\"e\":\"step\",\"path\":" + Array(Path(), [](const std::string& s) { return s; }) + "}"); }

		static void Write(const std::string& line)
		{
			if (file == INVALID_HANDLE_VALUE) return;
			const std::string text = line + "\n";
			DWORD written = 0;
			(void)WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
		}

		static inline std::mutex mutex;
		static inline HANDLE file = INVALID_HANDLE_VALUE;
		static inline std::filesystem::path artifacts;
		static inline std::vector<std::string> sections;
		static inline std::string step;
		static inline std::atomic_size_t failures = 0;
		static inline int index = 0;
		static inline long long started = 0;
	};
	CATCH_REGISTER_LISTENER(Events)

	std::vector<std::pair<std::string, int (*)(int, char**)>>& Tools()
	{
		static std::vector<std::pair<std::string, int (*)(int, char**)>> tools;
		return tools;
	}

	std::vector<bool (*)(int&)>& Children()
	{
		static std::vector<bool (*)(int&)> children;
		return children;
	}

	constexpr const char* levels[] = { "pure", "warp", "gpu", "window", "present", "desktop" };

	std::vector<std::string> Tags(const Catch::TestCaseInfo& info)
	{
		std::vector<std::string> tags;
		for (const auto& tag : info.tags) tags.emplace_back(static_cast<std::string>(tag.original));
		return tags;
	}

	// 层级标签决定在哪个桌面、与谁并行，漏标会让用例在错误的环境里运行，所以直接拒绝启动。
	bool CheckLevels(const std::vector<Catch::TestCaseHandle>& cases)
	{
		bool valid = true;
		for (const auto& item : cases)
		{
			const auto& info = item.getTestCaseInfo();
			const auto tags = Tags(info);
			const auto count = std::count_if(tags.begin(), tags.end(), [](const std::string& tag)
				{ return std::find(std::begin(levels), std::end(levels), tag) != std::end(levels); });
			if (count == 1) continue;
			valid = false;
			std::cerr << Place(info.lineInfo) << ": 用例「" << info.name << "」必须且只能有一个层级标签："
				"[pure] [warp] [gpu] [window] [present] [desktop]，现在有 " << count << " 个\n";
		}
		return valid;
	}

	void SilenceDialogs()
	{
		// 断言与崩溃只写 stderr，不弹出需要人工关闭的对话框。
		SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
		_set_error_mode(_OUT_TO_STDERR);
#ifdef _DEBUG
		for (const int report : { _CRT_WARN, _CRT_ERROR, _CRT_ASSERT })
		{
			_CrtSetReportMode(report, _CRTDBG_MODE_FILE);
			_CrtSetReportFile(report, _CRTDBG_FILE_STDERR);
		}
#endif
	}

	bool Wait(std::string_view what, const std::function<bool()>& condition, std::chrono::milliseconds limit,
		const std::function<std::string()>& observe, std::source_location where, bool pump)
	{
		Events::Step("等待：" + std::string(what));
		const auto start = std::chrono::steady_clock::now();
		for (;;)
		{
			if (condition()) return true;
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
			if (elapsed >= limit)
			{
				std::string text = "等待「" + std::string(what) + "」超过 " + std::to_string(limit.count()) + " 毫秒";
				if (observe) text += "；最后看到：" + observe();
				return Inkeys::Testing::Record(false, text, where);
			}
			if (pump)
			{
				MSG message{};
				while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
				{
					TranslateMessage(&message);
					DispatchMessageW(&message);
				}
				(void)MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
			}
			else Sleep(2);
		}
	}

	class SuiteInvoker final : public Catch::ITestInvoker
	{
	public:
		SuiteInvoker(std::function<int()> run, std::source_location where) : run_(std::move(run)), where_(where) {}
		void invoke() const override
		{
			const int result = run_();
			if (result != 0 && Inkeys::Testing::RecordedFailures() == 0)
				(void)Inkeys::Testing::Record(false, "失败原因缺失：入口返回 " + std::to_string(result)
					+ "，但没有记录任何具体检查；应让该用例说明是哪一项失败", where_);
			else (void)Inkeys::Testing::Record(result == 0 || Inkeys::Testing::RecordedFailures() != 0, "入口返回 0", where_);
		}

	private:
		std::function<int()> run_;
		std::source_location where_;
	};
}

namespace Inkeys::Testing
{
	void Step(std::string_view name) { Events::Step(name); }
	std::size_t RecordedFailures() { return Events::Failures(); }
	void ReportVisual(const VisualReport& report) { Events::Visual(report); }

	bool Record(bool passed, std::string_view what, std::source_location where)
	{
		const Catch::SourceLineInfo line(where.file_name(), where.line());
		Catch::AssertionHandler handler("RECORD"_catch_sr, line, Catch::StringRef(), Catch::ResultDisposition::ContinueOnFailure);
		if (passed) handler.handleExpr(Catch::Decomposer() <= true);
		else handler.handleMessage(Catch::ResultWas::ExplicitFailure, std::string(what));
		handler.complete();
		return passed;
	}

	bool WaitUntil(std::string_view what, const std::function<bool()>& condition, std::chrono::milliseconds limit,
		const std::function<std::string()>& observe, std::source_location where)
	{
		return Wait(what, condition, limit, observe, where, false);
	}

	bool PumpUntil(std::string_view what, const std::function<bool()>& condition, std::chrono::milliseconds limit,
		const std::function<std::string()>& observe, std::source_location where)
	{
		return Wait(what, condition, limit, observe, where, true);
	}

	Child::Child(bool (*run)(int&)) { Children().push_back(run); }

	int RunSelf(const std::wstring& arguments, unsigned long milliseconds)
	{
		wchar_t image[1024]{};
		if (!GetModuleFileNameW(nullptr, image, ARRAYSIZE(image))) return -1;
		std::wstring command = L"\"" + std::wstring(image) + L"\" " + arguments;
		STARTUPINFOW startup{ sizeof(startup) };
		startup.dwFlags = STARTF_USESTDHANDLES;
		startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
		startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
		startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
		PROCESS_INFORMATION process{};
		if (!CreateProcessW(image, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return -1;
		CloseHandle(process.hThread);
		DWORD code = static_cast<DWORD>(-1);
		if (WaitForSingleObject(process.hProcess, milliseconds) == WAIT_OBJECT_0) (void)GetExitCodeProcess(process.hProcess, &code);
		else TerminateProcess(process.hProcess, code);
		CloseHandle(process.hProcess);
		return static_cast<int>(code);
	}

	ShardedSuite::ShardedSuite(const std::string& name, const std::string& tags, int count, std::function<int()> run, std::source_location where)
	{
		for (int index = 0; index < count; ++index)
			Suite(name + "-" + std::to_string(index + 1), tags, [run, index, count] { shard = { index, count, 0 }; return run(); }, where);
	}

	Tool::Tool(const char* name, int (*run)(int, char**)) { Tools().emplace_back(name, run); }

	Suite::Suite(std::string name, std::string tags, std::function<int()> run, std::source_location where)
	{
		const Catch::AutoReg registration(Catch::Detail::make_unique<SuiteInvoker>(std::move(run), where),
			Catch::SourceLineInfo(where.file_name(), where.line()), Catch::StringRef(), Catch::NameAndTags{ name, tags });
	}
}

// --list-cases：逐行 JSON，供运行器读取。
// --cases <文件>：运行文件里逐行列出的用例。其余参数按 Catch2 自己的命令行处理，便于在 VS 里直接调试。
int main(int argc, char** argv)
{
	Inkeys::Testing::BeginChildCoverage();
	for (const auto child : Children())
		if (int result = 0; child(result))
		{
			Inkeys::Testing::WriteChildCoverage();
			return result;
		}
	Inkeys::Testing::InstallCrashHook();
	SilenceDialogs();
	SetConsoleOutputCP(CP_UTF8);
	Catch::Session session;
	const auto& cases = Catch::getAllTestCasesSorted(session.config());
	if (!CheckLevels(cases)) return 2;
	const std::string_view mode = argc > 1 ? argv[1] : "";
	if (mode == "--list-cases")
	{
		for (const auto& item : cases)
		{
			const auto& info = item.getTestCaseInfo();
			std::string tags;
			for (const auto& tag : Tags(info)) tags += (tags.empty() ? "" : " ") + tag;
			std::cout << "{\"name\":" << Quote(info.name) << ",\"tags\":" << Quote(tags) << ",\"file\":" << Quote(Place(info.lineInfo)) << "}\n";
		}
		return 0;
	}
	if (mode == "--coverage-table" && argc == 3) return Inkeys::Testing::WriteFunctionTable(argv[2]);
	if (mode == "--tool")
	{
		for (const auto& [name, run] : Tools())
			if (argc > 2 && name == argv[2]) return run(argc - 3, argv + 3);
		std::cerr << "可用工具：";
		for (const auto& tool : Tools()) std::cerr << ' ' << tool.first;
		std::cerr << '\n';
		return 2;
	}
	if (mode == "--cases" && argc == 3)
	{
		// 前面列用例时配置已经生成，必须整体换掉，只改 configData 不会生效。
		auto data = session.configData();
		data.runOrder = Catch::TestRunOrder::Declared;
		std::ifstream input(argv[2]);
		if (!input) { std::cerr << "读不到用例清单 " << argv[2] << '\n'; return 2; }
		std::string line;
		while (std::getline(input, line))
		{
			if (line.empty()) continue;
			// 空清单或写错的名字会让 Catch2 运行全部用例，绕过层级与批准规则，必须拒绝。
			if (std::none_of(cases.begin(), cases.end(), [&](const auto& item) { return static_cast<std::string>(item.getTestCaseInfo().name) == line; }))
			{ std::cerr << "没有名为「" << line << "」的用例\n"; return 2; }
			std::string quoted = "\"";
			for (const char c : line)
			{
				if (c == '"' || c == '\\' || c == '*') quoted += '\\';
				quoted += c;
			}
			data.testsOrTags.push_back(quoted + "\"");
			data.testsOrTags.emplace_back(",");
		}
		if (data.testsOrTags.empty()) { std::cerr << "用例清单是空的\n"; return 2; }
		session.useConfigData(data);
		return session.run();
	}
	return session.run(argc, argv);
}
