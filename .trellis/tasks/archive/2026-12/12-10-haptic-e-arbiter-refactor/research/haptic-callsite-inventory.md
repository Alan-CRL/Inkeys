# Research: 触觉调用点全量清单（单一绘制线程仲裁器重构的静态核对基线）

- **Query**: 为“绘制线程单一触觉仲裁器”重构建立可静态排除回归的完整清单：后端命令表、状态变量、绘制循环顺序、行为场景矩阵、现有测试覆盖、笔悬停位置来源
- **Scope**: internal（只读；HEAD `ed2c8292`，工作区 `refactoring/draw`）
- **Date**: 2026-12-10
- 缩写：`DC` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp`，`WC` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp`，`HR` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticRequest.h`，`HF` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.HapticFeedback.cpp`，`HO` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp`，`ENV` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.Environments.cppm`
- 标注“推测”的内容未经运行或实机证实。

---

## 0. 后端原语语义（判断“对笔的实际效果”的依据）

`PenHapticFeedbackImpl`（`HF:326-862`），全部只在绘制线程调用：

| 原语 | 位置 | 语义 |
|---|---|---|
| `Initialize()` | `HF:368` | 只执行一次；加载 combase，取 `PenDevice` factory。生产 `allowInputManagerFallback=false`，因此不取 `InputHapticsManager` |
| `Shutdown()` | `HF:409` | 依次执行 `StopFeedback()`、释放 controller/factory、`api.Shutdown()`（`RoUninitialize`）；析构函数也会调用（`HF:875`） |
| `SetEnabled(b)` | `HF:890` | 写 `enabled`；为 false 时调用 `DetachPointer()` |
| `AttachPointerId(p)` | `HF:451` | `!enabled` 或 `p==0` 时返回 false。**同 p 且已有 controller 时直接返回 true，不调用 COM，也不 Stop**。p 曾经失败过则不再查询（`lastAttachAttemptPointerId`）。换 p 时先 `StopFeedback` 再 reset，然后 `GetFromPointerId`，`CachePointerController` 内也会先 `StopFeedback`（`HF:660`） |
| `DetachPointer()` | `HF:492` | `StopFeedback()`，释放 controller，清空 `attachedPointerId`/`lastAttachAttemptPointerId` 和能力位，**物理上停止并解绑** |
| `TickContinuous(W, intensity=-1)` | `HF:520` | `continuousFeedbackStarted && activeContinuousWaveform==W` 时为 no-op（不重发）。其他情况下，若已启动先 `StopFeedback`，再发送。生产调用都没有传 intensity，`HasExplicitIntensity(-1)` 为 false，所以走 `SendHapticFeedback(feedback)`，**即系统默认强度**（`HF:745-748`）。可选波形不存在时回退到 `InkContinuous`（`HF:314`，`FindFeedback` `HF:712`） |
| `PlayDiscrete(Click, 0.5)` | `HF:501`、`HF:757` | 有强度能力时用 `SendHapticFeedbackWithIntensity`；否则依次尝试 PlayCount(1)、Duration(22ms ticks)，都没有则用 `SendHapticFeedback`（系统默认）。**不修改 `continuousFeedbackStarted`**，所以 Click 之前若有连续波形且未 Stop，状态仍记为已启动 |
| `StopFeedback()` | `HF:545` | 清空 `continuousFeedbackStarted` 等状态；有 controller 时调用 `pointerController->StopFeedback()`（物理停止当前任意波形，包括 Click） |
| `LogDiagnosticsSnapshot()` | `HF:435` | 只在诊断开启且代际变化时打印，对笔没有效果 |

波形映射：`HapticToolForDrawingTool`（`DC:8074`）的结果为 Highlighter→`ChiselMarkerContinuous 0x100E`，Eraser→`EraserContinuous 0x1010`，其他工具（Pen/HardPen/Shape/Laser）→`InkContinuous 0x100B`（`HF:301`）。`HapticFeedbackForRuntime`（`DC:8087`）在 `runtime.invertedCursor` 为真时固定返回 Ink。悬停预设的 `pointer.eraserHint`（Pointer 报告的倒转/橡皮标志）为真时也固定返回 Ink（`DC:33867`、`DC:33909`）。

> 关于悬停期间是否真的在震：`TickContinuous` 在 Enter 时即发出连续波形，但笔在空中是否振动由固件决定。codex-fixplan-review A.1 写明“悬停时笔是否已震须实测”。推测：Surface 笔只在笔尖接触时播放连续波形，所以实测表现是“点到控件时强震”（realdevice-issues 问题 2）。

---

## 1. 后端命令表

### 1.1 `DrawingController.cpp`：直接调用后端（`haptics_->`），共 21 处

线程：除特别注明外均为**绘制线程**（`DrawingController` 在 `HO:4441` 的绘制线程 lambda 内构造，`Run()` 也在该线程执行）。

| # | file:line | 所在函数/lambda | 触发条件（守卫表达式原文） | 命令 → 对笔的效果 | 逻辑 owner |
|---|---|---|---|---|---|
| B1 | `DC:23326` | `DrawingController::DrawingController` 构造 | `if (haptics_)` | `SetEnabled(configuration_.hapticFeedbackEnabled)`：默认 true（`Draw3.InkPrediction.cppm:264`），为 false 时 Detach | 生命周期 |
| B2 | `DC:26301` | `initializeStroke`（`DC:26249`） | `deviceType == InputDeviceType::Pen && haptics_`，且 `!window_.BeginHapticContact(...)`（`!matched`） | `DetachPointer()` → **停止并解绑**（会打断正在播放的悬停预设或 Click） | 画布接触 |
| B3 | `DC:27433` | `consumeLatestSnapshot`（`DC:27348`）终态段 | `terminal && runtime.metricDeviceType == InputDeviceType::Pen && haptics_`，且 `window_.EndHapticContact(cid, gen, phase==Cancelled, tcid)` 为真 | `StopFeedback()` → 停止（保留绑定） | 画布接触 |
| B4 | `DC:27434` | 同上 | B3 条件，且 `snapshot.phase == ContactPhase::Cancelled` | `DetachPointer()` → 停止并解绑 | 画布接触 |
| B5 | `DC:27779` | `sealPresentationContacts`（`DC:27742`） | `(force \|\| input_.AdmissionRevision() != observedAdmissionRevision)` 且 **不满足** `!input_.AdmissionBlocked() && active.empty() && gestureContacts.empty() && debugProbeContacts.empty()`（`DC:27749` 提前 return），且 `if (haptics_)` | 先 `window_.ResetHapticPointer()` 再 `DetachPointer()` → **无条件停止并解绑，Click 一并被截断**（realdevice 问题 1-A） | 生命周期/准入（实际上也截断了 UI Click） |
| B6 | `DC:33834` | Run 循环触觉段 | `if (haptics_)` | `LogDiagnosticsSnapshot()`，无效果 | 诊断 |
| B7 | `DC:33844` | 触觉段 | `!drawingHapticsEnabled_ && previousDrawingHapticsEnabled && hapticCanvasBound` | `StopFeedback()` → 停止，保留绑定 | 设置开关（绘制） |
| B8 | `DC:33854` | 触觉段 | `Haptics::CanvasBindingInvalid(hapticCanvasBound, leave, continuousAllowed, hapticCanvasRevision == canvasRevision) \|\| (hapticUiSource && !(sourceCurrent = hapticUiSource->Current(context, GetTickCount64())))` | `DetachPointer()` → 停止并解绑。**两个 owner 共用此处**：画布绑定失效，以及 Click 过期、取消或代际变化（250ms/5000ms，`HR:37`） | 画布悬停/接触 + UI Click 收尾 |
| B9 | `DC:33864` | 触觉段，`ConsumeHapticPointer` 分支 | `window_.ConsumeHapticPointer(pointer)` 且 `!(hapticCanvasBound && Haptics::SameCanvasBinding(hapticCanvasPointer, pointer))` | `DetachPointer()` → 停止并解绑。新范围请求会截断正在播放的 Click（realdevice 问题 2“其他截断”） | 画布悬停 |
| B10 | `DC:33881` | 同上 | `!candidate && reuseBinding` | `DetachPointer()` | 画布悬停/接触 |
| B11 | `DC:33882` | 同上 | `candidate && (reuseBinding \|\| haptics_->AttachPointerId(pointer.pointerId))`，其中 `candidate = continuousAllowed && pointer.cursorId && identityMatches && pointer.revision == window_.HapticPointerRevision()` | `AttachPointerId(pointer.pointerId)`（只在 `!reuseBinding` 时调用）→ 绑定 | 画布悬停 |
| B12 | `DC:33887` | 同上 | B11 成立且 `canvasHapticsAvailable()` | `TickContinuous(feedback)`：**系统强度，启动连续波形**。`active` 中没有笔划时 `feedback` = `eraserHint ? Ink : 工具波形`；有可核对的活动笔划时取最后一个 runtime 的波形（`DC:33876`）。**在 Enter 时立即发送（悬停预设），控件上的接触也会走到这里**（问题 2 根因） | 画布悬停预设 |
| B13 | `DC:33898` | 触觉段，活动笔划循环 | `canvasHapticsAvailable()`，遍历 `active` 中 Pen、未 ended、非 awaitingReconnect 的 runtime；`runtime->hapticEligible && source.cursorId == hapticCanvasPointer.cursorId && recognition ∉ {Unknown, Conflict}` | `TickContinuous(HapticFeedbackForRuntime(*runtime))`，系统强度，同波形时为 no-op | 画布接触笔划 |
| B14 | `DC:33901` | 同上 | 同一循环的 else 分支（身份不符或不可用） | `window_.ResetHapticPointer()` + `DetachPointer()` | 画布接触笔划 |
| B15 | `DC:33909` | 触觉段，工具/开关重设 | `canvasHapticsAvailable() && (drawingReenabled \|\| hapticPresetTool != window_.ActiveTool()) && hapticPenContacts() == 0` | `TickContinuous(hapticCanvasPointer.eraserHint ? Ink : 新工具波形)`：**系统强度，重新启动悬停预设**，波形变化时先 Stop 再发送。已绑定时（包括笔在控件上方、或 Up 后仍在范围内）换工具即触发（问题 2，`:33906`） | 画布悬停预设 |
| B16 | `DC:33927` | 触觉段，Click 消费循环 | `hapticClicks_` 存在，`Take` 返回非空，且 **不满足** `!active.empty() \|\| canvasPan.HasContacts() \|\| input_.HasQuarantinedContacts()` | `DetachPointer()` → 停止并解绑（会截断画布预设或上一个 Click） | UI Click |
| B17 | `DC:33930` | 同上 | 紧接 B16 | `AttachPointerId(click->pointerId)` → 绑定 | UI Click |
| B18 | `DC:33932` | 同上 | `attached && click->Current(ButtonContext(hapticClicks_->Run()), GetTickCount64())` | `PlayDiscrete(Click, kButtonHapticIntensity=0.5)` → 播放 Click | UI Click |
| B19 | `DC:33935` | 同上 | `!sent` | `DetachPointer()` | UI Click |
| B20 | `DC:34699` | `finishInterrupted`（`DC:34683`，手掌打断收尾） | `runtime.metricDeviceType == InputDeviceType::Pen && haptics_ && window_.EndHapticContact(cid, gen, false, tcid)` | `StopFeedback()`（不解绑，不清 `hapticUiSource`） | 画布接触 |
| B21 | `DC:37002` | `Run()` 正常退出尾部 | `if (haptics_)` | `StopFeedback()` | 生命周期 |

