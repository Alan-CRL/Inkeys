# Research: SecRandom 集成 SDK 与宿主旧版 SecRandom 组件的删除清单

- **Query**：`SecRandom.Integration.Client` 1.2.0 的目标框架、依赖、许可证、用法、错误与传输方式；SecRandom 未运行 / 未启用自动化 IPC 时的表现；适合 Inkeys 插件的探测方案；宿主里旧版 SecRandom 组件的删除清单。
- **Scope**：mixed（官网文档 + NuGet 包 + 两个上游仓库的源码 + 宿主代码）
- **Date**：2026-12-14

## 结论摘要

- **包**：`SecRandom.Integration.Client` 1.2.0 是 NuGet 上唯一的版本（flatcontainer 索引里只有 1.2.0）。目标框架只有 `lib/net8.0`；唯一依赖是 `SecRandom.Integration.Abstractions` 1.2.0（也只有 `net8.0`，没有依赖）；许可证 `GPL-3.0-only`（注意是 only，不是 or-later）；作者 SECTL；源码仓库 `SECTL/SecRandom-Integration-SDK`，提交 `3a5c19d4`。包里另有 `contentFiles/any/any/SecRandom.Integration.Client.official-proof.json`，`copyToOutput=true`，会被复制进插件的生成输出；只有“结果通知 / 浮窗联动”需要它，自动化 IPC 用不到。包内不带 XML 文档。
- **用法**：`var client = new AutomationClient();`（可传管道名，默认 `SecRandom_IPC_SecRandom_3F2A1B0E`）。快速抽取：`await client.DrawAsync(DrawChannel.Quick, null, token)`，发出的方法是 `draw.quick.trigger`，不带参数。1.2 不允许给快抽传 `DrawOptions` 覆盖，传了直接抛 `ArgumentException`。状态：`PingAsync`（`system.ping` → `PingResult(bool Pong, DateTimeOffset ServerTime)`）、`GetIntegrationStatusAsync`（`system.integration.status` → `JsonElement`，含 `urlProtocolEnabled`、`automationIpcEnabled`、`singleInstancePipe`、`eventPipe`）、`GetInfoAsync`（`system.info` → 版本、协议、平台、产品）。
- **传输**：当前用户的命名管道 `\\.\pipe\SecRandom_IPC_SecRandom_3F2A1B0E`。客户端 `PipeOptions.Asynchronous | CurrentUserOnly`；每次调用新建一个连接，写一行 UTF-8 JSON（v2 信封 `{"version":2,"type":"rpc","id":…,"method":…,"params":…}`），读一行响应，然后关闭。服务端最多 8 个并发连接；连上后 5 秒内收不到请求行就回超时帧。
- **超时与错误**：
  - 连接超时写死 3 秒（`ConnectAsync(TimeSpan.FromSeconds(3), token)`），SecRandom 未运行时 3 秒后抛 `TimeoutException`。
  - 读响应只看调用方传的 `CancellationToken`，客户端自己没有读超时，插件必须自己传带超时的 token。
  - 服务端返回 `ok:false` 时抛 `AutomationException`（`Code`、`Message`、`Retryable`、`Details`）。
  - 响应为空、过大、`id` 不匹配时抛 `InvalidDataException`；请求帧超过 256 KiB 时抛 `InvalidOperationException`。
  - 其余是标准 .NET 异常（取消抛 `OperationCanceledException`、管道 I/O 抛 `IOException`、权限不符抛 `UnauthorizedAccessException`）。
- **两种“不可用”分别得到什么**：
  - **SecRandom 未运行**：管道不存在，任何调用都在 3 秒连接超时后抛 `TimeoutException`（看源码推断，未实测）。
  - **运行但关闭了自动化 IPC**：所有 `rpc` 都返回 `ipc_disabled`，表现为 `AutomationException.Code == "ipc_disabled"`。这一判断在服务端进入方法表之前，所以连 `system.ping` 也一样。
  - **初始设置（OOBE）未完成**：返回 `oobe_required`（`retryable: true`）。
  - 只有 `type:"hello"` 握手不受 IPC 开关限制，会返回 `serverVersion`，但 C# 客户端没有封装 hello。
