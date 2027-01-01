#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Setting.Controls.h"
#include "Setting.Search.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;
import Inkeys.Plugin.Guard;
import Inkeys.Plugin.Runtime;
import Inkeys.Plugin.Settings;
import Inkeys.Plugin.Host;
import Inkeys.Plugin.BarCatalog;
#include "Setting.Plugins.h"
#include "Setting.IconTextures.h"

namespace Inkeys::UI::Setting::Plugins
{
	namespace
	{
		namespace Host = Inkeys::Plugin::Host;
		using Inkeys::Plugin::Blocker;
		using Inkeys::Plugin::DisableReason;
		using Inkeys::Plugin::RunState;
		using Inkeys::Plugin::SkipReason;

		const auto& Keys() { return I18nKey.SettingsUI.PlugIn.ThirdParty; }

		std::wstring Widen(std::string_view text)
		{
			if (text.empty()) return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			if (length <= 0) return {};
			std::wstring wide(static_cast<std::size_t>(length), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}
		std::string Narrow(std::wstring_view text)
		{
			if (text.empty()) return {};
			const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
			if (length <= 0) return {};
			std::string narrow(static_cast<std::size_t>(length), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), length, nullptr, nullptr);
			return narrow;
		}

		std::string StateText(const Host::ViewItem& item)
		{
			const auto& state = Keys().State;
			switch (item.state)
			{
			case Host::ItemState::PendingRestart: return IA(state.PendingRestart);
			case Host::ItemState::Loaded: return IA(state.Loaded);
			case Host::ItemState::Blocked: return IA(state.Blocked);
			case Host::ItemState::AutoDisabled: return IA(state.AutoDisabled);
			case Host::ItemState::RuntimeFailed: return IA(state.RuntimeFailed);
			case Host::ItemState::Quarantined: return IA(state.Quarantined);
			case Host::ItemState::NotInstalled: return IA(state.NotInstalled);
			default: return IA(state.Disabled);
			}
		}

		std::string DisableReasonText(DisableReason reason)
		{
			const auto& text = Keys().Reason;
			switch (reason)
			{
			case DisableReason::CrashedDuringLoad: return IA(text.CrashedInCallback);
			case DisableReason::CrashAttributed: return IA(text.CrashAttributed);
			default: return IA(text.FaultIsolated);
			}
		}

		// 状态背后的原因；没有需要说明的原因时返回空串。
		std::string ReasonText(const Host::ViewItem& item)
		{
			const auto& text = Keys().Reason;
			std::string reason;
			std::string detail = item.detail;
			if (item.state == Host::ItemState::Blocked)
			{
				switch (item.blocker)
				{
				case Blocker::ManifestUnreadable: reason = IA(text.ManifestUnreadable); break;
				case Blocker::ManifestInvalid: reason = IA(text.ManifestInvalid); break;
				case Blocker::IdMismatch: reason = IA(text.IdMismatch); break;
				case Blocker::HostTooOld: reason = IA(text.HostTooOld); break;
				case Blocker::ArchitectureUnsupported: reason = IA(text.ArchitectureUnsupported); break;
				case Blocker::EntryMissing: reason = IA(text.EntryMissing); break;
				case Blocker::AbiIncompatible: reason = IA(text.AbiIncompatible); break;
				case Blocker::ManagedUnsupported: reason = IA(text.ManagedUnsupported); break;
				case Blocker::DependencyMissing: reason = IA(text.DependencyMissing); break;
				case Blocker::DependencyTooOld: reason = IA(text.DependencyTooOld); break;
				case Blocker::DependencyCycle: reason = IA(text.DependencyCycle); break;
				case Blocker::BuiltinConflict: reason = IA(text.BuiltinConflict); break;
				case Blocker::UpdateIncomplete: reason = IA(text.UpdateIncomplete); break;
				default: break;
				}
			}
			else if (item.state == Host::ItemState::RuntimeFailed)
			{
				switch (item.runState)
				{
				case RunState::LoadFailed: reason = IA(text.LoadFailed); break;
				case RunState::AbiMismatch: reason = IA(text.AbiIncompatible); break;
				case RunState::CreateFailed: reason = IA(text.CreateFailed); break;
				case RunState::StartupFailed: reason = IA(text.StartupFailed); break;
				case RunState::StartupTimedOut: reason = IA(text.StartupTimedOut); break;
				case RunState::RuntimeMissing: reason = IA(text.RuntimeMissing); break;
				case RunState::RuntimeFailed: reason = IA(text.RuntimeFailed); break;
				case RunState::BootstrapFailed: reason = IA(text.BootstrapFailed); break;
				case RunState::RuntimeTimedOut: reason = IA(text.RuntimeTimedOut); break;
				default: break;
				}
				// 系统错误码与 HRESULT 以十六进制给出，便于检索。
				if (item.code != 0 && detail.empty())
				{
					char code[16]{};
					std::snprintf(code, sizeof(code), "0x%08X", item.code);
					detail = code;
				}
			}
			else if (item.state == Host::ItemState::Quarantined) reason = IA(text.FaultIsolated);
			else if (item.state == Host::ItemState::AutoDisabled && item.disableReason)
			{
				reason = DisableReasonText(*item.disableReason);
				detail = item.disableDetail;
			}
			if (!reason.empty() && !detail.empty()) reason += " (" + detail + ")";
			return reason;
		}

