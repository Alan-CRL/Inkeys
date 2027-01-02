#include <algorithm>
#include "../support/Record.h"
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;
import Inkeys.Plugin.Guard;
import Inkeys.Plugin.BarCatalog;
import Inkeys.Plugin.Settings;
import Inkeys.Plugin.Policy;

// 插件框架的纯逻辑用例：清单、版本、ID、依赖顺序、目录表、暂存更新、故障守卫判定、主栏组件目录与图标读取、
// 声明式设置项（声明解析、取值文件、取值表）、策略中心。
namespace
{
	using namespace Inkeys::Plugin;
	namespace fs = std::filesystem;

	int failures;
	void Check(bool ok, const char* message, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(ok, message, where);
		if (!ok) { ++failures; std::cerr << "[Plugin] " << message << '\n'; }
	}

	constexpr std::string_view ValidManifest = R"({
		"manifestVersion": 1, "id": "example.hello", "name": "Hello", "version": "1.2.3",
		"sdk": "0.1.0", "minHostVersion": "3.0.0", "authors": [ { "name": "A", "email": "a@example.com" }, { "name": "B" } ], "icon": "icon.png",
		"entry": { "type": "native", "win32": "bin/x86/Hello.dll", "x64": "bin/x64/Hello.dll", "arm64": "bin\\arm64\\Hello.dll" },
		"dependencies": [ { "id": "example.base", "version": ">=1.0.0" }, { "id": "example.extra", "required": false } ],
		"capabilities": [ "inkeys.cap.sample" ], "contributes": {},
		"locales": { "en-US": { "name": "Hello EN" } }, "unknownField": 42
	})";

	// 把合法清单里的一段文字换掉，得到各种非法清单。
	std::string Replaced(std::string_view from, std::string_view to)
	{
		std::string text(ValidManifest);
		const auto position = text.find(from);
		if (position == std::string::npos) { Check(false, "test manifest fragment not found"); return text; }
		text.replace(position, from.size(), to);
		return text;
	}

	void TestVersionAndId()
	{
		Check(ParseVersion("1.2.3") == Version{ 1, 2, 3 }, "x.y.z parses");
		Check(!ParseVersion("1.2") && !ParseVersion("1.2.3.4") && !ParseVersion("1..3") && !ParseVersion("v1.2.3")
			&& !ParseVersion("1.2.3 ") && !ParseVersion("") && !ParseVersion("1.2.x"), "malformed versions are rejected");
		Check(!ParseVersion("3.0.0-20261109a") && ParseVersion("3.0.0-20261109a", true) == Version{ 3, 0, 0 },
			"host version suffix is accepted only when allowed");
		Check(!ParseVersion("3.0.0x", true), "suffix must start with '-'");
		Check(Version{ 1, 10, 0 } > Version{ 1, 9, 9 } && Version{ 2, 0, 0 } > Version{ 1, 99, 99 }, "versions compare numerically");
		Check(FormatVersion({ 3, 1, 4 }) == "3.1.4", "version formats back");

		Check(IsValidPluginId("example.hello") && IsValidPluginId("a.b.c-d_e") && IsValidPluginId("A1.B2"), "valid ids");
		Check(!IsValidPluginId("single") && !IsValidPluginId("") && !IsValidPluginId("a..b") && !IsValidPluginId(".a.b")
			&& !IsValidPluginId("a.b.") && !IsValidPluginId("a b.c") && !IsValidPluginId("a/b.c"), "malformed ids are rejected");
		Check(!IsValidPluginId("Inkeys.Bar.Select") && !IsValidPluginId("inkeys.x") && !IsValidPluginId("INKEYS.x"),
			"official prefix is reserved");
		// 内置扩展组件的 ID 以 Component. 开头；插件 ID 占用这一段就能拼出相同的组件 ID。
		Check(!IsValidPluginId("Component.ShortcutButton.RollCall") && !IsValidPluginId("component.x") && !IsValidPluginId("COMPONENT.x")
			&& IsValidPluginId("components.x") && IsValidPluginId("x.component"), "first segment Component is reserved for built-in bar components");
		Check(IsValidPluginId("inkeysx.y") && !IsValidPluginId("con.x") && !IsValidPluginId("LPT1.x") && IsValidPluginId("console.x"),
			"reserved device names are rejected only as the first segment");
		Check(!IsValidPluginId("DesktopDrawpadBlocker"), "built-in feature directory is not a plugin id");

		Check(IsSafeRelativePath("bin/x64/a.dll") && IsSafeRelativePath("a.dll") && IsSafeRelativePath("bin\\x64\\a.dll"), "safe paths");
		Check(!IsSafeRelativePath("") && !IsSafeRelativePath("../a.dll") && !IsSafeRelativePath("bin/../../a.dll")
			&& !IsSafeRelativePath("/a.dll") && !IsSafeRelativePath("\\\\server\\a.dll") && !IsSafeRelativePath("C:\\a.dll")
			&& !IsSafeRelativePath("a.dll:stream") && !IsSafeRelativePath("bin//a.dll") && !IsSafeRelativePath("./a.dll")
			&& !IsSafeRelativePath("a.dll."), "unsafe paths are rejected");
		// 非法的 UTF-8 字节（例如清单被存成 GBK）必须在这里挡住：之后按 UTF-8 转路径时遇到它会抛异常。
		Check(!IsSafeRelativePath("bin/\xD6\xD0.dll") && !IsSafeRelativePath("\xC0\xAF") && !IsSafeRelativePath("a\xED\xA0\x80")
			&& IsSafeRelativePath("bin/\xE4\xB8\xAD.dll"), "paths must be well-formed utf-8");
		{
			// 不可信输入：嵌套过深、非法字节都只能得到“不是 JSON”，不能抛异常。
			const std::string deep = std::string(5000, '[') + std::string(5000, ']');
			bool threw = false;
			try
			{
				Check(!ParseManifest(deep).manifest.has_value() && !ParseManifest("{\"id\":\"\xD6\xD0\"}").manifest.has_value(),
					"deeply nested or non-utf-8 manifests are rejected");
				Check(ParseSettingsDeclaration("{\"version\":1,\"items\":" + deep + "}").error != SettingsDeclarationError::None,
					"deeply nested settings declarations are rejected");
				Check(ParseSettingsDeclaration(R"({"version":1,"items":[{"id":"a","type":"slider","title":"A","min":0,"max":1e39}]})").error
					!= SettingsDeclarationError::None
					&& ParseSettingsDeclaration(R"({"version":1,"items":[{"id":"a","type":"number","title":"A","min":-1e300,"max":1}]})").error
					!= SettingsDeclarationError::None, "out-of-range numeric bounds are rejected");
			}
			catch (...) { threw = true; }
			Check(!threw, "untrusted json never throws out of the parsers");
		}

		Check(CheckAbi({ 0, 1, 0 }, { 0, 1, 5 }) == AbiCompatibility::Compatible
			&& CheckAbi({ 0, 1, 5 }, { 0, 1, 0 }) == AbiCompatibility::Compatible, "unfrozen abi: same minor is compatible in both directions");
		// 已发布的接口版本：0.2.0 与 0.2.1 互相兼容，与 0.1、0.3 都不兼容。
		Check(CheckAbi({ 0, 2, 0 }, { 0, 2, 1 }) == AbiCompatibility::Compatible && CheckAbi({ 0, 2, 1 }, { 0, 2, 0 }) == AbiCompatibility::Compatible
			&& CheckAbi({ 0, 1, 0 }, { 0, 2, 1 }) == AbiCompatibility::UnfrozenMinorMismatch
			&& CheckAbi({ 0, 3, 0 }, { 0, 2, 1 }) == AbiCompatibility::UnfrozenMinorMismatch, "0.2.0 and 0.2.1 are compatible, 0.1 and 0.3 are not");
		Check(CheckAbi({ 0, 1, 0 }, { 0, 2, 0 }) == AbiCompatibility::UnfrozenMinorMismatch
			&& CheckAbi({ 0, 2, 0 }, { 0, 1, 0 }) == AbiCompatibility::UnfrozenMinorMismatch, "unfrozen abi: minor must match exactly");
		Check(CheckAbi({ 1, 2, 9 }, { 1, 3, 0 }) == AbiCompatibility::Compatible
			&& CheckAbi({ 1, 4, 0 }, { 1, 3, 0 }) == AbiCompatibility::MinorTooNew
			&& CheckAbi({ 2, 0, 0 }, { 1, 9, 0 }) == AbiCompatibility::MajorMismatch
			&& CheckAbi({ 0, 1, 0 }, { 1, 1, 0 }) == AbiCompatibility::MajorMismatch, "frozen abi rules");
	}

	void TestManifestParsing()
	{
		const auto valid = ParseManifest(ValidManifest);
		Check(valid.manifest.has_value() && valid.error == ManifestError::None, "valid manifest parses");
		if (valid.manifest)
		{
			const Manifest& m = *valid.manifest;
			Check(m.id == "example.hello" && m.name == "Hello" && m.version == Version{ 1, 2, 3 } && m.sdk == Version{ 0, 1, 0 }
				&& m.entryType == EntryType::Native, "manifest identity fields");
			Check(EntryPathFor(m, Architecture::X86) == "bin/x86/Hello.dll" && EntryPathFor(m, Architecture::Arm64) == "bin\\arm64\\Hello.dll",
				"entry path per architecture");
			Check(m.dependencies.size() == 2 && m.dependencies[0].required && m.dependencies[0].minimumVersion == Version{ 1, 0, 0 }
				&& !m.dependencies[1].required && !m.dependencies[1].minimumVersion, "dependencies parse");
			Check(m.capabilities.size() == 1 && m.capabilities[0] == "inkeys.cap.sample", "capabilities parse");
			Check(LocalizedTextFor(m, "en-us").name == "Hello EN" && LocalizedTextFor(m, "zh-CN").name == "Hello",
				"localized name falls back to top level");
			// 与设置声明同一套回落：完全相同的语言 → 同主语言 → 清单顶层，名称与说明各自回落。
			Manifest only;
			only.name = "Top";
			only.description = "Top description";
			only.locales["zh-CN"] = { "中文名", "中文说明" };
			Check(LocalizedTextFor(only, "zh-CN").name == "中文名" && LocalizedTextFor(only, "zh-TW").name == "中文名"
				&& LocalizedTextFor(only, "zh").description == "中文说明" && LocalizedTextFor(only, "en-US").name == "Top"
				&& LocalizedTextFor(only, "").name == "Top", "a single locale serves its primary language; others use the top level");
			Manifest many = only;
			many.locales["zh-TW"] = { "繁體名", "" };
			many.locales["en-GB"] = { "", "British description" };
			Check(LocalizedTextFor(many, "zh-TW").name == "繁體名" && LocalizedTextFor(many, "ZH-tw").name == "繁體名"
				&& LocalizedTextFor(many, "zh-CN").name == "中文名" && LocalizedTextFor(many, "zh-HK").name == "中文名",
				"with several locales the exact tag wins, then the same primary language");
			Check(LocalizedTextFor(many, "zh-TW").description == "中文说明"
				&& LocalizedTextFor(many, "en-US").name == "Top" && LocalizedTextFor(many, "en-US").description == "British description",
				"name and description fall back separately through the same primary language to the top level");
			Check(PrimaryLanguage("zh-CN") == "zh" && PrimaryLanguage("ja") == "ja" && PrimaryLanguage("").empty(), "primary language of a tag");
			Check(m.authors.size() == 2 && m.authors[0].name == "A" && m.authors[0].email == "a@example.com"
				&& m.authors[1].name == "B" && m.authors[1].email.empty(), "authors parse with an optional email");
		}
		Check(ParseManifest(std::string("\xEF\xBB\xBF") + std::string(ValidManifest)).manifest.has_value(), "utf-8 bom is accepted");

		const auto expect = [](const std::string& text, ManifestError error, std::string_view detail, const char* message)
		{
			const auto result = ParseManifest(text);
			Check(!result.manifest && result.error == error && result.detail == detail, message);
		};
		expect("not json", ManifestError::NotJson, "", "non-json is rejected");
		expect("[1,2]", ManifestError::NotJson, "", "non-object root is rejected");
		expect(Replaced("\"manifestVersion\": 1", "\"manifestVersion\": 2"), ManifestError::UnsupportedManifestVersion,
			"manifestVersion", "newer manifest version is rejected");
		expect(Replaced("\"manifestVersion\": 1,", ""), ManifestError::UnsupportedManifestVersion, "manifestVersion",
			"missing manifest version is rejected");
		expect(Replaced("\"id\": \"example.hello\"", "\"id\": \"Inkeys.hello\""), ManifestError::InvalidId, "id", "reserved id is rejected");
		expect(Replaced("\"name\": \"Hello\",", ""), ManifestError::MissingField, "name", "missing name is rejected");
		expect(Replaced("\"version\": \"1.2.3\"", "\"version\": \"1.2\""), ManifestError::InvalidVersion, "version", "two-part version is rejected");
		expect(Replaced("\"sdk\": \"0.1.0\",", ""), ManifestError::MissingField, "sdk", "missing sdk is rejected");
		// 清单已没有“最低宿主版本”。旧清单里留着它时，格式不对、类型不对也照常解析。
		for (const char* legacy : { "\"minHostVersion\": \"999.0.0\"", "\"minHostVersion\": \"3\"", "\"minHostVersion\": 3", "\"minHostVersion\": null" })
			Check(ParseManifest(Replaced("\"minHostVersion\": \"3.0.0\"", legacy)).manifest.has_value(), "a leftover min host version is ignored");
		expect(Replaced("\"type\": \"native\"", "\"type\": \"script\""), ManifestError::InvalidEntry, "entry.type", "unknown entry type is rejected");
		{
			// 托管入口：assembly 必填，且必须是插件目录内的安全相对路径。
			constexpr std::string_view nativeType = "\"type\": \"native\"";
			const auto dotnet = ParseManifest(Replaced(nativeType, "\"type\": \"dotnet\", \"assembly\": \"bin/dotnet/Hello.dll\""));
			Check(dotnet.manifest && dotnet.manifest->entryType == EntryType::Dotnet && dotnet.manifest->entryAssembly == "bin/dotnet/Hello.dll",
				"dotnet entry keeps its assembly path");
			expect(Replaced(nativeType, "\"type\": \"dotnet\""), ManifestError::InvalidEntry, "entry.assembly", "dotnet entry without an assembly is rejected");
			expect(Replaced(nativeType, "\"type\": \"dotnet\", \"assembly\": \"../Hello.dll\""), ManifestError::InvalidEntry, "entry.assembly",
				"dotnet assembly escaping the plugin directory is rejected");
			expect(Replaced(nativeType, "\"type\": \"dotnet\", \"assembly\": 1"), ManifestError::InvalidEntry, "entry.assembly",
				"dotnet assembly must be a string");
		}
		expect(Replaced("\"x64\": \"bin/x64/Hello.dll\"", "\"x64\": \"../outside.dll\""), ManifestError::InvalidEntry, "entry.x64",
			"entry escaping the plugin directory is rejected");
		expect(Replaced("\"win32\": \"bin/x86/Hello.dll\", \"x64\": \"bin/x64/Hello.dll\", \"arm64\": \"bin\\\\arm64\\\\Hello.dll\"", "\"other\": 1"),
			ManifestError::InvalidEntry, "entry", "native entry without any architecture is rejected");
		expect(Replaced("{ \"id\": \"example.base\", \"version\": \">=1.0.0\" }", "{ \"id\": \"example.hello\" }"),
			ManifestError::InvalidDependency, "dependencies.id", "self dependency is rejected");
		expect(Replaced("\"contributes\": {}", "\"contributes\": []"), ManifestError::InvalidField, "contributes", "contributes must be an object");

		// 设置项声明文件：选填，必须是插件目录内的安全相对路径。
		constexpr std::string_view icon = R"("icon": "icon.png")";
		const auto withSettings = ParseManifest(Replaced(icon, R"("icon": "icon.png", "settings": "config/settings.json")"));
		Check(valid.manifest && valid.manifest->settings.empty() && withSettings.manifest
			&& withSettings.manifest->settings == "config/settings.json", "settings declaration path is optional and kept as written");
		expect(Replaced(icon, R"("icon": "icon.png", "settings": "../settings.json")"), ManifestError::InvalidField, "settings",
			"settings path escaping the plugin directory is rejected");
		expect(Replaced(icon, R"("icon": "icon.png", "settings": 1)"), ManifestError::InvalidField, "settings", "settings path must be a string");

		// 作者：数组，1–8 项，每项必有 name，email 选填且不超过 254 个字符。
		constexpr std::string_view authors = R"("authors": [ { "name": "A", "email": "a@example.com" }, { "name": "B" } ])";
		const auto expectAuthors = [&](std::string_view replacement, std::string_view detail, const char* message)
		{
			expect(Replaced(authors, replacement), ManifestError::InvalidField, detail, message);
		};
		expectAuthors(R"("authors": [])", "authors", "empty authors array is rejected");
		expectAuthors(R"("authors": "A")", "authors", "authors must be an array");
		std::string nine = R"("authors": [)";
		for (int index = 0; index < 9; ++index) nine += std::string(index ? "," : "") + R"({ "name": "N" })";
		expectAuthors(nine + "]", "authors", "more than eight authors are rejected");
		expectAuthors(R"("authors": [ { "email": "a@example.com" } ])", "authors.name", "author without a name is rejected");
		expectAuthors(R"("authors": [ { "name": "" } ])", "authors.name", "author with an empty name is rejected");
		expectAuthors(R"("authors": [ "A" ])", "authors.name", "author must be an object");
		expectAuthors(R"("authors": [ { "name": "A", "email": 1 } ])", "authors.email", "author email must be a string");
		expectAuthors(R"("authors": [ { "name": "A", "email": ")" + std::string(255, 'e') + R"(" } ])", "authors.email",
			"author email longer than 254 characters is rejected");
		const auto longEmail = ParseManifest(Replaced(authors, R"("authors": [ { "name": "A", "email": ")" + std::string(254, 'e') + R"(" } ])"));
		Check(longEmail.manifest && longEmail.manifest->authors.size() == 1 && longEmail.manifest->authors[0].email.size() == 254,
			"author email of exactly 254 characters is accepted");
		// 上限按字符数算：254 个非 ASCII 字符（每个 3 字节）仍然接受。
		std::string wideEmail;
		for (int index = 0; index < 254; ++index) wideEmail += "\xE4\xB8\xAD";
		Check(ParseManifest(Replaced(authors, R"("authors": [ { "name": "A", "email": ")" + wideEmail + R"(" } ])")).manifest.has_value(),
			"author email limit counts characters, not bytes");
		// 旧写法的 author（字符串）不再认识，按未知字段忽略。
		const auto legacy = ParseManifest(Replaced(authors, R"("author": "A")"));
		Check(legacy.manifest && legacy.manifest->authors.empty(), "legacy author string is ignored like any unknown field");

		const auto managed = ParseManifest(Replaced("\"type\": \"native\"", "\"type\": \"dotnet\", \"assembly\": \"bin/dotnet/Hello.dll\""));
		Check(managed.manifest && managed.manifest->entryType == EntryType::Dotnet, "dotnet entry type is recognised");
	}

	void TestLoadOrder()
	{
		const auto dep = [](const char* id, bool required = true, std::optional<Version> minimum = std::nullopt)
		{
			return Dependency{ id, minimum, required };
		};
		// c 依赖 b，b 依赖 a；结果必须是 a、b、c，与输入顺序无关。
		auto plan = ResolveLoadOrder({ { "x.c", { 1, 0, 0 }, { dep("x.b") } }, { "x.a", { 1, 0, 0 }, {} }, { "x.b", { 1, 0, 0 }, { dep("x.a") } } });
		Check(plan.order == std::vector<std::string>{ "x.a", "x.b", "x.c" } && plan.rejected.empty(), "dependencies load first");

		// 必选依赖缺失会连带剔除依赖它的插件；可选依赖缺失不影响。
		plan = ResolveLoadOrder({ { "x.a", { 1, 0, 0 }, { dep("x.missing") } }, { "x.b", { 1, 0, 0 }, { dep("x.a") } },
			{ "x.c", { 1, 0, 0 }, { dep("x.missing", false) } } });
		Check(plan.order == std::vector<std::string>{ "x.c" } && plan.rejected.size() == 2
			&& plan.rejectedBecause["x.a"] == "x.missing" && plan.rejectedBecause["x.b"] == "x.a", "missing required dependency cascades");

		plan = ResolveLoadOrder({ { "x.a", { 1, 0, 0 }, {} }, { "x.b", { 1, 0, 0 }, { dep("x.a", true, Version{ 2, 0, 0 }) } } });
		Check(plan.order == std::vector<std::string>{ "x.a" } && plan.rejected.size() == 1
			&& plan.rejected[0].second == DependencyProblem::TooOld, "too old dependency is rejected");

		// 环上的插件与依赖环的插件都不加载；环外的不受影响。
		plan = ResolveLoadOrder({ { "x.a", { 1, 0, 0 }, { dep("x.b") } }, { "x.b", { 1, 0, 0 }, { dep("x.a") } },
			{ "x.c", { 1, 0, 0 }, { dep("x.a") } }, { "x.d", { 1, 0, 0 }, {} } });
		Check(plan.order == std::vector<std::string>{ "x.d" } && plan.rejected.size() == 3
			&& std::all_of(plan.rejected.begin(), plan.rejected.end(), [](const auto& item) { return item.second == DependencyProblem::Cycle; }),
			"dependency cycle is rejected");

		// 可选依赖互相指向不算环：两者都加载，顺序稳定。
		plan = ResolveLoadOrder({ { "x.b", { 1, 0, 0 }, { dep("x.a", false) } }, { "x.a", { 1, 0, 0 }, { dep("x.b", false) } } });
		Check(plan.order == std::vector<std::string>{ "x.a", "x.b" } && plan.rejected.empty(), "optional cycle still loads");
		// 可选依赖在场时排在后面。
		plan = ResolveLoadOrder({ { "x.a", { 1, 0, 0 }, { dep("x.z", false) } }, { "x.z", { 1, 0, 0 }, {} } });
		Check(plan.order == std::vector<std::string>{ "x.z", "x.a" }, "optional dependency orders when present");
	}

	// ---- 目录表：在临时目录里搭出插件目录 ----
	void WriteFile(const fs::path& file, std::string_view content)
	{
		fs::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << content;
	}
	// 只含机器类型的最小 PE 文件头，足够让 ReadPeArchitecture 识别。
	std::string FakePe(std::uint16_t machine)
	{
		std::string bytes(0x48, '\0');
		bytes[0] = 'M'; bytes[1] = 'Z'; bytes[0x3C] = 0x40;
		bytes[0x40] = 'P'; bytes[0x41] = 'E';
		bytes[0x44] = static_cast<char>(machine & 0xFF); bytes[0x45] = static_cast<char>(machine >> 8);
		return bytes;
	}
	std::string ManifestFor(std::string_view id, std::string_view extra = "")
	{
		return std::string(R"({ "manifestVersion": 1, "id": ")") + std::string(id)
			+ R"(", "name": "N", "version": "1.0.0", "sdk": "0.1.0", "entry": { "type": "native", "x64": "bin/x64/p.dll" })"
			+ std::string(extra) + " }";
	}

	void TestCatalog()
	{
		std::error_code error;
		const fs::path root = fs::temp_directory_path() / "inkeys-plugin-tests";
		fs::remove_all(root, error);
		const HostEnvironment environment{ { 3, 0, 0 }, { 0, 1, 0 }, Architecture::X64, false };
		const auto plugin = [&](std::string_view id, std::string_view manifest, std::uint16_t machine = 0x8664)
		{
			WriteFile(root / id / "plugin.json", manifest);
			WriteFile(root / id / "bin" / "x64" / "p.dll", FakePe(machine));
		};
		plugin("t.ok", ManifestFor("t.ok"));
		plugin("t.case", ManifestFor("T.Case"));
		plugin("t.broken", "{ not json");
		plugin("t.mismatch", ManifestFor("t.other"));
		plugin("t.newhost", ManifestFor("t.newhost", R"(, "minHostVersion": "999.0.0")"));
		plugin("t.x86", ManifestFor("t.x86"), 0x014C);
		plugin("t.dep", ManifestFor("t.dep", R"(, "dependencies": [ { "id": "t.absent" } ])"));
		WriteFile(root / "t.nodll" / "plugin.json", ManifestFor("t.nodll"));
		WriteFile(root / "t.nomanifest" / "readme.txt", "x");
		WriteFile(root / "t.arm" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.arm", "name": "N", "version": "1.0.0", "sdk": "0.1.0", "entry": { "type": "native", "arm64": "p.dll" } })");
		WriteFile(root / "t.abi" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.abi", "name": "N", "version": "1.0.0", "sdk": "1.0.0", "entry": { "type": "native", "x64": "bin/x64/p.dll" } })");
		WriteFile(root / "t.managed" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.managed", "name": "N", "version": "1.0.0", "sdk": "0.1.0", "entry": { "type": "dotnet", "assembly": "bin/dotnet/p.dll" } })");
		WriteFile(root / "t.nocode" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.nocode", "name": "N", "version": "1.0.0", "sdk": "0.1.0", "entry": { "type": "none" } })");
		WriteFile(root / "DesktopDrawpadBlocker" / "plugin.json", ManifestFor("t.ignored")); // 不是合法 ID 的目录应被跳过
		WriteFile(root / "loose-file.txt", "x");

		auto entries = ScanPlugins(root, environment);
		const auto find = [&](std::string_view id) -> const CatalogEntry*
		{
			const auto found = std::find_if(entries.begin(), entries.end(), [id](const CatalogEntry& e) { return e.id == id; });
			return found == entries.end() ? nullptr : &*found;
		};
		const auto blocked = [&](std::string_view id, Blocker blocker)
		{
			const CatalogEntry* entry = find(id);
			return entry && entry->blocker == blocker;
		};
		Check(entries.size() == 13 && std::is_sorted(entries.begin(), entries.end(),
			[](const CatalogEntry& a, const CatalogEntry& b) { return a.id < b.id; }), "scan lists plugin directories only, sorted");
		Check(blocked("t.ok", Blocker::None) && find("t.ok")->hasCode && !find("t.ok")->entryPath.empty(), "loadable plugin has an entry path");
		Check(blocked("T.Case", Blocker::None), "directory name matches the id case-insensitively and the manifest spelling wins");
		Check(blocked("t.broken", Blocker::ManifestInvalid) && find("t.broken")->manifestError == ManifestError::NotJson, "broken manifest is reported");
		Check(blocked("t.mismatch", Blocker::IdMismatch), "id differing from the directory name is reported");
		Check(blocked("t.newhost", Blocker::None), "a leftover min host version does not block loading");
		Check(blocked("t.x86", Blocker::ArchitectureUnsupported), "dll of another machine type is reported");
		Check(blocked("t.arm", Blocker::ArchitectureUnsupported), "missing entry for this architecture is reported");
		Check(blocked("t.nodll", Blocker::EntryMissing), "missing entry file is reported");
		Check(blocked("t.nomanifest", Blocker::ManifestUnreadable), "missing manifest is reported");
		Check(blocked("t.abi", Blocker::AbiIncompatible) && find("t.abi")->detail == "1.0.0", "incompatible sdk version is reported");
		Check(blocked("t.managed", Blocker::ManagedUnsupported), "managed entry is unsupported before Windows 10");
		{
			// Windows 10 及以上：托管入口只查程序集文件在插件目录之内（AnyCPU，不读机器类型）。
			HostEnvironment managedEnvironment = environment;
			managedEnvironment.managedSupported = true;
			const auto missing = InspectPluginDirectory(root / "t.managed", managedEnvironment);
			Check(missing && missing->blocker == Blocker::EntryMissing && missing->detail == "bin/dotnet/p.dll" && missing->entryPath.empty(),
				"managed entry without its assembly file is reported as missing");
			WriteFile(root / "t.managed" / "bin" / "dotnet" / "p.dll", "not a pe file");
			const auto ready = InspectPluginDirectory(root / "t.managed", managedEnvironment);
			Check(ready && ready->blocker == Blocker::None && ready->hasCode && ready->entryPath.filename() == "p.dll"
				&& ready->entryPath.is_absolute(), "managed entry with its assembly is loadable and carries the absolute assembly path");
			fs::remove_all(root / "t.managed" / "bin", error);
		}
		Check(blocked("t.nocode", Blocker::None) && !find("t.nocode")->hasCode, "declarative plugin has no code to load");

		// 只有启用且清单层面没问题的插件进入加载计划；依赖问题写回目录表。
		const auto order = PlanLoad(entries, { "t.ok", "t.dep", "t.x86", "t.unknown" });
		Check(order == std::vector<std::string>{ "t.ok" }, "load plan contains enabled loadable plugins only");
		Check(blocked("t.dep", Blocker::DependencyMissing) && find("t.dep")->detail == "t.absent", "missing dependency is written back");

		Check(ScanPlugins(root / "does-not-exist", environment).empty(), "missing root yields an empty catalog");

		// 暂存更新：覆盖程序文件，保留 Data，完成后删除 .staged。
		const fs::path ok = root / "t.ok";
		WriteFile(ok / "Data" / "user.txt", "keep");
		WriteFile(ok / ".staged" / "plugin.json", ManifestFor("t.ok", R"(, "authors": [ { "name": "v2" } ])"));
		WriteFile(ok / ".staged" / "bin" / "x64" / "p.dll", FakePe(0x8664) + "v2");
		WriteFile(ok / ".staged" / "Data" / "user.txt", "overwrite");
		std::string detail;
		Check(ApplyStagedUpdate(ok, detail) == StagedResult::Applied && !fs::exists(ok / ".staged"), "staged update is applied and removed");
		std::string kept;
		std::ifstream(ok / "Data" / "user.txt") >> kept;
		Check(kept == "keep" && fs::file_size(ok / "bin" / "x64" / "p.dll") == 0x48 + 2, "staged update replaces program files and keeps user data");
		const auto updated = InspectPluginDirectory(ok, environment);
		Check(updated && updated->manifest && updated->manifest->authors.size() == 1 && updated->manifest->authors[0].name == "v2", "staged manifest replaces the old one");
		Check(ApplyStagedUpdate(ok, detail) == StagedResult::Nothing, "no staged directory means nothing to do");

		// 暂存目录里是别的插件：拒绝并保持原样。
		WriteFile(ok / ".staged" / "plugin.json", ManifestFor("t.other"));
		Check(ApplyStagedUpdate(ok, detail) == StagedResult::Rejected && fs::exists(ok / ".staged" / "plugin.json"),
			"staged update of another plugin is rejected and kept");

		fs::remove_all(root, error);
	}

	// ---- 主栏组件目录 ----
	BarRegistration Registration(std::string pluginId, std::string localId, std::wstring title = L"T")
	{
		BarRegistration registration;
		registration.pluginId = std::move(pluginId);
		registration.localId = std::move(localId);
		registration.title = std::move(title);
		registration.icon.kind = BarIconKind::Svg;
		registration.icon.svg = std::make_shared<const std::string>("<svg/>");
		return registration;
	}

	void TestBarCatalog()
	{
		Check(IsValidBarLocalId("call") && IsValidBarLocalId("a-b_C9") && IsValidBarLocalId(std::string(64, 'a')), "valid local ids");
		Check(!IsValidBarLocalId("") && !IsValidBarLocalId(std::string(65, 'a')) && !IsValidBarLocalId("a.b")
			&& !IsValidBarLocalId("a b") && !IsValidBarLocalId("\xE4\xB8\xAD"), "malformed local ids are rejected");
		Check(MakeBarComponentId("t.a", "call") == "t.a.call", "component id is the plugin id plus the local id");
		Check(&GlobalBarCatalog() == &GlobalBarCatalog(), "there is one process-wide catalog");

		BarComponentCatalog catalog;
		int clicks = 0;
		std::uint32_t lastEnvironment = 0;
		BarRegistration first = Registration("t.a", "call", L"Title");
		first.label = L"L";
		first.description = L"D";
		first.click = [&](std::uint32_t environment) { ++clicks; lastEnvironment = environment; return true; };
		std::uint64_t token = 0;
		Check(catalog.Register(first, &token) == BarCatalogResult::Ok && token != 0
			&& catalog.StructureRevision() == 1 && catalog.StateRevision() == 0, "registration succeeds and bumps the structure revision");
		const std::string id = "t.a.call";
		const auto found = catalog.Find(id);
		Check(found && found->id == id && found->pluginId == "t.a" && found->token == token && found->title == L"Title"
			&& found->label == L"L" && found->description == L"D" && found->enabled && !found->selected
			&& found->icon.kind == BarIconKind::Svg && found->icon.svg && *found->icon.svg == "<svg/>",
			"a registered component starts enabled and unselected with its registered text and icon");

		Check(catalog.Register(Registration("t.a", "call")) == BarCatalogResult::AlreadyExists && catalog.StructureRevision() == 1,
			"duplicate id is rejected without touching the revision");
		BarRegistration noIcon = Registration("t.a", "x");
		noIcon.icon.svg.reset();
		BarRegistration twoIcons = Registration("t.a", "x");
		twoIcons.icon.png = std::make_shared<const std::vector<std::uint8_t>>(std::vector<std::uint8_t>{ 1 });
		BarRegistration wrongKind = Registration("t.a", "x");
		wrongKind.icon.kind = BarIconKind::Png;
		Check(catalog.Register(Registration("single", "x")) == BarCatalogResult::InvalidArgument
			&& catalog.Register(Registration("Inkeys.x", "x")) == BarCatalogResult::InvalidArgument
			&& catalog.Register(Registration("t.a", "bad id")) == BarCatalogResult::InvalidArgument
			&& catalog.Register(Registration("t.a", "")) == BarCatalogResult::InvalidArgument
			&& catalog.Register(Registration("t.a", std::string(65, 'a'))) == BarCatalogResult::InvalidArgument
			&& catalog.Register(Registration("t.a", "x", L"")) == BarCatalogResult::InvalidArgument
			&& catalog.Register(noIcon) == BarCatalogResult::InvalidArgument
			&& catalog.Register(twoIcons) == BarCatalogResult::InvalidArgument
			&& catalog.Register(wrongKind) == BarCatalogResult::InvalidArgument
			&& catalog.Snapshot().size() == 1 && catalog.StructureRevision() == 1,
			"invalid plugin id, local id, title or icon is rejected");

		// 状态：只有真的变了才递增状态修订号；结构修订号不受影响。
		Check(catalog.SetEnabled(id, false) == BarCatalogResult::Ok && catalog.StateRevision() == 1
			&& catalog.SetEnabled(id, false) == BarCatalogResult::Ok && catalog.StateRevision() == 1
			&& !catalog.Find(id)->enabled, "disabling bumps the state revision once");
		Check(!catalog.Click(id, BarEnvironmentDesktop) && clicks == 0, "disabled component produces no click");
		Check(catalog.SetEnabled(id, true) == BarCatalogResult::Ok && catalog.SetSelected(id, true) == BarCatalogResult::Ok
			&& catalog.StateRevision() == 3 && catalog.Find(id)->selected, "enabled and selected are independent states");
		const std::wstring five = L"5";
		Check(catalog.SetLabel(id, &five) == BarCatalogResult::Ok && catalog.Find(id)->label == L"5" && catalog.StateRevision() == 4
			&& catalog.SetLabel(id, &five) == BarCatalogResult::Ok && catalog.StateRevision() == 4, "label change bumps the state revision once");
		Check(catalog.SetLabel(id, nullptr) == BarCatalogResult::Ok && catalog.Find(id)->label == L"L" && catalog.StateRevision() == 5,
			"null label restores the registered label");
		Check(catalog.SetEnabled("t.a.none", true) == BarCatalogResult::NotFound && catalog.SetSelected(id, false, token + 1) == BarCatalogResult::NotFound
			&& catalog.SetLabel(id, &five, token + 1) == BarCatalogResult::NotFound && catalog.StateRevision() == 5 && catalog.StructureRevision() == 1,
			"unknown id or a stale token changes nothing");

		Check(catalog.Click(id, BarEnvironmentWhiteboard) && clicks == 1 && lastEnvironment == BarEnvironmentWhiteboard
			&& !catalog.Click("t.a.none", BarEnvironmentDesktop) && clicks == 1, "click reaches the handler with its environment");

		// 文字是不可信输入：超长截断（不拆开代理项），控制字符换成空格。
		BarRegistration noisy = Registration("t.b", "noisy", std::wstring(MaxBarTitleLength - 1, L'a') + L"\xD83D\xDE00tail");
		noisy.label = L"a\nb\tc";
		Check(catalog.Register(noisy) == BarCatalogResult::Ok && catalog.Find("t.b.noisy")->title == std::wstring(MaxBarTitleLength - 1, L'a')
			&& catalog.Find("t.b.noisy")->label == L"a b c", "over-long text is clipped on a character boundary and control characters are replaced");
		const std::wstring longLabel(MaxBarLabelLength + 10, L'x');
		Check(catalog.SetLabel("t.b.noisy", &longLabel) == BarCatalogResult::Ok && catalog.Find("t.b.noisy")->label.size() == MaxBarLabelLength,
			"label set at run time is clipped too");

		// 处理函数在锁外调用，所以它可以回头再改目录。
		BarRegistration reentrant = Registration("t.b", "reentrant");
		reentrant.click = [&catalog](std::uint32_t) { (void)catalog.SetSelected("t.b.reentrant", true); return true; };
		Check(catalog.Register(reentrant) == BarCatalogResult::Ok && catalog.Click("t.b.reentrant", BarEnvironmentDesktop)
			&& catalog.Find("t.b.reentrant")->selected, "click handler runs outside the lock and may call back into the catalog");
		// 没有处理函数的组件：点击算触发了，只是没人接。
		Check(catalog.Click("t.b.noisy", BarEnvironmentDesktop), "a component without a handler still accepts the click");

		// 每个插件最多 16 个；别的插件不受影响。
		bool filled = true;
		for (std::size_t index = 1; index < MaxBarComponentsPerPlugin; ++index)
			filled = filled && catalog.Register(Registration("t.a", "c" + std::to_string(index))) == BarCatalogResult::Ok;
		Check(filled && catalog.Register(Registration("t.a", "overflow")) == BarCatalogResult::LimitReached
			&& catalog.Register(Registration("t.c", "other")) == BarCatalogResult::Ok, "each plugin may register at most 16 components");
		const auto snapshot = catalog.Snapshot();
		Check(snapshot.size() == MaxBarComponentsPerPlugin + 3 && snapshot.front().id == id && snapshot[1].id == "t.b.noisy"
			&& snapshot.back().id == "t.c.other", "snapshot keeps registration order");

		// 注销与重新注册：旧编号不再能影响新的那一次注册。
		const std::uint64_t structureBefore = catalog.StructureRevision();
		Check(!catalog.Remove(id, token + 1) && !catalog.Remove("t.a.none") && catalog.StructureRevision() == structureBefore,
			"removal with a stale token or an unknown id does nothing");
		Check(catalog.Remove(id, token) && !catalog.Find(id) && catalog.StructureRevision() == structureBefore + 1
			&& !catalog.Click(id, BarEnvironmentDesktop) && clicks == 1, "removed component disappears and produces no click");
		std::uint64_t secondToken = 0;
		Check(catalog.Register(Registration("t.a", "call"), &secondToken) == BarCatalogResult::Ok && secondToken != token
			&& catalog.SetEnabled(id, false, token) == BarCatalogResult::NotFound && !catalog.Remove(id, token)
			&& catalog.Find(id) && catalog.Find(id)->enabled, "a stale handle cannot touch a later registration of the same id");

		// 插件停止：它的全部组件一次撤掉，别的插件的保留。
		const std::uint64_t beforePluginRemoval = catalog.StructureRevision();
		Check(catalog.RemovePlugin("t.a") == MaxBarComponentsPerPlugin && catalog.StructureRevision() == beforePluginRemoval + 1
			&& catalog.Snapshot().size() == 3 && catalog.RemovePlugin("t.a") == 0 && catalog.StructureRevision() == beforePluginRemoval + 1,
			"removing a plugin drops all its components in one structure change");
		Check(catalog.Register(Registration("t.a", "again")) == BarCatalogResult::Ok, "the per-plugin limit frees up after removal");

		// 变化通知：修订号每递增一次通知一次，在锁外调用（所以通知里可以读目录）；没有实际变化时不通知。
		int notified = 0;
		std::size_t seen = 0;
		catalog.SetChangeListener([&] { ++notified; seen = catalog.Snapshot().size(); });
		const std::size_t sizeBefore = catalog.Snapshot().size();
		Check(catalog.Register(Registration("t.n", "one")) == BarCatalogResult::Ok && notified == 1 && seen == sizeBefore + 1
			&& catalog.Register(Registration("t.n", "one")) == BarCatalogResult::AlreadyExists && notified == 1,
			"registration notifies once, outside the lock; a rejected one does not");
		Check(catalog.SetEnabled("t.n.one", false) == BarCatalogResult::Ok && notified == 2
			&& catalog.SetEnabled("t.n.one", false) == BarCatalogResult::Ok && notified == 2
			&& catalog.SetSelected("t.n.one", true) == BarCatalogResult::Ok && catalog.SetLabel("t.n.one", &five) == BarCatalogResult::Ok
			&& notified == 4, "state changes notify once each; a no-op does not");
		Check(catalog.Remove("t.n.one") && notified == 5 && catalog.RemovePlugin("t.n") == 0 && notified == 5,
			"removal notifies; removing nothing does not");
		catalog.SetChangeListener({});
		Check(catalog.Register(Registration("t.n", "two")) == BarCatalogResult::Ok && notified == 5, "a cleared listener is no longer called");
	}

	// 只含文件头与 IHDR 的最小 PNG，足够通过图标读取时的校验。
	std::string FakePng(std::uint32_t width, std::uint32_t height)
	{
		std::string bytes("\x89PNG\r\n\x1A\n", 8);
		const auto bigEndian = [&bytes](std::uint32_t value)
		{
			for (int shift = 24; shift >= 0; shift -= 8) bytes.push_back(static_cast<char>((value >> shift) & 0xFF));
		};
		bigEndian(13);
		bytes += "IHDR";
		bigEndian(width);
		bigEndian(height);
		bytes += std::string("\x08\x06\x00\x00\x00", 5); // 位深 8、RGBA
		bigEndian(0);                                        // 校验值（读取时不核对）
		return bytes;
	}

	void TestBarIconFiles()
	{
		std::error_code error;
		const fs::path root = fs::temp_directory_path() / "inkeys-plugin-icon-tests" / "t.icons";
		fs::remove_all(root.parent_path(), error);
		const auto read = [&root](std::string_view relative) { return ReadBarIconFile(root, relative); };
		const auto fails = [&read](std::string_view relative, BarIconError expected)
		{
			const BarIconResult result = read(relative);
			return !result.icon && result.error == expected;
		};
		const std::string svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path fill="rgba(10,0,7,0)" d="M0 0Z"/></svg>)svg";

		WriteFile(root / "icons" / "a.svg", svg);
		WriteFile(root / "icons" / "B.SVG", "\xEF\xBB\xBF" + svg);
		WriteFile(root / "icons" / L"\u4E2D.svg", svg); // 非 ASCII 文件名：相对路径按 UTF-8 解释
		auto icon = read("icons/a.svg");
		Check(icon.icon && icon.error == BarIconError::None && icon.icon->kind == BarIconKind::Svg && icon.icon->svg
			&& *icon.icon->svg == svg && !icon.icon->png, "svg icon is read as utf-8 text");
		icon = read("icons\\B.SVG");
		Check(icon.icon && icon.icon->svg && *icon.icon->svg == svg, "byte order mark is stripped; extension and separators are flexible");
		Check(read("icons/\xE4\xB8\xAD.svg").icon.has_value(), "non-ascii relative path is interpreted as utf-8");

		WriteFile(root / "p.png", FakePng(64, 48) + "pixels");
		icon = read("p.png");
		Check(icon.icon && icon.icon->kind == BarIconKind::Png && icon.icon->png && icon.icon->png->size() == FakePng(64, 48).size() + 6
			&& icon.icon->width == 64 && icon.icon->height == 48 && !icon.icon->svg, "png icon keeps the raw bytes and reports its size");
		WriteFile(root / "edge.png", FakePng(MaxBarPngEdge, MaxBarPngEdge));
		Check(read("edge.png").icon.has_value(), "png of exactly the maximum edge is accepted");

		Check(fails("", BarIconError::UnsafePath) && fails("../a.svg", BarIconError::UnsafePath) && fails("icons/../../a.svg", BarIconError::UnsafePath)
			&& fails("C:\\a.svg", BarIconError::UnsafePath) && fails("/icons/a.svg", BarIconError::UnsafePath)
			&& fails("icons/a.svg:stream", BarIconError::UnsafePath), "paths leaving the plugin directory are rejected");
		WriteFile(root / "icons" / "a.txt", svg);
		WriteFile(root / "icons" / "svg", svg);
		Check(fails("icons/a.txt", BarIconError::UnsupportedType) && fails("icons/svg", BarIconError::UnsupportedType)
			&& fails("icons/a.svgz", BarIconError::UnsupportedType), "only .svg and .png are accepted");
		fs::create_directories(root / "dir.svg");
		Check(fails("icons/missing.svg", BarIconError::NotFound) && fails("nowhere/a.svg", BarIconError::NotFound)
			&& fails("dir.svg", BarIconError::NotFound) && fails("icons/a.svg/b.svg", BarIconError::NotFound),
			"missing files and non-files are reported as not found");

		WriteFile(root / "max.svg", svg + std::string(MaxBarSvgBytes - svg.size(), ' '));
		WriteFile(root / "big.svg", svg + std::string(MaxBarSvgBytes - svg.size() + 1, ' '));
		Check(read("max.svg").icon.has_value() && fails("big.svg", BarIconError::TooLarge), "svg size limit is 256 KiB inclusive");
		WriteFile(root / "max.png", FakePng(8, 8) + std::string(MaxBarPngBytes - FakePng(8, 8).size(), 'x'));
		WriteFile(root / "big.png", FakePng(8, 8) + std::string(MaxBarPngBytes - FakePng(8, 8).size() + 1, 'x'));
		WriteFile(root / "wide.png", FakePng(MaxBarPngEdge + 1, 8));
		WriteFile(root / "tall.png", FakePng(8, MaxBarPngEdge + 1));
		Check(read("max.png").icon.has_value() && fails("big.png", BarIconError::TooLarge)
			&& fails("wide.png", BarIconError::TooLarge) && fails("tall.png", BarIconError::TooLarge),
			"png size limit is 1 MiB inclusive and 1024 pixels per edge");

		WriteFile(root / "empty.svg", "");
		WriteFile(root / "plain.svg", "<html></html>");
		WriteFile(root / "nul.svg", std::string("<svg>\0</svg>", 12));
		WriteFile(root / "latin.svg", "<svg>\xC0\xC1</svg>");
		Check(fails("empty.svg", BarIconError::InvalidContent) && fails("plain.svg", BarIconError::InvalidContent)
			&& fails("nul.svg", BarIconError::InvalidContent) && fails("latin.svg", BarIconError::InvalidContent),
			"svg must be non-empty utf-8 text containing an svg element");
		std::string badSignature = FakePng(8, 8);
		badSignature[1] = 'p';
		std::string badChunk = FakePng(8, 8);
		badChunk[12] = 'i';
		WriteFile(root / "sig.png", badSignature);
		WriteFile(root / "chunk.png", badChunk);
		WriteFile(root / "short.png", FakePng(8, 8).substr(0, 24));
		WriteFile(root / "zero.png", FakePng(0, 8));
		WriteFile(root / "text.png", svg);
		Check(fails("sig.png", BarIconError::InvalidContent) && fails("chunk.png", BarIconError::InvalidContent)
			&& fails("short.png", BarIconError::InvalidContent) && fails("zero.png", BarIconError::InvalidContent)
			&& fails("text.png", BarIconError::InvalidContent), "png must start with the signature and a sane IHDR chunk");

		// 目录联接不需要特权，用它保证“路径上有重解析点就拒绝”一定被测到。
		const std::wstring junction = L"mklink /J \"" + (root / "joined").wstring() + L"\" \"" + (root / "icons").wstring() + L"\" >nul 2>&1";
		if (_wsystem(junction.c_str()) == 0)
			Check(fails("joined/a.svg", BarIconError::ReparsePoint), "a directory junction on the icon path is rejected");
		else Check(false, "could not create a directory junction for the icon test");
		// 符号链接要有相应权限才能创建；建不出来就跳过这一项。
		std::error_code linkError;
		fs::create_directory_symlink(root / "icons", root / "linked", linkError);
		if (!linkError) Check(fails("linked/a.svg", BarIconError::ReparsePoint), "a symlinked directory on the icon path is rejected");
		fs::create_symlink(root / "icons" / "a.svg", root / "link.svg", linkError);
		if (!linkError) Check(fails("link.svg", BarIconError::ReparsePoint), "a symlinked icon file is rejected");

		fs::remove_all(root.parent_path(), error);
	}

	// ---- 声明式设置项 ----
	constexpr std::string_view ValidSettings = R"json({
		"version": 1, "unknown": true,
		"items": [
			{ "type": "section", "title": { "zh-CN": "基本", "en-US": "Basics" } },
			{ "type": "note", "text": "第一行\n第二行" },
			{ "id": "enabled", "type": "toggle", "title": "启用", "description": "说明", "default": true, "extra": 1 },
			{ "id": "mode", "type": "select", "title": "模式", "default": "b",
				"options": [ { "value": "a", "label": { "zh-CN": "甲", "en-US": "A" } }, { "value": "b" } ] },
			{ "id": "speed", "type": "slider", "title": "速度", "min": 0, "max": 10, "step": 0.5, "default": 1 },
			{ "id": "count", "type": "integer", "title": "人数", "min": 1, "max": 10, "default": 3 },
			{ "id": "ratio", "type": "number", "title": "比例", "min": 0, "max": 1, "step": 0.05, "default": 0.5 },
			{ "id": "name", "type": "text", "title": "名称", "maxLength": 8, "default": "abc" },
			{ "id": "test", "type": "button", "title": "测试连接", "label": "测试" }
		]
	})json";

	// 把合法声明里的一段文字换掉，得到各种非法声明。
	std::string SettingsReplaced(std::string_view from, std::string_view to)
	{
		std::string text(ValidSettings);
		const auto position = text.find(from);
		if (position == std::string::npos) { Check(false, "test settings fragment not found"); return text; }
		text.replace(position, from.size(), to);
		return text;
	}
	// 只有一个条目的声明。
	std::string OneItem(std::string_view item)
	{
		return R"({ "version": 1, "items": [ )" + std::string(item) + " ] }";
	}
	const SettingItem* ItemOf(const SettingsDeclaration& declaration, std::string_view id)
	{
		for (const SettingItem& item : declaration.items)
			if (item.id == id) return &item;
		return nullptr;
	}

	void TestSettingsDeclaration()
	{
		Check(Utf16Length("") == 0 && Utf16Length("abc") == 3 && Utf16Length("\xE4\xB8\xAD\xE6\x96\x87") == 2
			&& Utf16Length("a\xF0\x9F\x98\x80") == 3, "utf-16 length counts surrogate pairs as two units");
		Check(TruncateUtf16("abcdef", 3) == "abc" && TruncateUtf16("\xE4\xB8\xAD\xE6\x96\x87", 1) == "\xE4\xB8\xAD"
			&& TruncateUtf16("a\xF0\x9F\x98\x80", 2) == "a" && TruncateUtf16("a\xF0\x9F\x98\x80", 3) == "a\xF0\x9F\x98\x80"
			&& TruncateUtf16("abc", 0).empty(), "truncation never splits a character or a surrogate pair");
		Check(IsValidSettingItemId("a") && IsValidSettingItemId("Item-1_x") && IsValidSettingItemId(std::string(MaxSettingIdLength, 'a'))
			&& !IsValidSettingItemId("") && !IsValidSettingItemId("a.b") && !IsValidSettingItemId("a b")
			&& !IsValidSettingItemId("\xE4\xB8\xAD") && !IsValidSettingItemId(std::string(MaxSettingIdLength + 1, 'a')), "setting item ids");

		const SettingsDeclarationResult valid = ParseSettingsDeclaration(ValidSettings);
		Check(valid.declaration.has_value() && valid.error == SettingsDeclarationError::None && valid.detail.empty(), "valid settings declaration parses");
		if (valid.declaration)
		{
			const SettingsDeclaration& d = *valid.declaration;
			const SettingType expected[]{ SettingType::Section, SettingType::Note, SettingType::Toggle, SettingType::Select,
				SettingType::Slider, SettingType::Integer, SettingType::Number, SettingType::Text, SettingType::Button };
			bool order = d.items.size() == std::size(expected);
			for (std::size_t index = 0; order && index < d.items.size(); ++index) order = d.items[index].type == expected[index];
			Check(order, "all nine item types parse in declaration order");
			Check(order && d.items[0].id.empty() && ResolveSettingText(d.items[0].title, "en-US") == "Basics"
				&& d.items[1].id.empty() && ResolveSettingText(d.items[1].description, "zh-CN") == "第一行\n第二行",
				"section and note carry text only; note text keeps line breaks");
			const SettingItem* enabled = ItemOf(d, "enabled");
			const SettingItem* mode = ItemOf(d, "mode");
			const SettingItem* speed = ItemOf(d, "speed");
			const SettingItem* count = ItemOf(d, "count");
			const SettingItem* ratio = ItemOf(d, "ratio");
			const SettingItem* name = ItemOf(d, "name");
			const SettingItem* test = ItemOf(d, "test");
			Check(enabled && enabled->defaultValue == SettingValue::Bool(true) && ResolveSettingText(enabled->description, "") == "说明",
				"toggle default and description");
			Check(mode && mode->defaultValue == SettingValue::String("b") && mode->options.size() == 2 && mode->options[0].value == "a"
				&& ResolveSettingText(mode->options[0].label, "zh-CN") == "甲" && mode->options[1].label.Empty(), "select options and default");
			Check(speed && speed->minimum == 0.0 && speed->maximum == 10.0 && speed->step == 0.5 && speed->defaultValue == SettingValue::Number(1.0)
				&& ratio && ratio->maximum == 1.0 && ratio->step == 0.05 && ratio->defaultValue == SettingValue::Number(0.5), "slider and number ranges");
			Check(count && count->minimumInt == 1 && count->maximumInt == 10 && count->defaultValue == SettingValue::Int(3), "integer range and default");
			Check(name && name->maxLength == 8 && name->defaultValue == SettingValue::String("abc"), "text length limit and default");
			Check(test && ValueKindOf(test->type) == SettingValueKind::None && ResolveSettingText(test->label, "") == "测试", "button label");
		}
		Check(ParseSettingsDeclaration(std::string("\xEF\xBB\xBF") + std::string(ValidSettings)).declaration.has_value(), "settings declaration accepts a utf-8 bom");
		Check(ParseSettingsDeclaration(R"({ "version": 1, "items": [] })").declaration.has_value(), "an empty item list is valid");

		// 没写默认值时的取法。
		const auto defaults = ParseSettingsDeclaration(R"({ "version": 1, "items": [
			{ "id": "t", "type": "toggle", "title": "T" },
			{ "id": "s", "type": "select", "title": "S", "options": [ { "value": "x" }, { "value": "y" } ] },
			{ "id": "l", "type": "slider", "title": "L", "min": 2, "max": 4 },
			{ "id": "i", "type": "integer", "title": "I" },
			{ "id": "p", "type": "integer", "title": "P", "min": 5 },
			{ "id": "n", "type": "integer", "title": "N", "max": -5 },
			{ "id": "x", "type": "text", "title": "X" },
			{ "id": "b", "type": "button", "title": "B" } ] })");
		Check(defaults.declaration.has_value(), "items without defaults parse");
		if (defaults.declaration)
		{
			const SettingsDeclaration& d = *defaults.declaration;
			Check(ItemOf(d, "t")->defaultValue == SettingValue::Bool(false) && ItemOf(d, "s")->defaultValue == SettingValue::String("x")
				&& ItemOf(d, "l")->defaultValue == SettingValue::Number(2.0) && ItemOf(d, "l")->step == 0.0
				&& ItemOf(d, "i")->defaultValue == SettingValue::Int(0) && ItemOf(d, "i")->minimumInt == INT64_MIN && ItemOf(d, "i")->maximumInt == INT64_MAX
				&& ItemOf(d, "p")->defaultValue == SettingValue::Int(5) && ItemOf(d, "n")->defaultValue == SettingValue::Int(-5)
				&& ItemOf(d, "x")->defaultValue == SettingValue::String("") && ItemOf(d, "x")->maxLength == DefaultSettingTextLength
				&& ItemOf(d, "b")->label.Empty(), "omitted defaults fall back to false, the first option, the minimum, zero and the empty string");
		}
		Check(ParseSettingsDeclaration(OneItem(R"({ "id": "i", "type": "integer", "title": "I", "min": -9223372036854775808, "max": 9223372036854775807, "default": 9223372036854775807 })")).declaration.has_value(),
			"the full 64-bit integer range is accepted");

		const auto expect = [](const std::string& text, SettingsDeclarationError error, std::string_view detail, const char* message)
		{
			const auto result = ParseSettingsDeclaration(text);
			Check(!result.declaration && result.error == error && result.detail == detail, message);
		};
		expect("not json", SettingsDeclarationError::NotJson, "", "non-json settings are rejected");
		expect("[]", SettingsDeclarationError::NotJson, "", "non-object settings root is rejected");
		expect(SettingsReplaced("基本", "\xC0\xC1"), SettingsDeclarationError::NotJson, "", "settings must be valid utf-8");
		expect(SettingsReplaced("\"version\": 1", "\"version\": 2"), SettingsDeclarationError::UnsupportedVersion, "version", "unknown settings version is rejected");
		expect(SettingsReplaced("\"version\": 1,", ""), SettingsDeclarationError::UnsupportedVersion, "version", "missing settings version is rejected");
		expect(SettingsReplaced("\"version\": 1", "\"version\": \"1\""), SettingsDeclarationError::UnsupportedVersion, "version", "settings version must be a number");
		expect(R"({ "version": 1 })", SettingsDeclarationError::InvalidItems, "items", "missing items are rejected");
		expect(R"({ "version": 1, "items": {} })", SettingsDeclarationError::InvalidItems, "items", "items must be an array");
		std::string many = R"({ "version": 1, "items": [)";
		for (std::size_t index = 0; index < MaxSettingItems; ++index) many += std::string(index ? "," : "") + R"({ "type": "note", "text": "n" })";
		Check(ParseSettingsDeclaration(many + "]}").declaration.has_value(), "exactly 200 items are accepted");
		expect(many + R"(,{ "type": "note", "text": "n" }]})", SettingsDeclarationError::InvalidItems, "items", "more than 200 items are rejected");

		expect(OneItem("1"), SettingsDeclarationError::InvalidField, "items[0]", "an item must be an object");
		expect(OneItem(R"({ "id": "a", "title": "A" })"), SettingsDeclarationError::UnknownType, "items[0].type", "an item without a type is rejected");
		expect(SettingsReplaced("\"type\": \"toggle\"", "\"type\": \"checkbox\""), SettingsDeclarationError::UnknownType, "items[2].type", "unknown item type is rejected");
		expect(OneItem(R"({ "type": "toggle", "title": "A" })"), SettingsDeclarationError::InvalidId, "items[0].id", "an item with a value needs an id");
		expect(OneItem(R"({ "id": "a.b", "type": "toggle", "title": "A" })"), SettingsDeclarationError::InvalidId, "items[0].id", "an id with other characters is rejected");
		expect(OneItem(R"({ "id": ")" + std::string(MaxSettingIdLength + 1, 'a') + R"(", "type": "toggle", "title": "A" })"),
			SettingsDeclarationError::InvalidId, "items[0].id", "an id longer than 64 characters is rejected");
		Check(ParseSettingsDeclaration(OneItem(R"({ "id": ")" + std::string(MaxSettingIdLength, 'a') + R"(", "type": "toggle", "title": "A" })")).declaration.has_value(),
			"an id of exactly 64 characters is accepted");
		expect(SettingsReplaced("\"id\": \"mode\"", "\"id\": \"enabled\""), SettingsDeclarationError::DuplicateId, "items[3].id", "duplicate ids are rejected");
		expect(OneItem(R"({ "id": "a", "type": "toggle" })"), SettingsDeclarationError::MissingField, "items[0].title", "a missing title is rejected");
		expect(OneItem(R"({ "id": "a", "type": "toggle", "title": "" })"), SettingsDeclarationError::MissingField, "items[0].title", "an empty title is rejected");
		expect(OneItem(R"({ "id": "a", "type": "toggle", "title": 1 })"), SettingsDeclarationError::InvalidField, "items[0].title", "a title must be text");
		expect(OneItem(R"({ "id": "a", "type": "toggle", "title": {} })"), SettingsDeclarationError::InvalidField, "items[0].title", "an empty language map is rejected");
		expect(OneItem(R"({ "id": "a", "type": "toggle", "title": { "zh-CN": 1 } })"), SettingsDeclarationError::InvalidField, "items[0].title",
			"a language map must contain strings");
		expect(OneItem(R"({ "id": "a", "type": "toggle", "title": "A", "description": [] })"), SettingsDeclarationError::InvalidField, "items[0].description",
			"a description must be text");
		expect(OneItem(R"({ "type": "section" })"), SettingsDeclarationError::MissingField, "items[0].title", "a section needs a title");
		expect(OneItem(R"({ "type": "note", "title": "A" })"), SettingsDeclarationError::MissingField, "items[0].text", "a note needs its text");
		expect(OneItem(R"({ "id": "a", "type": "toggle", "title": "A", "default": "yes" })"), SettingsDeclarationError::InvalidDefault, "items[0].default",
			"a toggle default must be a boolean");

		const auto select = [](std::string_view rest) { return OneItem(R"({ "id": "s", "type": "select", "title": "S")" + std::string(rest) + "}"); };
		expect(select(""), SettingsDeclarationError::InvalidOptions, "items[0].options", "a select without options is rejected");
		expect(select(R"(, "options": [])"), SettingsDeclarationError::InvalidOptions, "items[0].options", "a select with no options is rejected");
		std::string options = R"(, "options": [)";
		for (std::size_t index = 0; index < MaxSettingOptions; ++index)
			options += std::string(index ? "," : "") + R"({ "value": "v)" + std::to_string(index) + R"(" })";
		Check(ParseSettingsDeclaration(select(options + "]")).declaration.has_value(), "exactly 64 options are accepted");
		expect(select(options + R"(,{ "value": "more" }])"), SettingsDeclarationError::InvalidOptions, "items[0].options", "more than 64 options are rejected");
		expect(select(R"(, "options": [ { "value": "a" }, { "value": "a" } ])"), SettingsDeclarationError::InvalidOptions, "items[0].options.value",
			"duplicate option values are rejected");
		expect(select(R"(, "options": [ { "value": 1 } ])"), SettingsDeclarationError::InvalidOptions, "items[0].options.value", "an option value must be a string");
		expect(select(R"(, "options": [ { "value": "" } ])"), SettingsDeclarationError::InvalidOptions, "items[0].options.value", "an empty option value is rejected");
		expect(select(R"(, "options": [ "a" ])"), SettingsDeclarationError::InvalidOptions, "items[0].options.value", "an option must be an object");
		expect(select(R"(, "options": [ { "value": "a", "label": 1 } ])"), SettingsDeclarationError::InvalidOptions, "items[0].options.label",
			"an option label must be text");
		expect(select(R"(, "options": [ { "value": "a" } ], "default": "z")"), SettingsDeclarationError::InvalidDefault, "items[0].default",
			"a select default must be one of the options");

		const auto ranged = [](std::string_view type, std::string_view rest)
		{
			return OneItem(R"({ "id": "r", "type": ")" + std::string(type) + R"(", "title": "R")" + std::string(rest) + "}");
		};
		for (const char* type : { "slider", "number" })
		{
			expect(ranged(type, R"(, "max": 1)"), SettingsDeclarationError::MissingField, "items[0].min", "a range needs its minimum");
			expect(ranged(type, R"(, "min": 0)"), SettingsDeclarationError::MissingField, "items[0].max", "a range needs its maximum");
			expect(ranged(type, R"(, "min": "0", "max": 1)"), SettingsDeclarationError::InvalidField, "items[0].min", "a range bound must be a number");
			expect(ranged(type, R"(, "min": 2, "max": 1)"), SettingsDeclarationError::InvalidField, "items[0].max", "minimum above maximum is rejected");
			expect(ranged(type, R"(, "min": 0, "max": 1, "step": 0)"), SettingsDeclarationError::InvalidField, "items[0].step", "a zero step is rejected");
			expect(ranged(type, R"(, "min": 0, "max": 1, "step": -1)"), SettingsDeclarationError::InvalidField, "items[0].step", "a negative step is rejected");
			expect(ranged(type, R"(, "min": 0, "max": 1, "step": "x")"), SettingsDeclarationError::InvalidField, "items[0].step", "a step must be a number");
			expect(ranged(type, R"(, "min": 0, "max": 1, "default": 1.5)"), SettingsDeclarationError::InvalidDefault, "items[0].default",
				"a default outside the range is rejected");
			expect(ranged(type, R"(, "min": 0, "max": 1, "default": true)"), SettingsDeclarationError::InvalidDefault, "items[0].default",
				"a numeric default must be a number");
			Check(!ParseSettingsDeclaration(ranged(type, R"(, "min": 0, "max": 1e999)")).declaration, "an infinite bound is rejected");
		}
		expect(ranged("slider", R"(, "min": 1, "max": 1)"), SettingsDeclarationError::InvalidField, "items[0].max", "a slider needs a non-empty range");
		Check(ParseSettingsDeclaration(ranged("number", R"(, "min": 1, "max": 1)")).declaration.has_value(), "a number may have a single-value range");
		expect(ranged("integer", R"(, "min": 1.5)"), SettingsDeclarationError::InvalidField, "items[0].min", "an integer bound must be an integer");
		expect(ranged("integer", R"(, "min": 2, "max": 1)"), SettingsDeclarationError::InvalidField, "items[0].max", "integer minimum above maximum is rejected");
		expect(ranged("integer", R"(, "min": 1, "max": 10, "default": 11)"), SettingsDeclarationError::InvalidDefault, "items[0].default",
			"an integer default outside the range is rejected");
		expect(ranged("integer", R"(, "default": 1.5)"), SettingsDeclarationError::InvalidDefault, "items[0].default", "an integer default must be an integer");
		expect(ranged("text", R"(, "maxLength": 0)"), SettingsDeclarationError::InvalidField, "items[0].maxLength", "a zero text length limit is rejected");
		expect(ranged("text", R"(, "maxLength": 1025)"), SettingsDeclarationError::InvalidField, "items[0].maxLength", "a text length limit above 1024 is rejected");
		expect(ranged("text", R"(, "maxLength": "8")"), SettingsDeclarationError::InvalidField, "items[0].maxLength", "a text length limit must be a number");
		Check(ParseSettingsDeclaration(ranged("text", R"(, "maxLength": 1024)")).declaration.has_value(), "a text length limit of 1024 is accepted");
		expect(ranged("text", R"(, "maxLength": 2, "default": "abc")"), SettingsDeclarationError::InvalidDefault, "items[0].default",
			"a text default longer than the limit is rejected");
		expect(ranged("text", R"(, "default": 1)"), SettingsDeclarationError::InvalidDefault, "items[0].default", "a text default must be a string");
		// 长度按 UTF-16 码元计：一个表情占两个。
		Check(ParseSettingsDeclaration(ranged("text", "," "\"maxLength\": 2, \"default\": \"\xF0\x9F\x98\x80\"")).declaration.has_value()
			&& !ParseSettingsDeclaration(ranged("text", "," "\"maxLength\": 2, \"default\": \"\xF0\x9F\x98\x80" "a\"")).declaration,
			"text length is counted in utf-16 code units");
		expect(ranged("button", R"(, "label": 1)"), SettingsDeclarationError::InvalidField, "items[0].label", "a button label must be text");

		// 上限与截断：标题 128、说明 512、选项文字与按钮文字 64 个 UTF-16 码元；控制字符换成空格。
		const auto limits = ParseSettingsDeclaration(R"({ "version": 1, "items": [
			{ "id": "a", "type": "toggle", "title": ")" + std::string(200, 't') + R"(", "description": ")" + std::string(600, 'd') + R"(" },
			{ "id": "b", "type": "toggle", "title": ")" + std::string(127, 't') + "\xF0\x9F\x98\x80" + R"(" },
			{ "id": "c", "type": "select", "title": "a\tb", "options": [ { "value": "v", "label": ")" + std::string(100, 'l') + R"(" } ] },
			{ "id": "d", "type": "button", "title": "D", "description": "x\ty\nz", "label": ")" + std::string(100, 'b') + R"(" } ] })");
		Check(limits.declaration.has_value(), "over-long texts do not invalidate the declaration");
		if (limits.declaration)
		{
			const SettingsDeclaration& d = *limits.declaration;
			Check(ResolveSettingText(ItemOf(d, "a")->title, "") == std::string(MaxSettingTitleLength, 't')
				&& ResolveSettingText(ItemOf(d, "a")->description, "") == std::string(MaxSettingDescriptionLength, 'd')
				&& ResolveSettingText(ItemOf(d, "b")->title, "") == std::string(127, 't')
				&& ResolveSettingText(ItemOf(d, "c")->options[0].label, "") == std::string(MaxSettingLabelLength, 'l')
				&& ResolveSettingText(ItemOf(d, "d")->label, "") == std::string(MaxSettingLabelLength, 'b'),
				"texts are truncated to their limits without splitting a surrogate pair");
			Check(ResolveSettingText(ItemOf(d, "c")->title, "") == "a b" && ResolveSettingText(ItemOf(d, "d")->description, "") == "x y\nz",
				"control characters become spaces; descriptions keep line breaks");
		}

		// 多语言取值顺序：当前界面语言、同主语言的任一项、en-US、第一项。
		SettingText text;
		text.variants = { { "en-US", "english" }, { "ja-JP", "japanese" }, { "zh-CN", "simplified" }, { "zh-TW", "traditional" } };
		Check(ResolveSettingText(text, "zh-TW") == "traditional" && ResolveSettingText(text, "ZH-tw") == "traditional",
			"the current language wins, compared case-insensitively");
		Check(ResolveSettingText(text, "zh-HK") == "simplified" && ResolveSettingText(text, "ja") == "japanese",
			"otherwise any entry of the same primary language is used");
		Check(ResolveSettingText(text, "fr-FR") == "english" && ResolveSettingText(text, "") == "english", "then en-US");
		text.variants = { { "ja-JP", "japanese" }, { "ko-KR", "korean" } };
		Check(ResolveSettingText(text, "fr-FR") == "japanese", "then the first entry");
		text.variants = { { "zh", "chinese" }, { "en-US", "english" } };
		Check(ResolveSettingText(text, "zh-CN") == "chinese", "a bare primary language tag matches its regional variants");
		text.variants = { { "", "plain" } };
		Check(ResolveSettingText(text, "zh-CN") == "plain" && ResolveSettingText(SettingText{}, "zh-CN").empty(),
			"a plain string is used for every language; no text resolves to an empty string");
	}

	void TestSettingsValues()
	{
		const SettingsDeclarationResult parsed = ParseSettingsDeclaration(ValidSettings);
		if (!parsed.declaration) { Check(false, "settings declaration for value tests"); return; }
		const SettingsDeclaration& d = *parsed.declaration;

		Check(ValidateSettingValue(*ItemOf(d, "enabled"), SettingValue::Bool(false)) == SettingsResult::Ok
			&& ValidateSettingValue(*ItemOf(d, "enabled"), SettingValue::Int(1)) == SettingsResult::TypeMismatch
			&& ValidateSettingValue(*ItemOf(d, "test"), SettingValue::Bool(true)) == SettingsResult::TypeMismatch
			&& ValidateSettingValue(d.items[0], SettingValue{}) == SettingsResult::TypeMismatch, "value type must match the item type");
		Check(ValidateSettingValue(*ItemOf(d, "speed"), SettingValue::Number(10.0)) == SettingsResult::Ok
			&& ValidateSettingValue(*ItemOf(d, "speed"), SettingValue::Number(10.5)) == SettingsResult::OutOfRange
			&& ValidateSettingValue(*ItemOf(d, "speed"), SettingValue::Number(-0.1)) == SettingsResult::OutOfRange
			&& ValidateSettingValue(*ItemOf(d, "speed"), SettingValue::Number(std::nan(""))) == SettingsResult::OutOfRange
			&& ValidateSettingValue(*ItemOf(d, "ratio"), SettingValue::Number(HUGE_VAL)) == SettingsResult::OutOfRange,
			"numbers must be finite and inside the range");
		Check(ValidateSettingValue(*ItemOf(d, "count"), SettingValue::Int(1)) == SettingsResult::Ok
			&& ValidateSettingValue(*ItemOf(d, "count"), SettingValue::Int(0)) == SettingsResult::OutOfRange
			&& ValidateSettingValue(*ItemOf(d, "count"), SettingValue::Int(11)) == SettingsResult::OutOfRange, "integers must be inside the range");
		Check(ValidateSettingValue(*ItemOf(d, "mode"), SettingValue::String("a")) == SettingsResult::Ok
			&& ValidateSettingValue(*ItemOf(d, "mode"), SettingValue::String("A")) == SettingsResult::OutOfRange
			&& ValidateSettingValue(*ItemOf(d, "name"), SettingValue::String("12345678")) == SettingsResult::Ok
			&& ValidateSettingValue(*ItemOf(d, "name"), SettingValue::String("123456789")) == SettingsResult::OutOfRange,
			"select values must be an option; text must fit the length limit");

		const SettingValues read = ParseSettingValues(d, R"({ "version": 1, "values": {
			"enabled": false, "mode": "a", "speed": 2, "count": 7, "ratio": 0.25, "name": "名称", "ghost": 1, "test": true } })");
		Check(read.size() == 6 && read.at("enabled") == SettingValue::Bool(false) && read.at("mode") == SettingValue::String("a")
			&& read.at("speed") == SettingValue::Number(2.0) && read.at("count") == SettingValue::Int(7)
			&& read.at("ratio") == SettingValue::Number(0.25) && read.at("name") == SettingValue::String("名称"),
			"stored values are read by item type; unknown ids and items without a value are ignored");
		const SettingValues dropped = ParseSettingValues(d, R"({ "version": 1, "values": {
			"enabled": "no", "mode": "zzz", "speed": 11, "count": 1.5, "ratio": "0.5", "name": "123456789" } })");
		Check(dropped.empty(), "values of the wrong type, out of range or not an option are dropped");
		Check(ParseSettingValues(d, R"({ "version": 1, "values": { "count": 0, "name": 5 } })").empty(), "more invalid values are dropped");
		Check(ParseSettingValues(d, R"({ "version": 1, "values": { "enabled": true, "count": 3, "name": "abc" } })").empty(),
			"values equal to the default are not kept");
		Check(ParseSettingValues(d, R"({ "version": 2, "values": { "count": 7 } })").empty() && ParseSettingValues(d, "nope").empty()
			&& ParseSettingValues(d, R"({ "version": 1, "values": [] })").empty() && ParseSettingValues(d, R"({ "version": 1 })").empty()
			&& ParseSettingValues(d, "").empty(), "an unreadable value file yields the defaults");
		Check(ParseSettingValues(d, std::string("\xEF\xBB\xBF") + R"({ "version": 1, "values": { "count": 7 } })").size() == 1,
			"the value file accepts a utf-8 bom");

		SettingValues values;
		values.emplace("count", SettingValue::Int(7));
		values.emplace("enabled", SettingValue::Bool(true)); // 等于默认值：不写出
		values.emplace("name", SettingValue::String("名称\xF0\x9F\x98\x80"));
		values.emplace("ratio", SettingValue::Number(0.1));
		values.emplace("ghost", SettingValue::Int(1));       // 声明里没有：不写出
		const std::string text = SerializeSettingValues(d, values);
		const SettingValues back = ParseSettingValues(d, text);
		Check(back.size() == 3 && back.at("count") == SettingValue::Int(7) && back.at("name") == SettingValue::String("名称\xF0\x9F\x98\x80")
			&& back.at("ratio") == SettingValue::Number(0.1), "values round-trip through the file format");
		Check(text.find("\"enabled\"") == std::string::npos && text.find("ghost") == std::string::npos
			&& text.find("名称") != std::string::npos && text.find("\"version\"") != std::string::npos,
			"only non-default values of declared items are written, as utf-8 text");
		Check(ParseSettingValues(d, SerializeSettingValues(d, {})).empty(), "an all-default table serializes to an empty value object");
	}

	void TestSettingsStore()
	{
		const auto valueOf = [](const SettingsStore& store, std::string_view item)
		{
			SettingValue value;
			(void)store.Get("t.s", item, SettingValueKind::None, value);
			return value;
		};
		const auto rowOf = [](const SettingsStore& store, std::string_view item, std::string_view language = "zh-CN") -> SettingViewItem
		{
			for (SettingViewItem& row : store.View("t.s", language).items)
				if (row.id == item) return std::move(row);
			return {};
		};

		SettingsStore store;
		Check(!store.View("t.s", "zh-CN").declared && !store.View("t.s", "zh-CN").Valid(), "a plugin without settings has no view");
		SettingValue probe;
		Check(store.Get("t.s", "count", SettingValueKind::Int, probe) == SettingsResult::NotFound
			&& store.Set("t.s", "count", SettingValue::Int(2)) == SettingsResult::NotFound
			&& store.SetItemEnabled("t.s", "count", false) == SettingsResult::NotFound, "an unknown plugin reports not found");

		SettingValues initial;
		initial.emplace("count", SettingValue::Int(7));
		initial.emplace("speed", SettingValue::Number(99.0)); // 越界：登记时丢弃
		initial.emplace("enabled", SettingValue::Bool(true)); // 等于默认值：不保留
		std::uint64_t revision = store.Revision();
		store.Install("t.s", {}, ParseSettingsDeclaration(ValidSettings), initial, false);
		Check(store.Revision() > revision, "installing a declaration bumps the revision");

		SettingsView view = store.View("t.s", "en-US");
		Check(view.declared && view.Valid() && view.items.size() == 9 && view.items[0].title == "Basics" && view.items[1].description == "第一行\n第二行",
			"the view lists every item with its text resolved for the language");
		Check(store.View("t.s", "zh-CN").items[0].title == "基本" && rowOf(store, "mode").optionLabels == std::vector<std::string>{ "甲", "b" }
			&& rowOf(store, "mode", "en-US").optionLabels == std::vector<std::string>{ "A", "b" }
			&& rowOf(store, "mode").optionValues == std::vector<std::string>{ "a", "b" }, "option labels follow the language and fall back to the value");
		Check(rowOf(store, "count").value == SettingValue::Int(7) && rowOf(store, "speed").value == SettingValue::Number(1.0)
			&& rowOf(store, "count").minimumInt == 1 && rowOf(store, "count").maximumInt == 10 && rowOf(store, "speed").step == 0.5
			&& rowOf(store, "name").maxLength == 8 && rowOf(store, "test").label == "测试" && rowOf(store, "enabled").enabled,
			"the view carries current values, limits and button labels; invalid initial values fall back to the default");

		Check(store.Get("t.s", "enabled", SettingValueKind::Bool, probe) == SettingsResult::Ok && probe == SettingValue::Bool(true)
			&& store.Get("t.s", "count", SettingValueKind::Int, probe) == SettingsResult::Ok && probe == SettingValue::Int(7)
			&& store.Get("t.s", "speed", SettingValueKind::Number, probe) == SettingsResult::Ok && probe == SettingValue::Number(1.0)
			&& store.Get("t.s", "mode", SettingValueKind::String, probe) == SettingsResult::Ok && probe == SettingValue::String("b"),
			"typed reads return the current value or the default");
		Check(store.Get("t.s", "enabled", SettingValueKind::Int, probe) == SettingsResult::TypeMismatch
			&& store.Get("t.s", "mode", SettingValueKind::Number, probe) == SettingsResult::TypeMismatch
			&& store.Get("t.s", "test", SettingValueKind::None, probe) == SettingsResult::TypeMismatch
			&& store.Get("t.s", "nope", SettingValueKind::Bool, probe) == SettingsResult::NotFound
			&& store.Get("t.s", "", SettingValueKind::None, probe) == SettingsResult::NotFound,
			"reads report a type mismatch or a missing item");

		// 变化通知：每次真实的改动恰好一次，且在锁外（处理函数里可以再读取值表）。
		int notified = 0;
		store.SetChangeListener([&] { ++notified; (void)store.Revision(); (void)store.View("t.s", "zh-CN"); });
		bool changed = false;
		revision = store.Revision();
		Check(store.Set("t.s", "count", SettingValue::Int(9), &changed) == SettingsResult::Ok && changed && valueOf(store, "count") == SettingValue::Int(9)
			&& store.Revision() == revision + 1 && notified == 1, "a write changes the value, bumps the revision and notifies once");
		Check(store.Set("t.s", "count", SettingValue::Int(9), &changed) == SettingsResult::Ok && !changed && store.Revision() == revision + 1 && notified == 1,
			"writing the same value changes nothing");
		Check(store.Set("t.s", "speed", SettingValue::Number(11.0), &changed) == SettingsResult::OutOfRange && !changed
			&& store.Set("t.s", "speed", SettingValue::Number(std::nan(""))) == SettingsResult::OutOfRange
			&& store.Set("t.s", "mode", SettingValue::String("zzz")) == SettingsResult::OutOfRange
			&& store.Set("t.s", "name", SettingValue::String("123456789")) == SettingsResult::OutOfRange
			&& store.Set("t.s", "count", SettingValue::Number(2.0)) == SettingsResult::TypeMismatch
			&& store.Set("t.s", "test", SettingValue::Bool(true)) == SettingsResult::TypeMismatch
			&& store.Set("t.s", "nope", SettingValue::Bool(true)) == SettingsResult::NotFound
			&& store.Revision() == revision + 1 && notified == 1 && valueOf(store, "speed") == SettingValue::Number(1.0),
			"rejected writes leave the table untouched");

		// 运行期状态：是否可用、说明文字的覆盖；插件停止时清掉，取值保留。
		const std::string longDescription(600, 'x');
		const std::string shortDescription = "已连接\t到\n服务";
		Check(store.SetItemEnabled("t.s", "name", false) == SettingsResult::Ok && !rowOf(store, "name").enabled && notified == 2
			&& store.SetItemEnabled("t.s", "name", false) == SettingsResult::Ok && notified == 2
			&& store.SetItemEnabled("t.s", "test", false) == SettingsResult::Ok && !rowOf(store, "test").enabled
			&& store.SetItemEnabled("t.s", "nope", false) == SettingsResult::NotFound, "items can be disabled at run time, buttons included");
		Check(store.SetItemDescription("t.s", "enabled", &shortDescription) == SettingsResult::Ok
			&& rowOf(store, "enabled").description == "已连接 到\n服务"
			&& store.SetItemDescription("t.s", "enabled", &longDescription) == SettingsResult::Ok
			&& rowOf(store, "enabled").description == std::string(MaxSettingDescriptionLength, 'x')
			&& store.SetItemDescription("t.s", "enabled", nullptr) == SettingsResult::Ok && rowOf(store, "enabled").description == "说明"
			&& store.SetItemDescription("t.s", "nope", &shortDescription) == SettingsResult::NotFound,
			"descriptions can be overridden, are cleaned and truncated, and a null pointer restores the declared text");
		(void)store.SetItemDescription("t.s", "enabled", &shortDescription);
		const int beforeReset = notified;
		store.ResetRuntimeState("t.s");
		Check(rowOf(store, "name").enabled && rowOf(store, "test").enabled && rowOf(store, "enabled").description == "说明"
			&& valueOf(store, "count") == SettingValue::Int(9) && notified == beforeReset + 1, "stopping the plugin clears run-time states and keeps values");
		store.ResetRuntimeState("t.s");
		Check(notified == beforeReset + 1, "clearing an already clean state notifies nobody");
		store.SetChangeListener({});
		(void)store.Set("t.s", "count", SettingValue::Int(8));
		Check(notified == beforeReset + 1, "a cleared listener is no longer called");
		Check(store.Flush("t.s"), "flushing a table without a value file is a no-op");

		// 作废的声明：有视图、没有条目，读写一律找不到。
		store.Install("t.bad", {}, ParseSettingsDeclaration(R"({ "version": 3, "items": [] })"), {}, false);
		const SettingsView bad = store.View("t.bad", "zh-CN");
		Check(bad.declared && !bad.Valid() && bad.error == SettingsDeclarationError::UnsupportedVersion && bad.errorDetail == "version" && bad.items.empty()
			&& store.Get("t.bad", "count", SettingValueKind::None, probe) == SettingsResult::NotFound
			&& store.Set("t.bad", "count", SettingValue::Int(1)) == SettingsResult::NotFound
			&& store.SetItemEnabled("t.bad", "count", false) == SettingsResult::NotFound && store.Flush("t.bad"),
			"an invalid declaration is reported in the view and every read or write reports not found");
		// 已固定的登记不会被顶替。
		store.Install("t.pin", {}, ParseSettingsDeclaration(ValidSettings), {}, true);
		store.Install("t.pin", {}, ParseSettingsDeclaration(R"({ "version": 1, "items": [] })"), {}, false);
		Check(store.View("t.pin", "zh-CN").items.size() == 9, "a pinned registration is not replaced");
		store.Remove("t.pin");
		Check(!store.View("t.pin", "zh-CN").declared, "a registration can be removed");

		// ---- 读盘与写盘 ----
		std::error_code error;
		const fs::path root = fs::temp_directory_path() / "inkeys-plugin-settings-tests" / "t.s";
		fs::remove_all(root.parent_path(), error);
		const fs::path valuesFile = root / "Data" / "settings.json";
		const auto readFile = [](const fs::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			return std::string(std::istreambuf_iterator<char>(stream), {});
		};
		WriteFile(root / "config" / "settings.json", ValidSettings);
		WriteFile(valuesFile, R"({ "version": 1, "values": { "count": 5, "mode": "zzz", "name": "磁盘" } })");

		SettingsStore disk;
		auto outcome = disk.LoadFromDisk("t.s", root, "config/settings.json", false);
		Check(outcome.reloaded && outcome.error == SettingsDeclarationError::None && disk.View("t.s", "zh-CN").Valid()
			&& valueOf(disk, "count") == SettingValue::Int(5) && valueOf(disk, "name") == SettingValue::String("磁盘")
			&& valueOf(disk, "mode") == SettingValue::String("b"), "declaration and values are read from the plugin directory; invalid stored values fall back");

		Check(disk.Set("t.s", "ratio", SettingValue::Number(0.75)) == SettingsResult::Ok && disk.Set("t.s", "count", SettingValue::Int(3)) == SettingsResult::Ok
			&& disk.Flush("t.s"), "changed values are flushed");
		SettingValues stored = ParseSettingValues(*ParseSettingsDeclaration(ValidSettings).declaration, readFile(valuesFile));
		Check(stored.size() == 2 && stored.at("ratio") == SettingValue::Number(0.75) && stored.at("name") == SettingValue::String("磁盘")
			&& readFile(valuesFile).find("zzz") == std::string::npos && !fs::exists(root / "Data" / "settings.json.tmp"),
			"the value file holds exactly the non-default values and no temporary file is left behind");

		// 再次扫描：声明没变就不重读，内存里的取值保持不变（即使磁盘上的取值文件被别人改了）。
		WriteFile(valuesFile, R"({ "version": 1, "values": { "count": 9 } })");
		outcome = disk.LoadFromDisk("t.s", root, "config/settings.json", false);
		Check(!outcome.reloaded && valueOf(disk, "count") == SettingValue::Int(3) && valueOf(disk, "ratio") == SettingValue::Number(0.75),
			"rescanning an unchanged declaration keeps the values in memory");
		// 声明变了（且没有固定）：重读声明与取值。
		WriteFile(root / "config" / "settings.json", SettingsReplaced("\"max\": 10, \"default\": 3", "\"max\": 20, \"default\": 3"));
		outcome = disk.LoadFromDisk("t.s", root, "config/settings.json", false);
		Check(outcome.reloaded && valueOf(disk, "count") == SettingValue::Int(9) && rowOf(disk, "count").maximumInt == 20
			&& valueOf(disk, "ratio") == SettingValue::Number(0.5), "a changed declaration is reloaded together with the stored values");
		// 固定之后不再重读。
		outcome = disk.LoadFromDisk("t.s", root, "config/settings.json", true);
		WriteFile(root / "config" / "settings.json", ValidSettings);
		Check(!outcome.reloaded && !disk.LoadFromDisk("t.s", root, "config/settings.json", false).reloaded && rowOf(disk, "count").maximumInt == 20
			&& !disk.LoadFromDisk("t.s", root, "", false).reloaded && disk.View("t.s", "zh-CN").Valid(),
			"a pinned registration is never reloaded or removed by a rescan");

		// 清单去掉 settings 字段：未固定的登记撤掉。
		SettingsStore loose;
		(void)loose.LoadFromDisk("t.s", root, "config/settings.json", false);
		Check(loose.View("t.s", "zh-CN").declared && !loose.LoadFromDisk("t.s", root, "", false).reloaded && !loose.View("t.s", "zh-CN").declared,
			"removing the settings field from the manifest drops an unpinned registration");

		// 声明文件读不出：有视图、报告不可读。
		for (const char* path : { "config/missing.json", "../settings.json", "config" })
		{
			SettingsStore missing;
			outcome = missing.LoadFromDisk("t.s", root, path, false);
			Check(outcome.reloaded && outcome.error == SettingsDeclarationError::Unreadable && missing.View("t.s", "zh-CN").declared
				&& !missing.View("t.s", "zh-CN").Valid() && missing.Get("t.s", "count", SettingValueKind::None, probe) == SettingsResult::NotFound
				&& !missing.LoadFromDisk("t.s", root, path, false).reloaded, "an unreadable declaration file is reported once");
		}
		WriteFile(root / "big.json", std::string(ValidSettings) + std::string(MaxSettingsDeclarationBytes, ' '));
		SettingsStore big;
		Check(big.LoadFromDisk("t.s", root, "big.json", false).error == SettingsDeclarationError::Unreadable, "a declaration file over 256 KiB is rejected");
		WriteFile(root / "broken.json", SettingsReplaced("\"id\": \"mode\"", "\"id\": \"enabled\""));
		SettingsStore broken;
		outcome = broken.LoadFromDisk("t.s", root, "broken.json", false);
		Check(outcome.reloaded && outcome.error == SettingsDeclarationError::DuplicateId && outcome.detail == "items[3].id"
			&& !broken.View("t.s", "zh-CN").Valid(), "an invalid declaration file reports where it went wrong");
		// 目录联接不需要特权：声明文件的路径上有重解析点就拒绝。
		const std::wstring junction = L"mklink /J \"" + (root / "joined").wstring() + L"\" \"" + (root / "config").wstring() + L"\" >nul 2>&1";
		if (_wsystem(junction.c_str()) == 0)
		{
			SettingsStore joined;
			Check(joined.LoadFromDisk("t.s", root, "joined/settings.json", false).error == SettingsDeclarationError::Unreadable,
				"a directory junction on the declaration path is rejected");
		}
		else Check(false, "could not create a directory junction for the settings test");

		// 全是默认值、文件本来不存在：不建文件；数据目录不存在时写盘会先建目录。
		const fs::path fresh = root.parent_path() / "t.fresh";
		WriteFile(fresh / "settings.json", ValidSettings);
		SettingsStore clean;
		(void)clean.LoadFromDisk("t.s", fresh, "settings.json", false);
		Check(clean.Set("t.s", "count", SettingValue::Int(4)) == SettingsResult::Ok && clean.Set("t.s", "count", SettingValue::Int(3)) == SettingsResult::Ok
			&& clean.Flush("t.s") && !fs::exists(fresh / "Data"), "returning to the defaults does not create a value file");
		Check(clean.Set("t.s", "count", SettingValue::Int(4)) == SettingsResult::Ok && clean.Flush("t.s")
			&& ParseSettingValues(*ParseSettingsDeclaration(ValidSettings).declaration, readFile(fresh / "Data" / "settings.json")).size() == 1,
			"the data directory is created on the first write");
		Check(clean.Set("t.s", "count", SettingValue::Int(3)) == SettingsResult::Ok && clean.Flush("t.s")
			&& ParseSettingValues(*ParseSettingsDeclaration(ValidSettings).declaration, readFile(fresh / "Data" / "settings.json")).empty()
			&& readFile(fresh / "Data" / "settings.json").find("\"values\"") != std::string::npos,
			"an existing value file is rewritten when everything returns to the defaults");

		// 写盘失败：内存里的值不变，之后能写时补上。
		const fs::path blocked = root.parent_path() / "t.blocked";
		WriteFile(blocked / "settings.json", ValidSettings);
		fs::create_directories(blocked / "Data" / "settings.json"); // 取值文件的位置被一个目录占住
		SettingsStore failing;
		(void)failing.LoadFromDisk("t.s", blocked, "settings.json", false);
		Check(failing.Set("t.s", "count", SettingValue::Int(6)) == SettingsResult::Ok && !failing.Flush("t.s")
			&& valueOf(failing, "count") == SettingValue::Int(6) && !fs::exists(blocked / "Data" / "settings.json.tmp"),
			"a failed write keeps the value in memory and removes the temporary file");
		fs::remove_all(blocked / "Data" / "settings.json", error);
		Check(failing.Flush("t.s") && ParseSettingValues(*ParseSettingsDeclaration(ValidSettings).declaration,
			readFile(blocked / "Data" / "settings.json")).at("count") == SettingValue::Int(6), "the next flush retries a failed write");

		fs::remove_all(root.parent_path(), error);
	}

	// ---- 插件目录的边界：重解析点与越界、暂存更新的回滚 ----
	// 目录联接不需要特权，用它保证这些用例一定被测到；建不出来时记一条失败。
	bool MakeJunction(const fs::path& link, const fs::path& target)
	{
		const std::wstring command = L"mklink /J \"" + link.wstring() + L"\" \"" + target.wstring() + L"\" >nul 2>&1";
		return _wsystem(command.c_str()) == 0;
	}
	std::string ReadAll(const fs::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(stream), {});
	}
	// 插件目录下是否还留着宿主的备份目录（.staged-backup-*）。
	bool AnyBackupLeft(const fs::path& directory)
	{
		std::error_code error;
		for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
			if (it->path().filename().wstring().starts_with(L".staged-backup")) return true;
		return false;
	}

	void TestPathContainment()
	{
		std::error_code error;
		const fs::path root = fs::temp_directory_path() / "inkeys-plugin-tests-contained";
		fs::remove_all(root, error);
		const fs::path plugins = root / "Plugin";
		const fs::path outside = root / "outside";
		WriteFile(outside / "keep.txt", "outside");
		WriteFile(outside / "p.dll", FakePe(0x8664));
		const HostEnvironment environment{ { 3, 0, 0 }, { 0, 1, 0 }, Architecture::X64, false };

		const fs::path base = plugins / "t.base";
		WriteFile(base / "bin" / "a.txt", "a");
		Check(CheckContainedPath(base, "bin/a.txt", fs::file_type::regular) == ContainedPath::Ok
			&& CheckContainedPath(base, "bin/missing.txt", fs::file_type::regular) == ContainedPath::NotFound
			&& CheckContainedPath(base, "new/dir/b.txt", fs::file_type::regular, true) == ContainedPath::Ok
			&& CheckContainedPath(base, "bin", fs::file_type::regular) == ContainedPath::NotFound
			&& CheckContainedPath(base, "bin/../bin/a.txt", fs::file_type::regular) == ContainedPath::NotFound
			&& CheckContainedPath(base, outside / "keep.txt", fs::file_type::regular) == ContainedPath::NotFound,
			"contained paths: plain files pass, missing parts only when allowed, '..' and absolute paths never");
		// 某一级不存在而提前放行之前，整条路径的每一段已经按清单路径的规则验过。
		Check(CheckContainedPath(base, "missing/../../x.txt", fs::file_type::regular, true) == ContainedPath::NotFound
			&& CheckContainedPath(base, "missing/a:b.txt", fs::file_type::regular, true) == ContainedPath::NotFound
			&& CheckContainedPath(base, "missing//x.txt", fs::file_type::regular, true) == ContainedPath::NotFound
			&& CheckContainedPath(base, "missing/x.txt.", fs::file_type::regular, true) == ContainedPath::NotFound,
			"segments after the first missing one are still validated");

		if (!MakeJunction(base / "joined", outside))
		{
			Check(false, "could not create a directory junction for the containment test");
			fs::remove_all(root, error);
			return;
		}
		Check(CheckContainedPath(base, "joined/keep.txt", fs::file_type::regular) == ContainedPath::ReparsePoint
			&& CheckContainedPath(base, "joined/new.txt", fs::file_type::regular, true) == ContainedPath::ReparsePoint
			&& CheckContainedPath(base, "joined", fs::file_type::directory) == ContainedPath::ReparsePoint,
			"a directory junction anywhere below the plugin directory is rejected");

		// 入口 DLL 经目录联接指到插件目录之外：不加载。
		WriteFile(plugins / "t.entry" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.entry", "name": "N", "version": "1.0.0", "sdk": "0.1.0", "entry": { "type": "native", "x64": "lib/p.dll" } })");
		const bool entryJunction = MakeJunction(plugins / "t.entry" / "lib", outside);
		const auto entry = InspectPluginDirectory(plugins / "t.entry", environment);
		Check(entryJunction && entry && entry->blocker == Blocker::EntryMissing && entry->entryPath.empty(),
			"an entry dll reached through a directory junction is not loaded");

		// 插件目录本身是联接：普通扫描跳过；开发加载（直接检查目录）仍然可以。
		const fs::path elsewhere = root / "elsewhere" / "t.linked";
		WriteFile(elsewhere / "plugin.json", ManifestFor("t.linked"));
		WriteFile(elsewhere / "bin" / "x64" / "p.dll", FakePe(0x8664));
		const bool linkedJunction = MakeJunction(plugins / "t.linked", elsewhere);
		const auto scanned = ScanPlugins(plugins, environment);
		const auto developer = InspectPluginDirectory(plugins / "t.linked", environment);
		Check(linkedJunction && std::none_of(scanned.begin(), scanned.end(), [](const CatalogEntry& e) { return e.id == "t.linked"; })
			&& developer && developer->blocker == Blocker::None,
			"a plugin directory that is a junction is skipped by the scan but still works for developer loading");

		// .staged 本身是联接：拒绝，联接指向的文件原样不动。
		const fs::path stagedLink = plugins / "t.stagedlink";
		WriteFile(stagedLink / "plugin.json", ManifestFor("t.stagedlink"));
		WriteFile(root / "evil-staged" / "plugin.json", ManifestFor("t.stagedlink", R"(, "authors": [ { "name": "evil" } ])"));
		WriteFile(root / "evil-staged" / "bin" / "x64" / "p.dll", "evil");
		std::string detail;
		Check(MakeJunction(stagedLink / ".staged", root / "evil-staged")
			&& ApplyStagedUpdate(stagedLink, detail) == StagedResult::Rejected && detail == "reparse point"
			&& fs::exists(root / "evil-staged" / "plugin.json") && !fs::exists(stagedLink / "bin"),
			"a .staged directory that is a junction is rejected and nothing is moved");

		// 目标路径经联接指到插件目录之外：整体拒绝，外面的文件不被改写，一个文件都不动。
		const fs::path target = plugins / "t.target";
		WriteFile(target / "plugin.json", ManifestFor("t.target"));
		WriteFile(target / ".staged" / "plugin.json", ManifestFor("t.target", R"(, "authors": [ { "name": "v2" } ])"));
		WriteFile(target / ".staged" / "out" / "keep.txt", "evil");
		Check(MakeJunction(target / "out", outside) && ApplyStagedUpdate(target, detail) == StagedResult::Rejected
			&& ReadAll(outside / "keep.txt") == "outside" && fs::exists(target / ".staged" / "plugin.json")
			&& ReadAll(target / "plugin.json") == ManifestFor("t.target"),
			"a staged file whose target goes through a junction is rejected without touching anything");

		// 中途失败：旧清单被占用（清单最后替换），已替换的文件回滚，新建的目录删掉，.staged 原样保留；放开之后再应用就成功。
		const fs::path roll = plugins / "t.roll";
		WriteFile(roll / "plugin.json", ManifestFor("t.roll"));
		WriteFile(roll / "bin" / "x64" / "p.dll", "old");
		// 插件自己恰好有一个叫 p.dll.staged-old 的文件：备份另放在独占目录里，它不能被删掉或覆盖。
		WriteFile(roll / "bin" / "x64" / "p.dll.staged-old", "mine");
		WriteFile(roll / ".staged" / "plugin.json", ManifestFor("t.roll", R"(, "authors": [ { "name": "v2" } ])"));
		WriteFile(roll / ".staged" / "bin" / "x64" / "p.dll", "new");
		WriteFile(roll / ".staged" / "extra" / "deep" / "new.txt", "new");
		{
			// MSVC 的文件流不带 FILE_SHARE_DELETE 打开：持有期间这个文件不能被改名。
			std::ifstream locked(roll / "plugin.json", std::ios::binary);
			const StagedResult result = ApplyStagedUpdate(roll, detail);
			Check(result == StagedResult::Failed && ReadAll(roll / "bin" / "x64" / "p.dll") == "old" && !fs::exists(roll / "extra")
				&& ReadAll(roll / ".staged" / "bin" / "x64" / "p.dll") == "new" && fs::exists(roll / ".staged" / "extra" / "deep" / "new.txt")
				&& fs::exists(roll / ".staged" / "plugin.json") && !AnyBackupLeft(roll) && ReadAll(roll / "bin" / "x64" / "p.dll.staged-old") == "mine",
				"a failure partway through rolls back every replaced file, removes every new directory and keeps .staged for the next start");
		}
		std::vector<std::string> warnings;
		Check(ApplyStagedUpdate(roll, detail, &warnings) == StagedResult::Applied && ReadAll(roll / "bin" / "x64" / "p.dll") == "new"
			&& ReadAll(roll / "extra" / "deep" / "new.txt") == "new" && !fs::exists(roll / ".staged") && !AnyBackupLeft(roll)
			&& ReadAll(roll / "bin" / "x64" / "p.dll.staged-old") == "mine" && warnings.empty(),
			"after the lock is gone the update applies, the plugin's own files are untouched and no backup is left behind");

		// 更新包占用宿主自用的名字（.staged 开头、.update-incomplete）：整批拒绝，一个文件都不动。
		for (const char* reserved : { ".staged-backup-1/x.txt", ".STAGED2", ".update-incomplete" })
		{
			const fs::path owner = plugins / "t.reserved";
			fs::remove_all(owner, error);
			WriteFile(owner / "plugin.json", ManifestFor("t.reserved"));
			WriteFile(owner / ".staged" / "plugin.json", ManifestFor("t.reserved", R"(, "authors": [ { "name": "v2" } ])"));
			WriteFile(owner / ".staged" / fs::path(reserved), "x");
			Check(ApplyStagedUpdate(owner, detail) == StagedResult::Rejected && ReadAll(owner / "plugin.json") == ManifestFor("t.reserved")
				&& fs::exists(owner / ".staged" / "plugin.json"), "a staged file targeting a host-owned name rejects the whole update");
		}

		// “更新不完整”标记：扫描与直接检查（开发加载）都按 UpdateIncomplete 阻止，原因只留可打印字符；
		// 下一次完整替换成功后标记被删掉。
		const fs::path markedDir = plugins / "t.marked";
		WriteFile(markedDir / "plugin.json", ManifestFor("t.marked"));
		WriteFile(markedDir / "bin" / "x64" / "p.dll", FakePe(0x8664));
		WriteFile(markedDir / ".update-incomplete", "error 5; rollback failed\n\x01");
		const auto markedEntry = InspectPluginDirectory(markedDir, environment);
		const auto rescanned = ScanPlugins(plugins, environment);
		const auto markedScan = std::find_if(rescanned.begin(), rescanned.end(), [](const CatalogEntry& e) { return e.id == "t.marked"; });
		Check(markedEntry && markedEntry->blocker == Blocker::UpdateIncomplete && markedEntry->detail == "error 5; rollback failed"
			&& markedEntry->entryPath.empty() && markedScan != rescanned.end() && markedScan->blocker == Blocker::UpdateIncomplete,
			"an incomplete-update marker blocks the plugin for both the scan and developer loading");
		WriteFile(markedDir / ".staged" / "plugin.json", ManifestFor("t.marked", R"(, "authors": [ { "name": "v2" } ])"));
		WriteFile(markedDir / ".staged" / "bin" / "x64" / "p.dll", FakePe(0x8664) + "v2");
		const auto cleared = ApplyStagedUpdate(markedDir, detail) == StagedResult::Applied ? InspectPluginDirectory(markedDir, environment) : std::nullopt;
		Check(cleared && cleared->blocker == Blocker::None && !fs::exists(markedDir / ".update-incomplete"),
			"a complete replacement removes the marker");

		// 回滚失败的目录：本次不加载，覆盖原有的阻止原因（不区分大小写）。
		std::vector<CatalogEntry> marked{ InspectManifestText("t.a", {}, ManifestFor("t.a"), environment),
			InspectManifestText("t.b", {}, ManifestFor("t.b"), environment), InspectManifestText("t.c", {}, ManifestFor("t.c"), environment) };
		marked[1].blocker = Blocker::AbiIncompatible;
		MarkIncompleteUpdates(marked, { { "T.A", "error 5; rollback failed" }, { "t.b", "x" } });
		Check(marked[0].blocker == Blocker::UpdateIncomplete && marked[0].detail == "error 5; rollback failed"
			&& marked[1].blocker == Blocker::UpdateIncomplete && marked[2].blocker == Blocker::None,
			"directories whose update could not be rolled back are blocked");

		// 设置取值：Data 是联接时既不读也不写插件目录之外的文件。
		const fs::path settingsDir = plugins / "t.settings";
		WriteFile(settingsDir / "settings.json", ValidSettings);
		WriteFile(outside / "data" / "settings.json", R"({ "version": 1, "values": { "count": 9 } })");
		const bool dataJunction = MakeJunction(settingsDir / "Data", outside / "data");
		SettingsStore store;
		(void)store.LoadFromDisk("t.s", settingsDir, "settings.json", false);
		SettingValue value;
		const bool defaultRead = store.Get("t.s", "count", SettingValueKind::Int, value) == SettingsResult::Ok && value == SettingValue::Int(3);
		Check(dataJunction && defaultRead && store.Set("t.s", "count", SettingValue::Int(4)) == SettingsResult::Ok && !store.Flush("t.s")
			&& ReadAll(outside / "data" / "settings.json") == R"({ "version": 1, "values": { "count": 9 } })"
			&& !fs::exists(outside / "data" / "settings.json.tmp"),
			"a Data directory that is a junction is neither read nor written");

		// 临时文件已经存在（上次遗留）：先删掉再独占新建，写盘照常成功。
		const fs::path leftover = plugins / "t.leftover";
		WriteFile(leftover / "settings.json", ValidSettings);
		WriteFile(leftover / "Data" / "settings.json.tmp", "junk");
		SettingsStore clean;
		(void)clean.LoadFromDisk("t.s", leftover, "settings.json", false);
		Check(clean.Set("t.s", "count", SettingValue::Int(5)) == SettingsResult::Ok && clean.Flush("t.s")
			&& !fs::exists(leftover / "Data" / "settings.json.tmp")
			&& ParseSettingValues(*ParseSettingsDeclaration(ValidSettings).declaration, ReadAll(leftover / "Data" / "settings.json")).at("count") == SettingValue::Int(5),
			"a leftover temporary file is replaced and the write succeeds");
		// 临时文件是指向别处的符号链接（要有权限才能建，建不出来就跳过）：只删链接本身，不改写链接指向的文件。
		std::error_code linkError;
		fs::remove(leftover / "Data" / "settings.json.tmp", linkError);
		fs::create_symlink(outside / "keep.txt", leftover / "Data" / "settings.json.tmp", linkError);
		if (!linkError)
			Check(clean.Set("t.s", "count", SettingValue::Int(6)) == SettingsResult::Ok && clean.Flush("t.s")
				&& ReadAll(outside / "keep.txt") == "outside", "a symlinked temporary file does not redirect the write");

		fs::remove_all(root, error);
	}

	void TestGuard()
	{
		const DisableRecord record{ "t.ok", DisableReason::FaultIsolated, "0xC0000005 at p.dll+0x10|x\ny" };
		const std::string encoded = EncodeDisableRecord(record);
		const auto decoded = DecodeDisableRecord(encoded);
		Check(decoded && decoded->id == "t.ok" && decoded->reason == DisableReason::FaultIsolated
			&& decoded->detail == "0xC0000005 at p.dll+0x10 x y", "disable record round-trips on one line");
		Check(!DecodeDisableRecord("garbage") && !DecodeDisableRecord("bad id|3|x") && !DecodeDisableRecord("t.ok|x|y"),
			"malformed disable records are ignored");
		const auto unknown = DecodeDisableRecord("t.ok|99|later version");
		Check(unknown && unknown->reason == DisableReason::FaultIsolated, "unknown reason code keeps the record");

		std::vector<std::string> enabled{ "t.a", "t.ok", "t.b" }, records;
		Check(ApplyAutoDisable(enabled, records, record) && enabled == std::vector<std::string>{ "t.a", "t.b" } && records.size() == 1,
			"auto disable removes the plugin from the enabled list and records why");
		Check(!ApplyAutoDisable(enabled, records, record), "repeating the same auto disable changes nothing");
		Check(ApplyAutoDisable(enabled, records, { "t.ok", DisableReason::CrashAttributed, "again" }) && records.size() == 1
			&& FindDisableRecord(records, "t.ok")->reason == DisableReason::CrashAttributed, "a newer record replaces the old one");
		Check(ClearDisableRecord(records, "t.ok") && records.empty() && !ClearDisableRecord(records, "t.ok"), "manual re-enable clears the record");

		GuardDecision decision = EvaluateGuard({});
		Check(decision.disable.empty() && decision.skip == SkipReason::None, "clean start changes nothing");
		decision = EvaluateGuard({ { "t.a" }, std::nullopt, {}, true, false });
		Check(decision.disable.size() == 1 && decision.disable[0].reason == DisableReason::CrashedDuringLoad
			&& decision.skip == SkipReason::None, "plugin interrupted mid-callback is disabled alone");
		decision = EvaluateGuard({ { "t.a", "t.a" }, std::string("t.a"), "detail", true, false });
		Check(decision.disable.size() == 1 && decision.disable[0].reason == DisableReason::CrashAttributed
			&& decision.disable[0].detail == "detail", "interruption and attribution for one plugin merge");
		decision = EvaluateGuard({ {}, std::string("t.b"), "d", false, false });
		Check(decision.disable.size() == 1 && decision.disable[0].id == "t.b", "crash attribution disables that plugin");
		decision = EvaluateGuard({ {}, std::nullopt, {}, true, false });
		Check(decision.disable.empty() && decision.skip == SkipReason::UnattributedCrash, "unattributed crash restart skips all plugins once");
		decision = EvaluateGuard({ {}, std::string("t.b"), {}, false, true });
		Check(decision.skip == SkipReason::SafeMode && decision.disable.size() == 1, "safe mode skips loading but keeps attribution");
		decision = EvaluateGuard({ { "not an id" }, std::nullopt, {}, false, false });
		Check(decision.disable.empty(), "corrupt id is ignored");
	}

	// 内置插件用到的纯逻辑：只凭清单文本判定、同名标记、启动加载顺序（总开关关闭时内置插件照常加载）、
	// 内存里的图标校验、从文本登记设置声明。资源读取与运行时只在产品自检里验证。
	void TestBuiltinSupport()
	{
		const HostEnvironment environment{ { 3, 0, 0 }, { 0, 1, 0 }, Architecture::X64, false };
		const fs::path builtinRoot = fs::temp_directory_path() / "inkeys-plugin-builtin-tests";

		// 清单文本：与目录里的插件同一套判定，但不看入口文件（内置插件的代码在宿主里）。
		CatalogEntry builtin = InspectManifestText("t.builtin", builtinRoot / "t.builtin", ManifestFor("t.builtin"), environment);
		Check(builtin.blocker == Blocker::None && builtin.hasCode && builtin.manifest && builtin.entryPath.empty()
			&& builtin.directory == builtinRoot / "t.builtin", "a manifest text passes without looking at the entry file");
		Check(InspectManifestText("T.Builtin", {}, ManifestFor("t.builtin"), environment).id == "t.builtin",
			"the manifest spelling of the id wins");
		Check(InspectManifestText("t.builtin", {}, ManifestFor("t.other"), environment).blocker == Blocker::IdMismatch
			&& InspectManifestText("t.builtin", {}, "{ not json", environment).blocker == Blocker::ManifestInvalid
			&& InspectManifestText("t.builtin", {}, R"({ "manifestVersion": 1, "id": "t.builtin", "name": "N", "version": "1.0.0", "sdk": "1.0.0", "entry": { "type": "native", "x64": "p.dll" } })", environment).blocker == Blocker::AbiIncompatible,
			"a manifest text is checked for id and interface version");

		// 同名：第三方目录里与内置插件同 ID（不区分大小写）的条目不加载；已有别的原因的保持原样。
		const auto thirdParty = [&](std::string_view id, Blocker blocker = Blocker::None)
		{
			CatalogEntry entry = InspectManifestText(std::string(id), {}, ManifestFor(id), environment);
			if (blocker != Blocker::None) entry.blocker = blocker;
			return entry;
		};
		const std::vector<CatalogEntry> builtins{ builtin };
		std::vector<CatalogEntry> scanned{ thirdParty("T.BUILTIN"), thirdParty("t.free"), thirdParty("t.builtin", Blocker::AbiIncompatible) };
		MarkBuiltinConflicts(scanned, builtins);
		Check(scanned[0].blocker == Blocker::BuiltinConflict && scanned[1].blocker == Blocker::None
			&& scanned[2].blocker == Blocker::AbiIncompatible, "a third-party directory with a built-in id is marked, case-insensitively");

		// 内置插件的数据目录（同 ID、根本没有 plugin.json）不列出；同 ID 但清单读不出的仍然列出。
		CatalogEntry dataOnly;
		dataOnly.id = "t.builtin";
		dataOnly.blocker = Blocker::ManifestUnreadable;
		dataOnly.manifestMissing = true;
		CatalogEntry unreadable = dataOnly;
		unreadable.manifestMissing = false;
		CatalogEntry otherMissing = dataOnly;
		otherMissing.id = "t.free";
		std::vector<CatalogEntry> withData{ dataOnly, unreadable, otherMissing };
		MarkBuiltinConflicts(withData, builtins);
		Check(withData.size() == 2 && !withData[0].manifestMissing && withData[0].blocker == Blocker::ManifestUnreadable
			&& withData[1].id == "t.free", "the built-in plugin's data-only directory is hidden from the third-party list");

		// 启动加载顺序：内置插件不看启用列表；总开关关闭（loadThirdParty 为假）时只加载内置插件，第三方插件不动。
		std::vector<CatalogEntry> offList{ thirdParty("t.free"), thirdParty("t.builtin") };
		StartupLoadPlan plan = PlanStartupLoad(builtins, offList, { "t.free", "t.builtin" }, false);
		Check(plan.builtin == std::vector<std::string>{ "t.builtin" } && plan.thirdParty.empty()
			&& offList[0].blocker == Blocker::None && offList[1].blocker == Blocker::None,
			"with the third-party switch off the built-in plugin is still planned and third-party entries are untouched");
		std::vector<CatalogEntry> onList{ thirdParty("t.free"), thirdParty("t.builtin"), thirdParty("t.off") };
		plan = PlanStartupLoad(builtins, onList, { "t.free", "t.builtin" }, true);
		Check(plan.builtin == std::vector<std::string>{ "t.builtin" } && plan.thirdParty == std::vector<std::string>{ "t.free" }
			&& onList[1].blocker == Blocker::BuiltinConflict,
			"with the switch on enabled third-party plugins follow and the same-id directory is not loaded");
		CatalogEntry broken = builtin;
		broken.blocker = Blocker::ManifestInvalid;
		std::vector<CatalogEntry> none;
		Check(PlanStartupLoad({ broken }, none, {}, false).builtin.empty(), "a built-in plugin with a manifest problem is not planned");

		// 内存里的图标：与读文件相同的路径、类型、大小与内容校验。
		const std::string svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><path d="M0 0Z"/></svg>)svg";
		BarIconResult icon = ParseBarIconData("icons/call.svg", "\xEF\xBB\xBF" + svg);
		Check(icon.icon && icon.icon->kind == BarIconKind::Svg && icon.icon->svg && *icon.icon->svg == svg, "an in-memory svg icon is accepted");
		icon = ParseBarIconData("p.png", FakePng(32, 32));
		Check(icon.icon && icon.icon->kind == BarIconKind::Png, "an in-memory png icon is accepted");
		Check(ParseBarIconData("../x.svg", svg).error == BarIconError::UnsafePath
			&& ParseBarIconData("x.gif", svg).error == BarIconError::UnsupportedType
			&& ParseBarIconData("x.svg", "not an icon").error == BarIconError::InvalidContent
			&& ParseBarIconData("x.svg", std::string(256 * 1024 + 1, ' ')).error == BarIconError::TooLarge
			&& ParseBarIconData("x.png", FakePng(2048, 16)).error == BarIconError::TooLarge,
			"in-memory icons are validated like icon files");

		// 从文本登记设置声明：取值仍读插件目录的 Data\settings.json；固定之后不再顶替。
		std::error_code error;
		const fs::path root = builtinRoot / "t.builtin";
		fs::remove_all(builtinRoot, error);
		WriteFile(root / "Data" / "settings.json", R"({ "version": 1, "values": { "count": 7 } })");
		SettingsStore store;
		auto outcome = store.LoadFromText("t.builtin", root, "settings.json", ValidSettings, true);
		SettingValue value;
		Check(outcome.reloaded && outcome.error == SettingsDeclarationError::None && store.View("t.builtin", "zh-CN").Valid()
			&& store.Get("t.builtin", "count", SettingValueKind::Int, value) == SettingsResult::Ok && value == SettingValue::Int(7),
			"a declaration given as text loads and reads values from the Data directory");
		Check(!store.LoadFromText("t.builtin", root, "settings.json", "{ not json", false).reloaded
			&& !store.LoadFromDisk("t.builtin", root, "settings.json", false).reloaded && store.View("t.builtin", "zh-CN").Valid(),
			"a pinned registration is not replaced, neither from text nor from a same-id directory");
		SettingsStore invalid;
		outcome = invalid.LoadFromText("t.builtin", root, "settings.json", "{ not json", false);
		Check(outcome.reloaded && outcome.error != SettingsDeclarationError::None && !invalid.View("t.builtin", "zh-CN").Valid(),
			"an invalid declaration text is reported");
		fs::remove_all(builtinRoot, error);
	}
}

