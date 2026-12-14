module;

#include <json/json.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

module Inkeys.Plugin.Manifest;

namespace Inkeys::Plugin
{
	namespace
	{
		constexpr std::size_t MaxIdLength = 128;
		constexpr std::size_t MaxRelativePathLength = 240;
		constexpr std::uint32_t MaxVersionPart = 999999;

		// 是否为合法的 UTF-8（拒绝过长编码、代理区与超出 U+10FFFF 的码点）。
		// 清单里的路径之后会按 UTF-8 转成宽字符路径，非法字节在那一步会抛异常，所以在入口就挡掉。
		bool IsWellFormedUtf8(std::string_view text) noexcept
		{
			std::size_t i = 0;
			while (i < text.size())
			{
				const auto lead = static_cast<unsigned char>(text[i]);
				std::size_t length = 0;
				std::uint32_t code = 0;
				if (lead < 0x80) { ++i; continue; }
				else if ((lead & 0xE0) == 0xC0) { length = 2; code = lead & 0x1F; }
				else if ((lead & 0xF0) == 0xE0) { length = 3; code = lead & 0x0F; }
				else if ((lead & 0xF8) == 0xF0) { length = 4; code = lead & 0x07; }
				else return false;
				if (i + length > text.size()) return false;
				for (std::size_t k = 1; k < length; ++k)
				{
					const auto next = static_cast<unsigned char>(text[i + k]);
					if ((next & 0xC0) != 0x80) return false;
					code = (code << 6) | (next & 0x3F);
				}
				if ((length == 2 && code < 0x80) || (length == 3 && code < 0x800) || (length == 4 && code < 0x10000)) return false;
				if (code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
				i += length;
			}
			return true;
		}

		char Lower(char c) noexcept
		{
			return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
		}
		bool EqualsIgnoreCase(std::string_view left, std::string_view right) noexcept
		{
			if (left.size() != right.size()) return false;
			for (std::size_t index = 0; index < left.size(); ++index)
				if (Lower(left[index]) != Lower(right[index])) return false;
			return true;
		}
		bool IsAlphaNumeric(char c) noexcept
		{
			return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
		}

		// 读一段十进制数字；不接受空串、前导正负号与过大的值。
		bool ReadNumber(std::string_view text, std::size_t& position, std::uint32_t& value) noexcept
		{
			const std::size_t begin = position;
			std::uint64_t number = 0;
			while (position < text.size() && text[position] >= '0' && text[position] <= '9')
			{
				number = number * 10 + static_cast<std::uint64_t>(text[position] - '0');
				if (number > MaxVersionPart) return false;
				++position;
			}
			if (position == begin) return false;
			value = static_cast<std::uint32_t>(number);
			return true;
		}

		// Windows 保留设备名不能当目录名的首段（CON.x 这类名字在部分系统上仍被当作设备）。
		bool IsReservedDeviceName(std::string_view segment) noexcept
		{
			static constexpr std::array<std::string_view, 4> Fixed{ "con", "prn", "aux", "nul" };
			for (const auto name : Fixed) if (EqualsIgnoreCase(segment, name)) return true;
			if (segment.size() == 4 && segment[3] >= '1' && segment[3] <= '9')
				return EqualsIgnoreCase(segment.substr(0, 3), "com") || EqualsIgnoreCase(segment.substr(0, 3), "lpt");
			return false;
		}

		ManifestResult Fail(ManifestError error, std::string detail)
		{
			ManifestResult result;
			result.error = error;
			result.detail = std::move(detail);
			return result;
		}

		// 可选字符串字段：缺省视为空串；存在但不是字符串则报错。
		bool ReadOptionalString(const Json::Value& root, const char* key, std::string& value)
		{
			if (!root.isMember(key) || root[key].isNull()) return true;
			if (!root[key].isString()) return false;
			value = root[key].asString();
			return true;
		}

		// UTF-8 文本的字符数（码点数）：后续字节不计。
		std::size_t CharacterCount(std::string_view text) noexcept
		{
			std::size_t count = 0;
			for (const char c : text)
				if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++count;
			return count;
		}

		// 依赖里的版本要求：">=x.y.z" 或 "x.y.z"，两者含义相同（不低于该版本）。
		bool ParseMinimumVersion(std::string_view text, std::optional<Version>& minimum)
		{
			if (text.empty()) { minimum.reset(); return true; }
			if (text.substr(0, 2) == ">=") text.remove_prefix(2);
			while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
			const auto parsed = ParseVersion(text);
			if (!parsed) return false;
			minimum = *parsed;
			return true;
		}
	}

