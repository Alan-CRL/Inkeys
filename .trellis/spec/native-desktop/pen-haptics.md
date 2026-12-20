# 笔触觉接线与输入隔离

## 1. Scope / Trigger
生产 Draw3 Host、全部可交互 UI3 按钮（主栏、属性面板、PPT/白板翻页、白板控件）及可选 Windows 笔触觉。历史迁移 fc9a8b86 保留后端源码却遗漏 Host 初始化/注入，使默认 nullptr 隐藏了功能缺失；不能仅检查模块是否编译。

## 2. Signatures
- `PenHapticFeedback(bool allowInputManagerFallback = true) noexcept`；生产 Host 使用 `false`。
- 后端 `Initialize()`、`AttachPointerId(uint32_t)`、`DetachPointer()`、`TickContinuous(...)`、`PlayDiscrete(...)`、`Shutdown()` 全在同一绘制线程调用。
- `ProductHapticContext() noexcept -> Haptics::Context`；`PublishProductHapticClick(const Haptics::Click&) noexcept -> bool`。
- `CanvasPointerMailbox` 是生产 Pointer 请求/RTS 重置/终态的共享边界，`Inspect()` 只读且不消费。
- `Haptics::Context { uint64_t run, canvas; }`、`ClickSource`（`downAt`、`upAt`、`activatedAt`、`valid`、`submitted`）和 `ClickMailbox` 位于 `Draw3.HapticRequest.h`；Bar token、`Activate(const Click&, uint64_t now) noexcept -> bool`（CAS 写入首个激活时刻，返回凭据仍有效）位于 `Bar.Haptics.cppm`。
- UI3 激活反馈位于 `UI3.Interaction.cppm`：`ActivationFeedbackSink { void* context; void (*activated)(void*) noexcept; }`、`ActivationFeedbackScope`（线程局部、可嵌套、析构恢复外层）、`NotifyActivation() noexcept`（未绑定为空操作）。UI3 不依赖 Draw3。

