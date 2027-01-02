// Inkeys 插件二进制接口（ABI）
//
// 这份头文件是宿主（Inkeys.exe）与插件之间唯一的二进制约定，宿主与 SDK 引用同一份。
// 它只依赖 Windows SDK 的 <unknwn.h>，不出现任何 C++ 标准库类型。
//
// 通用规则（每一条都是约定的一部分）：
//  1. 接口都派生自 IUnknown，方法为 __stdcall，以 HRESULT 表示成败。
//  2. 字符串一律 UTF-16、以 0 结尾。传入的字符串只在本次调用期间有效，要留用必须自己复制。
//     需要返回字符串时用 IInkeysString 承载，拿到的一方负责 Release。
//  3. 带 size 字段的结构体：调用方先把 size 填成 sizeof，被调用方只读写 size 覆盖到的部分。
//  4. 异常不得越过这条边界。插件回调里抛出的 C++ 异常必须在插件内部接住（SDK 的封装已代劳）。
//  5. 线程：插件的全部回调（IInkeysPlugin 与 IInkeysCallback）都在该插件专属的工作线程上
//     依次执行，不会并发。宿主服务可以从插件的任意线程调用。
//  6. 回调应尽快返回。耗时工作请放到插件自己的线程里做，做完再用 IInkeysTasks::Post 回到工作线程。
//  7. 已发布的接口永不修改；新能力以新的服务名或新的服务版本出现。
//     插件通过 IInkeysHost::QueryService 按“名称 + 版本”取服务，取不到就说明宿主没有这项能力。
//  8. 插件 DLL 一旦加载就不会被卸载，直到进程结束。
//  9. 交给宿主的回调对象（IInkeysCallback）：宿主在受理时 AddRef（发生在调用方线程上，受理失败会当场 Release），
//     用完后在插件工作线程上 Release。退出回调（或返回失败的阶段回调）返回之后，宿主停止受理新的工作，
//     并在同一工作线程上释放此前交还给宿主待释放的对象（取消的定时器、注销的组件、被替换的接收对象）
//     以及尚未执行的回调、定时器的回调对象与尚未回报的界面操作结果对象（只 Release，不调用）；这是宿主最后一次调用插件的代码。
//     插件因出错被宿主停用之后、退出回调超时被放弃之后，宿主不再调用插件的任何代码，
//     包括尚未释放的对象的 Release——这些对象随进程结束而消失。
// 10. 阶段回调（OnStage）返回失败的 HRESULT 表示插件无法继续工作：宿主把它标为出错，不再向它派发任何回调。
//     遇到不认识的阶段编号必须返回 S_OK。
// 11. 本头文件用 __declspec(uuid) 与 __uuidof，要求 MSVC 或兼容它的编译器（如 clang-cl）。
// 12. 由插件实现并交给宿主的事件接收对象（IInkeysBarComponentSink、IInkeysSettingsSink、IInkeysStateSink、
//     IInkeysUiResultSink）与回调对象一样，
//     只在插件工作线程上被调用，引用计数规则同第 9 条。事件是排队送达的：收到时宿主一侧的状态可能已经又变了，
//     需要当前值时应重新读取。
// 13. 宿主交给插件的句柄对象（IInkeysBarComponent、IInkeysPolicyToken、IInkeysWindowAttachment、IInkeysIndicator）：
//     最后一次 Release 等同于调用它的 Remove / Revoke / Detach。插件停止后这些对象的方法返回失败，宿主会自动撤掉它们代表的东西。
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <unknwn.h>

// ---------------------------------------------------------------------------
// 接口版本
// ---------------------------------------------------------------------------
// 兼容判断：主版本必须相等；插件的次版本不得高于宿主的次版本；修订号不参与判断。
// 主版本为 0 期间（0.y.z）次版本 y 必须相等：y 相同就兼容，z 只增加新的服务或服务版本，不改动已有内容；
// 只有改动或删除已有内容时才提高 y，插件须重新构建。用到较新的服务时先查询，宿主没有就降级。
#define INKEYS_PLUGIN_ABI_MAJOR 0
#define INKEYS_PLUGIN_ABI_MINOR 2
#define INKEYS_PLUGIN_ABI_PATCH 1

// 版本结构的布局永久冻结，不再追加字段（不受第 3 条“按 size 扩展”的约定）：
// 新旧宿主与插件都要能读懂对方的版本号，扩展它会让旧的一方读不到版本。需要更多握手信息时另加新的入口。
struct InkeysPluginAbiVersion
{
	uint32_t size;     // 调用方填 sizeof(InkeysPluginAbiVersion)
	uint16_t major;
	uint16_t minor;
	uint16_t patch;
	uint16_t reserved; // 置 0
};
static_assert(sizeof(InkeysPluginAbiVersion) == 12 && offsetof(InkeysPluginAbiVersion, size) == 0
	&& offsetof(InkeysPluginAbiVersion, major) == 4 && offsetof(InkeysPluginAbiVersion, minor) == 6
	&& offsetof(InkeysPluginAbiVersion, patch) == 8 && offsetof(InkeysPluginAbiVersion, reserved) == 10,
	"InkeysPluginAbiVersion layout is frozen");

// ---------------------------------------------------------------------------
// 常量
// ---------------------------------------------------------------------------
// 生命周期阶段（IInkeysPlugin::OnStage 的参数）。遇到不认识的阶段应直接返回 S_OK。
#define INKEYS_STAGE_EARLY   0u // 保留：早于启动动画的阶段，当前版本不会发出
#define INKEYS_STAGE_STARTUP 1u // 启动：日志、配置、多语言已就绪；窗口与画布尚未创建
#define INKEYS_STAGE_READY   2u // 就绪：宿主启动完成

// 日志等级（IInkeysLog::Write）
#define INKEYS_LOG_DEBUG 0u
#define INKEYS_LOG_INFO  1u
#define INKEYS_LOG_WARN  2u
#define INKEYS_LOG_ERROR 3u

// 插件日志文件的状态（IInkeysLog2::GetState）
#define INKEYS_LOG_STATE_IDLE        0u // 还没有建立日志文件
#define INKEYS_LOG_STATE_WRITING     1u // 已建立，正在写
#define INKEYS_LOG_STATE_UNAVAILABLE 2u // 建立或写入失败，本次运行不再写
#define INKEYS_LOG_STATE_FULL        3u // 已达到大小上限，本次运行不再写

