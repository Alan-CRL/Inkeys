module;

#include "../../IdtMain.h"
#include "../../IdtI18n.h"
#include "../../IdtStart.h"
#include "../Log/Log.h"
#include "abi.h"

#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <map>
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
import Inkeys.Plugin.Policy;
import Inkeys.Plugin.Builtin;
import Inkeys.Plugin.LogFile;
import Inkeys.Plugin.Indicators;
import Inkeys.Window;

namespace Inkeys::Plugin::Host
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr std::uint32_t ShutdownTimeoutMs = 3000; // 远小于宿主 15 秒的外部退出监督

		// 保护 builtinEntries、entries、developerEntry、skip、view。视图以 shared_ptr 发布，读的一方只拷贝指针。
		std::mutex hostMutex;
		std::vector<CatalogEntry> builtinEntries;   // 内置插件（启动时由资源里的清单判定，此后不变）
		std::vector<CatalogEntry> entries;          // 最近一次扫描的结果
		std::optional<CatalogEntry> developerEntry; // 本次开发加载的插件
		// 清单图标（扫描时读入，发布视图时只拷贝指针）：目录条目按插件目录的完整路径，开发加载的另存一份。受 hostMutex 保护。
		std::map<std::wstring, BarIcon> entryIcons;
		std::optional<BarIcon> developerIcon;
		SkipReason skip = SkipReason::None;
		bool scanned = false;
		std::shared_ptr<const View> view = std::make_shared<View>();
		std::uint64_t viewRevision = 0;
		// 本次启动时暂存更新没能回滚的目录（目录名、失败原因）：本次运行里不加载，插件页显示原因。受 hostMutex 保护。
		std::vector<std::pair<std::string, std::string>> incompleteUpdates;
		// 本次启动时暂存更新被拒绝或已回滚的目录（目录名、原因）：仍用旧版本，插件页给一条信息级说明。受 hostMutex 保护。
		std::vector<std::pair<std::string, std::string>> skippedUpdates;
		std::atomic<bool> rescanRunning{ false };
		std::atomic<bool> rescanRequested{ false };
		std::atomic<bool> runtimeStarted{ false };
		// 扫描的序号：后开始的扫描结果才能覆盖先开始的（后台扫描与安装、卸载后的扫描可能并发）。受 hostMutex 保护。
		std::uint64_t scanSerial = 0;
		std::uint64_t publishedScanSerial = 0;

		// 内置第三方插件在磁盘上的情况（扫描时求出）。受 hostMutex 保护。
		struct BundledState
		{
			std::string id;
			CatalogEntry placeholder;              // 由自带清单判定，未安装时的占位条目用它
			std::optional<Version> version;        // 自带版本
			bool pendingUpdate = false;            // 插件目录里有 .staged
			bool pendingUninstall = false;         // 插件目录里有卸载标记
			std::optional<BarIcon> icon;           // 自带清单的图标（来自宿主资源），未安装时的占位条目用它
		};
		std::vector<BundledState> bundledStates;
		// 正在安装、卸载、升级或降级的内置第三方插件。受 hostMutex 保护。
		std::set<std::string> packageBusyIds;

		// 卸载标记：插件运行中被卸载时写在它的目录里，内容是 keep-data 或 remove-data；下次启动时在加载之前处理。
		constexpr wchar_t UninstallMarkerName[] = L".uninstall";
		constexpr char UninstallKeepData[] = "keep-data";
		constexpr char UninstallRemoveData[] = "remove-data";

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
			// 托管插件跑在 .NET 10 上，它只支持 Windows 10 1607 及以上：更早的系统（含 Windows 7、8、8.1）一律判“系统不支持”，不尝试加载。
			environment.managedSupported = GetWindowsVersion().majorVersion >= 10;
			return environment;
		}

		std::wstring CurrentLanguage()
		{
			return I18n::locale().code;
		}

		Inkeys::Log::Level MapLevel(LogLevel level) noexcept
		{
			switch (level)
			{
			case LogLevel::Debug: return Inkeys::Log::Level::Debug;
			case LogLevel::Warn: return Inkeys::Log::Level::Warn;
			case LogLevel::Error: return Inkeys::Log::Level::Error;
			default: return Inkeys::Log::Level::Info;
			}
		}
		void WriteLog(LogLevel level, std::wstring_view text) noexcept
		{
			Inkeys::Log::Write(MapLevel(level), Inkeys::Log::Module::Plugin, text);
		}
		// 插件自己的日志文件沿用设置里的日志等级（立即生效）与清理规则（下次加载时生效）。
		bool PluginLogEnabled(LogLevel level) noexcept { return Inkeys::Log::Enabled(MapLevel(level)); }
		LogRetention PluginLogRetention() noexcept
		{
			const auto& logging = Inkeys::config.Application.Logging;
			return { logging.RetentionDays.load(), logging.MaxSizeMB.load() };
		}
		std::string ManifestVersionText(const CatalogEntry& entry)
		{
			return entry.manifest ? FormatVersion(entry.manifest->version) : std::string();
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

			const auto makeItem = [&](const CatalogEntry& entry, bool developer, bool builtin)
			{
				ViewItem item;
				item.id = entry.id;
				item.directory = entry.directory.wstring();
				item.developer = developer;
				item.builtin = builtin;
				// 与内置插件同 ID 的第三方或开发目录（不区分大小写，不看 blocker）：它的设置取值归内置插件，详情页不给编辑。
				item.builtinIdTaken = !builtin && FindBuiltinPlugin(entry.id) != nullptr;
				// 本次启动时这个目录的暂存更新没有应用（目录名与 ID 按不区分大小写比较）。
				if (!builtin && !developer)
					for (const auto& [directoryName, reason] : skippedUpdates)
						if (_stricmp(directoryName.c_str(), entry.id.c_str()) == 0) { item.updateSkipped = true; item.updateSkippedDetail = reason; }
				// 内置插件没有启用开关，始终视为启用。
				item.enabled = builtin || enabled.contains(entry.id);
				item.blocker = entry.blocker;
				item.manifestError = entry.manifestError;
				item.detail = entry.detail;
				if (entry.manifest)
				{
					const Manifest& manifest = *entry.manifest;
					const LocalizedText text = LocalizedTextFor(manifest, language);
					item.name = Clip(text.name, 96);
					item.description = Clip(text.description, 600);
					// 只取名字，用英文逗号加空格连接（用户 2026-12-14）；邮箱任何界面都不显示，不放进视图。
					for (const Author& author : manifest.authors)
					{
						if (!item.author.empty()) item.author += ", ";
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
				// 内置插件的卡片用宿主自己的图标；其余按扫描时读入的清单图标。
				if (developer) item.icon = developerIcon;
				else if (!builtin)
					if (const auto icon = entryIcons.find(entry.directory.wstring()); icon != entryIcons.end()) item.icon = icon->second;

				// 与内置插件同名的第三方目录不会被加载，按 builtin 区分，免得它显示成内置插件的运行状态。
				const auto status = std::find_if(running.begin(), running.end(), [&](const RunStatus& candidate)
					{ return candidate.id == entry.id && candidate.developer == developer && candidate.builtin == builtin; });
				// 内置插件不会被自动禁用，不看禁用记录。
				const auto record = builtin ? std::optional<DisableRecord>() : FindDisableRecord(records, entry.id);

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
				else if (builtin) item.state = ItemState::Disabled; // 本次没有运行（启动序列要求不加载插件时）
				else if (item.enabled) item.state = ItemState::PendingRestart;
				else item.state = ItemState::Disabled;

				if (!developer && record)
				{
					item.disableReason = record->reason;
					item.disableDetail = record->detail;
				}
				return item;
			};

			// 内置第三方插件：给已安装的条目补上自带版本与比较结果；没安装的（目录不存在或只有 Data）补一个占位条目。
			const auto bundledFor = [&](std::string_view id) -> const BundledState*
			{
				for (const BundledState& state : bundledStates)
					if (_stricmp(state.id.c_str(), std::string(id).c_str()) == 0) return &state;
				return nullptr;
			};
			const auto fillBundled = [&](ViewItem& item, const BundledState& state, const CatalogEntry& entry)
			{
				item.bundled = true;
				item.bundledVersion = state.version ? FormatVersion(*state.version) : std::string();
				item.pendingUpdate = state.pendingUpdate;
				item.pendingUninstall = state.pendingUninstall;
				item.packageBusy = packageBusyIds.contains(state.id);
				// 本地清单读不出时不给升级或降级：先卸载再安装。
				if (state.version && entry.manifest)
				{
					const Version local = entry.manifest->version;
					item.bundledComparison = *state.version > local ? 1 : (*state.version < local ? -1 : 0);
				}
			};

			// 内置插件总是在视图里，总开关关闭时也是。
			for (const CatalogEntry& entry : builtinEntries) next->items.push_back(makeItem(entry, false, true));
			if (developerEntry) next->items.push_back(makeItem(*developerEntry, true, false));
			std::vector<ViewItem> others;
			for (const CatalogEntry& entry : entries)
			{
				ViewItem item = makeItem(entry, false, false);
				if (const BundledState* state = bundledFor(entry.id)) fillBundled(item, *state, entry);
				others.push_back(std::move(item));
			}
			for (const BundledState& state : bundledStates)
			{
				const bool present = std::any_of(entries.begin(), entries.end(),
					[&](const CatalogEntry& entry) { return _stricmp(entry.id.c_str(), state.id.c_str()) == 0; });
				// 启动时总会读一遍内置第三方插件的目录（总开关关着也读），所以这里不必等插件页的扫描。
				if (present) continue;
				ViewItem item = makeItem(state.placeholder, false, false);
				fillBundled(item, state, state.placeholder);
				item.icon = state.icon;
				item.installed = false;
				item.enabled = false;
				item.bundledComparison = 0;
				item.state = ItemState::NotInstalled;
				// 占位条目不会运行，自带清单本身的问题（例如需要更新的 Inkeys）只在安装后才显示。
				item.blocker = Blocker::None;
				item.disableReason.reset();
				others.push_back(std::move(item));
			}
			// 占位条目插进来之后重新按 ID 排序（与扫描结果的顺序规则一致）。
			std::stable_sort(others.begin(), others.end(),
				[](const ViewItem& left, const ViewItem& right) { return left.id < right.id; });
			for (ViewItem& item : others) next->items.push_back(std::move(item));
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
		// 窗口层级：接口头文件与窗口服务各写了一份编号，这里保证两边一致。
		using Inkeys::Window::ExternalAnchor;
		using Inkeys::Window::ExternalResult;
		using Inkeys::Window::ExternalState;
		static_assert(static_cast<std::uint32_t>(ExternalState::Active) == INKEYS_ATTACH_ACTIVE
			&& static_cast<std::uint32_t>(ExternalState::Free) == INKEYS_ATTACH_FREE
			&& static_cast<std::uint32_t>(ExternalState::Suspended) == INKEYS_ATTACH_SUSPENDED
			&& static_cast<std::uint32_t>(ExternalState::Ended) == INKEYS_ATTACH_ENDED);

		[[nodiscard]] HRESULT WindowResult(ExternalResult result) noexcept
		{
			switch (result)
			{
			case ExternalResult::Ok: return S_OK;
			case ExternalResult::AlreadyAttached: return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
			case ExternalResult::LimitReached: return HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
			// 凭据对应的登记已经没有了（窗口已销毁或已解除），或窗口服务正在停止。
			case ExternalResult::NotFound:
			case ExternalResult::Stopped: return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
			default: return E_INVALIDARG;
			}
		}
		[[nodiscard]] ExternalAnchor WindowAnchor(HostWindowAnchor anchor) noexcept
		{
			return anchor == HostWindowAnchor::Bar ? ExternalAnchor::Bar
				: anchor == HostWindowAnchor::Canvas ? ExternalAnchor::Canvas : ExternalAnchor::Drawing;
		}

		void PluginStopped(std::string_view pluginId) noexcept
		{
			try
			{
				(void)GlobalBarCatalog().RemovePlugin(pluginId);
				// 设置项：清掉它在运行期设的“是否可用”与说明文字，取值保留。
				GlobalSettingsStore().ResetRuntimeState(pluginId);
				// 策略开关：收回它的全部凭据（禁用的功能点随之恢复）。
				(void)GlobalPolicyCenter().RemovePlugin(pluginId);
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

		// 内置插件表里的全部 ID，供同名判定使用（只需要 ID，不读资源）。
		std::vector<CatalogEntry> BuiltinIds()
		{
			std::vector<CatalogEntry> ids;
			for (const BuiltinPlugin& plugin : BuiltinPlugins())
			{
				CatalogEntry entry;
				entry.id = plugin.id;
				ids.push_back(std::move(entry));
			}
			return ids;
		}

		// 读入内置插件的设置项声明（宿主资源）与取值（插件目录的 Data 下），并固定下来。只在启动序列上调用。
		void LoadBuiltinSettings(const CatalogEntry& entry)
		{
			if (!entry.manifest || entry.manifest->settings.empty()) return;
			try
			{
				const BuiltinPlugin* plugin = FindBuiltinPlugin(entry.id);
				const auto text = plugin ? ReadBuiltinFile(*plugin, entry.manifest->settings) : std::nullopt;
				if (!text)
				{
					Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "内置插件 {} 的设置项声明资源缺失：{}", entry.id, entry.manifest->settings);
					return;
				}
				// 内置插件的磁盘基准目录（Inkeys\Plugin\<ID>）不经扫描，这里自己查：是符号链接或目录联接时不读写其中的取值，
				// 按没有取值处理（设置项照常显示默认值，改动只在本次运行里有效）。
				std::error_code baseError;
				const fs::file_type baseType = fs::symlink_status(entry.directory, baseError).type();
				const bool reparse = baseType == fs::file_type::symlink || baseType == fs::file_type::junction;
				if (reparse)
					Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "内置插件 {} 的目录是符号链接或目录联接，本次不读写它的设置取值", entry.id);
				const auto outcome = GlobalSettingsStore().LoadFromText(entry.id, reparse ? fs::path() : entry.directory,
					entry.manifest->settings, *text, true);
				if (outcome.reloaded && outcome.error != SettingsDeclarationError::None)
					Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "内置插件 {} 的设置项声明不可用（原因 {}）：{}",
						entry.id, static_cast<int>(outcome.error), outcome.detail);
			}
			catch (...)
			{
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "读取内置插件 {} 的设置项时出错，本次按没有设置项处理", entry.id);
			}
		}

		// 读出目录条目的清单图标：校验规则与主栏组件图标相同（插件目录之内、.svg 或 .png、大小上限、内容合法）。
		// 读不出时只记一条警告，插件页显示默认图标。要读盘：只在启动序列与后台线程上调用。
		std::optional<BarIcon> ReadEntryIcon(const CatalogEntry& entry)
		{
			if (!entry.manifest || entry.manifest->icon.empty() || entry.directory.empty()) return std::nullopt;
			auto result = ReadBarIconFile(entry.directory, entry.manifest->icon);
			if (!result.icon)
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 的图标 {} 不可用（原因 {}）",
					entry.id, entry.manifest->icon, static_cast<int>(result.error));
			return std::move(result.icon);
		}

		std::map<std::wstring, BarIcon> ReadEntryIcons(const std::vector<CatalogEntry>& found)
		{
			std::map<std::wstring, BarIcon> icons;
			for (const CatalogEntry& entry : found)
				if (auto icon = ReadEntryIcon(entry)) icons.emplace(entry.directory.wstring(), std::move(*icon));
			return icons;
		}

		// ---- 内置第三方插件 ----
		// 求出每个内置第三方插件的自带清单判定结果与磁盘上的暂存、卸载标记。要读盘：只在启动序列与后台线程上调用。
		std::vector<BundledState> InspectBundled(const fs::path& root, const HostEnvironment& environment)
		{
			std::vector<BundledState> states;
			for (const BundledPlugin& plugin : BundledPlugins())
			{
				BundledState state;
				state.id = plugin.id;
				const fs::path directory = root / plugin.id; // 插件 ID 只含 ASCII
				if (const auto text = ReadBundledManifest(plugin))
					state.placeholder = InspectManifestText(plugin.id, directory, *text, environment);
				else
				{
					state.placeholder.id = plugin.id;
					state.placeholder.directory = directory;
					state.placeholder.blocker = Blocker::ManifestUnreadable;
					Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "内置第三方插件 {} 的清单资源缺失", plugin.id);
				}
				if (state.placeholder.manifest) state.version = state.placeholder.manifest->version;
				if (state.placeholder.manifest && !state.placeholder.manifest->icon.empty())
				{
					const std::string& relative = state.placeholder.manifest->icon;
					auto parsed = ParseBarIconData(relative, ReadBundledFile(plugin, relative).value_or(std::string()));
					if (parsed.icon) state.icon = std::move(parsed.icon);
					else Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "内置第三方插件 {} 的图标资源 {} 不可用（原因 {}）",
						plugin.id, relative, static_cast<int>(parsed.error));
				}
				std::error_code error;
				state.pendingUpdate = fs::symlink_status(directory / StagedDirectoryName, error).type() == fs::file_type::directory;
				state.pendingUninstall = fs::symlink_status(directory / UninstallMarkerName, error).type() == fs::file_type::regular;
				states.push_back(std::move(state));
			}
			return states;
		}

		// 删除 path（文件或整棵目录树）。不跟随重解析点：符号链接与目录联接只删链接本身。不存在视为成功。
		bool RemoveTreeNoFollow(const fs::path& path, std::string& detail)
		{
			const DWORD attributes = GetFileAttributesW(path.c_str());
			if (attributes == INVALID_FILE_ATTRIBUTES)
			{
				const DWORD error = GetLastError();
				if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return true;
				detail = Narrow(path.filename().wstring()) + ": Win32 error " + std::to_string(error);
				return false;
			}
			const bool directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
			if (directory && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
			{
				// 先收集再删，不在枚举的同时改动目录。
				std::vector<fs::path> children;
				std::error_code error;
				for (fs::directory_iterator iterator(path, error), end; !error && iterator != end; iterator.increment(error))
					children.push_back(iterator->path());
				if (error)
				{
					detail = Narrow(path.filename().wstring()) + ": " + error.message();
					return false;
				}
				for (const fs::path& child : children)
					if (!RemoveTreeNoFollow(child, detail)) return false;
			}
			// 只读属性会让删除失败，先去掉。
			if (attributes & FILE_ATTRIBUTE_READONLY) (void)SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
			if (directory ? RemoveDirectoryW(path.c_str()) : DeleteFileW(path.c_str())) return true;
			detail = Narrow(path.filename().wstring()) + ": Win32 error " + std::to_string(GetLastError());
			return false;
		}

		// 插件目录必须是普通目录：符号链接、目录联接或别的类型一律不碰（否则会改到插件根目录之外）。
		bool IsPlainDirectory(const fs::path& directory)
		{
			std::error_code error;
			return fs::symlink_status(directory, error).type() == fs::file_type::directory;
		}

		// 删除内置第三方插件的目录内容；keepData 为真时保留 Data\ 并只删其余各项，否则连目录一起删。卸载标记最后删。
		bool RemoveBundledFiles(const fs::path& directory, bool keepData, std::string& detail)
		{
			if (!IsPlainDirectory(directory))
			{
				detail = "the plugin directory is missing or is a link";
				return false;
			}
			std::vector<fs::path> children;
			std::error_code error;
			for (fs::directory_iterator iterator(directory, error), end; !error && iterator != end; iterator.increment(error))
				children.push_back(iterator->path());
			if (error)
			{
				detail = error.message();
				return false;
			}
			for (const fs::path& child : children)
			{
				const std::wstring name = child.filename().wstring();
				if (keepData && _wcsicmp(name.c_str(), DataDirectoryName) == 0) continue;
				if (_wcsicmp(name.c_str(), UninstallMarkerName) == 0) continue;
				if (!RemoveTreeNoFollow(child, detail)) return false;
			}
			if (keepData) return RemoveTreeNoFollow(directory / UninstallMarkerName, detail);
			return RemoveTreeNoFollow(directory, detail);
		}

		// 按卸载标记删掉一个内置第三方插件的文件；没有标记时什么都不做。返回是否删除成功。
		bool ProcessUninstallMarker(const fs::path& directory, std::string_view id, bool atStartup)
		{
			std::error_code error;
			if (fs::symlink_status(directory / UninstallMarkerName, error).type() != fs::file_type::regular) return false;
			if (!IsPlainDirectory(directory)) return false;
			std::string content;
			const HANDLE file = CreateFileW((directory / UninstallMarkerName).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
				OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file != INVALID_HANDLE_VALUE)
			{
				char buffer[32]{};
				DWORD read = 0;
				if (ReadFile(file, buffer, sizeof(buffer) - 1, &read, nullptr)) content.assign(buffer, read);
				CloseHandle(file);
			}
			// 只有完整写着 remove-data 才删数据；读不出、为空或残缺时都按保留数据处理：宁可多留数据，不误删用户的设置。
			const bool keepData = content.rfind(UninstallRemoveData, 0) != 0;
			std::string detail;
			if (RemoveBundledFiles(directory, keepData, detail))
			{
				Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "已按上次的请求卸载插件 {}（{}）", id, keepData ? "保留数据" : "删除数据");
				return true;
			}
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "按上次的请求卸载插件 {} 没有完成，{}：{}", id,
				atStartup ? "稍后打开插件页时再试" : "下次再试", detail);
			return false;
		}

		bool HasUninstallMarker(const fs::path& directory)
		{
			std::error_code error;
			return fs::symlink_status(directory / UninstallMarkerName, error).type() == fs::file_type::regular;
		}

		// 启动时处理卸载标记：插件运行中被卸载的，在这里（加载之前）删掉它的文件。不看总开关：只是删文件。
		// 普通重启时新进程在旧进程隐藏窗口后就启动，旧进程可能还没退出：托管程序集到进程结束才释放，
		// 这时删除会失败（拒绝访问），标记留着，由插件页的重扫再试（见 RetryUninstallMarkers）。
		void ProcessUninstallMarkers(const fs::path& root)
		{
			for (const BundledPlugin& plugin : BundledPlugins())
				(void)ProcessUninstallMarker(root / plugin.id, plugin.id, true);
		}

		// 插件本次运行中是否加载过（运行时里有它的记录）。加载过的 DLL 或程序集可能仍被占用，替换与删除都推迟到下次启动。
		// 开发加载的同 ID 实例也算：--plugin-dev-dir 可能正指向这个插件目录。
		bool InUseThisSession(std::string_view id)
		{
			const std::vector<RunStatus> running = RuntimeSnapshot();
			return std::any_of(running.begin(), running.end(), [&](const RunStatus& status)
				{ return !status.builtin && _stricmp(status.id.c_str(), std::string(id).c_str()) == 0; });
		}

		// 写卸载标记：先删掉已有的同名项（是链接时只删链接本身），再独占新建，不跟随链接去截断别处的文件。
		bool WriteUninstallMarker(const fs::path& directory, bool keepData, std::string& detail)
		{
			const fs::path marker = directory / UninstallMarkerName;
			if (!RemoveTreeNoFollow(marker, detail)) return false;
			const HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
			{
				detail = "cannot write the uninstall marker: Win32 error " + std::to_string(GetLastError());
				return false;
			}
			const std::string content = keepData ? UninstallKeepData : UninstallRemoveData;
			DWORD written = 0;
			const BOOL ok = WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
			const BOOL closed = CloseHandle(file);
			if (ok && closed && written == content.size()) return true;
			detail = "cannot write the uninstall marker";
			return false;
		}

		// 重扫时再试启动时没删掉的卸载标记：只处理本次运行中没加载过、也没有操作在进行的插件。
		// 删除成功后撤掉取值表里的登记，与立即卸载一致。
		void RetryUninstallMarkers(const fs::path& root)
		{
			for (const BundledPlugin& plugin : BundledPlugins())
			{
				const fs::path directory = root / plugin.id;
				std::error_code error;
				if (fs::symlink_status(directory / UninstallMarkerName, error).type() != fs::file_type::regular) continue;
				const std::string id = plugin.id;
				{
					// 删除期间占住“进行中”，与安装、替换、卸载互斥（界面上这时也点不了）。
					std::scoped_lock lock(hostMutex);
					if (packageBusyIds.contains(id)) continue;
					packageBusyIds.insert(id);
				}
				try
				{
					if (!InUseThisSession(id) && ProcessUninstallMarker(directory, id, false)) GlobalSettingsStore().Remove(id);
				}
				catch (...) {}
				std::scoped_lock lock(hostMutex);
				packageBusyIds.erase(id);
			}
		}

		// 把自带安装版写进 <插件目录>\.staged\；applyNow 为真时立即合入插件目录（Data\ 不动）。
		PackageResult StageBundled(const BundledPlugin& plugin, const fs::path& directory, bool applyNow)
		{
			PackageResult result;
			const fs::path staged = directory / StagedDirectoryName;
			// 先写进临时目录，写全了再改名成 .staged：中途退出或写失败时不会留下一份会被下次启动合入的残包。
			const fs::path writing = directory / L".staged-bundled";
			if (!RemoveTreeNoFollow(writing, result.detail)) return result;
			std::error_code error;
			fs::create_directory(writing, error);
			if (error)
			{
				result.detail = error.message();
				return result;
			}
			if (!WriteBundledPackage(plugin, writing, result.detail))
			{
				std::string ignored;
				(void)RemoveTreeNoFollow(writing, ignored);
				return result;
			}
			// 旧的暂存（例如插件自己下载的更新）被这次的选择取代。
			if (!RemoveTreeNoFollow(staged, result.detail) || !MoveFileExW(writing.c_str(), staged.c_str(), 0))
			{
				if (result.detail.empty()) result.detail = "cannot move the package into .staged: Win32 error " + std::to_string(GetLastError());
				std::string ignored;
				(void)RemoveTreeNoFollow(writing, ignored);
				return result;
			}
			if (!applyNow)
			{
				result.ok = true;
				result.deferred = true;
				return result;
			}
			std::vector<std::string> warnings;
			const StagedResult applied = ApplyStagedUpdate(directory, result.detail, &warnings);
			for (const std::string& warning : warnings)
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 的安装版合入：{}", plugin.id, warning);
			if (applied == StagedResult::Applied)
			{
				result.ok = true;
				return result;
			}
			// 拒绝或已回滚时目录仍是原样，去掉这份暂存，免得下次启动又去应用它；回滚失败时保留现场（已写下未完成标记）。
			if (applied != StagedResult::RollbackFailed)
			{
				std::string ignored;
				(void)RemoveTreeNoFollow(staged, ignored);
			}
			if (result.detail.empty()) result.detail = "staged result " + std::to_string(static_cast<int>(applied));
			return result;
		}

		struct ScanResult
		{
			std::vector<CatalogEntry> entries;
			std::vector<BundledState> bundled;
			std::map<std::wstring, BarIcon> icons;
		};

		// 扫描并把依赖问题写进目录表（只用于展示，不影响已经在运行的插件）。暂存更新没能回滚、与内置插件同名的目录先标出来。
		ScanResult ScanForDisplay(const fs::path& root)
		{
			const HostEnvironment environment = Environment();
			ScanResult result;
			result.entries = ScanPlugins(root, environment);
			std::vector<std::pair<std::string, std::string>> incomplete;
			{
				std::scoped_lock lock(hostMutex);
				incomplete = incompleteUpdates;
			}
			MarkIncompleteUpdates(result.entries, incomplete);
			MarkBuiltinConflicts(result.entries, BuiltinIds());
			// 内置第三方插件的目录里只有 Data（没装，或卸载时保留了数据）：不显示成“找不到 plugin.json”，由占位条目代替。
			std::erase_if(result.entries, [](const CatalogEntry& entry) { return entry.manifestMissing && FindBundledPlugin(entry.id); });
			(void)PlanLoad(result.entries, Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot());
			result.bundled = InspectBundled(root, environment);
			result.icons = ReadEntryIcons(result.entries);
			return result;
		}

		// 扫描一遍并发布视图。finished 不为空时，发布的同时清掉它的“进行中”标记（操作的结果随这次视图一起出现）。
		// 后开始的扫描才能覆盖先开始的，免得并发的旧扫描把操作之前的状态又发布出去。
		void RescanAndPublish(const std::string* finished)
		{
			std::uint64_t serial = 0;
			{
				std::scoped_lock lock(hostMutex);
				serial = ++scanSerial;
			}
			const fs::path root = PluginRoot();
			RetryUninstallMarkers(root);
			ScanResult found = ScanForDisplay(root);
			// 设置项的声明与取值也在这条线程上读入，没加载的插件同样可以在设置页查看和修改。
			// 已登记且声明没变的不会重读，内存里的取值保持不变。
			// 与内置插件同 ID 的目录（不区分大小写，不论它是否另有阻止原因）不登记：它的取值文件归内置插件
			// （ID 只差大小写时会另登记一份并互相覆盖；完全相同时会读写内置插件已固定的那份）。
			for (const CatalogEntry& entry : found.entries)
				if (!FindBuiltinPlugin(entry.id)) LoadSettings(entry, false);
			std::scoped_lock lock(hostMutex);
			if (finished) packageBusyIds.erase(*finished);
			if (serial > publishedScanSerial)
			{
				publishedScanSerial = serial;
				entries = std::move(found.entries);
				bundledStates = std::move(found.bundled);
				entryIcons = std::move(found.icons);
				scanned = true;
			}
			PublishViewLocked();
		}

		// 安装、升级/降级、卸载的公共收尾：失败时记日志；重新扫描并清掉“进行中”。
		PackageResult FinishPackageOperation(const std::string& id, const char* action, PackageResult result)
		{
			if (!result.ok)
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 的{}失败：{}", id, action, result.detail);
			else
				Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "插件 {} 的{}{}", id, action, result.deferred ? "将在下次启动时生效" : "已完成");
			try { RescanAndPublish(&id); }
			catch (...)
			{
				std::scoped_lock lock(hostMutex);
				packageBusyIds.erase(id);
				PublishViewLocked();
			}
			return result;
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
		GuardDecision decision = EvaluateGuard(inputs);
		// 内置插件没有启用开关，不自动禁用：上次运行在它的代码里出错的，只记一条日志，本次照常加载。
		// 在判定之后剔除：崩溃已归因到它，就不是“找不到责任插件”，第三方插件本次照常加载。
		std::erase_if(decision.disable, [](const DisableRecord& record)
		{
			if (!FindBuiltinPlugin(record.id)) return false;
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "内置插件 {} 上次运行出错（原因 {}）：{}；内置插件不会被自动禁用",
				record.id, static_cast<int>(record.reason), record.detail);
			return true;
		});
		for (const DisableRecord& record : decision.disable)
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 因上次运行出错被自动禁用（原因 {}）：{}",
				record.id, static_cast<int>(record.reason), record.detail);
		bool disabledAny = false;
		{
			std::scoped_lock lock(hostMutex);
			disabledAny = DisableInConfigLocked(decision.disable);
		}
		if (disabledAny) (void)Inkeys::config.Write();
		// 上次运行中被卸载的内置第三方插件：在扫描与加载之前删掉它的文件。
		ProcessUninstallMarkers(root);

		// 二、内置插件：清单与设置声明来自宿主资源，不看总开关、启用列表、安全模式与崩溃后跳过。
		const HostEnvironment environment = Environment();
		std::vector<CatalogEntry> builtins = InspectBuiltinPlugins(root, environment);
		for (const CatalogEntry& builtin : builtins)
			if (builtin.blocker != Blocker::None)
				Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "内置插件 {} 不可加载（原因 {}）{}",
					builtin.id, static_cast<int>(builtin.blocker), builtin.detail);

		const bool moduleEnabled = Inkeys::config.PlugIn.ThirdParty.Enable;
		{
			std::scoped_lock lock(hostMutex);
			skip = moduleEnabled ? decision.skip : SkipReason::None;
		}
		// 第三方插件只在总开关开着、本次没有整体跳过时扫描与加载；否则启动路径上不碰插件目录，列表等用户打开插件页时再扫描。
		const bool loadThirdParty = moduleEnabled && decision.skip == SkipReason::None;
		if (!moduleEnabled && !arguments.developerDirectory.empty())
		{
			// 开发者按 F5 却什么都没发生时，这条提示是唯一的线索：同时写日志与调试器输出。
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "开发加载被忽略：插件模块总开关未打开，请先在设置的“插件”页启用第三方插件");
			OutputDebugStringW(L"[Inkeys] 开发加载被忽略：插件模块总开关未打开，请先在设置的“插件”页启用第三方插件。\n");
		}
		if (moduleEnabled && decision.skip != SkipReason::None)
			Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "本次启动不加载任何第三方插件（原因 {}）", static_cast<int>(decision.skip));

		// 三、第三方插件：先应用暂存的新版本（必须在加载之前），再扫描。
		std::vector<CatalogEntry> found;
		std::vector<std::pair<std::string, std::string>> incomplete;
		std::vector<std::pair<std::string, std::string>> skipped;
		// 内置第三方插件属于内置插件（用户 2026-12-14 裁定）：不看总开关，但仍受安全模式、崩溃后跳过与自动禁用约束。
		const bool loadBundled = decision.skip == SkipReason::None;
		const auto applyStaged = [&](const fs::path& directory)
			{
				// 已请求卸载、但启动时没删掉的内置第三方插件目录：不合入暂存，等重扫或下次启动删完。
				// 卸载标记只对内置第三方插件有意义，普通插件目录里的同名文件不理会。
				if (FindBundledPlugin(Narrow(directory.filename().wstring())) && HasUninstallMarker(directory)) return;
				std::string detail;
				std::vector<std::string> warnings;
				const StagedResult result = ApplyStagedUpdate(directory, detail, &warnings);
				const std::string name = Narrow(directory.filename().wstring());
				// 清理失败（删备份、删 .staged、回滚时删目录等）不影响结果判定，各记一条警告。
				for (const std::string& warning : warnings)
					Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件目录 {} 的暂存更新：{}", name, warning);
				if (result == StagedResult::Nothing) return;
				if (result == StagedResult::Applied)
					Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "插件目录 {} 的暂存更新已应用", name);
				else if (result == StagedResult::RollbackFailed)
				{
					// 目录里可能是新旧混合的文件：本次不加载它，插件页显示原因；.staged 保留，下次启动再试。
					Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "插件目录 {} 的暂存更新中途失败且没能回滚，本次不加载：{}", name, detail);
					incomplete.emplace_back(name, detail);
				}
				else
				{
					// 拒绝或已回滚：插件目录仍是旧版本，照常加载；.staged 原样保留，插件页给一条说明。
					Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件目录 {} 的暂存更新没有应用（结果 {}），本次加载旧版本：{}",
						name, static_cast<int>(result), detail);
					skipped.emplace_back(name, detail);
				}
			};
		if (loadThirdParty)
		{
			std::error_code error;
			fs::directory_iterator iterator(root, fs::directory_options::skip_permission_denied, error);
			for (const fs::directory_iterator end; !error && iterator != end; iterator.increment(error))
			{
				std::error_code ignored;
				// 与扫描一致：插件目录本身是符号链接或目录联接的不处理。
				if (iterator->symlink_status(ignored).type() != fs::file_type::directory) continue;
				applyStaged(iterator->path());
			}
			found = ScanPlugins(root, environment);
		}
		else
		{
			// 总开关关闭（或本次整体跳过）：只看内置第三方插件的目录。能加载时先应用它们的暂存更新；
			// 即使不加载也读一遍，插件页的内置块要显示它们装没装、什么版本。
			for (const BundledPlugin& plugin : BundledPlugins())
			{
				const fs::path directory = root / plugin.id;
				std::error_code ignored;
				if (fs::symlink_status(directory, ignored).type() != fs::file_type::directory) continue;
				if (loadBundled) applyStaged(directory);
				if (auto entry = InspectPluginDirectory(directory, environment)) found.push_back(std::move(*entry));
			}
		}
		MarkIncompleteUpdates(found, incomplete);
		// 内置第三方插件只剩 Data 的目录不进列表（见 ScanForDisplay）。
		std::erase_if(found, [](const CatalogEntry& entry) { return entry.manifestMissing && FindBundledPlugin(entry.id); });
		std::vector<BundledState> bundled = InspectBundled(root, environment);
		// 按启用列表规划：总开关开着时 found 是全部目录；关着时 found 只有内置第三方插件，本次没有整体跳过就照样规划。
		// 与内置插件同名的第三方目录在这里被标出、不进加载顺序。
		// 卸载标记还在（启动时没删掉）的内置第三方插件按未启用规划：即使启用列表里还有它（例如卸载时配置没写成）也不加载，
		// 必选依赖它的插件随之按依赖缺失处理。
		std::vector<std::string> enabledIds = Inkeys::config.PlugIn.ThirdParty.Enabled.Snapshot();
		std::erase_if(enabledIds, [&](const std::string& id)
			{
				if (!FindBundledPlugin(id) || !HasUninstallMarker(root / id)) return false;
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 已请求卸载但文件还没删完，本次不加载", id);
				return true;
			});
		const StartupLoadPlan plan = PlanStartupLoad(builtins, found, enabledIds, loadThirdParty || loadBundled);

		// 四、组装加载请求：内置插件在前，其次是按依赖顺序排好的已启用第三方插件，最后是开发加载的那一个。
		std::vector<LoadRequest> requests;
		for (const std::string& id : plan.builtin)
		{
			const auto entry = std::find_if(builtins.begin(), builtins.end(), [&id](const CatalogEntry& candidate) { return candidate.id == id; });
			const BuiltinPlugin* plugin = FindBuiltinPlugin(id);
			if (entry == builtins.end() || !plugin) continue;
			LoadRequest request{ entry->id, entry->directory, {}, false };
			request.builtin = plugin;
			request.version = ManifestVersionText(*entry);
			requests.push_back(std::move(request));
		}
		for (const std::string& id : plan.thirdParty)
		{
			const auto entry = std::find_if(found.begin(), found.end(), [&id](const CatalogEntry& candidate) { return candidate.id == id; });
			if (entry == found.end() || !entry->hasCode || entry->entryPath.empty()) continue;
			LoadRequest request{ entry->id, entry->directory, entry->entryPath, false };
			request.managed = entry->manifest && entry->manifest->entryType == EntryType::Dotnet;
			request.version = ManifestVersionText(*entry);
			requests.push_back(std::move(request));
		}
		std::optional<CatalogEntry> developer;
		if (loadThirdParty && !arguments.developerDirectory.empty())
		{
			// 命令行给的可能是相对路径；后面要交给 LoadLibraryExW，先转成绝对路径。
			std::error_code absoluteError;
			fs::path developerDirectory = fs::absolute(fs::path(arguments.developerDirectory), absoluteError);
			if (absoluteError) developerDirectory = fs::path(arguments.developerDirectory);
			developerDirectory.make_preferred();
			developer = InspectPluginDirectory(developerDirectory, environment);
			// 与内置插件同名的不加载：同一个 ID 不能有两个实例。
			if (developer && developer->blocker == Blocker::None && FindBuiltinPlugin(developer->id))
				developer->blocker = Blocker::BuiltinConflict;
			if (!developer)
				Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "开发加载失败：目录名不是合法的插件 ID：{}", Narrow(arguments.developerDirectory));
			else if (developer->blocker != Blocker::None || !developer->hasCode)
				Inkeys::Log::Error(Inkeys::Log::Module::Plugin, "开发加载失败：插件 {} 不可加载（原因 {}）{}",
					developer->id, static_cast<int>(developer->blocker), developer->detail);
			else
			{
				// 同一个 ID 已作为普通插件排进来时，以开发目录为准。
				std::erase_if(requests, [&](const LoadRequest& request) { return request.id == developer->id && !request.builtin; });
				LoadRequest request{ developer->id, developer->directory, developer->entryPath, true };
				request.managed = developer->manifest && developer->manifest->entryType == EntryType::Dotnet;
				request.version = ManifestVersionText(*developer);
				requests.push_back(std::move(request));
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
		options.logEnabled = PluginLogEnabled;
		options.logRetention = PluginLogRetention;
		options.autoDisable = AutoDisable;
		options.pluginStopped = PluginStopped;
		options.windows = WindowFunctions();
		// 用户关掉的状态指示器：插件在启动回调里就可能发布，必须先于运行时启动读入。
		{
			const auto disabled = Inkeys::config.Experimental.Inkeys3.UI3.StatusIndicator.DisabledPlugins.Snapshot();
			GlobalIndicators().SetDisabledIds({ disabled.begin(), disabled.end() });
		}

		// 五、读入设置项的声明与取值。要加载的插件在启动回调里就会读设置，所以必须先于运行时启动。
		// 启动路径上只读本次要加载的那些；其余插件等用户打开插件页时由后台扫描读入。
		// 开发加载的那一个先登记：同一个 ID 还有普通目录时，以正在运行的那一份为准。
		const auto requested = [&requests](const std::string& id, bool developerLoad)
		{
			return std::any_of(requests.begin(), requests.end(), [&](const LoadRequest& request)
				{ return request.id == id && request.developer == developerLoad && !request.builtin; });
		};
		// 内置插件先登记并固定：与它同名的第三方目录共用同一份取值（同一个 Data\settings.json）。
		for (const CatalogEntry& builtin : builtins)
			if (std::find(plan.builtin.begin(), plan.builtin.end(), builtin.id) != plan.builtin.end()) LoadBuiltinSettings(builtin);
		// 与内置插件同 ID 的开发目录不登记：取值文件归内置插件（ID 只差大小写时会另登记一份并互相覆盖）。
		if (developer && !FindBuiltinPlugin(developer->id)) LoadSettings(*developer, requested(developer->id, true));
		for (const CatalogEntry& entry : found)
			if (requested(entry.id, false)) LoadSettings(entry, true);

		if (loadThirdParty)
			Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "插件模块已启用：发现 {} 个插件目录，本次加载 {} 个第三方插件",
				found.size(), requests.size() - plan.builtin.size());
		else if (requests.size() > plan.builtin.size())
			Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "第三方插件总开关未打开，本次只加载 {} 个内置第三方插件", requests.size() - plan.builtin.size());
		Inkeys::Log::Info(Inkeys::Log::Module::Plugin, "内置插件 {} 个，本次加载 {} 个", builtins.size(), plan.builtin.size());
		std::map<std::wstring, BarIcon> icons = ReadEntryIcons(found);
		std::optional<BarIcon> developerIconRead = developer ? ReadEntryIcon(*developer) : std::nullopt;
		{
			std::scoped_lock lock(hostMutex);
			builtinEntries = std::move(builtins);
			entries = std::move(found);
			developerEntry = std::move(developer);
			incompleteUpdates = std::move(incomplete);
			skippedUpdates = std::move(skipped);
			bundledStates = std::move(bundled);
			entryIcons = std::move(icons);
			developerIcon = std::move(developerIconRead);
			scanned = loadThirdParty;
		}
		// 只要有内置插件就启动运行时；总开关开着时与以前一样，即使没有要加载的第三方插件也启动。
		if (!requests.empty() || loadThirdParty)
		{
			StartRuntime(options, requests);
			runtimeStarted.store(true, std::memory_order_release);
		}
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

	std::wstring PreparePluginLogDirectory(const ViewItem& item) noexcept
	{
		try
		{
			if (!item.installed || item.directory.empty()) return {};
			const fs::path directory(item.directory);
			if (const DWORD error = Inkeys::Plugin::PreparePluginLogDirectory(directory, item.builtin))
			{
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 的日志文件夹无法打开，系统错误码 {}", item.id, error);
				return {};
			}
			return (directory / LogDirectoryName).wstring();
		}
		catch (...) { return {}; }
	}

	HostWindowFunctions WindowFunctions() noexcept
	{
		HostWindowFunctions functions;
		functions.list = []
		{
			std::vector<HostWindow> windows;
			for (auto& window : Inkeys::Window::GetService().ManagedWindows())
				windows.push_back({ std::move(window.id), std::move(window.title), window.hwnd, window.owner, window.bounds,
					(window.visible ? INKEYS_WINDOW_VISIBLE : 0u) | (window.topmost ? INKEYS_WINDOW_TOPMOST : 0u)
						| (window.minimized ? INKEYS_WINDOW_MINIMIZED : 0u) });
			return windows;
		};
		functions.attach = [](std::string_view pluginId, HWND window, HostWindowAnchor anchor, std::uint64_t* token) noexcept -> HRESULT
		{
			try { return WindowResult(Inkeys::Window::GetService().AttachExternalWindow(pluginId, window, WindowAnchor(anchor), *token)); }
			catch (...) { return E_OUTOFMEMORY; }
		};
		functions.setAnchor = [](std::uint64_t token, HostWindowAnchor anchor) noexcept -> HRESULT
		{
			try { return WindowResult(Inkeys::Window::GetService().SetExternalWindowAnchor(token, WindowAnchor(anchor))); }
			catch (...) { return E_FAIL; }
		};
		functions.state = [](std::uint64_t token) noexcept -> std::uint32_t
		{
			try { return static_cast<std::uint32_t>(Inkeys::Window::GetService().ExternalWindowState(token)); }
			catch (...) { return INKEYS_ATTACH_ENDED; }
		};
		functions.detach = [](std::uint64_t token) noexcept { Inkeys::Window::GetService().DetachExternalWindow(token); };
		functions.detachPlugin = [](std::string_view pluginId) noexcept { Inkeys::Window::GetService().DetachExternalWindows(pluginId); };
		functions.setFreezeExcluded = [](std::string_view pluginId, HWND window, bool excluded) noexcept -> HRESULT
		{
			try { return WindowResult(Inkeys::Window::GetService().SetFreezeExcluded(pluginId, window, excluded)); }
			catch (...) { return E_OUTOFMEMORY; }
		};
		functions.removeFreezeExcluded = [](std::string_view pluginId) noexcept { Inkeys::Window::GetService().RemoveFreezeExcluded(pluginId); };
		return functions;
	}

	std::shared_ptr<const View> Snapshot()
	{
		std::scoped_lock lock(hostMutex);
		return view;
	}

	void RequestRescan()
	{
		// 扫描进行中又来了请求时只记下，由正在运行的那条线程扫完后再扫一遍，不丢请求。
		rescanRequested.store(true, std::memory_order_release);
		bool expected = false;
		if (!rescanRunning.compare_exchange_strong(expected, true)) return;
		try
		{
			// 读盘放在一次性的后台线程里；设置页所在的渲染线程不做文件操作。
			std::thread([]
			{
				for (;;)
				{
					while (rescanRequested.exchange(false, std::memory_order_acq_rel))
					{
						try { RescanAndPublish(nullptr); }
						catch (...) {}
					}
					rescanRunning.store(false, std::memory_order_release);
					// 放下标记之后又来了请求、且没有别的线程接手：继续扫。
					bool idle = false;
					if (!rescanRequested.load(std::memory_order_acquire)
						|| !rescanRunning.compare_exchange_strong(idle, true)) break;
				}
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

	bool BeginPackageOperation(const std::string& id)
	{
		const BundledPlugin* plugin = FindBundledPlugin(id);
		if (!plugin) return false;
		std::scoped_lock lock(hostMutex);
		if (!packageBusyIds.insert(plugin->id).second) return false;
		PublishViewLocked();
		return true;
	}

	void CancelPackageOperation(const std::string& id)
	{
		const BundledPlugin* plugin = FindBundledPlugin(id);
		if (!plugin) return;
		std::scoped_lock lock(hostMutex);
		if (packageBusyIds.erase(plugin->id)) PublishViewLocked();
	}

	PackageResult InstallBundled(const std::string& id)
	{
		const BundledPlugin* plugin = FindBundledPlugin(id);
		if (!plugin) return {};
		const std::string pluginId = plugin->id;
		PackageResult result;
		try
		{
			const fs::path root = PluginRoot();
			const fs::path directory = root / plugin->id;
			std::error_code error;
			fs::create_directories(root, error);
			const fs::file_type type = fs::symlink_status(directory, error).type();
			if (type == fs::file_type::not_found) fs::create_directory(directory, error);
			if (!IsPlainDirectory(directory)) result.detail = "the plugin directory is missing or is a link";
			else if (fs::symlink_status(directory / ManifestFileName, error).type() != fs::file_type::not_found)
				result.detail = "already installed";
			// 已有的 Data\（以前装过、卸载时保留了数据）原样留着：合入不碰 Data\，设置沿用。
			else result = StageBundled(*plugin, directory, true);
			// 上次卸载留下的标记（删到一半、清单已删）在装好之后作废，否则下次启动会把刚装的文件删掉；
			// 安装失败时保留它，原来的卸载请求不丢。
			if (result.ok && !RemoveTreeNoFollow(directory / UninstallMarkerName, result.detail))
			{
				result.ok = false;
				if (result.detail.empty()) result.detail = "cannot remove the old uninstall marker";
			}
			// 用户主动安装的，装好后直接启用（仍要总开关开着、下次启动才加载）。
			if (result.ok) (void)SetPluginEnabled(pluginId, true);
		}
		catch (...) { result = {}; result.detail = "unexpected exception"; }
		return FinishPackageOperation(pluginId, "安装", std::move(result));
	}

	PackageResult ReplaceWithBundled(const std::string& id)
	{
		const BundledPlugin* plugin = FindBundledPlugin(id);
		if (!plugin) return {};
		const std::string pluginId = plugin->id;
		PackageResult result;
		try
		{
			const fs::path directory = PluginRoot() / plugin->id;
			std::error_code error;
			if (!IsPlainDirectory(directory) || fs::symlink_status(directory / ManifestFileName, error).type() == fs::file_type::not_found)
				result.detail = "not installed";
			else result = StageBundled(*plugin, directory, !InUseThisSession(pluginId));
		}
		catch (...) { result = {}; result.detail = "unexpected exception"; }
		return FinishPackageOperation(pluginId, "替换为自带版本", std::move(result));
	}

	PackageResult UninstallBundled(const std::string& id, bool keepData)
	{
		const BundledPlugin* plugin = FindBundledPlugin(id);
		if (!plugin) return {};
		const std::string pluginId = plugin->id;
		PackageResult result;
		try
		{
			// 先关掉：即使后面的删除失败，它也不会再被加载。
			(void)SetPluginEnabled(pluginId, false);
			const fs::path directory = PluginRoot() / plugin->id;
			if (!IsPlainDirectory(directory)) result.detail = "the plugin directory is missing or is a link";
			else if (InUseThisSession(pluginId))
			{
				// 文件被占用：写下卸载标记，下次启动时在加载之前删除。
				result.ok = WriteUninstallMarker(directory, keepData, result.detail);
				result.deferred = result.ok;
			}
			else if (RemoveBundledFiles(directory, keepData, result.detail))
			{
				result.ok = true;
				// 内存里的设置登记随之撤掉：重新安装后从磁盘重读（没保留数据时回到默认值）。
				GlobalSettingsStore().Remove(pluginId);
			}
			else
			{
				// 删到一半（例如文件被别的程序占着）：已删的回不来，写下标记，由重扫或下次启动接着删完。
				Inkeys::Log::Warn(Inkeys::Log::Module::Plugin, "插件 {} 没能立即删完，改为稍后再删：{}", pluginId, result.detail);
				result.detail.clear();
				result.ok = WriteUninstallMarker(directory, keepData, result.detail);
				result.deferred = result.ok;
			}
		}
		catch (...) { result = {}; result.detail = "unexpected exception"; }
		return FinishPackageOperation(pluginId, keepData ? "卸载（保留数据）" : "卸载", std::move(result));
	}
}
