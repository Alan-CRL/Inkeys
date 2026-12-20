# Research: C3 输入测量能力——现有输入链现状

- **Query**: C3 R4“可脱离绘制会话的测量”需要复用的 RTS / WM_POINTER 输入链现状、接触尺寸换算、已有测量类用法、注册/注销/排空、测试与历史约束
- **Scope**: internal（只读）
- **Date**: 2026-12-01
- **基线**: 分支 `refactoring/draw`，HEAD `f2d19371`
- 路径前缀省略：`D3/` = `Inkeys/Inkeys/Drawing/Draw3/`。行号仅用于定位。

---

## A. 输入链结构（原始事件 → ContactRecord → 建笔）

### A.1 总图（代码事实）

```
RTS 回调线程                      HWND owner 线程（drawpad 窗口）                绘制线程（DrawingController::Run）
StylusSyncPlugin::StylusDown/   WindowController::HandleWindowMessage
  Packets/StylusUp                WM_POINTER*  → HandlePointerContact
  DecodeSnapshot()                WM_MOUSE*    → MouseInputState (鼠标兼容)
        │                                  │
        └──────► ContactInputCoordinator::PublishDown/Move/Up/Cancelled ◄───────┘
                        (slot 池 + moodycamel 队列 + latest mailbox)
                                       │ TryDequeue / WaitDequeue（唯一消费者）
                                       ▼
                 DrainIngressBatch → processCommand → ContactAdmitted?
                   ├ 否：DiscardUntilTerminal（拒收触摸可登记光标）
                   ├ Selection：HandleSelectionDown（白板平移）
                   ├ 画布调试可视化模式：registerCanvasDebugProbe（不建笔）
                   └ initializeStroke → RuntimeStroke（建模/擦除/手掌/历史）
```

| 段 | 线程 | 位置 |
|---|---|---|
| RTS 采集、解码 | RTS 同步插件回调线程（RTS 自己的输入线程；插件用 FTM + `CallbackGate` 处理跨线程） | `D3/Draw3.RealtimeStylus.cpp:1139`（`StylusSyncPlugin`）、`:1279`（`StylusDown`）、`:1412`（`StylusUp`）、`:1535`（`Packets`）、`:1043–1111`（`DecodeSnapshot`） |
| WM_POINTER 采集、解码 | 被 `AttachExternal` 附着 HWND 的 owner 线程 | `D3/Draw3.WindowControl.cpp:3380–3604`（消息分派）、`:1446–1581`（`HandlePointerContact`） |
| 鼠标兼容 | 同上 owner 线程 | `D3/Draw3.MouseInput.h:43–160`（`MouseInputState` 模板） |
| 汇合点 | 生产者任意线程 → 单消费者 | `D3/Draw3.ContactInput.cppm:235–333`（`ContactInputCoordinator`，注释“协调 RTS 生产者与唯一绘制消费者”） |
| 消费、建笔 | 绘制线程 | `D3/Draw3.DrawingController.cpp:182–196`（`DrainIngressBatch`）、`:26747–26808`（`processCommand`）、`:25214`（`initializeStroke`） |

### A.2 ContactSnapshot / ContactRecord（`D3/Draw3.ContactInput.cppm:67–83`、`:120–164`）

`ContactSnapshot` 字段：`position`、`pressure`(-1 未知)、`tilt`、`orientation`、`isInvertedCursor`、`contactSize`(画布像素；未知 -1)、`rawContactSize`、`contactAreaUnits`(默认 `Missing`)、`qpc`(到达 QPC)、`phase`、`sequence`、`admissionRevision`、`source`(`SpeedEraser::InputSource`)。
`ContactRecord` 地址在协调器生命周期内稳定，字段为原子标量，读者用 `TryReadSnapshot(handle)` 取跨字段一致快照（`ContactInput.cppm:262`）。

### A.3 各段对 Host / DrawingController / HWND 的依赖（代码事实）