// 进程架构（IInkeysHostInfo::GetArchitecture）
#define INKEYS_ARCH_X86   1u
#define INKEYS_ARCH_X64   2u
#define INKEYS_ARCH_ARM64 3u

// 定时器标志（IInkeysTasks::SetTimer）
#define INKEYS_TIMER_ONCE   0u // 只触发一次
#define INKEYS_TIMER_REPEAT 1u // 按间隔重复触发，直到取消

// 服务名与版本（IInkeysHost::QueryService）
#define INKEYS_SERVICE_LOG       L"inkeys.log"
#define INKEYS_SERVICE_PATHS     L"inkeys.paths"
#define INKEYS_SERVICE_TASKS     L"inkeys.tasks"
#define INKEYS_SERVICE_HOST_INFO L"inkeys.hostinfo"

#define INKEYS_SERVICE_LOG_VERSION       1u
#define INKEYS_SERVICE_PATHS_VERSION     1u
#define INKEYS_SERVICE_TASKS_VERSION     1u
#define INKEYS_SERVICE_HOST_INFO_VERSION 1u

// 0.2.0 新增的服务
#define INKEYS_SERVICE_BAR      L"inkeys.bar"
#define INKEYS_SERVICE_SETTINGS L"inkeys.settings"
#define INKEYS_SERVICE_POLICY   L"inkeys.policy"

#define INKEYS_SERVICE_BAR_VERSION      1u
#define INKEYS_SERVICE_SETTINGS_VERSION 1u
#define INKEYS_SERVICE_POLICY_VERSION   1u

// 0.2.1 新增的服务
#define INKEYS_SERVICE_LOG_VERSION_2   2u // inkeys.log 的第 2 版
#define INKEYS_SERVICE_WINDOWS         L"inkeys.windows"
#define INKEYS_SERVICE_WINDOWS_VERSION 1u
#define INKEYS_SERVICE_UI                 L"inkeys.ui"
#define INKEYS_SERVICE_UI_VERSION         1u
#define INKEYS_SERVICE_STATE              L"inkeys.state"
#define INKEYS_SERVICE_STATE_VERSION      1u
#define INKEYS_SERVICE_INDICATORS         L"inkeys.indicators"
#define INKEYS_SERVICE_INDICATORS_VERSION 1u

// 主栏所在环境（InkeysBarClick::environment）
#define INKEYS_BAR_ENVIRONMENT_DESKTOP    1u // 桌面主栏（含放映时）
#define INKEYS_BAR_ENVIRONMENT_WHITEBOARD 2u // 白板主栏

// 功能点（IInkeysPolicy::Deny 的 featureId）。命名规则：小写、点分，“域.动作[:对象]”。
#define INKEYS_FEATURE_ANNOTATION_ENTER  L"annotation.enter" // 开始批注，以及在批注工具之间切换
#define INKEYS_FEATURE_BAR_BUTTON_PREFIX L"bar.button:"      // 后接主栏组件的完整 ID

// 窗口的挂接点位（IInkeysWindows::Attach 的 anchor）
#define INKEYS_WINDOW_ANCHOR_BAR     L"bar"     // 主栏之上。始终置顶，进入白板后也继续显示
#define INKEYS_WINDOW_ANCHOR_CANVAS  L"canvas"  // 画布之上，挂上时排在主栏之下。始终置顶，进入白板后也继续显示
#define INKEYS_WINDOW_ANCHOR_DRAWING L"drawing" // 与 Inkeys 的设置窗口一致，随场景自动切换：绘制时在画布之上并置顶，
                                                // 白板里在白板之上、不置顶，选择时是普通窗口

// 窗口的状态（InkeysWindowInfo::flags）
#define INKEYS_WINDOW_VISIBLE   0x1u
#define INKEYS_WINDOW_TOPMOST   0x2u
#define INKEYS_WINDOW_MINIMIZED 0x4u

// 挂接的状态（IInkeysWindowAttachment::GetState）
#define INKEYS_ATTACH_ACTIVE    1u // 已挂在目标窗口上
#define INKEYS_ATTACH_FREE      2u // drawing 点位当前不需要挂接（选择状态），窗口按普通窗口显示
#define INKEYS_ATTACH_SUSPENDED 3u // 暂时解除：目标窗口还不存在，或本窗口没有响应。会自动恢复
#define INKEYS_ATTACH_ENDED     4u // 已结束：主动解除，或窗口已销毁

// 按钮的状态与性质（InkeysUiElementInfo::flags）
#define INKEYS_UI_VISIBLE    0x01u // 正显示在界面上。没有显示的按钮不一定不能点，看 INKEYS_UI_ENABLED
#define INKEYS_UI_ENABLED    0x02u // 现在点击会生效
#define INKEYS_UI_SELECTED   0x04u // 显示为选中
#define INKEYS_UI_LONG_PRESS 0x08u // 支持长按
#define INKEYS_UI_FIXED      0x10u // 用户不能在界面上删除它。以后的 Inkeys 版本仍可能去掉，使用前先查询

// 对按钮的操作（IInkeysUi::Invoke 的 action）
#define INKEYS_UI_ACTION_CLICK      1u
#define INKEYS_UI_ACTION_LONG_PRESS 2u

// 展开着的面板（IInkeysUi::GetOpenPanels）
#define INKEYS_PANEL_MORE            0x01u // “更多”
#define INKEYS_PANEL_DRAW            0x02u // 绘制属性
#define INKEYS_PANEL_GEOMETRY        0x04u // 图形
#define INKEYS_PANEL_ERASER          0x08u // 橡皮
#define INKEYS_PANEL_RECALL          0x10u // 撤回与重做
#define INKEYS_PANEL_COLOR_PICKER    0x20u // 取色器
#define INKEYS_PANEL_WHITEBOARD_MENU 0x40u // 白板翻页旁的“更多”菜单

// 主栏的点位（InkeysBarPlacement::placement、InkeysBarState::placement）
#define INKEYS_BAR_FLOATING        1u // 浮动：指定 x 与 y
#define INKEYS_BAR_BOTTOM_DOCKED   2u // 底栏吸附：只指定 x
#define INKEYS_BAR_BOTTOM_CENTERED 3u // 居中底栏：不指定坐标，只在主栏展开时可用

