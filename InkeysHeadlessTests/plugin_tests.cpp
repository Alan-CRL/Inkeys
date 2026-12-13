#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;
import Inkeys.Plugin.Guard;

// 插件骨架的纯逻辑用例：清单、版本、ID、依赖顺序、目录表、暂存更新、故障守卫判定。
namespace
{
	using namespace Inkeys::Plugin;
	namespace fs = std::filesystem;

	int failures;
	void Check(bool ok, const char* message)
	{
		if (!ok) { ++failures; std::cerr << "[Plugin] " << message << '\n'; }
	}

	constexpr std::string_view ValidManifest = R"({
		"manifestVersion": 1, "id": "example.hello", "name": "Hello", "version": "1.2.3",
		"sdk": "0.1.0", "minHostVersion": "3.0.0", "author": "a", "icon": "icon.png",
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
		Check(IsValidPluginId("inkeysx.y") && !IsValidPluginId("con.x") && !IsValidPluginId("LPT1.x") && IsValidPluginId("console.x"),
			"reserved device names are rejected only as the first segment");
		Check(!IsValidPluginId("DesktopDrawpadBlocker"), "built-in feature directory is not a plugin id");

		Check(IsSafeRelativePath("bin/x64/a.dll") && IsSafeRelativePath("a.dll") && IsSafeRelativePath("bin\\x64\\a.dll"), "safe paths");
		Check(!IsSafeRelativePath("") && !IsSafeRelativePath("../a.dll") && !IsSafeRelativePath("bin/../../a.dll")
			&& !IsSafeRelativePath("/a.dll") && !IsSafeRelativePath("\\\\server\\a.dll") && !IsSafeRelativePath("C:\\a.dll")
			&& !IsSafeRelativePath("a.dll:stream") && !IsSafeRelativePath("bin//a.dll") && !IsSafeRelativePath("./a.dll")
			&& !IsSafeRelativePath("a.dll."), "unsafe paths are rejected");

