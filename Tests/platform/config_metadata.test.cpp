#include "../../Inkeys/IdtConfiguration.h"
#include "../support/Record.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <initializer_list>
#include <iterator>
#include <thread>
#include <type_traits>
#include <utility>

import Inkeys.Other.Config;
import Inkeys.UI.Bar.LayoutModel;
import Inkeys.UI.Bar.Metrics;
import Inkeys.UI.Bar.PanelLayoutModel;
import Inkeys.Conv.Text;
import Inkeys.Helper.ProcessScheduling;

namespace
{
	bool Expect(bool condition, const char* name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		if (!condition) std::cerr << "[ConfigMetadata] failed: " << name << '\n';
		return condition;
	}

	Json::Value ReadJson(const std::filesystem::path& path)
	{
		std::ifstream input(path, std::ios::binary);
		Json::Value result;
		Json::CharReaderBuilder reader;
		std::string errors;
		if (!Json::parseFromStream(reader, input, &result, &errors)) return {};
		return result;
	}
	void TestCanvasCacheTiers(int& failures)
	{
		using namespace Inkeys;
		using Tier = CanvasCacheTier;
		constexpr std::uint64_t mib = 1ull << 20, gib = 1ull << 30;
		constexpr std::uint64_t pixels = 3840ull * 2160 * 9 / 10;
		const auto verify = [&](CanvasCacheDeviceInfo device, int autoUndo) {
			for (const auto tier : {Tier::Auto, Tier::Low, Tier::Medium, Tier::High, Tier::Custom})
			{
				const auto budget = ResolveCanvasCacheBudget(tier, {40, 71}, device);
				const int undo = tier == Tier::Auto ? autoUndo : tier == Tier::Low ? 32 :
					tier == Tier::High ? 128 : tier == Tier::Custom ? 40 : 64;
				if (!Expect(budget.undoBytes == undo * mib && budget.undoMaxEntries == (undo * 20 + 32) / 64 &&
					budget.compositionBytes == (tier == Tier::Custom ? 71 : undo * 3) * mib, "resolve complete cache tier"))
					++failures;
			}
		};
		for (const auto ram : {7 * gib / 2 - 1, 7 * gib / 2, 16 * gib - 1, 16 * gib})
			for (const auto gpu : {800 * mib - 1, 800 * mib, 4 * gib - 1, 4 * gib})
				for (const auto screen : {pixels - 1, pixels})
					verify({ram, gpu, screen}, ram < 7 * gib / 2 || gpu < 800 * mib ? 32 :
						ram >= 16 * gib && gpu >= 4 * gib && screen >= pixels ? 128 : 64);
		for (unsigned mask = 1; mask < 32; ++mask)
		{
			CanvasCacheDeviceInfo device{4 * gib, 1, pixels};
			if (mask & 1) device.physicalBytes.reset();
			if (mask & 2) device.adapterBytes.reset();
			if (mask & 4) device.primaryPixels.reset();
			device.warp = (mask & 8) != 0;
			device.win7 = (mask & 16) != 0;
			verify(device, 64);
		}
		for (const auto value : {7, 8, 12, 39, 40, 511, 512, 513})
		{
			const auto budget = ResolveCanvasCacheBudget(Tier::Custom, {value, 2 * value}, {});
			const auto undo = std::clamp(value, 8, 512);
			if (!Expect(budget.undoBytes == undo * mib && budget.compositionBytes == std::clamp(2 * value, 24, 1024) * mib &&
				budget.undoMaxEntries == std::clamp((undo * 20 + 32) / 64, 4, 128), "custom endpoints and half-up rounding"))
				++failures;
		}
	}

	void TestCanvasCacheConfig(const std::filesystem::path& file, int& failures)
	{
		using Inkeys::Config;
		using Inkeys::CanvasCacheTier;
		using Limits = Inkeys::CanvasCacheCustomLimits;
		auto check = [&](bool ok, const char* name, std::source_location where = std::source_location::current()) { if (!Expect(ok, name, where)) ++failures; };
		auto write = [&](const Json::Value& document)
		{
			std::ofstream output(file, std::ios::binary | std::ios::trunc);
			output << Json::writeString(Json::StreamWriterBuilder{}, document);
			return output.good();
		};
		Config cfg;
		auto& cache = cfg.Storage.CanvasCache;
		const auto defaults = std::array{ static_cast<int>(CanvasCacheTier::Auto), 64, 192 };
		auto values = [&] { return std::array{ cache.Tier.load(), cache.CustomUndoMB.load(), cache.CustomCompositionMB.load() }; };
		check(values() == defaults, "canvas cache schema defaults to Auto and the product capacities");
		const auto upload = cfg.GetUploadInfo();
		for (const auto tier : { CanvasCacheTier::Auto, CanvasCacheTier::Low, CanvasCacheTier::Medium,
			CanvasCacheTier::High, CanvasCacheTier::Custom })
		{
			const auto expected = std::array{ static_cast<int>(tier), Limits::UndoMinMB, Limits::CompositionMaxMB };
			cache.Tier = expected[0];
			cache.CustomUndoMB = expected[1];
			cache.CustomCompositionMB = expected[2];
			check(cfg.GetUploadInfo() == upload && cfg.Write(), "canvas cache preferences write without upload metadata");
			const auto saved = ReadJson(file)["Storage"]["CanvasCache"];
			check(saved["Tier"].type() == Json::intValue && saved["Tier"].asInt() == expected[0]
				&& saved["CustomUndoMB"].type() == Json::intValue && saved["CustomUndoMB"].asInt() == expected[1]
				&& saved["CustomCompositionMB"].type() == Json::intValue
				&& saved["CustomCompositionMB"].asInt() == expected[2], "canvas cache preferences serialize as integers under Storage.CanvasCache");
			cfg.ResetToDefaults();
			check(cfg.ReadAll() && values() == expected, "each canvas cache tier and custom capacities round-trip together");
		}

		Json::Value root(Json::objectValue);
		auto& input = root["Storage"]["CanvasCache"] = Json::Value(Json::objectValue);
		check(write(root) && cfg.ReadAll() && values() == defaults, "missing canvas cache keys reset a previously loaded configuration");
		for (const auto& invalid : { Json::Value(-1), Json::Value(static_cast<int>(CanvasCacheTier::Custom) + 1),
			Json::Value(true), Json::Value(2.0), Json::Value("2"), Json::Value(), Json::Value(Json::UInt64{4294967298ULL}) })
		{
			input["Tier"] = invalid;
			check(write(root) && cfg.ReadAll() && values() == defaults, "invalid canvas cache tier falls back to Auto without coercion");
		}
		input["Tier"] = static_cast<int>(CanvasCacheTier::Custom);
		const auto checkSizes = [&](Json::Value undo, Json::Value composition, int expectedUndo, int expectedComposition)
		{
			input["CustomUndoMB"] = undo;
			input["CustomCompositionMB"] = composition;
			check(write(root) && cfg.ReadMini({ "Storage.CanvasCache" }) && cache.Tier.load() == input["Tier"].asInt()
				&& cache.CustomUndoMB.load() == expectedUndo && cache.CustomCompositionMB.load() == expectedComposition,
				"canvas cache sizes use their own exact integer bounds or the schema defaults for invalid types");
		};
		checkSizes(Limits::UndoMaxMB, Limits::CompositionMinMB, Limits::UndoMaxMB, Limits::CompositionMinMB);
		checkSizes(Limits::UndoMinMB - 1, Limits::CompositionMaxMB + 1, Limits::UndoMinMB, Limits::CompositionMaxMB);
		checkSizes(Limits::UndoMaxMB + 1, Limits::CompositionMinMB - 1, Limits::UndoMaxMB, Limits::CompositionMinMB);
		checkSizes(Json::Int64{-4294967296LL}, Json::UInt64{18446744073709551615ULL},
			Limits::UndoMinMB, Limits::CompositionMaxMB);
		checkSizes(true, 192.5, defaults[1], defaults[2]);
	}

