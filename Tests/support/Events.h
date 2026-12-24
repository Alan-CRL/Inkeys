#pragma once

#include <filesystem>
#include <string>

namespace Inkeys::Testing
{
	// 一次画面比较的结果，写进事件文件供运行器登记批准请求、供看板并排显示。
	struct VisualReport
	{
		std::string name;
		bool major = true;
		int different = 0; // 0 表示还没有基准图，-1 表示尺寸不同
		std::filesystem::path expected, actual, difference;
	};
	void ReportVisual(const VisualReport& report);
}