- **RTS**：`RealTimeStylusInput::Initialize(HWND, ContactInputCoordinator&, DrawingCursorEventSink* = nullptr, FailedCleanupSignal = {})`（`RealtimeStylus.cppm:42–44`）。依赖只有 HWND + 协调器；光标 sink 可空。但：
  - `put_HWND(window)` 绑定单个窗口（`RealtimeStylus.cpp:2874–2875`）。
  - **进程级全局** `rtsAttachedWindow`、`rtsDisplayRevision`（`RealtimeStylus.cpp:53–54`）；`DisplayPortraitRelativeToNative()` 用 `rtsAttachedWindow` 取显示器方向（`:57–68`）；`NotifyRtsDisplayChanged()` 全局递增修订（`:3182–3185`），由 Host 窗口过程在 `WM_DISPLAYCHANGE` 调用（`D3/Draw3.Host.cpp:4494`）。
  - Down 需先 `EnableContactPublication()` 才能发布（`RtsStartup.h` `ContactPublicationGate`；`RealtimeStylus.cpp:1198`、`:1385`）。
  - `SetAllTabletsMode(TRUE)`：同一实例同时收鼠标/笔/触摸（`:2887`）；鼠标在 RTS 下以 `TDK_Mouse` → `MouseLeft/Right` 发布（`:1021`、`:1378–1383`）。
- **WM_POINTER**：解析代码是 `WindowController` 的私有成员（`D3/Draw3.WindowControl.cppm:336–365` `PointerDevice/PointerContact/HandlePointerContact`）。前提：
  - `AttachExternal(hwnd)` 且 `HandleExternalMessage` 只处理 `window_ == window` 的消息（`WindowControl.cpp:1030–1037`）。
  - `SetInputCoordinator(&input)`（`:1783–1789`）；无协调器时 `HandlePointerContact` 直接吞掉（`:1477–1478`）。
  - `StartPointerInput()` → 经 owner 消息 `kMouseInputOwnerMessage` 设置 `pointerInputSelected_`、`mouseInput_.Start`，并调用 `RegisterPointerDeviceNotifications`、关闭系统 Pointer 反馈（`:1583–1589`、`:2985–3012`）。Down 还要求 `mouseInput_.Open()` 且晚于 `mouseStartTick_`（`:1479–1480`）。
  - 同一函数里耦合了产品副作用：`NotifyCanvasContactDown()`（Host 设为 `RequestWhiteboardMenuDismiss`，`Host.cpp:3310`）、`NotifyTouchContactBegin/End`（光标归属）、笔反馈/触觉 `NotifyPenFeedbackContact`、`PublishPenCursorSampleImpl`（`WindowControl.cpp:1397–1432`、`:1543–1580`）。
  - 触控板设备直接跳过（`source.kind == TouchPad` → return，`:1489`）。
- **Host**：`Host::Impl` 持有唯一 `ContactInputCoordinator input`（`Host.cpp:653`）、`RealTimeStylusInput stylus`（`:1346`）、`WindowController window`、`std::jthread drawingThread`（`:1370`）。启动顺序：`input.ResetForNextRun()`（`:3249`）→ `window.AttachExternal`（`:3272`）→ `SetInputCoordinator`（`:3311`）→ 起绘制线程并等 `graphicsReady`（`:3635`、`:3656`）→ `StartInputAndNavigation`（`:3699–3741`）。**输入后端在绘制线程 GPU 就绪之后才启动**。产品 Host 是单例（`D3/Draw3.Product.cpp` 的 `productHost`）。

---

## B. 接触尺寸、坐标系、单位与笔压

### B.1 WM_POINTER 三态（`D3/Draw3.WindowControl.cpp:1506–1534`、`D3/Draw3.MouseInput.h:190–221`）

| 状态 | 条件 | `contactAreaUnits` | `rawContactSize` | `contactSize` |
|---|---|---|---|---|
| 公式 E | `TOUCH_MASK_CONTACTAREA` 置位 && 设备有 HID 0x0D/0x48、0x49 usage（`contactAreaE`）&& `GetRawPointerDeviceData` 成功 && 结果有限正值 | `CanvasPixels` | HID 原值（设备原生方向） | `HID × displayRect跨度 / 逻辑跨度`，竖屏对调，输出屏幕水平×竖直 |
| `rcContactRaw` 回退 | 有 mask 但 E 不可用 | `CanvasPixels` | `rcContactRaw` 宽高（像素） | 同 raw（scale=1） |
| 本帧未报告 | mask 未置位或矩形非法 | `Missing` | -1 | -1 |

