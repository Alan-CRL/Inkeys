# Research: 第3步窗口、置顶、全屏标记与任务栏现状

- **Query**: 记录 `refactoring/draw` 当前 HEAD 的产品窗口清单、置顶逻辑、`MarkFullscreenWindow`、任务栏/最小化/关闭、桌面⇄PPT⇄白板切换、相关测试与日志现状，供第3步（独立全屏白板）设计使用
- **Scope**: internal（只读源码调查，未构建、未运行 GUI）
- **Date**: 2026-12-02
- **基线**: 分支 `refactoring/draw`，HEAD `8bb70ad2`（合并 `10db0ee2` 之后）。下文 `file:line` 均对此提交；路径相对仓库根 `Inkeys/`（即 `D:\Project\Inkeys\Repo\Inkeys`）。

口径：**[事实]** 有源码锚点；**[推断]** 为阅读代码后的判断，未经运行验证。

---

## 0. 需求文档旧锚点到当前 HEAD 的对应

需求文档（`.trellis/tasks/11-16-inkeys3-midterm-refactor/research/Inkeys3-C3与中期第三步-画布输入窗口和呈现-背景与需求-2026-11-30.md` §复查证据）的行号基于 `0f68974`。当前对应：

| 旧锚点 | 当前位置 | 内容 |
|---|---|---|
| `Inkeys/IdtMain.cpp:1466–1480,1517–1564` | `Inkeys/IdtMain.cpp:1473–1560`（`PrepareDraw3WindowTopmost`），`1562–1639`（`StartDraw3ProductWithFallback`） | 启动置顶门槛 |
| `Inkeys/IdtMain.cpp:3952–4013` | `Inkeys/IdtMain.cpp:3986–4177` | WindowSpec 构建 |
| `Window.cppm:132–145` | `Inkeys/Inkeys/Window/Window.cppm:132–145`（未变） | `ResolveOverlayActivationStyle` |
| `Window.cpp:2390–2457` | `Inkeys/Inkeys/Window/Window.cpp:2390–2459` | `GroupRoles`、`CaptureGroupZOrder` |
| `Window.cpp:2618–2677` | `Window.cpp:2594–2678` | `RefreshOverlayGroup` |
| `Window.cpp:3053–3089` | `Window.cpp:2975–3094` | `ApplyWhiteboardActivationStyle` |
| `Window.cpp:3103–3142` | `Window.cpp:3103–3143` | `ApplyMinimizeWhiteboardGroup` |
| `Window.ShellFullscreen.h:47–63` | 未变 | `ResolveTargets` |
| `Inkeys/IdtState.cpp:525–539` | `Inkeys/IdtState.cpp:512–548` | `ConsumeNativeWhiteboardRequests`（关闭→回主工作区） |
| `Inkeys/IdtPlug-in.cpp:776–808,818–849` | `Inkeys/IdtPlug-in.cpp:776–808,809–849` | `FocusPptSession` / `DispatchPptFocusBusinessAction` |
| `Inkeys/Inkeys/UI/Ppt/Ppt.cpp:312–346` | 未变 | `PublishPresentationVisible` 根刷新 |

---

## 1. 窗口清单

### 1.1 角色枚举与线程

- [事实] 角色枚举 `WindowRole`：`MagnifierHost, MagnifierChild, Freeze, DrawpadPresentation, Drawpad, PptBottomLeft, PptBottomRight, PptMiddleLeft, PptMiddleRight, Bar, Setting, SelectionOverlay, DisplayObserver`（`Inkeys/Inkeys/Window/Window.cppm:24–40`）。**没有独立的白板窗口角色**；白板复用 Freeze（背景+任务栏锚点）、Drawpad（墨迹）、PPT 四窗（白板分页，"shared bottom page hosts ... without duplicate whiteboard roles"，`InkeysHeadlessTests/whiteboard_ui_tests.cpp:262–266`）和 Bar。
- [事实] 两个 owner 线程：overlay 线程 `RunGroup(false)` 创建除 Setting 外的全部窗口；Setting 独占 setting 线程（`Window.cpp:288–297`、`1455–1548`）。overlay 线程做 `CoInitializeEx(APARTMENTTHREADED)`（`Window.cpp:1285`）。
- [事实] 创建顺序：`MagnifierHost, MagnifierChild, Freeze, DrawpadPresentation, Drawpad, PptBottomLeft, PptBottomRight, PptMiddleLeft, PptMiddleRight, Bar, SelectionOverlay, DisplayObserver`（`Window.cpp:1458–1470`）。
- [事实] 默认类名 `Inkeys.Window.<Role>`（`Window.cpp:175–194`），但产品 spec 都显式覆盖类名（见下表）。每个 HWND 写入属性 `Inkeys.Window.Generation` 作为代次（`Window.cpp:1743–1744`，`Window.ShellFullscreen.h:14`）。

### 1.2 产品窗口表（`Inkeys/IdtMain.cpp:3986–4177` 等）

`overlayStyle = WS_POPUP|WS_CLIPCHILDREN`，`overlayExStyle = WS_EX_LAYERED|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW`（`IdtMain.cpp:3986–3987`）。

