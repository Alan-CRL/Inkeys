// 插件自己的日志文件（Inkeys.Plugin.LogFile），以及它与主日志共用的命名和清理规则（Log.Files.h）。
#include "../support/Fixture.h"
#include "../../Inkeys/Inkeys/Log/Log.Files.h"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <thread>
#include <vector>

import Inkeys.Plugin.LogFile;

using namespace Inkeys::Testing;

namespace
{
	using namespace Inkeys::Plugin;
	namespace fs = std::filesystem;

	// 每个分段各用一个新目录，当作一个插件目录。
	fs::path NewDirectory(const wchar_t* name)
	{
		const fs::path directory = ArtifactDirectory() / name;
		std::error_code error;
		fs::remove_all(directory, error);
		fs::create_directories(directory);
		return directory;
	}

	std::string ReadAll(const fs::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(stream), {});
	}

	std::vector<std::string> Lines(const fs::path& file)
	{
		std::vector<std::string> lines;
		const std::string text = ReadAll(file);
		for (std::size_t begin = 0; begin < text.size();)
		{
			const std::size_t end = text.find("\r\n", begin);
			if (end == std::string::npos) { lines.push_back(text.substr(begin) + "<no newline>"); break; }
			lines.push_back(text.substr(begin, end - begin));
			begin = end + 2;
		}
		return lines;
	}

	std::vector<std::wstring> Names(const fs::path& directory)
	{
		std::vector<std::wstring> names;
		std::error_code error;
		for (const auto& item : fs::directory_iterator(directory, error)) names.push_back(item.path().filename().wstring());
		std::sort(names.begin(), names.end());
		return names;
	}

	std::string Utf8(const wchar_t* text)
	{
		const std::u8string utf8 = fs::path(text).u8string();
		return std::string(utf8.begin(), utf8.end());
	}

	void Touch(const fs::path& file, std::size_t size = 4)
	{
		std::ofstream(file, std::ios::binary) << std::string(size, 'x');
	}

	// 离现在若干天的合规文件名。
	std::wstring NameDaysAgo(int days)
	{
		const std::time_t time = std::time(nullptr) - static_cast<std::time_t>(days) * 24 * 60 * 60;
		std::tm local{};
		(void)localtime_s(&local, &time);
		wchar_t name[40]{};
		(void)std::wcsftime(name, std::size(name), L"%Y-%m-%dT%H-%M-%S.log", &local);
		return name;
	}

	bool Junction(const fs::path& link, const fs::path& target)
	{
		return _wsystem((L"mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul 2>&1").c_str()) == 0;
	}
}

TEST_CASE("plugin-log-create", "[pure][plugin][log]")
{
	SECTION("只查询不建立任何东西")
	{
		const fs::path root = NewDirectory(L"query");
		PluginLogFile log;
		log.Configure({ root, false, "plugin=test.log" });
		CHECK(log.State() == PluginLogState::Idle);
		CHECK(log.FilePath().empty());
		CHECK(log.Directory() == (root / L"Logs").wstring() + L"\\");
		log.Clean(7, 10);
		CHECK(Names(root).empty());
	}
	SECTION("主动建立只有文件头，重复建立不多出文件，之后写进同一个文件")
	{
		const fs::path root = NewDirectory(L"open");
		PluginLogFile log;
		log.Configure({ root, false, "plugin=test.log version=1.2.3" });
		SetLastError(1234);
		const auto opened = log.Open();
		CHECK(GetLastError() == 1234);
		CHECK((opened.error == ERROR_SUCCESS && opened.event == PluginLogEvent::Opened));
		CHECK(log.State() == PluginLogState::Writing);
		const fs::path file = log.FilePath();
		CHECK(Lines(file).size() == 4);
		CHECK(Lines(file)[2] == "plugin=test.log version=1.2.3");
		Inkeys::Log::Files::FileName parsed;
		CHECK(Inkeys::Log::Files::ParseFileName(file.filename().wstring(), parsed));
		const auto again = log.Open();
		CHECK((again.error == ERROR_SUCCESS && again.event == PluginLogEvent::None));
		CHECK(log.Write(1, L"第一行").event == PluginLogEvent::None);
		CHECK(log.FilePath() == file.wstring());
		CHECK(Names(root / L"Logs").size() == 1);
		CHECK(Lines(file).size() == 5);
	}
	SECTION("第一次写时建立，行格式、多行与截断")
	{
		const fs::path root = NewDirectory(L"write");
		PluginLogFile log;
		log.Configure({ root, false, "plugin=test.log" });
		SetLastError(1234);
		CHECK(log.Write(2, L"中文\r\n第二行\n").event == PluginLogEvent::Opened);
		CHECK(GetLastError() == 1234);
		(void)log.Write(3, L"");
		(void)log.Write(0, L"很长", true);
		const auto lines = Lines(log.FilePath());
		REQUIRE(lines.size() == 8);
		const std::string thread = "[T" + std::to_string(GetCurrentThreadId()) + "] ";
		CHECK(lines[4].ends_with("[WARN ]" + thread + Utf8(L"中文")));
		CHECK(lines[5].ends_with("[WARN ]" + thread + Utf8(L"第二行")));
		CHECK(lines[6].ends_with("[ERROR]" + thread));
		CHECK(lines[7].ends_with("[DEBUG]" + thread + Utf8(L"很长") + " ...[truncated]"));
		CHECK((lines[4][0] == '[' && lines[4][5] == '-' && lines[4][11] == ' ' && lines[4][20] == '.'));
	}
	SECTION("同一秒建立两份时加后缀")
	{
		const fs::path root = NewDirectory(L"suffix");
		std::tm local{};
		local.tm_year = 127; local.tm_mday = 1; local.tm_hour = 12;
		std::wstring first, second;
		for (std::wstring* path : { &first, &second })
		{
			const HANDLE file = Inkeys::Log::Files::ReserveFile(root.wstring(), local, GENERIC_WRITE, FILE_SHARE_READ, *path);
			REQUIRE(file != INVALID_HANDLE_VALUE);
			CloseHandle(file);
		}
		CHECK(Names(root) == std::vector<std::wstring>{ L"2027-01-01T12-00-00.log", L"2027-01-01T12-00-00_1.log" });
	}
	SECTION("写的同时别人能读，不能删")
	{
		const fs::path root = NewDirectory(L"share");
		PluginLogFile log;
		log.Configure({ root, false, "plugin=test.log" });
		(void)log.Write(1, L"abc");
		CHECK(ReadAll(log.FilePath()).find("abc") != std::string::npos);
		CHECK(!DeleteFileW(log.FilePath().c_str()));
	}
}