- 设备描述在首见设备时做一次（`PointerDeviceFor` `:1253–1310`、`DescribePointerContactArea` `:1312–1371`），`WM_DISPLAYCHANGE` 后标记 stale 重描述。
- **代码事实**：E 与 rcContactRaw 两路都写 `CanvasPixels`，快照里**不区分**走了哪条路径；`rawContactSize` 的含义随路径不同（HID 计数 vs 像素）。路径只在 `ContactArea` 日志通道里有 `path=hid-e|rcContactRaw|missing`（`:1518–1529`）。
- 笔不算面积（`contactSize` 保持未知）。

### B.2 RTS（`D3/Draw3.RealtimeStylus.cpp:526–560`、`:1078–1108`；`D3/Draw3.SpeedEraser.h:160–222`；`D3/Draw3.SpeedEraser.cpp` `ResolveContactLengthTransform/ConvertContactArea`）

- 每个 tablet context 建 decoder 时调用 `ResolveContactLengthTransform`，失败原因写入 `ContactLengthTransform.status`：`Missing`（无宽高属性）、`MissingAxis`、`InvalidAxisRange`、`InvalidSpanRange`、`InvalidPositionScale`、`InvalidDigitizerScale`、`ConversionNonFinite`。
- 逐包 `ConvertContactArea`：成功 → `CanvasPixels`；HID 还原值超出声明逻辑范围 → `OutsideMetrics`；非有限 → `ConversionNonFinite`。
- 只对 `deviceType == Touch` 换算；笔即使有宽高属性也只填 `rawContactSize`，`units` 保持 `Missing`（`:1086–1088`）。宽或高只有一个存在时 raw 部分填写、units=`Missing`。
- RTS 原值是 `HID / Cx`（C2.1 定稿），`rawContactSize` 记 RTS 包原值（不是 HID）。
- `ContactAreaReason` + `ContactAreaMetadataReason()` 把 units 映射到可显示原因；`ContactAreaUnitsName()` 给日志名（`SpeedEraser.h:167–225`）。
- 竖屏：decoder 建立时取 `DisplayPortraitRelativeToNative()`，输出统一屏幕水平×竖直（`:1092–1093`）；旋转后在下一次“无活动接触的落下”重建（`:1299`）。

### B.3 坐标系与单位（代码事实）

| 量 | RTS | WM_POINTER | 鼠标兼容 |
|---|---|---|---|
| position | `packetXY × sharedPositionScale`（`GetPacketDescriptionData` 首个 context 的倍率；日志注明 `canvasPx=packetXY*sharedPositionScale translationApplied=0`，`:3149`），即 RTS 绑定 HWND 的客户区像素 | `ptPixelLocationRaw − ClientToScreen(origin)`；笔用 HIMETRIC + `GetPointerDeviceRects` 浮点映射，1 px 偏差校验（`MouseInput.h:225–252`）→ 客户区像素 | 客户区像素 |
| contactSize | 画布像素（屏幕水平×竖直） | 画布像素（E 为映射显示矩形像素；回退为 rcContactRaw 像素） | 未知 |
| 像素性质 | 进程 `PerMonitorHighDPIAware`（`Inkeys/Inkeys.vcxproj:212` 等），均为物理像素，非 DIP、非 HIMETRIC | 同左 | 同左 |
| 物理换算 | 不在输入层。`PalmEraser::ResolveScale` 用 `SpeedEraser::DisplayScale` 得 mm/px（可信物理）或 DIP/px（估算，`estimated=true`）（`D3/Draw3.PalmEraser.cpp:33–49`） | 同左 | — |

`InputSource` 携带 `kind/recognition/contextId/cursorId/generation/mappedMonitor/mapped矩形`（`SpeedEraser.h:44–53`），物理标尺的前提是 `mappedMonitor` 等映射可信。