- **探测会不会打扰 SecRandom**：IPC 开着时，每个 `rpc`（包括 `system.ping`）都会往 SecRandom 数据目录的 `logs\ipc-audit-yyyyMMdd.jsonl` 追加一行审计记录（单文件 5 MB 滚动、保留 7 天）；`ipc_disabled` 与 `oobe_required` 在记审计之前就返回，不写记录。每 3 秒 ping 一次，一天约 2.9 万行。只看管道在不在则完全不碰 SecRandom：用 `WaitNamedPipeW(path, 1)`，IslandCaller 插件就是这么做的；或者枚举 `\\.\pipe\`。
- **探测建议**：每 3 秒只查管道是否存在，零开销，与 IslandCaller 一致。管道从无到有时（以及之后低频地，例如每 30–60 秒）用一次带 2 秒超时 token 的 `PingAsync` 确认 IPC 已开启。点击时直接 `DrawAsync(Quick)`，失败（`ipc_disabled`、`TimeoutException` 等）立即把按钮置灰。在插件工作线程上不能阻塞，所以 IPC 调用要放到插件自己的异步上下文里（`Task`），做完再回到工作线程更新按钮。
- **删除清单要点**：
  - 三个旧组件 ID：`Component.ShortcutButton.RollCall.SecRandom1`、`Component.ShortcutButton.RollCall.SecRandom2`、`Component.ShortcutButton.RollCall.SecRandom2Compat`。
  - 照 `bcfaee93` 的做法，把这三个 ID 加进 `Bar.LayoutModel.cppm` 的 `retiredIds`，读布局时丢弃；它们不是 `Inkeys.` 前缀，留着会被当作“未注册的扩展按钮”永久保留。
  - 删除 `Helper/Helper.SecRandom.cppm` 时，连同它对 `Plugin/Builtin/IslandCaller/NamedPipe.h` 的过渡 `#include`（第 8–9 行）一起去掉；`Plugin/Builtin/IslandCaller/NamedPipe.h` 本身保留，归内置 IslandCaller 插件。
  - `ComponentActions` 里的 `AsyncComponentAction` 类与 `quickDraw` 实例只服务于 SecRandom 2 快抽，删掉以后 `ShutdownComponentActions()` 变成空函数（调用方 `Bar.Initialization.cpp:290`），这个函数删不删需要定。
  - `ui3_input_tests.cpp` 里标着 “SecRandom” 的管道用例测的是 `NamedPipe.h`，不在删除范围内（只是断言文字里带有 SecRandom 字样）。

## Findings

### 1. 官网文档（`curl -sL` 抓取，正文转成文本后阅读）

#### 1.1 `https://secrandom.sectl.cn/dev/integration.html`（集成 SDK 概览与安装）

- 组件：`SecRandom.Integration.Client`（C# 自动化 IPC、结果接收和浮窗联动）；`SecRandom.Integration.Abstractions`（公共数据和协议类型）；`SecRandom.DrawKit`（独立抽取）；Python/Rust/C++ 绑定。
- 安装：`dotnet add package SecRandom.Integration.Client --version 1.2.0`。“运行时目标为 .NET 8 或兼容版本；构建 SDK 源码需要 .NET 10 SDK。”“1.1.0 可通过 CallAsync 调用 v2 方法；文中的便捷方法需要 1.2.0。”
- 前提：“本体联动仅支持桌面版 SecRandom 3.2.0 及以上。启动本体，完成初始设置并启用自动化 IPC；客户端与本体必须运行在同一台机器、同一用户下。”“IPC 不绕过本机安全验证、功能开关或集控锁定；接入程序应处理拒绝和超时。”
- 许可：“集成 SDK 以 GNU GPLv3 开源。使用和再分发时请遵守许可证，并在应用的关于页面、文档或其他适当位置注明来源。例如……联动本体：抽取功能由 SecRandom 提供，通过 SecRandom 集成 SDK 联动。”

#### 1.2 `https://secrandom.sectl.cn/dev/integration/api.html`（IPC API 与事件）

- 方法对照：状态与能力 `system.ping`、`system.info`、`system.capabilities`、`system.integration.status`、`state.windows`、`state.draw`、`state.runtime` ↔ `PingAsync`、`GetInfoAsync`、`GetCapabilitiesAsync`、`GetIntegrationStatusAsync`、`GetWindowsStateAsync`、`GetDrawStateAsync`、`GetRuntimeStateAsync`；抽取 `draw.rollCall.*`、`draw.quick.trigger`、`draw.lottery.*` ↔ `DrawAsync` 等。
- “快速抽取只支持 trigger。”“先调用 system.capabilities 判断版本支持情况。”
- 结果通知（`NotificationReceiver`）和浮窗联动需要未经修改的官方客户端程序集与 `official-proof.json`；“接入应用本身可以自行构建，独立抽取和自动化 IPC 不需要官方 proof”；“单文件打包或裁剪也可能影响验证”。

