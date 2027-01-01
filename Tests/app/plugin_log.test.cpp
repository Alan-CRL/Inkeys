// 插件日志服务（inkeys.log）的完整链路：真实的插件运行时，插件用宿主内置插件的入口形式直接写在这里。
// 文件本身的规则见 platform/plugin-log-*。
#include <windows.h>

#include "../../Inkeys/Inkeys/Plugin/abi.h"
#include "../support/Fixture.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

import Inkeys.Plugin.Builtin;
import Inkeys.Plugin.Runtime;

using namespace Inkeys::Testing;

namespace
{
	using namespace Inkeys::Plugin;
	namespace fs = std::filesystem;

	std::mutex hostLinesMutex;
	std::vector<std::wstring> hostLines;
	void HostLog(LogLevel, std::wstring_view text) noexcept
	{
		std::scoped_lock lock(hostLinesMutex);
		hostLines.emplace_back(text);
	}
	std::size_t HostCount(std::wstring_view fragment)
	{
		std::scoped_lock lock(hostLinesMutex);
		return std::count_if(hostLines.begin(), hostLines.end(), [&](const std::wstring& line) { return line.find(fragment) != std::wstring::npos; });
	}
	std::atomic<int> minimumLevel{ 1 };
	bool LogEnabled(LogLevel level) noexcept { return static_cast<int>(level) >= minimumLevel.load(); }
	LogRetention Retention() noexcept { return { 7, 0 }; }

	// 每次都失败的回调。
	class FailingCallback final : public IInkeysCallback
	{
	public:
		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** object) override { *object = nullptr; return E_NOINTERFACE; }
		ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
		ULONG STDMETHODCALLTYPE Release() override { return 1; }
		HRESULT STDMETHODCALLTYPE Invoke() override { ++calls; return E_FAIL; }
		std::atomic<int> calls{ 0 };
	};
	FailingCallback failing;

	class TestPlugin final : public IInkeysPlugin
	{
	public:
		HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override
		{
			if (!object) return E_POINTER;
			*object = IsEqualIID(iid, __uuidof(IUnknown)) || IsEqualIID(iid, __uuidof(IInkeysPlugin)) ? this : nullptr;
			return *object ? S_OK : E_NOINTERFACE;
		}
		ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
		ULONG STDMETHODCALLTYPE Release() override { return 1; }
		HRESULT STDMETHODCALLTYPE OnStage(std::uint32_t) override { return S_OK; }
		HRESULT STDMETHODCALLTYPE OnShutdown(std::uint32_t) override { return S_OK; }
		HRESULT Create(IInkeysHost* source, IInkeysPlugin** plugin) { host = source; *plugin = this; return S_OK; }
		template <typename T> T* Service(const wchar_t* name, std::uint32_t version)
		{
			T* service = nullptr;
			return SUCCEEDED(host->QueryService(name, version, __uuidof(T), reinterpret_cast<void**>(&service))) ? service : nullptr;
		}
		IInkeysHost* host = nullptr;
	};
	TestPlugin writer, legacy, quiet;
	void __cdecl AbiVersion(InkeysPluginAbiVersion* version)
	{
		version->major = INKEYS_PLUGIN_ABI_MAJOR;
		version->minor = INKEYS_PLUGIN_ABI_MINOR;
		version->patch = INKEYS_PLUGIN_ABI_PATCH;
	}
	HRESULT __cdecl CreateWriter(IInkeysHost* host, IInkeysPlugin** plugin) { return writer.Create(host, plugin); }
	HRESULT __cdecl CreateLegacy(IInkeysHost* host, IInkeysPlugin** plugin) { return legacy.Create(host, plugin); }
	HRESULT __cdecl CreateQuiet(IInkeysHost* host, IInkeysPlugin** plugin) { return quiet.Create(host, plugin); }
	const BuiltinPlugin writerEntry{ "test.log.writer", nullptr, {}, AbiVersion, CreateWriter };
	const BuiltinPlugin legacyEntry{ "test.log.legacy", nullptr, {}, AbiVersion, CreateLegacy };
	const BuiltinPlugin quietEntry{ "test.log.quiet", nullptr, {}, AbiVersion, CreateQuiet };

	std::string ReadAll(const fs::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(stream), {});
	}
	std::wstring Take(IInkeysString* value)
	{
		if (!value) return {};
		std::wstring text(value->Data(), value->Length());
		value->Release();
		return text;
	}
}

