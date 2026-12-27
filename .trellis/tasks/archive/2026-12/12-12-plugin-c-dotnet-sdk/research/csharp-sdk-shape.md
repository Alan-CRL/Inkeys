# Research: C# 插件 SDK 的形态

- **Query**：参考 ClassIsland 的插件开发体验，给出 C# SDK 的建议形态：SDK 仓库 `dotnet/` 的目录结构、NuGet 包内容（运行时库、把清单与输出摆成标准插件目录的生成目标、调试启动预设）、`dotnet new` 模板、C# 版 Hello 要覆盖的能力、清单里托管入口的写法；确认本机 .NET SDK 11.0.101 能否生成 `net10.0`。
- **Scope**：mixed（宿主与 SDK 代码 + 父任务 ClassIsland 调研 + 本机一次性实验）
- **Date**：2026-12-14

## 结论摘要

- **SDK 11.0.101 能生成 `net10.0`**（实测）：`dotnet new classlib -f net10.0` 生成 `<TargetFramework>net10.0</TargetFramework>`，`dotnet build` 成功；本机 `packs\Microsoft.NETCore.App.Ref` 里有 10.0.16 引用包，不需要联网下载。`[GeneratedComInterface]`、`[GeneratedComClass]`、`[UnmanagedCallersOnly]` 在 `net10.0` 上都能编译。`EnableDynamicLoading=true` 时会生成 `X.runtimeconfig.json` 与 `X.deps.json`。
- **调试启动预设可以用 `Properties/launchSettings.json`**（实测，SDK 11）：类库项目里写 `commandName: "Executable"` 的配置，`dotnet run --launch-profile <名>` 会启动指定的可执行文件；`executablePath`、`commandLineArgs` 里的 `$(TargetDir)`、`$(ComSpec)`（MSBuild 属性，环境变量也是属性）和 `%ComSpec%` 都会展开。所以 Inkeys 路径可以写成 `$(INKEYS_DEBUG_EXE)` 或 `%INKEYS_DEBUG_EXE%`，与 C++ SDK 用的环境变量同名。Visual Studio 里按 F5 是否同样展开，没有实测；ClassIsland 的模板用的就是 `-epp $(TargetDir)` 这种写法。
- **清单现状**：`entry.type` 已经接受 `"dotnet"`（`Plugin.Manifest.cpp:293-297`），但只有 `native` 会读 `win32`/`x64`/`arm64` 三个路径（第 299–313 行）；`dotnet` 不读任何额外字段，宿主随后判 `Blocker::ManagedUnsupported`（`Plugin.Catalog.cpp:138-139`，原因是 `Plugin.Host.cpp:102` 写死了 `managedSupported = false`）。SDK 的 schema 文件叫 `schema/plugin.schema.json`（不是 `manifest.schema.json`），其中 `entry` 只定义了 `type`、`win32`、`x64`、`arm64` 四个属性，`type` 的说明写着“dotnet：托管程序集（保留，当前版本的宿主显示‘此版本不支持’）”。**现有清单与 schema 里都没有 `managed` 或程序集路径字段**，需要新增。
- **托管入口的写法（建议）**：`"entry": { "type": "dotnet", "assembly": "bin/dotnet/<程序集>.dll" }`。一个 AnyCPU 程序集供三种架构共用（实测同一个 `net10.0` 程序集被 ARM64、x64、x86 三个宿主进程加载，见 `dotnet-hosting.md`）。入口类有两种定法：在清单里写类型名，或者用程序集级特性（例如 `[assembly: InkeysPlugin(typeof(HelloPlugin))]`）。C++ 版靠 `INKEYS_PLUGIN_ENTRY` 宏，作者不必在清单里写类名；用程序集特性的体验与之对等。字段名要避开已占用的 `type`。`sdk` 字段仍然填接口版本（当前 `0.2.0`）。
- **SDK 程序集与插件是否共享（关键分叉）**：
  - A．SDK 运行时程序集随宿主分发，放在默认加载上下文，插件不带自己的副本（ClassIsland 的做法：模板对 SDK 包写 `ExcludeAssets runtime`，插件上下文找不到就回落到宿主那份）。好处：全进程只有一份类型，引导程序集可以直接调用插件基类；全进程唯一的未处理异常处理器由宿主那份 SDK 统一持有。代价：插件只能用宿主内置的 SDK 版本，SDK 必须只增不改，这与接口规则一致；引导程序集与 SDK 要嵌进 `Inkeys.exe`，运行时释放，同 PptCOM 的做法（`Inkeys.rc:174`）。
  - B．每个插件在自己的目录里带一份 SDK，放在自己的加载上下文里。好处：SDK 版本跟着插件走，宿主只需要一个很小的引导程序集。代价：同一类型在不同插件里不是同一类型；全进程唯一的处理器要由引导程序集持有，再分发给各插件。
  - `prd.md` 的 C3 只规定了“由托管引导程序集加载、每个插件一个加载上下文”，A/B 尚未裁定。