#### 1.3 `https://secrandom.sectl.cn/dev/integration/quickstart.html`

- 示例：`var client = new AutomationClient();` … `catch (AutomationException ex) { … ex.Code … }`。
- “快速抽取按本体设置执行，1.2 会拒绝快抽参数覆盖。”“启动进程、连接失败、取消与超时还可能抛出标准 .NET 异常。”“不要对可能已执行的抽取盲目重试。”

#### 1.4 `https://secrandom.sectl.cn/dev/ipc_url.html`（IPC & URL 协议）

- “两者都不开放 TCP/HTTP 端口，只使用 PipeOptions.CurrentUserOnly 的命名管道。”“管道名固定，仅当前用户可连接；单连接一次只处理一帧。”
- “基础设置中的 AutomationIpcEnabled 控制 v1 JSON 与 v2 RPC；关闭后返回 ipc_disabled。”
- v1 管道：`SecRandom_IPC_SecRandom_3F2A1B0E`；v2 用同一管道，按 `version` 分流；事件管道 `SecRandom_IPC_Events_SecRandom_3F2A1B0E`。
- “请求行长上限是 8 KiB（ProtocolRequestParser.MaxRequestLength），超过即回 invalid_request”（`maxFrameBytes: 262144` 只是读缓冲区的大小）。
- 握手（可选）：`{"version":2,"type":"hello",…}` → `{"version":2,"type":"welcome","protocolVersion":2,"serverVersion":"v3.x","methodsDigest":"…"}`。
- 错误码：`protocol_disabled`、`ipc_disabled`、`invalid_request`、`unsupported_version`、`unsupported_method`、`invalid_command`、`invalid_parameter`、`missing_parameter`、`not_found`、`page_not_found`、`page_not_available`、`invalid_state`、`feature_disabled`、`authorization_denied`、`local_verification_required`、`oobe_required`、`url_activation_forbidden`、`busy`、`timeout`、`internal_error`、`pipe_unavailable`，以及抽取被拒时的 `draw_denied`、`draw_locked`、`blocked_by_class_time`、`list_not_found`。`retryable` 为 true 的典型码：`authorization_denied`、`oobe_required`、`busy`、`timeout`、`feature_disabled`、`local_verification_required`。
- “快速抽取只能走 draw.quick.trigger（它会真正执行一次抽取，不是单纯开窗）。”v1 的 `roll_call/quick_draw` 对应 v2 的 `draw.quick.trigger`。

### 2. NuGet 包（下载到 `%TEMP%\inkeys-codex\secrandom-nupkg\`，只读）

- `https://api.nuget.org/v3-flatcontainer/secrandom.integration.client/index.json` → `{"versions":["1.2.0"]}`；`secrandom.integration.abstractions` 同样只有 1.2.0。文档说 1.1.0 可用 `CallAsync`，但 NuGet 上查不到 1.1.0（未证实是否已被删除）。
- `SecRandom.Integration.Client.nuspec`：`<license type="expression">GPL-3.0-only</license>`；`<repository type="git" url="https://github.com/SECTL/SecRandom-Integration-SDK" commit="3a5c19d48f8d9d125b86fbc55be65786f878f3e0" />`；`<group targetFramework="net8.0"><dependency id="SecRandom.Integration.Abstractions" version="1.2.0" exclude="Build,Analyzers" /></group>`；`<files include="any/any/SecRandom.Integration.Client.official-proof.json" buildAction="None" copyToOutput="true" />`。
- 包内文件：`lib/net8.0/SecRandom.Integration.Client.dll`、`contentFiles/any/any/…official-proof.json`、`.signature.p7s`。`Abstractions` 包内文件：`lib/net8.0/SecRandom.Integration.Abstractions.dll`。两个包都没有 XML 文档文件。
- 对 Inkeys 插件的影响：两个 DLL 以普通依赖的形式进入插件目录，由插件自己的 `.deps.json` 解析。它们在 .NET 10 运行时上可以使用（`net8.0` 库向上兼容，未实测）。

