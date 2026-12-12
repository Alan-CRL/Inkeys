# E0 场景可达性表（r3：r2 正文 + §9 修订）

- 依据：提交 `ed2c8292` 中的源码（行号以该提交为准；工作树此后有 E0 进行中的源码改动）；`design.md` §3、§10.1；清单 `haptic-callsite-inventory.md`（B*/M*/S* 编号沿用）；Codex 审查 r1 `codex-e0-reach-review-r1.md`（对照见 §8）、r2 `codex-e0-reach-review-r2.md`（修订见 §9，优先于前文）。
- 目的：录制基线之前确定每个场景**经哪条生产入口注入**、**以什么回执界定步骤**、**断言哪些调用点的命令 / 邮箱事件**；给出确定性机制与 G0 的逐条允许改动。
- “预期命令”按当前源码静态推导。录制时与推导不符，先查明是夹具问题还是推导错误，再冻结；不得为对齐推导修改生产代码。

## 1. 夹具三层

### 1.1 Tier A：独立 `DrawingController`（隐藏，默认层）

沿用 `RunHiddenCursorLayerFrameTest`（`Draw3.HiddenWindowTest.cpp:8286-8546`）的构造，差异：

| 组件 | 做法 | 与生产的关系 |
| --- | --- | --- |
| 窗口 | 测试自建隐藏窗口（DComp 可用时带 `WS_EX_NOREDIRECTIONBITMAP`），窗口过程把消息转给夹具 `WindowController::HandleExternalMessage` | 生产 `DrawpadMsgCallback` → `Host::ForwardMessage` → 同一 `HandleExternalMessage`（`HO:5700`）。Host 对 `WM_WINDOWPOSCHANGED/DPI/DISPLAY` 的额外处理（`HO:5681-5699`）不在 Tier A，相关场景放 Tier B |
| Pointer API 替身 | **按窗口实例**安装：替换 `QueryPointerDetails`（WC:292）的四个查询与 `DrawingPointerApi()`（WC:214）表；默认未安装，生产不变 | WndProc 分派、`buttonPens_`、`hapticPointers_.Observe`、Leave/Cancel/隐藏的 Reset 全部走原代码 |
| 可见性 | 投递 `WM_SHOWWINDOW(TRUE)` 置触觉可见位（WC:3922） | 只证明触觉门禁；呈现器的 `IsWindowVisible` 判断（`TP:2581-2588`）仍为隐藏，帧延迟相关场景不在 Tier A 断言 |
| 输入 | RTS 生产路径即 `coordinator_.PublishDown/Move/Up/Cancelled`（`Draw3.RealtimeStylus.cpp:1402、1493`），测试直接调用 | 覆盖止于协调器之后；RTS 发布前的笔反馈与光标状态不在本测试范围（已有 RTS 自检） |
| `ClickMailbox` | 夹具持有，`Start()`、`SetEnabled(true)` | 与 Host 同一组方法 |
| 后端 | `HapticTraceRecorder : IHapticBackend`（§4.3） | — |
| 观察者 | `controlWake`：在绘制线程应用排队的桥接状态（对应 `PumpBridgeState`，`HO:3689`）；`environmentPending/environmentPump`：测试实现，**只用于泵分支的“跳过 / 返回 false”两态**，保存期间发布放 Tier B；`hapticTrace`：新增 | DC 分支代码为生产代码 |

### 1.2 Tier A-P：Pointer 后端子集（隐藏）

同 Tier A，经鼠标 owner 启动消息选择 Pointer 后端（WC:3218-3222），Pointer API 替身提供 `POINTER_PEN_INFO`、设备与 raw data，使 `HandlePointerContact`（WC:1560）真实发布接触。只覆盖 Pointer 模式独有的触觉相关路径（§5.4 P 组）。

### 1.3 Tier B：真实 Host

- **B-H（隐藏）**：沿用 `RunHiddenWindowRuntimeMetricsSmoke`（`HiddenWindowTest.cpp:8073-8284`）的 `StartProduct` 方式。新增 `HostStartOptions` 测试字段：`hapticBackendForTest`（`IHapticBackend*`，Host 用它代替局部 `PenHapticFeedback`，并对它调用 `Initialize/Shutdown`）、`hapticTraceForTest`（转给 DC 观察者）。生命周期语义保留：录制器记录 `Initialize`、`Shutdown`。
- **B-W（开窗，运行前清空桌面、结束还原）**：沿用白板窗口自检（`Draw3.WhiteboardWindowTests.inl`）的 Host 与白板工作区，同样注入录制器。覆盖真实环境泵（保存期间发布）、白板翻页激活与取消、白板控件撤下、白板 Selection 触摸平移、白板重建与挂起。

### 1.4 覆盖边界（明确不在 E0 轨迹中）

| 项 | 理由 | 其他覆盖 |
| --- | --- | --- |
| RTS 发布前的笔反馈、光标 | 与触觉命令无关 | 现有 RTS / 光标自检 |
| UI 侧凭据生成（Bar/PPT `ContactTokens`、`ObservePenHapticPointer`） | 不在绘制线程 | headless `draw3_haptic_tests.cpp`、`--ui3-input-worker-test`；E3 另加取消来源用例 |
| 帧延迟熔断、ULW 失败、合成变化失败、`PrepareManualCanvas` 失败（X6/X7） | 真实失败需真实呈现器故障；Tier A 用返回边界注入（§6 J5），**覆盖止于 DC 消费该结果** | 各行注明 |

## 2. 确定性机制

### 2.1 步进锁（lockstep）

录制器在主循环每轮开头的 `iter` 标记处阻塞绘制线程，测试线程按需放行。注入只在绘制线程**停在 `iter`** 或**阻塞在真实空闲等待**（`DC:34596-34599` 的 `WaitDequeue`、`34590/34593` 的 `WaitForWake`、激光 Hold 的 `34569`）时进行。停点不持锁；窗口线程照常泵消息。

### 2.2 回执

每步注入前登记期望回执，回执到达后再放行**恰好 K 个触觉段**（默认 K=1，场景表注明），然后绘制线程停在下一个 `iter` 或阻塞在空闲等待。

| 注入 | 回执（录制器标记，带身份） |
| --- | --- |
| `R(Down)` | `route cid gen -> Canvas/Claimed/Rejected/admission/load/selection/debug`（`processCommand` 内各出口） |
| `R(Move/Up/Cancelled)` | `consume cid seq phase`（`consumeLatestSnapshot` 实际消费的快照序号 ≥ 注入序号）；需要时再等 `retire cid gen` |
| `P(msg)` | `SendMessageW` 返回即 WndProc 完成；回执为其后第一个 `section_end` |
| `Click` 发布 | 该凭据的 `click take p seq -> play/gate/drop` 或 Publish 拒绝结果 |
| 桥接状态 / 准入 / 按钮开关 | `bridge_applied` / `seal` 或 `control` 出队 + 其后第一个 `section_end` |
| 泵 / 挂起 / 故障 | 对应 `skip:*` 标记达到指定次数 |
| `Advance(ms)`（不唤醒） | 无回执；该步不放行任何轮次 |
| 退出 | `Run` 返回 + 线程 join |

