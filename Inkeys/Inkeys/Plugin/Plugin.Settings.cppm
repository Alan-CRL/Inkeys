module;

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module Inkeys.Plugin.Settings;

// 插件的声明式设置项：声明文件的解析与校验、按语言取文字、取值表、运行期状态（是否可用、说明文字覆盖）、
// 取值文件的读写。
// 纯数据加锁：不持有任何界面对象，不在锁内调用回调。插件一侧（运行时的 inkeys.settings 服务）与
// 界面一侧（设置页的插件详情子页）都往里读写；界面靠修订号得知“该重新取一份视图了”。
// 只依赖标准库、Windows.h 与 jsoncpp，供宿主与无界面测试共用。
export namespace Inkeys::Plugin
{
	// ---- 上限 ----
	inline constexpr std::size_t MaxSettingsDeclarationBytes = 256 * 1024; // 声明文件
	inline constexpr std::size_t MaxSettingItems = 200;                    // 条目数
	inline constexpr std::size_t MaxSettingIdLength = 64;                  // 条目 ID 的字符数
	inline constexpr std::size_t MaxSettingOptions = 64;                   // 下拉的选项数
	inline constexpr std::size_t MaxSettingOptionValueBytes = 128;         // 选项 value 的字节数
	// 文字是不可信输入：超出下列长度（UTF-16 码元）的部分截掉。
	inline constexpr std::size_t MaxSettingTitleLength = 128;
	inline constexpr std::size_t MaxSettingDescriptionLength = 512;        // 说明、说明文字条目
	inline constexpr std::size_t MaxSettingLabelLength = 64;               // 选项文字、按钮文字
	// 文本条目的长度上限（UTF-16 码元）：声明里没写 maxLength 时取默认值。
	inline constexpr std::size_t DefaultSettingTextLength = 256;
	inline constexpr std::size_t MaxSettingTextLength = 1024;

	inline constexpr int SupportedSettingsVersion = 1;
	inline constexpr wchar_t SettingsValuesFileName[] = L"settings.json"; // 位于插件的 Data\ 目录

	// ---- 文字 ----
	// UTF-8 文本按 UTF-16 码元计的长度。
	[[nodiscard]] std::size_t Utf16Length(std::string_view utf8) noexcept;
	// 截到不超过 maxUnits 个 UTF-16 码元，截断点落在字符边界上。
	[[nodiscard]] std::string TruncateUtf16(std::string_view utf8, std::size_t maxUnits);

	// 一段可按语言给出多份的文字。声明里写成字符串时只有一项、语言标记为空；
	// 写成“语言标记 → 字符串”的对象时每种语言一项，按语言标记的字典序排列。
	struct SettingText
	{
		std::vector<std::pair<std::string, std::string>> variants; // 语言标记 → 文字（UTF-8）
		[[nodiscard]] bool Empty() const noexcept { return variants.empty(); }
	};
	// 取值顺序：当前界面语言、同主语言的任一项、en-US、第一项。没有任何一项时返回空串。
	[[nodiscard]] std::string ResolveSettingText(const SettingText& text, std::string_view languageTag);

	// ---- 声明 ----
	enum class SettingType : std::uint8_t { Section, Note, Toggle, Select, Slider, Integer, Number, Text, Button };

	// 取值的类型。toggle → Bool；integer → Int；slider、number → Number；select、text → String；其余没有值。
	enum class SettingValueKind : std::uint8_t { None, Bool, Int, Number, String };
	[[nodiscard]] SettingValueKind ValueKindOf(SettingType type) noexcept;

	struct SettingValue
	{
		SettingValueKind kind = SettingValueKind::None;
		bool boolean = false;
		std::int64_t integer = 0;
		double number = 0.0;
		std::string text; // UTF-8
		bool operator==(const SettingValue&) const = default;

		[[nodiscard]] static SettingValue Bool(bool value) { SettingValue result; result.kind = SettingValueKind::Bool; result.boolean = value; return result; }
		[[nodiscard]] static SettingValue Int(std::int64_t value) { SettingValue result; result.kind = SettingValueKind::Int; result.integer = value; return result; }
		[[nodiscard]] static SettingValue Number(double value) { SettingValue result; result.kind = SettingValueKind::Number; result.number = value; return result; }
		[[nodiscard]] static SettingValue String(std::string value) { SettingValue result; result.kind = SettingValueKind::String; result.text = std::move(value); return result; }
	};

	struct SettingOption
	{
		std::string value; // 保存与读写用的值
		SettingText label; // 界面上显示的文字；声明里没写时用 value
	};

	struct SettingItem
	{
		SettingType type = SettingType::Note;
		std::string id;          // section 与 note 没有 ID
		SettingText title;       // note 没有标题
		SettingText description; // note 的正文也放在这里
		SettingText label;       // 仅 button：按钮上的文字
		SettingValue defaultValue;
		std::int64_t minimumInt = INT64_MIN; // integer
		std::int64_t maximumInt = INT64_MAX;
		double minimum = 0.0;                // slider、number
		double maximum = 0.0;
		double step = 0.0;                   // 0 表示声明里没写
		std::size_t maxLength = DefaultSettingTextLength; // text：UTF-16 码元
		std::vector<SettingOption> options;  // select
	};