	void TestBarLayoutFiles(const std::filesystem::path& file, int& failures)
	{
		using namespace Inkeys;
		using namespace Inkeys::UI::Bar;
		namespace Id = BarButtonId;
		auto check = [&](bool ok, const char* message, std::source_location where = std::source_location::current()) { if (!Expect(ok, message, where)) ++failures; };
		auto write = [&](const Json::Value& root)
		{
			std::ofstream output(file, std::ios::binary | std::ios::trunc);
			output << Json::writeString(Json::StreamWriterBuilder{}, root);
			check(output.good(), "private bar configuration fixture");
		};
		Json::Value old(Json::objectValue);
		auto& oldArray = old["UI"]["Bar"]["ButtonLayout"];
		for (const char* id : { Id::Select, Id::Draw, Id::Divider, Id::Eraser, Id::Geometry, Id::Recall, Id::Clean })
			oldArray.append(Json::Value(Json::objectValue))["Id"] = id;
		write(old);
		Config cfg;
		check(cfg.ReadMini({ "UI.Bar" }, true) && ReadJson(file) == old, "read-only mini does not split old layout");
		check(cfg.ReadAll() && cfg.GetBarLayout().a1 == MakeDefaultFixedButtonsA1().Snapshot() &&
			!ReadJson(file)["UI"]["Bar"].isMember("ButtonLayout"), "only old array migrates precise six-item order");
		auto fresh = ToConfig(Reset());
		auto oldOrder = fresh.a1;
		std::swap(oldOrder[2], oldOrder[3]);
		for (auto key : { "FixedButtonsA1", "ExtensionButtons", "FixedButtonsA2" })
		{
			auto root = old;
			auto& arr = root["UI"]["Bar"][key] = Json::Value(Json::arrayValue);
			if (std::string_view(key) == "FixedButtonsA1")
				for (const auto& entry : oldOrder) arr.append(Json::Value(Json::objectValue))["Id"] = entry.Id;
			write(root);
			for (int restart = 0; restart < 2; ++restart)
				check(cfg.ReadAll() && cfg.GetBarLayout().a1 == (std::string_view(key) == "FixedButtonsA1" ? oldOrder : fresh.a1)
					&& ReadJson(file) == root, "any new field prevents legacy order migration");
		}
		for (int invalid = 0; invalid < 4; ++invalid)
		{
			Json::Value root(Json::objectValue);
			auto& arr = root["UI"]["Bar"]["ExtensionButtons"];
			arr.append(Json::Value(Json::objectValue))["Id"] = "valid.first";
			Json::Value entry(Json::objectValue);
			if (invalid == 0) entry = 42;
			if (invalid == 1) entry["Id"] = "";
			if (invalid == 2) entry["Id"] = 1;
			if (invalid == 3) { entry["Id"] = "valid.last"; entry["Visible"] = 0; }
			arr.append(entry);
			write(root);
			check(cfg.ReadAll() && cfg.GetBarLayout().extension == fresh.extension, "invalid element resets entire B field");
		}
		Json::Value legacy(Json::objectValue);
		const char* ids[] = {
			BarComponentId::Explorer,
			BarComponentId::Taskmgr,
			BarComponentId::Control,
			BarComponentId::Desktop,
			BarComponentId::LockWorkStation,
			BarComponentId::Keyboardesc,
			BarComponentId::KeyboardAltF4,
			BarComponentId::NamePicker,
			BarComponentId::ClassislandSettings,
			BarComponentId::ClassislandProfile,
			BarComponentId::ClassislandClassswap,
		};
		for (const char* id : ids)
		{
			// 用真实 JSON 字段逐一验证映射；全开不能发现两个读取器互换。
			const std::string field = std::string(id).substr(std::string_view("Component.ShortcutButton.").size());
			const auto dot = field.find('.');
			auto setFlag = [&](Json::Value& document)
			{
				document["UI"]["Bar"]["ShortcutButton"][field.substr(0, dot)][field.substr(dot + 1)] = true;
			};
			Json::Value single(Json::objectValue);
			setFlag(single);
			write(single);
			check(cfg.ReadAll() && cfg.GetLegacyBarComponents() == std::vector<std::string>{ id },
				"individual old field selects its exact stable component");
			setFlag(legacy);
		}
		auto& sample = legacy["UI"]["Bar"]["ExtensionButtons"].append(Json::Value(Json::objectValue));
		sample["Id"] = "missing.sample"; sample["Size"] = "invalid"; sample["Visible"] = false;
		write(legacy);
		const std::vector<std::string> expectedIds(std::begin(ids), std::end(ids));
		check(cfg.ReadAll() && cfg.GetLegacyBarComponents() == expectedIds &&
			cfg.GetBarLayout().extension == BarLayoutEntries{ { "missing.sample", BarButtonSizeKind::TwoTwo, false } },
			"schema flag mapping, codec size fallback and visibility");
		auto before = cfg.GetBarLayout();
		auto imported = NormalizeBarLayoutForStartup(before, {}, expectedIds, true);
		// 另一个保存者只能写出旧组合或新组合。由独立 Config 重新读取每个实际文件。
		for (int attempt = 0; attempt < 8; ++attempt)
		{
			write(legacy);
			check(cfg.ReadAll(), "reload mixed legacy input");
			std::atomic<bool> go{ false };
			bool wrote = false;
			std::thread writer([&] { while (!go.load()) std::this_thread::yield(); wrote = cfg.Write(); });
			go.store(true);
			cfg.ReplaceBarLayout(imported, true);
			writer.join();
			Config other;
			check(wrote && other.ReadAll() &&
				((other.GetBarLayout() == before && other.GetLegacyBarComponents() == expectedIds) ||
				(other.GetBarLayout() == imported && other.GetLegacyBarComponents().empty())),
				"concurrent Write sees complete old or new transaction");
		}
		check(cfg.Write(), "persist imported layout");
		Config restarted;
		check(restarted.ReadAll() && restarted.GetBarLayout() == imported && restarted.GetLegacyBarComponents().empty(),
			"new configuration reopens all imported entries and cleared flags");
		restarted.UI.Bar.IconOrder = 3;
		restarted.Experimental.Inkeys3.UI3.SizeMode = 1;
		restarted.ReplaceBarLayout(ToConfig(Reset(BarSizeMode::Compact), BarSizeMode::Compact, restarted.GetBarLayout()), true);
		check(restarted.GetBarLayout() == fresh && restarted.UI.Bar.IconOrder.load() == 3 &&
			restarted.Experimental.Inkeys3.UI3.SizeMode.load() == 1, "layout reset preserves display preferences");

		auto panelLayout = Config{}.GetPanelLayout();
		for (std::size_t i = 0; i < panelLayout.lists.size(); ++i)
		{
			const auto id = static_cast<PanelListId>(i);
			check(panelLayout[id] == DefaultList(id), "panel schema uses canonical defaults");
			auto& list = panelLayout[id];
			if (list.size() > 1) std::rotate(list.begin(), list.begin() + 1 + i % (list.size() - 1), list.end());
		}
		auto distinct = fresh;
		std::swap(distinct.a1[0], distinct.a1[1]);
		std::swap(distinct.compactA1[0], distinct.compactA1[5]);
		std::swap(distinct.compactA2[0], distinct.compactA2[1]);
		restarted.ReplaceBarLayout(distinct, true);
		restarted.ReplacePanelLayout(panelLayout);
		Config reread;
		check(restarted.Write() && reread.ReadAll() && reread.GetBarLayout() == distinct
			&& reread.GetPanelLayout() == panelLayout, "distinct size presets and every reordered panel round trip");

		auto partial = ReadJson(file);
		auto& bar = partial["UI"]["Bar"];
		bar.removeMember("CompactFixedButtonsA1");
		bar.removeMember("CompactFixedButtonsA2");
		bar["Panels"]["Draw"]["ColorRows"] = 42;
		write(partial);
		check(reread.ReadAll() && reread.GetPanelLayout()[PanelListId::DrawColors].empty()
			&& reread.GetPanelLayout()[PanelListId::DrawPenTypes] == panelLayout[PanelListId::DrawPenTypes],
			"bad panel element type is isolated for startup repair");
		reread.Config.AutoClean = true;
		check(reread.Write() && !reread.ReadAllHasValue("UI.Bar.CompactFixedButtonsA1")
			&& !reread.ReadAllHasValue("UI.Bar.CompactFixedButtonsA2")
			&& ReadJson(file)["UI"]["Bar"]["Panels"]["Draw"]["ColorRows"] == Json::Value(42),
			"pre-Bar config write preserves missing presets and the bad panel field until normalization");
	}
}

