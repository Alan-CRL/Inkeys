#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <filesystem>
#include <string>

namespace Inkeys::Testing
{
	// 本用例唯一的产物目录：截图、报告、临时配置都写在这里，同一用例同时跑两份也不会互相覆盖。
	inline std::filesystem::path ArtifactDirectory()
	{
		wchar_t value[1024]{};
		const DWORD length = GetEnvironmentVariableW(L"INKEYS_TEST_ARTIFACTS", value, ARRAYSIZE(value));
		// 直接双击或在 VS 里运行时没有运行器，退回程序旁的固定目录。
		wchar_t module[1024]{};
		(void)GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
		const auto directory = length && length < ARRAYSIZE(value) ? std::filesystem::path(value)
			: std::filesystem::path(module).parent_path() / L"TestArtifacts";
		std::error_code error;
		std::filesystem::create_directories(directory, error);
		return directory;
	}
}
