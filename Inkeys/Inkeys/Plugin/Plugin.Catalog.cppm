module;

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

export module Inkeys.Plugin.Catalog;

import Inkeys.Plugin.Manifest;

// 插件目录表：扫描 Inkeys\Plugin\ 下的插件目录，只读清单与文件头就判定每个插件能否加载。
// 这里不加载任何插件代码，也不依赖窗口与全局状态。
export namespace Inkeys::Plugin
{
	// 判定所需的宿主环境，由调用方给出，便于测试。
	struct HostEnvironment
	{
		Version hostVersion;                         // 宿主版本的数字部分
		Version abiVersion;                          // 宿主实现的接口版本
		Architecture architecture = Architecture::X64;
		bool managedSupported = false;               // 本版本是否支持托管入口
	};

	// 不能加载的原因。None 表示清单层面没有问题。
	enum class Blocker : std::uint8_t
	{
		None,
		ManifestUnreadable,      // plugin.json 不存在、读不出或过大
		ManifestInvalid,         // 清单非法，detail 为出错的字段
		IdMismatch,              // 清单里的 id 与目录名不一致
		HostTooOld,              // 最低宿主版本高于当前宿主，detail 为所需版本
		ArchitectureUnsupported, // 清单没有当前架构的入口，或 DLL 的机器类型不符
		EntryMissing,            // 入口文件不存在
		AbiIncompatible,         // 接口版本不兼容，detail 为插件所用的版本
		ManagedUnsupported,      // 托管入口，本版本不支持
		DependencyMissing,       // 必选依赖缺失、未启用或自身不可加载，detail 为依赖的 ID
		DependencyTooOld,        // 必选依赖版本过低，detail 为依赖的 ID
		DependencyCycle,         // 处于依赖环上
	};

	struct CatalogEntry
	{
		std::string id;                    // 插件 ID（目录名；清单合法时取清单里的写法）
		std::filesystem::path directory;   // 插件目录
		std::optional<Manifest> manifest;  // 清单能解析时有值
		ManifestError manifestError = ManifestError::None;
		Blocker blocker = Blocker::None;
		std::string detail;
		std::filesystem::path entryPath;   // 原生入口的绝对路径；无代码或不可加载时为空
		bool hasCode = false;              // 是否有需要加载的代码
	};

	inline constexpr wchar_t ManifestFileName[] = L"plugin.json";
	inline constexpr wchar_t DataDirectoryName[] = L"Data";
	inline constexpr wchar_t StagedDirectoryName[] = L".staged";

	// PE 文件头里的机器类型。读不出或不是 PE 文件时返回空。
	[[nodiscard]] std::optional<Architecture> ReadPeArchitecture(const std::filesystem::path& file);

	// 检查单个插件目录（开发加载时直接用它）。目录名不是合法插件 ID 时返回空。
	[[nodiscard]] std::optional<CatalogEntry> InspectPluginDirectory(
		const std::filesystem::path& directory, const HostEnvironment& environment);

	// 扫描根目录下的全部插件目录，结果按 ID 排序。根目录不存在时返回空表。
	// 目录名不是合法插件 ID 的子目录直接跳过（现有内置功能的目录就属于这一类）。
	[[nodiscard]] std::vector<CatalogEntry> ScanPlugins(
		const std::filesystem::path& root, const HostEnvironment& environment);

	// 结合启用列表算出本次要加载的插件及顺序（被依赖者在前）。
	// 依赖有问题的插件会被写上对应的 blocker。未启用或已有 blocker 的插件不参与。
	[[nodiscard]] std::vector<std::string> PlanLoad(
		std::vector<CatalogEntry>& entries, const std::vector<std::string>& enabledIds);

	enum class StagedResult : std::uint8_t { Nothing, Applied, Rejected, Failed };

	// 应用暂存的新版本：把 <插件目录>\.staged\ 里的内容覆盖进插件目录，Data\ 除外，完成后删除 .staged。
	// 暂存目录里必须有一份 id 相同的合法清单，否则拒绝并原样保留。
	// 必须在加载该插件之前调用。detail 返回失败原因（文件名或系统错误信息）。
	StagedResult ApplyStagedUpdate(const std::filesystem::path& pluginDirectory, std::string& detail);
}
