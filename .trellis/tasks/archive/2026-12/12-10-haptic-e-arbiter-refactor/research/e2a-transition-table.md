# E2a 转移表与等待契约（r1，待 Codex 前置审核）

依据：design §5.1、§6、§10.2、§10.5（W1–W6 修订）；E1 仲裁器 `Draw3.HapticArbiter.inl`；E0 基线（84 场景）。本表之外的事件与条件，命令序列与 E1 逐条相同（G3）。

## 1. 状态

| 名称 | 含义 |
| --- | --- |
| `canvas_`：`{bound, pointer, revision}` | 同 E1（`canvasBound_/canvasPointer_/canvasRevision_`）：后端当前绑定的是画布范围 |
| `ui_`：`{click, pointerId, sentAt, backendGen}` 或空 | 已成功 `PlayDiscrete` 的按钮点击；`sentAt` 为成功发送时刻 |
| `pending_`：≤8 个 Click | 从邮箱取出、尚未播放的凭据（替代 E1 的“取出即播放或丢弃”） |
| `deferredRange_`：`{pointer, revision}` 或空 | 保护窗口内到达、被延后处理的画布范围请求 |
| `backendGen_` | 仲裁器每次成功 `AttachPointerId` 自增 |
| `attached_` | 仲裁器视角的后端绑定：0 / 画布 pointer / Click pointer |

派生：

- **保护中**：`ui_` 非空且 `now < ui_.sentAt + ClickProtectMs(250)` 且未硬撤销。
- **硬撤销**：`!ui_.click->valid`、`context.run != ui_.click->context.run`（含 Host 停止 / 按钮开关变化使 run 为 0 或换代）。
- **Click 门禁（W4）**：存在“未结束（`!ended`，含 `awaitingReconnect`）且 `hapticEligible`”的笔划，或 `canvasPan.HasContacts()`，或 `input_.HasQuarantinedContacts()`。不再因 Touch 笔划、Laser（`hapticEligible == false`）或已结束未退休的笔划而拦截。
- **待发期限**：`click->Current(context, now)`（激活 +250 ms、按下 +5000 ms、valid、run）。

## 2. 转移表

记号：`D` = DetachPointer，`A(p)` = AttachPointerId，`T(W)` = TickContinuous，`S` = StopFeedback，`C` = PlayDiscrete(Click, 0.5)。“同 E1”表示命令与 E1 逐条相同。

