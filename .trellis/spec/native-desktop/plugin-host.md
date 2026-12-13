# 插件宿主（第三方插件的加载、生命周期与故障守卫）

## 1. Scope / Trigger

修改以下任何一处时适用：`Inkeys/Inkeys/Plugin/` 下的模块、SDK 仓库里的接口头文件、`main.json` 的 `PlugIn.ThirdParty` 组、启动序列里的插件初始化、崩溃处理器里的插件归因、设置“插件”页的“第三方插件”一节。

源任务：`.trellis/tasks/12-12-plugin-framework`（方向与裁定记录）与 `.trellis/tasks/12-12-plugin-a-skeleton`（第 1 步）。

本文只覆盖第 1 步已经落地的部分。主栏组件、声明式设置项、策略开关、IPC、托管插件尚未实现，见第 7 节。

## 2. Signatures

| 模块 / 文件 | 职责 | 依赖宿主全局状态 |
| --- | --- | --- |
| SDK `include/inkeys/plugin/abi.h` | 宿主与插件之间唯一的二进制约定。宿主经 `Inkeys/additional/InkeysPluginSDK/` 引用（现为本机目录联接，远程仓库建好后换成子模块） | — |
| `Inkeys.Plugin.Manifest` | `ParseManifest`、`ParseVersion`、`IsValidPluginId`、`IsSafeRelativePath`、`CheckAbi`、`ResolveLoadOrder` | 否 |
| `Inkeys.Plugin.Catalog` | `ScanPlugins`、`InspectPluginDirectory`、`PlanLoad`、`ApplyStagedUpdate`、`ReadPeArchitecture` | 否 |
| `Inkeys.Plugin.Guard` | `EvaluateGuard`、`ApplyAutoDisable`、`ClearDisableRecord`、`Encode/DecodeDisableRecord` | 否 |
| `Inkeys.Plugin.Runtime` | `StartRuntime`、`NotifyReady`、`ShutdownRuntime`、`RuntimeSnapshot`、`TakePreviousSession`、`RecordFaultFromCrash`、`RunRuntimeSelfTest` | 否（宿主能力经 `RuntimeOptions` 的函数指针注入） |
| `Inkeys.Plugin.Host` | `Initialize`、`NotifyReady`、`Shutdown`、`Snapshot`、`RequestRescan`、`SetModuleEnabled`、`SetPluginEnabled`、`ReadCommandLine` | 是（配置、日志、多语言、`pluginPath`、`editionDate`） |
| `Setting.Plugins.h/.cpp` | 设置页“第三方插件”一节与详情子页 | 只经 `Inkeys.Plugin.Host` |

前三个模块是纯逻辑，登记在无界面测试工程里；`Runtime` 与 `Host` 只进主工程。

## 3. Contracts

### 3.1 二进制接口

- 接口都派生自 `IUnknown`，`__stdcall`，返回 `HRESULT`；字符串 UTF-16；需要返回字符串时用 `IInkeysString`。
- **已发布的接口不得修改**（方法顺序、签名、IID 都不能动）。新能力以新的服务名或新的服务版本加入；插件经 `IInkeysHost::QueryService(名称, 版本, IID)` 取服务，取不到即该能力不存在。
- 接口版本在 `abi.h` 的 `INKEYS_PLUGIN_ABI_*`。兼容判断（`CheckAbi`）：主版本必须相等；插件次版本不得高于宿主；修订号不参与。**主版本为 0 期间次版本也必须完全相等**——改动 `abi.h` 的任何已有内容都要提升次版本。
- 宿主实现的服务对象随插件实例存活到进程结束。宿主服务的每个入口都要先校验指针参数，并且**不得在持有宿主锁的情况下调用插件的代码**（包括插件对象的 `AddRef` / `Release`）。
- 往队列里放插件的回调对象之前必须先 `AddRef`：一旦入队，工作线程随时可能执行并释放它。

### 3.2 清单与目录