## 3. Contracts
- Host 创建、初始化、注入后端；局部对象析构保证正常退出、启动失败和异常路径配对清理 COM。可选初始化失败不能阻止画布启动。
- 动态加载系统目录 combase.dll/导出并探测 factory、property、controller。生产不从后台线程创建泛设备 InputHapticsManager；无法明确绑定当前笔时无反馈。
- Pen/HardPen/Shape/Laser 使用 InkContinuous（Laser 自 2026-12-12 起与其他书写工具同样合格，门禁 `ContinuousAllowed` 不再有 laser 参数），Highlighter 使用 ChiselMarkerContinuous，Eraser 使用 EraserContinuous，倒转笔尾沿用 InkContinuous 特殊处理；可选波形统一回退 InkContinuous；默认强度遵从系统。
- 形状编辑拖动（2026-12-12）：形状编辑层认领、按在画布控制点或主体上（`ShapeEditorSurface::Hit` 非按钮且 handle/body）的 Pen 接触期间，仲裁器 `ServiceShapeDrag` 以 InkContinuous 播放（要求该笔已绑定画布范围、画布门禁开、非 Click 保护期、无未结束合格笔划）；接触结束停止并登记屏蔽，回到画布悬停由 ApplyHoverLayer 恢复预设。浮条按钮、面板仍只发 Click。
- Pointer 范围身份与 RTS 笔划生命周期分开维护：动态 GetPointerCursorId 成功取得 tablet cursor 后核对 RTS 来源；不把 RTS contactId 当 pointerId。匹配的普通 Down/Up 可复用仍有效的同笔范围，Up 停止本笔反馈；离开、取消、来源冲突/歧义和失效代际清理绑定，Selection、隐藏、Pan/隔离禁止连续反馈。
- Bar 保持 Pointer（PointerMode）/WM_TOUCH（LegacyTouchMode）翻译、Pointer 来源会话及兼容鼠标去重；PointerMode 下接触包由同一条 Pointer 消息合成（`hSource=sourceDevice`、`dwTime`、`ptPixelLocationRaw*100`），凭据绑定与旧路径同一套 `BindDown/Touch`；Click 凭据随共享有界输入 FIFO 的按值样本传递，不恢复旧 metadata token 环，也不另占 wheel token。仅被动观察 Pointer，不修改 capture、cursor 或默认消息处理，不调用画布 ForwardProductMessage。
- 按钮反馈 = UI3 激活即震（2026-12-10 起）：宿主在分派某次接触输入期间以 `ActivationFeedbackScope` 绑定接收者；`ButtonPointerState` 同命中 Up 产生 `activate`、`PointerGestureRecognizer` 发出主键 `Click`/`DoubleClick` 时自动 `NotifyActivation()`；`SecondaryClick`、`LongPressStarted/Completed`、`Cancelled` 不自动通知，自行判定点击、按下即执行或长按成功的控件在动作开始执行的瞬间显式调用。接收者只对本接触有效的笔凭据 `Activate` 后发布，必须 noexcept、只做内存与短锁入队。
- 禁用只看按钮自身状态：UI3 命中已排除 `enabled=false`/不可交互按钮，因此不会激活；业务结果（被拒、无内容可清空等）不影响震动。旧合同“业务接受点 / 动作被拒不发 / Consumed 不代表点击”废止，`AcceptBarButtonFeedback`、`AcceptedClickScope`/`RejectButtonAction`/`IsButtonActionAccepted`/`AcceptedClick` 已删除（子任务 B）。桌面主栏与属性面板的宿主绑定：`ResumeMainInteraction` 在 `continuation.resume()` 外、`TickMainInteractionInput` 在图形长按期限推进外以 `ActivationFeedbackScope` 绑定 `BarActivated`；它只在 `barPointerHapticSession` 与 worker `currentHapticMessage` 非空且为同一接触时 `Activate` 并发布（按下/抬起消息都携带同一凭据），`[PenHaptics] bar_click` 记录 queued/host_rejected/no_pen_session/no_pen_message/contact_mismatch。续接没有读到新消息（长按期限）时保留上一条消息的凭据，按住期间的长按成功仍可核对。Mouse/Touch、键盘、取消、程序化回调无凭据；同一接触 submitted 原子去重，嵌套原语、按下已震后的 Up 激活等重复通知由此吸收。
- PPT 长按连续翻页只在首次翻页时激活，后续自动翻页不通知。
- 白板窗口（2026-12-10 子任务 D）：白板主栏与白板翻页由 Draw3 白板窗口内的 `WhiteboardControlsHost` 宿主，RTS 后端通常收不到同笔的精确 Pointer Down/Up，因此按钮凭据改由“tablet cursorId 唯一对照当前按钮笔范围”生成，不用全局最近笔、RTS contactId、时间/坐标相近或 `TOUCHINPUT.dwID`。`WindowController` 持独立的 `Haptics::ButtonPenRange`（`Draw3.HapticRequest.h`，8 槽、内部短锁；WndProc 线程写、绘制线程只读）：在 WM_POINTER 笔观察点对 `PT_PEN`、未取消的 Enter/Down/Update 记录 `{pointerId, cursorId}`，cursor 未知即移除该 pointer。移除与清空放在 `HandleWindowMessage` 入口、先于一切早退（Pointer 取消分支、触控板、鼠标兼容、销毁），只看 wParam：`WM_POINTERCAPTURECHANGED`、`WM_POINTERLEAVE`、带取消标志的 Enter/Down/Update/Up、Update/Up 不在范围时移除该笔；`WM_CANCELMODE`、`WM_DESTROY` 清空；附着/换绑 HWND、`DetachExternal`、输入后端启停与排空（鼠标 owner 的 start/stop/drain）也清空。新笔满槽记不下时置溢出态，`Find` 以 `range_overflow` 拒绝，直到表完全空（全部记录移除）或清空；单个槽位腾出不能证明漏记的笔已离开——不能在可能漏记时报“唯一”。凭据不绑定范围代际：已签发凭据由本接触的取消失效，Up 之后紧随的 Leave 不能撤销合法点击。它不受 `touchPanActive_`、`pointerPenContactSuppressed_` 门禁与 `ResetHapticPointer` 影响，也不改变画布范围（`CanvasPointerMailbox`）与任何消息返回。绘制线程在白板控件已登记或形状编辑层存在时，于 `RouteDown` 前对 Pen 接触调用 `Haptics::RoutedButtonClick`（不改变路由判定）：要求 Down 快照 `source.cursorId != 0` 且 `recognition == PointerCursor`（RTS 由 `SourceForCursor` 已核对 Pointer 设备 cursor 列表；Unknown/RtsCapabilities/Conflict 均拒绝）、按钮 run 非零、范围表中该 cursorId 恰有一支笔（多笔歧义拒绝）；当前接触来自 Pointer 后端（`WindowController::PointerBackendSelected()`，由调用方按当前接触给出，不读记录）时另要求 pointerId == contactId；通过则生成 `ClickSource{ButtonContext(run), pointerId, downAt}`。凭据作为 `RoutedContactEvent::click` 只交给认领本接触的提供者（画布/拒收路径随即释放），路由器在 Up 交付前写 `upAt`、在任何取消路径置 `valid=false`。鼠标兼容后端（接触为 MouseLeft）、手指、鼠标均无凭据。白板主栏：`WhiteboardControlsHost` 把凭据填入 `BarPointerInput::haptic`，worker 的 routed 消费在 Down 写 `barPointerHapticSession`、每条消息写 `currentHapticMessage`，由主栏同一 `BarActivated` 接收者核对并经 `PublishProductHapticClick` 发布。白板翻页：`Press` 保存的 Down 事件携带凭据，`Deliver` 调 `pages.Pointer*` 时在绘制线程以 `ActivationFeedbackScope` 绑定接收者，翻页场景 `ButtonPointerState` 同命中 Up 自动通知；接收者 `Activate` 后经所有者注入的发布入口直接写本 Host 的 `ClickMailbox`（与 `Host::PublishHapticClick` 同一校验，不经产品生命周期锁），并唤醒绘制线程在同线程触觉段消费。形状编辑浮条（白板与桌面画布同一 `ShapeEditorLayer`，同一 WndProc 填范围表）同样接入：`Deliver` 调 `content_.Contact` 时以 `ActivationFeedbackScope` 绑定本接触凭据（路由器 `Owner.event.click` 按认领接触保存、各阶段随事件交付），接收者 `Activate` 后经同一绘制线程直写发布入口发布（`[PenHaptics] shape_editor_click`）；鼠标/手指/无凭据不发布。浮条调色板与主栏选色板同规则：Down 以 `ButtonMotionGate`（SM_CXDRAG/SM_CYDRAG）起算，拥有捕获的完整抬起且未超出门限才在 `PointerUp` 提交后（锁外）显式 `NotifyActivation()`，拖动选色与取消不通知。RTS 下若笔的 Pointer Enter 晚于 RTS Down 被处理，本次只缺震动、不误发。
- PPT 翻页窗口（2026-12-10 子任务 C）：Bar 与四个 PPT 翻页窗口共用 `Haptics::ObservePenHapticPointer(std::mutex&, ContactTokens&, UINT, WPARAM, const char* surface) noexcept`（定义在仅产品工程编译的 `Bar.Haptics.Pointer.cpp`，诊断事件名为 `<surface>_pointer`/`<surface>_invalidate`，主栏仍为 `bar_*`）。每个 `PointerClient` 自持锁与 `ContactTokens`；`PageControlWindowProc` 在 `HandlePointer` 之前被动旁观，不改任何返回值、capture、光标、兼容鼠标过滤与默认处理；本窗 `WM_CANCELMODE`（含自派）、隐藏、销毁、Pointer Leave/CaptureChanged 按主栏规则失效。`DeliverTouch` 照 `DeliverBarTouch`：Down `BindDown`+`Hold`、Move/Up `Touch`（Up 须精确匹配 Pointer Up），新 Down 顶替旧会话与 `CancelTouch` 使本接触凭据失效，Up 后生产侧不再持有。凭据经 `UI3::SurfaceInputEvent::feedback`（不透明 `std::shared_ptr<void>`，UI3 不依赖 Draw3）随 Down/Move/Up 事件按值到 worker；`PageControlInputEvent` 整个分派期间以 `ActivationFeedbackScope` 绑定 `PageActivated`，它只对本事件的有效凭据 `Activate` 后发布（`[PenHaptics] page_click`/`page_touch`）。方向键在按下即翻页处显式 `NotifyActivation()`；`PageControlLongPressTick` 的重复翻页不在作用域内、不通知；页码等按钮由 `BarPageSurface::ApplyPointer` 内的 `ButtonPointerState` 在同命中 Up 自动通知，方向键 Up 的再次通知由 submitted 去重吸收。禁用只依赖翻页场景命中（不可交互按钮不命中）。跨窗 Up 或 Up 匹配失败只缺震动、不误发；`acceptedNative` 复制会延长凭据引用、推迟该窗 token 槽复用（8 槽，可接受）。按下激活后的真实取消（Leave/CaptureChanged/取消模式）若早于绘制线程消费，会丢弃这次可选震动，翻页动作不受影响。
- Pointer/Touch 关联要求明确 Pen、同来源、同阶段精确时间值、原始屏幕点且唯一；TIMEFROMSYSTEM 缺失时允许提供方时间参与精确关联，可信新鲜度与有效期仍由本进程单调时钟判断。禁止把 TOUCHINPUT.dwID 当 pointerId。跨 API 关联是应用策略，驱动不匹配时保留原 UI 动作。
- token 与 mailbox 各 8 槽；消息、按下 session 和 Host 持有共享凭据，取消原子失效不依赖队列空位。Click 在激活后 250ms 内、接触总计 5000ms 内有效（`activatedAt` 首次写入后不再推迟；不要求已抬起，接触仍按下时按下激活/长按成功也可发布，之后写 `upAt` 不改变有效期；未激活以 `not_activated` 拒绝），并核对独立按钮 run 代际（Host 启停和按钮开关变化均失效）；画布范围代际仅约束连续反馈，不能让切换模式的按钮因自身动作失效。
- 触觉仲裁器（2026-12-12，子任务 E）：`HapticArbiter`（`Draw3.HapticArbiter.inl`，DrawingController 持有 `hapticArbiter_`）是绘制线程上触觉后端的唯一所有者；DrawingController 不得直接调用 `IHapticBackend`（构造参数除外，e2b 门禁 G1），环境状态经 DC 内的 `IHapticEnvironment` 适配器按需读取，门禁表达式 `FrameContinuousAllowed`/`CanvasGateOpen`/`ClickGateClosed`/`UnfinishedEligiblePen` 由门禁 G4 冻结。后端绑定只经仲裁器 `Attach`/`Detach` 改变，每次成功 Attach 推进绑定代际。
- Click 生命周期：服务点从 `ClickMailbox` 取出、按激活时刻排进待发队列（8 项），先丢失效项，再过 Click 门禁（W4：未结束合格笔划、Pan、隔离接触期间整体保留至期限）；保护窗口内同笔且仍绑定在当前 Click 上直接播放，否则先 Detach 再 Attach 后 `PlayDiscrete(Click, 0.5)`。发送成功起 250 ms（`ClickProtectMs`）为保护窗口：画布侧不对后端发命令（W1），只有本段即将实际书写的合格笔划可抢占（W2），其余范围请求延后到窗口结束恢复；到期仅当后端仍绑定在该 Click 上时解绑（W6）；凭据硬撤销立即解绑并主动唤醒绘制线程（W10）。不做任何补发（12-11 的进入白板补发已于 12-12 删除）。
- 停止语义：交互波形（Click 等）不需要也不得补 Stop——Stop 会截断仍在播放的离散波形。后端 `DetachPointer()` 只在配置过连续波形（`continuousFeedbackStarted`）或上次连续停止失败（`continuousStopFailed`）时 `StopFeedback()`，否则只释放 controller；连续波形（悬停预设、书写、形状拖动）由仲裁器 `Stop()`/`Detach()` 显式停止。
- 悬停层（E2b，U1）：画布范围绑定后的悬停预设只在笔悬停于画布时生效；悬停层为控件（`HitLayerReadOnly != Canvas`）或路由 Claimed 时屏蔽并停止已生效的预设，回到画布由 `ApplyHoverLayer` 恢复；Claimed 的路由沿用（`RouteHold`）持续到该笔新的可信空中样本或重入。门禁关闭时保留悬停候选，门禁恢复后补登记（`RearmPointer`，候选须属当前场景主窗口），补登记的绑定须确认悬停层为画布才预设。
- 取消粒度（E3，用户裁定 B）：凭据级取消（身份不符、新接触取代、Host 停止/按钮开关换代、入队失败、同一接触的真实取消、桌面失效、源替换）即使已激活也硬撤销；窗口级批量清理（`WM_CANCELMODE`、隐藏、销毁、捕获变化、路由器 cancel-epoch / cancel-all-claimed / provider-unregistered 等）只撤销未激活凭据，已激活的保留（动作已执行，震动只是确认）。

