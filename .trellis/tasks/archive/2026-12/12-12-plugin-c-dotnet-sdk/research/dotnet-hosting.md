# Research: 在 Inkeys 进程内按需承载 .NET 10

- **Query**：用 .NET 官方原生承载接口在已有 C++ 进程里按需启动 .NET 10；运行时检测与 `runtimeconfig.json`；nethost 的获取与链接；三种架构的安装位置与注册表；与进程内 .NET Framework（PptCOM）并存；托管引导程序集的加载上下文、互操作与异常边界；Win7–8.1 判定。
- **Scope**：mixed（本机检查 + 官方文档 + 一次性实验）
- **Date**：2026-12-14

## 结论摘要

- **调用链（三种架构实测跑通）**：`get_hostfxr_path(nullptr)` → `LoadLibraryW(hostfxr)` → `hostfxr_set_error_writer` → （可选）`hostfxr_resolve_frameworks_for_runtime_config` → `hostfxr_initialize_for_runtime_config(引导程序集的 runtimeconfig)` → `hostfxr_get_runtime_delegate(hdt_load_assembly_and_get_function_pointer)` → `hostfxr_close` → 调用托管 `[UnmanagedCallersOnly]` 静态方法（委托类型名传 `UNMANAGEDCALLERSONLY_METHOD`）。实验宿主用 `/MT` 静态链接 `libnethost.lib`，在本机 ARM64、x64（模拟）、x86（模拟）三个进程里都加载了同一个 AnyCPU 的 `net10.0` 程序集并调用成功。
- **`rollForward` 不能写 `Disable`**：`Disable` 只认精确版本。实测请求 `10.0.0` + `Disable`，本机装有 10.0.8 与 10.0.16，仍然 `0x80008096`（FrameworkMissingFailure）。`LatestPatch` 解析到 10.0.16。要不要允许滚到 11：`LatestPatch`/`Minor` 不跨主版本；`Major` 只在 10.x 全缺时才滚到 11（文档表格）。`DOTNET_ROLL_FORWARD` 环境变量会覆盖 runtimeconfig 里的值（文档）。
- **“没装 / 版本不够”的判定**：`get_hostfxr_path` 返回非 0，说明本架构一个 .NET 都没装（错误码含义见 `host_error_codes.h`；“完全没装”这一分支本机无法复现，未实测）。`hostfxr_initialize_for_runtime_config` 返回 `0x80008096` 表示缺 .NET 10。错误输出回调能拿到 hostfxr 的完整英文说明：已找到的版本、其他架构的版本，以及带 `arch=` 参数的官方下载链接（实测）。`hostfxr_resolve_frameworks_for_runtime_config` 从 hostfxr 9.0 起才导出（本机核对了 6.0、8.0、9.0、10.0、11.0 的导出表），它能分别给出“请求版本 / 解析到的版本 / 未解析”，用之前必须先 `GetProcAddress`。
- **nethost**：`Microsoft.NETCore.App.Host.win-<arch>` 包（本机 SDK 的 `packs` 目录里有 10.0.16 与 11.0.1，NuGet 上最新 10.x 也是 10.0.16）同时提供两种形态：静态库 `libnethost.lib`（使用前要定义 `NETHOST_USE_AS_STATIC`），以及 `nethost.dll` 加导入库 `nethost.lib`。静态库是 `/MT`、`_ITERATOR_DEBUG_LEVEL=0`，用 MSVC 14.44.35229 编译。Inkeys 六个配置都是 `/MT` 加 `NDEBUG`（Debug 配置也是），与它兼容。静态库引用的 Win32 API 全部在 Windows 7 上存在，链进 `Inkeys.exe` 不会让 Win7 启动失败（按导入符号逐个核对）。
- **安装位置**：ARM64 进程用 `C:\Program Files\dotnet`；ARM64 系统上的 x64 进程用 `C:\Program Files\dotnet\x64`；x86 进程用 `C:\Program Files (x86)\dotnet`。注册表 `HKLM\SOFTWARE\dotnet\Setup\InstalledVersions\<arch>\InstallLocation` 只写在 32 位视图里（`WOW6432Node`）。本机注册表的 `sharedfx` 列表是陈旧的：列了 10.0.9–10.0.12，磁盘上却没有这些版本，所以不能用注册表判断某个版本装没装。
- **本机实况**：三种架构都装了 `Microsoft.NETCore.App` 10.0.16 与 `Microsoft.WindowsDesktop.App` 10.0.16，ARM64 另外还有 10.0.8。三种架构的 hostfxr 都是 11.0.1，SDK 只有 11.0.101（ARM64）。
- **与 PptCOM（CLR 4）并存**：微软文档明确允许，限制是两者不能同时调试、不共享托管类型。实测在 ARM64 进程里先启动 CLR 4 并执行代码，再启动 CoreCLR 10 调用托管方法，然后再次调用 CLR 4，三步都正常。
- **托管异常与原生边界**：
  - 从 `[UnmanagedCallersOnly]` 方法里漏出的异常，以 SEH 异常 `0xE0434352` 穿过原生帧。宿主的 `__try/__except` 接得住，接住后再调用托管代码仍然正常（三种架构实测）。官方没有保证这种用法受支持，不应依赖它。
  - 源生成器 `[GeneratedComClass]` 生成的 CCW 入口自带 try/catch：返回 int 的方法把异常转成 HRESULT，其他返回类型返回默认值（实测生成代码）。
  - 插件自建线程上的未处理异常会结束进程，退出码 `0xE0434352`，宿主自己设的 UEF 没有被调用（实测）。.NET 10 新增的 `ExceptionHandling.SetUnhandledExceptionHandler` 返回 true 时，专用线程与线程池里的未处理异常都不再结束进程（实测两例）。这个处理器全进程只能设一次。
