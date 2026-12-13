module;

#include "../../IdtMain.h"
#include "../../IdtI18n.h"
#include "../../IdtStart.h"
#include "../Log/Log.h"

#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

module Inkeys.Plugin.Host;

import Inkeys.Other.Config;
import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;
import Inkeys.Plugin.Guard;
import Inkeys.Plugin.Runtime;
import Inkeys.Plugin.BarCatalog;
import Inkeys.Plugin.Settings;

namespace Inkeys::Plugin::Host
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr std::uint32_t ShutdownTimeoutMs = 3000; // 远小于宿主 15 秒的外部退出监督

		// 保护 entries、developerEntry、skip、view。视图以 shared_ptr 发布，读的一方只拷贝指针。
		std::mutex hostMutex;
		std::vector<CatalogEntry> entries;          // 最近一次扫描的结果
		std::optional<CatalogEntry> developerEntry; // 本次开发加载的插件
		SkipReason skip = SkipReason::None;
		bool scanned = false;
		std::shared_ptr<const View> view = std::make_shared<View>();
		std::uint64_t viewRevision = 0;
		std::atomic<bool> rescanRunning{ false };
		std::atomic<bool> runtimeStarted{ false };

		std::string Narrow(std::wstring_view text)
		{
			if (text.empty()) return {};
			const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
			if (length <= 0) return {};
			std::string narrow(static_cast<std::size_t>(length), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), length, nullptr, nullptr);
			return narrow;
		}

		// 清单里的文字是不可信输入：进界面之前按字节数截断，截断点落在 UTF-8 字符边界上。
		std::string Clip(const std::string& text, std::size_t maxBytes)
		{
			if (text.size() <= maxBytes) return text;
			std::size_t end = maxBytes;
			while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
			return text.substr(0, end) + "...";
		}

		fs::path PluginRoot()
		{
			// pluginPath 以反斜杠结尾（...\Inkeys\Plugin\），去掉结尾以便取父目录与拼接。
			std::wstring root = pluginPath;
			while (!root.empty() && (root.back() == L'\\' || root.back() == L'/')) root.pop_back();
			return fs::path(root);
		}

		Architecture HostArchitecture() noexcept
		{
#if defined(_M_ARM64)
			return Architecture::Arm64;
#elif defined(_M_X64)
			return Architecture::X64;
#else
			return Architecture::X86;
#endif
		}

		HostEnvironment Environment()
		{
			HostEnvironment environment;
			// 宿主版本串形如 3.0.0-20261109a，取数字部分。解析失败时按 0.0.0 处理，
			// 这样声明了最低宿主版本的插件都不会被加载，而不是被误放行。
			environment.hostVersion = ParseVersion(Narrow(editionDate), true).value_or(Version{});
			environment.abiVersion = HostAbiVersion();
			environment.architecture = HostArchitecture();
			environment.managedSupported = false;
			return environment;
		}

		std::wstring CurrentLanguage()
		{
			return I18n::locale().code;
		}

		void WriteLog(LogLevel level, std::wstring_view text) noexcept
		{
			Inkeys::Log::Level mapped = Inkeys::Log::Level::Info;
			switch (level)
			{
			case LogLevel::Debug: mapped = Inkeys::Log::Level::Debug; break;
			case LogLevel::Warn: mapped = Inkeys::Log::Level::Warn; break;
			case LogLevel::Error: mapped = Inkeys::Log::Level::Error; break;
			default: break;
			}
			Inkeys::Log::Write(mapped, Inkeys::Log::Module::Plugin, text);
		}

		// 把运行时与配置的现状合成一份给设置页的视图。调用方须持有 hostMutex。
		void PublishViewLocked()
		{
			auto next = std::make_shared<View>();
			next->moduleEnabled = Inkeys::config.PlugIn.ThirdParty.Enable;
			next->skip = skip;
			next->scanned = scanned;
			next->root = PluginRoot().wstring();
			next->revision = ++viewRevision;

			const std::vector<std::string> enabledIds = Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot();
			const std::set<std::string> enabled(enabledIds.begin(), enabledIds.end());
			const std::vector<std::string> records = Inkeys::config.PlugIn.ThirdParty.AutoDisabled.Snapshot();
			const std::vector<RunStatus> running = RuntimeSnapshot();
			const std::string language = Narrow(CurrentLanguage());

			const auto makeItem = [&](const CatalogEntry& entry, bool developer)
			{
				ViewItem item;
				item.id = entry.id;
				item.directory = entry.directory.wstring();
				item.developer = developer;
				item.enabled = enabled.contains(entry.id);
				item.blocker = entry.blocker;
				item.manifestError = entry.manifestError;
				item.detail = entry.detail;
				if (entry.manifest)
				{
					const Manifest& manifest = *entry.manifest;
					const LocalizedText text = LocalizedTextFor(manifest, language);
					item.name = Clip(text.name, 96);
					item.description = Clip(text.description, 600);
					// 只取名字，用顿号连接；邮箱任何界面都不显示，不放进视图。
					for (const Author& author : manifest.authors)
					{
						if (!item.author.empty()) item.author += "、";
						item.author += Clip(author.name, 64);
					}
					item.author = Clip(item.author, 240);
					// 网址不截断：截出来的半截网址不能用。过长的直接不显示。
					if (manifest.url.size() <= 300) item.url = manifest.url;
					item.version = FormatVersion(manifest.version);
					item.sdk = FormatVersion(manifest.sdk);
					if (manifest.minHostVersion) item.minHostVersion = FormatVersion(*manifest.minHostVersion);
					for (const std::string& capability : manifest.capabilities)
					{
						if (item.capabilities.size() >= 32) break;
						item.capabilities.push_back(Clip(capability, 96));
					}
				}
				if (item.name.empty()) item.name = entry.id;

				const auto status = std::find_if(running.begin(), running.end(), [&](const RunStatus& candidate)
					{ return candidate.id == entry.id && candidate.developer == developer; });
				const auto record = FindDisableRecord(records, entry.id);

				// 状态的优先级：本次运行的实际结果 > 自动禁用记录 > 清单层面的阻塞 > 配置里的启用状态。
				if (status != running.end())
				{
					item.runState = status->state;
					item.code = status->code;
					if (!status->detail.empty()) item.detail = status->detail;
					if (status->state == RunState::Loaded || status->state == RunState::Stopped) item.state = ItemState::Loaded;
					else if (status->state == RunState::Quarantined) item.state = ItemState::Quarantined;
					else item.state = ItemState::RuntimeFailed;
				}
				else if (!developer && record && !item.enabled) item.state = ItemState::AutoDisabled;
				else if (entry.blocker != Blocker::None) item.state = ItemState::Blocked;
				else if (item.enabled) item.state = ItemState::PendingRestart;
				else item.state = ItemState::Disabled;

				if (!developer && record)
				{
					item.disableReason = record->reason;
					item.disableDetail = record->detail;
				}
				return item;
			};

			if (developerEntry) next->items.push_back(makeItem(*developerEntry, true));
			for (const CatalogEntry& entry : entries) next->items.push_back(makeItem(entry, false));
			view = std::move(next);
		}

		// 自动禁用一批插件：只改内存里的配置，返回是否有变化。调用方须持有 hostMutex——
		// 启用列表的“读出、修改、写回”在插件线程与设置线程上都会发生，必须串行。写盘由调用方在锁外做。
		bool DisableInConfigLocked(const std::vector<DisableRecord>& records)
		{
			if (records.empty()) return false;
			std::vector<std::string> enabledIds = Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot();
			std::vector<std::string> stored = Inkeys::config.PlugIn.ThirdParty.AutoDisabled.Snapshot();
			bool changed = false;
			for (const DisableRecord& record : records) changed |= ApplyAutoDisable(enabledIds, stored, record);
			if (!changed) return false;
			Inkeys::config.PlugIn.ThirdParty.Enabled.Replace(std::move(enabledIds));
			Inkeys::config.PlugIn.ThirdParty.AutoDisabled.Replace(std::move(stored));
			return true;
		}

		// 运行期隔离后的回调，在出错插件的工作线程上执行。
		void AutoDisable(const DisableRecord& record) noexcept
		{
			try
			{
				bool changed = false;
				{
					std::scoped_lock lock(hostMutex);
					changed = DisableInConfigLocked({ record });
					PublishViewLocked();
				}
				// 自动禁用必须落盘：否则下次启动还会再加载这个插件。
				if (changed) (void)Inkeys::config.Write();
			}
			catch (...) {}
		}

		// 插件不再运行（已停止、已隔离、加载或启动失败）时的清理。可能在该插件的工作线程上，
		// 也可能在退出流程的主线程上执行；这里只动纯数据的目录，不写日志、不碰界面。
		void PluginStopped(std::string_view pluginId) noexcept
		{
			try
			{
				(void)GlobalBarCatalog().RemovePlugin(pluginId);
				// 设置项：清掉它在运行期设的“是否可用”与说明文字，取值保留。
				GlobalSettingsStore().ResetRuntimeState(pluginId);
			}
			catch (...) {}
		}

		// 读入一个插件的设置项声明与取值。要读盘：只在启动序列与后台扫描线程上调用。
		// pin：本次运行要加载它——声明与取值以这次读到的为准，之后的重新扫描不再重读。
		void LoadSettings(const CatalogEntry& entry, bool pin)
		{
			if (!entry.manifest) return;
			// 这条路径在启动序列上会被直接调用：读盘或解析里任何没料到的异常都不能让宿主启动失败。
			try
			{
				const auto outcome = GlobalSettingsStore().LoadFromDisk(entry.id, entry.directory, entry.manifest->settings, pin);
				// 声明作废不影响插件加载：详情页显示一条说明，这里记一条日志（只在真的读了盘的那一次记）。
				if (outcome.reloaded && outcome.error != SettingsDeclarationError::None)
					Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 的设置项声明不可用（原因 {}）：{}",
						entry.id, static_cast<int>(outcome.error), outcome.detail);
			}
			catch (...)
			{
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "读取插件 {} 的设置项时出错，本次按没有设置项处理", entry.id);
			}
		}

		// 扫描并把依赖问题写进目录表（只用于展示，不影响已经在运行的插件）。
		std::vector<CatalogEntry> ScanForDisplay(const fs::path& root)
		{
			std::vector<CatalogEntry> scanned = ScanPlugins(root, Environment());
			(void)PlanLoad(scanned, Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot());
			return scanned;
		}
	}

	Arguments ReadCommandLine()
	{
		Arguments arguments;
		int count = 0;
		LPWSTR* values = CommandLineToArgvW(GetCommandLineW(), &count);
		if (!values) return arguments;
		for (int index = 1; index < count; ++index)
		{
			if (CompareStringOrdinal(values[index], -1, SafeModeArgument, -1, TRUE) == CSTR_EQUAL) arguments.safeMode = true;
			else if (CompareStringOrdinal(values[index], -1, DeveloperDirectoryArgument, -1, TRUE) == CSTR_EQUAL && index + 1 < count)
				arguments.developerDirectory = values[++index];
		}
		LocalFree(values);
		return arguments;
	}

	void Initialize(bool crashRestart, bool suppress)
	{
		// 启动序列要求本次不碰插件（内部的启动失败隔离子进程）：连上次会话的记录也不消费，留给正常启动处理。
		if (suppress)
		{
			std::scoped_lock lock(hostMutex);
			PublishViewLocked();
			return;
		}
		const fs::path root = PluginRoot();
		const Arguments arguments = ReadCommandLine();

		// 一、处理上次会话留下的故障记录。即使总开关已关也要做：把该禁用的禁用掉，并清掉记录文件。
		const PreviousSession previous = TakePreviousSession(root);
		GuardInputs inputs;
		inputs.interruptedIds = previous.interruptedIds;
		inputs.faultPluginId = previous.faultPluginId;
		inputs.faultDetail = previous.faultDetail;
		inputs.crashRestart = crashRestart;
		inputs.safeMode = arguments.safeMode;
		const GuardDecision decision = EvaluateGuard(inputs);
		for (const DisableRecord& record : decision.disable)
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 因上次运行出错被自动禁用（原因 {}）：{}",
				record.id, static_cast<int>(record.reason), record.detail);
		bool disabledAny = false;
		{
			std::scoped_lock lock(hostMutex);
			disabledAny = DisableInConfigLocked(decision.disable);
		}
		if (disabledAny) (void)Inkeys::config.Write();

		const bool moduleEnabled = Inkeys::config.PlugIn.ThirdParty.Enable;
		{
			std::scoped_lock lock(hostMutex);
			skip = moduleEnabled ? decision.skip : SkipReason::None;
		}
		// 总开关关闭：不扫描、不加载，启动路径上到此为止。列表等用户打开插件页时再扫描。
		if (!moduleEnabled)
		{
			if (!arguments.developerDirectory.empty())
			{
				// 开发者按 F5 却什么都没发生时，这条提示是唯一的线索：同时写日志与调试器输出。
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "开发加载被忽略：插件模块总开关未打开，请先在设置的“插件”页启用第三方插件");
				OutputDebugStringW(L"[Inkeys] 开发加载被忽略：插件模块总开关未打开，请先在设置的“插件”页启用第三方插件。\n");
			}
			std::scoped_lock lock(hostMutex);
			PublishViewLocked();
			return;
		}
		if (decision.skip != SkipReason::None)
		{
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "本次启动不加载任何插件（原因 {}）", static_cast<int>(decision.skip));
			std::scoped_lock lock(hostMutex);
			PublishViewLocked();
			return;
		}

		// 二、应用暂存的新版本（必须在加载之前），再扫描。
		const HostEnvironment environment = Environment();
		{
			std::error_code error;
			fs::directory_iterator iterator(root, fs::directory_options::skip_permission_denied, error);
			for (const fs::directory_iterator end; !error && iterator != end; iterator.increment(error))
			{
				std::error_code ignored;
				if (!iterator->is_directory(ignored)) continue;
				std::string detail;
				const StagedResult result = ApplyStagedUpdate(iterator->path(), detail);
				if (result == StagedResult::Nothing) continue;
				Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "插件目录 {} 的暂存更新：结果 {} {}",
					Narrow(iterator->path().filename().wstring()), static_cast<int>(result), detail);
			}
		}
		std::vector<CatalogEntry> found = ScanPlugins(root, environment);
		const std::vector<std::string> order = PlanLoad(found, Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot());

		// 三、组装加载请求：先是按依赖顺序排好的已启用插件，最后是开发加载的那一个。
		std::vector<LoadRequest> requests;
		for (const std::string& id : order)
		{
			const auto entry = std::find_if(found.begin(), found.end(), [&id](const CatalogEntry& candidate) { return candidate.id == id; });
			if (entry == found.end() || !entry->hasCode || entry->entryPath.empty()) continue;
			requests.push_back({ entry->id, entry->directory, entry->entryPath, false });
		}
		std::optional<CatalogEntry> developer;
		if (!arguments.developerDirectory.empty())
		{
			// 命令行给的可能是相对路径；后面要交给 LoadLibraryExW，先转成绝对路径。
			std::error_code absoluteError;
			fs::path developerDirectory = fs::absolute(fs::path(arguments.developerDirectory), absoluteError);
			if (absoluteError) developerDirectory = fs::path(arguments.developerDirectory);
			developerDirectory.make_preferred();
			developer = InspectPluginDirectory(developerDirectory, environment);
			if (!developer)
				Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "开发加载失败：目录名不是合法的插件 ID：{}", Narrow(arguments.developerDirectory));
			else if (developer->blocker != Blocker::None || !developer->hasCode)
				Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "开发加载失败：插件 {} 不可加载（原因 {}）{}",
					developer->id, static_cast<int>(developer->blocker), developer->detail);
			else
			{
				// 同一个 ID 已作为普通插件排进来时，以开发目录为准。
				std::erase_if(requests, [&](const LoadRequest& request) { return request.id == developer->id; });
				requests.push_back({ developer->id, developer->directory, developer->entryPath, true });
			}
		}

		RuntimeOptions options;
		options.root = root;
		options.hostVersion = environment.hostVersion;
		options.hostVersionString = editionDate;
		options.architecture = environment.architecture;
		const IdtSysVersionStruct system = GetWindowsVersion();
		options.osMajor = static_cast<std::uint32_t>(system.majorVersion);
		options.osMinor = static_cast<std::uint32_t>(system.minorVersion);
		options.osBuild = static_cast<std::uint32_t>(system.buildNumber);
		options.languageTag = CurrentLanguage;
		options.log = WriteLog;
		options.autoDisable = AutoDisable;
		options.pluginStopped = PluginStopped;

		// 四、读入设置项的声明与取值。要加载的插件在启动回调里就会读设置，所以必须先于运行时启动。
		// 启动路径上只读本次要加载的那些；其余插件等用户打开插件页时由后台扫描读入。
		// 开发加载的那一个先登记：同一个 ID 还有普通目录时，以正在运行的那一份为准。
		const auto requested = [&requests](const std::string& id, bool developerLoad)
		{
			return std::any_of(requests.begin(), requests.end(), [&](const LoadRequest& request)
				{ return request.id == id && request.developer == developerLoad; });
		};
		if (developer) LoadSettings(*developer, requested(developer->id, true));
		for (const CatalogEntry& entry : found)
			if (requested(entry.id, false)) LoadSettings(entry, true);

		Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "插件模块已启用：发现 {} 个插件目录，本次加载 {} 个", found.size(), requests.size());
		{
			std::scoped_lock lock(hostMutex);
			entries = std::move(found);
			developerEntry = std::move(developer);
			scanned = true;
		}
		StartRuntime(options, requests);
		runtimeStarted.store(true, std::memory_order_release);
		std::scoped_lock lock(hostMutex);
		PublishViewLocked();
	}

	void NotifyReady() noexcept
	{
		if (runtimeStarted.load(std::memory_order_acquire)) Inkeys::Plugin::NotifyReady();
	}

	void Shutdown() noexcept
	{
		if (runtimeStarted.load(std::memory_order_acquire)) ShutdownRuntime(ShutdownTimeoutMs);
	}

	std::shared_ptr<const View> Snapshot()
	{
		std::scoped_lock lock(hostMutex);
		return view;
	}

	void RequestRescan()
	{
		bool expected = false;
		if (!rescanRunning.compare_exchange_strong(expected, true)) return;
		try
		{
			// 读盘放在一次性的后台线程里；设置页所在的渲染线程不做文件操作。
			std::thread([]
			{
				try
				{
					std::vector<CatalogEntry> found = ScanForDisplay(PluginRoot());
					// 设置项的声明与取值也在这条线程上读入，没加载的插件同样可以在设置页查看和修改。
					// 已登记且声明没变的不会重读，内存里的取值保持不变。
					for (const CatalogEntry& entry : found) LoadSettings(entry, false);
					std::scoped_lock lock(hostMutex);
					entries = std::move(found);
					scanned = true;
					PublishViewLocked();
				}
				catch (...) {}
				rescanRunning.store(false, std::memory_order_release);
			}).detach();
		}
		catch (...) { rescanRunning.store(false, std::memory_order_release); }
	}

	bool SetModuleEnabled(bool enabled)
	{
		if (static_cast<bool>(Inkeys::config.PlugIn.ThirdParty.Enable) == enabled) return false;
		Inkeys::config.PlugIn.ThirdParty.Enable = enabled;
		std::scoped_lock lock(hostMutex);
		PublishViewLocked();
		return true;
	}

	bool SetPluginEnabled(const std::string& id, bool enabled)
	{
		if (!IsValidPluginId(id)) return false;
		// 整个“读出、修改、写回”在 hostMutex 下进行，与插件线程上的自动禁用串行，
		// 否则这里可能把刚被隔离的插件又写回启用列表。
		std::scoped_lock lock(hostMutex);
		std::vector<std::string> enabledIds = Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot();
		std::vector<std::string> records = Inkeys::config.PlugIn.ThirdParty.AutoDisabled.Snapshot();
		const auto found = std::find(enabledIds.begin(), enabledIds.end(), id);
		bool changed = false;
		if (enabled && found == enabledIds.end()) { enabledIds.push_back(id); changed = true; }
		if (!enabled && found != enabledIds.end()) { enabledIds.erase(found); changed = true; }
		// 用户手动重新启用：之前的自动禁用记录不再有意义。
		if (enabled) changed |= ClearDisableRecord(records, id);
		if (!changed) return false;
		Inkeys::config.PlugIn.ThirdParty.Enabled.Replace(std::move(enabledIds));
		Inkeys::config.PlugIn.ThirdParty.AutoDisabled.Replace(std::move(records));
		// 依赖关系随启用列表变化，重算一遍展示用的阻塞原因。
		for (CatalogEntry& entry : entries)
			if (entry.blocker == Blocker::DependencyMissing || entry.blocker == Blocker::DependencyTooOld
				|| entry.blocker == Blocker::DependencyCycle) { entry.blocker = Blocker::None; entry.detail.clear(); }
		(void)PlanLoad(entries, Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot());
		PublishViewLocked();
		return true;
	}

	bool SetPluginSetting(const std::string& pluginId, const std::string& itemId, const SettingValue& value)
	{
		bool changed = false;
		if (GlobalSettingsStore().Set(pluginId, itemId, value, &changed) != SettingsResult::Ok || !changed) return false;
		// 插件没在运行（未启用、未加载、已停用）时通知不出去；值照样保存，它下次加载时读到。
		(void)NotifySettingChanged(pluginId, itemId);
		return true;
	}

	void ClickPluginSettingButton(const std::string& pluginId, const std::string& itemId)
	{
		(void)NotifySettingButton(pluginId, itemId);
	}

	bool FlushPluginSettings(const std::string& pluginId) noexcept
	{
		try
		{
			if (GlobalSettingsStore().Flush(pluginId)) return true;
			// 内存里的值不受影响，本次运行里照常生效；下一次保存时会再试。
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 的设置项取值没能写盘", pluginId);
		}
		catch (...) {}
		return false;
	}
}