### 3. 客户端源码（`SECTL/SecRandom-Integration-SDK@3a5c19d4`，经 `gh api` / raw 读取）

- `src/SecRandom.Integration.Abstractions/AutomationContracts.cs`：
  - `AutomationProtocol.Version = 2`、`MaxFrameBytes = 256 * 1024`、`PipeName = "SecRandom_IPC_SecRandom_3F2A1B0E"`、`EventPipeName = "SecRandom_IPC_Events_SecRandom_3F2A1B0E"`。
  - `enum DrawChannel { RollCall, Quick, Lottery }`；`DrawChannelExtensions.Method`：`Quick => "draw.quick.trigger"`。
  - `AutomationError(Code, Message, Retryable = false, Details = null)`；`AutomationException : Exception`，带 `Error`、`Code`、`Retryable`、`Details`，消息为 `"{code}: {message}"`。
- `src/SecRandom.Integration.Client/AutomationClient.cs`：
  - 构造：`public AutomationClient(string? pipeName = null)`，空则用 `AutomationProtocol.PipeName`。
  - `CallAsync(method, parameters, token)`：`new NamedPipeClientStream(".", _pipeName, PipeDirection.InOut, PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly)`；`await pipe.ConnectAsync(TimeSpan.FromSeconds(3), cancellationToken)`；严格 UTF-8 的 `StreamWriter`/`StreamReader`；请求 id 为 `Guid.NewGuid().ToString("N")`；`WriteLineAsync` → `FlushAsync(token)` → `ReadLineAsync(token)`。响应为空或超过 256 KiB 抛 `InvalidDataException`；版本、类型、id 不匹配抛 `InvalidDataException`；`!response.Ok` 抛 `AutomationException`。
  - `DrawAsync(channel, options, token)`：`channel == Quick && options.HasDrawOverrides` 时抛 `ArgumentException("Quick draw uses SecRandom's current settings and does not support overrides.")`；`OpenMainWindow` 为真时先调 `window.show`；然后 `CallAsync(channel.Method(), options.ToParameters(), token)`，没有覆盖项时参数为 `null`。
- `src/SecRandom.Integration.Client/AutomationClient.Commands.cs`：
  - `public sealed record PingResult(bool Pong, DateTimeOffset ServerTime);`
  - `PingAsync(token) => CallForAsync<PingResult>("system.ping")`；`GetInfoAsync => CallForAsync<SystemInfo>("system.info")`；`GetCapabilitiesAsync`、`GetIntegrationStatusAsync` 返回 `JsonElement`。
  - `CallForAsync<T>`：结果为空时抛 `InvalidDataException("The automation response has no result.")`。
  - 快抽没有专门的便捷方法，只能 `DrawAsync(DrawChannel.Quick)`。对 `Quick` 调用 `ConfigureDrawAsync` / `StartDrawAsync` / `StopDrawAsync` / `ResetDrawAsync` 会抛 `ArgumentException("Quick draw supports trigger only.")`。
- `SecRandom.Integration.Client.csproj`：`<TargetFramework>net8.0</TargetFramework>`，引用 Abstractions 工程。

### 4. 服务端源码（`SECTL/SecRandom@master`，2026-12-05 推送）

- `SecRandom.Core/Services/SingleInstance/SingleInstanceService.cs`：
  - `AppId = "SecRandom_3F2A1B0E"`、`IpcPipeName = "SecRandom_IPC_" + AppId`、`EventPipeName = "SecRandom_IPC_Events_" + AppId`；`FrameReadTimeout = 5s`、`ResponseReadTimeout = 30s`；`MaxConcurrentConnections = 8`。
  - 监听循环：`new NamedPipeServerStream(IpcPipeName, InOut, maxNumberOfServerInstances: 8, Byte, Asynchronous | CurrentUserOnly)` → `WaitForConnectionAsync` → 每个连接单独一个任务处理。连上后 5 秒内读不到一行，就回 `timeout` 传输失败帧。以 `{` 开头且 `version == 2`、`type` 为 `rpc` 或 `hello` 的帧交给 `AutomationRequestReceived`。