## 4. Validation & Error Matrix
| 条件 | 合同 |
| --- | --- |
| 缺 DLL/导出/factory/controller、HRESULT 失败 | false/no-op，原输入继续 |
| 可选波形缺失 | 回退 InkContinuous/Click；基础波形缺失则无反馈 |
| 新笔绑定失败、Pointer 数字 ID 重用 | 清旧 controller/失败缓存，不向旧笔发送 |
| 来源歧义、取消、超时、满槽、Host 停止/重启 | 仅丢可选反馈，不挤画布/保存命令 |
| 连续输入被隔离或表面隐藏 | 显式停止含 hover 预设的连续反馈 |

## 5. Good / Base / Bad Cases
- Good：有效 Pen 工具按钮动作发布一次 Click；新鲜画布 Pen 绑定按实际工具反馈。
- Base：WinRT 不支持或笔无能力，绘制与按钮照常工作。
- Bad：用全局最近笔、已离开/取消/身份不匹配的旧 hover controller 或 Touch ID 猜设备；这些路径应被回归拒绝。

## 6. Tests Required
- `draw3_haptic_tests.cpp` 直接运行生产 token/ClickMailbox：取消、重复、满槽、代际与复用，以及激活时刻有效期（未激活拒绝、未抬起已激活可发布）；`ui3_gesture_tests.cpp` 覆盖 UI3 激活反馈作用域与原语通知时机。白板按钮凭据由 `draw3_haptic_tests.cpp` 覆盖范围表增删、满槽溢出拒绝、cursorId 唯一对照、按当前接触后端核对 pointerId 与非笔/无 cursor/未核对/多笔/Pointer 号不符拒绝，以及已激活凭据经普通 Up 不匹配/普通 Leave 仍有效、真实取消失效；`draw3_environment_tests.cpp` 覆盖凭据只随认领接触交付、Up 写 `upAt`、取消失效、画布路径释放。
- 仲裁器行为由 `Inkeys.exe --draw3-haptic-trace-test` 守护：在真实 DrawingController/Run 下注入录制后端，逐场景与 `InkeysHeadlessTests/data/haptic-trace/` 基线（117 个）逐行比对（`INKEYS_HAPTIC_TRACE_ONLY=<ID>` 单跑、`INKEYS_HAPTIC_TRACE_UPDATE=1` 重录、`INKEYS_HAPTIC_TRACE_DIR` 改目录）。改变仲裁器命令序列必须重录受影响基线并逐条审阅差异、在任务记录里写明理由；段号整体偏移而命令不变的单次失败多为负载导致，单跑复核。静态门禁脚本在 `.trellis/tasks/archive/2026-12/12-10-haptic-e-arbiter-refactor/scripts/`（e2b_gates：G1 单一所有者、G4 门禁表达式、G7 DC 差异块冻结）。
- `draw3_haptic_backend.inl` 仅测试构建启用，在后端同一 TU 用 ABI fake 验证能力/波形回退、发送失败、Stop/Detach、COM 配对；并将 CanvasPointerMailbox 与真实后端组合覆盖 Pointer/RTS 两种顺序、同范围连续多笔、Reset 清旧 pending、终态迟到、取消、多笔退出和工具切换；不把纯策略测试当硬件实测。
- 完整 `InkeysRepo.sln Debug|ARM64`、`InkeysHeadlessTests.exe --no-window`；检查静态 imports 无新增 WinRT/新 Pointer 硬依赖，检查 BOM/EOL。
- 沙箱默认 Temp 若原子替换返回 ERROR_ACCESS_DENIED，可仅将测试进程 TEMP/TMP 指向工作区 runtime；不要修改产品原子写入逻辑绕过环境问题。
- 实体震感、跨驱动关联可达性、真实 Win7 和混合设备光标须另行设备验收。