| 角色 | 创建处 | 类名 / 标题 | 创建时 ex-style | owner（创建时） | 呈现方式 |
|---|---|---|---|---|---|
| MagnifierHost（optional） | `IdtMain.cpp:4013–4027` | `Inkeys6;`+ClassName / `Inkeys6 MagnifierHostWindow` | `overlayExStyle`；高 `SM_CYSCREEN-1` | 无（根） | 承载 Magnifier 子窗；`beforeCreate=PrepareMagnifierWindow`，Wine/缺 `Magnification.dll` 时返回 false → 不创建（`Inkeys/IdtMagnification.cpp:252–285`） |
| MagnifierChild（optional） | `IdtMain.cpp:4029–4040` | `WC_MAGNIFIER` / `Inkeys Screen Magnifier` | `WS_EX_NOACTIVATE`，`WS_CHILD` | 父 = MagnifierHost | 系统放大镜控件 |
| Freeze | `IdtMain.cpp:4114–4115`，Freeze 专属回调 `4067–4082` | `Inkeys1;`+ClassName / i18n `UI.Bar.MainButtons.WhiteboardWindowTitle` | `overlayExStyle\|WS_EX_TRANSPARENT`；带应用图标 | MagnifierHost，缺失时无 owner（根） | ULW：桌面定格由 `FreezeFrameWindow` 线程提交（`Inkeys/IdtFreezeFrame.cpp:84–95,97–170`，高度 `monitor-1`，注释"避免被系统判定为全屏"）；白板背景由 `Inkeys/Inkeys/UI/Whiteboard/Whiteboard.cpp:553–597` 以 ULW 提交（`SetWhiteboardFreezeSurfaceOwned` 切换所有权）。WndProc 为 `DefaultWindowProc`（`Window.cpp:196–229`） |
| DrawpadPresentation | `IdtMain.cpp:4116–4118`，样式覆盖 `4053–4059` | `Inkeys2.Presentation;` / `Inkeys DrawpadPresentationWindow` | 固定 `LAYERED\|TRANSPARENT\|NOACTIVATE\|TOOLWINDOW` | Freeze（`Window.cpp:1501–1514`） | Draw3 选择态辅助 ULW 输出 |
| Drawpad | `IdtMain.cpp:4119–4125`，样式 `4060–4066` | `Inkeys2;` / `Inkeys DrawpadWindow` | `NOACTIVATE\|TOOLWINDOW`，DComp 预期时加 `NOREDIRECTIONBITMAP`；ULW 回退重建时清 `NOREDIRECTIONBITMAP\|LAYERED`（`IdtMain.cpp:1608–1613`） | DrawpadPresentation（`Window.cpp:1515–1529`） | Draw3 主输出：DComp 视觉树 / Win7Dwm / ULW（`HostPresentationMode`，`IdtMain.cpp:3996–4010`） |
| PptBottomLeft/Right、PptMiddleLeft/Right | `IdtMain.cpp:4126–4137`，尺寸 `4092–4101` | `Inkeys4.<Pos>;` / `Inkeys Ppt <Pos>` | `overlayExStyle` | Drawpad（`IsUiPopup`，`Window.cpp:1530–1531`） | PageControl ULW；底部两窗兼作白板 2×2 分页宿主 |
| Bar | `IdtMain.cpp:4138–4139` | `Inkeys5;` / `Inkeys BarWindow` | `overlayExStyle` | Drawpad | UI3 主栏 ULW（`Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp`）；桌面与白板共用同一 HWND |
| SelectionOverlay（形状编辑浮层） | `Inkeys/Inkeys/UI/SelectionOverlay/SelectionOverlay.cpp:312–318` | `Inkeys.UI.SelectionOverlay` / `Inkeys Shape Editor` | `LAYERED\|NOACTIVATE\|TOOLWINDOW` | Drawpad | ULW |
| Setting | `IdtMain.cpp:4143–4167` | `Inkeys.Setting;` / `Inkeys Settings` | `WS_EX_APPWINDOW`（强制去掉 TOPMOST/LAYERED/NOACTIVATE/TOOLWINDOW，`Window.cpp:1645–1651`） | 创建时 null；绘制态运行期改为 Drawpad（`SetSettingOwnedByDrawpad`，`Window.cpp:4455–4511`） | 独立 setting 线程 |
| DisplayObserver | `IdtMain.cpp:4169–4177` | `Inkeys.DisplayObserver;` | 0 | `HWND_MESSAGE` | 仅消息 |

- [事实] 创建时没有任何窗口带 `WS_EX_TOPMOST`；TOPMOST 只由根刷新写入并经 owner 链传播（测试断言 `non-root has no independent topmost before refresh`，`InkeysHeadlessTests/window_tests.cpp:1916–1921`）。
- [事实] 未发现"白板主栏""白板分页"等独立 HWND；`ExternalContext`/UI3 宿主在白板下仍画到 Bar 与 PPT 窗口。

### 1.3 owner 链

- [事实] 启动链：`MagnifierHost → Freeze → DrawpadPresentation → Drawpad → {PPT×4, Bar, SelectionOverlay}`；Mag 缺失时 Freeze 为根（`Window.cpp:1486–1546`；动态重建同规则 `Window.cpp:4799–4849`）。
- [事实] 置顶复核使用的期望 owner：`ExpectedGroupOwners`（`Window.cpp:2461–2473`）：1–3 号沿链，PPT/Bar（4–8）和 Setting（9）都期望 owner=Drawpad。`GroupRoles` 不含 SelectionOverlay（`Window.cpp:2390–2392`），SelectionOverlay 另用 `PlaceSelectionOverlayBelowBar` 插到 Bar 下（`Window.cpp:2566–2577`）。
- [事实] 当前"根"：`OverlayRoot()` 按 `MagnifierHost → Freeze → Drawpad → Bar → SelectionOverlay` 取第一个存在的 HWND（`Window.cpp:394–408`）。即：正常 Windows = MagnifierHost；Wine / WinPE / 缺 `Magnification.dll` = Freeze。白板模式下根**不变**（仍是 Mag 或 Freeze），白板与桌面共用一棵 owner 树。

