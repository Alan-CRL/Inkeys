module;

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module Inkeys.Plugin.BarCatalog;

// 插件主栏组件目录：记录各插件在运行期注册的主栏组件及其当前状态。
// 纯数据加锁：不持有任何界面对象，不在锁内调用回调。插件一侧（运行时的 inkeys.bar 服务）往里写，
// 界面一侧（各主栏实例、设置的组件库）只读快照与修订号。
// 只依赖标准库与 Windows.h，供宿主与无界面测试共用。
export namespace Inkeys::Plugin
{
	// 主栏所在环境，数值与 SDK 接口头文件里的 INKEYS_BAR_ENVIRONMENT_* 一致（运行时里有静态断言）。
	inline constexpr std::uint32_t BarEnvironmentDesktop = 1;
	inline constexpr std::uint32_t BarEnvironmentWhiteboard = 2;

	inline constexpr std::size_t MaxBarLocalIdLength = 64;       // 本地 ID 的字符数上限
	inline constexpr std::size_t MaxBarComponentsPerPlugin = 16; // 每个插件的组件数上限
	// 文字是不可信输入：超出下列长度（UTF-16 码元）的部分在写入目录时截掉。
	inline constexpr std::size_t MaxBarTitleLength = 64;
	inline constexpr std::size_t MaxBarLabelLength = 32;
	inline constexpr std::size_t MaxBarDescriptionLength = 256;
	// 图标文件的上限。
	inline constexpr std::size_t MaxBarSvgBytes = 256 * 1024;
	inline constexpr std::size_t MaxBarPngBytes = 1024 * 1024;
	inline constexpr std::uint32_t MaxBarPngEdge = 1024;         // PNG 宽、高各自的像素上限

	enum class BarIconKind : std::uint8_t { Svg, Png };

	// 图标数据，二选一。用 shared_ptr<const …> 持有，界面线程取快照时只拷贝指针。
	struct BarIcon
	{
		BarIconKind kind = BarIconKind::Svg;
		std::shared_ptr<const std::string> svg;               // Svg：UTF-8 文本（不带 BOM）
		std::shared_ptr<const std::vector<std::uint8_t>> png; // Png：文件的原始字节，解码由界面一侧做
		std::uint32_t width = 0;                              // Png：文件头里的宽高（像素）
		std::uint32_t height = 0;
	};

	// 点击处理函数，参数为所在环境（BarEnvironment*）。在触发点击的线程上、目录的锁之外被调用，必须尽快返回。
	using BarClickHandler = std::function<bool(std::uint32_t environment)>; // 返回是否受理

	struct BarRegistration
	{
		std::string pluginId;     // 所属插件
		std::string localId;      // 本地 ID：1–64 个字符，只含字母、数字、'-'、'_'
		std::wstring title;       // 组件库里的名称，必填
		std::wstring label;       // 栏内文字，可空
		std::wstring description; // 组件库里的说明，可空
		BarIcon icon;
		BarClickHandler click;    // 可空
	};

	// 快照里的一项。
	struct BarComponent
	{
		std::string id;           // 完整 ID：插件ID.本地ID
		std::string pluginId;
		std::uint64_t token = 0;  // 本次注册的编号；同一 ID 注销后再注册会得到新的编号
		std::wstring title;
		std::wstring label;       // 当前的栏内文字
		std::wstring description;
		BarIcon icon;
		bool enabled = true;
		bool selected = false;
	};

	enum class BarCatalogResult : std::uint8_t
	{
		Ok,
		InvalidArgument, // 插件 ID 或本地 ID 不合法、缺名称、图标数据不完整
		AlreadyExists,   // 同一个完整 ID 已经注册
		LimitReached,    // 该插件的组件数已到上限
		NotFound,        // 没有这个组件（或编号对不上）
	};

	[[nodiscard]] bool IsValidBarLocalId(std::string_view localId) noexcept;
	// 完整 ID：插件ID.本地ID。
	[[nodiscard]] std::string MakeBarComponentId(std::string_view pluginId, std::string_view localId);

	class BarComponentCatalog
	{
	public:
		BarComponentCatalog() = default;
		BarComponentCatalog(const BarComponentCatalog&) = delete;
		BarComponentCatalog& operator=(const BarComponentCatalog&) = delete;

		// 注册一个组件。成功时经 token 返回本次注册的编号。
		BarCatalogResult Register(BarRegistration registration, std::uint64_t* token = nullptr);

