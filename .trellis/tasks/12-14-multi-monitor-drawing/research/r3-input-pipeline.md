# Research: 绘图输入管线（多显示器绘图 r3）

- **Query**: 为“鼠标跨屏绘制 / 每屏绘图”规划，梳理 Draw3 输入后端、坐标换算、接触生命周期、Capture、RTS 跨屏、光标与第二屏触摸的现状。
- **Scope**: internal（代码 + spec + 归档任务）；外部 Win32 行为只按常识标注，未联网核实
- **Date**: 2026-12-14
- 路径前缀：`Draw3/` = `Inkeys/Inkeys/Drawing/Draw3/`

---

## 0. 关键结论（先读）

1. **当前只有一个输入目标 HWND。** `WindowController` 只处理 `window_` 这一个 HWND 的消息，其它 HWND 一律 `DefWindowProcW`（`Draw3/Draw3.WindowControl.cpp:1144-1151`）。RTS 只 `put_HWND` 一次（`Draw3.RealtimeStylus.cpp:2895`），Pointer 和鼠标兼容也挂在同一个 `WindowController` 上。换窗（桌面↔白板）要先停掉全部生产者，再 `RetargetExternal`，然后重启（`Draw3.Host.cpp:5162-5185`，spec `draw3-integration.md:1063-1070`）。
2. **画布坐标就是绑定窗口的客户区物理像素。** 白板会再加 Down 时锁存的 viewport 偏移，桌面的 viewport 为 0。DPI 只影响工具尺寸，不进入坐标换算（`Draw3.Environments.cppm:979-989` 注释“输入已是客户区设备像素，DPI 只影响工具尺寸”）。输入链路里没有任何虚拟桌面原点（`SM_XVIRTUALSCREEN` 等）的处理，Draw3 内零引用。
3. **“WM_POINTER 下的鼠标”和“鼠标兼容模式”走的是同一个生产者** `HandleCompatibilityMouse`：Pointer 后端不调 `EnableMouseInPointer`，鼠标仍经 `WM_MOUSE*` 进入。这条路径**已经在 Down 时 `SetCapture`**（`WindowControl.cpp:1844-1850`），并保留**带符号的客户区坐标**。所以拖出窗口后，坐标会继续以“相对主画布客户区”的形式落到画布外：墨迹在逻辑上继续延伸，但渲染时被裁剪，看不到。
4. **一旦丢失捕获，整笔墨迹会被丢弃。** `WM_CAPTURECHANGED` 会触发 `CancelMouseInput(captureLost)` 发布 Cancelled（`WindowControl.cpp:3600-3607`）；Pointer 的 `WM_POINTERCAPTURECHANGED` 同样发布 Cancelled（`:3504-3518`）。绘制线程对 Cancelled 的处理是“已出墨的接触被取消时整笔不入库”（`DrawingController.cpp:28418-28424`）。
5. **笔画级状态在 Down 时锁存到每个 contact 对应的 `RuntimeStroke`**：样式与笔宽上下文、显示标尺、viewport、工具、橡皮配置、手掌和停留纠正（`DrawingController.cpp:4321-4424`、`27555-27620`）。显示标尺和笔宽 DPI 只取 Host 当前目标 HWND 所在的**单个**显示器（`Draw3.Host.cpp:3523-3534`、`3599-3627`）。

---

## 1. 输入后端：选择、绑定窗口、线程

### 1.1 后端选择

| 项 | 位置 | 要点 |
|---|---|---|
| 枚举 | `Draw3.RtsStartup.h:12-17` | `InputPreference{Automatic,RealTimeStylus,Pointer,MouseCompatibility}`；`HostInputMode{Disabled,RtsExtended,RtsBasicXY,Win32Mouse,Pointer}` |
| 解析 | `Draw3.RtsStartup.h:47-64` | 手选优先（手选 Pointer 但系统低于 6.2 时改用 RTS）。自动模式下：大屏→RTS；Win8.1 和 Win10（build<22000）→Pointer；其余→RTS |
| 回退链 | `Draw3.RtsStartup.h:95-119` | 先试解析结果，失败后按 RTS→Pointer→Mouse 依次尝试（跳过已试项） |
| 只在 Host 启动时解析一次 | `Draw3.Host.cpp:4215-4222`；spec `input-and-ink.md:165` | 偏好来自设置（`options.inputPreference`、`largeScreenTouchMode`），运行期修改到下次启动才生效 |
| 三个尝试回调 | `Draw3.Host.cpp:4769-4833` | Pointer=`window.StartPointerInput()`；RTS=`stylus.Initialize(hwnd,input,&window,...)` 后 `EnableContactPublication()`；Mouse=`window.SetMouseCompatibilityEnabled(true)` |
| 触控板入口 | `Draw3.RtsStartup.h:77-84`，`WindowControl.cpp:3388-3418` | Pointer 后端→DirectManipulation；Win11+RTS→窗口级触控板注册 + Interaction Context；只用于白板平移，不产生墨迹 |