- `SecRandom/Services/Ipc/AutomationIpcServer.cs` 的 `HandleFrameAsync`，按顺序：
  1. 解析失败 → 失败帧。
  2. `type == "hello"` → `welcome`（带 `GlobalConstants.Version` 与 `methodsDigest`），**不检查 IPC 开关**。
  3. `!config.Data.General.Basic.AutomationIpcEnabled` → `ipc_disabled`，消息“自动化 IPC 已在设置中关闭。”
  4. `App.IsOobeActive` → `oobe_required`（`retryable: true`）。
  5. 交给 `registry.InvokeAsync`：`AutomationRpcException` 转为对应错误码；取消转为 `timeout`；其他异常转为 `internal_error`。
- `SecRandom/Services/Ipc/AutomationCommandRegistry.cs`：
  - `InvokeAsync`：未知方法 → `unsupported_method`；其余在执行后（成功或失败）都调用 `audit.Write(method, scope, allowed, durationMs, errorCode)`。
  - `system.ping` → `{ pong = true, serverTime = DateTimeOffset.Now }`。
  - `system.integration.status` → `{ urlProtocolEnabled, automationIpcEnabled, singleInstancePipe, eventPipe }`。
- `SecRandom/Services/Ipc/IpcAuditLogger.cs`：每次写入向 `Path.Combine(Utils.DataRoot, "logs", "ipc-audit-yyyyMMdd.jsonl")` 追加一行（`ts`、`id`、`method`、`scope`、`decision`、`durationMs`、`error`），单文件 5 MB 滚动，保留 7 天，异步写、失败不影响请求。

### 5. 适合 Inkeys 插件的探测方案

- 参照物：IslandCaller 插件（`D:\Project\Inkeys\PlugIn\IslandCaller\src\IslandCaller.cpp`；宿主内置版在 `Inkeys/Inkeys/Plugin/Builtin/IslandCaller/IslandCaller.cpp`）。
  - `kProbeIntervalMs = 3000`（第 35 行）。设置项 `disable-when-offline` 打开时，用 `SetTimer(kProbeIntervalMs, true, …)` 每 3 秒调用一次 `Probe()`（第 219–233 行）。
  - `PipePresent()`（第 71–75 行）：`WaitNamedPipeW(kPipePath, 1)` 成功即“存在”；失败且 `GetLastError() == ERROR_SEM_TIMEOUT` 说明实例都忙，同样算存在。注释说明这样“只查管道名是否存在，不建立连接”。
  - 请求进行中（`busy_`）时不探测；只在状态变化时调用 `SetEnabled`，并写一条日志（第 237–252 行）。
