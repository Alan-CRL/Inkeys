# Research: Inkeys 现状调查（为插件框架定方向）

- **Query**: 五个待插件化的内置功能（PPT 联动、DDB、快捷方式保障、自动更新、超级置顶）现在怎么实现；工程与二进制约束；启动/退出序列；可供插件接入的内部接缝；既有规划文档。
- **Scope**: internal（只读代码与 `.trellis` 文档；未联网）
- **Date**: 2026-12-12
- **基线**: 分支 `feature/plugin`，HEAD `7ce6053f`。行号按该提交；路径相对仓库根。
- **标注**: 未特别说明的条目均为直接读到的代码事实；“推断”表示由代码事实推出但没有直接证据；“未找到”表示检索后没有命中。

---

## A. 工程与二进制约束

### 结论

1. 主产品是**单个 `Inkeys.exe`**（C++20，含 134 个 `.cppm` 模块文件，v143，静态 CRT `/MT`，Unicode，Windows 子系统）。Debug 配置同样用 `/MT`（不是 `/MTd`），并取消定义 `_DEBUG`。全部第三方库经 vcpkg 静态 triplet 链接进 exe。
2. `PptCOM.dll`（C#，.NET Framework 4.0，AnyCPU，Library）与 `DesktopDrawpadBlocker.exe` 都作为**资源嵌入 `Inkeys.exe`**，运行时释放到磁盘。发布包与更新包里只有 `Inkeys.exe`（外加 pdb）。
3. 平台为 Win32 / x64 / ARM64 三种。Release 链接的最低系统版本：Win32 与 x64 为 6.01（Win7），ARM64 为 6.02。源码与规范里多处保留 Win7 回退路径。
4. `Inkeys.vcxproj` 与 `PptCOM.csproj` 之间**没有工程依赖，也不会自动复制**：改了 C# 要手动重建并把 DLL/TLB 拷到 `Inkeys/`，再构建 native。`Inkeys.exe` 没有任何导出符号或对外头文件。
5. 进程内已承载 CLR v4（通过免注册 COM 清单激活）。

### 证据

| 位置 | 内容 |
| --- | --- |
| `InkeysRepo.sln:6-16` | 四个工程：`Inkeys`（vcxproj）、`PptCOM`（csproj）、`PptCOM.Tests`（csproj）、`InkeysHeadlessTests`（vcxproj，依赖 Inkeys）；另有只放文件的 `I18n` 文件夹 |
| `InkeysRepo.sln:45-50` | 方案配置：Debug/Release × ARM64/Win32/x64 |
| `InkeysRepo.sln:74-85` | 任意方案配置下 PptCOM 都映射到 `Release|Any CPU` |
| `InkeysRepo.sln:71-73, 92-94` | 两个测试工程在 Release 下不参与构建 |
| `Inkeys/Inkeys.vcxproj:41-45` | `ConfigurationType=Application`、`PlatformToolset=v143`、`CharacterSet=Unicode`、`UseDebugLibraries=false`（六个配置相同，见 `:47-80`） |
| `Inkeys/Inkeys.vcxproj:37` | `WindowsTargetPlatformVersion=10.0.26100.0` |
| `Inkeys/Inkeys.vcxproj:185, 226, 266, 304, 344, 385` | 六个配置的 `RuntimeLibrary` 全是 `MultiThreaded` |
| `Inkeys/Inkeys.vcxproj:182, 223, 341` | `UndefinePreprocessorDefinitions=_DEBUG` |
| `Inkeys/Inkeys.vcxproj:190, 195` | `LanguageStandard=stdcpp20`、`ScanSourceForModuleDependencies=true` |
| `Inkeys/Inkeys.vcxproj:198, 209` | `SubSystem=Windows`；`DelayLoadDLLs=Magnification.dll` |
| `Inkeys/Inkeys.vcxproj:208, 288, 368` | `MinimumRequiredVersion`：Release\|Win32 6.01、Release\|x64 6.01、Release\|ARM64 6.02（三个 Debug 配置未设） |
| `Inkeys/Inkeys.vcxproj:123, 1505` | `GenerateManifest=false`；清单项只有 `..\PptCOM\PptCOM.manifest` |
| `Inkeys/Inkeys.vcxproj:1355-1356` | `exe\DesktopDrawpadBlocker.exe`、`PptCOM.dll` 作为 `None` 项登记 |
| `Inkeys/Inkeys.rc:158, 166, 174` | `IDR_EXE4 EXE "exe\\DesktopDrawpadBlocker.exe"`；`IDR_RT_MANIFEST1 RT_MANIFEST "..\\PptCOM\\PptCOM.manifest"`；`IDR_DLL1 DLL "PptCOM.dll"` |
| `Inkeys/resource.h:24-25` | `IDR_RT_MANIFEST1=221`、`IDR_DLL1=222` |
| `Inkeys/Inkeys.rc:204` | 版本资源 `StartupHandoffProtocol="1"`（启动交接协议标记） |
| `Inkeys/IdtMain.h:23-25` | 注释“最低兼容 Windows 7 sp0”；`_WIN32_WINNT` 定义被注释掉 |
| `Inkeys/IdtMain.cpp:283-288` | Win7 用户需装 KB2670838 的提示文案 |
| `Directory.Build.props:7-23`、`VcpkgTriplets/arm64-windows-static-v143.cmake` | 三个平台都用自定义静态 triplet：`VCPKG_CRT_LINKAGE static`、`VCPKG_LIBRARY_LINKAGE static` |
| `vcpkg.json` | 依赖 freetype、openssl、cpp-httplib、jsoncpp、libcuckoo、lunasvg、magic-enum、concurrentqueue、unordered-dense、msgpack、spdlog、abseil |
| `PptCOM/PptCOM.csproj:8, 11, 20, 29` | `OutputType=Library`、`TargetFrameworkVersion=v4.0`、`PlatformTarget=AnyCPU`、`RegisterForComInterop=false` |
| `PptCOM/PptCOM.csproj:49-56` | 引用 Office Interop 15.0，`EmbedInteropTypes=True` |
| `PptCOM/PptCOM.csproj:64-67` | 构建后 `TlbExp.exe` 导出 `PptCOM.tlb`；注释写明“构建不再覆盖 Inkeys 中的本地文件” |
| `PptCOM/PptCOM.manifest:7-13` | `clrClass`，clsid `{C44270BE-9A52-400F-AD7C-ED42050A77D8}`，`threadingModel="Both"`，`runtimeVersion="v4.0.30319"` |
| `PptCOM/App.config` | `supportedRuntime version="v4.0"` |
| `git ls-files` | `Inkeys/PptCOM.dll`、`Inkeys/PptCOM.tlb`、`Inkeys/exe/DesktopDrawpadBlocker.exe` 是入库的二进制 |
| `.trellis/spec/native-desktop/build-and-compatibility.md:14, 30` | 两工程间的方案依赖与 ProjectReference 已移除，托管源码变化后须手动同步 DLL/TLB |
| `.github/workflows/build-windows.yml:185-210, 438-450, 484` | CI 先单独构建 PptCOM 并上传 DLL/TLB，native 作业下载到 `Inkeys/` 再构建，并校验 exe 内嵌 DLL |
| `.github/workflows/build-windows.yml:720-740, 748-754, 809` | 发布产物为 `Inkeys.exe`（加 pdb）；更新包 zip 只压入 `Inkeys.exe`；版本信息里 `representation` 为 `Inkeys.exe` |
| `Build/ARM64/Debug/`（本机构建目录） | `Inkeys.exe`、`PptCOM.dll`（运行时释放）、子目录 `Inkeys\{Config,Logs,Memory,Save,AutoSave}` |

运行期在 exe 旁出现的文件与目录（由代码路径得出）：