## 7. Wrong vs Correct
错误：只登记 HapticFeedback 源码，依赖 DrawingController 默认 nullptr；或在 Bar 窗口线程直接调用后台所有的 COM 对象。

正确：`PenHapticFeedback haptics(false);` 在 Host 绘制线程初始化并显式注入；Bar 只发布带有效接触凭据的独立请求，由绘制线程消费并清理。

## 设备实测诊断开关（2026-10-11）

### 1. Scope / Trigger
实体笔绘制和工具按钮均无震感时，先在设置→实验选项打开“测试触控反馈”，观察输入到 WinRT 发送各阶段，再决定是否修改触觉策略。

### 2. Signatures
- `Experimental.Inkeys3.ConsoleOutput.Haptics: IdtAtomic<bool>` 默认 `false`，仅本机配置、不上传。
- `HapticDiagnostics::SetEnabled(bool)` 在启动读取配置后调用；`Enabled()`、`Log(event, format, ...)` 由相关输入与绘制线程读取；`PenHapticFeedback::LogDiagnosticsSnapshot()` 仅由绘制线程调用。
- ClickMailbox::Publish 的可选 rejection 输出、Take 的 ClickTakeDiagnostics 只回传静态原因或丢弃计数；Host/Controller 释放 mailbox 锁后输出。