### 1.2 RTS

- 创建与绑定：`CoCreateInstance(RealTimeStylus)` → `put_HWND(window)` → `SetAllTabletsMode(TRUE)`（同时接收鼠标、笔、触摸）→ `SetDesiredPacketDescription` → `put_MultiTouchEnabled(TRUE)` → `put_Enabled(TRUE)`（`Draw3.RealtimeStylus.cpp:2879-3050`）。
- 没有设置 `put_WindowInputRectangle`（在本文件中 grep 无结果），即使用 RTS 默认的输入矩形。
- 回调：`IStylusSyncPlugin` 的 `StylusDown/Packets/StylusUp` 等。Down 发布在 `:1340-1404`；鼠标的 tablet context（`TDK_Mouse`→`MouseLeft`，`:1020`）在 Down 时用 `GetAsyncKeyState` 区分左右键（`:1389-1395`）。回调运行在 RTS 内部线程，不是窗口线程（按 Win32 RTS 常识，代码中无注释说明）。
- RTS 自己的光标反馈只处理 Pen（`PublishPenCursor` 判断 `deviceType != Pen` 后直接 return，`:1812-1830`）。RTS 模式下的鼠标光标样本来自窗口的 `WM_MOUSEMOVE`（见 §6）。
- 多实例的先例：测量会话可以在另一个窗口上另建 RTS 实例，与产品 RTS 共存（spec `input-and-ink.md:834-836`、`858`）。RTS 的方向判定已改为按实例绑定的窗口进行（`Draw3.RealtimeStylus.cpp:1037-1038`）。

### 1.3 WM_POINTER（仅 Pen/Touch）

- 启动：`StartPointerInput()` 动态解析 API 后置 `pointerStartRequested_`，再调用 `SetMouseCompatibilityEnabled(true)`（`WindowControl.cpp:1744-1751`）。owner 线程在 `kMouseInputStart` 中设置 `pointerInputSelected_` 并关闭系统反馈（`:3327-3347`）。
- 消息处理：`WM_POINTERENTER/UPDATE/DOWN/UP` 由 `:3739-3975` 处理，`HandlePointerContact` 在 `:1605-1742`。只处理 `PT_PEN/PT_TOUCH`，`TouchPad` 来源直接忽略（`:1646`）。已接管的笔或触摸序列返回 0，不交给默认处理（`:3971-3973`），避免被提升成鼠标消息。
- 设备缓存：`PointerDeviceFor` 每个 `sourceDevice` 分配一个 `contextId`（`++nextPointerContext_`，`:1439`），读取 `GetPointerDeviceRects`，并记录 `mappedMonitor/mappedLeft/Top/Width/Height`（`:1453-1473`）。`WM_DISPLAYCHANGE` 只把设备标为 stale，下一包时重新描述（`:4089-4093`）。
- 不调用 `EnableMouseInPointer`（spec `input-and-ink.md:168`）。

### 1.4 鼠标兼容（Win32Mouse），也是 Pointer 模式下的鼠标

- 同一入口：`mouseCompatibilitySelected_` 为真时（Win32Mouse 和 Pointer 后端都会置真），`WM_L/RBUTTONDOWN/UP`、`WM_MOUSEMOVE` 进入 `HandleCompatibilityMouse`（`WindowControl.cpp:3575-3599`）。Pointer 后端额外按提升签名和 `IMDT_TOUCH/IMDT_PEN` 剔除提升消息（`:3589-3596`）。
- 状态机：`Detail::MouseInputState`（`Draw3.MouseInput.h:69-186`）。左右键只保留一条活动流（`:95-96`）。Move 时若缺少按键位、准入关闭或处于选择模式，收为 Cancelled（`:129-138`）。
- RTS 模式下的 `WM_MOUSE*` 只发布光标样本，不发布绘制 contact（`WindowControl.cpp:4101-4305`，spec `input-and-ink.md:19`）。

### 1.5 消息入口与线程

