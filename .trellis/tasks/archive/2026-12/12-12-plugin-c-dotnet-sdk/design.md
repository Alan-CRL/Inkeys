# C# 插件 SDK 技术设计（Part B）

依据：本目录 `prd.md`（含 2026-12-13 夜裁定）、`research/dotnet-hosting.md`、`research/csharp-sdk-shape.md`、`research/secrandom-integration.md`；父任务 `design.md` 3.3；规范 `.trellis/spec/native-desktop/plugin-host.md`。用户挂机期间按“最小、可预期”自行取舍的事项都列在第 9 节，用户回来后可推翻。

## 1. 总体

```
Inkeys.exe（原生）
 ├─ Plugin.Runtime：原生插件照旧；托管插件走同一套工作线程、队列、隔离、退出时限
 └─ Plugin.Managed（新）：按需启动 .NET 10（nethost 静态链接 → hostfxr）
        │ 第一次有已启用的托管插件要加载时才执行
        ├─ 引导程序集 Inkeys.PluginBootstrap.dll（宿主自带，嵌进 exe、按需释放）
        │     只做两件事：设置全进程未处理异常处理器；把异常归因到插件后回调宿主
        └─ 每个托管插件：load_assembly_and_get_function_pointer(插件程序集, 生成的入口类, "Create")
              → 独立、不可卸载的加载上下文，按插件自己的 .deps.json 解析依赖（含它自带的 SDK）
```

- 托管插件在宿主眼里和原生插件一样：入口函数返回 `IInkeysPlugin*`，之后全部经 `abi.h` 的 COM 风格接口往来。运行时、服务、主栏、设置、策略不需要知道插件是托管的。
- 一个进程一个运行时。第一次初始化失败（没装、版本不够、启动出错）记下原因，本次所有托管插件都标为不可加载，不再重试；等待别的插件启动运行时超时只算当次那一个插件失败，不缓存（`RuntimeTimedOut`，复审后加）。

## 2. 清单与目录

- `entry`：`{ "type": "dotnet", "assembly": "bin/dotnet/<程序集>.dll" }`。一个 AnyCPU 程序集三种架构共用。`assembly` 是插件目录内的安全相对路径（与原生入口同一套校验：不越界、不经重解析点）。
- 入口类不写进清单：SDK 的生成目标按项目属性 `InkeysPluginClass` 生成一个固定名称的入口类 `Inkeys.Plugin.Generated.PluginEntry`（`[UnmanagedCallersOnly] Create(IInkeysHost*, IInkeysPlugin**)` 与 `GetAbiVersion`），作用等同 C++ 的 `INKEYS_PLUGIN_ENTRY`。宿主用“`Inkeys.Plugin.Generated.PluginEntry, <程序集名>`”取函数指针。
- `schema/plugin.schema.json` 增加 `assembly`；`docs` 写到网站。
- 宿主判定顺序（`Plugin.Catalog`）：清单合法 → 声明的接口版本兼容 → `type=dotnet` → 系统主版本号 < 10 判 `ManagedUnsupported`（文案改为“此插件需要 Windows 10 或更高版本”）→ 程序集文件存在 → 进入加载请求。运行时是否装好在加载时才知道（见第 3 节）。

## 3. 运行时启动（`Inkeys.Plugin.Managed`，只进主工程）

1. `get_hostfxr_path`（nethost 静态库 `libnethost.lib`，定义 `NETHOST_USE_AS_STATIC`，三种架构各取 `Microsoft.NETCore.App.Host.win-<arch>` 10.0.x 包里的文件，放进 `Inkeys/additional/nethost/<arch>/`，带许可证）→ 失败即“未安装 .NET”。
2. `LoadLibraryW(hostfxr)`，取 `hostfxr_set_error_writer`、`hostfxr_initialize_for_runtime_config`、`hostfxr_get_runtime_delegate`、`hostfxr_close`。
3. 释放引导程序集：exe 资源里的 `Inkeys.PluginBootstrap.dll` 与 `.runtimeconfig.json`（`net10.0`、`Microsoft.NETCore.App`、`rollForward: LatestPatch`）写到 `Inkeys\Plugin\.runtime\<宿主版本>\`（内容相同就不重写），做法参照 PptCOM 的释放。
4. `hostfxr_initialize_for_runtime_config` → 返回 `0x80008096` 等失败码时，把错误回调收集到的英文说明截断后记日志，插件页原因写“需要 .NET 10 运行时（<架构>）”并给出官方下载链接 `https://dotnet.microsoft.com/download/dotnet/10.0`。
5. 取 `load_assembly_and_get_function_pointer`，`hostfxr_close`。调用引导程序集的 `Initialize(宿主故障回调)`。
6. 以上全部在**第一个托管插件的工作线程**上做（它本来就要阻塞等加载）；用一把互斥与一次性状态保证只做一次，其余托管插件的工作线程等待结果。启动时限沿用插件启动时限。
7. 失败原因（D1 实现）：本架构没装 .NET 或缺 .NET 10 → `RunState::RuntimeMissing`（插件页给“下载 .NET 10”按钮）；hostfxr 加载、导出、初始化的其他失败、取委托失败 → `RuntimeFailed`；引导程序集释放、加载或初始化失败 → `BootstrapFailed`；插件程序集或入口类取不到 → `LoadFailed`。都不自动禁用，本次不重试。