所有等待带超时（默认 5 秒）；超时时先放行步进锁、`RequestExit`，再输出最近 100 条事件并判失败。`SendMessageW` 改用 `SendMessageTimeoutW`（2 秒）。

### 2.3 时钟

一个**非零**测试时钟，录制器持有，两种模式：

- **手动**（默认）：只在测试线程 `Advance` 推进。
- **实时**：返回 `GetTickCount64()`；用于含真实 UI3 激活的场景（形状浮条、白板翻页），因为 `ShapeEditorLayer.inl:302`、`WhiteboardControlsHost.cpp:70` 以实时激活。

DC 中参与 Click 有效性的全部时间读取改为 `hapticNow()`（§7 列表），使凭据 `downAt`、发布 `now`、`Take/Current` 的 `now` 同源。`upAt` 不参与 `Current`，不进轨迹。

### 2.4 轨迹与比较（不合并）

- 每条记录：`步骤号 / 步内段序号 / 调用点 / 种类 / 参数 / 结果`，例如 `s3.1 B12 Tick Ink -> 1`。调用点由紧邻后端调用前的 `HAPTIC_TRACE(Site(...))` 给出。
- 空 `Take`、`TakeLeave -> 0`、`click take none` 记为计数，不单独成行；每步输出 `sections=K` 以固定段数。
- 期望文件逐行全等比较，不合并重复行；同一段内 B12 与 B13 的两次 `Tick` 分别出现。
- 录制器同时维护**命令次数**与**实际发送次数**：后者按真实后端语义模拟（同波形成功短路、Stop 后重发、Attach 失败缓存、Detach 清缓存，`Draw3.HapticFeedback.cpp:451-554`）。headless 增加一组对照测试，用同一命令序列驱动模型与真实 `PenHapticFeedbackImpl`（`FakeController`），断言两者发送次数一致。

## 3. 注入原语

| 代号 | 生产入口 | 夹具做法 |
| --- | --- | --- |
| J1 `P(msg, id, cid, flags)` | 画布 WndProc 的 `WM_POINTER*`、`WM_POINTERCAPTURECHANGED`、`WM_CANCELMODE` | `SendMessageTimeoutW(hwnd, msg, MAKEWPARAM(id, flags), MAKELPARAM(screenX, screenY))`；`flags` 含 `POINTER_MESSAGE_FLAG_INRANGE/INCONTACT/CANCELED` 与替身 `pointerFlags` 一致 |
| J2 `R(phase, tcid, cid, src)` | RTS → 协调器 | `src = {Pen, cursorId=cid, recognition, contextId=tcid, generation}`；`isInvertedCursor` 按场景；QPC 单调；Move 位移连续 |
| J3 `A(x, y, cid)` | RTS `InAirPackets` → `PublishPenCursorSampleForContact(sample, 0)` | E0 无触觉效果。**在 Enter 之后发布**（避免 WndProc 沿用身份样本覆盖），写入场景输入供 E2b 使用 |
| J4 `Pump(n)` | `environmentPending` + `environmentPump`（`DC:32942`） | 回调内设**泵内屏障**：发布 / 推进在屏障内完成后才允许本次返回；`n` 次返回 true 后返回 false |
| J5 `Fail(branch)` | 见 §7 G0-5 | 返回边界注入，覆盖止于 DC 消费结果 |
| C1 `Click(p, act)` | `Host::PublishHapticClick` 与 M1 | `ClickSource{ButtonContext(mb.Run()), p, downAt=act}`，`activatedAt=act`，`mb.Publish(…, hapticNow())`，接受后 `PublishControlWake()`；“只发布不唤醒”变体用于同轮多 Click |
| C2 `Revoke(click)` | 路由 `Cancel` / Bar 失效 | `valid=false`。只固定交错，不证明来源；来源分类在 E3 用真实取消链（B-W） |
| G1 桥接状态 | Host `PumpBridgeState` | 排队后 `PublishControlWake()`，观察者 `controlWake` 应用并打 `bridge_applied` |
| G2 准入 | `SetAdmissionBlocked`（DC 拒绝）／`SetTargetAdmissionBlocked`（Publish 直接失败） | 按场景选择 |
| G3 可见性 | `WM_SHOWWINDOW`、`WM_WINDOWPOSCHANGED(SWP_HIDEWINDOW)` | J1 同法 |
| G4 按钮开关 | `Host::SetHapticPreferences` | `mb.SetEnabled(b)` + `PublishControlWake()`（Tier B 调真实 Host 接口） |
| T1 触摸 | RTS 触摸 | 同现有 `touch` lambda（`HiddenWindowTest.cpp:8328`） |
| K | — | `Advance(ms)` |

## 4. 录制

### 4.1 标记（全部为单行 `HAPTIC_TRACE(...)`，展开为 `if (trace_) trace_->…;`，参数只读已有局部值）

`iter`；`section` / `section_end`；`idle_wait`（三处真实等待入口前后）；`route`（`processCommand` 各出口）；`consume`、`retire`；`seal force`（越过 `DC:27749` 后）；`skip:*`（`pump`、`suspended`、`rebuild`、`composition`、`recovery`、`manual`、`latency`、`ulw`）；`bridge_applied`（夹具观察者内，非 DC）；21 个后端调用点 `Site(B1…B21)`；邮箱事件 `mb TakeLeave`（M12）、`mb Take`（M13）、`mb Reset @seal|identity|gate`（M6/M14/M15）、`mb Begin`（M4）、`mb End`（M5/M18）、`click take`（M16，含 `ClickTakeDiagnostics` 的丢弃总数与**最后一个**原因——多项混合丢弃只断言此语义）、`click gate`（`DC:33926`）。

### 4.2 停点安全

`iter` 停点在循环顶部，不持任何 DC 锁；空闲停点复用真实等待调用本身。分支屏障（Z 组）只设在：`DC:34574` 之后、二次 `TryDequeue` 之前；二次复查之后、`WaitDequeue` 之前；`processCommand` 的 `AcknowledgeControlWake` 前后；M13 `Take` 之后、`candidate` 复查前（锁外）。

### 4.3 录制后端

记录每次调用及返回值；返回值模型见 §2.4。`SetEnabled(false)` 记一行，并按真实后端清绑定（不另记 Detach）。`LogDiagnosticsSnapshot` 只计数。`Initialize/Shutdown` 只在 Tier B 出现。

## 5. 场景表

