# Research: Ink Stroke Modeler 运动数据在 Draw3 中的生命周期与完整采集方案

- **Query**: 未来的单笔直线识别器如何拿到一笔完整、有序、带来源标签的 Modeler 结果（位置/速度/加速度/时间）；最便宜的采集设计是什么
- **Scope**: internal
- **Date**: 2026-12-09
- **基线**: 分支 `feature/recognition`，HEAD `2e80ea7a`。下文行号均以此为准；路径前缀 `Draw3/` = `Inkeys/Inkeys/Drawing/Draw3/`。
- **方法**: 只读源码；未运行程序，未做实测。所有“缺多少”的数字都是由代码与参数推导的结构性估计，不是测量值。

## Findings

### Files Found

| File Path | Description |
|---|---|
| `Draw3/Draw3.InkPrediction.cppm:527-638` | `ActiveStroke`：`modeledResults`/`modelScratch`/`predictedResults`/`realPoints`/`terminalContinuation`/`tailRawSamples`/`modelTimeOffset` 等字段 |
| `Draw3/Draw3.StrokeGeometry.cpp:2898-3528` | 结果转换与端点门禁、抬笔收尾、续写、恢复、模型时钟 |
| `Draw3/Draw3.StrokeGeometry.cpp:929-1004` | `FinalizeStoredStroke()`：`realPoints` → 存储点（加视口偏移） |
| `Draw3/Draw3.StrokeGeometry.cpp:490-503` | 帧率档位表（`min_output_rate` 等） |
| `Draw3/Draw3.DrawingController.cpp:27240-27310` | 落笔：`inputStartPoint`、Modeler `kDown` |
| `Draw3/Draw3.DrawingController.cpp:27607-27984` | `consumeLatestSnapshot`：Move/Up 主路径、测速、延迟抬笔 |
| `Draw3/Draw3.DrawingController.cpp:27455-27600` | `completeModelUp`：直接收尾（切工具、手掌、封笔、续接到期/被挤出） |
| `Draw3/Draw3.DrawingController.cpp:26860-27015` | 断触续接（reconnect） |
| `Draw3/Draw3.DrawingController.cpp:35843-35925` | 逐帧停笔收敛（同点推进） |
| `Draw3/Draw3.DrawingController.cpp:36255-36300` | 逐帧 Predict |
| `Draw3/Draw3.DrawingController.cpp:33206-33295` | `submitRecognitionRecord`：复制 `modeledResults` 进识别记录 |
| `Draw3/Draw3.ShapeRecognition.cppm:50-118` | `RecognitionStrokeEndReason`、`RecognitionMotionSample`/`RecognitionMotionBlock`/`RecognitionStroke` |
| `Draw3/Draw3.ContactInput.cppm:68-86, 256-281` / `Draw3.ContactInput.cpp:602-616, 929-1000, 1135-1151` | `ContactSnapshot`（含 QPC）、只保留最新 Move 的发布语义、导航有序历史环 |
| `Draw3/Draw3.Environments.cppm:938-949` | `TargetPointToContent`：客户区像素 + 视口 = 内容坐标 |
| `Inkeys/additional/ink_stroke_modeler/stroke_modeler.cc:186-222`、`internal/position_modeler.cc:17-21` | `kDown` 输出就是输入位置；弹簧加速度公式 |

---

### 0. 先要知道的两个底层事实

**0.1 Modeler 的输入是“按帧合并”的，不是逐报点。**
`PublishMove` 注释为“覆盖最新 Move；写门闩争用时允许丢弃”（`Draw3.ContactInput.cppm:259-261`），绘制线程每帧对每个 runtime 只调用一次 `consumeLatestSnapshot`（`Draw3.DrawingController.cpp:35725-35729`；手掌相关的 runtime 在 `35757-35760` 处还可能再读一次），读到的是当时最新的快照。两帧之间的中间报点不会进入 Modeler；已有诊断字段 `maxSkippedSnapshots` 专门统计跳过数（`DrawingController.cpp:4415-4424`）。另外，位移 ≤ `kRawMoveThresholdPx = 0.25f`（`DrawingController.cpp:252`）且笔状态与形状原始点都没变化的非终态快照会提前返回，不喂给 Modeler（`27729-27730`）。