- **CoreCLR 会替换顶层 UEF**：实测启动运行时之后，`SetUnhandledExceptionFilter` 返回的已经不是宿主原来的过滤器；但原生访问冲突仍会经 CLR 的过滤器链到宿主原来的过滤器。
- **一个进程一个运行时**：第一个 host context 决定框架与版本，之后的 `initialize` 只能附着上去：返回 1/2 都算成功，配置不兼容时返回 `0x800080a5`。初始化之后不 `hostfxr_close` 的第一个上下文，会让以后所有的 `initialize` 永久阻塞（设计文档原文）。
- **Win7–8.1**：宿主已有基于 `RtlGetVersion` 的 `GetWindowsVersion()`（`Inkeys/IdtStart.cpp:80`），插件运行时的 `RuntimeOptions.osMajor` 也是从它来的（`Plugin.Host.cpp:477-480`），主版本号小于 10 就判“系统不支持”。.NET 10 的支持列表从 Windows 10 1607 起；Windows Server 2012/2012 R2（6.2/6.3）在 ESU 下也在支持列表里，按主版本号小于 10 判定会把它们一起排除。
- **加载上下文**：`load_assembly_and_get_function_pointer` 本身就会把每个程序集放进一个独立的、不可卸载的加载上下文，并按该程序集的 `.deps.json` 解析依赖（设计文档原文）。宿主插件 DLL 本来就“永不卸载”，托管插件不需要可卸载上下文；何况宿主隔离插件后不再调用它的 `Release`，它持有的 CCW 会让上下文一直存活，可卸载也卸不掉。

## Findings

### 1. 本机检查结果

#### 1.1 各架构运行时（`dotnet --list-runtimes` 与目录核对一致）

| 安装根 | 架构 | Microsoft.NETCore.App | Microsoft.WindowsDesktop.App | host\fxr |
| --- | --- | --- | --- | --- |
| `C:\Program Files\dotnet` | arm64 | 6.0.36、8.0.28、8.0.34、9.0.16、10.0.8、10.0.16、11.0.1 | 同左 | 6.0.36、8.0.28、9.0.16、10.0.8、11.0.1 |
| `C:\Program Files\dotnet\x64` | x64 | 6.0.36、8.0.34、10.0.16、11.0.1 | 6.0.36、8.0.34、10.0.16、11.0.1 | 6.0.36、11.0.1 |
| `C:\Program Files (x86)\dotnet` | x86 | 8.0.34、10.0.16、11.0.1 | 8.0.34、10.0.16、11.0.1 | 11.0.1 |

- `dotnet --info`（ARM64）：SDK 11.0.101，Host 11.0.1，RID `win-arm64`。`dotnet\x64\dotnet.exe --info` 报 Architecture x64，`Program Files (x86)\dotnet\dotnet.exe --info` 报 Architecture x86。

#### 1.2 注册表