补充：
- `Run` 的异常出口（`DC:36958-36991`）**没有**触觉调用，清理交给 Host 的 `haptics.Shutdown()`（`HO:4557`，内部会先 `StopFeedback`）。
- `initializeStroke` 中的 `hapticUiSource.reset()`（`DC:26302`）**无条件**执行，但 matched 时不 Detach：Click 归属标记被丢掉，正在播放的 Click 不会立即停止。随后 `ConsumeHapticPointer` 分支因 `hapticCanvasBound==false`（Click 消费时已置 false），会走 B9 Detach。
- `consumeLatestSnapshot` 中的 `hapticUiSource.reset()`（`DC:27435`）位于 `if (EndHapticContact(...))` 块内（缩进有误导性，以花括号为准）。

### 1.2 `DrawingController.cpp`：非后端但属于触觉状态/邮箱的调用

| # | file:line | 所在函数 | 条件 | 动作 | owner |
|---|---|---|---|---|---|
| M1 | `DC:24044-24053` | `publishDrawThreadClick` lambda（Run 局部） | 被白板翻页/形状浮条的接收者调用；`hapticClicks_` 非空 | `hapticClicks_->Publish(click, ButtonContext(hapticClicks_->Run()), GetTickCount64(), &rejection)`；接受后 `input_.PublishControlWake()`，拒绝时写 `host_click` 日志 | UI Click（绘制线程上激活） |
| M2 | `DC:24847-24851` | `hapticPenContacts` lambda | — | 统计 `active` 中 `metricDeviceType==Pen && !ended && !awaitingReconnect` 的数量（**不含**控件认领的接触） | 读 |
| M3 | `DC:24852-24858` | `canvasHapticsAvailable` lambda | — | `drawingHapticsEnabled_ && hapticCanvasBound && hapticCanvasRevision == window_.HapticPointerRevision() && hapticPenContacts() <= 1 && ContinuousAllowed(SelectionMode, HapticSurfaceVisible, ActiveTool==Laser, AdmissionBlocked, HasQuarantinedContacts, **window_.TouchPanActive()**, **window_.PenContactSuppressedForTouchPan()**)`。注意：与触觉段的 `continuousAllowed`（`DC:33837`）相比，pan 用的是 `canvasPan.TouchPanHeld()` 而不是 `window_.TouchPanActive()`，抑制项多了 `suppressPenUntilRelease`，**两个门禁表达式不同** | 读 |
| M4 | `DC:26297-26300` | `initializeStroke` | `deviceType == Pen && haptics_` | `window_.BeginHapticContact(down.source.cursorId, cid, generation, trusted, hapticPenContacts() != 0, &reason, tcid, down.source.generation)`，其中 `trusted = cursorId && recognition ∉ {Unknown, Conflict}`；随后写 `canvas_identity` 日志 | 画布接触 |
| M5 | `DC:27430` | `consumeLatestSnapshot` | 见 B3 | `window_.EndHapticContact(...)` | 画布接触 |
| M6 | `DC:27778` | `sealPresentationContacts` | 见 B5 | `window_.ResetHapticPointer()` | 生命周期 |
| M7 | `DC:27883-27897` | `processCommand`（Down，`DC:27835`） | `(controlsInputRegistered \|\| shapeLayer) && hapticClicks_ && record->DeviceType() == InputDeviceType::Pen` | `Haptics::RoutedButtonClick(window_.ButtonPens(), true, cursorId, recognition==PointerCursor, cid, window_.PointerBackendSelected(), ButtonContext(hapticClicks_->Run()), now, &reason)` 生成凭据，再由 `RouteDown(..., std::move(buttonClick))` 交出；只有 Claimed 才记 `whiteboard_button_source` 日志 | UI Click 凭据 |
| M8 | `DC:30410-30412` | `stageShapeEditor` | 新建 `shapeLayer` 时 | `shapeLayer->SetHapticClickPublisher(→ publishDrawThreadClick(click,"shape_editor"))` | UI Click |
| M9 | `DC:32934-32936` | Run 循环顶部白板控件注册 | 注册代际变化且 `registration` 非零 | `controlsHost->SetHapticClickPublisher(→ publishDrawThreadClick(click,"whiteboard_page"))` | UI Click |
| M10 | `DC:33835` | 触觉段 | — | `context = ButtonContext(hapticClicks_ ? hapticClicks_->Run() : 0)` | 读 |
| M11 | `DC:33836`、`DC:33879`、`DC:24854` | 触觉段/lambda | — | `window_.HapticPointerRevision()`（读 `CanvasPointerMailbox::revision_`） | 读 |
| M12 | `DC:33846` | 触觉段 | — | `window_.ConsumeHapticPointerLeave()` → `TakeLeave()`（读后清 `leave_`） | 画布 |
| M13 | `DC:33859` | 触觉段 | — | `window_.ConsumeHapticPointer(pointer)` → `Take()`（取 `pending_` 并清空；成功时同时清 `leave_`，`HR:143`） | 画布 |
| M14 | `DC:33901` | 触觉段 | 见 B14 | `window_.ResetHapticPointer()` | 画布接触 |
| M15 | `DC:33913` | 触觉段 | `!continuousAllowed` | `window_.ResetHapticPointer()`，**门禁关闭期间每一轮都调用**；有范围时 `ClearRange` 会令代际 +1 并置 `leave_`，没有范围时不改变代际（`HR:83`） | 画布门禁 |
| M16 | `DC:33919` | 触觉段 Click 循环 | `hapticClicks_` | `hapticClicks_->Take(context, now, diag)`：**按槽位数组顺序**取第一个仍有效的 Click，途经的过期项一并移除（`HR:334`）；被门禁拒绝的 Click 在 `DC:33926` 直接 `continue`，**永久丢弃** | UI Click |
| M17 | `DC:33931` | 同上 | — | `click->Current(ButtonContext(hapticClicks_->Run()), now)` | UI Click |
| M18 | `DC:34698` | `finishInterrupted` | 见 B20 | `window_.EndHapticContact(cid, gen, false, tcid)` | 画布接触 |
| M19 | `DC:26923-26924` | `initializeStroke` 建笔 | — | `runtime->hapticEligible = deviceType == Pen && tool != DrawingTool::Laser` | 画布接触 |
| M20 | `DC:32810` | `retireEndedContacts` | runtime 退休 | `runtime->hapticEligible = false` | 画布接触 |

