# 调查记录（12-09 ~ 12-10）

行号为调查时读取所得，实施前须复核。

## 1. PPT 翻页输入路径

- WndProc `PageControlWindowProc`（`PageControl.cpp:3554`）调共享 `PointerInput::Touch::HandlePointer`（`:3606`，命中即 `return 0`），`:3607` 过滤带 Pointer 签名的兼容 Mouse；Legacy 模式 `WM_TOUCH` 由 `:3732` 交 `Touch::HandleMessage`。
- 五窗各自 `RegisterTarget(index+1, hwnd, client.touchContext, {ProbeTouch, DeliverTouch, CancelTouch})`（`:4099`），状态 `std::array<PointerClient,4> pointerClients`（`:396/:416`）。
- `DeliverTouch`（`:3522`）笔与手指都标 `Source::Touch`（`:3526`）→ `ProcessNativePointer`（`:3426`，Down 准入、`SetCapture`、`session.Begin` `:3436-3481`）→ `UI3::SurfaceInputEvent`（`:3483-3498`；定义 `UI3.HostInput.cppm:16-45`，无凭据字段）→ `SubmitSurfaceInput`（`:3499`）。`SubmitSurfaceInput` 接纳 Down 时把事件复制进 `registration->acceptedNative`（`UI3.HostInput.cpp:385`），若携带凭据会延长其引用、推迟 token 槽复用（`Bar.Haptics.cppm:70`）。
- worker `PageControlInputEvent`（`:2973`）：Down（`:3073`）方向键经 `ResolvePptDirectionPressPolicy`（`:3146`；定义 `PageControl.cppm:100-107`，PptCompact 一律按下触发）得 `invokeDirectionOnDown`（`:3148`），`:3163` `InvokeDirection`；Up（`:3166`）`scene.ApplyPointer(Up).clicked`（`:3201`），`PageWidget` → `InvokePptPreview`（`:3239-3241`）。`InvokeDirection`（`:968`）返回 void。
- 长按重复不区分来源：策略无来源参数，Down 分支 `:3143-3157` 与 `PageControlLongPressTick`（`:3327-3350`，`:3347` 调 `InvokeDirection`）不看来源；受 `EnablePageButtonLongPress`（`Ppt.cpp:124-125`，文案“启用翻页按钮长按翻页”）控制，且要求动作可重复（`:3346`）。`WM_MOUSELEAVE` 仅 `!event.touch` 清长按（`:3061`）。
- 命中按钮号在窗口线程冻结（`:3493`，来自 `SamplePointer` `Bar.Scene.cpp:1322-1332`）；`HitButton`（`Bar.Scene.cpp:188-196`）经 `UI3.Button.cpp:791` 排除 `enabled=false` 按钮。
- PageControl 自派 `WM_CANCELMODE`（`:3628/:3634/:3646/:3662/:3672`），若按 Bar 规则会作废该窗待处理凭据。

## 2. 笔凭据工具与合同