| 路径 | 来源 |
| --- | --- |
| `PptCOM.dll` | `IdtMain.cpp:3880-3882` 从资源 222 校验并释放 |
| `Inkeys\Config\main.json` | `Other.Config.cpp:1268-1271` |
| `Inkeys\Logs\` | `Log.h:35` |
| `Inkeys\Save\Ink\`、`Inkeys\Memory\device-performance.json` | `IdtMain.cpp:4423, 4432` |
| `Inkeys\Plugin\DesktopDrawpadBlocker\{DesktopDrawpadBlocker.exe, interaction_configuration.json, start_up.signal}` | `IdtMain.cpp:2552-2553`、`IdtPlug-in.cpp:1934-1953`、`IdtConfiguration.cpp:436`、`Setting.cpp:1413` |
| `installer\{update.json, <新版>.exe}` | `Net.Update.cpp:364-397` |
| `superTop_try.signal`、`IdtRootCheck<时间戳>`（临时） | `IdtMain.cpp:3190, 2648` |

---

## B. 五个待插件化的内置功能

### B4. PPT 联动（PptCOM）

**结论**

- 加载方式是**免注册 COM + 进程内 CLR**：启动时把内嵌的 `PptCOM.dll` 校验后释放到 exe 目录，用内嵌清单（资源 221）建激活上下文并激活，再 `LoadLibraryW`；之后 C++ 用 `#import "PptCOM.tlb"` 生成的智能指针 `CreateInstance`。不是 CLR 宿主 API，也不是注册表注册。
- 接口是三个 `InterfaceIsIUnknown` 接口：`IPptCOMServer`（14 个方法）、`IPptCOMSessionState`（会话快照与按场次退出）、`IPptCOMLogging`（日志回调指针）。页码通过**裸指针共享**：C++ 把 `PptInfoState.TotalPage/CurrentPage` 与退出信号的地址传给托管侧，托管侧直接写。
- 数据流：托管 `PptComService()` 循环（阻塞在 C++ 的 `GetPptState` 线程里）写页码与描述符 → C++ `PptInfo` 线程轮询 `GetSlideShowState` JSON → 建立/结束本地会话 → 发布 Draw3 呈现目标 → Draw3 呈现成功后推进 `PptInfoStateBuffer` → 发布给翻页控件 UI。UI 的翻页/结束命令经一条业务队列回到 `PPTLinkageMain` 线程，再调 COM。
- 多来源优先级在托管侧：扫描 ROT，给每个候选 Application 打 0–3 分，最高分者胜出；当前绑定对象分数更低且不是同一份文稿时才重绑。
- 已有 WPS 分支（ProgID、进程名、文件扩展名、`Active` 返回值差异）；其他放映软件的分支**未找到**。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/IdtMain.cpp:3576` | 主线程 `CoInitializeEx(NULL, COINIT_MULTITHREADED)` |
| `Inkeys/IdtMain.cpp:3880-3882` | `EnsureVerifiedEmbeddedResourceFile(globalPath + L"PptCOM.dll", L"DLL", MAKEINTRESOURCE(222))` |
| `Inkeys/IdtMain.cpp:591-600` | 该函数：已有文件与内嵌资源一致则复用，否则原子发布后再校验；返回的只读句柄持有到 `LoadLibrary` 返回 |
| `Inkeys/IdtMain.cpp:3890-3910` | `ACTCTX`（`ACTCTX_FLAG_RESOURCE_NAME_VALID|HMODULE_VALID`，资源 221）→ `CreateActCtx` → `ActivateActCtx` → `LoadLibraryW(pptComPath)` |
| `Inkeys/IdtMain.cpp:3916-3940` | 任一步失败即致命启动失败 `0xD005`，程序退出（**即使 PPT 助手开关关闭也会执行这段加载**） |
| `Inkeys/IdtMain.cpp:4778-4781` | 退出时 `FreeLibrary` → `DeactivateActCtx` → `ReleaseActCtx` → `CoUninitialize` |
| `Inkeys/IdtPlug-in.cpp:318-320` | `#import "PptCOM.tlb"`、`IPptCOMServerPtr PptCOMPto` |
| `Inkeys/IdtPlug-in.cpp:323-339` | 服务槽 `Get/Set/ResetPptComSnapshot`，`pptComSlotSm` 保护，每次变更递增 `pptComGeneration` |
| `Inkeys/IdtPlug-in.cpp:454-536` | `CheckPptCom`：`CreateInstance(_uuidof(PptCOMServer))` → `SetConsoleOutputEnabled` → 注册日志回调 → `CheckCOM()` → `Initialization(&TotalPage, &CurrentPage, GetOffSignalInteropPointer())` |
| `Inkeys/IdtPlug-in.cpp:352-377, 382-408` | `PptComLogCallback`（`__stdcall`，任意托管线程可调）与经 `IPptCOMLogging::SetLogCallback(__int64)` 的注册 |
| `Inkeys/IdtPlug-in.cpp:604-657` | `GetPptState` 线程：循环 `CheckPptCom` → `pptCom->PptComService()`（阻塞直到绑定结束或退出）→ 复位服务槽 → 约 2 秒后重试 |
| `Inkeys/IdtPlug-in.cpp:659-742` | `NextPptSlides / PreviousPptSlides / EndPptShow / ViewPptShow`：取快照后直接调 COM，`_com_error` 被吞掉 |
| `Inkeys/IdtPlug-in.cpp:745-751` | `QueryPptSessionApi`：`QueryInterface(__uuidof(IPptCOMSessionState))` |
| `Inkeys/IdtPlug-in.cpp:1047-1598` | `PptInfo` 线程：读 `GetSlideShowState(afterRevision)` JSON（`:1155`），旧 DLL 回退 `GetPresentationDescriptor`（`:1184`）；会话开始（`:1284-1308`）、结束（`EndSession`，`:1091-1117`）；判定 WPS（`:1299`） |
| `Inkeys/IdtPlug-in.cpp:1419, 1442` | `PublishPrimaryPresentationTarget(...)` 把页目标交给 Draw3 |
| `Inkeys/IdtPlug-in.cpp:1494, 1561` | 推进 `PptInfoStateBuffer`；`Inkeys::UI::Ppt::PublishPageState(page, total, revision, mode)` |
| `Inkeys/IdtPlug-in.cpp:1301, 1303-1304` | 会话开始时 `UI::Ppt::PublishSession`、`UI::Bar::PublishPptStatusIndicator`、`UI::Freeze::SetPresentationActive(true)` |
| `Inkeys/IdtPlug-in.cpp:1600-1808` | `PPTLinkageMain`：`UI::Ppt::Initialize({...回调})`；按 `config.PlugIn.PPTHelper.Enable` 决定是否起 `GetPptState`（`:1631-1634`）；起 `PptInfo`；随后作为业务队列消费者循环（`:1645-1768`） |
| `Inkeys/IdtPlug-in.cpp:1609-1616, 1636-1643` | UI → 业务的回调只做 `QueuePptUiBusinessCommand(...)` 入队 |
| `Inkeys/IdtPlug-in.cpp:1812-1879` | `IsPowerPointRunAsAdminSet`：查注册表 AppCompat Layers 里 `powerpnt.exe` / `ksolaunch.exe` 的 `RUNASADMIN` |
| `Inkeys/IdtPlug-in.h:33-38` | `PptInfoStateStruct { int CurrentPage, TotalPage; }`，`PptInfoState` 与 `PptInfoStateBuffer` |
| `Inkeys/IdtMain.cpp:4587-4588` | `pptLinkageThread = jthread(PPTLinkageMain)`（主循环前最后一个线程） |
| `PptCOM/PptCOM.cs:72-100` | `IPptCOMServer`（GUID `65F6E9C1-…`）：`Initialization(int*, int*, int*)`、`CheckCOM`、`PptComService`、`SlideNameIndex`、`GetPptHwnd`、`GetSlideShowAnnotationTool`、`ExitSlideShowAnnotationTool`、`NextSlideShow(bool)`、`PreviousSlideShow`、`EndSlideShow`、`ViewSlideShow`、`ActivateSildeShowWindow`、`SetConsoleOutputEnabled(bool)`、`GetPresentationDescriptor` |
| `PptCOM/PptCOM.cs:103-110` | `IPptCOMSessionState`（GUID `D7A63F98-…`）：`GetSlideShowState(long afterRevision)`、`EndSlideShowIfSession(long)` |
| `PptCOM/PptCOM.cs:114-121` | `IPptCOMLogging`（GUID `3B50033A-…`）：`SetLogCallback(long)` |
| `PptCOM/PptCOM.cs:123-126` | `PptCOMServer` 实现三接口，`ClassInterfaceType.None` |
| `PptCOM/PptCOM.cs:242-246` | `CheckCOM()` 返回常量 `"20261209a"` |
| `PptCOM/PptCOM.cs:1503-1555` | `PptComService()`：`while (*offSignal == 0)`；事件驱动的观察 + 约 500ms 一次的 `MaintainBinding()`；绑定丢失即返回 |
| `PptCOM/PptCOM.cs:830-856` | 候选 ProgID：`PowerPoint.Application`、`KWPP.Application`、`Wpp.Application`、`WPP.Application` |
| `PptCOM/PptCOM.cs:870-879` | 兜底 CLSID 名字对象两项 |
| `PptCOM/PptCOM.cs:809-829` | 文稿扩展名判断，含 WPS 的 `.dps`、`.dpt` |
| `PptCOM/PptCOM.cs:971-1234` | `ScanActivePowerPoint`：枚举 ROT；按 COM 身份去重；计分 |
| `PptCOM/PptCOM.cs:1108-1153` | 计分：有 `ActivePresentation`=1；有 `SlideShowWindow`=2；放映窗口 `Active`（PowerPoint 返回 -1，WPS 可能返回 `true`）或前台进程属于该放映（`IsSlideShowWindowActive`）=3 |
| `PptCOM/PptCOM.cs:782-796` | WPS 跨进程判定：前台进程名以 `wps` 开头且放映进程名以 `wpp` 开头视为同一来源 |
| `PptCOM/PptCOM.cs:1170-1180` | 只在 `currentPriority > highestPriority` 时替换最佳项（同分保留先枚举到的） |
| `PptCOM/PptCOM.cs:1235-1274` | `MaintainBinding`：无绑定则绑定最佳项；有绑定时仅当 `bestPriority > targetPriority`、不是同一 COM 对象、且 `ShouldKeepCurrentBindingForSamePresentation` 为假才重绑 |
| `PptCOM/PptCOM.cs:736-751` | “同一份文稿”判断：放映窗口 HWND 相同，或 `FullName` 相同（忽略大小写） |
| `PptCOM/PptCOM.cs:925-948` | `BindEvents`：自建事件连接；失败则保持轮询 |
| `PptCOM/ManagedLog.cs:17-43` | 托管侧把 64 位整数还原为函数指针并回调（.NET 4.0 非泛型重载） |
| `Other.Config.cppm:832-859` | 配置组 `PlugIn.PPTHelper`：`Enable`、`AutoTakeOver*`、`IdleFade*`、`MemoryWidgetPosition`、`Show*`、各位置与缩放、`Tentative.EnablePageButtonLongPress` |
| `.trellis/spec/ppt-interop/index.md:20-36` | 端到端数据流文字版 |

线程模型：`IdtPlug-in.cpp` 内没有 `CoInitializeEx` 调用（检索无命中）；`GetPptState`、`PptInfo`、`PPTLinkageMain` 三个线程使用同一个接口指针。**推断**：它们依赖主线程建立的 MTA（隐式 MTA），清单里 `threadingModel="Both"` 与此相容。

### B5. DDB（DesktopDrawpadBlocker，悬浮窗拦截助手）

**结论**

- 可执行文件内嵌在 `Inkeys.exe`（资源 `EXE`/237），释放到 `<exe 目录>\Inkeys\Plugin\DesktopDrawpadBlocker\DesktopDrawpadBlocker.exe`。源码不在本仓库（设置页链接指向 `github.com/Alan-CRL/DesktopDrawpadBlocker`）。
- 启动：主线程在 I18n 就绪后同步调用 `StartDesktopDrawpadBlocker()`；设置页的启用/重启经设置业务队列执行。启动前校验目录不是重解析点、文件大小等于内嵌资源、SHA-256 等于代码里写死的值，然后 `ShellExecuteW`（可带 `runas`）。
- 通信方式是**一个 JSON 文件**：Inkeys 写 `interaction_configuration.json`，DDB 读取。关闭也靠这个文件（`~KeepOpen=false`），之后 Inkeys 轮询进程是否退出。没有管道、窗口消息或命令行参数。
- 主程序退出时没有显式关闭 DDB 的代码；文件里 `Mode=1`（注释：随宿主程序开启和关闭）与 `HostPath` 交给 DDB 自己处理。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/IdtMain.cpp:2552-2553` | `pluginPath = globalPath + L"Inkeys\\Plugin\\"` |
| `Inkeys/IdtMain.cpp:3861` | `if (!isolatedStartupFailure) StartDesktopDrawpadBlocker();` |
| `Inkeys/IdtPlug-in.cpp:1917-1990` | `StartDesktopDrawpadBlocker`：`Enable` 为假直接返回；建目录；文件不存在则 `ExtractResourceFile(..., L"EXE", MAKEINTRESOURCE(237))`；哈希不符且旧版在运行则写关闭指令并等最多 10 秒，再覆盖；未运行则写配置并启动 |
| `Inkeys/IdtPlug-in.cpp:1885-1915` | `LaunchVerifiedDesktopDrawpadBlocker(runAsAdmin)`：目录/文件属性、资源大小、SHA-256、未在运行 → `ShellExecuteW(nullptr, runAsAdmin ? L"runas" : nullptr, exe, ...)` |
| `Inkeys/IdtConfiguration.h:19-37` | `DdbInteractionSetListStruct`：`DdbEdition="20261019a"`、`DdbSHA256="8ca39cfc…"`、`mode`（0 独立 / 1 随宿主开关 / 2 随宿主关闭）、`hostPath`、`restartHost` |
| `Inkeys/IdtConfiguration.cpp:394-430` | `CaptureDdbInteractionJson(change, close)`：`SleepTime`、`Mode.{Mode,HostPath,RestartHost}`、`Intercept.*`（17 项）、`~ConfigurationChange`、`~KeepOpen` |
| `Inkeys/IdtConfiguration.cpp:432-466` | `WriteDdbInteractionJson` 写 `pluginPath + L"DesktopDrawpadBlocker\\interaction_configuration.json"` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:1362-1415` | 业务命令 `ConfigureDdb`：启用时写配置 → 释放/更新 exe → 启动；禁用时写关闭 JSON、取消自启项 `$Inkeys_DesktopDrawpadBlocker`、删 `start_up.signal` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:1416-1437` | `RestartDdb`（写关闭 JSON → 最多等 12.5 秒 → 写开启 JSON → 启动）、`WriteDdb` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:4950-5081` | 插件页 DDB 子页（开关、管理员运行、拦截项） |
| `Other.Config.cppm:863-887` | 配置组 `PlugIn.DesktopDrawpadBlocker`：`Enable`（默认 false）、`RunAsAdmin`、`SleepTime`（5000）、`Intercept.*` |
| `Inkeys/IdtMain.cpp:2404-2406` | 早期自检入口 `--ddb-disabled-preserve-test` |