## 4. 故障处理

（2026-12-14 D1/D3 按 D2 与 D3 的实测修订。）

- **回调里的托管异常**：SDK 在每个 `[GeneratedComClass]`/入口方法里 try/catch 转成 HRESULT（源生成的 CCW 已自带）；插件回调失败按现有规则处理（启动失败 → 启动失败状态；其他回调 → 记日志）。
- **插件自建线程、线程池上的未处理异常**：引导程序集用 .NET 10 的 `ExceptionHandling.SetUnhandledExceptionHandler`（全进程只能设一次，由宿主引导程序集持有）。处理器取异常（及其内层异常）各帧所属的、不是默认上下文的加载上下文，把其中的程序集路径逐个交给宿主 `ReportManagedFault(路径, 说明)`；宿主按托管插件主程序集的完整路径（不区分大小写）认出插件，在**出错线程上**按“出错隔离”处理（置 `externalFault`、停止受理、清空队列与定时器且不释放、`Quarantined`、本次就交给自动禁用、唤醒工作线程、当场撤掉主栏组件与策略凭据等登记），返回 1，处理器返回 true 让进程继续（出错的自建线程照常结束）。归因不到任何插件时返回 false，进程按 .NET 默认行为结束（不经过宿主的崩溃处理器；会话记录里若有正在回调的插件，下次启动照常禁用它）。D3 实测：`fault-thread-throw.flag` 时宿主不退出、插件被隔离并交给自动禁用。
- **SEH**：托管代码漏出 `[UnmanagedCallersOnly]` 的 `0xE0434352` 由现有 `__try/__except` 接住，但官方不保证运行时之后仍可用，所以接住后该插件隔离，并把“托管运行时此后可能不再可靠”记一条 Error；其他托管插件照常。
- **托管调用链上的原生访问冲突（D2 实测，修正原设想）**：CoreCLR 把它当作致命错误（stderr `Fatal error. 0xC0000005`）直接结束进程，宿主的 `__try/__except` 与崩溃处理器都来不及运行。这类崩溃只能靠现有会话记录：出错时该插件正在 `Guarded` 回调里（`inCallback = 1`），进程结束后下次启动 `EvaluateGuard` 以 `CrashedDuringLoad` 自动禁用它，与 C++ 插件的快速失败同等。D3 用自检验证：带 `fault-crash.flag` 的一次性进程以 `0xC0000005` 结束，下一次自检读到 `previous session: abnormal=1 disable=example.hello.csharp(reason 1)`。
- CoreCLR 会替换顶层未处理异常过滤器，但原生崩溃仍会转给宿主原来的过滤器（实测），崩溃报告不受影响。

## 5. C# SDK（SDK 仓库 `dotnet/`）

```
dotnet/
  src/Inkeys.Plugin/            运行时库（net10.0），NuGet 包 Inkeys.Plugin
    Abi/                        abi.h 的托管声明：[GeneratedComInterface] 接口、结构体（StructLayout.Sequential，size 首字段）
    PluginBase.cs 等            与 plugin.hpp 对等的封装：OnStartup/OnReady/OnShutdown、Log、Paths、Post、SetTimer、
                                RegisterBarComponent、Settings 读写与事件、Deny（取不到服务时安静降级）
    build/Inkeys.Plugin.props/.targets  生成入口类；检查 InkeysPluginId 与 plugin.json 一致；生成后摆出标准插件目录
                                （plugin.json、settings.json、InkeysPluginContent 资源、bin/dotnet/ 下程序集与依赖、Data/）
  templates/Inkeys.Plugin.Templates/  dotnet new inkeys-plugin（csproj、plugin.json、Plugin.cs、launchSettings.json、AGENTS.md 一行链接）
  samples/Hello/                C# 版 Hello，能力与 C++ 版逐项对等（见 csharp-sdk-shape.md），另加 fault-thread-throw 开关验证第 4 节
  artifacts/                    本机生成的 .nupkg（不进版本库）
```

