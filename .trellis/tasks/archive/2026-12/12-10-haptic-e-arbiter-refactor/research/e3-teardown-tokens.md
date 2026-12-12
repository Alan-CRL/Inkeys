# E3 取消原因传播：设计与 G6 分类（第 2 稿）

依据：design §7、§10.4、§10.5（W9、W10）；实机问题 1-B；清单 S21、S39-B。E2a 已覆盖 1-A（seal 截断，W1）与 1-C（泵跳过，W3）。第 1 稿的 Codex 前置审见 `codex-e3-design-review-r1.md`，逐条处理见 §9。

## 1. 问题

切换事务（`IdtState` 切换线程：`CloseWorkspaceAdmission` 成功 → `PageControl::CancelPointerCapture()` → Window 服务 `ApplyCancelPointerCapture`；随后的切换步骤 `HideDesktop` → `ApplyDesktopGroupVisibility`）对主栏、PPT 翻页窗、画布派生出一串取消：`WM_CANCELMODE`、`ReleaseCapture` 带来的捕获变化、窗口组隐藏的 `WM_SHOWWINDOW(FALSE)`，以及这些消息在接收方内部同步派生的触摸取消（`Touch::CancelWindow` → 回调）和整表作废（`PublishBarPointerCancellation`）。这些路径现在一律硬作废，已激活的“进入白板”凭据也被作废，导致 1-B。Host 环境事务的 S3 `CancelClaimed` 也会硬作废控件认领中的凭据。

## 2. 凭据状态（E3-A，已实现、零行为变化）

`ClickSource` 的 `valid` 与 `activatedAt` 合并为 64 位原子 `state_`：低 2 位 `Pending / Activated / Revoked`，高 62 位为首次激活时刻。`ActivateAt(now)`（要求 `0 < now < 2^62`，调用方均为 `GetTickCount64` 或测试手动时钟）只允许 Pending→Activated；`RevokeHard()` 无条件撤销并保留时刻；`RevokePending()` 只撤销 Pending。`Valid()` / `ActivatedAt()` / `Current()` 由同一次快照推导。`ClickInactiveReason` 改为单次快照解码（待补，§9 第 3 条）。原来“先读激活、再写失效”的复合操作（`ContactTokens::Touch`、`Invalidate(keepCompleted)`）改为 CAS，`upAt` 的写入与检查同在 token 锁内。验证：107 个轨迹场景按仓库基线逐条一致，headless 通过。

## 3. 事务令牌

- **开启**：`Haptics::BeginTeardown()` 返回单调递增的非零令牌，并设为当前令牌。只在 `CloseWorkspaceAdmission(request)` **返回成功**后、调用 `CancelPointerCapture` 之前开启：`IdtState.cpp` 的 5452 路径本来要求成功；5545 路径只在关闸成功时开启，`stoppedOrFatalSafetyExit` 的安全退出不开启令牌，按 Hard 处理。
- **传递**：`PageControl::CancelPointerCapture(token)` → `Window::Service::CancelPointerCapture(token)` → 命令携带令牌。切换步骤 `HideDesktop` 的 `RequestDesktopGroupVisibility(before, true, token)` 同样携带当前事务令牌（取自 `whiteboardOperation` 对应的令牌）。
- **目标绑定与作用域**：Window 服务对每个目标窗口执行同步派生动作时，先 `SetPropW(hwnd, L"Inkeys.Haptics.Teardown", token)`，执行完再 `RemovePropW`。这些动作包括 `SendMessageW(WM_CANCELMODE)`、兜底 `ReleaseCapture`，以及组隐藏中对该窗口的 `ShowWindow` / `SetWindowPos`。属性只挂在本次动作的目标窗口上，只在这次同步调用期间存在。重放、错投、事后消费都读不到属性，归 Hard。
- **消费判定**：`Haptics::TeardownForWindow(hwnd)` = 读取属性，令牌非零且等于当前令牌才算有效。消费方在处理取消类消息或其同步派生的回调时，以**所属窗口**判定：有效 → Teardown（`RevokePending`），否则 Hard（`RevokeHard`）。
- **退役**：新事务开启即替换旧令牌；事务结束时由 `IdtState` 调用 `EndTeardown(token)` 清除当前令牌（成功完成、失败、回滚各点在实现时逐一列入 §8）。属性的同步作用域本身就保证了“消费即止”。