- 64 位视图 `HKLM\SOFTWARE\dotnet\Setup\InstalledVersions`：`x64\sharedhost` 与 `arm64\sharedhost` 只有 `Version`、`Path`，没有 `x86` 键。
- 32 位视图 `HKLM\SOFTWARE\WOW6432Node\dotnet\Setup\InstalledVersions`：
  - `arm64\InstallLocation = C:\Program Files\dotnet\`
  - `x64\InstallLocation = C:\Program Files\dotnet\x64\`
  - `x86\InstallLocation = C:\Program Files (x86)\dotnet\`
  - 各 `sharedfx\Microsoft.NETCore.App` 下列有 `10.0.9`、`10.0.10`、`10.0.11`、`10.0.12` 等，磁盘上都不存在，说明这里不随卸载清理。
- 依据：`dotnet/designs` 的 `accepted/2020/install-locations.md`：“the installer will store the install location in 32-bit registry (for both 32-bit and 64-bit installations): `HKLM\SOFTWARE\dotnet\Setup\InstalledVersions\<arch>\InstallLocation` … both installers and the host access only the 32-bit view of the registry”。

#### 1.3 nethost 文件（`C:\Program Files\dotnet\packs\Microsoft.NETCore.App.Host.win-<arch>\<版本>\runtimes\win-<arch>\native\`）

- 三种架构的 10.0.16、11.0.1、8.0.34 目录里都有：`nethost.h`、`hostfxr.h`、`coreclr_delegates.h`、`libnethost.lib`（静态库，约 1.2–1.7 MB）、`libnethost.pdb`、`nethost.dll`、`nethost.lib`（导入库，约 1.7 KB），另有 `apphost.exe`、`comhost.dll`、`ijwhost.dll/.lib`、`singlefilehost.exe`。11.0.1 多一个 `host_error_codes.h`。
- `nethost.h`：`#ifdef NETHOST_USE_AS_STATIC` 时 `NETHOST_API` 为空，否则是 `__declspec(dllimport)`；调用约定 `__stdcall`。
- `libnethost.lib`（10.0.16，x64、x86、arm64 一致）里的链接器指令：`/DEFAULTLIB:LIBCMT`、`libcpmt`、`OLDNAMES`、`uuid.lib`；`/FAILIFMISMATCH:RuntimeLibrary=MT_StaticRelease`、`_ITERATOR_DEBUG_LEVEL=0`、`annotate_string=0`、`annotate_vector=0`。`dumpbin /symbols` 看到的 `@comp.id` 为 `0105899D`，即编译器版本号 35229（MSVC 14.44.35229）。
- `libnethost.lib` 引用的系统 API（`__imp_*`）：CloseHandle、CreateDirectoryW、CreateFileMappingW、CreateFileW、临界区四个函数、FindFirstFileExW/FindNextFileW/FindClose、Get/FreeEnvironmentStringsW、GetConsoleMode、GetCurrentDirectoryW、GetCurrentProcess(Id)、GetEnvironmentVariableW、GetFileAttributes(Ex)W、GetFileSizeEx、GetFinalPathNameByHandleW、GetFullPathNameW、GetLastError、GetModuleFileNameW、GetModuleHandle(Ex)W、GetProcAddress、GetStdHandle、GetTempPathW、IsWow64Process、LoadLibraryA、LoadLibraryExW、MapViewOfFile、MultiByteToWideChar、OutputDebugStringW、RegCloseKey、RegGetValueW、RegOpenKeyExW、WideCharToMultiByte、WriteConsoleW。以上都是 Vista/7 已有的 API。
- Inkeys 工程：`Inkeys/Inkeys.vcxproj` 六个配置都是 `<RuntimeLibrary>MultiThreaded</RuntimeLibrary>`（第 185、226、266、304、344、385 行），预处理定义都含 `NDEBUG` 并取消 `_DEBUG`（如第 181–182 行）；工具集 v143（第 43–78 行），`MinimumRequiredVersion 6.01`（第 208 行）。
- 实验：用 VS 18 自带的 v143 工具集 14.44.35207，以 `/MT /O2` 编译测试宿主，静态链接三种架构 10.0.16 的 `libnethost.lib`，全部链接成功并运行正常。生成测试宿主的编译器（35207）比编译静态库的（35229）略旧，链接没有报错。
- NuGet：`Microsoft.NETCore.App.Host.win-x64` 的版本列表里 10.x 最新为 10.0.16，另有 11.0.1。本机 NuGet 缓存只有 6.0.36。

#### 1.4 hostfxr 导出表（本机各版本 `hostfxr.dll`，`dumpbin /exports`）

- 6.0.36 与 8.0.28：`hostfxr_close`、`get_available_sdks`、`get_dotnet_environment_info`、`get_native_search_directories`、`get_runtime_delegate`、`get_runtime_properties`、`get_runtime_property_value`、`initialize_for_dotnet_command_line`、`initialize_for_runtime_config`、`main`、`main_bundle_startupinfo`、`main_startupinfo`、`resolve_sdk`、`run_app`、`set_error_writer`、`set_runtime_property_value`。
- 9.0.16、10.0.8、11.0.1 在此基础上多了 `hostfxr_resolve_frameworks_for_runtime_config`。
- nethost 总是选安装根下 `host\fxr` 里版本最高的 hostfxr（本机三种架构都选中了 11.0.1，见实验输出）。只装了 .NET 8 的机器上拿到的是 8.x 的 hostfxr，没有上面这个新导出。

### 2. 实验（一次性，位于 `%TEMP%\inkeys-codex\hostprobe\`，未动任何仓库）