| # | 事件（调用点） | 条件 | 命令 | 新状态 | W |
| --- | --- | --- | --- | --- | --- |
| 1 | 触觉段开头：硬撤销检查（原 B8 的 UI 部分） | `ui_` 非空且硬撤销 | `D` | `ui_` 清空；`canvas_.bound=false` | 同 E1 |
| 2 | 触觉段开头：保护窗口到期（原 B8 的 UI 部分，`Current()` 为假） | `ui_` 非空、未硬撤销、`now ≥ sentAt+250`、`attached_` 仍为 `ui_.pointerId` 且 `backendGen_ == ui_.backendGen` | `D`；随后若 `deferredRange_` 有效（见 #9）则按 #9 恢复 | `ui_` 清空 | W6（计时起点改为发送时刻） |
| 2a | 同上，但未到期 | 激活 +250 已过而发送 +250 未到；或按下 +5000 已过 | 无命令（原会 `D`） | 保持 | W6 |
| 3 | B8 画布部分（`CanvasBindingInvalid`） | — | 同 E1 | 同 E1 | — |
| 4 | M13 取到范围请求（B9–B12） | 保护中 且 本请求不是合格书写（下列“合格书写”为假） | 无命令 | `deferredRange_ = pointer`；`uiSource` 不清；`presetTool_` 照原更新 | W1 |
| 5 | 同上 | 保护中 且 合格书写：`active` 中有身份匹配的合格笔划（原 identityMatches 循环至少命中一条且全部匹配）且 `candidate` | 同 E1：`D`、`A(p)`、`T(W)` | `ui_` 清空（书写优先） | W2（不变断言） |
| 6 | 同上 | 未保护 | 同 E1 | 同 E1 | — |
| 7 | B13 / B14 循环、B15 换工具重设、B7 绘制开关 | — | 同 E1（保护中 `canvas_.bound==false`，这些分支本就不发命令） | — | — |
| 8 | B2（Begin 未匹配） / B3–B4（End 匹配） / B20（掌触） / B5（seal） | 保护中 | 无后端命令（窗口 `Reset` 等邮箱操作照旧） | `canvas_.bound=false`；`ui_` 保留（B2/B3/B5 原清空 `uiSource`，此处不清） | W1 |
| 8a | 同上 | 未保护 | 同 E1 | 同 E1 | — |
| 9 | 保护窗口结束后的范围恢复（#2 之后同一段内） | `deferredRange_` 非空、`deferredRange_.revision == env.PointerRevision()`、`FrameContinuousAllowed()`、`DrawingHapticsEnabled()`、无未结束的合格笔划 | `A(p)`；若 `CanvasHapticsAvailable` 则 `T(preset)` | `canvas_ = {true, p, revision}`；`deferredRange_` 清空 | W1 增补（§10.2） |
| 9a | 同上 | 任一条件不成立 | 无命令 | `deferredRange_` 清空（代际变化时等待新的范围请求） | — |
| 10 | Click 提取（原 M16） | 每段一次：`Take` 直至空，全部放入 `pending_`（过期者照原丢弃并记录） | — | — | W5 |
| 11 | Click 服务：按 `activatedAt` 升序（并列按槽位序）逐个处理 | 待发期限已过 | 丢弃（记录 `expired/cancelled/run_changed`） | — | W4/W5 |
| 12 | 同上 | 门禁关闭（§1） | 保留，停止本段服务 | — | W4 |
| 13 | 同上 | 保护中且同 pointer | `C`（不 `D`） | 成功：`ui_ = {新 click, sentAt=now}`；失败：丢弃该 Click，`ui_` 不变 | W5 |
| 14 | 同上 | 保护中且异 pointer | 保留（等窗口结束或自身期限） | — | W5 |
| 15 | 同上 | 未保护 | 同 E1：`D`、`A(p)`、`C`；`A` 失败 → `D`（B19）并丢弃、处理下一项；发送失败 → `D` 并丢弃、处理下一项 | 成功：`ui_ = {click, p, now, backendGen_}`，`canvas_.bound=false` | W5（失败后尝试下一项；不保留失败项，避免每帧重复 COM 查询） |
| 16 | Run 尾部 B21 | — | 同 E1（`S`） | — | — |

“合格书写”判定（#5）复用 E1 触觉段 identityMatches 循环：存在至少一条 `present && pen && !ended && !awaitingReconnect && hapticEligible` 且全部身份匹配。Begin 后被 Pan 吞掉或建笔失败时不存在这样的笔划 → 按 #4 延后（不抢占）。

## 3. 服务时点与等待契约

`ServiceClicksAndLifecycle(env)` = 表中 #1、#2（含 #9）、#10–#15，不含画布范围处理（#3–#8）。

| 路径（DC） | 动作 |
| --- | --- |
| 触觉段 `ServiceFrame`（原位置） | 完整执行（#1–#15） |
| 环境泵返回 true：`WaitForWake(environmentWait)` 前与 `continue` 前 | `ServiceClicksAndLifecycle` |
| 挂起白板：`WaitForWake(250)` 前 / `continue` 前 | 同上 |
| 白板重建 `continue` 前、合成变化失败 / `PrepareManualCanvas` 失败 / 恢复中 / 帧延迟熔断 / ULW 失败的 `continue` 前 | 同上 |
| 普通空闲：`WaitDequeue`（无限） | 仲裁器有期限（保护到期、`pending_` 最早待发期限）时改为 `WaitForWake(idleWakeGeneration, 距最近期限)`，返回后 `continue`（记录由下一轮 `tryConsumeOneIngress` 处理）；无期限时保持原 `WaitDequeue` |
| `WaitForWake(..., retryWait / canvasDebugWaitMs)`、激光 Hold `WaitForWake(timeout)`、活动接触期限等待（`nearestDeadlineQpc`） | 超时取 `min(原超时, 距仲裁器最近期限)` |
| 帧节拍 `waitForPacedFrame`、`WaitForFrameDeadline` | 不改（上限一帧） |

