# C2.3 S1 设计：自适应保持门槛 + 收敛期预测常开

依据：`research/stop-convergence-options-20261130.md`（真实 ink_stroke_modeler 离线回放 + 09-19 回归场景）。本设计只改普通笔（Pen/HardPen，即 `endpointTool`）的停笔收敛，其他工具不变。

## 1. 边界

| 文件 | 改动 |
| --- | --- |
| `Draw3.InkPrediction.cppm` | `ActiveStroke` 增加移动间隔样本环（16 个 double + 计数）和 `settlingTaperReferenceTime`；`EndpointAdmissionState` 增加诊断计数（钉点跳距、恢复丢弃数、进入时样本年龄与门槛）；导出新纯函数声明 |
| `Draw3.StrokeGeometry.cpp` | 新纯函数：`RecordPenMovementInterval`、`ResolveEndpointSettlingHoldSeconds`、`FilterSettlingPredictedResults`；`ShouldStartEndpointSettling` 增加保持门槛参数；`BeginEndpointAdmission` 在清空预测前锁存笔锋参考时间；`RebuildPredictedPoints` 在收敛/恢复期把预测点时间夹到参考时间；`ActiveStroke::Reset` 清理新字段；probe 新增用例 |
| `Draw3.DrawingController.cpp` | Move 分支（约 26400 行）在真实移动时记录间隔；空帧分支（约 32390 行）改用保持门槛；Pen 预测调用处（约 32790 行）允许收敛期预测并过滤；InputTrace 诊断行 |
| `.trellis/spec/native/runtime-and-rendering.md:417-421`、`.trellis/spec/native-desktop/input-and-ink.md`“笔锋长度约束与停笔重平滑” | 更新合同 |

不改：

- `ink_stroke_modeler`；
- 弹簧、Kalman、采样参数；
- RTS / WM_POINTER 取点；
- 终点门禁 / 钉点 / 恢复门禁的判定规则；
- `kUp` 终态门禁；
- 模型时钟停止；
- 冻结条件；
- UInk 与 GPU 布局；
- 测试宿主 `inkStrokeModelerTest`。

## 2. 自适应保持门槛（R1）

```
RecordPenMovementInterval(stroke, interval)
    // 只在真实位置变化（positionMoved）且非终态时调用
    // interval = 本次真实输入时间 - 上次真实移动时间（真实 QPC，不是模型时间）
    // interval <= 0 或 >= 50 ms（停顿、冻结、断档）不入样本

ResolveEndpointSettlingHoldSeconds(stroke, frameInterval) -> seconds
    样本 < 4 : min(2.5 * frameInterval, 0.040)
    否则     : clamp(2.5 * median(样本), frameInterval, 0.040)

ShouldStartEndpointSettling(sampleAge, frameInterval, holdSeconds)
    = 有限 && frameInterval > 0 && sampleAge > max(frameInterval, holdSeconds)
```

- 调用处只把第三个参数换成 `ResolveEndpointSettlingHoldSeconds(...)`。这样旧的“单个空帧仍是 Tracking”成为新规则在样本少、帧间隔短时的特例。
- 样本环按笔划（`ActiveStroke`）独立，多 contact 互不污染。断触续接沿用被续接笔的样本，与笔锋缓存同样处理。
- 为什么是 2.5 倍、上限 40 ms：
  - 120 Hz 触摸的中位间隔约 8.35 ms，门槛约 21 ms，覆盖 p99 的 17–19 ms 抖动；
  - 回放中 K = 2–2.5 是拐点；
  - 上限 40 ms 保证低速鼠标（像素量化导致间隔变长）或 60 Hz 设备的真停笔最多晚约 40 ms 开始收敛。
- 代价：真停笔时开始收敛的时刻晚 1–2 帧。这段时间维持 Tracking 预测，与现在“单个空帧保持 Tracking”的表现一致。

## 3. 收敛期预测（R2、R3）

Pen 预测调用处的条件从 `!stroke.endpointAdmission.active` 改为：

```
允许预测 = !eraser && predictionMode != Disabled &&
           (!admission.active || (endpointTool && !admission.visualPinned))
```

`Predict()` 之后、`RebuildPredictedPoints` 之前调用 `FilterSettlingPredictedResults(stroke)`：

- **收敛中、未钉住**：用 `admission` 的**只读副本**逐点跑终点门禁规则（与 `AppendEndpointBoundedModeledPoints` 同一判据）：
  - 距离停点单调减小；
  - 前向投影不超过停止平面 0.05 px；
  - 第一个不合格点及其后的点全部截掉。
  - 结果：预测只会把可见尾端往停点方向延伸，不会越过停点，也不会回摆。