- SecRandom 的情况多一层：管道存在只说明 SecRandom 3.x 在运行，不说明 IPC 开着（服务端无论开关如何都监听这个管道，开关是按请求判断的）。
- 可选方案的代价：
  - 只查管道存在（`WaitNamedPipeW` 或枚举 `\\.\pipe\`）：不建立连接、不进 SecRandom 的代码、不写审计。不能区分 IPC 开没开。
  - 每次都 `PingAsync`：IPC 开着时每次写一行审计（每 3 秒一次约 28,800 行/天，约等于审计文件的滚动上限）；未运行时每次要等满 3 秒连接超时（应先查管道存在再 ping）。
  - `hello` 握手：不写审计、不受开关限制，能拿到 `serverVersion`（可以检查 ≥ 3.2.0），但不能区分开关；C# 客户端没有封装，要自己写管道代码。
- 组合方案：
  1. 每 3 秒查管道存在。
  2. 管道从无到有时，以及“存在”状态下每隔较长时间（例如 30–60 秒，具体值待定），调用一次 `PingAsync`，用 `CancellationTokenSource(TimeSpan.FromSeconds(2))` 之类的超时 token。`ipc_disabled`、`oobe_required` → 置灰；成功 → 可用。
  3. 点击：直接 `DrawAsync(DrawChannel.Quick, null, token)`；失败时立即置灰并记日志；不要自动重试（文档：“不要对可能已执行的抽取盲目重试”）。
  4. 当 IPC 被关掉、管道仍在时，按钮要等到下一次低频 ping 才变灰；在那之前点击会得到 `ipc_disabled`，并在那一刻置灰。
- 线程：Inkeys 插件回调不能阻塞（`abi.h` 通用规则第 6 条），IPC 调用要异步执行，结果用 `Post` 送回工作线程后再改按钮状态。C# SDK 是否提供这一层（例如把 `SynchronizationContext` 绑定到插件工作线程）属于 `csharp-sdk-shape.md` 的范围。
- 未实测：Inkeys 带 UIAccess 运行（超级置顶）、或 SecRandom 以管理员身份运行时，`CurrentUserOnly` 的所有者校验能否通过。管理员令牌新建对象的默认所有者可能是 `Administrators` 组，这时客户端会抛 `UnauthorizedAccessException`（推断）。

### 6. 宿主旧版 SecRandom 组件删除清单

行号取自 2026-12-14 的工作区（含 Part A 未提交改动）；参照提交 `bcfaee93`（删 IslandCaller，46 个文件，+71/−184）。

#### 6.1 三个旧组件 ID（布局里要丢弃）

| 常量 | 字符串 | 定义位置 |
| --- | --- | --- |
| `BarComponentId::SecRandom1` | `Component.ShortcutButton.RollCall.SecRandom1` | `Inkeys/Inkeys/Other/Other.Config.cppm:210` |
| `BarComponentId::SecRandom2` | `Component.ShortcutButton.RollCall.SecRandom2` | `Other.Config.cppm:211` |
| `BarComponentId::SecRandom2Compat` | `Component.ShortcutButton.RollCall.SecRandom2Compat` | `Other.Config.cppm:212` |

- 丢弃位置：`Inkeys/Inkeys/UI/Bar/Bar.LayoutModel.cppm:143-148` 的 `retiredIds`（目前有 `…IslandCaller1`、`…IslandCaller2`），以及上方注释。`bcfaee93` 的提交说明写道：读入时丢弃，在未知按钮处理之前；启动规范化会把清理后的布局写回。
- 对应测试：`InkeysHeadlessTests/bar_layout_model_tests.cpp` 的 `TestRetiredComponents()`（`bcfaee93` 新增，断言 B1、More、可见与隐藏条目都被丢弃，启动规范化后不再含这些 ID）。

#### 6.2 源码与工程

| 文件:行 | 内容 | 处理 |
| --- | --- | --- |
| `Inkeys/Inkeys/Helper/Helper.SecRandom.cppm`（全文 216 行） | `Inkeys.Helper.SecRandom` 模块；第 8–9 行是过渡注释与 `#include "../Plugin/Builtin/IslandCaller/NamedPipe.h"` | 整个文件删除，过渡包含随之消失 |
| `Inkeys/Inkeys.vcxproj:1044` | `<ClCompile Include="Inkeys\Helper\Helper.SecRandom.cppm" />` | 删 |
| `Inkeys/Inkeys.vcxproj.filters:2177-2179` | 同上的筛选器项 | 删 |
| `Inkeys/Inkeys/Business/ComponentActions.cpp:12` | `import Inkeys.Helper.SecRandom;` | 删 |
| `ComponentActions.cpp:7-9` | `<atomic>`、`<mutex>`、`<thread>` | 只被 `AsyncComponentAction` 用，可一并删（需编译确认） |
| `ComponentActions.cpp:16-62` | `AsyncComponentAction` 类（“每种外部 IPC 最多一个在途请求”） | 删（`bcfaee93` 之后只剩 `quickDraw` 一个使用者） |
| `ComponentActions.cpp:64` | `AsyncComponentAction quickDraw;` | 删 |
| `ComponentActions.cpp:122-130` | `SecRandomDirect` / `SecRandomQuickDraw` / `SecRandomQuickDrawCompat` 三个 case | 删 |
| `ComponentActions.cpp:146-149` | `ShutdownComponentActions()` 里的 `quickDraw.Shutdown();` | 删后函数为空；调用方 `Inkeys/Inkeys/UI/Bar/Bar.Initialization.cpp:290`，声明在 `ComponentActions.cppm:24`。函数是否保留待定 |
| `Inkeys/Inkeys/Business/ComponentActions.cppm:14-16` | 枚举 `SecRandomDirect`、`SecRandomQuickDraw`、`SecRandomQuickDrawCompat` | 删 |
| `Inkeys/Inkeys/Other/Other.Config.cppm:210-212` | 三个 ID 常量 | 删（布局丢弃逻辑里改写成字符串字面量，与 `bcfaee93` 一致） |
| `Other.Config.cppm:598-600` | 配置 schema `UI.Bar.ShortcutButton.RollCall.{SecRandom1, SecRandom2, SecRandom2Compat}`（`IdtAtomic<bool>`，`NoUpload`，默认 false，旧版开关，只用于迁移） | 删（`RollCall` 组里还剩 `NamePicker`） |
| `Inkeys/Inkeys/Other/Other.Config.cpp:1321-1323` | `VisitLegacyBarComponents` 里的三个 `visit(...)` | 删 |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:1191-1202` | 三个 `registerComponent(...)`（图标名 `compRollCallQuick` / `compRollCallQuick2` / `compRollCallQuickCompat`） | 删 |
| `Bar.Button.cpp:1405-1422` | 语言切换时刷新三个组件名称的三个 `if` 块 | 删 |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:5244-5246` | 组件库 `builtinEntries` 里的三行（分组号 3） | 删；`NamePicker` 由 4 改为 3，`Classisland*` 由 5 改为 4 |
| `Setting.cpp:5264` | `constexpr int pluginGroup = 6;` | 改为 5 |
| `Setting.cpp:5316-5317` | 标签页列表里的 `"SecRandom"` | 删 |
| `Setting.cpp:5366` | `if (componentLibraryTab == 5)`（ClassIsland 提示） | 改为 4 |
| `Inkeys/Inkeys.rc:488-492` | `COMPROLLCALLQUICK`、`COMPROLLCALLQUICK2`、`COMPROLLCALLQUICKCOMPAT` 三条 `UI` 资源 | 删（`COMPNAMEPICKER` 保留） |
| `Inkeys/Inkeys.vcxproj:1490-1492` | 三个 `<None Include="src\UI\compRollCallQuick*.svg" />` | 删 |
| `Inkeys/Inkeys.vcxproj.filters:3350-3358` | 对应的筛选器项 | 删 |
| `Inkeys/src/UI/compRollCallQuick.svg`、`compRollCallQuick2.svg`、`compRollCallQuickCompat.svg` | 图标文件 | 删（全仓库只有上面几处引用） |