`publishDrawThreadClick` 的调用方（绘制线程，在路由交付期间以 `ActivationFeedbackScope` 绑定）：
- 白板翻页：`Draw3.WhiteboardControlsHost.cpp:226-227`（`Deliver` → `PageFeedback{&press->down.click, &publishClick}` → `PageActivated`）
- 形状编辑浮条：`Draw3.ShapeEditorLayer.inl:136-137`（`Deliver` → `ClickFeedback{&event.click, &publishClick_}` → `ClickActivated`）

这两处 `Deliver` 由 `TargetInputRouter::Drain`（`DC:27957`、`DC:27962`，在 `processCommandAndReconcile` 内）或 `RouteDown` 触发。

### 1.3 Host / Product / Settings / UI 侧

| file:line | 函数 | 线程 | 动作 | 效果/归属 |
|---|---|---|---|---|
| `HO:1238` | `Host::Impl` 成员 | — | `Haptics::ClickMailbox hapticClicks;` | — |
| `HO:1377` | `Host::Impl` 成员 | — | `std::atomic_bool drawingHapticsEnabled = true;` | — |
| `HO:4257` | `Host::Impl::Start`（`HO:4132`），启动 drawingThread 之前 | 调用 Start 的线程 | `hapticClicks.Start()`：清队列、`running_=true`、`run_ = enabled_ ? ++serial_ : 0` | 生命周期（按钮代际） |
| `HO:4262-4264` | `runDrawing` lambda | 绘制线程 | `PenHapticFeedback haptics(false); haptics.Initialize();` 写 `host backend_initialized` 日志 | 生命周期 |
| `HO:4441-4443` | 同上 | 绘制线程 | `make_unique<DrawingController>(..., &haptics, &hapticClicks, ...)` 注入 | 生命周期 |
| `HO:4556-4557` | 同上（Run 返回后） | 绘制线程 | `hapticClicks.Stop(); haptics.Shutdown();` | 生命周期：停止并释放 COM |
| `HO:4851` | `Host::Impl::Stop()` | 调用 Stop 的线程 | `hapticClicks.Stop()`：`run_=0`、清队列并把已排队凭据 `valid=false` | 生命周期 |
| `HO:3689` | `PumpBridgeState`（经 `ConsumeBridge` `HO:4067`，作为 `observer_.controlWake` 回调在 `observeControlWake` `DC:27832` 中执行） | 绘制线程 | `drawing->SetDrawingHapticsEnabled(drawingHapticsEnabled.load())` → 写 `drawingHapticsEnabled_`（`Draw3.DrawingController.cppm:259`、`:354`） | 设置开关（绘制） |
| `HO:5728-5731` | `Host::HapticContext` | 任意 | `ButtonContext(Running() ? hapticClicks.Run() : 0)` | 读 |
| `HO:5732-5738` | `Host::SetHapticPreferences` | 设置/启动线程 | 写 atomic 绘制开关，`hapticClicks.SetEnabled(buttons)`（变化时清队列、凭据失效、`run_` 换代或置 0），`PublishControlWake()` | 设置开关 |
| `HO:5739-5748` | `Host::PublishHapticClick` | 调用者线程（Bar worker/PPT worker） | `hapticClicks.Publish(...)`，接受后 `PublishControlWake()` | UI Click 入队 |
| `Draw3.Product.cpp:226` | `ProductHapticContext` | Bar/PPT WndProc（Down 时） | 持 `productCallMutex` 读 `Host::HapticContext` | 读 |
| `Draw3.Product.cpp:233-252` | `PublishProductHapticClick` | Bar worker / PPT worker | 持 `productCallMutex` 调 `PublishHapticClick`，锁外写 `host_click`/`product` 日志 | UI Click 入队 |
| `Inkeys/IdtMain.cpp:3650-3651` | 启动配置应用 | 启动线程 | `SetHapticPreferences(config.Drawing.Haptics.Drawing, config.Drawing.Haptics.Buttons)` | 设置 |
| `Inkeys/Inkeys/UI/Setting/Setting.cpp:4796-4808` | 设置页“绘制/按钮震动” | 设置 UI 线程 | `SetHapticPreferences(...)` + `QueueConfigWrite()` | 设置 |
| `Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:947-960` | `BarActivated`（桌面主栏、属性面板、白板主栏 routed owner） | Bar 交互 worker | 同接触校验后 `BarHaptics::Activate(session, now)` + `PublishProductHapticClick(session)`，写 `bar_click` 日志 | UI Click |
| `Inkeys/Inkeys/UI/PageControl/PageControl.cpp:2981-2989` | `PageActivated`（PPT 翻页） | 共享 worker | `PageHaptics::Activate` + `PublishProductHapticClick`，写 `page_click` 日志 | UI Click |
| `Inkeys/Inkeys/UI/Bar/Bar.Haptics.Pointer.cpp:33-80` | `ObservePenHapticPointer` | 主栏/PPT 窗口 WndProc | `WM_DESTROY/WM_CANCELMODE/隐藏/Leave/CaptureChanged` → `tokens.Invalidate(...)`（只有普通 Leave 保留已完成/已激活的凭据），以及 Pointer 观察 | UI Click 凭据失效（问题 1-B 的路径） |
| `ENV:841` | `TargetInputRouter::Cancel` | 绘制线程 | `owner.event.click->valid.store(false)` | UI Click 凭据失效 |
| `ENV:849-850` | `TargetInputRouter::Deliver` | 绘制线程 | Up 时 `click->upAt.store(now)` | 诊断与匹配 |
| `ENV:1037` | `TargetInputRouter::RouteDown` | 绘制线程 | `event.click = std::move(click)`，只交给认领本接触的提供者 | UI Click 凭据 |

### 1.4 `WindowController`：`CanvasPointerMailbox hapticPointers_`（`Draw3.WindowControl.cppm:448`）

| 操作 | file:line | 函数/消息 | 线程 | 条件 |
|---|---|---|---|---|
| `Observe(pointerId, eraserHint, start, inContact, cursorId)` | `WC:3764-3768` | `HandleWindowMessage`：`WM_POINTERENTER/UPDATE/DOWN/UP` 分支 | 画布窗口 WndProc | `message != WM_POINTERUP && pointerId && details.typeKnown && details.type == PT_PEN && details.penInfoKnown && !details.cancelled && !touchPanActive_ && !pointerPenContactSuppressed_`；`start = (message == WM_POINTERENTER \|\| message == WM_POINTERDOWN)`。返回 true 或代际变化时调用 `RequestControlWake()`。**没有命中测试：笔在白板控件或形状浮条上方时同样会登记**（问题 2） |
| `Reset()`（`RequestHapticPointerLeave` `WC:3177` → `ResetHapticPointer` `cppm:305`） | `WC:1000` | `BindExternalWindow`（附着/换绑） | 调用者 | 无条件 |
| | `WC:1052` | `DetachExternal` | 调用者 | 无条件 |
| | `WC:1545` | `FinishPointerContact`（Pointer 后端笔取消） | WndProc | `cancelled && pointerPenRangeId_ == contact.pointerId` |
| | `WC:2349` | `SetTouchPanActive(true)` | 调用者（推测为绘制线程/输入线程） | 状态由 false 变为 true |
| | `WC:2375` | `SuppressPenContactForTouchPan` | 调用者 | 无条件 |
| | `WC:2478` | `ApplyNavigationPenDecision` | 调用者 | `changed && !accepted` |
| | `WC:2564` | `SetPenContactSuppressedForTouchPan` | 调用者 | 变为 suppressed |
| | `WC:2674` | `PublishPenCursorSampleImpl` | 发布者线程（WndProc/RTS/Pointer） | `suppressionChanged`（非 RTS 样本被判为 Pan 抑制） |
| | `WC:3250` | 鼠标 owner Stop（`kMouseInputStop`） | WndProc | `pointerInputSelected_` |
| | `WC:3417` | `WM_DESTROY`（Pointer 输入清理） | WndProc | 无条件 |
| | `WC:3525` | `WM_POINTERCAPTURECHANGED` / `WM_CANCELMODE` | WndProc | 无条件，并调用 `RequestControlWake()` |
| | `WC:3597` | `WM_POINTERLEAVE` | WndProc | `penPointer`，并调用 `RequestControlWake()` |
| | `WC:3750` | `WM_POINTER*`（RTS 模式） | WndProc | `!pointerInputSelected_ && penPointer && details.cancelled` |
| | `WC:3924` | `WM_SHOWWINDOW` | WndProc | `!wParam`（隐藏） |
| | `WC:3940` | `WM_WINDOWPOSCHANGED` | WndProc | `flags & SWP_HIDEWINDOW` |
| | `DC:27778`、`DC:33901`、`DC:33913` | 见 M6/M14/M15 | 绘制线程 | — |
| `Begin(...)` | `cppm:306` ← `DC:26297` | | 绘制线程 | M4 |
| `End(...)` | `cppm:308` ← `DC:27430`、`DC:34698` | | 绘制线程 | B3/B20 |
| `Take` | `WC:3167` ← `DC:33859` | | 绘制线程 | — |
| `TakeLeave` | `WC:3172` ← `DC:33846` | | 绘制线程 | — |
| `Inspect`（只读，不消费） | `WC:2904`、`WC:3107` | `TraceCursorState` / `ApplyWindowCursor` 诊断键 | WndProc | 诊断 |
| `Revision` | `cppm:304` | | 任意 | — |