### B.4 笔压（代码事实）

- 已采集，仅笔：RTS `NormalizePressure(packet, metrics)`（`RealtimeStylus.cpp:1052–1059`）；WM_POINTER `PEN_MASK_PRESSURE` 有效时 `pressure/1024`，否则 -1（`MouseInput.h:165–168`，`WindowControl.cpp:1499`）。RTS 基础 XY 档（`RtsBasicXY`）不请求压力属性 → -1。
- 触摸、鼠标恒为 -1。倾角/方位同样仅笔采集。

---

## C. 现有“测量”类用法

### C.1 画布调试接触可视化（代码事实）

- 数据源：绘制线程内 `prepareCanvasDebug` 遍历活动 `RuntimeStroke`、手势接触与**探测接触** `debugProbeContacts`，对每个 handle `TryReadSnapshot` 后转 `CanvasDebug::ContactSample`（`D3/Draw3.DrawingController.cpp:24575–24651`、`:24677–24697`）。
- 可视化模式（`canvasDebugOptions_ == 3`）下 `processCommand` 把已准入的 Down 登记为 `CanvasDebugProbeContact`，**不建 RuntimeStroke**，注释明确“不会建模、绘制、擦除、触发手掌橡皮或写历史”（`:4872–4877`、`:24504–24531`、`:26789–26794`）；终态后 `Recycle`。
- 面积取 `snapshot.contactSize`（有限正值才显示）；手掌阈值 `PalmEraser::ThresholdAreaPixels(palmEraserOptions_, ResolveScale(canvasDebugDisplay, source))`；cm 标尺来自 `window_.SpeedEraserDisplayScaleSnapshot()`（`:24557–24572`、`:24627–24650`）。
- `CanvasDebug::ContactSample` 只有 `areaWidthPx/areaHeightPx`，**不带 `contactAreaUnits` 或原始值**（`D3/Draw3.CanvasDebug.cppm:35–70`）；`InputPath` 来自 `canvasDebugInputMode_`。
- 渲染：`CanvasDebug::Overlay` 纯 CPU 栅格化，由 `InkRenderer` GPU 合成（`CanvasDebug.cppm:16–17`）——即依赖 Host 运行 + 绘制线程 + 渲染器。

### C.2 手掌橡皮设置页（代码事实）

- 存在：`UI/Setting/Setting.Pages.cpp:849`（`RenderPalmEraser`），由 `UI/Setting/Setting.cpp:3862–3916` 驱动。
- 内容：开关、识别窗口、阈值百分比、适用工具、边擦边写、形状/定尺；预览卡片只按 `ThresholdAreaPixels` 画一个**静态矩形**（`Setting.Pages.cpp:918–970`），标尺取 `ProductHost().EraserDisplayScaleSnapshot()` + `ResolvePreviewScale`（`Setting.cpp:3866–3867`）。
- **没有实时触摸测量**，不接任何接触数据。

### C.3 OOBE / 校准（代码事实）

- `Inkeys/Inkeys/` 下全文搜索 `oobe`（不区分大小写）无结果；无 OOBE 目录或页面。
- “校准”仅见速度橡皮的手动表面尺寸（`ManualSurfaceCalibration`，`Setting.cpp:5257–5274`），为数值输入，不采集触摸。
- 11-26 调查用的独立 demo `ResTest/TouchContactProbe` **未导入本仓库**（`ResTest/` 下只有 `DirectInkPresenter`；C2.1 prd 明确“demo 不导入”）。

### C.4 设置窗口自身的触摸/笔输入

