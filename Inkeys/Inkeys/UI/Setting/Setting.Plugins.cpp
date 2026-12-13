#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Setting.Controls.h"
#include "../../../IdtI18n.h"
#include "../../../IdtI18nKeys.g.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

import Inkeys.Plugin.Manifest;
import Inkeys.Plugin.Catalog;
import Inkeys.Plugin.Guard;
import Inkeys.Plugin.Runtime;
import Inkeys.Plugin.Host;
#include "Setting.Plugins.h"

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

		const Host::ViewItem* Find(const Host::View& view, const std::string& pluginId)
		{
			// 开发加载的条目排在最前，与同 ID 的普通条目并存时优先显示它。
			const auto found = std::find_if(view.items.begin(), view.items.end(),
				[&pluginId](const Host::ViewItem& item) { return item.id == pluginId; });
			return found == view.items.end() ? nullptr : &*found;
		}

		std::string DisplayName(const Host::ViewItem& item)
		{
			return item.developer ? item.name + " (" + IA(Keys().DeveloperTag) + ")" : item.name;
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
	}

	std::string DrawOverview(void (*queueWrite)(), ShellOpen shellOpen)
	{
		const auto& keys = Keys();
		// 进入本页的第一帧请求一次后台重新扫描：本页连续绘制时帧号连续，断开即视为重新进入。
		static int lastFrame = -2;
		const int frame = ImGui::GetFrameCount();
		if (frame != lastFrame + 1) Host::RequestRescan();
		lastFrame = frame;

		const std::shared_ptr<const Host::View> view = Host::Snapshot();
		std::string opened;

		Design::SectionHeader(IA(keys.N).c_str());
		if (!view->moduleEnabled)
		{
			// 总开关关闭时，启用入口就是风险说明上的确认按钮：先看到风险，再决定启用。
			if (Design::Notice("##third-party-risk", IA(keys.RiskTitle).c_str(), IA(keys.Risk).c_str(),
				ImFluentInfoSeverity_Warning, IA(keys.Acknowledge).c_str()))
			{
				if (Host::SetModuleEnabled(true)) queueWrite();
			}
		}
		else
		{
			Design::Notice("##third-party-risk-enabled", IA(keys.RiskTitle).c_str(), IA(keys.Risk).c_str(),
				ImFluentInfoSeverity_Warning);
			bool enabled = true;
			if (Design::ToggleRow("##third-party-enable", IA(keys.EnableTitle).c_str(), IA(keys.EnableDescription).c_str(),
				"\ue7e8", enabled, IA(I18nKey.SettingsUI.Design.NextStartupRequired).c_str()))
			{
				if (Host::SetModuleEnabled(enabled)) queueWrite();
			}
		}
		if (view->skip != SkipReason::None)
			Design::Notice("##third-party-skipped", IA(keys.SkippedTitle).c_str(),
				IA(view->skip == SkipReason::SafeMode ? keys.SkippedSafeMode : keys.SkippedCrash).c_str(),
				ImFluentInfoSeverity_Informational);

		if (Design::ButtonRow("##third-party-folder", IA(keys.FolderTitle).c_str(), IA(keys.FolderDescription).c_str(),
			"\ue838", IA(keys.Open).c_str()))
		{
			if (!view->root.empty()) shellOpen(view->root);
		}

		if (!view->scanned) Design::InfoText(IA(keys.Scanning).c_str());
		else if (view->items.empty()) Design::InfoText(IA(keys.Empty).c_str());
		else
		{
			for (const Host::ViewItem& item : view->items)
			{
				// 说明分两行：版本与作者；状态与原因。
				std::string description;
				if (!item.version.empty()) description = IA(keys.Detail.Version) + " " + item.version;
				if (!item.author.empty()) description += (description.empty() ? "" : "  ·  ") + item.author;
				const std::string reason = ReasonText(item);
				description += (description.empty() ? "" : "\n") + StateText(item) + (reason.empty() ? "" : ": " + reason);
				const std::string rowId = std::string(item.developer ? "##third-party-dev-" : "##third-party-") + item.id;
				if (Design::NavigationRow(rowId.c_str(), DisplayName(item).c_str(), description.c_str(), "\ue74c"))
					opened = item.id;
			}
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
		return header;
	}

	void DrawDetail(const std::string& pluginId, void (*queueWrite)(), ShellOpen shellOpen)
	{
		const auto& keys = Keys();
		const auto& detail = keys.Detail;
		const std::shared_ptr<const Host::View> view = Host::Snapshot();
		const Host::ViewItem* item = Find(*view, pluginId);
		if (!item) return;

		// 需要用户注意的状态放在最上面：不能加载、加载失败、被自动禁用、运行中出错。
		const bool attention = item->state == Host::ItemState::Blocked || item->state == Host::ItemState::RuntimeFailed
			|| item->state == Host::ItemState::AutoDisabled || item->state == Host::ItemState::Quarantined;
		if (attention)
		{
			const std::string reason = ReasonText(*item);
			Design::Notice("##third-party-state", StateText(*item).c_str(), reason.c_str(), ImFluentInfoSeverity_Warning);
		}
		if (!item->description.empty()) Design::InfoText(item->description.c_str(), ImFluentTextStyle_Body);

		// 开发加载的条目不走启用列表，不提供开关。
		if (!item->developer)
		{
			bool enabled = item->enabled;
			if (Design::ToggleRow("##third-party-plugin-enable", IA(detail.EnableTitle).c_str(),
				IA(detail.EnableDescription).c_str(), "\ue7e8", enabled,
				IA(I18nKey.SettingsUI.Design.NextStartupRequired).c_str()))
			{
				if (Host::SetPluginEnabled(item->id, enabled)) queueWrite();
			}
		}

		Design::SectionHeader(IA(detail.InfoSection).c_str());
		InfoRow("##third-party-info-state", IA(detail.Status), StateText(*item), "");
		InfoRow("##third-party-info-id", IA(detail.Id), item->id, "");
		if (!item->version.empty()) InfoRow("##third-party-info-version", IA(detail.Version), item->version, "");
		if (!item->author.empty()) InfoRow("##third-party-info-author", IA(detail.Author), item->author, "");
		if (!item->url.empty())
		{
			if (IsWebUrl(item->url))
			{
				if (Design::ButtonRow("##third-party-info-url", IA(detail.Website).c_str(), item->url.c_str(), "",
					IA(keys.Open).c_str()))
					shellOpen(Widen(item->url));
			}
			else InfoRow("##third-party-info-url", IA(detail.Website), item->url, "");
		}
		if (!item->sdk.empty()) InfoRow("##third-party-info-sdk", IA(detail.Sdk), item->sdk, "");
		if (!item->minHostVersion.empty())
			InfoRow("##third-party-info-min-host", IA(detail.MinHost), item->minHostVersion, "");
		if (!item->capabilities.empty())
		{
			std::string joined;
			for (const std::string& capability : item->capabilities) joined += (joined.empty() ? "" : ", ") + capability;
			InfoRow("##third-party-info-capabilities", IA(detail.Capabilities), joined, "");
		}
		if (Design::ButtonRow("##third-party-info-folder", IA(detail.Folder).c_str(), Narrow(item->directory).c_str(),
			"", IA(keys.Open).c_str()))
		{
			if (!item->directory.empty()) shellOpen(item->directory);
		}
	}
}