**0.2 Modeler 每次 Update 会输出多个结果。**
当前档位为 `Fps120`（`Draw3.InkPrediction.cppm:81`）：`target_fps=120`、`min_output_rate=360`、`max_outputs_per_call=2000`（`StrokeGeometry.cpp:497-498`）。120 fps 下每次 Update 一般输出约 3 个结果，间隔约 2.8 ms。弹簧-阻尼参数 `spring_mass_constant = 11/32400`、`drag_constant = 72`（`InkPrediction.cpp:291`），加速度为 `a = (anchor − p)/m − c·v`（`position_modeler.cc:17-21`）。匀速稳态时 `a=0`，可得**模型笔尖落后锚点 `m·c·v ≈ 0.0244 s × v`**（例如 1000 px/s 时约 24 px，wobble smoother 在低速时还会增加额外滞后）。这个滞后量决定了第 2 节中末端缺段的长度。

---

### 1. 每条产生 Modeler 输出的路径（Q1）

下表的“存活”一列指输出能否在 `submitRecognitionRecord` 读取 `runtime.stroke.modeledResults` 时（`DrawingController.cpp:33255`）仍留在该向量里。只有普通笔（`StoredInkType::Pen`）会提交识别记录（`36954-36956`）。

| # | 路径 / 位置 | 输入性质 | 输出容器 | 提交时是否在 `modeledResults` | 说明 |
|---|---|---|---|---|---|
| P1 | 落笔 `kDown`，`DrawingController.cpp:27285-27301` | 真实输入 | `modeledResults` | 是 | `time = 0`；输出位置等于落笔点（`stroke_modeler.cc:214-221`） |
| P2 | 普通 Move（门禁未激活），`27792-27804` → `AppendRuntimeModeledPoints` → `AppendNewModeledPoints`（`StrokeGeometry.cpp:3498-3528`） | 真实输入 | `modeledResults` | 是 | 常规主体部分；按 `convertedResultCount` 增量转换成 `realPoints` |
| P3 | Move 时端点门禁激活（停笔中或恢复期），`boundedEndpointUpdate = endpointTool && (terminal ‖ endpointAdmission.active)`（`27792-27796`） | 真实输入 | `modelScratch`（每次先清空） | **否** | 有位移时走 `AppendRecoveryModeledPoints`（`27827-27832`），会丢弃不安全前缀（`StrokeGeometry.cpp:3472-3484`）；无位移时走 `AppendEndpointBoundedModeledPoints`（`27833-27839`） |
| P4 | 抬笔点作为 Move（普通笔不发 kUp，`27778-27780`），`27812-27825` → `AppendPenTerminalMovePoints` | 真实输入（抬笔位置） | `modelScratch` | **否** | 运动中抬笔时，scratch 输出全部转成 `realPoints`（`StrokeGeometry.cpp:3343-3353`）；停住后抬笔时经门禁过滤 |
| P5 | `completeModelUp` 直接收尾，`27527-27547` | 真实（或沿用最后快照的位置） | 普通笔：`modelScratch`；其他工具：`modeledResults` | 普通笔：**否** | 用于切工具、续接到期且未建模、手掌中断、准入封笔（详见第 2 节） |
| P6 | 逐帧停笔收敛（同点推进），`35903-35925` | **合成**：用最后的原始位置配帧时间 | `modelScratch` | **否** | 恢复期走 `AppendRecoveryModeledPoints`，否则走 `AppendEndpointBoundedModeledPoints` |
| P7 | 停笔已收敛，`35871-35887` | 不调用 Update | — | — | 置 `modelClockStopped = true`（`35873`），钉住端点 |
| P8 | `SettlePenTerminalAtEndpoint` 补帧，`StrokeGeometry.cpp:3274-3305` | **合成**：在抬笔点原地补最多 12 帧 | 局部 `step` 向量 | **否** | 处于 `modeler.Save()`/`Restore()` 之间（`3286`、`3300`），**Modeler 状态会回滚**；接纳的点只进入 `realPoints` |
| P9 | 续写：预测型 `BuildPredictedPenTerminalContinuation`（`3264-3271`）/ Hermite 曲线型 `BuildCurvePenTerminalContinuation`（`3218-3261`） | **合成**（Predict 或三次曲线） | `terminalContinuation` | **否** | `CommitPenTerminalContinuation`（`3420-3435`）转成 `realPoints` 后清空；续接成功时由 `ClearPenTerminalState` 丢弃（`StrokeGeometry.cpp:683-700`，调用点 `DrawingController.cpp:27003`）。曲线点的时间为 `previousTime + 1e-4·index`（`3255`），是虚构时间 |
| P10 | 断触续接的桥接 Move，`26927-26960` | 真实的新 Down 位置，但跨越断触空档 | 门禁激活时用 `modelScratch`，否则用 `modeledResults` | 视门禁状态 | 一次 Update 覆盖最长 80 ms 的空档（`kInterruptedStrokeReconnectWindowSeconds = 0.080`，`InkPrediction.cppm:91`），Modeler 会按 360 Hz 插值出约 20-30 个**桥接结果**，这段空档里并没有真实运动。门禁未激活时，这些结果会混入 `modeledResults` 且没有标记 |
| P11 | 逐帧 Predict，`36271-36293` | 预测 | `predictedResults`（每帧清空） | 否 | 只用于显示 |
| P12 | 延迟抬笔时冻结的预测，`27921-27931` | 预测 | `runtime.reconnectPredictedResults` | 否 | 等待续接期间显示 |
| P13 | 触摸速度橡皮/手掌的长空档重锚，`DrawingController.cpp:6662-6680` | **合成** Down + `Reset` | `modeledResults` | 是（但不是普通笔） | 只适用于 Touch 的 SpeedEraser 或手掌；会 Reset Modeler。与普通笔识别无关，但如果将来采集器做成通用的，需要把这条标成“合成重锚” |
| P14 | 工具转换为橡皮，`4818-4833` | 局部 `prepared` 模型的 Down | 新 `ActiveStroke` | 不适用 | 整个 stroke 被替换为橡皮 |
| P15 | 形状工具，`7611-7621` | — | 每次清空 `modeledResults` | 不适用 | 形状只复用末点 |

