module;

#include <windows.h>

#include "InkeysPluginSDK/include/inkeys/plugin/abi.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module Inkeys.Plugin.Builtin;

import Inkeys.Plugin.Catalog;

// 内置插件表：编进 Inkeys.exe 的插件。它们始终运行，不受第三方插件总开关、启用列表、安全模式与崩溃后跳过的影响，
// 也不会被自动禁用；其余流程（握手、工作线程、出错隔离、退出时限）与第三方插件相同。
// 清单、设置声明与图标以 RCDATA 资源嵌在 exe 里。这里只做资源读取，不依赖宿主的其他全局状态。
export namespace Inkeys::Plugin
{
	// 清单引用到的其余文件（设置声明、图标）：清单里的相对路径 → 资源名。
	struct BuiltinFile
	{
		const char* path;
		const wchar_t* resource;
	};

	struct BuiltinPlugin
	{
		const char* id;                    // 插件 ID，与清单里的一致
		const wchar_t* manifestResource;   // plugin.json 的资源名
		std::span<const BuiltinFile> files;
		InkeysPluginGetAbiVersionFn getAbiVersion; // 与第三方插件 DLL 的两个导出函数同型
		InkeysPluginCreateFn create;
	};

	// 全部内置插件，顺序即加载顺序。
	[[nodiscard]] std::span<const BuiltinPlugin> BuiltinPlugins() noexcept;

	// 读出某个内置插件的清单原文。资源缺失时返回空。
	[[nodiscard]] std::optional<std::string> ReadBuiltinManifest(const BuiltinPlugin& plugin);
	// 按清单里的相对路径读出内置插件的文件（'\' 与 '/' 视为相同，其余逐字节比较）。表里没有或资源缺失时返回空。
	[[nodiscard]] std::optional<std::string> ReadBuiltinFile(const BuiltinPlugin& plugin, std::string_view relativePathUtf8);

	// 按 ID 找内置插件（不区分大小写）。没有时返回空。
	[[nodiscard]] const BuiltinPlugin* FindBuiltinPlugin(std::string_view id) noexcept;

	// 读出全部内置插件的清单并做清单层面的判定（InspectManifestText），结果与 BuiltinPlugins() 一一对应、顺序相同。
	// 插件目录为 root\<ID>，这里不创建。清单资源缺失时该项为 ManifestUnreadable。
	[[nodiscard]] std::vector<CatalogEntry> InspectBuiltinPlugins(const std::filesystem::path& root, const HostEnvironment& environment);

	// ---- 内置第三方插件 ----
	// 宿主随身带一份安装版（外部仓库编译打包，经 Inkeys.rc 嵌入），启动时不释放、不运行；用户在插件页点“安装”后
	// 释放到 Inkeys\Plugin\<ID>\，此后就是一个普通的第三方插件（总开关、启用列表、故障禁用、暂存更新照常）。
	// 运行的始终是本地版本：插件可能经自身更新变得比自带的新，宿主不会自动用自带版本覆盖。
	struct BundledPlugin
	{
		const char* id;                    // 插件 ID，与清单里的一致
		const wchar_t* manifestResource;   // plugin.json 的资源名
		std::span<const BuiltinFile> files; // 释放时写出的其余文件；DLL 只有本架构的一份
	};

	[[nodiscard]] std::span<const BundledPlugin> BundledPlugins() noexcept;
	// 按 ID 找内置第三方插件（不区分大小写）。没有时返回空。
	[[nodiscard]] const BundledPlugin* FindBundledPlugin(std::string_view id) noexcept;
	// 读出某个内置第三方插件的清单原文。资源缺失时返回空。
	[[nodiscard]] std::optional<std::string> ReadBundledManifest(const BundledPlugin& plugin);
	// 按清单里的相对路径读出内置第三方插件安装版里的文件（规则同 ReadBuiltinFile）。表里没有或资源缺失时返回空。
	[[nodiscard]] std::optional<std::string> ReadBundledFile(const BundledPlugin& plugin, std::string_view relativePathUtf8);
	// 把安装版（清单与全部文件）写进 directory（不存在时新建，同名文件覆盖）。directory 应是插件目录下的暂存目录，
	// 随后由 ApplyStagedUpdate 合入。任一资源缺失或写入失败时返回假，detail 为原因。
	[[nodiscard]] bool WriteBundledPackage(const BundledPlugin& plugin, const std::filesystem::path& directory, std::string& detail);
}