DDB 进程内部如何读取该 JSON、如何感知宿主退出：**本仓库无源码，未找到**。

### B6. 快捷方式保障助手

**结论**

- 实现是 `ShortcutAssistantClass`（全局对象 `shortcutAssistant`），用 `IShellLinkW` + `IPersistFile` 读写桌面 `.lnk`。分“应用程序”与“白板”（带 `-Whiteboard` 参数与第二图标）两类。
- 调用时机两处：启动时主线程同步调用一次；设置页修改后经设置业务队列调用。没有后台周期检查。
- 配置在 `Application.Shortcut.*` 与 `Application.WhiteboardShortcut.*`（不在 `PlugIn` 组）。不涉及外部 exe。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/IdtPlug-in.h:72-86` | `ShortcutAssistantClass` 声明 |
| `Inkeys/IdtMain.cpp:3859` | `if (!isolatedStartupFailure) shortcutAssistant.SetShortcut();` |
| `Inkeys/IdtPlug-in.cpp:2111-2143` | `SetShortcut()`：枚举桌面 `.lnk` → 解析名称偏好（冲突时回退并 `config.Write()`）→ 分别保障两类 → `SHChangeNotify` |
| `Inkeys/IdtPlug-in.cpp:2078-2108` | `EnsureDesktopShortcut`：`correct` 时修正目标并把同类旧名改为新名（先建新再删旧）；`create` 时缺失即创建 |
| `Inkeys/IdtPlug-in.cpp:2027-2049, 2182-2195` | `CoCreateInstance(CLSID_ShellLink)` 读、写 |
| `Inkeys/IdtPlug-in.cpp:2012-2016` | 桌面目录取 `CSIDL_DESKTOP` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:1345-1361` | 业务命令 `CreateShortcut / EnsureShortcut`（worker 线程内自行 `CoInitializeEx`） |
| `Inkeys/Inkeys/Business/DesktopShortcut.h` | 名称预设、合法性、冲突判断（纯逻辑） |
| `Other.Config.cppm:630-641` | `Application.Shortcut.{NamePreset,CustomName,CorrectLnk,CreateLnk}` 与 `Application.WhiteboardShortcut.*` |
| `.trellis/spec/native-desktop/desktop-shortcuts.md:35` | 不读取 Inkeys2 的 `PlugIn.ShortcutAssistant` |

### B7. 自动更新

**结论**

- 全部步骤都在 `Inkeys.exe` 内，没有独立更新器：下载到的新版 `Inkeys.exe` 自己充当安装程序。
- 检查与下载：`AutomaticUpdate()` 线程。启动时在 PptCOM 就绪后分离启动（仅 `IDT_RELEASE` 构建），之后在同一线程里循环——成功后每 1800 秒再查一次，失败后 10 秒重试、最多连续 3 次；设置页可把状态改回 `UpdateObtainInformation` 触发立即检查，也可另起一个线程。
- 下载结果：`installer\<新版>.exe` 与 `installer\update.json`（版本、路径、MD5、SHA-256、旧文件名、是否强制）。只解压 zip 里与 `representation` 同名的那一个文件。
- 替换与重启分两次启动完成：**下一次启动**的根目录 exe 发现 `installer\update.json` → 校验 → 启动 installer 目录里的新 exe 并退出；新 exe 发现自己旁边的 `update.json` → 等旧进程退出 → 把自己复制到上级目录的临时文件、复核哈希、备份旧 `Inkeys.exe`、原子改名替换 → 启动根目录新 exe；失败则回滚并拉起旧版。这两段都位于 `wWinMain` 的单实例准入之后、SuperTop 之前。
- “readmini”是 `Inkeys::Config::ReadMini(paths, readOnly)`：只把给定点分路径的值从 `main.json` 读进一个 `Config` 实例，其余保持默认；`readOnly=true` 时不做旧布局迁移写盘。它不是独立的配置文件。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/IdtMain.cpp:3958-3963` | `#ifdef IDT_RELEASE` 下 `thread(AutomaticUpdate).detach()` |
| `Inkeys/Inkeys/Net/Net.Update.cpp:600-791` | `AutomaticUpdate()` 主循环；成功分支 `for (i = 1..1800) sleep 1s`（`:775-781`）；失败分支 10 秒（`:764-770`）；最多 3 次（`:615`） |
| `Inkeys/Inkeys/Net/Net.Update.cpp:645-699` | 已暂存且哈希、版本、频道、架构都相同时直接置 `UpdateRestart`，不重复下载 |
| `Inkeys/Inkeys/Net/Net.Update.cpp:730-734` | 强制更新下载完成后直接 `RestartProgram()` |
| `Inkeys/Inkeys/Net/Net.Update.cpp:346-596` | `DownloadNewProgram`：建 `installer\`（拒绝重解析点）→ 下载到暂存目录 → 只解出 `representation` 一项到内存再落盘 → MD5/SHA-256 → 写 `update.json`（`:533-542`）→ 原子改名 |
| `Inkeys/Inkeys/Net/Net.Update.Download.cpp:145-146` | 版本信息地址两个（`…/Inkeys/Version/version.json`） |
| `Inkeys/Inkeys/Net/Net.Update.cppm:53-68` | 状态枚举 `AutomaticUpdateStateEnum` 与全局 `AutomaticUpdateState` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:1441-1443, 3489-3705` | 设置页触发检查：业务命令 `StartAutomaticUpdate` 另起线程；多处把状态置回 `UpdateObtainInformation` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:1334-1344` | 改频道/架构/自动更新开关时清空 `installer\` |
| `Inkeys/IdtMain.cpp:3004-3167` | 根目录 exe 的启动分支：读 `installer\update.json` → 校验路径与哈希 → `TryStartupUpdate`（`IdtCommandPipe.h:248-260`：暂存版本不高于当前且非强制则不更新）→ 等其他实例退出（最多 20 秒）→ 回写 `old_name` → `StartWhiteboardReplacement(globalPath + path)` → `return 0` |
| `Inkeys/IdtMain.cpp:2749-3002` | installer 目录 exe 的启动分支：读同目录 `update.json` → 自身哈希与版本相符 → 等旧 exe 退出 → 复制到 `IKU` 临时文件并复核 → 备份为 `IKB` → `MoveFileExW` 替换 `Inkeys.exe` → 启动；失败回滚（`:2939-2947`）或拉起旧版（`:2960-3001`） |
| `Inkeys/IdtMain.cpp:251-261` | `StartWhiteboardReplacement`：带启动交接地拉起替代进程 |
| `Inkeys/IdtMain.cpp:423-425` | 退出时若 `AutomaticUpdateState == UpdateRestart`，重启意图记为 `Intent::UpdateRestart` |
| `Inkeys/Inkeys/Net/UpdatePathSafety.h` | `IsSafeUpdateExecutableName`、`IsSafeStagedUpdatePath`、`IsSafeUpdateHash` 等校验 |
| `Other.Config.cppm:623-629` | `Application.Update.{Enable,Channel,Architecture}`（`Channel` 是上报字段，默认 `"LTS"`） |
| `Other.Config.cppm:928`、`Other.Config.cpp:1148-1152, 1280-1301` | `ReadMini` 声明与实现（`ApplyDefaults(paths)` → 读文件 → `ApplyDocument(root, paths)`） |
| `Inkeys/IdtMain.cpp:2613, 2872, 2991` | 启动早期读 `Config.AllowMultipleInstances`（单实例准入、更新两条分支） |
| `Inkeys/IdtMain.cpp:3176` | 读 `PlugIn.SuperTop.Enable` |
| `Inkeys/IdtMain.cpp:3381-3391` | 读启动预览用的 12 项：`Experimental.Inkeys3.UI3.StartupPreview.{Enable,Effect,CachedStartupBarWidthDip,CachedStartupBarWidthDipCompact}`、`…UI3.{Debug.DelayWaitingOperations,ThemeMode,BackgroundOpacity,ContentOpacity,SizeMode}`、`UI.Bar.{Zoom2,UseTaskbarHeightAsScaleBase,StartupPlacement}` |

`installer\update.json` 在更新成功后由谁、何时删除：本次没有完整追到（见文末“未确认事项”）。

### B8. 超级置顶（SuperTop）

**结论**

- 目的是让最终进程的令牌带 **UIAccess**；`Inkeys.exe` 没有带 `uiAccess` 的应用清单，靠运行时改令牌实现。三段都是同一个 `Inkeys.exe`。
- 第一段（原进程，普通权限）：读到 `PlugIn.SuperTop.Enable` 且自身令牌无 UIAccess → 写 `superTop_try.signal`（30 秒内已有同文件视为上次失败，不再尝试并在稍后把开关关掉）→ `ShellExecuteExW` 以 `runas` 启动自己，命令行带 `-SuperTop=*…*`（内含原命令行、原进程 PID、实例占位句柄值、就绪事件名）→ 等就绪事件，收到后置“已接受”事件并 `exit(0)`；超时、取消或失败则提示并继续以无置顶方式启动。
- 第二段（helper，经 UAC 提升）：在 `wWinMain` 解析命令行时命中 `-SuperTop`，执行 `SurperTopMain` 后 `exit(0)`。它复制原进程的主令牌（保持非提升身份），模拟 winlogon 令牌后对该令牌 `SetTokenInformation(TokenUIAccess)`，再 `CreateProcessWithTokenW` 以挂起方式创建第三段，传递实例占位并完成启动交接，确认原进程退出。
- 第三段（最终进程，原用户身份 + UIAccess）：命令行带 `-SuperTopComplete` 与交接参数；`Launch::Adopt()` 接任单实例占位；到 SuperTop 阶段时令牌已有 UIAccess，跳过并置 `hasSuperTop=true`。
- `hasSuperTop` 目前只用于状态指示器与设置页说明文字；窗口服务的置顶逻辑不读它。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/IdtMain.cpp:3170-3329` | SuperTop 阶段全文；`:3176-3177` 读开关；`:3183` 条件；`:3190-3255` 30 秒重试判定；`:3316-3318` `LaunchSurperTop(...)`；`:3325` 删信号文件；`:3327` `hasSuperTop = tokenReady && hasUiAccess(tok_self)` |
| `Inkeys/IdtMain.cpp:3805-3809` | `SuperTopFailSignal` 为真时把 `config.PlugIn.SuperTop.Enable` 置 false 并写盘 |
| `Inkeys/SuperTop/IdtSuperTop.cpp:341-400` | `LaunchSurperTop`：建事件 `Local\Inkeys.SuperTop.Ready.<pid>.<tick>` 与 `.Accepted`；拼 `-SuperTop=*-CmdLine=?…? -UiAccess=1 -Permission=1 -Pid=… -InstanceLease=… -ReadyEvent=…*`；`ShellExecuteExW` `runas`；`WaitForMultipleObjects(…, 10000)`；成功则 `exit(0)` |
| `Inkeys/IdtMain.cpp:2582-2594` | 命令行解析：`-SuperTopComplete` 不进入转发命令行；`-SuperTop…` 调 `SurperTopMain(匹配段)` 后 `exit(0)` |
| `Inkeys/SuperTop/IdtSuperTop.cpp:164-336` | `SurperTopMain`：解析参数 → 取令牌（`usePermission` 0 自身 / 1 按 PID / 2 取 explorer 或 ctfmon 的非提升令牌）→ `GetWinlogonToken` + `SetUiAccessToken` → `CopyParentPresence` → `Handoff` → `RunTokenProgram(… "-SuperTopComplete " + 原命令行 + 交接参数 …)` |
| `Inkeys/SuperTop/IdtToken.h:67-82` | `GetProcessToken`：`OpenProcess` → `OpenProcessToken` → `DuplicateTokenEx(TokenPrimary)` |
| `Inkeys/SuperTop/IdtToken.h:148-230` | `GetWinlogonToken`：找同会话 `winlogon.exe`，复制模拟令牌并启用 `SE_ASSIGNPRIMARYTOKEN_NAME` |
| `Inkeys/SuperTop/IdtToken.h:305-319` | `SetUiAccessToken`：`SetThreadToken(winlogon)` → `SetTokenInformation(target, TokenUIAccess, TRUE)` → `RevertToSelf`（撤销失败即终止进程） |
| `Inkeys/SuperTop/IdtToken.h:254-304` | `RunTokenProgram`：`CreateProcessWithTokenW(…, CREATE_NEW_CONSOLE | CREATE_SUSPENDED, …)` → `handoff->Publish` → `ResumeThread` → `handoff->Wait` → `ConfirmParentExit` |
| `Inkeys/Launch/IdtSingleInstance.h:115-160, 200-252` | `Adopt()`、`CopyParentPresence`、`Handoff` |
| `Inkeys/IdtMain.cpp:3857`、`Setting.cpp:4933` | `hasSuperTop` 的两个读取点（除定义与赋值外检索无其他命中） |
| `Other.Config.cppm:860-862` | `PlugIn.SuperTop.Enable`（默认 false） |
| `Inkeys/IdtMain.cpp:2410-2412` | 自检入口 `--supertop-token-failure-test` |
| `.trellis/spec/native-desktop/single-instance-and-startup-handoff.md:20` | 三段式里两个 Ready 的先后合同 |

