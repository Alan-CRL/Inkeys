# 插件宿主（第三方插件的加载、生命周期与故障守卫）

## 1. Scope / Trigger

修改以下任何一处时适用：`Inkeys/Inkeys/Plugin/` 下的模块（含 `Builtin/` 下的内置插件）、托管插件的引导程序集 `Inkeys/PluginBootstrap/`、`Inkeys/additional/nethost/`、SDK 仓库里的接口头文件、`main.json` 的 `PlugIn.ThirdParty` 组、启动序列里的插件初始化、崩溃处理器里的插件归因、设置“插件”页的“内置插件”与“第三方插件”两节。

源任务：`.trellis/tasks/12-12-plugin-framework`（方向与裁定记录）与 `.trellis/tasks/12-12-plugin-a-skeleton`（第 1 步）。

本文覆盖第 1 步已经落地的部分，第 2 步的内置插件（3.8）与策略开关（3.9），以及第 3 步的托管插件（3.10，源任务 `.trellis/tasks/12-12-plugin-c-dotnet-sdk`）。主栏组件、声明式设置项两项服务的说明留到第 2 步收尾补齐；IPC 尚未实现，见第 7 节。

## 2. Signatures

| 模块 / 文件 | 职责 | 依赖宿主全局状态 |
| --- | --- | --- |
| 主仓库 `Inkeys/Inkeys/Plugin/abi.h`、SDK `include/inkeys/plugin/abi.h` | 宿主与插件之间唯一的二进制约定。两仓暂时各保留一份，按 3.1 同步维护 | — |
| `Inkeys.Plugin.Manifest` | `ParseManifest`、`ParseVersion`、`IsValidPluginId`、`IsSafeRelativePath`、`CheckAbi`、`ResolveLoadOrder` | 否 |
| `Inkeys.Plugin.Catalog` | `ScanPlugins`、`InspectPluginDirectory`、`PlanLoad`、`ApplyStagedUpdate`、`MarkIncompleteUpdates`、`CheckContainedPath`、`ReadPeArchitecture` | 否 |
| `Inkeys.Plugin.Guard` | `EvaluateGuard`、`ApplyAutoDisable`、`ClearDisableRecord`、`Encode/DecodeDisableRecord` | 否 |
| `Inkeys.Plugin.Policy` | 策略中心 `PolicyCenter`（`GlobalPolicyCenter`）：`Deny`、`Revoke`、`RemovePlugin`、`Snapshot`、`IsDenied`、`DeniedBarButtons`、`AnnotationEntryDenied`、`Revision`、`SetChangeListener`；`IsKnownPolicyFeature` 与功能点常量 | 否 |
| `Inkeys.Plugin.UiCenter` | 界面状态中心 `UiCenter`（`GlobalUiCenter`）：快照的发布与比较、动作队列、执行者上下线；见 3.9.3 | 否 |
| `Inkeys.Plugin.Indicators` | 插件状态指示器登记表 `IndicatorCatalog`（`GlobalIndicators`）；见 3.9.4 | 否 |
| `Bar.PluginUi.cpp` | 界面一侧：列出按钮（`BarUISetClass::PluginElements`）、采样（`SamplePluginUi`） | 是 |
| `Inkeys.Plugin.Builtin` | 内置插件表 `BuiltinPlugins`、`FindBuiltinPlugin`、`ReadBuiltinManifest`、`ReadBuiltinFile`、`InspectBuiltinPlugins`；内置第三方插件表 `BundledPlugins`、`FindBundledPlugin`、`ReadBundledManifest`、`WriteBundledPackage`（读 exe 的 RCDATA 资源） | 否 |
| `Inkeys.Plugin.Managed` | `EnsureRuntime`、`RuntimeStarted`、`GetFunction`（按需启动 .NET 10、释放并初始化引导程序集、从托管程序集取入口函数） | 否（只读 exe 资源与插件根目录） |
| `Inkeys/PluginBootstrap/`（C#，`net10.0`） | 引导程序集 `Inkeys.PluginBootstrap.dll`：`Bootstrap.Initialize`（设置全进程未处理异常处理器并回调宿主） | — |
| `Inkeys.Plugin.LogFile` | `PluginLogFile`（建立、写入、状态、清理）、`PreparePluginLogDirectory` | 否 |
| `Inkeys.Plugin.Runtime` | `StartRuntime`、`NotifyReady`、`ShutdownRuntime`、`RuntimeSnapshot`、`TakePreviousSession`、`RecordFaultFromCrash`、`RunRuntimeSelfTest` | 否（宿主能力经 `RuntimeOptions` 的函数指针注入） |
| `Inkeys.Plugin.Host` | `Initialize`、`NotifyReady`、`Shutdown`、`Snapshot`、`RequestRescan`、`SetModuleEnabled`、`SetPluginEnabled`、`ReadCommandLine` | 是（配置、日志、多语言、`pluginPath`、`editionDate`） |
| `Setting.Plugins.h/.cpp` | 设置页“第三方插件”一节与详情子页 | 只经 `Inkeys.Plugin.Host` |

前三个模块是纯逻辑，登记在无界面测试工程里；`Runtime`、`Host`、`Managed` 与 `Builtin`（引用内置插件的代码与资源）只进主工程。`Catalog` 的 `InspectManifestText`、`MarkBuiltinConflicts`、`PlanStartupLoad`，`BarCatalog` 的 `ParseBarIconData`，`Settings` 的 `SettingsStore::LoadFromText` 是内置插件用到的纯逻辑，在无界面测试里覆盖。`Policy` 同样是纯逻辑，登记在无界面测试工程里。

## 3. Contracts

### 3.1 二进制接口

- **头文件同步（3.1.0 起）**：宿主从 `Plugin/` 引用 `#include "abi.h"`，从 `Plugin/Builtin/` 引用 `#include "../abi.h"`。预编译插件由 RC 嵌入，宿主编译仍需 ABI 声明。不要依赖本机 `Inkeys/additional/InkeysPluginSDK/` 目录联接，否则干净检出会报 C1083。
- 任一仓库修改 `abi.h` 时，同步更新另一仓库，核对两份文件内容一致，并确认主仓库无需检出插件 SDK 即可构建。首次同步自 `InkeysPlugin/InkeysPlugin-SDK@f3b7ec9e733a4078b429962b0e59eabea7b05ca7`。待 SDK 成熟后再评估用 Git 子模块等方式统一来源。
- 接口都派生自 `IUnknown`，`__stdcall`，返回 `HRESULT`；字符串 UTF-16；需要返回字符串时用 `IInkeysString`。
- **已发布的接口不得修改**（方法顺序、签名、IID 都不能动）。新能力以新的服务名或新的服务版本加入；插件经 `IInkeysHost::QueryService(名称, 版本, IID)` 取服务，取不到即该能力不存在。
- 接口版本在 `abi.h` 的 `INKEYS_PLUGIN_ABI_*`。兼容判断（`CheckAbi`）：主版本必须相等；插件次版本不得高于宿主；修订号不参与。**主版本为 0 期间（0.y.z）`y` 相同就兼容，不论 `z` 谁高谁低**（用户 2027-01-02）：`z` 可以增加服务、服务版本，改进封装与文档；改动或删除 `abi.h` 的任何已有内容才提高 `y`（只改注释不算），此时插件须重新构建并重新安装。插件比宿主新时不拦截、不提示，由插件按服务查询降级。发版前用去掉注释的 `abi.h` 与上一个发布标签逐行比较，只应有新增和版本号变化。当前 0.2.1；0.2.0 对应 Inkeys 3.1.0 至 3.1.2。
- 版本结构 `InkeysPluginAbiVersion` 的布局永久冻结（12 字节，`size/major/minor/patch/reserved` 偏移 0/4/6/8/10），不按“带 size 的结构可追加字段”的规则扩展：新旧双方都要能读懂对方的版本号。`abi.h` 与宿主 `Plugin.Runtime.cpp` 各有一组 `static_assert` 钉住尺寸与偏移；需要更多握手信息时另加入口。
- 设置服务的 `Set*`：值一经接受就在内存里生效并返回 `S_OK`；写盘失败只写 Warn（不改返回值，避免 SDK 封装把它当成“值被拒绝”）。取值表脏着时，之后任何一次 `Set*`（包括同值）都会再试写盘。
- 宿主实现的服务对象随插件实例存活到进程结束。宿主服务的每个入口都要先校验指针参数，并且**不得在持有宿主锁的情况下调用插件的代码**（包括插件对象的 `AddRef` / `Release`）。
- 往队列里放插件的回调对象之前必须先 `AddRef`：一旦入队，工作线程随时可能执行并释放它。

### 3.2 清单与目录