公共前置 `Base`：工具 Pen，`WM_SHOWWINDOW(TRUE)`，准入开放，绘制 / 按钮震动开，p=101、c=7、tcid=1，`src = {Pen, 7, PointerCursor}`。所有 Tier A 轨迹以 `B1 SetEnabled 1` 开头。前缀命名：`Hover` = Enter + 回执；`Stroke` = Down 回执 + K=2；`Lift` = Up 消费 + `retire`；`ClickSent(p)` = C1 发布并 `click take … -> play`（此后保护窗口内的动作都以此为前置，而不是完整 S15）。

### 5.1 清单 S1–S40（只写与 r1 不同或需明确的行；未列出的行同 r1 并改用上述回执）

| # | 注入与回执 | 预期（当前行为） | W |
| --- | --- | --- | --- |
| S1 | Base；Enter；A | `mb Take p101 c7`；`B9 Detach`；`B11 Attach 101 -> 1`；`B12 Tick Ink` | W7 |
| S2 | S1；`R(Down)`，K=2 | 段1：`mb Begin 7 -> 1`（出现在 route 回执前）；段1：`mb Take`、`B12 Tick Ink`、`B13 Tick Ink`；段2：`B13 Tick Ink` | 不变 |
| S3 | S2；`R(Up)` 消费，K=1 | 消费同轮可先有 `B13 Tick`；`mb End 7 0 -> 1`；`B3 Stop` | W1 |
| S4 | S3 + `retire`；新 `generation` 的第二笔 | 同 S2、S3 | 不变 |
| S6 | S2；G1 工具→Highlighter；`R(Up)`；K=1 | 笔中 `B13 Tick Ink`；`mb End`；`B3 Stop`；`B15 Tick Chisel` | 不变 |
| C2 | S3 + `retire`；G1 工具→Highlighter | `B15 Tick Chisel`（Up 后才换工具的独立输入） | W7 |
| S7a/b | S1；G1 Selection / Laser | `B8 Detach`；`mb Reset @gate`；下一段 `mb TakeLeave -> 1`（Reset 置 leave） | 不变 |
| S7c | S1；G3 隐藏 | `mb TakeLeave -> 1`；`B8 Detach`；`mb Reset @gate` | 不变 |
| S7d | S1；G2 `SetAdmissionBlocked(true)` | `seal force=0`；`mb Reset @seal`；`B5 Detach`；同段 `mb TakeLeave -> 1`；`mb Reset @gate` | W1 |
| S7e | S2；G2 关闭 → `retire` 后断言 `HasQuarantinedContacts()`；G2 开放（笔仍按下）；`Click`；`R(Up)` | 关闭时 B5；开放后 `mb Reset @gate`（隔离门禁）；Click `click gate`；Up 后门禁解除 | W4 |
| S7f | **B-W**：白板 Selection；T1 两指平移，断言 `TouchPanHeld` | 已有预设时 `B8 Detach`；Pan 持有期间 Click `click gate` | W4 |
| S8 | `ClickSent(201)`；G1 Selection；再 Enter | 开 Selection 那段：Click 仍在（无 Detach，B16 已清绑定）；Enter 段：`mb Take`、`B9 Detach`（截断 Click）、`mb Reset @gate` | W1 |
| S11 | `ClickSent(201)`；G4 关 | `B8 Detach` | 不变 |
| S13 | `ClickSent(201)`；G2 关闭 | `seal force=0`；`mb Reset @seal`；`B5 Detach` | W1 |
| S14 | Base；J4 泵内屏障中 `Click(201,t)` + `Advance(300)`；泵返回 false | `skip:pump`；`click take p201 -> drop expired` | W3 |
| S15 | `ClickSent(201)`；`Advance(260)`（无唤醒）；显式唤醒 | 发送：`B16 Detach`、`B17 Attach 201 -> 1`、`B18 Click -> 1`；唤醒后 `B8 Detach` | W6 |
| S16 | **B-W**：白板翻页按钮（真实 provider），实时时钟；Hover 于按钮；Down/Up | `B12 Tick Ink`（预设）；Down/Up 无命令；Up 激活 → M1 → `click take p101 -> play`：`B16 Detach`、`B17 Attach`、`B18 Click` | W7、W8 |
| S38 | Tier A 桌面形状浮条（复用 `--draw3-shape-focus-hidden-test` 建形与聚焦，选可退出编辑的普通按钮并断言动作一次），实时时钟 | 同 S16 | W7、W8 |
| S17 | 独立 `ClickSent(201)` 后，明确切 Pen、`R(Down)` 于画布空白，断言 `route -> Canvas` 与建笔 | `mb Begin -> 1`；`mb Take`；`B9 Detach`；`B11 Attach 101`；`B12 Tick`；`B13 Tick` | W2（不变断言） |
| S18a | S2 笔中 `Click(201)` | `click gate p201` | W4 |
| S18b | S2 停在 `iter`：`R(Up)` 与 `Click(201)` 同时发布（Up 已发布未消费） | 本段 `click gate`；随后 Up 消费 | W4 |
| S18c | 续接候选：Touch 或倒转 Pen + Eraser，开启对应设备位，连续位移、单调 QPC；候选建立后在 80ms QPC 窗口内 `Click` | `click gate` | W4 |
| S18e | Laser 接触中 `Click`（不合格但在 `active`） | `click gate` | W4 |
| S19 | 停在 `iter`：两次“只发布不唤醒”`Click(201)`、`Click(202)` 后放行 | 同段两轮循环，后者 `B16 Detach` 截断前者 | W5 |
| S19b | 激活序与槽序相反、并列激活时间 | 按槽序消费 | W5 |
| S20 | 停在 `iter`：`Click(201,t)`（不唤醒）；`Advance(240)`；放行 | `B18 Click -> 1`；`Advance(15)` + 唤醒：`B8 Detach` | W6 |
| S21a | 停在 `iter`：`Click(201)` 成功发布；`Revoke`；放行 | `click take p201 -> drop cancelled` | W9 |
| S21c | `Revoke` 后再 Publish | Publish 拒绝（无 Take） | 不变 |
| S21b | `ClickSent(201)`；`Revoke`；唤醒 | `B8 Detach` | W10 |
| S22b | Base；`RequestExit` | `B21 Stop`；回执：Run 返回 | 不变 |
| S22c | **B-H**：Start → Hover → Stop → Start → Hover | `Initialize`；`B1`；…；`B21 Stop`；`Shutdown`；再 `Initialize`… | 不变 |
| S25b | 工具 Highlighter；Enter（`eraserHint=false`）；`R(Down, isInvertedCursor=true)` | 预设 `B12 Tick Chisel`；笔划 `B12 Tick Ink`、`B13 Tick Ink` | 不变 |
| S26 | S2；`R(Down, cid=8)` | `mb Begin 8 -> 0 multiple_pens`；`B2 Detach`；下一段 `mb TakeLeave -> 1`、`mb Reset @gate`；断言两笔均建 runtime | 不变 |
| S30 | S26；`R(Up, cid=7)` | `mb End 7 0 -> 0` | 不变 |
| S30b | 旧代终态在新范围已建立并绑定后才交付 | `mb End -> 0`，新绑定不变 | 不变 |
| S31 | **负向**：S2；`R(Move)` 带 `recognition=Conflict` | 协调器用 Down 的 `source`（`CI:327-382`）：身份保留，`B13 Tick` 继续 | 不变 |
| S31b | 不可信 Down（`recognition=Unknown`） | `mb Begin -> 0`；`B2 Detach` | 不变 |
| S31c | 笔中异 cursor 的 Pointer Enter（范围换代） | `B8 Detach`（revision 不符）、`B9 Detach` | 不变 |
| S32 | 掌触：`enabled=true`、`parallelWriting=false`；笔按下；识别窗内注入达阈值面积 Touch | `mb End 7 0 -> 1`；`B20 Stop`；旧笔退休后隔离：下一段 `B8 Detach`、`mb Reset @gate` | W1 |
| S33 | **Tier A-W 或 B-W**：Opaque DComp 隐藏会话（断言 `WhiteboardRoute::Composition`），先建笔划，仅 `injectWhiteboardFailure` + 唤醒 | `seal force=1`；`mb Reset @seal`；`B5 Detach`；`skip:rebuild`；随后 `skip:suspended`，完成目标替换后恢复。隐藏会话不可得时移入 B-W | W1、W3 |
| S34a | S1；G2 `SetAdmissionBlocked(true)`；`R(Down)` | `route -> admission`，无 Begin | 不变 |
| S34b | **B-W**：白板控件撤下后在原位 `R(Down)`（`RejectWithdrawn`） | `route -> Rejected`，预设保持 | 不变 |
| S34c | Selection 模式 Pen Down | `route -> selection`，隔离至终态 | 不变 |
| C4 | 无触点、无隔离的 Selection 下 `Click` | 正常播放 | 不变 |
| S35a | Laser 接触中 `Click` | `click gate` | W4 |
| S35b | Laser Up + `retire` 后 `Click`；随后 Pen Down（范围已被门禁清除） | `B16/B17/B18`；Pen Down `mb Begin -> 0`、`B2 Detach` | 不变 |
| S36 | `hapticFeedbackEnabled=false` 构造；Hover；`Click` | `B1 SetEnabled 0`；Hover：`B9 Detach`、`B11 Attach -> 0`；Click：`B16 Detach`、`B17 Attach -> 0`、`B19 Detach` | 不变 |
| S39 | 拆为三项：S13（发送后 seal）、S21a/b（失效）、S14（泵内发布） | — | W1、W3、W9 |
| S40 | S1；`Click(201)`；随后 Advance 到期 + 唤醒；再画布 Down | `B16 Detach`（截断预设）…；`B8 Detach`；Down：`B9 Detach`、`B11 Attach 101`、`B12 Tick` | 不变 |