---

## 2. 置顶逻辑

### 2.1 根刷新命令 `RefreshTopmost`

- [事实] 同步入口 `RequestTopmostRefresh(timeout=1500ms)` 以 `role=MagnifierHost` 提交 `CommandType::RefreshTopmost`（`Window.cpp:794–805`）；异步入口 `RequestTopmostRefreshAsync` 经 native event mailbox，执行时 `role=Bar`（`Window.cpp:917–920`、`2348–2353`）。所以 Wine 日志里 `role=0 hwnd=0x0` 只是命令角色为 Mag、Mag 不存在（见 `实机日志问题记录_置顶_Win7卡顿_Optimus_2026-11-21.md:24`）。
- [事实] 执行：`Execute` → `case RefreshTopmost/PromotePpt` → `RefreshOverlayGroup(&command, promoted)` → `ReportCommandResult`（`Window.cpp:4531–4540`）。
- [事实] `RefreshOverlayGroup`（`Window.cpp:2594–2678`）在**非白板模式**下：
  1. `CaptureGroupZOrder()` 用 `EnumWindows` 全局枚举，记录 10 个成员的 ordinal；成员之间出现"非同进程或不属于已知 owner 树"的外窗即 `continuous=false`（`Window.cpp:2395–2459`）。
  2. 最多 **2 轮**（`attempt < 2`，`Window.cpp:2622`）：逐成员校正 owner（`SetWindowLongPtrW(GWLP_HWNDPARENT)`，`2624–2638`）；对根 `SetWindowPos(root, HWND_TOPMOST/NOTOPMOST)`，band 读回不符再带 `SWP_NOOWNERZORDER` 重试（`2640–2647`）；然后按 `Mag, Freeze, Presentation, Drawpad, PPT(原相对序逆序), Bar` 逐个：band 不符时 `SetWindowPos(member, root, ...NOOWNERZORDER)` 继承，随后**无条件 `SetWindowPos(member, HWND_TOP, ...)`**（`2648–2664`）。
  3. 复核 `GroupMatches`（`2475–2481`）= `ZOrderSnapshot::Matches(..., requireContinuous=true)`（`Window.ZOrderPolicy.h:29–42`）+ Bar 高于所有 PPT + PPT 原相对序（`2666–2673`）。通过则 `ApplyOverlayFullscreen(root)` 和 `PlaceSelectionOverlayBelowBar`（`2674`）。
  4. 两轮都失败：`SetLastError(ERROR_GEN_FAILURE)`（=31）返回 false（`2676–2677`）。这就是 Wine 日志 `error=31` 的来源。
- [事实] **白板模式**下 `RefreshOverlayGroup` 改走 `CommitOverlayGroupPolicy`（`Window.cpp:2597`、`2579–2592`）→ `ReconcileRelativeOverlayGroup`（`2492–2564`）→ `Detail::ReconcileRelativeOverlayZOrder`（`Window.ZOrderPolicy.h:103–174`）：同样最多 2 轮，但只做 owner 修复、band 漂移时仅对根 `SetBand`、owned 落到 owner 下方时 `PlaceAfter` 相对插入、PPT 相对 Bar 下调；最终 `Matches(..., requireContinuous=false)`，**允许外窗穿插、不做全局 `HWND_TOP`**。白板 band 固定 `topmost = overlayTopmost_ && !WhiteboardWindowMode()` = false，即整组 `HWND_NOTOPMOST`（`Window.cpp:2561`、`2599`）。
- [事实] `PromotePptWindow` 走同一函数，`promoted` 参数把目标 PPT 旋到 PPT 子序列首位（`Window.cpp:2612–2617`；`Window.ZOrderPolicy.h:52–72`）。
- [事实] `SuspendTopmostRefresh()`（崩溃提示前，`Inkeys/Inkeys/Helper/Helper.CrashHandler.cpp:761`）使所有置顶/提升命令按成功空操作返回（`Window.cpp:3898–3901`、`4170`）。

### 2.2 其他会写 Z 序的路径

| 路径 | 位置 | 行为 |
|---|---|---|
| `Show` 普通窗口首次显示 | `Window.cpp:4284–4294` | PPT 与 SelectionOverlay 首次显示时 `SetWindowPos(hwnd, bar)` 放到 Bar 下 |
| `Show(Setting)` 且 owner=Drawpad | `Window.cpp:4262–4283` | `SetWindowPos(setting, HWND_TOP)`，随后 `SetForegroundWindow/SetActiveWindow/SetFocus(setting)` |
| `PrepareSettingZOrder` | `Window.cpp:671–704` | 不匹配时同步 `RequestTopmostRefresh()` + `RaiseOwnedSetting`（`4418–4454`：必要时从根继承 band，再 `HWND_TOP\|NOOWNERZORDER`） |
| `SetSettingOwnedByDrawpad(false)` | `Window.cpp:4485–4495` | `HWND_NOTOPMOST` |
| 工作区 Prepare 的 `ApplyBand` | `Window.cpp:3355–3359` | `overlayTopmost_ = !whiteboard`，再 `ReconcileRelativeOverlayGroup`（相对、无连续性要求） |
| `SetOverlayTopmost/SetOverlayFullscreen/SetWhiteboardWindowMode` | `Window.cpp:4191–4202` | 都走 `CommitOverlayGroupPolicy` |
| 失败回滚 `RestoreZOrderSnapshot` / 整组快照恢复 | `Window.cpp:3625–3639`、`3607` | `ReconcileRelativeOverlayGroup(..., survivingOnly=true)` |