// 状态类别（IInkeysState::Subscribe 与 IInkeysStateSink::OnChanged）
#define INKEYS_STATE_SCENE        0x01u // 场景
#define INKEYS_STATE_TOOL         0x02u // 工具、颜色、粗细
#define INKEYS_STATE_PRESENTATION 0x04u // 放映与页码
#define INKEYS_STATE_BAR          0x08u // 主栏的收起、点位与位置。停稳之后才通知
#define INKEYS_STATE_UI           0x10u // 按钮的增减与状态、面板的开合
#define INKEYS_STATE_APPEARANCE   0x20u // 深浅色、界面缩放、动画开关、界面语言
#define INKEYS_STATE_ALL          0x3Fu

// 场景（InkeysSceneState::scene）
#define INKEYS_SCENE_DESKTOP      1u
#define INKEYS_SCENE_PRESENTATION 2u
#define INKEYS_SCENE_WHITEBOARD   3u

// 工具（InkeysToolState::tool）。遇到不认识的值按“其他工具”处理。
#define INKEYS_TOOL_SELECTION     1u // 选择
#define INKEYS_TOOL_CLICK_THROUGH 2u // 穿透
#define INKEYS_TOOL_HARD_PEN      3u
#define INKEYS_TOOL_SOFT_PEN      4u
#define INKEYS_TOOL_HIGHLIGHTER   5u
#define INKEYS_TOOL_LASER         6u
#define INKEYS_TOOL_SHAPE         7u
#define INKEYS_TOOL_ERASER        8u

// 状态指示器的图标（InkeysIndicatorDesc::icon）
#define INKEYS_INDICATOR_ICON_SLIDESHOW 0u
#define INKEYS_INDICATOR_ICON_PIN       1u
#define INKEYS_INDICATOR_ICON_UPDATE    2u
#define INKEYS_INDICATOR_ICON_STAR      3u
#define INKEYS_INDICATOR_ICON_BELL      4u
#define INKEYS_INDICATOR_ICON_INFO      5u
#define INKEYS_INDICATOR_ICON_BOLT      6u

// 插件自定义错误之外，宿主服务常用的失败码（都是标准 HRESULT）：
//   E_INVALIDARG                                  参数不合法（空指针、越界、格式不对；图标路径不合规、扩展名不对、
//                                                 过大或不是合法的 SVG / PNG 也返回它）
//   HRESULT_FROM_WIN32(ERROR_NOT_FOUND)           找不到指定的条目或功能点
//   HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH)   条目的类型与所调用的方法不符
//   HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)      同名的东西已经存在
//   HRESULT_FROM_WIN32(ERROR_INVALID_STATE)       插件已停止，句柄已失效；或在启动回调之前调用
//   HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)    超过数量上限（例如每个插件的组件数）
//   HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)      找不到指定的文件（例如图标）
//   E_FAIL                                        文件存在但读不了

// ---------------------------------------------------------------------------
// 基础接口
// ---------------------------------------------------------------------------

// 只读字符串。Data 返回的指针在对象存活期间有效，以 0 结尾；Length 不含结尾的 0。
struct __declspec(uuid("546756AD-CB69-4CED-BC33-9813DE5210D7")) __declspec(novtable)
IInkeysString : public IUnknown
{
	virtual const wchar_t* STDMETHODCALLTYPE Data() = 0;
	virtual uint32_t STDMETHODCALLTYPE Length() = 0;
};

// 由插件实现的回调对象，用于投递任务与定时器。Invoke 在插件工作线程上执行。
struct __declspec(uuid("45466202-0704-414F-AE0F-82C0958B84E5")) __declspec(novtable)
IInkeysCallback : public IUnknown
{
	virtual HRESULT STDMETHODCALLTYPE Invoke() = 0;
};

// ---------------------------------------------------------------------------
// 宿主入口（宿主实现，插件持有）
// ---------------------------------------------------------------------------
struct __declspec(uuid("7AE2DA5C-3621-4626-AC1B-16F38A924E5F")) __declspec(novtable)
IInkeysHost : public IUnknown
{
	// 按“名称 + 版本”取服务。成功时 *service 是已 AddRef 的接口指针，类型由 iid 指定。
	// 宿主没有该服务或该版本时返回 E_NOINTERFACE，此时插件应当降级而不是失败。
	virtual HRESULT STDMETHODCALLTYPE QueryService(
		const wchar_t* name, uint32_t version, REFIID iid, void** service) = 0;

	// 本插件的 ID（即清单里的 id）。
	virtual HRESULT STDMETHODCALLTYPE GetPluginId(IInkeysString** id) = 0;

	// 宿主实现的接口版本。
	virtual HRESULT STDMETHODCALLTYPE GetAbiVersion(InkeysPluginAbiVersion* version) = 0;
};

// ---------------------------------------------------------------------------
// 插件对象（插件实现，宿主持有）
// ---------------------------------------------------------------------------
struct __declspec(uuid("78F6909D-7B60-45F8-8FD0-8677E8EF08CC")) __declspec(novtable)
IInkeysPlugin : public IUnknown
{
	// 生命周期阶段通知，stage 取 INKEYS_STAGE_*。返回失败的 HRESULT 表示插件无法继续工作，
	// 宿主会停止向它派发后续回调并把它标为出错。
	virtual HRESULT STDMETHODCALLTYPE OnStage(uint32_t stage) = 0;

	// 宿主即将退出。deadlineMs 是留给本次回调的时间（毫秒），超时后宿主不再等待，
	// 进程随即结束。应在这里保存数据、停掉自己的线程。
	virtual HRESULT STDMETHODCALLTYPE OnShutdown(uint32_t deadlineMs) = 0;
};

// ---------------------------------------------------------------------------
// 宿主服务
// ---------------------------------------------------------------------------

