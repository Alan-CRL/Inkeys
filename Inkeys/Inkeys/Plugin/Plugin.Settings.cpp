module;

#include <windows.h>

#include <json/json.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

module Inkeys.Plugin.Settings;

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;

namespace Inkeys::Plugin
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr std::size_t MaxSettingValuesBytes = 4 * 1024 * 1024; // 取值文件的读取上限
		constexpr std::size_t MaxTextVariants = 64;                    // 一段文字最多给出多少种语言
		constexpr std::size_t MaxLanguageTagLength = 35;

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
		// UTF-8 序列的字节数；首字节不合法时按 1 处理（调用方已另行校验过整段文本）。
		std::size_t SequenceLength(unsigned char lead) noexcept
		{
			if (lead < 0x80) return 1;
			if ((lead >> 5) == 0x6) return 2;
			if ((lead >> 4) == 0xE) return 3;
			if ((lead >> 3) == 0x1E) return 4;
			return 1;
		}

		bool IsValidUtf8(std::string_view text) noexcept
		{
			if (text.empty()) return true;
			return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) > 0;
		}

		// 文字进界面之前的清理：控制字符换成空格（说明类文字保留换行），超长的截掉。
		std::string CleanText(std::string_view text, std::size_t maxUnits, bool keepNewline)
		{
			std::string cleaned = TruncateUtf16(text, maxUnits);
			for (char& c : cleaned)
			{
				const auto u = static_cast<unsigned char>(c);
				if ((u < 0x20 && !(keepNewline && c == '\n')) || u == 0x7F) c = ' ';
			}
			return cleaned;
		}

		// 读一段可多语言的文字：字符串，或“语言标记 → 字符串”的对象。类型不对返回假。
		bool ReadText(const Json::Value& node, std::size_t maxUnits, bool keepNewline, SettingText& text)
		{
			text.variants.clear();
			if (node.isString())
			{
				text.variants.emplace_back(std::string(), CleanText(node.asString(), maxUnits, keepNewline));
				return true;
			}
			if (!node.isObject() || node.empty() || node.size() > MaxTextVariants) return false;
			// jsoncpp 按键名的字典序给出成员，“第一项”因此是字典序最小的语言标记。
			for (const std::string& tag : node.getMemberNames())
			{
				if (tag.empty() || tag.size() > MaxLanguageTagLength || !node[tag].isString()) return false;
				text.variants.emplace_back(tag, CleanText(node[tag].asString(), maxUnits, keepNewline));
			}
			return true;
		}

		// 必填的文字：每一种语言都不能是空串。
		bool HasContent(const SettingText& text) noexcept
		{
			if (text.variants.empty()) return false;
			for (const auto& [tag, value] : text.variants)
				if (value.empty()) return false;
			return true;
		}

		// 有限的数（整数或小数都算），布尔与字符串不算。
		bool ReadFinite(const Json::Value& node, double& value)
		{
			if (!node.isNumeric()) return false;
			value = node.asDouble();
			return std::isfinite(value);
		}

		std::optional<SettingType> TypeFromName(std::string_view name) noexcept
		{
			static constexpr std::pair<std::string_view, SettingType> Names[]{
				{ "section", SettingType::Section }, { "note", SettingType::Note }, { "toggle", SettingType::Toggle },
				{ "select", SettingType::Select }, { "slider", SettingType::Slider }, { "integer", SettingType::Integer },
				{ "number", SettingType::Number }, { "text", SettingType::Text }, { "button", SettingType::Button } };
			for (const auto& [text, type] : Names)
				if (text == name) return type;
			return std::nullopt;
		}

		bool ParseJsonObject(std::string_view jsonUtf8, Json::Value& root)
		{
			if (jsonUtf8.size() >= 3 && jsonUtf8.substr(0, 3) == "\xEF\xBB\xBF") jsonUtf8.remove_prefix(3);
			// jsoncpp 不校验字符串里的字节，这里先整体确认是合法的 UTF-8，后面的文字才能放心交给界面。
			if (!IsValidUtf8(jsonUtf8)) return false;
			try
			{
				Json::CharReaderBuilder builder;
				builder["collectComments"] = false;
				// 声明文件与取值文件都是不可信输入：嵌套过深时 jsoncpp 会抛异常而不是返回失败，这里收紧上限并接住。
				builder["stackLimit"] = 64;
				std::string errors;
				const std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
				return reader->parse(jsonUtf8.data(), jsonUtf8.data() + jsonUtf8.size(), &root, &errors) && root.isObject();
			}
			catch (...)
			{
				return false;
			}
		}

		// 把 JSON 里的值按条目的取值类型读出来；类型不符返回空。
		std::optional<SettingValue> ValueFromJson(SettingValueKind kind, const Json::Value& node)
		{
			switch (kind)
			{
			case SettingValueKind::Bool:
				if (node.isBool()) return SettingValue::Bool(node.asBool());
				break;
			case SettingValueKind::Int:
				if (node.isInt64()) return SettingValue::Int(node.asInt64());
				break;
			case SettingValueKind::Number:
				if (double number = 0; ReadFinite(node, number)) return SettingValue::Number(number);
				break;
			case SettingValueKind::String:
				if (node.isString()) return SettingValue::String(node.asString());
				break;
			default:
				break;
			}
			return std::nullopt;
		}

		Json::Value ValueToJson(const SettingValue& value)
		{
			switch (value.kind)
			{
			case SettingValueKind::Bool: return Json::Value(value.boolean);
			case SettingValueKind::Int: return Json::Value(static_cast<Json::Int64>(value.integer));
			case SettingValueKind::Number: return Json::Value(value.number);
			case SettingValueKind::String: return Json::Value(value.text);
			default: return Json::Value();
			}
		}

		// 读整个文件，最多 limit 字节；读不出或超限都返回空。
		std::optional<std::string> ReadWholeFile(const fs::path& file, std::size_t limit)
		{
			std::ifstream stream(file, std::ios::binary);
			if (!stream) return std::nullopt;
			// 多读一个字节：靠它发现超限。
			std::string bytes(limit + 1, '\0');
			stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
			if (stream.bad()) return std::nullopt;
			const auto count = static_cast<std::size_t>(stream.gcount());
			if (count > limit) return std::nullopt;
			bytes.resize(count);
			return bytes;
		}

		// 读插件目录里的声明文件。路径须是插件目录内的安全相对路径；插件目录之内的每一级出现
		// 符号链接或目录联接时拒绝，免得被引到插件目录之外。插件目录本身不查（开发加载时它可以是联接）。
		std::optional<std::string> ReadDeclarationFile(const fs::path& pluginDirectory, std::string_view relativePathUtf8)
		{
			// IsSafeRelativePath 同时保证了它是合法的 UTF-8，下面的转换不会抛异常。
			if (!IsSafeRelativePath(relativePathUtf8)) return std::nullopt;
			// 路径是 UTF-8；直接用窄字符串构造 path 会按本地代码页解释，这里显式按 UTF-8 转换。
			const fs::path relative(std::u8string(relativePathUtf8.begin(), relativePathUtf8.end()));
			if (CheckContainedPath(pluginDirectory, relative, fs::file_type::regular) != ContainedPath::Ok) return std::nullopt;
			return ReadWholeFile(pluginDirectory / relative, MaxSettingsDeclarationBytes);
		}

		// 取值文件固定是 <插件目录>\Data\settings.json。宿主读写它之前确认 Data 与取值文件都不是符号链接或目录联接
		// （不存在则放行，写盘时新建），免得经它们读写插件目录之外的文件。插件目录本身不查（开发加载时它可以是联接）。
		bool ValuesFileContained(const fs::path& valuesFile)
		{
			const fs::path data = valuesFile.parent_path();
			return CheckContainedPath(data.parent_path(), data.filename() / valuesFile.filename(), fs::file_type::regular, true)
				== ContainedPath::Ok;
		}

		// 先写临时文件再替换：中途失败时原文件保持完好。
		bool WriteFileAtomically(const fs::path& file, std::string_view text) noexcept
		{
			try
			{
				std::error_code error;
				fs::create_directories(file.parent_path(), error);
				fs::path temporary = file;
				temporary += L".tmp";
				// 临时文件独占新建：同名的东西已经存在（上次遗留，或是指向别处的链接）时先删掉它本身再建，
				// 不会顺着链接改写别处的文件；删不掉（例如是个目录）就放弃这次写盘。
				HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (handle == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS && DeleteFileW(temporary.c_str()))
					handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (handle == INVALID_HANDLE_VALUE) return false;
				bool written = true;
				for (std::size_t offset = 0; written && offset < text.size();)
				{
					DWORD count = 0;
					const std::size_t remaining = text.size() - offset;
					const DWORD chunk = remaining > 0x100000 ? 0x100000 : static_cast<DWORD>(remaining);
					written = WriteFile(handle, text.data() + offset, chunk, &count, nullptr) && count > 0;
					offset += count;
				}
				written = written && FlushFileBuffers(handle);
				CloseHandle(handle);
				if (written && MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
					return true;
				(void)DeleteFileW(temporary.c_str());
				return false;
			}
			catch (...) { return false; }
		}

		SettingsDeclarationResult Fail(SettingsDeclarationError error, std::string detail)
		{
			SettingsDeclarationResult result;
			result.error = error;
			result.detail = std::move(detail);
			return result;
		}

		// 只保留能写给对应条目、且与默认值不同的项。
		SettingValues Normalize(const SettingsDeclaration& declaration, const SettingValues& values)
		{
			SettingValues kept;
			for (const SettingItem& item : declaration.items)
			{
				if (item.id.empty()) continue;
				const auto found = values.find(item.id);
				if (found == values.end() || ValidateSettingValue(item, found->second) != SettingsResult::Ok) continue;
				if (found->second != item.defaultValue) kept.emplace(item.id, found->second);
			}
			return kept;
		}
	}

	std::size_t Utf16Length(std::string_view utf8) noexcept
	{
		std::size_t units = 0;
		for (std::size_t index = 0; index < utf8.size();)
		{
			const std::size_t length = SequenceLength(static_cast<unsigned char>(utf8[index]));
			units += length == 4 ? 2 : 1; // 四字节序列对应一对代理项
			index += length;
		}
		return units;
	}

	std::string TruncateUtf16(std::string_view utf8, std::size_t maxUnits)
	{
		std::size_t units = 0;
		std::size_t index = 0;
		while (index < utf8.size())
		{
			const std::size_t length = SequenceLength(static_cast<unsigned char>(utf8[index]));
			const std::size_t cost = length == 4 ? 2 : 1;
			if (units + cost > maxUnits || index + length > utf8.size()) break;
			units += cost;
			index += length;
		}
		return std::string(utf8.substr(0, index));
	}

	std::string ResolveSettingText(const SettingText& text, std::string_view languageTag)
	{
		if (text.variants.empty()) return {};
		// 一、当前界面语言。
		for (const auto& [tag, value] : text.variants)
			if (!tag.empty() && EqualsIgnoreCase(tag, languageTag)) return value;
		// 二、同主语言的任一项（zh-HK 找不到时用 zh-CN、zh-TW 等）。
		const std::string_view primary = PrimaryLanguage(languageTag);
		if (!primary.empty())
			for (const auto& [tag, value] : text.variants)
				if (!tag.empty() && EqualsIgnoreCase(PrimaryLanguage(tag), primary)) return value;
		// 三、en-US。
		for (const auto& [tag, value] : text.variants)
			if (EqualsIgnoreCase(tag, "en-US")) return value;
		// 四、第一项（声明里写成单个字符串时也走到这里）。
		return text.variants.front().second;
	}

	SettingValueKind ValueKindOf(SettingType type) noexcept
	{
		switch (type)
		{
		case SettingType::Toggle: return SettingValueKind::Bool;
		case SettingType::Integer: return SettingValueKind::Int;
		case SettingType::Slider:
		case SettingType::Number: return SettingValueKind::Number;
		case SettingType::Select:
		case SettingType::Text: return SettingValueKind::String;
		default: return SettingValueKind::None;
		}
	}

	bool IsValidSettingItemId(std::string_view id) noexcept
	{
		if (id.empty() || id.size() > MaxSettingIdLength) return false;
		for (const char c : id)
		{
			const bool alphaNumeric = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
			if (!alphaNumeric && c != '-' && c != '_') return false;
		}
		return true;
	}

	SettingsResult ValidateSettingValue(const SettingItem& item, const SettingValue& value) noexcept
	{
		const SettingValueKind kind = ValueKindOf(item.type);
		if (kind == SettingValueKind::None || value.kind != kind) return SettingsResult::TypeMismatch;
		switch (item.type)
		{
		case SettingType::Integer:
			return value.integer >= item.minimumInt && value.integer <= item.maximumInt ? SettingsResult::Ok : SettingsResult::OutOfRange;
		case SettingType::Slider:
		case SettingType::Number:
			// NaN 与任何数比较都为假，这里顺带把它和无穷一起挡掉。
			return std::isfinite(value.number) && value.number >= item.minimum && value.number <= item.maximum
				? SettingsResult::Ok : SettingsResult::OutOfRange;
		case SettingType::Select:
			for (const SettingOption& option : item.options)
				if (option.value == value.text) return SettingsResult::Ok;
			return SettingsResult::OutOfRange;
		case SettingType::Text:
			return Utf16Length(value.text) <= item.maxLength ? SettingsResult::Ok : SettingsResult::OutOfRange;
		default:
			return SettingsResult::Ok;
		}
	}

	SettingsDeclarationResult ParseSettingsDeclaration(std::string_view jsonUtf8)
	{
		if (jsonUtf8.size() > MaxSettingsDeclarationBytes + 3) return Fail(SettingsDeclarationError::Unreadable, {});
		Json::Value root;
		if (!ParseJsonObject(jsonUtf8, root)) return Fail(SettingsDeclarationError::NotJson, {});

		if (!root.isMember("version") || !root["version"].isInt() || root["version"].asInt() != SupportedSettingsVersion)
			return Fail(SettingsDeclarationError::UnsupportedVersion, "version");
		if (!root.isMember("items") || !root["items"].isArray() || root["items"].size() > MaxSettingItems)
			return Fail(SettingsDeclarationError::InvalidItems, "items");

		SettingsDeclaration declaration;
		std::set<std::string> seen;
		Json::ArrayIndex index = 0;
		for (const Json::Value& node : root["items"])
		{
			const std::string where = "items[" + std::to_string(index++) + "]";
			const auto fail = [&where](SettingsDeclarationError error, const char* field)
			{
				return Fail(error, *field ? where + "." + field : where);
			};
			if (!node.isObject()) return fail(SettingsDeclarationError::InvalidField, "");
			if (!node.isMember("type") || !node["type"].isString()) return fail(SettingsDeclarationError::UnknownType, "type");
			const auto type = TypeFromName(node["type"].asString());
			if (!type) return fail(SettingsDeclarationError::UnknownType, "type");

			SettingItem item;
			item.type = *type;

			// 读一段文字：缺失时按 required 决定是否报错；存在但类型不对一律报错。
			const auto readText = [&](const char* key, std::size_t maxUnits, bool keepNewline, bool required, SettingText& text)
				-> std::optional<SettingsDeclarationError>
			{
				if (!node.isMember(key) || node[key].isNull())
					return required ? std::optional(SettingsDeclarationError::MissingField) : std::nullopt;
				if (!ReadText(node[key], maxUnits, keepNewline, text)) return SettingsDeclarationError::InvalidField;
				if (required && !HasContent(text)) return SettingsDeclarationError::MissingField;
				return std::nullopt;
			};

			if (item.type == SettingType::Section)
			{
				if (const auto error = readText("title", MaxSettingTitleLength, false, true, item.title)) return fail(*error, "title");
				declaration.items.push_back(std::move(item));
				continue;
			}
			if (item.type == SettingType::Note)
			{
				if (const auto error = readText("text", MaxSettingDescriptionLength, true, true, item.description)) return fail(*error, "text");
				declaration.items.push_back(std::move(item));
				continue;
			}

			// 其余条目都有 ID、标题与选填的说明。
			if (!node.isMember("id") || !node["id"].isString()) return fail(SettingsDeclarationError::InvalidId, "id");
			item.id = node["id"].asString();
			if (!IsValidSettingItemId(item.id)) return fail(SettingsDeclarationError::InvalidId, "id");
			if (!seen.insert(item.id).second) return fail(SettingsDeclarationError::DuplicateId, "id");
			if (const auto error = readText("title", MaxSettingTitleLength, false, true, item.title)) return fail(*error, "title");
			if (const auto error = readText("description", MaxSettingDescriptionLength, true, false, item.description))
				return fail(*error, "description");

			const bool hasDefault = node.isMember("default") && !node["default"].isNull();
			switch (item.type)
			{
			case SettingType::Toggle:
				item.defaultValue = SettingValue::Bool(false);
				if (hasDefault)
				{
					if (!node["default"].isBool()) return fail(SettingsDeclarationError::InvalidDefault, "default");
					item.defaultValue.boolean = node["default"].asBool();
				}
				break;

			case SettingType::Select:
			{
				if (!node.isMember("options") || !node["options"].isArray() || node["options"].empty()
					|| node["options"].size() > MaxSettingOptions) return fail(SettingsDeclarationError::InvalidOptions, "options");
				std::set<std::string> values;
				for (const Json::Value& optionNode : node["options"])
				{
					if (!optionNode.isObject() || !optionNode.isMember("value") || !optionNode["value"].isString())
						return fail(SettingsDeclarationError::InvalidOptions, "options.value");
					SettingOption option;
					option.value = optionNode["value"].asString();
					// value 是保存与比较用的键：不能为空、不能含控制字符、不能重复。
					bool plain = !option.value.empty() && option.value.size() <= MaxSettingOptionValueBytes;
					for (const char c : option.value)
						if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) plain = false;
					if (!plain || !values.insert(option.value).second) return fail(SettingsDeclarationError::InvalidOptions, "options.value");
					if (optionNode.isMember("label") && !optionNode["label"].isNull())
					{
						if (!ReadText(optionNode["label"], MaxSettingLabelLength, false, option.label))
							return fail(SettingsDeclarationError::InvalidOptions, "options.label");
					}
					item.options.push_back(std::move(option));
				}
				item.defaultValue = SettingValue::String(item.options.front().value);
				if (hasDefault)
				{
					if (!node["default"].isString() || !values.contains(node["default"].asString()))
						return fail(SettingsDeclarationError::InvalidDefault, "default");
					item.defaultValue.text = node["default"].asString();
				}
				break;
			}

			case SettingType::Slider:
			case SettingType::Number:
			{
				for (const char* key : { "min", "max" })
				{
					if (!node.isMember(key) || node[key].isNull()) return fail(SettingsDeclarationError::MissingField, key);
					double& bound = key[1] == 'i' ? item.minimum : item.maximum;
					// 范围过大时界面控件按单精度处理会溢出，取整到 6 位小数也会失真，这里直接拒绝。
					if (!ReadFinite(node[key], bound) || bound < -1e15 || bound > 1e15)
						return fail(SettingsDeclarationError::InvalidField, key);
				}
				// 滑块两端重合时没法拖，要求 min < max；数字输入允许两端相等。
				if (item.minimum > item.maximum || (item.type == SettingType::Slider && item.minimum == item.maximum))
					return fail(SettingsDeclarationError::InvalidField, "max");
				if (node.isMember("step") && !node["step"].isNull())
				{
					if (!ReadFinite(node["step"], item.step) || item.step <= 0.0) return fail(SettingsDeclarationError::InvalidField, "step");
				}
				item.defaultValue = SettingValue::Number(item.minimum);
				if (hasDefault)
				{
					double number = 0.0;
					if (!ReadFinite(node["default"], number) || number < item.minimum || number > item.maximum)
						return fail(SettingsDeclarationError::InvalidDefault, "default");
					item.defaultValue.number = number;
				}
				break;
			}

			case SettingType::Integer:
			{
				const std::pair<const char*, std::int64_t*> bounds[]{ { "min", &item.minimumInt }, { "max", &item.maximumInt } };
				for (const auto& [key, target] : bounds)
				{
					if (!node.isMember(key) || node[key].isNull()) continue;
					if (!node[key].isInt64()) return fail(SettingsDeclarationError::InvalidField, key);
					*target = node[key].asInt64();
				}
				if (item.minimumInt > item.maximumInt) return fail(SettingsDeclarationError::InvalidField, "max");
				// 没写默认值时取 0，0 不在范围内就取离它最近的一端。
				item.defaultValue = SettingValue::Int(item.minimumInt > 0 ? item.minimumInt : item.maximumInt < 0 ? item.maximumInt : 0);
				if (hasDefault)
				{
					if (!node["default"].isInt64()) return fail(SettingsDeclarationError::InvalidDefault, "default");
					const std::int64_t number = node["default"].asInt64();
					if (number < item.minimumInt || number > item.maximumInt) return fail(SettingsDeclarationError::InvalidDefault, "default");
					item.defaultValue.integer = number;
				}
				break;
			}

			case SettingType::Text:
				if (node.isMember("maxLength") && !node["maxLength"].isNull())
				{
					if (!node["maxLength"].isInt() || node["maxLength"].asInt() < 1
						|| node["maxLength"].asInt() > static_cast<int>(MaxSettingTextLength))
						return fail(SettingsDeclarationError::InvalidField, "maxLength");
					item.maxLength = static_cast<std::size_t>(node["maxLength"].asInt());
				}
				item.defaultValue = SettingValue::String({});
				if (hasDefault)
				{
					if (!node["default"].isString() || Utf16Length(node["default"].asString()) > item.maxLength)
						return fail(SettingsDeclarationError::InvalidDefault, "default");
					item.defaultValue.text = node["default"].asString();
				}
				break;

			case SettingType::Button:
				// 按钮上的文字没写时用标题。
				if (const auto error = readText("label", MaxSettingLabelLength, false, false, item.label)) return fail(*error, "label");
				break;

			default:
				break;
			}
			declaration.items.push_back(std::move(item));
		}

		SettingsDeclarationResult result;
		result.declaration = std::move(declaration);
		return result;
	}

	SettingValues ParseSettingValues(const SettingsDeclaration& declaration, std::string_view jsonUtf8)
	{
		SettingValues values;
		Json::Value root;
		if (jsonUtf8.size() > MaxSettingValuesBytes || !ParseJsonObject(jsonUtf8, root)) return values;
		if (!root.isMember("version") || !root["version"].isInt() || root["version"].asInt() != SupportedSettingsVersion) return values;
		if (!root.isMember("values") || !root["values"].isObject()) return values;
		const Json::Value& stored = root["values"];
		for (const SettingItem& item : declaration.items)
		{
			if (item.id.empty() || !stored.isMember(item.id)) continue;
			auto value = ValueFromJson(ValueKindOf(item.type), stored[item.id]);
			// 类型不符、越界、不是合法选项的值丢弃，这一项取默认值；等于默认值的也不必留。
			if (!value || ValidateSettingValue(item, *value) != SettingsResult::Ok || *value == item.defaultValue) continue;
			values.emplace(item.id, std::move(*value));
		}
		return values;
	}

	std::string SerializeSettingValues(const SettingsDeclaration& declaration, const SettingValues& values)
	{
		Json::Value stored(Json::objectValue);
		for (const SettingItem& item : declaration.items)
		{
			if (item.id.empty()) continue;
			const auto found = values.find(item.id);
			if (found == values.end() || found->second == item.defaultValue) continue;
			stored[item.id] = ValueToJson(found->second);
		}
		Json::Value root(Json::objectValue);
		root["version"] = SupportedSettingsVersion;
		root["values"] = std::move(stored);
		Json::StreamWriterBuilder builder;
		builder["indentation"] = "\t";
		builder["emitUTF8"] = true; // 文字按 UTF-8 原样写出，不转成 \u 转义
		return Json::writeString(builder, root);
	}

	// ---- 取值表 ----
	SettingsStore::Entry* SettingsStore::FindLocked(std::string_view pluginId)
	{
		const auto found = entries_.find(pluginId);
		return found == entries_.end() ? nullptr : &found->second;
	}

	const SettingsStore::Entry* SettingsStore::FindLocked(std::string_view pluginId) const
	{
		const auto found = entries_.find(pluginId);
		return found == entries_.end() ? nullptr : &found->second;
	}

	const SettingItem* SettingsStore::FindItem(const Entry& entry, std::string_view itemId) noexcept
	{
		// 声明作废时一个条目也没有；section 与 note 的 ID 为空，空的 itemId 不会误中。
		if (itemId.empty()) return nullptr;
		for (const SettingItem& item : entry.declaration.items)
			if (item.id == itemId) return &item;
		return nullptr;
	}

	void SettingsStore::Bump() noexcept
	{
		revision_.fetch_add(1, std::memory_order_release);
	}

	void SettingsStore::NotifyChanged() const
	{
		std::shared_ptr<const std::function<void()>> listener;
		{
			std::scoped_lock lock(mutex_);
			listener = listener_;
		}
		// 通知在锁外调用。
		if (listener) (*listener)();
	}

	bool SettingsStore::InstallEntry(std::string_view pluginId, Entry entry)
	{
		{
			std::scoped_lock lock(mutex_);
			const auto found = entries_.find(pluginId);
			if (found != entries_.end())
			{
				if (found->second.pinned) return false;
				found->second = std::move(entry);
			}
			else entries_.emplace(std::string(pluginId), std::move(entry));
			Bump();
		}
		NotifyChanged();
		return true;
	}

	void SettingsStore::Install(std::string_view pluginId, fs::path valuesFile, SettingsDeclarationResult parsed,
		SettingValues values, bool pin)
	{
		Entry entry;
		entry.valuesFile = std::move(valuesFile);
		entry.error = parsed.error;
		entry.errorDetail = std::move(parsed.detail);
		entry.pinned = pin;
		if (parsed.declaration)
		{
			entry.declaration = std::move(*parsed.declaration);
			entry.values = Normalize(entry.declaration, values);
		}
		else if (entry.error == SettingsDeclarationError::None) entry.error = SettingsDeclarationError::Unreadable;
		(void)InstallEntry(pluginId, std::move(entry));
	}

	void SettingsStore::Remove(std::string_view pluginId)
	{
		{
			std::scoped_lock lock(mutex_);
			const auto found = entries_.find(pluginId);
			if (found == entries_.end()) return;
			entries_.erase(found);
			Bump();
		}
		NotifyChanged();
	}

	SettingsStore::LoadOutcome SettingsStore::LoadFromDisk(std::string_view pluginId, const fs::path& pluginDirectory,
		std::string_view declarationPathUtf8, bool pin)
	{
		LoadOutcome outcome;
		if (declarationPathUtf8.empty())
		{
			// 清单没有 settings 字段：撤掉以前的登记（已固定的除外——它属于正在运行的那一份）。
			bool removed = false;
			{
				std::scoped_lock lock(mutex_);
				const auto found = entries_.find(pluginId);
				if (found != entries_.end() && !found->second.pinned)
				{
					entries_.erase(found);
					Bump();
					removed = true;
				}
			}
			if (removed) NotifyChanged();
			return outcome;
		}

		{
			std::scoped_lock lock(mutex_);
			if (const Entry* existing = FindLocked(pluginId); existing && existing->pinned)
			{
				outcome.error = existing->error;
				outcome.detail = existing->errorDetail;
				return outcome;
			}
		}

		// 读盘与解析都在锁外。
		const std::optional<std::string> source = ReadDeclarationFile(pluginDirectory, declarationPathUtf8);
		return LoadFromSource(pluginId, pluginDirectory, declarationPathUtf8, source, pin);
	}

	SettingsStore::LoadOutcome SettingsStore::LoadFromText(std::string_view pluginId, const fs::path& pluginDirectory,
		std::string_view declarationPathUtf8, std::string_view declarationText, bool pin)
	{
		if (declarationPathUtf8.empty()) return LoadFromDisk(pluginId, pluginDirectory, declarationPathUtf8, pin);
		{
			std::scoped_lock lock(mutex_);
			if (const Entry* existing = FindLocked(pluginId); existing && existing->pinned)
			{
				LoadOutcome outcome;
				outcome.error = existing->error;
				outcome.detail = existing->errorDetail;
				return outcome;
			}
		}
		return LoadFromSource(pluginId, pluginDirectory, declarationPathUtf8, std::string(declarationText), pin);
	}

	SettingsStore::LoadOutcome SettingsStore::LoadFromSource(std::string_view pluginId, const fs::path& pluginDirectory,
		std::string_view declarationPathUtf8, const std::optional<std::string>& source, bool pin)
	{
		LoadOutcome outcome;
		// 取值文件仍从插件目录的 Data 下读，在锁外。插件目录为空表示不读写取值（例如内置插件的磁盘目录是联接）：
		// 取值文件留空，Flush 不写盘。
		const fs::path valuesFile = pluginDirectory.empty() ? fs::path() : pluginDirectory / L"Data" / SettingsValuesFileName;
		{
			std::scoped_lock lock(mutex_);
			Entry* existing = FindLocked(pluginId);
			// 声明文件的位置与内容都没变：保留内存里的取值与运行期状态，不重读取值文件
			// （界面刚改的值可能还在排队写盘，重读会把它冲掉）。
			if (existing && existing->declarationPath == declarationPathUtf8 && existing->valuesFile == valuesFile
				&& (existing->error == SettingsDeclarationError::Unreadable) == !source.has_value()
				&& (!source || existing->source == *source))
			{
				if (pin) existing->pinned = true;
				outcome.error = existing->error;
				outcome.detail = existing->errorDetail;
				return outcome;
			}
		}

		Entry entry;
		entry.valuesFile = valuesFile;
		entry.declarationPath = std::string(declarationPathUtf8);
		entry.pinned = pin;
		if (!source)
		{
			entry.error = SettingsDeclarationError::Unreadable;
			entry.errorDetail = std::string(declarationPathUtf8);
		}
		else
		{
			entry.source = *source;
			SettingsDeclarationResult parsed = ParseSettingsDeclaration(*source);
			entry.error = parsed.error;
			entry.errorDetail = std::move(parsed.detail);
			if (parsed.declaration)
			{
				entry.declaration = std::move(*parsed.declaration);
				if (!valuesFile.empty() && ValuesFileContained(valuesFile))
					if (const auto stored = ReadWholeFile(valuesFile, MaxSettingValuesBytes))
						entry.values = ParseSettingValues(entry.declaration, *stored);
			}
		}
		outcome.error = entry.error;
		outcome.detail = entry.errorDetail;
		outcome.reloaded = InstallEntry(pluginId, std::move(entry));
		return outcome;
	}

	SettingsResult SettingsStore::Get(std::string_view pluginId, std::string_view itemId, SettingValueKind expected,
		SettingValue& value) const
	{
		std::scoped_lock lock(mutex_);
		const Entry* entry = FindLocked(pluginId);
		if (!entry || entry->error != SettingsDeclarationError::None) return SettingsResult::NotFound;
		const SettingItem* item = FindItem(*entry, itemId);
		if (!item) return SettingsResult::NotFound;
		const SettingValueKind kind = ValueKindOf(item->type);
		if (kind == SettingValueKind::None || (expected != SettingValueKind::None && expected != kind)) return SettingsResult::TypeMismatch;
		const auto stored = entry->values.find(itemId);
		value = stored == entry->values.end() ? item->defaultValue : stored->second;
		return SettingsResult::Ok;
	}

	SettingsResult SettingsStore::Set(std::string_view pluginId, std::string_view itemId, const SettingValue& value, bool* changed)
	{
		if (changed) *changed = false;
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(pluginId);
			if (!entry || entry->error != SettingsDeclarationError::None) return SettingsResult::NotFound;
			const SettingItem* item = FindItem(*entry, itemId);
			if (!item) return SettingsResult::NotFound;
			if (const SettingsResult result = ValidateSettingValue(*item, value); result != SettingsResult::Ok) return result;
			const auto stored = entry->values.find(itemId);
			const SettingValue& current = stored == entry->values.end() ? item->defaultValue : stored->second;
			if (current == value) return SettingsResult::Ok;
			// 只存与默认值不同的项。
			if (value == item->defaultValue) entry->values.erase(stored);
			else if (stored == entry->values.end()) entry->values.emplace(std::string(itemId), value);
			else stored->second = value;
			entry->dirty = true;
			Bump();
		}
		if (changed) *changed = true;
		NotifyChanged();
		return SettingsResult::Ok;
	}

	SettingsResult SettingsStore::SetItemEnabled(std::string_view pluginId, std::string_view itemId, bool enabled)
	{
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(pluginId);
			if (!entry || entry->error != SettingsDeclarationError::None || !FindItem(*entry, itemId)) return SettingsResult::NotFound;
			const auto state = entry->states.find(itemId);
			const bool current = state == entry->states.end() ? true : state->second.enabled;
			if (current == enabled) return SettingsResult::Ok;
			if (state == entry->states.end()) entry->states.emplace(std::string(itemId), ItemState{ enabled, std::nullopt });
			else state->second.enabled = enabled;
			Bump();
		}
		NotifyChanged();
		return SettingsResult::Ok;
	}

	SettingsResult SettingsStore::SetItemDescription(std::string_view pluginId, std::string_view itemId, const std::string* descriptionUtf8)
	{
		std::optional<std::string> next;
		if (descriptionUtf8) next = CleanText(*descriptionUtf8, MaxSettingDescriptionLength, true);
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(pluginId);
			if (!entry || entry->error != SettingsDeclarationError::None || !FindItem(*entry, itemId)) return SettingsResult::NotFound;
			const auto state = entry->states.find(itemId);
			if (state == entry->states.end())
			{
				if (!next) return SettingsResult::Ok;
				entry->states.emplace(std::string(itemId), ItemState{ true, std::move(next) });
			}
			else
			{
				if (state->second.description == next) return SettingsResult::Ok;
				state->second.description = std::move(next);
			}
			Bump();
		}
		NotifyChanged();
		return SettingsResult::Ok;
	}

	void SettingsStore::ResetRuntimeState(std::string_view pluginId)
	{
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(pluginId);
			if (!entry || entry->states.empty()) return;
			entry->states.clear();
			Bump();
		}
		NotifyChanged();
	}

	bool SettingsStore::Flush(std::string_view pluginId)
	{
		// 写盘串行：同一个插件的取值可能同时由它自己的线程和设置页的后台队列请求保存。
		std::scoped_lock io(ioMutex_);
		fs::path file;
		std::string text;
		bool allDefault = false;
		{
			std::scoped_lock lock(mutex_);
			Entry* entry = FindLocked(pluginId);
			if (!entry || entry->error != SettingsDeclarationError::None || entry->valuesFile.empty() || !entry->dirty) return true;
			file = entry->valuesFile;
			text = SerializeSettingValues(entry->declaration, entry->values);
			allDefault = entry->values.empty();
			entry->dirty = false;
		}
		// 全部回到默认值、确认文件本来就不存在：不必为此建一个空文件。查询本身出错时不走这条捷径，
		// 当作写盘失败（恢复标记、调用方记警告），之后还能再试。
		std::error_code error;
		const bool present = fs::exists(file, error);
		if (allDefault && !error && !present) return true;
		// 路径上有符号链接或目录联接时不写（视同写盘失败，留着标记）。
		if (!(allDefault && error) && ValuesFileContained(file) && WriteFileAtomically(file, text)) return true;
		// 没写成：内存里的值不动，留着标记等下次再试。
		std::scoped_lock lock(mutex_);
		if (Entry* entry = FindLocked(pluginId)) entry->dirty = true;
		return false;
	}

	SettingsView SettingsStore::View(std::string_view pluginId, std::string_view languageTag) const
	{
		SettingsView view;
		std::scoped_lock lock(mutex_);
		const Entry* entry = FindLocked(pluginId);
		if (!entry) return view;
		view.declared = true;
		view.error = entry->error;
		view.errorDetail = entry->errorDetail;
		if (entry->error != SettingsDeclarationError::None) return view;
		view.items.reserve(entry->declaration.items.size());
		for (const SettingItem& item : entry->declaration.items)
		{
			SettingViewItem row;
			row.type = item.type;
			row.id = item.id;
			row.title = ResolveSettingText(item.title, languageTag);
			row.description = ResolveSettingText(item.description, languageTag);
			row.label = item.label.Empty() ? row.title : ResolveSettingText(item.label, languageTag);
			row.minimumInt = item.minimumInt;
			row.maximumInt = item.maximumInt;
			row.minimum = item.minimum;
			row.maximum = item.maximum;
			row.step = item.step;
			row.maxLength = item.maxLength;
			if (!item.id.empty())
			{
				const auto stored = entry->values.find(item.id);
				row.value = stored == entry->values.end() ? item.defaultValue : stored->second;
				if (const auto state = entry->states.find(item.id); state != entry->states.end())
				{
					row.enabled = state->second.enabled;
					if (state->second.description) row.description = *state->second.description;
				}
			}
			for (const SettingOption& option : item.options)
			{
				row.optionValues.push_back(option.value);
				row.optionLabels.push_back(option.label.Empty() ? option.value : ResolveSettingText(option.label, languageTag));
			}
			view.items.push_back(std::move(row));
		}
		return view;
	}

	std::uint64_t SettingsStore::Revision() const noexcept
	{
		return revision_.load(std::memory_order_acquire);
	}

	void SettingsStore::SetChangeListener(std::function<void()> listener)
	{
		std::shared_ptr<const std::function<void()>> next;
		if (listener) next = std::make_shared<const std::function<void()>>(std::move(listener));
		// 换下来的那一个拿到锁外再析构。
		std::scoped_lock lock(mutex_);
		listener_.swap(next);
	}

	SettingsStore& GlobalSettingsStore() noexcept
	{
		static SettingsStore* const store = new SettingsStore();
		return *store;
	}
}