- [事实] 生产代码中 `SetOverlayTopmost`、`SetOverlayFullscreen`、`EnterWhiteboardWindowMode`、`LeaveWhiteboardWindowMode` **没有调用方**（只在 `Window.cpp` 与测试中出现）；生产白板进出全部走工作区 Prepare/Complete。

### 2.3 置顶调用方一览

| 触发 | 位置 | 调用 | 失败后果 |
|---|---|---|---|
| Draw3 Host 启动前（initial） | `Inkeys/IdtMain.cpp:1571` → `PrepareDraw3WindowTopmost` `1473–1560` | `RequestTopmostRefresh(5000)`（`1495–1497`），再逐个核验 Mag/Freeze/Presentation/Drawpad 的 owner 与 `WS_EX_TOPMOST` | 任一失败 → `SetOffSignal(1)`，`[Draw3Topmost] ... result=failed cause=...` Error 日志，返回 false → `StartDraw3ProductWithFallback` 不调用 `StartProduct` 直接 false → `IdtMain.cpp:4352–4361` `"Draw3 Host 初始化失败"` + 致命启动失败 `0xD201` |
| ULW 回退重建后（rebuilt-ulw） | `IdtMain.cpp:1616` | 同上 | 同上 |
| Host 首帧后 | `IdtMain.cpp:4417–4436` | 设置 observer（`StartupPreview::RevalidateTopmost`）后 `RequestTopmostRefresh()` | 失败 → 致命 `0xD102` "窗口层级初始化失败" |
| 周期刷新 | `Inkeys/Inkeys/Window/Window.Legacy.cpp:98–193`（`TopWindow` 线程，`IdtMain.cpp:4465` 启动） | 先 `Show(Freeze)`、`Show(Bar)`（`151,155`），再循环 `RequestTopmostRefresh()`（`161`）；间隔由 `UI.TopSleepTime`：0→100ms、1→500ms、2→1s、默认→3s、4→5s、5→10s、6→30s（`173–182`）；设置页改间隔时 `topWindowNow=true` 立即刷新（`Inkeys/Inkeys/UI/Setting/Setting.cpp:3978–3982`） | 仅失败/恢复边沿日志（见 §7） |
| PPT 放映可见 false→true | `Inkeys/Inkeys/UI/Ppt/Ppt.cpp:312–347` | `RequestTopmostRefresh()`；失败保留 pending，由 500ms 可见性发布重试（调用方 `Inkeys/IdtPlug-in.cpp:1493–1500`、`Inkeys/IdtState.cpp:4938`） | 边沿日志 |
| PPT 页面控件按下（PptCompact） | `Inkeys/Inkeys/UI/PageControl/PageControl.cpp:3136,3189–3190` | `RequestPromotePptWindow(role)`（异步） | — |
| 退出放映回桌面后首次 ready | `Inkeys/IdtState.cpp:1188–1191,1346–1355` | `RequestTopmostRefresh()`，失败保留重试 | 250ms 状态节拍重试 |
| 定格 false→true | `Inkeys/IdtState.cpp:2396–2398`、`2536` | `RequestTopmostRefreshAsync()` | 交给周期刷新 |
| Setting 附加画布链 | `Window.cpp:671–704` | 同步 `RequestTopmostRefresh()` | Setting 显示失败 |
| 工作区切换（桌面⇄PPT⇄白板） | `Window.cpp:3355–3359` | 不调 `RefreshTopmost`，用 `ApplyBand` 相对校正 | Prepare 失败 → 工作区失败预算 |
| 异常恢复 / 回滚 | `Window.cpp:3607,3625–3639` | 相对校正 | 保留恢复责任 |

- [推断] Wine 场景：Mag 被禁用 → Freeze 为根；`PrepareDraw3WindowTopmost` 的第一步就是非白板 `RefreshOverlayGroup`，其严格连续性/顺序复核两轮失败即阻断 Host 启动。日志只有总错误码，无法区分是 `continuous=false`、owner/band 还是 "owned 在 owner 上方" 失败（与 2026-11-21 记录一致）。

---

## 3. 全屏标记（`MarkFullscreenWindow`）

- [事实] 独立 COM worker + canceller 线程（MTA），`ITaskbarList2::HrInit` 后对一批固定目标逐个 `MarkFullscreenWindow(hwnd, TRUE/FALSE)`；失败指数退避 500/1000/2000ms；调用超 1000ms 由 canceller `CoCancelCall`（`Inkeys/Inkeys/Window/Window.ShellFullscreen.h:130–212`）。`TaskbarCreated` 广播使邮箱失效重发（`Window.cpp:199–201`）。
- [事实] 目标固定三项 `{root, Freeze, Drawpad}`：`ResolveTargets`（`Window.ShellFullscreen.h:47–64`）——`enabled &= !minimized`；`root.enabled = enabled && !whiteboard`；`freeze.enabled = drawpad.enabled = enabled && whiteboard`；同 HWND 合并。再按"可见且非最小化且非安全隐藏"过滤（`Window.cpp:4860–4884`）。
- [事实] `overlayFullscreen_` 的生产写入只有工作区事务：Prepare 的 `WithdrawFullscreen`（非白板或最小化 → false，`Window.cpp:3320–3325`），Complete 的 `PublishFullscreen`（`= whiteboard && !minimized`，`3412–3416`）。因此：
  - 桌面 / PPT：`overlayFullscreen_=false` → 三个目标都报 FALSE（root 不被标记全屏）。
  - 白板正常显示：**Freeze 与 Drawpad 都报 TRUE**，root（Mag，若存在）报 FALSE；Wine 下 root=Freeze，合并为一项 TRUE。
  - 白板最小化 / 退出 / 停机：全部 FALSE（`Window.cpp:1441–1446` 退出前强制清除）。