// inkeys.log v1：写插件自己的日志文件，位于插件目录下的 Logs\，每次运行一个，文件名是建立它的时间。
// 第一次写日志时才建立，从不写日志的插件没有日志文件。
// 0.2.1 起如此；更早的宿主写进 Inkeys 自己的日志文件，并自动附上插件 ID。
struct __declspec(uuid("22BFBBF9-1F59-4476-BA63-56F2C094524E")) __declspec(novtable)
IInkeysLog : public IUnknown
{
	// level 取 INKEYS_LOG_*。message 为一行文本，不必带换行。
	// 低于用户在 Inkeys 设置里选的日志等级的内容不写，返回 S_OK；超过 16000 个字符的部分截掉。
	virtual HRESULT STDMETHODCALLTYPE Write(uint32_t level, const wchar_t* message) = 0;
};

// inkeys.log v2：在 v1 之上增加主动建立与查询。与 v1 写进同一个文件。取得服务与查询都不会建立文件或目录。
struct __declspec(uuid("9F9D1E3C-2097-4501-837E-975FBCAF3304")) __declspec(novtable)
IInkeysLog2 : public IInkeysLog
{
	// 现在就建立日志文件，里面只有几行文件头；不受日志等级影响。已经建立时直接返回 S_OK。
	virtual HRESULT STDMETHODCALLTYPE Open() = 0;

	// 当前状态，取 INKEYS_LOG_STATE_*。
	virtual HRESULT STDMETHODCALLTYPE GetState(uint32_t* state) = 0;

	// 日志文件的绝对路径。还没有建立时返回 S_FALSE，*path 为空指针。停止写入（失败或到上限）后仍返回原来的路径。
	virtual HRESULT STDMETHODCALLTYPE GetFilePath(IInkeysString** path) = 0;

	// 日志目录的绝对路径，末尾带反斜杠。目录不一定已经存在。
	virtual HRESULT STDMETHODCALLTYPE GetDirectory(IInkeysString** path) = 0;
};

// inkeys.paths v1：插件相关的目录。返回的路径都是绝对路径，末尾带反斜杠。
struct __declspec(uuid("0DDF0575-8924-40DB-974F-3E39B2E47D36")) __declspec(novtable)
IInkeysPaths : public IUnknown
{
	// 插件目录（plugin.json 所在目录）。
	virtual HRESULT STDMETHODCALLTYPE GetPluginDirectory(IInkeysString** path) = 0;

	// 插件的数据目录（插件目录下的 Data\）。宿主保证它存在；宿主更新插件时不会动它。
	virtual HRESULT STDMETHODCALLTYPE GetDataDirectory(IInkeysString** path) = 0;
};

// inkeys.tasks v1：把回调投递到插件工作线程，以及定时器。
struct __declspec(uuid("7309ED06-B537-490F-A96A-0B2E050EFC1E")) __declspec(novtable)
IInkeysTasks : public IUnknown
{
	// 尽快在插件工作线程上执行一次 callback。可从任意线程调用。
	virtual HRESULT STDMETHODCALLTYPE Post(IInkeysCallback* callback) = 0;

	// 创建定时器。intervalMs 至少为 10；flags 取 INKEYS_TIMER_*。
	// 回调在插件工作线程上执行；*timerId 用于取消。
	virtual HRESULT STDMETHODCALLTYPE SetTimer(
		uint32_t intervalMs, uint32_t flags, IInkeysCallback* callback, uint64_t* timerId) = 0;

	// 取消定时器。取消之后不会再有新的触发；正在执行的那一次会执行完。
	virtual HRESULT STDMETHODCALLTYPE CancelTimer(uint64_t timerId) = 0;
};

// inkeys.hostinfo v1：宿主与环境的只读信息。
struct __declspec(uuid("0E78026B-51F5-422C-8544-AAF5CFD6C29F")) __declspec(novtable)
IInkeysHostInfo : public IUnknown
{
	// 宿主版本号的数字部分 x.y.z。
	virtual HRESULT STDMETHODCALLTYPE GetHostVersion(
		uint32_t* major, uint32_t* minor, uint32_t* patch) = 0;

	// 宿主完整的版本串（可能带后缀）。
	virtual HRESULT STDMETHODCALLTYPE GetHostVersionString(IInkeysString** version) = 0;

	// 宿主进程的架构，取 INKEYS_ARCH_*。
	virtual HRESULT STDMETHODCALLTYPE GetArchitecture(uint32_t* architecture) = 0;

	// 操作系统版本（主、次、内部版本号）。
	virtual HRESULT STDMETHODCALLTYPE GetSystemVersion(
		uint32_t* major, uint32_t* minor, uint32_t* build) = 0;

	// 当前界面语言的标记，例如 zh-CN、en-US。
	virtual HRESULT STDMETHODCALLTYPE GetLanguage(IInkeysString** languageTag) = 0;
};

// ---------------------------------------------------------------------------
// 主栏组件（inkeys.bar v1）
// ---------------------------------------------------------------------------

// 注册一个主栏组件所需的描述。字符串只在调用期间有效，宿主会复制。
// 长度上限（UTF-16 码元）：title 64、label 32、description 256，超出部分截断。
// iconPath 按 UTF-8 编码后不超过 240 字节，超出则失败。
struct InkeysBarComponentDesc
{
	uint32_t size;              // 调用方填 sizeof(InkeysBarComponentDesc)
	uint32_t reserved;          // 置 0
	const wchar_t* localId;     // 本地 ID：1–64 个字符，只含字母、数字、'-'、'_'。完整 ID 为“插件ID.本地ID”
	const wchar_t* title;       // 设置里组件库显示的名称，必填
	const wchar_t* label;       // 主栏按钮下方的短文字，可为空
	const wchar_t* description; // 组件库里的说明，可为空
	const wchar_t* iconPath;    // 图标文件，相对插件目录，扩展名 .svg 或 .png，必填
};

// 一次点击的信息。
struct InkeysBarClick
{
	uint32_t size;        // 宿主填 sizeof(InkeysBarClick)
	uint32_t environment; // 取 INKEYS_BAR_ENVIRONMENT_*
};

// 由插件实现：接收组件的点击。在插件工作线程上执行，不会阻塞主栏。
struct __declspec(uuid("2D3E4C72-19EF-4352-9E74-CD193C703461")) __declspec(novtable)
IInkeysBarComponentSink : public IUnknown
{
	virtual HRESULT STDMETHODCALLTYPE OnClick(const InkeysBarClick* click) = 0;
};

