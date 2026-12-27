module;

#include <process.h>

#include <algorithm>
#include <chrono>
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

		// 相对路径的 UTF-8 形式，用于 detail。
		std::string Utf8Path(const fs::path& path)
		{
			const std::u8string text = path.u8string();
			return std::string(text.begin(), text.end());
		}

		// 宿主自用、更新包不得占用的顶层名字：.staged、.staged-backup-*（及其他以 .staged 开头的）、.update-incomplete。
		bool IsReservedTopName(std::string_view name) noexcept
		{
			std::string lower(name);
			for (char& c : lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
			return lower.rfind(".staged", 0) == 0 || lower == ".update-incomplete";
		}

		// “更新不完整”标记：存在（不论是什么类型）即返回原因；只读普通文件的内容，只留可打印 ASCII，最多 200 字节。
		// 原因是宿主自己写的 ASCII；目录里的文件不可信，进界面之前照样清理。
		std::optional<std::string> ReadIncompleteMarker(const fs::path& directory)
		{
			const fs::path marker = directory / IncompleteMarkerName;
			std::error_code error;
			const fs::file_type type = fs::symlink_status(marker, error).type();
			if (type == fs::file_type::not_found || type == fs::file_type::none) return std::nullopt;
			std::string reason;
			if (type == fs::file_type::regular)
			{
				std::ifstream stream(marker, std::ios::binary);
				char buffer[256]{};
				stream.read(buffer, sizeof(buffer));
				const auto count = static_cast<std::size_t>(stream.gcount());
				for (std::size_t index = 0; index < count && reason.size() < 200; ++index)
					if (buffer[index] >= 0x20 && buffer[index] < 0x7F) reason.push_back(buffer[index]);
			}
			return reason;
		}

		// 回滚没完成时写下标记。同名的东西已存在且不是普通文件（例如链接）时不顺着它写——它的存在本身就会让该插件被阻止。
		void WriteIncompleteMarker(const fs::path& pluginDirectory, const std::string& reason, std::vector<std::string>* warnings)
		{
			const fs::path marker = pluginDirectory / IncompleteMarkerName;
			std::error_code error;
			const fs::file_type type = fs::symlink_status(marker, error).type();
			if (type != fs::file_type::regular && type != fs::file_type::not_found) return;
			std::ofstream stream(marker, std::ios::binary | std::ios::trunc);
			stream << reason;
			stream.close();
			if (!stream && warnings) warnings->push_back("“更新不完整”标记没能写入，只在本次运行里阻止该插件");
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

	ContainedPath CheckContainedPath(const fs::path& base, const fs::path& relative, fs::file_type last, bool allowMissing)
	{
		// 先按清单路径的同一规则校验整条相对路径的每一段（不含根、盘符、"." ".."、空段与 Windows 不允许的字符），
		// 再逐级查文件状态：这样即使某一级不存在、提前放行，后面的各段也已经验过。
		std::string text;
		try
		{
			const std::u8string utf8 = relative.u8string();
			text.assign(utf8.begin(), utf8.end());
		}
		catch (...) { return ContainedPath::NotFound; }
		if (!IsSafeRelativePath(text)) return ContainedPath::NotFound;
		fs::path current = base;
		for (auto segment = relative.begin(); segment != relative.end();)
		{
			current /= *segment;
			const bool isLast = ++segment == relative.end();
			std::error_code error;
			const fs::file_type type = fs::symlink_status(current, error).type();
			if (type == fs::file_type::symlink || type == fs::file_type::junction) return ContainedPath::ReparsePoint;
			// 这一级不存在，之后的各级也不可能存在：由调用方新建，新建出来的不会是重解析点。
			if (type == fs::file_type::not_found && allowMissing) return ContainedPath::Ok;
			if (error || type != (isLast ? last : fs::file_type::directory)) return ContainedPath::NotFound;
		}
		return ContainedPath::Ok;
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

	CatalogEntry InspectManifestText(std::string expectedId, fs::path directory, std::string_view manifestText,
		const HostEnvironment& environment)
	{
		CatalogEntry entry;
		entry.id = std::move(expectedId);
		entry.directory = std::move(directory);
		const auto block = [&entry](Blocker blocker, std::string detail = {})
		{
			entry.blocker = blocker;
			entry.detail = std::move(detail);
			return entry;
		};

		ManifestResult parsed = ParseManifest(manifestText);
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
		return entry;
	}

	namespace
	{
		// 目录内容的判定（目录名已确认是合法插件 ID）：清单、入口 DLL。
		CatalogEntry InspectDirectoryContents(const fs::path& directory, const std::string& name, const HostEnvironment& environment)
		{
			// 清单也要在插件目录之内：plugin.json 是符号链接时按读不出处理。
			const bool manifestContained = CheckContainedPath(directory, ManifestFileName, fs::file_type::regular) == ContainedPath::Ok;
			const auto text = manifestContained ? ReadManifestFile(directory / ManifestFileName) : std::nullopt;
			if (!text)
			{
				CatalogEntry entry;
				entry.id = name;
				entry.directory = directory;
				entry.blocker = Blocker::ManifestUnreadable;
				// 区分“没有清单”与“有但读不出”：前者可能是内置插件的数据目录（见 MarkBuiltinConflicts）。
				std::error_code statusError;
				entry.manifestMissing = fs::symlink_status(directory / ManifestFileName, statusError).type() == fs::file_type::not_found;
				return entry;
			}

			// 清单层面的判定与内置插件共用；目录里的插件再接着查入口 DLL。
			CatalogEntry entry = InspectManifestText(name, directory, *text, environment);
			const auto block = [&entry](Blocker blocker, std::string detail = {})
			{
				entry.blocker = blocker;
				entry.detail = std::move(detail);
				return entry;
			};
			if (entry.blocker != Blocker::None || !entry.manifest) return entry;
			const Manifest& manifest = *entry.manifest;
			if (manifest.entryType == EntryType::Native)
			{
				const std::string& relative = EntryPathFor(manifest, environment.architecture);
				if (relative.empty()) return block(Blocker::ArchitectureUnsupported);
				// 清单是 UTF-8；直接用窄字符串构造 path 会按本地代码页解释，这里显式按 UTF-8 转换。
				// 交给 LoadLibraryExW 的路径必须是绝对路径且用反斜杠，否则依赖 DLL 的搜索位置不确定。
				const fs::path relativePath(std::u8string(relative.begin(), relative.end()));
				std::error_code absoluteError;
				fs::path file = fs::absolute(directory / relativePath, absoluteError);
				if (absoluteError) return block(Blocker::EntryMissing, relative);
				file.make_preferred();
				// 入口文件必须在插件目录之内：路径上有符号链接或目录联接就不加载，免得把插件目录之外的 DLL 当作入口。
				if (CheckContainedPath(directory, relativePath, fs::file_type::regular) != ContainedPath::Ok)
					return block(Blocker::EntryMissing, relative);
				// 不加载 DLL 就先看机器类型，这样“架构不匹配”能给出明确原因。
				const auto machine = ReadPeArchitecture(file);
				if (!machine || *machine != environment.architecture) return block(Blocker::ArchitectureUnsupported, relative);
				entry.entryPath = file;
			}
			else if (manifest.entryType == EntryType::Dotnet)
			{
				// 托管程序集是 AnyCPU，三种架构共用，不读机器类型；同样必须在插件目录之内。
				const std::string& relative = manifest.entryAssembly;
				const fs::path relativePath(std::u8string(relative.begin(), relative.end()));
				std::error_code absoluteError;
				fs::path file = fs::absolute(directory / relativePath, absoluteError);
				if (absoluteError) return block(Blocker::EntryMissing, relative);
				file.make_preferred();
				if (CheckContainedPath(directory, relativePath, fs::file_type::regular) != ContainedPath::Ok)
					return block(Blocker::EntryMissing, relative);
				entry.entryPath = file;
			}
			return entry;
		}
	}

	std::optional<CatalogEntry> InspectPluginDirectory(const fs::path& directory, const HostEnvironment& environment)
	{
		const auto name = AsciiName(directory.filename());
		if (!name || !IsValidPluginId(*name)) return std::nullopt;
		CatalogEntry entry = InspectDirectoryContents(directory, *name, environment);
		// 上次暂存更新没能回滚：目录里可能新旧混合，不论清单如何都不加载。扫描与开发加载都经过这里。
		if (auto incomplete = ReadIncompleteMarker(directory))
		{
			entry.blocker = Blocker::UpdateIncomplete;
			entry.detail = std::move(*incomplete);
			entry.entryPath.clear();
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
			// 普通安装的插件目录不能是符号链接或目录联接：否则宿主会从插件根目录之外加载程序、写入数据。
			// 开发时想从别处加载，用 --plugin-dev-dir（那条路径允许联接）。
			if (iterator->symlink_status(ignored).type() != fs::file_type::directory) continue;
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

	void MarkBuiltinConflicts(std::vector<CatalogEntry>& thirdParty, const std::vector<CatalogEntry>& builtins)
	{
		const auto takenByBuiltin = [&builtins](const CatalogEntry& entry)
		{
			return std::any_of(builtins.begin(), builtins.end(),
				[&entry](const CatalogEntry& builtin) { return EqualsIgnoreCase(builtin.id, entry.id); });
		};
		// 内置插件按需在 Inkeys\Plugin\<ID>\Data 存设置取值：这样的目录没有 plugin.json，不是第三方插件，不列出。
		std::erase_if(thirdParty, [&](const CatalogEntry& entry) { return entry.manifestMissing && takenByBuiltin(entry); });
		for (CatalogEntry& entry : thirdParty)
		{
			if (entry.blocker != Blocker::None) continue;
			if (!takenByBuiltin(entry)) continue;
			entry.blocker = Blocker::BuiltinConflict;
			entry.detail.clear();
		}
	}

	StartupLoadPlan PlanStartupLoad(const std::vector<CatalogEntry>& builtins, std::vector<CatalogEntry>& thirdParty,
		const std::vector<std::string>& enabledIds, bool loadThirdParty)
	{
		StartupLoadPlan plan;
		// 内置插件没有启用开关：清单层面没问题、有代码的一律加载。
		for (const CatalogEntry& builtin : builtins)
			if (builtin.blocker == Blocker::None && builtin.hasCode) plan.builtin.push_back(builtin.id);
		if (!loadThirdParty) return plan;
		// 先标同名再排依赖：同名的目录不进候选，依赖它的插件按“依赖缺失”处理。
		MarkBuiltinConflicts(thirdParty, builtins);
		plan.thirdParty = PlanLoad(thirdParty, enabledIds);
		return plan;
	}

	void MarkIncompleteUpdates(std::vector<CatalogEntry>& entries,
		const std::vector<std::pair<std::string, std::string>>& failures)
	{
		for (CatalogEntry& entry : entries)
			for (const auto& [id, reason] : failures)
			{
				if (!EqualsIgnoreCase(id, entry.id)) continue;
				// 目录里的文件已不可信：覆盖原有的阻止原因，也不留入口路径。
				entry.blocker = Blocker::UpdateIncomplete;
				entry.detail = reason;
				entry.entryPath.clear();
				break;
			}
	}

	StagedResult ApplyStagedUpdate(const fs::path& pluginDirectory, std::string& detail, std::vector<std::string>* warnings)
	{
		detail.clear();
		const auto warn = [warnings](std::string text) { if (warnings) warnings->push_back(std::move(text)); };
		std::error_code error;
		const fs::path staged = pluginDirectory / StagedDirectoryName;
		// .staged 本身是符号链接或目录联接：不跟进去，整体拒绝（否则会把插件目录之外的文件“移入”插件目录）。
		const fs::file_type stagedType = fs::symlink_status(staged, error).type();
		if (stagedType == fs::file_type::symlink || stagedType == fs::file_type::junction)
		{
			detail = "reparse point";
			return StagedResult::Rejected;
		}
		if (stagedType != fs::file_type::directory) return StagedResult::Nothing;
		if (fs::is_empty(staged, error))
		{
			fs::remove(staged, error);
			return StagedResult::Nothing;
		}

		// 先把要移动的文件列出来。暂存目录里出现符号链接或目录联接就整体拒绝：
		// 它们可能把“移入插件目录”变成写到别处，正常的更新包里不会有这种东西。
		// 枚举不跳过任何东西：无权访问的子目录、中途或最后一次前进时的错误都意味着列出来的只是一部分，整批拒绝。
		fs::recursive_directory_iterator iterator(staged, fs::directory_options::none, error);
		if (error) { detail = ErrorText(error); return StagedResult::Rejected; }
		std::vector<fs::path> files;
		for (const fs::recursive_directory_iterator end; iterator != end; iterator.increment(error))
		{
			if (error) break;
			std::error_code statusError;
			const fs::file_type type = iterator->symlink_status(statusError).type();
			if (statusError || type == fs::file_type::symlink || type == fs::file_type::junction)
			{
				detail = "reparse point";
				return StagedResult::Rejected;
			}
			if (type == fs::file_type::regular) files.push_back(iterator->path());
		}
		// increment 出错时迭代器会变成末尾，循环条件看不出来，这里补查。
		if (error) { detail = ErrorText(error); return StagedResult::Rejected; }

		// 暂存内容必须是同一个插件的合法新版本，否则原样保留、不动现有文件。
		const auto name = AsciiName(pluginDirectory.filename());
		const auto text = ReadManifestFile(staged / ManifestFileName);
		const ManifestResult parsed = text ? ParseManifest(*text) : ManifestResult{};
		if (!name || !parsed.manifest || !EqualsIgnoreCase(parsed.manifest->id, *name))
		{
			detail = "plugin.json";
			return StagedResult::Rejected;
		}
		// 清单最后移：中途失败而回滚又没完成时，.staged 里仍有清单，宿主还认得出这是本插件的更新。
		std::stable_partition(files.begin(), files.end(), [&staged](const fs::path& file)
			{ return file != staged / ManifestFileName; });

		// 先全部检查一遍再动手：目标路径上不得有重解析点，不得被目录等占住，也不得占用宿主自用的名字。
		// 这一步失败时一个文件都没动。
		struct Move
		{
			fs::path source;
			fs::path target;
			fs::path relative;
			bool replaced = false; // 目标处原来有旧文件
		};
		std::vector<Move> moves;
		bool anyReplaced = false;
		for (const fs::path& file : files)
		{
			// 只做字面上的相对路径计算，不解析链接；结果里不允许出现 ".."。
			const fs::path relative = file.lexically_relative(staged);
			if (relative.empty() || *relative.begin() == "..") { detail = "path"; return StagedResult::Rejected; }
			// 用户数据目录永远不被更新覆盖。
			const auto top = AsciiName(*relative.begin());
			if (top && EqualsIgnoreCase(*top, "Data")) continue;
			// .staged、备份目录、“更新不完整”标记归宿主所有，更新包不能写到这些位置。
			if (top && IsReservedTopName(*top)) { detail = Utf8Path(relative); return StagedResult::Rejected; }
			const ContainedPath contained = CheckContainedPath(pluginDirectory, relative, fs::file_type::regular, true);
			if (contained == ContainedPath::ReparsePoint) { detail = "reparse point"; return StagedResult::Rejected; }
			if (contained != ContainedPath::Ok) { detail = Utf8Path(relative); return StagedResult::Rejected; }
			Move move;
			move.source = file;
			move.relative = relative;
			move.target = pluginDirectory / relative;
			std::error_code statusError;
			move.replaced = fs::symlink_status(move.target, statusError).type() == fs::file_type::regular;
			anyReplaced |= move.replaced;
			moves.push_back(std::move(move));
		}

		// 首次改动之前为备份取得独占位置：在插件目录下新建一个本次独有的目录（只在真的新建成功时才用它，
		// 同名的东西已存在就换个名字、不碰它）。旧文件按相对路径移进去，不会与任何更新目标或插件原有文件撞名。
		fs::path backupRoot;
		if (anyReplaced)
		{
			const auto tick = static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count());
			for (unsigned attempt = 0; attempt < 16 && backupRoot.empty(); ++attempt)
			{
				fs::path candidate = pluginDirectory / (L".staged-backup-" + std::to_wstring(_getpid()) + L"-" + std::to_wstring(tick + attempt));
				std::error_code createError;
				if (fs::create_directory(candidate, createError)) backupRoot = std::move(candidate);
				else if (createError) { detail = ErrorText(createError); return StagedResult::Failed; }
			}
			if (backupRoot.empty()) { detail = "backup"; return StagedResult::Failed; }
		}

		// 逐个替换：旧文件先移进备份目录，再把新文件移入。任一步失败就逐项回滚——新文件放回 .staged、
		// 旧文件放回原位、本次新建的目录删掉；回滚完成则目录仍是旧版本，.staged 保留待下次再试。
		std::vector<fs::path> createdDirectories; // 由浅到深
		std::size_t done = 0;                     // 已完成替换的项数
		bool currentBackedUp = false;             // moves[done] 的旧文件已移到备份，新文件还没移入
		const auto backupOf = [&backupRoot](const Move& move) { return backupRoot / move.relative; };
		const auto fail = [&](std::string reason)
		{
			detail = std::move(reason);
			bool restored = true;
			std::error_code undoError;
			if (currentBackedUp)
			{
				fs::rename(backupOf(moves[done]), moves[done].target, undoError);
				if (undoError) restored = false;
			}
			for (std::size_t index = done; index-- > 0;)
			{
				const Move& move = moves[index];
				fs::rename(move.target, move.source, undoError);
				// 新文件挪不回去时，不能再把旧文件盖回来（会丢掉新文件、让下次的更新残缺），只能报告回滚失败。
				if (undoError) { restored = false; continue; }
				if (!move.replaced) continue;
				fs::rename(backupOf(move), move.target, undoError);
				if (undoError) restored = false;
			}
			// 只删空目录：回滚失败时里面可能还留着文件，删不掉正好保留。删不掉记一条警告，不影响结果判定。
			for (auto directory = createdDirectories.rbegin(); directory != createdDirectories.rend(); ++directory)
			{
				fs::remove(*directory, undoError);
				if (undoError) warn("回滚时没能删除新建的目录 " + Utf8Path(*directory) + "（" + ErrorText(undoError) + "）");
			}
			if (restored)
			{
				if (!backupRoot.empty())
				{
					fs::remove_all(backupRoot, undoError);
					if (undoError) warn("回滚后没能删除备份目录 " + Utf8Path(backupRoot.filename()) + "（" + ErrorText(undoError) + "）");
				}
				return StagedResult::Failed;
			}
			// 回滚没完成：备份目录里还有旧文件，保留它；写下标记，之后的扫描与开发加载都按“更新不完整”阻止，
			// 直到下一次完整替换成功。
			detail += "; rollback failed";
			WriteIncompleteMarker(pluginDirectory, detail, warnings);
			return StagedResult::RollbackFailed;
		};
		for (; done < moves.size(); ++done)
		{
			Move& move = moves[done];
			// 先记下将要新建的各级目录再建：create_directories 中途失败时，已经建出的上级目录也在回滚清单里。
			std::vector<fs::path> missing;
			for (fs::path directory = move.target.parent_path(); directory != pluginDirectory && directory.has_relative_path()
				&& !fs::exists(directory, error); directory = directory.parent_path())
				missing.push_back(directory);
			createdDirectories.insert(createdDirectories.end(), missing.rbegin(), missing.rend());
			fs::create_directories(move.target.parent_path(), error);
			if (error) return fail(ErrorText(error));
			if (move.replaced)
			{
				const fs::path backup = backupOf(move);
				// 备份目录是本次刚新建的，里面的子目录也由这里新建。
				fs::create_directories(backup.parent_path(), error);
				if (error) return fail(ErrorText(error));
				fs::rename(move.target, backup, error);
				if (error) return fail(ErrorText(error));
				currentBackedUp = true;
			}
			fs::rename(move.source, move.target, error);
			if (error) return fail(ErrorText(error));
			currentBackedUp = false;
		}
		// 全部成功：删掉备份与 .staged，之前留下的“更新不完整”标记作废。这些清理失败只记警告，不影响新版本运行。
		if (!backupRoot.empty())
		{
			fs::remove_all(backupRoot, error);
			if (error) warn("更新已应用，但没能删除备份目录 " + Utf8Path(backupRoot.filename()) + "（" + ErrorText(error) + "）");
		}
		fs::remove_all(staged, error);
		if (error) warn("更新已应用，但没能删除 .staged（" + ErrorText(error) + "）");
		const fs::path marker = pluginDirectory / IncompleteMarkerName;
		std::error_code markerError;
		if (fs::symlink_status(marker, markerError).type() != fs::file_type::not_found)
		{
			fs::remove(marker, markerError);
			if (markerError) warn("更新已应用，但没能删除“更新不完整”标记（" + ErrorText(markerError) + "）");
		}
		return StagedResult::Applied;
	}
}