	struct SettingsDeclaration
	{
		std::vector<SettingItem> items; // 按声明顺序
	};

	enum class SettingsDeclarationError : std::uint8_t
	{
		None,
		Unreadable,         // 声明文件不存在、读不出、过大或路径不安全
		NotJson,            // 不是合法的 UTF-8 JSON，或根不是对象
		UnsupportedVersion, // version 不是 1
		InvalidItems,       // 缺 items、不是数组或条目过多
		UnknownType,        // 条目的 type 不认识
		InvalidId,          // 该有 ID 的条目缺 ID，或 ID 不合法
		DuplicateId,
		MissingField,       // 缺必填字段
		InvalidField,       // 字段类型不对、范围不合法
		InvalidDefault,     // 默认值类型不对或越界
		InvalidOptions,     // 下拉的选项不合法
	};

	struct SettingsDeclarationResult
	{
		std::optional<SettingsDeclaration> declaration;
		SettingsDeclarationError error = SettingsDeclarationError::None;
		std::string detail; // 出错的位置，形如 items[3].default，用于界面与日志
	};

	[[nodiscard]] bool IsValidSettingItemId(std::string_view id) noexcept;

	// 解析 UTF-8 编码的声明文本（允许带 BOM）。任何一处不合法，整份声明作废。未知的多余键忽略。
	[[nodiscard]] SettingsDeclarationResult ParseSettingsDeclaration(std::string_view jsonUtf8);

	// 检查一个值能否写给某个条目。
	enum class SettingsResult : std::uint8_t
	{
		Ok,
		NotFound,     // 插件没有（可用的）声明，或没有这个条目
		TypeMismatch, // 条目的类型与值的类型不符
		OutOfRange,   // 越界、不是声明里的选项、超过文本长度上限、不是有限的数
	};
	[[nodiscard]] SettingsResult ValidateSettingValue(const SettingItem& item, const SettingValue& value) noexcept;

	// ---- 取值文件 ----
	// 形如 { "version": 1, "values": { "<id>": 值 } }，只存与默认值不同的项。
	using SettingValues = std::map<std::string, SettingValue, std::less<>>;
	// 解析取值文本：类型不符、越界、不是合法选项、不认识的条目一律丢弃（这些条目取默认值）。
	[[nodiscard]] SettingValues ParseSettingValues(const SettingsDeclaration& declaration, std::string_view jsonUtf8);
	// 生成取值文本；values 里与默认值相同的项不写出。
	[[nodiscard]] std::string SerializeSettingValues(const SettingsDeclaration& declaration, const SettingValues& values);

	// ---- 给界面的视图 ----
	struct SettingViewItem
	{
		SettingType type = SettingType::Note;
		std::string id;
		std::string title;       // 以下文字都已按界面语言取好
		std::string description; // 插件在运行期覆盖过时为覆盖后的文字
		std::string label;
		bool enabled = true;     // 插件在运行期可以把某一项设为不可操作
		SettingValue value;      // 当前值
		std::int64_t minimumInt = INT64_MIN;
		std::int64_t maximumInt = INT64_MAX;
		double minimum = 0.0;
		double maximum = 0.0;
		double step = 0.0;
		std::size_t maxLength = DefaultSettingTextLength;
		std::vector<std::string> optionValues;
		std::vector<std::string> optionLabels;
	};

	struct SettingsView
	{
		bool declared = false; // 清单写了 settings 字段
		SettingsDeclarationError error = SettingsDeclarationError::None; // declared 为真且非 None：声明作废
		std::string errorDetail;
		std::vector<SettingViewItem> items;
		[[nodiscard]] bool Valid() const noexcept { return declared && error == SettingsDeclarationError::None; }
	};

	// ---- 进程级的取值表 ----
	class SettingsStore
	{
	public:
		SettingsStore() = default;
		SettingsStore(const SettingsStore&) = delete;
		SettingsStore& operator=(const SettingsStore&) = delete;

		struct LoadOutcome
		{
			bool reloaded = false; // 这次调用真的（重新）读了盘
			SettingsDeclarationError error = SettingsDeclarationError::None;
			std::string detail;
		};
		// 扫描时调用：读入插件目录里的声明文件与 Data\settings.json 并登记。
		// declarationPathUtf8 是清单的 settings 字段；为空表示插件没有设置项（未固定时撤掉已有的登记）。
		// 已登记的插件：声明文件的位置与内容都没变时什么也不做，内存里的取值与运行期状态保持不变；
		// 已固定（pin）的不再重读——本次运行里要加载的插件，声明与取值以首次读到的为准。
		// 可在任意线程调用；读盘在锁外。
		LoadOutcome LoadFromDisk(std::string_view pluginId, const std::filesystem::path& pluginDirectory,
			std::string_view declarationPathUtf8, bool pin);
		// 同 LoadFromDisk，只是声明的原文由调用方给出（内置插件的声明来自宿主资源）；取值仍读插件目录的 Data\settings.json。
		// declarationPathUtf8 是清单的 settings 字段，只用来判断是否变了与出错时的说明。
		LoadOutcome LoadFromText(std::string_view pluginId, const std::filesystem::path& pluginDirectory,
			std::string_view declarationPathUtf8, std::string_view declarationText, bool pin);