- 消息链：`DrawpadMsgCallback`（`Draw3.Product.cpp:522-525`）→ `EnvironmentTargetMsgCallback`（`:493-520`）→ `ForwardProductMessage`（`:285-299`，持 `productCallMutex`）→ `Host::ForwardMessage`（`Draw3.Host.cpp:5710-5735`，只对当前目标的 primary/auxiliary HWND 处理显示消息）→ `WindowController::HandleExternalMessage`（只处理 `window_`）。
- 线程分工：
  - **窗口线程**：Window Service 线程，同时拥有其它 overlay 窗口（`WindowControl.cpp:4011-4013` 注释）。Pointer 与鼠标 producer 在这里运行，`SetCapture`、`ClientToScreen` 也在这里。
  - **RTS 回调线程**：RTS 内部线程。
  - **绘制线程**：`Host` 的 `drawingThread`（`Draw3.Host.cpp:4601`），唯一的 Coordinator 消费者。
  - **输入 owner 线程**：调用 `Host::Start` 的线程（`inputOwnerThread=GetCurrentThreadId()`，`Draw3.Host.cpp:4189`），负责 RTS/COM 启停（spec `draw3-integration.md:1068`）。
- 每个 HWND 的附着状态：`BindExternalWindow` 安装 `MicrosoftTabletPenServiceProperty`，设置 `window_`、`size_` 和若干 owner 事件（`WindowControl.cpp:1000-1085`）。`WindowController` 内只有一套 `pointerContacts_/mouseInput_/penCursorSample_/mouseCursorSample_/size_`（`Draw3.WindowControl.cppm:407-601`）。

---

## 2. 坐标管线

### 2.1 各后端从原始坐标到 `ContactSnapshot.position`（绑定窗口客户区物理像素）

| 后端 | 原始量 | 换算 | 位置 |
|---|---|---|---|
| RTS | 包内 X/Y（相对窗口的 HIMETRIC ink 坐标） | `packet[X] * positionScaleX`。倍率来自 `GetPacketDescriptionData` 的 scale，取第一个 context 后所有 decoder 共用 | `Draw3.RealtimeStylus.cpp:1050-1051`、`1922-1947`、`1974-1989` |
| Pointer Pen | `ptHimetricLocationRaw`，加上 `GetPointerDeviceRects` 得到的 device/display 矩形 | HIMETRIC 按仿射映射到屏幕像素，与 `ptPixelLocationRaw` 相差超过 1 px 则改用像素值；最后减去 `ClientToScreen(window,{0,0})` 得到的原点 | `Draw3.MouseInput.h:251-278`，调用 `WindowControl.cpp:1637-1654` |
| Pointer Touch | `ptPixelLocationRaw`（屏幕像素，带符号） | 减去客户区原点（不传 device/display 矩形） | 同上 |
| 鼠标兼容 | `WM_*` 的 lParam | `GET_X/Y_LPARAM` 得到带符号的客户区坐标，不做其它换算 | `WindowControl.cpp:1836-1837` |
| RTS 模式下的鼠标光标 | `WM_MOUSEMOVE` lParam | 同上，只用于光标 | `:4144-4145`、`4287-4297` |

- 进程 DPI 感知为 `PerMonitorHighDPIAware`（`Inkeys/Inkeys.vcxproj:212` 等），所有坐标都是物理像素，没有被系统虚拟化。
- 坐标有效性只检查“有限值且在 `LONG` 范围内”（`Draw3.ContactInput.cpp:99-108`），**不会把坐标夹到客户区内**，负值或超出窗口宽高的值都会原样进入模型。
- 虚拟桌面原点：Draw3 输入层不引用 `SM_XVIRTUALSCREEN` 或 `Display::Snapshot::virtualBounds`。负坐标的显示器只会体现为 `ClientToScreen` 原点或 lParam 的符号，不需要额外处理，也没有额外处理。

### 2.2 进入画布与文档

- Down 时调用 `RefreshCanvasBinding(ProductTargetScale(downVisualStyle))`，再用 `HitCanvasView(SceneTarget, down.position)` 锁存 `runtime->viewport`（`DrawingController.cpp:27562-27569`）。
- `HitCanvasView` 永远返回 `canvasViews.front()`（`Draw3.Environments.cppm:973-976`）。`PresentationTarget::canvasViews` 是 `std::vector<CanvasView>{1}`（`:926-933`），spec 明确“本期只有一个 CanvasView”（`draw3-integration.md:1063`）。
- 活动笔画的点（`ActiveStroke::realPoints/predictedPoints`）都在目标客户区像素空间。定稿时 `FinalizeStoredStroke` 加上 Down 时的 viewport，转成 world/content 坐标（`Draw3.StrokeGeometry.cpp:929-943` → `TargetPointToContent`，`Draw3.Environments.cppm:979-989`）。桌面 viewport 为 0，所以**桌面的 world 坐标 = 主画布客户区像素**。
- `ViewTransform{clientOriginOnScreen, viewportOffset, dpiScale}` 由 `UpdateCanvasViewBinding` 写入（`Draw3.Environments.cppm:670-681`、`935-971`），原点来自 `ClientToScreen(primary)`（`DrawingController.cpp:24071-24089`）。屏幕原点只在形状 UI 快照与控件障碍物换算中使用（`Draw3.ShapeRuntimeActions.inl:16-17`，`Draw3.ShapeEditorLayer.inl:225`）。