// 运行时在一个进程里只能启动、停止一次，所以写成一条流程并独占进程。
TEST_CASE("plugin-log-service", "[pure][app][plugin][log][alone]")
{
	RuntimeOptions options;
	options.root = ArtifactDirectory() / L"plugins";
	options.hostVersionString = L"3.1.0-test";
	options.log = HostLog;
	options.logEnabled = LogEnabled;
	options.logRetention = Retention;
	std::vector<LoadRequest> requests(3);
	requests[0].id = "test.log.writer"; requests[0].builtin = &writerEntry; requests[0].version = "1.2.3";
	requests[1].id = "test.log.legacy"; requests[1].builtin = &legacyEntry;
	requests[2].id = "test.log.quiet"; requests[2].builtin = &quietEntry;
	for (auto& request : requests) request.directory = options.root / request.id;
	// 上次运行留下的旧日志：从没写过日志的插件加载后也会清理。
	const fs::path expired = requests[2].directory / L"Logs" / L"2020-01-01T00-00-00.log";
	fs::create_directories(expired.parent_path());
	std::ofstream(expired) << "old";
	StartRuntime(options, requests);
	for (const auto& status : RuntimeSnapshot()) REQUIRE(status.state == RunState::Loaded);

	Step("取得服务与查询都不建立文件");
	auto* const log = writer.Service<IInkeysLog2>(INKEYS_SERVICE_LOG, INKEYS_SERVICE_LOG_VERSION_2);
	auto* const first = legacy.Service<IInkeysLog>(INKEYS_SERVICE_LOG, INKEYS_SERVICE_LOG_VERSION);
	REQUIRE(log);
	REQUIRE(first);
	CHECK(!writer.Service<IInkeysPaths>(INKEYS_SERVICE_PATHS, 2)); // 其他服务没有第 2 版
	CHECK(!writer.Service<IInkeysLog2>(INKEYS_SERVICE_LOG, 3));
	{
		IInkeysLog* base = nullptr;
		CHECK(log->QueryInterface(__uuidof(IInkeysLog), reinterpret_cast<void**>(&base)) == S_OK);
		CHECK(base == log);
	}
	std::uint32_t state = 99;
	IInkeysString* text = reinterpret_cast<IInkeysString*>(1);
	CHECK((log->GetState(&state) == S_OK && state == INKEYS_LOG_STATE_IDLE));
	CHECK((log->GetFilePath(&text) == S_FALSE && text == nullptr));
	CHECK(log->GetDirectory(&text) == S_OK);
	CHECK(Take(text) == (requests[0].directory / L"Logs").wstring() + L"\\");
	CHECK(log->GetState(nullptr) == E_POINTER);
	CHECK(log->GetFilePath(nullptr) == E_POINTER);
	CHECK(log->GetDirectory(nullptr) == E_POINTER);
	CHECK(log->Write(1, nullptr) == E_POINTER);
	CHECK(log->Write(4, L"x") == E_INVALIDARG);
	CHECK(log->Write(INKEYS_LOG_DEBUG, L"低于等级") == S_OK);
	CHECK(!fs::exists(requests[0].directory / L"Logs"));

	Step("主动建立不受等级影响");
	minimumLevel = 4;
	CHECK(log->Open() == S_OK);
	CHECK(log->Open() == S_OK);
	CHECK(log->Write(INKEYS_LOG_ERROR, L"日志已关闭") == S_OK);
	CHECK((log->GetState(&state) == S_OK && state == INKEYS_LOG_STATE_WRITING));
	REQUIRE(log->GetFilePath(&text) == S_OK);
	const fs::path file = Take(text);
	const std::string header = ReadAll(file);
	CHECK(header.find("plugin=test.log.writer version=1.2.3") != std::string::npos);
	CHECK(header.find("host=3.1.0-test") != std::string::npos);
	CHECK(header.ends_with("===========================\r\n"));
	CHECK(HostCount(file.wstring()) == 1);

	Step("写进自己的文件，宿主日志里没有");
	minimumLevel = 1;
	CHECK(log->Write(INKEYS_LOG_INFO, L"plugin-line-one") == S_OK);
	const std::wstring longLine(16001, L'z');
	CHECK(log->Write(INKEYS_LOG_INFO, longLine.c_str()) == S_OK);
	const std::string content = ReadAll(file);
	CHECK(content.find("plugin-line-one") != std::string::npos);
	CHECK(content.find(std::string(16000, 'z') + " ...[truncated]") != std::string::npos);
	CHECK(content.find(std::string(16001, 'z')) == std::string::npos);
	CHECK(HostCount(L"plugin-line-one") == 0);

	Step("第 1 版接口同样写进插件目录");
	CHECK(first->Write(INKEYS_LOG_WARN, L"legacy-line") == S_OK);
	std::vector<fs::path> legacyFiles;
	for (const auto& item : fs::directory_iterator(requests[1].directory / L"Logs")) legacyFiles.push_back(item.path());
	REQUIRE(legacyFiles.size() == 1);
	CHECK(ReadAll(legacyFiles[0]).find("legacy-line") != std::string::npos);
	CHECK(HostCount(L"legacy-line") == 0);

	Step("不写日志的插件没有文件，旧日志被清理");
	CHECK(WaitUntil("旧日志被清理", [&] { return !fs::exists(expired); }));
	CHECK(fs::is_empty(expired.parent_path()));

	Step("回调返回失败由宿主记录，并限制频率");
	auto* const tasks = quiet.Service<IInkeysTasks>(INKEYS_SERVICE_TASKS, INKEYS_SERVICE_TASKS_VERSION);
	REQUIRE(tasks);
	std::uint64_t timer = 0;
	REQUIRE(tasks->SetTimer(10, INKEYS_TIMER_REPEAT, &failing, &timer) == S_OK);
	CHECK(WaitUntil("定时器多次触发", [] { return failing.calls.load() >= 10; }));
	CHECK(tasks->CancelTimer(timer) == S_OK);
	CHECK(HostCount(L"test.log.quiet 的定时器回调返回失败，错误码 0x80004005") == 1);
	CHECK(fs::is_empty(expired.parent_path())); // 宿主的记录不进插件日志
	for (const auto& status : RuntimeSnapshot()) CHECK(status.state == RunState::Loaded);

	Step("停止之后拒绝");
	ShutdownRuntime(3000);
	CHECK(log->Write(INKEYS_LOG_INFO, L"late") == E_ABORT);
	CHECK(log->Open() == E_ABORT);
	CHECK(log->GetState(&state) == E_ABORT);
	CHECK(log->GetFilePath(&text) == E_ABORT);
	CHECK(log->GetDirectory(&text) == E_ABORT);
	CHECK(ReadAll(file).find("late") == std::string::npos);
}