- **当前分支 `refactoring/draw` 上没有**：设置窗口未处理 `WM_POINTER`（`UI/Setting/` 内无 `GetPointerTouchInfo/RegisterTouchWindow`）。
- 该功能（`11-26-setting-pointer-input`，提交 `6cd14cad` 等）只在 `refactoring/drawpad-ui`（未合入本分支，领先 61 个提交）。其路径：`UI/Setting/Setting.PointerInput.{h,cpp}` → `Input/UiTouchRouting.h` 的 `Touch::DecodePointer`（Win8+ PointerMode；Win7 `RegisterTouchWindow` + WM_TOUCH）→ 单接触 `ContactArbiter` → ImGui IO。样本类型 `Input::UiPointer::Sample` 只有 `screen POINT / source / tick / contact`（`Input/UiPointerInput.h:16–27`），**不采集接触宽高、压力**；单接触、带 20 px 起始容差（`ContactSlopPixels`）。
- 早期合并调查已约束：“设置窗口的本地触摸／触笔滚动，也不要跟 Draw3 的画布输入路径一起搬迁”（`research/Inkeys-Draw3-与-Drawpad-UI-合并早期调查-2026-11-30.md:42`）。

---

## D. 注册/注销与排空

| 机制 | 位置 | 行为（代码事实） |
|---|---|---|
| RTS 挂接 | `RealtimeStylus.cpp:2755–2792`、`:2874–3030` | `InitializeWithFallback`：扩展属性 → 基础 XY；`put_HWND`、`SetAllTabletsMode`、`SetDesiredPacketDescription`、`AddStylusSyncPlugin`、`put_Enabled(TRUE)`；成功后 Host 再 `EnableContactPublication()`（`Host.cpp:3721`） |
| RTS 摘除 | `RealtimeStylus.cpp:3051–3103` | 先 `CloseCallbacks`（关门）→ `put_Enabled(FALSE)` 并核实 → `RemoveStylusSyncPlugin` → `DrainCallbacks` 等在途回调退栈 → `coordinator->CloseAllProducerContacts(qpc)` 把生产者持有的接触全部发 Cancelled → 释放 COM、`CoUninitialize`。停产未证实走 `FailUnprovenProducerStop` |
| WM_POINTER 启停 | `WindowControl.cpp:1583–1626`、`:2985–3022` | `StartPointerInput/StopPointerInput` 都走 `SetMouseCompatibilityEnabled`：跨线程时 `PostMessage` 到 owner 并等 5 s 事件；Stop 在 owner 上 `CloseAdmission`、恢复反馈、`CancelPointerContacts()`（每个在途接触发一次 Cancelled）、清设备表 |
| Host 停产 | `Host.cpp:3865–3883` `StopInputProducer` | `CloseInputAdmission` → `StopTouchpadNavigation` → `SetMouseCompatibilityEnabled(false)` → `stylus.Shutdown()` |
| 协调器准入 | `ContactInput.cpp:1056–1120` | `PublishDown` **不检查**准入，只在入口锁存 `admissionRevision`（`:829–830`）；绘制线程用 `ContactAdmitted(handle)`（revision 偶数且等于 Down 锁存值）判定，不准入则 `DiscardUntilTerminal`。`SetAdmissionBlocked/SetShortcutAdmissionBlocked/SetConsumerFatal` 翻转 revision 奇偶并发控制唤醒 |
| 关闭/排空 | `ContactInput.cpp:1127–1155`、`:1297–1340` | `CloseAllProducerContacts` 对 Producing/Quarantined 记录发 Cancelled；`ResetForNextRun` 清队列和全部 slot，**前提是所有生产者已停、消费者已 join** |
| 测试暂停点 | `ContactInput.cppm:188–193`、`:312–313` | `ContactClosePauseForTesting` + `PauseNextCloseAfterRouteClosedForTesting`：route 进入 Closing 后由测试线程放行（用于 `DrawingController.cpp:20217`、`:20389`、`:22512` 的竞态用例） |
| 工作区切换先关新 Down | `Product.h:38–40`、`Product.cpp:221–228`、`Host.cpp:4558–4580`、`:1803–1838` | `SetProductWorkspaceTransitionPending(epoch, pending, hostGeneration)` 置 `workspaceTransitionPending` → `RefreshPresentationInputGateLocked` 合成原因位 `1024u` → `input.SetAdmissionBlocked(true)`；只有同 Host 代次、同 epoch 能撤销 |

### D.1 脱离 Host 单独建输入源时的硬编码前提（代码事实）