- **NuGet 包（`Inkeys.Plugin`，本机生成，不发布）**：
  - `lib/net10.0/Inkeys.Plugin.dll` 加 XML 文档。
  - `build/Inkeys.Plugin.props` 与 `build/Inkeys.Plugin.targets`，功能与 C++ 的 `build/Inkeys.Plugin.props/.targets` 一一对应：检查 `InkeysPluginId` 与 `plugin.json` 一致；生成后把清单、`settings.json`、标了 `InkeysPluginContent` 的资源文件、程序集及其 `.deps.json`/`.pdb`/私有依赖摆进 `out\<配置>\<插件ID>\`，并建 `Data\`；Inkeys 路径取 `Inkeys.Plugin.user.props` 的 `InkeysDebugExe` 或环境变量 `INKEYS_DEBUG_EXE`。
  - 选 A 时，包的依赖项要设成编译期引用，插件输出里不带 `Inkeys.Plugin.dll`。
- **模板包（`Inkeys.Plugin.Templates`）**：`dotnet new inkeys-plugin`，生成 `.csproj`（`net10.0`、`EnableDynamicLoading`、引用 `Inkeys.Plugin` 包）、`plugin.json`（`$schema` 指向 schema）、`Plugin.cs`、`Properties/launchSettings.json`（`--plugin-dev-dir "<布局目录>"`）、`AGENTS.md`（只有一行链接，指向网站的 AI 说明页，照 C++ 模板 `templates/cpp/PluginTemplate/AGENTS.md` 的写法）、`nuget.config`（加上本机包源）。
- **C# 版 Hello 必须与 C++ 版对等**：
  - 启动、就绪、退出三个回调。
  - 日志、路径、宿主信息、`Post`、定时器（每 2 秒一次，共 5 次后取消）。
  - 主栏两个按钮：`counter`（SVG 图标，切换选中、改文字）与 `pause`（PNG 图标，禁用 5 秒后恢复），点击回调里支持 `click-sleep.flag`。
  - 九种设置项（section、note、toggle、text、select、slider、integer、number、button），加上 `SetItemEnabled`、`SetItemDescription` 与改动、按钮两种事件。
  - 策略开关：`deny-annotation.flag`、`deny-button.flag`，每 0.5 秒轮询。
  - 故障开关：`fault-startup-throw`、`fault-crash`、`fault-failfast`、`fault-shutdown-hang`。其中 `fault-crash` 与 `fault-failfast` 在托管代码里的对应写法与宿主的反应都要实测（见第 5 节）。
- **文档**：写进网站 `D:\Project\Inkeys\website\docs\plugin\`（简中）。侧栏在 `docs/.vuepress/plume.config.ts` 第 171–220 行的 `/plugin/` 集合里。SDK 仓库只留 README 链接，C++ 部分已经这样做了：SDK 的 `docs/` 与 `AGENTS.md` 在工作区里已删除，README 指向 `https://www.inkeys.top/plugin/`。

## Findings