## 4. 消费点（W9）

| 消费点 | 派生来源 | E3 |
| --- | --- | --- |
| `ObservePenHapticPointer`（主栏、翻页）：`WM_CANCELMODE`、`WM_SHOWWINDOW(FALSE)`、`WM_POINTERCAPTURECHANGED`、作用域内的取消 Leave 与取消 Pointer | 事务 CancelMode、组隐藏、ReleaseCapture | 新增 `HWND` 参数。窗口有有效令牌 → `Invalidate(id, Teardown)`；否则沿用原 mode（Hard 或 KeepCompleted）。`WM_DESTROY` 一律 Hard |
| 主栏 `DesktopInputHost::CancelMode` → `ShutdownWindowInput` → `PublishBarPointerCancellation` + `Touch::CancelWindow` | 事务 CancelMode | `ShutdownWindowInput(hWnd)` 内按 `TeardownForWindow(hWnd)` 判定：整表 `Invalidate(0, mode)`；触摸取消回调（`Bar.Interaction.cpp:3808`）以 `route.window` 判定 |
| 翻页 `CancelTouch`（`PageControl.cpp:3597`） | 事务 CancelMode / 隐藏中的 `Touch::CancelWindow` | 以 `route.window` 判定 |
| 主栏 worker `MakeBarPointerCancel`（`:984`） | 入队的 `WM_CANCELMODE`（异步）、源替换、桌面失效、工具 / 折叠变化 | Hard：异步消费时属性已移除，无法归因（只作用于仍在进行的会话） |
| Host S3 `cancelClaimedContacts` → 路由器 `CancelClaimed` | Host 环境事务本身 | 新增 `teardown` 参数，Host 传 true → `RevokePending`；`Unregister` 的 `provider-unregistered` 仍为 Hard |
| 画布 `WM_CANCELMODE` → `CancelRoutedOnWindowMessage` → `RequestRoutedCancel` → 路由器 `cancel-epoch` | 事务 CancelMode（Drawpad 在目标列表中） | 见 §5 |
| 画布 Pointer 后端在 `WM_CANCELMODE` 时发布 `Cancelled` → 路由器 `source-cancel` | 同上 | WindowController 在作用域内发布取消时，给记录写入终态原因“Teardown”；路由器对 `source-cancel` 读取该原因。其余 `source-cancel` 为 Hard |
| 路由器 `trajectory-gap`、`cancel-all-claimed`、`provider-unregistered` | 非事务 | Hard |

## 5. 路由取消代际按设备域区分（§9 第 4 条）

协调器按设备域（鼠标 / 笔与触摸）分别维护取消代际 `epoch[d]` 与 Hard 水位 `hard[d]`，写入由一把小互斥串行化：Hard 取消先 `hard[d] = next`，再 `epoch[d] = next`（release）；Teardown 取消只推进 `epoch[d]`。读取方先读 `epoch`（acquire）再读 `hard`。接触的 Down 代际 `E`（沿用现有 `routedCancelEpoch` 记录，按域取）。路由器以 `cancel-epoch` 取消时，`hard[d] > E` 判 Hard，否则判 Teardown，即 Down 之后的每一次取消都由事务派生。这与 `RoutedCancelPrecedesTerminal` 的终态顺序一致：只有已判定“取消先于终态”的接触才会走到这里。

## 6. W10：Hard 撤销主动唤醒（§9 第 5 条）

`ClickMailbox` 持有 `std::shared_ptr<ClickWake>`（互斥 + 唤醒函数；Host 在 `Start` 时注入 ControlWake，`Stop` 时清空）。`Publish` 时把 `weak_ptr` 写入凭据（`std::atomic<std::weak_ptr<ClickWake>>`）。`RevokeHard()` 由有效变为撤销时，锁定弱引用并调用唤醒函数，不在调用方的任何锁内回调后端；唤醒只是协调器的原子发布。仲裁器的 #1 复核随即执行 `Detach`（内含停止）。测试用分支屏障覆盖三种撤销交错：Attach 之后、Send 之前、Send 之后。

## 7. G6：全部激活与失效调用点

