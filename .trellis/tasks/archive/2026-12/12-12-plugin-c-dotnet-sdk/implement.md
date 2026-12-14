# C# 插件 SDK 实施计划（Part B）

## 开工前置条件

- 用户 2026-12-13 夜批准 Part A/B 整体规划，并明确 Part B 在 Part A 完成后“先调查、写设计、再开工，不再停下等审阅”。本文件与 `design.md` 写完即 `task.py start`。
- 依赖 Part A（`12-12-plugin-b-components`）的 Codex 复审处理完成（同一棵构建树，不并行）。

## 通用规则

- 同 Part A：最小改动；`.cpp/.cppm/.h` UTF-8 带 BOM、CRLF；C# 文件 UTF-8 带 BOM、CRLF（与 PptCOM 一致）；不提交；子代理一次只跑一个（用户有 5 小时用量限制）；诊断走日志；自检参数全等；开窗自检已放开但优先不开窗。
- 主仓库构建：`%TEMP%\inkeys-codex\plugin\build.ps1`（`Debug | ARM64`）。新增的 .NET 工程若进 `InkeysRepo.sln`，确认构建脚本仍然 `EXIT=0`。C# 部分用本机 .NET SDK 11.0.101 生成 `net10.0`。
- SDK 仓库、SecRandom 插件仓库各自独立，不提交。

## 步骤

- [x] **D1 宿主：托管插件加载**（`design.md` 第 1–4 节）
  - 清单 `entry.assembly`、Catalog 判定（系统版本、程序集存在）、schema；无界面测试。
  - nethost 静态库三种架构入库（含许可证）、`Inkeys.Plugin.Managed` 模块（运行时一次性启动、错误原因、释放引导程序集）。
  - 引导程序集工程（主仓库，`net10.0`）与嵌入资源；未处理异常处理器与宿主故障回调。
  - `Plugin.Runtime` 对 `dotnet` 入口取函数指针，其余流程复用；`Plugin.Host` 取消 `managedSupported = false`。
  - 插件页原因文案（需要 .NET 10、需要 Windows 10），20 个语言。
- [x] **D2 C# SDK**（`design.md` 第 5 节）：`dotnet/src/Inkeys.Plugin`（接口声明、封装、生成目标）、本机打包；C# Hello 与 C++ 版对等并加 `fault-thread-throw`；模板包。
- [x] **D3 验证托管加载**：`--plugin-host-test` 对 C# Hello 全过；未启用托管插件时无 `coreclr.dll`；托管线程异常隔离；C++ 与 C# Hello 同进程；x64/Win32 能跑就跑。
- [x] **D4 SecRandom 插件**（`design.md` 第 6 节）：新建 `D:\Project\Inkeys\PlugIn\SecRandom`（`git init -b main`，已获批准）、插件、图标、设置、探测、点击；生成布局并部署到 `Build\ARM64\Debug\Inkeys\Plugin\sectl.secrandom`。
- [x] **D5 删除宿主旧 SecRandom 组件**（`design.md` 第 7 节），退役 ID 清理，测试与规范、i18n 同步。
- [x] **D6 文档**：网站 `docs/plugin/` 增加 C# 快速开始、C# SDK 说明、托管插件的运行时要求与故障处理；SDK 仓库 `README.md` 补 `dotnet/` 目录说明。
- [x] **D7 收尾**：构建、无界面全集一次、相关产品自检、`trellis-check` 只读检查并修正；Codex 复审（`gpt-6.2-sol` High，Bash 关沙箱 + 7890 代理；排队过久改自己复审）；规范 `plugin-host.md` 增补托管插件一节；手工验收清单。

## 手工验收清单（用户回来后）

1. 没有启用任何 C# 插件时，任务管理器里 Inkeys 进程没有加载 `coreclr.dll`。
2. 启用 C# Hello 并重启：两个按钮、九种设置项、两个策略开关与 C++ 版行为一致；PPT 联动照常。
3. C# Hello 的 `fault-thread-throw`：Inkeys 不退出，插件页显示该插件出错；下次启动它被禁用。
4. SecRandom 3.2+ 开着自动化 IPC：点“闪抽”触发一次快速抽取；关掉 SecRandom 后几秒内按钮变灰，重新打开后恢复；关掉自动化 IPC 后按钮变灰。
5. 用升级前带 SecRandom 1/2 组件的 `main.json` 启动：组件页没有残留空位，配置里不再有那三个旧 ID。
6. 卸载 .NET 10 运行时（或在没有它的机器上）：C# 插件显示需要 .NET 10 与下载链接，其余功能正常。
7. Win32、x64 版 Inkeys 加载同一个 C# 插件。