- 清单文件名 `plugin.json`，UTF-8，上限 1 MiB。必填：`manifestVersion`（当前只认 1）、`id`、`name`、`version`、`sdk`、`entry`。未知字段忽略；`manifestVersion` 高于宿主认识的版本则不加载。
- 版本号一律 `x.y.z`。`minHostVersion` 与宿主版本串的数字部分比较。
- 插件 ID：点分、至少两段、每段只含字母数字与 `-` `_`，不得以 `Inkeys.` 开头（不区分大小写），首段不得是 Windows 保留设备名。与主栏扩展按钮 ID 规则一致。
- 目录：`<程序目录>\Inkeys\Plugin\<插件ID>\`，目录名必须等于清单里的 ID（按不区分大小写比较，采用清单里的写法）。目录名不是合法插件 ID 的子目录直接跳过——现有内置功能的 `DesktopDrawpadBlocker` 目录就属于这一类。
- 目录内的约定：`Data\` 是用户数据，宿主保证它存在，更新时不碰；`.staged\` 是新版本暂存，宿主在加载该插件之前整体覆盖进插件目录（`Data\` 除外），要求其中有一份 ID 相同的合法清单，否则原样保留。
- 清单里的相对路径必须通过 `IsSafeRelativePath`（不含盘符、根、`..`、备用数据流）。清单是 UTF-8，拼成路径时要显式按 UTF-8 转换，不能直接用窄字符串构造 `std::filesystem::path`。
- 原生入口在加载前先读 PE 头的机器类型，不匹配直接判“架构不支持”，不调用 `LoadLibrary`。
- 清单里的文字（名称、说明、作者、网址、能力）是不可信输入：进界面前截断；网址只有 `http://`、`https://` 才交给系统打开。

### 3.3 启用规则与配置

`main.json` 的 `PlugIn.ThirdParty`，全部 `NoUpload`：

| 字段 | 类型 / 默认 | 规则 |
| --- | --- | --- |
| `Enable` | bool / false | 插件模块总开关。关闭时启动路径上不扫描、不加载 |
| `Enabled` | 字符串序列 / 空 | 已启用的插件 ID。不在其中的插件一律视为关闭，包括整合包预置的目录 |
| `AutoDisabled` | 字符串序列 / 空 | 自动禁用记录，每项 `ID\|原因编号\|详情`。原因编号只能追加 |

- 启停只改配置，下次启动生效。
- 自动禁用 = 从 `Enabled` 移除并写入 `AutoDisabled`，**立即 `config.Write()`**；用户手动重新启用时清掉对应记录。自动禁用不删除任何文件。
- 以开发方式加载的插件不走启用列表，也不会被自动禁用。

### 3.4 生命周期与线程

| 时机 | 接入位置 | 行为 |
| --- | --- | --- |
| 启动 | `IdtMain.cpp` “插件初始化”块，多语言加载之后 | `Host::Initialize`：先处理上次会话记录，再（总开关开时）应用暂存、扫描、按依赖顺序加载并执行启动回调 |
| 就绪 | 主循环里启动门禁完成、看门狗启动之前 | `Host::NotifyReady`：只投递，不等待 |
| 退出 | 主线程收尾序列开头 | `Host::Shutdown`：限时等待（总计 3 秒，远小于 15 秒外部监督） |

- 每个已加载的插件一条专属工作线程。**宿主主动调用插件的代码（`LoadLibrary` 触发的 `DllMain`、入口函数、阶段回调、任务与定时器回调、回调对象用完后的 `Release`）都在这条线程上执行**。宿主自己的线程不调用插件代码。唯一的例外是插件调用 `Post` / `SetTimer` 时宿主对回调对象的 `AddRef`（以及受理失败时的 `Release`），它发生在插件自己的调用线程上。
- 宿主不在自己的线程上无限期等待插件：加载与启动回调最多等 5 秒，超时只记日志、继续启动；退出等待有上限，超时的线程直接放弃。
- **启动超时的插件仍可能稍后加载完成**。它加载完成时若宿主已发过就绪，就自己补排就绪回调；若宿主已开始退出，就自己补排退出回调（宿主不等它）。就绪与退出回调各只排一次。启动超时不触发自动禁用。
- 阶段回调（启动、就绪）返回失败的 `HRESULT`：标为出错，停止向它派发后续回调，不自动禁用。
- 退出等待结束后（`closed` 标志），宿主服务的入口一律返回 `E_ABORT`，被放弃的插件线程不再进入宿主的日志、配置等设施。
- 已加载的插件 DLL 永不卸载。运行时的全局状态故意不析构（退出时可能仍有被放弃的插件线程在运行）。
- 总开关关闭、安全模式、崩溃重启且无归因、`isolatedStartupFailure` 时不加载任何插件。

### 3.5 故障守卫

- **运行期隔离**：调用插件代码的唯一入口是 `Runtime` 里的 `Guarded` → `InvokeGuarded`（`__try/__except`）。接住之后：
  - 出错地址在宿主 exe 模块里：不拦，照常走宿主的崩溃流程（此时宿主可能持有自己的锁）。C++ 异常的抛出点总在系统库里，一律视为插件抛出的。
  - 其余（出错地址在插件 DLL、它依赖的 DLL 或系统库里）：隔离该插件。把系统库也算进来是有意的取舍——插件把坏指针传给运行库函数是最常见的出错方式，出错点就在系统库里；代价是极少数情况下系统库出错时正持有内部的锁，宿主之后可能卡住。
  - 隔离的做法——清空它的队列与定时器，状态置 `Quarantined`，写一条日志，立即自动禁用（开发加载的除外）。此后不再调用它的任何代码，包括 `Release`。宿主继续运行，不重启、不弹窗。