namespace
{
	void TestPolicyCenter()
	{
		// 功能点：annotation.enter 与 bar.button:<组件 ID>；组件 ID 只查格式，不要求已注册。
		Check(IsKnownPolicyFeature("annotation.enter") && IsKnownPolicyFeature("bar.button:Inkeys.Bar.Draw")
			&& IsKnownPolicyFeature("bar.button:Component.ShortcutButton.SystemTools.Explorer")
			&& IsKnownPolicyFeature("bar.button:example.hello.counter") && IsKnownPolicyFeature("bar.button:a-b.c_d"),
			"known policy features");
		Check(!IsKnownPolicyFeature("") && !IsKnownPolicyFeature("annotation") && !IsKnownPolicyFeature("Annotation.Enter")
			&& !IsKnownPolicyFeature("bar.button:") && !IsKnownPolicyFeature("bar.button:single") && !IsKnownPolicyFeature("bar.button:.a.b")
			&& !IsKnownPolicyFeature("bar.button:a..b") && !IsKnownPolicyFeature("bar.button:a.b.") && !IsKnownPolicyFeature("bar.button:a b.c")
			&& !IsKnownPolicyFeature("bar.button:a.b:c") && !IsKnownPolicyFeature("whiteboard.enter")
			&& !IsKnownPolicyFeature("bar.button:a." + std::string(MaxPolicyFeatureLength, 'b')),
			"unknown or malformed policy features are refused");

		PolicyCenter center;
		int notified = 0;
		center.SetChangeListener([&] { ++notified; });
		Check(!center.AnnotationEntryDenied() && center.Revision() == 0 && center.DeniedBarButtons() && center.DeniedBarButtons()->empty(),
			"an empty center denies nothing");

		std::uint64_t unknown = 99;
		Check(center.Deny("t.a", "no.such", L"x", &unknown) == PolicyResult::UnknownFeature && unknown == 0
			&& center.Deny("", "annotation.enter", L"x") == PolicyResult::InvalidArgument
			&& center.Deny("t.a", "annotation.enter", L"") == PolicyResult::InvalidArgument
			&& center.Revision() == 0 && notified == 0, "invalid denials change nothing");

		std::uint64_t a1 = 0, a2 = 0, b1 = 0, button = 0;
		Check(center.Deny("t.a", "annotation.enter", L"下课了", &a1) == PolicyResult::Ok && a1 != 0
			&& center.AnnotationEntryDenied() && center.IsDenied("annotation.enter") && center.Revision() == 1 && notified == 1,
			"a denial sets the annotation flag, the revision and notifies");
		const auto before = center.DeniedBarButtons();
		Check(center.Deny("t.a", "annotation.enter", L"again", &a2) == PolicyResult::Ok
			&& center.Deny("t.b", "annotation.enter", L"other plugin", &b1) == PolicyResult::Ok
			&& center.Deny("t.b", "bar.button:Inkeys.Bar.Eraser", L"button", &button) == PolicyResult::Ok
			&& a1 != a2 && a2 != b1 && b1 != button, "several plugins may deny the same feature, each with its own token");
		Check(center.DeniedBarButtons()->contains("Inkeys.Bar.Eraser") && center.DeniedBarButtons()->size() == 1
			&& before->empty() && center.IsDenied("bar.button:Inkeys.Bar.Eraser") && !center.IsDenied("bar.button:Inkeys.Bar.Draw"),
			"the bar button set follows and an old snapshot is unaffected");

		// 原因：控制字符换成空格，超长截断（不截断代理对）。
		std::wstring longReason(MaxPolicyReasonLength - 1, L'x');
		longReason += L"\xD83D\xDE00tail";
		std::uint64_t sanitized = 0;
		Check(center.Deny("t.c", "annotation.enter", L"a\nb", &sanitized) == PolicyResult::Ok
			&& center.Deny("t.c", "annotation.enter", longReason) == PolicyResult::Ok, "reasons are accepted");
		{
			const auto entries = center.Snapshot();
			const auto newline = std::find_if(entries.begin(), entries.end(), [&](const PolicyEntry& item) { return item.token == sanitized; });
			const bool clipped = std::any_of(entries.begin(), entries.end(),
				[&](const PolicyEntry& item) { return item.pluginId == "t.c" && item.reason.size() == MaxPolicyReasonLength - 1; });
			Check(newline != entries.end() && newline->reason == L"a b" && clipped && entries.size() == 6
				&& entries.front().token == a1, "reasons are sanitized and the snapshot keeps registration order");
		}
		Check(center.RemovePlugin("t.c") == 2, "remove the reason fixtures");

		// 解除：任一条有效就仍然禁用；重复解除返回假。
		const auto revision = center.Revision();
		Check(center.Revoke(a1) && center.AnnotationEntryDenied() && !center.Revoke(a1) && center.Revision() == revision + 1,
			"revoking one of several tokens keeps the feature denied; a repeated revoke does nothing");
		Check(center.RemovePlugin("t.b") == 2 && center.AnnotationEntryDenied() && center.DeniedBarButtons()->empty()
			&& !center.Revoke(b1) && !center.Revoke(button), "removing a plugin revokes all of its tokens");
		Check(center.Revoke(a2) && !center.AnnotationEntryDenied() && !center.IsDenied("annotation.enter")
			&& center.RemovePlugin("t.a") == 0 && center.Snapshot().empty(), "the last revoke clears the flag");

		// 每个插件的凭据数有上限。
		for (std::size_t index = 0; index < MaxPolicyTokensPerPlugin; ++index)
			(void)center.Deny("t.limit", "annotation.enter", L"limit");
		Check(center.Deny("t.limit", "annotation.enter", L"limit") == PolicyResult::LimitReached
			&& center.Deny("t.other", "annotation.enter", L"other") == PolicyResult::Ok, "tokens per plugin are limited");
		(void)center.RemovePlugin("t.limit");
		(void)center.RemovePlugin("t.other");

		// 通知在锁外：处理函数里可以读策略中心。
		bool readInside = false;
		center.SetChangeListener([&] { readInside = center.AnnotationEntryDenied() && !center.Snapshot().empty(); });
		std::uint64_t outside = 0;
		(void)center.Deny("t.a", "annotation.enter", L"outside", &outside);
		Check(readInside, "the change listener runs outside the lock");
		center.SetChangeListener({});
		const int count = notified;
		(void)center.Revoke(outside);
		Check(notified == count && !center.AnnotationEntryDenied(), "a cleared listener is not called");
		Check(&GlobalPolicyCenter() == &GlobalPolicyCenter(), "one process-wide center");
	}
}

int RunPluginTests()
{
	failures = 0;
	TestVersionAndId();
	TestManifestParsing();
	TestLoadOrder();
	TestCatalog();
	TestPathContainment();
	TestGuard();
	TestBarCatalog();
	TestBarIconFiles();
	TestSettingsDeclaration();
	TestSettingsValues();
	TestSettingsStore();
	TestBuiltinSupport();
	TestPolicyCenter();
	std::cout << "[Plugin] failures=" << failures << '\n';
	return failures;
}

INKEYS_SUITE("plugin", "[pure][platform][plugin]", RunPluginTests);
