module;

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

export module Inkeys.Plugin.Indicators;

// 插件状态指示器登记表（inkeys.indicators 服务的宿主一侧）：谁注册了什么、正在显示什么、用户关掉了哪些。
// 纯数据加锁：不持有界面对象，不在锁内调用回调。真正显示由主栏的状态指示器完成，经 IndicatorDisplay 接入。
// 只依赖标准库，供宿主与无界面测试共用。
export namespace Inkeys::Plugin
{
	inline constexpr std::size_t MaxIndicatorsPerPlugin = 4;
	inline constexpr std::size_t MaxIndicatorsShown = 16;      // 所有插件合计，给内置指示器留位置（主栏总共容纳 25 个）
	inline constexpr std::size_t MaxIndicatorTextLength = 64;  // UTF-16 码元，标题与文字相同，超出部分截掉
	inline constexpr std::uint32_t IndicatorIconCount = 7;

	enum class IndicatorResult : std::uint8_t
	{
		Ok,
		Blocked,         // 用户关闭了它或整个功能：内容已记下，没有显示
		InvalidArgument,
		AlreadyExists,
		LimitReached,
		NotFound,        // 已注销
		NotShown,        // 没有在显示
	};

	struct IndicatorInfo
	{
		std::string id;       // 完整 ID：插件ID.本地ID
		std::string pluginId;
		std::wstring title;
		bool enabled = true;  // 用户没有关掉这一项
	};

	// 显示能力，由胶合层接到主栏。三个函数都只入队，不等待。
	struct IndicatorDisplay
	{
		void (*publish)(std::uint64_t key, std::uint32_t icon, std::uint32_t color, const std::wstring& text) = nullptr;
		void (*retire)(std::uint64_t key) = nullptr;
		void (*progress)(std::uint64_t key, double progress) = nullptr;
	};

	class IndicatorCatalog
	{
	public:
		IndicatorCatalog() = default;
		IndicatorCatalog(const IndicatorCatalog&) = delete;
		IndicatorCatalog& operator=(const IndicatorCatalog&) = delete;

		void SetDisplay(IndicatorDisplay display);

		// 注册。localId 的格式由调用方检查。成功时经 key 返回本次注册的编号，也是主栏里的键。
		IndicatorResult Register(std::string_view pluginId, std::string_view localId, std::wstring title, std::uint32_t icon, std::uint64_t* key);
		IndicatorResult Remove(std::uint64_t key);
		std::size_t RemovePlugin(std::string_view pluginId);

		IndicatorResult Show(std::uint64_t key, std::wstring text, std::uint32_t color);
		IndicatorResult SetProgress(std::uint64_t key, double progress); // 负数表示不显示进度
		IndicatorResult Hide(std::uint64_t key);                         // 没有在显示时返回 NotShown
		[[nodiscard]] bool Allowed(std::uint64_t key) const;

		// 用户设置。总开关关闭时主栏自己会隐藏全部指示器，这里只用它回答“是否允许”。
		void SetMasterEnabled(bool enabled);
		void SetDisabledIds(std::set<std::string> ids);
		void SetEnabled(const std::string& id, bool enabled);
		[[nodiscard]] std::set<std::string> DisabledIds() const;

		[[nodiscard]] std::vector<IndicatorInfo> Snapshot() const; // 按插件、再按注册先后排列
		[[nodiscard]] std::uint64_t Revision() const noexcept { return revision_.load(std::memory_order_acquire); }

	private:
		struct Entry
		{
			std::uint64_t key = 0;
			IndicatorInfo info;
			std::uint32_t icon = 0;
			bool shown = false;    // 插件要求显示
			std::wstring text;
			std::uint32_t color = 0;
			double progress = -1.0;
		};
		using Calls = std::vector<std::function<void(const IndicatorDisplay&)>>;
		Entry* Find(std::uint64_t key) noexcept;
		static void Publish(Calls& calls, const Entry& entry);
		static void PublishCurrent(Calls& calls, const Entry& entry); // 连同进度
		static void Retire(Calls& calls, const Entry& entry);
		void Run(const Calls& calls);

		// 先改登记、再调显示。显示的先后必须与登记一致，所以两步合在这把锁里；显示函数只入队，不会回到这里。
		mutable std::mutex order_;
		mutable std::mutex mutex_;
		IndicatorDisplay display_;
		std::vector<Entry> entries_;
		std::set<std::string> disabled_;
		bool master_ = true;
		std::uint64_t nextKey_ = 0;
		std::atomic<std::uint64_t> revision_{ 1 };
	};

	// 进程级的那一份。故意不析构：退出时可能仍有被放弃的插件线程在访问它。
	[[nodiscard]] IndicatorCatalog& GlobalIndicators() noexcept;
}