**结论**：对普通笔来说，`modeledResults` = P1 + P2 + 门禁未激活时的 P10。凡是经过端点门禁的（P3/P4/P5/P6）、补帧的（P8）、续写的（P9），都不在其中。`ActiveStroke::Reset` 只在换笔时调用（`StrokeGeometry.cpp:2475-2524`），笔内不会清空 `modeledResults`。

---

### 2. 四类结束/中断场景各缺什么（Q2）

前提：断触续接只对 Touch 身份开放（`InkPrediction.cppm` 中 `interruptedStrokeReconnectEnabled` 的注释写明“Touch 短暂断触继续同一模型；Pen/Mouse 始终正常收尾”，判定见 `DrawingController.cpp:27707-27711`）。

**A. 正常抬笔，运动中抬笔（抬笔前没有停顿）**
- 缺：抬笔 Move 的输出（P4，scratch 中约 1 次 Update ≈ 3 个结果，约 8 ms 模型时间）；外加整段续写（P9，合成）。
- 位置：**全部在末端**。由于 `0.0244 s × v` 的滞后，`modeledResults` 的最后一个样本停在离真实抬笔点约 `0.024·v` 的位置（1000 px/s 时约 24 px），而且速度不为 0。存储笔画最后这一段由 P4 的真实驱动点和 P9 的合成追赶段组成（`StrokeGeometry.cpp:3343-3414`）。
- 按样本数算占比很小（一笔 1 秒、360 个结果时，缺约 3 个，不到 1%）；但按“笔尖最后到了哪里”算，缺的正是末端几十像素的收尾。