`hapticSurfaceVisible_`（`cppm:460`）的写入点：`WC:999`（`BindExternalWindow`，取 `IsWindowVisible`）、`WC:3923`（`WM_SHOWWINDOW`）、`WC:3939`（`WM_WINDOWPOSCHANGED`）；读取点为 `HapticSurfaceVisible()`（`cppm:310`）。

### 1.5 `ButtonPenRange buttonPens_`（`cppm:449`，按钮凭据专用，不受 `ResetHapticPointer` 影响）

| 操作 | file:line | 条件 |
|---|---|---|
| `Remove(pointerId)` | `WC:3191-3195` | `HandleWindowMessage` 入口，先于任何早退：`WM_POINTERCAPTURECHANGED`、`WM_POINTERLEAVE`，以及带取消标志的 Enter/Down/Update/Up，或 Update/Up 不在范围内 |
| `Clear()` | `WC:3196` | `WM_CANCELMODE \|\| WM_DESTROY` |
| `Clear()` | `WC:3210` | 鼠标 owner 消息 start/stop/drain |
| `Clear()` | `WC:1001`、`WC:1053` | `BindExternalWindow` / `DetachExternal` |
| `Remove` / `Observe(pointerId, cursorId)` | `WC:3643-3649` | `details.typeKnown && type == PT_PEN`：查询到取消或离开范围时 Remove；非 Up 时 Observe |
| `Find`（经 `RoutedButtonClick`） | `HR:242`，调用方 `DC:27888` | 见 M7 |
| `PointerBackendSelected()` | `cppm:314`（`pointerStartRequested_`） | M7 读取 |

### 1.6 `ClickMailbox` 全部调用点汇总

`Start`：`HO:4257`。`Stop`：`HO:4556`、`HO:4851`。`SetEnabled`：`HO:5735`。`Publish`：`HO:5745`、`DC:24047`。`Take`：`DC:33919`。`Run`：`HO:5730`、`DC:24047`、`DC:27890`、`DC:33835`、`DC:33931`。

---

## 2. 状态变量

| 变量 | 定义 | 写入（线程） | 读取（线程） | 备注 |
|---|---|---|---|---|
| `hapticCanvasBound` | `DC:23856`（Run 局部） | `DC:26301`、`27434`、`27781`、`33855`、`33864`、`33881`、`33886`（置 true）、`33901`、`33928`（绘制线程） | `24854`（lambda）、`26291`/`27427`（诊断）、`33843`、`33849`、`33853`、`33863` | “后端当前绑定的是画布笔”标记，Click 播放期间为 false |
| `previousDrawingHapticsEnabled` | `DC:23857` | `DC:33845` | `33842`、`33843` | 绘制开关的边沿检测 |
| `hapticCanvasRevision` | `DC:23858` | `DC:33885` | `24854`、`33850`、`33853` | 绑定时的画布范围代际 |
| `hapticCanvasPointer` | `DC:23859` | `DC:33884` | `33863`（SameCanvasBinding）、`33896`（cursorId）、`33909`（eraserHint） | 绑定的 `{pointerId, cursorId, eraserHint, inContact, revision}` |
| `hapticPresetTool` | `DC:23860`（初值 Pen） | `DC:33866`（每次 ConsumeHapticPointer）、`33908` | `33853`（诊断）、`33906` | 换工具时重设预设的依据 |
| `hapticUiSource` | `DC:23861` | reset：`26302`、`27435`、`27782`、`33856`、`33865`、`33929`；赋值：`33934`（`sent` 时） | `33851` | “后端当前播放的是某个 Click”标记，过期后由 B8 Detach |
| `drawingHapticsEnabled_` | `cppm:354`（初值 true，注释“仅绘制 owner 读写”） | `cppm:259` ← `HO:3689`（绘制线程） | `24854`、`33842`、`33843`、`33845`、`23857` | 源头是 `Host::Impl::drawingHapticsEnabled`（atomic，`HO:1377`/`5734`，设置线程写） |
| `haptics_` / `hapticClicks_` | `cppm:355-356` | 构造 `DC:23292` | 各处 | 测试构造均为 nullptr |
| `RuntimeStroke::hapticEligible` | `DC:4288` | `26923`、`32810`（绘制线程） | `33874`、`33896` | Pen 且非 Laser |
| `RuntimeStroke::invertedCursor` / `tool` / `lastInputSnapshot.source` | — | 绘制线程 | `8091`、`33873`、`33895` | 决定波形与身份 |
| `active`（`std::vector<RuntimeStroke*>`） | `DC:24846` | 绘制线程 | M2、M3、`33870`、`33892`、`33926` | 包含 ended 但未 retire 的笔划（`retireEndedContacts` `DC:35936`） |
| `suppressPenUntilRelease` | Run 局部 | 绘制线程 | `33840` | 只进入 `continuousAllowed`，不进入 `canvasHapticsAvailable` |
| `observedAdmissionRevision` | Run 局部 | `DC:27746` | `27745` | seal 边沿 |
| `CanvasPointerMailbox` 内部：`pending_`、`range_`、`activeCursor_`、`contact_/generation_/context_`、`contactValid_`、`sourceGeneration_`、`contactRangeRevision_`、`leave_`（mutex），`revision_`（atomic） | `HR:157-162` | `Observe`/`Reset`：WndProc 与绘制线程；`Begin`/`End`/`Take`/`TakeLeave`：绘制线程 | 同左，`Inspect`：WndProc 诊断 | `ClearRange` 会令代际 +1 并置 `leave_=true` |
| `ButtonPenRange::entries_[8]`、`overflow_`（mutex） | `HR:237-239` | WndProc | 绘制线程（`Find`） | — |
| `ClickMailbox::pending_[8]`、`serial_`、`enabled_`、`running_`（mutex），`run_`（atomic） | `HR:362-367` | `Publish`：Bar/PPT worker 与绘制线程；`Take`：绘制线程；`Start/Stop/SetEnabled`：Host/设置线程 | — | — |
| `ClickSource::{context, pointerId, downAt}`（创建后不变），`upAt`/`activatedAt`/`valid`/`submitted`（atomic） | `HR:27-44` | 生产者线程 / 路由器（绘制线程）/ WndProc 失效 | 绘制线程 `Current` | — |
| `WindowController::hapticSurfaceVisible_`（atomic） | `cppm:460` | WndProc / Bind | 绘制线程 | — |
| `PenHapticFeedbackImpl`：`pointerController`、`attachedPointerId`、`lastAttachAttemptPointerId`、`continuousFeedbackStarted`、`activeContinuousWaveform/Fallback`、`enabled`、能力位 | `HF:326-366` | 只在绘制线程 | 只在绘制线程 | 后端没有跨次保存的强度状态 |

---

## 3. 绘制循环顺序（`DrawingController::Run`，`DC:23853`；主循环 `while(true)` 起于 `DC:32856`）

### 3.1 单次迭代的顺序（只列与触觉相关的段落和所有提前 `continue`/`break`）

1. `DC:32859-32889`：Beat、慢窗口诊断、调试致命注入。
2. `DC:32890-32941`：白板控件注册换代（M9 `SetHapticClickPublisher`）。
3. **`DC:32942-33066` 环境泵分支**：条件 `environmentInProgress() && observer_.environmentPump && !window_.ExitRequested()`。先 `removeControlsInput()` 并销毁 `shapeLayer`，再调用 `observer_.environmentPump(...)`：
   - 返回 true 时，最多出队 1 条：Down 直接 `DiscardUntilTerminal`（不路由、不 Begin），控制唤醒执行 `AcknowledgeControlWake` + `observeControlWake`（因此**会执行 `PumpBridgeState`，可能改写 `drawingHapticsEnabled_`**），否则 `WaitForWake(environmentWait)`，然后 **`continue`（`DC:33063`），跳过触觉段**（问题 1-C）。
   - 返回 false 时，在 `DC:33065` 执行 `sealPresentationContacts()`（B5）后继续往下。