### 2.3 DPI 与尺寸

- 笔宽：`CanvasDiameterForTool` 调用 `PenWidth::CanvasWidthPx(diameterDip, visualStyle.penWidthContext)`（`DrawingController.cpp:332-342`）。`ProductTargetScale` 等于 `PenWidth::SystemScale(context)`（`:429-432`）。Context 中的 `effectiveDpi/pixelWidth/Height` 由 Host 的 `PumpDisplayScale` 按 `MonitorFromWindow(ActiveEnvironmentTarget().primary)` 发布（`Draw3.Host.cpp:3599-3627`）。
- 橡皮、手掌、停留纠正、识别使用的显示标尺 `SpeedEraser::DisplayScale` 同样来自这**一个**显示器：`monitor/dipPerPixel/cmPerPixel/pixelWidth/desktopLeft/logicalOutputKnown`（`Draw3.Host.cpp:3513-3598`）。其中 `logicalOutputKnown` 要求客户区完全落在该显示器内（`:3546-3548`）。
- 在 Down 时锁存：样式和 penWidthContext 见 `CaptureProductStrokeStyle`（`DrawingController.cpp:4636-4641`，注释“活动笔划仅在 Down 捕获一次；换屏不能修改这份样式或已有物理几何”）；显示标尺见 `runtime->speedEraserDisplayScale = batchSpeedEraserDisplayScale`（`:27570`）。spec `pen-width.md`：“Down捕获style/context，活动笔迹不被下一代状态改变”。

---

## 3. 接触生命周期

### 3.1 数据结构（`Draw3.ContactInput.cppm`）

- `InputDeviceType{Touch,Pen,MouseLeft,MouseRight}`（`:27-33`）；`ContactPhase{Down,Move,Up,Cancelled}`（`:47-53`）。
- `ContactSnapshot`（`:68-88`）字段：position、pressure、tilt、orientation、isInvertedCursor、contactSize/rawContactSize/units/path、qpc、phase、sequence、`admissionRevision`、`source`（`SpeedEraser::InputSource`，含 kind/recognition/contextId/cursorId/generation/mappedMonitor 和映射矩形，见 `Draw3.SpeedEraser.h:43-52`）、`windowCancel`。
- `ContactRecord` 以 `(tabletContextId, contactId)` 作为生产键（`Draw3.ContactInput.cpp:287`、`550-565`），每条记录有 generation。`ContactHandle{record,generation}`。
- `ContactInputCoordinator`（`:247-360`）：
  - `PublishDown`：可靠发布，入阻塞队列。
  - `PublishMove`：只覆盖最新值，写争用时可以丢弃。
  - `PublishUp/PublishCancelled`：可靠发布不可逆终态。
  - 绘制线程用 `TryDequeue/WaitDequeue` 取 Down，用 `TryReadSnapshot` 读最新快照。
  - 其它接口：`DiscardUntilTerminal`（拒收后跟踪到终态）、`MarkRouted`（被控件认领）、`RequestRoutedCancel`、`CloseAllProducerContacts`、准入门（基础、换窗、快捷键）。

### 3.2 各后端的键

| 后端 | tabletContextId | contactId |
|---|---|---|
| RTS | `stylusInfo->tcid` | `stylusInfo->cid`（`Draw3.RealtimeStylus.cpp:1402`） |
| Pointer | 每个 sourceDevice 一个递增的 `source.contextId`（`WindowControl.cpp:1439`） | `pointerId`（`:1707`） |
| 鼠标兼容 | 固定 `0xFFFFFFFE`（`Draw3.MouseInput.h:162`） | 每次 Down 递增（`:104`） |

### 3.3 绘制线程的处理（`DrawingController::Run`，`DrawingController.cpp:24301` 起）

- **Down 准入**（约 `:26960-27620`）：
  - Pen/Mouse 落下会停止画布导航（`:27014-27022`）。Touch 先在 `touchContacts` 注册（`:27023-27034`）。
  - 批次锁存（`:27035-27069`）：工具、`downVisualStyle`、橡皮模式、`batchSpeedEraserDisplayScale`、DeviceMode、面积开关、橡皮输入与策略。与仍活动的同批 contact 重叠时沿用该 contact 的值。
  - 多指准入（`:27499-27515`）和手掌判定（`:27523-27536`）之后，`acquireStroke()` 取一个 `RuntimeStroke` 并逐项初始化（`:27538-27620`）。