### 3. Contracts
- 设置页仅写入持久化开关，不运行中创建控制台或切换日志；重启时读取配置并在 Host 初始化前准备现有控制台。原有标准输出重定向需保留。
- 同一 `[PenHaptics]` 前缀记录 Bar Pointer/Touch 关联、按钮请求发布与队列拒绝/丢弃、Host/画布准入、WinRT 能力、绑定、波形与发送结果，拒绝路径给出可区分的阶段或原因。关闭时不进行高频字符串格式化。
- 后端初始化快照由 Host owner 线程输出，不从设置线程访问 COM 或重试激活。连续失败按状态或时间限频，避免在输入锁内写控制台。
- Bar Down/Up 记录原始 flags/mask、来源、时间、坐标及 token 前后值，Move 只记录首次凭据失效；逐项候选统计只是诊断，不改变精确关联或唯一来源校验。
- RTS 接触日志保留已有 contactId/generation、source、位置与源 QPC；画布 Pointer 的首次/状态变化拒绝也须可见，才能区分未收到与收到后未准入。相近坐标/时间仅辅助读日志，不构成跨输入源的身份换算。
- 后端发送输出 pointerId、请求与实际选中的缓存波形、HRESULT；API 成功不等同实体震感。重复失败按状态变化或有限间隔输出，不改变发送重试次数。
- 输出须在所有外层锁释放后执行；Host 在产品调用期间只回传诊断快照，由 Product 退出 `productCallMutex` 后记录，不能只检查局部 mailbox 锁。
- 诊断只是旁路；不能放宽 Pen 身份匹配、改变 RTS、鼠标去重、cursor/capture、波形回退或静默失败行为。