| # | 位置 | 操作 | 分类 / 写法 |
| --- | --- | --- | --- |
| A1 | `Bar.Interaction.cpp:956` 主栏 `BarActivated` | 激活 | `ActivateAt`（经 `Bar::Haptics::Activate`） |
| A2 | `PageControl.cpp:2986` 翻页接收者 | 激活 | 同上 |
| A3 | `Draw3.WhiteboardControlsHost.cpp:70` | 激活 | 同上 |
| A4 | `Draw3.ShapeEditorLayer.inl:304` | 激活 | 同上 |
| R1 | `Bar.Haptics.cppm` `Invalidate(pointer, mode)` | 失效 | Hard→`RevokeHard`；KeepCompleted：`upAt` 已置保留，否则 `RevokePending`；Teardown：`RevokePending` |
| R2 | 同 `Observe` Down：旧接触与非同时 Down 的槽 | 失效 | Hard（新 Down 取代） |
| R3 | 同 `Observe`：设备 / cursor 不符 | 失效 | Hard |
| R4 | 同 `Touch`：终态失配 | 失效 | `RevokePending`（只撤销未激活，原意图） |
| R5 | 同 `Cancel(token)` | 失效 | Hard |
| R6 | `Bar.Haptics.Pointer.cpp` 取消类消息 | 失效 | 见 §4 |
| R7 | `Bar.Interaction.cpp` `PublishBarPointerCancellation` | 失效 | 来自 `ShutdownWindowInput` 时按窗口作用域判定；来自入队失败（`:1521` 后）与 `:4258` 时，`ShutdownWindowInput` 同样按窗口判定，其他调用为 Hard |
| R8 | `Bar.Interaction.cpp:984` `MakeBarPointerCancel` | 失效 | Hard（异步，§4） |
| R9 | `Bar.Interaction.cpp:1521` 入队失败 | 失效 | Hard |
| R10 | `Bar.Interaction.cpp:3512` `ClearBarInteractionMessages`（非 Up） | 失效 | Hard |
| R11 | `Bar.Interaction.cpp:3808` 触摸生产者取消回调 | 失效 | 以 `route.window` 判定 |
| R12 | `PageControl.cpp:3561` 新 Down 取消旧会话 | 失效 | Hard |
| R13 | `PageControl.cpp:3597` `CancelTouch` | 失效 | 以 `route.window` 判定 |
| R14 | `PageControl.cpp:3652` `ObservePenHapticPointer("page")` | 失效 | 同 R6 |
| R15 | `Draw3.HapticRequest.h` `ClickMailbox::Clear`（`Start` / `Stop` / `SetEnabled`） | 失效 | Hard |
| R16 | `Draw3.Environments.cppm` 路由器 `Cancel(owner, reason)` | 失效 | `cancel-epoch` 见 §5；`source-cancel` 读终态原因；S3 `CancelClaimed(teardown)` 为 Teardown；其余 Hard |
| T | 测试：`draw3_haptic_tests.cpp`、`draw3_environment_tests.cpp`、`Bar.Interaction.cpp` / `PageControl.cpp` 内置自检、`Draw3.HapticTraceTests.inl` | — | 已改用新 API |

只读点：`Bar.Haptics.cppm`（`Valid()` ×5）、`Draw3.HapticArbiter.inl`（`UiRevoked`、激活时刻）、`Draw3.HapticRequest.h`（`Current`、原因）。

## 8. 测试（不开窗部分）与推迟项

- headless：状态机与多线程交错（已有 E3-A 基础上补 `ActivateAt` / `RevokePending` 并发）；`Invalidate` 三种 mode；令牌开启、替换、退役与窗口属性作用域（用消息窗口验证同步派生回调读得到、事后读不到）；协调器按域水位判定（含 Hard 与 Teardown 交错）；路由器 `source-cancel` 终态原因；W10 唤醒回调与弱引用失效。
- 轨迹自检：W9a（已激活 Click 经 Teardown 撤销 → 照常播放）、W9b（同时序 Hard → 丢弃；已播放则唤醒后 #1 解绑，W10）、W9c（未激活 Teardown → 丢弃）、W10a–c（Attach 后 / Send 前 / Send 后 Hard 撤销，分支屏障）。
- 开窗（推迟，W9-a）：真实切换链（主栏“进入白板”、翻页、白板控件）、独立 Hard 取消、普通 Leave 保留。