4. **`DC:33067-33090` 挂起白板分支**：`suspendedWhiteboard.primary && SameEnvironmentTarget(...)` 时出队丢弃或等待（最长 250ms），必要时处理 Stop 命令，然后 **`continue`，跳过触觉段**。
5. `DC:33091-33223`：帧准备（选择态、输出目标、样式、指标）。
6. **`DC:33224-33339` 设备恢复**：`graphicsRecoveryPending_` 时进行恢复。白板重建路径会执行 `sealPresentationContacts(true)`（`DC:33263`，**强制** B5），把活动笔划直接提交，再 `retireEndedContacts()` 并 **`continue`（`DC:33288`）**；失败时 `break`（`33301`、`33332`）。
7. `DC:33419-33428`：合成变化失败时 `continue`。
8. `DC:33431-33485`：`ProcessPendingResize`。
9. `DC:33486`：`if (graphicsRecoveryPending_) continue;`；`DC:33487-33491`：`PrepareManualCanvas` 失败时 `continue`。
10. `DC:33494-33531`：**帧延迟等待** `PrepareFrameLatency`（可能阻塞，属于长操作）；熔断时 `continue`（`33529`）。
11. `DC:33532-33553`：ULW `BeginUlwFrame`（可能阻塞 Map）；失败时 `continue`（`33551`）。
12. `DC:33566-33581`：导航进行中时 `drainIngressBatch()`（`33580`）→ `processCommandAndReconcile` → `processCommand`（seal、RouteDown、M7、`initializeStroke`/M4/B2）。
13. `DC:33582`：`sealPresentationContacts()`（B5）。
14. `DC:33583-33831`：导航、可见瓦片恢复与预建（长操作，有预算）。
15. **`DC:33832-33938` 触觉段**，内部顺序固定为：B6 → M10 → `continuousAllowed`（`33837`） → 绘制开关边沿 B7 → `leave = TakeLeave`（M12） → B8 Detach → `ConsumeHapticPointer`（M13）分支 B9/B10/B11/B12 → 活动笔划循环 B13/B14 → 工具/开关重设 B15 → `!continuousAllowed` 时 Reset（M15） → Click 循环 M16/B16/B17/B18/B19。
16. `DC:33939-33943`：`ExitRequested` 时 `break`。
17. `DC:34058` 起：`processCanvasCommands` 等（不含触觉调用）。
18. `DC:34408`：`stageControls` 内调用 `target.inputRouter.Hover(...)`（`DC:34391`，**只用鼠标样本**）；`DC:34412` 调用 `stageShapeEditor`（M8）。
19. **`DC:34415-34603` 空闲分支**，按出现顺序：`34421` 的 ULW 收尾、`34424/34436` 的预算槽、`34447/34451/34472` 的合成维护、`34480/34495/34500` 的概览、`34507-34515` 的驻留回收、`34518-34602` 的空闲等待（激光 Hold 时 `WaitForWake(deadline)` 或 `WaitDequeue` → `processCommandAndReconcile`；普通空闲时 `WaitForWake` 或 **`WaitDequeue(record)` → `processCommandAndReconcile(record)`**）。这些分支全部 `continue`，回到循环开头。因此**空闲时到达的 Down 或控制唤醒，在本轮已经路由并 Begin，下一轮才进入触觉段**。`tryConsumeOneIngress`（`DC:27978`）也会处理一条命令后 `continue`。
20. `DC:34605` 起为帧路径：`DC:34636` 在关闭断笔续接时执行 `drainIngressBatch()` → `DC:34639` seal → **`DC:34641-34645` 对每个 active 执行 `consumeLatestSnapshot`（终态处走 B3/B4）** → 续接淘汰 `completeModelUp` → `DC:34668` 在开启续接时执行 `drainIngressBatch()` → `DC:34670` seal → 掌触 → **`DC:34683-34710` `finishInterrupted`（B20）**。
21. `DC:35936`：`retireEndedContacts()`（M20）。
22. 呈现，进入下一轮。
23. 循环结束后：`DC:36993-37002`，B21。

### 3.2 结论（静态）

- **触觉段每轮最多执行一次**，位于帧准备与瓦片恢复之后、本轮输入消费（第 20 步）之前。活动帧中当轮出队的 Down/Up 要到下一轮才被触觉段处理，即最少滞后一轮。
- **跳过触觉段的分支**：环境泵返回 true（第 3 步）、挂起白板（第 4 步）、白板重建（第 6 步）、合成刷新失败、Resize/恢复后的 `graphicsRecoveryPending_`、`PrepareManualCanvas` 失败、帧延迟熔断、ULW 失败（第 7-11 步），以及循环 `break`。空闲等待分支（第 19 步）位于触觉段之后，不会跳过它，但会在下一轮开头之前阻塞。
- **空闲时没有周期唤醒**：`hapticUiSource` 的过期（B8）和 Click 后的收尾只在下一次任意唤醒时执行（推测：空闲时 Click 发出后，B8 的 Stop 可能远晚于 250ms，也可能紧随某次唤醒执行）。
- **seal（B5）的执行时机**：`processCommand` 处理每条控制唤醒（`27843`）或 Down（`27851`）时、环境泵完成后（`33065`）、白板重建时（`33263` force）、`33582`、`34639`、`34670`。只在准入代际变化时生效，且要求“准入关闭”或存在活动/手势/探测接触。
- **画布接触 Begin（M4/B2）只在 `route == ContactRoute::Canvas`**，且不属于以下情况时执行：Selection 消费（`DC:27918`）、调试探测（`27922`）、准入拒绝（`27852`）、加载拒绝（`27866`）。路由为 Claimed/Rejected 的 Pen Down（白板控件、形状浮条、已撤下控件）**既不 Begin，也不 Detach，不清 `hapticUiSource`，也不停止悬停预设**。
- `initializeStroke` 在 Begin 之后仍有若干不创建 RuntimeStroke 的提前返回：`26312`（Pen 在触摸 Pan 中，只登记手势）、`26450`（RejectStrokeInitialization）、`26809`（续接接管，推测 runtime.handle 会改为新接触）、`26870`（池耗尽）、`26996`（模型重置失败），其余为 Touch 路径。这些路径不会调用 `EndHapticContact`，mailbox 的 `contactValid_` 保持到下一次 Begin/Reset（推测：影响仅限于 End 永远不匹配）。

---

## 4. 行为场景矩阵（表征测试清单）

记号：`Detach` = 后端 `DetachPointer`（Stop 并解绑）；`Attach(p)` 仅在需要时查询 COM；`Tick(W)` 为系统强度的连续波形，同波形时 no-op；`Click` = `PlayDiscrete(Click,0.5)`；`Reset` = 画布 mailbox `Reset`。“保留”表示现有合同或规范要求维持的行为；“**BUG**”表示 realdevice-issues.md 或 codex-fixplan-review.md 已认定的问题；“待定”表示重构需要裁定的行为。