**B. 正常抬笔，抬笔前先停住（对准目标后停下再抬，是“目标修正”最关心的情况）**
- 触发条件：本帧没有新的模型输入，且距最后一次真实移动的时间超过 `max(帧间隔, 2.5 × 近期移动间隔中位数)`，上限 40 ms（`StrokeGeometry.cpp:2754-2790`；常量在 `264-267`）。由于 0.1 节所说的按帧合并，“移动间隔”实际约等于帧间隔，120 fps 时阈值约 21 ms。
- 一旦触发，门禁就被激活（`DrawingController.cpp:35858-35867`）。之后的所有 Modeler 输出（P6 收敛、停顿中的细小真实修正 P3、抬笔 P4，以及 P8 补帧）都进入 scratch。
- 结果：`modeledResults` 停在“触发停笔前的最后一次真实 Move”，最后一个样本距最终停点约有一个滞后距离，并且**速度尚未归零**。减速后半段的收敛过程（速度趋近 0）和停顿期间的微调**全部缺失**。缺失时长等于停顿时长加 1 帧，缺失位置**都在末端**。

**C. 中途停笔后继续（停笔→续画）**
- 缺：停笔收敛期 P6 的全部输出，加上恢复期的真实 Move（P3）。恢复期会一直持续到 `AppendRecoveryModeledPoints` 接纳到一个“安全尾段”并调用 `ClearEndpointAdmission`（`StrokeGeometry.cpp:3449-3496`，`3495`）为止，恢复期的输出只有一部分进入 `realPoints`。
- 缺段**在中间**。在 `modeledResults` 里表现为：位置跳变（从停笔前的模型笔尖直接跳到恢复后的第一个结果），时间轴被压缩（见第 3 节）。
- 如果续画之后再抬笔，末端缺失情况同 A 或 B。

**D. 断触续接（Touch）**
- 延迟抬笔（`deferUp`）时，抬笔 Move 已按 P4 进入 scratch，运动中的点已写入 `realPoints`，续写段暂存在 `terminalContinuation`（`27812-27825`）。
- 续接成功：`ClearPenTerminalState` 丢弃续写段（`27003`），但 P4 写入的 `realPoints` 保留（代码中没有回滚，`terminalFirstPoint` 只用于保护，见 `StrokeGeometry.cpp:671-680`、`716-721`）。桥接 Move（P10）在门禁未激活时进入 `modeledResults`，属于**插值桥，没有标记**；门禁激活时进入 scratch 并丢失。
- 结果：`modeledResults` 在每个断点处缺 P4 的输出，同时可能混入未标记的桥接段。`deferredUpSnapshot` 在续接后被清空（`27013`），中间各次抬笔/落笔的真实位置不会留在 runtime 上。

**E. 续接到期 / 被挤出 / 手掌中断 / 准入封笔**
- 续接到期（`35806-35823`）和被挤出（`35733-35750`）：调用 `completeModelUp(deferredUpSnapshot)`。此时 `terminalDecision != None`，走 `terminalAlreadyModeled` 分支（`27509-27523`），只把续写段并入，**不再产生新的 Modeler 输出**。缺失内容与 A/B 相同。
- 手掌中断（`35765-35785`）：未处于续接等待时，终点取 `lastModelSnapshot`（最后一个已喂给模型的位置），以 Move 形式送入 scratch（P5）。由于这个位置与上次输入相同，这次输入相当于原地停留。之后 `AppendPenTerminalMovePoints` 会按“运动中抬笔”或“停住”分支生成续写段或钉住端点。中断之后这根手指的真实移动不会再被消费，因此笔画终点是“最后一个被消费的位置”，不是真实抬起点。
- 准入封笔（`27987-28012`）：终点取 `lastInputSnapshot`，其他处理同上。
- 致命封口（`6320-6333`）：直接调用 `AppendTerminalFallbackPoint`，不经过 Modeler。