- 带 `__try` 的函数里不能有需要析构的局部对象；调用点的参数都装在只含指针与标量的结构体里，thunk 里不做任何可能抛出宿主异常的事（不分配内存）。
- **会话记录** `Inkeys\Plugin\.session-<进程号>`：内存映射文件，固定布局，只能追加字段。每次调用插件代码之前置位、之后清除；宿主正常走完退出流程时置 `cleanExit`。进程无论怎样结束（包括不经过崩溃处理器的快速失败），下次启动都能读到当时正在执行哪个插件的代码。
  - 每个进程一个文件，独占打开并持有到进程结束。文件名带进程号是因为重启时新旧进程会短暂并存、多开时多个实例同时运行。
  - 启动时（`TakePreviousSession`）枚举全部 `.session*` 文件：能独占打开的就是已结束进程留下的，读出、删除并合并结果；打不开的属于仍在运行的进程，原样跳过。
  - 没有要加载的插件时不建立会话记录。建立失败时写一条警告日志，插件照常运行。
  - `isolatedStartupFailure`（内部的启动失败隔离子进程）不消费会话记录。
- **崩溃归因**：`CrashHandler::UnhandledExceptionHandler` 在其余处理之前调用 `RecordFaultFromCrash`。它只读原子量与定长数组、只写映射内存，不分配、不加锁、不做文件操作。能归因则写下插件槽位；不能则记下“宿主自己的崩溃”，避免把恰好在执行回调的插件误判为责任方。归因依据有三条：出错线程是插件的工作线程；出错地址在插件 DLL 内；C++ 异常的抛出信息（异常记录的第三个参数）在插件 DLL 内——最后一条用来归因插件自建线程里未捕获的 C++ 异常。工作线程结束时要把归因表里的线程号清零，线程号会被系统复用。
- **下次启动的判定**（`EvaluateGuard`）：崩溃处理器归因到的插件、异常结束时正在执行回调的插件都被自动禁用；带安全模式参数、或崩溃重启却找不到责任插件时，本次整体不加载。
- 快速失败（`__fastfail`、`abort`）由系统直接结束进程，宿主的崩溃处理器不会运行，因此不会自动重启；下次启动时该插件靠会话记录被自动禁用。

### 3.6 命令行参数

| 参数 | 含义 |
| --- | --- |
| `--plugin-dev-dir <目录>` | 开发加载：本次运行从该目录加载一个插件。要求总开关已开；不要求在启用列表里；不自动禁用；调试器附加时不施加启动与退出时限；日志同时送到调试器 |
| `--plugin-safe-mode` | 本次运行不加载任何插件 |
| `--plugin-host-test <目录>` | 产品自检，在自检分支里早退，必须是第一个参数且恰好带一个值。它不看总开关，所以与其他内部入口一样只在 `INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` 开启的构建里可用，其余构建直接返回 2 |

- 这些参数用 `CommandLineToArgvW` 解析，不走按 `*` 分段的旧解析。
- 总开关关闭时带 `--plugin-dev-dir` 启动：不加载，并同时写一条警告日志与一行调试器输出，否则开发者按 F5 后看不到任何原因。
- 开发目录与清单里的入口路径在交给 `LoadLibraryExW` 之前都转成绝对路径并统一用反斜杠（`LOAD_WITH_ALTERED_SEARCH_PATH` 的要求）。
- 带开发加载或安全模式参数启动时，**本次不做超级置顶重启**：重启只把按 `*` 分段的参数带给最终进程，这两个参数会丢，调试器也跟不到被重新拉起的进程。

### 3.7 设置页

