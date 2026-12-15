# P4 输入：每个画布窗口一组生产者（2026-12-15）

## API 变更
- `WindowController::AttachSecondaryWindow(HWND, uint32_t target)` 与 `DetachSecondaryWindow(HWND)` 原为接口桩，现已实现。
  - 约束：`target ≥ 1`；HWND 必须与主窗口属于同一个 owner 线程（overlay 线程），否则返回 false。
  - Attach：装上平板属性 `kTabletInputFlags`，登记 HWND 路由。主窗口已选 Pointer 或鼠标兼容后端时，向该窗口投递 Start，不等待；与 owner 同线程时直接执行。
  - Detach：先关准入，再投递 Stop 并等待最多 5 秒。owner 上依次取消接触、释放捕获、恢复反馈与属性，最后移出路由。超时时保留“已退休”登记，迟到的 Stop 会自行收尾。WM_DESTROY 同样自行收尾并移出路由。
  - 复审修正后签名为 `bool DetachSecondaryWindow(HWND)`：
    - true：未登记（从未附着、已解除、已销毁并清理），或已证明停产（接触终态、捕获释放）且路由已移除。
    - false：owner 未在 5 秒内确认，或在 owner 线程的输入回调内调用（Stop 已改投递）。路由保留为“已退休”：拒收新 Down，不随主窗口重启；排队的 Stop 仍会清理并移除路由。调用方应保留绑定，稍后重调直到返回 true。
- `WindowController::SecondaryRtsCursorSink()`：供附属 RTS 实例使用的 sink。只转发 Touch begin/end，丢弃 Pen 光标样本与反馈。
- `HandleExternalMessage`：非主窗口先查附属路由表。表为空时只读一个原子计数。命中则交给 `HandleSecondaryWindowMessage`，否则仍走 `DefWindowProcW`。
- 主窗口 owner 操作（`kMouseInputStart/Stop/Drain`）会带上全部附属窗口一起执行。Stop/Drain 的成功证明包含“附属窗口已释放捕获”。`CloseMouseInputAdmission` 同时关闭附属窗口的准入。
- `RealTimeStylusInput::Initialize(..., failedCleanup, uint32_t target = 0)`：
  - 每个快照带 `target`。
  - 实例复位（Enabled/Disabled/TabletAdded/显示变化等）与 `Shutdown` 只取消本 target 的 contact。原先会取消协调器内的全部 contact。
- `Draw3.ContactInput.cppm` 的新增项：
  - `ContactRecord` 私有字段 `IdtAtomic<uint32_t> target_`；
  - `ContactInputCoordinator::CloseProducerContactsForTarget(uint32_t target, int64_t qpc)`。
  - `TryReadSnapshot` 现在对 Move 和终态也回填 `ContactSnapshot::target`（取 Down 时锁存的值）。
- `Draw3.MouseInput.h`：新增 `MouseInputState::SetTarget/Target` 与 `Detail::WindowTargetRegistry<State>`。

## Host 侧每窗口 RTS 调用顺序
在输入 owner 线程调用（即调用 `Host::Start` / `ServiceInputOwner` 的线程），调用时不得持有 `productCallMutex`。

主实例的现状：
- `InitializeInputProducers`（Host.cpp 约 4900–4964 行）经 `StartInputAndNavigation` 选择后端。
- RTS 分支依次调用 `stylus.Initialize(hwnd, input, &window, failedCleanup)`、`UsesBasicPacketDescription()`（据此记录 fallback）、`EnableContactPublication()`。
- 停止在 `StopAttachedInputProducers` 中完成：`StopTouchpadNavigation` → `StopPointerInput` → `stylus.Shutdown`。

附属实例（每个 HWND/target 一份）：
1. 先调用 `window.AttachSecondaryWindow(hwnd, target)`。必须早于 RTS Initialize，平板属性要在首个接触前生效。
2. 仅当 `inputRun.actual` 为 `RtsExtended` 或 `RtsBasicXY` 时创建 RTS：`rts->Initialize(hwnd, input, window.SecondaryRtsCursorSink(), cleanup.Signal(), target)`，成功后调用 `rts->EnableContactPublication()`。`cleanup` 沿用 `StartTargetInputOnOwner` 中 `FailedCleanupDeadline` 的写法。Pointer 与鼠标兼容后端不需要 RTS，由 WindowController 自动跟随主窗口。
3. 拆除：先 `rts->Shutdown(cleanup.Signal())`，再 `window.DetachSecondaryWindow(hwnd)`。HWND 销毁前后调用均可。
4. 后端切换：`StopAttachedInputProducers` 时一并 Shutdown 全部附属 RTS；`StartTargetInputOnOwner` 重建 RTS 后端时按第 2 步重建。附属 RTS 必须在 `window` 析构前 Shutdown（sink 生命周期）。