int RunConfigMetadataTests()
{
	using Inkeys::ConfigDetail::ConfigReadOnlyValue;
	using Inkeys::ConfigDetail::BindConfigSource;
	namespace fs = std::filesystem;
	static_assert(!std::is_assignable_v<ConfigReadOnlyValue<std::wstring>&, std::wstring>);
	static_assert(std::is_same_v<decltype(Inkeys::Config{}.UI.Bar.UseTaskbarHeightAsScaleBase.load()), int>);
	int failures = 0;
	auto check = [&](bool condition, const char* name, std::source_location where = std::source_location::current())
	{
		if (!Expect(condition, name, where)) ++failures;
	};

	// GPU 调度档位：默认均衡 + 关闭电源节流；档位到 D3DKMT 类值（NORMAL=2、HIGH=4、REALTIME=5），越界按均衡。
	{
		using Inkeys::Helper::GpuSchedulingTier;
		const Inkeys::Config defaults;
		check(defaults.Experimental.Inkeys3.Draw3.GpuSchedulingPriority.load() == 1 &&
			defaults.Experimental.Inkeys3.Draw3.DisablePowerThrottling.load(), "gpu scheduling defaults to balanced without throttling");
		check(Inkeys::Helper::GpuSchedulingClassForTier(GpuSchedulingTier::Standard) == 2 &&
			Inkeys::Helper::GpuSchedulingClassForTier(GpuSchedulingTier::Balanced) == 4 &&
			Inkeys::Helper::GpuSchedulingClassForTier(GpuSchedulingTier::Performance) == 5, "gpu scheduling tier maps to D3DKMT class");
		check(Inkeys::Helper::NormalizeGpuSchedulingTier(0) == GpuSchedulingTier::Standard &&
			Inkeys::Helper::NormalizeGpuSchedulingTier(2) == GpuSchedulingTier::Performance &&
			Inkeys::Helper::NormalizeGpuSchedulingTier(-1) == GpuSchedulingTier::Balanced &&
			Inkeys::Helper::NormalizeGpuSchedulingTier(3) == GpuSchedulingTier::Balanced, "out-of-range gpu scheduling tier falls back to balanced");
	}

	{
		using Inkeys::Helper::GpuSchedulingTier;
		using Inkeys::Helper::RunSchedulingFallback;
		const auto verifyFallback = [&](GpuSchedulingTier tier, int successClass, int expectedCount,
			const std::array<int, 3>& expected, const char* name)
		{
			std::array<int, 3> calls{};
			int callCount = 0;
			// 使用正数成功状态，覆盖 NTSTATUS 非负即成功的判定。
			const auto result = RunSchedulingFallback(tier, [&](int schedulingClass) noexcept
			{
				if (callCount < static_cast<int>(calls.size())) calls[callCount] = schedulingClass;
				++callCount;
				return schedulingClass == successClass ? 1L : -1L;
			});
			bool recorded = true;
			for (int i = 0; i < expectedCount; ++i)
				recorded &= result.classes[i] == expected[i] &&
					result.statuses[i] == (expected[i] == successClass ? 1L : -1L);
			check(callCount == expectedCount && calls == expected && recorded &&
				result.attempts == expectedCount && result.appliedClass == successClass &&
				result.lastStatus == (successClass >= 0 ? 1L : -1L), name);
		};
		verifyFallback(GpuSchedulingTier::Performance, 4, 2, { 5, 4 }, "performance stops at high after realtime fails");
		verifyFallback(GpuSchedulingTier::Performance, 5, 1, { 5 }, "performance stops at realtime on success");
		verifyFallback(GpuSchedulingTier::Performance, -1, 3, { 5, 4, 2 }, "performance records all three failures in order");
		verifyFallback(GpuSchedulingTier::Balanced, 2, 2, { 4, 2 }, "balanced falls from high to normal");
		verifyFallback(GpuSchedulingTier::Balanced, 4, 1, { 4 }, "balanced stops at high on success");
		verifyFallback(GpuSchedulingTier::Standard, -1, 1, { 2 }, "standard attempts only normal even on failure");
	}

	{
		using Inkeys::Helper::FormatProcessSchedulingInformation;
		Inkeys::Helper::ProcessSchedulingResult result;
		check(FormatProcessSchedulingInformation(result) == "GPU 调度类：尚未应用\n电源节流：尚未应用\n",
			"scheduling information before first apply");
		result.valid = true;
		check(FormatProcessSchedulingInformation(result) == "GPU 调度类：不可用\n电源节流：不支持\n",
			"scheduling information without a class or throttling API");
		result.priorityReadBack = 2;
		result.appliedClass = 4;
		result.currentClass = 4; // 读回失败时显示当前应生效的类（含本次全部失败而沿用上次成功的情况）
		result.throttlingApiAvailable = true;
		result.throttlingApplied = true;
		result.disablePowerThrottlingRequested = true;
		check(FormatProcessSchedulingInformation(result) == "GPU 调度类：NORMAL (2)\n电源节流：已关闭执行速度节流\n",
			"scheduling information prefers readback and shows disabled execution speed throttling");
		result.priorityReadBack = -1;
		result.disablePowerThrottlingRequested = false;
		check(FormatProcessSchedulingInformation(result) == "GPU 调度类：HIGH (4)（未读回）\n电源节流：系统默认\n",
			"scheduling information uses applied class when readback fails and shows default throttling");
		result.appliedClass = -1; // 本次请求全部失败、系统保持上次成功的 HIGH
		check(Inkeys::Helper::NextCurrentSchedulingClass(-1, 4) == 4 && Inkeys::Helper::NextCurrentSchedulingClass(2, 4) == 2 &&
			Inkeys::Helper::NextCurrentSchedulingClass(-1, -1) == -1, "failed request keeps the previously effective scheduling class");
		check(FormatProcessSchedulingInformation(result) == "GPU 调度类：HIGH (4)（未读回）\n电源节流：系统默认\n",
			"scheduling information keeps the previously effective class after a fully failed request");
		result.appliedClass = 4;
		result.priorityReadBack = 99;
		result.throttlingApplied = false;
		result.throttlingError = ERROR_INVALID_PARAMETER;
		check(FormatProcessSchedulingInformation(result) == "GPU 调度类：未知 (99)\n电源节流：不支持\n",
			"scheduling information shows unknown class and treats error 87 as unsupported");
		result.throttlingError = ERROR_ACCESS_DENIED;
		check(FormatProcessSchedulingInformation(result) == "GPU 调度类：未知 (99)\n电源节流：设置失败（错误码 5）\n",
			"scheduling information includes other throttling error codes");
	}

	for (const bool writeFile : { false, true })
		for (const bool writeReferer : { false, true })
		{
			Json::Value parent(Json::objectValue);
			parent["Known"] = "stale";
			parent["Unknown"] = "retain";
			std::string upload = "existing=keep;";
			Inkeys::ConfigDetail::WriteHiddenConfigValue(parent, "Known", Json::Value("live"), writeFile);
			Inkeys::ConfigDetail::AppendConfigUploadValue(upload, "key", "live", writeReferer);
			check(parent.isMember("Known") == writeFile
				&& (!writeFile || parent["Known"].asString() == "live")
				&& parent["Unknown"].asString() == "retain"
				&& upload == (writeReferer ? "existing=keep;key=live;" : "existing=keep;"),
				"four independent output switch combinations use production sinks");
		}

	const fs::path root = fs::temp_directory_path()
		/ (L"inkeys-config-metadata-" + std::to_wstring(GetCurrentProcessId())
			+ L"-" + std::to_wstring(GetTickCount64()));
	struct Restore final
	{
		fs::path root;
		std::wstring path = globalPath;
		std::wstring id = userId;
		std::wstring version = editionVersion;
		std::wstring date = editionDate;
		std::wstring architecture = programArchitecture;
		std::wstring target = targetArchitecture;
		std::wstring windows = windowsEdition;
		bool defaultLargeScreen = Inkeys::ConfigDetail::GetDefaultLargeScreenDevice();
		~Restore()
		{
			globalPath = path;
			Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(defaultLargeScreen);
			userId = id;
			editionVersion = version;
			editionDate = date;
			programArchitecture = architecture;
			targetArchitecture = target;
			windowsEdition = windows;
			std::error_code ignored;
			fs::remove_all(root, ignored);
		}
	} restore{ root };
	const fs::path file = root / L"Inkeys" / L"Config" / L"main.json";
	std::error_code error;
	fs::create_directories(file.parent_path(), error);
	if (error) return 1;
	globalPath = root.wstring() + L"\\";

	Json::Value initial(Json::objectValue);
	initial["$Info"]["UserId"] = "untrusted-file-id";
	initial["$Info"]["EditionVersion"] = "untrusted-file-version";
	initial["$Info"]["UpdateChannel"] = "untrusted-file-channel";
	initial["$Info"]["Unknown"] = "retain";
	initial["UI"]["Bar"]["Zoom2"] = 1.25;
	{
		std::ofstream output(file, std::ios::binary);
		Json::StreamWriterBuilder writer;
		output << Json::writeString(writer, initial);
		if (!output) return 1;
	}

	Inkeys::Config config;
	// 在 Config 构造后改变来源，输出必须实时读取，不能依赖 ReadAll 刷新 H。
	userId = L"{01234567-89ab-cdef-0123-456789abcdef}";
	editionVersion = L"test-version";
	editionDate = L"test-date";
	programArchitecture = L"arm64";
	targetArchitecture = L"win64";
	windowsEdition = L"test-windows";
	const std::string channel = "Beta ;=";
	config.SetUpdateChannel(channel);
	const std::string expected = "id=01234567-89ab-cdef-0123-456789abcdef;ed=test-date;pa=arm64;we=test-windows;ch="
		+ StringToUrlencode(channel) + ";";
	check(config.GetUploadInfo() == expected, "live sources, exact keys/order and GUID without braces");
	check(config.ReadAll() && config.UI.Bar.Zoom2.load() == 1.25, "X reads normally");
	check(userId == L"{01234567-89ab-cdef-0123-456789abcdef}"
		&& editionVersion == L"test-version" && config.GetUpdateTarget().channel == "LTS",
		"ReadAll cannot overwrite H sources and resets missing X channel to default");
	config.SetUpdateChannel(channel);
	check(config.ReadMini({ "Info", "$Info", "UI.Bar.Zoom2" })
		&& config.GetUploadInfo() == expected, "ReadMini leaves H live and ignores malicious H document");
	check(config.Write(), "write initial metadata");
	auto persisted = ReadJson(file);
	check(persisted["$Info"]["UserId"].asString() == "{01234567-89ab-cdef-0123-456789abcdef}"
		&& persisted["$Info"]["EditionVersion"].asString() == "test-version"
		&& persisted["$Info"]["TargetArchitecture"].asString() == "win64"
		&& !persisted["$Info"].isMember("UpdateChannel")
		&& persisted["Application"]["Update"]["Channel"].asString() == channel
		&& persisted["$Info"]["Unknown"].asString() == "retain",
		"file keeps braced id, ev and unknown keys; channel lives in Application.Update");

	editionDate = L"new-date";
	editionVersion = L"new-version";
	config.SetUpdateChannel("Release");
	check(config.GetUploadInfo().find("ed=new-date;") != std::string::npos
		&& config.GetUploadInfo().ends_with("ch=Release;"), "next output sees updated sources without read");
	check(config.Write(), "write latest channel without read");
	persisted = ReadJson(file);
	check(persisted["Application"]["Update"]["Channel"].asString() == "Release"
		&& persisted["$Info"]["EditionVersion"].asString() == "new-version",
		"file sees latest bound values");
	config.ResetToDefaults();
	check(config.UI.Bar.Zoom2.load() == 1.0 && editionVersion == L"new-version"
		&& config.GetUpdateTarget().channel == "LTS", "reset restores X only");
	config.SetUpdateChannel("Release");
	config.UI.Bar.Zoom2 = 1.75;
	config.UI.Bar.ExtensionButtons.Replace({ { "test.extension", Inkeys::BarButtonSizeKind::OneOne, false } });
	Inkeys::Config copy;
	copy = config;
	const auto copiedButtons = copy.UI.Bar.ExtensionButtons.Snapshot();
	check(copy.UI.Bar.Zoom2.load() == 1.75
		&& copiedButtons.size() == 1 && copiedButtons.front().Id == "test.extension"
		&& copy.GetUploadInfo() == config.GetUploadInfo(), "copy preserves X scalars/sequences and H binding");
	config.UI.Bar.Zoom2 = 2.0;
	editionDate = L"after-copy";
	check(copy.UI.Bar.Zoom2.load() == 1.75
		&& copy.GetUploadInfo().find("ed=after-copy;") != std::string::npos,
		"copied X is independent while copied H stays live");

	ConfigReadOnlyValue<std::wstring> fixed{ L"fixed" };
	std::wstring value = L"first";
	ConfigReadOnlyValue<std::wstring> live{ &value };
	value = L"second";
	check(fixed.Snapshot() == L"fixed" && live.Snapshot() == L"second", "fixed versus live typed source");
	bool rejectedNull = false;
	try { ConfigReadOnlyValue<std::wstring> invalid{ static_cast<const std::wstring*>(nullptr) }; }
	catch (const std::invalid_argument&) { rejectedNull = true; }
	check(rejectedNull, "null source rejected");
	config.Info.EditionDate = fixed;
	copy = config;
	editionDate = L"external-change";
	copy.ResetToDefaults();
	check(copy.GetUploadInfo().find("ed=fixed;") != std::string::npos
		&& editionDate == L"external-change", "fixed descriptor copy/reset never changes external source");

	std::thread writer([&config]
	{
		for (int i = 0; i < 200; ++i)
			config.SetUpdateChannel(i % 2 ? "Channel-A" : "Channel-B");
	});
	for (int i = 0; i < 200; ++i)
	{
		const auto upload = config.GetUploadInfo();
		check(upload.ends_with("ch=Release;") || upload.ends_with("ch=Channel-A;")
			|| upload.ends_with("ch=Channel-B;"), "locked channel yields a complete snapshot");
	}
	writer.join();
	config.SetUpdateChannel("Final");
	check(config.GetUploadInfo().ends_with("ch=Final;"), "final synchronized channel value");

	// 在同一私有目录使用真实配置读写，覆盖模式默认值、严格校验和冻结写盘副本。
	Inkeys::Config modeConfig;
	check(modeConfig.UI.Bar.SelectAndClickThroughMode.load() == 0, "interaction mode defaults to combined");
	const std::string modeUpload = modeConfig.GetUploadInfo();
	for (const int mode : { 0, 1 })
	{
		modeConfig.UI.Bar.SelectAndClickThroughMode = mode;
		check(modeConfig.Write(), "write both interaction modes");
		const auto document = ReadJson(file);
		check(document["UI"]["Bar"]["SelectAndClickThroughMode"].asInt() == mode,
			"mode is persisted under UI.Bar");
		Inkeys::Config restarted;
		check(restarted.ReadAll() && restarted.UI.Bar.SelectAndClickThroughMode.load() == mode,
			"restart restores persisted interaction mode");
		check(modeConfig.GetUploadInfo() == modeUpload, "mode is excluded from upload metadata");
	}
	modeConfig.UI.Bar.SelectAndClickThroughMode = 1;
	Inkeys::Config frozenMode;
	frozenMode = modeConfig;
	modeConfig.UI.Bar.SelectAndClickThroughMode = 0;
	check(frozenMode.UI.Bar.SelectAndClickThroughMode.load() == 1 && frozenMode.Write()
		&& ReadJson(file)["UI"]["Bar"]["SelectAndClickThroughMode"].asInt() == 1,
		"frozen configuration copy retains mode independently");
	modeConfig.UI.Bar.SelectAndClickThroughMode = 1;
	modeConfig.ResetToDefaults();
	check(modeConfig.UI.Bar.SelectAndClickThroughMode.load() == 0, "reset returns to combined");

	auto writeModeDocument = [&](const Json::Value& document)
	{
		std::ofstream output(file, std::ios::binary | std::ios::trunc);
		Json::StreamWriterBuilder builder;
		output << Json::writeString(builder, document);
		check(static_cast<bool>(output), "write mode input fixture");
	};
	{
		// 用关闭 AutoClean 的旧配置验证两个退役键，白板同组的未知键仍应保留。
		Json::Value legacy(Json::objectValue);
		legacy["Config"]["AutoClean"] = false;
		auto& workspace = legacy["UI"]["Bar"]["Workspace"];
		workspace["Whiteboard"]["AutoDockMask"] = 15;
		workspace["Whiteboard"]["Direction"] = 2;
		workspace["Whiteboard"]["FutureSetting"] = 37;
		workspace["Ppt"]["AutoDockMask"] = 6;
		workspace["Ppt"]["Direction"] = 1;
		writeModeDocument(legacy);
		Inkeys::Config oldConfig;
		const auto& ppt = oldConfig.UI.Bar.Workspace.Ppt;
		check(oldConfig.ReadAll() && ppt.AutoDockMask.load() == 6 && ppt.Direction.load() == 1
			&& ReadJson(file) == legacy, "legacy whiteboard dock keys do not prevent loading or trigger migration");
		check(oldConfig.Write(), "save the configuration containing retired whiteboard dock keys");
		const auto saved = ReadJson(file)["UI"]["Bar"]["Workspace"];
		check(!saved["Whiteboard"].isMember("AutoDockMask") && !saved["Whiteboard"].isMember("Direction")
			&& saved["Whiteboard"]["FutureSetting"] == 37 && saved["Ppt"] == workspace["Ppt"],
			"saving drops the two retired whiteboard dock keys and preserves the other workspace settings");
	}
	{
		Inkeys::Config inputConfig;
		auto& preference = inputConfig.Experimental.Inkeys3.Draw3.InputMode;
		check(preference.load() == 0, "input preference defaults to automatic");
		for (const int mode : { 0, 1, 2, 3 })
		{
			preference = mode;
			check(inputConfig.Write(), "write input preference");
			const auto value = ReadJson(file)["Experimental"]["Inkeys3"]["Draw3"]["InputMode"];
			check(value.isInt() && value.asInt() == mode, "persist selected input preference");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && restarted.Experimental.Inkeys3.Draw3.InputMode.load() == mode,
				"restart restores selected input preference");
		}
		writeModeDocument(Json::Value(Json::objectValue));
		check(inputConfig.ReadAll() && preference.load() == 0, "missing input preference defaults to automatic");
		for (const int invalid : { -1, 4 })
		{
			Json::Value document(Json::objectValue);
			document["Experimental"]["Inkeys3"]["Draw3"]["InputMode"] = invalid;
			writeModeDocument(document);
			preference = 2;
			check(inputConfig.ReadAll() && preference.load() == 0, "invalid input preference defaults to automatic");
		}
	}
	{
		Inkeys::Config taperConfig;
		auto& taper = taperConfig.Drawing.LiveTaper;
		const auto values = [](const Inkeys::Config& source) {
			const auto& saved = source.Drawing.LiveTaper;
			return std::array<bool, 4>{ saved.Enabled.load(), saved.Mouse.load(), saved.Touch.load(), saved.Pen.load() };
		};
		constexpr std::array<bool, 4> defaults{ true, true, true, true };
		check(values(taperConfig) == defaults, "live taper and all devices default on");
		for (unsigned mask = 0; mask < 16; ++mask)
		{
			const std::array<bool, 4> expected{ (mask & 1u) != 0, (mask & 2u) != 0,
				(mask & 4u) != 0, (mask & 8u) != 0 };
			taper.Enabled = expected[0];
			taper.Mouse = expected[1];
			taper.Touch = expected[2];
			taper.Pen = expected[3];
			check(taperConfig.Write(), "write independent live taper preferences");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && values(restarted) == expected,
				"restart retains all device choices with the live taper master on or off");
		}
		Json::Value legacy(Json::objectValue);
		legacy["Drawing"]["PenTailCorrectionEnabled"] = false;
		writeModeDocument(legacy);
		taper.Enabled = false; taper.Mouse = false; taper.Touch = false; taper.Pen = false;
		check(taperConfig.ReadAll() && values(taperConfig) == defaults,
			"missing live taper group defaults on; the retired pen tail correction key is ignored");
		legacy["Drawing"]["LiveTaper"]["Touch"] = false;
		writeModeDocument(legacy);
		check(taperConfig.ReadAll() && values(taperConfig) == std::array<bool, 4>{ true, true, false, true },
			"missing live taper leaves default on beside an explicitly disabled device");
	}
	// 使用真实 schema 和写盘链验证字体实验偏好，不接受数值/字符串伪装成 bool。
	{
		constexpr const char* fontPath = "Experimental.Inkeys3.UI3.AllowFractionalFontSize";
		Inkeys::Config fonts;
		auto& preference = fonts.Experimental.Inkeys3.UI3.AllowFractionalFontSize;
		check(!preference.load(), "fractional fonts default off");
		const auto upload = fonts.GetUploadInfo();
		for (const bool allowed : { true, false })
		{
			preference = allowed;
			check(fonts.Write()
				&& ReadJson(file)["Experimental"]["Inkeys3"]["UI3"]["AllowFractionalFontSize"].asBool() == allowed,
				"fractional font policy persists as a JSON bool");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && restarted.Experimental.Inkeys3.UI3.AllowFractionalFontSize.load() == allowed,
				"new process configuration restores fractional font policy");
			check(fonts.GetUploadInfo() == upload, "fractional font preference is not uploaded");
			preference = !allowed; fonts.UI.Bar.Zoom2 = 1.25;
			check(fonts.ReadMini({fontPath}) && preference.load() == allowed && fonts.UI.Bar.Zoom2.load() == 1.25,
				"font Mini read updates only the selected preference");
		}
		preference = true;
		Inkeys::Config frozen; frozen = fonts; preference = false;
		check(frozen.Write() && ReadJson(file)["Experimental"]["Inkeys3"]["UI3"]["AllowFractionalFontSize"].asBool(),
			"frozen font configuration retains its captured preference");
		preference = true; fonts.ResetToDefaults();
		check(!preference.load(), "font preference reset restores default off");
		writeModeDocument(Json::Value(Json::objectValue)); preference = true;
		check(fonts.ReadAll() && !preference.load(), "old configuration missing font preference defaults off");
		preference = true; fonts.UI.Bar.Zoom2 = 1.25;
		check(fonts.ReadMini({fontPath}) && !preference.load() && fonts.UI.Bar.Zoom2.load() == 1.25,
			"Mini missing font preference resets only the selected field");
		for (const Json::Value& invalid : {Json::Value(), Json::Value(0), Json::Value(1), Json::Value(1.0),
			Json::Value("true"), Json::Value(Json::arrayValue), Json::Value(Json::objectValue)})
		{
			Json::Value document(Json::objectValue);
			document["Experimental"]["Inkeys3"]["UI3"]["AllowFractionalFontSize"] = invalid;
			writeModeDocument(document); preference = true;
			check(fonts.ReadAll() && !preference.load(), "invalid font preference type defaults off");
			preference = true; fonts.UI.Bar.Zoom2 = 1.25;
			check(fonts.ReadMini({fontPath}) && !preference.load() && fonts.UI.Bar.Zoom2.load() == 1.25,
				"Mini rejects invalid font preference without unrelated changes");
		}
	}

	// 使用真实配置验证两个类型独立恢复，退役高亮键不能重建可选边缘策略。
	Inkeys::Config cursorConfig;
	const auto cursorUpload = cursorConfig.GetUploadInfo();
	auto& cursor = cursorConfig.Drawing.Cursor;
	check(cursor.MouseStyle.load() == 0 && cursor.PenStyle.load() == 0,
		"cursor defaults use the system mouse and the original circular pen");
	for (const int mouseStyle : { 0, 1 })
	{
		for (const int penStyle : { 0, 1 })
		{
			cursor.MouseStyle = mouseStyle;
			cursor.PenStyle = penStyle;
			check(cursorConfig.Write(), "write each independent mouse and pen combination");
			const auto document = ReadJson(file);
			check(document["Drawing"]["Cursor"]["MouseStyle"].asInt() == mouseStyle
				&& document["Drawing"]["Cursor"]["PenStyle"].asInt() == penStyle,
				"both cursor types preserve their own selected value");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && restarted.Drawing.Cursor.MouseStyle.load() == mouseStyle
				&& restarted.Drawing.Cursor.PenStyle.load() == penStyle,
				"restart restores all four independent cursor type combinations");
			check(!document["Drawing"]["Cursor"].isMember("HideSystemTouchFeedback"),
				"fixed touch cursor hiding has no persisted user toggle");
		}
	}
	const std::array<IdtAtomic<int>*, 2> typePreferences{ &cursor.MouseStyle, &cursor.PenStyle };
	const std::array<const char*, 2> typeNames{ "MouseStyle", "PenStyle" };
	for (size_t index = 0; index < typePreferences.size(); ++index)
	{
		const std::string path = std::string("Drawing.Cursor.") + typeNames[index];
		for (const Json::Value& invalid : { Json::Value(), Json::Value(-1), Json::Value(4), Json::Value(true),
			Json::Value("1"), Json::Value(1.0), Json::Value(Json::UInt64(4294967297ULL)), Json::Value(Json::arrayValue) })
		{
			Json::Value cursorDocument(Json::objectValue);
			cursorDocument["Drawing"]["Cursor"][typeNames[index]] = invalid;
			writeModeDocument(cursorDocument);
			*typePreferences[index] = 1;
			*typePreferences[1 - index] = 1;
			cursorConfig.UI.Bar.Zoom2 = 2.5;
			check(cursorConfig.ReadMini({ path }) && typePreferences[index]->load() == 0
				&& typePreferences[1 - index]->load() == 1 && cursorConfig.UI.Bar.Zoom2.load() == 2.5,
				"invalid type restores its own default without coercion or changing the other input");
		}
	}
	writeModeDocument(Json::Value(Json::objectValue));
	cursor.MouseStyle = 1;
	cursor.PenStyle = 1;
	check(cursorConfig.ReadAll() && cursor.MouseStyle.load() == 0 && cursor.PenStyle.load() == 0,
		"missing cursor fields restore the system mouse and circular pen defaults");
	Json::Value retiredSecRandomDocument(Json::objectValue);
	retiredSecRandomDocument["Config"]["AutoClean"] = false;
	auto& retiredRollCall = retiredSecRandomDocument["UI"]["Bar"]["ShortcutButton"]["RollCall"];
	retiredRollCall["SecRandom1"] = true;
	retiredRollCall["SecRandom2"] = true;
	retiredRollCall["SecRandom2Compat"] = false;
	retiredRollCall["NamePicker"] = true;
	retiredRollCall["FutureRollCallSetting"] = 41;
	writeModeDocument(retiredSecRandomDocument);
	check(cursorConfig.ReadAll() && cursorConfig.Write(), "write configuration that still carries the retired SecRandom switches");
	const auto cleanedRollCall = ReadJson(file)["UI"]["Bar"]["ShortcutButton"]["RollCall"];
	check(!cleanedRollCall.isMember("SecRandom1") && !cleanedRollCall.isMember("SecRandom2") && !cleanedRollCall.isMember("SecRandom2Compat")
		&& cleanedRollCall["NamePicker"].asBool() && cleanedRollCall["FutureRollCallSetting"].asInt() == 41,
		"saving removes exactly the three retired SecRandom switches even with AutoClean disabled");
	Json::Value retiredCursorDocument(Json::objectValue);
	retiredCursorDocument["Config"]["AutoClean"] = false;
	retiredCursorDocument["Drawing"]["Cursor"]["MouseStyle"] = 1;
	retiredCursorDocument["Drawing"]["Cursor"]["PenStyle"] = 0;
	retiredCursorDocument["Drawing"]["Cursor"]["MouseHighlightEdge"] = false;
	retiredCursorDocument["Drawing"]["Cursor"]["ScreenPenHighlightEdge"] = true;
	retiredCursorDocument["Drawing"]["Cursor"]["DigitizerHighlightEdge"] = "false";
	retiredCursorDocument["Drawing"]["Cursor"]["FutureCursorSetting"] = 37;
	writeModeDocument(retiredCursorDocument);
	check(cursorConfig.ReadAll() && cursor.MouseStyle.load() == 1 && cursor.PenStyle.load() == 0,
		"retired edge values cannot change the selected mouse or pen type");
	check(cursorConfig.Write(), "write cursor types while preserving unknown configuration");
	const auto cleanedCursor = ReadJson(file)["Drawing"]["Cursor"];
	check(!cleanedCursor.isMember("MouseHighlightEdge") && !cleanedCursor.isMember("ScreenPenHighlightEdge")
		&& !cleanedCursor.isMember("DigitizerHighlightEdge") && cleanedCursor["FutureCursorSetting"].asInt() == 37,
		"saving removes exactly the three retired edge switches even with AutoClean disabled");
	Inkeys::Config frozenCursor;
	frozenCursor = cursorConfig;
	cursor.MouseStyle = 0;
	cursor.PenStyle = 1;
	check(frozenCursor.Write() && ReadJson(file)["Drawing"]["Cursor"]["MouseStyle"].asInt() == 1
		&& ReadJson(file)["Drawing"]["Cursor"]["PenStyle"].asInt() == 0,
		"frozen cursor snapshot keeps both captured types independently");
	check(cursorConfig.GetUploadInfo() == cursorUpload, "cursor type preferences are not uploaded");

	// 按设备光标：四个设备键独立校验；-1/非法/不属于该设备（非触摸的“无光标”）一律为 -1，由读取方回落旧配置或默认值。
	{
		struct DeviceKey { const char* name; IdtAtomic<int>* value; int firstValid; };
		Inkeys::Config deviceConfig;
		auto& deviceCursor = deviceConfig.Drawing.Cursor;
		const DeviceKey deviceKeys[] = {
			{ "Mouse", &deviceCursor.Mouse, 1 }, { "Touch", &deviceCursor.Touch, 0 },
			{ "ScreenPen", &deviceCursor.ScreenPen, 1 }, { "Tablet", &deviceCursor.Tablet, 1 } };
		check(!deviceCursor.InjectedMouseAsTablet.load(), "injected tablet detection defaults off");
		check(deviceCursor.DotHideOnContact.load() == 1, "dot contact hiding defaults to screen pen only");
		for (int mode = 0; mode <= 3; ++mode)
		{
			Json::Value modeDocument(Json::objectValue);
			modeDocument["Drawing"]["Cursor"]["DotHideOnContact"] = mode;
			writeModeDocument(modeDocument);
			deviceCursor.DotHideOnContact = 99;
			check(deviceConfig.ReadMini({ "Drawing.Cursor.DotHideOnContact" }) && deviceCursor.DotHideOnContact.load() == mode,
				"all four dot-hide modes load through ReadMini");
			check(deviceConfig.Write(), "write dot contact hide mode");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && restarted.Drawing.Cursor.DotHideOnContact.load() == mode,
				"restart preserves every dot contact hide mode");
		}
		const std::vector<Json::Value> invalidHideModes{ Json::Value(-1), Json::Value(4), Json::Value(true),
			Json::Value(false), Json::Value(1.0), Json::Value("2"), Json::Value(), Json::Value(Json::arrayValue),
			Json::Value(Json::objectValue), Json::Value(Json::Int64(-4294967295LL)), Json::Value(Json::UInt64(4294967297ULL)) };
		for (const auto& invalid : invalidHideModes)
		{
			Json::Value invalidDocument(Json::objectValue);
			invalidDocument["Drawing"]["Cursor"]["DotHideOnContact"] = invalid;
			writeModeDocument(invalidDocument);
			deviceCursor.DotHideOnContact = 3;
			check(deviceConfig.ReadMini({ "Drawing.Cursor.DotHideOnContact" }) && deviceCursor.DotHideOnContact.load() == 1,
				"invalid dot-hide modes strictly fall back without numeric coercion");
		}
		writeModeDocument(Json::Value(Json::objectValue));
		deviceCursor.DotHideOnContact = 0;
		check(deviceConfig.ReadAll() && deviceCursor.DotHideOnContact.load() == 1,
			"old configurations with no dot-hide mode use the new default");
		for (const auto& key : deviceKeys)
		{
			const std::string devicePath = std::string("Drawing.Cursor.") + key.name;
			check(key.value->load() == -1, "per-device cursor keys default to inherit");
			for (int valid = key.firstValid; valid <= 5; ++valid)
			{
				Json::Value validDocument(Json::objectValue);
				validDocument["Drawing"]["Cursor"][key.name] = valid;
				writeModeDocument(validDocument);
				*key.value = 99;
				check(deviceConfig.ReadMini({ devicePath }) && key.value->load() == valid,
					"every legal per-device cursor value is accepted");
			}
			std::vector<Json::Value> invalidValues{ Json::Value(6), Json::Value(-2), Json::Value(true),
				Json::Value("1"), Json::Value(1.0), Json::Value(Json::UInt64(4294967297ULL)), Json::Value(Json::arrayValue) };
			if (key.firstValid == 1) invalidValues.push_back(Json::Value(0));
			for (const Json::Value& invalid : invalidValues)
			{
				Json::Value invalidDocument(Json::objectValue);
				invalidDocument["Drawing"]["Cursor"][key.name] = invalid;
				writeModeDocument(invalidDocument);
				*key.value = 2;
				check(deviceConfig.ReadMini({ devicePath }) && key.value->load() == -1,
					"illegal per-device cursor values fall back to inherit without coercion");
			}
		}
		deviceCursor.Mouse = 5;
		deviceCursor.Touch = 3;
		deviceCursor.ScreenPen = 4;
		deviceCursor.Tablet = 2;
		deviceCursor.InjectedMouseAsTablet = true;
		deviceCursor.DotHideOnContact = 3;
		check(deviceConfig.Write(), "write the full per-device cursor selection");
		Inkeys::Config deviceRestarted;
		auto& restoredCursor = deviceRestarted.Drawing.Cursor;
		check(deviceRestarted.ReadAll() && restoredCursor.Mouse.load() == 5 &&
			restoredCursor.Touch.load() == 3 && restoredCursor.ScreenPen.load() == 4 &&
			restoredCursor.Tablet.load() == 2 && restoredCursor.InjectedMouseAsTablet.load() &&
			restoredCursor.DotHideOnContact.load() == 3,
			"restart restores every per-device cursor selection");
		Inkeys::Config frozenDevice;
		frozenDevice = deviceConfig;
		deviceCursor.DotHideOnContact = 0;
		check(frozenDevice.Write() && ReadJson(file)["Drawing"]["Cursor"]["DotHideOnContact"].asInt() == 3,
			"a deferred frozen config keeps its captured dot contact hide mode");
		check(deviceConfig.GetUploadInfo() == cursorUpload, "per-device cursor preferences and dot hiding are not uploaded");

		struct OpacityKey { const char* name; IdtAtomic<int>* value; int defaultValue; };
		const OpacityKey opacityKeys[] = {
			{ "PenOpacity", &deviceCursor.PenOpacity, 50 },
			{ "HighlightPenFillOpacity", &deviceCursor.HighlightPenFillOpacity, 50 },
			{ "DotOpacity", &deviceCursor.DotOpacity, 25 },
			{ "HighlightDotFillOpacity", &deviceCursor.HighlightDotFillOpacity, 50 } };
		const std::vector<Json::Value> invalidOpacities{ Json::Value(0), Json::Value(24), Json::Value(101),
			Json::Value(true), Json::Value(0.5), Json::Value("50"), Json::Value(),
			Json::Value(Json::Int64(-4294967295LL)), Json::Value(Json::UInt64(4294967297ULL)) };
		for (const auto& key : opacityKeys)
		{
			check(key.value->load() == key.defaultValue, "cursor opacity uses its style-specific default");
			const std::string path = std::string("Drawing.Cursor.") + key.name;
			for (int valid : { 25, 50, 100 })
			{
				Json::Value document(Json::objectValue);
				document["Drawing"]["Cursor"][key.name] = valid;
				writeModeDocument(document);
				*key.value = 37;
				check(deviceConfig.ReadMini({ path }) && key.value->load() == valid,
					"cursor opacity accepts and mini-reads every percent boundary");
			}
			for (const auto& invalid : invalidOpacities)
			{
				Json::Value document(Json::objectValue);
				document["Drawing"]["Cursor"][key.name] = invalid;
				writeModeDocument(document);
				*key.value = 37;
				check(deviceConfig.ReadMini({ path }) && key.value->load() == key.defaultValue,
					"invalid cursor opacity restores its own default without numeric coercion");
			}
		}
		deviceCursor.PenOpacity = 75;
		deviceCursor.HighlightPenFillOpacity = 80;
		deviceCursor.DotOpacity = 90;
		deviceCursor.HighlightDotFillOpacity = 100;
		check(deviceConfig.Write(), "write all cursor opacity preferences");
		Inkeys::Config opacityRestarted;
		check(opacityRestarted.ReadAll() && opacityRestarted.Drawing.Cursor.PenOpacity.load() == 75 &&
			opacityRestarted.Drawing.Cursor.HighlightPenFillOpacity.load() == 80 &&
			opacityRestarted.Drawing.Cursor.DotOpacity.load() == 90 &&
			opacityRestarted.Drawing.Cursor.HighlightDotFillOpacity.load() == 100,
			"restart restores all four independent cursor opacity values");
		Inkeys::Config frozenOpacity;
		frozenOpacity = deviceConfig;
		deviceCursor.PenOpacity = 25;
		check(frozenOpacity.Write() && ReadJson(file)["Drawing"]["Cursor"]["PenOpacity"].asInt() == 75,
			"deferred config write freezes cursor opacity with the rest of the snapshot");
		check(deviceConfig.GetUploadInfo() == cursorUpload, "all cursor opacity preferences remain NoUpload");
	}


	Json::Value modeDocument(Json::objectValue);
	modeDocument["UI"]["Bar"]["Zoom2"] = 1.25;
	modeConfig.UI.Bar.SelectAndClickThroughMode = 1;
	writeModeDocument(modeDocument);
	check(modeConfig.ReadAll() && modeConfig.UI.Bar.SelectAndClickThroughMode.load() == 0,
		"missing mode falls back to combined on ReadAll");
	modeConfig.UI.Bar.Zoom2 = 2.5;
	modeConfig.UI.Bar.SelectAndClickThroughMode = 1;
	check(modeConfig.ReadMini({ "UI.Bar.SelectAndClickThroughMode" })
		&& modeConfig.UI.Bar.SelectAndClickThroughMode.load() == 0 && modeConfig.UI.Bar.Zoom2.load() == 2.5,
		"ReadMini missing mode resets only the selected field");
	for (const Json::Value& invalid : { Json::Value(), Json::Value(-1), Json::Value(2),
		Json::Value(true), Json::Value("1"), Json::Value(1.0), Json::Value(Json::UInt64(4294967297ULL)),
		Json::Value(Json::UInt64(18446744073709551615ULL)) })
	{
		modeDocument["UI"]["Bar"]["SelectAndClickThroughMode"] = invalid;
		writeModeDocument(modeDocument);
		modeConfig.UI.Bar.SelectAndClickThroughMode = 1;
		check(modeConfig.ReadAll() && modeConfig.UI.Bar.SelectAndClickThroughMode.load() == 0,
			"ReadAll rejects illegal mode type/value without integer truncation");
		modeConfig.UI.Bar.Zoom2 = 2.5;
		modeConfig.UI.Bar.SelectAndClickThroughMode = 1;
		check(modeConfig.ReadMini({ "UI.Bar.SelectAndClickThroughMode" })
			&& modeConfig.UI.Bar.SelectAndClickThroughMode.load() == 0 && modeConfig.UI.Bar.Zoom2.load() == 2.5,
			"ReadMini normalizes invalid mode without changing unrelated fields");
	}
	modeDocument["UI"]["Bar"]["SelectAndClickThroughMode"] = 1;
	writeModeDocument(modeDocument);
	check(modeConfig.ReadMini({ "UI.Bar.SelectAndClickThroughMode" })
		&& modeConfig.UI.Bar.SelectAndClickThroughMode.load() == 1 && modeConfig.UI.Bar.Zoom2.load() == 2.5,
		"ReadMini loads separate mode without changing unrelated fields");


	// 启动效果及外观使用生产 Mini/All 读写链，确认早期快照不影响无关配置。
	{
		constexpr const char* effectPath = "Experimental.Inkeys3.UI3.StartupPreview.Effect";
		Inkeys::Config preview;
		check(preview.Experimental.Inkeys3.UI3.StartupPreview.Effect.load() == 0, "startup effect defaults to shimmer");
		const auto upload = preview.GetUploadInfo();
		const std::array<std::pair<int, int>, 3> opacityCases{ { {0, 100}, {30, 73}, {100, 30} } };
		for (int effect = 0; effect <= 2; ++effect)
			for (int theme : { Inkeys::ThemeModeDark, Inkeys::ThemeModeLight })
				for (const auto& [background, content] : opacityCases)
				{
					auto& style = preview.Experimental.Inkeys3.UI3;
					style.StartupPreview.Effect = effect; style.ThemeMode = theme;
					style.BackgroundOpacity = background; style.ContentOpacity = content;
					check(preview.Write(), "startup appearance preferences write");
					Inkeys::Config mini;
					mini.UI.Bar.Zoom2 = 2.5;
					check(mini.ReadMini({ effectPath, "Experimental.Inkeys3.UI3.ThemeMode",
						"Experimental.Inkeys3.UI3.BackgroundOpacity", "Experimental.Inkeys3.UI3.ContentOpacity" })
						&& mini.Experimental.Inkeys3.UI3.StartupPreview.Effect.load() == effect
						&& mini.Experimental.Inkeys3.UI3.ThemeMode.load() == theme
						&& mini.Experimental.Inkeys3.UI3.BackgroundOpacity.load() == background
						&& mini.Experimental.Inkeys3.UI3.ContentOpacity.load() == content && mini.UI.Bar.Zoom2.load() == 2.5,
						"startup Mini reads both layers, theme and effect without unrelated changes");
					Inkeys::Config restarted;
					check(restarted.ReadAll() && restarted.Experimental.Inkeys3.UI3.StartupPreview.Effect.load() == effect
						&& restarted.Experimental.Inkeys3.UI3.ThemeMode.load() == theme
						&& restarted.Experimental.Inkeys3.UI3.BackgroundOpacity.load() == background
						&& restarted.Experimental.Inkeys3.UI3.ContentOpacity.load() == content,
						"startup appearance survives full restart read");
				}
		check(preview.GetUploadInfo() == upload, "startup appearance preferences are not uploaded");
		Inkeys::Config frozen;
		frozen = preview;
		preview.Experimental.Inkeys3.UI3.StartupPreview.Effect = 0;
		check(frozen.Write() && ReadJson(file)["Experimental"]["Inkeys3"]["UI3"]["StartupPreview"]["Effect"].asInt() == 2,
			"queued configuration snapshot retains captured startup effect");
		Json::Value document(Json::objectValue);
		writeModeDocument(document);
		preview.Experimental.Inkeys3.UI3.StartupPreview.Effect = 2;
		preview.UI.Bar.Zoom2 = 2.5;
		check(preview.ReadMini({ effectPath }) && preview.Experimental.Inkeys3.UI3.StartupPreview.Effect.load() == 0
			&& preview.UI.Bar.Zoom2.load() == 2.5, "old config without effect keeps shimmer and unrelated preferences");
		for (const Json::Value& invalid : { Json::Value(), Json::Value(-1), Json::Value(3), Json::Value(true),
			Json::Value("1"), Json::Value(1.0), Json::Value(Json::UInt64(4294967297ULL)),
			Json::Value(Json::UInt64(18446744073709551615ULL)), Json::Value(Json::arrayValue), Json::Value(Json::objectValue) })
		{
			document["Experimental"]["Inkeys3"]["UI3"]["StartupPreview"]["Effect"] = invalid;
			writeModeDocument(document);
			preview.Experimental.Inkeys3.UI3.StartupPreview.Effect = 2;
			check(preview.ReadAll() && preview.Experimental.Inkeys3.UI3.StartupPreview.Effect.load() == 0,
				"full read rejects invalid startup effect types and wide integers");
			preview.Experimental.Inkeys3.UI3.StartupPreview.Effect = 2; preview.UI.Bar.Zoom2 = 2.5;
			check(preview.ReadMini({ effectPath }) && preview.Experimental.Inkeys3.UI3.StartupPreview.Effect.load() == 0
				&& preview.UI.Bar.Zoom2.load() == 2.5, "Mini rejects invalid startup effect without truncation");
		}
	}

	// 主栏两项使用生产 schema，覆盖所有合法值、严格类型校验及异步保存所用的冻结副本。
	for (int field = 0; field < 2; ++field)
	{
		const char* name = field == 0 ? "IconOrder" : "ExpandDirectionAdjustment";
		const std::string path = std::string("UI.Bar.") + name;
		const int defaultValue = field == 0 ? 0 : 1;
		const int maxValue = field == 0 ? 3 : 1;
		const int nonDefaultValue = field == 0 ? 3 : 0;
		Inkeys::Config toolbarConfig;
		auto& preference = field == 0 ? toolbarConfig.UI.Bar.IconOrder : toolbarConfig.UI.Bar.ExpandDirectionAdjustment;
		check(preference.load() == defaultValue, "toolbar preference schema default");
		const auto toolbarUpload = toolbarConfig.GetUploadInfo();
		for (int preferenceValue = 0; preferenceValue <= maxValue; ++preferenceValue)
		{
			preference = preferenceValue;
			check(toolbarConfig.Write() && ReadJson(file)["UI"]["Bar"][name].asInt() == preferenceValue,
				"all toolbar preference values persist under UI.Bar");
			Inkeys::Config restarted;
			check(restarted.ReadAll()
				&& (field == 0 ? restarted.UI.Bar.IconOrder.load() : restarted.UI.Bar.ExpandDirectionAdjustment.load()) == preferenceValue,
				"restart restores each toolbar preference value");
			check(toolbarConfig.GetUploadInfo() == toolbarUpload, "toolbar preferences are not uploaded");
			preference = defaultValue;
			toolbarConfig.UI.Bar.Zoom2 = 2.5;
			check(toolbarConfig.ReadMini({ path }) && preference.load() == preferenceValue && toolbarConfig.UI.Bar.Zoom2.load() == 2.5,
				"ReadMini loads each toolbar value without altering unrelated fields");
		}
		preference = maxValue;
		Inkeys::Config frozenToolbar;
		frozenToolbar = toolbarConfig;
		preference = 0;
		check(frozenToolbar.Write() && ReadJson(file)["UI"]["Bar"][name].asInt() == maxValue,
			"frozen toolbar configuration retains captured preference");
		preference = nonDefaultValue;
		toolbarConfig.ResetToDefaults();
		check(preference.load() == defaultValue, "toolbar preference reset restores schema default");
		Json::Value toolbarDocument(Json::objectValue);
		toolbarDocument["UI"]["Bar"]["Zoom2"] = 1.25;
		preference = nonDefaultValue;
		writeModeDocument(toolbarDocument);
		check(toolbarConfig.ReadAll() && preference.load() == defaultValue,
			"ReadAll missing toolbar field restores default for existing configurations");
		preference = nonDefaultValue;
		toolbarConfig.UI.Bar.Zoom2 = 2.5;
		check(toolbarConfig.ReadMini({ path }) && preference.load() == defaultValue && toolbarConfig.UI.Bar.Zoom2.load() == 2.5,
			"ReadMini missing toolbar field resets selected preference only");
		for (const Json::Value& invalid : { Json::Value(), Json::Value(-1), Json::Value(maxValue + 1),
			Json::Value(true), Json::Value("1"), Json::Value(1.0), Json::Value(Json::UInt64(4294967297ULL)),
			Json::Value(Json::UInt64(18446744073709551615ULL)), Json::Value(Json::arrayValue), Json::Value(Json::objectValue) })
		{
			toolbarDocument["UI"]["Bar"][name] = invalid;
			writeModeDocument(toolbarDocument);
			preference = nonDefaultValue;
			check(toolbarConfig.ReadAll() && preference.load() == defaultValue,
				"ReadAll rejects invalid toolbar type/value without truncation");
			preference = nonDefaultValue;
			toolbarConfig.UI.Bar.Zoom2 = 2.5;
			check(toolbarConfig.ReadMini({ path }) && preference.load() == defaultValue && toolbarConfig.UI.Bar.Zoom2.load() == 2.5,
				"ReadMini normalizes invalid toolbar preference without unrelated changes");
		}
	}

	{
		Inkeys::Config presentationConfig;
		auto& draw3 = presentationConfig.Experimental.Inkeys3.Draw3;
		Json::Value document(Json::objectValue);
		Json::Value& fields = document["Experimental"]["Inkeys3"]["Draw3"];
		writeModeDocument(document);
		check(presentationConfig.ReadAll() && draw3.PresentationMode.load() == 0,
			"fresh presentation setting defaults to automatic");
		check(draw3.DcompCompositionAlign.load() && draw3.UlwCompositionAlign.load() && draw3.Win7DwmCompositionAlign.load(),
			"missing composition alignment settings default to always");
		check(draw3.EnableUlwMultiStepCommit.load(), "missing ULW multi-step commit setting defaults to enabled");
		const auto presentationUpload = presentationConfig.GetUploadInfo();
		draw3.EnableUlwMultiStepCommit = false;
		check(presentationConfig.GetUploadInfo() == presentationUpload, "ULW multi-step commit setting is NoUpload");
		check(presentationConfig.Write(), "write disabled ULW multi-step commit setting");
		const auto savedMultiStepCommit = ReadJson(file)["Experimental"]["Inkeys3"]["Draw3"]["EnableUlwMultiStepCommit"];
		draw3.EnableUlwMultiStepCommit = true;
		check(savedMultiStepCommit.isBool() && !savedMultiStepCommit.asBool() &&
			presentationConfig.ReadAll() && !draw3.EnableUlwMultiStepCommit.load(),
			"disabled ULW multi-step commit round-trips under Experimental.Inkeys3.Draw3");
		for (const bool dcomp : { false, true })
		{
			for (const bool ulw : { false, true })
			{
				fields["DcompCompositionAlign"] = dcomp;
				fields["UlwCompositionAlign"] = ulw;
				writeModeDocument(document);
				check(presentationConfig.ReadAll() && draw3.DcompCompositionAlign.load() == dcomp &&
					draw3.UlwCompositionAlign.load() == ulw, "saved composition alignment combination is preserved");
				// 旧配置没有 Win7dwm 键：只有原“始终”包含 Win7dwm，原“仅 X/关闭”保持单一档位。
				check(draw3.Win7DwmCompositionAlign.load() == (ulw && dcomp),
					"legacy composition alignment derives the Win7dwm key from the old choice");
				const int legacyIndex = ulw ? (dcomp ? 0 : 2) : (dcomp ? 4 : 1);
				check(Inkeys::Draw3CompositionAlignIndex(draw3.UlwCompositionAlign.load(),
					draw3.Win7DwmCompositionAlign.load(), draw3.DcompCompositionAlign.load()) == legacyIndex,
					"legacy composition alignment keeps its dropdown choice");
				for (const bool win7Dwm : { false, true })
				{
					fields["Win7DwmCompositionAlign"] = win7Dwm;
					writeModeDocument(document);
					check(presentationConfig.ReadAll() && draw3.Win7DwmCompositionAlign.load() == win7Dwm &&
						draw3.DcompCompositionAlign.load() == dcomp && draw3.UlwCompositionAlign.load() == ulw,
						"saved three-key composition alignment combination is preserved");
				}
				fields.removeMember("Win7DwmCompositionAlign");
			}
		}
		for (int index = 0; index < 5; ++index)
		{
			const auto choice = Inkeys::Draw3CompositionAlignFromIndex(index);
			check(Inkeys::Draw3CompositionAlignIndex(choice.ulw, choice.win7Dwm, choice.dcomp) == index,
				"composition alignment dropdown index round-trips");
		}
		check(Inkeys::Draw3CompositionAlignFromIndex(3).win7Dwm && !Inkeys::Draw3CompositionAlignFromIndex(3).ulw &&
			!Inkeys::Draw3CompositionAlignFromIndex(3).dcomp, "Win7dwm-only sits between ULW-only and DComp-only");
		check(Inkeys::Draw3CompositionAlignIndex(true, true, false) == -1 &&
			Inkeys::Draw3CompositionAlignIndex(true, false, true) == -1,
			"mixed composition alignment combinations select no dropdown item");
		fields.removeMember("DcompCompositionAlign");
		fields.removeMember("UlwCompositionAlign");
		for (const bool legacy : { true, false })
		{
			fields["EnableDirectComposition"] = legacy;
			writeModeDocument(document);
			check(presentationConfig.ReadAll() && draw3.PresentationMode.load() == (legacy ? 0 : 3),
				"legacy DComp preference selects automatic or ULW");
		}
		// 旧“启用绘图硬件加速”：关闭迁移为软件加速，开启沿用自动；新键存在时优先。
		for (const bool legacy : { true, false })
		{
			fields["EnableHardwareAcceleration"] = legacy;
			writeModeDocument(document);
			check(presentationConfig.ReadAll() && draw3.RenderAcceleration.load() == (legacy ? 0 : 2),
				"legacy hardware acceleration switch selects automatic or software");
		}
		fields["RenderAcceleration"] = 1;
		writeModeDocument(document);
		check(presentationConfig.ReadAll() && draw3.RenderAcceleration.load() == 1,
			"explicit render acceleration takes priority over the legacy switch");
		fields.removeMember("RenderAcceleration");
		fields.removeMember("EnableHardwareAcceleration");
		// 适配器偏好：缺键为自动，只接受精确整数 0..2，非法值回到自动。
		writeModeDocument(document);
		check(presentationConfig.ReadAll() && draw3.AdapterPreference.load() == 0, "missing adapter preference defaults to automatic");
		for (const int preference : { 1, 2 })
		{
			fields["AdapterPreference"] = preference;
			writeModeDocument(document);
			check(presentationConfig.ReadAll() && draw3.AdapterPreference.load() == preference,
				"adapter preference reads integrated-first and discrete-first");
		}
		for (const auto& invalid : { Json::Value(-1), Json::Value(3), Json::Value(true), Json::Value(1.0) })
		{
			fields["AdapterPreference"] = invalid;
			writeModeDocument(document);
			check(presentationConfig.ReadAll() && draw3.AdapterPreference.load() == 0,
				"invalid adapter preference falls back to automatic");
		}
		fields.removeMember("AdapterPreference");
		fields["PresentationMode"] = 2;
		fields["SwapChainMode"] = 2;
		writeModeDocument(document);
		check(presentationConfig.ReadAll() && draw3.PresentationMode.load() == 2,
			"explicit Win7Dwm takes priority over legacy DComp preference");
		check(presentationConfig.Write(), "write migrated presentation settings");
		const auto saved = ReadJson(file)["Experimental"]["Inkeys3"]["Draw3"];
		check(!saved.isMember("EnableDirectComposition") && !saved.isMember("SwapChainMode")
			&& saved["PresentationMode"].asInt() == 2, "save the presentation preference and retire legacy keys");
		for (const auto& invalid : { Json::Value(), Json::Value(true), Json::Value(-1), Json::Value(4),
			Json::Value(1.0), Json::Value(Json::UInt64(4294967297ULL)) })
		{
			fields["PresentationMode"] = invalid;
			writeModeDocument(document);
			check(presentationConfig.ReadAll() && draw3.PresentationMode.load() == 0,
				"invalid new preferences use defaults even when a legacy preference exists");
		}
	}

	using Inkeys::ConfigDetail::ResolveDefaultLargeScreenDevice;
	struct DeviceDefaultCase final
	{
		bool primaryHasTouch;
		bool sizeAvailable;
		int widthCm;
		int heightCm;
		bool largeScreen;
	};
	const DeviceDefaultCase deviceCases[] = {
		{ false, false, 0, 0, false },
		{ false, true, 100, 60, false },
		{ true, false, 0, 0, true },
		{ true, true, 47, 30, false },
		{ true, true, 77, 43, false },
		{ true, true, 77, 44, true },
		{ true, true, 44, 77, true },
	};
	for (const auto& test : deviceCases)
		check(ResolveDefaultLargeScreenDevice(test.primaryHasTouch, test.sizeAvailable,
			test.widthCm, test.heightCm) == test.largeScreen,
			"startup classifier requires primary touch and applies the 35-inch area threshold when known");
	for (const bool defaultLargeScreen : { false, true })
	{
		// 大屏设备默认任务栏基础量 1，其余设备默认关闭 0（用户 2026-12-09 恢复按设备区分）。
		const int defaultMode = defaultLargeScreen ? 1 : 0;
		Inkeys::ConfigDetail::SetDefaultLargeScreenDevice(defaultLargeScreen);
		// 改名刻意不导入旧倍率；走真实文件和生产 schema，避免测试复制迁移逻辑。
		Inkeys::Config scaleConfig;
		check(scaleConfig.UI.Bar.Zoom2.load() == 1.0
			&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode, "scale schema uses 100 percent and frozen device default");
		std::error_code removeError;
		fs::remove(file, removeError);
		scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
		check(!scaleConfig.ReadAll()
			&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode,
			"missing file ReadAll still applies frozen device default");
		scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
		scaleConfig.UI.Bar.Zoom2 = 1.5;
		check(!scaleConfig.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" })
			&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode
			&& scaleConfig.UI.Bar.Zoom2.load() == 1.5,
			"missing file Mini applies only selected device default");
		Json::Value scaleDocument(Json::objectValue);
		scaleDocument["UI"]["Bar"]["Zoom"] = 1.75;
		writeModeDocument(scaleDocument);
		scaleConfig.UI.Bar.Zoom2 = 2.0;
		scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
		check(scaleConfig.ReadAll() && scaleConfig.UI.Bar.Zoom2.load() == 1.0
			&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode, "ReadAll ignores old Zoom and supplies new defaults");
		scaleConfig.UI.Bar.Zoom2 = 2.0;
		scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
		check(scaleConfig.ReadMini({ "UI.Bar.Zoom2", "UI.Bar.UseTaskbarHeightAsScaleBase" })
			&& scaleConfig.UI.Bar.Zoom2.load() == 1.0 && scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode,
			"startup Mini ignores old Zoom and resets selected scale fields");
		check(scaleConfig.Write(), "write scale defaults alongside unknown old Zoom");
		const auto defaultScaleDocument = ReadJson(file);
		check(defaultScaleDocument["UI"]["Bar"]["Zoom"].asDouble() == 1.75
			&& defaultScaleDocument["UI"]["Bar"]["Zoom2"].asDouble() == 1.0
			&& defaultScaleDocument["UI"]["Bar"]["UseTaskbarHeightAsScaleBase"].isInt()
			&& defaultScaleDocument["UI"]["Bar"]["UseTaskbarHeightAsScaleBase"].asInt() == defaultMode,
			"unknown old Zoom is retained without migrating it to Zoom2");
		scaleDocument["UI"]["Bar"]["Zoom2"] = 1.25;
		const std::pair<Json::Value, int> modeCases[] = {
			{ Json::Value(false), 0 }, { Json::Value(true), 2 },
			{ Json::Value(0), 0 }, { Json::Value(1), 1 }, { Json::Value(2), 2 },
			{ Json::Value(Json::UInt(1)), 1 }, { Json::Value(Json::UInt(2)), 2 }
		};
		for (const auto& [modeValue, expectedMode] : modeCases)
		{
			scaleDocument["UI"]["Bar"]["UseTaskbarHeightAsScaleBase"] = modeValue;
			writeModeDocument(scaleDocument);
			check(scaleConfig.ReadAll() && scaleConfig.UI.Bar.Zoom2.load() == 1.25
				&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == expectedMode,
				"ReadAll maps legacy bool to 0/2 and honors all three integer modes");
			scaleConfig.UI.Bar.Zoom2 = 1.5;
			const int otherMode = (expectedMode + 1) % 3;
			scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = otherMode;
			check(scaleConfig.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" })
				&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == expectedMode
				&& scaleConfig.UI.Bar.Zoom2.load() == 1.5, "Mini taskbar mode leaves zoom untouched");
			check(scaleConfig.ReadMini({ "UI.Bar.Zoom2" }) && scaleConfig.UI.Bar.Zoom2.load() == 1.25
				&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == expectedMode,
				"Mini new zoom does not read old key or alter taskbar mode");
			check(scaleConfig.Write(), "write normalized taskbar mode");
			const auto normalized = ReadJson(file)["UI"]["Bar"]["UseTaskbarHeightAsScaleBase"];
			check(normalized.isInt() && normalized.asInt() == expectedMode,
				"legacy bool and integer modes serialize as their exact integer mode");
			const auto scaleUpload = scaleConfig.GetUploadInfo();
			scaleConfig.UI.Bar.Zoom2 = 1.5;
			scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = otherMode;
			check(scaleConfig.GetUploadInfo() == scaleUpload, "zoom and taskbar mode are NoUpload");
			Inkeys::Config frozenScale;
			frozenScale = scaleConfig;
			scaleConfig.UI.Bar.Zoom2 = 2.0;
			scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = expectedMode;
			check(frozenScale.UI.Bar.Zoom2.load() == 1.5
				&& frozenScale.UI.Bar.UseTaskbarHeightAsScaleBase.load() == otherMode && frozenScale.Write(),
				"frozen scale payload retains both independent captured values");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && restarted.UI.Bar.Zoom2.load() == 1.5
				&& restarted.UI.Bar.UseTaskbarHeightAsScaleBase.load() == otherMode,
				"all scale modes round-trip through frozen write and restart");
		}
		for (const Json::Value& invalid : { Json::Value(), Json::Value(-1), Json::Value(3),
			Json::Value(1.0), Json::Value(2.0), Json::Value("1"), Json::Value("false"),
			Json::Value(Json::UInt64(4294967297ULL)), Json::Value(Json::Int64(-4294967296LL)),
			Json::Value(Json::arrayValue), Json::Value(Json::objectValue) })
		{
			scaleDocument["UI"]["Bar"]["UseTaskbarHeightAsScaleBase"] = invalid;
			writeModeDocument(scaleDocument);
			scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
			check(scaleConfig.ReadAll() && scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode,
				"ReadAll rejects invalid taskbar mode and restores device default");
			scaleConfig.UI.Bar.Zoom2 = 1.5;
			scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
			check(scaleConfig.ReadMini({ "UI.Bar.UseTaskbarHeightAsScaleBase" })
				&& scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode && scaleConfig.UI.Bar.Zoom2.load() == 1.5,
				"Mini rejects invalid taskbar mode without unrelated changes");
		}
		for (const Json::Value& invalid : { Json::Value(), Json::Value(true), Json::Value("1.5"),
			Json::Value(Json::arrayValue), Json::Value(Json::objectValue) })
		{
			scaleDocument["UI"]["Bar"]["Zoom2"] = invalid;
			writeModeDocument(scaleDocument);
			scaleConfig.UI.Bar.Zoom2 = 2.0;
			check(scaleConfig.ReadAll() && scaleConfig.UI.Bar.Zoom2.load() == 1.0,
				"ReadAll invalid Zoom2 defaults instead of falling back to valid old Zoom");
			scaleConfig.UI.Bar.Zoom2 = 2.0;
			check(scaleConfig.ReadMini({ "UI.Bar.Zoom2" }) && scaleConfig.UI.Bar.Zoom2.load() == 1.0,
				"Mini invalid Zoom2 defaults instead of falling back to valid old Zoom");
		}
		scaleConfig.UI.Bar.Zoom2 = 1.5;
		scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase = 2;
		scaleConfig.ResetToDefaults();
		check(scaleConfig.UI.Bar.Zoom2.load() == 1.0 && scaleConfig.UI.Bar.UseTaskbarHeightAsScaleBase.load() == defaultMode,
			"reset restores both new scale defaults");
	}
	{
		using Inkeys::WhiteboardThemePreference;
		const auto writeThemeDocument=[&](const Json::Value& document){
			std::ofstream output(file,std::ios::binary|std::ios::trunc);Json::StreamWriterBuilder themeWriter;
			output<<Json::writeString(themeWriter,document);check(output.good(),"theme fixture writes isolated main.json");};
		Inkeys::Config themes;const WhiteboardThemePreference defaultTheme{};
		writeThemeDocument(Json::Value(Json::objectValue));
		check(themes.ReadAll()&&themes.Drawing.Whiteboard.DefaultTheme.load()==defaultTheme,"missing theme keeps green blank on an existing configuration");
		for(const auto rgb:{0x123B32u,0x172A46u,0x000000u,0xFFFFFFu,0xE5E7EBu,0xF5F1E6u,0xABCDEFu})
		for(const std::uint32_t pattern:{0u,1u,2u}){
			(void)themes.SetWhiteboardThemeDefault(rgb,pattern);
			check(!themes.SetWhiteboardThemeDefault(rgb,pattern),"unchanged theme preference does not request a write");
			const auto upload=themes.GetUploadInfo();Inkeys::Config frozenTheme;frozenTheme=themes;
			(void)themes.SetWhiteboardThemeDefault(rgb^0xFFFFFF,pattern==2?0:pattern+1);
			check(themes.GetUploadInfo()==upload&&frozenTheme.Drawing.Whiteboard.DefaultTheme.load()==WhiteboardThemePreference{rgb,pattern}
				&&frozenTheme.Write(),"frozen FIFO payload owns both NoUpload theme fields");
			Inkeys::Config restarted;
			check(restarted.ReadAll()&&restarted.Drawing.Whiteboard.DefaultTheme.load()==WhiteboardThemePreference{rgb,pattern},
				"new Config instance reloads the complete last selected background and pattern");
			const auto json=ReadJson(file)["Drawing"]["Whiteboard"]["DefaultTheme"];
			check(json["BackgroundRgb"].isUInt()&&json["BackgroundRgb"].asUInt()==rgb&&json["Pattern"].isUInt()&&json["Pattern"].asUInt()==pattern,
				"theme serializes as two exact RGB and pattern integers");
		}
		Json::Value validTheme(Json::objectValue);validTheme["BackgroundRgb"]=0xFFFFFF;validTheme["Pattern"]=2;
		for(const char* field:{"BackgroundRgb","Pattern"}){
			std::vector<Json::Value> invalids{Json::Value(),Json::Value(true),Json::Value(-1),Json::Value(1.0),Json::Value("1"),
				Json::Value(Json::arrayValue),Json::Value(Json::objectValue),Json::Value(Json::UInt64(0x100000000ULL))};
			invalids.emplace_back(std::string_view(field)=="Pattern"?3:0x1000000);
			for(const auto& invalidTheme:invalids){
				auto document=Json::Value(Json::objectValue);auto theme=validTheme;theme[field]=invalidTheme;
				document["Drawing"]["Whiteboard"]["DefaultTheme"]=theme;writeThemeDocument(document);
				check(themes.ReadAll()&&themes.Drawing.Whiteboard.DefaultTheme.load()==defaultTheme,"invalid theme component defaults the whole pair without narrowing or coercion");
				(void)themes.SetWhiteboardThemeDefault(0xFFFFFF,2);themes.UI.Bar.Zoom2=1.25;
				check(themes.ReadMini({"Drawing.Whiteboard.DefaultTheme"})&&themes.Drawing.Whiteboard.DefaultTheme.load()==defaultTheme
					&&themes.UI.Bar.Zoom2.load()==1.25,"Mini theme validation keeps unrelated settings untouched");
			}
			auto incomplete=validTheme;incomplete.removeMember(field);Json::Value document(Json::objectValue);
			document["Drawing"]["Whiteboard"]["DefaultTheme"]=incomplete;writeThemeDocument(document);
			check(themes.ReadAll()&&themes.Drawing.Whiteboard.DefaultTheme.load()==defaultTheme,"partial theme never combines disk and default components");
		}
		(void)themes.SetWhiteboardThemeDefault(0xFFFFFF,2);
		check(!themes.SetWhiteboardThemeDefault(0x1000000,0)&&!themes.SetWhiteboardThemeDefault(0,3)
			&&themes.Drawing.Whiteboard.DefaultTheme.load()==WhiteboardThemePreference{0xFFFFFF,2},"invalid runtime preference cannot replace the last successful choice");
		themes.ResetToDefaults();check(themes.Drawing.Whiteboard.DefaultTheme.load()==defaultTheme,"reset restores the green blank theme default");
	}
	{
		// 平移诊断是独立、默认关闭的产品开关；真实配置往返不能误启用其他控制台。
		const auto writePanDocument = [&](const Json::Value& document)
		{
			std::ofstream output(file, std::ios::binary | std::ios::trunc);
			Json::StreamWriterBuilder writer;
			output << Json::writeString(writer, document);
			check(output.good(), "pan diagnostic fixture writes isolated main.json");
		};
		Inkeys::Config pan;
		writePanDocument(Json::Value(Json::objectValue));
		check(pan.ReadAll() && !pan.Experimental.Inkeys3.ConsoleOutput.CanvasPan.load(),
			"pan diagnostics default off when key is missing");
		const auto upload = pan.GetUploadInfo();
		for (const bool enabled : { true, false })
		{
			pan.Experimental.Inkeys3.ConsoleOutput.CanvasPan = enabled;
			Inkeys::Config frozen; frozen = pan;
			pan.Experimental.Inkeys3.ConsoleOutput.CanvasPan = !enabled;
			check(frozen.Experimental.Inkeys3.ConsoleOutput.CanvasPan.load() == enabled &&
				frozen.GetUploadInfo() == upload && frozen.Write(), "pan flag frozen copy and NoUpload write");
			const auto saved = ReadJson(file)["Experimental"]["Inkeys3"]["ConsoleOutput"]["CanvasPan"];
			check(saved.isBool() && saved.asBool() == enabled, "pan flag serializes as exact bool");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && restarted.Experimental.Inkeys3.ConsoleOutput.CanvasPan.load() == enabled &&
				!restarted.Experimental.Inkeys3.ConsoleOutput.Cursor.load() &&
				!restarted.Experimental.Inkeys3.ConsoleOutput.Draw3.load(), "pan restart is independent of other consoles");
			restarted.UI.Bar.Zoom2 = 1.25;
			restarted.Experimental.Inkeys3.ConsoleOutput.CanvasPan = !enabled;
			check(restarted.ReadMini({ "Experimental.Inkeys3.ConsoleOutput.CanvasPan" }) &&
				restarted.Experimental.Inkeys3.ConsoleOutput.CanvasPan.load() == enabled &&
				restarted.UI.Bar.Zoom2.load() == 1.25, "pan Mini loads only the selected flag");
		}
		for (const auto& invalid : { Json::Value(), Json::Value(1), Json::Value(1.0),
			Json::Value("true"), Json::Value(Json::arrayValue), Json::Value(Json::objectValue) })
		{
			Json::Value document(Json::objectValue);
			document["Experimental"]["Inkeys3"]["ConsoleOutput"]["CanvasPan"] = invalid;
			writePanDocument(document);
			pan.Experimental.Inkeys3.ConsoleOutput.CanvasPan = true;
			check(pan.ReadAll() && !pan.Experimental.Inkeys3.ConsoleOutput.CanvasPan.load(),
				"invalid pan diagnostic type defaults off without coercion");
		}
		pan.Experimental.Inkeys3.ConsoleOutput.CanvasPan = true;
		pan.ResetToDefaults();
		check(!pan.Experimental.Inkeys3.ConsoleOutput.CanvasPan.load(), "reset disables pan diagnostics");
	}
	{
		// 惯性主/子偏好均经真实 schema 和磁盘往返，不能以单独默认 struct 代替。
		constexpr std::array<bool, 6> defaults{ true, false, true, true, true, false };
		const std::array<const char*, 6> names{ "Enabled", "Mouse", "Touchpad", "Touch", "Pen", "PenTail" };
		const auto values = [](const Inkeys::Config& config) {
			const auto& options = config.Drawing.Whiteboard.PanInertia;
			return std::array<bool, 6>{ options.Enabled.load(), options.Mouse.load(), options.Touchpad.load(),
				options.Touch.load(), options.Pen.load(), options.PenTail.load() };
		};
		const auto assign = [](Inkeys::Config& config, const std::array<bool, 6>& value) {
			auto& options = config.Drawing.Whiteboard.PanInertia;
			options.Enabled = value[0]; options.Mouse = value[1]; options.Touchpad = value[2];
			options.Touch = value[3]; options.Pen = value[4]; options.PenTail = value[5];
		};
		const auto writeDocument = [&](const Json::Value& document) {
			std::ofstream output(file, std::ios::binary | std::ios::trunc);
			Json::StreamWriterBuilder writer; output << Json::writeString(writer, document);
			check(output.good(), "pan inertia fixture writes isolated configuration");
		};
		Inkeys::Config pan;
		writeDocument(Json::Value(Json::objectValue));
		check(pan.ReadAll() && values(pan) == defaults, "missing inertia preferences use all six product defaults");
		const auto upload = pan.GetUploadInfo();
		for (const unsigned mask : { 0u, 63u, 1u, 2u, 4u, 8u, 16u, 32u, 29u })
		{
			std::array<bool, 6> expected{}, opposite{};
			for (size_t index = 0; index < expected.size(); ++index) {
				expected[index] = (mask & (1u << index)) != 0; opposite[index] = !expected[index];
			}
			assign(pan, expected);
			Inkeys::Config frozen; frozen = pan; assign(pan, opposite);
			check(values(frozen) == expected && frozen.GetUploadInfo() == upload && frozen.Write(),
				"inertia frozen copy preserves independent preferences and NoUpload metadata");
			const auto saved = ReadJson(file)["Drawing"]["Whiteboard"]["PanInertia"];
			for (size_t index = 0; index < names.size(); ++index)
				check(saved[names[index]].isBool() && saved[names[index]].asBool() == expected[index],
					"inertia leaves serialize as exact independent bools");
			Inkeys::Config restarted;
			check(restarted.ReadAll() && values(restarted) == expected,
				"inertia restart retains selected devices even while the master is off");
			for (size_t index = 0; index < names.size(); ++index)
			{
				assign(restarted, opposite); restarted.UI.Bar.Zoom2 = 1.25;
				const std::string path = std::string("Drawing.Whiteboard.PanInertia.") + names[index];
				auto miniExpected = opposite; miniExpected[index] = expected[index];
				check(restarted.ReadMini({ path }) && values(restarted) == miniExpected && restarted.UI.Bar.Zoom2.load() == 1.25,
					"inertia ReadMini changes only the selected leaf and preserves unrelated state");
			}
		}
		for (size_t index = 0; index < names.size(); ++index)
			for (const auto& invalid : { Json::Value(), Json::Value(1), Json::Value(1.0),
				Json::Value("true"), Json::Value(Json::arrayValue), Json::Value(Json::objectValue) })
			{
				Json::Value document(Json::objectValue);
				document["Drawing"]["Whiteboard"]["PanInertia"][names[index]] = invalid;
				writeDocument(document); assign(pan, { false, true, false, false, false, true });
				check(pan.ReadAll() && values(pan) == defaults, "invalid inertia leaf falls back without bool coercion");
			}
		assign(pan, { false, true, false, false, false, true }); pan.ResetToDefaults();
		check(values(pan) == defaults, "inertia reset restores master and every device default");
	}
	TestCanvasCacheTiers(failures);
	TestCanvasCacheConfig(file, failures);
	TestBarLayoutFiles(file, failures);
	std::cout << "Config metadata tests: " << failures << " failures\n";
	return failures;
}

INKEYS_SUITE("config-metadata", "[pure][platform][config]", RunConfigMetadataTests);
