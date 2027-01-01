module;

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

export module Inkeys.Plugin.LogFile;

// 插件自己的日志文件：<插件目录>\Logs\<建立时间>.log，每次运行最多一个，命名与 Inkeys 主日志相同。
// 由插件的线程直接写文件，不经过主日志的缓冲与写线程：进程崩溃时已写的行仍在文件里，慢磁盘也只拖慢插件自己。
// 不写主日志：需要宿主记录的情况经返回值交给调用方。
export namespace Inkeys::Plugin
{
	inline constexpr wchar_t LogDirectoryName[] = L"Logs";
	inline constexpr std::uint64_t MaxPluginLogBytes = 32ull * 1024 * 1024;

	// 数值与 abi.h 的 INKEYS_LOG_STATE_* 相同。
	enum class PluginLogState : std::uint32_t
	{
		Idle = 0,        // 还没建立文件
		Writing = 1,     // 已建立，正在写
		Unavailable = 2, // 建立或写入失败，本次运行不再尝试
		Full = 3,        // 已达大小上限，本次运行不再写入
	};

	// 宿主应当记进主日志的事，每种在一次运行里最多出现一次。
	enum class PluginLogEvent : std::uint8_t { None, Opened, Failed, Full };

	struct PluginLogResult
	{
		DWORD error = ERROR_SUCCESS; // Win32 错误码；Logs 或插件目录是符号链接、目录联接时为 ERROR_STOPPED_ON_SYMLINK
		PluginLogEvent event = PluginLogEvent::None;
	};

	struct PluginLogOptions
	{
		std::filesystem::path pluginDirectory;
		// 内置插件的目录按需才建：为真时插件目录不存在就一并建立，并要求它本身不是符号链接或目录联接。
		bool createPluginDirectory = false;
		std::string header;                          // 文件头正文（UTF-8，可多行），写在开头的时间行之后
		std::uint64_t maxBytes = MaxPluginLogBytes;
	};

	// 确认插件目录下的 Logs 可以安全使用，不存在就建立。返回 Win32 错误码。
	[[nodiscard]] DWORD PreparePluginLogDirectory(const std::filesystem::path& pluginDirectory, bool createPluginDirectory);

	// 可在任意线程并发调用。可能抛出内存不足；调用线程的 LastError 保持不变。
	class PluginLogFile
	{
	public:
		PluginLogFile() = default;
		~PluginLogFile();
		PluginLogFile(const PluginLogFile&) = delete;
		PluginLogFile& operator=(const PluginLogFile&) = delete;

		void Configure(PluginLogOptions options); // 使用之前调用一次

		// 建立文件，只写文件头。已建立时什么也不做。
		PluginLogResult Open();
		// 写一条；还没有文件时先建立。level 取 0 到 3（调试、信息、警告、错误）。多行内容逐行带行首。
		PluginLogResult Write(std::uint32_t level, std::wstring_view text, bool truncated = false);
		// 按主日志的规则清理旧文件，当前文件不删。Logs 不存在或不安全时什么也不做。
		void Clean(int days, int maxMegabytes);

		// 关闭文件，之后不再写入。只供自检在结束时清掉自己的文件；正常运行时文件一直开到进程结束。
		void Close();

		[[nodiscard]] PluginLogState State() const;
		[[nodiscard]] std::wstring FilePath() const;  // 还没建立时为空
		[[nodiscard]] std::wstring Directory() const; // 末尾带反斜杠；不检查是否存在

	private:
		PluginLogResult OpenLocked();
		DWORD AppendLocked(std::string_view bytes) noexcept;

		PluginLogOptions options_;
		mutable std::mutex mutex_; // 保护以下各项，也保证各行不会混在一起
		PluginLogState state_ = PluginLogState::Idle;
		DWORD error_ = ERROR_SUCCESS;
		HANDLE file_ = INVALID_HANDLE_VALUE;
		std::uint64_t written_ = 0;
		std::wstring path_;
	};
}