TEST_CASE("plugin-log-failure", "[pure][plugin][log]")
{
	SECTION("Logs 是目录联接时不写到外面")
	{
		const fs::path root = NewDirectory(L"linked"), outside = NewDirectory(L"linked-target");
		REQUIRE(Junction(root / L"Logs", outside));
		Touch(outside / NameDaysAgo(30));
		PluginLogFile log;
		log.Configure({ root, false, "plugin=test.log" });
		log.Clean(7, 0);
		const auto first = log.Write(1, L"abc");
		CHECK((first.error == ERROR_STOPPED_ON_SYMLINK && first.event == PluginLogEvent::Failed));
		const auto second = log.Write(1, L"abc");
		CHECK((second.error == ERROR_STOPPED_ON_SYMLINK && second.event == PluginLogEvent::None)); // 只报告一次
		CHECK(log.State() == PluginLogState::Unavailable);
		CHECK(log.FilePath().empty());
		CHECK(Names(outside).size() == 1);
		CHECK(PreparePluginLogDirectory(root, false) == ERROR_STOPPED_ON_SYMLINK);
	}
	SECTION("Logs 被同名文件占住")
	{
		const fs::path root = NewDirectory(L"occupied");
		Touch(root / L"Logs");
		PluginLogFile log;
		log.Configure({ root, false, "plugin=test.log" });
		CHECK(log.Open().event == PluginLogEvent::Failed);
		CHECK(ReadAll(root / L"Logs") == "xxxx");
	}
	SECTION("插件目录已经不在时不重新建出来；内置插件的目录按需建立")
	{
		const fs::path root = NewDirectory(L"missing");
		PluginLogFile log;
		log.Configure({ root / L"gone", false, "plugin=test.log" });
		CHECK(log.Open().event == PluginLogEvent::Failed);
		CHECK(Names(root).empty());
		PluginLogFile builtin;
		builtin.Configure({ root / L"builtin", true, "plugin=test.log" });
		CHECK(builtin.Open().event == PluginLogEvent::Opened);
		const fs::path target = NewDirectory(L"missing-target");
		REQUIRE(Junction(root / L"joined", target));
		CHECK(PreparePluginLogDirectory(root / L"joined", true) == ERROR_STOPPED_ON_SYMLINK);
		CHECK(Names(target).empty());
	}
	SECTION("到达大小上限后注明并停止")
	{
		const fs::path root = NewDirectory(L"full");
		PluginLogFile log;
		log.Configure({ root, false, "plugin=test.log", 1024 * 1024 });
		const std::wstring line(4096, L'a');
		int full = 0;
		for (int index = 0; index < 400; ++index) full += log.Write(1, line).event == PluginLogEvent::Full;
		CHECK(full == 1);
		CHECK(log.State() == PluginLogState::Full);
		CHECK(!log.FilePath().empty());
		CHECK(fs::file_size(log.FilePath()) <= 1024 * 1024);
		CHECK(Lines(log.FilePath()).back().find(Utf8(L"1 MB 上限")) != std::string::npos);
	}
}