	std::optional<Version> ParseVersion(std::string_view text, bool allowSuffix)
	{
		Version version;
		std::size_t position = 0;
		if (!ReadNumber(text, position, version.major)) return std::nullopt;
		if (position >= text.size() || text[position++] != '.') return std::nullopt;
		if (!ReadNumber(text, position, version.minor)) return std::nullopt;
		if (position >= text.size() || text[position++] != '.') return std::nullopt;
		if (!ReadNumber(text, position, version.patch)) return std::nullopt;
		if (position == text.size()) return version;
		// 数字部分之后只允许 '-' 起头的后缀，且仅在调用方明确允许时接受。
		if (allowSuffix && text[position] == '-') return version;
		return std::nullopt;
	}

	std::string FormatVersion(Version version)
	{
		return std::to_string(version.major) + "." + std::to_string(version.minor) + "." + std::to_string(version.patch);
	}

	bool IsValidPluginId(std::string_view id)
	{
		if (id.empty() || id.size() > MaxIdLength) return false;
		// 官方前缀保留给宿主自己的组件与服务。
		if (id.size() >= 7 && EqualsIgnoreCase(id.substr(0, 7), "inkeys.")) return false;
		std::size_t segments = 0;
		std::size_t begin = 0;
		while (true)
		{
			const std::size_t end = id.find('.', begin);
			const auto segment = id.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
			if (segment.empty()) return false;
			for (const char c : segment)
				if (!IsAlphaNumeric(c) && c != '-' && c != '_') return false;
			if (segments == 0 && IsReservedDeviceName(segment)) return false;
			// 第一段 Component 留给宿主的内置扩展组件（Component.ShortcutButton.<组>.<名>）：
			// 插件组件的完整 ID 是“插件 ID.本地 ID”，不保留的话，插件能拼出与内置组件相同的 ID。
			if (segments == 0 && EqualsIgnoreCase(segment, "component")) return false;
			++segments;
			if (end == std::string_view::npos) break;
			begin = end + 1;
		}
		return segments >= 2;
	}

	bool IsSafeRelativePath(std::string_view path)
	{
		if (path.empty() || path.size() > MaxRelativePathLength) return false;
		if (!IsWellFormedUtf8(path)) return false;
		std::size_t begin = 0;
		while (true)
		{
			const std::size_t end = path.find_first_of("/\\", begin);
			const auto segment = path.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
			// 空段覆盖了以分隔符开头（根路径、UNC）与连续分隔符两种情况。
			if (segment.empty() || segment == "." || segment == "..") return false;
			if (segment.back() == ' ' || segment.back() == '.') return false;
			for (const char c : segment)
			{
				const auto u = static_cast<unsigned char>(c);
				if (u < 0x20) return false;
				// ':' 同时挡住盘符与备用数据流。
				if (c == '<' || c == '>' || c == ':' || c == '"' || c == '|' || c == '?' || c == '*') return false;
			}
			if (end == std::string_view::npos) break;
			begin = end + 1;
		}
		return true;
	}

