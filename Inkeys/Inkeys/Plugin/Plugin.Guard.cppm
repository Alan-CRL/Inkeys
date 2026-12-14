module;

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

export module Inkeys.Plugin.Guard;

// 插件故障守卫的判定逻辑。纯函数：会话记录与配置的读写由调用方负责。
export namespace Inkeys::Plugin
{
	// 自动禁用的原因。数值写进配置，只能追加，不能改动已有项。
	enum class DisableReason : std::uint8_t
	{
		CrashedDuringLoad = 1, // 上次会话异常结束时该插件正在执行回调（含加载与启动）
		CrashAttributed = 2,   // 上次崩溃被归因到该插件（崩溃处理器留下了归因记录）
		FaultIsolated = 3,     // 运行期回调里出错，已被隔离
		StartupFailed = 4,     // 启动回调返回失败或超时
	};

	// 配置里的一条自动禁用记录。
	struct DisableRecord
	{
		std::string id;
		DisableReason reason = DisableReason::FaultIsolated;
		std::string detail; // 异常代码、出错地址等，供插件页展示
	};

	// 记录在配置里存成一行文本 "id|原因编号|详情"。详情里的 '|' 与换行会被替换成空格。
	[[nodiscard]] std::string EncodeDisableRecord(const DisableRecord& record);
	[[nodiscard]] std::optional<DisableRecord> DecodeDisableRecord(std::string_view text);

	// 把某个插件自动禁用：从启用列表里移除，并写入（或更新）它的禁用记录。
	// 返回启用列表或记录是否有变化。
	bool ApplyAutoDisable(std::vector<std::string>& enabledIds, std::vector<std::string>& records,
		const DisableRecord& record);

	// 用户手动重新启用时清掉该插件的禁用记录。返回是否有变化。
	bool ClearDisableRecord(std::vector<std::string>& records, std::string_view id);

	// 查某个插件的禁用记录。
	[[nodiscard]] std::optional<DisableRecord> FindDisableRecord(const std::vector<std::string>& records, std::string_view id);

	// ---- 启动时的判定 ----
	struct GuardInputs
	{
		std::vector<std::string> interruptedIds;    // 上次会话异常结束时，正在执行回调（含加载与启动）的插件
		std::optional<std::string> faultPluginId;   // 上次崩溃被崩溃处理器归因到的插件
		std::string faultDetail;                    // 归因的详情（异常代码与地址）
		bool crashRestart = false;                  // 本次启动是崩溃后的重启
		bool safeMode = false;                      // 带安全模式参数启动
	};

	enum class SkipReason : std::uint8_t
	{
		None,
		SafeMode,          // 用户要求不加载任何插件
		UnattributedCrash, // 崩溃重启且找不到是哪个插件的责任，本次先全部不加载
	};

	struct GuardDecision
	{
		std::vector<DisableRecord> disable; // 需要自动禁用的插件
		SkipReason skip = SkipReason::None; // 本次启动是否整体跳过插件
	};

	[[nodiscard]] GuardDecision EvaluateGuard(const GuardInputs& inputs);
}