// 已注册的组件。可从任意线程调用；改动会在主栏的下一帧生效。
struct __declspec(uuid("A063BF86-3A77-4046-8CF2-C57C80718F0F")) __declspec(novtable)
IInkeysBarComponent : public IUnknown
{
	// 是否可点。禁用时按钮灰显且不产生点击。默认可点。
	virtual HRESULT STDMETHODCALLTYPE SetEnabled(BOOL enabled) = 0;

	// 是否显示为选中。禁用优先于选中。默认不选中。
	virtual HRESULT STDMETHODCALLTYPE SetSelected(BOOL selected) = 0;

	// 改主栏按钮下方的短文字；传空指针恢复注册时的文字。
	virtual HRESULT STDMETHODCALLTYPE SetLabel(const wchar_t* label) = 0;

	// 注销组件。按钮从主栏与组件库消失；用户布局里的位置保留，同一 ID 再次注册时回到原位。
	virtual HRESULT STDMETHODCALLTYPE Remove() = 0;
};

struct __declspec(uuid("44CA82A6-7245-4267-8BF8-40D113B21FD3")) __declspec(novtable)
IInkeysBar : public IUnknown
{
	// 注册一个组件。图标在此时读入：SVG 须为 UTF-8 文本（不超过 256 KiB），其中的主题占位色会随深浅色替换；
	// PNG 不超过 1 MiB，按原样绘制并保留透明通道。每个插件最多 16 个组件。
	// 注册后组件出现在设置的组件库里，由用户决定是否加入主栏。
	virtual HRESULT STDMETHODCALLTYPE RegisterComponent(
		const InkeysBarComponentDesc* desc, IInkeysBarComponentSink* sink,
		IInkeysBarComponent** component) = 0;
};

// ---------------------------------------------------------------------------
// 设置项（inkeys.settings v1）
// ---------------------------------------------------------------------------
// 设置项由插件目录里的声明文件给出（清单的 settings 字段），宿主负责画界面与保存。
// 条目类型与取值方法的对应：toggle → Bool；integer → Int；slider、number → Number；
// select（值为选项的 value）、text → String；button、section、note 没有值。

// 由插件实现：接收设置项的事件。在插件工作线程上执行。
struct __declspec(uuid("78362710-A93B-43FA-BF98-C8B84B5DED4C")) __declspec(novtable)
IInkeysSettingsSink : public IUnknown
{
	// 用户在设置页改了某一项的值。插件自己调用 Set* 不会触发。
	virtual HRESULT STDMETHODCALLTYPE OnChanged(const wchar_t* itemId) = 0;

	// 用户点了某个按钮项。
	virtual HRESULT STDMETHODCALLTYPE OnButton(const wchar_t* itemId) = 0;
};

struct __declspec(uuid("3844FC8A-1174-4286-95DE-4B90CD7A3563")) __declspec(novtable)
IInkeysSettings : public IUnknown
{
	// 读当前值（用户没改过时是声明里的默认值）。
	virtual HRESULT STDMETHODCALLTYPE GetBool(const wchar_t* itemId, BOOL* value) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetInt(const wchar_t* itemId, int64_t* value) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetNumber(const wchar_t* itemId, double* value) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetString(const wchar_t* itemId, IInkeysString** value) = 0;

	// 写值。超出声明的范围、不是声明里的选项、超过文本长度上限时返回 E_INVALIDARG。宿主负责保存：
	// 值一经接受就在内存里生效并返回 S_OK；写盘失败时宿主记一条警告，之后的任何一次 Set*（包括写入同样的值）
	// 或用户在设置页的改动都会再试。
	virtual HRESULT STDMETHODCALLTYPE SetBool(const wchar_t* itemId, BOOL value) = 0;
	virtual HRESULT STDMETHODCALLTYPE SetInt(const wchar_t* itemId, int64_t value) = 0;
	virtual HRESULT STDMETHODCALLTYPE SetNumber(const wchar_t* itemId, double value) = 0;
	virtual HRESULT STDMETHODCALLTYPE SetString(const wchar_t* itemId, const wchar_t* value) = 0;

	// 某一项在设置页上是否可操作。只影响界面，不影响读写。本次运行有效，不保存。
	virtual HRESULT STDMETHODCALLTYPE SetItemEnabled(const wchar_t* itemId, BOOL enabled) = 0;

	// 改某一项的说明文字（例如显示校验结果）；传空指针恢复声明里的说明。本次运行有效，不保存。
	virtual HRESULT STDMETHODCALLTYPE SetItemDescription(const wchar_t* itemId, const wchar_t* description) = 0;

	// 订阅事件。每个插件只有一个接收对象，再次调用即替换；传空指针取消订阅。
	virtual HRESULT STDMETHODCALLTYPE Subscribe(IInkeysSettingsSink* sink) = 0;
};

// ---------------------------------------------------------------------------
// 策略开关（inkeys.policy v1）
// ---------------------------------------------------------------------------

// 一次“禁用”的凭据。
struct __declspec(uuid("3BA9304F-108F-4313-9178-3B6E1A859B80")) __declspec(novtable)
IInkeysPolicyToken : public IUnknown
{
	// 解除这次禁用。重复调用无害。
	virtual HRESULT STDMETHODCALLTYPE Revoke() = 0;
};

struct __declspec(uuid("1477BEB6-11D5-4F6F-89E2-D8B8D31B837A")) __declspec(novtable)
IInkeysPolicy : public IUnknown
{
	// 禁用一个功能点，featureId 取 INKEYS_FEATURE_*。reason 是给用户看的一句原因，必填。
	// 多个插件可以同时禁用同一个功能点，全部解除后才恢复。
	// 不认识的功能点返回 HRESULT_FROM_WIN32(ERROR_NOT_FOUND)。
	virtual HRESULT STDMETHODCALLTYPE Deny(
		const wchar_t* featureId, const wchar_t* reason, IInkeysPolicyToken** token) = 0;
};

// ---------------------------------------------------------------------------
// 窗口层级（inkeys.windows v1）
// ---------------------------------------------------------------------------