### 1. 现有清单、schema 与宿主判定

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/Plugin/Plugin.Manifest.cppm:38` | `enum class EntryType : std::uint8_t { Native, Dotnet, None };` |
| `Plugin.Manifest.cppm:75-78` | `Manifest` 只有 `entryType`、`entryWin32`、`entryX64`、`entryArm64` |
| `Inkeys/Inkeys/Plugin/Plugin.Manifest.cpp:288-313` | 解析 `entry`：`type` 只认 `native`/`dotnet`/`none`；只有 `Native` 读三个架构路径，并要求至少给出一个且通过 `IsSafeRelativePath` |
| `Inkeys/Inkeys/Plugin/Plugin.Catalog.cpp:136-139` | `None` → 无代码；`Dotnet && !managedSupported` → `Blocker::ManagedUnsupported` |
| `Inkeys/Inkeys/Plugin/Plugin.Catalog.cppm:24,38` | `HostEnvironment::managedSupported`；`Blocker::ManagedUnsupported` |
| `Inkeys/Inkeys/Plugin/Plugin.Host.cpp:102` | `environment.managedSupported = false;` |
| SDK `schema/plugin.schema.json:78-116` | `entry.type` 的 enum `["native","dotnet","none"]`；只为 `native` 加了 `anyOf required win32/x64/arm64` 的条件 |
| `.trellis/spec/native-desktop/plugin-host.md` 第 4、7 节 | “托管入口（`dotnet`）→ 显示‘此版本不支持’”；`entry.type` 的 `dotnet` 与 `none` 属于预留 |

- 加字段时要同步改的地方（`plugin-host.md` 与 SDK 规则）：`Plugin.Manifest.cppm/.cpp`（解析与路径安全检查）、`Plugin.Catalog.cpp`（入口文件存在性检查；托管入口不读 PE 机器类型，或者校验它是 AnyCPU / IL-only）、SDK `schema/plugin.schema.json`、网站 `docs/plugin/manifest.md`、无界面测试 `--plugin-only` 里的清单用例。

### 2. 本机 .NET SDK 实验（`%TEMP%\inkeys-codex\net10-test\Probe\`）

- `dotnet new classlib -f net10.0 -n Probe`：恢复成功，生成 `<TargetFramework>net10.0</TargetFramework>`、`ImplicitUsings`、`Nullable`。
- 把工程改成 `AllowUnsafeBlocks`、`EnableDynamicLoading`、`RollForward=Disable`，加入 `[GeneratedComInterface]`（`IInkeysString`、`IInkeysCallback`）、`[GeneratedComClass]`、`[UnmanagedCallersOnly]`，`dotnet build` 成功，0 警告。输出：`Probe.dll`、`Probe.deps.json`、`Probe.pdb`、`Probe.runtimeconfig.json`、`Probe.runtimeconfig.dev.json`。
- `Properties/launchSettings.json` 实验：
  - `{"commandName":"Executable","executablePath":"cmd.exe","commandLineArgs":"/c echo launch-ok $(TargetDir)"}` → 输出 `launch-ok C:\...\Probe\bin\Debug\net10.0\`。
  - `executablePath` 写 `$(ComSpec)` 与 `%ComSpec%` 都能启动 `cmd.exe`。
  - 只要存在 `launchSettings.json`，`dotnet run` 就默认用第一个配置，这时命令行传的 `-p:RunCommand=...` 被忽略。
- 一个坑：生成器输出目录放在工程目录里（例如 `CompilerGeneratedFilesOutputPath=gen`）时，这些文件会被当作源码再编译一遍，报 `CS0579` 重复特性。
- 本机目标包：`C:\Program Files\dotnet\packs\Microsoft.NETCore.App.Ref\{8.0.34, 10.0.16, 11.0.1}`、`Microsoft.WindowsDesktop.App.Ref\{8.0.34, 10.0.16, 11.0.1}`。
- 未验证：SDK 11 新建解决方案时默认生成 `.slnx` 还是 `.sln`；`dotnet new` 模板包的打包与安装（`dotnet pack` 一个 `PackageType=Template` 的工程，再 `dotnet new install <nupkg>`）。

### 3. 对照：C++ SDK 现有的开发者流程（SDK 仓库 `D:\Project\Inkeys\PlugIn\SDK`）

- 目录：`include\inkeys\plugin\{abi.h, plugin.hpp}`、`build\Inkeys.Plugin.{props,targets}`、`schema\{plugin,settings}.schema.json`、`samples\cpp\Hello\`、`templates\cpp\PluginTemplate\`（含 `AGENTS.md`、`Plugin.cpp`、`.sln`、`.vcxproj`、`plugin.json`）。工作区里已删除 `AGENTS.md` 与 `docs\`（未提交），README 改为指向网站。
- `build/Inkeys.Plugin.props`：
  - `InkeysPluginSdkVersion` 0.2.0。
  - 架构子目录 `bin\{x86,x64,arm64}`。
  - 输出根 `$(SolutionDir)out\`。
  - 布局目录 `$(InkeysPluginOutRoot)$(Configuration)\$(InkeysPluginId)`。
  - 导入工程旁的 `Inkeys.Plugin.user.props`。
  - `InkeysDebugExe`：用户属性优先，其次 `$(INKEYS_DEBUG_EXE)`，并去掉引号。
  - 调试器配置：`LocalDebuggerCommand=$(InkeysDebugExe)`、`LocalDebuggerCommandArguments=--plugin-dev-dir "$(InkeysPluginLayoutDir)"`（不带结尾反斜杠）。
- `build/Inkeys.Plugin.targets`：
  - `InkeysPluginValidate`（`BeforeTargets=PrepareForBuild`）：要求定义了 `InkeysPluginId`、ID 合法、平台受支持、`plugin.json` 存在，并用正则核对 `"id": "<ID>"`。
  - `InkeysPluginLayout`（`AfterTargets=Build`）：复制 `plugin.json`、`icon.png`，把标了 `InkeysPluginContent=true` 的 `None` 项按相对路径复制（路径不在工程目录内就报错），DLL 与 PDB 复制到 `bin\<架构>\`，建 `Data\`，最后打印布局目录；没配 `InkeysDebugExe` 时给出提示。
- 模板 `AGENTS.md` 全文只有一段：指向 `https://www.inkeys.top/plugin/ai`（Markdown 原文在 `.../plugin/ai.md`）。
- 网站文档 `D:\Project\Inkeys\website\docs\plugin\`：`README.md`（概览）、`quick-start.md`、`samples.md`、`manifest.md`、`lifecycle.md`、`abi.md`、`safety.md`、`versioning.md`、`bar.md`、`settings.md`、`policy.md`、`ai.md`。侧栏分组为“开始 / 基础 / 宿主服务 / AI”（`plume.config.ts:189-218`）。“插件开发”目前只有简体中文（`navbar.ts:19` 的注释）。
- `ai.md` 开头写明“SDK 模板里的 `AGENTS.md` 指向的就是本页”，正文的规则都是 C++ 视角（`abi.h`、`plugin.hpp`、`INKEYS_PLUGIN_ENTRY`）。

### 4. 对照：ClassIsland 的 C# 插件开发体验（父任务 `research/classisland-plugin-system.md`）

- SDK 即 NuGet 包 `ClassIsland.PluginSdk`：内容是对 `ClassIsland.Core` 的引用加一个打包 targets，版本号与宿主发行版同号（第 4 节，第 163–165 行）。
- 模板 `ClassIsland.PluginTemplate2`：
  - 对 SDK 包写 `<ExcludeAssets>runtime; native</ExcludeAssets>`，插件输出不带宿主程序集，运行时落到宿主那份，类型与宿主同一（第 85 行）。
  - `Properties/launchSettings.json` 用 `-epp $(TargetDir)` 把生成输出目录作为外部插件目录启动宿主（第 66 行）。
- 打包：`dotnet publish -p:CreateCipx=true` 把 `$(OutputPath)` 压成 `.cipx`，缺清单时报 `CISDK0001`（第 31–32、390 行）。另有命令行工具 `cipx`，可以把旧版工程迁移到 `net10.0`（第 172 行）。
- 加载：每个插件一个不可卸载的 `AssemblyLoadContext`。解析顺序依次是：几个强制共享的程序集 → 依赖插件的上下文 → `AssemblyDependencyResolver` → 回落默认上下文。入口是“直接基类为 `PluginBase` 或带 `[PluginEntrance]`”的第一个导出类型（第 2 节）。
- 可借鉴的点：SDK 用一个 NuGet 包分发并自带 targets；模板自带调试启动配置；开发期用命令行参数直接加载生成输出；“布局 = 生成输出目录”。
- 不能照搬的点：ClassIsland 的插件直接拿到宿主的 `IServiceCollection` 与托管类型；Inkeys 的边界是原生 COM 风格接口（`abi.h`），C# SDK 只是对这套接口的封装（`prd.md` C4：“插件作者不需要直接写互操作代码”）。

### 5. C# 版 Hello 要覆盖的能力清单（以 SDK 工作区 `samples/cpp/Hello/Hello.cpp` 为准）

| 能力 | C++ 版做法（`Hello.cpp`） | C# 版要点 |
| --- | --- | --- |
| 生命周期 | `OnStartup` / `OnReady` / `OnShutdown(context.deadlineMs)` | 同名虚方法；启动回调里抛异常 → 返回失败 HRESULT → 宿主标为出错 |
| 日志、路径、宿主信息 | `Log().Info`、`PluginDirectory()`、`DataDirectory()`、`GetHostVersion()`、`Language()` | 属性或方法 |
| 任务与定时器 | `Post(lambda)`；`SetTimer(2000, true, …)` 共 5 次后 `CancelTimer`；`kPauseMs` 一次性定时器 | `Post(Action)`、`SetTimer(TimeSpan, repeat, Action)` 返回句柄；是否另外提供绑定到工作线程的 `SynchronizationContext` / `TaskScheduler`，让 `await` 回到工作线程，需要设计 |
| 主栏组件 | `RegisterBarComponent("counter", "Hello 计数", "Hello", 说明, "icons/counter.svg", 点击回调)`；`pause` 用 `icons/pause.png`；`SetSelected`、`SetLabel`、`SetEnabled` | 同样两个按钮，图标文件随包（`InkeysPluginContent`） |
| 点击睡眠 | `click-sleep.flag` 时点击回调里 `Sleep(5000)` | `Thread.Sleep(5000)`，验证主栏不被卡住 |
| 设置项（九种） | `settings.json`：section ×3、note、toggle `greeting-enabled`、text `greeting`、select `mode`、slider `speed`、integer `count`、number `ratio`、text `last-test`、button `test`；`OnSettingChanged` / `OnSettingButton`；`SetSettingEnabled`、`SetSettingDescription`、`SetSettingString` | `settings.json` 可以与 C++ 版共用同一份内容 |
| 策略开关 | `DenyFeature(INKEYS_FEATURE_ANNOTATION_ENTER, 原因)`、`DenyBarButton(组件ID, 原因)`；`deny-annotation.flag`、`deny-button.flag`（内容是组件完整 ID，空则 `Inkeys.Bar.Clean`），每 0.5 秒轮询；`PolicyToken` 析构或 `Revoke()` 即解除 | 凭据对象实现 `IDisposable`；终结器里不要调用宿主（线程不确定） |
| 故障开关 | `fault-startup-throw`（抛 C++ 异常）；`fault-crash`（向空指针写）；`fault-failfast`（`__fastfail(7)`）；`fault-shutdown-hang`（`Sleep(60000)`） | 需要实测：托管代码里的空指针写会变成 `NullReferenceException`，被 SDK 或 CCW 接住，变成“回调返回失败”，不会走到宿主的 SEH 隔离；要制造原生访问冲突得调用原生函数指针。`Environment.FailFast` 对应快速失败。插件自建线程上的未处理异常要靠引导程序集的 `ExceptionHandling.SetUnhandledExceptionHandler` 归因（见 `dotnet-hosting.md` 6.3）。验收清单可能需要增加“托管线程未处理异常”一项 |
| 清单 | `"entry": {"type":"native", "win32": "bin/x86/Hello.dll", …}`，`sdk` 0.2.0，`settings` | `"entry": {"type":"dotnet", "assembly": …}`（字段名待定） |

- SecRandom 闪抽插件只需要其中一部分：一个按钮、`SetEnabled`、定时器、异步 IPC（见 `secrandom-integration.md`）。

### 6. 目录结构建议（SDK 仓库 `dotnet/`）

```
dotnet\
  Inkeys.Plugin.slnx（或 .sln）
  Directory.Build.props        版本号（与 InkeysPluginSdkVersion / 接口版本对齐）、Nullable、TreatWarningsAsErrors 等
  src\
    Inkeys.Plugin\             运行时库：abi.h 的 [GeneratedComInterface] 映射（internal）、PluginBase、BarComponent、
                               Settings、PolicyToken、日志/路径/任务封装；net10.0
      build\Inkeys.Plugin.props / .targets   打进 NuGet 包的 build\ 目录
    Inkeys.Plugin.Templates\   dotnet new 模板包（PackageType=Template）
      content\InkeysPlugin\    .template.config\template.json、*.csproj、plugin.json、Plugin.cs、
                               Properties\launchSettings.json、AGENTS.md、nuget.config、icons\
  samples\Hello\               C# 版 Hello（引用 src 工程或本机包）
  artifacts\packages\          dotnet pack 的输出（加入 .gitignore），作为本机包源