---

## C. 启动序列与退出

### 结论

- `wWinMain` 是一个约 2870 行的线性函数。顺序大致是：内部子进程与自检早退 → 路径 → 命令行解析（含 SuperTop helper 分支）→ 单实例准入与命令管道 → 目录权限探针 → 崩溃处理器 → 更新替换 → **SuperTop** → mini 配置 → **启动预览** → 日志 → COM → 显示器 → 完整配置 → I18n →“插件初始化”（快捷方式、DDB）→ PptCOM 加载 → 更新线程 → 渲染管线 → 字体 → 窗口服务 → Draw3 → 设置 → 线程 → 主循环。
- **早于 SuperTop** 时可用的设施只有：`globalPath/pluginPath`、命令行状态、单实例占位与命令管道、`Config::ReadMini`（只读）、崩溃处理器、系统消息框。日志、COM、完整配置、I18n、渲染管线都还没有初始化。SuperTop 分支成功时进程直接 `exit(0)`，不执行后续清理。
- **早于启动预览、晚于 SuperTop** 的窗口只有 `IdtMain.cpp:3331-3422` 这一小段（T0、DPI 感知、提前的显示器枚举、mini 配置）。启动预览打开时渲染管线在此处提前初始化。
- 现有“插件初始化”块在 I18n 之后、PptCOM 加载之前；里程碑名 `PluginsReady`。
- 退出与重启有集中入口：`SetOffSignal(1|2)`（`CloseProgram()` / `RestartProgram()` 包装）。它先建立 15 秒外部监督进程，再发布 `offSignal`；各线程轮询该值自行退出，主线程在主循环后按固定顺序 join 与释放。重启由监督进程（同一个 exe 的内部模式）拉起新实例。

### 启动阶段清单

| 序 | 阶段 | 位置 |
| --- | --- | --- |
| 0 | UI3 夹具与关机监督子进程早退 | `IdtMain.cpp:1939-1943` |
| 1 | 数十个 `--xxx-test` 自检参数早退 | `IdtMain.cpp:1962-2516` |
| 2 | `isolatedStartupFailure` 判定（内部故障注入子进程） | `IdtMain.cpp:2357` |
| 3 | 诊断对象预热 | `IdtMain.cpp:2519-2520` |
| 4 | 路径：`globalPath`、exe 名必须为可打印 ASCII、`pluginPath` | `IdtMain.cpp:2532-2556` |
| 5 | 命令行解析（按 `*` 分段）：`-Restart`、`-WarnTry`、`-CrashTry`、`-Whiteboard`、交接前缀、`-SuperTopComplete`、`-SuperTop…`（helper 分支在此执行并 `exit(0)`） | `IdtMain.cpp:2562-2598` |
| 6 | 单实例：`Launch::Adopt()` → `ReadMini({"Config.AllowMultipleInstances"}, true)` → `CommandPipe::Admit`（已有实例时转发白板请求后退出）→ `CommandPipe::server.Start` | `IdtMain.cpp:2600-2637` |
| 7 | 目录可写探针（不可写或在 Program Files 下则提示退出） | `IdtMain.cpp:2641-2679` |
| 8 | `CrashHandler::Initialize()` | `IdtMain.cpp:2681-2684` |
| 9 | 程序与系统架构、系统版本 | `IdtMain.cpp:2686-2746` |
| 10 | 更新：installer 分支、根目录分支 | `IdtMain.cpp:2748-3168` |
| 11 | **SuperTop 阶段** | `IdtMain.cpp:3170-3329` |
| 12 | 启动 T0；`--startup-preview-*` 参数 | `IdtMain.cpp:3332-3362` |
| 13 | `EnsureProcessDpiAwareness()`；有触摸设备时提前 `Display::Initialize()` 以确定大屏默认值 | `IdtMain.cpp:3364-3379` |
| 14 | 启动 mini 配置 `ReadMini({…12 项…})`；建立启动进度跟踪器；报告 `SuperTopCrossed`、`MiniConfigRead` | `IdtMain.cpp:3380-3414` |
| 15 | **启动预览**：`RenderPipeline::Initialize()`（提前）→ 计算几何 → `StartupPreview::Start(options)` | `IdtMain.cpp:3423-3518` |
| 16 | 用户 ID | `IdtMain.cpp:3520-3524` |
| 17 | 日志 `Inkeys::Log::Start(session)`（阈值先用 Info） | `IdtMain.cpp:3526-3562` |
| 18 | `CoInitializeEx(COINIT_MULTITHREADED)` | `IdtMain.cpp:3576-3590` |
| 19 | 显示器信息 | `IdtMain.cpp:3593-3603` |
| 20 | 完整配置 `config.ReadAll()`；把各项偏好下发给 Draw3 Host、日志（`Log::ApplyConfig`）、UI3；`config.Write()`；`configOnce = config` | `IdtMain.cpp:3606-3786` |
| 21 | 开机自启、崩溃处理方式；SuperTop 失败时关开关 | `IdtMain.cpp:3789-3810` |
| 22 | 进程调度档位；显示订阅 | `IdtMain.cpp:3822-3845` |
| 23 | I18n `I18n::load(...)` | `IdtMain.cpp:3847-3854` |
| 24 | “插件初始化”：SuperTop 状态指示器、`shortcutAssistant.SetShortcut()`、`StartDesktopDrawpadBlocker()`；里程碑 `PluginsReady` | `IdtMain.cpp:3855-3864` |
| 25 | PptCOM：校验释放 DLL → 激活上下文 → `LoadLibraryW`；里程碑 `PptComReady` | `IdtMain.cpp:3866-3945` |
| 26 | 更新线程（仅 `IDT_RELEASE`） | `IdtMain.cpp:3958-3963` |
| 27 | `RenderPipeline::Initialize()` | `IdtMain.cpp:3965-3986` |
| 28 | 字体集合 | `IdtMain.cpp:3987-4084` |
| 29 | 窗口：组装 `WindowSpec`（放大镜两窗、白板模板、Drawpad 两窗、PPT 四窗、Bar、Setting、DisplayObserver）→ `windowService.Start(specs)` | `IdtMain.cpp:4086-4371` |
| 30 | Draw3：`StartDraw3ProductWithFallback(...)` | `IdtMain.cpp:4373-4499` |
| 31 | `Setting::Initialize()`；`SyncDraw3State()`；等 Draw3 首帧；`ReconcileDraw3Presentation()` | `IdtMain.cpp:4500-4529` |
| 32 | 首次根置顶刷新 | `IdtMain.cpp:4536-4552` |
| 33 | 线程：`TopWindow`、`UI::Bar::Initialization`、`StateMonitoring`、`MagnifierThread`、`PPTLinkageMain` | `IdtMain.cpp:4561-4588` |
| 34 | 主循环 `while (!offSignal)`：服务 Draw3 输入 owner 请求、启动完成后开看门狗、消费命令管道的白板请求、写回启动栏宽度 | `IdtMain.cpp:4598-4731` |

Bar 线程内部（`Bar.Initialization.cpp:153-260`）：窗口 → UI 图 → 媒体 → `PresetInitialization()` → `RegisterBuiltInComponents()` → `InitializeBarLayout()` → `Load()` → 键盘快捷键服务 `Start()` → 鼠标钩子 `Start()` → 注册渲染回调 → 交互线程。

