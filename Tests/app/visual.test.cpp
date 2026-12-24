#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../Inkeys/IdtMain.h"
#include "../support/Artifacts.h"
#include "../support/Record.h"
#include "../support/Visual.h"

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

import Inkeys.UI.Bar;

// 主栏、属性面板、图形浮条与白板翻页控件的画面对比。每个场景先连续渲染两次确认结果一致，再与基准图比较。
namespace
{
	int RunBarVisuals()
	{
		using namespace Inkeys::Testing;
		const auto directory = ArtifactDirectory() / L"scenes";
		(void)Record(Inkeys::UI::Bar::RunUi3GoldenDump(directory.c_str()) == 0, "every scene renders twice with identical pixels");
		std::ifstream results(directory / L"results.log");
		for (std::string line; std::getline(results, line);)
			// 动画没有收敛、两次渲染不一致（UNSTABLE）就是没有得到画面，必须报出来；登记过原因的 SKIP 不算。
			if (line.starts_with("FAIL ") || line.starts_with("UNSTABLE ")) (void)Record(false, "scene " + line);
		std::vector<std::filesystem::path> scenes;
		for (const auto& entry : std::filesystem::directory_iterator(directory))
		{
			if (entry.path().extension() == L".png") scenes.push_back(entry.path());
			// 同一画面的未压缩像素，只供人工工具使用，这里不留。
			else if (entry.path().extension() == L".bgra") { std::error_code ignored; std::filesystem::remove(entry.path(), ignored); }
		}
		std::sort(scenes.begin(), scenes.end());
		(void)Record(!scenes.empty(), "scene images were written");
		for (const auto& scene : scenes)
		{
			const auto name = scene.stem().string();
			// 用户最常看到的稳定画面算重要；按下、进度、提示等过渡状态和其他缩放档算次要。
			const char* major[]{ "bar-expanded-light-100", "bar-expanded-dark-100", "bar-folded-light-100", "bar-more-light-100",
				"bar-draw-attr-light-100", "bar-draw-attr-dark-100", "bar-geometry-attr-light-100", "bar-eraser-attr-light-100",
				"page-whiteboard-expanded-light", "page-ppt-compact-light", "shape-toolbar-light", "shape-toolbar-dark" };
			const bool important = std::find(std::begin(major), std::end(major), name) != std::end(major);
			(void)MatchImageFile("bar/" + name, scene, { important ? Importance::Major : Importance::Minor });
		}
		return static_cast<int>(RecordedFailures());
	}
}

INKEYS_SHARDED_SUITE("visual-bar", "[warp][bar][visual][alone]", 4, RunBarVisuals);