| # | 场景 | 当前推导出的后端命令序列（file:line） | 性质 |
|---|---|---|---|
| S1 | 笔从外部进入画布空白处悬停（无活动笔划，工具为 Pen，门禁全开） | WndProc 执行 `Observe(start)`，排队并唤醒 → 触觉段 M13：`!reuse` → `Detach`（B9，无 controller 时空操作）→ `Attach(p)`（B11）→ `Tick(Ink)`（B12） | 现有“悬停预设”设计；是否保留**待定**（问题 2 根因之一） |
| S2 | 同范围 RTS Down（Enter 先于 Down） | `initializeStroke`：Begin 匹配，`pending_=range_`，`hapticUiSource.reset()` → 下一轮 M13：`reuse` → 无 Detach/Attach → `Tick(runtime W)`（与预设同波形时 no-op）；B13 每轮 `Tick` 为 no-op | 保留 |
| S3 | RTS Up（普通） | `consumeLatestSnapshot`：`End` 返回真 → `Stop`（B3）；范围保留，`bound` 仍为 true，不重新启动预设 | 保留 |
| S4 | 同范围第二笔及后续笔划 | Begin 匹配 → M13 `reuse` → `Tick(W)` 重新发送（Stop 后 `started=false`） | 保留（backend.inl 已覆盖） |
| S5 | 已绑定、悬停时换工具（如 Pen→Highlighter） | B15：`Tick(Chisel)`，即 `Stop` + `Send`，系统强度 | **待定**；笔在控件上方时会触发（**BUG**，问题 2 `:33906`） |
| S6 | 笔划进行中换工具 | B13 继续用 Down 时锁定的 `runtime->tool` 波形，B15 因 `hapticPenContacts()==0` 不成立而不触发；Up 之后的一轮 B15 才 `Tick(新工具)` | 保留（runtime 锁定）；Up 后重新启动预设**待定** |
| S7 | 已绑定时切到 Selection、Laser、隐藏、准入关闭、隔离或 Pan | `continuousAllowed=false` → B8 `Detach`；之后每轮 M15 `Reset` | 保留（规范：“隐藏/Selection/Laser/Pan 显式停止含 hover 预设”） |
| S8 | 门禁关闭期间又收到 Pointer Enter/Down | M13：`Detach`（B9）→ `candidate=false` → 不绑定 → M15 `Reset` | Detach 会截断正在播放的 Click（**BUG**，问题 2“其他截断”和 codex A.2） |
| S9 | 绘制震动开关：开 → 关 | B7：`Stop`（已绑定时），保留绑定，之后 `canvasHapticsAvailable()==false` 不再 Tick | 保留（规范：关闭不清范围） |
| S10 | 绘制震动开关：关 → 开 | B15：`drawingReenabled` 且已绑定、无笔接触 → `Tick(预设)` | 保留或**待定**（重新启动预设） |
| S11 | 关闭按钮震动（Click 播放中） | `SetEnabled(false)`：清队列、`run=0` → B8：`hapticUiSource && !Current` → `Detach` | 保留（规范：开关变化终止按钮播放） |
| S12 | 笔离开画布（WM_POINTERLEAVE），或 CaptureChanged/CANCELMODE | `Reset` 置 `leave_` → M12 → B8 `Detach` | 保留 |
| S13 | 准入 seal（工作区切换开始，准入关闭） | 下一次 seal 调用点：`Reset` + `Detach`（B5），`hapticUiSource.reset()`；之后每轮触觉段 `continuousAllowed=false` → M15 `Reset` | 对画布部分保留；**截断 Click 属于 BUG**（问题 1-A） |
| S14 | 环境泵进行中（切换耗时超过 250ms） | 触觉段被跳过；Click 留在队列中直到过期 → 泵结束后 `Take` 以 expired 丢弃（`click_drop`） | **BUG**（问题 1-C） |
| S15 | 独立窗口 UI 点击（桌面主栏、PPT 翻页），画布上无笔 | worker 侧 `Publish` 并唤醒 → B16 `Detach` → B17 `Attach(p)` → B18 `Click`；之后某一轮过期 → B8 `Detach` | 保留（0.5 Click） |
| S16 | 白板控件或形状浮条上的笔点击（笔先在画布窗口内悬停，或直接进入控件上方） | Enter → S1 的 `Tick(Ink)` 预设（系统强度）→ Down 被路由为 Claimed，**不 Begin，不 Stop** → 接触期间播放连续波形（推测由固件在接触时播放，表现为“强震”）→ 激活后 Click 入队 → B16 `Detach`（中途打断）→ `Attach` → `Click(0.5)` | **BUG**（问题 2） |
| S17 | S16 之后在同一范围画下一笔 | Begin 匹配（范围仍在）→ M13：`bound=false` → B9 `Detach`（若 Click 仍在播放则被截断）→ `Attach` → `Tick` | Click 被截断为 **BUG**；首笔反馈需保留 |
| S18 | 画布笔划进行中（含 ended 未 retire、awaitingReconnect）、Pan 持有接触或存在隔离接触时收到 UI Click | M16 `Take` 后命中门禁 → `continue`，**永久丢弃**，无后端命令 | 不抢占书写需保留；**永久丢弃待定/BUG**（codex B 第 1 条） |
| S19 | 同一轮取到两个不同接触的 Click | c1：`Detach`、`Attach(p1)`、`Click`；c2：`Detach`（**截断 c1**）、`Attach(p2)`、`Click` | **BUG**（codex B 第 1 条） |
| S20 | 临近 250ms 期限才被消费的 Click | 发出 `Click`；下一轮 `Current` 为 false → B8 `Detach`，Stop 可能截断 | **BUG/待实测**（codex A.2） |
| S21 | 白板主栏“切换类”按钮：激活后、消费前收到 WM_CANCELMODE | 主栏窗口为 `Invalidate(keepCompleted=false)` → `valid=false` → `Take` 以 cancelled 丢弃；若已播放，下一轮 B8 `Detach` | **BUG**（问题 1-B） |
| S22 | Host 停止 / 重启 | `Host::Stop` → `hapticClicks.Stop()`；`Run` 尾部 B21 `Stop`；`HO:4556-4557` `Stop` + `Shutdown`；重启时 `Start` 换代，新后端 `Initialize` | 保留 |
| S23 | 荧光笔笔划 | `Tick(0x100E)`；缺可选波形时回退 Ink | 保留 |
| S24 | 橡皮工具笔划 | `Tick(0x1010)`，回退 Ink | 保留 |
| S25 | 倒转笔尾（runtime.invertedCursor）或悬停时 eraserHint | 笔划 `Tick(Ink)`；悬停预设 `Tick(Ink)` | 保留 |
| S26 | 多笔歧义（已有一支笔接触时另一支笔 Down） | Begin(`anotherPen=true`) → `ClearRange`（multiple_pens）→ B2 `Detach`；`hapticPenContacts()>1` → `continuousAllowed=false` → B8/M15 | 保留 |
| S27 | Pointer 先到：Pointer 后端的 WM_POINTERDOWN `Observe(start)` 先于 Down 入队，或 RTS 模式下 Enter 先到 | Begin 匹配 → 同 S2 | 保留（backend.inl 覆盖 mailbox 加 fake） |
| S28 | RTS 先到：Down 时尚无范围 | Begin：`activeCursor_` 已设置、range 为空 → 返回 false（await_range）→ B2 `Detach`；之后的 Pointer Down/Enter `Observe` 命中 `activeCursor_` → 排队 → M13 身份匹配 → `Attach` → `Tick(runtime W)` | 保留（backend.inl 覆盖） |
| S29 | RTS 取消终态 | `End(cancelled)` → B3 `Stop` + B4 `Detach`，`ClearRange`，需要新的范围 | 保留 |
| S30 | 旧接触的终态迟到 | `End` 不匹配，返回 false → 无命令 | 保留（backend.inl 覆盖） |
| S31 | 笔划中身份不符（active 笔划的 cursor 与绑定的 cursor 不同，或 recognition 不可信） | B14：`Reset` + `Detach` | 保留 |
| S32 | 掌触打断笔划 | B20：`End` 返回真时 `Stop`（不解绑） | 保留 |
| S33 | 设备恢复导致白板重建 | `sealPresentationContacts(true)` → `Reset` + `Detach` | 保留 |
| S34 | Pen Down 被准入拒绝、加载拒绝、路由 Rejected（已撤下控件）或 Selection 消费 | 不 Begin；预设（若已启动）保持 | 当前行为；Rejected/Selection 下的预设处理**待定** |
| S35 | Laser 工具 | `hapticEligible=false`；`continuousAllowed=false` → `Detach`/`Reset`；Click 仍可消费 | 保留 |
| S36 | `configuration_.hapticFeedbackEnabled=false`（原型配置） | B1 → `DetachPointer`；之后 Attach/Tick/Click 均返回 false | 保留 |
| S37 | 绘制开关关闭时 Pointer Enter | M13：`Detach` → `Attach`（绑定）→ `canvasHapticsAvailable()==false`，不 Tick | 保留（规范：关闭不清范围） |
| S38 | 桌面画布上的形状浮条点击 | 同 S16（ShapeEditorLayer 在桌面与白板共用，绘制线程直接发布） | **BUG**（问题 2 附注） |
| S39 | 桌面主栏“进入白板”（问题 1 合流） | Bar worker 发布 Click → 业务关闭准入（S13）、监视线程发出 CANCELMODE（S21）、环境泵跳过（S14），三者按线程时序任一生效 | **BUG**（问题 1 A/B/C） |
| S40 | 已绑定画布时，从未进入画布的另一窗口按钮笔点击（S15 的变体） | B16 `Detach`（截断画布预设或笔划？笔划进行中时被 M16 门禁拦截，所以只截断悬停预设）→ `Attach` → `Click`；Click 后 `bound=false`，下次画布 Down 重新 `Attach` + `Tick` | 保留（Click 优先于悬停预设） |

场景总数：**40**。

---

## 5. 现有测试覆盖

### 5.1 覆盖对照

| 测试 | 覆盖内容 | 对应场景 |
|---|---|---|
| `InkeysHeadlessTests/draw3_haptic_tests.cpp:19-33` | `ResolveContinuousHapticFeedback`、`ContinuousAllowed`（各边界）、`CanvasBindingInvalid` 纯函数 | S7、S23、S24 的**谓词部分** |
| `draw3_haptic_tests.cpp:35-273` | Bar `ContactTokens`/`Activate`/Up 匹配/Leave 保留/真实取消失效/满槽/提供方时间 | S21 的凭据部分（UI 侧） |
| `draw3_haptic_tests.cpp:282-314` | `activatedAt` 有效期（未激活拒绝、按下激活可发布、250ms/5000ms 边界、duplicate） | S20 的**邮箱**部分 |
| `draw3_haptic_tests.cpp:317-372` | `ClickMailbox` 满槽、Take 丢弃诊断、Stop/Start 代际、画布范围变化不撤销 Click（只到邮箱层，`335-345`）、SetEnabled 清队列与凭据失效、重启保持开关 | S11、S22 的邮箱部分 |
| `draw3_haptic_tests.cpp:374-430` | `ButtonPenRange` 增删、溢出、`RoutedButtonClick` 各拒绝原因、已激活凭据经普通终态仍有效、真实取消失效 | 白板按钮凭据（S16/S38 的凭据生成部分） |
| `InkeysHeadlessTests/draw3_haptic_backend.inl:104-179` | WinRT 加载/COM 配对；按钮 Click 能力选择（强度/次数/时长/无）；发送失败不加力度重试；预设波形只发一次；可选波形回退；Detach 停止并释放 | S15、S23、S24 的后端部分，S36（disabled） |
| `draw3_haptic_backend.inl:181-253` | `CanvasPointerMailbox` 与真实后端加 fake 的组合，用**测试内手写的 `consume` lambda**（`184-193`，近似但**不等于** `DC:33846-33889`） | S1（简化）、S2、S3、S4、S12（Reset→Detach）、S25（eraserHint Ink）、S26（multiple pens）、S27、S28、S29、S30；以及不同 cursor、unknown source、tablet context 不符、source generation 变化、Reset 后旧终态、空闲重复 Reset 不换代 |
| `draw3_haptic_backend.inl:254-282` | 离散回退、新笔绑定失败不复用旧 controller、失败 ID 缓存、Detach 后重试、缺波形或能力失败无操作、Shutdown 释放引用 | 后端健壮性 |
| `InkeysHeadlessTests/draw3_environment_tests.cpp:312-340` `RoutedButtonClickFollowsClaimedContact` | 凭据只随 Claimed 接触交付，各阶段共用；Up 写 `upAt`；`CancelClaimed` 使凭据失效；Canvas 路由释放凭据；鼠标无凭据 | S16/S38 的路由部分 |
| `ui3_gesture_tests.cpp`（规范 §6 所述） | UI3 激活作用域与原语通知时机 | UI 侧 |
| Inkeys.exe 自检：`Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp:3296-3331`（`--ui3-input-worker-test`） | 主栏笔点击激活同一接触凭据、普通/取消路径会话清理 | UI 侧 |
| Inkeys.exe 自检：`Inkeys/Inkeys/UI/PageControl/PageControl.cpp:5629-5633` | PPT 翻页激活时刻与作用域外通知 | UI 侧 |