### 退出与重启

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/Helper/Helper.CrashHandler.cppm:63-72` | `CloseProgram()` = `SetOffSignal(1)`；`RestartProgram()` = `SetOffSignal(2)` |
| `Inkeys/IdtMain.cpp:408-472` | `SetOffSignal`：CAS 抢意图 → 关命令管道 → 窗口服务 `BeginShutdown` → `ArmShutdownSupervisor(intent)` → 纯关闭时释放实例占位 → 发布 `offSignal` → 隐藏全部窗口 → 唤醒渲染 → 关崩溃处理器 → 停放大镜 |
| `Inkeys/Inkeys/Helper/ShutdownSupervisor.h:8-26` | `Intent { Close, Restart, UpdateRestart, CrashRestart }`；`ArmShutdownSupervisor(intent, 15000)` |
| `Inkeys/Inkeys/Helper/ShutdownSupervisor.cpp:40, 627-632` | 监督进程是同一 exe 的内部模式 `--inkeys-internal-shutdown-supervisor-v1`；重启参数 `-Restart` 或 `-CrashTry` |
| `Inkeys/IdtMain.cpp:4733-4798` | 主线程收尾顺序：停命令管道 → 停启动预览 → join UI3 初始化 / state / 放大镜 / PPT / 置顶线程 → `Draw3::StopProduct()` → `Setting::Shutdown()` → 窗口服务 `StopAndJoin()` → `RenderPipeline::Shutdown()` → 显示 → 等 `NetUpdate` 与 `PPTLinkageMain` 状态（最多 10 秒）→ 释放 PptCOM 与 COM → 日志 `FlushAndStop()` |
| `Inkeys/IdtMain.cpp:474-502` | `PublishFatalFailedCleanupNoWait`：已知清理失败时的无等待退场 |
| 调用点 | `Bar.Interaction.cpp:6780`（主栏关闭）、`Setting.cpp:1277, 1323, 1326, 1626, 1632, 5912, 5914`、`Net.Update.cpp:733`、`Window.Legacy.cpp:92` |
| `Inkeys/IdtPlug-in.cpp:513`、`PptCOM.cs:1513` | 退出信号的地址直接交给托管侧轮询 |

---

## D. 可供插件接入的内部接缝

### D11. UI3 主栏按钮与组件

**结论**

- 存在一张**按字符串 ID 的注册表**：`BarButtonSetClass::registrations`（ID → 原型按钮、分区、是否可多份、默认尺寸/显隐、设置页分类名与名称）。固定区 ID 必须以 `Inkeys.` 开头；扩展区 ID 必须是非 `Inkeys.` 的点分 ID。16 个内置组件就以 `Component.ShortcutButton.…` 走这条路径注册。
- 布局持久化在 `UI.Bar.{FixedButtonsA1, ExtensionButtons, FixedButtonsA2, CompactFixedButtonsA1, CompactFixedButtonsA2}`。扩展区里**未注册但格式合法的 ID 会被保留、不渲染**（规范里明确写的是“未知/已卸载插件 ID 永久保留”）。
- 设置里的组件页编辑器通过 `GetLayoutCatalog()`、`ReadBarLayout()`、`ApplyBarLayout()` 操作同一份注册表与布局模型。
- 按钮状态用 `WidgetState { None, Disable, Selected }`，主栏的有效显隐/尺寸/高亮统一由 `StateUpdate` 计算。图标是 exe 资源里类型为 `UI` 的 SVG；底层图元另有从字符串读 SVG、从内存读 PNG 的入口。
- 运行期动态注册一个新按钮：`RegisterButton` 本身随时可调（有锁），但现状缺以下环节——见下表“动态注册的现状缺口”。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cppm:122-135` | `BarButtonRegistrationClass { id, button, kind, allowMultiple, zone, defaultSize, defaultUserVisible, categoryName, settingsName, closeMoreAfterAction }` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cppm:192-203, 259-260` | `RegisterButton(...)`、`RegisterLayoutMarker`、`TryGetRegistration`、`GetExtensionRegistrations`；成员 `registrations`（`unordered_map`）与 `registrationOrder` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:123-174` | `RegisterButton` 实现：ID 前缀规则（`:135-145`）；重复 ID 拒绝；`policy.actionsLive` 为假时清空 `clickFunc`；注册表接管裸指针所有权 |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cppm:52-107` | `BarButtonClass`：`std::function<void(BarUISetClass&)> clickFunc`、`id`、`userVisible`、`hide`、`only`、`closeMoreAfterAction` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:789-802` | 固定按钮注册（`Inkeys.Bar.Select` 等）与 `MoreBoundary` 标记 |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:834-892` | `RegisterBuiltInComponents`：`registerComponent(id, 分类, 名称, 短文字, 图标资源名, 动作)`；图标 `InitializationFromResource(L"UI", iconResource)`，图标缺失则放弃注册 |
| `Other.Config.cppm:203-218` | 内置组件 ID 常量（`Component.ShortcutButton.Appliance.Explorer` 等 16 个） |
| `Inkeys/Inkeys/UI/Bar/Bar.LayoutModel.cppm:21-57` | `Segment { A1, B1, More, A2 }`、`BarLayoutDescriptor`、`BarLayoutCatalog`、`BarLayoutModel` |
| `Inkeys/Inkeys/UI/Bar/Bar.LayoutModel.cppm:114-139` | `FromConfig` 处理扩展区：非扩展格式 ID 丢弃；已注册但不符合条件的丢弃；**未注册的合法 ID 保留** |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:1280-1293` | `GetLayoutCatalog()` 由注册表生成 |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:1309-1340` | `InitializeBarLayout()`：已初始化则直接返回；用当时的 catalog 规范化并发布 `committedLayout` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:1354-1389` | `ApplyBarLayout`：唯一置 `reloadPending` 的地方（`:1385`） |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:1417-1428` | `ConsumeLayoutReload`：仅在 `reloadPending` 或换尺寸时 `Load()` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:1462-1511` | `LoadLayoutLocked`：逐条 `TryGetRegistration`，查不到就跳过；可多份项按原型克隆实例 |
| `Inkeys/Inkeys/UI/Setting/Setting.ComponentEditor.cpp:149, 415, 758, 768`、`Setting.cpp:5131-5140` | 组件页对 `ReadBarLayout / GetLayoutCatalog / ApplyBarLayout` 的调用 |
| `Inkeys/Inkeys/UI/UI3/UI3.Button.cppm:30-50` | `WidgetState`、`WidgetEmphasize`、`ButtonStateClass` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:965-1048` | `StateUpdate`：按工具模式与场景写各按钮 `state` |
| `Inkeys/Inkeys/UI/UI3/UI3.Primitive.cppm:344-345, 426-427` | `UiSVGClass::InitializationFromString / InitializationFromResource`；`UiPNGClass::InitializationFromMemory / InitializationFromResource` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:1084-1145` | `RefreshLocalizedText()` 按内置组件 ID 逐个写死查找并更新文字 |
| `Inkeys/Inkeys/UI/Bar/Bar.Initialization.cpp:184-189` | 产品主栏的注册与首次加载顺序 |
| `Inkeys/Inkeys/UI/Bar/Bar.ContentInstance.cpp:2328-2336` | 组件页预览沙盒对自己的 owner 再调一遍 `PresetInitialization()` + `RegisterBuiltInComponents()` |
| `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp:7504`、`Bar.Interaction.cpp:2621-2623` | 存在多个 `BarUISetClass` 实例（`BarInstancePolicy::Desktop / Whiteboard / Preview`），各有独立的 `barButtonSet` |
| `Inkeys/src/UI/*.svg`、`Inkeys/Inkeys.rc` | 图标为内嵌 SVG 资源 |
| `.trellis/spec/native-desktop/configuration-i18n-and-assets.md:261-290` | 注册、ID 命名、B 区保留未知 ID 的合同 |

动态注册的现状缺口（均为代码事实）：

| 环节 | 现状 |
| --- | --- |
| 注册后让按钮出现 | 没有公开的“请求重载布局”入口；`reloadPending` 只由 `ApplyBarLayout` 设置。已保存布局里有该 ID 时，需要一次重载才会被 `LoadLayoutLocked` 取到；布局里没有该 ID 时还需要把它加进布局（设置页用 `AutoAdd`，`Bar.LayoutModel.cppm:280-288`） |
| 多实例 | 注册表是每个 `BarUISetClass` 一份；白板宿主主栏与预览沙盒各自初始化，不共享注册 |
| 注销 | `BarButtonSetClass` 上**未找到**注销或移除注册的函数 |
| 图标 | 内置路径只用 exe 资源名；从字符串/内存加载的图元入口存在，但注册接口没有相应参数 |
| 文字本地化刷新 | `RefreshLocalizedText` 按内置 ID 写死，不遍历注册表 |
| 点击回调 | `clickFunc` 的参数是进程内类型 `BarUISetClass&`，在 UI3 交互 worker 上执行；耗时动作需经 `QueueComponentAction`（`Bar.Interaction.cpp:2226`） |
| 状态表达 | 选中/禁用由 `StateUpdate` 按内置规则统一写入；扩展按钮**未找到**自行声明选中/禁用的入口 |

### D12. 动作分发

**结论**

- 没有覆盖全程序的集中式命令层。存在三处局部的汇聚点：主栏按钮点击统一经 `BarUISetClass::DispatchButtonAction`；工具状态变更统一经 `IdtState.h` 里的一组自由函数（内部一把 `stateModeTransitionMutex` + 修订号）；画布命令统一经 `Draw3::PublishProductCommand(CommandType)` 进入 Draw3 的 FIFO。
- 颜色/粗细面板、键盘快捷键、PPT 业务各有自己的入口，直接调上述状态函数或命令入口，不经过同一个分发器。全局状态 `stateMode` 是一个进程级变量。
- 动作执行前后**没有**通用的拦截/订阅挂点；现有的“准入检查”是为防过期点击设计的（按钮身份、布局代次、模式修订号）。

**证据（四条链路）**

| 动作 | 链路 |
| --- | --- |
| 点击画笔按钮 | 交互线程命中 → `DispatchButtonAction(button)`（`Bar.Interaction.cpp:494-499`，先 `CanExecuteInputAction`）→ `clickFunc`（`Bar.Button.cpp:353-388`）→ `ChangeStateModeToPen()`（`IdtState.cpp:2662-2670`：加锁改 `stateMode` → `SyncDraw3State()`）→ `SyncDraw3State`（`IdtState.cpp:1579-1606`）→ `PublishDraw3StateLocked` → `Draw3::PublishProductState(state)`（`IdtState.cpp:743`） |
| 改画笔颜色/粗细 | 属性面板 → `SetPenColorIfRevision(color, revision, false)`、`SetPenWidthIfRevision`、`SetPenWidthPresetIfRevision`（`Bar.Interaction.cpp:2136, 2143, 2150`）→ `IdtState.cpp:2290-2297` 等 → 同样经 `SyncDraw3State` |
| 切换选择/批注 | 选择按钮 `ChangeStateModeToSelectionFromButton()`（`Bar.Button.cpp:319-321`）；穿透 `ToggleClickThroughFromButton()`（`:652`）；键盘 Ctrl+Alt+X → `ChangeStateModeForShortcutIfRevision`（`Bar.KeyboardShortcuts.cppm:124, 215`） |
| 进入白板 | 白板按钮 `clickFunc`（`Bar.Button.cpp:620-628`）→ `RequestWhiteboardActive(active)`（`IdtState.cpp:1838-1860`，只登记期望工作区）→ `StateMonitoring` 线程（`IdtState.cpp:5268`）串行执行窗口与 Draw3 环境切换；命令管道来的请求走 `RequestWhiteboardFromShortcut()`（`IdtState.cpp:1817-1823`） |
| 清屏/撤销/重做 | `ExecuteClearClick` → `Draw3::PublishProductCommand(Bridge::CommandType::Clear)`（`Bar.Button.cpp:115-120`）；快捷键走 `PublishShortcut`（`Bar.KeyboardShortcuts.cppm:198, 255`） |
| 置顶 | **未找到**用户可点击的“置顶”动作。置顶是 `TopWindow` 线程的周期刷新（`Window.Legacy.cpp:101-125`），另有若干状态变化触发的 `RequestTopmostRefreshAsync`（`IdtState.cpp:180, 2503, 2641`）；设置页改间隔时置 `topWindowNow = true`（`Setting.cpp:4252`） |