- 托管侧：`net10.0` 类库，`EnableDynamicLoading=true`，几个 `[UnmanagedCallersOnly]` 方法：`Ping` 返回 42；`Throw` 不捕获地抛出异常；`ThreadThrow(install)` 视参数调用 `ExceptionHandling.SetUnhandledExceptionHandler`，再分别在 `new Thread` 和 `ThreadPool` 上抛出异常。
- 原生侧：`host.cpp`，静态链接 `libnethost.lib`，按第 3 节的调用链执行；分别编译 ARM64、x64、x86 三个版本。

| 场景 | 结果 |
| --- | --- |
| `version 10.0.0` + `rollForward Disable` | `resolve` 回调：unresolved `Microsoft.NETCore.App req=10.0.0`；`init rc=0x80008096`。错误回调输出 “You must install or update .NET to run this application.”、已找到的 arm64 版本列表、x64/x86 的版本列表，以及 `https://aka.ms/dotnet-core-applaunch?framework=Microsoft.NETCore.App&framework_version=10.0.0&arch=arm64&rid=win-arm64&os=win10` |
| `10.0.0` + `LatestPatch` | resolved `10.0.16`；`init rc=0`；`Ping=42` |
| `12.0.0` + `LatestPatch`（模拟“版本不够”） | 与第一行相同，`0x80008096` |
| `get_hostfxr_path`（三种架构） | arm64：`C:\Program Files\dotnet\host\fxr\11.0.1\hostfxr.dll`；x64：`C:\Program Files\dotnet\x64\host\fxr\11.0.1\hostfxr.dll`；x86：`C:\Program Files (x86)\dotnet\host\fxr\11.0.1\hostfxr.dll` |
| `Throw`，宿主外层 `__try/__except` | 过滤器看到 `0xE0434352`，被接住；接住之后再调用 `Ping` 仍返回 42，连续两次都一样（三种架构） |
| `ThreadThrow(0)` | 进程结束，退出码 `0xE0434352`；运行时向 stderr 写 “Unhandled exception. System.InvalidOperationException: thread boom …”；宿主启动时设的 UEF 没有输出 |
| `ThreadThrow(1)` | 处理器被调用两次（thread boom、pool boom），返回 2，宿主正常退出（三种架构） |
| 运行时启动后调用 `SetUnhandledExceptionFilter` | 返回的旧过滤器已经不是宿主设的（被 CoreCLR 换掉）；接着在原生线程上制造访问冲突，宿主原来的 UEF 收到 `0xC0000005`（被链式调用） |
| 先 `CLRCreateInstance` 启动 CLR 4 并 `ExecuteInDefaultAppDomain(System.Int32.Parse("4242"))`，再承载 CoreCLR 10 并 `Ping`，再调用一次 CLR 4 | 两次 CLR 4 调用都返回 4242，`Ping=42`；进程里同时有 `clr.dll` 与 `coreclr.dll` |

- 无法实测：完全没装 .NET 的机器；只装了 .NET 8/9 的机器。后者拿到的 hostfxr 低于 10，按 hostfxr 的兼容规则应当照样能解析 10.x 框架（未证实）。

### 3. 官方承载接口要点（出自 `dotnet/runtime` 的 `docs/design/features/native-hosting.md` 与本机头文件）