每轮至多一次批量提取 Click 邮箱：跳过路径 `continue` 不再到达 `ServiceFrame`；空闲路径不提取（发布 Click 时的控制唤醒会立即结束等待，下一轮服务）。`CaptureWakeGeneration`、出队、ACK、复查顺序不变；Z3a/Z3b/Z3cBefore/Z3cAfter 基线在 E2a 中逐条不变（发布即唤醒）。

## 4. 白名单场景映射（E2a 先以失败用例复现）

| W | 新增 / 改期望的场景 |
| --- | --- |
| W1 | S8（Enter 不再截断）、S13（seal 不截断）、W1b、W1a（B2 不截断）、新 W1c（保护中 Up 终态，Laser 笔）、新 W1d（保护结束后恢复预设） |
| W2 | S17（不变断言） |
| W3 | S14、X6a/X6b/X7a/X7b（跳过路径上同轮服务）、S33（挂起期间服务） |
| W4 | S18b（Up 已发布未消费：保留至期限，消费退休后播放）、S35a/S18e（Laser 中播放）、S7e（隔离：保留至期限） |
| W5 | S19、S19b、W5a（同笔直接 C）、W5b、W5c |
| W6 | S15、S20、W6a、W6b、S40、新 W6e（空闲等待按期限唤醒解绑） |

其余 70 余个场景期望逐条不变（G3 按“场景 + 命令位置 + 触发条件”核对）。

## 5. 请审核

1. 转移表是否完整（每个调用点 × owner）；#4/#5 的“合格书写”判定、#8 保留 `ui_`、#9 恢复条件、#15 失败即丢弃（偏离 §10.2“保留至期限”）是否成立。
2. W4 门禁取“未结束（含 `awaitingReconnect`）且 `hapticEligible`”的理由：续接等待中的笔划仍可能继续书写，视为进行中；与 design §5.1 原文“非 awaitingReconnect”冲突，此处以“不抢占书写”为准。
3. 等待契约：空闲 `WaitDequeue` 改 `WaitForWake` 后由下一轮处理记录，是否影响非触觉行为（Down 处理推迟一轮）；是否遗漏等待点。
4. 硬撤销仍立即 `D`（E3 才分类 Teardown 与补停 W10）。

## 6. r2 修订（Codex `codex-e2a-table-review-r1.md`；本节优先于前文）

### 6.1 延后范围的生命周期（阻塞 1）

- `deferredRange_` 只在 #4 写入；以下任一事件使其**失效**（清空）：seal（B5 位置）、B8 画布部分的 `leave` 或 `!continuousAllowed`、Begin 未匹配（B2 位置）、End 终态（B3/B4 位置）、B14 身份不符、掌触（B20 位置）、硬撤销 / run 变化、M13 取到新的范围请求（新请求取代旧候选）。
- #5（合格书写）消费本次请求并清空 `deferredRange_`；合格书写的判定改为“本段 B13 循环中**实际**有身份匹配的合格笔划被 Tick”之前，已在 M13 分支里满足 `candidate` 且 identityMatches 循环至少命中一条（与原 B12/B13 的同一条件）。仅 Begin 匹配、仅存在笔划、仅 Attach 成功都不算。
- #9 恢复只在**未保护**的触觉段（`ServiceFrame` 内、#2 之后、M13 分支之后）执行：本段 M13 未取到新请求；`deferredRange_.revision == env.PointerRevision()`；`env.FrameContinuousAllowed()`；`CanvasHapticsAvailable` 的门禁部分 `env.CanvasGateOpen()` 与 `env.DrawingHapticsEnabled()`；无未结束的合格笔划；`attached_` 不是画布 pointer。**全部通过才 `A(p)`，`A` 成功才置 `canvas_.bound=true` 并 `T(preset)`**；任一不通过则清空 `deferredRange_`、不发命令。跳过路径上的 `ServiceClicksAndLifecycle` 不做 #9（只做 #2 的 `D`），候选留到下一个完整触觉段。
- #2：到期时无论绑定代际是否仍匹配都清空 `ui_`；只有 `attached_ == ui_.pointerId && backendGen_ == ui_.backendGen` 时发 `D`。

### 6.2 撤销与 run 变化（阻塞 2）

