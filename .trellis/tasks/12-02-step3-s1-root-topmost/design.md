# S1 技术设计：只抬根置顶

基线 `refactoring/draw` `8bb70ad2`。行号只供定位，实施前按当前代码复核。现状证据见父任务 `research/step3-window-topmost-taskbar-current-state.md`（下称“窗口调查”）。

## 0. 总体边界

- 只改窗口服务的置顶、相对校正、复核与恢复路径，启动门槛，Setting 层级准备，日志，加一个调试按钮。
- 不改：窗口创建顺序与 owner 链、样式与 ULW/DComp 切换、全屏标记（S4）、任务栏与最小化（S4）、工作区事务的样式与 region 校验（S4）、PPT 前台交还。
- Win7 兼容不变：`SetWindowPos` 的 owner 带动语义在 Win7 与现代系统一致。

## 1. 根置顶原语

在 `Window.cpp` 的 `Impl` 中新增唯一的根置顶入口（名称实施时定，下称 `RaiseEnvironmentRoot`）：

```text
RootRaiseOutcome RaiseEnvironmentRoot(RootRaiseTrigger trigger, const Command* command)
  if suspended                       -> NotExecuted(suspended)
  root = OverlayRoot(); if !root     -> NotExecuted(no-root)
  if command && !CommandCurrent      -> NotExecuted(stale)
  band = overlayTopmost_ && !WhiteboardWindowMode() ? HWND_TOPMOST : HWND_NOTOPMOST
  flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE        // 不带 SWP_NOOWNERZORDER
  SetLastError(0); ok = SetWindowPos(root, band, ...); error = GetLastError()  // 调用线程立即保存
  RecordRootRaise(trigger, root, band, flags, ok, error)  // §4 边沿日志
  return ok ? Executed : Failed(error)
```

- 依据：Windows 保证 owned 窗高于其 owner；对 owner 调 `SetWindowPos` 且不带 `SWP_NOOWNERZORDER` 时，owned 窗随之移动并继承 TOPMOST band（现有测试 `root topmost refresh propagates band and owner order to every overlay` 已覆盖该行为）。
- 白板模式：band 为 `HWND_NOTOPMOST`。对已非置顶的窗口此调用不改变其位置（Win32 文档：已是非置顶时无效果），因此周期刷新不会把白板抬到其他应用之上，与现状一致。
- `RootRaiseTrigger`：`Startup`、`StartupRebuild`、`FirstFrame`、`Periodic`、`PptEnter`、`PptExit`、`FreezeEnable`、`Workspace`、`Setting`、`Recovery`、`Diagnostic`。由各调用方传入（经 `Command` 携带）；同步与异步入口都要能带上原因。
- 前向约束（父任务 D5、D7）：S4 之后白板是独立普通窗口，**不在桌面置顶组中**；白板环境下桌面窗口组整组隐藏，周期刷新对桌面根返回 `NotExecuted(environment-inactive)`，不对隐藏的组抬升；白板窗口自身不做周期置顶。S1 的原语按“当前环境的根”取值并保留这一分支（S1 期间白板仍在旧结构内，该分支只在 S4 生效）。设置窗口改挂 owner 后只抬当前环境的根（D7）。
- 接口（供 S4）：原语签名带**显式环境**与可选事务 ID，即 `RaiseEnvironmentRoot(environment, trigger, txId)`；S4 的切换事务以“待提交环境”调用，不从全局状态推断；`[WindowTopmost]` 日志带 `tx=`，与 S2／S4 诊断对时。失败只记日志、不阻塞的语义不变。

## 2. 替换与删除