- [事实] 重发时机：`ApplyOverlayFullscreen` 在 Show/Hide(Freeze/Drawpad)（`Window.cpp:4309–4310,4328–4329`）、最小化/恢复（`3128,3199`）、`ConfirmWhiteboardWindowView`（`761`）、激活白板（`4250`，`invalidate=true`）、刷新成功（`2674`）等处调用；Freeze/Drawpad 收到 `WM_ACTIVATE` 时使邮箱失效（`Window.cpp:1597–1609`）。
- [事实] 另有与 Shell 全屏判定相关的 NonRude/底行挖除（"keep-non-fullscreen"）策略：桌面 Drawpad 默认全屏，偏好 `DesktopCanvasNonFullscreen` 或 ULW 单窗选择态时保留底行（`Window.cppm:411–414`，`IdtMain.cpp:4191`，`IdtState.cpp:1221–1222,1357–1358`）。这是 region/属性，不是 `MarkFullscreenWindow`。

---

## 4. 任务栏、最小化、恢复、关闭

### 4.1 样式切换（进入白板即加 APPWINDOW）

- [事实] `ResolveOverlayActivationStyle`（`Window.cppm:132–145`）：白板模式 Freeze = set `WS_EX_APPWINDOW`、clear `TOOLWINDOW|NOACTIVATE`（taskbarAnchor）；Drawpad = set `TOOLWINDOW`、clear `NOACTIVATE`（可激活、无按钮）；其余及非白板 = set `NOACTIVATE|TOOLWINDOW`、clear `APPWINDOW`。
- [事实] 应用点 `ApplyWhiteboardActivationStyle`（`Window.cpp:2975–3094`）：仅对需要转换的角色（实际为 Freeze、Drawpad）按 Shell 要求 `SW_HIDE` → `SetWindowLongPtrW(GWL_EXSTYLE)` → `SWP_FRAMECHANGED` → 恢复原显隐；任一失败整组回滚。它由 `EnsureCanvasPolicy(..., changeStyle)` 的 `ApplyScene` 调用（`Window.cpp:2795–2806`），而 `ApplyWhiteboardWindowMode` 在模式变化时传 `changeStyle=true`（`2951–2973`），后者由工作区 Prepare 的 `ApplyMode` 调用（`3348–3354`）。
- [事实] 因此 Freeze 在**进入白板的 Prepare 阶段**即成为 `APPWINDOW`，此时 Freeze 可见（Complete 中 `SW_SHOWNOACTIVATE`，`3407–3408`）→ 正常全屏白板期间任务栏就有 Freeze 按钮，不是等用户最小化。退出白板时 Prepare 以 mode=false 恢复 `TOOLWINDOW|NOACTIVATE`、清 `APPWINDOW`。
- [事实] Setting 一直是 `WS_EX_APPWINDOW` 顶层窗口（`Window.cppm:43–44`），与白板无关。

### 4.2 最小化

- [事实] 入口：Freeze 的 `WM_SYSCOMMAND SC_MINIMIZE/SC_RESTORE`（任务栏按钮/系统菜单）→ `DispatchWhiteboardViewRequest`（`Window.cpp:208–213,747–755`）→ `whiteboardMinimizeAllowed`（= `!Bar::PptPresentationActive()`，`IdtMain.cpp:4071`）→ `NotifyWhiteboardWindowViewRequested` → `QueueNativeWhiteboardRequest`（`IdtState.cpp:1700–1703,439–460`）；白板菜单"最小化"`PageControl.cpp:1083–1085`（放映中直接 return）→ `RequestWhiteboardWindowView(true)`（`IdtState.cpp:1710–1720`，`PptSessionActive()` 时拒绝）。`StateMonitoring` 也会在 PPT 刚开始时撤销尚未执行的最小化（`IdtState.cpp:4653–4656`）。
- [事实] 执行：工作区 Prepare 的 `PrepareGeometry` 在 `whiteboard && minimized` 时调用 `ApplyMinimizeWhiteboardGroup`（`Window.cpp:3329–3330`），其步骤（`3103–3143`）：记录 `Mag, Freeze, Presentation, Drawpad, PPT×4, SelectionOverlay` 的可见性 → 置 `whiteboardGroupMinimized_` → 撤全屏标记 → 取消捕获 → **`ShowWindow(Freeze, SW_MINIMIZE)`** → 其余逐个 **`SW_HIDE`** → 显式 `ShowWindow(Bar, SW_SHOWNOACTIVATE)`（注释"Windows 自动隐藏 owned popup，显式恢复主栏以保留工作区入口"）。Complete 阶段确保 Freeze 保持 iconic+visible（`SW_SHOWMINNOACTIVE`，`3400–3406`）。
- [事实] 原生 `WM_SIZE SIZE_MINIMIZED/RESTORED` → `LogWhiteboardAnchorState` + `ConfirmWhiteboardWindowView`（`Window.cpp:214–219,756–763`）。

### 4.3 恢复

- [事实] `ApplyRestoreWhiteboardGroup`（`Window.cpp:3145–3202`）：Prepare 内以 `preparing=true` 调用（`3331–3332`）：先隐藏三张表面 → `ShowWindow(Freeze, SW_SHOWNOACTIVATE)`（非 preparing 时 `SW_RESTORE`）→ 再隐藏 → 恢复此前可见的非画布成员 → 显示 Bar → 重发全屏标记。画布显示交给 Complete。
- [事实] 恢复后若 `request.activate`，Complete 后 `RequestWhiteboardActivation`（`IdtState.cpp:4942–4943`）→ owner 线程 `SetForegroundWindow(Freeze)`，成功才 `SetActiveWindow/SetFocus`（`Window.cpp:4230–4252`）。

