# 第二轮实机日志与 Claude/Codex 对照（`Logs/2026-12-16T12-49-11.log`）

采集条件：`INKEYS_PPT_PERF=1`、`INKEYS_PPT_TIMING=1`，以及"手写笔触觉反馈诊断输出"（`channels=Haptics`，翻页控件 UiDiag `[Input]` 1935 行）。两个问题都复现了。

Codex：T3 原生委派 `codex / gpt-6.2-sol`，`reasoningEffort=high`，只读要求写在提示词里（不是系统沙箱）。报告全文在子线程 "PPT 长按停顿与按钮自行抬起定位审查"。

## 问题二：按钮自行抬起【日志确认 + 代码确认】

### 现象（两边一致）

`bottom-right` 表面有 4 次按压，在用户松手之前就被取消（ticket 1/4/7/9）。另有一次发生在放映退出（ticket 2），属正常。四次的链路完全相同：

```
publish_accepted（新页可信）  t
timer_cancel native_semantic_or_workspace_invalid   t + 5…11 ms   ← PointerTimer 50 ms 检查
WM_CANCELMODE → capture_release → session_reset   （按钮视觉抬起，长按停止）
真实 WM_LBUTTONUP                                    1.6–3.6 s 之后
```

| ticket | 取消时刻 | 之前最近的 publish_accepted | 真实 Up |
|---|---|---|---|
| 1 | 12:49:25.463 | 25.453（页 3/6） | 27.129 |
| 4 | 12:49:44.170 | 44.162（页 3/6） | 47.379 |
| 7 | 12:49:53.728 | 53.717（页 3/6） | 55.924 |
| 9 | 12:50:01.363 | 01.358（页 2/6） | 03.398 |

- 取消时已提交的输入状态是 `mode=1 visible=1 locked=0`，语义修订号与按下时相同（6/14/14/14）。不匹配出在 `NativePointerCurrent` 里"已提交输入状态 vs 实时 PPT 快照"的比较上（`PageControl.cpp:3402-3410`）。
- 被取消的这几次按压之前，没有出现过 WM_MOUSELEAVE。整份日志里该表面唯一一次 0x2A3 在 12:49:31.439，属于放映退出那一段。**我此前把 B1（WM_MOUSELEAVE）列为首要嫌疑是错的，已被实测否定**；它只是代码里存在的风险，这次没有发生。

### 根因（Claude 补全，代码确认）

Codex 指出"日志缺少失败瞬间双方的字段，无法区分是哪一项不匹配"。我沿代码追到了具体的那一项：**画布恢复状态 `pptRecovery`**。

1. 每换一个放映目标页，Draw3 先发布一次"恢复中"作为恢复债务：`Draw3.DrawingController.cpp:32577-32589`（`SetPresentationTarget` 目标变化 → `publishRecoveryProgress(Recovering, None)`，注释"新建恢复债务后……必须用真实 Present 回执结算"）。新页真正呈现之后，再在 `:38625-38632` 发布 `None`。
2. Host 把它投影为对外状态，并赋予新的修订号：`Draw3.Host.cpp`（`ObserveRecovery` → `RetireRecoveryForDesiredLocked`，`next.revision = ++recoveryRevision`）。
3. 原生每轮把它投影成 `PptRecovery::Kind::Recovering`（`Ppt.Recovery.h` `Project`：状态为 Recovering 即 `kind=Recovering`），并通过 `PublishCanvasRecovery` 发布给翻页控件（`IdtPlug-in.cpp:1541-1545`，`Ppt.cpp:362-376`、`:136`）。
4. 翻页控件把 `pptRecovery` 当作按压身份的一部分：
   - 50 ms PointerTimer：`NativePointerCurrent` 比较 `input.pptRecovery == ppt.recovery`（`:3409`）→ 不等则 WM_CANCELMODE（`:3686-3688`）。**这就是实测命中的路径。**
   - 输入语义修订号：`CommitInputPresentationLocked` 的身份包含 `pptRecovery`（`:518`）。如果恰好有一帧在"恢复中"期间提交，语义修订号会跳变，同样会触发取消。
   - worker 的 WM_MOUSEMOVE：`pressedPptRecovery != livePpt.recovery` → 取消（`:3014`）。
   - `AssignLoadState` 在 Recovering 时把三个按钮都设为不可交互（`:1058-1061`），命中测试随之禁用（`Bar.Scene.cpp:755`）。按住期间若有 Move，就会 `hit=0` → 长按停止、视觉抬起（`:3056-3070`）。触摸 Move 很频繁，这条更容易发生。
5. 窗口长度：日志里 `publish_accepted → document_ready` 共 27 次，p50 10 ms、p90 13 ms、max 27 ms。50 ms 定时器落进这个窗口的概率约 20–50%，长按翻过几页就大概率撞上一次，与"翻了一些页后自己抬起"相符。

结论：这和 `:2809` 的设计意图（"已接纳的按压继续保留；页面 ACK 前只关新业务准入，不取消整段手势"）相矛盾。每页例行的"恢复中"本来只应挡住新的输入准入，却连已接纳的按压一起取消了。**这不是鼠标特有的问题**，触摸和笔走同一个 PointerTimer，也会受影响。

### 修复建议（最小改动，待批准）

让"已接纳按压的继续条件"不受例行页面准备影响，同时保留真实故障的边界：