其他相关位置：`Inkeys/IdtState.h:169-172`（`extern StateModeClass stateMode`、快照函数）；`IdtState.h:236-298`（状态变更函数族）；`IdtState.cpp:47`（`stateModeTransitionMutex`）；`Inkeys/Inkeys/Business/ComponentActions.cppm:5-26`（内置组件动作枚举与 `ExecuteBuiltInComponentAction`）；`Setting.cpp:1262-1456`（设置业务队列 `SettingBusinessQueue`，FIFO 单 worker）。

### D13. Draw3 对外接口

**结论**

- 对外边界是 `Draw3.Product.h`（自由函数）+ `Draw3.Bridge.h`（`ProductState`、`CommandType`、`StateBridge`）+ `Draw3.Host.h`（`ProductHost()` 上的偏好 setter）。UI 层不直接碰控制器或渲染器。
- 改工具、颜色、粗细是**整份状态快照发布**（`PublishProductState`）；清屏、撤销、重做、翻页、保存等是**命令入队**（`PublishProductCommand`，返回 `Accepted / Unsupported / QueueFull / NotRunning`）；工作区与 PPT 页目标有各自的发布函数。
- C3 封装任务的结论：保留 `Draw3.Product.h` / `Draw3.Bridge.h` 现有签名；“状态已发布 / 命令已受理 / 内容已应用 / 已确认上屏”四态合同写入规范；Host 仍是进程内唯一实例，“一控制器 = 一 HWND = 一 renderer = 一活动文档”的结构绑定未解除，文档槽仍在 `DrawingController::Run()` 内。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Product.h:14-100` | `ProductHost()`、`StartProduct/StopProduct`、`PublishProductState`、`PublishProductWorkspace`、`PublishProductPresentationTarget`、`PublishProductPage`、`PublishProductCommand`、`RequestWhiteboardTheme`、`ProductRuntimeSnapshot`、`ProductSceneFacts` 等 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Bridge.h:298-321` | `CommandType { Clear, Undo, Redo, NextPage, PreviousPage, Save, SuperRecovery, AutoStraighten, InputTest, PrepareExitAutoSave, SetWhiteboardTheme, ShapeInteraction, ShortcutFence }`；`CommandResult` |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Bridge.h:346-369` | `ProductState`：`tool`、`colorRgba`、`widthDip`、`shapeTool/shapeStyle`、`selectionMode`、`page`、`workspace`、`presentationTarget`、`revision` 等 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Bridge.h:395-429` | `StateBridge`：容量 256 的命令队列 |
| `Inkeys/IdtMain.cpp:3629-3666` | 启动时经 `ProductHost().Set…Options(...)` 下发多指、笔锋、平移惯性、激光、手掌橡皮、触觉等偏好 |
| `Inkeys/IdtMain.cpp:4457-4481` | `HostRuntimeCallbacks`：Draw3 → UI 的回调（开始/结束绘制、笔宽上下文、笔画受理、白板主题） |
| `.trellis/tasks/archive/2026-12/12-01-draw3-phase-c3-encapsulation/prd.md:16-21, 36-39, 60-65` | 现状要点、R3 产品边界、Out of Scope（不消除 Host 单例与全局形状快照） |
| `.trellis/tasks/archive/2026-12/12-01-draw3-phase-c3-encapsulation/design.md:51-64` | 四态合同对照表 |

### D14. 现有 IPC

**结论**

- 进程间手段共六类，全部是专用协议，没有通用的 IPC 层：命名管道（两处）、文件、命名内核对象 + 文件映射、命令行参数、托管回调函数指针（进程内跨运行时）、URI 协议启动。
- **未找到**：`WM_COPYDATA`、邮槽、套接字服务端、DDE、对外注册的窗口消息协议（仅有一个内部用的 `RegisterWindowMessageW(L"Inkeys.Draw3.RetargetExternal")` 和系统的 `TaskbarCreated`）。

**证据**

| 手段 | 位置 | 用途 |
| --- | --- | --- |
| 命名管道（服务端） | `Inkeys/Launch/IdtCommandPipe.h:27-35, 54-64, 123-237` | `\\.\pipe\Inkeys.Command.<会话>.<目录身份>.<PID>`；16 字节固定请求（magic/version/command，目前只有“打开白板”一条命令）；校验对端同用户、同安装目录；回执 `Accepted/Exiting/Unsupported` |
| 命名管道（客户端） | `Inkeys/Inkeys/Helper/Helper.SecRandom.cppm:111-113, 295-321`、`SecRandom.PipeIo.h` | 连接第三方 SecRandom 的管道，发 JSON `{type:"url", payload:{url}}`，读一行响应 |
| 文件 | `IdtConfiguration.cpp:432-466` | DDB 的 `interaction_configuration.json` |
| 文件 | `IdtMain.cpp:2749, 3004`、`Net.Update.cpp:533-587` | `installer\update.json` 更新指令 |
| 文件 | `IdtMain.cpp:3190-3313` | `superTop_try.signal` 时间戳 |
| 命名互斥体 | `Inkeys/Launch/IdtSingleInstance.h:46-54, 162-193` | `Local\<按目录 volume/fileID 生成的名>` 实例占位 |
| 文件映射 + 事件 | `Inkeys/Launch/IdtSingleInstance.h:86-99, 209-252` | 启动交接包 `Local\Inkeys.Handoff.<nonce>`（固定 65576 字节 `Packet`） |
| 命名事件 | `Inkeys/SuperTop/IdtSuperTop.cpp:352-365` | `Local\Inkeys.SuperTop.Ready.<pid>.<tick>` 与 `.Accepted` |
| 继承句柄 + 文件映射 | `Inkeys/Inkeys/Helper/ShutdownSupervisor.cpp:438-464, 1626-1640` | 主进程与关机监督子进程之间 |
| 命令行 | `IdtMain.cpp:2568-2597`、`IdtSuperTop.cpp:369-376` | `-Restart`、`-WarnTry`、`-CrashTry`、`-Whiteboard`、`-SuperTop=*…*`、`--inkeys-startup-handoff=…` |
| 函数指针回调 | `IdtPlug-in.cpp:352-408`、`PptCOM/ManagedLog.cs:31-43` | 托管日志回到 C++ 日志线程 |
| URI 协议 | `Inkeys/Inkeys/Business/ComponentActions.cpp:101-124` | `classisland://…`、`secrandom://…`、`namepicker://` |
| COM（ROT） | `PptCOM/PptCOM.cs:989-1004` | 取 PowerPoint / WPS 的 Application |
| HTTP 客户端 | `Net.Update.Download.cpp:145-178` | 取版本信息与更新包 |

### D15. 窗口管理

**结论**

- 集中在模块 `Inkeys.Window`：一个进程级 `Service`（`GetService()`），按 `WindowRole` 枚举管理全部产品窗口的创建、显隐、位置、扩展样式、所有者链、置顶与消息队列。调用方不直接改 HWND 样式。
- 窗口集合是**启动时给定的一组 `WindowSpec`**，角色是固定枚举（12 个）；运行期只有白板窗口按需创建/销毁，另有 `Create(WindowSpec)` / `Destroy(role)` 两个按角色的入口。
- 置顶策略是“只抬所有者链的根窗口”，由 `TopWindow` 线程按配置间隔周期调用，另有若干事件触发的异步刷新。层级读回校验已在第3步 S1 中去掉，改为失败只记日志。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/Window/Window.cppm:25-40` | `WindowRole { MagnifierHost, MagnifierChild, DrawpadPresentation, Drawpad, PptBottomLeft, PptBottomRight, PptMiddleLeft, PptMiddleRight, Bar, Setting, DisplayObserver, Whiteboard, Count }` |
| `Inkeys/Inkeys/Window/Window.cppm:420-450` | `WindowSpec`（角色、类名、标题、样式、窗口过程、回调等） |
| `Inkeys/Inkeys/Window/Window.cppm:573-711` | `Service` 公开接口：`Start/StopAndJoin/BeginShutdown`、`Handle(role)`、`Create/Destroy/Show/Hide/SetBounds`、`SetClickThrough`、`SetExtendedStyleFlags`、`RequestSettingOwner`、`RequestTopmostRefresh(Async)`、`SetOverlayTopmost`、`SetOverlayFullscreen`、`PromotePptWindow`、`RequestWorkspaceRootRaise`、`SuspendTopmostRefresh`、消息队列 `BindMessages/Enqueue/Get/TryGet` |
| `Inkeys/Inkeys/Window/Window.cppm:714-728` | `GetService()`、`RoleFromHandle(HWND)` |
| `Inkeys/Inkeys/Window/Window.ZOrderPolicy.h:21-35` | `RootRaiseBand`（白板与非活动环境不设带，其余按 `overlayTopmost` 取 `HWND_TOPMOST/NOTOPMOST`）；`RootRaiseFlags`；`RootRaiseNeedsSettle` |
| `Inkeys/Inkeys/Window/Window.cpp:2696-2711, 4414-4446` | 根窗口 `SetWindowPos` 置顶；经 `GWLP_HWNDPARENT` 改设置窗口的所有者 |
| `Inkeys/Inkeys/Window/Window.Legacy.cpp:44-126` | `TopWindow()`：等首帧 → 显示 Bar → 循环 `RequestTopmostRefresh(Periodic)`，间隔取 `config.UI.TopSleepTime` |
| `Inkeys/Inkeys/Window/Window.Legacy.hpp:8-14` | 旧全局 `floating_window`、`drawpad_window`、`setting_window`、`ppt_show`、`ppt_software` |
| `Inkeys/IdtMain.cpp:4118-4320` | 启动时组装全部 `WindowSpec` |
| `Inkeys/Inkeys/Message/Message.cppm:13-69` | 消息绑定模块（`Filter`、`Action`、`Reply`、`BindOptions`），基于子模块 `Inkeys/additional/HiMsg` |
| `.trellis/tasks/12-02-step3-s1-root-topmost/prd.md` | “只抬升当前环境的根窗口”，去掉逐窗 `HWND_TOP` 与全局 Z 序连续性复核 |
| `.trellis/tasks/11-16-inkeys3-midterm-refactor/prd.md:36` | “置顶专项”登记为第3步后续、未建 |

### D16. 全局快捷键与全局事件

**结论**

- 键盘：`Inkeys::Input::KeyboardShortcuts`，专用线程上装 `WH_KEYBOARD_LL` 并 `RegisterHotKey(Ctrl+Alt+X)`。命令集合是**固定的六个枚举值**；钩子回调只做匹配和入队，业务由 Bar 交互线程 `TryPop` 后执行。
- 鼠标：`Inkeys::Input::MouseHook`，专用线程上装 `WH_MOUSE_LL`，用于栏外点击与 PPT 滚轮；同样只入队，由 Bar 交互 owner 消费。
- 两者都在 Bar 初始化末尾启动、Bar 线程退出前停止。**未找到**供其他模块登记新快捷键或订阅全局事件的接口。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/Input/KeyboardShortcuts.h:7, 46-54` | `Command { ToggleAnnotation, Undo, RedoY, RedoShiftZ, Clear, Freeze }`；`Start/Stop/SetEnabled/GetStatus/PublishRoute/TryPop/GetGestureState` |
| `Inkeys/Inkeys/Input/KeyboardShortcuts.cpp:88, 167, 244` | `RegisterHotKey(nullptr, HotkeyId, MOD_CONTROL|MOD_ALT|MOD_NOREPEAT, 'X')`；`SetWindowsHookExW(WH_KEYBOARD_LL, …)`；`serviceThread = std::jthread(Run, …)` |
| `Inkeys/Inkeys/Input/MouseHook.cppm:8-19`、`MouseHook.cpp:82, 138` | `Start/Stop/PublishRoute/TryPop/DispatchWheel/PollPptWheel`；`SetWindowsHookExW(WH_MOUSE_LL, …)` |
| `Inkeys/Inkeys/UI/Bar/Bar.Initialization.cpp:220-237, 251-255` | 启动与停止点 |
| `Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm` | Bar 侧唯一业务 owner |
| `Other.Config.cppm:649-658` | `Input.Shortcuts.*` 六个开关 |
| `.trellis/spec/native-desktop/keyboard-shortcuts.md`、`mouse-hook-and-autocollapse.md` | 回调内禁止事项、所有权与心跳合同 |