## 接触键
- 协调器的路由键改为 `(target, tcid, cid)`。`Matches`、`FindProducing`、`Close` 都比较 `snapshot.target`。单屏下 target 恒为 0，与原键等价。
- Pointer：pointerId 在系统内唯一。设备表在同一 owner 线程上共享，同一设备在不同窗口的 contextId 一致。
- 鼠标兼容：每个窗口一个 MouseInputState，contextId 都是 `0xFFFFFFFE`，contactId 各自从 1 起，靠 target 区分。
- RTS：各实例独立分配 tcid/cid，可能重复，同样靠 target 区分。
- 消费方须处理：`TabletContextId()/ContactId()` 跨窗口不唯一。
  - `CanvasTouchKey`（DrawingController.cpp 约 5099 行）与平移样本键（约 5861 行）需要混入 `DownSnapshot().target`。
  - `RoutedContactId` 与触觉 Begin/End 都带 generation，不受影响。

## 修改的文件
- `Draw3.WindowControl.cppm/.cpp`
- `Draw3.ContactInput.cppm/.cpp`
- `Draw3.RealtimeStylus.cppm/.cpp`
- `Draw3.MouseInput.h`
- `InkeysHeadlessTests/draw3_contact_tests.cpp`
- `InkeysHeadlessTests/draw3_mouse_input_tests.cpp`

## 编译与测试
- 主工程：`ContactInput`、`RealtimeStylus`、`WindowControl` 的 `.cppm/.cpp` 编译 0 错误，obj 已更新。
- Headless 工程：`ContactInput.cppm/.cpp`、`draw3_contact_tests`、`draw3_mouse_input_tests`、`draw3_environment_tests` 编译 0 错误。
- 新增测试未链接、未运行：
  - `TestPerTargetContactRouting`：两个窗口用相同 tcid/cid 的接触并存；target 不对的 Move 不命中；按 target 关闭只影响本窗口；Move 与终态都回填 target。
  - `TestPerWindowMouseProducers`：两个窗口的鼠标流并存；越界坐标保留符号。
  - `TestWindowTargetRegistry`：路由表的登记、去重、移除与快照。
- 另在 `RtsErrorPreservesDecoderLifecycleForTesting` 补了 target 隔离断言。该函数受 `DRAW3_TESTING` 控制，目前没有工程编译它。

## 已知缺口与风险
- 附属窗口的光标与外设：
  - 不发布光标样本，WM_SETCURSOR 恒为系统箭头；
  - 没有 Pen 触觉、按钮笔范围、触控板/DM。
- 附属窗口失去捕获或焦点时不调用 `RequestRoutedCancel`，以免取消其他屏的笔画；本窗口自己的接触照常取消。
- 附属窗口收到 WM_SIZE、WM_DPICHANGED、WM_PAINT 时不发 resize 或全量呈现请求，Host 需要在 `ForwardMessage` 中自行处理。
- 附属 Drawpad 必须使用 `DrawpadMsgCallback`。投递的 Start 只有在 `ProductRunning()` 时才会被转发。
- 切到白板或 PPT 后，如果附属窗口仍然附着，准入重开后会产生 target≠0 的接触。需要先 Detach 或 Shutdown，或者在消费方丢弃。
- 不能把主窗口换绑到仍在登记的附属 HWND，需先 Detach。主窗口换绑到其他线程时，附属窗口的停产按“未证明”处理。
- 不要在持有 `productCallMutex` 时调用 Detach，否则可能等满 5 秒超时。
- 未实机验证：同进程多个 RTS 实例、副屏上的 Pointer/鼠标兼容输入、跨屏捕获。

## Codex 复审修正（2026-12-15）
1. 取消代次按窗口分开。`ContactInputCoordinator::RequestRoutedCancel(bool mouseOnly = false, uint32_t target = 0)` 只推进该 target 的代次。Down 锁存、`Close` 的终态代次与 `RoutedCancelPrecedesTerminal` 都按记录自己的 target 比较。共 16 个槽，序号超出时共用末槽，只会多取消、不会漏取消。主窗口消息沿用默认参数 0；附属窗口不发起取消。无参 `RoutedCancelEpoch()` 返回序号 0 的值。
2. 主窗口销毁与 Detach：
   - 主窗口 WM_DESTROY 先成组停掉附属窗口，任一未证明停产时不置 `mouseOwnerStopped_`。这样后续 `StopPointerInput` 会按未证明停产处理，不会跳过成组停止。
   - `DetachSecondaryWindow` 改为返回 bool，语义见上文。
   - 附属状态新增 `producersIdle`（owner 写）。`DetachExternal` 只移除已停产的路由；未停产的投递 Stop 并保留路由，由 owner 收尾后自行移除。
   - 窗口已不存在、却没经过本对象 WM_DESTROY 收尾时，Detach 对该 target 补发 `CloseProducerContactsForTarget`。
