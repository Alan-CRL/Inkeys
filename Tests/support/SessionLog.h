#pragma once

#if INKEYS_TESTING
#include <fstream>
#include <iterator>
#include <string>
#include "Artifacts.h"
#include "../../Inkeys/Inkeys/Log/Log.h"

// 把本用例的正常日志写进产物目录，供断言诊断内容。只用于独占进程（alone）的用例。
namespace Inkeys::Testing
{
	inline void StartSessionLog()
	{
		Inkeys::Log::SessionInfo info;
		info.rootPath = ArtifactDirectory().wstring() + L"\\";
		(void)Inkeys::Log::Start(info);
	}

	inline std::string StopSessionLog()
	{
		const std::filesystem::path directory = Inkeys::Log::Directory();
		Inkeys::Log::FlushAndStop();
		std::string text;
		std::error_code error;
		for (const auto& entry : std::filesystem::directory_iterator(directory, error))
		{
			std::ifstream file(entry.path(), std::ios::binary);
			text.append(std::istreambuf_iterator<char>(file), {});
		}
		return text;
	}
}
#endif