### 4.4 关闭

- [事实] Freeze 收 `WM_CLOSE`（任务栏"关闭窗口"）→ `DispatchWhiteboardClose` → `DispatchWhiteboardCloseRequest`：白板期间回调 `NotifyWhiteboardWindowCloseRequested`，**永不 `DestroyWindow` 共享锚点**（`Window.cpp:222–227,737–745`，`Window.cppm:157–165`）。非白板时 `DispatchWhiteboardClose` 返回 `WhiteboardWindowMode()`=false → 走 `DestroyWindow`（[推断] 非白板时 Freeze 不是任务栏窗口，正常收不到用户 WM_CLOSE）。
- [事实] `ConsumeNativeWhiteboardRequests` 处理 Close：目标 = `CurrentPrimaryWorkspace()`（有放映回 Presentation，否则 Desktop），并登记返回焦点（`IdtState.cpp:512–548`，见 `526–539`）。**不退出程序。** 工具栏/白板菜单关闭：`Whiteboard::Initialize` 回调 `RequestWhiteboardActive(false)`（`IdtMain.cpp:4379`），PageControl 菜单 id 6（`PageControl.cpp:1084`）；主栏白板按钮 `Bar.Button.cpp:600–607`。
- [事实] 从最小化直接退出：`ApplyWhiteboardWindowMode(false)` 若 Freeze iconic 则 `SW_HIDE` 并清最小化锁存（`Window.cpp:2958–2966`），对应测试 `closing minimized whiteboard clears iconic anchor without restoring canvas`。

---

## 5. 工作区切换 desktop ⇄ PPT ⇄ 白板

- [事实] 协调者：`StateMonitoring()` 线程（`Inkeys/IdtState.cpp:4609–4950`），统一版本 `WorkspaceHandoff`（`IdtState.cpp:397–471`），相位 `WhiteboardPhase{Inactive, Entering, Active, Exiting}`（`203–217,402–412`）。
- [事实] 入口：`RequestWhiteboardActive(bool)`（`IdtState.cpp:1755–1777`）；`RequestWhiteboardFromShortcut`（`1722–1733`，命令管道/崩溃恢复 `IdtMain.cpp:4550–4563`）；Freeze 系统命令（§4）；PPT 由 `CurrentPrimaryWorkspace()` 决定主工作区（`IdtState.cpp:4651–4652`）。
- [事实] 每次切换的窗口事务（`IdtState.cpp:4791–4913`）：
  1. 构造 `WorkspaceWindowPolicy{revision, whiteboard, selectionMode, hideDrawpad, minimized, auxiliarySelection}`（`4791–4797`）。
  2. 进入白板前：`SetWhiteboardFreezeSurfaceOwned(true)`、`Freeze::SetWhiteboardActive(true)`（`4846–4851`）。
  3. `RequestPrepareWorkspaceWindowPolicy` → owner 线程 `ApplyPrepareWorkspacePolicy`（`Window.cpp:3292–3371`）：`WithdrawFullscreen → PrepareGeometry`（Freeze/Presentation/Drawpad 隐藏；白板时三窗 `SetWindowPos` 到**主显示器**全尺寸，`3326–3347`）`→ ApplyMode`（样式+region，§4.1）`→ ApplyBand`（`overlayTopmost_=!whiteboard` + 相对校正）`→ BlockInput`（双画布穿透）`→ CapturePrepared`。编排模板 `Window.CanvasPolicy.h:160–173`。
  4. 等 Draw3 目标就绪与白板背景（`IdtState.cpp:4870–4892`）。
  5. `RequestCompleteWorkspaceWindowPolicy` → `ApplyCompleteWorkspacePolicy`（`Window.cpp:3372–3419`）：`ValidatePrepared`（含 `WorkspaceNativePolicyMatches`：owner/band/Bar>PPT，`Matches(...,false)` 不要求连续，`3251–3278`）`→ ApplyInput → ApplyVisibility`（Drawpad/Presentation 二选一或隐藏；Freeze 白板显示、桌面隐藏）`→ PublishFullscreen`。
  6. 提交后：`Bar::SetWhiteboardActive`、`Freeze::SetWhiteboardActive`、`Ppt::PublishPresentationVisible(desired==Presentation)`（会触发 §2.3 PPT 根刷新）、白板时 `RequestWhiteboardActivation`、离开白板时 `CompleteWhiteboardReturnFocus(QueuePptFocusRequest)`（`IdtState.cpp:4932–4945`）。
- [事实] 显隐范围：工作区事务只直接操作 Freeze、Presentation、Drawpad（和最小化时的整组）；Bar 与 PPT 四窗的显隐由 UI3/PageControl 按 `Bar::SetWhiteboardActive`、`Ppt::PublishPresentationVisible` 及布局自行 Show/Hide。Bar 在桌面、PPT、白板三环境下是同一个 HWND。**没有隐藏外部 PowerPoint 的代码路径。**
- [事实] PPT 前台交还：`DispatchPptFocusBusinessAction` 翻页后调用 `FocusPptSession` → `SetForegroundWindow(放映窗)`（`Inkeys/IdtPlug-in.cpp:776–808,809–849`；条件判定 `CanFocusPptSession`，白板事务期间 `workspaceAllowed=false`，`IdtPlug-in.cpp:760–761`）；另有 PPT 首次进入的 `QueuePptEntryFocus`（`IdtPlug-in.cpp:1501`）和离开白板返回放映的 `CompleteWhiteboardReturnFocus`（`IdtState.cpp:565–580,4944–4945`）。拒绝时仅 Debug 日志 `foreground handoff denied`（`IdtPlug-in.cpp:805–806`）。