		// 详情页认的键：第三方插件就是插件 ID；内置插件加前缀，与同 ID 的第三方目录（“与内置插件同名”）区分开。
		// 插件 ID 不含 ':'，不会与前缀混淆。
		constexpr std::string_view BuiltinKeyPrefix = "builtin:";
		std::string DetailKey(const Host::ViewItem& item)
		{
			return item.builtin ? std::string(BuiltinKeyPrefix) + item.id : item.id;
		}

		const Host::ViewItem* Find(const Host::View& view, const std::string& key)
		{
			const bool builtin = key.rfind(BuiltinKeyPrefix, 0) == 0;
			const std::string_view pluginId = builtin ? std::string_view(key).substr(BuiltinKeyPrefix.size()) : std::string_view(key);
			// 开发加载的条目排在普通条目之前，与同 ID 的普通条目并存时优先显示它。
			const auto found = std::find_if(view.items.begin(), view.items.end(),
				[&](const Host::ViewItem& item) { return item.builtin == builtin && item.id == pluginId; });
			return found == view.items.end() ? nullptr : &*found;
		}

		std::string DisplayName(const Host::ViewItem& item)
		{
			return item.developer ? item.name + " (" + IA(Keys().DeveloperTag) + ")" : item.name;
		}

		// 状态胶囊：概览页的条目与详情页的页头共用。灰：未安装、未启用；蓝：已启用待重启；绿：已加载；
		// 黄：已加载但自带版本比本地新（可更新）；红：无法加载、加载失败、被自动禁用、运行中出错。
		struct Chip
		{
			std::string text;
			Design::ChipTone tone = Design::ChipTone::Neutral;
		};
		Chip StatusChip(const Host::ViewItem& item)
		{
			const auto& state = Keys().State;
			switch (item.state)
			{
			case Host::ItemState::NotInstalled: return { IA(state.NotInstalled), Design::ChipTone::Neutral };
			case Host::ItemState::PendingRestart: return { IA(state.PendingRestart), Design::ChipTone::Accent };
			case Host::ItemState::Loaded:
				return item.bundledComparison > 0 ? Chip{ IA(state.LoadedUpdatable), Design::ChipTone::Caution }
					: Chip{ IA(state.Loaded), Design::ChipTone::Success };
			case Host::ItemState::Blocked:
			case Host::ItemState::AutoDisabled:
			case Host::ItemState::RuntimeFailed:
			case Host::ItemState::Quarantined: return { StateText(item), Design::ChipTone::Critical };
			default: return { IA(state.Disabled), Design::ChipTone::Neutral };
			}
		}

		// 只读信息行：标题加一行值，没有操作控件。
		void InfoRow(const char* id, const std::string& title, const std::string& value, const char* glyph)
		{
			Design::SettingRow(id, title.c_str(), value.c_str(), glyph, 0.0F, 0.0F,
				[](const Inkeys::UI::Setting::LayoutRect&) {});
		}

		// 清单里的网址是不可信输入：只接受 http / https，且不含空白、引号与控制字符，才交给系统打开。
		bool IsWebUrl(std::string_view url)
		{
			if (url.size() > 300 || (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0)) return false;
			for (const char c : url)
			{
				const auto u = static_cast<unsigned char>(c);
				if (u <= 0x20 || u == 0x7F || c == '"' || c == '\'' || c == '<' || c == '>' || c == '`' || c == '|' || c == '^')
					return false;
			}
			return true;
		}

		// .NET 10 的官方下载页（各架构的运行时都在这一页）。
		constexpr wchar_t DotnetDownloadUrl[] = L"https://dotnet.microsoft.com/download/dotnet/10.0";

		// ---- 插件声明的设置项 ----
		using Inkeys::Plugin::SettingType;
		using Inkeys::Plugin::SettingValue;
		using Inkeys::Plugin::SettingViewItem;

		// 视图缓存：所看的插件、取值表的修订号或界面语言变了才重新取，平时每帧只有两次原子读。
		struct SettingsCache
		{
			std::string pluginId;
			std::uint64_t revision = ~std::uint64_t{ 0 };
			std::uint64_t language = ~std::uint64_t{ 0 };
			Inkeys::Plugin::SettingsView view;
			std::vector<std::string> rowIds; // 每一行稳定的界面 ID
		} settingsCache;

		// 滑块拖动中的草稿：松手才提交，免得拖动的每一帧都通知插件并写盘。同一时刻只会拖一个滑块；
		// 记下帧号，行不再绘制之后留下的草稿作废。
		struct SliderDraft
		{
			std::string row;
			float value = 0.0F;
			int frame = -2;
		} sliderDraft;

		// 按步长算出显示需要的小数位数（最多 4 位）；没有步长时取 fallback。
		int DecimalsFor(double step, int fallback)
		{
			if (!(step > 0.0)) return fallback;
			for (int decimals = 0; decimals < 4; ++decimals)
			{
				const double scaled = step * std::pow(10.0, decimals);
				if (std::abs(scaled - std::round(scaled)) < 1e-9) return decimals;
			}
			return 4;
		}

