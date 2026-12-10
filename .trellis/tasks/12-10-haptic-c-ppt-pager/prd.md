# C PPT 翻页笔震动

父任务：`12-09-whiteboard-pager-pen-haptics`（D1/D2/D4、design §4/§5）。依赖：A。

## Goal

PPT 放映的四个翻页窗口支持笔按钮震动：方向键按下即翻页即震、长按连续翻页只首次震，其余按钮点击即震；不回归 11-02 修好的笔点击。

## Requirements

- C1 抽出 `ObserveBarHapticPointer`（`Bar.Interaction.cpp:740-787`）为以 `(std::mutex&, ContactTokens&)` 为参数的共用函数（放在 Bar.Haptics 或同等位置），Bar 行为与诊断不变。
- C2 `PointerClient`（`PageControl.cpp:396/416`）各持 `ContactTokens` 与锁；`PageControlWindowProc` 在 `HandlePointer`（`:3606`）之前被动调用观察函数，不改变任何返回值、capture、光标、兼容鼠标过滤与默认处理。
- C3 `DeliverTouch`（`:3522`）仿照 `DeliverBarTouch` 做 `BindDown` / `Hold` / `Touch`，取消路径失效凭据；`SurfaceInputEvent`（`UI3.HostInput.cppm:16-45`）新增不透明 `std::shared_ptr<void> feedback`，`ProcessNativePointer`（`:3483-3498`）填入。
- C4 `PageControlInputEvent`（`:2973`）期间绑定 PageControl 接收者（凭据取自当前事件，同接触才发）；方向键按下翻页处（`:3163`）显式 `NotifyActivation()`；长按重复（`PageControlLongPressTick` `:3327-3350`）不调用；页码 / 预览 / 白板菜单等抬起点击经 `ButtonPointerState` 自动激活（同接触去重吸收方向键 Up 的二次激活）。
- C5 禁用：只依赖翻页场景命中（`Bar.Scene.cpp:188-196`、`:754-759` 已排除不可交互按钮）。

## Acceptance Criteria

- [ ] 无窗口测试（真实 PageControl 路由 / 现有 `ui_pointer_tests` 来源矩阵）：笔按方向键在 Down 发布一次、长按重复零次、Up 不重复；页码按钮 Up 发布一次；鼠标 / 手指零次；禁用按钮零次；取消零次。
- [ ] 既有 PageControl / Pointer-root 仲裁回归全部通过（M6 Pointer-only、Pointer+WM_TOUCH、Win7 Legacy 路径无变化）。
- [ ] 完整 solution、headless 通过；BOM/CRLF。
- [ ] 实机（用户）：Pointer-only 数位板与屏幕笔点击 PPT 翻页正常、无重复，Surface 笔方向键按下即震。

## Out of Scope

- 长按翻页无法打断 PPT 动画（后续单独修复）；白板翻页（D）。