- `ContactTokens`（`Bar.Haptics.cppm:40-194`）自包含，可每窗一份；`Observe`（`:58-96`）Down 建槽、Up 写 `upAt`；`BindDown`（`:97-128`）按 device / time / point 精确匹配且 100ms 内；`Touch`（`:129-158`）Up 须与观察到的 Pointer Up 精确匹配。PointerMode 与 LegacyTouchMode 都用 `BindDown/Touch`（`UiPointerInput.cpp:1058-1064` 由 Pointer 合成 `TOUCHINPUT`），代码中无 `BindPointer`。
- `ObserveBarHapticPointer`（`Bar.Interaction.cpp:740-787`）在匿名命名空间、耦合 `BarUISetClass`，实质只需“锁 + ContactTokens + `Draw3::ProductHapticContext()`”；被动、保存 LastError、不消费消息；Bar 在 `:3858` 先于 `HandlePointer`（`:3862`）调用。
- 抬起限制四处：`AcceptedClick` 要求 `WM_LBUTTONUP`（`Bar.Haptics.cppm:214-217`）；`ClickSource::Current` 要求 `upAt` 且 Up 后 250ms（`Draw3.HapticRequest.h:34-40`）；`ClickMailbox::Publish/Take`（`:209-255`）均检查，未抬起以 `not_released` 拒（`:176`）；绘制线程消费复核（`DrawingController.cpp:33895`）并在 `hapticUiSource` 不再 Current 时断开绑定（`:33815-33820`）。
- 同接触 `submitted` 去重（`HapticRequest.h:226`）。消费门：画布有活动接触 / Pan / 隔离时丢弃（`DrawingController.cpp:33890`）。
- 业务接受机制仅服务于震动：`IsButtonActionAccepted/RejectButtonAction/AcceptedClickScope/GetAcceptedClick` 只在 `Bar.Button.cpp`（14 处，全为 `RejectButtonAction`）、`Bar.Interaction.cpp`（`:6625-6626/:6859-6868`）与测试（`draw3_haptic_tests.cpp:74-170`、`ui_pointer_tests.cpp:1783-1799`）使用。

## 3. 白板窗口笔身份

- 白板 HWND（`Window.cpp:4192`）窗口过程 `WhiteboardWindowProc`（`Window.Whiteboard.inl:301`）→ `EnvironmentTargetMsgCallback`（`IdtMain.cpp:4228`）→ `ForwardProductMessage`（`Draw3.Product.cpp:285`）→ `Host::ForwardMessage`（`Draw3.Host.cpp:5676`）→ `WindowController::HandleExternalMessage`（`Draw3.WindowControl.cpp:1098`）。WndProc 在 Window Service overlay owner 线程；路由与 Click 播放在绘制线程（`Host.cpp:4572`）。
- 后端三选一：Pointer / RTS / 鼠标兼容（`Draw3.Host.cpp:4743-4787`）。RTS `StylusDown` → `coordinator_.PublishDown`（`Draw3.RealtimeStylus.cpp:1402`，contactId 为 RTS 编号）；Pointer `HandlePointerContact` → `PublishDown(contextId, id=pointerId, …)`（`WindowControl.cpp:1660`）。
- 路由：`DrawingController.cpp:27868` `inputRouter.RouteDown`（`Draw3.Environments.cppm:992`）→ `TryReserve`（`:1037`）/ `Deliver`（`:1053`），后续包经 `Drain/Advance`（`:767/:852`）；`RoutedContactId` 取 `TabletContextId()/ContactId()`/generation（`:1000`），`ticket` 实为 `handle.generation`（`:1028`）。控件认领后不建笔划（`DrawingController.cpp:27879`），不进入画布触觉绑定（`:26284`）。`RoutedContactEvent`（`Environments.cppm:697-705`）无 cursorId/pointerId。
- Down 快照 `ContactRecord` 有 `source.cursorId` 与识别结果（RTS `SourceForCursor` `RealtimeStylus.cpp:941-964` 匹配 Pointer 设备 cursor 列表，歧义为 Conflict；Pointer `WindowControl.cpp:1604`），`RouteDown` 可读（`Environments.cppm:1004`）。
- WndProc 两种后端都对笔 Enter/Down/Update 记录范围 `hapticPointers_.Observe(pointerId, …, cursorId)`（`WindowControl.cpp:3737-3748`，受 `touchPanActive_`、`pointerPenContactSuppressed_` 门控）；`CanvasPointerMailbox`（`HapticRequest.h:113-160`）`range_` 私有、`pending_` 被 `Take`，且 `!continuousAllowed` 时 `ResetHapticPointer()`（`DrawingController.cpp:33877`，Selection/Laser/隐藏/Pan/隔离）——不能复用于按钮。
- Pointer 后端消费 WM_POINTER 返回 0（`WindowControl.cpp:3832-3834/3524/3544`）；RTS 后端交 `DefWindowProcW`（`:4246`）。RTS 后端通常收不到同笔精确 Pointer Down/Up（`pen-haptics.md:94`、`DrawingController.cpp:26267`），照搬桌面主栏精确关联拿不到凭据。
- 控件路由对 Touch/Mouse 同样生效（`WhiteboardControlsHost.cpp:166/177/236`）；鼠标兼容后端下笔不可识别。
- 白板翻页：`WhiteboardControlsHost::Deliver`（`:189-210`）在绘制线程调 `pages.PointerDown/Up`（`PageControl.cpp:3991-3995`），Up 有效时单次翻页；`Invoke`（`:4049-4060`）复核 `previous/nextInteractive`。翻页场景命中已将可交互状态并入 `hit.enabled`（`Bar.Scene.cpp:754-759`），不可交互按钮不会命中。