3. 启动附属生产者时，只有当按键的抬起会送到本窗口时才写入隔离位：捕获在本窗口，或没有捕获且光标在本窗口上。捕获在主窗口（或别的窗口）时不再写入，避免吞掉下一次点击。
- 测试：`TestPerTargetContactRouting` 新增按窗口取消代次的断言。
- 复跑：单独构建无窗口测试工程（未构建引用工程），完整 `--no-window`。
  - Draw3 鼠标输入（含每窗口生产者、路由表）PASS；Draw3 接触测试无失败。
  - 唯一失败是 `Draw3ShapeRecognition` 的“paused job waits at a checkpoint”，属计时抖动：`--shape-recognition-only` 连跑 3 次 450/450 通过，与本改动无关。

## Codex 第二轮复审修正（2026-12-15）
1. 主窗口 WM_DESTROY 在触控板分支提前返回，下方的鼠标兼容收尾因此不会执行。现在任何后端都在返回前完成主窗口输入收尾：关准入、取消鼠标流、清 `mouseCompatibilitySelected_`；主窗口与附属窗口都证明停产后，才置 `mouseOwnerStopped_`（`Draw3.WindowControl.cpp` 约 4094 行）。
2. 附属窗口的 owner 请求改为按序号匹配。
   - lParam 是进程内单调的请求序号（约 58 行），不再是控制器地址。
   - 状态记录 `baseSequence`（附着时的序号，约 977 行）；不大于它的消息属于同一 HWND 先前的状态，一律不执行（约 2201 行），因此重新附着后不会被旧的 Stop 停掉。
   - 回执 `ownerAcks[op] = 序号 << 1 | 成功`，只增不减。等待方只认序号不小于本次请求的回执；复位事件后回到循环开头复查回执，不会丢失（约 2028 行）。
   - wParam 仍是操作码，产品转发对 Stop 的免锁通道不受影响。
3. 启动隔离单独记录：`MouseInputState::startupButtons_`，由 `ReleaseStartupButtons` 单独解除（`Draw3.MouseInput.h` 约 83、97 行）。
   - 对主窗口行为等价：照样拒收 Down，由该键的 Up 解除。
   - 附属窗口：任何 Up（含与启动同一 tick、随后会被丢弃的）都解除该键的启动隔离（约 2148 行）；启动时刻之后的 Down 先解除该键残留的启动隔离（约 2160 行）。
- 测试：新增 `TestStartupIsolationRelease`。
- 复跑：完整 `--no-window` 结果如下。
  - Draw3 鼠标输入 PASS，Draw3 接触测试无失败。
  - 失败 2 项都在 `[CrossMonitorSplit]`，即其他代理新增、尚未提交的 `draw3_cross_monitor_split_tests.cpp`，与本改动无关。

## 隐藏自检 MM12/MM13 卡 5 秒的修正（2026-12-15）
- 原因：Detach 在附属窗口仍存在时投递 Stop 并等待；随后 Window Service 销毁窗口，投递的消息随窗口丢弃。附属窗口的 WM_DESTROY 虽然完成了清理，却没有回执，等待方只能等满 5 秒（`GetLastError=1460`）。
- 修正：
  - WM_DESTROY 开头置 `destroying`；收尾（接触终态、释放捕获、恢复属性、移出路由）完成后，对三种操作都发布最终回执（序号取最大），并置位事件（`Draw3.WindowControl.cpp` 约 2352、2363 行）。
  - 等待逻辑抽成 `Detail::WaitOwnerAck`（`Draw3.MouseInput.h` 约 207 行）：按 20 ms 分片等待，每片检查回执与 `IsWindow`。窗口消失时立即返回 `WindowGone`，返回前再查一次回执。
  - `SendSecondaryOwnerOperation` 改为返回 `OwnerAckResult`；已进入 WM_DESTROY 的窗口不再投递。
  - `DetachSecondaryWindow`：`Confirmed` 或 `WindowGone` 时移除路由并返回 true；`WindowGone` 另对该 target 补发 `CloseProducerContactsForTarget`。`Rejected` 或 `TimedOut` 时保留路由并返回 false，“只有证明停产才移除路由”不变：窗口不存在即无法再产出，WM_DESTROY 收尾在窗口失效之前完成。
- 测试：新增 `TestOwnerAckWait`（假时钟）。覆盖：等待前销毁立即返回；等待中销毁在 3 个分片内返回；WM_DESTROY 的最终回执直接确认；旧请求的迟到回执不算确认；失败回执不算确认。
- 复跑：完整 `--no-window` 全部通过（EXIT=0），Draw3 鼠标输入 PASS，接触测试无失败。