### D17. 配置与日志

**结论**

- 配置：单个 JSON 文件 `Inkeys\Config\main.json`，由 `Inkeys::Config` 管理。结构由一个编译期宏 `INKEYS_CONFIG_SCHEMA(GROUP, X, H)` 声明，嵌套 `GROUP` 即 JSON 的对象层级；顶层组为 `Config`、`Info`、`UI`、`Application`、`Input`、`Drawing`、`Storage`、`Experimental`、`PlugIn`。新增字段必须改 schema 并重新编译。
- 读：`ReadAll()` 与 `ReadMini(paths, readOnly)`。写：唯一入口 `Inkeys::config.Write()`，持锁写出调用时的完整配置；设置页走 `QueueConfigWrite()` 由业务 worker 调它。全局实例 `config`（实时）与 `configOnce`（启动快照）。
- **schema 之外的键**：`Config.AutoClean`（默认 false）关闭时，`Write()` 以读到的原文档为底再覆盖 schema 值，未知键保留；开启时未知键被清掉。
- 日志：`Inkeys::Log`，进程内唯一写文件线程，文件在 `Inkeys\Logs\`。`Module` 枚举里已有 `Plugin` 与 `PptCOM`；调试通道 `Channel` 共 8 个，按位掩码开关、不受等级过滤。托管侧经回调进入同一通道。日志在启动预览之后才 `Start`。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/Other/Other.Config.cppm:516-888` | `INKEYS_CONFIG_SCHEMA`；顶层组起始行 `:517, 521, 529, 615, 649, 659, 760, 767, 831` |
| `Inkeys/Inkeys/Other/Other.Config.cppm:903-986` | `class Config`：成员由宏展开；`ReadAll / ReadAllHasValue / ReadMini / Write / GetFilePath / ResetToDefaults`；`rwMutex` |
| `Inkeys/Inkeys/Other/Other.Config.cppm:1014-1015` | `export inline Config config{}`、`configOnce{}` |
| `Inkeys/Inkeys/Other/Other.Config.cppm:1020-1142` | 维护说明：增删改字段只改 schema；支持的值类型；`H` 只读信息字段 |
| `Inkeys/Inkeys/Other/Other.Config.cpp:1154-1250` | `Write()`：`autoCleanEnabled` 分支（`:1176-1205`）；已存在但损坏的文件不被默认值覆盖（`:1157-1168`） |
| `Inkeys/Inkeys/Other/Other.Config.cpp:1268-1271` | `GetFilePath()` |
| `Inkeys/Inkeys/UI/Setting/Setting.cppm:20` | `RequestConfigWrite()` |
| `.trellis/spec/native-desktop/configuration-i18n-and-assets.md:5-20` | “唯一用户配置”“唯一保存入口”“不得再新建独立 JSON 配置文件” |
| `Inkeys/Inkeys/Log/Log.h:15-30` | `Level`、`Threshold`、`Module`（含 `Plugin`、`PptCOM`、`Update`、`Launch`、`Window`…）、`Channel { TouchArea, PptCOM, Draw3, Haptics, Cursor, CanvasPan, ContactArea, InputTrace }` |
| `Inkeys/Inkeys/Log/Log.h:33-66` | `SessionInfo`、`Start`、`ApplyConfig`、`TryWrite`、`FlushAndStop`、`EmergencyFlush` |
| `Inkeys/IdtMain.cpp:3526-3548, 3690-3710` | 日志启动与读配置后的 `ApplyConfig` |
| `Other.Config.cppm:642-647` | `Application.Logging.{RetentionDays, MaxSizeMB, Threshold}` |
| `Inkeys/IdtPlug-in.cpp:1987, 2129` | 现有 `Log::Module::Plugin` 的使用点（DDB、快捷方式） |

### D18. 设置窗口里的“插件”页与既有 plugin 字样

**结论**

- 设置侧栏已有“插件”页（`PageId::Plugins = 8`），内容是三张固定卡片：PPT 演示助手、超级置顶、DesktopDrawpadBlocker，各有子页。页面内容全部写死在 `Setting.cpp`，不是数据驱动的列表。
- 代码里“插件”一词目前指这三项内置功能加快捷方式助手；`IdtPlug-in.h/.cpp` 是它们的实现文件，配置组名是 `PlugIn`，路径变量是 `pluginPath`，启动里程碑有 `PluginsReady`，日志模块有 `Plugin`，资源里有四张 `PluginFlag*.png` 卡片图。
- 第三方/可加载插件的代码：**未找到**（无动态加载用户 DLL 的 `LoadLibrary`、无清单解析、无 SDK 头）。

