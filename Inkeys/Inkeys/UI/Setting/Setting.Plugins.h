#pragma once

#include <string>

// “插件”页里内置插件与第三方插件的列表与详情。数据来自 Inkeys.Plugin.Host 的只读视图；
// 这里只做展示与开关，不读盘、不加载任何插件代码。
extern "C++" {
namespace Inkeys::UI::Setting::Plugins
{
	// 概览页上“内置插件”一节（只列出、点开看详情），以及“第三方插件”一节：风险说明与总开关、插件目录入口、插件列表。
	// 返回本帧被点开的插件的详情键（第三方插件就是插件 ID，内置插件带前缀）；没有则为空串。
	// 下面两个函数的 pluginId 参数都是这个键。配置有改动时调用 queueWrite 排队写盘；
	// 打开目录或网址经 shellOpen 交给设置页的后台队列，渲染线程自己不调用 ShellExecute。
	using ShellOpen = void (*)(const std::wstring& target);
	std::string DrawOverview(void (*queueWrite)(), ShellOpen shellOpen);

	// 详情子页的页头文字。插件已不在列表里时 found 为假，调用方应回到概览页。
	struct DetailHeader
	{
		std::string title;
		std::string subtitle;
		bool found = false;
	};
	DetailHeader GetDetailHeader(const std::string& pluginId);

	// 详情子页正文：状态提示、介绍卡片，以及“插件设置”（插件声明的设置项）与“插件属性”（启用开关、清单信息）两个页签。
	// 设置项的取值改动后调用 queueSettingsWrite 排队写盘：由设置页交给它的后台队列，渲染线程自己不写盘。
	using QueueSettingsWrite = void (*)(const std::string& pluginId);
	void DrawDetail(const std::string& pluginId, void (*queueWrite)(), ShellOpen shellOpen,
		QueueSettingsWrite queueSettingsWrite);

	// 把某个插件的设置项取值写盘。要写磁盘：由设置页的后台队列执行排队的写盘命令时调用，不得在渲染线程调用。
	bool FlushSettings(const std::string& pluginId);

	// 设置项被插件改动（取值、是否可用、说明文字）时要重画详情页：登记一个只做唤醒的函数，传空指针取消。
	void SetSettingsChangeWake(void (*wake)());
}
}