		// 以下按完整 ID 操作。token 非 0 时还要求编号相符——句柄用它保证自己只影响自己那一次注册，
		// 不会误伤同一 ID 之后的重新注册。
		bool Remove(std::string_view id, std::uint64_t token = 0);
		BarCatalogResult SetEnabled(std::string_view id, bool enabled, std::uint64_t token = 0);
		BarCatalogResult SetSelected(std::string_view id, bool selected, std::uint64_t token = 0);
		// label 为空指针时恢复注册时的文字。
		BarCatalogResult SetLabel(std::string_view id, const std::wstring* label, std::uint64_t token = 0);

		// 移除某个插件的全部组件，返回移除的个数。
		std::size_t RemovePlugin(std::string_view pluginId);

		// 当前全部组件，按注册先后排列。
		[[nodiscard]] std::vector<BarComponent> Snapshot() const;
		[[nodiscard]] std::optional<BarComponent> Find(std::string_view id) const;

		// 两个修订号都可以无锁读取。
		// 结构修订号：组件增删时递增。状态修订号：启用、选中、栏内文字变化时递增。
		[[nodiscard]] std::uint64_t StructureRevision() const noexcept;
		[[nodiscard]] std::uint64_t StateRevision() const noexcept;

		// 触发一次点击：在锁外调用该组件的处理函数。组件不存在或处于禁用时不触发，返回假。
		bool Click(std::string_view id, std::uint32_t environment) const;

		// 变化通知：任一修订号递增之后，在目录的锁之外、发起修改的那个线程上调用一次。
		// 界面是按需出帧的，靠它得知“该去比较修订号了”。处理函数只做唤醒：必须尽快返回，
		// 不得调用插件代码，也不得再调用目录的写入口。传空函数即取消；只有一个位置，后设的顶替先设的。
		// 注意：它在目录自己的锁之外被调用，但调用方（运行时的服务）可能正持有某个插件实例的锁，
		// 所以处理函数里不得去取界面一侧的锁，只能做原子操作与唤醒。
		void SetChangeListener(std::function<void()> listener);

	private:
		struct Entry
		{
			BarComponent component;
			std::wstring registeredLabel;                 // 注册时的栏内文字，供恢复
			std::shared_ptr<const BarClickHandler> click; // 以 shared_ptr 持有：触发时在锁内只拷贝指针
		};
		Entry* FindLocked(std::string_view id, std::uint64_t token);
		// 在锁外调用当前的变化通知（没有就什么也不做）。
		void NotifyChanged() const;

		mutable std::mutex mutex_;
		std::vector<Entry> entries_; // 按注册先后
		std::shared_ptr<const std::function<void()>> listener_; // 以 shared_ptr 持有：通知时在锁内只拷贝指针
		std::uint64_t nextToken_ = 1;
		std::atomic<std::uint64_t> structureRevision_{ 0 };
		std::atomic<std::uint64_t> stateRevision_{ 0 };
	};

	// 进程级的那一份目录。故意不析构：退出时可能仍有被放弃的插件线程在访问它。
	[[nodiscard]] BarComponentCatalog& GlobalBarCatalog() noexcept;

	// ---- 图标文件 ----
	enum class BarIconError : std::uint8_t
	{
		None,
		UnsafePath,      // 不是插件目录内的安全相对路径
		UnsupportedType, // 扩展名不是 .svg 或 .png
		NotFound,        // 文件不存在，或不是普通文件
		ReparsePoint,    // 路径上有符号链接或目录联接
		TooLarge,        // 超过大小上限（PNG 还包括宽高超限）
		InvalidContent,  // 内容不是合法的 SVG 文本或 PNG 文件
		ReadFailed,      // 读取失败
	};

	struct BarIconResult
	{
		std::optional<BarIcon> icon;
		BarIconError error = BarIconError::None;
	};

	// 读入插件目录里的图标文件。relativePathUtf8 相对插件目录，按扩展名区分：
	//   .svg  UTF-8 文本（BOM 会去掉），不超过 256 KiB，内容须含 "<svg"；
	//   .png  不超过 1 MiB，校验文件头与 IHDR，宽高各不超过 1024 像素。这里不解码像素。
	// 路径上（插件目录之内的每一级）出现符号链接或目录联接时拒绝。
	[[nodiscard]] BarIconResult ReadBarIconFile(
		const std::filesystem::path& pluginDirectory, std::string_view relativePathUtf8);

	// 图标内容已在内存里（内置插件的图标来自宿主资源）：按 relativePathUtf8 的扩展名做与 ReadBarIconFile 相同的
	// 路径、类型、大小与内容校验，不碰文件系统。
	[[nodiscard]] BarIconResult ParseBarIconData(std::string_view relativePathUtf8, std::string bytes);
}