	ManifestResult ParseManifest(std::string_view jsonUtf8)
	{
		if (jsonUtf8.size() >= 3 && jsonUtf8.substr(0, 3) == "\xEF\xBB\xBF") jsonUtf8.remove_prefix(3);

		// jsoncpp 不校验字符串里的字节；清单里的文字与路径之后都按 UTF-8 使用，这里先整体确认。
		if (!IsWellFormedUtf8(jsonUtf8)) return Fail(ManifestError::NotJson, {});

		Json::Value root;
		try
		{
			Json::CharReaderBuilder builder;
			builder["collectComments"] = false;
			// 清单是不可信输入：嵌套过深时 jsoncpp 会抛异常而不是返回失败，这里收紧上限并接住。
			builder["stackLimit"] = 64;
			std::string errors;
			const std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
			if (!reader->parse(jsonUtf8.data(), jsonUtf8.data() + jsonUtf8.size(), &root, &errors) || !root.isObject())
				return Fail(ManifestError::NotJson, {});
		}
		catch (...)
		{
			return Fail(ManifestError::NotJson, {});
		}

		Manifest manifest;

		// 先看清单格式版本：高于宿主认识的版本时，后面的字段含义可能已变，不再继续解析。
		if (!root.isMember("manifestVersion") || !root["manifestVersion"].isInt())
			return Fail(ManifestError::UnsupportedManifestVersion, "manifestVersion");
		manifest.manifestVersion = root["manifestVersion"].asInt();
		if (manifest.manifestVersion < 1 || manifest.manifestVersion > SupportedManifestVersion)
			return Fail(ManifestError::UnsupportedManifestVersion, "manifestVersion");

		if (!root.isMember("id") || !root["id"].isString()) return Fail(ManifestError::MissingField, "id");
		manifest.id = root["id"].asString();
		if (!IsValidPluginId(manifest.id)) return Fail(ManifestError::InvalidId, "id");

		if (!root.isMember("name") || !root["name"].isString() || root["name"].asString().empty())
			return Fail(ManifestError::MissingField, "name");
		manifest.name = root["name"].asString();

		if (!root.isMember("version") || !root["version"].isString()) return Fail(ManifestError::MissingField, "version");
		if (const auto parsed = ParseVersion(root["version"].asString())) manifest.version = *parsed;
		else return Fail(ManifestError::InvalidVersion, "version");

		if (!root.isMember("sdk") || !root["sdk"].isString()) return Fail(ManifestError::MissingField, "sdk");
		if (const auto parsed = ParseVersion(root["sdk"].asString())) manifest.sdk = *parsed;
		else return Fail(ManifestError::InvalidVersion, "sdk");

		if (root.isMember("minHostVersion") && !root["minHostVersion"].isNull())
		{
			if (!root["minHostVersion"].isString()) return Fail(ManifestError::InvalidVersion, "minHostVersion");
			const auto parsed = ParseVersion(root["minHostVersion"].asString());
			if (!parsed) return Fail(ManifestError::InvalidVersion, "minHostVersion");
			manifest.minHostVersion = *parsed;
		}

		if (!ReadOptionalString(root, "description", manifest.description)) return Fail(ManifestError::InvalidField, "description");
		// 作者：数组，1–8 项，每项必有 name，email 选填。旧写法的 author（字符串）按未知字段忽略。
		if (root.isMember("authors") && !root["authors"].isNull())
		{
			const Json::Value& authors = root["authors"];
			if (!authors.isArray() || authors.empty() || authors.size() > MaxAuthors) return Fail(ManifestError::InvalidField, "authors");
			for (const Json::Value& item : authors)
			{
				Author author;
				if (!item.isObject() || !item.isMember("name") || !item["name"].isString() || item["name"].asString().empty())
					return Fail(ManifestError::InvalidField, "authors.name");
				author.name = item["name"].asString();
				if (!ReadOptionalString(item, "email", author.email) || CharacterCount(author.email) > MaxAuthorEmailLength)
					return Fail(ManifestError::InvalidField, "authors.email");
				manifest.authors.push_back(std::move(author));
			}
		}
		if (!ReadOptionalString(root, "url", manifest.url)) return Fail(ManifestError::InvalidField, "url");
		if (!ReadOptionalString(root, "icon", manifest.icon)) return Fail(ManifestError::InvalidField, "icon");
		if (!manifest.icon.empty() && !IsSafeRelativePath(manifest.icon)) return Fail(ManifestError::InvalidField, "icon");
		// 设置项声明文件：只在这里核对路径留在插件目录之内，文件内容由 Inkeys.Plugin.Settings 解析。
		if (!ReadOptionalString(root, "settings", manifest.settings)) return Fail(ManifestError::InvalidField, "settings");
		if (!manifest.settings.empty() && !IsSafeRelativePath(manifest.settings)) return Fail(ManifestError::InvalidField, "settings");

		// 入口
		{
			if (!root.isMember("entry") || !root["entry"].isObject()) return Fail(ManifestError::MissingField, "entry");
			const Json::Value& entry = root["entry"];
			if (!entry.isMember("type") || !entry["type"].isString()) return Fail(ManifestError::InvalidEntry, "entry.type");
			const std::string type = entry["type"].asString();
			if (type == "native") manifest.entryType = EntryType::Native;
			else if (type == "dotnet") manifest.entryType = EntryType::Dotnet;
			else if (type == "none") manifest.entryType = EntryType::None;
			else return Fail(ManifestError::InvalidEntry, "entry.type");

			if (manifest.entryType == EntryType::Native)
			{
				const std::pair<const char*, std::string*> paths[]{
					{ "win32", &manifest.entryWin32 }, { "x64", &manifest.entryX64 }, { "arm64", &manifest.entryArm64 } };
				bool any = false;
				for (const auto& [key, target] : paths)
				{
					if (!ReadOptionalString(entry, key, *target)) return Fail(ManifestError::InvalidEntry, std::string("entry.") + key);
					if (target->empty()) continue;
					// 入口路径必须留在插件目录之内。
					if (!IsSafeRelativePath(*target)) return Fail(ManifestError::InvalidEntry, std::string("entry.") + key);
					any = true;
				}
				if (!any) return Fail(ManifestError::InvalidEntry, "entry");
			}
			else if (manifest.entryType == EntryType::Dotnet)
			{
				// 托管程序集：必填，同样必须留在插件目录之内。一个 AnyCPU 程序集供三种架构共用。
				if (!ReadOptionalString(entry, "assembly", manifest.entryAssembly) || manifest.entryAssembly.empty()
					|| !IsSafeRelativePath(manifest.entryAssembly)) return Fail(ManifestError::InvalidEntry, "entry.assembly");
			}
		}

		if (root.isMember("dependencies") && !root["dependencies"].isNull())
		{
			if (!root["dependencies"].isArray()) return Fail(ManifestError::InvalidDependency, "dependencies");
			std::set<std::string> seen;
			for (const Json::Value& item : root["dependencies"])
			{
				if (!item.isObject() || !item.isMember("id") || !item["id"].isString())
					return Fail(ManifestError::InvalidDependency, "dependencies.id");
				Dependency dependency;
				dependency.id = item["id"].asString();
				// 不允许依赖自己，也不允许同一个依赖写两遍。
				if (!IsValidPluginId(dependency.id) || dependency.id == manifest.id || !seen.insert(dependency.id).second)
					return Fail(ManifestError::InvalidDependency, "dependencies.id");
				std::string range;
				if (!ReadOptionalString(item, "version", range) || !ParseMinimumVersion(range, dependency.minimumVersion))
					return Fail(ManifestError::InvalidDependency, "dependencies.version");
				if (item.isMember("required") && !item["required"].isNull())
				{
					if (!item["required"].isBool()) return Fail(ManifestError::InvalidDependency, "dependencies.required");
					dependency.required = item["required"].asBool();
				}
				manifest.dependencies.push_back(std::move(dependency));
			}
		}

		if (root.isMember("capabilities") && !root["capabilities"].isNull())
		{
			if (!root["capabilities"].isArray()) return Fail(ManifestError::InvalidField, "capabilities");
			for (const Json::Value& item : root["capabilities"])
			{
				if (!item.isString()) return Fail(ManifestError::InvalidField, "capabilities");
				manifest.capabilities.push_back(item.asString());
			}
		}

		// contributes 留给后续版本解释，这里只要求它是对象。
		if (root.isMember("contributes") && !root["contributes"].isNull() && !root["contributes"].isObject())
			return Fail(ManifestError::InvalidField, "contributes");

		if (root.isMember("locales") && !root["locales"].isNull())
		{
			if (!root["locales"].isObject()) return Fail(ManifestError::InvalidField, "locales");
			for (const auto& tag : root["locales"].getMemberNames())
			{
				const Json::Value& item = root["locales"][tag];
				LocalizedText text;
				if (!item.isObject() || !ReadOptionalString(item, "name", text.name)
					|| !ReadOptionalString(item, "description", text.description))
					return Fail(ManifestError::InvalidField, "locales");
				manifest.locales.emplace(tag, std::move(text));
			}
		}

		ManifestResult result;
		result.manifest = std::move(manifest);
		return result;
	}

