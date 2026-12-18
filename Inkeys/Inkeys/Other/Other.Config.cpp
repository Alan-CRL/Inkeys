module;

#include "../../IdtMain.h"
#include "../../PptSettingsPersistence.h"
#include "../Business/DesktopShortcut.h"
#include "../Input/ShortcutBindings.h"
#include "../UI/StartupPreview.Effect.h"

#include <algorithm>
#include <atomic>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

module Inkeys.Other.Config;

import Inkeys.Conv.Text;
import Inkeys.UI.Bar.PanelLayoutModel;

namespace
{
	constexpr LONGLONG kMaxConfigFileBytes = 16LL * 1024 * 1024;
	constinit std::atomic_bool defaultLargeScreenDevice{ false };

	template <typename T>
	inline constexpr bool InkeysConfigDependentFalseV = false;

	constexpr bool IsRetiredLegacyBarButtonId(std::string_view id) noexcept
	{
		return id == "Inkeys.Bar.Pierce";
	}

	static_assert(IsRetiredLegacyBarButtonId("Inkeys.Bar.Pierce"));
	static_assert(!Inkeys::IsFixedButtonsA2Id("Inkeys.Bar.Pierce"));
	static_assert(Inkeys::IsFixedButtonsA2Id(Inkeys::BarButtonId::EndShow));

	bool OccupyConfigFileForRead(HANDLE* hFile, const std::wstring& filePath)
	{
		if (!std::filesystem::exists(filePath)) return false;

		for (int time = 1; time <= 5; time++)
		{
			*hFile = CreateFileW(
				filePath.c_str(),
				GENERIC_READ,
				0,
				NULL,
				OPEN_EXISTING,
				FILE_ATTRIBUTE_NORMAL,
				NULL
			);

			if (*hFile != INVALID_HANDLE_VALUE) return true;
			if (time >= 3) return false;

			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}

		return false;
	}

	bool UnOccupyConfigFile(HANDLE* hFile)
	{
		if (*hFile != NULL && *hFile != INVALID_HANDLE_VALUE)
		{
			CloseHandle(*hFile);
			*hFile = NULL;
			return true;
		}
		return false;
	}

	std::vector<std::string> NormalizePaths(std::initializer_list<std::string_view> paths)
	{
		std::vector<std::string> result;
		result.reserve(paths.size());

		for (const std::string_view path : paths)
		{
			if (path.empty()) continue;
			result.emplace_back(path);
		}

		return result;
	}

	bool IsSelectedValuePath(std::string_view valuePath, const std::vector<std::string>& selectedPaths)
	{
		if (selectedPaths.empty()) return true;

		for (const std::string& selectedPath : selectedPaths)
		{
			if (selectedPath == valuePath) return true;

			if (valuePath.size() > selectedPath.size() &&
				valuePath.compare(0, selectedPath.size(), selectedPath) == 0 &&
				valuePath[selectedPath.size()] == '.')
			{
				return true;
			}
		}

		return false;
	}

	std::string JoinPath(const std::vector<std::string>& groupPath, std::string_view leaf = {})
	{
		std::string result;

		for (size_t i = 0; i < groupPath.size(); i++)
		{
			if (!result.empty()) result += '.';
			result += groupPath[i];
		}

		if (!leaf.empty())
		{
			if (!result.empty()) result += '.';
			result.append(leaf.data(), leaf.size());
		}

		return result;
	}

	std::string ResolveJsonGroupName(std::string_view schemaGroupName)
	{
		if (schemaGroupName == "Info") return "$Info";
		return std::string(schemaGroupName);
	}

	Json::Value& EnsureObjectPath(Json::Value& root, const std::vector<std::string>& groupPath)
	{
		if (!root.isObject()) root = Json::Value(Json::objectValue);

		Json::Value* current = &root;
		for (const std::string& name : groupPath)
		{
			Json::Value& next = (*current)[name];
			if (!next.isObject()) next = Json::Value(Json::objectValue);
			current = &next;
		}

		return *current;
	}

	const Json::Value* TryGetValueAtPath(const Json::Value& root, const std::vector<std::string>& groupPath, std::string_view leaf)
	{
		if (!root.isObject()) return nullptr;

		const Json::Value* current = &root;
		for (const std::string& name : groupPath)
		{
			if (!current->isMember(name) || !(*current)[name].isObject()) return nullptr;
			current = &(*current)[name];
		}

		const std::string leafName(leaf);
		if (!current->isMember(leafName)) return nullptr;
		return &(*current)[leafName];
	}

	template <typename ValueT, typename EnableT = void>
	struct JsonValueCodec
	{
		static_assert(InkeysConfigDependentFalseV<ValueT>, "Inkeys::Config: unsupported value type in schema.");
	};

	template <>
	struct JsonValueCodec<bool, void>
	{
		static bool TryRead(const Json::Value& jsonValue, bool& outValue)
		{
			if (!jsonValue.isBool()) return false;
			outValue = jsonValue.asBool();
			return true;
		}

		static Json::Value ToJson(bool value)
		{
			return Json::Value(value);
		}
	};

	template <typename ValueT>
	struct JsonValueCodec<ValueT, std::enable_if_t<std::is_integral_v<ValueT> && !std::is_same_v<ValueT, bool>>>
	{
		static bool TryRead(const Json::Value& jsonValue, ValueT& outValue)
		{
			if constexpr (std::is_signed_v<ValueT>)
			{
				// 超出 Int64 的值调用 asInt64() 会抛异常，超出目标类型的值会被截断，均按读取失败处理。
				if (!jsonValue.isInt64()) return false;
				const Json::Int64 value = jsonValue.asInt64();
				if (value < static_cast<Json::Int64>((std::numeric_limits<ValueT>::min)()) ||
					value > static_cast<Json::Int64>((std::numeric_limits<ValueT>::max)())) return false;
				outValue = static_cast<ValueT>(value);
			}
			else
			{
				if (!jsonValue.isUInt64()) return false;
				const Json::UInt64 value = jsonValue.asUInt64();
				if (value > static_cast<Json::UInt64>((std::numeric_limits<ValueT>::max)())) return false;
				outValue = static_cast<ValueT>(value);
			}
			return true;
		}

		static Json::Value ToJson(ValueT value)
		{
			if constexpr (std::is_signed_v<ValueT>) return Json::Value(static_cast<Json::Int64>(value));
			else return Json::Value(static_cast<Json::UInt64>(value));
		}
	};

	template <typename ValueT>
	struct JsonValueCodec<ValueT, std::enable_if_t<std::is_floating_point_v<ValueT>>>
	{
		static bool TryRead(const Json::Value& jsonValue, ValueT& outValue)
		{
			if (!jsonValue.isDouble() && !jsonValue.isInt() && !jsonValue.isUInt() && !jsonValue.isInt64() && !jsonValue.isUInt64()) return false;
			outValue = static_cast<ValueT>(jsonValue.asDouble());
			return true;
		}

		static Json::Value ToJson(ValueT value)
		{
			return Json::Value(static_cast<double>(value));
		}
	};

	template <>
	struct JsonValueCodec<std::string, void>
	{
		static bool TryRead(const Json::Value& jsonValue, std::string& outValue)
		{
			if (!jsonValue.isString()) return false;
			outValue = jsonValue.asString();
			return true;
		}

		static Json::Value ToJson(const std::string& value)
		{
			return Json::Value(value);
		}
	};

	template <>
	struct JsonValueCodec<std::wstring, void>
	{
		static bool TryRead(const Json::Value& jsonValue, std::wstring& outValue)
		{
			if (!jsonValue.isString()) return false;
			outValue = utf8ToUtf16(jsonValue.asString());
			return true;
		}

		static Json::Value ToJson(const std::wstring& value)
		{
			return Json::Value(utf16ToUtf8(value));
		}
	};

	template <>
	struct JsonValueCodec<Inkeys::WhiteboardThemePreference, void>
	{
		static bool TryRead(const Json::Value& value, Inkeys::WhiteboardThemePreference& result)
		{
			if (!value.isObject() || !value.isMember("BackgroundRgb") || !value.isMember("Pattern")) return false;
			const auto& rgb = value["BackgroundRgb"]; const auto& pattern = value["Pattern"];
			const auto integer = [](const Json::Value& item)
			{ return item.type() == Json::intValue || item.type() == Json::uintValue; };
			// 严验原始整数类型与范围；浮点、布尔、超宽或缺项都回退整个主题。
			if (!integer(rgb) || !rgb.isUInt() || rgb.asUInt() > 0xFFFFFF
				|| !integer(pattern) || !pattern.isUInt() || pattern.asUInt() > 2) return false;
			result = { rgb.asUInt(), pattern.asUInt() }; return true;
		}
		static Json::Value ToJson(const Inkeys::WhiteboardThemePreference& value)
		{
			Json::Value result(Json::objectValue);
			result["BackgroundRgb"] = value.backgroundRgb; result["Pattern"] = value.pattern;
			return result;
		}
	};

	namespace Keys = Inkeys::Input::Bindings;