		// 去掉界面控件带来的尾数（滑块用的是单精度）：有步长时对齐到步长，再统一保留 6 位小数。
		double TidyNumber(const SettingViewItem& entry, double value)
		{
			if (entry.step > 0.0) value = entry.minimum + std::round((value - entry.minimum) / entry.step) * entry.step;
			value = std::round(value * 1e6) / 1e6;
			return std::clamp(value, entry.minimum, entry.maximum);
		}

		// 按声明顺序画出设置项。值的改动先写进取值表（内存）并通知插件，再排队写盘；这里不读写磁盘，也不运行插件代码。
		void DrawSettings(const std::string& pluginId, QueueSettingsWrite queueSettingsWrite)
		{
			const auto& keys = Keys().Settings;
			Inkeys::Plugin::SettingsStore& store = Inkeys::Plugin::GlobalSettingsStore();
			const std::uint64_t revision = store.Revision();
			const std::uint64_t language = I18n::revision();
			SettingsCache& cache = settingsCache;
			if (cache.pluginId != pluginId || cache.revision != revision || cache.language != language)
			{
				// 先记修订号再取视图：取视图期间又有改动的话，下一帧修订号对不上，会再取一次。
				cache.pluginId = pluginId;
				cache.revision = revision;
				cache.language = language;
				cache.view = store.View(pluginId, I18n::locale().codeUtf8);
				cache.rowIds.clear();
				for (std::size_t index = 0; index < cache.view.items.size(); ++index)
					cache.rowIds.push_back("##third-party-setting-" + pluginId + "-" + cache.view.items[index].id);
			}
			const Inkeys::Plugin::SettingsView& view = cache.view;
			// 页签名已经说明这是插件的设置，不再画分节标题。插件没有声明设置项时给一行说明。
			if (!view.declared)
			{
				Design::Text(IA(keys.Empty).c_str(), ImFluentTextStyle_Body, Design::TextSecondary);
				return;
			}
			if (!view.Valid())
			{
				// 声明作废：插件照常加载，只是没有设置项。把出错的位置带上，方便插件作者定位。
				std::string text = IA(keys.Invalid);
				if (!view.errorDetail.empty()) text += " (" + view.errorDetail + ")";
				Design::Notice("##third-party-settings-invalid", IA(keys.InvalidTitle).c_str(), text.c_str(),
					ImFluentInfoSeverity_Warning);
				return;
			}

			const int frame = ImGui::GetFrameCount();
			// 本帧之内 view 不会变：取值表的改动要到下一帧修订号对不上时才重新取。
			const auto apply = [&](const SettingViewItem& entry, const SettingValue& next)
			{
				if (Host::SetPluginSetting(pluginId, entry.id, next)) queueSettingsWrite(pluginId);
			};
			for (std::size_t index = 0; index < view.items.size(); ++index)
			{
				const SettingViewItem& entry = view.items[index];
				const std::string& row = cache.rowIds[index];
				const char* title = entry.title.c_str();
				const char* description = entry.description.c_str();
				if (entry.type == SettingType::Section) { Design::SectionHeader(title); continue; }
				if (entry.type == SettingType::Note) { Design::InfoText(description); continue; }

				// 插件可以在运行期把某一项设为不可操作：整行外包禁用，值仍然照常显示。
				ImFluent::BeginDisabled(!entry.enabled);
				switch (entry.type)
				{
				case SettingType::Toggle:
				{
					bool value = entry.value.boolean;
					if (Design::ToggleRow(row.c_str(), title, description, "", value)) apply(entry, SettingValue::Bool(value));
					break;
				}
				case SettingType::Select:
				{
					const auto current = std::find(entry.optionValues.begin(), entry.optionValues.end(), entry.value.text);
					int selected = current == entry.optionValues.end() ? 0 : static_cast<int>(current - entry.optionValues.begin());
					if (Design::ComboRow(row.c_str(), title, description, "", selected, entry.optionLabels)
						&& selected >= 0 && selected < static_cast<int>(entry.optionValues.size()))
						apply(entry, SettingValue::String(entry.optionValues[static_cast<std::size_t>(selected)]));
					break;
				}
				case SettingType::Slider:
				{
					const bool resumed = sliderDraft.row == row && sliderDraft.frame >= frame - 1;
					float value = resumed ? sliderDraft.value : static_cast<float>(entry.value.number);
					char format[8]{};
					std::snprintf(format, sizeof(format), "%%.%df", DecimalsFor(entry.step, 2));
					bool active = false;
					const bool changed = Design::SliderRow(row.c_str(), title, description, "", value,
						static_cast<float>(entry.minimum), static_cast<float>(entry.maximum), active, format);
					if (active)
					{
						// 拖动中：只记草稿。
						sliderDraft.row = row;
						sliderDraft.value = value;
						sliderDraft.frame = frame;
					}
					else
					{
						// 松手（或用键盘调了一格）：提交。
						if (sliderDraft.row == row) sliderDraft.row.clear();
						const double next = TidyNumber(entry, value);
						if ((resumed || changed) && next != entry.value.number) apply(entry, SettingValue::Number(next));
					}
					break;
				}
				case SettingType::Integer:
				{
					long long value = entry.value.integer;
					if (Design::IntegerInputRow(row.c_str(), title, description, "", value, entry.minimumInt, entry.maximumInt))
						apply(entry, SettingValue::Int(value));
					break;
				}
				case SettingType::Number:
				{
					double value = entry.value.number;
					// 声明里没写步长时，加减按钮每次走量程的十分之一（量程不小于 10 时走 1）。
					const double range = entry.maximum - entry.minimum;
					const double step = entry.step > 0.0 ? entry.step : range >= 10.0 || !(range > 0.0) ? 1.0 : range / 10.0;
					char format[8]{};
					std::snprintf(format, sizeof(format), "%%.%df", DecimalsFor(entry.step, 3));
					if (Design::NumberInputRow(row.c_str(), title, description, "", value, entry.minimum, entry.maximum, step, format))
					{
						// 输入框里可以敲任意位数，这里只去掉尾数，不强行对齐步长。
						value = std::clamp(std::round(value * 1e6) / 1e6, entry.minimum, entry.maximum);
						apply(entry, SettingValue::Number(value));
					}
					break;
				}
				case SettingType::Text:
				{
					std::string value = entry.value.text;
					if (Design::TextInputRow(row.c_str(), title, description, "", value, static_cast<int>(entry.maxLength)))
						// 输入框按字符数限长，声明的上限按 UTF-16 码元计，提交时再截一次。
						apply(entry, SettingValue::String(Inkeys::Plugin::TruncateUtf16(value, entry.maxLength)));
					break;
				}
				case SettingType::Button:
					if (Design::ButtonRow(row.c_str(), title, description, "", entry.label.c_str()))
						Host::ClickPluginSettingButton(pluginId, entry.id);
					break;
				default:
					break;
				}
				ImFluent::EndDisabled();
			}
		}
	}