- 硬撤销即刻 `D`（`D` 内含 Stop，不另发 `S`）。被撤销的是正在播放的项时，`pending_` 中的后续项不再享受“同笔直发”，按 #15 走 `D→A→C`。
- run 变为 0 或换代：清空 `pending_` 中旧 run 的项（记录 `run_changed`）、清空 `deferredRange_`、按硬撤销处理 `ui_`。
- #13/#15 在 `C` 之前重读 `click->Current(ButtonContext(clicks_->Run()), Now())`（与 E1 的 B18 前复核相同），覆盖 Attach 期间发生的撤销。
- `OnRunExit`（B21 `S`）与 `OnRunScopeEnd` 同时清空 `ui_`、`pending_`、`deferredRange_`；Host 停止后 Shutdown 照旧。

### 6.3 同 pointer 直发的范围（重要 1）

#13“同笔直接 `C`”只在：当前保护中、`ui_` 存在、`attached_ == ui_.pointerId == click.pointerId` 且 `backendGen_ == ui_.backendGen`。画布预设 → Click（无论是否同 pointer）一律走 #15 的 `D→A→C`（同 E1）。

### 6.4 设计冲突定稿（重要 2）

- W4 采用 design §6：`awaitingReconnect` 的合格笔划**阻挡**待发 Click（保留至期限），但不触发 W2 抢占（W2 只看 B13 实际 Tick 的笔划）。
- 失败处理区分两类：被门禁或保护阻挡 → 保留至待发期限；实际 Attach / Send 失败 → 记录原因、丢弃、尝试下一项（已执行的 `D` 使旧 owner 失效：`canvas_.bound=false`、`ui_` 清空）。

### 6.5 等待契约（阻塞 3，取代 §3 表中“普通空闲”一行）

- 两处无限 `WaitDequeue(record)`（普通空闲、激光 Hold 期限计算失败分支）：仲裁器有期限时改为“`WaitForWake(gen, 距期限)`；返回后若 `TryDequeue(record)` 成功则在**原位置** `processCommandAndReconcile(record)`”，否则 `continue`（纯触觉超时回到下一轮）。无期限时保持原 `WaitDequeue`。`CaptureWakeGeneration`、二次复查、诊断停点不变。
- 有超时的等待取 `min(原超时, 距仲裁器期限)`：环境泵 `environmentWait`、挂起白板 250 ms、载入重试 / 画布调试 `WaitForWake`、激光 Hold、光栅失败退避（16/250 ms）、活动接触期限等待（并入 `nearestDeadlineQpc`；橡皮空闲等待以 `hasDeadline=true` 传入）、纯上层 `WaitForFrameDeadline`、拒收接触节拍。帧节拍 `waitForPacedFrame` / 提交前相位等待保持原呈现期限（上限一帧）。
- 泵回调内部长操作、ULW 阻塞 `Map` 无可传超时：已知限制，期间到期的项在其后最近的服务点处理（W3 的承诺范围止于“跳过路径在 `continue` / 等待前服务”）。
- 仲裁器期限 = min(`ui_.sentAt + 251`（保护含 +250 当刻，见 §7）, `pending_` 中各项首个失效时刻 `min(activatedAt + 251, downAt + 5001)`)；手动时钟下按测试时钟换算（轨迹夹具中期限唤醒由步进锁控制）。

### 6.6 队列与边界（建议）

- 每段至多一次批量提取：`Take` 直到邮箱空或 `pending_` 满 8 项；满时停止提取（剩余留在邮箱，下次再取）。排序键 `(activatedAt, 提取序)`，稳定排序。
- 期限边界按 `Current()`：`now - activatedAt <= 250` 有效，`251` 起失效；`downAt` 同理 `5000/5001`。

### 6.7 G3 映射修订（取代 §4）

| W | 预期改变的基线（按命令位置核对） |
| --- | --- |
| W1 | S08、S13、W1a、W1b、S35b（第 7 步 B2 在保护中）；新增 W1c（保护中 Laser Up 终态）、W1d（保护结束后恢复预设）、W1e（保护中 seal 后到期不恢复） |
| W2 | S17（命令不变） |
| W3 | S14、S33、X5、X6a/X6b、X7a/X7b |
| W4 | S18b、S35a（含 S18e）、S07e |
| W5 | S19、S19b、W5a；W5b、W5c 命令不变（失败后尝试下一项本已如此） |
| W6 | S15、S20、W6a、W6b、S40、Z3cBefore、Z3cAfter（`Advance(260)→Wake` 的解绑时点）；W6c、W6d 不变；新增 W6e（空闲期限唤醒） |