| 现有 | 处理 |
| --- | --- |
| `RefreshOverlayGroup` 非白板两轮流程（`Window.cpp:2594–2678`）：owner 修复、根 band、逐成员 `HWND_TOP`、`CaptureGroupZOrder` 复核、`GroupMatches` | 整体改为 `RaiseEnvironmentRoot`；成功后保留 `ApplyOverlayFullscreen(root)`（全屏标记行为不变）与 `PlaceSelectionOverlayBelowBar` |
| 白板分支 `CommitOverlayGroupPolicy` → `ReconcileRelativeOverlayGroup` | 改为 `RaiseEnvironmentRoot`（band 为 NOTOPMOST） |
| `PromotePpt`（`RefreshOverlayGroup(&command, target.hwnd)`，`:4147`） | 改为：`SetWindowPos(ppt, bar, …, SWP_NOOWNERZORDER)` 一次相对放置到主栏下方，不读回、不抬根 |
| 工作区 Prepare `ApplyBand`（`:3355–3359`） | `overlayTopmost_ = !whiteboard` 后调用 `RaiseEnvironmentRoot(Workspace)` |
| `WorkspaceNativePolicyMatches`（`:3251–3278`）的 `CaptureGroupZOrder`／`Matches`／Bar>PPT 部分 | 删除这部分；样式与 region 校验保留（S4 重写） |
| 回滚 `RestoreWorkspaceSnapshot`、`RestoreZOrderSnapshot`、`snapshot.group` 的 `CommitOverlayGroupPolicy`（`:3607`、`:3625–3639`、`:3726`） | 恢复 band 标志后调用 `RaiseEnvironmentRoot(Recovery)`；不再按旧 ordinal 相对重排 |
| `SetOverlayTopmost/SetOverlayFullscreen/SetWhiteboardWindowMode` 命令（生产无调用方，测试在用） | 内部改用 `RaiseEnvironmentRoot`；保留命令（测试入口），不扩展 |
| `PrepareSettingZOrder`（`:671–704`）与 `Show(Setting)` 成功条件中的 `SettingAboveDrawpads`（`:4272`） | 改为：owner 已改挂到 Drawpad 时调用一次根置顶（非 Setting 线程），再按用户打开窗口的正常路径显示 Setting（保留现有 `HWND_TOP` + 前台激活，这是用户请求的窗口激活，不是覆盖层抬升）；去掉 `matches()` 读回与 `RaiseOwnedSetting` 补抬 |
| `Window.ZOrderPolicy.h`：`Matches(requireContinuous)`、`ReconcileRelativeOverlayZOrder`、`CommitOverlayGroupPolicy`、`CapturePptZOrder`、`RetainSurvivingZOrder` | 生产不再调用的删除，连同其无窗口策略测试；`CaptureGroupZOrder` 只保留身份（HWND＋代次）用途的部分，若仍需要 |

- owner 关系：创建（`Window.cpp:1486–1546`）、动态创建（`:4799–4849`）、Setting 改挂（`:4455–4511`）已显式设置；ULW 回退整套重建窗口服务（`IdtMain.cpp:1598–1616`），新窗口创建时即带 owner。周期刷新中的 owner 修复（`:2624–2638`、`:2541`）删除。实施时逐一确认没有其他路径依赖刷新修复 owner；若发现，把修复移到该路径的创建点。
- 保留：`Show` 首次显示时把 PPT 与 SelectionOverlay 放到主栏下（`:4284–4294`）、`PlaceSelectionOverlayBelowBar`：都是对单个弹窗相对主栏的一次放置，不是抬升，SelectionOverlay 在 S3 退役。

## 3. 启动门槛

- `PrepareDraw3WindowTopmost`（`IdtMain.cpp:1473–1560`）：保留身份校验 `drawpad-mismatch`、`window-generation`（交给 Draw3 的 HWND 必须是当前代次）；删除 `desktop-policy`、`root-mismatch`、`root-refresh`、各窗 owner 与 `WS_EX_TOPMOST` 校验及 `root-or-policy-changed`。仍在注册 RTS 前同步调用一次根置顶（沿用“先根置顶再注册 RTS”的历史顺序），结果只记日志。`[Draw3Topmost]` 日志保留为诊断（owner／exstyle 字段照常输出），`result` 只反映身份校验。
- Host 首帧后（`IdtMain.cpp:4417–4436`）：`RequestTopmostRefresh()` 失败不再 `0xD102` 退出，只依靠日志与周期刷新；里程碑 `InitialTopmostRefresh` 仍在成功时上报（失败时照常继续启动，里程碑在首次成功刷新时补报，具体按现有自检对该里程碑的依赖确定）。
- Wine 场景：根为 Freeze，`SetWindowPos` 本身成功即通过；即使失败也只记日志，不再阻止 `StartProduct`。

## 4. 日志（R3）

- 新增根置顶边沿记录器（窗口服务成员，owner 线程访问）：键为 `(rootRole, trigger 类别)`，状态为最近一次结果与错误码。
  - 失败且（此前成功或错误码变化）→ `Warn`：`[WindowTopmost] result=failed error=<code> env=<desktop|ppt|whiteboard> rootRole=<role> hwnd=<p> generation=<n> trigger=<t> after=<TOPMOST|NOTOPMOST> flags=0x<..>`。
  - 此前失败、本次成功 → `Info`：`result=recovered`，同字段。
  - 未执行（suspended/no-root/stale）只在状态变化时 `Debug`；成功不记。
  - 异步入口入队只返回“已受理”，不记日志；原生调用结果由 owner 线程记录。