		Check(CheckAbi({ 0, 1, 0 }, { 0, 1, 5 }) == AbiCompatibility::Compatible, "unfrozen abi: same minor is compatible");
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
				&& m.minHostVersion == Version{ 3, 0, 0 } && m.entryType == EntryType::Native, "manifest identity fields");
			Check(EntryPathFor(m, Architecture::X86) == "bin/x86/Hello.dll" && EntryPathFor(m, Architecture::Arm64) == "bin\\arm64\\Hello.dll",
				"entry path per architecture");
			Check(m.dependencies.size() == 2 && m.dependencies[0].required && m.dependencies[0].minimumVersion == Version{ 1, 0, 0 }
				&& !m.dependencies[1].required && !m.dependencies[1].minimumVersion, "dependencies parse");
			Check(m.capabilities.size() == 1 && m.capabilities[0] == "inkeys.cap.sample", "capabilities parse");
			Check(LocalizedTextFor(m, "en-us").name == "Hello EN" && LocalizedTextFor(m, "zh-CN").name == "Hello",
				"localized name falls back to top level");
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
		expect(Replaced("\"minHostVersion\": \"3.0.0\"", "\"minHostVersion\": \"3\""), ManifestError::InvalidVersion, "minHostVersion",
			"malformed min host version is rejected");
		expect(Replaced("\"type\": \"native\"", "\"type\": \"script\""), ManifestError::InvalidEntry, "entry.type", "unknown entry type is rejected");
		expect(Replaced("\"x64\": \"bin/x64/Hello.dll\"", "\"x64\": \"../outside.dll\""), ManifestError::InvalidEntry, "entry.x64",
			"entry escaping the plugin directory is rejected");
		expect(Replaced("\"win32\": \"bin/x86/Hello.dll\", \"x64\": \"bin/x64/Hello.dll\", \"arm64\": \"bin\\\\arm64\\\\Hello.dll\"", "\"other\": 1"),
			ManifestError::InvalidEntry, "entry", "native entry without any architecture is rejected");
		expect(Replaced("{ \"id\": \"example.base\", \"version\": \">=1.0.0\" }", "{ \"id\": \"example.hello\" }"),
			ManifestError::InvalidDependency, "dependencies.id", "self dependency is rejected");
		expect(Replaced("\"contributes\": {}", "\"contributes\": []"), ManifestError::InvalidField, "contributes", "contributes must be an object");

		const auto managed = ParseManifest(Replaced("\"type\": \"native\"", "\"type\": \"dotnet\""));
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
		plugin("t.newhost", ManifestFor("t.newhost", R"(, "minHostVersion": "3.1.0")"));
		plugin("t.x86", ManifestFor("t.x86"), 0x014C);
		plugin("t.dep", ManifestFor("t.dep", R"(, "dependencies": [ { "id": "t.absent" } ])"));
		WriteFile(root / "t.nodll" / "plugin.json", ManifestFor("t.nodll"));
		WriteFile(root / "t.nomanifest" / "readme.txt", "x");
		WriteFile(root / "t.arm" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.arm", "name": "N", "version": "1.0.0", "sdk": "0.1.0", "entry": { "type": "native", "arm64": "p.dll" } })");
		WriteFile(root / "t.abi" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.abi", "name": "N", "version": "1.0.0", "sdk": "1.0.0", "entry": { "type": "native", "x64": "bin/x64/p.dll" } })");
		WriteFile(root / "t.managed" / "plugin.json", R"({ "manifestVersion": 1, "id": "t.managed", "name": "N", "version": "1.0.0", "sdk": "0.1.0", "entry": { "type": "dotnet" } })");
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
		Check(blocked("t.newhost", Blocker::HostTooOld) && find("t.newhost")->detail == "3.1.0", "newer min host version is reported");
		Check(blocked("t.x86", Blocker::ArchitectureUnsupported), "dll of another machine type is reported");
		Check(blocked("t.arm", Blocker::ArchitectureUnsupported), "missing entry for this architecture is reported");
		Check(blocked("t.nodll", Blocker::EntryMissing), "missing entry file is reported");
		Check(blocked("t.nomanifest", Blocker::ManifestUnreadable), "missing manifest is reported");
		Check(blocked("t.abi", Blocker::AbiIncompatible) && find("t.abi")->detail == "1.0.0", "incompatible sdk version is reported");
		Check(blocked("t.managed", Blocker::ManagedUnsupported), "managed entry is unsupported in this version");
		Check(blocked("t.nocode", Blocker::None) && !find("t.nocode")->hasCode, "declarative plugin has no code to load");

		// 只有启用且清单层面没问题的插件进入加载计划；依赖问题写回目录表。
		const auto order = PlanLoad(entries, { "t.ok", "t.dep", "t.x86", "t.unknown" });
		Check(order == std::vector<std::string>{ "t.ok" }, "load plan contains enabled loadable plugins only");
		Check(blocked("t.dep", Blocker::DependencyMissing) && find("t.dep")->detail == "t.absent", "missing dependency is written back");

		Check(ScanPlugins(root / "does-not-exist", environment).empty(), "missing root yields an empty catalog");

		// 暂存更新：覆盖程序文件，保留 Data，完成后删除 .staged。
		const fs::path ok = root / "t.ok";
		WriteFile(ok / "Data" / "user.txt", "keep");
		WriteFile(ok / ".staged" / "plugin.json", ManifestFor("t.ok", R"(, "author": "v2")"));
		WriteFile(ok / ".staged" / "bin" / "x64" / "p.dll", FakePe(0x8664) + "v2");
		WriteFile(ok / ".staged" / "Data" / "user.txt", "overwrite");
		std::string detail;
		Check(ApplyStagedUpdate(ok, detail) == StagedResult::Applied && !fs::exists(ok / ".staged"), "staged update is applied and removed");
		std::string kept;
		std::ifstream(ok / "Data" / "user.txt") >> kept;
		Check(kept == "keep" && fs::file_size(ok / "bin" / "x64" / "p.dll") == 0x48 + 2, "staged update replaces program files and keeps user data");
		const auto updated = InspectPluginDirectory(ok, environment);
		Check(updated && updated->manifest && updated->manifest->author == "v2", "staged manifest replaces the old one");
		Check(ApplyStagedUpdate(ok, detail) == StagedResult::Nothing, "no staged directory means nothing to do");

		// 暂存目录里是别的插件：拒绝并保持原样。
		WriteFile(ok / ".staged" / "plugin.json", ManifestFor("t.other"));
		Check(ApplyStagedUpdate(ok, detail) == StagedResult::Rejected && fs::exists(ok / ".staged" / "plugin.json"),
			"staged update of another plugin is rejected and kept");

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
}

int RunPluginTests()
{
	failures = 0;
	TestVersionAndId();
	TestManifestParsing();
	TestLoadOrder();
	TestCatalog();
	TestGuard();
	std::cout << "[Plugin] failures=" << failures << '\n';
	return failures;
}
