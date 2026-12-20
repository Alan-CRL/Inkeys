# 实机问题调查（12-10，提交 da0e783f / ed2c8292 之后）

用户用 Surface 笔实测报告两个问题。只读调查（两路子代理），关键点主 Agent 已复核源码。

## 问题 1：桌面主栏“进入白板”按钮按下不震

主栏侧与其他按钮相同：识别器 Up 时 `NotifyActivation` 先于 `DispatchButtonAction`，`BarActivated` 已发布 Click（`Bar.Interaction.cpp` 主栏按钮分支、`UI3.Interaction.cpp` Emit）。按钮业务同步触发工作区切换，下游三处会吃掉刚发出的 Click（取决于线程时序）：

- **A（已复核）关闸 seal 截断**：clickFunc → `RequestWhiteboardActive`（`IdtState.cpp:1838`）→ `CloseWorkspaceAdmission` → `Host::SetWorkspaceTransitionPending` → `SetAdmissionBlocked`，准入代际 +1。绘制线程 `sealPresentationContacts`（`DrawingController.cpp:27744-27782`）在准入关闭时无条件 `ResetHapticPointer` + `haptics_->DetachPointer()`（内部 StopFeedback）+ `hapticUiSource.reset()`，无日志。
- **B（已复核）WM_CANCELMODE 作废已激活凭据**：监视线程 `PageControl::CancelPointerCapture()`（`IdtState.cpp:5452`）→ `Window.cpp:3086` 向主栏发 `WM_CANCELMODE`；`ObservePenHapticPointer`（`Bar.Haptics.Pointer.cpp:37-46`）对 CANCELMODE/隐藏/销毁以 `keepCompleted=false` 作废，已激活凭据一并 `valid=false`；`PublishBarPointerCancellation` 再作废一次。未取走则 `Take` 以 cancelled 丢弃，已播放则下一帧 `canvas_detach source_current=0` → StopFeedback。
- **C 环境泵期间跳过触觉段**：`environmentPending` 期间泵分支（`DrawingController.cpp:32942-33064`）直接 continue，不执行触觉段；切换超过 250ms 则 Click 过期。

A、B 都违背 `HapticRequest.h` 注释中“UI 操作自身可以切换/隐藏画布，不能截断刚被按钮启动的独立反馈”的既有约定。

## 问题 2：白板中一次极强震动，之后震动微弱或中途被打断

- **根因（已复核）画布悬停预设未对宿主控件隔离**：白板控件与图形编辑浮条在画布窗口内，WndProc 对笔的 Enter/Down/Update 照常 `hapticPointers_.Observe`（`WindowControl.cpp` 笔观察点），绘制线程 `ConsumeHapticPointer` 分支（`DrawingController.cpp:33859-33887`）的 `identityMatches` 只遍历画布 `active`，控件认领的接触不在其中 → 判定恒真 → `AttachPointerId` + `TickContinuous(InkContinuous…)`，**系统默认强度**（未传强度，`HapticFeedback.cppm` 默认值）；`hapticPenContacts()` 不计控件接触，`continuousAllowed` 仍为真；控件认领的 Down 不走 `BeginHapticContact`，也不停预设。`:33906` 换工具时在已绑定状态下按系统强度重设悬停波形。
- 笔点控件时播放系统强度的连续书写波形（“一次极强”）；Click 消费先 `DetachPointer`→StopFeedback 切断它（“中途打断”），再播 0.5 强度 Click（相比之下“微乎其微”）。
- 其他截断 Click 的路径：新范围请求 `:33864` DetachPointer 并 reset `hapticUiSource`；准入变化 seal（问题 1 的 A）；`!continuousAllowed` 每轮 `ResetHapticPointer` 导致后续 Enter/Down 形成新请求。
- 桌面主栏是独立窗口，不受此影响；桌面画布上的图形编辑浮条受同样影响。
- 后端无跨次残留强度状态（每次 Click 重新 Attach 与查询能力）；一次点击不会重复发送（同一凭据 submitted 去重）。

## 诊断要点

`[PenHaptics]` 写入日志 Haptics 通道（需“测试触控反馈”开关并重启），行内无时间戳，按先后判断：问题 2 看 `canvas_pointer` / `canvas_gate candidate=1` → backend `kind=continuous … intensity=system` → `click_consume`；问题 1 看 `click_consume sent=1` 后紧跟 `kind=stop` 且无 `canvas_detach`（A），或 `bar_invalidate … reason=cancel_mode` → `click_drop reason=cancelled`（B），或 `click_drop reason=expired`（C）。