**汇总**：所有场景下，`modeledResults` 的末端都缺少“最后一次真实输入及之后”的 Modeler 输出。停住后再抬笔时，整个停顿期都会缺失。缺段正好落在识别目标修正最需要的位置：末端减速、停住和微调。中途停顿则在中间留下缺段。无法给出实测百分比；现有诊断日志 `[ShapeRecognition] record ... points= modeled=`（`DrawingController.cpp:33290-33294`）可以用来实测“存储点数 vs `modeledResults` 数”。

---

### 3. 时间基（Q3）

- **真实时间**：`inputTime = QpcDeltaSeconds(snapshot.qpc, runtime.qpcOrigin, freq)`，`qpcOrigin = down.qpc`（`DrawingController.cpp:27263`）。落笔的模型时间固定为 `Time(0.0)`（`27291`）。
- **普通笔/硬笔**（`useDisplayTime = true`，`27227`）：`ResolvePenModelInputTime` 返回 `max(realTime − modelTimeOffset, lastModelTime + 1 µs)`（`StrokeGeometry.cpp:3437-3447`）。其他工具只做 `+1 µs` 单调夹紧（`27772`），不使用偏移。
- **`modelTimeOffset` 的变化**：只在 `modelClockStopped` 为真时，在下一次真实输入（Move、Up 或续接）时更新为 `max(offset, realTime − lastModelTime − frameInterval)`，然后清除标记（`3439-3444`）。`modelClockStopped` 只在停笔收敛完成时置位（`DrawingController.cpp:35873`）。偏移**只增不减**，效果是把整段停顿压缩成约 1 帧的模型时间。逐帧收敛输入用的是 `frameRealTime − modelTimeOffset`（`35853`）。
- **单调性**：Modeler 拒绝时间倒退的输入（`stroke_modeler.cc:144-146`），各调用点也都做了 `+1 µs` 夹紧。P8 补帧在 `Save()`/`Restore()` 之间，结果不进 `modeledResults`。因此 `modeledResults` 中的模型时间**单调递增**，但在停顿和 scratch 缺段处有间隙（且停顿已被压缩）。
- **能否恢复每个样本的真实时间**：真实时间 ≈ `result.time + 生成该样本时的 modelTimeOffset`。提交时只能拿到**最终**偏移；偏移变化前的样本如果直接加最终偏移，会被错误地后移。压缩后的停顿只留下约 1 帧的间隔，和正常帧间隔无法区分，所以**仅靠 `modeledResults` 无法准确恢复**。
- `realPoints[i].time` 在普通笔上等于 `min(result.time + 当时的 offset, lastMovementInputTime)`（例如 `StrokeGeometry.cpp:3509-3512`），是按生成时偏移换算的近似真实时间，但会被夹到最后一次真实移动的时间；存储点（`StoredInkPoint`）不保存时间。
- **识别记录中的时间字段**：`motion.startTime = inputStartPoint.time = 0.0f`（`DrawingController.cpp:27279-27280`、`33267`），属于模型/相对时间轴；`motion.endQpc` 是**绝对 QPC**（`33275`）。记录里没有 `qpcOrigin`，也没有 `modelTimeOffset`，所以两条时间轴无法对齐。

---

### 4. 真实落笔点与抬笔点（Q4）

| 量 | 存储位置 | 坐标空间 | 说明 |
|---|---|---|---|
| 真实落笔点 | `stroke.inputStartPoint`（`DrawingController.cpp:27279-27281`），`runtime.handle.record->DownSnapshot()` | 客户区设备像素 | `time` 固定为 0 |
| 最后消费的快照 | `runtime.lastInputSnapshot`（`27621`；手掌中断时在 `35784` 覆盖为合成终点） | 客户区设备像素，绝对 QPC | 正常抬笔时就是 Up 快照；手掌中断时是 `lastModelSnapshot` 的副本；封笔时是最后消费的快照 |
| 抬笔原始点 | `terminalRawUp` / `terminalRawMove`（`LockPenTerminalState`，`StrokeGeometry.cpp:671-680`）；续接后被清空 | 客户区设备像素 | |
| 物理尾窗 | `tailRawSamples[64]`，只保留最近 160 ms（`StrokeGeometry.cpp:765-783`） | 客户区像素 + 相对 qpcOrigin 的秒数 | 有界尾窗，不是整笔记录 |