**未被任何测试覆盖**（Run 循环内联逻辑及其与 Click 的交互）：S5、S6、S8、S9、S10、S13、S14、S16（后端命令序列）、S17、S18、S19、S20（后端 Stop 时机）、S21（端到端）、S31、S32、S33、S34、S35（Run 层）、S37、S38、S39、S40。另有 S11、S22 只覆盖了邮箱层，Run 中 B8/B21 的后端效果没有测试。

按“后端命令序列”计，40 个场景中**已覆盖（含部分覆盖）约 16 个**：S1(简化)、S2、S3、S4、S12、S15、S22(部分)、S23、S24、S25、S26、S27、S28、S29、S30、S36。另有 S7、S11、S16、S20、S21、S38 只覆盖了谓词或凭据层，**Run 内的后端效果未覆盖**。

### 5.2 fake 后端的记录方式（可供表征测试复用）

- 位置：`draw3_haptic_backend.inl` 由 `HF:864-866` 在 `DRAW3_HAPTIC_TESTING` 下 `#include` 进 `Draw3.HapticFeedback.cpp` 的同一 TU（匿名命名空间）。只有 `InkeysHeadlessTests.vcxproj:290-295` 带该宏编译 `Draw3.HapticFeedback.cppm/.cpp`，入口为 `RunPenHapticBackendTests()`（`Draw3.HapticFeedback.cppm:64-66`），由 `draw3_haptic_tests.cpp:16` 调用，`animation_tests.cpp:1969` 汇总。
- `FakeController`（`inl:31-56`）只记录**计数与最后值**：`sends`、`stops`、`intensitySends`、`playCountSends`、`durationSends`、`waveform`（最后一次）、`intensity`（最后一次，系统默认记为 -1），可注入 `failSend`、`failCapability` 和三种能力位。`FakeFeedbackList` 默认支持 `0x100B/0x1003/0x100E`（没有 Eraser 0x1010，用来测回退）。`FakePenFactory` 记录 `attempts`，可设 `supportedId`。
- **没有按时间排序的命令日志**：现有断言靠计数差值，例如 `controller.stops == hoverStops`。表征“Detach→Attach→Click”这类顺序时，fake 本身无法区分 Stop 是来自 Detach 还是 CachePointerController（推测需要在 fake 中追加有序事件记录，或以 `stops`/`sends`/`attempts` 的差分组合判定）。
- 测试直接操作 `PenHapticFeedbackImpl` 字段（`initialized=true`、`allowInputManagerFallback=false`、`penDeviceStatics=&factory`），绕开 `PenHapticFeedback` 包装类和真实 WinRT。

### 5.3 Run 循环内联触觉逻辑当前能否测试

- **不能**。`DrawingController.cpp` 没有编入 `InkeysHeadlessTests`（vcxproj 只含 `Draw3.Environments.cppm`、`draw3_environment_tests.cpp`、`Draw3.HapticFeedback.*` 等）。Inkeys.exe 及基准中所有 `DrawingController` 构造（`DC:20552`、`Draw3.HiddenWindowTest.cpp:8513`、`Draw3.CacheBudgetBenchmark.cpp:255/793`、`HO:5812`、`inkStrokeModelerTest/main.cpp:111`）都没有传 `haptics`/`hapticClicks`（默认 nullptr），所以触觉段、B2-B5、B20 在任何自检中**都不会执行**。`DC` 中 `23853` 之前的自检代码没有触觉断言（grep 只命中 `8074-8094` 两个工具函数）。
- 触觉段（`DC:33832-33938`）以及 Begin/End/seal 片段的**依赖面**（即最小提取需要的输入，按代码事实列出）：
  - 后端：`AttachPointerId`、`DetachPointer`、`StopFeedback`、`TickContinuous(W)`、`PlayDiscrete(Click,0.5)`、`LogDiagnosticsSnapshot`。
  - 画布 mailbox：`HapticPointerRevision`、`TakeLeave`、`Take`、`Reset`、`Begin`、`End`（`CanvasPointerMailbox` 本身已是 header-only，可直接在无窗口测试中实例化）。
  - 门禁布尔：`SelectionMode`、`HapticSurfaceVisible`、`ActiveTool`（含 ==Laser）、`AdmissionBlocked`、`HasQuarantinedContacts`、`canvasPan.TouchPanHeld()`、`canvasPan.HasContacts()`、`window_.TouchPanActive()`、`PenContactSuppressedForTouchPan()`、`suppressPenUntilRelease`、`drawingHapticsEnabled_`。
  - 笔划摘要：`active` 中每项的 `metricDeviceType`、`ended`、`awaitingReconnect`、`hapticEligible`、`lastInputSnapshot.source.{cursorId,recognition}`、`invertedCursor`、`tool`，以及 `!active.empty()`。
  - Click：`ClickMailbox::Take/Run`、`ClickSource::Current`（均为 header-only）。
  - 时钟：`GetTickCount64()`。
  - 局部状态：`hapticCanvasBound`、`previousDrawingHapticsEnabled`、`hapticCanvasRevision`、`hapticCanvasPointer`、`hapticPresetTool`、`hapticUiSource`。
- 据此，最小提取是把上述 6 个局部状态和 `DC:33832-33938`、`26278-26303`、`27415-27437`、`27776-27782`、`34697-34699` 的逻辑移入一个只依赖“后端接口 + `CanvasPointerMailbox&` + `ClickMailbox*` + 门禁/笔划摘要值 + now”的类型。后端可以是模板参数或抽象接口，以便在 `.inl` 中接 `PenHapticFeedbackImpl` + `FakeController`，或接一个记录有序命令的替身。`CanvasPointerMailbox`、`ClickMailbox`、`ButtonPenRange` 已是 header-only，无需改动即可在 headless 中复用。（本段是对“最小提取”提问的事实性回答，不涉及方案取舍。）

---

## 6. 笔悬停位置来源与“哪个上层控件在此客户点下”的只读查询

### 6.1 两种后端的悬停位置如何到达绘制线程

共同落点：`WindowController::penCursorSample_`（`DrawingCursorSampleMailbox`，`Draw3.WindowControl.cppm:536`）。这是 seqlock 风格的 mailbox：单写者门闩 `writerLatch_`，`sequence_` 为奇数表示正在写，偶数表示已发布一致样本（`Draw3.PenCursor.cpp:249-306`），`Read` 最多重试 32 次，失败返回 false。

`DrawingCursorSample` 字段（`Draw3.PenCursor.cppm:70-80`）：`x`、`y`（客户区像素）、`qpc`、`valid`、`inverted`、`inContact`、`sequence`（读取时填入 mailbox 的偶数序号，每次 Publish 都 +2）、`source`（`SpeedEraser::InputSource`：`kind`、`recognition`、`contextId`、`cursorId`、`generation`、`mapped*`）。