- `get_hostfxr_path(buffer, &size, parameters)`：`parameters` 为空时，“hostfxr is located using the environment variable or global registration”。`install-locations.md` 给出的查找顺序是：宿主所在目录（只对 apphost 有意义）→ `DOTNET_ROOT`（或 `DOTNET_ROOT(x86)`）→ 注册表登记的位置（32 位视图）→ 默认位置。环境变量文档还写了带架构后缀的 `DOTNET_ROOT_X64`、`DOTNET_ROOT_X86`、`DOTNET_ROOT_ARM64`，并说明“the default location for the x64 runtimes on an arm64 OS is under an x64 subfolder”。传 `assembly_path` 时会“located as if the assembly_path is the apphost”，也就是先看该目录本身（官方示例就是这么传的）。注意：用户设置的 `DOTNET_ROOT*` 会影响宿主选到哪一份运行时。
- `hostfxr_initialize_for_runtime_config`：只处理框架的 `.deps.json`，不处理组件自己的；“can be called multiple times in a process”；返回 `Success_HostAlreadyInitialized`（1）或 `Success_DifferentRuntimeProperties`（2）时都算成功；配置与已加载的运行时不兼容时返回 `HostIncompatibleConfig`（`0x800080a5`）。
- 多个上下文：第一个上下文会阻塞其他 `initialize`，直到它真正启动运行时或被关闭；“An initialized but not closed host context is considered abandoned. Abandoned first host context will cause infinite blocking of any future hostfxr_initialize... calls.”
- `hostfxr_get_runtime_delegate` 会真正启动运行时。返回的函数指针在 x86 上一律是 `__stdcall`。`.NET 8+` 允许把上下文句柄传空，表示“当前活动的上下文”。
- `hdt_load_assembly_and_get_function_pointer`：“load the specified assembly in isolation (into its own AssemblyLoadContext) and it will use AssemblyDependencyResolver”；“The helper will always load the assembly into an isolated load context”；同一程序集多次请求只加载一次；“Currently there's no way to unload the managed component”。
- `hdt_get_function_pointer`（.NET 5+）：只在默认加载上下文里找类型（.NET 11 起可以指定上下文）。用 `initialize_for_runtime_config` 初始化时，默认上下文里只有框架程序集。
- `hdt_load_assembly`（.NET 8+）：按路径把程序集加载进默认上下文（.NET 11 起可以指定上下文）。
- `hostfxr_set_error_writer`：按线程注册；没注册时错误写到 stderr（Inkeys 没有控制台，必须注册）；hostfxr 调用 hostpolicy 期间，回调会一并转过去。
- 错误码（`host_error_codes.h`，11.0.1 包）：`CoreHostLibMissingFailure 0x80008083`、`FrameworkMissingFailure 0x80008096`、`HostApiBufferTooSmall 0x80008098`、`InvalidConfigFile 0x80008093`、`HostInvalidState 0x800080a3`、`HostIncompatibleConfig 0x800080a5`、`CoreClrInitFailure 0x80008089`；判断成功用 `>= 0`。
- 官方示例 `dotnet/samples/core/hosting/src/NativeHost/nativehost.cpp` 的注释：“The .NET Runtime does not support unloading any of its native libraries. Running dlclose/FreeLibrary on any .NET libraries produces undefined behavior.” 示例在取到委托后立即 `close_fptr(cxt)`。
- Learn《Write a custom .NET host》：nethost/hostfxr 承载接口“only support framework-dependent deployments”；“Only one runtime can be loaded inside a single process”。

### 4. `runtimeconfig.json` 怎么写

- 用 SDK 11 编译 `net10.0` 类库（`EnableDynamicLoading=true`、`RollForward=Disable`）生成的文件：

```json
{
  "runtimeOptions": {
    "tfm": "net10.0",
    "rollForward": "Disable",
    "framework": { "name": "Microsoft.NETCore.App", "version": "10.0.0" },
    "configProperties": {
      "System.Runtime.Serialization.EnableUnsafeBinaryFormatterSerialization": false
    }
  }
}
```

  Release 配置还会多一项 `System.Reflection.Metadata.MetadataUpdater.IsSupported: false`。
- `rollForward` 各取值（Learn《Select the .NET version to use》的表格，以请求 8.0.0、本机有 8.2.0/8.2.3/8.4.5/9.0.0/9.0.6/9.7.8 为例）：`Minor` → 8.2.3（有 8.0.1 时选 8.0.1）；`Major` → 8.2.3（有 8.0.1 时选 8.0.1）；`LatestPatch` → 失败（有 8.0.1 时选 8.0.1）；`LatestMinor` → 8.4.5；`LatestMajor` → 9.7.8；`Disable` → 失败。可见 `Disable` 要求完全相同的版本号，前面的实验也证实了这一点。
- 优先级：先看 runtimeconfig，再看 `DOTNET_ROLL_FORWARD` 环境变量（覆盖前者），最后看 `--roll-forward` 参数。另有 `DOTNET_ROLL_FORWARD_TO_PRERELEASE`。环境变量由进程内的 hostfxr 读取，所以会影响 Inkeys。
- 两种取向：
  - 固定 10.x（`LatestPatch` 或默认的 `Minor`；.NET 只发补丁版本，两者在 10.x 上效果相同）：行为可预期；机器上只有 .NET 11 时托管插件不加载。
  - 允许滚到 11（`Major`）：只在 10.x 全缺时才用 11；托管插件会跑在没测过的主版本上。.NET 主版本之间的兼容性没有保证（Learn 同页提示 “familiarize yourself with the level of .NET runtime compatibility”）。
- 框架选择：只写 `Microsoft.NETCore.App`，用户装“.NET Runtime”就够了；写 `Microsoft.WindowsDesktop.App`（它自带 NETCore.App），插件就能用 WinForms/WPF，但用户必须装“.NET Desktop Runtime”。决定框架集合的是第一个上下文，`load_assembly_and_get_function_pointer` 不看插件自己的 runtimeconfig，所以引用了 WindowsDesktop 的插件放在只有 NETCore.App 的运行时里会在加载程序集时失败（按机制推断，未实测）。
- 官方下载直链（`curl -I` 核对，2026-12-14 都跳转到 10.0.16）：`https://aka.ms/dotnet/10.0/dotnet-runtime-win-{x64,arm64,x86}.exe`、`https://aka.ms/dotnet/10.0/windowsdesktop-runtime-win-{x64,arm64,x86}.exe`；总页 `https://dotnet.microsoft.com/download/dotnet/10.0`。hostfxr 自己的错误文本里也带一个按架构拼好的链接 `https://aka.ms/dotnet-core-applaunch?...&arch=<arch>&rid=win-<arch>`（见第 2 节）。