- **坐标空间**：`ContactSnapshot.position` 是客户区设备像素（`Environments.cppm:944-947` 注释：“输入已是客户区设备像素”）。`modeledResults`、`realPoints`、`inputStartPoint`、快照都在这个空间。落笔时锁存 `runtime->viewport = hitView.viewport`（`DrawingController.cpp:27149-27150`）。`FinalizeStoredStroke` 对每个点调用 `TargetPointToContent`，即 `+viewport.x/y`（`StrokeGeometry.cpp:939-943`，`Environments.cppm:938-942`）。
- **识别记录中的坐标不一致**：`RecognitionStroke.points` 来自存储笔画（内容坐标，已加视口），而 `motion.modeled`、`start*`、`end*` 是原样复制的客户区坐标，没有加视口（`DrawingController.cpp:33255-33278`）。`RecognitionMotionSample` 的注释写着“画布 px”（`ShapeRecognition.cppm:62`）。视口不为 0 时（白板平移后），两者相差 `runtime.viewport`。
- **首点**：普通笔的 `realPoints[0]` 来自 `kDown` 结果，而 `kDown` 输出就是输入位置（`stroke_modeler.cc:214-221`），所以首点 = `inputStartPoint` + 视口。`realPoints` 为空时用 `inputStartPoint` 补（`StrokeGeometry.cpp:975`）。荧光笔会强制首点等于 `inputStartPoint`（`3513-3517`）。
- **末点**：
  - `Settled` 分支：钉到原始端点，即 `endpointAdmission.endpoint`，等于停点或抬笔点（`PinEndpointGeometry`，`StrokeGeometry.cpp:2927-2985`）。
  - `Continued` 分支：Hermite 曲线终点就是 `rawUp`（`3252`）；预测型续写在“过抬笔点、垂直于运动方向的终点线”处截断，末点在这条线上，不一定等于 `rawUp`（`3181-3205`，诊断字段 `terminalContinuationEndGap`）。
  - 小回钩或笔尖已到位的情况：末点就是模型笔尖（`3385-3387`）。
  - 末端经过 `ApplyLiveTipTaper` 和 `EnforceCapsuleTangency`（`968-970`），可能插入派生连接点。末点坐标是否会被改动，本次没有逐行核实。

---

### 5. 最小采集方案：挂接点与成本（Q5）

**思路**：在每次 `modeler.Update()` 成功返回后，把新产生的结果追加到 stroke 上的一个专用向量里，并打上阶段标签。挂接点就是现有的 Update 调用点，`AppendXxx` 系列转换函数不需要改。

| 阶段标签 | 挂接点（成功分支内） | 取哪段输出 |
|---|---|---|
| `Down`（真实） | `DrawingController.cpp:27301` 之后 | `modeledResults` 的全部（只有 1 个） |
| `Move`（真实，正常） | `27803-27806`，`boundedEndpointUpdate == false` | `modelOutput[sizeBefore..)`（`modeledResults` 只追加不清空，需要在调用前记下 size） |
| `MoveAdmission`（真实，停笔中/恢复期） | 同上，`boundedEndpointUpdate && !terminal` | `modelScratch` 全部 |
| `TerminalMove`（真实，抬笔点） | 同上，`terminal`；以及 `completeModelUp` 的 `27535-27537` | `modelScratch` 全部 |
| `Reconnect`（真实 Down，但跨空档插值） | `26956-26958` 之后 | 门禁激活时取 scratch 全部，否则取 `modeledResults[sizeBefore..)` |
| `Settle`（合成，同点推进） | `35907-35909` 之后 | `modelScratch` 全部 |
| `TerminalSettleSynthetic`（合成，会回滚） | `StrokeGeometry.cpp:3296-3298` 的 `step` | 可选；Modeler 随后会 `Restore`，不属于模型历史 |
| `Continuation`（合成，不是 Modeler 状态） | `CommitPenTerminalContinuation`（`StrokeGeometry.cpp:3420`）开头 | `terminalContinuation` 全部；也可以不采，只记标志 |

