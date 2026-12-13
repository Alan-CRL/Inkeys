module;

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

module Inkeys.Plugin.Catalog;

import Inkeys.Plugin.Manifest;

namespace Inkeys::Plugin
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr std::uintmax_t MaxManifestBytes = 1024 * 1024;

		// 目录名转成窄字符串。合法的插件 ID 只含 ASCII，遇到其他字符直接判为无效。
		std::optional<std::string> AsciiName(const fs::path& name)
		{
			const std::wstring wide = name.wstring();
			std::string narrow;
			narrow.reserve(wide.size());
			for (const wchar_t c : wide)
			{
				if (c <= 0 || c > 0x7F) return std::nullopt;
				narrow.push_back(static_cast<char>(c));
			}
			return narrow;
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

		// 读取清单文件；不存在、过大或读失败都返回空。
		std::optional<std::string> ReadManifestFile(const fs::path& file)
		{
			std::error_code error;
			const auto size = fs::file_size(file, error);
			if (error || size == 0 || size > MaxManifestBytes) return std::nullopt;
			std::ifstream stream(file, std::ios::binary);
			if (!stream) return std::nullopt;
			std::string text(static_cast<std::size_t>(size), '\0');
			stream.read(text.data(), static_cast<std::streamsize>(text.size()));
			if (stream.gcount() != static_cast<std::streamsize>(text.size())) return std::nullopt;
			return text;
		}

		// 系统错误只取数值：error_code::message() 给出的是本地代码页文本，不能直接进 UTF-8 的日志与界面。
		std::string ErrorText(const std::error_code& error)
		{
			return "error " + std::to_string(error.value());
		}

		Blocker BlockerFor(DependencyProblem problem) noexcept
		{
			switch (problem)
			{
			case DependencyProblem::Missing: return Blocker::DependencyMissing;
			case DependencyProblem::TooOld: return Blocker::DependencyTooOld;
			default: return Blocker::DependencyCycle;
			}
		}
	}

	std::optional<Architecture> ReadPeArchitecture(const fs::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream) return std::nullopt;
		// DOS 头：开头 "MZ"，偏移 0x3C 处是 PE 头的位置。
		unsigned char dos[0x40]{};
		stream.read(reinterpret_cast<char*>(dos), sizeof(dos));
		if (stream.gcount() != static_cast<std::streamsize>(sizeof(dos)) || dos[0] != 'M' || dos[1] != 'Z') return std::nullopt;
		const std::uint32_t peOffset = static_cast<std::uint32_t>(dos[0x3C]) | (static_cast<std::uint32_t>(dos[0x3D]) << 8)
			| (static_cast<std::uint32_t>(dos[0x3E]) << 16) | (static_cast<std::uint32_t>(dos[0x3F]) << 24);
		stream.seekg(peOffset, std::ios::beg);
		// PE 头：签名 "PE\0\0" 之后紧跟 2 字节的机器类型。
		unsigned char pe[6]{};
		stream.read(reinterpret_cast<char*>(pe), sizeof(pe));
		if (stream.gcount() != static_cast<std::streamsize>(sizeof(pe)) || pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0)
			return std::nullopt;
		switch (static_cast<std::uint16_t>(pe[4] | (pe[5] << 8)))
		{
		case 0x014C: return Architecture::X86;
		case 0x8664: return Architecture::X64;
		case 0xAA64: return Architecture::Arm64;
		default: return std::nullopt;
		}
	}

	std::optional<CatalogEntry> InspectPluginDirectory(const fs::path& directory, const HostEnvironment& environment)
	{
		const auto name = AsciiName(directory.filename());
		if (!name || !IsValidPluginId(*name)) return std::nullopt;

		CatalogEntry entry;
		entry.id = *name;
		entry.directory = directory;
		const auto block = [&entry](Blocker blocker, std::string detail = {})
		{
			entry.blocker = blocker;
			entry.detail = std::move(detail);
			return entry;
		};

		const auto text = ReadManifestFile(directory / ManifestFileName);
		if (!text) return block(Blocker::ManifestUnreadable);

		ManifestResult parsed = ParseManifest(*text);
		if (!parsed.manifest)
		{
			entry.manifestError = parsed.error;
			return block(Blocker::ManifestInvalid, std::move(parsed.detail));
		}
		// 目录名在 Windows 上不区分大小写，这里同样按不区分大小写比较，但统一采用清单里的写法。
		if (!EqualsIgnoreCase(parsed.manifest->id, entry.id)) return block(Blocker::IdMismatch, parsed.manifest->id);
		entry.id = parsed.manifest->id;
		entry.manifest = std::move(parsed.manifest);
		const Manifest& manifest = *entry.manifest;

		if (manifest.minHostVersion && *manifest.minHostVersion > environment.hostVersion)
			return block(Blocker::HostTooOld, FormatVersion(*manifest.minHostVersion));

		if (manifest.entryType == EntryType::None) return entry; // 纯声明式插件，没有代码要加载
		entry.hasCode = true;
		if (manifest.entryType == EntryType::Dotnet && !environment.managedSupported)
			return block(Blocker::ManagedUnsupported);

		// 接口版本先看清单里声明的；加载 DLL 之后运行时还会再核对一次。
		if (CheckAbi(manifest.sdk, environment.abiVersion) != AbiCompatibility::Compatible)
			return block(Blocker::AbiIncompatible, FormatVersion(manifest.sdk));

		if (manifest.entryType == EntryType::Native)
		{
			const std::string& relative = EntryPathFor(manifest, environment.architecture);
			if (relative.empty()) return block(Blocker::ArchitectureUnsupported);
			// 清单是 UTF-8；直接用窄字符串构造 path 会按本地代码页解释，这里显式按 UTF-8 转换。
			// 交给 LoadLibraryExW 的路径必须是绝对路径且用反斜杠，否则依赖 DLL 的搜索位置不确定。
			std::error_code absoluteError;
			fs::path file = fs::absolute(directory / fs::path(std::u8string(relative.begin(), relative.end())), absoluteError);
			if (absoluteError) return block(Blocker::EntryMissing, relative);
			file.make_preferred();
			std::error_code error;
			if (!fs::is_regular_file(file, error)) return block(Blocker::EntryMissing, relative);
			// 不加载 DLL 就先看机器类型，这样“架构不匹配”能给出明确原因。
			const auto machine = ReadPeArchitecture(file);
			if (!machine || *machine != environment.architecture) return block(Blocker::ArchitectureUnsupported, relative);
			entry.entryPath = file;
		}
		return entry;
	}

	std::vector<CatalogEntry> ScanPlugins(const fs::path& root, const HostEnvironment& environment)
	{
		std::vector<CatalogEntry> entries;
		std::error_code error;
		fs::directory_iterator iterator(root, fs::directory_options::skip_permission_denied, error);
		if (error) return entries;
		for (const fs::directory_iterator end; iterator != end; iterator.increment(error))
		{
			if (error) break;
			std::error_code ignored;
			if (!iterator->is_directory(ignored)) continue;
			if (auto entry = InspectPluginDirectory(iterator->path(), environment)) entries.push_back(std::move(*entry));
		}
		std::sort(entries.begin(), entries.end(),
			[](const CatalogEntry& left, const CatalogEntry& right) { return left.id < right.id; });
		return entries;
	}

	std::vector<std::string> PlanLoad(std::vector<CatalogEntry>& entries, const std::vector<std::string>& enabledIds)
	{
		const std::set<std::string> enabled(enabledIds.begin(), enabledIds.end());
		std::vector<LoadCandidate> candidates;
		for (const auto& entry : entries)
		{
			if (entry.blocker != Blocker::None || !entry.manifest || !enabled.contains(entry.id)) continue;
			candidates.push_back({ entry.id, entry.manifest->version, entry.manifest->dependencies });
		}

		LoadPlan plan = ResolveLoadOrder(candidates);
		for (const auto& [id, problem] : plan.rejected)
		{
			const auto found = std::find_if(entries.begin(), entries.end(),
				[&id](const CatalogEntry& entry) { return entry.id == id; });
			if (found == entries.end()) continue;
			found->blocker = BlockerFor(problem);
			const auto because = plan.rejectedBecause.find(id);
			found->detail = because == plan.rejectedBecause.end() ? std::string() : because->second;
		}
		return std::move(plan.order);
	}

	StagedResult ApplyStagedUpdate(const fs::path& pluginDirectory, std::string& detail)
	{
		detail.clear();
		std::error_code error;
		const fs::path staged = pluginDirectory / StagedDirectoryName;
		if (!fs::is_directory(staged, error)) return StagedResult::Nothing;
		if (fs::is_empty(staged, error))
		{
			fs::remove(staged, error);
			return StagedResult::Nothing;
		}

		// 暂存内容必须是同一个插件的合法新版本，否则原样保留、不动现有文件。
		const auto name = AsciiName(pluginDirectory.filename());
		const auto text = ReadManifestFile(staged / ManifestFileName);
		const ManifestResult parsed = text ? ParseManifest(*text) : ManifestResult{};
		if (!name || !parsed.manifest || !EqualsIgnoreCase(parsed.manifest->id, *name))
		{
			detail = "plugin.json";
			return StagedResult::Rejected;
		}

		// 先把要移动的文件列出来。暂存目录里出现符号链接或目录联接就整体拒绝：
		// 它们可能把“移入插件目录”变成写到别处，正常的更新包里不会有这种东西。
		fs::recursive_directory_iterator iterator(staged, fs::directory_options::skip_permission_denied, error);
		if (error) { detail = ErrorText(error); return StagedResult::Failed; }
		std::vector<fs::path> files;
		for (const fs::recursive_directory_iterator end; iterator != end; iterator.increment(error))
		{
			if (error) { detail = ErrorText(error); return StagedResult::Failed; }
			std::error_code statusError;
			const fs::file_type type = iterator->symlink_status(statusError).type();
			if (statusError || type == fs::file_type::symlink || type == fs::file_type::junction)
			{
				detail = "reparse point";
				return StagedResult::Rejected;
			}
			if (type == fs::file_type::regular) files.push_back(iterator->path());
		}
		// 清单最后移：中途失败时 .staged 里仍有清单，下次启动可以接着做，而不是被判成“不是本插件的更新”。
		std::stable_partition(files.begin(), files.end(), [&staged](const fs::path& file)
			{ return file != staged / ManifestFileName; });

		// 逐个文件移入。中途失败时保留 .staged，下次启动会再试；已移入的文件不回退。
		for (const fs::path& file : files)
		{
			// 只做字面上的相对路径计算，不解析链接；结果里不允许出现 ".."。
			const fs::path relative = file.lexically_relative(staged);
			if (relative.empty() || *relative.begin() == "..") { detail = "path"; return StagedResult::Failed; }
			// 用户数据目录永远不被更新覆盖。
			const auto top = AsciiName(*relative.begin());
			if (top && EqualsIgnoreCase(*top, "Data")) continue;
			const fs::path target = pluginDirectory / relative;
			fs::create_directories(target.parent_path(), error);
			if (error) { detail = ErrorText(error); return StagedResult::Failed; }
			fs::rename(file, target, error); // 目标已存在时覆盖
			if (error) { detail = ErrorText(error); return StagedResult::Failed; }
		}
		fs::remove_all(staged, error);
		return StagedResult::Applied;
	}
}
