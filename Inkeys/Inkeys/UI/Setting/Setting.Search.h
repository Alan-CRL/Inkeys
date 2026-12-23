#pragma once

#include "Setting.Pages.h"
#include "../../../IdtI18nKeys.g.h"
#include "Setting.Search.Match.h"
#include <cstdint>
#include <future>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace Inkeys::UI::Setting::Search
{
	// 仅保存跨帧稳定的路由和行 ID，不保存控件、插件或 ImGui 窗口指针。
	struct Target
	{
		enum class Kind { Row, Page, Sidebar } kind = Kind::Row;
		Design::NavigationDestination destination;
		Design::DrawingSubpage drawing = Design::DrawingSubpage::Overview;
		std::string row;
		std::string plugin;
		enum class Builtin { None, Ppt, SuperTop, Ddb } builtin = Builtin::None;
		int componentGroup = -1;
		std::span<const char* const> group{}; // 仅引用静态声明的整组行 ID。
	};

	struct Entry
	{
		Target target;
		const char* glyph = nullptr;
		const char* pageKey = nullptr;
		std::string parent;
	};

	struct Conditions
	{
		bool buildDetails = false;
		bool edgeLighting = false;
		bool statusIndicator = false;
		bool barStow = false, barStowHover = false;
		bool animation = false;
		bool startupPreview = false, eraserAutomatic = false, palmDynamic = false;
		bool speedTouch = false, speedTip = false, speedTail = false;
	};

	// 后台只构建拥有自身文本的索引，输入、选中项和窗口状态始终留在渲染线程。
	struct Index
	{
		std::vector<Text> texts;
		std::vector<Entry> entries;
		Matcher matcher;
		std::uint64_t language = 0, settingsRevision = 0;
		std::shared_ptr<const void> pluginView;
		bool Current() const;
		bool PluginsChanged() const;
		void Build();
		void BuildPluginEntries();
	};

	struct State : Index
	{
		std::future<Index> preparing;
		std::uint64_t preparedShow = 0;
		unsigned prepareAttempts = 0;
		std::string query;
		Conditions conditions;
		std::vector<std::string> hints;
		std::vector<size_t> visible;
		Target pending;
		double highlightUntil = 0.0;
		bool reveal = false;

		bool Draw(bool focus);
		void OnShow(std::uint64_t serial);
		bool Refresh();
		void ReadEraserConditions();
		bool PreparePluginNavigation(const Target& target);
		void SetTarget(Target target);
		void ClearTarget();
	};
}