其余基线逐条不变；任何额外空轮、重试命令或 Down / ACK 改序须按 G3 查明来源。

### 6.8 r3 修订（Codex `codex-e2a-table-review-r2.md`，开工前定稿）

- #5（W2 抢占）的条件再加 B13 实际 Tick 的门禁：`candidate && identityMatches 命中 && env.DrawingHapticsEnabled() && env.CanvasGateOpen()`；任一不满足按 #4 延后（不发命令）。
- #9：要求 `attached_ == 0`（#2 刚解绑）；`A(p)` 成功后复查 `env.PointerRevision() == deferredRange_.revision` 与门禁，不满足立即 `D`、`bound=false`、清空候选；满足才置 `bound` 并 `T(preset)`。
- #8 扩展到**匹配**的 Begin：保护中无论 Begin 是否匹配都不发命令、不清 `ui_`（避免 Pan 吞掉 Down 后经 #6 截断 Click，也不丢失 #1 的撤销依据）；`ui_` 只由 #1、#2 或通过校验的 #5 结束。
- 两处定时替代：`gen = CaptureWakeGeneration(); if (TryDequeue(record)) 原位处理; else { WaitForWake(gen, 距期限); if (TryDequeue(record)) 原位处理; else continue; }`，每次等待至多原位处理一条记录。
- `PrepareFrameLatency` 内部阻塞以帧间隔为上限（`1000/target_fps`），不另设服务点；列为已知上限（≤ 1 帧）。
- 剩余细节在 E2a 阶段审核中由 Codex 对照实现复核。

## 7. 实现记录（12-11，E2a 实现）

- 位置：`Draw3.HapticArbiter.inl`（`ServiceUiLifecycle` #1/#2、`TakeRangeWhileProtected` #4/#5、`RestoreDeferredRange` #9、`ExtractClicks` #10、`ServiceClicks` #11–#15、`ServiceClicksAndLifecycle`、`NextDeadlineMs`）；DC 服务点与等待见 `e2-callsite-mapping.md`。
- 保护窗口边界与 `ClickSource::Current` 一致：`now - sentAt <= 250` 为保护中，`251` 起到期；期限唤醒取 `sentAt + 251`。
- 保护判定排除已硬撤销的 Click：事件点遇到已撤销、尚未经 #1 处理的 Click 时走 E1 路径（与 E1 同样 D 并清归属）。
- #12 门禁先丢弃全部失效项再判断，避免被阻挡的后续项过期后期限为 0 的空转；门禁、异笔保留各只记一次（轨迹 `click gate` / `click hold`），失效丢弃记 `click expire`。
- #14 异笔保留时继续检查后续项（同笔项可直发）。
- 新调用点编号：#9 恢复的 Attach / 复查失败 Detach 记 B22，预设 Tick 记 B23。
- 跳过路径的批量提取不记录空取（完整触觉段照原记录，保持 `click0` 计数含义）。
- 轨迹录制器：`click gate` 改由仲裁器显式事件输出（原为下一次取出时隐式补记），E1 等价流程的行位置不变；新增 `ClickGate/ClickHold/ClickExpire` 标记。S14 第 3 步回执由“取出或丢弃”改为“首个触觉段”（E1 中二者为同一段；E2a 已在泵步内播放，注入序列不变）。
- 新增场景：W1c（Laser 书写中 Click 后 Laser Up）、W1d（延后范围到期恢复）、W1e（seal 作废延后范围）、W6e（空闲按期限自行唤醒，E1 上以“等待未在期限返回”失败）。
- G3 结果：E1→E2a 变化的场景为 S07e、S08、S13、S14、S18b、S19、S19b、S20、S33、S35a、S35b、W1a–W1e、W5a–W5c、W6b、W6e、X6a、X6b，全部在 §6.7 映射内；S17（W2）、S15、W6a、S40、X5、X7a/X7b、Z3cBefore/After 未变。S33 挂起期间取出的 Click 因 seal 隔离仍按下的笔而被门禁保留（W4 隔离规则），不是漏服务。
- 确定性：录制后再连跑 2 次 88/88 一致；E2a 门禁 `scripts/e2a_gates.py` PASS。

## 8. E2a 阶段审核 r1 的处理（`codex-e2a-stage-review-r1.md`）