- **`RuntimeStroke`（每 contact 一个，`:4321-4424`）**：
  - `stroke`（ActiveStroke：模型、real/predicted 点、L0 点）、`shape`、`viewport`、owner workspace/page GUID、`handle`、`selectedTool/tool`。
  - 样式与橡皮：`visualStyle`（含 widthDip 与 penWidthContext）、`eraserWidthMode`、`suppressPressure`、`speedEraserDisplayScale`、`palm`、`speedEraserDeviceMode`、`speedEraserOc/eraserSize/eraserInputs/resolvedEraser`。
  - 识别与停留：识别结束代次、`dwell`/`dwellDevice`/`dwellEligible`。
  - 续接与激光：断触续接相关字段、激光粒子状态。
  - 即“笔画级状态”全部挂在每个 contact 的 runtime 上，同批共享的是锁存来源。
- **Move/终态消费**：`consumeLatestSnapshot`（`:28032-28110`）按 sequence 去重。依次执行：`CaptureInputSample` 记录物理流 → 停留判定 `dwell.Observe(x,y,t)`（`:28060-28062`）→ 终态时记录识别边界（`:28064-28069`）→ 手掌观察 → 形状原始端点（`:28101-28110`）→ 速度与模型输入。坐标全程是目标像素。
- **终态**：`runtime.ended=true; runtime.cancelled = (phase==Cancelled)`。“已出墨的接触被取消时整笔不入库”（`:28418-28424`）。`FinishPointerContact` 的注释也写着“取消按下中的接触（整笔不入库）”（`WindowControl.cpp:1562`）。
- **抬笔收尾（C2.4）**：普通笔和硬笔抬笔时只发抬笔点的 `kMove`，不发 `kUp`。运动中抬笔时补一段“模型笔尖→抬笔点”的追赶段，先缓存在 `terminalContinuation`，确认不接续后再并入（spec `native/runtime-and-rendering.md:431-447`；定稿逻辑见 `Draw3.StrokeGeometry.cpp:945-956`）。
- **断触续接**：Touch，以及倒转后实际工具为 Eraser 的 Pen。物理 Up 后有 80 ms 窗口，期间先冻结状态，等待新 Down 接续（spec `runtime-and-rendering.md:531-550`）。
- **预测**：每个 ActiveStroke 有自己的 `predictedPoints`，模式为 `InkPredictionMode{Disabled,StrokeEnd,Kalman}`（`Draw3.InkPrediction.cppm:33`），在目标像素空间里外推。
- **形状识别来源**：每笔入历史时，把 `CaptureShapeRecognitionScale(runtime.speedEraserDisplayScale, DownSnapshot().source)` 旁挂到页运行态（`DrawingController.cpp:6588-6603`）。其中 `mapped` 要求 source 的映射显示器等于标尺的 monitor（`Draw3.ShapeRecognition.cpp:1335-1373`）。多笔识别要求全组的显示器与显示代次一致（spec `draw3-integration.md:313`）。
- **停留纠正**：`ArmRuntimeDwell` 在 Down 时按 `runtime.speedEraserDisplayScale` 把 DIP 阈值换算成目标像素（`DrawingController.cpp:6076-6103`）。

---

## 4. Capture 现状，以及拖出主画布 / 主显示器时会发生什么

| 后端 | 现状 | 证据 |
|---|---|---|
| 鼠标兼容 / Pointer 模式的鼠标 | Down 被准入后 `SetCapture(window)`，读回失败则 `CaptureLost`；`!Active()` 时 `ReleaseMouseCapture` | `WindowControl.cpp:1844-1859`、`1806-1812` |
| 同上：失去捕获 | `WM_CAPTURECHANGED`（lParam≠自身）、`WM_CANCELMODE`、`WM_KILLFOCUS`、隐藏、失活、销毁 → `CancelMouseInput` → Cancelled，整笔丢弃 | `:3600-3607`；`MouseInput.h:148-154` |
| 同上：MouseLeave | 不算终态，只清除光标样本，并让 `mouseCanvasExitRevision_` 自增（取消鼠标橡皮悬停视觉） | `WindowControl.cpp:4307-4332`；`DrawingController.cpp:28966-28970`；spec `input-and-ink.md:134` |
| RTS 桌面模式的鼠标 | 窗口**不** `SetCapture`，只在白板工作区才对真实鼠标 Down 调 `SetCapture`（失败时 `RequestRoutedCancel(mouseOnly)`），由 RTS 提供唯一的鼠标 contact 流 | `WindowControl.cpp:4119-4134` |
| Pointer Pen/Touch | 不显式 `SetPointerCapture`，依赖系统对 Pen/Touch 的隐式指针捕获。`WM_POINTERCAPTURECHANGED` 发布 Cancelled 并标记 `windowCancel` | `WindowControl.cpp:3504-3518`；Window Service 注释“Pointer 隐式捕获仍会递交按住中的 Move”（`Window/Window.cpp:4633`） |
| Window Service | 画布撤下或转为穿透时，同步发送 `WM_CANCELMODE` 并 `ReleaseCapture` | `Window/Window.cpp:4630-4646` |