### 5.2 白名单前置补充（Codex r1 重要 1）

| # | 内容 | W |
| --- | --- | --- |
| W1-a | `ClickSent` 后：未匹配 Begin（B2）／匹配且实际建笔／Begin 后被 Pan 抑制（`DC:26304-26312`）或建笔失败（`26991-26996`） | W1、W2 |
| W1-b | `ClickSent` 后：B9 新范围（Enter）／保护窗口到期后有效范围恢复（Advance + 唤醒，当前无恢复） | W1 |
| W3-a | Tier B 泵保存期间发布（B-W 真实切换） | W3 |
| W3-b | 触觉段之后发布、随后进入等待：普通空闲、激光 Hold、活动帧节拍、续接等待（Z3 系列） | W3 |
| W5-a | 同笔与异笔 Click 在后续轮次到达；首个 Attach / Send 失败且已有第二项待发 | W5 |
| W6-a | 延迟消费拉开 `activatedAt` 与 Send；250ms / 5000ms 包含边界；到期前绑定已被替换 | W6 |
| W7-a | 同一笔画布→控件→画布（B-W 白板控件 / Tier A 浮条）；静止笔时控件提交 / 撤下；悬停于控件时换工具、重开绘制震动；Enter 与 Claimed Down 同轮 | W7 |
| W9-a | B-W 真实取消链：事务派生取消、独立 Hard 取消、普通 Leave 保留；Attach 后复核前、Send 后撤销（分支屏障） | W9、W10 |

### 5.3 其余缺口（Codex r1 重要 2）

| # | 内容 |
| --- | --- |
| N1 | Claimed 凭据建立后、RTS Up 前，原生 Pointer Up：范围内 / 出范围 / Cancelled；断言既有凭据与下次 Down 是否生成凭据（WC:3191-3196、3643-3649） |
| N2 | RTS 模式 `details.cancelled`（WC:3748-3751）；换绑 / 解绑（WC:1000-1001、1052-1053） |
| N3 | 按钮关后重开：已排队旧凭据、已发送旧凭据、快速关开、新 run 首次 Click；按钮开关不影响画布绑定；绘制开关不截断独立 Click |
| N4 | B8 后接 B9（已绑定时换新范围）；B10（M13 `Take` 后屏障内插入真实 WndProc Reset） |
| N5 | 加载拒绝（`DC:27866-27874`）、调试探针（`27922-27926`）、Begin 后无笔划出口（`26304-26312`、`26991-26996`） |
| N6 | X5 拆两条：恢复成功同轮服务；真实 resize 失败使 `DC:33486` 跳过 |

### 5.4 Pointer 后端（Tier A-P）

| # | 内容 |
| --- | --- |
| P1 | Pointer 接触 Down/Up（`HandlePointerContact` 发布），对照 RTS 的 S2/S3 |
| P2 | Pointer 取消：窗口路径先清范围（WC:1545），DC `End` 可能返回 false——录实际结果，不套用 S29 |
| P3 | 登记 ID 不匹配的 Leave（WC:3551-3559） |
| P4 | Pointer 模式悬停样本带核验 `cursorId`（WC:3734-3738），供 E2b |

### 5.5 等待与交错

| # | 内容 |
| --- | --- |
| X1/X2 | J4 泵：泵内发布；`Pump` 保持 `environmentPending=true` 到回调真正返回 false，并安排未被 seal 消费的准入 revision |
| X3/X4 | 见 S33 |
| X6/X7 | J5 返回边界：合成变化失败需先有真实 CompositionChanged 请求；ULW 需 `UlwDirtyRect` 模式且有待服务尾帧；帧延迟需进入帧准备守卫。覆盖止于 DC 消费结果 |
| X8 | `ClickSent` 后确认进入无限 `WaitDequeue`；`Advance(260)` 且验证等待未退出；显式唤醒后 `B8 Detach` |
| Z3a | `DC:34574` 之后、二次 `TryDequeue` 之前发布 Click |
| Z3b | 二次复查之后、`WaitDequeue` 之前发布 |
| Z3c | `AcknowledgeControlWake` 前 / 后发布 |