1. **RTS 单实例假设**：`rtsAttachedWindow`/`rtsDisplayRevision` 是进程全局；第二个 `RealTimeStylusInput::Initialize` 会覆盖 `rtsAttachedWindow`，影响第一个实例的竖屏判定。`NotifyRtsDisplayChanged` 只由产品 Host 窗口过程调用。
2. **RTS 绑定单 HWND**：`put_HWND` 只收该窗口区域输入；产品 RTS 绑在 drawpad HWND。
3. **WM_POINTER 解析绑在 `WindowController`**：要获得 E/回退/未报告三态，目前只能实例化整个 `WindowController`（含光标、触觉、触控板 DM、鼠标兼容、Pen 反馈、`canvasContactDown` 回调）并 `AttachExternal` 到目标窗口；纯函数部分（`PointerInput::ContactAreaE/ResolveContactAreaScale/ContactArea/MapPosition/Pressure/Tilt`）在 `MouseInput.h` 可独立复用，但设备描述（`PointerDeviceFor/DescribePointerContactArea`）和 `DrawingPointerApi()` 是 `WindowControl.cpp` 内部私有。
4. **协调器容量与单消费者**：slot 数 = `RoundUp(2×(SM_MAXIMUMTOUCHES+2))`（`ContactInput.cpp:129–133`）；消费者必须 `Recycle` 终态记录，否则 slot 耗尽后 `PublishDown` 失败。导航历史、命令唤醒、帧等待等是为绘制线程设计的附带功能。
5. **鼠标兼容**固定 `kContext = 0xFFFFFFFE`（`MouseInput.h:136`），压力/面积恒未知。
6. 后端选择 `ResolveInputBackend/StartInputBackend/StartInputAndNavigation` 是纯模板（`RtsStartup.h:47–131`），可复用；但“只在 Host 启动时解析一次、不热切换”是既定合同（11-19 design）。

---

## E. 相关测试

| 测试 | 入口 | 覆盖 |
|---|---|---|
| `InkeysHeadlessTests/draw3_mouse_input_tests.cpp:329` `TestContactAreaFormulaE` | `InkeysHeadlessTests.exe`（全量；无单独开关） | RTS `ResolveContactLengthTransform/ConvertContactArea`（SP11、红外 18950/10660、无单位设备、缺失/非法量程）、WM_POINTER `ContactAreaE/ResolveContactAreaScale`（横/竖屏、0 跨度、0 原值） |
| 同文件 `:53–:505` | 同上 | `MouseInputState` 生命周期、准入/取消、捕获丢失、owner 停止交错、白板平移隔离、拒收光标 |
| `InkeysHeadlessTests/draw3_contact_tests.cpp:2486` `RunDraw3ContactInputTests` | 全量；`--draw3-contact-benchmark` 跑基准 | 协调器生命周期、唤醒、命令边界、页准入/隔离（`:952`）、Closing 竞态（`:1005`）、导航历史、拒收光标观察、触控板 ingress 隔离 |
| `InkeysHeadlessTests/draw3_rts_startup_tests.cpp` | 全量 | 后端解析、回退顺序、HRESULT→鼠标回退、触控板入口 |
| `InkeysHeadlessTests/palm_eraser_tests.cpp` | `--palm-eraser-only` | 手掌阈值、识别窗口、续接复制 |
| `InkeysHeadlessTests/canvas_debug_tests.cpp` | `--canvas-debug-only` | 画布调试纯 CPU 部分 |
| `D3/Draw3.DrawingController.cpp:11300` `RunSingleTouchReconnectAdmissionProductionProbe`、`:11403` `RunReconnectContactIdentityProductionProbe`、`:11244` 独立触摸丢弃身份 | `Inkeys.exe --draw3-control-fence-test`（`IdtMain.cpp:2302`，聚合于 `DrawingController.cpp:14724–14738`，含 `RunHostWorkspaceTransitionInputProductionProbe` `Host.cpp:4630`） | 断触接续匹配、准入、工作区切换先关 Down |
| `RunPalmEraserProductionProbe`（`DrawingController.cpp:11578`） | `Inkeys.exe --draw3-palm-eraser-test`（`IdtMain.cpp:2153`） | 手掌与真实协调器、contactSize 注入 |
| `D3/Draw3.HiddenWindowTest.cpp` | `--draw3-hidden-test` / `--draw3-eraser-hidden-test`（`IdtMain.cpp:2328–2336`），需要窗口 | 通过 `kDraw3HiddenTestContactMessage` → `Host::PublishHiddenTestContact`（`Host.cpp:4238`）直接向协调器注入合成快照，**绕过 RTS/WM_POINTER 解码**；`SetHiddenTestContactArea` 注入面积（`HiddenWindowTest.cpp:2617–2805`） |

