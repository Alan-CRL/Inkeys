module;

#include "../Log/Log.Files.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

module Inkeys.Plugin.LogFile;

import Inkeys.Plugin.Catalog;

namespace Inkeys::Plugin
{
	namespace
	{
		namespace fs = std::filesystem;

		// 插件常在系统调用失败之后先写日志、再取错误码。
		struct LastErrorGuard
		{
			DWORD saved = GetLastError();
			~LastErrorGuard() { SetLastError(saved); }
		};

		std::string ToUtf8(std::wstring_view text)
		{
			if (text.empty()) return {};
			const int length = static_cast<int>((std::min)(text.size(), static_cast<std::size_t>(INT_MAX / 4)));
			const int required = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
			if (required <= 0) return {};
			std::string result(static_cast<std::size_t>(required), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), required, nullptr, nullptr);
			return result;
		}

		DWORD ErrorCode(const std::error_code& error) noexcept
		{
			return error.value() ? static_cast<DWORD>(error.value()) : ERROR_GEN_FAILURE;
		}

		bool IsLink(fs::file_type type) noexcept
		{
			return type == fs::file_type::symlink || type == fs::file_type::junction;
		}

		// 行首，格式与主日志相同，只少模块名（整份文件都属于同一个插件）。
		std::string LinePrefix(std::uint32_t level)
		{
			constexpr const char* Names[] = { "DEBUG", "INFO ", "WARN ", "ERROR" };
			SYSTEMTIME now{};
			GetLocalTime(&now);
			char text[80]{};
			std::snprintf(text, sizeof(text), "[%04u-%02u-%02u %02u:%02u:%02u.%03u][%s][T%lu] ", now.wYear, now.wMonth, now.wDay,
				now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, Names[(std::min)(level, 3u)], GetCurrentThreadId());
			return text;
		}
	}

	DWORD PreparePluginLogDirectory(const fs::path& pluginDirectory, bool createPluginDirectory)
	{
		std::error_code error;
		if (createPluginDirectory)
		{
			if (IsLink(fs::symlink_status(pluginDirectory, error).type())) return ERROR_STOPPED_ON_SYMLINK;
			fs::create_directories(pluginDirectory, error);
			if (error) return ErrorCode(error);
		}
		switch (CheckContainedPath(pluginDirectory, LogDirectoryName, fs::file_type::directory, true))
		{
		case ContainedPath::Ok: break;
		case ContainedPath::ReparsePoint: return ERROR_STOPPED_ON_SYMLINK;
		default: return ERROR_DIRECTORY; // 同名的文件，或读不出属性
		}
		// 只建这一级：插件目录已经被删掉时不把它重新建出来。
		fs::create_directory(pluginDirectory / LogDirectoryName, error);
		return error ? ErrorCode(error) : ERROR_SUCCESS;
	}

	PluginLogFile::~PluginLogFile()
	{
		Close();
	}

	void PluginLogFile::Close()
	{
		std::scoped_lock lock(mutex_);
		if (file_ == INVALID_HANDLE_VALUE) return;
		CloseHandle(file_);
		file_ = INVALID_HANDLE_VALUE;
		if (state_ == PluginLogState::Writing) { state_ = PluginLogState::Unavailable; error_ = ERROR_INVALID_HANDLE; }
	}

	void PluginLogFile::Configure(PluginLogOptions options)
	{
		std::scoped_lock lock(mutex_);
		options_ = std::move(options);
	}

	DWORD PluginLogFile::AppendLocked(std::string_view bytes) noexcept
	{
		// 整块一次写入；句柄只有追加权限，写到一半的情况只会出现在磁盘已满等错误里。
		DWORD done = 0;
		if (!WriteFile(file_, bytes.data(), static_cast<DWORD>(bytes.size()), &done, nullptr)) return GetLastError();
		written_ += done;
		return done == bytes.size() ? ERROR_SUCCESS : ERROR_DISK_FULL;
	}

	PluginLogResult PluginLogFile::OpenLocked()
	{
		if (state_ == PluginLogState::Unavailable) return { error_, PluginLogEvent::None };
		if (state_ != PluginLogState::Idle) return {};
		const auto fail = [this](DWORD error) -> PluginLogResult
		{
			state_ = PluginLogState::Unavailable;
			error_ = error ? error : ERROR_GEN_FAILURE;
			if (file_ != INVALID_HANDLE_VALUE) { CloseHandle(file_); file_ = INVALID_HANDLE_VALUE; }
			return { error_, PluginLogEvent::Failed };
		};
		if (const DWORD error = PreparePluginLogDirectory(options_.pluginDirectory, options_.createPluginDirectory)) return fail(error);
		const std::time_t now = std::time(nullptr);
		std::tm local{};
		if (localtime_s(&local, &now) != 0) return fail(ERROR_INVALID_TIME);
		// 文件头先拼好：之后不再有会抛异常的步骤，不会留下打开了却没登记的句柄。
		char time[48]{};
		std::snprintf(time, sizeof(time), "time=%04d-%02d-%02dT%02d:%02d:%02d\r\n", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
			local.tm_hour, local.tm_min, local.tm_sec);
		const std::string header = std::string("==== Inkeys plugin log ====\r\n") + time + options_.header
			+ "\r\n===========================\r\n";
		// 不共享删除：同一程序目录同时运行的另一个实例清理旧日志时，删不掉正在写的这一份。
		file_ = Inkeys::Log::Files::ReserveFile((options_.pluginDirectory / LogDirectoryName).wstring(), local,
			FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, path_);
		if (file_ == INVALID_HANDLE_VALUE) return fail(GetLastError());
		if (const DWORD error = AppendLocked(header)) return fail(error);
		state_ = PluginLogState::Writing;
		return { ERROR_SUCCESS, PluginLogEvent::Opened };
	}

	PluginLogResult PluginLogFile::Open()
	{
		const LastErrorGuard lastError;
		std::scoped_lock lock(mutex_);
		return OpenLocked();
	}

	PluginLogResult PluginLogFile::Write(std::uint32_t level, std::wstring_view text, bool truncated)
	{
		const LastErrorGuard lastError;
		const std::string utf8 = ToUtf8(text);
		std::scoped_lock lock(mutex_);
		PluginLogResult result = OpenLocked();
		if (result.error || state_ != PluginLogState::Writing) return result;

		// 时间在锁内取，文件里各行的时间不会倒退。
		const std::string prefix = LinePrefix(level);
		std::string block;
		std::string_view rest = utf8;
		for (;;)
		{
			const std::size_t newline = rest.find('\n');
			std::string_view line = rest.substr(0, newline);
			if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
			if (newline != std::string_view::npos) rest.remove_prefix(newline + 1);
			// 末尾的换行不再产生空行。
			const bool last = newline == std::string_view::npos || rest.empty();
			block.append(prefix).append(line);
			if (last && truncated) block += " ...[truncated]";
			block += "\r\n";
			if (last) break;
		}

		// 给“已达上限”的说明留出位置，写上它之后文件也不超过上限。
		constexpr std::uint64_t FullNoteReserve = 256;
		bool full = false;
		if (written_ + block.size() + FullNoteReserve > options_.maxBytes)
		{
			full = true;
			block = LinePrefix(2) + "日志文件已达到 " + std::to_string(options_.maxBytes / (1024 * 1024)) + " MB 上限，本次运行不再写入\r\n";
		}
		if (const DWORD error = AppendLocked(block))
		{
			// 写不进去（例如磁盘已满）就停用，不让插件的每一行都再试一次。
			state_ = PluginLogState::Unavailable;
			error_ = error;
			return { error, PluginLogEvent::Failed };
		}
		if (full)
		{
			state_ = PluginLogState::Full;
			result.event = PluginLogEvent::Full;
		}
		return result;
	}

	void PluginLogFile::Clean(int days, int maxMegabytes)
	{
		const LastErrorGuard lastError;
		if (days <= 0 && maxMegabytes <= 0) return;
		fs::path pluginDirectory;
		bool ownedDirectory = false;
		std::wstring current;
		{
			std::scoped_lock lock(mutex_);
			pluginDirectory = options_.pluginDirectory;
			ownedDirectory = options_.createPluginDirectory;
			current = path_;
		}
		std::error_code error;
		if (ownedDirectory && IsLink(fs::symlink_status(pluginDirectory, error).type())) return;
		if (CheckContainedPath(pluginDirectory, LogDirectoryName, fs::file_type::directory) != ContainedPath::Ok) return;
		// 遍历时不持锁。这期间刚建立的文件是最新的一份，又没有共享删除，不会被删掉。
		Inkeys::Log::Files::Clean((pluginDirectory / LogDirectoryName).wstring(), current, days, maxMegabytes);
	}

	PluginLogState PluginLogFile::State() const
	{
		std::scoped_lock lock(mutex_);
		return state_;
	}

	std::wstring PluginLogFile::FilePath() const
	{
		std::scoped_lock lock(mutex_);
		return path_;
	}

	std::wstring PluginLogFile::Directory() const
	{
		std::scoped_lock lock(mutex_);
		return (options_.pluginDirectory / LogDirectoryName).wstring() + L"\\";
	}
}