## 6. Tier 分配汇总

- Tier A：S1–S15、S17–S21、S23–S32、S34a/c、S35–S37、S38、S40、C 组、W 前置中不需真实白板的部分、N 组、X1/X2/X5–X8、Z 组。
- Tier A-P：P 组。
- Tier A-W（可得时）：S33、X3、X4。
- B-H：S22c、Host 启动失败、Run 异常（复用 `DC:32859-32889` 已有调试致命注入）、真实 `SetHapticPreferences` 与 `PublishHapticClick`。
- B-W：S7f、S16、S34b、W3-a、W7-a 白板部分、W9-a、S33 后备。

## 7. G0：逐条允许改动

脚本对每处：剥离接缝后与原文逐字相同（规范化空白），且原表达式的求值、短路、日志条件与调用顺序不变。

| 编号 | 文件 / 位置 | 允许形态 |
| --- | --- | --- |
| G0-1 | `Draw3.DrawingController.cppm:232、355`；`Draw3.DrawingController.cpp` 构造（`DC:23292` 附近） | `PenHapticFeedback*` → `IHapticBackend*`；新增 `trace_` 成员（取自 `observer.hapticTrace`）与 `hapticNow()` |
| G0-2 | DC，§4.1 所列位置 | 新增单行 `HAPTIC_TRACE(...)`；参数只能是已有局部变量、成员读取或字面量，不得有函数调用的副作用（脚本白名单：常量、局部名、`->` / `.` 成员读取、`window_.HapticPointerRevision()` 等已在原代码出现的 const 读取） |
| G0-3 | DC `24048`、`27890`、`33851`、`33919`、`33931` | `GetTickCount64()` → `hapticNow()` |
| G0-4 | DC `33920` | `HapticDiagnostics::Enabled() ? &dropped : nullptr` → `(HapticDiagnostics::Enabled() \|\| trace_) ? &dropped : nullptr` |
| G0-5 | DC 合成变化（`33419-33428`）、`PrepareManualCanvas`（`33487-33491`）、帧延迟（`33494-33531`）、ULW（`33532-33553`）、白板恢复（`33255`，仅 Tier A-W 不可得时） | `X` → `(trace_ && trace_->Inject(Branch::Y)) ? <该处原失败值> : X`；`X` 求值保持在原位置；注入时须同时调用该处现有的失败入口（如有，例如 `presentation_.MarkRuntimeFailure`）以保持关联状态，没有失败入口的注明覆盖止于返回值 |
| G0-6 | `Draw3.WindowControl.cpp:214、292` 及 `.cppm` | 按实例的 Pointer API 替身指针（默认空）；`QueryPointerDetails`、`DrawingPointerApi()` 开头的替身分支 |
| G0-7 | `Draw3.HapticFeedback.cppm/.cpp`、新 `Draw3.HapticBackend.h` | `PenHapticFeedback : IHapticBackend`，方法加 `override`，签名不变；接口含 `Initialize/Shutdown` |
| G0-8 | `Draw3.Host.cpp`（`4262-4264`、`4441-4443`、`4556-4557`）、`HostStartOptions` | 测试字段；未设置时仍使用局部 `PenHapticFeedback`，调用顺序不变 |
| G0-9 | `Draw3.DrawingController.cppm:200-219` 观察者 | 新增 `hapticTrace` 字段 |

除上表外，E0 的生产文件 diff 必须为空（测试文件不限）。

## 8. 与 Codex r1 对照

| r1 | 处理 |
| --- | --- |
| 阻塞 1 Settle | 步进锁 + 按身份回执 + K 段窗口 + 停点安全 + 超时先放行（§2.1、§2.2、§4.2） |
| 阻塞 2 合并重复行 | 取消合并；调用点标注；段数固定；命令次数与实际发送次数双层（§2.4） |
| 阻塞 3 覆盖边界 | 加 Tier A-P、B-H、B-W；明确 Tier A 覆盖止点（§1） |
| 阻塞 4 G0 | 逐条枚举、时钟补 M7 与实时模式、注入须走失败入口或注明止点（§2.3、§7） |
| 重要 1 白名单前置 | §5.2 |
| 重要 2 缺口 | §5.3、§5.4 |
| 建议 1 双层观测 | §2.4 |
| 建议 2 可执行步骤 | 前缀命名、J1 flags、ClickSent 前缀（§3、§5） |
| 待核 7 项 + Tier A-W | 按 r1 结论改行：S7e、S7f→B-W、S16→B-W 并以 S38 覆盖浮条、S18c、S25b、S31 改负向并补 S31b/c、S32、S33 |

## 9. r3 修订（Codex r2 `codex-e0-reach-review-r2.md`；本节优先于前文冲突处）

### 9.1 唯一注入停点与记账

- **所有步骤只在绘制线程停在 `iter` 时注入**。停点在 `DC:32857` 左花括号后、`Fatal::Beat` 前。步骤结束后若绘制线程进入真实空闲等待，驱动器发一次**中性控制唤醒**（`PublishControlWake`，不改任何状态），使其处理完控制唤醒后回到 `iter` 停住；中性唤醒期间产生的事件计入“步间”区，期望为空（seal 只在准入代际变化时生效，而准入变化只由步骤产生）。
- 真实等待中注入只出现在专项：Z3a/b/c、X8、C6（各自注明停点）。
- **记账**：步骤 n 的事件区间 = 从注入开始到“回执之后第 K 个 `section_end`”之后的下一次 `iter` 停点。回执若位于某触觉段内，该段的 `section_end` 计为第 1 个。段外事件（Begin、End、Stop、seal、route）按发生位置归入当前步骤，并带“段外 / 段 i 前”位置标签。
- 录制器等待时不持自身锁；Host 停止、`Run` 退出、超时前先打开全部屏障。WndProc 与生产者只发通知，不等待绘制线程。

### 9.2 回执细分