// Inkeys 的一个顶层窗口。
struct InkeysWindowInfo
{
	uint32_t size;        // 调用方填 sizeof(InkeysWindowInfo)
	uint32_t flags;       // INKEYS_WINDOW_* 的组合
	HWND hwnd;
	HWND owner;           // 系统里的 owner 窗口，没有时为空
	RECT bounds;          // 屏幕坐标
	uint32_t zOrder;      // 由上到下的次序，0 为最上；只在同一份列表里比较
	uint32_t reserved;    // 置 0
	const wchar_t* id;    // 稳定名称，见 IInkeysWindows::GetWindows；在列表对象存活期间有效
	const wchar_t* title; // 窗口标题，同上
};

// 某一时刻的窗口列表，由上到下排列。取得之后不再变化。
struct __declspec(uuid("C686E2C0-EBD1-4A7A-B620-6FC4F273F1BB")) __declspec(novtable)
IInkeysWindowList : public IUnknown
{
	virtual HRESULT STDMETHODCALLTYPE GetCount(uint32_t* count) = 0;

	// index 越界时返回 E_INVALIDARG。
	virtual HRESULT STDMETHODCALLTYPE GetAt(uint32_t index, InkeysWindowInfo* info) = 0;
};

// 一次挂接。可从任意线程调用。
struct __declspec(uuid("5365C26E-D6CC-4C42-94F8-C21BCF0FA695")) __declspec(novtable)
IInkeysWindowAttachment : public IUnknown
{
	// 换一个点位，取 INKEYS_WINDOW_ANCHOR_*。窗口已销毁或已解除时返回 HRESULT_FROM_WIN32(ERROR_INVALID_STATE)。
	virtual HRESULT STDMETHODCALLTYPE SetAnchor(const wchar_t* anchor) = 0;

	// 当前状态，取 INKEYS_ATTACH_*。
	virtual HRESULT STDMETHODCALLTYPE GetState(uint32_t* state) = 0;

	// 解除挂接，恢复窗口原来的 owner 与置顶标志。不会销毁窗口。重复调用无害。
	virtual HRESULT STDMETHODCALLTYPE Detach() = 0;
};

// 本服务的方法都不等待插件窗口所在的线程，可以在持有自己的锁时调用。
struct __declspec(uuid("294100ED-D2E4-42F8-A0CC-09570EB03E73")) __declspec(novtable)
IInkeysWindows : public IUnknown
{
	// 列出 Inkeys 自己的顶层窗口。现有的名称：
	//   bar 主栏；canvas、canvas.presentation 画布；magnifier 定格画面；settings 设置；whiteboard 白板；
	//   pager.bottom.left、pager.bottom.right、pager.middle.left、pager.middle.right 翻页控件。
	// 当前不存在的窗口不在列表里；以后的版本可能增减名称，使用前先查询。
	virtual HRESULT STDMETHODCALLTYPE GetWindows(IInkeysWindowList** list) = 0;

	// 把插件自己的顶层窗口挂到一个点位，anchor 取 INKEYS_WINDOW_ANCHOR_*。
	//  - 挂接后窗口成为 Inkeys 窗口的 owned 窗口：层级由宿主维护，没有任务栏按钮；插件不要再自己改 owner 或置顶。
	//  - 窗口必须创建在插件自己的、会处理窗口消息的线程上。插件工作线程不处理窗口消息，在回调里直接创建的窗口
	//    会被拒绝（HRESULT_FROM_WIN32(ERROR_INVALID_THREAD_ID)）。C# 插件同理；宿主只启动基础的 .NET 运行时，用不了 WinForms 与 WPF，窗口要经系统接口创建。
	//  - 窗口的线程停止响应时宿主会暂时解除挂接，恢复响应后自动挂回，避免拖住主栏。
	//  - 目标窗口还不存在时（例如在启动回调里）不算失败，状态为 INKEYS_ATTACH_SUSPENDED，建好后自动挂上。
	//  - 插件停止或宿主退出时自动解除，不会销毁插件的窗口。
	// 失败：不是窗口、是子窗口、不属于本进程、是 Inkeys 自己的窗口时 E_INVALIDARG；不认识的点位 ERROR_NOT_FOUND；
	// 窗口已经挂接 ERROR_ALREADY_EXISTS；每个插件最多 16 个，超过时 ERROR_NOT_ENOUGH_QUOTA（均为 HRESULT_FROM_WIN32）。
	virtual HRESULT STDMETHODCALLTYPE Attach(HWND window, const wchar_t* anchor, IInkeysWindowAttachment** attachment) = 0;

	// 让插件自己的顶层窗口不出现在定格画面里（与设置窗口相同），或取消。与挂接无关：挂接不会自动登记，
	// 没挂接的窗口也能登记。从下一次定格起生效。每个插件最多 16 个；窗口销毁或插件停止后自动失效。重复设置无害。
	virtual HRESULT STDMETHODCALLTYPE SetFreezeExcluded(HWND window, BOOL excluded) = 0;
};

// ---------------------------------------------------------------------------
// 界面按钮与主栏位置（inkeys.ui v1）
// ---------------------------------------------------------------------------
// 按钮以稳定的 ID 标识，随环境（INKEYS_BAR_ENVIRONMENT_*）分开。完整清单见 SDK 的 README；例如：
//   Inkeys.Bar.Main 主按钮；Inkeys.Bar.Draw、Inkeys.Bar.Clean 等主栏按钮；插件与内置组件用它们的组件 ID；
//   draw.colors/Color1、draw.pens/HardPen、geometry.regular/circle、eraser.sizes/Small 等二级面板里的按钮；
//   pager.presentation/Next 放映翻页；pager.whiteboard/Next、pager.whiteboard.menu/Close 白板翻页与它的菜单。
// 以后的版本可能增减按钮，使用前先查询。状态由宿主采样得到，读到的可能比界面晚几十毫秒；
// 宿主启动完成之前还没有采样，列表为空。

struct InkeysUiElementInfo
{
	uint32_t size;       // 调用方填 sizeof(InkeysUiElementInfo)
	uint32_t flags;      // INKEYS_UI_* 的组合
	const wchar_t* id;   // 稳定 ID。三个字符串都在列表对象存活期间有效
	const wchar_t* list; // 所属列表，例如 bar、more、draw.colors
	const wchar_t* name; // 给用户看的名称，随界面语言变化，可能为空串
};

