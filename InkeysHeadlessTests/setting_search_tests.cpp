#include "../Inkeys/Inkeys/UI/Setting/Setting.Search.Match.h"

#include <iostream>

int RunSettingSearchTests()
{
	using namespace Inkeys::UI::Setting::Search;
	int failures = 0;
	Matcher matcher;
	const auto check = [&](const std::string& query, const std::vector<std::size_t>& expected, const char* name) {
		const auto& actual = matcher.Find(query);
		if (actual == expected) return;
		++failures;
		std::cerr << "[SettingSearch] failed: " << name << " (expected";
		for (auto index : expected) std::cerr << ' ' << index;
		std::cerr << ", got";
		for (auto index : actual) std::cerr << ' ' << index;
		std::cerr << ")\n";
	};

	// 直接读取生产声明，避免新增调试工具时把内部测试入口加入用户搜索。
	struct DeclaredRow { std::string_view page, id, options; };
	constexpr DeclaredRow rows[] = {
#define SEARCH(id, page, section, detail, title, description, options, parent) { #page, id, options },
#define SEARCH_NAMED(name, id, page, section, detail, title, description, options, parent) { #page, id, options },
#include "../Inkeys/Inkeys/UI/Setting/Setting.Search.Pages.def"
#include "../Inkeys/Inkeys/UI/Setting/Setting.Search.def"
#undef SEARCH_NAMED
#undef SEARCH
	};
	std::vector<std::string_view> debug;
	for (const auto& row : rows)
		if (row.page == "Debug")
		{
			debug.push_back(row.id);
			if (row.id == "##experimental-canvas-debug" && row.options != "UI/Bar/MainButtons/CanvasDebugLabel")
				++failures;
		}
	std::sort(debug.begin(), debug.end());
	if (debug != std::vector<std::string_view>{ "##experimental-canvas-debug", "##experimental-dirty-debug", "##window-snapshot" })
	{
		++failures;
		std::cerr << "[SettingSearch] unexpected debug search targets\n";
	}

	check("透明度", {}, "query before first build");
	std::vector<Text> items{
		{ "栏目背景透明度", "外观 › 样式", "Bar background opacity" },
		{ "栏目内容透明度", "外观 › 样式", "Bar content opacity" },
		{ "崩溃重启后自动恢复墨迹", "通用 › 基本" },
		{ "动态边缘光影", "外观 › 主题" }
	};
	matcher.Build(items);
	check("透明度", { 0, 1 }, "identical query after first build, stable ties");
	check("栏目背景透明度", { 0 }, "full title without aliases");
	check("背景透明度", { 0 }, "substring without aliases");
	check("栏背透", { 0 }, "ordered Chinese characters");
	check("崩溃墨迹", { 2 }, "long intervening text");
	check("透背栏", {}, "reversed characters");
	check("样式", { 0, 1 }, "localized navigation path");
	check("外观　边光", { 3 }, "words from path and title");
	check("光影 样式", {}, "words cannot come from different targets");
	check("ＯＰＡＣＩＴＹ", { 1, 0 }, "full-width uppercase and English title fallback");
	check("opacity", { 1, 0 }, "normalized query reuse");
	check("opcty", { 1, 0 }, "English subsequence without aliases");
	check("opacity 背景", { 0 }, "words from English and local titles");
	check("主栏透明度", { 0, 1 }, "shared suffix before adding an exact alias");

	items[0].aliases = { "", "　 ", "主栏透明度", "DPI" };
	items[0].englishAliases = { "Toolbar alpha" };
	items[1].aliases = { "\xC0\x80" };
	matcher.Build(items);
	items.clear();
	check("主栏透明度", { 0 }, "owned aliases and invalidated empty result");
	check("toolbar alpha", { 0 }, "English alias with local aliases present");
	check("dPi", { 0 }, "common abbreviation");
	check("opacity", { 1, 0 }, "invalid or populated aliases preserve English titles");
	check("\t \n　\u00a0\u2003\u2028", {}, "only Unicode whitespace");
	check("", {}, "empty query");
	check("\xF0\x9F", {}, "incomplete UTF-8 input");
	check("栏目内容", { 1 }, "malformed alias does not hide a valid title");

	matcher.Build({
		{ "快捷方式", "通用" },
		{ "创建桌面快捷方式", "通用 › 快捷方式 › 应用程序" },
		{ "创建桌面快捷方式", "通用 › 快捷方式 › 白板", {}, { "白板" }, {}, { "白板", "白板" } },
		{ "白板渲染模式" },
		{ "调试", {}, {}, { "打开快捷方式" } }
	});
	check("白板快捷方式", { 2, 0, 1 }, "group plus title before complete and contained suffix");
	check("快捷方式白板", { 2, 0, 1 }, "split order can differ from navigation order");
	check("白板 快捷方式", { 2 }, "explicit terms still constrain the same result");
	check("快捷方式", { 0, 1, 2, 4 }, "direct matches retain priority");
	check("更多快捷方式设置", { 0, 1, 2 }, "recognize a middle fragment");
	check("快捷无关字符集", {}, "reject sparse partial matches");
	matcher.Build({ { "白板快捷方式" }, { "快捷方式", "白板" }, { "快捷方式" } });
	check("白板快捷方式", { 0, 1, 2 }, "same-name plugin before split match and shortcut page");
	matcher.Build({ { "shortcut" }, { "shortcuts" }, { "shortcut", "whiteboard" }, { "Keyboard settings" } });
	check("whiteboardshortcut", { 2 }, "split joined words at complete field tokens");
	check("keyb", { 3 }, "prefix without splitting");
	matcher.Build({
		{ "a...b..c" }, { "xxa.bc" }, { "a.bc" }, { "a..bc...a.bc" },
		{ "!abc" }, { "abc!" }, { "abc" }, { "abc" }, { "acb" }
	});
	check("abc", { 6, 7, 5, 4, 2, 1, 3, 0 }, "quality, tightest span, start and input order");
	matcher.Build({
		{ "A", {}, {}, {}, {}, {}, { "gpu" } },
		{ "B", {}, "GPU" },
		{ "C", "GPU" },
		{ "D", {}, {}, { "gpu" } },
		{ "E", {}, {}, {}, { "gpu" } },
		{ "F", {}, {}, {}, {}, { "gpu" } },
		{ "GPU", "GPU", "GPU", { "GPU" }, { "GPU" }, { "GPU", "GPU" }, { "GPU" } },
		{ "GPU" }
	});
	check("GPU", { 6, 7, 5, 4, 3, 2, 1, 0 }, "local fields before English, no score for duplicates");
	check("GPU gpu", { 6, 7, 5, 4, 3, 2, 1, 0 }, "repeated words score once");

	// 一旦缩写登记为公共别名，英文回退、普通别名和长说明不得靠跳字混入结果。
	matcher.Build({
		{ "图形加速", {}, {}, {}, {}, {}, {}, { "GPU" } },
		{ "退出键", {}, {}, {}, {}, {}, {}, { "Esc" } },
		{ "演示助手", {}, {}, {}, {}, {}, {}, { "PPT" } },
		{ "画布帧率", {}, {}, {}, {}, {}, {}, { "FPS" } },
		{ "缩放", {}, {}, {}, {}, {}, {}, { "DPI" } },
		{ "Group UI", "Device scaling", "Reset colour", { "Display pointer input" },
			{ "Flip pages" }, { "App theme" }, { "Drop ink" } },
		{ "诊断", {}, "GPU scheduling", {}, { "120 FPS" } },
		{ "布局", "外观和样式", {}, { "设置栏目背景的透明度" }, { "默认输入方式" } },
		{ "栏一二三四五六七背透", {}, {}, {}, {}, { "栏一二三四五六七八九透" } }
	});
	check("ＧＰＵ", { 0, 6 }, "public abbreviation with continuous English fallback");
	check("esc", { 1 }, "exclude unrelated English title and path");
	check("ppt", { 2 }, "exclude unrelated alias");
	check("fps", { 3, 6 }, "preserve option substring");
	check("dpi", { 4 }, "exclude unrelated English alias and description");
	check("gpu scheduling", { 6 }, "abbreviation in multi-word query");
	check("栏背透", {}, "no sparse matches or description subsequences");
	check("外样", {}, "path must be contiguous");
	check("默方", {}, "option must be contiguous");
	check("默认 透明度", { 7 }, "different auxiliary fields can satisfy distinct words");
	matcher.Build({ { "Reset colour" } });
	check("esc", { 0 }, "refresh abbreviation set with the index");

	matcher.Build({
		{ "Theme", "Light" }, { "Theme light" }, { "Theme", "Dark" }
	});
	check("  theme\t \u2009LIGHT　", { 1, 0 }, "contiguous phrase before split fields");
	check("theme theme light", { 1, 0 }, "repetition preserves phrase ranking");
	check("light theme", { 0, 1 }, "different words can be in either order");

	matcher.Build({
		{ "主栏主题", {}, {}, {}, { "浅色模式", "深色模式", "深色模式" } },
		{ "设置主题", {}, {}, {}, { "浅色模式", "深色模式" } },
		{ "崩溃处理方式", {}, {}, {}, { "静默重启", "显示提示" } },
		{ "深色模式" }
	});
	check("深色模式", { 3, 0, 1 }, "title before all owners of a shared option");
	check("静默重启", { 2 }, "unselected option");
	matcher.Build({
		{ "A", {}, {}, {}, { "默认", "关闭", "Off", "Désactivé", "Zoom" } },
		{ "B", {}, {}, {}, { "默认值", "关闭动画", "Office", "Désactiver", "Zoom in" } },
		{ "C", {}, {}, {}, { "zoom" } },
		{ "D", {}, {}, {}, { "ＺＯＯＭ" } }
	});
	check("默", { 1, 0 }, "default option is downweighted");
	check("关", { 1, 0 }, "off option is downweighted");
	check("of", { 1, 0 }, "English generic option");
	check("dés", { 1, 0 }, "localized generic option");
	check("zoo", { 1, 0, 2, 3 }, "frequency across distinct targets after normalization");
	matcher.Build({
		{ "A", {}, {}, {}, { "Zoom", "zoom", "ＺＯＯＭ" } },
		{ "B", {}, {}, {}, { "Zoom in" } }
	});
	check("zoo", { 0, 1 }, "one target cannot inflate option frequency");

	matcher.Build({
		{ "ガイド" }, { "Écran" }, { "КИСТЬ" }, { "IŞIK" }, { "日　 本" },
		{ "\U0001F600\U00020001" }, { "\U0001F401" }, { "筆\U00020001跡" }
	});
	check("ｶﾞｲﾄﾞ", { 0 }, "half-width kana and voiced marks");
	check("e\u0301CRAN", { 1 }, "canonical composition and case");
	check("кисть", { 2 }, "Cyrillic case");
	check("ışık", { 3 }, "Turkish case");
	check("日 本", { 4 }, "normalize field spaces");
	check("\U0001F401", { 6 }, "no joining surrogate halves of different scalars");
	check("\U00020001跡", { 7 }, "supplementary characters");
	check("筆跡", { 7 }, "skip one supplementary character");

	// 模拟插件修订及移除。相同查询要在 Build 后重新计算，失效下标不能指向新条目。
	Text plugin{ "点名人数", "插件 › 点名", "Number of students", { "每次点名抽取的人数" }, { "随机抽取" } };
	matcher.Build({ { "点名" }, plugin, plugin });
	check("点名", { 0, 1, 2 }, "plugin name and two settings with the same title");
	check("点名人数", { 1, 2 }, "same title with distinct indices");
	check("随机抽取", { 1, 2 }, "plugin option");
	check("Number of students", { 1, 2 }, "English plugin title");
	check("每次点名抽取", { 1, 2 }, "plugin description");
	const auto* cached = matcher.Find("每次点名抽取").data();
	for (int frame = 0; frame < 100; ++frame)
	{
		const auto& hits = matcher.Find("每次点名抽取");
		if (hits.data() == cached && hits.size() == 2 && hits[0] == 1 && hits[1] == 2) continue;
		std::cerr << "[SettingSearch] failed: unchanged query must reuse results\n";
		++failures;
		break;
	}
	plugin.descriptions = { "已更新说明" };
	matcher.Build({ plugin, { "另一个插件" } });
	check("每次点名抽取", {}, "plugin description replaced");
	check("已更新说明", { 0 }, "new description and index");
	matcher.Build({});
	check("已更新说明", {}, "clear on plugin removal");
	return failures;
}