	Keys::Config MigrateShortcuts(const Json::Value& root)
	{
		// 位序与 Defaults 一致。即使只读 Bindings，也从同一份文档取齐六项旧值。
		constexpr const char* names[]{ "ToggleAnnotation", "Undo", "RedoY", "RedoShiftZ", "Clear", "Freeze" };
		std::uint32_t mask = 0;
		for (unsigned i = 0; i < std::size(names); ++i)
		{
			const auto* item = TryGetValueAtPath(root, { "Input", "Shortcuts" }, names[i]);
			if (!item || !item->isBool() || item->asBool()) mask |= 1u << i;
		}
		return Keys::Defaults(mask);
	}

	bool ValidShortcuts(const Keys::Config& config)
	{
		std::unordered_set<std::uint64_t> ids;
		for (const auto& item : config.bindings)
		{
			// 停用插件的绑定可以和新绑定、导航共存，实际占键由运行时按组件可用性决定。
			if (!item.id || !ids.insert(item.id).second ||
				!Keys::Valid(item, config.navigation && item.action != Keys::Action::Component)) return false;
			if (!item.target.empty() && (item.target.find('\0') != std::string::npos ||
				item.target.size() > static_cast<std::size_t>(kMaxConfigFileBytes) ||
				!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, item.target.data(),
					static_cast<int>(item.target.size()), nullptr, 0))) return false;
		}
		return true;
	}

	template <>
	struct JsonValueCodec<Inkeys::ShortcutBindingPreferences, void>
	{
		// 第 1 版按固定的行动名保存，枚举插入新项时不能改变旧记录的含义。
		static constexpr std::string_view actions[]{
			"ToggleAnnotation", "Select", "PassThrough", "Pen", "Eraser", "ToggleEraser", "Shape",
			"SoftPen", "HardPen", "Highlighter", "Laser", "Undo", "Redo", "ClearOrSelect", "Clear",
			"Freeze", "ShapePreset", "Component", "HoldEraser", "HoldPen", "HoldLaser"
		};
		static_assert(std::size(actions) == static_cast<std::size_t>(Keys::Action::Navigate));

		template <typename T>
		static bool Integer(const Json::Value& field, T& result)
		{
			return (field.type() == Json::intValue || field.type() == Json::uintValue) &&
				JsonValueCodec<T>::TryRead(field, result);
		}

		static bool Decode(const Json::Value& node, Keys::Config& result)
		{
			unsigned version = 0;
			if (!node.isObject() || !Integer(node["Version"], version) || version != 1 ||
				!JsonValueCodec<bool>::TryRead(node["Navigation"], result.navigation) ||
				!node["Items"].isArray()) return false;
			for (const auto& row : node["Items"])
			{
				Keys::Binding item;
				std::uint8_t source = 0, pen = 0;
				if (!row.isObject() || !row["Action"].isString() ||
					!Integer(row["Id"], item.id) || !Integer(row["Source"], source) ||
					!Integer(row["Key"], item.trigger.key) || !Integer(row["Modifiers"], item.trigger.modifiers) ||
					!Integer(row["Devices"], item.devices) || !Integer(row["Pen"], pen) ||
					!JsonValueCodec<std::string>::TryRead(row["Target"], item.target) ||
					!JsonValueCodec<bool>::TryRead(row["Enabled"], item.enabled) ||
					!JsonValueCodec<bool>::TryRead(row["Global"], item.global)) return false;
				const auto action = std::find(std::begin(actions), std::end(actions), row["Action"].asString());
				if (action == std::end(actions)) return false;
				item.action = static_cast<Keys::Action>(action - std::begin(actions));
				item.trigger.source = static_cast<Keys::Source>(source);
				item.pen = static_cast<Keys::PenKind>(pen);
				result.bindings.push_back(std::move(item));
			}
			return ValidShortcuts(result);
		}

		static bool TryRead(const Json::Value& node, Inkeys::ShortcutBindingPreferences& result)
		{
			Keys::Config parsed;
			if (Decode(node, parsed)) result.value = std::move(parsed);
			else result.unsupported = node; // 整组保留，包括显式 null，防止其他偏好写回时覆盖原文。
			return true;
		}

		static Json::Value Encode(const Keys::Config& config)
		{
			Json::Value node(Json::objectValue);
			node["Version"] = 1;
			node["Navigation"] = config.navigation;
			auto& items = node["Items"] = Json::Value(Json::arrayValue);
			for (const auto& item : config.bindings)
			{
				Json::Value row(Json::objectValue);
				row["Id"] = static_cast<Json::UInt64>(item.id);
				row["Action"] = actions[static_cast<std::size_t>(item.action)].data();
				row["Target"] = item.target;
				row["Source"] = static_cast<unsigned>(item.trigger.source);
				row["Key"] = item.trigger.key;
				row["Modifiers"] = item.trigger.modifiers;
				row["Enabled"] = item.enabled;
				row["Global"] = item.global;
				row["Devices"] = static_cast<unsigned>(item.devices);
				row["Pen"] = static_cast<unsigned>(item.pen);
				items.append(std::move(row));
			}
			return node;
		}

		static Json::Value ToJson(const Inkeys::ShortcutBindingPreferences& value)
		{
			if (value.unsupported) return *value.unsupported;
			return value.value ? Encode(*value.value) : Json::Value{};
		}
	};

	template <typename ValueT>
	struct JsonValueCodec<IdtAtomic<ValueT>, void>
	{
		static bool TryRead(const Json::Value& jsonValue, IdtAtomic<ValueT>& outValue)
		{
			ValueT loadedValue{};
			if (!JsonValueCodec<ValueT>::TryRead(jsonValue, loadedValue)) return false;
			outValue.store(loadedValue);
			return true;
		}

		static Json::Value ToJson(const IdtAtomic<ValueT>& value)
		{
			return JsonValueCodec<ValueT>::ToJson(value.load());
		}
	};

// 只接受 32 位整数；浮点、布尔、字符串及超宽整数统一返回 -1，不能窄化成有效值。
int ReadNarrowInt(const Json::Value& jsonValue)
{
	const bool integerType = jsonValue.type() == Json::intValue || jsonValue.type() == Json::uintValue;
	return integerType && jsonValue.isInt() ? jsonValue.asInt() : -1;
}