| 回执 | 位置 |
| --- | --- |
| `enqueue tcid cid -> ok/fail` | 夹具记录 `Publish*` 返回值（测试侧） |
| `route tcid cid gen -> canvas-hit/claimed/rejected/admission/load/selection/debug/stroke-rejected` | `processCommand` 各出口（`DC:27852-27941`） |
| `stroke tcid cid gen` | 实际建笔（`DC:27136` 附近） |
| `deliver/cancel tcid cid gen phase` | 路由器 `Deliver`/`Cancel`（`Draw3.Environments.cppm:794-875`）——Claimed 接触的 Move/Up |
| `consume tcid cid gen phase` | `consumeLatestSnapshot`：Move 用计数、Up/Cancelled 用相位 |
| `quarantine_release` | 协调器隔离计数归零（测试侧轮询 `HasQuarantinedContacts()`，在 `iter` 停点读） |
| `retire tcid cid gen` | `retireEndedContacts` |
| `control_applied` | 夹具观察者应用桥接状态 |
| `seal_effective force` | 越过 `DC:27749` 后；“seal 被调用但提前返回”不产生回执 |
| `click take <测试标签> -> play/gate/fail`、`click drop count last_reason` | 成功取出的凭据经录制器的“地址→测试标签”映射关联；混合丢弃只断言聚合 |

推进到这些回执的方式是逐轮放行（每次放行一轮直到回执出现），不先等只能由被停线程产生的事件。

### 9.3 时钟

- 确定性期限断言（W6 的 250/251、5000/5001；S15、S20）只用 Tier A + 手动时钟 + C1 发布的凭据；`downAt` 与 `activatedAt` 独立取值。
- B-H / B-W 中 `Host::PublishHapticClick`（`HO:5743`）、浮条（`ShapeEditorLayer.inl:302`）、翻页（`WhiteboardControlsHost.cpp:70`）保持实时时钟，**只做路径验收**，不断言期限。因此 G0 不改这三处。

### 9.4 G0 修订

- **G0-5 收窄**：合成变化（`DC:33419-33428`）与 `PrepareManualCanvas`（`DC:33487-33491`）保留返回边界注入，截止于该轮 `continue`（合成变化须先有真实 CompositionChanged 请求）。帧延迟与 ULW **不注入**，降级为代码审查（无等价公开入口，`TP:2660-2673、4696-4727、4758-4775`）。白板删去 `33255` 注入，改用现有 `injectWhiteboardFailure`（`DC:33096-33102`）并装真实重建回调、等待目标替换回执。
- **G0-6 改**：Pointer API 替身为**进程级**函数指针，替身只回答保留区间内的伪造 pointerId（`>= 0xF000`），其他 ID 落回系统 API；轨迹自检进程只承载夹具窗口。替换点：`QueryPointerDetails` 开头一处；`DrawingPointerApi()` 返回表在安装替身时由替身表覆盖（函数内一处分支）。不改各调用点（WC:1397、1441、1627、1701、3218、3651）。
- **G0-10 新增**：`Host::PublishHiddenTestContact`（`HO:5419-5453`）新增标志位 `kHiddenTestTrustedPenFlag`：置位时 `recognition = PointerCursor`、`cursorId = contactId`（其余不变）；未置位时行为不变。B-H/B-W 的 S16、S38、N1 使用。
- **G0-11 新增**：Host 保存屏障钩子 `HO:2002`（等待型钩子，仅测试安装），用于 W3-a。
- **G0-12 新增**：Host 测试字段把录制器转给内部 `WindowController` 不需要（替身为进程级）；`hapticBackendForTest`、`hapticTraceForTest` 同 G0-8。
- 标记与等待型钩子分开许可：`HAPTIC_TRACE(...)` 只记账；等待型钩子只允许出现在 §4.2 与 §9.1 所列停点，名称 `HAPTIC_TRACE_WAIT(...)`。
- `design.md` §3.1、§8 G0、§10.1 以本节与 §7 为准（已在 design 中加指向）。

### 9.5 降级为代码审查（不进轨迹基线）

帧延迟熔断、ULW 尾帧失败（X7）；真实 resize 失败（X5 第二条）；B14（无已证明的生产输入组合；N4 的 B10 保留）；S18c 与续接等待（无法把候选建立与 80ms QPC 窗口做成握手时降为分支断言）；N5 中模型 Reset 失败出口；S34b 无法构造“provider 仍注册、已提交空层、`lastHit` 仍覆盖原坐标”前置时；Host 启动失败（`HO:4145-4154` 之前返回，录不到 Initialize/Shutdown）。降级项逐条写入 E0 的 Codex 审核材料，由审核确认。

### 9.6 逐行修正

| 行 | 修正 |
| --- | --- |
| S2 | 注入于 `iter`：段1 无命令（Down 在段1 之后出队、Begin）；段2：`mb Take`、`B12 Tick Ink`、`B13 Tick Ink`；K=2（自 `route canvas-hit` 起） |
| S3 | 活动笔前置；同轮 `B13 Tick` → 段外 `mb End` → `B3 Stop` |
| S6 | `B15 Tick Chisel` 在 Up 消费后的下一段 |
| S7a/b | K=2，第二段 `mb TakeLeave -> 1` |
| S14/X1 | 泵内屏障中发布并确认一次 `true → skip:pump`；`Advance(300)`；下一轮泵返回 false → seal（如有准入变化）→ 段内 `drop expired` |
| S16 | B-W，`kHiddenTestTrustedPenFlag` 接触 + 同 pointerId 的 Pointer 范围（`contactId == pointerId`），实时时钟，路径验收 |
| S38 | 归 B-H（复用现有 Host 浮条脚本建形，点击用可信标志） |
| N1 | 分别断言旧凭据结果与下一次 M7 结果 |
| S17 | 先 `Hover`，再 `ClickSent(201)`，再同 cursor 空白处 Down；断言 `stroke` 回执与 `B9/B11/B12/B13` |
| S22c | B-H：正常 Start/Stop/Restart；Run 异常用已有 debug fatal，预期 Host `Shutdown`、无 `B21`；启动失败降级（§9.5） |
| S27 原生变体 | 归 A-P |
| P2 | 指定带 `CANCELED` 的更新 / 终态；固定在 `FinishPointerContact` 清范围之后放行 DC |
| P3 | 非取消的异 ID Leave |
| S31c/N4 | 改为**同 cursor、新 pointerId**、不中途 Leave：`B8 Detach`（revision 不符）→ `B9 Detach` → `B11 Attach` |
| S30b | N4 新 revision 实际绑定后再发原接触 Up：`mb End -> 0` |
| S33/X3/X4 | 装真实重建回调并等待目标替换回执；未替换前 `skip:suspended` 计数断言 |
| S34b | 见 §9.5 |
| W9/W10 | E0 只录 DC 可见效果（取走前撤销 / 播放后撤销，分支屏障固定交错）。真实取消来源分类（白板已认领未激活的事务取消、Bar 窗口真实取消 / 普通 Leave）属 E3 新增用例，E3 自建 Bar 侧输入接线 |
| W4 | `awaitingReconnect` 的 E2a 期望与 design §5.1 / §6 W4 文字冲突，E2a 转移表中裁定；E0 一律按 `!active.empty()` 录 |

### 9.7 场景步骤的权威来源