### 4. Validation & Error Matrix
| 条件 | 诊断与业务合同 |
| --- | --- |
| 开关关闭 / 平台无触觉 API | 无高频诊断；绘制、点击与光标继续正常工作 |
| 运行中切换开关 | 只保存配置；当前控制台与诊断状态保持至下次启动 |
| Pointer/Touch 不匹配、请求重复/过期/取消/满槽或绑定失败 | 日志说明在哪一层被丢弃，原 UI 动作继续 |
| 波形缺失或发送 HRESULT 失败 | 报告请求、回退及结果；维持原兼容回退 |

### 5. Good / Base / Bad Cases
- Good：一次笔接触可沿 Bar→Product/Host→Controller→WinRT 找到成功或第一个拒绝点。
- Base：设备不支持时日志给出能力探测结果，应用仍可绘制和切换工具。
- Bad：开关运行中创建控制台或切换诊断；每帧刷屏；为了诊断改变 Pointer/Touch 关联或光标行为。

### 6. Tests Required
- `Scripts/i18n.ps1 check` 确认中英繁键与生成物一致；检查配置默认值和设置回调的持久化与运行时接线。
- `InkeysRepo.sln Debug|ARM64` 与 `InkeysHeadlessTests.exe --no-window` 通过，`git diff --check`、BOM/CRLF 无无关变更。
- 实体笔人工验收：切换开关并重启后分别绘制和点击按钮，采集 `[PenHaptics]` 日志，核对首次拒绝阶段、限频和原交互；无硬件时不得声称震感已验证。

### 7. Wrong vs Correct
错误：设置页运行中创建控制台或改变诊断状态，导致启动日志与输出流状态混乱。

正确：设置页只持久化开关；下次启动先启用诊断并统一初始化控制台，由绘制线程输出初始化快照及后续绑定与发送结果。

## 2026-10-20 真实事件回归要求

- 一次 Pointer Enter 后没有 Pointer Down/Update，连续多次 RTS Down/Up 仍可在核对同笔后启动正确波形；普通 Up 停止本笔，Leave/Cancel 后不得复活。
- 两种线程到达顺序、未知/冲突 cursor、多笔、终态迟到、工具切换与隔离，验证共享生产生命周期与真实后端 fake 的组合。旧的 RTS Down 必然销毁 hover 并等待接触 Pointer 断言应删除。
- Bar 使用真实 mask=0x4 测试完整 Down/Up/接受/单次消费；提供方时间与系统时间都保留来源、阶段、点、唯一性、取消和单调时钟有效期反例。

## 2026-10-20 独立偏好与新增按钮接入

### Scope / Trigger
新增或修改主栏按钮注册项、More 菜单、绘制/形状/橡皮/撤销重做属性面板、颜色和粗细快捷按钮时，必须同时核对本合同。任务关系：当前 restore-pen-haptics 延续此前修复；dev 同步包含的 UI Pointer session、taskbar、shortcut、cursor 能力作为依赖基线，不能为触觉回退这些改动。