#### 6.3 文案（i18n）

- 11 个键，都在 `SettingsUI.Component` 下：`SecRandom1Title`、`SecRandom2Title`、`SecRandom2CompatTitle`、`SecRandomUrlRequirement`、`SecRandomIpcRequirement`、`SecRandom1Short`、`SecRandom1Description`、`SecRandom2Short`、`SecRandom2Description`、`SecRandom2CompatShort`、`SecRandom2CompatDescription`。
- 20 个语言文件 `Inkeys/src/i18n/{de-DE,en-GB,en-US,es-ES,es-MX,fr-FR,id-ID,it-IT,ja-JP,ko-KR,pl-PL,pt-BR,ro-RO,ru-RU,tr-TR,uk-UA,vi-VN,zh-CN,zh-HK,zh-TW}.jsonc` 的行号一致：1549–1551、1556–1557、1592–1597。
- `Scripts/i18n.zh-CN.snapshot.jsonc`：同样的行号。
- `Inkeys/IdtI18nKeys.g.h`：1552–1554、1559–1560、1595–1600（生成文件，按规范用 `pwsh -ExecutionPolicy Bypass -File Scripts/i18n.ps1 sync` 重新生成，再跑 `check`）。
- `RollCallSection`、`RollCallLabel` 仍被 `NamePicker` 使用，保留。

#### 6.4 测试

