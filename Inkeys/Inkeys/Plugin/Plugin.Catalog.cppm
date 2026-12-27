module;

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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
		bool managedSupported = false;               // 能否加载托管入口：宿主在 Windows 10 及以上为真（.NET 10 不支持更早的系统）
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
		ManagedUnsupported,      // 托管入口，本系统不支持（.NET 10 需要 Windows 10 或更高版本）
		DependencyMissing,       // 必选依赖缺失、未启用或自身不可加载，detail 为依赖的 ID
		DependencyTooOld,        // 必选依赖版本过低，detail 为依赖的 ID
		DependencyCycle,         // 处于依赖环上
		BuiltinConflict,         // 与内置插件同名（ID 相同，不区分大小写）：不加载，设置取值与内置插件共用
		UpdateIncomplete,        // 暂存更新中途失败且没能回滚：目录里可能是新旧混合的文件，不加载（目录里留有标记文件，直到完整替换成功），detail 为原因
	};

	struct CatalogEntry
	{
		std::string id;                    // 插件 ID（目录名；清单合法时取清单里的写法）
		std::filesystem::path directory;   // 插件目录
		std::optional<Manifest> manifest;  // 清单能解析时有值
		ManifestError manifestError = ManifestError::None;
		Blocker blocker = Blocker::None;
		std::string detail;
		std::filesystem::path entryPath;   // 原生入口 DLL 或托管程序集的绝对路径；无代码或不可加载时为空
		bool hasCode = false;              // 是否有需要加载的代码
		bool manifestMissing = false;      // 目录里根本没有 plugin.json（不同于“有但读不出”）
	};

	inline constexpr wchar_t ManifestFileName[] = L"plugin.json";
	inline constexpr wchar_t DataDirectoryName[] = L"Data";
	inline constexpr wchar_t StagedDirectoryName[] = L".staged";
	// 暂存更新回滚没完成时宿主写下的标记（内容为原因）。存在即不加载该插件，下一次完整替换成功后删除。
	inline constexpr wchar_t IncompleteMarkerName[] = L".update-incomplete";

	// 宿主对插件目录里文件的读写都先过这一关，免得被目录联接或符号链接引到插件目录之外。
	enum class ContainedPath : std::uint8_t
	{
		Ok,
		ReparsePoint, // 路径上有符号链接或目录联接（重解析点）
		NotFound,     // 不存在、类型不对、读不出属性，或相对路径不合规（含根、盘符、"."、".."）
	};
	// 检查 base 之下的 relative：先按 IsSafeRelativePath 校验整条路径的每一段，再在 base 之下逐级用 symlink_status 检查，
	// 任何一级是重解析点就拒绝。这样只要通过，实际打开的对象就一定在 base 之内（规范化后不会越出）。
	// base 本身不查：开发加载时插件目录可以是联接；普通安装目录在扫描时已经跳过了重解析点。
	// 中间各级必须是目录，最后一级必须是 last 类型；allowMissing 为真时某一级不存在即视为通过（调用方随后新建）。
	[[nodiscard]] ContainedPath CheckContainedPath(const std::filesystem::path& base, const std::filesystem::path& relative,
		std::filesystem::file_type last, bool allowMissing = false);

	// PE 文件头里的机器类型。读不出或不是 PE 文件时返回空。
	[[nodiscard]] std::optional<Architecture> ReadPeArchitecture(const std::filesystem::path& file);

	// 只凭清单文本判定（不碰文件系统）：解析、清单 ID 与 expectedId 一致（不区分大小写，采用清单里的写法）、
	// 最低宿主版本、托管入口、声明的接口版本。不查入口文件：目录里的插件由 InspectPluginDirectory 接着查入口 DLL，
	// 内置插件的代码编在宿主里，清单的 entry 照常校验但不使用。
	[[nodiscard]] CatalogEntry InspectManifestText(std::string expectedId, std::filesystem::path directory,
		std::string_view manifestText, const HostEnvironment& environment);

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

	// ---- 内置插件 ----
	// 第三方目录里与某个内置插件同 ID（不区分大小写）的条目标为 BuiltinConflict（已有别的阻塞原因的不改）；
	// 其中根本没有 plugin.json 的目录是内置插件自己的数据目录（只有 Data），直接从列表里去掉。
	void MarkBuiltinConflicts(std::vector<CatalogEntry>& thirdParty, const std::vector<CatalogEntry>& builtins);

	// 暂存更新没能回滚的目录：ID 与 failures 里某一项相同（不区分大小写）的条目标为 UpdateIncomplete，
	// 覆盖原有的阻止原因（目录里的文件已不可信）。failures 每项为“目录名、失败原因”。
	void MarkIncompleteUpdates(std::vector<CatalogEntry>& entries,
		const std::vector<std::pair<std::string, std::string>>& failures);

	struct StartupLoadPlan
	{
		std::vector<std::string> builtin;    // 要加载的内置插件，按内置表的顺序
		std::vector<std::string> thirdParty; // 要加载的第三方插件，被依赖者在前
	};
	// 本次启动要加载哪些插件。内置插件不看总开关、启用列表、安全模式与崩溃后跳过，清单层面没问题的一律加载；
	// 第三方插件只在 loadThirdParty（总开关已开、本次没有整体跳过）时先标出与内置插件同名的目录，再按启用列表与依赖排。
	// 内置插件排在第三方插件前面。
	[[nodiscard]] StartupLoadPlan PlanStartupLoad(const std::vector<CatalogEntry>& builtins,
		std::vector<CatalogEntry>& thirdParty, const std::vector<std::string>& enabledIds, bool loadThirdParty);

	// Rejected：暂存内容不合格（不是本插件的合法清单、出现重解析点、目标路径越界或占用宿主自用的名字、
	//           枚举有遗漏），一个文件都没动；
	// Failed：替换中途失败，已回滚，插件目录仍是旧版本，.staged 保留待下次再试；
	// RollbackFailed：替换中途失败且回滚也没完成，目录里可能新旧混合；已写下 IncompleteMarkerName 标记，
	//                 之后扫描与开发加载都不加载该插件，直到下一次完整替换成功。
	enum class StagedResult : std::uint8_t { Nothing, Applied, Rejected, Failed, RollbackFailed };

	// 应用暂存的新版本：把 <插件目录>\.staged\ 里的内容覆盖进插件目录，Data\ 除外，完成后删除 .staged。
	// 暂存目录里必须有一份 id 相同的合法清单，否则拒绝并原样保留。.staged 本身、其中各项与各目标路径上
	// 都不得有重解析点；顶层以 .staged 开头或名为 .update-incomplete 的目标整批拒绝。首次改动之前新建一个本次独有的
	// 备份目录（.staged-backup-<进程号>-<计数>），被覆盖的旧文件按相对路径移进去，任一步失败就逐项回滚，
	// 全部成功后删掉备份目录与标记。不删除任何预先存在的同名项。
	// 必须在加载该插件之前调用。detail 返回失败原因（文件名或系统错误信息）；warnings 不为空时追加
	// 不影响结果判定的清理失败（回滚时删目录、成功后删备份、.staged 或标记失败），由调用方记日志。
	StagedResult ApplyStagedUpdate(const std::filesystem::path& pluginDirectory, std::string& detail,
		std::vector<std::string>* warnings = nullptr);
}
