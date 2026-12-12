# A UI3 激活反馈与触觉合同

父任务：`12-09-whiteboard-pager-pen-haptics`（决策 D1–D4、总体设计 `design.md` §2/§3/§6）。

## Goal

提供“按钮激活即震”的公共能力：UI3 激活反馈接口与原语接入，Draw3 `ClickSource` 改按激活时刻判定有效，并修订规范。不迁移具体控件（B/C/D 负责）。

## Requirements

- A1 UI3 新增 `ActivationFeedbackSink` / `ActivationFeedbackScope` / `NotifyActivation()`：线程局部、可嵌套、析构恢复外层；未绑定为空操作；UI3 不引入 Draw3 依赖。
- A2 `ButtonPointerState::Update` 在 Up 产生 `activate != 0` 时调用 `NotifyActivation()`；`PointerGestureRecognizer` 发出主键 `Click`/`DoubleClick` 时调用；`Secondary*`、`LongPressStarted`、`LongPressCompleted`、`Cancelled` 不自动调用。
- A3 `ClickSource` 新增 `activatedAt`；`Current()` 以激活时刻 + 250ms 判定，同时保留 `downAt` 5000ms、`valid`、`run/context`；`ClickInactiveReason` 报 `not_activated`；`ClickMailbox` 其余语义（去重、8 槽、代际、取消、Clear）不变。
- A4 Bar.Haptics 新增 `Activate(const Click&, std::uint64_t now)`：CAS 写入首个 `activatedAt`。现有 `AcceptedClick`/`AcceptBarButtonFeedback` 在 A 中保持可用（抬起时调用 `Activate` 后发布），由 B 删除。
- A5 规范：`pen-haptics.md` 按父任务 design §6 修订（按钮章节、`activatedAt`、长按重复只首次、白板 cursorId 对照与 PPT 翻页的条款可由 C/D 补全细节）；`ui-pointer-session.md:164` 删除“不新增分页触觉”。

## Acceptance Criteria

- [ ] 无窗口测试：作用域嵌套与恢复；未绑定空操作；`ButtonPointerState` 同命中 Up 调用一次、拖出 / Cancel / Leave 零次；识别器 `OnPress` 在 Down、`OnRelease` 在 Up 调用，长按 / 次键 / 取消零次。
- [ ] 无窗口测试：未抬起但已激活的源可发布与消费；未激活拒绝 `not_activated`；激活超 250ms、接触超 5000ms、取消、代际变化、开关关闭均拒绝；同源第二次发布 `duplicate`；激活后写 `upAt` 不改变 `Current`。
- [ ] 既有 `draw3_haptic_tests`、`ui_pointer_tests` 按新语义更新后通过；完整 solution 与 headless 通过；BOM/CRLF。
- [ ] 桌面主栏现有震动行为在 A 完成时不变（仍由旧接受点触发）。

## Out of Scope

- 任何控件的迁移、PageControl / 白板凭据生成（B/C/D）。