**今天拖出主画布或主显示器的结果（推断，依据上表与 §2，未实机）：**

- **鼠标兼容 / Pointer 模式的鼠标**：捕获仍在，`WM_MOUSEMOVE` 继续带着超出范围的带符号客户区坐标送达。笔画在逻辑上延伸到窗口之外，渲染和脏区被 `ClampRectToCanvas(..., width, height)` 裁剪（例如 `DrawingController.cpp:9169`、`35565`），所以屏外部分看不到。抬笔后 world 坐标包含屏外点，存储侧是否裁剪**本次未核实**。自绘光标也在窗口之外（§6）。
- **RTS 鼠标**：用户反馈“没有问题”，说明 RTS 会继续投递窗口外的包（坐标同样是相对窗口的值乘倍率）。代码对这种情况没有专门处理。离开窗口后 `WM_MOUSELEAVE` 会清掉鼠标光标样本。
- **Pointer Pen**：例如映射到整个桌面的外接数位板。隐式捕获下仍由落笔窗口接收，`ptPixelLocationRaw` 减原点后得到窗口外坐标。`MapPosition` 的 HIMETRIC 仿射只在原始像素落在该设备 displayRect 内时才采用（`MouseInput.h:255-276`），否则使用整数像素。

---

## 5. RTS 与多显示器

- RTS 只绑定一个 HWND，坐标是相对该窗口的 ink 坐标乘以单一倍率（§2.1），不涉及虚拟桌面。
- 触摸屏或屏幕笔映射到第二块显示器时，落点在主画布窗口之外，RTS 收不到。该行为按 RTS 窗口输入矩形的常识推断，本次未实测。
- 来源映射：`ReadPointerSources` 为每个 pointer 设备记录 `mappedMonitor` 与屏幕矩形（`Draw3.RealtimeStylus.cpp:459-487`），`SourceForCursor` 填入 `snapshot.source`（`:956-963`、`1378`）。它被识别、橡皮、手掌用来判断“输入映射到的显示器是否就是画布显示器”（`Draw3.SpeedEraser.cpp:323-324`，`Draw3.ShapeRecognition.cpp:1357-1359`）。这是现有代码里唯一与“输入属于哪个显示器”相关的数据。
- 多实例的可行性有先例：产品 RTS 与测量会话 RTS 可以分别绑定不同 HWND 同时运行（spec `input-and-ink.md:858`）。不过它们各自使用独立的 Coordinator。

---

## 6. 光标渲染

- 样本邮箱：`penCursorSample_`、`mouseCursorSample_`、`trustedPenHover_`（`Draw3.WindowControl.cppm:597-601`），存的都是 `DrawingCursorSample{x,y,qpc,valid,inverted,inContact,sequence,source}`（`Draw3.PenCursor.cppm:70-80`），坐标为绑定窗口的客户区像素。
- 样本来源：
  - 鼠标兼容：`HandleCompatibilityMouse` 每条消息都发布（`WindowControl.cpp:1862-1868`）。
  - RTS 模式的鼠标：`WM_MOUSEMOVE` 过滤后发布（`:4287-4297`）。
  - Pen：RTS 的 `PublishPenCursor`；Pointer 模式下接触中的 Pen 由 `HandlePointerContact` 发布（`:1730-1740`），悬停由 `:3845-3864` 发布。