- 环境取值：`WhiteboardWindowMode()` 为白板；否则按 `Ppt::PptPresentationActive` 等现有可读状态区分 PPT 与桌面（实施时选一个在窗口服务内可同步读取、无锁的来源；拿不到时记 `overlay`）。
- `Window.Legacy.cpp` 周期刷新与 `Ppt.cpp` 的 `topmost refresh failed|recovered` 快照日志：根置顶本身已有边沿日志，这两份删除，避免重复（最小保留：若删除导致现有自检断言失败，改为只输出一行引用新日志的摘要）。
- `ReportCommandResult` 对 `RefreshTopmost`、`PromotePpt` 的通用失败日志保留。

## 5. 一次性窗口快照（R4）

- `Window::Service` 新增 `CaptureDiagnosticSnapshot()`（owner 线程执行，返回纯数据），字段：
  - 角色 `Root、Bar、Drawpad、DrawpadPresentation、Freeze、MagnifierHost`：HWND、代次、owner、可见、iconic、`WS_EX_TOPMOST`、窗口矩形；
  - 外部前台窗：HWND、类名、进程 ID、是否本进程；**不读取窗口标题**；
  - 光标位置与 `WindowFromPoint` 命中窗口（HWND、类名、进程 ID、根 owner）；
  - 当前环境、`overlayTopmost_`、白板模式、最小化标志。
- Draw3 输入状态：调用方（设置页业务线程）同时读取 `Draw3::ProductRuntimeSnapshot()` 的输入相关字段（实施时按 `HostRuntimeSnapshot` 现有字段挑选：活动工作区、选择态、活动接触数、最近输入时间等），与窗口快照合成一行 `Info` 日志 `[WindowSnapshot] ...`。
- 设置调试页“软件调试”区（`Setting.cpp:5608` 崩溃测试按钮组附近）加按钮“记录窗口快照”；按下后提示倒计时（沿用现有信息条或按钮文字），延时 5 秒采集，在后台线程等待，不阻塞设置界面。i18n 新键补齐 20 份语言文件。
- 快照不改任何窗口状态，不参与重试、重排或启动判定。

## 6. 测试

- 无窗口：
  - 删除连续性与相对重排策略测试（`window_tests.cpp:800–826`、`827–1110` 一带中只服务于被删函数的用例）。
  - 新增根置顶纯逻辑测试：band 选择（桌面／PPT TOPMOST、白板 NOTOPMOST）、flags 不含 `SWP_NOOWNERZORDER`、边沿记录器（首次失败、相同失败抑制、错误码变化再记、恢复一次、成功不记）。
  - 启动决策：根置顶失败不使启动失败（把 `PrepareDraw3WindowTopmost` 的判定抽成可测纯函数，或用注入）。
- 真实 HWND（`window_tests.cpp:1985–2214` 一带）：
  - 保留并改写：刷新后根为期望 band；每个 owned 窗高于自己的 owner；刷新后根高于竞争 TOPMOST 窗（观察 Win32 带动效果，作为测试断言而非产品门槛）。
  - 删除“刷新后整树必须连续”与“PPT 兄弟序按 ordinal 恢复”的断言；`PromotePpt` 改为断言目标 PPT 紧贴主栏下方。
  - 白板组、最小化、恢复、关闭相关断言本步不改（S4）。
- 产品自检：既有 hidden 自检与 Draw3 自检门禁无新增失败；如有依赖 `InitialTopmostRefresh` 里程碑或 `[Draw3Topmost] result=ready` 的自检，按新语义调整。

## 7. 规范

- `canvas-freeze-boundaries.md:260–304`：改写为“只抬根”合同（R1／R2），删除严格全树连续与“独立同 PID 非 owned 窗插入→刷新失败”条款，补 Good/Base/Bad 与测试要求。
- `rendering-and-ui.md:2072–2074` 与 `:1966–1967`、`:2120–2148`：与新合同对齐（根置顶一次、无门槛；Setting 层级准备不再读回）。
- `errors-logging-and-resources.md`（如有窗口日志清单）：登记 `[WindowTopmost]`、`[WindowSnapshot]`。

## 8. 风险

- 外窗插入：删除逐窗 `HWND_TOP` 后，若某 owned 窗在 Win32 带动下未紧随根（例如被外窗以 owner 关系插入），本步不补偿；依据 11-30 §7 由 Inkeys2 经验与实机回归判断，记录为最终集成待验项。
- 回滚路径变简单后，失败恢复只恢复 band 与根位置，不恢复兄弟序；PPT 页控件之间的相对顺序在下次 `PromotePpt` 或显示时自然纠正。
- 删除 `ZOrderPolicy` 大量代码与测试会产生较大 diff，但均为删除；以构建、headless 全量与窗口合同用例为主要证据。
- 现有基线窗口合同中已有与桌面竞争前台有关的不稳定用例（`topmost restore raises the complete owner tree again`、`closing minimized whiteboard ...`），改写后在基线记录中区分既有不稳定与新失败。
