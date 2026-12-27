module;

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

export module Inkeys.Plugin.Policy;

// 策略中心：插件“禁用某个功能点”的登记表（inkeys.policy 服务的宿主一侧）。
// 纯数据加锁：不持有任何界面对象，不在锁内调用回调。插件一侧（运行时的服务）往里写；
// 界面线程读带锁的快照，键盘线程与状态层（持状态锁时）只读原子标志。
// 只依赖标准库，供宿主与无界面测试共用。
export namespace Inkeys::Plugin
{
	// 功能点命名：小写、点分，“域.动作[:对象]”，与 SDK 接口头文件里的 INKEYS_FEATURE_* 一致。
	inline constexpr std::string_view PolicyFeatureAnnotationEnter = "annotation.enter";
	inline constexpr std::string_view PolicyFeatureBarButtonPrefix = "bar.button:";

	inline constexpr std::size_t MaxPolicyFeatureLength = 256;  // 功能点名的字节数上限
	inline constexpr std::size_t MaxPolicyReasonLength = 256;   // 原因的 UTF-16 码元上限，超出部分截掉
	inline constexpr std::size_t MaxPolicyTokensPerPlugin = 64; // 每个插件同时持有的凭据数上限

	enum class PolicyResult : std::uint8_t
	{
		Ok,
		InvalidArgument, // 插件 ID 为空，或原因为空
		UnknownFeature,  // 不认识的功能点（含主栏按钮 ID 格式不对）
		LimitReached,    // 该插件的凭据数已到上限
	};

	// 快照里的一条。
	struct PolicyEntry
	{
		std::uint64_t token = 0; // 凭据号，进程内唯一
		std::string pluginId;
		std::string feature;
		std::wstring reason;     // 只记录（日志），本任务不在界面显示
	};

	// 是否是宿主认识的功能点：annotation.enter，或 bar.button:<组件 ID>。
	// 组件 ID 只检查格式（字母、数字、'.'、'-'、'_'，点分、不以点开头或结尾、没有连续的点），不要求已注册——
	// 插件组件可能稍后才注册，内置组件也可能还没登记到某个主栏实例。
	[[nodiscard]] bool IsKnownPolicyFeature(std::string_view feature) noexcept;

	class PolicyCenter
	{
	public:
		PolicyCenter() = default;
		PolicyCenter(const PolicyCenter&) = delete;
		PolicyCenter& operator=(const PolicyCenter&) = delete;

		// 登记一次禁用。成功时经 token 返回凭据号。多个插件（或同一插件多次）可以禁用同一个功能点。
		PolicyResult Deny(std::string_view pluginId, std::string_view feature, std::wstring reason, std::uint64_t* token = nullptr);
		// 解除一次禁用。凭据号不存在（已解除或已随插件收回）时返回假。
		bool Revoke(std::uint64_t token);
		// 收回某个插件的全部凭据，返回收回的条数。
		std::size_t RemovePlugin(std::string_view pluginId);

		// 当前全部条目，按登记先后排列。
		[[nodiscard]] std::vector<PolicyEntry> Snapshot() const;
		// 某个功能点当前是否被禁用（任一条有效即禁用）。
		[[nodiscard]] bool IsDenied(std::string_view feature) const;
		// 当前被禁用的主栏组件 ID 集合。界面线程每次投影取一次，只拷贝指针；从不为空指针。
		[[nodiscard]] std::shared_ptr<const std::unordered_set<std::string>> DeniedBarButtons() const;
		// “进入批注”是否被禁用：原子读，可在任意线程、任意锁内调用。
		[[nodiscard]] bool AnnotationEntryDenied() const noexcept;
		// 修订号：任何一次增删都递增，可无锁读取。
		[[nodiscard]] std::uint64_t Revision() const noexcept;

		// 变化通知：修订号递增之后，在策略中心的锁之外、发起修改的那个线程上调用一次。
		// 处理函数只做唤醒：必须尽快返回，不得调用插件代码，也不得再调用策略中心的写入口。
		// 传空函数即取消；只有一个位置，后设的顶替先设的。
		void SetChangeListener(std::function<void()> listener);

	private:
		// 持锁调用：按 entries_ 重新发布派生数据（主栏按钮集合、进入批注标志）并递增修订号。
		void PublishLocked();
		void NotifyChanged() const;

		mutable std::mutex mutex_;
		std::vector<PolicyEntry> entries_; // 按登记先后
		std::shared_ptr<const std::unordered_set<std::string>> deniedBarButtons_ = std::make_shared<const std::unordered_set<std::string>>();
		std::shared_ptr<const std::function<void()>> listener_;
		std::uint64_t nextToken_ = 1;
		std::atomic<bool> annotationEntryDenied_{ false };
		std::atomic<std::uint64_t> revision_{ 0 };
	};

	// 进程级的那一份。故意不析构：退出时可能仍有被放弃的插件线程在访问它。
	[[nodiscard]] PolicyCenter& GlobalPolicyCenter() noexcept;
}