- 加一个纯函数，例如 `PressRecoveryIdentity(state)`：`kind` 为 `None` 或 `Recovering` 时返回空状态，其余故障类（Conflict/ReadFailed/PresentFailed/Failed）原样返回。
- 在三处继续条件里改用这个归一化后的身份：`NativePointerCurrent`（`:3409`）、`CommitInputPresentationLocked` 的 `same` 判断（`:518`）、worker 的 WM_MOUSEMOVE 取消条件（`:3014`）。
- **不改**以下几处：WM_LBUTTONDOWN 准入（`:3098-3100`，新按压仍要等页面 ACK）；WM_LBUTTONUP 的点击判定（`:3207`，页码/重试按钮仍按原始身份）；`InvokePptPreview` 的 `CanRetry`；场次、布局 epoch、工作区切换、真实隐藏、捕获丢失，这些照旧取消。
- 按住期间 Move 撞上 `interactive=false` 这条：需要在设计里定一个做法，二选一。其一，已按下的方向键在 Recovering 期间继续判定为同一按钮命中；其二，Recovering 的按钮锁定也像状态文字一样，等 500 ms 门控到点才生效（见 `Bar.Scene.cpp:757` 重试按钮的先例）。前者改动更小。
- 验证：鼠标和触摸分别长按跨页，确认不再中途抬起；窗外 Up、真实捕获丢失、白板切换、真实画布故障时仍正确取消。补 1 条离屏测试：按住期间发布一次 `Kind::Recovering → None`，按压不被取消，且新 Down 在窗口内仍被拒绝。

Codex 另提出可以先加"失败谓词 + 双方值"的诊断，再修。代码链路已经确认到 `pptRecovery`，可以直接修；但修复里建议给 `timer_cancel` 日志补上是哪个谓词失败，方便以后排查。

## 问题一：停顿约 1 秒【两轮日志确认，两边一致】

- 第二轮 319 次翻页：`invoke` p99 906 ms、最大 1269 ms；排队最大 10 ms，焦点交接最大 0.5 ms。最慢一次 12:49:36.557 的 `Next`：invoke 1269 ms，端到端 1273 ms。
- 两轮中超过 100 ms 的慢调用（第一轮 20 次、第二轮 15 次），开始前最近一次观察到的页码**全部是 5/6**。第二轮 15 次都伴有相邻的 `long_press_repeat`。同一页上也有快的调用。
- 慢调用期间 owner 线程在等 rootGate（`observe-session-commit` 约等于 invoke 时长），并没有在调用 Office。
- Codex 补充：调用进行中降低长按频率，只能减少被丢弃的无效请求，缩短不了已经进入 Office 的那次调用；主动拉长两次调用的间隔才可能减少抢占动画，但会让快页也变慢，收益要同一份文稿对照才知道；长按时隐藏 `navigationWaiting` 能减少提示闪现，但也会把真实的慢反馈藏起来。

结论：PowerPoint 处理第 5 张某些动画步骤的 `Next` 本身就慢。Inkeys 侧没有多余结构可以去掉，也无法缩短这次调用。建议用 Inkeys2 1019a 对同一份文稿做对照，再决定要不要做产品层缓解。

## 审查我此前的笔记（Codex 意见与我的裁定）

| Codex 意见 | 裁定 |
|---|---|
| B1（WM_MOUSELEAVE）是代码风险，但这次实测走的是 B2；B2 也不只限于恢复或布局动画 | **采纳**。B1 降为潜在风险；B2 已追到 `pptRecovery` |
| "rootGate 等待上界小"写法不准，上界由实际持锁的工作决定（直连持锁期间可达 0.9–1.2 s，owner 跟着等） | **采纳**，已改 |
| C1/C2 被 `ManagedCompatibilityTests.cs:256`、`:1625-1626` 反射断言 | **属实**，删除时需同步改测试 |
| C10：`RequestAnnotationExit` 有测试调用（`SlideShowSessionTests.cs:429`） | **属实**，我此前说"无调用"是错的 |
| 新增：`PresentationBeforeClose(object, ref bool)` 无引用（DISPID 2025 在 `DispatchBoundEvent` 里内联处理）；另外三个事件 helper 的 `object` 参数只传 null | **属实**，并入多余结构清单 |
| 新增：事件退休路径在 `UnbindEvents` / `TryDisconnect` / `Retire` 重复调用幂等的 `Deactivate` | 记录，低优先 |
| 新增：rootGate 内的 `PptPerfTrace` 开启时会同步经过诊断 `outputGate` 和原生回调，拉长持锁时间并增加锁依赖 | 属实，只在开启诊断时出现；约束里写成"已知例外" |
| 新增（推断）：`TryDisconnect` 在 `Unadvise` 成功、`release()` 抛异常时会重新退休并用旧 cookie 再次 `Unadvise` | 记为待证风险，有证据再补测 |
| H5 补充：ROT 扫描中途抛异常时，可能带着部分扫描选出的 `bestApp` 返回，并跳过 `bestPriority` 赋值 | 采纳为既有风险说明 |
| 约束 §2 自相矛盾："禁止新邮箱命令"与"新命令默认走邮箱"冲突 | **采纳**，改成列出现有 4 项 owner 命令和 2 项直连例外，新增能力按插件迁移约定处理 |
| 约束 §3 应写清所有权转移：临时取得由取得方配平，成功转移由接收方释放，借用的 root 和事件参数不消费引用 | 采纳 |
| 约束 §6 应保留原生 ACK 对**新输入**的门控，并明确同一合法手势可以跨普通页码、等待和画布准备发布 | 采纳，与本次修复方向一致 |