	namespace
	{
		// 本次运行里改过需要重启才生效的东西（第三方插件服务、某个插件的开关、安装/卸载/升级/降级）：
		// 第三方插件块上方一直显示“重启后生效”，直到重启。
		bool restartNeeded = false;

		// 进入概览页的第一帧请求一次后台重新扫描：本页连续绘制时帧号连续，断开即视为重新进入。
		void RescanOnEnter()
		{
			static int lastFrame = -2;
			const int frame = ImGui::GetFrameCount();
			if (frame != lastFrame + 1) Host::RequestRescan();
			lastFrame = frame;
		}

		// ---- 插件图标（清单 icon，SVG 或 PNG）----
		// 按行内图标位（24 DIP）的实际像素光栅化，纹理由设置页共用的图标缓存管理（IconTextures）。按原色显示。
		ID3D11Device* frameDevice = nullptr; // 本帧绘制插件行时用的设备，由 DrawBuiltinRows / DrawOverview 设置

		ImTextureID PluginIconTexture(const Host::ViewItem& item)
		{
			if (!item.icon || !frameDevice) return 0;
			const Inkeys::Plugin::BarIcon& icon = *item.icon;
			const int pixels = (std::max)(1, static_cast<int>(std::lround(Design::Pixels(24.0F))));
			// 键是插件 ID，开发加载的另加前缀（与同 ID 的安装版分开）。
			const std::string key = std::string("plugin:") + (item.developer ? "dev:" : "") + item.id;
			const IconTextures::TextureId texture = icon.kind == Inkeys::Plugin::BarIconKind::Svg
				? (icon.svg ? IconTextures::Svg(frameDevice, key, *icon.svg, std::nullopt, pixels, pixels) : 0)
				: (icon.png ? IconTextures::Png(frameDevice, key, *icon.png, pixels, pixels) : 0);
			return static_cast<ImTextureID>(texture);
		}

		// 一个插件在概览页的一行：标题后是状态胶囊，说明是作者与版本两行，右侧是启用开关与跳转箭头。
		// 返回是否点开了详情；开关改动时写配置并记下需要重启。
		bool DrawPluginRow(const Host::ViewItem& item, void (*queueWrite)())
		{
			// 前缀与 ID 之间用 ID 里不会出现的 ':' 分隔，开发条目 example.foo 与普通条目 dev-example.foo 不会撞名。
			const std::string rowId = std::string(item.builtin ? "##builtin-plugin:" : item.developer ? "##third-party-dev:" : "##third-party:")
				+ item.id;
			const Chip chip = StatusChip(item);
			std::string description = item.author;
			description += (description.empty() ? "" : "\n") + item.version;
			// 开发加载的不走启用列表，内置插件没有开关；内置第三方插件没装或已请求卸载时也没有。
			const bool hasToggle = !item.developer && !item.builtin && item.installed && !item.pendingUninstall;
			bool enabled = item.enabled;
			// 有清单图标时画图标（保留原色），否则是默认的插件字形。
			const auto result = Design::ToggleNavigationRow(rowId.c_str(), DisplayName(item).c_str(), description.c_str(), "\uf133",
				hasToggle ? &enabled : nullptr, chip.text.c_str(), chip.tone, PluginIconTexture(item));
			if (result.toggled && Host::SetPluginEnabled(item.id, enabled))
			{
				queueWrite();
				restartNeeded = true;
			}
			return result.navigate;
		}

		// 版本串取宿主实现的接口版本（即支持的 SDK 版本）。
		std::string SupportedSdkVersion()
		{
			const auto version = Inkeys::Plugin::HostAbiVersion();
			return std::to_string(version.major) + "." + std::to_string(version.minor) + "." + std::to_string(version.patch);
		}
	}

