# 实机日志证据（2026-12-09）

## 日志 1：`Build/ARM64/Debug/Inkeys/Logs/2026-12-09T19-22-56.log`

- 启动时 `session.config threshold=Info channels=none`，未开任何调试通道。
- 用户反馈此次出现“首笔”问题（问题一），但日志只有白板进出与界面帧记录，无可用信息。

## 日志 2：`2026-12-09T20-08-19.log`

- 通道 Draw3、CanvasPan、InputTrace 已开，但阈值为 Info。
- `[Draw3.ShapeEdit]`、`[Draw3Diag][layers]` 走 `DiagnosticOutput` 默认目标（Debug 级、无通道），阈值 Info 时被丢弃，日志中为 0 行。
- 结论：要看这两类统计，必须把“日志输出等级”设为“调试”，层统计还要求画布调试板（options bit 1）开启。

## 日志 3：`2026-12-09T20-14-14.log`（问题二已复现，背景有内容时才出现）

### 已排除

- 页面历史重放：四次拖动的 `[Draw3.ShapeEdit] gesture_end` 均为 `focus=N legacy=0 tile_replays=0`。
- 层纹理扩容后的准入推迟：`grown` 计数多、单块偶有 >8 ms，但 `upperMaxDelayMs` 只在个别秒到 ~50 ms，多数为个位数到二三十毫秒，达不到 0.5 s。

### 卡顿那次拖动（20:15:14.6–20:15:20.7，前面 20:15:00–04 与 20:15:13 刚画过背景笔画与直线）

| 指标 | 卡顿拖动 | 不卡的三次拖动（20:14:30、20:14:40、20:14:50） |
|---|---|---|
| 预览次数 | 6 s 内 72 次（≈12/s） | 259/7 s、664/8 s、235/8 s（≈30–80/s） |
| RTS 批次 | 180–440 /s，照常到达 | 同 |
| 画布出帧（frame-cost frames） | 9、10、26、3、…、24 | 30–99 |
| 每秒统计行间隔 | 20:15:14.891→16.040（1.15 s），18.060→19.662（1.6 s） | ≈1.0 s |
| 单帧开销 | cpuRaster≈1.5 ms、composite≈0.2 ms、present≈5–6 ms、等待上屏≈0 | 同级 |

结论：时间不在“画一帧”里，而在两帧之间。绘制线程要么在执行帧外工作，要么在睡眠且未被及时唤醒。

### 候选（未证实）

- 空闲后台工作只在页面有内容时存在：每笔抬笔后按覆盖瓦片排入 `compositionMaintenance`（上限 4096，`Draw3.DrawingController.cpp:24752`、`:35625`），拖形状时 `active` 为空、可判为 `idleForCache`，在两次预览之间逐项 `PrimeCompositionNode`（`:34299–34331`）；另有停稳补建 `servicePostStopCache`、`EnsurePageOverview`（整页不可分帧，焦点层活动时跳过）、`serviceResidencyEviction`、`ReclaimOneBudgetSlot`。
- 帧内上层准入等待：`prepareLayerSubmit` 中 `input_.WaitForWake(frameWakeGeneration, waitMs)`（`:36113`）。
- 空闲等待未被唤醒：`WaitDequeue` / `WaitForWake`（`:34446–34453`）。

## 日志 4：`2026-12-09T20-29-50.log`（阶段 A 诊断第一版）

- 20 个慢窗口，几乎每个只含 1 次预览；耗时集中在帧末“上屏”段，单次最长 1378.7 ms，多次落在 1.36–1.37 s。
- 空闲后台工作（`maintQueue=0 postStop=0`）、空闲等待、输入、光栅都很小，`other` 只有几毫秒，计时覆盖完整。

## 日志 5：`2026-12-09T20-39-18.log`（上屏段再拆五段）

- 画布合成、画布提交、观察回调、上层提交、提交回执五段都只有零点几到几毫秒；阻塞仍留在“上屏”段的其余部分（单次最长 1378.6 ms）。
- 读码：上屏段其余部分里唯一的阻塞点是帧末等待。拖动形状时 `active` 为空、鼠标按住，命中 `cursorContactPacingActive()` 分支（`Draw3.DrawingController.cpp` “没有墨迹帧时，拒收接触也只按显示周期更新”），执行 `input_.WaitForFrameDeadline(*layerWait())`。
  - `WaitForFrameDeadline` 只被 Down/Up/控制唤醒打断，Move 不打断（`Draw3.ContactInput.cpp:1606`）。
  - `layerWait()` 取三个上层时钟的最早期限，没有按显示周期封顶。编辑层拖动时不在动画、光标层是系统光标，这时最早期限可能来自白板主栏的下一次定时（`WhiteboardControlsHost.cpp:734–745`，`ExternalNextDue` → 主栏渲染协调器 `NextDue()`），可达秒级。
  - 结果：等待期间 Move 只入队不处理，到期后处理一次、出一帧预览，再进入下一次长等待——与“每个慢窗口恰好 1 次预览”吻合。
  - “背景有内容才出现”：推测主栏在页面有内容时才有秒级定时（如撤销/保存状态相关的界面计时）；空页时 `layerWait()` 为空，不进入这段等待，转入会被 Move 唤醒的空闲等待。此点为推测，待修复后实机确认。
- 修复方向（待用户裁定）：该分支的等待封顶为一个画布帧周期；并把这段等待单独记为诊断段，修复后若仍有卡顿可直接看到。