		// 直接登记一份解析结果（供测试使用，不读盘）。valuesFile 为空时 Flush 不写盘。
		// values 里不合法或等于默认值的项会被丢弃。已固定的登记不会被顶替。
		void Install(std::string_view pluginId, std::filesystem::path valuesFile, SettingsDeclarationResult parsed,
			SettingValues values, bool pin);
		// 撤掉登记（测试用）。
		void Remove(std::string_view pluginId);

		// 读当前值。expected 不是 None 时还要求条目的取值类型相符。
		[[nodiscard]] SettingsResult Get(std::string_view pluginId, std::string_view itemId, SettingValueKind expected,
			SettingValue& value) const;
		// 写值。成功时经 changed 返回值是否真的变了（没变则不递增修订号、不需要写盘）。
		SettingsResult Set(std::string_view pluginId, std::string_view itemId, const SettingValue& value,
			bool* changed = nullptr);
		// 运行期状态：某一项在界面上是否可操作；说明文字的覆盖（空指针恢复声明里的说明）。不保存。
		SettingsResult SetItemEnabled(std::string_view pluginId, std::string_view itemId, bool enabled);
		SettingsResult SetItemDescription(std::string_view pluginId, std::string_view itemId, const std::string* descriptionUtf8);
		// 插件停止时调用：清掉它的运行期状态，保留取值。
		void ResetRuntimeState(std::string_view pluginId);

		// 把某个插件的取值写盘（先写临时文件再替换）。没有需要写的内容时直接返回真。
		// 写的是调用时刻最新的取值；失败时内存里的值不变，下次调用再试。可在任意线程调用，内部串行。
		bool Flush(std::string_view pluginId);

		// 给界面的视图，文字按 languageTag 取。
		[[nodiscard]] SettingsView View(std::string_view pluginId, std::string_view languageTag) const;

		// 修订号：登记、取值、运行期状态任何一处变化都递增。可无锁读取。
		[[nodiscard]] std::uint64_t Revision() const noexcept;

		// 变化通知：修订号递增之后，在锁之外、发起修改的那个线程上调用一次。处理函数只做唤醒：
		// 必须尽快返回，不得调用插件代码，也不得再调用这里的写入口。传空函数即取消；只有一个位置。
		// 注意：调用方（运行时的服务）可能正持有某个插件实例的锁，处理函数里不得去取界面一侧的锁。
		void SetChangeListener(std::function<void()> listener);

	private:
		struct ItemState
		{
			bool enabled = true;
			std::optional<std::string> description; // 运行期覆盖的说明文字
		};
		struct Entry
		{
			std::filesystem::path valuesFile;
			std::string declarationPath; // 清单里的相对路径
			std::string source;          // 声明文件的原文，用来判断是否变了
			SettingsDeclarationError error = SettingsDeclarationError::None;
			std::string errorDetail;
			SettingsDeclaration declaration;
			SettingValues values;        // 只含与默认值不同的项
			std::map<std::string, ItemState, std::less<>> states;
			bool pinned = false;
			bool dirty = false;          // 取值有改动，还没写盘
		};
		// 登记或顶替一项；已有的登记已固定时不动它，返回假。
		bool InstallEntry(std::string_view pluginId, Entry entry);
		// LoadFromDisk 与 LoadFromText 的共同部分：source 为空表示声明读不出。
		LoadOutcome LoadFromSource(std::string_view pluginId, const std::filesystem::path& pluginDirectory,
			std::string_view declarationPathUtf8, const std::optional<std::string>& source, bool pin);
		Entry* FindLocked(std::string_view pluginId);
		const Entry* FindLocked(std::string_view pluginId) const;
		static const SettingItem* FindItem(const Entry& entry, std::string_view itemId) noexcept;
		void Bump() noexcept;
		void NotifyChanged() const;

		mutable std::mutex mutex_;
		std::mutex ioMutex_; // 串行化写盘；加锁顺序：先 ioMutex_ 后 mutex_
		std::map<std::string, Entry, std::less<>> entries_;
		std::shared_ptr<const std::function<void()>> listener_;
		std::atomic<std::uint64_t> revision_{ 0 };
	};

	// 进程级的那一份。故意不析构：退出时可能仍有被放弃的插件线程在访问它。
	[[nodiscard]] SettingsStore& GlobalSettingsStore() noexcept;
}
