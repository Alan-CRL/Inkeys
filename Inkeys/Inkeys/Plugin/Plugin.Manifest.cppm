module;

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module Inkeys.Plugin.Manifest;

// 插件清单 plugin.json 的读取与校验，以及版本、ID、依赖顺序的判定。
// 纯逻辑：不碰文件系统、窗口与全局状态，供宿主与无界面测试共用。
export namespace Inkeys::Plugin
{
	// 三段式版本号 x.y.z。
	struct Version
	{
		std::uint32_t major = 0;
		std::uint32_t minor = 0;
		std::uint32_t patch = 0;
		auto operator<=>(const Version&) const = default;
	};

	// 解析 x.y.z。allowSuffix 为真时允许数字部分后面跟 '-' 起头的后缀（宿主版本串形如 3.0.0-20261109a）。
	[[nodiscard]] std::optional<Version> ParseVersion(std::string_view text, bool allowSuffix = false);
	[[nodiscard]] std::string FormatVersion(Version version);

	// 插件 ID：点分、至少两段、每段只含字母数字与 '-' '_'，且不得以 Inkeys. 开头（不区分大小写）。
	// 与主栏扩展按钮的 ID 规则一致，插件目录名必须等于 ID。
	[[nodiscard]] bool IsValidPluginId(std::string_view id);

	// 清单里的相对路径：非空、不含盘符与根、不含 ".." 段、不含 Windows 文件名禁用字符。
	[[nodiscard]] bool IsSafeRelativePath(std::string_view path);

	enum class EntryType : std::uint8_t { Native, Dotnet, None };
	enum class Architecture : std::uint8_t { X86, X64, Arm64 };

	struct Dependency
	{
		std::string id;
		std::optional<Version> minimumVersion; // 清单里写 ">=x.y.z" 或 "x.y.z"；缺省表示任意版本
		bool required = true;
	};

	struct LocalizedText
	{
		std::string name;
		std::string description;
	};

	struct Author
	{
		std::string name;  // 必填
		std::string email; // 选填。任何界面都不显示，只留在清单结构里
	};
	inline constexpr std::size_t MaxAuthors = 8;
	inline constexpr std::size_t MaxAuthorEmailLength = 254; // 字符数

	struct Manifest
	{
		int manifestVersion = 1;
		std::string id;
		std::string name;
		std::string description;
		Version version;
		std::vector<Author> authors;           // 清单里的 authors 数组；没写时为空
		std::string url;
		std::string icon;                      // 相对路径，可空
		std::string settings;                  // 设置项声明文件的相对路径，可空（没有设置项）
		Version sdk;                           // 插件构建所用的接口版本
		std::optional<Version> minHostVersion; // 缺省表示不限
		EntryType entryType = EntryType::Native;
		std::string entryWin32;                // 以下三项为相对路径，缺省为空
		std::string entryX64;
		std::string entryArm64;
		std::string entryAssembly;             // 托管入口（type 为 dotnet）的程序集，相对路径；三种架构共用
		std::vector<Dependency> dependencies;
		std::vector<std::string> capabilities; // 本版本只展示，不解释
		std::map<std::string, LocalizedText> locales; // 语言标记 → 文案
	};

	enum class ManifestError : std::uint8_t
	{
		None,
		NotJson,                    // 不是合法 JSON，或根不是对象
		UnsupportedManifestVersion, // manifestVersion 缺失、非整数或高于宿主认识的版本
		MissingField,               // 缺必填字段，或类型不对
		InvalidId,
		InvalidVersion,             // version / sdk / minHostVersion 不是 x.y.z
		InvalidEntry,               // entry 的 type 不认识、路径不安全，native 没有给出任何架构，或 dotnet 没有给出 assembly
		InvalidDependency,
		InvalidField,               // 其余字段类型不对
	};

	struct ManifestResult
	{
		std::optional<Manifest> manifest;
		ManifestError error = ManifestError::None;
		std::string detail; // 出错的字段名，用于界面与日志
	};

	inline constexpr int SupportedManifestVersion = 1;

	// 解析 UTF-8 编码的清单文本（允许带 BOM）。未知字段一律忽略。
	[[nodiscard]] ManifestResult ParseManifest(std::string_view jsonUtf8);

	// 当前架构对应的入口路径；清单没有给出时返回空串。
	[[nodiscard]] const std::string& EntryPathFor(const Manifest& manifest, Architecture architecture) noexcept;

	// 语言标记的主语言部分：zh-CN → zh。插件文字（清单与设置声明）按语言回落时共用。
	[[nodiscard]] std::string_view PrimaryLanguage(std::string_view tag) noexcept;

	// 按界面语言取名称与说明，两项各自回落：locales 里完全相同的语言 → 同主语言的任一项（如 zh-TW 找不到时用 zh-CN）
	// → 清单顶层的 name / description。
	[[nodiscard]] LocalizedText LocalizedTextFor(const Manifest& manifest, std::string_view languageTag);

	// 接口版本兼容判断：主版本必须相等；插件次版本不得高于宿主；修订号不参与。
	// 主版本为 0 期间接口未冻结，次版本也必须完全相等。
	enum class AbiCompatibility : std::uint8_t { Compatible, MajorMismatch, MinorTooNew, UnfrozenMinorMismatch };
	[[nodiscard]] AbiCompatibility CheckAbi(Version pluginSdk, Version hostAbi) noexcept;

	// ---- 依赖与加载顺序 ----
	struct LoadCandidate
	{
		std::string id;
		Version version;
		std::vector<Dependency> dependencies;
	};

	enum class DependencyProblem : std::uint8_t
	{
		Missing,    // 必选依赖不在候选里（未安装、未启用或自身不可加载）
		TooOld,     // 必选依赖的版本低于要求
		Cycle,      // 处于依赖环上
	};

	struct LoadPlan
	{
		std::vector<std::string> order;                                   // 可加载的插件，被依赖者在前
		std::vector<std::pair<std::string, DependencyProblem>> rejected;  // 不可加载的插件及原因
		std::map<std::string, std::string> rejectedBecause;               // 插件 ID → 出问题的那个依赖的 ID
	};

	// 由候选集合算出加载顺序。必选依赖有问题的插件被剔除，并连带剔除依赖它的插件；
	// 可选依赖只影响顺序。同等条件下按 ID 的字典序，保证结果稳定。
	[[nodiscard]] LoadPlan ResolveLoadOrder(const std::vector<LoadCandidate>& candidates);
}