每个场景的逐步输入、停点、回执、K 与期望命令以 `Draw3.HapticTraceTest.cpp` 中同名场景函数与 `InkeysHeadlessTests/data/haptic-trace/<ID>.txt` 为准；本表给出意图、层级与关键断言。E0 的 Codex 审核逐场景核对脚本与基线是否符合本表与 §9。

### 9.8 r4 修订（Codex r3 `codex-e0-reach-review-r3.md`）

- **中性唤醒**：中性唤醒区间（真实等待返回后到下一个 `iter` 停点）的触觉事件**必须为空，作为硬断言**；非空即判失败并输出该区间事件，不归入任何步骤。依据：真实等待之前 `tryConsumeOneIngress`（`DC:34575` 一带）已消费全部待处理记录，准入变化产生的控制唤醒在进入等待前即完成 seal；测试中准入只由步骤改变。
- **泵内例外**：J4 的泵回调由测试实现、在绘制线程执行；在回调内部发布 Click、推进时钟、发 Pointer 消息是确定性的，列为 §9.1 唯一注入停点规则的例外。
- **Pointer 替身**：除 `QueryPointerDetails` 与 `DrawingPointerApi()` 表外，伪造 `sourceDevice` 句柄同样取保留区间，替身表的 `device/rects/properties/rawData/touch` 按该句柄应答；夹具不发送 `DM_POINTERHITTEST`（WC:3330-3339 仍走系统 API，不在覆盖内）。
- **Host 标志**：`kHiddenTestTrustedPenFlag` 置位时，先按原公式得到 `contactId`，再令 `cursorId = contactId`、`recognition = PointerCursor`（`HO:5452-5462`）。
- **X7 恢复**：帧延迟熔断与 ULW 失败保留**返回边界**轨迹（E2a 会改变这两处 `continue` 前的服务时点）：`latencyTripped` 与 `ulwFrame.failed` 的判断各加 `(trace_ && trace_->Inject(...)) ||` 前缀；覆盖止于 DC 消费结果。帧延迟需处于活动帧守卫内（有活动接触）；ULW 需 `UlwDirtyRect` 模式夹具。§9.5 中对应降级撤销，真实熔断 / 尾帧失败的副作用仍为代码审查。

### 9.9 实现中的调整（E0 实现时决定，交 E0 审核裁定）

- **分阶段录制**：E1 只搬运 DC 内的触觉逻辑，且必须与 E0 逐条相同；因此 E1 之前必须冻结的是全部 DC 触觉调用点 B1–B21、邮箱事件与跳过分支——Tier A 已覆盖（除 B14 按 §9.5 降级外的全部调用点，含此前无测试可达的 B10、B20；六处跳过分支；Run 异常出口）。依赖真实 UI 提供者 / Pointer 后端 / 真实取消链的场景（B-W 全组、A-P 全组、S38 真实浮条、N1、W7-a、W9-a）只服务于 E2b / E3 的白名单判定，改在**对应阶段开工前、于前一阶段代码上**录制基线：前一阶段已证明除白名单外轨迹不变，故该基线即该阶段的“改动前”状态。
- **B-H 降级**：Host 生命周期（`Initialize/Shutdown`、mailbox `Start/Stop` 顺序）不在 E1–E3 改动范围（design §4：Host RAII 不动）；Run 异常出口改由 Tier A 的 X9（已有调试致命注入）录制“无 B21”；Host 的 `SetHapticPreferences`/`PublishHapticClick` 与 Tier A 的桥接钩子 / C1 发布调用同一组邮箱与 DC 方法。Host 侧接线由代码审查覆盖，G0-8 / G0-10 / G0-11 暂不实施，待 E2b 需要 B-W 时一并加入。
- **C09 / N4 / Z3 的屏障**：泵回调内、M13 `Take` 之后、空闲分支两处用录制器的分支屏障停住绘制线程，由测试线程（窗口所属线程）发送 Pointer 消息或发布 Click 后放行。跨线程从绘制线程 `SendMessage` 的 `WM_POINTER*` 未进入 Observe（实测范围代际不变），故不用该方式。
- **setup 步**：自由运行轮数不定，只记录后端命令（B1）。**exit 步**：在步进锁下放行一轮退出，记录 B21。
- **S32**：隐藏夹具无显示标尺时掌触门槛为 0；脚本先经 `SetSpeedEraserDisplayScale` 设定 DIP 估算标尺（门槛 100×100 DIP），属测试前置，不改生产代码。
- 场景 ID 与文件：`InkeysHeadlessTests/data/haptic-trace/<ID>.txt`；注释行以 `;` 开头。

### 9.10 E0 阶段审核 r1 的处理（`codex-e0-stage-review-r1.md`）

| 审核项 | 处理 |
| --- | --- |
| 阻塞 1 等待协议 | 新增紧邻无限 `WaitDequeue` 的标记（`IdleWait a=5`）与活动接触期限等待标记（a=4）；`GrantUntilWaiting` 以 a=5 握手（此后发布的输入必在该次等待返回后立即处理）；`Settle` 先观察 30 ms 判断线程是否自行回到停点，仍在等待才发中性唤醒，并以停点计数确认回到新的循环顶部，中性区间有任何轨迹行即失败；`GrantUntilBarrier` 遇到非屏障等待时中性唤醒后继续 |
| 阻塞 2 G0 | 重写为“剥离后逐字比对”（`scripts/g0_check.py` v2）：DC 逐行剥离严格格式的标记并按固定次数逆向替换；其余生产文件的接缝块逐字冻结在 `scripts/g0_seams.json`；枚举全部已改 / 未跟踪文件，清单外即失败，git 失败即失败；`--self-test` 7 个反例（Park 行追加语句、标记自增、去掉 null 守卫、新增后端调用、改条件、替身提前返回、清单外文件）全部被拒绝 |
| 阻塞 3 结果证据 | 新增 `PointerEndResult`（M5 块首与 else 两处显式结果；掌触 M18 处为单语句 if，只能加 else 标记，“真”由紧随 Stop 前无 0 标记表示）、`ClickPass`（门禁由显式通过标记判定，不再由是否出现 B16 推断）；每步输出 `b6` / 空 `TakeLeave` / 空 Click Take 次数；B13 位置的 Detach 标为 B14 |
| 重要：失败路径 | `Stop` 先撤所有屏障；只放行一轮退出并断言 B21（X9 断言异常且无 B21）；绘制线程卡死直接结束自检进程；场景返回 false、未知 `ONLY`、写基线失败均判失败；Stop 的断言错误计入场景结果 |
| 重要：setup / exit | setup 不再过滤，断言只有 B1；Laser 场景改为经桥接切换工具 |
| 重要：后端模型 | 录制后端只决定 DC 分支输入（返回值），不再承诺“实际发送次数”层：DC 行为的判据是命令序列与返回值；真实后端语义（同波形短路、失败缓存）由既有 `draw3_haptic_backend.inl` 覆盖。§2.4 中“实际发送次数”一句作废 |
| 基线逐行 | S14 改为确认 `skip pump` 后再推进时钟；X6/X7 在注入轮 `continue` 截止（k=0）、下一轮另起一步；N4 的 Leave 单独一步；S32 以掌触后旧笔退休为回执；S30b 加一步证明 p2 绑定保留；新增 W5c（首项发送失败且第二项待发） |
| 覆盖缺口（E1 前） | 新增：S33（Tier A-W 隐藏 Opaque 白板：`seal force=1` → `skip rebuild` → `skip suspended`×2，挂起期间 Click 不被服务）、X5（设备恢复成功同轮服务）、C6（真实无限等待中到达的 Down）、Z3cBefore / Z3cAfter（控制唤醒 ACK 前后发布）、N5（调试探针）、N2（RTS 模式查询到取消）、S35b 完整序列、X9 断言 |
| 覆盖缺口（推迟） | P1–P3、S27 原生变体：E1 前以代码审查确认它们只经过已录的 DC 调用点（Pointer 后端接触最终同样经协调器 `PublishDown/Up/Cancelled` 进入 DC；差异全在 WC），并在 **E2a 开工前**用 E1 代码补录；S7f、W3-a（真实泵保存期间发布）在 **E2a 开工前**补录；S16、S38、N1、W7-a 在 E2b 前，W9-a 在 E3 前；S34b 降级为路由分支审查；N2 的换绑 / 解绑为 WC 路径（E1–E3 不改）降级为代码审查 |
| 轨迹记号 | `sN` 表示事件发生时本步已开始的触觉段数（段内或其后、下一段之前），`s0` 为本步第一段之前；`sections=` 行同时冻结 b6 与空取次数 |