	std::string DrawBuiltinRows(void (*queueWrite)(), ID3D11Device* device)
	{
		frameDevice = device;
		RescanOnEnter();
		const std::shared_ptr<const Host::View> view = Host::Snapshot();
		std::string opened;
		// 内置插件与内置第三方插件都在“内置插件”块里，排在三张内置卡片之后；不受第三方插件服务开关影响。
		for (const Host::ViewItem& item : view->items)
		{
			if (item.developer || !(item.builtin || item.bundled)) continue;
			if (DrawPluginRow(item, queueWrite)) opened = DetailKey(item);
		}
		return opened;
	}

	std::string DrawOverview(void (*queueWrite)(), ShellOpen shellOpen, void (*requestRestart)(), ID3D11Device* device)
	{
		frameDevice = device;
		const auto& keys = Keys();
		RescanOnEnter();
		const std::shared_ptr<const Host::View> view = Host::Snapshot();
		std::string opened;

		Design::SectionHeader(IA(keys.N).c_str());
		if (restartNeeded && Design::Notice("##third-party-restart", IA(keys.RestartTitle).c_str(), IA(keys.Restart).c_str(),
			ImFluentInfoSeverity_Informational, IA(keys.RestartNow).c_str()) && requestRestart)
			requestRestart();

		if (!view->moduleEnabled)
		{
			// 服务关闭：不列任何第三方插件，只给图标、介绍、风险警告与启用按钮。
			const float blockWidth = Design::Pixels(560.0F);
			// 与上面的块（标题或重启提示）拉开 40 DIP（行间距的 10 倍），让图标、介绍、警告与按钮自成一组。
			ImGui::Dummy({ 0.0F, Design::Pixels(40.0F) });
			Design::CenteredGlyph("\uf133", 64.0F, Design::TextPrimary);
			Design::CenteredTextCard("##third-party-introduction", IA(keys.Introduction).c_str(), blockWidth);
			Design::CenteredNotice("##third-party-risk", IA(keys.RiskTitle).c_str(), IA(keys.Risk).c_str(), ImFluentInfoSeverity_Warning,
				blockWidth);
			const std::string label = IA(keys.EnableTitle);
			const float available = ImGui::GetContentRegionAvail().x;
			const float width = Design::Pixels(Design::ButtonWidth(label.c_str()));
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0F, (available - width) * 0.5F));
			const bool enable = Design::AccentButton((label + "###third-party-enable").c_str());
			Design::LocateRow("##third-party-service", ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
			if (enable && Host::SetModuleEnabled(true))
			{
				queueWrite();
				restartNeeded = true;
			}
			return opened;
		}

		// 服务开启：最上面是服务块（蓝色信息块样式：图标、名称、支持的 SDK 版本，右侧三个按钮）。
		const std::string sdkVersion = SupportedSdkVersion();
		const int clicked = Design::ButtonGroupRow("##third-party-service", IA(keys.ServiceTitle).c_str(), sdkVersion.c_str(), "\uf133",
			{ { "import", IA(keys.Import), false, true }, { "folder", IA(keys.FolderTitle), false, false },
				{ "disable", IA(keys.Disable), false, false } }, nullptr,
			Design::GetPalette().notice[ImFluentInfoSeverity_Informational], Design::Stroke);
		if (clicked == 1 && !view->root.empty())
		{
			// 还没装过任何插件时目录不存在，直接打开会静默失败；先补建再交给业务线程打开（同日志目录）。
			(void)CreateDirectoryW(view->root.c_str(), nullptr);
			shellOpen(view->root);
		}
		if (clicked == 2 && Host::SetModuleEnabled(false))
		{
			queueWrite();
			restartNeeded = true;
		}
		if (view->skip != SkipReason::None)
			Design::Notice("##third-party-skipped", IA(keys.SkippedTitle).c_str(),
				IA(view->skip == SkipReason::SafeMode ? keys.SkippedSafeMode : keys.SkippedCrash).c_str(),
				ImFluentInfoSeverity_Informational);
		Design::Divider();