**证据**

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/UI/Setting/Setting.Navigation.h:13-17, 85-86` | `PageId::Plugins = 8`、`Components = 9`；侧栏项 `NavigationEntry{ PageId::Plugins, I18nKey.SettingsUI.PlugIn.N, … }` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:3020, 3232` | `settingPlugInTabEnum`（含 `tabSuperTop = 3`）；`settingPlugInTab` |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:4843-4877` | 插件概览卡片（沿用四个 PluginFlag 纹理；SuperTop 版本串 `"20260202a"` 写死在此） |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:4913-4944, 4950-5081` | PPT 助手总开关、SuperTop 开关、DDB 子页 |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:2578-2581` | `PluginFlag1..4` 纹理槽 5、6、8、10 |
| `Inkeys/Inkeys.rc:83, 85, 100, 104` | `PLUGINFLAG1..4 PNG` |
| `Inkeys/src/i18n/zh-CN.jsonc:1310-1312` | `"PlugIn": { "N": "插件", … }` |
| `Inkeys/IdtPlug-in.h:1-9`、`IdtPlug-in.cpp:316, 1882-1884, 1992` | 文件头与分节注释（“PPT 联动插件”“其他插件”“快捷方式保障助手 插件”） |
| `Inkeys/IdtMain.h:118`、`IdtMain.cpp:138, 2545-2553` | `pluginPath`；注释掉的旧方案是 `%ProgramData%` |
| `Inkeys/Inkeys/Startup/Startup.Progress.cppm:26` | `Milestone::PluginsReady` |
| `CONTRIBUTING.md:24` | “Creating themes, plugins and other extensions” |

---

## E. 既有文档中的相关规划与约束

### 结论

- 没有任何已成文的“插件系统 / 插件 SDK / 服务中心 / IPC 中心 / 窗口中心 / 事件管线”设计。多份任务文档只是把“插件 SDK”“插件注册中心全设计”“跨进程注册协议”明确列为**不在范围内**。
- 已经落地、且文字上为插件预留的只有主栏扩展区：扩展按钮的 ID 命名规则、未知/已卸载插件 ID 永久保留不渲染、组件库与布局模型。
- UI3 规范对“以后的插件或新窗口”有一条硬约束：承载 UI3 内容的表面必须走 UI3 的表面帧管线，并指了一个最小接入示例。
- 配置规范禁止新建独立 JSON 配置文件；PPT 互操作规范对 COM 接口变更、所有权与支持范围有阻塞性的决策门。

### 条目

| 路径 | 摘要 |
| --- | --- |
| `.trellis/spec/native-desktop/configuration-i18n-and-assets.md:5-20` | `main.json` 是唯一用户配置；唯一保存入口 `config.Write()`；不得新建独立 JSON 配置文件；DDB 交换文件“未来另行迁移” |
| 同上 `:149` | 主配置加载前需要的偏好用独立 `Config` 实例 `ReadMini(paths, true)` 只读探测 |
| 同上 `:261-290, 329, 337` | 主栏注册与布局合同；按钮 ID 命名（官方 `Inkeys.` 前缀，扩展/插件/组件为非 `Inkeys.` 的点分 ID）；B 区未知/已卸载插件 ID 永久保留且不渲染 |
| 同上 `:471` | 语言切换时“外部插件内容和用户数据不改写” |
| `.trellis/spec/native-desktop/ui3-layers.md:259, 297` | 任何承载 UI3 内容的表面（列举中含“以后的插件或新窗口”）必须使用 UI3 封装的表面帧管线；最小示例 `Bar.Host.Test.cpp::CheckMinimalUi3Surface`，“插件可照此接入” |
| `.trellis/spec/native-desktop/settings-navigation.md:18, 24` | 侧栏含“插件”页；插件页只保留 PPT 助手介绍、版本、权限提示与总开关，控件设置在“窗口与显示器·放映场景” |
| `.trellis/spec/native-desktop/single-instance-and-startup-handoff.md` | 单实例、启动交接、SuperTop 三段式、更新与回滚的合同（交接包固定布局、Ready 先后、未知协议不降级） |
| `.trellis/spec/native-desktop/build-and-compatibility.md:6-30` | 构建入口；静态 CRT、v143、C++20；native 与 PptCOM 无工程依赖、无自动复制 |
| `.trellis/spec/native-desktop/keyboard-shortcuts.md` | 键盘钩子回调禁止业务锁、分配、UI/配置/磁盘访问；固定容量队列；业务只在 Bar owner 执行 |
| `.trellis/spec/native-desktop/desktop-shortcuts.md` | 桌面快捷方式两类的保障规则；不读 Inkeys2 旧键 |
| `.trellis/spec/native-desktop/errors-logging-and-resources.md:37` | 日志模块枚举（含 `Plugin`）与统一日志服务合同 |
| `.trellis/spec/native-desktop/draw3-integration.md` | Draw3 产品边界与四态合同（由 C3c 写入） |
| `.trellis/spec/ppt-interop/index.md:38-56` | 支持范围边界；涉及 Office/WPS 版本、位数、兼容分支取舍时**实施前必须询问开发者**；改 `IPptCOMServer` 要同时核对 C# 接口顺序/GUID、TLB、native 调用与产物；改托管源码后必须手动同步 DLL |
| `.trellis/spec/ppt-interop/com-contract.md:7-30` | 接口方法顺序不可变，新能力用独立接口 `QueryInterface`；跨 COM 传指针不用 `IntPtr`（TlbExp 对 AnyCPU 导出为 32 位） |
| `.trellis/spec/ppt-interop/com-contract.md:53-60` | 只有 `PptComService` owner 线程访问 Office COM 图；常规访问用 `dynamic`；每次 COM 取得单独配平释放 |
| `.trellis/spec/ppt-interop/native-session-ui3.md:408-411` | PPT 助手配置键；原“联动”页撤销，插件介绍与总开关回到插件页 |
| `.trellis/tasks/archive/2026-08/07-28-ui3-bar-button-layout-config/prd.md:5, 32, 41, 74` | A1 + B + A2 三数组模型；B 区“承载插件/组件”；未知插件 ID 永久保留、不做启动清理；“插件注册中心全设计”列为范围外 |
| `.trellis/tasks/archive/2026-08/08-02-register-built-in-components-ui3/prd.md:57` | “插件 SDK、跨进程注册协议或第三方资源加载协议”列为范围外 |
| `.trellis/tasks/archive/2026-08/08-03-ui3-bar-more-overflow/design.md:11-12` | 插件不得占用 `Inkeys.` 前缀；规范化时先识别已注册项再处理未知插件 ID |
| `.trellis/tasks/archive/2026-11/11-20-bar-layout-model/design.md:29, 83` | 已注册组件或插件的规范化规则；已存的合法缺席插件“未注册不得新建、允许删除记录” |
| `.trellis/tasks/archive/2026-11/11-16-ui3-layered-encapsulation/prd.md:140` | “插件 SDK”列为范围外 |
| `.trellis/tasks/11-16-inkeys3-midterm-refactor/research/第1步 Inkeys_UI3_Bar_分层封装现状调查_2026-11-16.md:27` | “插件 SDK”不属于该次调查范围 |
| `.trellis/tasks/11-16-inkeys3-midterm-refactor/prd.md:36` | “置顶专项”未建，等画布架构重置后再开 |
| `.trellis/tasks/archive/2026-12/12-01-draw3-phase-c3-encapsulation/{prd,design}.md` | Draw3 画布/输入封装的边界与未做事项（见 D13） |
| `.trellis/tasks/12-02-step3-s1-root-topmost/prd.md` | 只抬根窗口、去掉层级读回门槛 |
| `.trellis/tasks/11-01-single-instance-safe-relaunch/prd.md` | 单实例与重启、更新、SuperTop、失败降级的交接目标 |
| `.trellis/tasks/archive/2026-11/11-04-whiteboard-desktop-shortcut/prd.md` | 白板快捷方式引入“转发白板请求”这一条远程命令，有限替代此前“不新增远程激活/IPC”的约束 |
| `.trellis/tasks/archive/2026-10/10-10-pptcom-split-signing/prd.md` | 发布流水线里 PptCOM 独立构建、独立签名，DLL 与 TLB 作为同次产物交接 |
| `.trellis/tasks/archive/2026-10/10-18-pptcom-dynamic-compatibility/prd.md` | 类型库或事件接口异常时仍以 `dynamic` 保住核心功能；不遗留 COM 引用 |
| `.trellis/tasks/archive/2026-11/11-16-config-and-project-cleanup/prd.md` | 旧配置迁入 `Inkeys::Config`，确立单一配置文件 |
| `.trellis/tasks/archive/2026-11/11-16-logging-system-refactor/prd.md` | 单一日志写入者，C# 日志并入 |

---

## 对插件框架设计的直接约束

只列由上述代码事实推出的硬约束，不含建议。

1. **C++ 二进制接口**：`Inkeys.exe` 六个配置全部静态链接 CRT（`Inkeys.vcxproj:185` 等），第三方库也全部静态进 exe。宿主与任何进程内 DLL 不共享 CRT 堆、`FILE*`、locale 与 STL 实现状态；跨边界传递 `std::string`/`std::wstring`/`std::function`/`std::shared_ptr`、由一侧分配另一侧释放、抛 C++ 异常越界，都没有共同运行库保证。
2. **现有内部接口不能直接当 SDK**：内部类型以 C++20 命名模块导出（`.cppm`，BMI 与编译器版本绑定），`Inkeys.exe` 没有导出表，也没有公开头文件；例如按钮回调签名是 `std::function<void(BarUISetClass&)>`。
3. **三种架构**：产品同时发布 Win32、x64、ARM64。进程内原生组件必须与宿主同架构；现有托管组件靠 AnyCPU 一份 DLL 覆盖三者。
4. **Win7**：Win32 与 x64 的 Release 以 6.01 为最低系统版本，代码中 Win8+ API 一律动态解析。进程内组件的静态导入与运行时要求不能高于这一基线，否则在 Win7 上加载失败。
5. **进程内托管运行时现状**：进程已通过 `clrClass`（`runtimeVersion="v4.0.30319"`）加载 CLR v4，PptCOM 目标框架是 .NET Framework 4.0。（“.NET 8 不支持 Win7”属于仓库外的事实，本次未联网核对。）
6. **跨 COM 传指针的宽度**：TlbExp 对 AnyCPU 程序集把 `IntPtr` 导出为 32 位；现有做法是用 64 位整数并在托管侧按 `IntPtr.Size` 还原（`PptCOM/ManagedLog.cs:36-37`、`IdtPlug-in.cpp:398-400`）。
7. **单文件分发与更新**：发布包与更新包只有 `Inkeys.exe`；更新流程只下载、校验、替换这一个文件（`Net.Update.cpp:472-503`、`IdtMain.cpp:2890-2937`）。附属二进制目前靠“嵌入资源 + 运行时释放 + 哈希校验”随 exe 一起更新。exe 旁边的其他文件不在现有更新流程的覆盖范围内。
8. **安装目录必须可写**：启动时探测 exe 目录可写，不可写或位于 `Program Files` / `Windows` 下直接退出（`IdtMain.cpp:2641-2679`）；配置、日志、墨迹、`Inkeys\Plugin\`、`installer\` 都在 exe 目录下。
9. **SuperTop 之前可用的设施**：只有路径变量、命令行状态、单实例占位与命令管道、`Config::ReadMini`（只读）、崩溃处理器。日志（`:3548`）、COM（`:3576`）、完整配置（`:3611`）、I18n（`:3849`）、渲染管线都在其后。SuperTop 成功时原进程 `exit(0)`，其后的收尾代码不执行；最终进程会把 `wWinMain` 从头再走一遍。
10. **SuperTop 涉及的进程与身份**：三段是同一个 exe 的三次启动；第二段在 UAC 提升后的身份下运行，第三段是原用户身份加 UIAccess。任何在 SuperTop 之前执行的代码会在第一段和第三段各执行一次；第二段在命令行解析处即分流（`IdtMain.cpp:2583-2593`）。
11. **启动预览之前**：SuperTop 之后到预览启动之间只有 DPI 感知、可选的显示器枚举与 mini 配置读取（`IdtMain.cpp:3331-3422`）；预览启动时渲染管线才初始化，日志仍未启动。
12. **PptCOM 加载失败是致命的**：`IdtMain.cpp:3916-3940` 中 DLL 释放、激活上下文或 `LoadLibrary` 任一失败即退出程序，且该段不受 `PlugIn.PPTHelper.Enable` 控制。
13. **PPT 状态的共享方式**：页码与退出信号以裸指针交给托管侧读写（`IdtPlug-in.cpp:511-513`、`PptCOM.cs:158-160`）；`IPptCOMServer` 的方法顺序与 GUID 是既定 ABI，规范要求新能力用独立接口追加。
14. **退出时限**：`SetOffSignal` 建立 15 秒外部监督，超时强制结束进程（`ShutdownSupervisor.h:26`）；主线程对 `PPTLinkageMain` 状态的等待上限是 10 秒（`IdtMain.cpp:4766-4772`；同处读取的 `NetUpdate` 状态键未找到设置点，分离的更新线程不被等待）。重启由监督进程拉起，不是原进程自己拉起。
15. **配置**：schema 是编译期宏，运行期不能增字段；规范禁止新建独立 JSON 配置文件；`Config.AutoClean` 开启时 `Write()` 会清掉 schema 之外的键，关闭（默认）时保留。
16. **主栏扩展按钮**：ID 必须是非 `Inkeys.` 前缀的点分 ID（至少两段）；注册表按 `BarUISetClass` 实例分开；无注销入口；布局重载只能经 `ApplyBarLayout` 触发；选中/禁用状态由 `StateUpdate` 的内置规则统一写入。
17. **线程归属**：按钮点击在 UI3 交互 worker 上执行，不能阻塞；设置页运行在共享渲染线程，禁止同步写盘；键盘/鼠标钩子回调内禁止业务锁、分配与 I/O；Office COM 对象只由托管 owner 线程访问；窗口样式只能由窗口所属线程经 `Window::Service` 修改。
18. **窗口集合**：窗口角色是固定枚举（`Window.cppm:25-40`），启动时一次性给出 `WindowSpec`；置顶只作用于所有者链的根窗口。
19. **动作与事件**：不存在统一的动作分发层或事件总线；键盘快捷键命令集与 Draw3 命令集都是固定枚举；工具状态是单个全局对象加一把锁和修订号。
20. **现有 IPC 的边界**：命令管道只接受同用户、同安装目录的对端，协议只有一条“打开白板”命令；其余进程间交互都是专用的文件、内核对象或命令行约定。

---

## Caveats / Not Found

- **Inkeys.exe 的应用清单**：源码里只有资源 221（PptCOM 的清单，经 `CreateActCtx` 显式使用），`GenerateManifest=false`。没有检查已构建 exe 的资源节，因此“最终 exe 不带 ID 1 的应用清单（无 `supportedOS`、`uiAccess` 声明）”未经二进制核实。
- **DDB 进程内部行为**：读取 `interaction_configuration.json` 的方式与频率、如何感知宿主退出、`start_up.signal` 的含义——源码不在本仓库，未找到。
- **PPT 三个线程的 COM 单元**：`IdtPlug-in.cpp` 内无 `CoInitializeEx`，“依赖隐式 MTA”是推断。
- **`installer\update.json` 的清理时机**：看到了设置页清空 `installer\` 与 `AutomaticUpdate` 中的几处删除，但更新成功后新版首次启动是否删除、何时删除，没有完整追到。
- **完整发布 zip 的内容**：确认了更新包只含 `Inkeys.exe`；`build-windows.yml:911-917` 压缩的 `signedUpload\Inkeys` 文件夹内是否还有其他文件未逐项核对。
- **`Timeout/InkeysTimeout`**：独立方案，不在 `InkeysRepo.sln` 内，是否随产品发布规范里标为待确认，本次未查。
- **更新线程的退出等待**：`IdtMain.cpp:4769` 等待线程状态键 `"NetUpdate"`，但全仓检索该键只有这一处读取，未找到设置它的 `StatusGuard`；`AutomaticUpdate` 线程是 `detach` 的（`IdtMain.cpp:3961`），即退出流程实际上不等待它。
- **`launchMutex` / `LaunchState::superTop`**：有声明和读取点（`IdtMain.cpp:3545, 4786-4792`），未找到赋值点，按遗留变量记录。
- **其他放映软件**：在 `PptCOM/*.cs` 中检索 Impress、LibreOffice、Seewo、EasiNote、Keynote、PDF、浏览器等关键字均无命中。
- **动作拦截/事件订阅挂点、第三方插件加载代码、对外 IPC 协议**：检索后未找到。
- 本次调查没有构建或运行程序，所有“运行时行为”均出自读代码。