### 5. 与 .NET Framework（PptCOM）并存

- Learn《Exposing .NET Core components to COM》（`expose-components-to-com.md`）：“loading both .NET Framework and .NET Core into the same process does have diagnostic limitations. The primary limitation is the debugging of managed components as it is not possible to debug both .NET Framework and .NET Core at the same time. In addition, the two runtime instances don't share managed assemblies… all interactions must be restricted to the exposed COM interface contracts.”
- 父任务 `design.md` 第 1 节第 10 条已记录同一结论。
- 实测见第 2 节最后一行。Inkeys 的 PptCOM 是以 COM 方式激活 CLR 4（`Inkeys.rc:174` 把 `PptCOM.dll` 作为 `DLL` 资源，`PptCOM.csproj` 是 `TargetFrameworkVersion v4.0`、`AnyCPU`），与实验里用 `CLRCreateInstance` 启动的方式不同（未在真实 PptCOM 路径上实测）。

### 6. 托管引导程序集的设计要点

#### 6.1 加载上下文

- 两种得到“每个插件一个上下文”的方式：
  1. 宿主对每个插件直接调用 `load_assembly_and_get_function_pointer(插件主程序集, 入口类型, 入口方法, UNMANAGEDCALLERSONLY_METHOD)`：运行时自动为它建一个隔离上下文，并按它的 `.deps.json` 解析依赖。这个上下文的类型是内部的，不能自定义解析规则，也不能卸载。
  2. 宿主只对引导程序集调用一次，由引导程序集为每个插件 `new` 一个 `AssemblyLoadContext` 子类，按 `AssemblyDependencyResolver` 解析，并自定义哪些程序集回落到默认上下文（ClassIsland 的做法，见父任务 `research/classisland-plugin-system.md` 第 2 节“隔离”）。本任务 `prd.md` 的 C3 已经写定“由一个托管引导程序集加载各插件”。
- 卸载：Learn《How to use and debug assembly unloadability》列出的限制是：C++/CLI 程序集不支持；ReadyToRun 代码被忽略；还要遵守 collectible 程序集的通用限制（普通类型不能静态引用 collectible 程序集里的类型）。运行时设计文档 `unloadability.md` 写明 COM 互操作的对象会让上下文一直存活。宿主插件 DLL 永不卸载（`plugin-host.md` 第 3.4 节），托管插件也没有卸载的需要。
- 运行时是全进程共享的，插件之间仍然共用：线程池、GC、`AppContext` 开关，以及“全进程只能设一次”的处理器（`ExceptionHandling.SetUnhandledExceptionHandler`、`SetFatalErrorHandler`）。

#### 6.2 托管与原生之间的 COM 风格接口

- 三种做法：
  - 手写函数指针表：托管侧用 `delegate* unmanaged[Stdcall]<…>` 按 `abi.h` 的虚表顺序调用宿主接口；插件实现的接口（`IInkeysPlugin`、`IInkeysCallback`、两个 Sink）需要自己构造虚表，用 `[UnmanagedCallersOnly]` 静态方法加 `GCHandle` 找回对象，引用计数也要自己写。
  - `ComWrappers` 手写子类：运行时负责引用计数与对象身份，虚表仍要自己填（Learn 的 `tutorial-comwrappers.md`）。
  - 源生成 `[GeneratedComInterface]` / `[GeneratedComClass]` 加 `StrategyBasedComWrappers`（.NET 8 起）：接口声明一次，两个方向的封送代码都在编译期生成。Learn《Source generation for ComWrappers》：“The only supported interface base is IUnknown”；默认把 HRESULT 转成异常，加 `[PreserveSig]` 则保留原签名。
- 实测（SDK 11.0.101，`net10.0`）：照 `abi.h` 写的 `IInkeysString`（`[PreserveSig] nint Data(); [PreserveSig] uint Length();`）、`IInkeysCallback`（`[PreserveSig] int Invoke();`）以及一个 `[GeneratedComClass]` 实现都编译通过。生成的 CCW 入口形如：