## 9. 第 1 稿 Codex 前置审的处理

| 意见 | 处理 |
| --- | --- |
| 1 G6 漏项 / 误分类 | 补激活入口 A1–A4；拆分 `MakeBarPointerCancel`（R8）、触摸取消回调（R11、R13）、路由器 `source-cancel` 与 `CancelClaimed`（R16）；R15 注明 `Start` 也会清队 |
| 2 切换链缺口与反向误判 | 改用窗口属性作用域：覆盖 CancelMode、ReleaseCapture、组隐藏，以及它们在接收方同步派生的回调。5545 的安全退出不开启令牌。同步作用域与当前令牌共同实现目标绑定、消费即止与替换失效 |
| 3 原子状态 | 采纳：注明 `ActivateAt` 的取值范围；`ClickInactiveReason` 改为单次快照 |
| 4 路由代际 | 采纳：按设备域发布，先写 Hard 水位再推进代际，见 §5 |
| 5 W10 唤醒 | 采纳：弱引用唤醒，见 §6 |

## 10. 第 2 稿前置审（`codex-e3-design-review-r2.md`，未通过）与待裁定

同步窗口属性能覆盖 `SendMessage(WM_CANCELMODE)`、`ReleaseCapture` 引起的捕获变化重入，以及 `SetWindowPos` 的同步处理，但仍有三类缺口：
1. 真正撤销凭据的代码大多是异步执行的：触摸路由取消回调可能 Post 后再执行，画布的 `source-cancel` / `cancel-epoch` 由后续 drain 处理，Host 的 `CancelClaimed` 在事务阶段执行。执行时窗口属性已移除，切换原因丢失。
2. 窗口属性是窗口级共享状态：作用域内同一窗口上重入或并发到达的普通取消会被误判为切换派生；嵌套事务需要按窗口配对清理。
3. `HideDesktop` 的调用点目前不传令牌；`WM_SHOWWINDOW(FALSE)`、`WM_WINDOWPOSCHANGED(SWP_HIDEWINDOW)` 需要逐窗口映射。

要做到精确的事务原因传递，需要改造触摸取消框架（回调携带原因）、协调器终态记录（取消原因）、Host 事务接口（`CancelClaimed` 原因），并为窗口属性实现嵌套引用计数。工作量与审核轮数估计与 E2b 相当或更多。

**待用户裁定**：A 继续精确令牌方案；B 收窄语义（已激活凭据只受凭据级 Hard 撤销，窗口级批量清理只撤销未激活凭据，不需要令牌，与 plan review r1 阻塞 4“按消息名分类”的裁定相背，需用户同意偏离）；C 暂缓 E3（1-A、1-C 已由 E2a 修复，1-B 留待后续）。

已完成且与裁定无关：E3-A（单原子三态，全部调用点迁移，零行为变化）、`ClickInactiveReason` 单次快照、W10 弱引用唤醒（Host 注入 ControlWake，Stop 先清空），以及对应的 headless 用例（状态机、2000 轮并发线性一致、唤醒次数、停止后不回调）。107 个轨迹场景逐条一致，headless 通过。

## 11. 用户裁定 B：按取消粒度分类（取代 §3–§7 的令牌方案）

决策见 design §10.6。§2（E3-A）与 §6（W10 唤醒）保留；§3 令牌、§4 消费点、§5 按域水位不再实施。

### 11.1 最终 G6