| 后端 | 悬停（in-air）路径 | 接触路径 |
|---|---|---|
| **RTS** | `RealtimeStylus::InAirPackets`（`Draw3.RealtimeStylus.cpp:1517-1544`）：解码最后一个包 → `snapshot.source = SourceForCursor(*decoder, stylusInfo->cid)`（`:941-965`，`cursorId` = tablet cursor；`recognition` 取 `PointerCursor`/`Conflict`/`RtsCapabilities`/`Unknown` 之一）→ `PublishPenCursor(decoder, info, false, snapshot)`（`:1812-1830`）→ `drawingCursorSink_->PublishPenCursorSampleForContact(sample, 0)`（不在接触中，token=0）→ `WC:2582` → `PublishPenCursorSampleImpl(sample, 0, fromRts=true)`（`WC:2608`）。出范围：`StylusOutOfRange`（`:1275-1288`）→ `NotifyPenFeedback(Cancelled)` + `ClearPenCursorSampleForContact(token)` | `StylusDown`/Packets（`:1378-1387`、`:1590-1600`）→ `PublishPenCursor(..., true, ...)`，token 取自 `activeBindings_` |
| **Pointer** | 画布 WndProc `WM_POINTERENTER/UPDATE`（`WC:3718-3746`）：`details.type == PT_PEN && details.positionKnown`，且 `(!pointerInputSelected_ \|\| !penInContact)` → `ScreenToClient` → `sample.source = PointerDeviceFor(...).source` 且 `sample.source.cursorId = details.cursorId`（只在 `pointerInputSelected_ && penInfoKnown` 时）→ `PublishPenCursorSample(sample)`（`WC:2577`，`fromRts=false`）。Leave：`WC:3580` `ClearPenCursorSample()` | `HandlePointerContact` → `PublishPenCursorSampleImpl(sample, penToken, true, id)`（`WC:1694`） |
| RTS 模式下的 WndProc | `pointerInputSelected_==false` 时，WndProc 对 Pen 的 Pointer 消息**无论是否接触**都会 `PublishPenCursorSample`（`WC:3729`），与 RTS 共写同一个 mailbox；这类样本的 `source` 未知时由 `lastKnownPenSource_` 补齐（`WC:2636-2650`，注释：“沿用来源只供视觉策略，不能作为同笔身份凭据”） | — |

绘制线程读取：`WindowController::ReadPenCursorSample(sample, &suppressed)`（`WC:2311-2319`，在 `penFeedbackMutex_` 下同时读取样本和抑制通道）。现有读取点：`DC:28232`、`DC:28278`、`DC:28344`（光标视觉/节拍）、`DC:30101`、`DC:5763`、`ObserveCanvasPanPenMailbox`（`DC:33566`）。

注意：
- RTS 悬停样本的 `source.cursorId` 是 RTS 的 `stylusInfo->cid`，经 `SourceForCursor` 核对 Pointer 设备列表后记为 `PointerCursor`。这与 `CanvasPointerMailbox` 里 Pointer 观察到的 `details.cursorId`（`GetPointerCursorId`）是同一身份空间，`BeginHapticContact` 和 `RoutedButtonClick` 都依赖这一点。
- 坐标为客户区像素：Pointer 路径显式 `ScreenToClient`；RTS 路径的 `snapshot.position` 与 `ContactSnapshot.position` 相同。`RouteDown` 直接把 `down.position` 当作 client 做命中（`ENV:1022`、`ENV:1029`），推测两者坐标系一致。
- 样本是“最新值”，不是队列：悬停中间点会被覆盖，只保留最后一次。

### 6.2 现有的只读“控件命中”能力

1. **`WindowController::ControlHit(sample)`**（`WC:2281-2286`）和 **`PointerOnControls(sample, pen)`**（`WC:2288-2293`）：读 `controlNavigationHitTest_`（`std::atomic<std::shared_ptr<const std::function<bool(POINT)>>>`，`cppm:403`），**任意线程都可调用**，已用于光标策略。接触中的笔使用落笔时锁存的 `penContactOnControls_`（`WC:2670-2671`）。该函数由绘制线程 `refreshNavigationHits`（`DC:24063-24066`）在控件注册/注销（`24072`/`24080`）和控件提交受理（`DC:34204`）时，经 `TargetInputRouter::NavigationHitTest`（`ENV:953-970`）重建；形状浮条在 `Draw3.ShapeEditorLayer.inl:86`、`:260` 重建。各提供者返回**不可变上屏副本**（`ENV:965` 注释）：
   - 白板控件：`NavigationHitTest` 返回 `lastHit`（`Draw3.WhiteboardControlsHost.cpp:179`），即受理时构造、捕获 `ExternalNavigationHit()` 与两侧 `pages.NavigationHit()` 的 lambda（`:752-756`）。**不检查 `Visible()`**，控件撤下或冻结后仍返回旧范围；`RouteDown` 对这些范围按 `RejectWithdrawn` 判为 Rejected，所以两者都认为“不是画布”。
   - 形状浮条：只有 `committedSession_ && revision == committedRevision_` 时才返回 `content_.CommittedHitTest(...)`（`ShapeEditorLayer.inl:111-114`），其中 revision 由 `NavigationHitTest(target)` 按层是否有可见块给出（`ENV:958-960`）。
2. **按 `Hover()` 循环（`ENV:972-997`）构造的只读查询**：遍历 `providers_` 自顶层向下，每层取 `target.upperLayers.Committed(layer)`（`Draw3.PresentationLayers.h:213-216`），按 `revision && 有可见块` 决定是否调用 `provider.HitTest(client, ..., committed.revision)`，先判 `RejectWithdrawn`。`RouteDown` 用的是同一套判定（`ENV:1013-1030`）。只读版本**不得**修改 `hover_`，也**不得**调用 `provider->Hover(...)`，因为两者都有副作用：白板控件 `Hover` 会向 Bar worker 投递 Move 并调用 `pages.PointerMove/PointerLeave`（`WhiteboardControlsHost.cpp:253-265`）；形状浮条 `Hover` 会调用 `content_.Pointer(WM_MOUSEMOVE/LEAVE)` 并激活层时钟（`ShapeEditorLayer.inl:116-124`）；鼠标点光由 `controlsHost->UpdateMouseLighting` 在 `DC:34380` 单独处理。`HitTest` 的两个实现都忽略 `InputDeviceType` 参数（`WhiteboardControlsHost.cpp:172`、`ShapeEditorLayer.inl:92`），因此用笔的样本调用不会改变结果。

### 6.3 在绘制线程读取已提交命中快照的线程安全

- `TargetInputRouter::providers_`、`hover_`、`active_` 只在绘制线程修改（`ENV:739` 注释：“仅在绘制线程调用”；`Register/Unregister` 由绘制线程的 `registerControlsInput`/`removeControlsInput` 及 ShapeEditorLayer `Attach`/析构调用）。
- `upperLayers.committed_`（`PresentationLayers.h:444`）是普通数组，只在呈现提交时改写（`PresentationLayers.h:402`，由绘制线程的呈现路径调用，推测）。在绘制线程读取不需要额外同步，也不会与改写交错。
- 提供者的 `HitTest`：
  - 白板控件 `Visible()` 读 `frozen/suspended/target/accepted/acceptedLayer`，这些状态由绘制线程的 `Accept`/`Freeze` 等写入。`InstanceHit` 调用 `owner->HitTestInstance(p)`（`Bar.Button.cpp:2265`，内部读 atomic `committedPresentationAlpha` 并在 `presentedButtonHitsMutex_` 下取已呈现命中）和 `pages.HitTest`（`PageControl.cpp:4027`，读白板翻页场景的已提交原点与命中；白板翻页对象归绘制线程所有，推测）。
  - 形状浮条读 `committedRevision_`、`committedSession_`、`content_.Hit(...)`，ShapeEditorLayer 在绘制线程创建和使用（推测 `content_.Hit` 读的是已提交会话）。
  - `RouteDown`（`DC:27893`）和 `Hover`（`DC:34391`）已经在绘制线程调用同一组 `HitTest`/`RejectWithdrawn`，所以在绘制线程新增同类只读调用，**沿用的是现有线程模型**。
- `ControlHit` 是无锁读取（atomic shared_ptr 加不可变 function），任何线程都可用，但它与 `RouteDown` 的语义有上文第 1 条所述差异（白板控件不看 `Visible()`）。

---

## Caveats / Not Found

- “悬停预设在空中是否已经让笔振动”无法静态确定（见 §0 注）。S16 的“强震”是按 realdevice-issues 的实测与日志推断得出。
- `initializeStroke` 在 Begin 之后的提前返回（§3.2 最后一条），其对 mailbox 残留 `contactValid_` 的影响为推测。
- `PresentationLayers` 提交与 WhiteboardPages 的线程归属为推测（依据：`RouteDown`/`Hover` 已在绘制线程调用这些接口）。
- 没有在 `DC` 的自检和 `Draw3.HiddenWindowTest.cpp` 中找到任何注入 `PenHapticFeedback`/`ClickMailbox` 的测试构造（已确认 6 处构造均未传入）。
- 规范 `pen-haptics.md §6` 称 backend.inl 覆盖“工具切换”。实际只有不同笔划之间的波形切换（Ink→Chisel，`inl:211`），**没有**覆盖 Run 中悬停时的工具重设（B15）。

## Related Specs

- `.trellis/spec/native-desktop/pen-haptics.md`：后端签名、Pointer/RTS 身份、按钮激活合同、ButtonPenRange、测试要求（§6）
- `.trellis/tasks/12-09-whiteboard-pager-pen-haptics/research/realdevice-issues.md`：问题 1（A/B/C）与问题 2 的根因
- `.trellis/tasks/12-09-whiteboard-pager-pen-haptics/research/codex-fixplan-review.md`：未覆盖路径（同轮双 Click、永久丢弃、临期 Stop、RTS 先到）与仲裁器状态建议
- `.trellis/tasks/12-09-whiteboard-pager-pen-haptics/design.md`：UI3 激活 → 宿主接收者 → ClickMailbox 分层
