module;

#include <windows.h>

#include "InkeysPluginSDK/include/inkeys/plugin/abi.h"
#include "Builtin/BuiltinEntries.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

module Inkeys.Plugin.Builtin;

import Inkeys.Plugin.Catalog;

namespace Inkeys::Plugin
{
	namespace
	{
		// 内置插件与宿主用同一份接口头文件编译，报告的接口版本就是宿主的版本。照常走一遍握手，流程与第三方插件一致。
		// 现在内置插件表为空，留给以后迁移进来的内置插件使用。
		[[maybe_unused]] void __cdecl BuiltinAbiVersion(InkeysPluginAbiVersion* version)
		{
			if (!version || version->size < sizeof(InkeysPluginAbiVersion)) return;
			version->major = INKEYS_PLUGIN_ABI_MAJOR;
			version->minor = INKEYS_PLUGIN_ABI_MINOR;
			version->patch = INKEYS_PLUGIN_ABI_PATCH;
			version->reserved = 0;
		}

		// 内置插件表：现在为空（C++ 不允许零长度数组，所以直接返回空的 span）。以后加入时写成数组，并让 BuiltinPlugins() 返回它。

		// 内置第三方插件表。资源名与 Inkeys.rc 里的登记一致；原生 DLL 的相对路径与清单 entry 里本架构的那一项一致，
		// 资源里也只嵌了本架构的那一份。
#if defined(_M_ARM64)
		constexpr char islandCallerDll[] = "bin/arm64/IslandCaller.dll";
#elif defined(_M_X64)
		constexpr char islandCallerDll[] = "bin/x64/IslandCaller.dll";
#else
		constexpr char islandCallerDll[] = "bin/x86/IslandCaller.dll";
#endif
		constexpr BuiltinFile islandCallerFiles[] = {
			{ "settings.json", L"BUNDLED_ISLANDCALLER_SETTINGS" },
			{ "icons/call.svg", L"BUNDLED_ISLANDCALLER_ICON_CALL" },
			{ "icon.png", L"BUNDLED_ISLANDCALLER_ICON" },
			{ islandCallerDll, L"BUNDLED_ISLANDCALLER_DLL" },
		};
		// SecRandom 闪抽是托管插件：程序集 AnyCPU，三种架构共用 bin/dotnet 下同一组文件（不带 pdb）。
		constexpr BuiltinFile secRandomFiles[] = {
			{ "settings.json", L"BUNDLED_SECRANDOM_SETTINGS" },
			{ "icons/quick-draw.svg", L"BUNDLED_SECRANDOM_ICON_QUICK_DRAW" },
			{ "icon.png", L"BUNDLED_SECRANDOM_ICON" },
			{ "bin/dotnet/SecRandom.InkeysPlugin.dll", L"BUNDLED_SECRANDOM_ASSEMBLY" },
			{ "bin/dotnet/SecRandom.InkeysPlugin.deps.json", L"BUNDLED_SECRANDOM_DEPS" },
			{ "bin/dotnet/SecRandom.InkeysPlugin.runtimeconfig.json", L"BUNDLED_SECRANDOM_RUNTIMECONFIG" },
			{ "bin/dotnet/Inkeys.Plugin.dll", L"BUNDLED_SECRANDOM_SDK" },
			{ "bin/dotnet/SecRandom.Integration.Abstractions.dll", L"BUNDLED_SECRANDOM_INTEGRATION_ABSTRACTIONS" },
			{ "bin/dotnet/SecRandom.Integration.Client.dll", L"BUNDLED_SECRANDOM_INTEGRATION_CLIENT" },
		};

		const BundledPlugin bundledPlugins[] = {
			{ "hickorytrail.islandcaller", L"BUNDLED_ISLANDCALLER_MANIFEST", islandCallerFiles },
			{ "sectl.secrandom", L"BUNDLED_SECRANDOM_MANIFEST", secRandomFiles },
		};

		std::optional<std::string> ReadResource(const wchar_t* name)
		{
			const HMODULE module = GetModuleHandleW(nullptr);
			const HRSRC resource = FindResourceW(module, name, RT_RCDATA);
			if (!resource) return std::nullopt;
			const HGLOBAL loaded = LoadResource(module, resource);
			const DWORD size = SizeofResource(module, resource);
			const void* data = loaded ? LockResource(loaded) : nullptr;
			if (!data) return std::nullopt;
			return std::string(static_cast<const char*>(data), size);
		}

