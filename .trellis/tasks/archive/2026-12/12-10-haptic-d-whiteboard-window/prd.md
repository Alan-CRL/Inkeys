# D 白板窗口主栏与翻页笔震动

父任务：`12-09-whiteboard-pager-pen-haptics`（D1/D2、design §4/§5）。依赖：A、B（复用 B 在 `ResumeMainInteraction` 的宿主绑定）。

## Goal

修复第3步回归：白板主栏与白板翻页在笔点击时按“动作执行即震”工作，Pointer 与 RTS 两种后端都可用。

## Requirements

- D1 `WindowController` 新增独立的按钮笔范围表：在 WndProc 现有笔观察点（`WindowControl.cpp:3737-3748` 一带）对 `PT_PEN`、cursorId 已知、未取消的 Enter/Down/Update 记录 `{pointerId, cursorId, sourceDevice}`，Leave / Cancel / CaptureChanged 删除；不受 `touchPanActive_`、`pointerPenContactSuppressed_` 与 `ResetHapticPointer` 影响；不改变现有画布范围逻辑与消息返回。
- D2 绘制线程 `RouteDown`（`Draw3.Environments.cppm:992-1037`）：仅对 `source == Pen`、`ContactRecord.cursorId != 0`、识别可信（RTS `PointerCursor`，非 Unknown/Conflict）的接触，按 cursorId 查找唯一在范围内的笔；Pointer 后端另要求 pointerId == contactId。生成 `ClickSource{ButtonContext(run), pointerId, downAt}`，经 `RoutedContactEvent` 新字段交控件层；Up 写 `upAt`、Cancel 置失效。多笔歧义、鼠标兼容后端、非笔 → 无凭据。
- D3 白板主栏：`BarPointerInput`（`Bar.RoutedInput.h:19`）新增凭据字段，`WhiteboardControlsHost::BarEvent`（`:162`）填入；routed 消费（`Bar.Interaction.cpp:1625-1689`）按桌面路径同样写 `barPointerHapticSession` / `currentHapticMessage`，B 的接收者即生效。
- D4 白板翻页：`Press`（`WhiteboardControlsHost.cpp:84-90`）保存凭据；`Deliver` / `Cancel` 调 `pages.Pointer*` 时在绘制线程绑定接收者，翻页场景 `ButtonPointerState` 抬起激活即震。
- D5 规范：`pen-haptics.md` 补“tablet cursorId 唯一对照当前笔范围”的按钮凭据来源与白板条款。

## Acceptance Criteria

- [ ] 无窗口测试：范围表增删与歧义拒绝；RTS / Pointer 两种来源的路由 Down 生成凭据，非笔 / 无 cursor / 冲突 / 多笔零凭据；取消失效。
- [ ] 隐藏自检（白板控件）：笔点击白板主栏按钮、翻页按钮各发布一次，鼠标零次；既有白板控件自检全部通过。
- [ ] 画布连续震动与笔书写行为不变（既有 `draw3_haptic_backend` 组合用例通过）。
- [ ] 完整 solution、headless 通过；BOM/CRLF。
- [ ] 实机（用户）：Surface 笔在白板主栏与翻页按钮上有震动；数位板 / 屏幕笔点击白板控件正常。

## Out of Scope

- 画布书写连续震动策略；桌面主栏、PPT 翻页（B/C）。