	const std::string& EntryPathFor(const Manifest& manifest, Architecture architecture) noexcept
	{
		switch (architecture)
		{
		case Architecture::X86: return manifest.entryWin32;
		case Architecture::X64: return manifest.entryX64;
		default: return manifest.entryArm64;
		}
	}

	std::string_view PrimaryLanguage(std::string_view tag) noexcept
	{
		return tag.substr(0, tag.find('-'));
	}

	LocalizedText LocalizedTextFor(const Manifest& manifest, std::string_view languageTag)
	{
		// 逐项回落：某种语言只翻译了名称时，说明继续往下找（同主语言，再到清单顶层）。
		const auto pick = [&](std::string LocalizedText::* field, const std::string& fallback)
		{
			// 一、完全相同的语言标记。
			for (const auto& [tag, localized] : manifest.locales)
				if (EqualsIgnoreCase(tag, languageTag) && !(localized.*field).empty()) return localized.*field;
			// 二、同主语言的任一项（按语言标记的字典序取第一个）。
			const std::string_view primary = PrimaryLanguage(languageTag);
			if (!primary.empty())
				for (const auto& [tag, localized] : manifest.locales)
					if (EqualsIgnoreCase(PrimaryLanguage(tag), primary) && !(localized.*field).empty()) return localized.*field;
			// 三、清单顶层。
			return fallback;
		};
		return { pick(&LocalizedText::name, manifest.name), pick(&LocalizedText::description, manifest.description) };
	}