- “第三方插件”一节画在“插件”概览页现有三张内置卡片之后；现有卡片不动。
- 总开关关闭时，启用入口是风险说明上的确认按钮；开启后才显示开关行。风险说明必须包含：权限与 Inkeys 相同、启用超级置顶时一并获得相应权限、出错可能导致 Inkeys 崩溃。
- 列表数据来自 `Host::Snapshot()`（只拷贝一个 `shared_ptr`）。**渲染线程不读盘**：进入页面时调用 `Host::RequestRescan()`，扫描在一次性的后台线程上做。
- 配置改动走 `Host::SetModuleEnabled` / `SetPluginEnabled`（只改内存）加 `QueueConfigWrite()`。启用列表的“读出、修改、写回”在设置线程与插件线程（自动禁用）上都会发生，两处都必须在 `hostMutex` 下进行；写盘在锁外。
- 打开目录与网址经设置页已有的 `QueueShellExecute` 后台队列，渲染线程不直接调用 `ShellExecute`。网址只接受 `http` / `https` 且不含空白、引号与控制字符；过长的网址不显示，不做截断。
- 每个插件的启用开关在它的详情子页里；列表行只显示状态并可点进详情。改动后沿用其他设置项的“下次启动时生效”提示，不另设重启按钮。
- 详情子页共用一个子页编号 `tabThirdParty`，具体插件由 `settingThirdPartyPlugin` 指定；插件已不在列表里时回到概览页。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 清单读不出、非法、ID 与目录名不一致 | 不加载，插件页显示原因（非法时带出错字段） |
| `minHostVersion` 高于宿主 | 不加载，显示所需版本 |
| 清单没有当前架构的入口，或 DLL 机器类型不符 | 不加载，不调用 `LoadLibrary` |
| 清单声明的 `sdk` 或 DLL 报告的接口版本不兼容 | 不加载；DLL 已加载的情况下不调用入口函数 |
| 托管入口（`dotnet`） | 显示“此版本不支持” |
| 必选依赖缺失、未启用、版本过低或成环 | 该插件与依赖它的插件都不加载；可选依赖只影响顺序 |
| 启动或就绪回调返回失败 | 标为出错，停止向它派发后续回调，不自动禁用 |
| 加载与启动回调超过 5 秒 | 记日志，宿主继续启动；该插件稍后加载完成时自己补排就绪（或退出）回调 |
| `.staged` 里出现符号链接或目录联接 | 整体拒绝，原样保留 |
| 暂存更新中途失败 | 保留 `.staged`（清单最后才移走），下次启动接着做 |
| 回调里出错，出错点不在宿主模块内 | 隔离并立即自动禁用，宿主继续运行 |
| 回调里出错，出错点在宿主模块内 | 不拦，走宿主崩溃流程；崩溃处理器按出错线程归因 |
| 退出回调卡住 | 3 秒后放弃该线程，宿主照常退出 |
| 改了 `abi.h` 的已有内容 | 提升 `INKEYS_PLUGIN_ABI_MINOR`（主版本为 0 期间），并同步 SDK 的清单示例与文档 |
| 改了会话记录的布局 | 只追加字段；必须改动已有字段时提升 `SessionVersion`（旧文件会被当作损坏而忽略） |

## 5. Good / Base / Bad Cases

- Good：新增宿主能力时加一个新的服务名（如 `inkeys.bar`）和新的接口，`QueryService` 里加一个分支；旧插件不受影响。
- Base：只改宿主内部实现、不动 `abi.h`——不需要提升接口版本。
- Bad：给已有接口追加一个虚函数、调整方法顺序、改结构体已有字段——旧插件的虚表与布局全部错位，结果是内存破坏而不是可捕获的错误。
- Bad：在宿主服务里持锁调用 `callback->AddRef()`——插件的 `AddRef` 可能回调宿主服务，造成死锁。
- Bad：在设置页的渲染回调里直接 `ScanPlugins`——渲染线程读盘。

## 6. Tests Required

- 无界面：`InkeysHeadlessTests.exe --plugin-only`（清单、版本、ID、依赖顺序、目录表、暂存更新、故障守卫判定）。**先构建再跑**：不认识这个开关的旧测试程序会跑起整套默认用例。
- 产品自检：`Inkeys.exe --plugin-host-test <示例插件的布局目录>`，示例在 SDK 仓库 `samples\cpp\Hello`，布局目录是 `out\Debug\example.hello`。输出用 `& exe … | Out-File` 或重定向取得。
- 手工：故障隔离（数据目录里放 `fault-crash.flag`）、快速失败（`fault-failfast.flag`）、退出卡住（`fault-shutdown-hang.flag`）、启动回调抛异常（`fault-startup-throw.flag`）。
- 改动新文案后：`pwsh -ExecutionPolicy Bypass -File Scripts/i18n.ps1 sync` 与 `check`，20 个语言。

## 7. 预留（未实现）

- 阶段编号 0 保留给早期阶段（超级置顶之前）；清单 `entry.type` 的 `dotnet` 与 `none`；清单的 `capabilities`（只展示）与 `contributes`（只校验是对象）。
- `DisableReason::StartupFailed` 的编号已占用但当前不会产生。
- 能力名、功能点名、动作名共用点分命名：`inkeys.` 开头的归宿主定义，插件自定义的以插件 ID 开头。
- 第 2 步（主栏组件、声明式设置项、策略开关、IPC）与第 3 步（托管插件）都只能通过新增服务加入，不得修改第 1 步已有的接口。