- 清单文件名 `plugin.json`，UTF-8，上限 1 MiB。必填：`manifestVersion`（当前只认 1）、`id`、`name`、`version`、`sdk`、`entry`。未知字段忽略；`manifestVersion` 高于宿主认识的版本则不加载。
- 版本号一律 `x.y.z`。插件对宿主的版本要求只由 `sdk` 表示，不按 Inkeys 自身的版本号判断。旧清单里的 `minHostVersion` 自接口 0.2.1 起按未知字段忽略（任何取值都不影响加载）；不要再加回“最低 Inkeys 版本”，也不要为它提高 `manifestVersion`——旧宿主会因此拒绝新清单。
- 插件 ID：点分、至少两段、每段只含字母数字与 `-` `_`，不得以 `Inkeys.` 开头（不区分大小写），首段不得是 Windows 保留设备名。与主栏扩展按钮 ID 规则一致。
- 目录：`<程序目录>\Inkeys\Plugin\<插件ID>\`，目录名必须等于清单里的 ID（按不区分大小写比较，采用清单里的写法）。目录名不是合法插件 ID 的子目录直接跳过——现有内置功能的 `DesktopDrawpadBlocker` 目录就属于这一类。
- 目录内的约定：`Data\` 是用户数据，宿主保证它存在，更新时不碰；`.staged\` 是新版本暂存，宿主在加载该插件之前整体覆盖进插件目录（`Data\` 除外），要求其中有一份 ID 相同的合法清单，否则原样保留。
  - 覆盖可回滚（2026-12-14 复审修正，第二轮改为独占备份目录）：先检查全部目标，再逐个替换。首次改动之前在插件目录下新建一个本次独有的备份目录 `.staged-backup-<进程号>-<计数>`（`create_directory` 只在真的新建成功时才用；同名的东西已存在就换名，不碰它），被覆盖的旧文件按相对路径移进去，再把新文件移入；不删除任何预先存在的同名项。顶层以 `.staged` 开头（不区分大小写）或名为 `.update-incomplete` 的目标归宿主所有，出现即整批拒绝。暂存枚举不跳过任何东西：无权访问的子目录、迭代中途或最后一次前进时报错都整批拒绝。任一步失败就逐项回滚（新文件放回 `.staged`、旧文件放回原位、本次新建的目录删掉——要新建的各级目录在 `create_directories` 之前就记入回滚清单），回滚完成则删掉备份目录，结果 `Failed`，本次照常加载旧版本并写 Warn。回滚也失败时结果 `RollbackFailed`，写 Error，保留备份目录，并在插件目录写标记文件 `.update-incomplete`（内容为原因）；扫描与开发加载（都经 `InspectPluginDirectory`）见到它（不论类型）就标 `Blocker::UpdateIncomplete`、不加载，原因只取可打印 ASCII、最多 200 字节；下一次完整替换成功后删掉标记。标记写不出时只在本次运行里阻止（`MarkIncompleteUpdates`，后台重新扫描时同样标出）。全部成功后删掉备份目录与 `.staged`。回滚时删目录、成功后删备份、`.staged` 或标记失败都不影响结果判定，经 `ApplyStagedUpdate` 的 `warnings` 交给宿主各记一条 Warn。`Rejected` 与 `Failed` 在插件页详情里给一条信息级说明“上次更新没有应用”（`ViewItem::updateSkipped`，只在本次运行有效，不改变插件状态）。清单最后替换。进程在替换途中被结束不在回滚范围内。
- **文件操作不得越出插件目录**（2026-12-14 复审修正）：宿主对插件目录里文件的读写——`plugin.json`、入口 DLL、图标、设置声明、`Data\settings.json`、暂存更新的 `.staged` 根、其中各项与各目标路径——都先过 `CheckContainedPath(插件目录, 相对路径, 类型, 允许不存在)`：先按 `IsSafeRelativePath`（与清单路径同一规则，含 240 字节长度上限）校验整条相对路径的每一段，再在插件目录之下逐级 `symlink_status`，任何一级是符号链接或目录联接就拒绝；“允许不存在”时遇到第一个不存在的一级即放行，后面的段已在前一步验过。这样通过的路径规范化后一定在插件目录内。插件目录本身不查：开发加载（`--plugin-dev-dir`）允许它是联接；普通安装的插件目录本身是联接或符号链接时，扫描与暂存更新都直接跳过它。内置插件的磁盘基准目录（`Inkeys\Plugin\<内置ID>`）不经扫描，由 `LoadBuiltinSettings` 自己查：是重解析点时不读写其中的取值，按没有取值处理并写 Warn（取值表里这一项的取值文件留空，`Flush` 不写盘）。设置写盘的临时文件（`settings.json.tmp`）用 `CREATE_NEW` 独占新建，已存在时先删掉它本身（是链接时只删链接）再建，删不掉就放弃这次写盘。检查与打开之间不加句柄级锁定（并发替换路径的竞态不在威胁模型内）。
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
- **正常停止时释放交还的对象**（2026-12-14 复审修正）：退出回调返回、或阶段回调返回失败之后，宿主先停止受理（`acceptWork` 置假），再在同一工作线程上释放待释放队列（取消的定时器、注销的组件、被替换的设置接收对象）、尚未执行的回调与定时器的回调对象（只 `Release`，不调用），然后线程结束（`ReleasePendingAfterStop`）。出错隔离、退出超时被放弃的线程不做这一步（接口规则 9）。设置接收对象与插件没有注销的组件接收对象仍不释放。
- 退出等待结束后（`closed` 标志），宿主服务的入口一律返回 `E_ABORT`（含宿主信息的只读入口、`QueryService`、`GetAbiVersion`），被放弃的插件线程不再进入宿主的日志、配置等设施；工作线程也不再派发任何东西：启动超时的线程在 `closed` 之后才加载完时不再创建插件对象或执行启动回调，不补排就绪与退出，不进入工作循环；工作循环每次派发之前检查 `closed`。
- **停止通知的“认领”与“完成”分开**：`stopNotified` 只表示某一方已认领停止通知，撤销（`RevokeHostRegistrations`：设置订阅、主栏组件、设置项运行期状态、策略凭据）可能还在进行。撤销是幂等的；退出流程在主线程上对每个插件无条件再做一次撤销，`ShutdownRuntime` 返回时它们登记的东西一定已经撤掉。
- **退出时刻的已知限制**（2026-12-14 第二轮复审，不改代码）：`closed` 只在派发前与少数返回点检查，检查与实际调用插件代码之间没有同步。所以以下竞态仍然存在，但都只在宿主结束退出等待、进程即将结束的那一刻可达：工作线程读到 `closed == false` 后被挂起，宿主随即开始拆设施，它恢复后仍调用一次插件代码（`RunLoop`、`ReleasePendingAfterStop`）；加载线程在 `LoadLibrary` 期间被放弃，返回后仍先调用插件的 ABI 导出；工作线程撤掉登记后、发出变化通知前，主线程补撤看到空表直接返回，工作线程的通知随后才发出，只会多唤醒一次界面；策略登记先发布再检查是否已停止，关闭后的短暂发布由 `Deny` 自己撤回。唯一直接修掉的是一次性回调：`Invoke` 返回后若已 `closed`，不再 `Release`。
- 已加载的插件 DLL 永不卸载。运行时的全局状态故意不析构（退出时可能仍有被放弃的插件线程在运行）。
- 总开关关闭、安全模式、崩溃重启且无归因时不加载任何第三方插件；内置插件不受这些影响（见 3.8）。`isolatedStartupFailure` 时连内置插件也不加载。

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
| `--plugin-safe-mode` | 本次运行不加载任何第三方插件（内置插件照常运行） |
| `app.exe --tool plugin <目录>` | 人工工具，由场景测试程序 `app.exe` 提供，主程序不再带这个参数。它不看插件模块总开关 |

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
- 详情子页的版式（2026-12-13 夜）：需要注意的状态提示在最上面；插件介绍放在占满宽度的 Filled 卡片里（`Design::TextCard`，纯文本，以后支持 Markdown 时只换 `Setting.Plugins.cpp` 的 `DrawIntroduction`），没有介绍不画；下面是“插件设置 / 插件属性”两个页签，进入详情页或换了插件时回到“插件设置”。“插件设置”按声明画行，没有声明时显示“此插件没有设置项”；“插件属性”依次是状态、ID、版本、作者、网址、SDK、能力、插件目录、打开日志文件夹；启用开关在页签之前的控制块里。
- **页面版式（2026-12-14 改版，源任务 `.trellis/tasks/12-14-plugin-page-ui-refresh`）**：
  - 概览页先是“内置插件”块：三张内置卡片，之后是 `Plugins::DrawBuiltinRows`（内置插件与内置第三方插件，不受服务开关影响）。
  - 然后是“第三方插件”块（`DrawOverview`）。服务关闭时不列任何第三方条目，只有居中大图标（侧栏“插件”同款字形 `\ue74c`，以后可能换填充款）、居中的介绍卡片、等宽的风险警告块与居中的“启用第三方插件”按钮。服务开启时最上面是蓝色服务块（`ButtonGroupRow` 加信息块底色：“第三方插件服务”、支持的 SDK 版本即 `HostAbiVersion`、导入插件（禁用）/插件目录/禁用第三方插件），然后是分割线（`Design::Divider`，与组件页同款）和条目。“导入插件”保持置灰：当前阶段的插件只有内置插件与内置第三方插件，导入等 SDK 进入 1.0.0 后再做（用户 2026-12-14）。
  - **插件图标**（用户 2026-12-14）：清单 `icon`（`.svg` / `.png`）显示在插件行左侧的图标位（24 DIP），没写或读不出时用默认字形 `\ue74c`；内置插件的三张卡片仍用宿主自己的 PNG。宿主在扫描时读图标（启动序列与后台重扫，渲染线程不读盘）：目录条目经 `ReadBarIconFile`（与主栏组件图标同一套路径、大小、内容校验），按插件目录完整路径存进 `entryIcons`，开发加载的另存 `developerIcon`；未安装的内置第三方插件从资源经 `ReadBundledFile` + `ParseBarIconData` 取，存在 `BundledState::icon`；读不出时写 Warn（资源缺失写 Error）。`ViewItem::icon` 只拷贝 `shared_ptr`。设置页 `Setting.Plugins.cpp` 在渲染线程上经设置页共用的 `Setting.IconTextures` 按图标位的实际像素光栅化一次（SVG 用 lunasvg 按比例居中；PNG 用 stb_image 解码后做区域平均缩放），转直通 alpha 上传成 D3D11 纹理缓存；键是插件 ID（开发加载加前缀），图标数据、颜色或像素尺寸变了就重画，设备换了整体清空，`Setting.cpp` 每处设备重建/释放资源都调 `IconTextures::Reset()`。组件页的组件图标也用同一模块（见 settings-component-editor.md）。按原色显示，不随主题着色。
  - 本次运行里改过服务开关、某个插件的开关或做过安装类操作后，第三方块上方一直显示“重启后生效”，带“立即重启”（与侧栏“重启软件”相同，直接重启）。
  - 条目（`ToggleNavigationRow`）标题后是状态胶囊，说明两行：作者（英文逗号加空格分隔）、纯版本号；右侧是启用开关与箭头。
  - 状态胶囊（`DrawStatusChip`，与性能看板同画法）：灰为未安装、未启用；蓝为已启用待重启；绿为已加载；黄为已加载但自带版本更新；红为无法加载、加载失败、被自动禁用、运行中出错。
  - 详情页：页头是名称加胶囊加版本；有错误时紧接一个严重信息块和复制按钮；然后是控制块（启用开关 → 内置第三方插件的版本说明 → 安装按钮行），分割线、介绍卡片、分割线，最后是页签。“插件属性”里 ID、版本、作者、SDK、能力都带复制按钮。
  - 组件页每个有组件的插件一个页签，页签名是插件名称（`Plugins::DisplayNameOf`）。
- 清单的名称与说明按“完全相同的语言 → 同主语言 → 清单顶层”逐项回落（`LocalizedTextFor`，主语言判断 `PrimaryLanguage` 与设置声明共用）。

### 3.8 内置插件

源任务：`.trellis/tasks/12-12-plugin-b-components`（`design.md` 第 12 节）。**现在内置插件表为空**（2026-12-14）：首个内置插件 IslandCaller 已改为内置第三方插件（见 3.11）；机制保留，留给以后迁移进来的内置功能。表为空时 `BuiltinPlugins()` 直接返回空的 `std::span`（C++ 不允许零长度数组），“内置插件”一节不画。

- **装载方式**：源码在 `Inkeys/Inkeys/Plugin/Builtin/<名称>/`，与第三方插件一样只用 SDK 的 `plugin.hpp`，编进 `Inkeys.exe`。入口不写 `INKEYS_PLUGIN_ENTRY`（exe 不导出这两个名字），而是一个 `inkeys::plugin::CreatePlugin<类>` 的普通函数，声明在 `Builtin/BuiltinEntries.h`。`plugin.json`、设置声明与图标以 `RCDATA` 资源登记在 `Inkeys.rc`，工程与筛选器同步登记。内置插件表（`Plugin.Builtin.cpp`）每项是插件 ID、清单资源名、“清单里的相对路径 → 资源名”表、取 ABI 版本与创建两个函数指针。
- **清单**：与第三方插件同一套判定（`InspectManifestText`：解析、ID、声明的接口版本），`entry` 照常校验但不使用。插件类与宿主同在一个 exe，放在匿名命名空间里。
- **运行时**：`LoadRequest::builtin` 与 `entryPath` 二选一。内置项不调用 `LoadLibraryExW`，其余流程（ABI 握手、创建、启动、工作线程、出错隔离、退出时限、停止通知）不变。注册主栏组件时图标经 `ReadBuiltinFile` 从资源取，再走与文件相同的 `ParseBarIconData` 校验，不读磁盘。插件目录为 `Inkeys\Plugin\<ID>\`，启动时**不创建**；路径服务被调用、设置取值写盘时才建。
- **启动**：`Host::Initialize` 在总开关、启用列表、安全模式与崩溃后跳过之前就组装内置插件（`PlanStartupLoad`），排在第三方插件前面；只要有内置插件就启动运行时。总开关关闭时第三方插件仍然不扫描、不加载，行为不变。设置声明经 `LoadFromText` 从资源读入，取值仍存 `Data\settings.json`，先于第三方插件登记并固定。
- **不自动禁用**：内置插件没有启用开关。运行期出错（C++ 异常，SEH 见下一条）照常在本次会话内隔离、写日志，但不调用 `autoDisable`；下次启动时故障守卫的判定结果里剔除内置插件并写一条警告（剔除在判定之后：崩溃已归因到内置插件时，第三方插件本次照常加载）。
- **已接受的限制：内置插件的 SEH 异常会结束宿主**（用户 2026-12-14 裁定，不改代码）。内置插件的代码编在宿主模块内，第 3.5 节的过滤器按出错地址判断，不能把它与“宿主持锁时出错”区分开，所以它在回调里的访问冲突等 SEH 异常不拦、走宿主崩溃流程（与其他内置功能崩溃的后果相同），崩溃处理器按工作线程归因，下次启动照常加载（不自动禁用）。只有它抛出的 C++ 异常会在本次会话内被隔离。内置插件就是宿主自己的代码，按宿主代码的标准写。
- **同名**：`Inkeys\Plugin\` 下与内置插件同 ID（不区分大小写）的目录标为 `Blocker::BuiltinConflict`、不加载（启动规划与插件页扫描都标，开发加载同样拒绝）；它的 `Data\settings.json` 就是内置插件的取值文件，原先的设置延续。该目录已有别的阻止原因（例如接口版本不兼容）时保留原来的原因，不改标。**设置归内置插件**（2026-12-14 复审修正）：“ID 被内置插件占用”用 `FindBuiltinPlugin`（不区分大小写）单独判断，与 `blocker` 无关——这样的第三方或开发目录一律不登记设置（启动与后台扫描都不），视图里 `ViewItem::builtinIdTaken` 为真，详情页“插件设置”页签只显示一行“此目录与内置插件同名，设置请在内置插件中修改”，不画可编辑的设置项。只有 `Data` 而没有 `plugin.json` 的同 ID 目录是内置插件自己按需建的数据目录，扫描时直接不列出（`CatalogEntry::manifestMissing`）。
- **视图与设置页**：`ViewItem::builtin` 为真的条目总在视图最前（总开关关闭时也在）。插件页在三张内置卡片之后、第三方插件区之前画“内置插件”一节；第三方列表不列内置项。详情页的键：内置插件带 `builtin:` 前缀，与同 ID 的第三方目录区分；内置插件的详情页不显示启用开关与插件目录行。
- **自检**：`app.exe --tool plugin` 断言内置插件表为空。以后再加入内置插件时，恢复对它的加载、组件注册与退出断言（见本文件的 Git 历史）。

### 3.9 策略开关（`inkeys.policy` v1）

源任务：`.trellis/tasks/12-12-plugin-b-components`（`design.md` 第 5 节，阶段 4）。插件“禁用某个功能点”，宿主统一执行；原因只记日志，界面不显示（以后由消息气泡显示）。

- **功能点清单**（命名规则：小写、点分，`域.动作[:对象]`，与以后的动作名共用；未知功能点 `Deny` 返回 `HRESULT_FROM_WIN32(ERROR_NOT_FOUND)`）：

| 功能点 | 含义 |
| --- | --- |
| `bar.button:<组件ID>` | 某个主栏按钮。内置按钮（`Inkeys.Bar.*`）、内置组件（`Component.ShortcutButton.*`）、插件组件（`插件ID.本地ID`）都算；组件 ID 只查格式（字母数字与 `.` `-` `_`、点分、不以点开头或结尾、没有连续的点），不要求已注册。没有组件 ID 的按钮（主按钮、穿透、画布调试）不属于功能点 |
| `annotation.enter` | 进入批注。禁用期间顶层工具只能保持不变或退到选择、穿透，不能变成另一个批注工具（用户 2026-12-13 裁定）；清空不受限；不强制退出；**不作用于白板** |

- **策略中心**：功能点 → 若干条（插件、原因、凭据号），任一条有效即禁用。原因必填（只有空白也算空），截到 256 个 UTF-16 码元并把控制字符换成空格；每个插件同时最多 64 个凭据（`ERROR_NOT_ENOUGH_QUOTA`）。读法两种：界面线程取 `DeniedBarButtons()`（带锁取一个 `shared_ptr` 的不可变集合）；键盘线程与状态层（持状态锁时）只读原子标志 `AnnotationEntryDenied()`。修订号随每次增删递增。
- **凭据**：`IInkeysPolicyToken::Revoke` 重复调用返回 `S_FALSE`；最后一次 `Release` 等同 `Revoke`（接口规则 13）。插件停止后句柄方法返回 `ERROR_INVALID_STATE`，退出等待结束后 `E_ABORT`。
- **自动收回**：`Plugin.Host` 的 `PluginStopped`（以及自检的 `SelfTestStopped`）调用 `RemovePlugin`。`Deny` 与停止通知的互斥：在插件实例的锁**之外**登记（策略中心的变化通知会唤醒主栏，不能夹在实例锁里），登记后再在实例锁内看一次 `acceptWork` 与 `stopNotified`——停止通知先置标志、再取实例锁、最后收回，所以要么被一起收回，要么由 `Deny` 自己撤掉。
- **变化通知**：主栏线程初始化时登记、收尾时撤掉；处理函数 `NotifyPluginPolicyChanged` 只做唤醒（共享输入修订号 + 桌面主栏出帧）。桌面渲染帧与白板渲染图各自比较策略修订号，变化时整块重画；按钮状态由每帧的主栏投影按新的禁用集合改写。
- **拦截位置**：

| 功能点 | 位置 | 做法 |
| --- | --- | --- |
| `bar.button` 点击 | `BarUISetClass::DispatchButtonAction`（主栏与“更多”两处调用点共用） | 按钮 ID 在禁用集合里就不执行 |
| `bar.button` 清空 | `BarButtonSetClass::ExecuteClearClick`（清空按钮在主栏上不经过分发点） | 按 `Inkeys.Bar.Clean` 再查一次 |
| `bar.button` 外观 | `ApplyMainPresentationLocked` 写状态处（内置按钮的预设投影与插件组件的目录状态之后） | 叠加“被禁则 `WidgetState::Disable`”，禁用优先于选中；桌面、白板交互树、白板渲染图都经这里 |
| `annotation.enter` 状态层 | `IdtState.cpp` 的锁内小函数 `AnnotationEntryDeniedLocked(target)`：目标是批注类工具、与当前顶层工具不同、标志为真、当前工作区不是白板 → 拒绝，保持原状态 | 见下表 |
| `annotation.enter` 快捷键 | `Bar.KeyboardShortcuts.cppm` `Dispatch` 里进入批注的唯一调用点之前 | `IsAnnotationEntryDenied(IdtPen)`（无禁用时一次原子读）；不动路由 `modal` 位与开关掩码（会连退出一起停掉） |
| `annotation.enter` PPT 接管 | `IdtPlug-in.cpp` 自动接管条件里，`ExitPptSlideShowAnnotationTool` 之前 | 被禁则整段跳过，不先关掉 PowerPoint 自己的批注 |
| `annotation.enter` 外观 | `ApplyMainPresentationLocked`（白板实例除外） | 绘制、橡皮、几何三个按钮中不是当前顶层工具的显示禁用；当前工具的按钮保持选中、可点（开属性面板） |

状态层各写入点的处理（`AnnotationEntryDeniedLocked` 的调用点；新增顶层工具写入点时必须在这张表里归类）：

| 写入点 | 处理 |
| --- | --- |
| `ChangeStateModeToPen`、`ChangeStateModeToEraser`、`ChangeStateModeToShape` | 拦（同一工具放行） |
| `ChangeStateModeToPenTool`（笔型、激光） | 已在画笔时是改属性，放行；从别的批注工具切来拦 |
| `ChangeStateModeToPptAnnotation` | 拦（已在画笔时放行） |
| `ChangeStateModeForShortcutIfRevision(true, …)` 恢复上次批注工具 | 拦 |
| `ChangeStateModeToClickThroughImpl` 从穿透恢复、`ToggleFreezeFromButton` 在穿透时恢复 | 拦（定格整次不做） |
| `EnterCanvasDebugVisualLocked` 从选择或穿透借用批注工具身份 | 拦（不进入可视化） |
| `RestoreToolAfterShapeEditing` 回到入口的画笔或橡皮 | 拦，保持形状、入口记录保留；回到选择放行 |
| `ChangeStateModeToPenIfIdle`（只用于崩溃恢复后回到绘制） | 放行（按“工作区恢复”处理） |
| `RestoreWorkspaceStateModeLocked`（白板进出、放映场次变化、协调提交） | 放行（保持不变） |
| 进入选择、进入穿透、`SetSelectAndClickThroughMode`、`ApplyExitSelectionLocked` | 放行 |

- 当前工具的判定取顶层工具 `StateModeSelect` 本身：画布调试可视化借用的批注工具身份也算当前工具，与 Draw3 实际接收接触的工具一致。
- 已知取舍：“橡皮面板清空后回到画笔或形状”属于批注工具之间切换，被禁时清空照常执行、工具留在橡皮；三态互斥使被 `bar.button` 禁用的当前工具按钮只显示为禁用。
- 已知窗口（2026-12-14 复审确认，不改代码）：PPT 自动接管先查一次 `IsAnnotationEntryDenied`，随后才让 PowerPoint 退出原生批注（COM 调用），最后在状态锁内由 `ChangeStateModeToPptAnnotation` 再判一次。插件恰好在这几毫秒的 COM 调用期间 `Deny` 时，PowerPoint 已退出原生批注、Inkeys 又拒绝进入，用户需要自己重新选笔。PptCOM 没有“恢复原生批注工具”的接口（只有 `GetSlideShowAnnotationTool` 与 `ExitSlideShowAnnotationTool`），所以不做补偿；锁内的最终检查保留。同样的窗口在接管前状态修订号变化、放映场次变化时本来就存在。

### 3.9.1 窗口层级（`inkeys.windows` v1）

源任务：`.trellis/tasks/01-01-plugin2-a-windows`，实测依据在它的 `research/cross-thread-owner.md`。

- **分层**：登记表是 `Window/Window.External.h` 的 `ExternalWindowRegistry`（纯逻辑）；窗口服务经 `Window.ExternalHost.h` 的 `ExternalWindowHost` 持有它，负责探测与层级；运行时经 `RuntimeOptions::windows` 访问，不依赖 `Inkeys.Window`；接线在 `Host::WindowFunctions()`。
- **服务方法不等待任何窗口线程**：owner 在调用方线程当场改好，层级随后由窗口线程调整。新增方法也要遵守，否则会与“窗口线程正向调用方的窗口发消息”互相等死。
- **点位**：`bar`、`canvas` 的 owner 恒为当前主栏、画布，进出白板不变；`drawing` 跟随设置窗口的实际 owner，在 `SetSettingOwnedByDrawpad` 命令回报之前同步，不另写场景判断。
- **跨窗口层**（2027-01-02）：超级置顶（UIAccess）开启时，置顶窗口在更高的系统窗口层，系统拒绝跨层改挂并报 87。先照常直接改挂；失败就先解绑、换层、再挂，期间状态为 `SUSPENDED`。同类规则见设置窗口的 `SetSettingOwnedByDrawpad`。
  - 不得同步等待换层：插件停住时会拖住窗口线程。换层请求只由维护线程在登记表锁外提交；在插件自己的窗口线程上提交会变成同步调用并重入。
  - 平时每个窗口最多一个请求，读回确认之前不挂接、不排位、不删登记。不要从别处再发异步的置顶调整。
  - 超时没确认不等于不会执行：同一线程提交的请求按先后执行，要再提交一次正确的方向，不能清掉记录当作没发生。
  - 改挂失败时窗口不得留在旧目标上。失败满 1 秒与恢复时各写一条日志。
- **解除要恢复原状**：当场离开 Inkeys 的窗口，对外立即是 `ENDED`；置顶状态（双向）与原 owner 由维护线程恢复，登记保留到恢复完成（2 秒的时限从提交恢复请求之后算起），期间重新挂接沿用同一份登记。
- **服务停止分两步**：`Stop` 在窗口线程结束之前解除归属，`Finish` 在窗口线程结束之后恢复原状；中间可能有已经开始的排位落下。
- **排位结果要核对版本**：画布与绘制点位在绘制时归属相同，只比较 owner 分不出新旧。
- **插件停止后登记表拒绝它的挂接**（`DetachPlugin`），挡住已通过外层检查的调用；同一次运行里不会重新启动它。
- **拒绝工作线程上的窗口**：插件工作线程不处理窗口消息，挂上会拖住窗口线程。`CreatedOnPluginWorker` 检查全部插件的工作线程，返回 `ERROR_INVALID_THREAD_ID`。
- **停止与退出**：登记后再看一次停止标志，写法同 `PolicyService::Deny`。`RevokeHostRegistrations` 收回挂接与定格排除；`ShutdownRuntime` 在投递退出回调之前先解除全部挂接，启动超时后才加载完的插件也只在 `shutdownOpen` 置位之后才能补排退出回调，退出期间 `Attach` 返回 `ERROR_INVALID_STATE`。插件的窗口从不由宿主销毁。
- **定格排除**与挂接是两张互不相关的表，挂接不会自动登记；上限都是每插件 16 个，各自计算。
- **句柄复用**：登记时给窗口打标记（`Inkeys.ExternalWindow` 属性），之后每次操作都核对，避免误动系统重新分配给别人的句柄。
- **测试**：`platform/external-window*`（登记表、固定点位、“绘制”点位、生命周期与停住）、`app/plugin-windows`（运行时到窗口服务的完整链路）、`app.exe --tool plugin`（两份 Hello 示例的 `window-demo` 按钮）。隐藏桌面上的测试进程没有 UIAccess，跨层只能用登记表的模拟用例；真机用任务 `01-02-plugin2-window-layer-fixes` 的 `research/probe`，它复制测试目录、开关 `PlugIn.SuperTop.Enable` 后自动走完全部场景。隐藏桌面上的插件侧线程要先调用 `ImmDisableIME(0)`，否则系统加载输入法偶尔会永久卡住。

### 3.9.2 插件日志（`inkeys.log` v1、v2）

源任务：`.trellis/tasks/archive/2027-01/01-01-plugin2-a2-log`。

- **两条路分开**：插件经 `inkeys.log` 写的内容只进 `<插件目录>\Logs\`；运行时内部的 `Log()` 只写宿主自己产生的记录，进 Inkeys 主日志。不要把插件写的内容再送进 `options.log`。
- **何时建立文件**：只有 `Write`（等级通过时）与 v2 的 `Open`（不看等级）。取得服务、查询、清理都不建立文件或目录。SDK 封装在插件创建时就取得服务，所以“取得服务”不能当作“要写日志”。
- **由调用线程直接 `WriteFile`**，不经缓冲与写线程：崩溃时已写的行仍在文件里，慢磁盘只拖慢插件自己。宿主线程不得经这里写日志。持文件锁时不调用宿主日志，结果经 `PluginLogResult` 交出，由 `ReportLogFile` 在锁外记录。
- **停用是一次性的**：建立或写入失败、到达 32 MB 后，本次运行不再尝试，主日志各记一条。
- **命名与清理**与主日志共用 `Log/Log.Files.h`，改规则时两边一起变。沿用设置里的等级（立即生效）、保留天数与大小上限（每个插件分别计算，加载后在插件工作线程上清理一次，放在 `startupDone` 之后）。
- **文件不共享删除**：同一程序目录同时运行的另一个实例清理旧日志时，删不掉正在写的这一份。
- **目录安全**：建立与清理之前都经 `CheckContainedPath`；插件目录已不在时不重新建出来（内置插件除外，它的目录按需建立）。
- **回调失败由宿主记录**：投递任务、定时器、主栏点击、设置事件返回失败时，`ReportCallbackResult` 在主日志记一条，每个插件每分钟最多一条，不停用插件。新增由插件实现的回调时，也要把返回值交给它。
- **v2 的布局**：C++ 的 `IInkeysLog2` 派生自 `IInkeysLog`；C# 声明里把 v1 的方法直接列在最前，不用接口继承（源生成器会生成没有注释的公开成员，触发 CS1591）。
- **生命周期**：更新不动 `Logs\`；卸载时随插件删除，保留数据时也删。
- **测试**：`platform/plugin-log-*`、`platform/log-file-cleaning`（文件规则），`app/plugin-log-service`（运行时完整链路），`app.exe --tool plugin`（两份 Hello）。

### 3.9.3 界面按钮、主栏位置与状态通知（`inkeys.ui` v1、`inkeys.state` v1）

源任务：`.trellis/tasks/01-01-plugin2-b-ui`。按钮 ID 清单在 SDK 的 `README.md`，改动按钮时两边一起改。

- **分层**：`UiCenter` 只存快照与动作队列，不认识界面；界面一侧发布快照、取出动作；运行时只做参数检查、结果换算与回报。插件线程从不取界面的锁，界面线程从不等插件。
- **按需采样**：有插件真正取得这两项服务之一才 `Activate`；之前 `MarkDirty` 只有一次原子读。所以 SDK 封装用到时才取服务，不在插件启动时统一取。
- **谁采样**：桌面主栏的交互线程统一采样（场景、工具、放映、外观、两套主栏的按钮），由 `TickMainInteractionInput` 每轮调用。界面各处只需在状态变化后 `MarkDirty`；连续变化最快每 40 毫秒采一次，没有标记时每秒兜底核对一次。例外是白板翻页：它的状态归绘制线程，由 `WhiteboardControlsHost::RunPluginActions` 自己发布。
- **唯一判断**：能不能点只由 `PluginElements` 现算，插件读到的与执行前核对的是同一个函数。新增面板按钮时在那里列出，并在同一面板的 `ExecutePlugin`（绘制面板在 `PerformPluginAction`）里执行，不要另写一份可用条件。
- **执行者**：`UiActionOwner` 四个。桌面与白板主栏在交互会话的顶层循环执行（`RunPluginActions`，与快捷键同一处），`MainInteractionAwaitContext::idle` 表示停在顶层，只有这时动作才会叫醒协程。**停在顶层不等于没有手势**：图形、橡皮、撤回、指示器面板的手势逐条消息处理，按住期间协程也会回到顶层，所以 `PluginActionsPending` 还要求没有按着的接触（`BarPointerSessionActive`）。白板翻页在绘制线程执行，放在翻页状态更新之后，有任何一处按着（主栏或翻页）时不取，一轮只执行一个；上一次翻页没换完（`WhiteboardPageTurnPending`）时也不取，翻页请求只是一个标志，连置两次只翻一页。白板可能早已休眠，交互线程对每个白板实例第一次采样时叫醒绘制线程一次。移动主栏在桌面主栏的渲染帧首执行，一帧只放置一次。
- **等待**：手势进行中点击留在队列，满 2 秒以“忙”结束；到期由桌面主栏的交互线程统一处理，包括白板翻页的队列；`Take` 取出前也核对期限，因为消息泵先续接协程、后处理到期。移动主栏不等：提交时看 `BarDragging`，帧首再看一次拖动所有权。
- **动作与指针共用**：绘制面板的动作是 `ApplyPenTool`、`SelectLaserPen`、`TogglePenTypeMenu`、`ActivateThicknessAdjust`、`ToggleDrawColorPicker`，主按钮是 `ToggleMainFold`。改行为时改这些函数，不要在鼠标处理里另写。插件路径不触发按压外观、笔的震动，也不把焦点还给放映窗口。
- **如实回报**：开合类按钮受双击保护合并时返回“忙”。按钮的处理函数没有受理时调用 `RefuseClick`（清空与撤回送不进绘制队列、插件组件已注销、白板开关被双击保护合并等），`DispatchButtonAction` 的返回值不变，只有插件路径看 `ClickRefused`。执行函数返回假时再看一次按钮：已经不能点的报“不可用”，其余报“忙”。新增按钮处理函数时，不受理的分支都要调用它。
- **放映翻页的可用性**：画布恢复各阶段能按哪几个由 `ResolvePptRecoveryInteractive` 一处决定，界面灰显与插件查询共用；改灰显规则时只改它。
- **主栏位置**：`ApplyPluginPlacement` 与场景切换的写法相同（先定形态，再交给显示过渡或底栏放置），不写配置。它借用了场景动画的标志 `whiteboardDockAnimationActive`，所以另置 `pluginPlacementAnimation`：插件的移动还没播完就进入放映时，要把它的**目标**记为新的桌面位置，不能当成“返回动画未完成”而沿用旧位置。显示器切换、界面尺寸正要变化，或倍率还在过渡时返回“忙”。居中只在展开时存在。坐标限制在主栏所在的显示器内。
- **通知合并**：每个插件一组待通知位，已有一条没送达时只合并类别，所以每个插件最多排一条。替换订阅时清掉待通知位，新的接收对象收不到订阅之前的变化。返回值交给 `ReportCallbackResult`。
- **启动期间**：插件在启动回调里就可能点击或订阅，结果与通知用 `PostEventTo(..., whileStarting = true)` 排在启动回调之后，不能丢。
- **结果对象**：受理后记在 `Instance::uiResults`，回报时取走。正常停止时没回报的只释放、不调用；`OnResult` 返回后若宿主已结束退出等待或插件已被隔离，不再 `Release`。
- **主栏位置的有效性**：`UiSnapshot::barReady` 与 `ready` 分开，主栏第一次停稳之前 `GetBar` 返回 `S_FALSE`，停稳后必有一次 `INKEYS_STATE_BAR` 通知。
- **白板最小化**：此时已提交的工作区是桌面或放映，只能看 `committedMinimized`，不能再要求 `committed == Whiteboard`。
- **停止**：`RevokeHostRegistrations` 清掉订阅与排队中的动作（不回报结果），主栏位置保留。与提交交错由动作携带的 `revoked`（`Instance::actionsRevoked`）挡住：它与 `acceptWork = false` 同时置位（停止受理一律经 `StopAccepting`），不等停止通知；入队与取出都在动作锁内核对。执行者退出（`CloseOwner`）会等在途的唤醒结束，返回后唤醒函数引用的对象才可以销毁。
- **测试**：`platform/plugin-ui-*`（中心）、`app/plugin-ui-service`、`app/plugin-ui-lifetime`（运行时链路与启停边界）、`app/bar-bottom-dock-transition`（真实主栏上的逐个点击、按住时等待、三种点位、移动途中进入放映、同帧改尺寸）、`app/bar-eraser-offscreen`（放映恢复各阶段与白板菜单）。

### 3.9.4 状态指示器（`inkeys.indicators` v1）

- 登记表保存“谁注册了什么、要显示什么、用户关掉了哪些”；主栏的指示器模型只认键值，插件的一律是 `StatusIndicatorKind::Plugin`（常驻、不会被淘汰）。
- 用户逐个关闭由登记表撤下与补发，总开关由主栏模型自己隐藏；两处都会让 `Show` 返回 `S_FALSE`。
- 插件的启动回调早于主栏：接上显示（`SetDisplay`）时补发已经要求显示的。
- 配置 `Experimental.Inkeys3.UI3.StatusIndicator.DisabledPlugins` 只存用户关掉的完整 ID；插件卸载后保留，重新安装时沿用。
- 上限：每个插件 4 个，所有插件同时显示 16 个（主栏总共容纳 25 个）。
- **测试**：`platform/plugin-indicators`、`app/plugin-ui-service`。

### 3.10 托管插件（.NET 10）

源任务：`.trellis/tasks/12-12-plugin-c-dotnet-sdk`（`design.md` 第 1–4 节）。托管插件在宿主眼里与原生插件相同：入口函数交出 `IInkeysPlugin*`，之后全部经 `abi.h` 往来；运行时、服务、主栏、设置、策略都不区分。

- **清单与判定**：`entry` 为 `{ "type": "dotnet", "assembly": "bin/dotnet/<程序集>.dll" }`，`assembly` 必填、过 `IsSafeRelativePath`（否则 `InvalidEntry`，detail `entry.assembly`）。目录表的判定顺序：清单 → `HostEnvironment::managedSupported` 为假（宿主在 `GetWindowsVersion().majorVersion < 10` 时，即 Windows 7、8、8.1 与 Server 2012/2012 R2）判 `ManagedUnsupported`（“此插件需要 Windows 10 或更高版本”）→ 声明的接口版本 → 程序集经 `CheckContainedPath` 是插件目录内的普通文件（否则 `EntryMissing`），`entryPath` 为程序集的绝对路径。程序集是 AnyCPU，不读机器类型。运行时装没装在加载时才知道。
- **按需启动**：`LoadRequest::managed` 为真的插件，在它自己的工作线程上调用 `Managed::EnsureRuntime`。进程内只真正执行一次：第一个调用者在锁外独占执行启动（不受时限），成功或失败都缓存到进程结束、不重试；其余托管插件的工作线程在条件变量上等结果，最多等一个插件启动时限（5 秒；开发加载且调试器已附加时不限），超时只让本插件这次以 `RuntimeTimedOut` 失败，不缓存为全局结果（2026-12-14 复审修正：原先整个启动在锁内，后续线程无时限地等锁）。**没有要加载的托管插件时绝不调用 nethost / hostfxr**，进程里没有 `hostfxr.dll`、`coreclr.dll`（自检断言）。
- **启动步骤**：① 把 exe 资源 `PLUGIN_BOOTSTRAP_ASSEMBLY`、`PLUGIN_BOOTSTRAP_CONFIG` 释放到 `<插件根>\.runtime\<宿主版本串>\`（目录名只留字母数字与 `.-_`）：插件根目录本身是符号链接或目录联接时不释放（`BootstrapFailed`，detail `root-reparse`，日志写明原因，与内置插件基准目录的处理一致）；其下的路径先过 `CheckContainedPath`；内容相同不重写，否则写同目录临时文件（先删同名残留、`CREATE_NEW`）再 `MoveFileEx` 替换；替换失败时复查目标，内容已与资源相同（同版本的另一个进程刚抢先写好并固定）就照常固定并使用；成功后保留只读句柄（`FILE_SHARE_READ`）到进程结束。② `get_hostfxr_path(nullptr)`（nethost 静态库，查 `DOTNET_ROOT*`、注册表、默认位置；ARM64 上的 x64 进程是 `dotnet\x64`），失败即本架构没装 .NET。③ `LoadLibraryExW(hostfxr)`（永不释放），取四个导出。④ 按线程登记错误回调收集英文说明，`hostfxr_initialize_for_runtime_config(引导程序集的 runtimeconfig)`：`net10.0`、只要 `Microsoft.NETCore.App`、`rollForward: LatestPatch`（不滚到 11）；上下文无论成败都 `hostfxr_close`。⑤ 取 `hdt_load_assembly_and_get_function_pointer`。⑥ 调用引导程序集 `Bootstrap.Initialize(宿主故障回调)`。
- **失败原因映射**（`RunState`，插件页“加载失败”下的原因）：

| 情况 | `RunState` | code / detail | 插件页 |
| --- | --- | --- | --- |
| 本架构没装 .NET（`get_hostfxr_path` 失败），或缺 .NET 10（`0x80008096`） | `RuntimeMissing` | hostfxr 错误码 / 架构名 | “此插件需要 .NET 10 运行时……”，说明旁有“下载 .NET 10”按钮，经 `QueueShellExecute` 打开 `https://dotnet.microsoft.com/download/dotnet/10.0` |
| hostfxr 加载或导出失败、初始化的其他失败、取委托失败 | `RuntimeFailed` | 错误码 / `hostfxr`、`exports`、`initialize`、`delegate` 加错误码 | “.NET 10 运行时启动失败” |
| 引导程序集释放失败（含插件根目录是重解析点）、加载或 `Initialize` 失败 | `BootstrapFailed` | 错误码 / `root-reparse`、`extract`、`load`、`initialize` 加错误码 | “Inkeys 自带的 .NET 插件引导组件无法释放或启动” |
| 别的托管插件正在启动运行时，等结果超过启动时限 | `RuntimeTimedOut` | `WAIT_TIMEOUT` / `wait` | “.NET 10 运行时启动超时”（只是本插件这次失败，不缓存） |
| 插件程序集或入口类取不到 | `LoadFailed` | HRESULT / `assembly` | “系统无法加载插件的程序文件” |

  启动那一次（`StartResult::fresh`）写一条 Info 或 Error 日志（带 hostfxr 的说明）；每个受影响的插件各写一条 Error。这些失败都不自动禁用。