## 回滚点

- 主仓库：Part A 与 Part B 都在 `bcfaee93` 之上未提交；Part B 的改动可按文件清单单独丢弃（`implement.md` 实施记录列出）。
- SDK 仓库 `dotnet/` 是新目录；SecRandom 插件仓库独立。

## 实施记录

- **2026-12-14 规划**：三份调查见 `research/`；设计见 `design.md`，挂机期间自行取舍的事项在其第 9 节。
- **2026-12-14 D2**（只改 SDK 仓库 `D:\Project\Inkeys\PlugIn\SDK`，未提交；主仓库只改了本文件）：
  - 新增 `dotnet/`：`src/Inkeys.Plugin`（`net10.0`，NuGet 包 `Inkeys.Plugin` 0.2.0，含 `build/Inkeys.Plugin.props/.targets` 与 `schema/`）、`samples/Hello`（ID `example.hello.csharp`）、`templates/Inkeys.Plugin.Templates`（`dotnet new inkeys-plugin`，参数 `--id`、`--sdk`）、`nuget.config`（本机包源 `artifacts/packages`，全局包目录 `artifacts/nuget-cache`）、`.gitignore`。另改 `schema/plugin.schema.json`（`entry.assembly`，`type=dotnet` 时必填）与 `README.md`。
  - **入口约定（D1 照此实现，补充 `design.md` 第 2 节）**：
    - 程序集：`<插件目录>\<entry.assembly>`，生成目标强制为 `bin/dotnet/<程序集文件名>`；依赖（含插件自带的 `Inkeys.Plugin.dll`）与 `.deps.json` 同在 `bin\dotnet\`。插件自带的 `<名>.runtimeconfig.json` 宿主不用。
    - 类型：`Inkeys.Plugin.Generated.PluginEntry, <程序集简单名>`（简单名 = 文件名去掉 `.dll`）；方法 `GetAbiVersion` 与 `Create`；`delegate_type_name` 传 `UNMANAGEDCALLERSONLY_METHOD`。
    - 调用约定 **cdecl**，签名与 `abi.h` 的两个原生导出完全相同，可直接转成 `InkeysPluginGetAbiVersionFn` / `InkeysPluginCreateFn`（x86 实测）。语义也相同：`GetAbiVersion` 只在 `size >= 12` 时写 0.2.0；`Create` 成功返回 `S_OK` 并交出已 AddRef 的 `IInkeysPlugin*`，失败返回失败的 HRESULT 并写出空指针，空参数返回 `E_POINTER`；任何托管异常都不越过这两个入口。
  - **实测发现（D1 与 `design.md` 第 4 节需据此调整）**：托管调用链上的原生访问冲突（Hello 的 `fault-crash`：经 P/Invoke 让 `kernel32!RtlFillMemory` 写 0x10）被 CoreCLR 当作致命错误（stderr `Fatal error. 0xC0000005`）直接结束进程，宿主的 `__try/__except` 与未处理异常过滤器**都不运行**（ARM64/x64/x86 一致）。所以托管插件的这类崩溃只能靠会话记录在下次启动时归因并禁用，行为同 C++ 的 `fault-failfast`。插件自建线程的未处理异常（`fault-thread-throw`）在没有引导程序集处理器时照样结束进程（`Unhandled exception. System.InvalidOperationException: fault-thread-throw`），D1 的处理器有了被测对象。
  - 验证：库、Hello、模板生成的工程 `dotnet build` Debug/Release 均 0 警告 0 错误（库开 `TreatWarningsAsErrors` 与 XML 文档，未做任何警告抑制）。一次性原生测试宿主 `%TEMP%\inkeys-codex\dotnet-host-test\`（`host.cpp`、`build_<arch>.cmd`，日志 `logs\<arch>-<模式>.log`）：Hello 的 `full` 50 项在 ARM64/x64/x86 全过（Debug 布局三架构、Release 布局 ARM64），`noservices` 19 项、`throw` 17 项三架构全过；模板工程经 `dotnet run --launch-profile Inkeys`（`INKEYS_DEBUG_EXE` 指向测试宿主）21 项全过。
  - 注意：同一版本号重新打包后，若 MSBuild 服务器还在，可能继续用缓存的旧 `.targets`；先 `dotnet build-server shutdown`。
- **2026-12-14 D1/D3**（主仓库，未提交；SDK 仓库未改）：
  - 清单 `entry.assembly`（`type=dotnet` 必填、安全相对路径，否则 `InvalidEntry`/`entry.assembly`）；Catalog：`managedSupported` 为假判 `ManagedUnsupported`（宿主取 `GetWindowsVersion().majorVersion >= 10`，文案改为“此插件需要 Windows 10 或更高版本”），程序集经 `CheckContainedPath` 存在才可加载，`entryPath` 为程序集绝对路径。
  - nethost：`Inkeys/additional/nethost/`（三架构 `libnethost.lib` 10.0.16、一份头文件、`LICENSE.TXT`（MIT，取自本机 NuGet 缓存的同系列包）、`README.md`），`Inkeys.vcxproj` 用一个追加的 `ItemDefinitionGroup` 按平台链接；`NOTICE` 已登记。
  - 新模块 `Inkeys.Plugin.Managed`（`Plugin.Managed.cppm/.cpp`，只进主工程）：`EnsureRuntime`（互斥 + 一次性结果；释放引导程序集到 `Inkeys\Plugin\.runtime\<宿主版本>\`，内容相同不重写，只读句柄持有到进程结束；`get_hostfxr_path` → hostfxr → 错误回调收集说明 → `initialize_for_runtime_config` → 取 `load_assembly_and_get_function_pointer` → 关上下文 → 引导程序集 `Initialize`）、`GetFunction`、`RuntimeStarted`。
  - 引导程序集 `Inkeys/PluginBootstrap/`（`net10.0`、`RollForward=LatestPatch`、只依赖 `Microsoft.NETCore.App`）：`Initialize` 设 `ExceptionHandling.SetUnhandledExceptionHandler`，按异常各帧的非默认加载上下文里的程序集路径回调宿主 `ReportManagedFault`。`Inkeys.vcxproj` 的 `BuildPluginBootstrap` 目标在 `ResourceCompile` 之前 `dotnet build -c Release`，产物以 RCDATA（`PLUGIN_BOOTSTRAP_ASSEMBLY`/`_CONFIG`）嵌进 exe；`bin/`、`obj/` 加进 `.gitignore`。**构建机新增要求：.NET SDK 10 或更高版本、`dotnet` 在 PATH 上**。注意 Exec 里不能把 `MSBuildSDKsPath` 等变量设成空串（第一次这样做导致 dotnet 找不到 `Microsoft.NET.Sdk`），直接调用即可。
  - `Plugin.Runtime`：`LoadRequest::managed`；托管插件在工作线程上 `EnsureRuntime`，失败映射为新增的 `RunState::RuntimeMissing`/`RuntimeFailed`/`BootstrapFailed`；取两个入口放在 `Guarded` 之内，之后与原生插件相同。`ReportManagedFault` 在出错线程上隔离（`externalFault`、清队列不释放、`Quarantined`、自动禁用、唤醒、当场 `NotifyStopped`）；`SetOutcome`、工作循环、`ReleasePendingAfterStop` 见 `externalFault` 不再改写或派发。漏出的 `0xE0434352` 额外记一条 Error。`Plugin.Host` 取消 `managedSupported = false`，第三方与开发加载的请求带上 `managed`。
  - 插件页：三种运行时失败的原因文案；缺运行时时说明旁的“下载 .NET 10”按钮经 `QueueShellExecute` 打开 `https://dotnet.microsoft.com/download/dotnet/10.0`。新增 4 个键、改 1 个键，20 个语言，`i18n.ps1 check` 通过。
  - 自检：托管目录也跑全部断言；新增“只有托管插件才加载 hostfxr/coreclr”断言；`fault-thread-throw.flag`、`fault-crash.flag` 两种故障模式（按普通安装加载这一个插件）；开头打印上次会话记录的判定结果。
  - 规范 `plugin-host.md` 增补 3.10“托管插件”并改第 1、2、4、6、7 节；`design.md` 第 3、4 节按实测修订（托管调用链上的原生访问冲突由运行时直接结束进程，只能靠会话记录）。
  - 验证（日志在 `%TEMP%\inkeys-codex\plugin\d3\`）：`build.ps1`（ARM64 Debug）`EXIT=0`（`build3.log`）；`InkeysHeadlessTests.exe --plugin-only` 0 失败（`headless.log`，已含新用例）；`--plugin-host-test` C++ Hello 29 项全过（`host-cpp.log`，含无 coreclr 断言）、C# Hello 29 项全过（`host-cs.log`，同一进程里内置 IslandCaller 是原生插件，两种插件并存）；`fault-thread-throw` 3 项全过、宿主不退出（`host-cs-thread-throw.log`）；`fault-crash` 进程以 `0xC0000005` 被运行时结束（`host-cs-crash.log`），之后不带开关再跑：`previous session: abnormal=1 disable=example.hello.csharp(reason 1)` 且 29 项全过（`host-cs-after-crash.log`）。
  - x64、Win32（同一个 MSBuild 命令换平台，脚本 `d3\build-plat.ps1`）：`Debug|x64` 整解决方案 `EXIT=0`（`build-x64.log`，32 分钟）；`Debug|Win32` 的 `Inkeys.exe` 生成成功，解决方案因无界面测试工程 `ui3_input_tests.cpp:312` 的旧问题失败（10-24 已提交的 SecRandom 管道测试，x86 下 lambda 转 `__stdcall` 函数指针报 C2440，与本次无关，D5 删 SecRandom 时一并消失；`build-win32.log`）。两个宿主上 C# Hello 与 C++ Hello 各 29 项全过（`host-cs-x64.log`、`host-cpp-x64.log`、`host-cs-win32.log`、`host-cpp-win32.log`），`fault-thread-throw` 各 3 项全过（`host-cs-thread-throw-x64.log`、`-win32.log`）。同一个 AnyCPU 托管程序集三种架构都能加载。
  - 未做：同一进程先后加载 C++ 与 C# 两个 Hello（自检只接受一个目录）；PPT 联动与 CoreCLR 并存（自检不加载 PptCOM，留给实机）；没有 .NET 10 的机器（留给实机，文案与映射见规范 3.10）。
- **2026-12-14 D4/D5**（主仓库与新建的插件仓库 `D:\Project\Inkeys\PlugIn\SecRandom`，均未提交；SDK 仓库未改）：
  - D5 宿主删除：三个组件 `Component.ShortcutButton.RollCall.SecRandom1/SecRandom2/SecRandom2Compat` 的注册与语言刷新（`Bar.Button.cpp`）、动作枚举与三个 case、`AsyncComponentAction`/`quickDraw`、`ShutdownComponentActions()` 及其调用点和 `Bar.Initialization.cpp` 里不再使用的 `import`（`ComponentActions.cpp/.cppm`）、`Helper/Helper.SecRandom.cppm`（连同对 `NamedPipe.h` 的过渡包含）、三个 ID 常量与 `RollCall` 组的三个旧开关及其导入（`Other.Config.cppm/.cpp`）、组件库三行与分组号（NamePicker 3、ClassIsland 4、`pluginGroup` 5、ClassIsland 提示页签 4、页签列表去掉 “SecRandom”，`Setting.cpp`）、三个图标（`src/UI/compRollCallQuick*.svg`，`Inkeys.rc`、`vcxproj`、`filters`）、11 个文案键（20 个语言、快照、`i18n.ps1 sync` 重新生成 `IdtI18nKeys.g.h`）。三个旧 ID 加进 `Bar.LayoutModel.cppm` 的 `retiredIds`，`TestRetiredComponents` 覆盖五个退役 ID；`TestLegacyImport` 下标改为 `ids[4], ids[7], ids[10]`；`config_metadata_tests`、`setting_design_tests`、`Bar.EraserAttribute.Test.cpp`、`Bar.Presentation.Test.cpp` 去掉对应项。`Plugin/Builtin/IslandCaller/NamedPipe.h` 保留，删去“过渡期间”那行注释。规范：`bar-icons.md`、`canvas-freeze-boundaries.md` 第 9 条、`settings-component-editor.md` 页签、`configuration-i18n-and-assets.md`（旧开关与内置组件数 14 → 11、退役 ID 列表）。
  - `ui3_input_tests.cpp` 的管道用例测的是仍被内置 IslandCaller 使用的 `NamedPipe.h`，保留（断言文字里的 “SecRandom” 字样未改）。D1 记录的 x86 C2440（第 312 行）原因是 `deferred.cancel = +[](...)` 的一元 `+` 把无捕获 lambda 转成默认 `__cdecl` 指针，赋给 `BOOL (WINAPI*)(HANDLE, LPOVERLAPPED)` 失败；去掉 `+`，由 MSVC 按目标类型选 `__stdcall` 转换。
  - D4 插件仓库（`git init -b main`）：`SecRandom.csproj`（`net10.0`，程序集 `SecRandom.InkeysPlugin`，引用本机 `Inkeys.Plugin` 0.2.0 与 `SecRandom.Integration.Client` 1.2.0 `ExcludeAssets="contentFiles"`）、`src/SecRandomPlugin.cs`、`plugin.json`（顶层英文、`zh-CN` 中文，`entry` 为 `dotnet` + `bin/dotnet/SecRandom.InkeysPlugin.dll`）、`settings.json`（`disable-when-offline`，默认开）、`icons/quick-draw.svg`（取自宿主的 `compRollCallQuick2.svg`）、`Properties/launchSettings.json`、`nuget.config`（`..\SDK\dotnet\artifacts\packages`）、`README.md`、`LICENSE`（GPL-3.0 全文）、`.gitignore`、`.gitattributes`。探测、点击、退出按 `design.md` 第 6 节；“请求在途”两个标志用 Interlocked，其余状态只在工作线程上读写；后台任务最外层接住全部异常。
  - 验证（日志在 `%TEMP%\inkeys-codex\plugin\d45\`）：`build.ps1`（ARM64 Debug）`EXIT=0`（`build-arm64.log`）；`--plugin-only` 0 失败（`plugin-only-d45.log`）；`--no-window` 全集 `exit=0`、0 FAIL（`no-window-d45.log`，725 秒，含 `bar_layout_model`、`config_metadata`、`ui3_input`、设置页文案用例）；`--bar-eraser-offscreen-test` `EXIT=0`、0 FAIL（`bar-eraser.log`）；`i18n.ps1 check` 通过；`Debug|Win32` 整解决方案 `EXIT=0`（`build-win32.log`，C2440 已消除）。插件 `dotnet build` Debug/Release 均 0 警告，布局里没有 `official-proof.json`。`--plugin-host-test`（布局副本 `%TEMP%\inkeys-codex\plugin\d4\sectl.secrandom`）ARM64 与 Win32 各 17 项 PASS、11 项 FAIL（`host-secrandom.log`、`host-secrandom-win32.log`，转码后的 `host-secrandom.decoded.log`）：适用项全部通过——清单与目录检查、加载与启动回调、.NET 运行时按需启动、内置插件并存、策略服务往返、退出按时完成并为 `Stopped`（没有被隔离，即没有未处理异常）、退出后组件撤除；日志里有“注册了主栏组件 quick-draw”与“未检测到 SecRandom，按钮已禁用”。11 项 FAIL 都是 Hello 专用断言（两个组件、点击后改选中与文字、开关文件、Hello 的设置项与日志条数），不适用。一次性控制台程序（`d45\clientprobe`）实测本机无 SecRandom 时：`DrawAsync` 3 秒后 `TimeoutException`（插件判不可用并置灰），2 秒超时的 `PingAsync` 抛 `OperationCanceledException`（判不可用）。Debug 布局已复制到 `Build\ARM64\Debug\Inkeys\Plugin\sectl.secrandom`。
  - 未验证：真实 SecRandom（本机未安装）下的抽取、`ipc_disabled`/`oobe_required` 判定、恢复后按钮自动变回可用；开关关闭时点击失败的路径（自检每次从默认取值开始）；Inkeys 带 UIAccess 或 SecRandom 以管理员运行时 `CurrentUserOnly` 管道能否连通。
- **2026-12-14 Codex Part B 复审处理**（`research/codex-review-c.md`；主仓库、SDK 仓库 `dotnet/`、SecRandom 插件仓库，均未提交）。逐条结论：
  1. 阻塞，已证实并修正：`SetOutcome` 原先在锁外读 `externalFault`、出锁后才写状态；`Create` 返回后无条件恢复受理并调用启动回调。现在 `SetOutcome` 在实例锁内检查并发布；`ReportManagedFault` 先置标志，再在同一把锁内停止受理、清队列、发布 `Quarantined`；恢复受理（`acceptWork = true`）在锁内先查标志，构造期间已隔离就返回、不调用 `OnStartup`（`Plugin.Runtime.cpp`）。
  2. 已证实并修正：替换失败后复查目标，与资源相同就照常固定并使用；插件根目录本身是符号链接或目录联接时 `BootstrapFailed`（detail `root-reparse`，日志写明原因）（`Plugin.Managed.cpp`）。
  3. 已证实并修正：处理器先按堆栈归因，归因不到直接返回 false；归因到了才取说明，`Message` 的读取放在独立 try 里，失败用“类型名 (message unavailable)”（`Bootstrap.cs`）。`ReportManagedFault` 在写日志、自动禁用（写盘）、撤销登记三步之前各查一次 `closed`，关闭后只留内存标记并返回 1；内存标记那一段只动运行时自己永不析构的数据，关闭后照做。没有改成更重的交接（例如让退出等待等故障线程），理由：退出流程本来就在主线程上无条件撤销全部登记，剩下的窗口只在宿主拆设施的那一刻。
  4. 已证实并修正：首个调用者在锁外独占执行启动；其余调用者在条件变量上最多等一个插件启动时限（开发加载且调试器已附加时不限），超时返回新状态 `RunState::RuntimeTimedOut`（只是本插件这次失败，不缓存）。新增文案键 `Reason.RuntimeTimedOut`，20 个语言，`i18n.ps1 check` 通过。
  5. 已证实并修正（SDK 生成目标 `Inkeys.Plugin.targets`）：ID 校验与宿主一致（总长 ≤ 128；首段不得是 Inkeys、Component、CON/PRN/AUX/NUL/COM1-9/LPT1-9，不区分大小写；ASCII 字母数字与 `-_`、点分至少两段）。`plugin.json` 改为内联任务 `InkeysPluginReadManifest`（`RoslynCodeTaskFactory`）严格解析 JSON，读顶层 `id` 与 `entry.type`/`entry.assembly`。没有用 `System.Text.Json`：实测 `dotnet msbuild` 下内联任务只引用 netstandard，`System.Text.Json` 编译报 CS0234，SDK 目录里也没有可引用的这个程序集；所以写了一个只依赖 netstandard 的小型严格 JSON 读取器（深度上限 64），VS 与 dotnet 命令行的 MSBuild 都能用。布局清理：每次摆放后把复制过的目标路径记在 `obj\...\Inkeys.Plugin.Layout.txt`；下一次生成时，上次复制过、这次不再复制的文件从布局目录删掉，只删在布局目录内且不在 `Data\` 下的路径。重新打包（先 `dotnet build-server shutdown`，再删 `artifacts\nuget-cache\inkeys.plugin\0.2.0` 与 `%USERPROFILE%\.nuget\packages\inkeys.plugin\0.2.0`），模板包重新打包并 `dotnet new install`。
  6. 已证实并修正（`SecRandomPlugin.cs`）：结果带代次。每次发起抽取或确认时代次加一，探测据管道消失改按钮时也加一；`OnDrawDone`/`OnPingDone` 的代次已过期就丢弃，所以抽取在途时早先发出的 Ping 结果不再改按钮。`OnShutdown` 从 `Cancel()` 之前开始计时，取消加等待合计不超过 1 秒。
  7. 已修正：`build-windows.yml` 的 Release 矩阵在 Build Inkeys 之前加 `actions/setup-dotnet@v6`（`dotnet-version: 10.0.x`；用 `gh api` 查得最新是 v6.1.0，照其他 action 写主版本号）。`BuildPluginBootstrap` 先 `dotnet --version`，失败时 `<Error>` 给中英文说明与下载地址。
  8. 只记录：规范 3.10 写明归因是“基于堆栈的推断”，跨插件调用时异常可能归给抛出方。
  9. 已证实并修正：`Config::Write` 照白板旧键的做法，写盘时从 `UI.Bar.ShortcutButton.RollCall` 清掉 `SecRandom1`、`SecRandom2`、`SecRandom2Compat`（`AutoClean` 关闭时也清）；`config_metadata_tests` 补了“恰好清掉这三个键、`NamePicker` 与未知键保留”的用例。
  - 顺带：C# 模板 `Plugin.cs` 注释与 SecRandom `README.md` 两处改为“插件”页的“第三方插件”总开关；规范 3.10 收窄为“会结束进程的未处理异常”，并写明 `Task` 里未观察的异常不触发处理器、不隔离。规范 3.10 同步了 2、3、4 与隔离顺序、互斥的说明。
  - 验证（日志在 `%TEMP%\inkeys-codex\plugin\d3r\`）：
    - `build.ps1`（ARM64 Debug）`EXIT=0`（`build.log`）；`--plugin-only` 0 失败（`plugin-only.log`）；`--no-window` 全集 `exit=0`、0 FAIL（`no-window.log`，含新的配置清理用例）。
    - `--plugin-host-test`：C++ Hello 29 项全过（`host-cpp.log`）；C# Hello 用 SDK 重新打包后的新布局刷新副本，29 项全过（`host-cs.log`），释放出的引导程序集与新生成的一致（走了“内容不同就替换”的路径）；`fault-thread-throw` 3 项全过、宿主不退出（`host-cs-thread-throw.log`）；SecRandom 新布局 17 项 PASS、11 项 FAIL，与 D4 相同，FAIL 都是 Hello 专用断言，适用项全过（`host-secrandom.log`）。`Build\ARM64\Debug\Inkeys\Plugin\sectl.secrandom` 的程序文件已换成新布局（`Data` 未动）。
    - 找不到 dotnet：PATH 去掉 dotnet 后单跑 `BuildPluginBootstrap`，只报一条说明错误、`EXIT=1`（`d3\nodotnet.ps1`）。
    - SDK 库、Hello、SecRandom、模板生成的工程 `dotnet build` Debug/Release 均 0 警告。生成目标新校验：非法 JSON（尾随逗号）、`id` 只在嵌套对象里而顶层不同、`assembly` 不在 `entry` 里、`entry.type` 为 native，四种清单各报对应错误；ID `component.demo`、`con.demo`、`inkeys.demo`、129 字节、单段、含空格都报错，128 字节通过 ID 校验。布局清理：加 `-p:InkeysPluginLayoutExclude=*.pdb` 生成后 `Hello.pdb` 从布局删除、`Data\keep.txt` 保留，去掉排除后又复制回来。
  - 未验证：两个进程同时首次释放引导文件的真实交错（逻辑按代码核对）；插件根目录是联接时的提示（逻辑按代码核对）；运行时启动卡住时的 `RuntimeTimedOut`（需要能卡住 hostfxr 的环境）；CI 工作流本身没有在 GitHub 上跑过。
- **2026-12-14 D6**：网站 `docs/plugin/` 新增 `quick-start-csharp.md`（环境要求、本机打包与模板、`dotnet` 入口、布局、`launchSettings.json` 调试、开发加载）与 `csharp.md`（与 `plugin.hpp` 对照、线程模型与 `Post`、组件与凭据生命周期、异常四种情况、依赖与布局、生成目标属性），同步 `README.md`、`quick-start.md`（改名“快速开始（C++）”）、`manifest.md`（托管入口）、`safety.md`（托管插件故障与原因表）、`samples.md`（C# Hello、SecRandom）、`ai.md`（第 8 节 C# 规则）、`abi.md`/`lifecycle.md`/`settings.md`（随 `abi.h` 注释同步）与侧栏；`pnpm docs:build` 成功、无新增警告，14 页 306 个链接通过。SDK `README.md` 的 `dotnet/` 说明已由 D2 写好。
- **2026-12-14 D7 收尾**：Codex 复审（`research/codex-review-c.md`，1 阻塞 6 重要 2 建议）已由实现方逐条处理（见上一条）；无界面全集 `exit=0`、0 FAIL（`%TEMP%\inkeys-codex\plugin\d3r\no-window.log`）；`trellis-check` 只读检查无必须修，5 条建议修由主会话处理：`Bootstrap` 在 `GetAbiVersion`/`Create` 前查 `externalFault`；网站 `safety.md` 补“运行时启动超时”一行、`csharp.md` 的 SecRandom 片段标为简化示意并说明代次与退出计时；`Bar.Button.cpp` 残留的 `quickDraw` 注释；本文件补 D6/D7；`design.md` 第 1、2 节两处描述与实现对齐。可不修的事项（`DOTNET_ROLL_FORWARD` 可覆盖 `LatestPatch`、`.runtime` 旧版本目录不清理、离线机只有 SDK 11 时需下载 10.0 目标包、模板 `--id` 说明不全）记录在案。规范 `plugin-host.md` 3.10 节已写。手工验收清单见上。