```csharp
[UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvMemberFunction) })]
internal static int ABI_Invoke(ComWrappers.ComInterfaceDispatch* __this_native)
{
    ...
    try { @this = ComInterfaceDispatch.GetInstance<IInkeysCallback>(__this_native); __retVal = @this.Invoke(); }
    catch (System.Exception __exception)
    { __retVal = ExceptionAsHResultMarshaller<int>.ConvertToUnmanaged(__exception); }
    return __retVal;
}
```

  返回 `nint` 的 `ABI_Data` 在 catch 里用 `ExceptionAsDefaultMarshaller<nint>`，返回 0。
- 这些做法都与 AOT/裁剪无关：插件由宿主以 JIT 方式承载（设计文档最后一节《Incompatible with trimming》说明 native hosting 与裁剪不兼容）。源生成方案的好处是代码量小、引用计数与对象身份由运行时管理、异常自动折算成 HRESULT。代价有三：接口声明要和 `abi.h` 逐项对齐；`BOOL`、`REFIID`、带 `size` 的结构体指针要手动映射成 `int`、`Guid*`、`T*`；ComWrappers 不做套间封送（Inkeys 的接口本来就是自由线程，宿主服务可以从任意线程调用，见 `abi.h` 通用规则第 5 条）。
- 以上各点没有在真实的 Inkeys 宿主上验证（未实测）：x86 上 `CallConvMemberFunction` 与 `__stdcall` COM 方法的对应，以及带 `size` 字段的结构体在 32 位下的布局。

#### 6.3 异常不得越过原生边界

- `[UnmanagedCallersOnly]` 的限制（API 文档）：必须 `static`；不能被托管代码调用；参数必须是 blittable；不能是泛型。文档没有写异常漏出时会怎样。实测见第 2 节：在 Windows 上它以 SEH `0xE0434352` 继续传播。
- API 提案 dotnet/runtime#101560（.NET 10 落地为 `ExceptionHandling.SetUnhandledExceptionHandler(Func<Exception,bool>)`）的语义：
  - “only exceptions that can be caught and ignored will cause the handler to be invoked (i.e. stack overflow will not)”
  - “when an exception is handled via a handler in a user-started thread, the thread will still exit (but not escalate to process termination)”
  - “when an exception is handled in a task-like scenario on an infrastructure thread (thread pool, finalizer queue...), the execution of tasks will continue”
  - “a reverse pinvoke will not install the try/catch like above”
  - API 文档：只能设一次，再设抛 `InvalidOperationException`；“Scenarios such as REPLs or game scripting that host plug-ins …”
- `AppDomain.UnhandledException` 只能通知，阻止不了进程结束（API 提案背景段：“Unhandled exceptions on finalizer thread, threadpool threads or user created threads will take down the whole process”）。
- 能用的手段：
  1. 引导程序集与 SDK 里每个 `[UnmanagedCallersOnly]` 入口最外层 try/catch，返回 HRESULT。
  2. 插件实现的接口用源生成 CCW（自带 try/catch），或者手写时同样包一层。
  3. 引导程序集启动时调用 `ExceptionHandling.SetUnhandledExceptionHandler`，把插件自建线程与线程池上的未处理异常归到某个插件、通知宿主隔离并禁用它，返回 true 让进程继续运行。归因的思路是：从异常栈帧取 `MethodBase.DeclaringType.Assembly`，再用 `AssemblyLoadContext.GetLoadContext` 找到所属插件（未实测）。
  4. 宿主现有的 `Guarded`/`InvokeGuarded`（`__try/__except`）仍是最后一道防线。从托管代码漏出的 `0xE0434352`，出错地址在 KernelBase（`RaiseException`）里，按 `plugin-host.md` 第 3.5 节的规则会被认作插件的错误并隔离。
- 宿主崩溃处理器：插件自建线程上的托管未处理异常不经过宿主的 UEF（实测），`CrashHandler::UnhandledExceptionHandler` 里的插件归因因此不会执行；第 3 点的处理器是唯一能归因的地方。若这个处理器也没接住，进程结束时会话记录里不会有“正在执行的插件回调”。
- CoreCLR 替换顶层 UEF：`CrashHandler::Initialize()` 保存的 `PreviousFilter`（`Helper.CrashHandler.cpp:164`）在运行时启动之后已经不在顶层；原生异常仍会链回宿主的过滤器（实测）。`CrashHandler::Shutdown()` 会把 UEF 恢复成 `PreviousFilter`（`Helper.CrashHandler.cpp:199`），从而把 CLR 的过滤器从链上摘掉；这对退出阶段有什么影响未分析。

### 7. Win7 / 8 / 8.1 判定