- **记录格式**：x、y、vx、vy、ax、ay 各 4 字节，模型时间 t 为 double（8 字节），外加 `modelTimeOffset` 快照（可用 float 存秒）和 phase/flags（1-4 字节），共约 40-44 字节。这里**必须同时记下生成时的 `modelTimeOffset`**，否则无法恢复真实时间（见第 3 节）。也可以改为只在 offset 变化时记一个分段边界。
- **每帧成本**：120 fps、360 Hz 输出下每帧约 3-4 个结果，即每帧约 150 字节 `push_back`，每秒约 15 KB。这个量远小于现有的 `ConvertModeledResultToInkPoint` 和栅格开销。如果放在 `ActiveStroke` 上，并像其他向量一样在 `Reset` 时 `clear()` 但保留容量（`StrokeGeometry.cpp:2481-2483` 的写法），热路径基本不会分配内存。可以沿用 `kMaximumRecognitionPoints = 16384` 作为上限（`DrawingController.cpp:33213`）。
- **坐标换算**：采集时保持客户区像素。复制到识别记录时再加 `runtime.viewport.x/y`（与 `FinalizeStoredStroke` 的 `TargetPointToContent` 一致），或者把视口偏移一并写进记录。同时应把 `runtime.qpcOrigin` 写进记录，才能把 `endQpc` 与模型时间对齐。
- **顺序**：所有挂接点都在绘制线程上，按调用顺序追加，天然有序。P8 的补帧发生在 `Save` 之后、`Restore` 之前；如果采集，需要打上“已回滚”标签，或者不采。

---

### 6. 原始输入速度与原始样本（Q6）

- **`measuredSpeed` / `filteredInputSpeed`**（`DrawingController.cpp:27732-27748`）：这是**标量**，在每次被消费且位移超过 0.25 px 的快照上计算，`measuredSpeed = 位移 / QPC 间隔`，基准是 `lastSpeedSnapshot`。之后做 EMA，τ = 60 ms（`kInputSpeedSmoothingSeconds`，`258`），α 夹在 [0.02, 0.35]。续接时会与 `bridgeSpeed` 混合（`26968-26971`）。它们**没有历史序列**，只有当前值；而且受 0.1 节的按帧合并影响，只反映帧采样。
- **每帧消费的快照**（`consumeLatestSnapshot`，`27607-27622`）：在这里追加 `{x, y, qpc, phase}` 成本极低（每帧 1 条，约 24 字节），但得到的只是**按帧合并后的原始序列**，与 Modeler 实际看到的输入完全一致。这种序列可以与 Modeler 结果互相对照。
- **完整有序原始序列已经存在**：Pen、Touch、MouseLeft 属于“导航设备”（`ContactInput.cpp:93-97`），它们的每个 Move（以及终态）在 Producing 状态下都会追加到全局有序环 `navigationEvents`（容量 `kContactNavigationHistoryCapacity = 2048`，`ContactInput.cppm:182`；追加逻辑见 `ContactInput.cpp:602-616`、`986-990`）。画布平移每帧通过 `DrainNavigationHistory` 取走全部事件（`ContactInput.cpp:1135-1151`，调用点 `DrawingController.cpp:5492`，入口 `updateCanvasNavigation` 位于 `28279-28300`，每帧在 `34687` 调用）。对于绘制中的接触，这些事件现在直接被跳过（`5503-5507`：“绘制、拒收或旧 generation 的历史不是导航输入”）。每条事件带完整的 `ContactSnapshot`，包括位置和 QPC。如果在这里按 handle 筛出活动墨迹的事件并旁路复制，成本是每个事件比较几个 handle 再 `push_back` 约 24 字节。
  - **注意事项（未实测）**：
    1. 环满或写门闩争用时，epoch 会自增并整体失效（`ContactInput.cpp:605-610`、`943-950`），这种缺口需要标记。
    2. 尚未出队的 Down 之后的事件会被留到下一帧（`downWatermark`，`1145`）。另外，导航的 Drain 在同一帧中早于 `consumeLatestSnapshot`（`34687` 早于 `35727`），所以提交那一帧的最后几条事件（包括 Up）可能还没被 Drain。若要在提交时拿全，需要再做一次非消费式读取，或者在下一帧补齐。
    3. QPC 的语义：画布平移的诊断日志把它标为 `timestamp=callback-arrival`（`5513-5521`），即回调到达时间，不是硬件时间戳。本次没有追溯到 RTS 生产端，未核实。
    4. 这条路径归 `CanvasPanInput` 所有，复用它属于跨模块数据流。
