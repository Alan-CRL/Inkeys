#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.HiddenWindowTest.h"
#include "../../Inkeys/Launch/IdtLaunchState.h"
#include "../../Inkeys/Launch/IdtSingleInstance.h"
#include "../../Inkeys/Launch/IdtCommandPipe.h"
#include "../support/Record.h"

import Inkeys.Net.Update;
import Inkeys.Plugin.Runtime;

// 需要真实子进程的自检：测试程序启动自己，由下面的入口接手，等同于原先主程序的内部参数。
namespace
{
	bool RunChild(int& result)
	{
		int count = 0;
		LPWSTR* raw = CommandLineToArgvW(GetCommandLineW(), &count);
		const std::wstring mode = raw && count > 1 ? raw[1] : L"";
		if (raw) LocalFree(raw);
		using namespace Inkeys::Drawing::Draw3;
		if (mode == L"--draw3-disabled-recovery-crash-child-test") result = RunDisabledRecoveryCrashChildTest(true);
		else if (mode == L"--draw3-disabled-recovery-restart-child-test") result = RunDisabledRecoveryCrashChildTest(false);
		else if (mode == L"--draw3-whiteboard-reopen-child-test") result = RunWhiteboardReopenChildTest();
		else return Inkeys::Launch::CommandPipe::TryRunTests(result) || Inkeys::Launch::TryRunTests(result);
		return true;
	}
}

INKEYS_CHILD(RunChild);
INKEYS_SUITE("single-instance", "[window][launch][alone]", [] { return Inkeys::Testing::RunSelf(L"--single-instance-tests"); });
INKEYS_SUITE("whiteboard-command", "[window][launch][whiteboard][alone]", [] { return Inkeys::Testing::RunSelf(L"--whiteboard-command-tests"); });

// 用指定文件核对更新指令的边界解析：app.exe --tool update-json <文件> valid|invalid。
INKEYS_TOOL("update-json", [](int argc, char** argv)
	{ return argc < 2 ? 2 : RunStagedUpdateJsonBoundaryProbe(std::filesystem::path(argv[0]).c_str(), std::string_view(argv[1]) == "valid"); });
// 从给定目录加载一个插件，走完加载、阶段回调、定时器与限时退出：app.exe --tool plugin <插件目录>。
INKEYS_TOOL("plugin", [](int argc, char** argv) { return argc < 1 ? 2 : Inkeys::Plugin::RunRuntimeSelfTest(std::filesystem::path(argv[0]).wstring()); });