---

## 6. 现有测试（第3步可能需要改动的断言）

### 6.1 `InkeysHeadlessTests/window_tests.cpp`（真实 HWND，`RunWindowTests` 起于 `1621`）

| 行 | 断言名 | 现状含义 |
|---|---|---|
| `1637–1670` | `owned auxiliary preserves owner tree continuity` / `independent window still breaks owner tree continuity` | 测试辅助 `IsContinuousOwnerTree` 的连续性语义 |
| `1916–1921` | `non-root has no independent topmost before refresh` | 创建时不逐窗置顶 |
| `1923–1939` | `competing topmost starts above continuous owner tree` | 隐藏外部 TOPMOST 竞争窗 |
| `1985–1999` | `root-only topmost refresh`、`overlay root receives topmost style`、`root topmost refresh propagates band and owner order to every overlay`、`hidden root refresh raises continuous owner tree above competitor` | 要求刷新后整树**连续**且高于竞争窗 |
| `2000–2016` | `persistent overlay notopmost refresh`、`fullscreen mark persists independently of topmost` 等 | 走 `SetOverlayTopmost/SetOverlayFullscreen`（生产无调用方） |
| `2075–2081` | `root refresh preserves visible owned setting above both canvases` | Setting 随链 |
| `2105–2107` | `topmost restore raises the complete owner tree again` | 整树高于竞争窗 |
| `2108–2127` | `promote ppt below bar`、`root refresh preserves promoted ppt sibling order and complete owner band`、`bar and promoted ppt remain above competing topmost` | PPT 提升与刷新后的兄弟序 |
| `2132–2154` | `enter whiteboard window mode`、`whiteboard root refresh preserves normal owner band and order`、`whiteboard Freeze is the only activatable taskbar anchor`、`whiteboard Drawpad accepts activation without a taskbar button` | 白板 = Freeze APPWINDOW、整组 NOTOPMOST |
| `2155–2170` | `cancelled whiteboard entry cannot activate its anchor` 等 | 白板激活 |
| `2171–2177` | `PPT policy rejects whiteboard minimization`、`minimize whiteboard window group` | 最小化策略 |
| `2189–2191` | `minimize hides canvas and pagination while preserving toolbar` | 最小化后 Freeze iconic、Drawpad/PPT 隐藏、**Bar 可见** |
| `2192–2202` | `restore returns the prior whiteboard visible state` 等 | 恢复 |
| `2203–2214` | `closing minimized whiteboard clears iconic anchor without restoring canvas`、`leaving whiteboard root refresh restores complete owner band and order`、`leaving whiteboard restores presentation overlay style` | 退出 |

无窗口策略测试（同文件）：
- `800–826`：`ZOrderSnapshot::Matches` 合同，含 `foreign interleaving fails whole-group continuity`（`822`）。
- `827–1110` 一带：`ReconcileRelativeOverlayZOrder` / `CommitOverlayGroupPolicy` 的 Fake 驱动，如 `whiteboard permits foreign interleaving ...`（`946–948`）、`mode=false non-topmost physical policy commits hidden PPT with foreign gaps and no global TOP operation`（`1085–1086`）。
- `1278–1336`：`ShellFullscreenState::ResolveTargets` 与邮箱，`whiteboard marks both activation surfaces and clears the ordinary root`（`1284–1285`）。
- `341–361`：`DispatchWhiteboardViewIntent/CloseRequest`，如 `taskbar whiteboard close requests exit while preserving the shared anchor`（`353–354`）。

### 6.2 其他

- `InkeysHeadlessTests/whiteboard_ui_tests.cpp:257–303` `TestWindowContracts`：PPT 角色紧随 Drawpad、Bar/PPT 不随白板切样式、`Freeze is the only Whiteboard taskbar and activation anchor`、`overlay defaults to topmost and non-fullscreen`。
- `Inkeys/IdtState.cpp:3525–3582`（隐藏自检）：原生白板请求排队/撤销，如 `window-close-only-queues-until-coordinator-accepts`；`4394–4396` `activation-request-rejection-does-not-revoke-real-frame-readiness`。
- `Inkeys/IdtMain.cpp:1680–1810` 一带有"owned Main ULW counterexample"清理自检窗口（与本主题间接相关，未细读）。

---

## 7. 现有日志

