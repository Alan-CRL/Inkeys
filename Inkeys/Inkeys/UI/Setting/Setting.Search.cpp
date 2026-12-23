#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Setting.Search.h"
#include "Setting.Plugins.h"
#include "imgui/imgui.h"
#include "../../../IdtI18n.h"
#include "../../../resource.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <system_error>
#include <sstream>
#include <string_view>
#include <utility>

import Inkeys.Other.Json;

namespace Inkeys::UI::Setting::Search
{
	namespace
	{
		using Design::NavigationDestination;
		using Design::DrawingSubpage;
		using Design::Section;
		using Design::PageId;
		struct Definition
		{
			const char* id;
			NavigationDestination destination;
			DrawingSubpage drawing;
			const char* title;
			const char* description;
			const char* options;
			const char* parent;
		};

		constexpr Definition items[] = {
#define SEARCH(id, page, section, detail, title, description, options, parent) \
	{ id, { PageId::page, Section::section }, DrawingSubpage::detail, title, description, options, parent },
#define SEARCH_NAMED(name, ...) SEARCH(__VA_ARGS__)
#include "Setting.Search.Pages.def"
#include "Setting.Search.def"
#undef SEARCH_NAMED
#undef SEARCH
		};

		::Json::Value LoadWords(int resource)
		{
			// 别名和同义词分别加载。加载失败不影响标题、说明和选项的匹配。
			const HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), L"JSON");
			if (!res) return {};
			const auto handle = LoadResource(nullptr, res);
			const auto data = handle ? static_cast<const char*>(LockResource(handle)) : nullptr;
			if (!data) return {};
			const std::string source(data, SizeofResource(nullptr, res));
			std::istringstream stream(Inkeys::Json::removeJsoncComments(source));
			::Json::Value root;
			::Json::CharReaderBuilder reader;
			std::string error;
			if (!::Json::parseFromStream(reader, stream, &root, &error) || !root.isObject()) return {};
			return root;
		}

		Synonyms ReadSynonyms(const char* locale)
		{
			static const auto root = LoadWords(IDR_SETTING_SEARCH_SYNONYMS);
			Synonyms groups;
			if (!root[locale].isArray()) return groups;
			for (const auto& group : root[locale])
			{
				if (!group.isArray()) continue;
				std::vector<std::string> words;
				for (const auto& item : group)
					if (item.isString()) words.push_back(item.asString());
				if (words.size() >= 2) groups.push_back(std::move(words));
			}
			return groups;
		}

		void ReadAliases(const ::Json::Value& group, const char* locale, std::vector<std::string>& out)
		{
			if (!group.isObject() || !group[locale].isArray()) return;
			for (const auto& value : group[locale])
				if (value.isString() && !value.asString().empty()) out.push_back(value.asString());
		}

		void ReadKeys(std::string_view keys, std::vector<std::string>& output)
		{
			while (!keys.empty())
			{
				const auto sep = keys.find('|');
				auto label = IA(std::string(keys.substr(0, sep)));
				if (!label.empty()) output.push_back(std::move(label));
				if (sep == std::string_view::npos) break;
				keys.remove_prefix(sep + 1);
			}
		}

		void AppendPath(std::string& path, const std::string& part)
		{
			if (part.empty() || path == part) return;
			if (!path.empty()) path += " › ";
			path += part;
		}

		const char* Describe(const Definition& item, std::string& path)
		{
			const char* glyph = "\uf6a9";
			Design::ForEachNavigationPage([&](const Design::NavigationEntry& page) {
				if (item.destination.page != page.page) return;
				path = IA(page.labelKey);
				glyph = page.glyph;
				for (const auto& section : page.children)
					if (section.section == item.destination.section) AppendPath(path, IA(section.labelKey));
			});
			const auto& draw = I18nKey.SettingsUI.Draw;
			switch (item.drawing)
			{
			case DrawingSubpage::SmartDrawing: AppendPath(path, IA(draw.SmartDrawing.Name)); break;
			case DrawingSubpage::Cursor: AppendPath(path, IA(draw.Cursor.N)); break;
			case DrawingSubpage::PalmEraser: AppendPath(path, IA(draw.Eraser.PalmEraser.N)); break;
			case DrawingSubpage::SpeedEraser: AppendPath(path, IA(draw.Eraser.Kind.Speed)); break;
			case DrawingSubpage::EraserShape: AppendPath(path, IA(draw.Eraser.ShapeEntry.N)); break;
			default: break;
			}
			return glyph;
		}

		bool Hidden(std::string_view parent, const Conditions& c)
		{
			if (parent == "edge-lighting") return !c.edgeLighting;
			if (parent == "status-indicator") return !c.statusIndicator;
			if (parent == "bar-stow-enable") return !c.barStow;
			if (parent == "bar-stow-hover") return !c.barStow || !c.barStowHover;
			if (parent == "startup-preview") return !c.startupPreview;
			if (parent == "##eraser-automatic") return !c.eraserAutomatic;
			if (parent == "##palm-eraser-size-mode") return !c.palmDynamic;
			if (parent == "animation") return !c.animation;
			return false;
		}

		const Definition* Parent(const Entry& entry, const Conditions& conditions)
		{
			if (entry.parent.empty()) return nullptr;
			std::string_view parent = entry.parent;
			if (!Hidden(parent, conditions))
			{
				// 速度橡皮开启后，各设备仍有独立开关，优先指向实际隐藏该项的设备组。
				const auto& row = entry.target.row;
				if ((row == "3/##eraser-response" && !conditions.speedTip)
					|| (row == "4/##eraser-response" && !conditions.speedTail)
					|| (row == "##eraser-touch-area" && !conditions.speedTouch))
					parent = "##eraser-devices";
				else return nullptr;
			}
			// 总开关关闭时，悬停展开这一行本身也不显示，改指向总开关。
			if (parent == "bar-stow-hover" && !conditions.barStow) parent = "bar-stow-enable";
			for (const auto& item : items)
				if (parent == item.id) return &item;
			return nullptr;
		}

		std::string Prerequisite(const Definition& parent, const Entry& entry)
		{
			const auto& eraser = I18nKey.SettingsUI.Draw.Eraser;
			const std::string_view id = parent.id;
			std::string label = IA(parent.title);
			// 下拉框需要选择具体模式；设备组则提示实际未勾选的设备。
			if (id == "##palm-eraser-size-mode")
			{
				AppendPath(label, IA(eraser.PalmEraser.SizeModeDynamic));
				return label;
			}
			if (id == "##eraser-devices")
			{
				const auto& row = entry.target.row;
				label = IA(row == "3/##eraser-response" ? eraser.Input.PenTip
					: row == "4/##eraser-response" ? eraser.Input.PenTail : eraser.Input.Touch);
			}
			auto hint = IA(I18nKey.SettingsUI.Search.Requires);
			const auto pos = hint.find("{0}");
			if (pos != std::string::npos) hint.replace(pos, 3, label);
			return hint;
		}

		void Collect(const char* input, void* context, ImVector<ImFluentSuggestion>& output)
		{
			auto& state = *static_cast<State*>(context);
			state.visible.clear();
			if (!input || !*input) return;
			if (!state.Refresh()) return;
			const auto& matches = state.matcher.Find(input);
			if (matches.empty()) return;
			state.ReadEraserConditions();
			state.hints.clear();
			state.hints.reserve(matches.size());
			for (const auto index : matches)
			{
				const auto& entry = state.entries[index];
				// 手动构建没有构建详情链接。
				if (!state.conditions.buildDetails && entry.target.row == "##version-build-details") continue;
				const auto& text = state.texts[index];
				const auto& highlight = state.matcher.Highlights(index);
				const char* subtitle = text.path.c_str();
				int hintBytes = 0;
				if (const auto* parent = Parent(entry, state.conditions))
				{
					// 保留前置操作提示，不能让别名挤掉用户需要先开启的设置。
					state.hints.push_back(Prerequisite(*parent, entry) + " · " + text.path);
					subtitle = state.hints.back().c_str();
				}
				else if (!highlight.hint.empty() && highlight.hint != text.path)
				{
					state.hints.push_back(highlight.hint + " · " + text.path);
					hintBytes = static_cast<int>(highlight.hint.size());
					subtitle = state.hints.back().c_str();
				}
				state.visible.push_back(index);
				const auto& key = entry.target.row.empty() ? entry.target.plugin : entry.target.row;
				output.push_back({ text.title.c_str(), subtitle, entry.glyph, entry.pageKey ? entry.pageKey : key.c_str(),
					highlight.title.data(), static_cast<int>(highlight.title.size() / 2), hintBytes });
			}
		}
	}

	bool Index::Current() const
	{
		return !entries.empty() && language == I18n::revision() && !PluginsChanged();
	}

	void State::OnShow(std::uint64_t serial)
	{
		if (serial == 0) return;
		if (preparedShow != serial)
		{
			preparedShow = serial;
			prepareAttempts = 0;
		}
		// 只在任务完成时接收结果，开屏动画和抢先输入都不等待后台线程。
		if (preparing.valid())
		{
			if (preparing.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
			try { static_cast<Index&>(*this) = preparing.get(); }
			catch (const std::exception&) { /* 本次打开还可重试一次。 */ }
		}
		else if (prepareAttempts != 0) return;
		if (Current() || prepareAttempts >= 2)
		{
			prepareAttempts = 2;
			return;
		}

		// 后台任务不捕获窗口和控件。失败或构建期间版本改变时限次重试，避免逐帧创建线程。
		while (prepareAttempts < 2)
		{
			++prepareAttempts;
			try
			{
				preparing = std::async(std::launch::async, [] {
					Index index;
					index.Build();
					return index;
				});
				return;
			}
			catch (const std::system_error&) { /* 调度持续失败时由首次有效查询兜底。 */ }
		}
	}

	bool State::Refresh()
	{
		if (preparing.valid()) return false;
		if (!Current()) Build();
		return Current();
	}

	void Index::Build()
	{
		const auto revision = I18n::revision();
		// 只读取英文资源，不提交语言切换。翻译与别名都不依赖页面是否访问过。
		const auto locale = I18n::locale().codeUtf8;
		const bool englishLocale = std::string_view(locale) == "en-US";
		static I18n::PreparedLanguage english;
		// 英文界面直接使用当前标题。准备失败时，等下次索引重建再尝试。
		if (!englishLocale && english.values.empty()) (void)I18n::prepare(1, L"JSON", L"en-US", english);
		static const auto aliases = LoadWords(IDR_SETTING_SEARCH_ALIASES);
		entries.clear();
		texts.clear();
		auto append = [&](const char* titleKey, Entry entry, Text text) {
			text.landing = entry.target.row.empty();
			const auto& group = aliases[titleKey];
			ReadAliases(group, locale, text.aliases);
			ReadAliases(group, "common", text.commonAliases);
			if (!englishLocale)
			{
				if (const auto found = english.values.find(titleKey); found != english.values.end()) text.english = found->second;
				ReadAliases(group, "en-US", text.englishAliases);
			}
			if (std::string_view(locale) != "en-GB") ReadAliases(group, "en-GB", text.englishAliases);
			entries.push_back(std::move(entry));
			texts.push_back(std::move(text));
		};

		// 先加入页面本身，避免搜“外观”等标题时只能得到路径中含该词的设置行。
		Design::ForEachNavigationPage([&](const Design::NavigationEntry& page) {
			auto addPage = [&](Section section, const char* key, const char* glyph) {
				Entry entry;
				entry.target.kind = Target::Kind::Page;
				entry.target.destination = Design::NormalizeDestination({ page.page, section });
				entry.pageKey = key;
				entry.glyph = glyph;
				Text text;
				text.title = IA(key);
				if (text.title.empty()) return;
				text.path = IA(section == Section::None ? I18nKey.SettingsUI.Design.NavigationTitle : page.labelKey);
				if (page.page == PageId::Feedback) text.descriptions.push_back(IA(I18nKey.SettingsUI.Feedback.Description));
				if (page.page == PageId::Support) text.aliases.push_back(IA(I18nKey.SettingsUI.Design.HomeSponsorAction));
				append(key, std::move(entry), std::move(text));
			};
			addPage(Section::None, page.labelKey, page.glyph);
			for (const auto& child : page.children) addPage(child.section, child.labelKey, child.glyph);
		});
		for (const auto& item : items)
		{
			Text text;
			text.title = IA(item.title);
			if (text.title.empty()) continue;
			Entry entry;
			entry.target.destination = item.destination;
			entry.target.drawing = item.drawing;
			entry.target.row = item.id;
			entry.parent = item.parent;
			entry.glyph = Describe(item, text.path);
			const auto& id = entry.target.row;
			if (id == "##community" || id == "##restart" || id == "##exit")
			{
				entry.target.kind = Target::Kind::Sidebar;
				entry.glyph = id == "##community" ? "\uf5a8" : id == "##restart" ? "\uf13d" : "\uf369";
				text.path = IA(I18nKey.SettingsUI.Design.NavigationTitle);
			}
			if (item.destination.page == Design::PageId::Components)
			{
				// 切到实际分组才会提交对应的动态行，全部页使用的是不同的网格卡片。
				if (id == "Inkeys.Bar.UserDivider") entry.target.componentGroup = 1;
				else if (id.starts_with("Component.ShortcutButton.RollCall.")) entry.target.componentGroup = 3;
				else if (id.starts_with("Component.ShortcutButton.Linkage.")) entry.target.componentGroup = 4;
				else if (id.starts_with("Component.ShortcutButton.")) entry.target.componentGroup = 2;
			}
			if (item.destination.page == Design::PageId::Plugins)
			{
				const auto& plugin = I18nKey.SettingsUI.PlugIn;
				if (id == "ppt-helper" || id.starts_with("##ppt-"))
				{
					entry.target.builtin = Target::Builtin::Ppt;
					if (id != "ppt-helper") AppendPath(text.path, IA(plugin.PPTHelper.N));
				}
				else if (id == "super-top" || id == "##super-top-enable")
				{
					entry.target.builtin = Target::Builtin::SuperTop;
					if (id != "super-top") AppendPath(text.path, IA(plugin.SuperTop.N));
				}
				else if (id == "ddb" || id.starts_with("##ddb-"))
				{
					entry.target.builtin = Target::Builtin::Ddb;
					if (id != "ddb") AppendPath(text.path, IA(plugin.DesktopDrawpadBlocker.N));
				}
				if (id == "ppt-helper" || id == "super-top" || id == "ddb") entry.target.row.clear();
			}
			// 放映控件归属窗口页，补充其所属插件名，便于跨字段查询“PPT 控件”。
			if (item.destination.section == Section::WindowPresentationScene && id.starts_with("##ppt-"))
				text.commonAliases.emplace_back("PPT");
			if (item.destination.page == PageId::Keys && id.ends_with("/##启用固定快捷键")
				&& static_cast<std::size_t>(id[0] - '0') < Design::FixedShortcutLabels.size())
				text.commonAliases.emplace_back(Design::FixedShortcutLabels[id[0] - '0']);
			ReadKeys(item.description, text.descriptions);
			ReadKeys(item.options, text.options);
			if (id == "##language-ui")
				for (const auto& lang : Inkeys::Localization::Locales) text.options.emplace_back(Inkeys::Localization::NativeLabel(lang));
			// 无独立翻译键的显示值与页面保持一致，同名快捷方式用所属分组区分。
			if (id.starts_with("desktop-shortcut-") || id.starts_with("whiteboard-shortcut-"))
			{
				const bool board = id.starts_with("whiteboard-");
				const auto& keys = I18nKey.SettingsUI.DesktopShortcut;
				AppendPath(text.path, IA(board ? keys.WhiteboardSection : keys.ApplicationSection));
				if (id.ends_with("-create"))
				{
					text.options.emplace_back("Inkeys");
					if (std::string_view(locale) == "zh-CN") text.options.emplace_back(board ? "智绘教Inkeys白板" : "智绘教Inkeys");
				}
			}
			if (id == "##palm-eraser-window") text.options.insert(text.options.end(), { "100ms", "150ms", "250ms", "500ms" });
			if (id == "##palm-eraser-preview") text.options.insert(text.options.end(), { "1:1", "4:3", "2:1", "1:2" });
			if (id == "log-max-size") text.options.insert(text.options.end(), { "50 MB", "100 MB", "200 MB", "500 MB", "1024 MB" });
			if (id == "##ppt-idle-fade")
			{
				const auto format = IA(I18nKey.SettingsUI.PlugIn.PPTHelper.WidgetDisplay.IdleFadeSeconds);
				for (int seconds : { 5, 10, 15, 30 })
				{
					try { text.options.push_back(std::vformat(format, std::make_format_args(seconds))); }
					catch (const std::format_error&) { text.options.push_back(std::to_string(seconds)); }
				}
			}
			if (id == "##interface-frame-rate") text.options = { "30 FPS", "60 FPS" };
			if (id == "##canvas-frame-rate") text.options = { "30 FPS", "60 FPS", "120 FPS", "240 FPS" };
			if (id == "##draw3-input-mode")
				text.options.insert(text.options.end(), { "RealTimeStylus", "WM_POINTER", IA(I18nKey.SettingsUI.Performance.PresentationMode.Automatic) });
			if (id == "##draw3-presentation")
				text.options.insert(text.options.end(), { "DirectComposition", "Win7dwm", "UpdateLayeredWindow" });
			if (id == "##draw3-whiteboard-presentation")
				text.options.insert(text.options.end(), { "DirectComposition", IA(I18nKey.SettingsUI.Performance.PresentationMode.Automatic) });
			append(item.title, std::move(entry), std::move(text));
		}
		BuildPluginEntries();
		matcher.Build(texts, ReadSynonyms(locale));
		language = revision;
	}

	void State::SetTarget(Target target)
	{
		pending = std::move(target);
		reveal = pending.kind == Target::Kind::Row && !pending.row.empty();
		highlightUntil = ImGui::GetTime() + 1.5;
	}

	void State::ClearTarget()
	{
		pending = {};
		reveal = false;
		highlightUntil = 0.0;
	}

	bool State::Draw(bool focus)
	{
		const auto& labels = I18nKey.SettingsUI.Search;
		const int picked = ImFluent::SearchBox("##settings-search", query, IA(labels.Hint).c_str(),
			preparing.valid() ? "…" : IA(labels.Empty).c_str(), focus, Collect, this);
		if (picked < 0 || static_cast<size_t>(picked) >= visible.size() || language != I18n::revision()) return false;
		const auto& entry = entries[visible[picked]];
		if (!entry.target.plugin.empty() && !PreparePluginNavigation(entry.target)) return false;
		auto target = entry.target;
		if (const auto* parent = Parent(entry, conditions))
		{
			target.destination = parent->destination;
			target.drawing = parent->drawing;
			target.row = parent->id;
		}
		SetTarget(std::move(target));
		return true;
	}
}
