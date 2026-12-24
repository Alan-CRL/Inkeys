#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>

// 测试进程崩溃时先留住现场：把异常信息写进运行器指定的文件，然后停住等它取调用栈和转储。
// 只在测试构建里使用；没有设置 INKEYS_TEST_CRASH 时完全不生效。
namespace Inkeys::Testing
{
	inline wchar_t crashReportPath[MAX_PATH]{};

	inline void ReportCrash(const char* kind, unsigned long code, EXCEPTION_POINTERS* pointers) noexcept
	{
		// 堆可能已经损坏，这里只用栈内存和系统调用。
		static volatile LONG reported = 0;
		if (InterlockedExchange(&reported, 1) == 0)
		{
			char text[96];
			const int length = sprintf_s(text, "%s %08lX %lu %llX\n", kind, code, GetCurrentThreadId(),
				static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(pointers)));
			const HANDLE file = CreateFileW(crashReportPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
				CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file != INVALID_HANDLE_VALUE)
			{
				DWORD written = 0;
				if (length > 0) (void)WriteFile(file, text, static_cast<DWORD>(length), &written, nullptr);
				CloseHandle(file);
			}
		}
		// 运行器取完现场会结束本进程；它不在时最多等 30 秒，避免残留。
		Sleep(30000);
		TerminateProcess(GetCurrentProcess(), code ? code : 0xDEAD);
	}

	inline LONG WINAPI InkeysTestCrashFilter(EXCEPTION_POINTERS* pointers)
	{
		ReportCrash("exception", pointers->ExceptionRecord->ExceptionCode, pointers);
		return EXCEPTION_EXECUTE_HANDLER;
	}

	// abort、纯虚调用和 CRT 参数错误没有异常记录，就地构造一份。
	inline void InkeysTestCrashHere(const char* kind) noexcept
	{
		CONTEXT context{};
		RtlCaptureContext(&context);
		EXCEPTION_RECORD record{};
		record.ExceptionCode = 0xC0000420;
		EXCEPTION_POINTERS pointers{ &record, &context };
		ReportCrash(kind, record.ExceptionCode, &pointers);
	}

	inline void InstallCrashHook() noexcept
	{
		const DWORD length = GetEnvironmentVariableW(L"INKEYS_TEST_CRASH", crashReportPath, ARRAYSIZE(crashReportPath));
		if (!length || length >= ARRAYSIZE(crashReportPath)) return;
		// 用例自己启动的子进程有的会故意崩溃，不能继承这个设置。
		SetEnvironmentVariableW(L"INKEYS_TEST_CRASH", nullptr);
		SetUnhandledExceptionFilter(InkeysTestCrashFilter);
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
		(void)std::signal(SIGABRT, [](int) { InkeysTestCrashHere("abort"); });
		_set_purecall_handler([] { InkeysTestCrashHere("purecall"); });
		_set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t)
			{ InkeysTestCrashHere("invalid"); });
	}
}