### 配置与强度
- Inkeys3 Config/main.json：Drawing.Haptics.Drawing、Drawing.Haptics.Buttons 均默认 true，旧配置缺键自动使用 schema 默认值；两个开关独立、即时生效，走设置页原有 QueueConfigWrite。
- 运行时通过 Host 控制唤醒由绘制 owner 停止/恢复反馈；设置线程不接触 COM。关闭绘制反馈不得清除可核验范围、改变输入准入或连带禁用按钮。
- 按钮使用 ButtonContext(run)，不绑定 canvas 范围 revision；画布 Leave/Reset 仅停止画布绑定，不能中断刚被接受的独立按钮 Click。关闭按钮反馈清空待处理请求并使旧凭据代际失效；快速关闭再开启、Host 重启都不能重放旧点击。
- 按钮统一 Click + kButtonHapticIntensity=0.5，支持时优先单次强度 API；缺能力走已有系统默认/基础波形回退。发送失败不重试更强的反馈；书写继续遵从系统默认强度。数值仅是产品初值，体感仍须实体笔验收。
- 实验选项 Haptics 只控制诊断，默认 false、重启生效；不能与这两个功能开关混用。

### 新控件接入规则（2026-12-10 改为 UI3 激活即震）
- 震动时机是按钮动作开始执行的瞬间：使用 `ButtonPointerState`/`PointerGestureRecognizer` 主键点击的控件由原语自动通知，不能在 callback 里再发一次；自行判定的控件在认定点击、按下即执行（如色块按下改色、PPT 方向键按下翻页）或长按成功（如粗细滑块长按锁定、图形类别长按固定）时显式调用 `NotifyActivation()`。命中、悬停、未执行动作的按下不通知。
- 主栏现有显式点（2026-12-10 子任务 B；2026-12-12 主按钮与粗细滑块改为抬笔即震）：主按钮不可拖布局 `Seek` 按下即返回 `allowClick`（按下即认定）；可拖布局 `Seek` 返回 `released`（真实抬起、未取消、直接移动未失败）即激活，点击与拖动都震；粗细滑块/预览/FineDial 浮窗 `gestureCompleted`（真实抬起）即激活，轻点与拖动都震（判定在分支前取，Slider 浮窗轻点进入 FineDial 也震）；从 Slider/Preview 切换进入 FineDial 的瞬间（`ActivateFineDialDrag` 且原视图非 FineDial）激活一次，FineDial 拨盘本身拖动与 Drag Zone 手势抬笔不震；选色板完整抬起且 `ButtonMotionGate::IsClick()`；粗细滑块长按锁定成功（随后抬笔由同接触去重吸收）；图形类别长按固定（`ConsumeHoldWake` 提交）与图形面板短按；激光/硬笔/软笔/荧光笔抬起点击；构造提示、橡皮面板、撤回面板认定点击。色块由 OnPress 识别器自动通知。拖动超过接触有效期（`ContactLifetimeMs` 5000 ms）后抬笔不震。通知必须发生在主栏 worker 已绑定接收者的路径内（协程续接或 `TickMainInteractionInput`），面板自身锁内只记标记、锁外通知；业务队列/STA 线程上不绑定，不得把通知推迟到业务回调。
- 只接受同一真实 Pen 的接触凭据；不能根据全局最近笔、RTS contactId、TOUCHINPUT.dwID 或键盘/程序化更新猜测设备。
- 取消、拖出、禁用项、拖动及连续 Move 不激活（主按钮与粗细滑块/预览/FineDial 浮窗例外：抬笔即震，见上条）；业务被拒不取消已激活按钮的震动。颜色快捷按钮跨色块拖选不再震（同接触 submitted 去重），连续选色板仅轻点震、发生移动不震；长按连续翻页只首次震。同一接触的 submitted 原子去重保留。
- UI 消息仅传递凭据与激活通知；设备绑定/发送/Stop 仍只在 Draw3 owner。失败只省略可选反馈，业务动作、光标、capture 和默认消息处理照常。
- 新增按钮时至少检查：真实 Pen 一次激活反馈、Mouse/Touch/键盘无反馈、取消/拖出不发、禁用不发、重复通知不重发；影响画布模式/可见性的按钮还须检查动作自身不会使其合法点击被错误丢弃。