| 文件:行 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/UI/Bar/Bar.EraserAttribute.Test.cpp:2399-2401` | 组件文案表里的三行 |
| `Inkeys/Inkeys/UI/Bar/Bar.Presentation.Test.cpp:662-663` | `shortcuts.RollCall.SecRandom1/2/2Compat = false` |
| `InkeysHeadlessTests/bar_layout_model_tests.cpp:291-292` | `TestLegacyImport` 的 ID 表里的三项；第 296 行按下标取的 `ids[4], ids[8], ids[13]` 要跟着改（`bcfaee93` 当时把 `ids[14]` 改成了 `ids[13]`） |
| `InkeysHeadlessTests/bar_layout_model_tests.cpp`（`TestRetiredComponents`） | 增加三个旧 ID 的断言 |
| `InkeysHeadlessTests/config_metadata_tests.cpp:202-204` | 三项 |
| `InkeysHeadlessTests/setting_design_tests.cpp:8545` | 组件页标题/前置条件表里的三项 |
| `InkeysHeadlessTests/setting_design_tests.cpp:8600-8602` | 组件文案表里的三项 |
| `InkeysHeadlessTests/ui3_input_tests.cpp:239-328` | **不删**：测的是 `Inkeys::NamedPipe`（第 17 行包含 `Plugin/Builtin/IslandCaller/NamedPipe.h`），断言文字里写着 “SecRandom …”，管道名用 `Inkeys-SecRandom-test-<pid>`；要不要改名不在删除范围内 |

#### 6.5 规范

| 文件:行 | 内容 |
| --- | --- |
| `.trellis/spec/native-desktop/bar-icons.md:34` | `组件 SecRandom1 / SecRandom2 / SecRandom2Compat / NamePicker` 的图标表行 |
| `.trellis/spec/native-desktop/canvas-freeze-boundaries.md:362` | “SecRandom 使用 `Plugin/Builtin/IslandCaller/NamedPipe.h` 的可取消命名管道（……旧版 SecRandom 组件删除前过渡包含）……SecRandom 保持 5000ms 整体预算与换行 JSON/success 校验。” |
| `.trellis/spec/native-desktop/settings-component-editor.md:94` | 标签页列表 “全部 / 内置组件 / 桌面操控 / SecRandom / NamePicker / ClassIsland” |
| `Inkeys/Inkeys/Plugin/Builtin/IslandCaller/NamedPipe.h:2` | 注释“过渡期间旧版 SecRandom 组件（Helper/Helper.SecRandom.cppm）也包含它，随该组件删除后只剩本插件使用。”（文件保留，注释可能要改） |

- `bcfaee93` 当时还改了 `.trellis/spec/native-desktop/configuration-i18n-and-assets.md`；现在这份规范里没有 SecRandom 字样，可能不用改。

#### 6.6 `bcfaee93` 里有、本次需要对照的同类位置

- `Inkeys.rc`（删图标资源）、`Inkeys.vcxproj(.filters)`（删模块与图标）、`ComponentActions.cpp/.cppm`（删动作与后台请求）、`Helper.<名>.cppm`（删模块）、`Other.Config.cpp/.cppm`（删 ID 常量、schema 键、旧开关迁移）、`Bar.Button.cpp`（删注册与语言刷新）、`Bar.LayoutModel.cppm`（`retiredIds`）、`Setting.cpp`（组件库条目、分组号、标签页、ClassIsland 标签页下标、`pluginGroup`）、20 个 i18n 文件加快照加 `IdtI18nKeys.g.h`、测试四处（`bar_layout_model_tests`、`config_metadata_tests`、`setting_design_tests`、两个 `.Test.cpp`），以及四份规范。

## External References

- `https://secrandom.sectl.cn/dev/integration.html`、`/dev/integration/api.html`、`/dev/integration/quickstart.html`、`/dev/ipc_url.html` — 官方集成文档（2026-12-14 抓取）。
- `https://api.nuget.org/v3-flatcontainer/secrandom.integration.client/index.json` 与 `.../1.2.0/secrandom.integration.client.1.2.0.nupkg`（本机网络会跳转到 `nuget.azure.cn` 镜像）。
- [SECTL/SecRandom-Integration-SDK @ 3a5c19d4](https://github.com/SECTL/SecRandom-Integration-SDK/tree/3a5c19d48f8d9d125b86fbc55be65786f878f3e0) — 客户端源码。
- [SECTL/SecRandom（master）](https://github.com/SECTL/SecRandom) — `SecRandom/Services/Ipc/*`、`SecRandom.Core/Services/SingleInstance/SingleInstanceService.cs`。

## Related Specs

- `.trellis/spec/native-desktop/plugin-host.md` — 第 3.8 节（内置插件 IslandCaller、`NamedPipe.h` 的归属）。
- `.trellis/spec/native-desktop/bar-icons.md`、`canvas-freeze-boundaries.md`、`settings-component-editor.md` — 见 6.5。

## Caveats / Not Found

- 没有安装 SecRandom 实测；“未运行时得到 `TimeoutException`”与“关闭 IPC 时得到 `ipc_disabled`”都是从客户端与服务端源码推出的结论。
- 服务端源码看的是 `master` 的当前版本，3.2.0 发行版的行为可能不同（例如审计日志与 OOBE 检查是哪一版加入的，没有核对）。
- `CurrentUserOnly` 在提权或 UIAccess 组合下能否通过所有者校验，未实测。
- 删除清单的行号会随 Part A 后续改动漂移，实施前请重新 `git grep -n -i secrandom` 核对。