		bool SamePath(std::string_view left, std::string_view right) noexcept
		{
			if (left.size() != right.size()) return false;
			for (std::size_t index = 0; index < left.size(); ++index)
			{
				const char a = left[index] == '\\' ? '/' : left[index];
				const char b = right[index] == '\\' ? '/' : right[index];
				if (a != b) return false;
			}
			return true;
		}

		bool EqualsIgnoreCase(std::string_view left, std::string_view right) noexcept
		{
			if (left.size() != right.size()) return false;
			for (std::size_t index = 0; index < left.size(); ++index)
			{
				const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
				if (lower(left[index]) != lower(right[index])) return false;
			}
			return true;
		}
	}

	std::span<const BuiltinPlugin> BuiltinPlugins() noexcept
	{
		return {};
	}

	std::optional<std::string> ReadBuiltinManifest(const BuiltinPlugin& plugin)
	{
		return ReadResource(plugin.manifestResource);
	}

	std::optional<std::string> ReadBuiltinFile(const BuiltinPlugin& plugin, std::string_view relativePathUtf8)
	{
		for (const BuiltinFile& file : plugin.files)
			if (SamePath(file.path, relativePathUtf8)) return ReadResource(file.resource);
		return std::nullopt;
	}

	const BuiltinPlugin* FindBuiltinPlugin(std::string_view id) noexcept
	{
		for (const BuiltinPlugin& plugin : BuiltinPlugins())
			if (EqualsIgnoreCase(plugin.id, id)) return &plugin;
		return nullptr;
	}

	std::vector<CatalogEntry> InspectBuiltinPlugins(const std::filesystem::path& root, const HostEnvironment& environment)
	{
		std::vector<CatalogEntry> entries;
		for (const BuiltinPlugin& plugin : BuiltinPlugins())
		{
			const std::filesystem::path directory = root / plugin.id; // 插件 ID 只含 ASCII
			if (const auto text = ReadBuiltinManifest(plugin))
				entries.push_back(InspectManifestText(plugin.id, directory, *text, environment));
			else
			{
				CatalogEntry entry;
				entry.id = plugin.id;
				entry.directory = directory;
				entry.blocker = Blocker::ManifestUnreadable;
				entries.push_back(std::move(entry));
			}
		}
		return entries;
	}

	std::span<const BundledPlugin> BundledPlugins() noexcept
	{
		return bundledPlugins;
	}

	const BundledPlugin* FindBundledPlugin(std::string_view id) noexcept
	{
		for (const BundledPlugin& plugin : bundledPlugins)
			if (EqualsIgnoreCase(plugin.id, id)) return &plugin;
		return nullptr;
	}

	std::optional<std::string> ReadBundledManifest(const BundledPlugin& plugin)
	{
		return ReadResource(plugin.manifestResource);
	}

	std::optional<std::string> ReadBundledFile(const BundledPlugin& plugin, std::string_view relativePathUtf8)
	{
		for (const BuiltinFile& file : plugin.files)
			if (SamePath(file.path, relativePathUtf8)) return ReadResource(file.resource);
		return std::nullopt;
	}

	bool WriteBundledPackage(const BundledPlugin& plugin, const std::filesystem::path& directory, std::string& detail)
	{
		namespace fs = std::filesystem;
		const auto write = [&](const fs::path& relative, const wchar_t* resource) -> bool
		{
			const auto data = ReadResource(resource);
			if (!data)
			{
				detail = "missing resource for " + relative.generic_string();
				return false;
			}
			const fs::path target = directory / relative;
			std::error_code error;
			fs::create_directories(target.parent_path(), error);
			if (error)
			{
				detail = relative.generic_string() + ": " + error.message();
				return false;
			}
			// 表里的路径是宿主自己写死的相对路径（ASCII），不是不可信输入；目标目录由调用方保证不是重解析点。
			const HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				detail = relative.generic_string() + ": Win32 error " + std::to_string(GetLastError());
				return false;
			}
			DWORD written = 0;
			const BOOL ok = WriteFile(file, data->data(), static_cast<DWORD>(data->size()), &written, nullptr);
			const DWORD writeError = ok ? ERROR_SUCCESS : GetLastError();
			const BOOL closed = CloseHandle(file);
			if (!ok || written != data->size() || !closed)
			{
				detail = relative.generic_string() + ": write failed (Win32 error " + std::to_string(writeError) + ")";
				return false;
			}
			return true;
		};
		if (!write(fs::path(L"plugin.json"), plugin.manifestResource)) return false;
		for (const BuiltinFile& file : plugin.files)
			if (!write(fs::path(file.path).make_preferred(), file.resource)) return false;
		return true;
	}
}