```

- 引导程序集（宿主一侧，负责 `[UnmanagedCallersOnly]` 入口、建加载上下文、设未处理异常处理器）放在哪里需要决定：
  - 放主仓库：随 `InkeysRepo.sln` 生成并嵌进 exe，与 `PptCOM.csproj` 被 `Inkeys.vcxproj` 依赖、`PptCOM.dll` 作为资源嵌入的做法相同（`Inkeys.rc:174`）。用户规则要求优先构建 `InkeysRepo.sln`；这样一来，生成主工程需要 .NET 10 目标包，本机已具备。
  - 放 SDK 仓库：主仓库经子模块或目录联接引用它（与 `Inkeys/additional/InkeysPluginSDK/` 现在的做法相同）。
- `plugin.json` 的 `$schema` 路径：C++ 模板写的是相对路径 `../../../schema/plugin.schema.json`。NuGet 安装后的工程不在 SDK 仓库里，可以改成网站上的绝对地址，或者由包把 schema 带到工程旁边（未研究）。

### 7. 本机包源与安装

- 裁定（`prd.md` Part B）：NuGet 包与模板包都在本机生成，不发布。可以这样用：
  - `dotnet pack` 输出到 `dotnet\artifacts\packages\`。
  - 插件工程旁放 `nuget.config`，加 `<add key="inkeys-local" value="…\artifacts\packages" />`；或者让用户执行一次 `dotnet nuget add source`。
  - 模板：`dotnet new install <模板 nupkg 路径>`，之后 `dotnet new inkeys-plugin -n MyPlugin --id example.myplugin`。
- 主仓库根目录有 `NuGet.config`（没有展开看内容）；本机访问 `api.nuget.org` 会被跳转到 `nuget.azure.cn` 镜像（下载 SecRandom 包时看到的现象）。

## External References

- 父任务 `research/classisland-plugin-system.md` — ClassIsland 插件包、加载、模板与 SDK 的细节，带源码行号。
- [dotnet new 自定义模板（Learn）](https://learn.microsoft.com/dotnet/core/tools/custom-templates) — 模板包结构（本次没有抓取正文，按常识列出，未证实细节）。
- [launchSettings.json / dotnet run（Learn）](https://learn.microsoft.com/dotnet/core/tools/dotnet-run) — 启动配置（行为以本机实验为准）。

## Related Specs

- `.trellis/spec/native-desktop/plugin-host.md` — 第 3.2 节（清单规则）、第 3.6 节（`--plugin-dev-dir`）、第 4 节（`dotnet` 入口）、第 7 节（预留）。
- `D:\Project\Inkeys\website\docs\plugin\manifest.md`、`ai.md` — 加托管入口字段与 C# 规则时要改的文档。

## Caveats / Not Found

- 未实测：Visual Studio F5 对 `launchSettings.json` 里 `$(...)` 与 `%...%` 的展开；模板包的打包与安装；`.slnx` 默认行为。
- 方案 A/B 与引导程序集放在哪里都是待裁定事项，本文只列出事实与代价。
- C# 版的故障开关在宿主上会有什么表现，需要等宿主实现之后实测。
- 网站侧的 C# 文档结构（单独分组还是在现有页面里分语言叙述）尚未讨论。