// 某一时刻的按钮列表，同一列表里的按钮按界面上的顺序排列。取得之后不再变化。
struct __declspec(uuid("C31AE513-185D-4ECF-B643-88D1C12566BC")) __declspec(novtable)
IInkeysUiElementList : public IUnknown
{
	virtual HRESULT STDMETHODCALLTYPE GetCount(uint32_t* count) = 0;

	// index 越界时返回 E_INVALIDARG。
	virtual HRESULT STDMETHODCALLTYPE GetAt(uint32_t index, InkeysUiElementInfo* info) = 0;

	// 按 ID 查找，没有时返回 HRESULT_FROM_WIN32(ERROR_NOT_FOUND)。
	virtual HRESULT STDMETHODCALLTYPE Find(const wchar_t* id, InkeysUiElementInfo* info) = 0;
};

// 由插件实现：接收一次操作的结果。在插件工作线程上调用一次；
// 插件停止、被隔离或宿主退出期间，还没送达的结果可能被丢弃，不保证收到。
struct __declspec(uuid("45380DBF-A8AC-42D3-BFBF-2AA0F1428712")) __declspec(novtable)
IInkeysUiResultSink : public IUnknown
{
	// result 的取值（除 S_OK 与 E_BOUNDS 外均为 HRESULT_FROM_WIN32）：
	//   S_OK                 已执行
	//   ERROR_NOT_FOUND      没有这个按钮
	//   ERROR_NOT_SUPPORTED  按钮不支持长按；或者现在不能移动主栏（在白板里，或主栏收起时请求居中底栏）
	//   ERROR_INVALID_STATE  现在不能点：灰显、被其他插件禁用、与当前工具不符、不是正在使用的环境、场景正在切换
	//   ERROR_BUSY           用户正在操作，或界面暂时不受理：同一开关点得太快、主栏正随屏幕或界面尺寸变化。可以稍后再试
	//   E_BOUNDS             坐标超出屏幕，且没有要求自动移回
	//   ERROR_OPERATION_ABORTED 白板或 Inkeys 正在关闭
	virtual HRESULT STDMETHODCALLTYPE OnResult(HRESULT result) = 0;
};

// 主栏的目标点位。
struct InkeysBarPlacement
{
	uint32_t size;      // 调用方填 sizeof(InkeysBarPlacement)
	uint32_t placement; // INKEYS_BAR_*
	int32_t x;          // 主按钮中心的屏幕坐标（像素）。底栏吸附只用 x，居中底栏都不用
	int32_t y;
	BOOL moveInside;    // 坐标超出主栏所在的屏幕时：TRUE 自动移回屏幕内，FALSE 失败且主栏不动
};

// 本服务的方法都不等待界面线程，可以在持有自己的锁时调用。
struct __declspec(uuid("FF02EAAD-740E-4185-B53A-2383C569297B")) __declspec(novtable)
IInkeysUi : public IUnknown
{
	// 列出某个环境里的全部按钮，包括没有展开的面板里的。environment 取 INKEYS_BAR_ENVIRONMENT_*；
	// 桌面环境含放映。白板没有打开时，白板环境的列表为空。
	virtual HRESULT STDMETHODCALLTYPE GetElements(uint32_t environment, IInkeysUiElementList** list) = 0;

	// 当前展开着的面板，INKEYS_PANEL_* 的组合。
	virtual HRESULT STDMETHODCALLTYPE GetOpenPanels(uint32_t environment, uint32_t* panels) = 0;

	// 点击或长按一个按钮，效果与用户操作相同，不显示按下动画。action 取 INKEYS_UI_ACTION_*。
	//  - 面板没有展开、主栏收起时，当前工具下能用的按钮可以直接点，不会弹出面板；工具不符时失败。
	//    只用来展开下一层的按钮（例如自定义颜色、橡皮灵敏度菜单）要求所在面板已经展开。
	//  - 长按只用于带 INKEYS_UI_LONG_PRESS 的按钮，瞬间完成。
	//  - 用户正按住或拖动主栏时等用户松手，最多 2 秒，之后以 ERROR_BUSY 结束。
	// 能当场判定的失败直接返回，此时不会再调用 sink，失败码同 IInkeysUiResultSink::OnResult。
	// 返回 S_OK 表示已受理，结果稍后经 sink 送达；sink 可为空，表示不关心结果。
	// 每个插件最多有 32 个操作排队，超过时返回 HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)。
	virtual HRESULT STDMETHODCALLTYPE Invoke(uint32_t environment, const wchar_t* id, uint32_t action, IInkeysUiResultSink* sink) = 0;

	// 移动桌面主栏，效果等同用户拖动：不写入配置，也不会自动恢复；切换场景时按用户的设置恢复。
	// 用户正在拖动主栏时直接返回 HRESULT_FROM_WIN32(ERROR_BUSY)，不等待。其余同 Invoke。
	virtual HRESULT STDMETHODCALLTYPE PlaceBar(const InkeysBarPlacement* placement, IInkeysUiResultSink* sink) = 0;
};

// ---------------------------------------------------------------------------
// 状态与变化通知（inkeys.state v1）
// ---------------------------------------------------------------------------

struct InkeysSceneState
{
	uint32_t size;            // 调用方填 sizeof；以下各结构相同
	uint32_t scene;           // INKEYS_SCENE_*；切换期间仍是切换前的场景
	BOOL switching;           // 正在切换场景
	BOOL whiteboardMinimized; // 白板已打开但最小化，此时使用的是桌面主栏
};

struct InkeysToolState
{
	uint32_t size;
	uint32_t tool;  // INKEYS_TOOL_*
	uint32_t color; // 0xAARRGGBB；没有颜色的工具为 0
	uint32_t reserved;
	double width;   // 粗细，单位 DIP（1/96 英寸）；没有粗细的工具为 0
};

struct InkeysPresentationState
{
	uint32_t size;
	BOOL active;         // 正在放映
	BOOL endPage;        // 已到结束页，此时“下一页”会结束放映
	int32_t currentPage; // 从 1 开始，还不知道时为 -1
	int32_t totalPage;
};

// 桌面主栏。白板主栏固定在底部居中，没有主按钮。
struct InkeysBarState
{
	uint32_t size;
	uint32_t placement; // INKEYS_BAR_*
	BOOL folded;        // 已收起，只显示主按钮
	int32_t x;          // 主按钮中心的屏幕坐标（像素）
	int32_t y;
	RECT monitor;       // 主栏所在屏幕的范围
};