注意（代码事实）：
- headless 工程只编译 `Draw3.ContactInput.*`、`SpeedEraser.cpp`、`PalmEraser.cpp`（`InkeysHeadlessTests.vcxproj:139–140,260–261`），宏为 `DRAW3_CONTACT_TESTING`。`Draw3.RealtimeStylus.cpp` 与 `Draw3.WindowControl.cpp` 不在 headless 工程中。
- `RealtimeStylus.cppm:67–132` 的 `DRAW3_TESTING` 测试函数（`DecodeRtsContextForTesting` 等）在产品/headless 工程中**无调用方**；只有旧副本 `inkStrokeModelerTestTests/contact_input_tests.cpp:596–668` 针对 `inkStrokeModelerTest/draw3/realtime_stylus.cpp`（另一份拷贝）调用。
- 无任何测试覆盖 `HandlePointerContact` 的真实消息路径（需窗口与设备）；C2.1 记录 WM_POINTER 路径未在本机实测，登记到最终集成。

---

## F. Trellis 历史中的相关约束

- `archive/2026-11/11-30-rts-pointer-contact-area-e/prd.md`（C2.1）：E 公式定稿；“只修倍率”，占位小值判无效、落下过程过滤、多指手掌拟合、阈值调整均不做；Win7 RTS 与 WM_POINTER 实机、红外、竖屏留最终集成。
- `archive/2026-11/11-26-rts-contact-probe-v3/findings.md:45`：部分固件的特殊值（红外 HID 15/30/70 最小档、设备 11 恒 HID 10、大屏 2 仅 34/3400 两档）应视为“无有效尺寸”，但**当前生产代码未做此判定**（仍为 `CanvasPixels`）；`prd.md:85` 记录红外落下前 ~45–550 ms 面积跳动，是固件测量过程。
- `archive/2026-11/11-26-investigate-rts-contact-area/prd.md:44`：当时的测量程序是独立 Win32/GDI+ demo，不改 Inkeys 输入实现。
- `11-19-draw3-input-backends`（活动任务）`design.md:5`：后端只在 Host 启动时解析一次、运行期不热切换；`prd.md:21`：沿用现有 HWND、协调器与呈现架构，不做第三步多窗口重构。
- Spec：`.trellis/spec/native-desktop/input-and-ink.md:168`（Pointer producer 合同）、`:311`（“Touch contact size — formula E”场景）、`:225`（橡皮 DIP 与接触面积辅助）。
- 以上历史文档中**未找到**关于“测量宿主”或“输入脱离绘制会话复用”的既有设计。

---

## 对 C3 输入封装的启示

### 代码事实小结

1. 采集与换算已与绘制解耦到快照层：`ContactSnapshot` 已携带位置、`contactSize`、`rawContactSize`、`contactAreaUnits`、`pressure`、`source`；E/回退/未报告与 RTS 无效原因都在**生产者侧**算完。
2. 可视化模式探测接触（`registerCanvasDebugProbe`）已是“消费但不建笔”的先例，但它活在绘制线程内，依赖 Host + DrawingController + 渲染器。
3. 生产者的 HWND 绑定是硬的：RTS `put_HWND` 单窗口 + 进程全局；WM_POINTER 只解析附着 HWND 的消息，且解析逻辑嵌在 `WindowController` 中。
4. 手掌设置页存在但无实时测量；OOBE 不存在；设置窗口的指针路由只在 `drawpad-ui` 分支，且只给位置。
5. 快照不标明 E 与 rcContactRaw 哪条路径；`rawContactSize` 单位随路径变化；画布调试样本丢失 units。
6. 协调器 `PublishDown` 不看准入，准入由消费者判；`CloseAllProducerContacts` / `CancelPointerContacts` 能保证每个在途接触只发一次 Cancelled。