### 验证
完整 solution Debug|ARM64、现有 --no-window、i18n check、BOM/EOL/diff 检查。后端 fake 覆盖强度/播放次数/时长/无可选能力和失败不加力度重试；队列覆盖独立启停和代际、未抬起已激活可发布、未激活拒绝、激活后 250ms/接触 5000ms 边界与激活后写 upAt 不变；UI3 用例覆盖作用域嵌套/恢复/未绑定空操作及原语通知时机；主栏用 `--ui3-input-worker-test` 经真实共享泵与续接验证笔点击激活同一接触凭据、拖出不激活，构造提示触摸路由断言 Up 恰好通知一次。UI 用例须落在生产原语或真实状态机，不用仅复制公式的测试替代接线。无 GUI 验证不能声称全按钮实体震感已验收。

### 纠正确认震动（2026-12-10，12-10-dwell-correction）
- 停留纠正转换成功（笔仍按着）与抬笔拉直/纠正落地成功各震一次：`HapticDiscreteFeedback::Click` + `kButtonHapticIntensity`（与按钮同波形、同力度），受“绘制时震动反馈”开关控制，与按钮开关无关。
- 身份：这一笔的 `lastInputSnapshot.source.cursorId`（仅 Pen、`hapticEligible`、来源可识别；否则 0 不震）必须等于当前画布绑定 `hapticCanvasPointer.cursorId` 且绑定代次有效；不重新解析设备、不猜最近的笔。落地晚也震，但笔已离开感应范围（绑定已清除）时不震。
- 接触中（停留）先 `StopFeedback` 再发 Click，60 ms 内逐帧逻辑不恢复连续反馈，之后照常 `TickContinuous`；抬笔后的落地不停连续反馈。
- 诊断：`HapticDiagnostics` 的 `correction_click` 与识别日志的 `correction_haptic`。

### 按钮点击与笔尖微移（2026-10-20 实测回归）
- 普通按钮反馈遵从控件实际激活判定，不得额外用 SM_CXDRAG/SM_CYDRAG 等鼠标像素门限否决有效 Pen 点击。真实日志中 5–15px 微移仍是控件接受的点击，重复判定导致间歇无反馈。
- 连续控件自行区分确认与拖动：色块跨项切换记为拖选，返回也不补发；连续选色板可使用局部轻点门限。不能将连续控件的门限推广到普通按钮。
- 保留同一接触的 Down/Up、取消、有效期、代际和 submitted 去重；来源失效必须记录具体边沿，不能为补反馈放宽身份。

- Bar 的普通 Pointer Leave 仅失效未完成接触；已记录 Pointer Up 的凭据保留至激活发布/绘制消费，仍须精确匹配 Touch Up 并遵守有效期、代际和去重。捕获变化、取消、隐藏、来源冲突及新接触仍执行原失效规则。
- 已激活凭据（`activatedAt != 0`，如方向键按下即翻页、长按成功后尚未被绘制线程消费）不被普通终态关联失败撤销（2026-12-10）：`ContactTokens::Touch` 的 Up/Move 不匹配只令本次关联返回 0、不置 `valid=false`；`Invalidate(pointer, keepCompleted=true)`（普通 Leave）同时保留已完成与已激活的凭据。真实取消——显式 `Cancel`、`keepCompleted=false` 的 Invalidate（`WM_CANCELMODE`、销毁、隐藏、捕获变化、带 `IS_POINTER_CANCELED_WPARAM` 的 `WM_POINTERLEAVE`、其他 Pointer 消息的 wParam 取消标志或查得 `POINTER_FLAG_CANCELED`）、`CancelTouch`、新 Down 顶替——仍原子失效；只有未取消的普通 Leave 与离开范围/非笔/查询失败用 `keepCompleted=true`。
- Up 凭据只随精确关联下发（2026-12-10）：`DeliverBarTouch` 与 PPT `DeliverTouch` 只在 token 仍非零（Down 已精确绑定、Move/Up 逐包匹配）时让样本/事件携带凭据；`Touch` 返回 0 的 Up/Move 传空凭据，抬起激活的按钮不会借失配的 Up 发布（已在按下时激活并发布的凭据不受影响）。生产侧保留原引用，后续取消仍可使其失效。Move 在关联成立时照旧携带；失配后旧实现已令凭据失效，故语义不变。
- 原语在 UI 锁内运行时不得在锁内发布或写日志（2026-12-10）：`UI3::DeferredActivation` 须在取锁前构造，期间通知只记标记，析构（锁已释放）恢复外层接收者并补通知一次。已用于 `BarPageSurface` 的 `Pointer`/`ApplyPointer`（`inputMutex`）、状态指示（`presentedMutex_`）、形状编辑浮条按钮（`inputMutex`）与 `ColorPicker::ButtonInput`（`gestureMutex_`）；新增持锁调用原语的地方须同样处理。