- **入口**：类型 `Inkeys.Plugin.Generated.PluginEntry, <程序集文件名去掉 .dll>`，方法 `GetAbiVersion`、`Create`，委托类型 `UNMANAGEDCALLERSONLY_METHOD`，签名与调用约定（cdecl）与 `abi.h` 的两个原生导出相同，直接转成 `InkeysPluginGetAbiVersionFn` / `InkeysPluginCreateFn`，之后 ABI 握手、创建、阶段、工作线程、隔离、退出时限、停止通知与原生插件完全相同。取入口要加载插件程序集（运行它的模块初始化代码），放在 `Guarded` 之内；运行时启动本身不算插件代码，不放在里面。每个插件程序集由运行时放进它自己的、不可卸载的加载上下文，按它的 `.deps.json` 解析依赖（插件各带一份 `Inkeys.Plugin.dll`）；插件自带的 `runtimeconfig.json` 宿主不用。
- **托管异常与故障**：
  - 回调里的托管异常由 SDK 的入口与源生成 CCW 折成 HRESULT，按现有规则处理（阶段回调失败 → 出错停派发；其余只记日志）。
  - 漏出 `[UnmanagedCallersOnly]` 的托管异常以 SEH `0xE0434352` 到达 `Guarded`，照常隔离并自动禁用；另写一条 Error 说明运行时此后可能不可靠（官方不保证接住之后运行时仍可用）。
  - **插件自建线程、线程池上会结束进程的未处理异常**：引导程序集用 .NET 10 的 `ExceptionHandling.SetUnhandledExceptionHandler`（全进程只能设一次，由宿主持有）接住。处理器先按堆栈归因（不执行插件代码），归因不到直接返回 false；归因到了才取异常说明（`Message` 可被插件重写，读取放在独立的 try 里，失败用“类型名 (message unavailable)”）。按异常各帧所属的非默认加载上下文里的程序集逐个回调宿主 `ReportManagedFault(程序集路径, 说明)`；宿主按托管插件主程序集路径（不区分大小写）认出插件后在**出错线程上**隔离它，返回 1，处理器返回 true，进程继续运行（出错的自建线程照常结束）。归因不到返回 0，进程按 .NET 默认行为结束（此时会话记录里若有正在回调的插件，下次启动照常归因）。回调不持有宿主锁，内部异常一律吞掉返回 0。
    - 只覆盖会让进程结束的未处理异常（自建线程、线程池工作项）。`Task` 里未被观察的异常保存在任务对象里，不触发这个处理器，也不隔离插件（默认也不结束进程）。
    - 归因是**基于堆栈的推断**：取第一个命中托管插件主程序集的加载上下文。插件 A 的线程调用插件 B 的代码、在 B 里抛出时，异常可能归给 B；没有线程归属信息可以消除这种歧义（2026-12-14 复审记录，不改代码）。
    - 隔离的顺序（2026-12-14 复审修正）：先置 `externalFault`；再在实例锁内一次完成停止受理、清空队列与定时器（不释放）、发布 `Quarantined`（code `0xE0434352`）——只动运行时自己的内存，宿主已关闭时也照做；唤醒工作线程；之后写日志、交给自动禁用（开发加载与内置除外，会写盘）、`NotifyStopped` 撤掉登记，这三步都可能等待，每一步之前各查一次 `closed`，关闭后只留内存标记并返回 1（退出流程本来就会在主线程上无条件撤销所有插件的登记）。
    - 与工作线程的互斥：`SetOutcome` 在实例锁内检查 `externalFault` 并发布状态，所以工作线程要么在隔离之前发布（随后被覆盖），要么看到标志放弃；`Create` 返回后恢复受理（`acceptWork = true`）也在实例锁内先查 `externalFault`，构造期间已被隔离就不调用启动回调。工作循环与 `ReleasePendingAfterStop` 见到它就退出。
  - **托管调用链上的原生访问冲突**（D2 实测，三种架构一致）：CoreCLR 当作致命错误（stderr `Fatal error. 0xC0000005`）直接结束进程，宿主的 `__try/__except` 与崩溃处理器都不运行。此时会话记录里该插件的 `inCallback` 仍为 1，下次启动由 `EvaluateGuard` 以 `CrashedDuringLoad` 自动禁用（与原生插件的快速失败同等）。2026-12-14 用自检验证：带 `fault-crash.flag` 的一次性进程以 `0xC0000005` 结束，下一次自检读到 `abnormal=1 disable=example.hello.csharp(reason 1)`。
  - 插件自建线程上的未处理异常不经过宿主的未处理异常过滤器；CoreCLR 启动后会替换顶层过滤器，但原生崩溃仍链回宿主的过滤器（调查实测）。