### 建议（非代码事实，供规划参考）

- **可完全复用**：`ContactSnapshot` 字段语义与 `ContactAreaUnits`/`ContactAreaReason`；`MouseInput.h` 中 `PointerInput::*` 纯函数；`SpeedEraser::ResolveContactLengthTransform/ConvertContactArea`；`PalmEraser::ResolveScale/ThresholdAreaPixels`（给测量结果标“像素 vs mm vs DIP 估算”）；`ContactInputCoordinator` 本身（新建独立实例，由测量消费者 `TryDequeue → TryReadSnapshot → Recycle`）。
- **需要抽出**：WM_POINTER 的设备描述 + 单包解码（`PointerDeviceFor/DescribePointerContactArea/HandlePointerContact` 中 1483–1534 的计算部分）成可被非 `WindowController` 窗口调用的单元，把产品副作用（菜单收起、光标、触觉、笔反馈）留在 `WindowController`；RTS 的 `rtsAttachedWindow` 改为实例级或明确“同一时刻仅一个 RTS 实例”的合同。
- **风险点**：
  - 线程：RTS 回调在其内部线程，WM_POINTER 在目标 HWND owner 线程（设置窗口为独立线程）；ImGui 侧只能读快照，不能在回调里做业务。
  - RTS 单实例/多实例：产品 Host 运行时再建第二个 RTS 实例，全局变量与 Wisptis 行为未验证；Win7 只能走 RTS（或鼠标），测量区若在设置窗口需要绑定设置窗口 HWND。
  - 路由并存：产品 drawpad 与测量窗口同时存在时，系统按命中窗口投递 WM_POINTER/RTS；需确认测量区覆盖下产品画布收不到 Down（RTS 绑全屏 drawpad 时的命中行为未在代码中验证）。若反过来复用产品 Host 的协调器，则必须靠准入门（类似 `SetProductWorkspaceTransitionPending` 的独立原因位）+ 消费者侧拒收，而不是生产者侧过滤，否则会与真实画布争 Down。
  - 排空：独立协调器在关闭时须“先停生产者（RTS Shutdown / Pointer Stop）→ 生产者 Close 发 Cancelled → 消费者读到终态并 Recycle”，与 Host 的既有顺序一致；`ResetForNextRun` 只能在两侧都停后调用。
  - 质量：红外等固件的占位小值、落下跳动目前不在生产判定内，测量 UI 若直接显示会出现“有效但不可信”的数值。
- **C3 是否接入真实页面**：事实层面 OOBE 不存在、手掌页没有测量区、设置窗口指针路由不在本分支（且合并调查要求设置输入不随 Draw3 迁移）。据此，C3 交付“测量能力 + 无界面用例（可用 headless 的合成快照驱动独立协调器，加一个需窗口的隐藏测试验证注销/排空/不串写）”有依据；接入真实 OOBE/手掌页需等 `drawpad-ui` 合入后另立任务。这一判断需由用户确认。

## Caveats / Not Found

- RTS 同步插件回调所在线程按 RTS 平台语义判断（代码以 FTM/`CallbackGate` 为跨线程设计），未在代码中找到显式线程注释。
- RTS 绑定全屏 drawpad 时，其他窗口（设置窗口）覆盖区域的输入是否仍投递给 drawpad RTS，代码中没有依据，需要实机验证。
- 未逐行审阅 `DrawingController::initializeStroke` 内手掌/速度橡皮对 `contactSize` 的全部用法，仅确认入口 `ContactAreaFromSnapshot`（`DrawingController.cpp:4532–4536`）与 `PalmEraser::State::Observe` 只接受 `CanvasPixels`（`PalmEraser.cpp:157–177`）。
- `refactoring/drawpad-ui` 的设置指针代码只读取了头文件与 grep 结果，未完整审阅。