- 绘制线程每帧合成光标：`ResolvePrimaryDrawingCursorVisual` 得到唯一主光标（`DrawingController.cpp:29197-29250`）。接触中时，主光标改落在 `liveCursorTip`（本笔预测尖端或最后真实点，`:29157-29169`、`29208`）。激光笔尖见 `:29174-29194`。Touch 按 runtime 逐个出光标：激光、软/硬笔落笔光标、橡皮圆环（`:29255-29300`），位置取 `runtime->lastModelSnapshot` 或 `liveCursorTip`。所有光标都进入**该 Host 唯一呈现目标**的帧叠加物。
- 橡皮光标直径来自本笔的 speed eraser 或固定直径，像素尺寸按 `runtime.speedEraserDisplayScale` 计算（`:29212-29242`）。
- 系统光标：`ApplyWindowCursor` 用 `WindowFromPoint(GetCursorPos())` 判断，命中的不是本窗口（或其子窗口）时直接返回，不改其它窗口的光标（`WindowControl.cpp:3128-3154`）。另据 Win32 常识（未核实）：鼠标处于捕获状态时，系统不会发送 `WM_SETCURSOR`。

---

## 7. 第二显示器上的触摸（WM_POINTER）

- 系统把 Pointer 的 Touch/Pen 消息投递给落点下方的窗口，并对该指针隐式捕获到 Up（Win32 常识；Window Service 注释可佐证）。
- 第二屏上如果有一个单独的画布 HWND，它的 `WM_POINTER*` 会进入该窗口的 WndProc。按现有链路，即使它也挂在 `EnvironmentTargetMsgCallback` 上，`WindowController::HandleExternalMessage` 也会因为 `window_ != window` 交给 `DefWindowProcW`（`WindowControl.cpp:1147-1149`）；`Host::ForwardMessage` 的显示消息也只认当前目标的 primary/auxiliary（`Draw3.Host.cpp:5727`）。结果是消息被提升为鼠标，不会出墨。
- 在该窗口上，Pointer 换算需要的“客户区原点”是 `ClientToScreen(该窗口)`（`WindowControl.cpp:1637-1642`）。设备映射里的 `mappedMonitor` 会是第二屏，与当前 `DisplayScale.monitor`（主画布显示器）不一致，因此识别、橡皮会判为 `MappingMismatch`，退回 DIP 标尺（`Draw3.ShapeRecognition.cpp:1357-1363`）。
- 同一个 Touch 设备在两个窗口各自产生 contact 时，键是 `(per-device contextId, pointerId)`，pointerId 由系统全局分配，不会冲突（Pointer 生产者现在只在一个 `WindowController` 内分配 contextId）。

---

## 8. 对跨屏绘制的影响（事实性梳理，不是设计决定）

### 8.1 笔画点需要从“捕获窗口”转到“另一屏表面”的位置

- **生产端**：带符号的客户区坐标在 `HandleCompatibilityMouse`（`WindowControl.cpp:1836-1857`）、`HandlePointerContact`（`:1637-1654`）和 RTS `DecodeSnapshot`（`Draw3.RealtimeStylus.cpp:1050-1051`）中产生，都以落笔窗口的客户区为原点。该窗口加上 `ClientToScreen` 原点就能得到屏幕坐标。
- **消费端**：笔画点从 `consumeLatestSnapshot` 进入模型（`DrawingController.cpp:28032-28110`），全程处在 Down 时锁存的单一目标像素空间与 viewport 中；定稿用单一 viewport 偏移（`Draw3.StrokeGeometry.cpp:941`）。
- **渲染与裁剪**：L0/L1/L2、脏区和光标都以 `window_.Size()` 为画布边界（`ClampRectToCanvas` 的多处调用、`CompositeFinalRegions` 中的 `canvasViews.front()`，`DrawingController.cpp:24058-24069`）。
- 已经存在、但目前只放一个视图的扩展点：`PresentationTarget::canvasViews`（vector）、`HitCanvasView(target, point)`（已带点参数）、`CanvasView::clipInTarget/viewport`（`Draw3.Environments.cppm:660-668`、`926-976`）。

### 8.2 管线中“一个窗口 = 一个画布”的假设点

1. `WindowController` 只有一个 `window_`/`size_`，也只有一套 pointer、鼠标、光标状态，非 `window_` 的消息直接交默认处理（`Draw3.WindowControl.cppm:407-601`、`WindowControl.cpp:1144-1151`）。
2. RTS 只 `put_HWND` 一个窗口，单实例（`Draw3.Host.cpp:4794`，`Draw3.RealtimeStylus.cpp:2895`）。
3. 换窗是整套生产者“停→迁→启”的事务（`Draw3.Host.cpp:5162-5185`），不支持多个 HWND 同时生产。
4. 桌面 world 坐标等于主画布客户区像素（viewport 为 0）；`ViewTransform.clientOriginOnScreen` 只有一个（`Draw3.Environments.cppm:670-681`）。
5. `DisplayScale` 与 `PenWidth::Context` 只描述一个显示器（`Draw3.Host.cpp:3532-3627`）。笔宽、橡皮、手掌、停留、识别都在 Down 时锁存这一份（§2.3、§3.3）。按“换屏不能修改这份样式”的注释（`DrawingController.cpp:4639`），一笔跨越不同 DPI 的显示器时仍沿用落笔屏的像素宽度。
6. `HitCanvasView` 永远返回 `front()`。
7. 光标样本是单窗口的客户区坐标，自绘光标只进入单一呈现目标（§6）。
8. 捕获丢失会让整笔作废（§0 第 4 条）。因此**在笔画进行中把捕获转给另一屏窗口，在现有语义下等于取消该笔**。
9. 白板 RTS 模式只为路由取消才 `SetCapture`；桌面 RTS 模式完全不设置捕获（`WindowControl.cpp:4119-4134`）。

