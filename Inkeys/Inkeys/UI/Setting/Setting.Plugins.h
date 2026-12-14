#pragma once

#include <string>

struct ID3D11Device;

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
	// requestRestart：“重启后生效”提示上的“立即重启”按钮。
	// device：设置页的 D3D11 设备，用来上传插件图标的纹理（为空时显示默认图标）。
	std::string DrawOverview(void (*queueWrite)(), ShellOpen shellOpen, void (*requestRestart)(), ID3D11Device* device);
	// “内置插件”块里排在三张内置卡片之后的插件行（内置插件与内置第三方插件），不受第三方插件服务开关影响。
	// 返回本帧被点开的插件的详情键；没有则为空串。
	std::string DrawBuiltinRows(void (*queueWrite)(), ID3D11Device* device);
	// 设置页的设备重建或释放资源时调用：丢掉插件图标的纹理。
	void ResetIconCache();

	// 详情子页的页头文字。插件已不在列表里时 found 为假，调用方应回到概览页。
	struct DetailHeader
	{
		std::string title;
		std::string subtitle;
		std::string chip;  // 状态胶囊的文字
		int chipTone = 0;  // Design::ChipTone
		bool found = false;
	};
	DetailHeader GetDetailHeader(const std::string& pluginId);

	// 内置第三方插件的安装、升级/降级（Replace）与卸载。
	enum class PackageAction { Install, Replace, Uninstall };
	// 详情页点了某个操作：条目已标为“进行中”，由设置页交给它的后台队列执行（卸载先弹确认框）。pluginName 供确认框使用。
	using QueuePackageAction = void (*)(PackageAction action, const std::string& pluginId, const std::string& pluginName);

	// 详情子页正文：状态提示、介绍卡片，以及“插件设置”（插件声明的设置项）与“插件属性”（启用开关、清单信息）两个页签。
	// 设置项的取值改动后调用 queueSettingsWrite 排队写盘：由设置页交给它的后台队列，渲染线程自己不写盘。
	using QueueSettingsWrite = void (*)(const std::string& pluginId);
	void DrawDetail(const std::string& pluginId, void (*queueWrite)(), ShellOpen shellOpen,
		QueueSettingsWrite queueSettingsWrite, QueuePackageAction queuePackageAction);

	// 在设置页的后台队列上执行排队的操作（要读写磁盘，不得在渲染线程调用）。keepData 只用于卸载。
	// ok 为假时 detail 是原因；needsConfigWrite 为真时启用列表变了，调用方要把配置写盘。
	struct PackageOutcome
	{
		bool ok = false;
		bool deferred = false;
		bool needsConfigWrite = false;
		std::string detail;
	};
	PackageOutcome RunPackageAction(PackageAction action, const std::string& pluginId, bool keepData);
	// 用户在卸载确认框里取消：清掉“进行中”。
	void CancelPackageAction(const std::string& pluginId);

	// 插件的显示名称（按界面语言），组件页的插件页签用。插件不在视图里时返回插件 ID。
	std::string DisplayNameOf(const std::string& pluginId);

	// 把某个插件的设置项取值写盘。要写磁盘：由设置页的后台队列执行排队的写盘命令时调用，不得在渲染线程调用。
	bool FlushSettings(const std::string& pluginId);

	// 设置项被插件改动（取值、是否可用、说明文字）时要重画详情页：登记一个只做唤醒的函数，传空指针取消。
	void SetSettingsChangeWake(void (*wake)());
}
}
