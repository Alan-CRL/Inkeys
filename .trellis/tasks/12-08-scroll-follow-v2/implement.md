# 滚动跟随第二版：执行计划

状态：待用户审阅。父任务不直接改代码，只负责顺序、跨子任务的门和最终集成审查。

## 顺序与依赖

| 序 | 子任务 | 依赖 | 产出 |
| --- | --- | --- | --- |
| A | `12-08-sfv2-a-eval-baseline` | 无 | 新场景集、现有 Tracker 的正确率与分阶段耗时基线 |
| B | `12-08-sfv2-b-capture-pipeline` | 无（建议在 A 之后，便于对照） | 回调取帧、回退、解耦后的管线 |
| C | `12-08-sfv2-c-tracker` | A 必须先完成；B 提供灰度输入约定 | 新接受条件、区域判定、锚点接力、计算量达标 |
| D | `12-08-sfv2-d-lost-recovery` | C | 丢失状态、关键帧圈、重定位 |
| E | `12-08-sfv2-e-motion-model` | B；与 C、D 的结果格式对齐 | 显示侧补帧 |
| F | `12-08-sfv2-f-device-validation` | B–E | 实机验证、规范更新、收尾 |

一次只开一个子任务。A 不改产品代码，可以最先开始。B 和 C 改动的文件不重叠（B 在取帧与业务层，C 在 Tracker），但仍按顺序做，不并行。

## 跨子任务的门

1. **基线先行**：A 的结果写入其 `research/baseline.md` 之前，C 不开始。
2. **旧场景不退化**：C、D 每个阶段结束都要过现有 28 例定向集、历史 Edge 13 帧录制和长微动两条序列。新算法在“没有可用运动先验”的情况下应退回现有的严格条件，这些旧场景正好覆盖这条路径。
3. **窗口所属线程占用**：B 的第一步实测，不达标就停下报告，见 `design.md` 第 4.3 节。
4. **验收数字**：A 完成后由 Claude 定出帧率、延迟和计算量的目标值，写入各子任务的验收标准，并报告给用户（用户 12-08 已授权按默认处理）。
5. **规范更新**：每个子任务验收通过后更新对应规范，不提前改。

## 验证方式

构建：完整 `InkeysRepo.sln`，Debug | ARM64，vswhere 定位的 ARM64 原生 MSBuild，超时不少于 5 分钟。

按改动范围选最小的定向入口，全量门禁只在子任务收尾时跑一次：

| 入口 | 覆盖 |
| --- | --- |
| `InkeysHeadlessTests.exe --visual-target-only` | 局部目标定向集（28 例） |
| `InkeysHeadlessTests.exe --visual-motion-tracker-only` | Tracker 长序列矩阵 |
| `InkeysHeadlessTests.exe --scroll-follow-debug-only` | 短差分、候选预算、录制回放 |
| `InkeysHeadlessTests.exe --freeze-capture-only` | 取帧调度（假后端，无窗口） |
| `InkeysHeadlessTests.exe --scroll-follow-only` | Draw3 跟随协议 |
| `Inkeys.exe --scroll-follow-protocol-test`、`--scroll-follow-persistence-test` | 业务协议与持久化（不可见窗口） |
| `InkeysHeadlessTests.exe --no-window` | 全量，仅收尾时一次 |

耗时类结论一律用 /O2 独立构建量，不用 Debug 产品的数字。

会弹出可见窗口的检查（`--freeze-capture-live-test`、实屏夹具、探针）每次运行前先问用户是否方便，不成批重复。`Draw3.ProductLiveTest.inl` 实屏夹具在 12-08 合并后由宏关闭，尚未移植；需要它时在子任务 F 里单独评估，不默认恢复。

## 代码约定

- 只改完成当前子任务所必需的代码，不顺手重构。
- 改动的 `.cpp`、`.cppm`、`.h` 保持 UTF-8 BOM 与 CRLF；用 Edit 改，不用 sed。
- 关键逻辑处加简洁的中文注释。
- 新增接口动态查找，不增加 Win7 缺失接口的硬导入。

## 审查与提交

- 每个子任务：实现 → 自查 → 独立审查 → 修复 → 用户验收。
- 谁写代码、是否使用 Codex 审查，在每个子任务开工时由用户指定；未指定时由 Claude 实现并自查。
- 默认不提交。提交需要用户当次授权，且统一放在子任务收尾。
- 探针源码与日志只放在任务目录的 `research/probes/` 下，不进产品工程。

## 回退点

- B：后端选择是会话级的，强制使用回读后端即回到接近现状的行为（少了重绘和等待）。
- C、D：Tracker 的改动集中在 `VisualMotionTracker.cpp/.h`，可整文件回到 `dffe05d7`。
- E：运动模型可以关闭，退回“收到测量即发布”。