---

## Files Found

| File Path | Description |
|---|---|
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.WindowControl.cpp/.cppm` | 窗口消息、Pointer 生产者、鼠标兼容生产者、光标样本、SetCapture |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.MouseInput.h` | 鼠标状态机 `MouseInputState`、Pointer 坐标/压感/姿态/面积换算 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.RealtimeStylus.cpp` | RTS 初始化、解码、Down/Packets/Up、来源映射 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.ContactInput.cppm/.cpp` | 接触协调器与快照合同 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.RtsStartup.h` | 后端枚举、解析与回退链 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp` | 后端启动、显示标尺与笔宽上下文发布、消息转发、换窗 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Product.cpp` | `DrawpadMsgCallback` → `ForwardProductMessage` |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.Environments.cppm` | `PresentationTarget/CanvasView/ViewTransform`、`HitCanvasView`、`TargetPointToContent` |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp` | `RuntimeStroke`、Down 准入与锁存、`consumeLatestSnapshot`、光标合成、Cancel 语义 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.StrokeGeometry.cpp` | 定稿：目标像素 + viewport → world |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRecognition.cpp` | 识别标尺与来源映射判定 |
| `Inkeys/Inkeys/Drawing/Draw3/Draw3.SpeedEraser.h` | `InputSource`、`DisplayScale` |
| `Inkeys/Inkeys/Window/Window.cpp` | 画布撤下时释放捕获 |

## Related Specs

- `.trellis/spec/native-desktop/input-and-ink.md`：输入归一化（`:7-19`）、RTS/鼠标回退合同（`:114-158`，其中 `:133-134` 为带符号坐标与捕获规则）、第4步后端选择（`:161-177`）、测量会话的多 RTS 实例（`:820-869`）。
- `.trellis/spec/native-desktop/draw3-integration.md`：环境宿主与换窗事务（`:1050-1080`），单 CanvasView（`:1063`），识别来源一致性（`:313`）。
- `.trellis/spec/native/runtime-and-rendering.md`：C2.4 抬笔收尾（`:431-447`），断触续接（`:531-550`）。
- `.trellis/spec/native-desktop/pen-width.md`：Down 捕获 style/context、DIP→px 只转换一次。
- `.trellis/spec/native-desktop/draw3-cursors.md`：光标类型与 Touch 光标生命周期（本次未细读）。
- 归档任务：`.trellis/tasks/archive/2026-12/11-19-draw3-input-backends/`（design.md 与 research 文档第 35 行：Pointer 坐标使用 `ptPixelLocationRaw`/HIMETRIC 映射，“不要用固定 96 DPI 换整块虚拟桌面”）；`12-01-draw3-pen-up-tail-rebalance/`（C2.4）。

## Caveats / Not Found

- 以下四点都是 Win32/RTS 常识，本次**未联网核实、未实机验证**：RTS 回调线程归属；RTS 是否在窗口外持续投递鼠标或外接笔的包（用户口述“RTS 鼠标没问题”）；Pen/Touch 隐式指针捕获的细节；捕获期间是否还会产生 `WM_SETCURSOR`/`WM_MOUSELEAVE`。
- 跨出画布的点在 UInk 存储、瓦片足迹（`BuildStrokeTileFootprint`）里如何处理（是否裁剪、负坐标瓦片），本次未追查，留给 Draw3 渲染与 UInk 方向的调研。
- 主画布 Drawpad 窗口的实际几何（是否恰好等于主显示器 `rcMonitor`）由几何方向的调研负责。本文只引用 spec：白板窗口覆盖主显示器 `rcMonitor`（`whiteboard.md:88`）。
- `DrawingController.cpp` 约 3.9 万行，Down 准入与帧循环只读了与本题相关的片段，行号可能随后续提交漂移。