		// 第三方列表不含内置插件与内置第三方插件（它们在上面的“内置插件”块里）。
		const auto listed = [](const Host::ViewItem& item) { return !item.builtin && (!item.bundled || item.developer); };
		const bool anyThirdParty = std::any_of(view->items.begin(), view->items.end(), listed);
		if (!view->scanned) Design::InfoText(IA(keys.Scanning).c_str());
		else if (!anyThirdParty) Design::InfoText(IA(keys.Empty).c_str());
		else
		{
			for (const Host::ViewItem& item : view->items)
				if (listed(item) && DrawPluginRow(item, queueWrite)) opened = DetailKey(item);
		}
		return opened;
	}

	DetailHeader GetDetailHeader(const std::string& pluginId)
	{
		DetailHeader header;
		const std::shared_ptr<const Host::View> view = Host::Snapshot();
		const Host::ViewItem* item = Find(*view, pluginId);
		if (!item) return header;
		header.found = true;
		header.title = DisplayName(*item);
		header.subtitle = item->version;
		const Chip chip = StatusChip(*item);
		header.chip = chip.text;
		header.chipTone = static_cast<int>(chip.tone);
		return header;
	}

	std::string DisplayNameOf(const std::string& pluginId)
	{
		const std::shared_ptr<const Host::View> view = Host::Snapshot();
		// 开发加载的条目排在前面，同 ID 时取它（与正在运行的那一份一致）。
		for (const Host::ViewItem& item : view->items)
			if (!item.builtin && item.id == pluginId) return item.name;
		for (const Host::ViewItem& item : view->items)
			if (item.id == pluginId) return item.name;
		return pluginId;
	}

	bool FlushSettings(const std::string& pluginId)
	{
		return Host::FlushPluginSettings(pluginId);
	}

	void SetSettingsChangeWake(void (*wake)())
	{
		Inkeys::Plugin::GlobalSettingsStore().SetChangeListener(wake ? std::function<void()>(wake) : std::function<void()>());
	}

	namespace
	{
		// 插件介绍：占满内容区宽度的纯白卡片（与赞助页同一种 Filled 卡片），卡片内正文自动换行，不带“i”图标。
		// 现在是纯文本；以后支持 Markdown 时只替换这个函数。没有介绍时不画卡片。
		void DrawIntroduction(const std::string& description)
		{
			Design::TextCard("##plugin-introduction-card", description.c_str());
		}

		// 详情页的页签：0“插件设置”，1“插件属性”。进入详情页（本页的帧号不连续）或换了一个插件时回到“插件设置”。
		struct DetailTabState
		{
			std::string key;
			int lastFrame = -2;
			int selected = 0;
		} detailTab;
	}

	void DrawDetail(const std::string& pluginId, void (*queueWrite)(), ShellOpen shellOpen,
		QueueSettingsWrite queueSettingsWrite, QueuePackageAction queuePackageAction)
	{
		const auto& keys = Keys();
		const auto& detail = keys.Detail;
		const std::shared_ptr<const Host::View> view = Host::Snapshot();
		const Host::ViewItem* item = Find(*view, pluginId);
		if (!item) return;

		const int frame = ImGui::GetFrameCount();
		// pluginId 是详情键：内置插件带前缀，所以内置与同 ID 的第三方目录之间切换也算换了插件。
		if (frame != detailTab.lastFrame + 1 || detailTab.key != pluginId)
		{
			detailTab.key = pluginId;
			detailTab.selected = 0;
		}
		detailTab.lastFrame = frame;

		// 页头（名称、状态胶囊、版本号）由设置页画。紧接着是需要用户注意的状态：不能加载、加载失败、被自动禁用、运行中出错，
		// 下面给一个复制按钮，复制完整的状态与原因。
		const bool attention = item->state == Host::ItemState::Blocked || item->state == Host::ItemState::RuntimeFailed
			|| item->state == Host::ItemState::AutoDisabled || item->state == Host::ItemState::Quarantined;
		if (attention)
		{
			const std::string reason = ReasonText(*item);
			// 托管插件缺少 .NET 10 运行时：说明旁边给一个按钮，经设置页的后台队列打开微软的官方下载页。
			const bool runtimeMissing = item->state == Host::ItemState::RuntimeFailed && item->runState == RunState::RuntimeMissing;
			const std::string download = runtimeMissing ? IA(keys.DotnetDownload) : std::string();
			if (Design::Notice("##third-party-state", StateText(*item).c_str(), reason.c_str(), ImFluentInfoSeverity_Critical,
				runtimeMissing ? download.c_str() : nullptr) && runtimeMissing)
				shellOpen(DotnetDownloadUrl);
			const std::string copied = StateText(*item) + (reason.empty() ? std::string() : ": " + reason);
			(void)Design::CopyButton("##third-party-state-copy", IA(I18nKey.Operate.Copy).c_str(), copied.c_str());
		}
		// 本次启动时暂存更新被拒绝或已回滚：插件仍在用旧版本。只是说明，不改变插件状态。
		if (item->updateSkipped)
		{
			std::string text = IA(detail.UpdateSkipped);
			if (!item->updateSkippedDetail.empty()) text += " (" + item->updateSkippedDetail + ")";
			Design::Notice("##third-party-update-skipped", IA(detail.UpdateSkippedTitle).c_str(), text.c_str(),
				ImFluentInfoSeverity_Warning);
			(void)Design::CopyButton("##third-party-update-skipped-copy", IA(I18nKey.Operate.Copy).c_str(), text.c_str());
		}

		// ---- 控制块：启用开关；内置第三方插件另有版本说明与安装/卸载/升级/降级 ----
		// 开发加载的条目不走启用列表，内置插件没有启用开关，都不提供开关；内置第三方插件没安装或已请求卸载时也不提供。
		if (!item->developer && !item->builtin && item->installed && !item->pendingUninstall)
		{
			bool enabled = item->enabled;
			if (Design::ToggleRow("##third-party-plugin-enable", IA(detail.EnableTitle).c_str(),
				IA(detail.EnableDescription).c_str(), "\uf60e", enabled,
				IA(I18nKey.SettingsUI.Design.NextStartupRequired).c_str()))
			{
				if (Host::SetPluginEnabled(item->id, enabled))
				{
					queueWrite();
					restartNeeded = true;
				}
			}
		}
		if (item->bundled)
		{
			// 自带版本与本地版本：运行的始终是本地版本，宿主不会自动用自带版本覆盖。
			std::string versions = IA(detail.BundledVersion) + " " + (item->bundledVersion.empty() ? "-" : item->bundledVersion)
				+ "  ·  " + IA(detail.LocalVersion) + " " + (item->installed ? (item->version.empty() ? "-" : item->version) : IA(keys.State.NotInstalled));
			versions += "\n" + IA(detail.BundledNote);
			Design::Notice("##bundled-versions", IA(detail.BundledTitle).c_str(), versions.c_str(), ImFluentInfoSeverity_Informational);
			if (item->pendingUninstall)
				Design::Notice("##bundled-pending-uninstall", IA(detail.PendingUninstallTitle).c_str(), IA(detail.PendingUninstall).c_str(),
					ImFluentInfoSeverity_Informational);
			else if (item->pendingUpdate)
				Design::Notice("##bundled-pending-update", IA(detail.PendingUpdateTitle).c_str(), IA(detail.PendingUpdate).c_str(),
					ImFluentInfoSeverity_Informational);

			// 操作按钮：没安装时只有“安装”；装好后同一位置换成“卸载”，版本不同时再加“升级”或“降级”。
			// 已请求卸载时不再给操作；进行中时按钮置灰。
			const bool busy = item->packageBusy;
			const std::string working = busy ? IA(detail.Working) : std::string();
			const char* note = busy ? working.c_str() : nullptr;
			std::optional<PackageAction> action;
			if (!item->installed)
			{
				if (Design::ButtonGroupRow("##bundled-package", IA(detail.PackageTitle).c_str(), IA(detail.PackageNotInstalled).c_str(),
					"\uf150", { { "install", IA(detail.Install), true, busy } }, note) == 0) action = PackageAction::Install;
			}
			else if (!item->pendingUninstall)
			{
				const int clicked = item->bundledComparison == 0
					? Design::ButtonGroupRow("##bundled-package", IA(detail.PackageTitle).c_str(), IA(detail.PackageInstalled).c_str(),
						"\uf150", { { "uninstall", IA(detail.Uninstall), false, busy } }, note)
					: Design::ButtonGroupRow("##bundled-package", IA(detail.PackageTitle).c_str(), IA(detail.PackageInstalled).c_str(),
						"\uf150", { { "uninstall", IA(detail.Uninstall), false, busy },
							{ "replace", IA(item->bundledComparison > 0 ? detail.Upgrade : detail.Downgrade), true, busy } }, note);
				if (clicked == 0) action = PackageAction::Uninstall;
				else if (clicked == 1) action = PackageAction::Replace;
			}
			// 先标为“进行中”（防止连点），再交给后台队列；已在进行时什么都不做。安装、卸载、升级、降级都要重启才生效。
			if (action && queuePackageAction && Host::BeginPackageOperation(item->id))
			{
				queuePackageAction(*action, item->id, item->name);
				restartNeeded = true;
			}
		}

		// ---- 介绍：前后各一条分割线 ----
		if (!item->description.empty())
		{
			Design::Divider();
			DrawIntroduction(item->description);
		}
		Design::Divider();

		std::vector<std::string> tabs{ IA(detail.SettingsTab), IA(detail.PropertiesTab) };
		Design::TabStrip("plugin-detail-tabs", tabs, detailTab.selected);
		if (detailTab.selected != 1)
		{
			// 与内置插件同 ID 的目录：设置取值归内置插件，这里不画可编辑的设置项，免得改到内置插件的设置。
			if (item->builtinIdTaken)
			{
				Design::Text(IA(keys.Settings.BuiltinConflict).c_str(), ImFluentTextStyle_Body, Design::TextSecondary);
				return;
			}
			// 设置取值属于本地安装：没安装时只给一句说明。
			if (!item->installed)
			{
				Design::Text(IA(keys.Settings.NotInstalled).c_str(), ImFluentTextStyle_Body, Design::TextSecondary);
				return;
			}
			// 插件声明的设置项。插件没加载时也可以查看和修改，只是没有通知，它下次加载时读到新值。
			DrawSettings(item->id, queueSettingsWrite);
			return;
		}

		// ---- 插件属性：清单信息，值都可以复制 ----
		const std::string copy = IA(I18nKey.Operate.Copy);
		const auto copyRow = [&copy](const char* id, const std::string& title, const std::string& value)
		{
			if (Design::ButtonRow(id, title.c_str(), value.c_str(), "", copy.c_str())) ImGui::SetClipboardText(value.c_str());
		};
		InfoRow("##third-party-info-state", IA(detail.Status), StateText(*item), "");
		copyRow("##third-party-info-id", IA(detail.Id), item->id);
		if (!item->version.empty()) copyRow("##third-party-info-version", IA(detail.Version), item->version);
		if (!item->author.empty()) copyRow("##third-party-info-author", IA(detail.Author), item->author);
		if (!item->url.empty())
		{
			if (IsWebUrl(item->url))
			{
				if (Design::ButtonRow("##third-party-info-url", IA(detail.Website).c_str(), item->url.c_str(), "",
					IA(keys.Open).c_str()))
					shellOpen(Widen(item->url));
			}
			else copyRow("##third-party-info-url", IA(detail.Website), item->url);
		}
		if (!item->sdk.empty()) copyRow("##third-party-info-sdk", IA(detail.Sdk), item->sdk);
		if (!item->minHostVersion.empty())
			copyRow("##third-party-info-min-host", IA(detail.MinHost), item->minHostVersion);
		if (!item->capabilities.empty())
		{
			std::string joined;
			for (const std::string& capability : item->capabilities) joined += (joined.empty() ? "" : ", ") + capability;
			copyRow("##third-party-info-capabilities", IA(detail.Capabilities), joined);
		}
		// 内置插件的代码与资源在 Inkeys.exe 里，不显示插件目录（它的 Data 目录只在要用时才建）；没安装的也没有目录。
		if (!item->builtin && item->installed && Design::ButtonRow("##third-party-info-folder", IA(detail.Folder).c_str(), Narrow(item->directory).c_str(),
			"", IA(keys.Open).c_str()))
		{
			if (!item->directory.empty()) shellOpen(item->directory);
		}
		// 插件自己的日志文件夹：插件没写过日志、没启用时也能打开，不存在就先建立（同设置的日志页）。没安装的没有目录。
		if (item->installed && Design::ButtonRow("##third-party-info-log-folder", IA(detail.LogFolder.N).c_str(),
			IA(detail.LogFolder.E).c_str(), "\uf42e", IA(keys.Open).c_str()))
		{
			if (const std::wstring logs = Host::PreparePluginLogDirectory(*item); !logs.empty()) shellOpen(logs);
		}
	}

	PackageOutcome RunPackageAction(PackageAction action, const std::string& pluginId, bool keepData)
	{
		Host::PackageResult result;
		switch (action)
		{
		case PackageAction::Install: result = Host::InstallBundled(pluginId); break;
		case PackageAction::Replace: result = Host::ReplaceWithBundled(pluginId); break;
		case PackageAction::Uninstall: result = Host::UninstallBundled(pluginId, keepData); break;
		}
		PackageOutcome outcome;
		outcome.ok = result.ok;
		outcome.deferred = result.deferred;
		outcome.detail = std::move(result.detail);
		// 安装会启用它，卸载会先关掉它（即使删除失败也已关掉），都改了启用列表。
		outcome.needsConfigWrite = action != PackageAction::Replace;
		return outcome;
	}

	void CancelPackageAction(const std::string& pluginId)
	{
		Host::CancelPackageOperation(pluginId);
	}
}