- **已钉住**：不预测，与现有合同一致，尾端就是精确停点。
- **恢复中**：以 `recoveryOrigin → 当前原始点` 为方向，只保留沿该方向前进、且逐点单调向前的预测点。第一个不合格点截断；不要求越过原始点前停下，预测本来就超前。
- **预测失败或为空**：显示不预测，与现状相同。

**为什么不会重新出现 09-19 的向前抽动（P-a）**：

- 同点推进照常进行，模型在停笔期间持续追赶，不会积压追赶量；
- 收敛期的预测来自已推进的模型，Kalman 已经看到静止输入，预测会自然变短；
- 续画时 Kalman 先收到真实新点再预测，回放显示可见笔尖从停点逐帧前进（0 → 12 → 25 px，1500 px/s），没有甩出。

**为什么不会重新出现前冲回摆（P-b）**：正式几何仍走原有终点门禁；预测经同一规则过滤，可见尾端同样不越过停止平面。回放中真停笔时可见笔尖越过停点 ≤0.04 px。

## 4. 笔锋老化（R4）

现状：`ApplyLiveTipTaper` 的参考时间 = `max(lastMovementInputTime, predictedPoints.back().time)`，100% 起点按 L0 末点时间回看 `liveTipDuration`。如果收敛期的预测带着未来时间进入 L0，笔锋年龄会一直被刷新成 0，停笔笔锋永不消退；回看窗口也会随帧前移，改变笔锋形状。这违反 `input-and-ink.md`“合成 model 输出不能刷新年龄”。

设计：

- `BeginEndpointAdmission` 在清空预测之前，锁存 `settlingTaperReferenceTime = max(lastMovementInputTime, 现有 predictedPoints.back().time)`，即进入收敛前最后一次 Tracking 预测的参考时间。
  - 终态（Up）调用同样锁存，但终态不显示预测，不受影响。
- 停住阶段（门禁开启且尚未恢复），`RebuildPredictedPoints` 把每个预测点的 `time` 夹到 `≤ settlingTaperReferenceTime`；`ApplyLiveTipTaper` 在该阶段以它为参考，并在年龄为 0 时也按上一帧长度封顶（实现中 probe 发现：参考时间在未来时原封顶条件 `age > 0` 不生效，笔锋会随预测长度回弹）。恢复期已有真实移动，按正常 Tracking 时间规则。
- 效果：
  - 笔锋参考时间与回看窗口在整个收敛期固定为进入时的值，显示年龄随显示时间增长；
  - 有效长度按现有规则压缩，并以上一帧为上限（只减不增）；
  - 收敛期预测只提供几何位置。
- 真实移动或恢复解除后清零，回到正常 Tracking。现有 `liveTipLength.reset()` 的时机不变。
- 预测点半径继承最后真实点（现有规则不变）。

## 5. 诊断（R6）

“输入报点与断触接续”通道（`Inkeys::Log::Channel::InputTrace`）下，每个收敛片段输出一行：

```
[StopSettle] tcid= cid= reason=<resumed|settled|terminal|cancelled> age_ms= hold_ms= samples= pinned=<0|1> pin_jump_px= recovery_dropped= frames=
```

- 字段在 `EndpointAdmissionState` 中累计，片段结束时输出一次；
- 通道关闭时只做计数，不格式化输出；
- 用于用户实机与 8000 Hz 鼠标取证。

## 6. 数据流（普通笔，每帧）

1. 消费最新快照：
   - 真实位置变化：记录间隔样本 → 原有 Move 路径；
   - 处于恢复：`AppendRecoveryModeledPoints`，丢弃计数累加。
2. 本帧无模型输入：
   - `age = 帧真实时间 - lastMovementInputTime`；
   - 未进门禁且 `age ≤ max(帧, 保持门槛)`：保持 Tracking；
   - 否则按现有流程处理：首次进入时调用 `BeginEndpointAdmission`（锁存参考时间），然后执行停稳判定、同点 `kMove` 和门禁。
3. 预测：按 §3 判断是否允许，然后预测、过滤，再执行 `RebuildPredictedPoints`（收敛期夹时间）和 `RebuildL0DrawPoints`。
4. 冻结判定不变。

## 7. 兼容与回滚

- 行为变化只在普通笔的“空帧到停笔确认”阶段，以及收敛/恢复期的预测显示。正式几何的判定规则不变。
- 新字段只在内存中，不进文档格式。
- 回滚：
  - 撤销保持门槛参数（回到 1 帧）；
  - 撤销预测条件与过滤；
  - 撤销夹时间。
  - 三处互相独立，可分别回退。

## 8. 后续（不在本任务）

- S2 投机收敛：`StrokeModeler::Save/Restore`，用于处理 S1 剩下的、长于保持门槛的数字化仪冻结。待 S1 实机验证后单独规划。
- 真停笔预测采用一帧撤回（用户 2026-11-30 决定）；若实机后需要平滑撤回，只在显示层对可见尾端限速，另行规划。