| 意见 | 处理 |
| --- | --- |
| 硬撤销 / 到期的 Click 在事件点被清掉而不解绑 | `OnCanvasContactBegin`（匹配）与 `OnCanvasContactEnd`（非取消）在走 E1 路径前先执行 `ServiceUiLifecycle`（#1/#2）；未匹配 Begin、取消 End、seal 本身会解绑，不重复 |
| 延后范围跨后端代际 / run 恢复 | 候选登记时记录按钮 run 与后端绑定代际，#9 恢复前两者都须未变；B14 身份不符清除候选；删除 #9 中“任意进行中 Pen”额外拦截，只保留表中的“未结束且合格” |
| 满队列后邮箱余项失去服务机会 | `ExtractAndServiceClicks`：因队列满停止提取、服务后又有空位时再提取并服务，直到邮箱空或队列仍满（仍满时各项均有期限） |
| B16 前未复查本项有效期 | #15 先 `DropIfInactive`（与 #11 共用），过期即记录丢弃、不动后端 |
| 旧 context 的 `Take` 移走新 run 有效项（E1 遗留） | `ClickMailbox::Take` 在锁内先比较 run，失配直接返回空、不丢弃；调用方下次以新 run 重取 |
| §6.5 期限写作 +250 | 统一为 `sentAt + 251`（保护含 +250 当刻）；W6a（+250 不解绑、+251 解绑）覆盖两个边界 |
| W1c 未走到受保护的 B3 | W1c 改为“绘制震动关闭 → Enter → Click → 匹配 Down → Up”，断言本步 `End -> 1` 且无 Stop / Detach（E1 在此 B3 Stop）；原 Laser 用例改名 W4a（其差异属 W4） |
| W6e 未约束等待上限 | 断言从观察到等待起至自行回到停点的真实耗时在 100–1000 ms（期望约 200 ms，对应保护窗口剩余量） |
| 录制器不再核对每个取出 Click 的去向 | 录制器登记每次取出，播放 / 门禁 / 异笔保留 / 失效任一事件即为已处置；场景结束仍未处置记 `click undisposed` 并判失败 |
| S14 第 3 步回执变弱 | 不另加断言：基线逐行冻结“泵步内 play 先于 `skip pump`、下一段只有 `B8 Detach`”，任何偏离即比对失败 |
| W1e 未隔离 seal 清理 | 不采纳：seal 必经 M6 范围 Reset，同轮必有 Leave，二者不可分；W1e 验证的是两者共同的结果 |
| G3 映射 | S07e 记 W4/W5，W4a（原 W1c）记 W4 |

## 9. E2a 阶段审核 r2 的处理（`codex-e2a-stage-review-r2.md`）

| 意见 | 处理 |
| --- | --- |
| r1 的事件点提前收尾造成重复停止 | 撤回（取代 §8 第 1 行）：事件点对已撤销 / 到期的 Click 只清归属，同 E1。匹配 Begin 会重排范围请求，下一段 B9 在画布未绑定时必然解绑；普通 Up 由 B3 停止播放、取消由 B4 解绑；残留的空绑定由下一次范围请求或 Click 解除，不再播放任何波形 |
| 延后范围在 Attach 期间换 run 仍会登记 | run 核对并入 `stillValid`，Attach 前后都检查 |
| 重提取无单轮上限 | 每次服务至多再提取一次；仍有余项记 `mailboxBacklog_`，`NextDeadlineMs` 返回 0，下一次等待立即返回、下一服务点继续 |

## 10. E2a 阶段审核 r3 的处理（`codex-e2a-stage-review-r3.md`）

- r2 三项确认关闭；Up / Cancel 的 E1 理由被接受。
- 反例（匹配 Begin）：Click 播放中被硬撤销，另一笔匹配 Down 清掉归属，窗口线程在 B9 前因 `WM_POINTERCAPTURECHANGED` 清掉重排请求，B8/B9 都不解绑，已撤销的 Click 播完。处理：匹配 Begin 遇到**已硬撤销**的 Click 保留归属，由下一段 #1 立即解绑；仅到期的 Click 仍同 E1 清除（离散波形已结束）。代价：该罕见时序下若重排请求仍在，同段 B9 会再解绑一次（`DetachPointer` 幂等），不影响普通路径。