- 微软 `dotnet/core` 仓库 `release-notes/10.0/supported-os.md` 的 Windows 一行：`11 26H1 … 10 21H2 (E), 10 21H2 (IoT), 10 1809 (E), 10 1607 (E)`，架构 Arm64、x64、x86；Windows Server 一行 `2025, 23H2, 2022, 2019, 2016, 2012-R2, 2012`（2012/2012 R2 需 ESU）；附注 “The x64 and x86 emulators are supported on Windows 11 Arm64”。Windows 7/8/8.1 不在列表里。
- 宿主现有代码：
  - `Inkeys/IdtStart.cpp:80` `GetWindowsVersion()` 经 `ntdll!RtlGetVersion` 取真实版本，不受兼容性清单影响。
  - `Inkeys/Inkeys/Plugin/Plugin.Host.cpp:477-480` 把它写进 `RuntimeOptions.osMajor/osMinor/osBuild`，`inkeys.hostinfo` 的 `GetSystemVersion` 就从这里取值（`Plugin.Runtime.cpp:1513-1520`）。
  - `Plugin.Host.cpp:102` 的 `Environment()` 现在写死 `environment.managedSupported = false`；`Plugin.Catalog.cpp:138-139` 在 `entryType == Dotnet && !managedSupported` 时判 `Blocker::ManagedUnsupported`（行号为 2026-12-14 含 Part A 未提交改动的工作区）。
- 判定口径：主版本号小于 10 → “系统不支持”，不尝试加载。是否再加一道内部版本号 ≥ 14393 的下限，以及如何处理 Server 2012/R2，需要另行裁定。

## External References

- [Write a custom .NET host（Learn）](https://learn.microsoft.com/dotnet/core/tutorials/netcore-hosting) — 承载步骤、只支持框架依赖、一个进程一个运行时。
- [dotnet/runtime: docs/design/features/native-hosting.md](https://github.com/dotnet/runtime/blob/main/docs/design/features/native-hosting.md) — 各 API 的语义、多上下文同步、隔离加载上下文。
- [dotnet/samples: core/hosting](https://github.com/dotnet/samples/tree/main/core/hosting) — NativeHost 示例（`nativehost.cpp`）。
- [dotnet/designs: accepted/2020/install-locations.md](https://github.com/dotnet/designs/blob/main/accepted/2020/install-locations.md) — hostfxr 查找顺序、注册表 32 位视图。
- [.NET environment variables（Learn）](https://learn.microsoft.com/dotnet/core/tools/dotnet-environment-variables) — `DOTNET_ROOT_<ARCH>`、`DOTNET_ROLL_FORWARD`。
- [Select the .NET version to use（Learn）](https://learn.microsoft.com/dotnet/core/versions/selection) — roll forward 各取值。
- [Exposing .NET Core components to COM（Learn）](https://learn.microsoft.com/dotnet/core/native-interop/expose-components-to-com) — 与 .NET Framework 同进程。
- [Source generation for ComWrappers（Learn）](https://learn.microsoft.com/dotnet/standard/native-interop/comwrappers-source-generation)
- [Assembly unloadability（Learn）](https://learn.microsoft.com/dotnet/standard/assembly/unloadability)
- [ExceptionHandling 类（API 文档，.NET 10 起）](https://learn.microsoft.com/dotnet/api/system.runtime.exceptionservices.exceptionhandling) 与 [dotnet/runtime#101560](https://github.com/dotnet/runtime/issues/101560)
- [.NET 10 supported OS](https://github.com/dotnet/core/blob/main/release-notes/10.0/supported-os.md)

## Related Specs

- `.trellis/spec/native-desktop/plugin-host.md` — 第 3.4 节（工作线程、插件 DLL 永不卸载）、第 3.5 节（`Guarded`、出错地址判定、会话记录、崩溃归因）、第 4 节（`dotnet` 入口现在显示“此版本不支持”）、第 7 节（托管插件只能以新增服务的方式加入）。
- `.trellis/spec/ppt-interop/` — PptCOM 的契约（本次未展开）。

## Caveats / Not Found

- 未实测：没有任何 .NET 的机器、只装了 .NET 8/9 的机器、Windows 10 1607/1809 上的行为。
- 未实测：真实 PptCOM（COM 激活 CLR 4）与 CoreCLR 同进程；实验里 CLR 4 是用 `CLRCreateInstance` 启动的。
- 实验在 ARM64 上做；x64、x86 进程跑在本机的模拟层上，没有在原生 x64/x86 机器上验证。
- 漏出 `[UnmanagedCallersOnly]` 的异常能被 SEH 接住、之后运行时仍可用，这只是 .NET 10.0.16 上的实测现象，官方文档没有保证。
- 没有找到官方文档说明 CoreCLR 会替换 UEF 并链式调用旧过滤器，这一条也是实测现象。
- 用户设置的 `DOTNET_ROOT*`、`DOTNET_ROLL_FORWARD` 会改变解析结果；宿主是否要在进程内清掉这些变量，未研究。
