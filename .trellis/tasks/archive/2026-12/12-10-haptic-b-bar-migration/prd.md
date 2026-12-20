# B 桌面主栏与面板迁移到激活反馈

父任务：`12-09-whiteboard-pager-pen-haptics`（D1/D2、design §4）。依赖：A。

## Goal

桌面主栏、More、属性面板全部按“动作执行即震、禁用只看按钮状态”工作，删除按业务结果决定震动的旧机制。

## Requirements

- B1 在 `ResumeMainInteraction` 的 `continuation.resume()`（`Bar.Interaction.cpp:1943`）外绑定 Bar 接收者：仅当 `barPointerHapticSession` 有效且与 worker `currentHapticMessage` 为同一接触时 `Activate` 并 `PublishProductHapticClick`；保留现有 `bar_click` 诊断（原因改为激活语义）。
- B2 删除全部 `AcceptBarButtonFeedback` 业务接受点（`research/investigation.md` §4 所列约 40 处）与函数本身；删除 `AcceptedClickScope` / `IsButtonActionAccepted` / `RejectButtonAction` / `GetAcceptedClick` 及 `Bar.Button.cpp` 14 处调用、`AcceptedClick`；业务逻辑与返回值不变。
- B3 使用 `ButtonPointerState` / 识别器的按钮由 A 自动震动，无需逐个接线；逐一核对激活即“动作执行”的时刻（主栏普通按钮、More 项与关闭、取色器、自定义色、粗细提示、笔型菜单与入口、粗细预设、激光 / 硬笔 / 软笔 / 荧光笔、构造提示、状态指示、图形 / 橡皮 / 撤回面板）；不经原语的按钮在其点击认定处显式 `NotifyActivation()`。
- B4 显式激活点（D1）：
  - 主按钮：认定为点击时（`:6684-6737`，含 Preview 不可拖布局按下即认定的情况），拖动不震；
  - 粗细滑块 / 预览 / FineDial：认定为轻点时（`:8153`、`:8194`、`:8212` 一带），拖动不震；
  - 调色板：`paletteTap.IsClick()` 认定处（`:5602`），移动不震；
  - 长按固定：粗细滑块长按锁定成功（`:7180-7221`）、图形类别长按固定成功（`Bar.GeometryAttribute.cpp:329-368`）；
  - 色块：按下改色时（`:8381`），跨块拖选不再震（同接触去重）。
- B5 禁用：只依赖 UI3 命中 / 按钮可交互状态；主栏 / More 现场 `Disable` 检查（`:6782`、`:6590`）保持不变，禁用时不会走到激活。

## Acceptance Criteria

- [ ] 全仓无 `AcceptBarButtonFeedback`、`RejectButtonAction`、`AcceptedClickScope`、`IsButtonActionAccepted` 残留（规范历史段落除外）。
- [ ] 无窗口回归：真实主栏路径（含 `RunConstructionPromptTouchRouteTest`、`RunSharedInteractionWorkerTests` 的触觉断言改写）验证笔点击一次发布、鼠标 / 触摸零次、拖出零次、主按钮拖动零次。
- [ ] 业务被拒（如 Clean 无内容）仍发布一次（AC2）。
- [ ] 完整 solution、headless、必要隐藏自检通过；BOM/CRLF。

## Out of Scope

- PPT 翻页、白板窗口（C/D）；按钮业务行为。
