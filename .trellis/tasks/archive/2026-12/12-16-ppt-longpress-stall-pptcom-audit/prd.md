# PPT 长按翻页：按钮在按住时自行抬起

## 背景

12-15 任务（`archive/2026-12/12-15-ppt-page-turn-interrupt-animation`）把翻页改成直接调用 `View.Next/Previous` 后，已经实机通过。12-16 两轮实机日志确认了两个长按问题的根因（`research/log-analysis-1216.md`、`research/log-analysis-1216-r2-and-codex.md`）。

## 用户裁定（12-16）

- **本任务只修"按住时按钮自己抬起、长按中止"。**
- 长按中途停顿约 1 秒：时间全部耗在 PowerPoint 的 `View.Next` 调用里，Inkeys 侧没有多余结构，**不处理**。
- PptCOM 多余结构清理、维护约束落 spec：不在本任务范围。调查记录保留在 `research/`（`claude-findings.md`、`constraints-draft.md`、`log-analysis-1216-r2-and-codex.md`），以后另开任务。

## 问题

鼠标或手指按住 PPT 翻页控件的上一页/下一页做长按连翻，翻过若干页后，按钮视觉上自己抬起，连翻停止，但物理上仍按着。

## 要求

1. 已接纳的方向键按压和长按连翻，不能因为每次换页时例行的画布准备（Draw3 先报"恢复中"、新页呈现后清除）而被取消或停止。这与 `native-session-ui3.md:57`（持续长按允许跨同会话的 page target revision）以及 `PageControl.cpp:2809` 的设计意图一致。
2. 以下边界保持不变，仍会取消或拒绝：
   - 放映场次变化、布局 epoch 变化、白板切换或覆盖、控件隐藏或锁定、捕获丢失、窗外松手的清理；
   - 真实画布故障（Conflict / ReadFailed / PresentFailed / Failed）；
   - 新按下的准入：页面确认之前，以及画布恢复状态变化期间，新的 Down 仍然被拒绝；
   - 页码/重试按钮的点击判定和重试身份。
3. 停顿、加载提示、PptCOM 不做任何改动。
4. 改动最小：只改 `PageControl.cpp`，不改模块接口（`.cppm`），不改 Draw3、原生 PPT 业务或 PptCOM。（12-16 第一轮审查后用户批准修订：另在 `Bar.Scene` 新增只读查询 `CommittedButtonContains`，用于恢复期间按已提交几何判断移出，见 `design.md`。）

## 验收

- [x] 离屏测试：按住方向键期间，发布一次例行 `Kind::Recovering` 再清除，按压不被取消，长按继续重复；按压期间收到一次命中为空的 Move 也不会停止长按。
- [x] 离屏测试：真实故障类状态（如 `Kind::Failed`）仍会让按压失效；画布恢复状态已变化、但新帧尚未提交时，新的 Down 仍被拒绝（实际界面中，准备期间按钮本来就不可命中）。
- [x] 现有 PageControl 离屏测试与 headless `--page-control-only`、`--ui-pointer-only` 通过。
- [x] 实机：鼠标和触摸分别长按跨多页，不再中途抬起；松手、拖出按钮、白板切换、结束放映的行为不变。（12-16 用户实机通过）