namespace Inkeys::UI::Setting::Search
{
	namespace PluginHost = Inkeys::Plugin::Host;

	bool Index::PluginsChanged() const
	{
		return pluginView != PluginHost::Snapshot()
			|| settingsRevision != Inkeys::Plugin::GlobalSettingsStore().Revision();
	}

	void Index::BuildPluginEntries()
	{
		using Inkeys::Plugin::GlobalSettingsStore;
		using Inkeys::Plugin::SettingType;
		const auto view = PluginHost::Snapshot();
		pluginView = view;
		auto& store = GlobalSettingsStore();
		settingsRevision = store.Revision();
		if (!view) return;
		const auto path = IA(I18nKey.SettingsUI.PlugIn.N);
		for (const auto& item : view->items)
		{
			const bool builtin = !item.developer && (item.builtin || item.bundled);
			if (!builtin && !(view->moduleEnabled && view->scanned && !item.builtin && (!item.bundled || item.developer))) continue;
			const auto key = Plugins::DetailKey(item);
			// 同 ID 的开发加载条目与普通条目沿用详情页的优先级。
			if (Plugins::Find(*view, key) != &item) continue;
			Entry plugin;
			plugin.glyph = "\uf133";
			plugin.target.destination = { Design::PageId::Plugins };
			plugin.target.plugin = key;
			const auto name = Plugins::DisplayName(item);
			Text text;
			text.title = name;
			text.landing = true;
			text.path = path;
			entries.push_back(plugin);
			texts.push_back(std::move(text));
			if (!item.installed || item.builtinIdTaken) continue;
			const auto local = store.View(item.id, I18n::locale().codeUtf8);
			if (!local.declared || !local.Valid()) continue;
			const auto english = store.View(item.id, "en-US");
			for (const auto& field : local.items)
			{
				if (field.id.empty() || field.type == SettingType::Section || field.type == SettingType::Note) continue;
				Text row;
				row.title = field.title;
				row.path = path + " › " + name;
				if (!field.description.empty()) row.descriptions.push_back(field.description);
				row.options = field.optionLabels;
				for (const auto& translation : english.items)
					if (translation.id == field.id) { row.english = translation.title; break; }
				plugin.target.row = "##third-party-setting-" + item.id + "-" + field.id;
				entries.push_back(plugin);
				texts.push_back(std::move(row));
			}
		}
	}

	bool State::PreparePluginNavigation(const Target& target)
	{
		const auto view = PluginHost::Snapshot();
		if (!view || view != pluginView || !Plugins::Find(*view, target.plugin)) return false;
		if (!target.row.empty() && settingsRevision != Inkeys::Plugin::GlobalSettingsStore().Revision()) return false;
		// 同一详情页的属性页签可能仍然处于选中状态。
		Plugins::detailTab.selected = 0;
		return true;
	}
}