## 4. 桌面主栏按下路径（12-10）

- 按下时 worker 已有凭据（`Bar.Interaction.cpp:1832`、`:1886`，触摸路径 `:3780` 每阶段传同一凭据）；按下处理与 `PublishProductHapticClick`（`:998`）同在 worker；worker 由条件变量即时唤醒（`UI3.HostInput.cpp:548-551`），之后 Host 邮箱唤醒 Draw3（`Draw3.Host.cpp:5739-5748`）。
- 各控件按下后进入各自等待循环（`:8830-8915`），无统一按下挂点；唯一公共点 `TryReadBarPointerMessage`（`:1822-1848`）只有冻结的主栏 / More 命中（`FreezeMainPresentedButtonHit` `:1416-1462`）。
- 原语使用点：`ButtonPointerState`（`UI3.Interaction.cppm:145-187`）在 `Bar.Interaction.cpp:6247/6351/6399/6478/6547/8354/8468/8574`、`Bar.Scene.cpp:201`、`Bar.ShapeEditor.cpp:674`、`UI3.ColorPicker.cppm:161`、`Bar.StatusIndicator.cpp:344`、`Bar.Main.cppm:192`；`PointerGestureRecognizer`（`:189-259`，`OnPress/OnRelease`、`Click/DoubleClick/LongPressStarted/LongPressCompleted`）仅 `Bar.Interaction.cpp`（主栏 / More `:6612/:6822` 等）。
- 现震动调用点分组：主按钮 `:6700/:6710`；主栏普通按钮 `:6846/:6861/:6868`（禁用现场检查 `:6782`）；More 项 `:6626`（`:6590`）；More 关闭 `:6566`；取色器 `:6216`；自定义色 `:6267`；调色板 `:5602`（仅轻点，`ButtonMotionGate`）；粗细提示 `:6372/:6420`；笔型菜单 `:6501`；滑块 / 预览 / FineDial `:8212`（FineDial `:8153`、预览 `:8194`、长按锁定 `:7180-7221`）；色块 `:8405`（按下即改色 `:8381/:8390`）；粗细预设 `:8499/:8517/:8532`；笔型入口 `:8605/:8641`；激光 / 硬笔 / 软笔 / 荧光笔 `:8679`、`:8310`；构造提示 `:8866`（`Bar.ConstructionPrompt.cpp:312`）；状态指示 `:8875`；图形面板 `:8884`（类别长按固定 `Bar.GeometryAttribute.cpp:329-368`，滚动条 `:1583-1594`）；橡皮面板 `:8893`；撤回面板 `:8902`；测试 `:2584`。
- 主按钮：拖栏仅从主按钮发起（`Seek` 仅 `:6696`，`:10029`）；`:6684-6737` 先 `co_await Seek`，`ShouldAllowBarBottomDockClick`（`Bar.BottomDock.cppm:526-538`）定 `allowClick`（`:10784`）；不可拖布局（Preview，`Bar.MainLayoutPolicy.cppm:31`）下 `Seek` 立即返回、折叠发生在按下（`:10017`），现状因非 Up 而不震。