struct InkeysAppearanceState
{
	uint32_t size;
	BOOL dark;       // 深色外观
	BOOL animations; // 界面动画已打开
	uint32_t reserved;
	double scale;    // 界面的实际倍率：1 DIP 对应多少像素
};

// 由插件实现：状态变化时在插件工作线程上调用。
struct __declspec(uuid("798B931C-31ED-448C-B4B5-B0B9AA362F2F")) __declspec(novtable)
IInkeysStateSink : public IUnknown
{
	// changes 是变化了的类别，INKEYS_STATE_* 的组合，只含订阅了的。只说明“变了”，当前值要重新读取。
	// 插件来不及处理时，期间的多次变化合并成一次。
	virtual HRESULT STDMETHODCALLTYPE OnChanged(uint32_t changes) = 0;
};

// 宿主启动完成之前还没有采样，各个读取方法返回 S_FALSE 并给出默认值；采样后以全部类别通知一次。
// 主栏第一次停稳可能更晚，在那之前 GetBar 仍返回 S_FALSE，停稳后另有一次 INKEYS_STATE_BAR 通知。
struct __declspec(uuid("701BB60E-DCE5-4200-8296-3BFC42DEAD15")) __declspec(novtable)
IInkeysState : public IUnknown
{
	virtual HRESULT STDMETHODCALLTYPE GetScene(InkeysSceneState* value) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetTool(InkeysToolState* value) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetPresentation(InkeysPresentationState* value) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetBar(InkeysBarState* value) = 0;
	// 界面语言用 IInkeysHostInfo::GetLanguage 读取，变化时以 INKEYS_STATE_APPEARANCE 通知。
	virtual HRESULT STDMETHODCALLTYPE GetAppearance(InkeysAppearanceState* value) = 0;

	// 订阅变化，categories 是 INKEYS_STATE_* 的组合。每个插件只有一个接收对象，再次调用即替换；
	// 传空指针或 0 取消订阅。订阅之前的变化不补发，所以应先订阅、再读取初值。
	virtual HRESULT STDMETHODCALLTYPE Subscribe(uint32_t categories, IInkeysStateSink* sink) = 0;
};

// ---------------------------------------------------------------------------
// 状态指示器（inkeys.indicators v1）
// ---------------------------------------------------------------------------
// 显示在桌面主栏主按钮旁的小胶囊：出现时展开显示文字，几秒后收成小方块停靠，直到撤下。白板里不显示。
// 用户可以在设置的“状态指示器”里逐个关闭。

// 字符串只在调用期间有效。title 最多 64 个字符，超出部分截断。
struct InkeysIndicatorDesc
{
	uint32_t size;          // 调用方填 sizeof(InkeysIndicatorDesc)
	uint32_t icon;          // INKEYS_INDICATOR_ICON_*
	const wchar_t* localId; // 本地 ID：1–64 个字符，只含字母、数字、'-'、'_'。用户的开关按它保存
	const wchar_t* title;   // 设置里显示的名称，必填
};

// 已注册的指示器。可从任意线程调用。
struct __declspec(uuid("7001D0D5-82DC-488E-9AC5-BD452EACABEB")) __declspec(novtable)
IInkeysIndicator : public IUnknown
{
	// 显示，或更新正在显示的文字与颜色。text 必填，最多 64 个字符；color 是强调色 0xRRGGBB，宿主会按深浅色调整明度。
	// 用户关闭了这个指示器（或整个功能）时返回 S_FALSE：内容已记下，用户重新打开后显示。
	// 所有插件同时显示的指示器最多 16 个（已 Show 而没有 Hide 的都算，包括被用户关闭的），超过时返回 HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)。
	virtual HRESULT STDMETHODCALLTYPE Show(const wchar_t* text, uint32_t color) = 0;

	// 主按钮上的进度环，progress 为 0 到 1；负数表示不显示进度。没有在显示时返回 ERROR_INVALID_STATE。
	// 同一轮进度只增不减；要从头开始，先传负数。到 1 后显示片刻再消失。
	virtual HRESULT STDMETHODCALLTYPE SetProgress(double progress) = 0;

	// 撤下。没有显示时返回 S_FALSE。
	virtual HRESULT STDMETHODCALLTYPE Hide() = 0;

	// 用户是否允许它显示（功能总开关与这一项都打开）。
	virtual HRESULT STDMETHODCALLTYPE GetAllowed(BOOL* allowed) = 0;

	// 注销并撤下。最后一次 Release 等同于调用它。用户的开关会保留。
	virtual HRESULT STDMETHODCALLTYPE Remove() = 0;
};

struct __declspec(uuid("7FCC6C39-2C98-419E-9E3B-9EF879E12FD3")) __declspec(novtable)
IInkeysIndicators : public IUnknown
{
	// 注册一个指示器，不会立刻显示。每个插件最多 4 个，超过时返回 HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)；
	// 本地 ID 已注册时返回 HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)。
	virtual HRESULT STDMETHODCALLTYPE Register(const InkeysIndicatorDesc* desc, IInkeysIndicator** indicator) = 0;
};

// ---------------------------------------------------------------------------
// 插件 DLL 的两个导出函数
// ---------------------------------------------------------------------------
// 导出名固定，调用约定为 __cdecl（这样三种架构下导出名都不带修饰）。
// SDK 的 INKEYS_PLUGIN_ENTRY 宏会生成它们，一般不需要手写。
#define INKEYS_PLUGIN_EXPORT_GET_ABI_VERSION "InkeysPluginGetAbiVersion"
#define INKEYS_PLUGIN_EXPORT_CREATE          "InkeysPluginCreate"

// 返回插件构建时所用的接口版本。宿主在创建插件对象之前先调用它，不兼容则不再继续。
typedef void(__cdecl* InkeysPluginGetAbiVersionFn)(InkeysPluginAbiVersion* version);

// 创建插件对象。host 在插件对象存活期间有效，插件要留用须自行 AddRef。
// 成功时 *plugin 是已 AddRef 的插件对象。此函数里不要做耗时工作，也不要创建线程；
// 真正的初始化放到 OnStage(INKEYS_STAGE_STARTUP)。
typedef HRESULT(__cdecl* InkeysPluginCreateFn)(IInkeysHost* host, IInkeysPlugin** plugin);