TEST_CASE("plugin-log-threads", "[pure][plugin][log]")
{
	const fs::path root = NewDirectory(L"threads");
	PluginLogFile log;
	log.Configure({ root, false, "plugin=test.log" });
	constexpr int Threads = 8, PerThread = 500;
	std::vector<std::thread> threads;
	for (int thread = 0; thread < Threads; ++thread)
		threads.emplace_back([&log, thread]
		{
			for (int index = 0; index < PerThread; ++index)
				(void)log.Write(1, L"<" + std::to_wstring(thread) + L"/" + std::to_wstring(index) + L">");
		});
	for (auto& thread : threads) thread.join();
	CHECK(Names(root / L"Logs").size() == 1);
	const auto lines = Lines(log.FilePath());
	REQUIRE(lines.size() == 4 + Threads * PerThread);
	std::set<std::string> bodies;
	bool shaped = true, ordered = true;
	for (std::size_t index = 4; index < lines.size(); ++index)
	{
		const std::string& line = lines[index];
		const auto body = line.find('<');
		shaped = shaped && line.front() == '[' && line.back() == '>' && body != std::string::npos && line.rfind('<') == body;
		if (body != std::string::npos) bodies.insert(line.substr(body));
		if (index > 4) ordered = ordered && lines[index - 1].substr(0, 25) <= line.substr(0, 25);
	}
	CHECK(shaped);
	CHECK(ordered);
	CHECK(bodies.size() == static_cast<std::size_t>(Threads * PerThread));
}

TEST_CASE("log-file-cleaning", "[pure][log]")
{
	using Inkeys::Log::Files::Clean;
	using Inkeys::Log::Files::FileName;
	using Inkeys::Log::Files::ParseFileName;
	SECTION("只认规定的文件名")
	{
		FileName parsed;
		CHECK((ParseFileName(L"2027-01-01T12-00-00.log", parsed) && parsed.suffix == 0));
		CHECK((ParseFileName(L"2027-01-01T12-00-00_12.log", parsed) && parsed.suffix == 12));
		for (const wchar_t* name : { L"", L"a.log", L"2027-01-01.log", L"2027-13-01T12-00-00.log", L"2027-01-01T12-00-00_.log",
			L"2027-01-01T12-00-00x.log", L"2027-01-01T12-00-00.txt", L"2027-01-01 12-00-00.log" })
			CHECK(!ParseFileName(name, parsed));
	}
	SECTION("超期的删掉，当前文件与无关文件不动")
	{
		const fs::path root = NewDirectory(L"expired");
		const std::wstring old = NameDaysAgo(8), current = NameDaysAgo(9), recent = NameDaysAgo(6);
		for (const std::wstring& name : { old, current, recent, std::wstring(L"notes.txt"), std::wstring(L"old.log") }) Touch(root / name);
		Clean(root.wstring(), (root / current).wstring(), 7, 0);
		CHECK(!fs::exists(root / old));
		for (const std::wstring& name : { current, recent, std::wstring(L"notes.txt"), std::wstring(L"old.log") }) CHECK(fs::exists(root / name));
		Clean(root.wstring(), L"", 0, 0); // 两项都不限
		CHECK(fs::exists(root / current));
	}
	SECTION("超量时从最旧的删起，当前文件计入总量")
	{
		const fs::path root = NewDirectory(L"oversize");
		const std::wstring names[] = { NameDaysAgo(4), NameDaysAgo(3), NameDaysAgo(2), NameDaysAgo(1) };
		for (const auto& name : names) Touch(root / name, 400 * 1024);
		Clean(root.wstring(), (root / names[0]).wstring(), 0, 1);
		CHECK(fs::exists(root / names[0]));
		CHECK(!fs::exists(root / names[1]));
		CHECK(!fs::exists(root / names[2]));
		CHECK(fs::exists(root / names[3]));
	}
	SECTION("被占用的删不掉时只通知")
	{
		const fs::path root = NewDirectory(L"busy");
		const std::wstring name = NameDaysAgo(30);
		Touch(root / name);
		const HANDLE held = CreateFileW((root / name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
		REQUIRE(held != INVALID_HANDLE_VALUE);
		std::wstring failed;
		Clean(root.wstring(), L"", 7, 0, [&](const std::wstring& item, int) { failed = item; });
		CloseHandle(held);
		CHECK(failed == name);
		CHECK(fs::exists(root / name));
	}
}