bool TryReadBarButtonSizeKind(const Json::Value& jsonValue, Inkeys::BarButtonSizeKind& outSize)
		{
			if (!jsonValue.isString()) return false;
			const std::string text = jsonValue.asString();
			if (text == "twoTwo")
			{
				outSize = Inkeys::BarButtonSizeKind::TwoTwo;
				return true;
			}
			if (text == "twoOne")
			{
				outSize = Inkeys::BarButtonSizeKind::TwoOne;
				return true;
			}
			if (text == "oneTwo")
			{
				outSize = Inkeys::BarButtonSizeKind::OneTwo;
				return true;
			}
			if (text == "oneOne")
			{
				outSize = Inkeys::BarButtonSizeKind::OneOne;
				return true;
			}
			return false;
		}

		const char* BarButtonSizeKindToText(Inkeys::BarButtonSizeKind size)
		{
			switch (size)
			{
			case Inkeys::BarButtonSizeKind::TwoTwo: return "twoTwo";
			case Inkeys::BarButtonSizeKind::TwoOne: return "twoOne";
			case Inkeys::BarButtonSizeKind::OneTwo: return "oneTwo";
			case Inkeys::BarButtonSizeKind::OneOne: return "oneOne";
			}
			return "twoTwo";
		}

		// 固定区：读取 Id；Size 缺省/非法时先落默认，Load 时再纠正到注册默认。
		// 误带 Visible 时忽略，不导致整字段失败。
		template <>
		struct JsonValueCodec<Inkeys::BarFixedButtonLayoutEntry, void>
		{
			static bool TryRead(const Json::Value& jsonValue, Inkeys::BarFixedButtonLayoutEntry& outValue)
			{
				if (!jsonValue.isObject()) return false;
				if (!jsonValue.isMember("Id") || !jsonValue["Id"].isString()) return false;

				std::string id = jsonValue["Id"].asString();
				if (id.empty()) return false;

				Inkeys::BarButtonSizeKind size = Inkeys::DefaultSizeForBarButtonId(id);
				if (jsonValue.isMember("Size"))
				{
					Inkeys::BarButtonSizeKind parsedSize = size;
					if (TryReadBarButtonSizeKind(jsonValue["Size"], parsedSize)) size = parsedSize;
				}

				outValue = { std::move(id), size };
				return true;
			}

			static Json::Value ToJson(const Inkeys::BarFixedButtonLayoutEntry& value)
			{
				Json::Value result(Json::objectValue);
				result["Id"] = value.Id;
				result["Size"] = BarButtonSizeKindToText(value.Size);
				return result;
			}
		};

		template <>
		struct JsonValueCodec<Inkeys::BarExtensionButtonLayoutEntry, void>
		{
			static bool TryRead(const Json::Value& jsonValue, Inkeys::BarExtensionButtonLayoutEntry& outValue)
			{
				if (!jsonValue.isObject()) return false;
				if (!jsonValue.isMember("Id") || !jsonValue["Id"].isString()) return false;

				std::string id = jsonValue["Id"].asString();
				if (id.empty()) return false;

				Inkeys::BarButtonSizeKind size = Inkeys::DefaultSizeForBarButtonId(id);
				if (jsonValue.isMember("Size"))
				{
					Inkeys::BarButtonSizeKind parsedSize = size;
					if (TryReadBarButtonSizeKind(jsonValue["Size"], parsedSize)) size = parsedSize;
				}

				bool visible = true;
				if (jsonValue.isMember("Visible"))
				{
					if (!jsonValue["Visible"].isBool()) return false;
					visible = jsonValue["Visible"].asBool();
				}

				outValue = { std::move(id), size, visible };
				return true;
			}

			static Json::Value ToJson(const Inkeys::BarExtensionButtonLayoutEntry& value)
			{
				Json::Value result(Json::objectValue);
				result["Id"] = value.Id;
				result["Size"] = BarButtonSizeKindToText(value.Size);
				result["Visible"] = value.Visible;
				return result;
			}
		};

		// 旧单数组仅用于启动迁移，不进入 schema。
		template <>
		struct JsonValueCodec<Inkeys::BarLegacyButtonLayoutEntry, void>
		{
			static bool TryRead(const Json::Value& jsonValue, Inkeys::BarLegacyButtonLayoutEntry& outValue)
			{
				if (!jsonValue.isObject()) return false;
				if (!jsonValue.isMember("Id") || !jsonValue["Id"].isString()) return false;

				std::string id = jsonValue["Id"].asString();
				if (id.empty()) return false;

				bool visible = true;
				if (jsonValue.isMember("Visible"))
				{
					if (!jsonValue["Visible"].isBool()) return false;
					visible = jsonValue["Visible"].asBool();
				}

				outValue = { std::move(id), visible };
				return true;
			}

			static Json::Value ToJson(const Inkeys::BarLegacyButtonLayoutEntry& value)
			{
				Json::Value result(Json::objectValue);
				result["Id"] = value.Id;
				result["Visible"] = value.Visible;
				return result;
			}
		};

	template <typename ValueT>
	struct JsonValueCodec<ValueT, std::void_t<typename Inkeys::ConfigSequenceAdapter<ValueT>::ElementType>>
	{
		using AdapterT = Inkeys::ConfigSequenceAdapter<ValueT>;
		using ElementT = typename AdapterT::ElementType;

		static bool TryRead(const Json::Value& jsonValue, ValueT& outValue)
		{
			if (!jsonValue.isArray()) return false;

			std::vector<ElementT> loadedValues;
			loadedValues.reserve(jsonValue.size());
			for (Json::ArrayIndex index = 0; index < jsonValue.size(); index++)
			{
				ElementT loadedValue{};
				if (!JsonValueCodec<ElementT>::TryRead(jsonValue[index], loadedValue)) return false;
				loadedValues.emplace_back(std::move(loadedValue));
			}

			// 只有整个数组解析成功后，才由序列适配器一次性接收。
			AdapterT::Replace(outValue, std::move(loadedValues));
			return true;
		}

		static Json::Value ToJson(const ValueT& value)
		{
			Json::Value result(Json::arrayValue);
			const std::vector<ElementT> values = AdapterT::Snapshot(value);
			for (const ElementT& element : values)
			{
				result.append(JsonValueCodec<ElementT>::ToJson(element));
			}
			return result;
		}
	};

	template <typename ValueT>
	void AssignConfigValue(ValueT& target, const ValueT& source)
	{
		target = source;
	}

	template <typename ValueT>
	ValueT LoadConfigValue(const ValueT& value)
	{
		return value;
	}

	template <typename ValueT>
	ValueT LoadConfigValue(const IdtAtomic<ValueT>& value)
	{
		return value.load();
	}

	std::string JsonValueToUploadText(const Json::Value& jsonValue)
	{
		if (jsonValue.isString()) return jsonValue.asString();
		if (jsonValue.isBool()) return jsonValue.asBool() ? "true" : "false";
		if (jsonValue.isInt64()) return std::to_string(jsonValue.asInt64());
		if (jsonValue.isUInt64()) return std::to_string(jsonValue.asUInt64());
		if (jsonValue.isDouble())
		{
			std::ostringstream stream;
			stream << jsonValue.asDouble();
			return stream.str();
		}

		Json::StreamWriterBuilder writerBuilder;
		writerBuilder["indentation"] = "";
		return Json::writeString(writerBuilder, jsonValue);
	}

	void MakeUploadTextSingleLine(std::string& text)
	{
		for (char& ch : text)
		{
			if (ch == '\r' || ch == '\n') ch = ' ';
		}
	}

	bool UsesFullUploadPath(const char* uploadName)
	{
		return uploadName == nullptr || std::string_view(uploadName) == "NaN";
	}

	class DefaultValueHandler
	{
	public:
		explicit DefaultValueHandler(const std::vector<std::string>& selectedPathsIn)
			: selectedPaths(selectedPathsIn) {}

		void EnterGroup(const char* name)
		{
			groupPath.emplace_back(name);
		}

		void LeaveGroup()
		{
			if (!groupPath.empty()) groupPath.pop_back();
		}

		template <typename T>
		void HandleValue(const char* name, T& value, const T& defaultValue, bool, Inkeys::ConfigUploadMode, const char*)
		{
			if (!IsSelectedValuePath(JoinPath(groupPath, name), selectedPaths)) return;
			AssignConfigValue(value, defaultValue);
		}

		template <typename T>
		void HandleHiddenValue(const char*, Inkeys::ConfigDetail::ConfigReadOnlyValue<T>&, bool, bool, const char*)
		{
			// H 只用于输出，不从文件或默认值覆盖来源。
		}

	private:
		const std::vector<std::string>& selectedPaths;
		std::vector<std::string> groupPath;
	};

	class ReadDocumentHandler
	{
	public:
		ReadDocumentHandler(const Json::Value& rootIn, const std::vector<std::string>& selectedPathsIn, bool includeWriteOnlyIn)
			: root(rootIn), selectedPaths(selectedPathsIn), includeWriteOnly(includeWriteOnlyIn) {}

		void EnterGroup(const char* name)
		{
			groupPath.emplace_back(ResolveJsonGroupName(name));
		}

		void LeaveGroup()
		{
			if (!groupPath.empty()) groupPath.pop_back();
		}

		template <typename T>
		void HandleValue(const char* name, T& value, const T& defaultValue, bool canReadFromDocument, Inkeys::ConfigUploadMode, const char*)
		{
			if (!canReadFromDocument && !includeWriteOnly) return;
			const auto path = JoinPath(groupPath, name);
			if (!IsSelectedValuePath(path, selectedPaths)) return;

			const Json::Value* jsonValue = TryGetValueAtPath(root, groupPath, name);
			if constexpr (std::is_same_v<T, IdtAtomic<int>>)
			{
				if (path == "Experimental.Inkeys3.Draw3.PresentationMode"
					|| path == "Experimental.Inkeys3.Draw3.InputMode" || path == "Experimental.Inkeys3.Draw3.RenderAcceleration"
					|| path == "Experimental.Inkeys3.Draw3.AdapterPreference" || path == "Experimental.Inkeys3.Draw3.WhiteboardPresentationMode")
				{
					const bool presentation = path == "Experimental.Inkeys3.Draw3.PresentationMode";
					const int maximum = presentation ? static_cast<int>(Inkeys::Draw3PresentationPreference::Ulw)
						: path == "Experimental.Inkeys3.Draw3.InputMode" ? static_cast<int>(Inkeys::Draw3InputPreference::MouseCompatibility)
						: path == "Experimental.Inkeys3.Draw3.AdapterPreference" ? static_cast<int>(Inkeys::Draw3AdapterPreference::Discrete)
						: path == "Experimental.Inkeys3.Draw3.WhiteboardPresentationMode" ? static_cast<int>(Inkeys::Draw3WhiteboardPresentationPreference::Manual)
						: static_cast<int>(Inkeys::Draw3RenderAccelerationPreference::HardwareCompatibility);
					if (jsonValue)
					{
						const int candidate = ReadNarrowInt(*jsonValue);
						value = candidate >= 0 && candidate <= maximum ? candidate : defaultValue.load();
					}
					else if (presentation)
					{
						// 旧开关关闭代表固定 ULW；已有新键（即使值无效）时优先使用新合同。
						const auto* legacy = TryGetValueAtPath(root, groupPath, "EnableDirectComposition");
						if (legacy && legacy->isBool() && !legacy->asBool())
							value = static_cast<int>(Inkeys::Draw3PresentationPreference::Ulw);
					}
					else if (path == "Experimental.Inkeys3.Draw3.RenderAcceleration")
					{
						// 旧“启用绘图硬件加速”关闭代表固定 WARP；开启或缺键沿用新默认“自动”。
						const auto* legacy = TryGetValueAtPath(root, groupPath, "EnableHardwareAcceleration");
						if (legacy && legacy->isBool() && !legacy->asBool())
							value = static_cast<int>(Inkeys::Draw3RenderAccelerationPreference::Software);
					}
					return;
				}
			}
			if constexpr (std::is_same_v<T, IdtAtomic<bool>>)
			{
				if (!jsonValue && path == "Experimental.Inkeys3.Draw3.Win7DwmCompositionAlign")
				{
					// 旧配置没有 Win7dwm 键：只有原“始终”（两个旧键都开或缺省）才包含 Win7dwm，
					// 原“仅 UpdateLayeredWindow / 仅 DirectComposition / 关闭”保持原义，不被新默认值改成混合组合。
					const auto legacyEnabled = [&](const char* key)
					{
						const auto* legacy = TryGetValueAtPath(root, groupPath, key);
						return !legacy || !legacy->isBool() || legacy->asBool();
					};
					value = legacyEnabled("UlwCompositionAlign") && legacyEnabled("DcompCompositionAlign");
					return;
				}
			}
			if (selectedPaths.empty())
			{
				// 新布局字段用空列表标记缺失或解码失败，交给启动期统一修复并写回。
				if constexpr (std::is_same_v<T, Inkeys::ConfigSequence<std::string>>)
				{
					if (groupPath.size() == 4 && groupPath[0] == "UI" && groupPath[1] == "Bar" && groupPath[2] == "Panels")
					{
						if (!jsonValue || !JsonValueCodec<T>::TryRead(*jsonValue, value)) value.Replace({});
						return;
					}
				}
				if constexpr (std::is_same_v<T, Inkeys::ConfigSequence<Inkeys::BarFixedButtonLayoutEntry>>)
				{
					const std::string_view field(name);
					if (field == "CompactFixedButtonsA1" || field == "CompactFixedButtonsA2")
					{
						if (!jsonValue || !JsonValueCodec<T>::TryRead(*jsonValue, value)) value.Replace({});
						return;
					}
				}
			}
			if (!jsonValue) return;

			if constexpr (std::is_same_v<T, IdtAtomic<int>>)
			{
				if (JoinPath(groupPath, name) == "Application.WhiteboardShortcut.NamePreset")
				{
					// 白板只接受精确整数 0..2，避免超宽整数窄化成有效预设。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = candidate >= 0 && candidate <= 2 ? candidate : 0;
					return;
				}

				if (JoinPath(groupPath, name) == "UI.Bar.SelectAndClickThroughMode")
				{
					// 仅整数 1 启用分离式；类型错误、越界及未知值统一回到合并式。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					value = integerType && jsonValue->isInt() && jsonValue->asInt() == 1 ? 1 : 0;
					return;
				}

				if (JoinPath(groupPath, name) == "UI.Bar.StartupPlacement")
				{
					// 启动位置只接受整数 0..6；非法类型或超宽整数不能窄化成有效位置。
					const int candidate = ReadNarrowInt(*jsonValue);
					value = candidate >= 0 && candidate <= 6 ? candidate : 0;
					return;
				}

				{
					const auto workspacePath = JoinPath(groupPath, name);
					const bool workspaceMask = workspacePath == "UI.Bar.Workspace.Ppt.AutoDockMask";
					const bool workspaceDirection = workspacePath == "UI.Bar.Workspace.Ppt.Direction";
					if (workspaceMask || workspaceDirection)
					{
						// 场景进入策略：掩码仅低 4 位、方向仅 0..2；非法类型或越界回默认值。
						const int candidate = ReadNarrowInt(*jsonValue);
						const bool accepted = workspaceMask ? candidate >= 0 && candidate <= 15 : candidate >= 0 && candidate <= 2;
						value = accepted ? candidate : defaultValue.load();
						return;
					}
				}

				if (path == "Experimental.Inkeys3.UI3.StartupPreview.Effect")
				{
					// 先验整数类型及宽度，禁止浮点/布尔或超宽整数被窄化成有效效果。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = static_cast<int>(Inkeys::UI::NormalizeStartupPreviewEffect(candidate));
					return;
				}
				if (path == "Experimental.Inkeys3.UI3.SizeMode")
				{
					// 界面尺寸只接受 0/1 整数；布尔、浮点、超宽或越界值回到大尺寸默认。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = candidate == 0 || candidate == 1 ? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.PalmEraser.ThresholdPercent" || path == "Drawing.PalmEraser.RecognitionWindowMs")
				{
					// 先验证原始整数类型和宽度，禁止浮点、布尔或超宽整数窄化成合法偏好。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					const bool accepted = path == "Drawing.PalmEraser.ThresholdPercent" ? candidate >= 1 && candidate <= 400
						: candidate == 100 || candidate == 150 || candidate == 250 || candidate == 500;
					value = accepted ? candidate : defaultValue.load();
					return;
				}
				if (path == "UI.FrameRate" || path == "Drawing.FrameRate" || path == "Drawing.InkPredictionMode")
				{
					// 离散选项先验整数类型和宽度，避免布尔、浮点或超宽值窄化成有效档位。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					const bool accepted = path == "Drawing.InkPredictionMode" ? candidate >= 0 && candidate <= 2
						: candidate == 30 || candidate == 60 || (path == "Drawing.FrameRate" && (candidate == 120 || candidate == 240));
					value = accepted ? candidate : defaultValue.load();
					return;
				}
				if (path == "UI.Setting.BackdropBlur")
				{
					// 旧开关 false 保持关闭、true 落到新默认“透明度标准”；整数只接受 0..2。
					if (jsonValue->isBool())
					{
						value = jsonValue->asBool() ? defaultValue.load() : 0;
						return;
					}
					const int candidate = ReadNarrowInt(*jsonValue);
					value = candidate >= 0 && candidate <= 2 ? candidate : defaultValue.load();
					return;
				}
				if (path == "UI.Bar.UseTaskbarHeightAsScaleBase")
				{
					// 旧开关 true 必须保留真实任务栏量，不能隐式转成新增的基础量模式 1。
					if (jsonValue->isBool())
					{
						value = jsonValue->asBool() ? 2 : 0;
						return;
					}
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = candidate >= 0 && candidate <= 2 ? candidate : defaultValue.load();
					return;
				}
				if (groupPath.size() == 3 && groupPath[0] == "UI"
					&& groupPath[1] == "Bar" && groupPath[2] == "AutoCollapse")
				{
					// 新策略独立使用 schema 默认值；先验类型与宽度，不能将旧布尔或超宽整数窄化。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = candidate >= 0 && candidate <= 2 ? candidate : defaultValue.load();
					return;
				}

				if (path == "Drawing.Cursor.MouseStyle" || path == "Drawing.Cursor.PenStyle")
				{
					// 旧版“鼠标/笔”类型只接受整数 0/1；非法值恢复默认，不能强转成笔形。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					value = integerType && jsonValue->isInt() && jsonValue->asInt() == 1 ? 1 : 0;
					return;
				}
				if (path == "Application.TeachingSafetyMode" || path == "UI.Setting.EntryAnimation")
				{
					// 安全模式与设置开屏都只有 0..2；类型错误或越界回默认。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					const int maximum = 2;
					value = candidate >= 0 && candidate <= maximum ? candidate : defaultValue.load();
					return;
				}
				if (path == "Application.Logging.RetentionDays" || path == "Application.Logging.MaxSizeMB"
					|| path == "Application.Logging.Threshold")
				{
					// 0 表示永不清理/无限制；其余只接受窄整数且在各自上限内，非法类型或越界回默认值。
					const int candidate = ReadNarrowInt(*jsonValue);
					const int maximum = path == "Application.Logging.RetentionDays" ? 3650
						: path == "Application.Logging.MaxSizeMB" ? 102400 : 4;
					value = candidate >= 0 && candidate <= maximum ? candidate : defaultValue.load();
					return;
				}
				if (path == "Storage.CanvasCache.Tier")
				{
					const int candidate = ReadNarrowInt(*jsonValue);
					value = candidate >= static_cast<int>(Inkeys::CanvasCacheTier::Auto)
						&& candidate <= static_cast<int>(Inkeys::CanvasCacheTier::Custom) ? candidate : defaultValue.load();
					return;
				}
				if (path == "Storage.CanvasCache.CustomUndoMB" || path == "Storage.CanvasCache.CustomCompositionMB")
				{
					using Limits = Inkeys::CanvasCacheCustomLimits;
					const bool undo = path == "Storage.CanvasCache.CustomUndoMB";
					const int minimum = undo ? Limits::UndoMinMB : Limits::CompositionMinMB;
					const int maximum = undo ? Limits::UndoMaxMB : Limits::CompositionMaxMB;
					if (jsonValue->type() != Json::intValue && jsonValue->type() != Json::uintValue)
						value = defaultValue.load();
					else
					{
						// 先按原始整数宽度钳制；超出有符号 64 位的无符号值直接取上限。
						value = jsonValue->isInt64()
							? static_cast<int>(std::clamp<Json::Int64>(jsonValue->asInt64(), minimum, maximum)) : maximum;
					}
					return;
				}
				if (path == "PlugIn.PPTHelper.IdleFadeSeconds")
				{
					// 仅接受设置下拉提供的 0/5/10/15/30；其他类型或数值回退默认 10，避免界面与实际时长不一致。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = candidate == 0 || candidate == 5 || candidate == 10 || candidate == 15 || candidate == 30
						? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.Eraser.Shape" || path == "Drawing.Eraser.CursorPattern" || path == "Drawing.Eraser.CursorTheme")
				{
					// 必须先检查原始整数类型和宽度，防止窄化后误命中合法枚举。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					const int maximum = path == "Drawing.Eraser.CursorTheme" ? 1 : 2;
					value = candidate >= 0 && candidate <= maximum ? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.PalmEraser.Shape")
				{
					// -1 为跟随普通橡皮，0..2 为独立形状；非整数或越界回落默认（跟随）。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -2;
					value = candidate >= -1 && candidate <= 2 ? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.PalmEraser.SizeMode" || path == "Drawing.PalmEraser.SizeMethodCircle"
					|| path == "Drawing.PalmEraser.SizeMethodRectangle" || path == "Drawing.PalmEraser.SizeMethodSquare"
					|| path == "Drawing.PalmEraser.SizeMultiplierPercent")
				{
					// 大小偏好先验原始整数类型和宽度，非法类型或越界值恢复各自默认值。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					const bool multiplier = path == "Drawing.PalmEraser.SizeMultiplierPercent";
					const int minimum = multiplier ? 25 : 0;
					const int maximum = multiplier ? 300 : path == "Drawing.PalmEraser.SizeMode" ? 2 : 3;
					value = candidate >= minimum && candidate <= maximum ? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.Particles.Limit")
				{
					// 先校验原始整数类型和宽度，避免超宽数值窄化成合法档位。
					const int candidate = ReadNarrowInt(*jsonValue);
					value = candidate >= 0 && candidate <= 3 ? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.Cursor.DotHideOnContact")
				{
					// 四态设备选择只接受窄整数，拒绝布尔、浮点和超宽数值。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = candidate >= 0 && candidate <= 3 ? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.Cursor.PenOpacity" || path == "Drawing.Cursor.HighlightPenFillOpacity" ||
					path == "Drawing.Cursor.DotOpacity" || path == "Drawing.Cursor.HighlightDotFillOpacity")
				{
					// 百分比只接受窄整数；非法输入恢复各字段自己的 schema 默认值。
					const int candidate = ReadNarrowInt(*jsonValue);
					value = candidate >= 25 && candidate <= 100 ? candidate : defaultValue.load();
					return;
				}
				if (path == "Drawing.Cursor.Mouse" || path == "Drawing.Cursor.Touch" ||
					path == "Drawing.Cursor.ScreenPen" || path == "Drawing.Cursor.Tablet")
				{
					// 各设备光标样式先验整数类型和宽度；-1/非法/不属于该设备的值（如非触摸的“无光标”）表示沿用旧版配置或默认。
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					const bool touch = path == "Drawing.Cursor.Touch";
					value = candidate >= (touch ? 0 : 1) && candidate <= 5 ? candidate : -1;
					return;
				}
				if (path == "UI.Bar.IconOrder" || path == "UI.Bar.ExpandDirectionAdjustment")
				{
					// 先验证 JSON 整数类型与范围，避免超宽整数窄化后成为合法选项。
					const bool iconOrder = path == "UI.Bar.IconOrder";
					const bool integerType = jsonValue->type() == Json::intValue || jsonValue->type() == Json::uintValue;
					const int candidate = integerType && jsonValue->isInt() ? jsonValue->asInt() : -1;
					value = candidate >= 0 && candidate <= (iconOrder ? 3 : 1) ? candidate : (iconOrder ? 0 : 1);
					return;
				}
			}

			T loadedValue{};
			if (!JsonValueCodec<T>::TryRead(*jsonValue, loadedValue)) return;

			AssignConfigValue(value, loadedValue);
		}

		template <typename T>
		void HandleHiddenValue(const char*, Inkeys::ConfigDetail::ConfigReadOnlyValue<T>&, bool, bool, const char*)
		{
			// H 只用于输出，不从文件或默认值覆盖来源。
		}

	private:
		const Json::Value& root;
		const std::vector<std::string>& selectedPaths;
		bool includeWriteOnly = false;
		std::vector<std::string> groupPath;
	};

	class WriteDocumentHandler
	{
	public:
		explicit WriteDocumentHandler(Json::Value& rootIn) : root(rootIn) {}

		void EnterGroup(const char* name)
		{
			groupPath.emplace_back(ResolveJsonGroupName(name));
			(void)EnsureObjectPath(root, groupPath);
		}

		void LeaveGroup()
		{
			if (!groupPath.empty()) groupPath.pop_back();
		}

		template <typename T>
		void HandleValue(const char* name, T& value, const T&, bool, Inkeys::ConfigUploadMode, const char*)
		{
			Json::Value& parent = EnsureObjectPath(root, groupPath);
			parent[name] = JsonValueCodec<T>::ToJson(value);
		}

		template <typename T>
		void HandleHiddenValue(const char* name, Inkeys::ConfigDetail::ConfigReadOnlyValue<T>& value, bool writeFile, bool, const char*)
		{
			Json::Value& parent = EnsureObjectPath(root, groupPath);
			// 关闭输出时不取来源快照，不占用来源锁。
			Json::Value snapshot;
			if (writeFile) snapshot = JsonValueCodec<T>::ToJson(value.Snapshot());
			Inkeys::ConfigDetail::WriteHiddenConfigValue(parent, name, snapshot, writeFile);
		}

	private:
		Json::Value& root;
		std::vector<std::string> groupPath;
	};

	class UploadInfoHandler
	{
	public:
		void EnterGroup(const char* name)
		{
			groupPath.emplace_back(name);
		}

		void LeaveGroup()
		{
			if (!groupPath.empty()) groupPath.pop_back();
		}

		template <typename T>
		void HandleValue(const char* name, T& value, const T&, bool, Inkeys::ConfigUploadMode uploadMode, const char* uploadName)
		{
			if (uploadMode != Inkeys::ConfigUploadMode::Upload) return;

			std::string valueText = JsonValueToUploadText(JsonValueCodec<T>::ToJson(value));
			AppendUploadText(name, std::move(valueText), uploadName);
		}

		template <typename T>
		void HandleHiddenValue(const char* name, Inkeys::ConfigDetail::ConfigReadOnlyValue<T>& value, bool, bool writeReferer, const char* uploadName)
		{
			if (!writeReferer) return;
			T snapshot = value.Snapshot();
			std::string valueText = JsonValueToUploadText(JsonValueCodec<T>::ToJson(snapshot));
			const std::string keyText = UsesFullUploadPath(uploadName) ? JoinPath(groupPath, name) : std::string(uploadName);
			Inkeys::ConfigDetail::AppendConfigUploadValue(result, keyText, std::move(valueText), writeReferer, JoinPath(groupPath, name) == "Info.UserId");
		}

		const std::string& GetResult() const
		{
			return result;
		}

	private:
		void AppendUploadText(const char* name, std::string valueText, const char* uploadName)
		{
			const std::string keyText = UsesFullUploadPath(uploadName) ? JoinPath(groupPath, name) : std::string(uploadName);
			Inkeys::ConfigDetail::AppendConfigUploadValue(result, keyText, std::move(valueText), true);
		}

		std::string result;
		std::vector<std::string> groupPath;
	};
}

namespace Inkeys::ConfigDetail
{
	void SetDefaultLargeScreenDevice(bool largeScreen) noexcept
	{
		defaultLargeScreenDevice.store(largeScreen, std::memory_order_relaxed);
	}

	bool GetDefaultLargeScreenDevice() noexcept
	{
		return defaultLargeScreenDevice.load(std::memory_order_relaxed);
	}

	void WriteHiddenConfigValue(Json::Value& parent, const char* name, const Json::Value& value, bool writeFile)
	{
		// AutoClean 关闭时也不能保留明确禁止输出的已知 H 键。
		if (writeFile) parent[name] = value;
		else parent.removeMember(name);
	}

	void AppendConfigUploadValue(std::string& result, const std::string& key, std::string value, bool writeReferer, bool stripGuidBraces)
	{
		if (!writeReferer) return;
		// 只规范化发送副本，磁盘和来源中的 GUID 仍保留花括号。
		if (stripGuidBraces)
			std::erase_if(value, [](char ch) { return ch == '{' || ch == '}'; });
		MakeUploadTextSingleLine(value);
		result += StringToUrlencode(key);
		result += '=';
		result += StringToUrlencode(value);
		result += ';';
	}
}

namespace Inkeys
{
	std::pair<int, std::wstring> Config::GetShortcutNamePreference() const
	{
		std::shared_lock lock(rwMutex);
		const auto& shortcut = Application.Shortcut;
		return { Business::DesktopShortcut::NormalizePreset(shortcut.NamePreset.load(), shortcut.CustomName), shortcut.CustomName };
	}

	bool Config::SetShortcutNamePreference(int preset, std::wstring customName)
	{
		using namespace Business::DesktopShortcut;
		if (preset < Default || preset > Custom || (preset == Custom && !IsValidName(customName))) return false;
		// 名称对与整个 Config 的异步快照复制共用锁，不能只保护写盘队列。
		std::unique_lock lock(rwMutex);
		auto& shortcut = Application.Shortcut;
		if (shortcut.NamePreset.load() == preset && shortcut.CustomName == customName) return false;
		shortcut.NamePreset = preset;
		shortcut.CustomName = std::move(customName);
		return true;
	}

	std::pair<int, std::wstring> Config::GetWhiteboardShortcutNamePreference() const
	{
		std::shared_lock lock(rwMutex);
		const auto& shortcut = Application.WhiteboardShortcut;
		return { Business::DesktopShortcut::NormalizePreset(shortcut.NamePreset.load(), shortcut.CustomName,
			true, 0, Business::DesktopShortcut::Kind::Whiteboard), shortcut.CustomName };
	}

	bool Config::SetWhiteboardShortcutNamePreference(int preset, std::wstring customName)
	{
		using namespace Business::DesktopShortcut;
		if (preset < Default || preset > WhiteboardCustom || (preset == WhiteboardCustom && !IsValidName(customName))) return false;
		// 白板名称对与应用名称一样受 Config 快照锁保护。
		std::unique_lock lock(rwMutex);
		auto& shortcut = Application.WhiteboardShortcut;
		if (shortcut.NamePreset.load() == preset && shortcut.CustomName == customName) return false;
		shortcut.NamePreset = preset;
		shortcut.CustomName = std::move(customName);
		return true;
	}

	Config::UpdateTarget Config::GetUpdateTarget() const
	{
		std::shared_lock lock(rwMutex);
		return { Application.Update.Enable.load(), Application.Update.Channel, Application.Update.Architecture };
	}

	void Config::SetUpdateChannel(std::string channel)
	{
		std::unique_lock lock(rwMutex);
		Application.Update.Channel = std::move(channel);
	}

	void Config::SetUpdateArchitecture(std::string architecture)
	{
		std::unique_lock lock(rwMutex);
		Application.Update.Architecture = std::move(architecture);
	}

	void Config::SetPptHelperPositions(double bottomX, double bottomY, double middleX, double middleY, bool remember)
	{
		std::unique_lock lock(rwMutex);
		auto& ppt = PlugIn.PPTHelper;
		ppt.BottomBothWidth = bottomX;
		ppt.BottomBothHeight = bottomY;
		ppt.MiddleBothWidth = middleX;
		ppt.MiddleBothHeight = middleY;
		ppt.MemoryWidgetPosition = remember;
	}

	bool Config::ReadAll()
	{
		unique_lock<shared_mutex> lock(rwMutex);
		const bool readOk = ReadImpl(std::vector<std::string>{});
		compactLayoutPending = panelLayoutPending = readOk && hasLoadedDocument;
		if (readOk && hasLoadedDocument)
		{
			readAllDocument = loadedDocument;
			hasReadAllDocument = true;
		}
		else
		{
			readAllDocument = Json::Value(Json::objectValue);
			hasReadAllDocument = false;
		}
		return readOk;
	}

	bool Config::ReadAllHasValue(std::string_view dottedPath) const
	{
		shared_lock<shared_mutex> lock(rwMutex);
		if (!hasReadAllDocument) return false;
		const Json::Value* node = &readAllDocument;
		std::size_t begin = 0;
		while (begin <= dottedPath.size())
		{
			const std::size_t end = (std::min)(dottedPath.find('.', begin), dottedPath.size());
			const std::string key(dottedPath.substr(begin, end - begin));
			if (!node->isObject() || !node->isMember(key)) return false;
			node = &(*node)[key];
			begin = end + 1;
		}
		return true;
	}

	bool Config::ReadMini(std::initializer_list<std::string_view> paths, bool readOnly)
	{
		unique_lock<shared_mutex> lock(rwMutex);
		return ReadImpl(NormalizePaths(paths), readOnly);
	}

	Inkeys::Input::Bindings::Config Config::GetShortcutBindings() const
	{
		std::shared_lock lock(rwMutex);
		const auto& saved = Input.Shortcuts.Bindings;
		if (saved.unsupported) return Keys::Config{ false, {} };
		return saved.value ? *saved.value : Keys::Defaults();
	}

	bool Config::SaveShortcutBindings(const Keys::Config& next)
	{
		if (!ValidShortcuts(next)) return false;
		auto candidate = next;
		std::unique_lock lock(rwMutex);
		auto& saved = Input.Shortcuts.Bindings;
		// 只允许沿用原来失联组件的保留键，不能新建冲突项，也不阻碍恢复冲突期间保存其他设置。
		if (next.navigation)
			for (const auto& item : next.bindings)
			{
				if (!item.enabled || !Keys::Reserved(item.trigger)) continue;
				if (!saved.value || (!saved.value->navigation && !Keys::Unavailable(item)) ||
					std::find(saved.value->bindings.begin(), saved.value->bindings.end(), item) == saved.value->bindings.end())
					return false;
			}
		// 整份配置共用同一把写锁。原子替换成功前，内存和下一次普通 Write 都只认旧值。
		if (saved.unsupported || !WriteLocked(&candidate)) return false;
		saved.value = std::move(candidate);
		return true;
	}

	bool Config::Write()
	{
		unique_lock<shared_mutex> lock(rwMutex);
		return WriteLocked();
	}

	bool Config::WriteLocked(const Keys::Config* shortcuts)
	{
		if (!hasLoadedDocument && !hasReadAllDocument)
		{
			const std::wstring path = GetFilePath();
			const DWORD attributes = GetFileAttributesW(path.c_str());
			if (attributes != INVALID_FILE_ATTRIBUTES)
			{
				// 已存在但坏/超限/不可读的配置不能被默认值覆盖。
				Json::Value existing;
				if (!LoadDocumentOnly(existing)) return false;
				loadedDocument = existing;
				hasLoadedDocument = true;
			}
			else
			{
				const DWORD error = GetLastError();
				if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
					return false;
			}
		}
		const bool autoCleanEnabled = LoadConfigValue(this->Config.AutoClean);

		Json::Value baseRoot = Json::Value(Json::objectValue);
		if (!autoCleanEnabled)
		{
			if (hasReadAllDocument)
			{
				baseRoot = readAllDocument;
			}
			else if (hasLoadedDocument)
			{
				baseRoot = loadedDocument;
			}
			else
			{
				Json::Value loadedRoot;
				if (LoadDocumentOnly(loadedRoot))
				{
					baseRoot = loadedRoot;
					loadedDocument = loadedRoot;
					hasLoadedDocument = true;
					readAllDocument = loadedRoot;
					hasReadAllDocument = true;
				}
			}

			if (!baseRoot.isObject()) baseRoot = Json::Value(Json::objectValue);
		}

		Json::Value outputRoot = autoCleanEnabled ? Json::Value(Json::objectValue) : baseRoot;
		OverlayDocument(outputRoot);
		auto& saved = Input.Shortcuts.Bindings;
		ShortcutBindingPreferences initial;
		auto& bindings = outputRoot["Input"]["Shortcuts"]["Bindings"];
		if (!saved.value && !saved.unsupported)
		{
			// 尚未全量读取（例如只做了 ReadMini）时不得用默认值覆盖磁盘上的新版记录。
			const auto& original = hasReadAllDocument ? readAllDocument : loadedDocument;
			if (const auto* previous = TryGetValueAtPath(original, { "Input", "Shortcuts" }, "Bindings"))
			{
				JsonValueCodec<ShortcutBindingPreferences>::TryRead(*previous, initial);
				if (shortcuts && initial.unsupported) return false;
				bindings = *previous;
			}
			else if (!shortcuts)
			{
				initial.value = MigrateShortcuts(TryGetValueAtPath(original, { "Input" }, "Shortcuts")
					? original : outputRoot);
				bindings = JsonValueCodec<ShortcutBindingPreferences>::Encode(*initial.value);
			}
		}
		if (shortcuts) bindings = JsonValueCodec<ShortcutBindingPreferences>::Encode(*shortcuts);
		auto& draw3Node = outputRoot["Experimental"]["Inkeys3"]["Draw3"];
		draw3Node.removeMember("EnableDirectComposition");
		// 交换链类型已由呈现方式固定，旧偏好键不再写回。
		draw3Node.removeMember("SwapChainMode");
		// 即使保留未知配置，也只从白板位置分组移除已退役的两个键。
		auto& workspace = outputRoot["UI"]["Bar"]["Workspace"];
		if (workspace.isMember("Whiteboard") && workspace["Whiteboard"].isObject())
		{
			auto& whiteboard = workspace["Whiteboard"];
			whiteboard.removeMember("AutoDockMask");
			whiteboard.removeMember("Direction");
		}
		if (compactLayoutPending || panelLayoutPending)
		{
			// Bar 注册前也会写配置，保留新字段的原始缺失/错误状态供布局初始化处理。
			auto& bar = outputRoot["UI"]["Bar"];
			const auto preserve = [&](const char* key)
			{
				if (const auto* original = TryGetValueAtPath(readAllDocument, {"UI", "Bar"}, key))
					bar[key] = *original;
				else bar.removeMember(key);
			};
			if (compactLayoutPending)
			{
				preserve("CompactFixedButtonsA1");
				preserve("CompactFixedButtonsA2");
			}
			if (panelLayoutPending) preserve("Panels");
		}
		// 边缘已改为输入设备固定策略；即使保留未知键，也不再写回已退役的三个开关。
		auto& cursorNode = outputRoot["Drawing"]["Cursor"];
		cursorNode.removeMember("MouseHighlightEdge");
		cursorNode.removeMember("ScreenPenHighlightEdge");
		cursorNode.removeMember("DigitizerHighlightEdge");
		// 旧版 SecRandom 的三个内置组件已删除（改由 SecRandom 插件提供）：即使保留未知配置，也不再写回它们的旧开关。
		auto& shortcutNode = outputRoot["UI"]["Bar"]["ShortcutButton"];
		if (shortcutNode.isMember("RollCall") && shortcutNode["RollCall"].isObject())
		{
			auto& rollCall = shortcutNode["RollCall"];
			rollCall.removeMember("SecRandom1");
			rollCall.removeMember("SecRandom2");
			rollCall.removeMember("SecRandom2Compat");
		}
		// 更新频道已迁至 Application.Update.Channel，不再写回旧的只读镜像。
		if (outputRoot.isMember("$Info") && outputRoot["$Info"].isObject()) outputRoot["$Info"].removeMember("UpdateChannel");

		if (!WriteDocumentToFile(GetFilePath(), outputRoot)) return false;
		if (!shortcuts && (initial.value || initial.unsupported)) saved = std::move(initial);

		loadedDocument = outputRoot;
		hasLoadedDocument = true;
		readAllDocument = outputRoot;
		hasReadAllDocument = true;
		return true;
	}

	bool Config::SetWhiteboardThemeDefault(std::uint32_t backgroundRgb, std::uint32_t pattern) noexcept
	{
		if (backgroundRgb > 0xFFFFFF || pattern > 2) return false;
		const WhiteboardThemePreference next{ backgroundRgb, pattern };
		return Drawing.Whiteboard.DefaultTheme.exchange(next) != next;
	}

	std::string Config::GetUploadInfo()
	{
		shared_lock<shared_mutex> lock(rwMutex);
		UploadInfoHandler handler;
		TraverseSchema(handler);
		return handler.GetResult();
	}

	std::wstring Config::GetFilePath() const
	{
		return globalPath + L"Inkeys\\Config\\main.json";
	}

	void Config::ResetToDefaults()
	{
		std::unique_lock lock(rwMutex);
		auto unsupported = std::move(Input.Shortcuts.Bindings.unsupported);
		ApplyDefaults(std::vector<std::string>{});
		if (unsupported) Input.Shortcuts.Bindings.unsupported = std::move(unsupported);
		else Input.Shortcuts.Bindings.value = Keys::Defaults();
		compactLayoutPending = panelLayoutPending = false;
	}

	bool Config::ReadImpl(const std::vector<std::string>& paths, bool readOnly)
	{
		ApplyDefaults(paths);

		Json::Value parsedRoot;
		if (!LoadDocumentOnly(parsedRoot))
		{
			loadedDocument = Json::Value(Json::objectValue);
			hasLoadedDocument = false;
			return false;
		}

		// 先迁移旧单数组，再套用文档，避免新区默认值挡住拆分结果。
		// 直接写回完整迁移文档；不能依赖 Bar 后续恰好再次规范化 A1/A2。
		// 只读启动检查不能为了布局兼容而改写配置文件。
		if (!readOnly && TryMigrateLegacyBarButtonLayout(parsedRoot))
			(void)WriteDocumentToFile(GetFilePath(), parsedRoot);
		ApplyDocument(parsedRoot, paths);
		loadedDocument = parsedRoot;
		hasLoadedDocument = true;
		return true;
	}

	BarLayoutConfigValues Config::GetBarLayout() const
	{
		std::shared_lock lock(rwMutex);
		return { UI.Bar.FixedButtonsA1.Snapshot(), UI.Bar.FixedButtonsA2.Snapshot(),
			UI.Bar.CompactFixedButtonsA1.Snapshot(), UI.Bar.CompactFixedButtonsA2.Snapshot(),
			UI.Bar.ExtensionButtons.Snapshot() };
	}

	template<class Flags, class Visitor>
	static void VisitLegacyBarComponents(Flags& flags, Visitor visit)
	{
		visit(BarComponentId::Explorer, flags.Appliance.Explorer);
		visit(BarComponentId::Taskmgr, flags.Appliance.Taskmgr);
		visit(BarComponentId::Control, flags.Appliance.Control);
		visit(BarComponentId::Desktop, flags.System.Desktop);
		visit(BarComponentId::LockWorkStation, flags.System.LockWorkStation);
		visit(BarComponentId::Keyboardesc, flags.Keyboard.Keyboardesc);
		visit(BarComponentId::KeyboardAltF4, flags.Keyboard.KeyboardAltF4);
		visit(BarComponentId::NamePicker, flags.RollCall.NamePicker);
		visit(BarComponentId::ClassislandSettings, flags.Linkage.ClassislandSettings);
		visit(BarComponentId::ClassislandProfile, flags.Linkage.ClassislandProfile);
		visit(BarComponentId::ClassislandClassswap, flags.Linkage.ClassislandClassswap);
	}

	std::vector<std::string> Config::GetLegacyBarComponents() const
	{
		std::shared_lock lock(rwMutex);
		std::vector<std::string> enabled;
		VisitLegacyBarComponents(UI.Bar.ShortcutButton, [&](const char* id, const auto& flag)
		{
			if (flag.load()) enabled.emplace_back(id);
		});
		return enabled;
	}

	bool Config::ReplaceBarLayout(BarLayoutConfigValues values, bool clearLegacy,
		std::optional<Inkeys::UI::Bar::PanelLayoutValues> startupPanels)
	{
		// 与整份配置复制和保存互斥，避免读到部分导入的布局。
		std::unique_lock lock(rwMutex);
		UI.Bar.FixedButtonsA1.Replace(std::move(values.a1));
		UI.Bar.ExtensionButtons.Replace(std::move(values.extension));
		UI.Bar.FixedButtonsA2.Replace(std::move(values.a2));
		UI.Bar.CompactFixedButtonsA1.Replace(std::move(values.compactA1));
		UI.Bar.CompactFixedButtonsA2.Replace(std::move(values.compactA2));
		compactLayoutPending = false;
		if (startupPanels) ReplacePanelLayoutLocked(std::move(*startupPanels));
		bool cleared = false;
		if (clearLegacy)
			VisitLegacyBarComponents(UI.Bar.ShortcutButton, [&](const char*, auto& flag) { cleared |= flag.exchange(false); });
		return cleared;
	}

	Inkeys::UI::Bar::PanelLayoutValues Config::GetPanelLayout() const
	{
		using Inkeys::UI::Bar::PanelListId;
		std::shared_lock lock(rwMutex);
		Inkeys::UI::Bar::PanelLayoutValues values;
		const auto& panels = UI.Bar.Panels;
		// 2026-12-15 颜色改为行优先排列，字段由 Colors 改名 ColorRows：旧的列优先顺序不再读取，首次启动回到默认（外观同旧默认）。
		values[PanelListId::DrawColors] = panels.Draw.ColorRows.Snapshot();
		values[PanelListId::DrawPenTypes] = panels.Draw.PenTypes.Snapshot();
		values[PanelListId::DrawThicknessBrush] = panels.Draw.ThicknessBrush.Snapshot();
		values[PanelListId::DrawThicknessHighlighter] = panels.Draw.ThicknessHighlighter.Snapshot();
		values[PanelListId::DrawThicknessLaser] = panels.Draw.ThicknessLaser.Snapshot();
		values[PanelListId::GeometryPages] = panels.Geometry.Pages.Snapshot();
		values[PanelListId::GeometryRegular] = panels.Geometry.Regular.Snapshot();
		values[PanelListId::GeometrySolid] = panels.Geometry.Solid.Snapshot();
		values[PanelListId::GeometryCoordinateFunction] = panels.Geometry.CoordinateFunction.Snapshot();
		values[PanelListId::EraserSizes] = panels.Eraser.Sizes.Snapshot();
		values[PanelListId::EraserActions] = panels.Eraser.Actions.Snapshot();
		return values;
	}

	void Config::ReplacePanelLayout(Inkeys::UI::Bar::PanelLayoutValues values)
	{
		std::unique_lock lock(rwMutex);
		ReplacePanelLayoutLocked(std::move(values));
	}

	void Config::ReplacePanelLayoutLocked(Inkeys::UI::Bar::PanelLayoutValues values)
	{
		using Inkeys::UI::Bar::PanelListId;
		auto& panels = UI.Bar.Panels;
		panels.Draw.ColorRows.Replace(std::move(values[PanelListId::DrawColors]));
		panels.Draw.PenTypes.Replace(std::move(values[PanelListId::DrawPenTypes]));
		panels.Draw.ThicknessBrush.Replace(std::move(values[PanelListId::DrawThicknessBrush]));
		panels.Draw.ThicknessHighlighter.Replace(std::move(values[PanelListId::DrawThicknessHighlighter]));
		panels.Draw.ThicknessLaser.Replace(std::move(values[PanelListId::DrawThicknessLaser]));
		panels.Geometry.Pages.Replace(std::move(values[PanelListId::GeometryPages]));
		panels.Geometry.Regular.Replace(std::move(values[PanelListId::GeometryRegular]));
		panels.Geometry.Solid.Replace(std::move(values[PanelListId::GeometrySolid]));
		panels.Geometry.CoordinateFunction.Replace(std::move(values[PanelListId::GeometryCoordinateFunction]));
		panels.Eraser.Sizes.Replace(std::move(values[PanelListId::EraserSizes]));
		panels.Eraser.Actions.Replace(std::move(values[PanelListId::EraserActions]));
		panelLayoutPending = false;
	}

	bool Config::TryMigrateLegacyBarButtonLayout(Json::Value& root)
	{
		if (!root.isObject() || !root.isMember("UI") || !root["UI"].isObject()) return false;
		Json::Value& uiNode = root["UI"];
		if (!uiNode.isMember("Bar") || !uiNode["Bar"].isObject()) return false;
		Json::Value& barNode = uiNode["Bar"];

		// 已有任一新字段时不再从旧数组迁移，避免覆盖用户新区配置。
		const bool hasNewLayoutFields =
			barNode.isMember("FixedButtonsA1")
			|| barNode.isMember("ExtensionButtons")
			|| barNode.isMember("FixedButtonsA2");
		if (hasNewLayoutFields) return false;
		if (!barNode.isMember("ButtonLayout") || !barNode["ButtonLayout"].isArray()) return false;

		auto sizeText = [](BarButtonSizeKind size) -> const char*
		{
			switch (size)
			{
			case BarButtonSizeKind::TwoTwo: return "twoTwo";
			case BarButtonSizeKind::TwoOne: return "twoOne";
			case BarButtonSizeKind::OneTwo: return "oneTwo";
			case BarButtonSizeKind::OneOne: return "oneOne";
			}
			return "twoTwo";
		};

		auto makeFixedObject = [&](const std::string& id) -> Json::Value
		{
			Json::Value item(Json::objectValue);
			item["Id"] = id;
			item["Size"] = sizeText(DefaultSizeForBarButtonId(id));
			return item;
		};

		auto makeExtensionObject = [&](const std::string& id, bool visible) -> Json::Value
		{
			Json::Value item(Json::objectValue);
			item["Id"] = id;
			item["Size"] = sizeText(DefaultSizeForBarButtonId(id));
			item["Visible"] = visible;
			return item;
		};

		Json::Value fixedA1Json(Json::arrayValue);
		Json::Value extensionJson(Json::arrayValue);
		Json::Value fixedA2Json(Json::arrayValue);

		for (Json::ArrayIndex index = 0; index < barNode["ButtonLayout"].size(); index++)
		{
			const Json::Value& jsonValue = barNode["ButtonLayout"][index];
			if (!jsonValue.isObject()) return false;
			if (!jsonValue.isMember("Id") || !jsonValue["Id"].isString()) return false;

			const std::string id = jsonValue["Id"].asString();
			if (id.empty()) return false;

			bool visible = true;
			if (jsonValue.isMember("Visible"))
			{
				if (!jsonValue["Visible"].isBool()) return false;
				visible = jsonValue["Visible"].asBool();
			}

// 旧布局中的 Divider 不迁入三区配置；交界分割线改由运行时注入。
			if (IsRuntimeBoundaryDividerId(id)) continue;
			// 旧 Pierce 已退出产品合同，迁移时直接丢弃而不是伪装成扩展按钮。
			if (IsRetiredLegacyBarButtonId(id)) continue;
			if (IsFixedButtonsA1Id(id)) fixedA1Json.append(makeFixedObject(id));
			else if (IsFixedButtonsA2Id(id)) fixedA2Json.append(makeFixedObject(id));
			else extensionJson.append(makeExtensionObject(id, visible));
			}

		// 只有拆分旧数组时才识别旧出厂顺序；新区允许用户主动排成同一顺序。
		const char* oldOrder[] = { BarButtonId::Select, BarButtonId::Draw, BarButtonId::Eraser,
			BarButtonId::Geometry, BarButtonId::Recall, BarButtonId::Clean };
		bool oldDefault = fixedA1Json.size() == std::size(oldOrder);
		for (Json::ArrayIndex i = 0; oldDefault && i < fixedA1Json.size(); ++i)
			oldDefault = fixedA1Json[i]["Id"].asString() == oldOrder[i];
		if (oldDefault)
		{
			fixedA1Json.clear();
			for (const auto& entry : MakeDefaultFixedButtonsA1().Snapshot())
				fixedA1Json.append(makeFixedObject(entry.Id));
		}

		// 迁移结果写回文档节点；A 区是否合法由后续 Load 严校验决定。
		barNode["FixedButtonsA1"] = fixedA1Json;
		barNode["ExtensionButtons"] = extensionJson;
		barNode["FixedButtonsA2"] = fixedA2Json;
		barNode.removeMember("ButtonLayout");
		return true;
	}
	void Config::ApplyDefaults(const std::vector<std::string>& paths)
	{
		DefaultValueHandler handler(paths);
		TraverseSchema(handler);
	}

	void Config::ApplyDocument(const Json::Value& root, const std::vector<std::string>& paths, bool includeWriteOnly)
	{
		ReadDocumentHandler handler(root, paths, includeWriteOnly);
		TraverseSchema(handler);
		auto& saved = Input.Shortcuts.Bindings;
		if (IsSelectedValuePath("Input.Shortcuts.Bindings", paths) && !saved.value && !saved.unsupported)
			saved.value = MigrateShortcuts(root);
		auto& shortcut = Application.Shortcut;
		shortcut.NamePreset = Business::DesktopShortcut::NormalizePreset(shortcut.NamePreset.load(), shortcut.CustomName);
		auto& whiteboard = Application.WhiteboardShortcut;
		whiteboard.NamePreset = Business::DesktopShortcut::NormalizePreset(whiteboard.NamePreset.load(), whiteboard.CustomName,
			true, 0, Business::DesktopShortcut::Kind::Whiteboard);
	}

	void Config::OverlayDocument(Json::Value& root)
	{
		WriteDocumentHandler handler(root);
		TraverseSchema(handler);
	}

	bool Config::LoadDocumentOnly(Json::Value& outRoot) const
	{
		outRoot = Json::Value(Json::objectValue);

		HANDLE fileHandle = NULL;
		if (!OccupyConfigFileForRead(&fileHandle, GetFilePath()))
		{
			UnOccupyConfigFile(&fileHandle);
			return false;
		}

		LARGE_INTEGER fileSize;
		if (!GetFileSizeEx(fileHandle, &fileSize))
		{
			UnOccupyConfigFile(&fileHandle);
			return false;
		}

		if (fileSize.QuadPart <= 0 ||
			fileSize.QuadPart > kMaxConfigFileBytes ||
			fileSize.QuadPart > static_cast<LONGLONG>(MAXDWORD))
		{
			UnOccupyConfigFile(&fileHandle);
			return false; // 文件过大
		}

		const DWORD dwSize = static_cast<DWORD>(fileSize.QuadPart);
		std::string jsonContent(dwSize, '\0');

		DWORD bytesRead = 0;
		if (SetFilePointer(fileHandle, 0, NULL, FILE_BEGIN) == INVALID_SET_FILE_POINTER)
		{
			UnOccupyConfigFile(&fileHandle);
			return false;
		}

		if (dwSize > 0)
		{
			if (!ReadFile(fileHandle, jsonContent.data(), dwSize, &bytesRead, NULL) || bytesRead != dwSize)
			{
				UnOccupyConfigFile(&fileHandle);
				return false;
			}
		}

		UnOccupyConfigFile(&fileHandle);

		if (jsonContent.compare(0, 3, "\xEF\xBB\xBF") == 0) jsonContent.erase(0, 3);

		std::istringstream jsonContentStream(jsonContent);
		Json::CharReaderBuilder readerBuilder;
		readerBuilder["stackLimit"] = 64;
		std::string jsonErr;

		try
		{
			return Json::parseFromStream(readerBuilder, jsonContentStream,
				&outRoot, &jsonErr) && outRoot.isObject();
		}
		catch (...) { return false; }
	}

	bool Config::WriteDocumentToFile(const std::wstring& filePath, const Json::Value& root)
	{
		Json::StreamWriterBuilder writerBuilder;
		writerBuilder["indentation"] = "\t";
		std::string jsonContent = "\xEF\xBB\xBF" + Json::writeString(writerBuilder, root);
		if (jsonContent.empty() || jsonContent.size() >
			static_cast<std::size_t>(kMaxConfigFileBytes))
			return false;
		return Inkeys::PptSettings::WriteAtomically(filePath, jsonContent);
	}
}

// 与普通头文件中的声明保持相同的全局模块归属。
extern "C++"
{
namespace Inkeys::Input::Bindings
{
	Config ReadConfig()
	{
		return Inkeys::config.GetShortcutBindings();
	}

	bool SaveConfig(const Config& next)
	{
		return Inkeys::config.SaveShortcutBindings(next);
	}
}
}