| # | 位置 | 分类 | 写法 |
| --- | --- | --- | --- |
| A1–A4 | 主栏 `BarActivated`、翻页接收者、`WhiteboardControlsHost`、`ShapeEditorLayer` | 激活 | `ActivateAt`（经 `Bar::Haptics::Activate`） |
| R1 | `ContactTokens::Invalidate(pointer, keepCompleted)` | Hard / KeepCompleted | 不变（E3-A 已原子化） |
| R1' | 新增 `ContactTokens::InvalidatePending(pointer)` | 窗口级 | 全部 `RevokePending` |
| R2 | `Observe` Down：新接触取代 | 凭据级 Hard | 不变 |
| R3 | `Observe`：身份不符 | 凭据级 Hard | 不变 |
| R4 | `Touch`：终态失配 | 设备身份不符（非笔、触摸 ID、来源设备）为凭据级 Hard；普通 Up 关联失败只撤未激活 | 拆分（r1：原代码对所有失配都只撤未激活，按 §10.6 收紧身份不符） |
| R5 | `Cancel(token)` | 接触取消 Hard | 不变 |
| R6 | `ObservePenHapticPointer`：`WM_CANCELMODE`、`WM_SHOWWINDOW(FALSE)`、`WM_DESTROY`、`WM_POINTERCAPTURECHANGED` | 窗口级 | `InvalidatePending(id 或 0)` |
| R6' | 同：取消 Leave、取消 / 无效 Pointer | 接触级 | 不变（取消为 Hard，未取消的无效 Pointer 与普通 Leave 为 KeepCompleted） |
| R7 | `PublishBarPointerCancellation`（`ShutdownWindowInput`、入队失败后、`:4258`） | 窗口级 | `InvalidatePending()` |
| R8 | `MakeBarPointerCancel` | 默认 Hard；窗口取消序号（`:1691`，来自窗口级 `PublishBarPointerCancellation`）为窗口级。`:1752` 的取消标记由 `MakeBarPointerCancel` 自身生成（`:994`），不能断定为窗口级，保持 Hard；窗口 `WM_CANCELMODE` 走 `:1932`，只结束会话、不撤销凭据 | 新增参数 `pendingOnly` |
| R9 | `:1521` 入队失败 | 凭据级 Hard | 不变 |
| R10 | `ClearBarInteractionMessages`（非 Up） | 窗口级 | `RevokePending` |
| R11 | `CancelBarTouch` 触摸生产者取消回调 | 整窗清理（`CancelWindow` / `RetireTarget` / `CancelTargetWindow`）为窗口级，其余框架取消为接触级 Hard | 回调新增 `windowCleanup`；排队的取消样本带 `hapticPendingOnly` |
| R12 | `PageControl.cpp:3561` 新 Down 取代 | 凭据级 Hard | 不变 |
| R13 | `PageControl.cpp` `CancelTouch` | 同 R11 | 回调新增 `windowCleanup` |
| R14 | `PageControl.cpp:3652` `ObservePenHapticPointer("page")` | 同 R6 / R6' | — |
| R15 | `ClickMailbox::Clear` | 凭据级 Hard | 不变 |
| R16 | 路由器 `Cancel(owner, reason, windowCleanup)` | `cancel-epoch`、`cancel-all-claimed`、`provider-unregistered`，以及终态带 `windowCancel` 的 `source-cancel` 为窗口级；其余 `source-cancel` 与 `trajectory-gap` 为接触级 Hard | 窗口级时调用提供者 `CancelWindowCleanup`（白板宿主据此给主栏 worker 的取消置 `hapticPendingOnly`） |
| R17 | WindowController Pointer 后端 `CancelPointerContacts` | `WM_CANCELMODE` / `WM_DESTROY` / `WM_CLOSE` 为窗口级（终态 `windowCancel`）；设备变更为凭据级 Hard；输入后端切换、换窗排空保持原样（Hard） | `ContactSnapshot::windowCancel` 经记录字段 `windowCancel_` 存取 |
| R18 | 主栏 worker 取消样本消费（`:1631` 白板宿主路由、`:1752` / `:1839` 桌面队列） | 样本带 `hapticPendingOnly` 时为窗口级，否则 Hard | `MakeBarPointerCancel(pendingOnly)` |

### 11.2 测试

- headless：`InvalidatePending`（已激活保留、未激活撤销、计数）；路由器在 `cancel-epoch` 下保留已激活凭据，`source-cancel` 照常撤销。
- 轨迹自检：W9a（已发布的已激活 Click 经窗口级清理 → 照常播放）、W9b（未激活凭据经窗口级清理 → 撤销、发布被拒；接触级 Hard 丢弃已由 S21a 覆盖）、W10a（已播放后 Hard 撤销：确认绘制线程已在空闲等待，撤销后 200 ms 内醒来并 #1 解绑；保护期的期限唤醒要到 251 ms）。
- 开窗（推迟，W9-a）：真实“进入白板”链路、翻页、白板控件；独立接触取消；普通 Leave 保留。