	AbiCompatibility CheckAbi(Version pluginSdk, Version hostAbi) noexcept
	{
		if (pluginSdk.major != hostAbi.major) return AbiCompatibility::MajorMismatch;
		if (hostAbi.major == 0)
			return pluginSdk.minor == hostAbi.minor ? AbiCompatibility::Compatible : AbiCompatibility::UnfrozenMinorMismatch;
		return pluginSdk.minor <= hostAbi.minor ? AbiCompatibility::Compatible : AbiCompatibility::MinorTooNew;
	}

	LoadPlan ResolveLoadOrder(const std::vector<LoadCandidate>& candidates)
	{
		LoadPlan plan;
		// std::map 按 ID 排序，后面“取第一个符合条件的”即得到稳定的字典序结果。
		std::map<std::string, const LoadCandidate*> remaining;
		for (const auto& candidate : candidates) remaining.emplace(candidate.id, &candidate);

		// 参数按值传入：调用方常常传的是 remaining 里某个键的引用，而这里要把该键擦掉。
		const auto reject = [&](const std::string id, DependencyProblem problem, const std::string because)
		{
			plan.rejected.emplace_back(id, problem);
			plan.rejectedBecause[id] = because;
			remaining.erase(id);
		};

		// 第一遍：反复剔除必选依赖缺失或版本过低的插件，直到不再变化（剔除会连带影响依赖它的插件）。
		for (bool changed = true; changed;)
		{
			changed = false;
			for (auto iterator = remaining.begin(); iterator != remaining.end();)
			{
				const auto current = iterator++;
				for (const auto& dependency : current->second->dependencies)
				{
					if (!dependency.required) continue;
					const auto found = remaining.find(dependency.id);
					if (found == remaining.end())
					{
						reject(current->first, DependencyProblem::Missing, dependency.id);
						changed = true;
						break;
					}
					if (dependency.minimumVersion && found->second->version < *dependency.minimumVersion)
					{
						reject(current->first, DependencyProblem::TooOld, dependency.id);
						changed = true;
						break;
					}
				}
				if (changed) break; // 迭代器可能已失效，从头再来
			}
		}

		// 第二遍：按依赖顺序逐个放入。每次优先挑“必选与可选依赖都已就位”的，其次挑“必选依赖已就位”的。
		std::set<std::string> placed;
		while (!remaining.empty())
		{
			const std::string* preferred = nullptr;
			const std::string* eligible = nullptr;
			for (const auto& [id, candidate] : remaining)
			{
				bool requiredReady = true;
				bool optionalReady = true;
				for (const auto& dependency : candidate->dependencies)
				{
					if (placed.contains(dependency.id)) continue;
					if (dependency.required) { requiredReady = false; break; }
					// 可选依赖只有在它本身也待加载时才值得等。
					if (remaining.contains(dependency.id)) optionalReady = false;
				}
				if (!requiredReady) continue;
				if (!eligible) eligible = &id;
				if (optionalReady) { preferred = &id; break; }
			}
			const std::string* next = preferred ? preferred : eligible;
			if (!next)
			{
				// 剩下的每一个都在等别的必选依赖：它们处于依赖环上，或依赖环上的插件。
				const auto stuck = remaining;
				for (const auto& [id, candidate] : stuck)
				{
					std::string because;
					for (const auto& dependency : candidate->dependencies)
						if (dependency.required && !placed.contains(dependency.id)) { because = dependency.id; break; }
					reject(id, DependencyProblem::Cycle, because);
				}
				break;
			}
			const std::string id = *next;
			plan.order.push_back(id);
			placed.insert(id);
			remaining.erase(id);
		}
		return plan;
	}
}