### 9.11 X8 / C6 降级（实测）

以紧邻 `WaitDequeue` 的 a=5 标记握手后，8 轮比对中 C6 多次在 10 轮内到不了无限等待（笔悬停样本使光标层持续取帧），X8 在 300 ms 观察窗内数次被环境唤醒（ULW 读回 / 光标刷新等）。“线程正阻塞于无限等待”在本机无法确定性复现，二者降级为代码审查，其要证明的性质由确定性场景覆盖：

- 空闲时无周期服务（B8 只在下一次任意唤醒时执行）：S15、W6a/W6b（只推进时钟不放行即无触觉段，显式唤醒后才 B8）＋ `DC:34633-34646` 普通空闲等待无超时（代码审查）。
- 输入在空闲分支边界到达：Z3a（代际捕获后、二次出队前）、Z3b（等待调用前）、Z3cBefore / Z3cAfter（控制唤醒 ACK 前后），均以分支屏障固定交错。
- Down 在空闲等待内出队与在下一轮出队，只改变 Begin 相对段的编号，不改变“Begin 先于下一段 Take”的顺序（S02 已冻结后者）。

a=5 标记保留在 DC 中（null 守卫的纯新增行），供 E2a 等待契约用例使用。

### 9.12 E0 阶段审核 r2 的处理（`codex-e0-stage-review-r2.md`）

| 审核项 | 处理 |
| --- | --- |
| 等待协议 | `Settle` 改为循环直至确认停在新的循环顶部：Running 时继续等，Waiting 时先观察 30 ms 是否自行离开，仍在等待才中性唤醒并以停点计数确认；只有 Parked / Exited 才返回成功 |
| G0 位置绑定 | 冻结方式改为全部生产文件（含 DC）按带前后各 3 行上下文的 diff 块逐字冻结（`g0_seams.json`，46 块），冻结前先用规则检查审定 DC 接缝；新增反例：无花括号 if 与语句之间插标记、挪动 else 标记、标记读其他值、挪动接缝块——11 个反例全部被拒绝；`IdtMain.cpp` 的自检入口列入 §7 白名单 |
| M18 结果 | 掌触处“真”只由紧随的 `B20 Stop` 确认；任何其他事件或步骤收尾先到即记为未配对（打印 `-> ?`）并使场景失败 |
| X5 | DC 设备恢复块入口新增标记（打印 `skip recovering`），场景断言恢复发生且 Click 在其后同轮服务 |
| N5 | DC 调试探针分支新增路由标记 `debug-probe`，作为直接回执；加载拒绝（白板 / PPT 加载未决）桌面夹具不可达，已有 `load-rejected` 路由标记，降级为代码审查 |
| X9 | 绘制线程记录异常消息，断言为注入的 `Draw3 debug fatal injected from settings`；B21 检查起点改为故障步开始处 |
| S34c | Selection 消费的直接证据：Down 后 `HasQuarantinedContacts()` 为真（`DiscardUntilTerminal`），Up 后为假 |
| S33 恢复 | 目标替换后的恢复需要 Host 环境事务（白板重建回调 → 新目标 → 退出挂起），并入 B-W，在 **E2a 开工前**补录；E0 冻结强制 seal、重建跳过与持续挂起（W3 的改动前状态） |
| `skip recovery`（`DC:33529` 附近 `if (graphicsRecoveryPending_) continue;`） | 静态降级：该 `continue` 位于触觉段（`DC:33860` 起）之前；真实 resize 失败无确定性注入入口 |

### 9.13 G0 收口（Codex E0 审核 r3–r6）

- r3：重新 `--freeze` 可洗白“无花括号 if 与语句之间插标记” → 规则层新增“接缝行不得成为无花括号控制语句的受控体”，`--freeze` 遇规则错误拒绝写清单；已审定清单以 SHA-256 固定在脚本内（`APPROVED_SEAMS_SHA256`）。
- r4：`Draw3.HiddenWindowTest.cpp`（编入产品）未受约束 → `HiddenWindowTest.cpp/.h` 并入冻结清单；新增的 `Draw3.HapticTraceTests.inl` 整文件以 SHA-256 固定；`.inl` 的命名空间级对象改为仅常量初始化（指针表改为函数内静态）。
- r5：只枚举 `Inkeys/`，漏掉产品直接编译的目录外源（如 `inkStrokeModelerTest/draw3/uink_model.cpp`）→ 改为枚举整个仓库的已改与未跟踪文件，只放行 `.trellis/` 与 `InkeysHeadlessTests/data/haptic-trace/`。
- r6：被 git 忽略的构建输入（`VcpkgInstalled/` 下的第三方头文件等）不在清单内 → **不采纳**。裁定理由：G0 证明的是“本仓库受版本控制的源码只含批准的接缝”；被忽略的依赖目录与构建输出由包管理器 / 构建生成，属于环境，不属于本次改动集，任何仓库级门禁都无法也不应为其完整性作证。依赖版本由既有 vcpkg 清单管理，本任务未改动。
- 现状：`g0_check.py` PASS；`--self-test` 14 个反例 + 规则层检查全部被拒绝。