- 每个插件自带一份 `Inkeys.Plugin.dll`（在自己的加载上下文里），版本随插件走；宿主只认 `abi.h`。
- 接口互操作用源生成 COM（`[GeneratedComInterface]`/`[GeneratedComClass]`/`StrategyBasedComWrappers`），不用内置 COM 互操作。字符串 UTF-16、宿主返回的 `IInkeysString` 立即转成 `string` 并释放。
- 调试：`launchSettings.json` 启动 `$(INKEYS_DEBUG_EXE)`，参数 `--plugin-dev-dir "<布局目录>"`。

## 6. SecRandom 闪抽插件（`D:\Project\Inkeys\PlugIn\SecRandom`）

- ID `sectl.secrandom`，名称“SecRandom 闪抽”，作者 AlanCRL，许可证 `GPL-3.0-only`（依赖包是 GPL-3.0-only），`net10.0`，引用 `SecRandom.Integration.Client` 1.2.0（net8.0 库在 net10.0 上可用）与本机生成的 `Inkeys.Plugin` 包。
- 一个按钮 `quick-draw`，图标用宿主旧 SecRandom 组件的 SVG（从宿主移过来，宿主那份随删除）。
- 设置：“SecRandom 未运行时禁用按钮”（开关，默认开）。
- 探测：开关开着时每 3 秒 `WaitNamedPipeW(\\.\pipe\SecRandom_IPC_SecRandom_3F2A1B0E, 1)`（不打扰对方）；管道从无到有时、以及之后每 60 秒，用 2 秒超时的 `PingAsync` 确认 IPC 已开启（`ipc_disabled`/`oobe_required` → 禁用）。
- 点击：在插件自己的任务里 `DrawAsync(DrawChannel.Quick, null, 5 秒超时 token)`；同一时间最多一个，在途时再点只记日志。失败写 Warn 并按错误类型更新按钮。`OnShutdown` 取消并等待（不超过 1 秒）。
- 不带 `official-proof.json`（只有通知/浮窗联动需要）：生成目标里排除它。

## 7. 宿主删除旧 SecRandom 组件

按 `research/secrandom-integration.md` 的清单：三个组件、动作、配置键、i18n、图标、组件库条目、测试、规范；`Helper.SecRandom.cppm`（连同对 `NamedPipe.h` 的过渡包含）；`ComponentActions` 里只服务 SecRandom 的 `AsyncComponentAction` 与 `quickDraw`，`ShutdownComponentActions()` 变空后连同调用点删除；三个旧 ID 加进 `Bar.LayoutModel.cppm` 的 `retiredIds`。`Plugin/Builtin/IslandCaller/NamedPipe.h` 保留。

## 8. 验证

- 无界面测试：清单 `dotnet` 入口解析、系统版本判定。
- 产品自检：`--plugin-host-test <C# Hello 布局目录>` 跑与 C++ 版相同的断言（三项服务往返、策略、设置），另加：未启用托管插件时进程里没有 `coreclr.dll`；托管线程未处理异常 → 插件被隔离、宿主继续运行；同一进程里先后加载 C++ Hello 与 C# Hello。
- 架构：ARM64 宿主实跑；x64、Win32 宿主本机有对应运行时，能生成就跑一次自检，跑不了如实记录。
- 运行时缺失：设环境变量让 hostfxr 找不到 10.x 不可行时，用无界面测试覆盖“错误码 → 原因文案”的映射，实机留给用户。
- SecRandom：本机没有 SecRandom，只能验“管道不存在 → 按钮禁用、点击不卡”。

## 9. 挂机期间自行取舍的事项（用户可推翻）

| 事项 | 取法 | 理由 |
|---|---|---|
| 是否允许滚到 .NET 11 | 否，`LatestPatch` | 父任务已定“固定 .NET 10”；行为可预期 |
| 普通运行时还是桌面运行时 | 只要 `Microsoft.NETCore.App` | 插件自有窗口不在范围内；少一个安装要求 |
| SDK 程序集共享还是各带一份 | 各带一份，宿主只带很小的引导程序集 | 宿主不必随 SDK 发版；与原生插件“只认 abi.h”一致 |
| 引导程序集放哪 | 主仓库，嵌进 exe、按需释放（同 PptCOM） | 与宿主版本锁定，安装包不变 |
| Win7–8.1 判定 | 主版本号 < 10 判不支持 | 简单；顺带排除 Server 2012/2012 R2（.NET 10 在 ESU 下支持），影响极小 |
| `ShutdownComponentActions()` | 变空后连同调用点删除 | 无人使用 |
| 插件许可证 | `GPL-3.0-only` | 依赖包是 GPL-3.0-only |