- `tailRawSamples`（64 个，160 ms）只覆盖尾部，而且只在 Modeler 输入点记录（`RecordPenTailRawInput` 的调用点：`27294-27295`、`27786-27788`、`27524-27526`、`26964-26966`）。它同样是按帧合并的，不是整笔记录。

---

## 推荐采集设计（≤15 行）

1. 在 `ActiveStroke` 上加 `std::vector<MotionCaptureSample> motionCapture`，在 `Reset` 时 `clear()` 并保留容量，上限 16384。
2. 每个样本记录：x、y、vx、vy、ax、ay（float）、模型时间 t（double）、生成时的 `modelTimeOffset`（float）、`phase`（uint8）。
3. phase 取值：Down / Move / MoveAdmission / TerminalMove / Reconnect（插值桥）/ Settle（合成）/ Continuation（合成，可选）。
4. 挂接点只放在 Update 成功返回之后：`DrawingController.cpp:27301`、`27803`、`27535`、`26956`、`35907`。`modeledResults` 路径要先记下调用前的 size 再取增量；scratch 路径取全部。
5. P8（`StrokeGeometry.cpp:3296`）属于会被 Restore 回滚的补帧，不采集，或标为 rolled-back。
6. 在 `submitRecognitionRecord`（`33255`）中用这个向量替代 `modeledResults`，复制时加上 `runtime.viewport`，并把 `qpcOrigin` 和视口写进 `RecognitionMotionBlock`，之后可以把 `partial` 置为 false。
7. 真实时间 = `t + offset`。按“offset 变化”或 “phase = Settle” 对样本分段，即可区分停顿。
8. 可选：在 `consumeLatestSnapshot`（`27620` 附近）每帧追加 `{x, y, qpc}`，作为按帧合并后的原始对照序列（约 24 字节/帧）。需要逐报点原始数据时，再评估从导航环（`5503-5507`）旁路复制，并处理提交那一帧可能晚到的问题。
9. 预计成本：每帧约 3-4 个样本，约 150 字节；每秒约 15 KB；没有额外的 Modeler 调用。

## Caveats / Not Found

- 未运行程序，“缺失占比”没有实测数字。可以用现有诊断 `[ShapeRecognition] record ... modeled=`（`DrawingController.cpp:33290`）和 `TailInputDiagnostic` 做实测。
- 导航环的 Drain 在所有工作区下是否每帧都执行：看到 `updateCanvasNavigation` 在 `Step` 之前没有提前返回，但 `Step` 内部还有 QPC 合法性检查（`5474-5481`），没有逐一确认所有模式。
- `ApplyLiveTipTaper` / `EnforceCapsuleTangency` 是否会改变末点坐标（而不只是半径或插入连接点），没有逐行核实。
- 快照 QPC 是回调到达时间还是数字化仪时间，只依据诊断日志里的标签，没有追溯到 RTS 生产端。
- 早期备忘录 §4.2 的行号对应 `2572d633`，已经漂移，本文以 `2e80ea7a` 为准。备忘录关于“`modelScratch` 在停笔/恢复/抬笔路径被清空”“`terminalContinuation` 并入后清除”“`modelTimeOffset` 只在停钟恢复时变化”的说法，与当前代码一致。备忘录没有提到的情况有：输入按帧合并、续接桥接插值混入 `modeledResults`、P8 补帧会被 Save/Restore 回滚、识别记录中运动坐标没有加视口、记录缺少 `qpcOrigin`。