- **与 PptCOM 并存**：.NET Framework（CLR 4）与 CoreCLR 10 可同进程（微软文档允许，调查里实测先后调用互不影响）；不能同时调试两者。
- **构建**：引导程序集工程 `Inkeys/PluginBootstrap/Inkeys.PluginBootstrap.csproj`（`net10.0`、`EnableDynamicLoading`、`RollForward=LatestPatch`，输出固定在 `bin\`，`bin/`、`obj/` 已忽略）由 `Inkeys.vcxproj` 的 `BuildPluginBootstrap` 目标在 `ResourceCompile` 之前 `dotnet build -c Release`（有 Inputs/Outputs，未改动时跳过），产物由 `Inkeys.rc` 以 RCDATA 嵌入。**构建机需要 .NET SDK 10 或更高版本，`dotnet` 在 PATH 上**（本机 11.0.101）。nethost 静态库按平台链接 `Inkeys/additional/nethost/<arm64|x64|x86>/libnethost.lib`（`ItemDefinitionGroup` 追加，六个配置共用），定义 `NETHOST_USE_AS_STATIC`；来源与许可证见该目录的 `README.md`、`LICENSE.TXT`（MIT），`NOTICE` 已登记。
- **自检**：`app.exe --tool plugin <托管插件目录>` 跑与 C++ 版相同的断言，另断言运行时已启动（原生插件目录则断言没有 `hostfxr.dll`、`coreclr.dll`）。示例 `Data` 里有 `fault-thread-throw.flag` 时只做线程异常一项（按普通安装加载：隔离、交给自动禁用、组件撤掉、事件被拒）；有 `fault-crash.flag` 时进程应被运行时结束（没结束则 FAIL）。每次自检开头把上次留下的会话记录按 `EvaluateGuard` 判定并打印 `previous session: abnormal=… disable=…`，用于“崩溃后下次启动”的验证。

### 3.11 内置第三方插件

源任务：`.trellis/tasks/12-14-bundled-plugin-islandcaller`。宿主随身带一份插件的安装版，用户在插件页点“安装”后它就是一个普通的第三方插件。现在有两个：IslandCaller（`hickorytrail.islandcaller`，C++）与 SecRandom 闪抽（`sectl.secrandom`，C#，2026-12-14 加入）。

- **来源与打包**：源码只在外部仓库（`D:\Project\Inkeys\PlugIn\IslandCaller`、`D:\Project\Inkeys\PlugIn\SecRandom`）。Release 的打包产物（原生插件三种架构）（`out\Release\<ID>\`）原样复制到主仓库 `Inkeys/src/plugin/builtin/<ID>/` 并提交，主仓库构建不编译外部工程。`Inkeys.rc` 登记清单、设置声明、图标与**本架构**的 DLL：`Inkeys.vcxproj` 给 ResourceCompile 定义 `INKEYS_RC_PLATFORM_$(Platform)`，rc 按它选 `bin\x86|x64|arm64`，三者都没定义时 `#error`。内置第三方插件表（`Plugin.Builtin.cpp`）每项是插件 ID、清单资源名、“相对路径 → 资源名”表，原生 DLL 的相对路径按 `_M_ARM64` / `_M_X64` / 其他取与清单 `entry` 一致的那一项。托管插件的程序集是 AnyCPU，`bin\dotnet\` 下的文件（入口程序集、`deps.json`、`runtimeconfig.json`、`Inkeys.Plugin.dll` 与依赖程序集，不带 `pdb`）三种架构共用同一份资源，不进平台宏；Win7 上照常可以安装，装好后按 `ManagedUnsupported` 拦下。插件改动后要重新打包、复制、提交；外部仓库与主仓库的 `0.y` 必须一致；只有 `z` 变化时不必重新构建（0.2.1 时两个插件仍是 0.2.0 构建的 1.0.1）。
- **不自动释放**：启动时不写任何文件、不运行。运行的始终是本地版本，宿主不会用自带版本覆盖（插件可能经自身更新变得更新）。
- **属于内置插件，不受总开关影响**（用户 2026-12-14 裁定）：装好并启用后，第三方插件服务关闭时也加载；总开关关闭时 `Initialize` 只看内置第三方插件的目录（本次没有整体跳过时先应用它们的暂存更新），按启用列表规划。仍有自己的启用开关，仍受安全模式、崩溃后跳过与自动禁用约束；设置项照第三方插件处理。插件页里它们在“内置插件”块，不进第三方列表。
- **视图**：扫描时 `InspectBundled` 求出每项的自带清单判定、`.staged` 与卸载标记。`Inkeys\Plugin\<ID>\` 有 `plugin.json` 时它是普通第三方条目，另带 `bundled`、`bundledVersion`、`bundledComparison`（自带比本地新为正）、`pendingUpdate`、`pendingUninstall`、`packageBusy`；目录不存在或只有 `Data` 时（扫描结果里 `manifestMissing` 的同 ID 条目被去掉）补一个占位条目：`installed = false`、`ItemState::NotInstalled`、信息取自自带清单、不看自带清单的 blocker。启动时总会读一遍内置第三方插件的目录，所以占位条目不必等插件页扫描。
- **操作**：渲染线程上点击时先 `Host::BeginPackageOperation`（只改内存、标为进行中，已在进行则什么都不做），再经设置页业务队列 `SettingBusinessKind::PluginPackage` 在后台执行；三项操作都在结束时同步重扫并在发布视图的同一把锁里清掉进行中（扫描带序号，先开始的扫描不能覆盖后开始的）。
  - **安装**：`Inkeys\Plugin\<ID>\` 不存在则新建，必须是普通目录且没有 `plugin.json`；`WriteBundledPackage` 写进 `.staged\` 后立即 `ApplyStagedUpdate`（复用其校验、回滚，`Data\` 不动，所以内置时期或卸载时保留的设置沿用）；成功后在内存配置里启用它，设置页写盘。
  - **升级/降级**：本次运行中加载过（运行时里有它的非内置、非开发记录）时只写 `.staged\`，下次启动由正常的暂存更新流程合入；否则写完立即合入。旧的 `.staged\` 先删掉。合入被拒或已回滚时删掉这份暂存。
  - **卸载**：先弹 Inkeys 自己的 GDI+ 对话框（`MakeYesNoRequest` 加 `showCloseButton`、`dismissEnabled`，取消结果 `Dismissed`），问是否保留用户数据：“是”保留 `Data\`，“否”整个目录删除，× 取消（`CancelPackageOperation`）。文案在入队时以 `I18n::capture` 冻结。确认后先在内存配置里关掉它（即使删除失败也不会再加载），本次运行中加载过时写卸载标记 `.uninstall`（内容 `keep-data` / `remove-data`），否则立即删除并撤掉取值表里的登记。删除不跟随重解析点：插件目录本身必须是普通目录，其中的链接只删链接本身。
  - **复审修正（2026-12-14，Codex Sol）**：安装包先写进临时目录 `.staged-bundled`，写全后再改名为 `.staged`（中途退出不会留下会被合入的残包）；安装成功后再删掉残留的 `.uninstall`（这次安装取代它；安装失败时保留，原来的卸载请求不丢）；立即卸载删到一半失败时改写卸载标记，设置登记只在删成功后撤掉；卸载标记先删同名项再 `CREATE_NEW`，内容只有以 `remove-data` 开头才删数据，其余一律保留；重扫补删期间占住 `packageBusyIds`；“本次在用”也算同 ID 的开发加载实例；启动时卸载标记仍在的内置第三方插件目录不合入暂存，并在依赖规划之前从启用列表里拿掉（依赖它的插件按依赖缺失处理）；普通插件目录里的同名文件不理会。第二轮复审接受的遗留：删旧 `.staged` 删到一半（既有通用路径）、目录 ACL 禁止新建标记文件、`--plugin-dev-dir` 指向待卸载目录、开发图标只在启动时读、同 ID 开发与安装并存时详情页被开发版遮蔽。
  - **卸载标记**：`Host::Initialize` 在故障守卫之后、内置插件与暂存更新之前处理，**不看总开关**（只删文件）；读不出内容时按保留数据处理；删除失败写 Warn，标记留着。普通重启是提前交接（旧进程隐藏窗口后就拉起新进程），旧进程可能还没退出，托管程序集到进程结束才释放，这时删除会拒绝访问（2026-12-14 实机遇到）：所以每次插件页重扫（`RescanAndPublish`）先对本次运行中没加载过、没有操作在进行的插件再试一次，成功后撤掉取值表里的登记。
- **设置页**：占位条目的“插件设置”只显示“安装后可以修改设置”。详情页控制块里在启用开关之后是版本说明（自带版本、本地版本、运行的是本地版本），然后是一行操作按钮：未安装时“安装”；已安装时同一位置换成“卸载”，版本不同时再加“升级”或“降级”；已请求卸载时不再给操作，只显示“将在下次启动时卸载”；有 `.staged` 时显示“更新将在下次启动时生效”；进行中时按钮置灰并注明“正在处理”。启用开关只在已安装、未请求卸载时显示。卸载入口只给内置第三方插件（用户 2026-12-14 裁定）。
- **自检**：`app.exe --tool plugin` 对每个内置第三方插件，在临时目录里建一个只有 `Data` 的插件目录，经 `WriteBundledPackage` + `ApplyStagedUpdate` 安装，断言 `Data` 保留、目录检查通过、入口可用（原生入口 DLL 的 PE 架构与宿主一致；托管入口不读机器类型）、设置声明可解析。

## 4. Validation & Error Matrix

| 条件 | 必须行为 |
| --- | --- |
| 清单读不出、非法、ID 与目录名不一致 | 不加载，插件页显示原因（非法时带出错字段） |
| 清单里留有 `minHostVersion` | 忽略，照常加载 |
| 清单没有当前架构的入口，或 DLL 机器类型不符 | 不加载，不调用 `LoadLibrary` |
| 清单声明的 `sdk` 或 DLL 报告的接口版本不兼容 | 不加载；DLL 已加载的情况下不调用入口函数 |
| 托管入口（`dotnet`）在 Windows 10 以前的系统上 | 不加载，显示“此插件需要 Windows 10 或更高版本” |
| 托管入口没有 `assembly`、路径不安全，或程序集文件不在插件目录内 | 前者清单非法（`entry.assembly`），后者 `EntryMissing` |
| 没有 .NET 10 运行时（本架构） | 托管插件不加载（`RuntimeMissing`），插件页给原因与官方下载按钮；原生插件与宿主其余功能不受影响 |
| 运行时或引导程序集启动失败 | 本次所有托管插件不加载（`RuntimeFailed` / `BootstrapFailed`），不重试、不自动禁用 |
| 托管插件自建线程或线程池上的未处理异常 | 归因到插件：在出错线程上隔离并自动禁用，宿主继续运行；归因不到：进程按 .NET 默认行为结束 |
| 托管调用链上的原生访问冲突 | 运行时直接结束进程（宿主拦不住）；下次启动按会话记录自动禁用 |
| 必选依赖缺失、未启用、版本过低或成环 | 该插件与依赖它的插件都不加载；可选依赖只影响顺序 |
| 启动或就绪回调返回失败 | 标为出错，停止向它派发后续回调，不自动禁用 |
| 加载与启动回调超过 5 秒 | 记日志，宿主继续启动；该插件稍后加载完成时自己补排就绪（或退出）回调 |
| `.staged` 本身或其中出现符号链接或目录联接，或某个目标路径经过重解析点 | 整体拒绝（`Rejected`），一个文件都不动，原样保留 |
| 暂存更新中途失败 | 逐项回滚（`Failed`），本次加载旧版本并写 Warn，插件页给一条信息级说明；保留 `.staged`（清单最后才移走），下次启动接着做 |
| 暂存更新中途失败且回滚也失败 | `RollbackFailed`，写 Error；保留备份目录，写 `.update-incomplete` 标记；该插件（含指向同一目录的开发加载）不加载，插件页显示“更新中途失败且无法恢复到旧版本”，直到下一次完整替换成功 |
| 更新包的目标占用 `.staged*` 或 `.update-incomplete`，或暂存枚举有遗漏（无权访问、迭代报错） | 整批拒绝（`Rejected`），一个文件都不动，插件页给一条信息级说明 |
| 入口 DLL、图标、设置声明、`Data\` 或取值文件的路径上有符号链接或目录联接 | 不加载入口（`EntryMissing`）、图标注册失败、声明按不可读处理、取值不读也不写（写盘视同失败） |
| 普通安装的插件目录本身是符号链接或目录联接 | 扫描与暂存更新都跳过它；开发加载不受影响 |
| 插件 `Set*` 时写盘失败 | 值在内存里生效、返回 `S_OK`，写 Warn；之后任何一次 `Set*`（含同值）或设置页的改动都会再试。全部回到默认值时只有确认文件不存在才跳过写盘，查询出错按写盘失败处理 |
| 回调里出错，出错点不在宿主模块内 | 隔离并立即自动禁用，宿主继续运行 |
| 回调里出错，出错点在宿主模块内 | 不拦，走宿主崩溃流程；崩溃处理器按出错线程归因 |
| 退出回调卡住 | 3 秒后放弃该线程，宿主照常退出 |
| 改了 `abi.h` 的已有内容 | 提升 `INKEYS_PLUGIN_ABI_MINOR`（主版本为 0 期间），并同步 SDK 的清单示例与文档 |
| `Inkeys\Plugin\` 下有与内置插件同 ID 的目录 | 不加载，插件页显示“与内置插件同名”；设置取值与内置插件共用，该目录的详情页不能编辑设置 |
| 内置插件的清单或设置声明资源缺失、不合法 | 写 Error 日志；清单有问题时该内置插件不加载，设置声明有问题时按没有设置项处理 |
| 内置插件在回调里抛 C++ 异常 | 本次会话内隔离并写日志，不自动禁用，下次启动照常加载 |
| 内置插件在回调里出现 SEH 异常（访问冲突等） | 已接受的限制：走宿主崩溃流程，下次启动照常加载（见 3.8） |
| 内置第三方插件的安装、升级/降级、卸载失败 | 写 Warn 日志，弹提示框说明原因；目录保持原样（合入失败已回滚，删除失败时已关掉启用） |
| 内置第三方插件运行中被卸载或替换 | 不动正在使用的文件：写卸载标记或留暂存更新，下次启动时生效，详情页说明 |
| 插件目录或其中某一项是符号链接或目录联接 | 安装、替换、卸载都不跟随：目录本身是链接时拒绝，其中的链接只删链接本身 |
| 插件图标是深度嵌套或图元极多的 SVG | 已知限制：所用 lunasvg 3.5.0 没有可配置的嵌套深度、元素数上限；宿主只限文件大小（256 KiB）与文本特征，位图尺寸由宿主按按钮尺寸决定（库内另有 32768 像素的硬上限），声明的超大宽高不影响。恶意 SVG 可能拖慢光栅化，尚未确认能触发挂起或崩溃 |
| `Deny` 的功能点不认识（含非 ASCII、超长、组件 ID 格式不对） | `HRESULT_FROM_WIN32(ERROR_NOT_FOUND)`，不给凭据 |
| `Deny` 的原因为空或只有空白 | `E_INVALIDARG` |
| 插件停止（含出错隔离、启动失败）时仍持有凭据 | 宿主收回全部凭据，功能点随之恢复；之后句柄方法返回 `ERROR_INVALID_STATE`（退出等待结束后 `E_ABORT`） |
| 新增顶层工具的写入点 | 必须调用 `AnnotationEntryDeniedLocked` 或在 3.9 的表里写明放行理由，并在 `app/bar-state-mode` 的 `plugin-annotation-entry-policy` 阶段补断言 |
| 改了会话记录的布局 | 只追加字段；必须改动已有字段时提升 `SessionVersion`（旧文件会被当作损坏而忽略） |
| 插件点击的按钮灰显、被禁用、工具不符、不在当前环境、场景正在切换 | 什么都不改，`ERROR_INVALID_STATE` |
| 插件移动主栏时坐标超出屏幕 | 要求移回时落在屏幕内；否则 `E_BOUNDS`，主栏不动 |
| 白板关闭或宿主退出时还有排队中的动作 | 以 `ERROR_OPERATION_ABORTED` 结束；插件已停止的直接丢弃 |
| 插件的 `Logs` 是符号链接或目录联接、被同名文件占住、无法写入 | 不写到插件目录之外；主日志一条警告，该插件本次不再写日志，照常运行 |

## 5. Good / Base / Bad Cases

- Good：新增宿主能力时加一个新的服务名（如 `inkeys.bar`）和新的接口，`QueryService` 里加一个分支；旧插件不受影响。
- Base：只改宿主内部实现、不动 `abi.h`——不需要提升接口版本。
- Bad：给已有接口追加一个虚函数、调整方法顺序、改结构体已有字段——旧插件的虚表与布局全部错位，结果是内存破坏而不是可捕获的错误。
- Bad：在宿主服务里持锁调用 `callback->AddRef()`——插件的 `AddRef` 可能回调宿主服务，造成死锁。
- Bad：在设置页的渲染回调里直接 `ScanPlugins`——渲染线程读盘。

## 6. Tests Required

- 无界面：`platform/plugin`（清单、版本、ID、依赖顺序、目录表、暂存更新、故障守卫判定）。**先构建再跑**：不认识这个开关的旧测试程序会跑起整套默认用例。
- 策略开关：`platform/plugin`（策略中心）；`app/bar-state-mode`（`plugin-annotation-entry-policy` 阶段，状态层各入口）；`app/bar-eraser-offscreen`（P15：按钮外观与点击、白板实例）；`app.exe --tool plugin`（服务往返与停止后自动收回，示例的 `deny-annotation.flag`、`deny-button.flag`）。
- 产品自检：`Inkeys.exe app.exe --tool plugin <示例插件的布局目录>`，示例在 SDK 仓库 `samples\cpp\Hello`，布局目录是 `out\Debug\example.hello`。输出用 `& exe … | Out-File` 或重定向取得。
- 托管插件：同一入口对 SDK 仓库 `samples\csharp\Hello` 的布局目录 `out\Debug\example.hello.csharp` 再跑一遍（复制到别处再测，目录里不放开关文件）；`fault-thread-throw.flag`、`fault-crash.flag` 各跑一次，后者之后不带开关再跑一次，看 `previous session` 一行把它列为禁用（见 3.10）。
- 手工：故障隔离（数据目录里放 `fault-crash.flag`）、快速失败（`fault-failfast.flag`）、退出卡住（`fault-shutdown-hang.flag`）、启动回调抛异常（`fault-startup-throw.flag`）。
- 改动新文案后：`pwsh -ExecutionPolicy Bypass -File Scripts/i18n.ps1 sync` 与 `check`，20 个语言。

## 7. 预留（未实现）

- 阶段编号 0 保留给早期阶段（超级置顶之前）；清单 `entry.type` 的 `none`；清单的 `capabilities`（只展示）与 `contributes`（只校验是对象）。
- `DisableReason::StartupFailed` 的编号已占用但当前不会产生。
- 能力名、功能点名、动作名共用点分命名：`inkeys.` 开头的归宿主定义，插件自定义的以插件 ID 开头。
- 第 2 步（主栏组件、声明式设置项、策略开关、IPC）与第 3 步（托管插件）都只能通过新增服务加入，不得修改第 1 步已有的接口（托管插件没有新增接口，只是另一种取入口函数的方式）。
