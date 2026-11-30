# C2.3 S1 实施计划

前提：用户批准规划后执行 `task.py start`。Claude 写代码；如用户要求 Codex 审查，只做只读审查（`service_tier=default`）。C++ 文件保持 UTF-8 BOM + CRLF，改动后检查 `git diff`。

## 步骤

1. **纯函数与状态**（`Draw3.InkPrediction.cppm`、`Draw3.StrokeGeometry.cpp`）
   - [ ] `ActiveStroke`：
     - 间隔样本环；
     - `settlingTaperReferenceTime`；
     - `Reset` 清理。
   - [ ] `EndpointAdmissionState`：诊断计数（进入年龄、门槛、样本数、钉点跳距、恢复丢弃数、帧数）。
   - [ ] `RecordPenMovementInterval`、`ResolveEndpointSettlingHoldSeconds`。
   - [ ] `ShouldStartEndpointSettling(sampleAge, frameInterval, holdSeconds)`，并更新所有调用处（产品与 probe）。
   - [ ] `BeginEndpointAdmission` 锁存笔锋参考时间；`PinEndpointGeometry`、`AppendRecoveryModeledPoints` 累计诊断。
   - [ ] `FilterSettlingPredictedResults`（只读门禁副本 / 恢复方向过滤）。
   - [ ] `RebuildPredictedPoints` 在收敛/恢复期夹时间。
2. **控制器接线**（`Draw3.DrawingController.cpp`）
   - [ ] Move 分支：真实移动时 `RecordPenMovementInterval`，仅限 `endpointTool`。
   - [ ] 空帧分支：保持门槛。
   - [ ] Pen 预测调用处：新条件 + 过滤。断触续接等待（`awaitingReconnect`）分支保持原样。
   - [ ] 片段结束时输出 `[StopSettle]` 诊断：恢复解除、停稳、终态、取消四处。
3. **测试**（`RunPenTaperProductionProbe`，`Draw3.StrokeGeometry.cpp`）
   - [ ] 保持门槛纯函数：样本不足、中位数、上下限、≥50 ms 间隔不入样本。
   - [ ] 120 Hz 节奏的圆弧轨迹，插入单个空帧 / 单个重复包：不进入收敛、无钉点、预测连续。
   - [ ] 真停笔（30/60/120/240 FPS × 速度档 × 预测模式）：
     - 预测过滤后不越过停止平面（≤0.05 px）；
     - 尾端到达停点；
     - 停稳 ≤200 ms；
     - 笔锋长度单调不增、端头单调变粗、最终为笔身宽度。
   - [ ] 停顿后同向 / 直角 / 反向续画：正式几何与可见尾端（`l0DrawPoints.back()`）不向旧方向甩出、不后退；恢复解除后预测恢复。
   - [ ] 现有 09-19 用例保持通过（必要时把 `ShouldStartEndpointSettling` 的新参数传入，不放宽断言）。
4. **规范**
   - [ ] `runtime-and-rendering.md:417-421`：
     - 保持门槛；
     - 收敛期预测常开与过滤；
     - 恢复期预测；
     - 诊断行。
   - [ ] `input-and-ink.md`“笔锋长度约束与停笔重平滑”：收敛期预测不刷新年龄、不移动回看窗口。
5. **验证**
   - [ ] 构建：
     ```
     "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\arm64\MSBuild.exe" InkeysRepo.sln /p:Configuration=Debug /p:Platform=ARM64 /m
     ```
     超时 ≥10 分钟，检查退出码。
   - [ ] probe：
     ```
     & Build\ARM64\Debug\Inkeys.exe --draw3-pen-taper-test | Out-File ...
     ```
     参数必须全等匹配，避免误启动产品。
   - [ ] `Build\ARM64\Debug\InkeysHeadlessTests.exe --no-window`。
   - [ ] 用 `%TEMP%\inkeys-c23\strategies.py` 的 S1 指标对照实现语义：只作参考，不替代产品测试。
   - [ ] 不运行 GUI，不跑需要窗口的隐藏集成测试；实机验收交给用户（Surface 触摸 + 日志），8000 Hz 鼠标交给终端用户。

## 风险与回滚点

| 风险 | 应对 |
| --- | --- |
| 收敛期预测与笔锋缓存交互，造成笔锋回弹 | probe 逐帧断言长度只减不增；回滚点：撤销夹时间与预测条件 |
| 保持门槛让真停笔收敛晚 1–2 帧，手感变化 | 上限 40 ms；实机评估；回滚点：门槛参数回到 1 帧 |
| 恢复期预测过滤过严，续画首帧不显示预测 | 只截断不合格后缀；probe 覆盖直角 / 反向 |
| 8000 Hz 问题不是误触发造成的 | 用 `[StopSettle]` 与消费报点日志取证，另行处理 |

## 完成后

- 用户实机验证 S1。
- 根据结果规划 S2（投机收敛），并评估一帧撤回是否需要改为平滑撤回。