### 11.3 E3 阶段审核 r1 的处理（`codex-e3-stage-review-r1.md`，未通过）

| 意见 | 处理 |
| --- | --- |
| 主栏 / 翻页：窗口消息经 `Touch::CancelWindow` 同步进入触摸取消回调，回调仍硬撤销，排队的取消样本再在 worker 硬撤销一次 | 触摸框架回调新增 `windowCleanup`（`CancelWindow` / `RetireTarget` / `CancelTargetWindow` 传 true）；`CancelBarTouch` / `CancelTouch` 据此只撤未激活；排队样本带 `hapticPendingOnly`，worker 三处消费点据此调用 `MakeBarPointerCancel(pendingOnly)`。取消原因字段不能借用，颜色选择器依赖 `Requested` |
| 画布：Pointer 后端先发布 `Cancelled`，被当作源取消；白板宿主取消让主栏 worker 硬撤销 | 窗口消息导致的整体取消给终态加 `windowCancel`（记录字段存取）；路由器对它按窗口级处理，并调用提供者 `CancelWindowCleanup`，白板宿主据此给 worker 的取消置 `hapticPendingOnly` |
| `ContactTokens::Touch` 把设备不符也降级 | 拆分：设备身份不符 Hard，普通 Up 关联失败只撤未激活 |
| W9b 与 §11.2 不符；W10a 未证明唤醒来自撤销 | 文档改为 W9b 覆盖未激活清理（接触级 Hard 由 S21a 覆盖）；W10a 先确认进入空闲等待，录制器记下等待开始的真实时刻，断言撤销后 200 ms 内醒来（期限唤醒为 251 ms） |
| 新基线未入仓 | 阶段批准后冻结 |

### 11.4 E3 阶段审核 r2 的处理（`codex-e3-stage-review-r2.md`）

- `WM_POINTERCAPTURECHANGED` 统一为窗口级：触摸框架 `cancelId(true)`（Pointer 查询失败仍 `false`，Hard）；画布 Pointer 后端对捕获变化的终态标记 `windowCancel`，带取消标志的 Leave / Enter 仍为接触级 Hard。
- 主栏取消样本入队失败：`hapticPendingOnly` 时只撤未激活，其余 Hard。
- 旧版 `WM_TOUCH` 读包失败 / 解码异常改用 `CancelWindowRoutes(origin, false)`：属输入失败，客户端按 Hard 处理；公开的 `CancelWindow` 仍为窗口级。

### 11.5 E3 阶段审核 r3 的处理（`codex-e3-stage-review-r3.md`）

- 触觉观察器漏掉仅在 `wParam` 中的取消标志：`ObservePenHapticPointer` 改为 `!valid || cancelled` 时作废，带取消标志一律 Hard（不论查询是否有效）。
- 路由解码只检查查询结果中的取消标志，且已离开接触的取消 Update 被当成悬停：这是原有的 UI 路由行为（`UiPointerInput.cpp` 的 `DecodePointer`），E3 未改动。修改会改变非触觉的路由语义（G7），不在本任务范围内，登记为后续问题。触觉凭据已由上一条在观察器侧 Hard 撤销，与路由是否收到取消无关。

### 11.6 E3 阶段审核 r4 的处理（`codex-e3-stage-review-r4.md`）

r3 触觉项已关闭，范围说明获接受（`DecodePointer` 的两处路由缺口留作后续）。剩余阻塞：翻页窗检测到桌面失效后转成递归的 `WM_CANCELMODE`，只撤未激活。处理：翻页窗在转换前先 Hard 撤销本窗凭据表与触摸会话凭据；主栏检测到桌面失效、Post `WM_CANCELMODE` 前同样先对凭据表 Hard 撤销（会话凭据原本就由 `MakeBarPointerCancel` 的 Hard 撤销）。

### 11.7 E3 阶段审核 r5：通过（`codex-e3-stage-review-r5.md`）

r4 已关闭，锁顺序无反向嵌套。**E3 approved — yes。** 基线冻结：W9a、W9b、W10a 新增（共 110 个）。后续登记：`UiPointerInput.cpp` 的 `DecodePointer` 只看查询结果中的取消标志；已离开接触的取消 Update 被当成悬停。均为原有路由行为，不在本任务范围。
