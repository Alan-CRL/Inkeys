#include "../../Inkeys/Inkeys/UI/Setting/Setting.Search.Match.h"
#include "../support/Record.h"

#include <iostream>

int RunSettingSearchTests()
{
	using namespace Inkeys::UI::Setting::Search;
	int failures = 0;
	Matcher matcher;
	const auto check = [&](const std::string& query, const std::vector<std::size_t>& expected, const char* name,
		std::source_location where = std::source_location::current()) {
		const auto& actual = matcher.Find(query);
		const auto text = [](const std::vector<std::size_t>& list) { std::string result; for (auto index : list) result += " " + std::to_string(index); return result; };
		(void)Inkeys::Testing::Record(actual == expected, std::string(name) + "；期望" + text(expected) + "，实际" + text(actual), where);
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
#include "../../Inkeys/Inkeys/UI/Setting/Setting.Search.Pages.def"
#include "../../Inkeys/Inkeys/UI/Setting/Setting.Search.def"
#undef SEARCH_NAMED
#undef SEARCH
	};
	std::vector<std::string_view> debug;
	for (const auto& row : rows)
		if (row.page == "Debug")
		{
			debug.push_back(row.id);
			if (!Inkeys::Testing::Record(row.id != "##experimental-canvas-debug" || row.options == "UI/Bar/MainButtons/CanvasDebugLabel", "canvas debug row keeps its production option label"))
				++failures;
		}
	std::sort(debug.begin(), debug.end());
	if (!Inkeys::Testing::Record(debug == std::vector<std::string_view>{ "##experimental-canvas-debug", "##experimental-dirty-debug", "##window-snapshot" }, "debug search targets stay limited to the three known rows"))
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
	check("abc", { 6, 7, 5, 4 }, "short Latin input only permits contiguous matches");
	matcher.Build({ { "a...b..cd" }, { "xxa.bcd" }, { "a.bcd" }, { "a..bcd...a.bcd" } });
	check("abcd", { 2, 1, 3, 0 }, "longer words retain tightest gap and start ordering");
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
	check("esc", {}, "short input stays literal without an alias table");

	matcher.Build({
		{ "Theme", "Light" }, { "Theme light" }, { "Theme", "Dark" }
	});
	check("  theme\t \u2009LIGHT　", { 1, 0 }, "contiguous phrase before split fields");
	check("theme theme light", { 1, 0 }, "repetition preserves phrase ranking");
	check("light theme", { 1, 0 }, "both terms in title before title plus path in reversed order");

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

	// 数字和单位在不同书写系统下采用同一检索规则，不能借用其他选项的数值。
	matcher.Build({
		{ "界面帧率", {}, {}, {}, { "30 FPS", "60 FPS" } },
		{ "画布帧率", {}, {}, {}, { "60 FPS", "120 FPS", "240 FPS" } },
		{ "延迟", {}, {}, {}, { "120ms", "30 FPS" } },
		{ "日志", {}, {}, {}, { "50 MB" } }
	});
	for (auto value : { "120fps", "１２０　ＦＰＳ", "120帧", "120 幀", "120フレーム", "120프레임",
		"120 images", "120 Bilder", "120 fotogramas", "120 quadros", "120 кадров", "120 frame",
		"120 khung", "120 kare", "120 fotogrammi", "120 klatek", "120 кадрів", "120 cadre" })
		check(value, { 1 }, "localized frame unit");
	check("画布120帧", { 1 }, "script plus number plus unit");
	check("120帧画布", { 1 }, "unit followed directly by another keyword");
	check("60 fps", { 0, 1 }, "all owners of the same value");
	check("20fps", {}, "no suffix of a longer number");
	check("144 FPS", {}, "unsupported frame rate");
	check("120 ms", { 2 }, "separate milliseconds");
	check("50Mo", { 3 }, "French size unit");
	matcher.Build({
		{ "短", {}, {}, {}, { "短（500ms）" } },
		{ "Short", {}, {}, {}, { "Short (500 ms)" } },
		{ "Короткий", {}, {}, {}, { "Короткий (500 мс)" } }
	});
	check("500ms", { 0, 1, 2 }, "parentheses are not part of a time unit");

	matcher.Build({
		{ "撤回", {}, {}, {}, {}, {}, {}, { "Ctrl + Z", "Ctrl+Z" } },
		{ "重做", {}, {}, { "Ctrl + Z" }, {}, {}, {}, { "Ctrl+Shift+Z" } },
		{ "删除", {}, {}, {}, {}, {}, {}, { "Ctrl+Delete" } },
		{ "关闭", {}, {}, {}, {}, {}, {}, { "Alt+F4" } },
		{ "重做", {}, {}, { "另一组 Ctrl + Shift + Z" }, {}, {}, {}, { "Ctrl+Y" } }
	});
	check("Ctrl+Z", { 0 }, "exact shortcut, no extra modifier or reference in description");
	check("ctrl z", { 0 }, "shortcut with space");
	check("ＣＴＲＬ＋Ｓｈｉｆｔ＋Ｚ", { 1 }, "full-width shortcut");
	check("Shift + Ctrl + Z", { 1 }, "modifier ordering");
	check("Strg+Entf", { 2 }, "local keyboard labels");
	check("Alt F4", { 3 }, "function key");
	check("重做 Ctrl + Shift + Z", { 1 }, "mixed search ignores another binding in description");
	check("Ctrl+Shift+Z 重做", { 1 }, "shortcut before title");
	check("Ctrl + Z 重做", {}, "shortcut and label must match the same row");
	check("Alt+F4 关闭", { 3 }, "function key and title");
	check("Ctrl+F", {}, "no subsequence in shortcut");
	check("Ctrl+Alt+Z", {}, "cannot discard extra modifiers");

	Text page{ "PPT 演示助手" };
	page.landing = true;
	matcher.Build({
		{ "开关", {}, {}, {}, {}, {}, {}, { "PPT" } }, page,
		{ "悬浮窗", {}, {}, { "包括 PPT 控件" } },
		{ "重置控件位置", {}, {}, {}, {}, {}, {}, { "PPT" } },
		{ "UI scale" }, { "UID" }, { "Build" }, { "u-i" }, { "PPTest" },
		{ "背景模糊", {}, {}, {}, {}, { "设置透明度" } }, { "栏目背景透明度" }
	});
	for (auto value : { "PPT控件", "PPT 控件", "PPT-控件", "ＰＰＴ＿控件" })
		check(value, { 3, 2 }, "PPT control name before incidental mention");
	check("ppt", { 1, 0, 3, 2 }, "plugin before switches and incidental description");
	check("ui", { 4 }, "standalone acronym excludes UID, build and skipped letters");
	check("透明度", { 10, 9 }, "visible title before alias substring");
	check("Ctrl+Z", {}, "rebuilding drops prior shortcuts");
	matcher.Build({ { "同名" }, { "同名", {}, {}, {}, {}, {}, {}, {}, true } });
	check("同名", { 1, 0 }, "landing before identically named row");

	const auto highlight = [&](std::size_t index, std::vector<int> ranges, const std::string& hint = {},
		std::source_location where = std::source_location::current()) {
		const auto& actual = matcher.Highlights(index);
		if (!Inkeys::Testing::Record(actual.title == ranges && actual.hint == hint, "highlight ranges and hint for row " + std::to_string(index), where))
		{
			std::cerr << "[SettingSearch] incorrect highlight for " << index << " (" << actual.hint << ")\n";
			++failures;
		}
	};
	matcher.Build({
		{ "清空当前页", {}, {}, {}, {}, { "清除所有墨迹" } }, { "清除笔迹" }, { "笔迹颜色" },
		{ "赞助我们", {}, {}, {}, {}, { "打赏" } }, { "栏目背景透明度" }, { "创建桌面快捷方式", "白板" },
		{ "Écran ＡＢ" }, { "e\u0301cran" }, { "筆\U00020001跡" }, { "Keyboard shortcuts" }, { "Inkjet" }
	}, { { "墨迹", "笔迹" }, { "擦除", "清除" }, { "hotkeys", "keyboard shortcuts" }, { "ink", "pen" } });
	check("清除笔迹", { 1, 0 }, "literal before synonyms");
	highlight(1, { 0, 12 }); highlight(0, {}, "清除所有墨迹");
	check("擦除笔迹", { 1, 0 }, "two independent substitutions without duplicated hits");
	check("打赏", { 3 }, "alias-only feedback"); highlight(3, {}, "打赏");
	check("栏背透", { 4 }, "non-contiguous title highlighting"); highlight(4, { 0, 3, 6, 9, 12, 15 });
	check("白板快捷方式", { 5 }, "highlight matched title fragment"); highlight(5, { 12, 24 });
	check("ab", { 6 }, "width normalization preserves byte ranges"); highlight(6, { 7, 13 });
	check("é", { 6, 7 }, "decomposed accent"); highlight(6, { 0, 2 }); highlight(7, { 0, 3 });
	check("筆跡", { 8 }, "UTF-8 ranges around a supplementary character"); highlight(8, { 0, 3, 7, 10 });
	check("hotkeys", { 9 }, "multi-word synonym"); highlight(9, { 0, 8, 9, 18 });
	check("pen", {}, "no synonym inside a longer word");
	matcher.Build({ { "GPU偏好——设置" }, { "显卡管理" } }, { { "图形处理器", "GPU", "显卡" } });
	check("图形处理器偏好", { 0 }, "synonym introduces script boundary");
	check("偏好", { 0 }, "separator folding offsets implicit whitespace");
	highlight(0, { 3, 9 });
	matcher.Build({ { "选择", {}, {}, { "选择时清空墨迹" } }, { "清空当前页", {}, {}, {}, {}, { "清除所有墨迹" } } },
		{ { "墨迹", "笔迹" }, { "擦除", "清除", "清空" } });
	check("擦除笔迹", { 1 }, "indirect mentions in descriptions do not create synonym hits");
	matcher.Build({ { "C" } }, { { "a", "b" }, { "b", "c" } });
	check("a", {}, "no transitive synonym expansion");
	matcher.Build({ { "清空当前页", {}, {}, {}, {}, { "清除所有墨迹" } } });
	check("清除笔迹", {}, "empty dictionary drops old locale expansions");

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
		(void)Inkeys::Testing::Record(false, "unchanged query must reuse results");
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

INKEYS_SUITE("search", "[pure][setting]", RunSettingSearchTests);
