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
		void __cdecl BuiltinAbiVersion(InkeysPluginAbiVersion* version)
		{
			if (!version || version->size < sizeof(InkeysPluginAbiVersion)) return;
			version->major = INKEYS_PLUGIN_ABI_MAJOR;
			version->minor = INKEYS_PLUGIN_ABI_MINOR;
			version->patch = INKEYS_PLUGIN_ABI_PATCH;
			version->reserved = 0;
		}

		// 资源名与 Inkeys.rc 里的登记一致。
		constexpr BuiltinFile islandCallerFiles[] = {
			{ "settings.json", L"PLUGIN_ISLANDCALLER_SETTINGS" },
			{ "icons/call.svg", L"PLUGIN_ISLANDCALLER_ICON_CALL" },
		};

		const BuiltinPlugin builtinPlugins[] = {
			{ "hickorytrail.islandcaller", L"PLUGIN_ISLANDCALLER_MANIFEST", islandCallerFiles,
				&BuiltinAbiVersion, &Builtin::CreateIslandCallerPlugin },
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
		return builtinPlugins;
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
		for (const BuiltinPlugin& plugin : builtinPlugins)
			if (EqualsIgnoreCase(plugin.id, id)) return &plugin;
		return nullptr;
	}

	std::vector<CatalogEntry> InspectBuiltinPlugins(const std::filesystem::path& root, const HostEnvironment& environment)
	{
		std::vector<CatalogEntry> entries;
		for (const BuiltinPlugin& plugin : builtinPlugins)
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
}
