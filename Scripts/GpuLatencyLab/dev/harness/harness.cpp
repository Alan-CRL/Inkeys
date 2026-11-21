// LatencyDiag 离线验证夹具：直接包含诊断工具源码，单独调用其中的环境采集、日志解析、帧统计与打包函数，
// 不启动 Inkeys、不注入输入。
#define wmain LatencyDiagMain
#include "../../../LatencyDiag/LatencyDiag.cpp"
#undef wmain

int wmain(int argc, wchar_t** argv)
{
	SetConsoleOutputCP(CP_UTF8);
	for (int i = 1; i < argc; ++i)
	{
		const std::wstring key = argv[i];
		if (key == L"--env")
		{
			EnvReport env;
			std::wstring vm;
			CollectEnvironment(env, QueryOs(), vm);
			Out(env.text);
			Out(L"virtualMachine-out=" + vm);
		}
		else if (key == L"--log" && i + 1 < argc)
		{
			const InkeysLogInfo info = ParseInkeysLog(argv[++i]);
			Out(L"threshold=" + info.threshold + L" | device=" + info.device + L" | present=" + info.presentMode + L" | input=" + info.input);
		}
		else if (key == L"--find-log" && i + 2 < argc)
		{
			const std::wstring dir = argv[++i];
			const DWORD pid = static_cast<DWORD>(_wtoi(argv[++i]));
			Out(L"found=" + FindSessionLog(dir, pid));
		}
		else if (key == L"--frames" && i + 3 < argc)
		{
			const std::wstring path = argv[++i];
			const double a = _wtof(argv[++i]), b = _wtof(argv[++i]);
			Out(StressStats(path, a, b));
		}
		else if (key == L"--status" && i + 1 < argc)
		{
			for (const auto& [k, v] : ReadKeyValues(argv[++i])) Out(k + L" => " + v);
		}
		else if (key == L"--zip" && i + 1 < argc)
		{
			PackageOutput(argv[++i]);
		}
		else if (key == L"--rawzip" && i + 1 < argc)
		{
			const std::wstring dir = argv[++i];
			Out(Format(L"RunZip=%d", RunZip(dir, dir + L".zip", Join(dir, L"zip-log.txt"))));
		}
		else if (key == L"--wprhelper" && i + 2 < argc)
		{
			// 非提权启动同一助手：begin 模式应因非管理员 wpr -start 失败而写 failed 旗标；stop 模式应直接退出。
			const std::wstring dir = argv[++i], mode = argv[++i];
			const std::wstring params = L"-NoP -NonI -W Hidden -E " +
				Base64Utf16(WprHelperScript(dir, GetCurrentProcessId()));
			Out(Format(L"paramsLen=%zu", params.size()));
			SHELLEXECUTEINFOW e{ sizeof(e) };
			e.fMask = SEE_MASK_NOCLOSEPROCESS; e.lpVerb = L"open"; e.lpFile = L"powershell.exe"; e.lpParameters = params.c_str(); e.nShow = SW_HIDE;
			if (!ShellExecuteExW(&e)) { Out(L"launch failed"); continue; }
			Sleep(1500);
			if (mode == L"begin") std::ofstream(Join(dir, L"wpr-begin.flag").c_str()) << "b";
			else if (mode == L"stop") std::ofstream(Join(dir, L"wpr-stop.flag").c_str()) << "s";
			else if (mode == L"parent") { CloseHandle(e.hProcess); return 0; }
			const DWORD wait = WaitForSingleObject(e.hProcess, 60000);
			DWORD code = 0;
			GetExitCodeProcess(e.hProcess, &code);
			Out(Format(L"wait=%lu exit=%lu", wait, code));
			CloseHandle(e.hProcess);
		}
		else if (key == L"--pct")
		{
			std::vector<double> v;
			for (int n = 1; n <= 20; ++n) v.push_back(n);
			Out(Format(L"p50=%.0f p90=%.0f p100=%.0f n1p50=%.0f", Percentile(v, 0.5), Percentile(v, 0.9), Percentile(v, 1.0),
				Percentile(std::vector<double>{ 7.0 }, 0.5)));
		}
	}
	return 0;
}