| 位置 | 级别 / 模块 | 内容 | 触发 |
|---|---|---|---|
| `Window.cpp:1120–1172` `ReportCommandResult` | Warn/Info，Window | `Inkeys.Window command failed\|recovered: operation=RefreshTopmost/PromotePpt/Show/... role error hwnd owner valid visible topmost bounds` | 按（命令类型×角色）只记失败首次与恢复；错误码来自 `GetLastError`，`RefreshOverlayGroup` 复核失败统一为 31 |
| `Inkeys/Inkeys/Window/Window.Legacy.cpp:51–79,159–171` | Warn/Info，Window | `topmost refresh failed\|recovered: overlayTopmost whiteboardMode` + 9 个角色的 hwnd/owner/valid/visible/topmost/bounds | 周期刷新失败/恢复边沿 |
| `Inkeys/Inkeys/UI/Ppt/Ppt.cpp:79–103,337–346` | Warn/Info，Ppt | `topmost refresh failed\|recovered: hwnd(root) owner visible topmost bounds` | PPT 进入刷新失败/恢复边沿 |
| `Inkeys/IdtMain.cpp:1535–1558` | Error/Info，Window | `[Draw3Topmost] phase result cause role root desktop Mag/Freeze/Presentation/Drawpad{hwnd owner valid exstyle error}` | 每次启动门槛 |
| `Window.cpp:159–173,216–217` | **Debug**，Window | `[WhiteboardWindow] event=native-size-minimized\|restored hwnd visible iconic groupMinimized bounds` | 仅 Freeze 原生 WM_SIZE |
| `Window.cpp:125–157` | Debug，Window | `[DrawpadSurface] ...`（创建/销毁/失败） | 画布 HWND 生命周期 |
| `Inkeys/IdtState.cpp:860–925` | Info/Warn，Draw3 | `[Draw3Gate] state=wait\|ready`、`presentation surface 切换失败 ...` | 呈现门 |
| `Inkeys/IdtState.cpp:473–507` | UI 通知（`QueueWorkspaceTransitionFailureNotice`） + Warn | 工作区切换失败边沿 | Prepare/Complete/Wait 失败 |
| `Inkeys/IdtPlug-in.cpp:805–806` | Debug，Ppt | `foreground handoff denied` | PPT 前台交还被拒 |

- [事实] `ShellFullscreen` worker 只把 HRESULT 存到 `lastResult`（`Window.ShellFullscreen.h:103–111`），**无日志**。
- [事实] `ApplyWhiteboardActivationStyle`（APPWINDOW 切换）、`ApplyMinimizeWhiteboardGroup`、`ApplyRestoreWhiteboardGroup`、`RequestWhiteboardActivation` 的 `SetForegroundWindow` 结果**没有专门日志**；白板进入/最小化/恢复/关闭的窗口组转换没有 Info 级记录。
- [事实] `RefreshOverlayGroup` 失败时不记录是哪条复核（连续性 / owner / band / Bar>PPT / PPT 顺序）失败。

---

## 8. Related Specs（与需求文档 §6 存在差异的现行条文）

- `.trellis/spec/native-desktop/canvas-freeze-boundaries.md:260–304`：现行合同要求"Desktop/PPT 正常刷新按 Freeze、Presentation、Drawpad、PPT、Bar 补齐基础 owner 顺序……保留外部连续性要求"、"独立同 PID 非 owned 窗插入 → Desktop/PPT 正常刷新连续性检查失败"、"保留严格全树检查"。这与需求文档 §6（不做全局 Z 序连续性检查、不逐窗 `HWND_TOP`、不做启动门槛）方向相反；第3步需同步更新该 spec（由主 agent 用 update-spec）。
- `.trellis/spec/native-desktop/rendering-and-ui.md:1966–1967`：Freeze 为白板唯一 APPWINDOW/任务栏/激活锚点，整组 NOTOPMOST，Prepare/Complete 交接。
- `.trellis/spec/native-desktop/rendering-and-ui.md:2072–2074`：owner 链、"置顶刷新只对链根调用一次"、白板对 Freeze 与 Drawpad `MarkFullscreenWindow`、PPT false→true 根刷新、定格 `RequestTopmostRefreshAsync`。[事实] 其中"只对链根调用一次"与当前 `RefreshOverlayGroup` 逐成员 `HWND_TOP`（`Window.cpp:2663`）不一致。
- `.trellis/spec/native-desktop/rendering-and-ui.md:2120–2148`：Setting owner、定格刷新矩阵与 Good/Base/Bad。
- `.trellis/tasks/11-16-inkeys3-midterm-refactor/research/实机日志问题记录_置顶_Win7卡顿_Optimus_2026-11-21.md:10–33`：Wine `error=31` 原始日志与分析。

---

## 9. Caveats / Not Found / 推断

- [推断] Win7 任务栏出现 `MagnifierHost`/`Drawpad` 按钮：代码中未找到给 Mag/Drawpad/Presentation 加 `APPWINDOW` 或去 `TOOLWINDOW` 的生产路径（`ResolveOverlayActivationStyle` 只对 Freeze 加 APPWINDOW，Drawpad 白板态仍保留 TOOLWINDOW）。与需求文档 §7 结论一致；成因未验证。
- [推断] 白板模式下整组 `HWND_NOTOPMOST` 且周期刷新不做全局抬升，白板在前台主要依赖 `RequestWhiteboardActivation` 的一次 `SetForegroundWindow` 与 `MarkFullscreenWindow`；前台被拒时白板可留在后台（`Window.cpp:4239–4248` 注释"系统拒绝前台时保留后台白板"）。
- [推断] 白板分页、主栏、形状编辑在白板中仍是 Drawpad 的 owned 顶层 ULW 窗（不是白板窗口内的控件层），与需求文档 §4 "控件层在同一白板窗口中组织" 的目标结构不同。
- [事实] 白板几何固定使用主显示器（`Window.cpp:3244,3301–3302,3315`）。
- 未细读：`Window.cpp` 的 `RetryCommandRecovery`/`RestoreCommandSnapshot` 全部分支、`CommitOverlayGroupPolicy` 在 `SetWhiteboardWindowMode` 测试入口外的边角；Draw3 内部 DComp/ULW 切换对 ex-style 的写入（`IdtMain.cpp:4200–4240` 回调）；`Bar.RenderLoop.cpp`、`PageControl.cpp` 白板下的具体 Show/Hide 时机。
- 未运行任何构建、测试、GUI、Win7 或 Wine。
