#pragma once

#include <windows.h>

#include <cstdint>
#include <ctime>
#include <functional>
#include <string>

// 日志文件的命名、占用与清理规则。Inkeys 主日志与插件日志（Inkeys.Plugin.LogFile）共用，不持有任何状态。
namespace Inkeys::Log::Files
{
	struct FileName
	{
		std::int64_t time = 0; // 本地时间按秒编码的可比较键
		unsigned suffix = 0;
	};

	// 只匹配本规范命名：YYYY-MM-DDTHH-MM-SS(_N).log。
	bool ParseFileName(const std::wstring& name, FileName& parsed) noexcept;

	// 按给定的本地时间占用一个新文件名：CREATE_NEW 保证同一秒里多个进程也不会写同一文件，重名时依次加 _1、_2……。
	// 成功时返回打开的句柄（由调用方关闭）并写出完整路径；失败时返回 INVALID_HANDLE_VALUE，原因在 GetLastError。
	// 不标 noexcept：内部字符串分配可能失败。
	HANDLE ReserveFile(const std::wstring& directory, const std::tm& local, DWORD access, DWORD share, std::wstring& path);

	// 清理目录里符合本规范命名的文件：先删超过 days 天的，再从最旧的删到总量不超过 maxMegabytes；两者都以 0 表示不限。
	// currentFile（完整路径，可为空）计入总量但不删。删除失败（多为被占用）只通知 failed，不重试。
	void Clean(const std::wstring& directory, const std::wstring& currentFile, int days, int maxMegabytes,
		const std::function<void(const std::wstring& name, int error)>& failed = {});
}
