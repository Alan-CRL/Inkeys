# C2.4 执行计划

前提：用户审阅 `prd.md`、`design.md` 与本文件并同意后，才执行 `task.py start`。分工按惯例：Claude 写实现，Codex 只在用户当次要求时做只读审查。

## 0. 开工前

- [ ] 读 `.trellis/spec/native/runtime-and-rendering.md`（收敛、端点门禁、物理 Up 一节）与 `terminal-tail-reconstruction.md`。
- [ ] 处理临时采样改动：`Draw3.StrokeGeometry.cpp` 的记录上限（4096 笔 / 128 MiB）还原为 128 笔 / 2 MiB；`kDebugCompletedTailVisibility` 开发期间保持 `true`，提交前改回 `false`；`Draw3.DrawingController.cpp` 的“带反色标记不走尾段路径”条件保留，注释改为正式说明。
- [ ] 确认 `git status` 只有上述文件与任务目录。

## 1. 产品链路上的回放基线（先于改代码）

- [ ] 在无窗口测试里加一个回放夹具：读入一组固定的输入序列（从第二次采样的产品日志里取 6–8 笔有代表性的手写笔输入，写成测试内的常量数组），走真实的 `ActiveStroke` 抬笔流程，输出末点到抬笔点的距离与末段最大折角。
- [ ] 记录现状数值，作为对照。

回退点：这一步只加测试，不改产品行为。

## 2. 续写辅助函数

- [ ] 在 `Draw3.StrokeGeometry.cpp` 加续写函数（声明放 `Draw3.InkPrediction.cppm`）：输入本笔、抬笔点、抬笔 Move 的模型时间、帧间隔；内部做运动估计、`Save` → 虚拟 Move → 截断 → `Restore`；输出续写结果与判定信息。
- [ ] 常量集中定义并写中文注释：低速门槛、最小转弯半径、最多帧数。
- [ ] 单元级用例：匀速圆弧（末点偏移与 `research/source-fix-20261201.md` 的表同量级）、直线（末点与抬笔点重合到 0.1 px 内）、不足 3 个输入点、方向估计错误时的上限保护、调用前后 modeler 状态一致（续写后再喂同一组 Move，输出与未续写时逐点相同）。

检查点：这一步函数没有被产品调用，产品行为不变。构建 + 无窗口测试通过后再继续。

## 3. 接入抬笔流程

- [ ] `ActiveStroke` 加续写缓冲与判定记录；`Reset`、接续清理处同步清空。
- [ ] `consumeLatestSnapshot`：`endpointTool` 抬笔一律发 `kMove`；按 `design.md` 第 4 节分流（续写 / 低速回退 / 已停住 / 开关关闭）。
- [ ] 立即抬笔：当帧把续写缓冲追加进 `realPoints`。
- [ ] 延迟抬笔：等待窗口内把续写缓冲作为临时尾段显示；`completeModelUp` 里追加进 `realPoints`，不再发 `kUp`；接续成功处丢弃缓冲。
- [ ] 核对所有 `completeModelUp` 调用点（26629、26659、32328、32357、32395）与切工具的合成终态，确认每条路径下缓冲都被追加或丢弃恰好一次。
- [ ] 续写点的时间与笔宽按 `design.md` 第 5 节。

检查点：步骤 1 的回放夹具在开关打开时末点距离中位数 ≤ 2 px、无硬接折线；开关关闭时末点等于抬笔点 Move 的最后一个模型输出。

## 4. 定稿与诊断

- [ ] `FinalizeStoredStroke` 去掉对 `FitCompletedPenGeometry` 的调用；旧函数与 `terminal_tail_reconstructor` 源码保留。未被引用导致的编译警告按项目现有做法处理，不删代码。
- [ ] 反色标记改为指向续写段的第一个点。
- [ ] 尾段记录的 `decision` 与参数改记新流程。

## 5. 测试更新

- [ ] 新增用例：弯道中途抬笔、直线抬笔、停住后抬笔、慢速抬笔（门槛两侧各一例，核对连续性）、抬笔后被接续（续写段不残留、接续后几何与今天一致）、开关关闭、图形与荧光笔不受影响。
- [ ] 逐条处理失效的旧断言（笔锋 probe、无窗口测试中关于“末点等于抬笔点”“门禁钉住”“尾段修正已应用”的断言）。每一条写明是合同变化还是真回归，记入本任务 `research/` 下的实现记录。不为了通过而放宽与本次无关的断言。
- [ ] 已知基线问题：隐藏窗口测试的 `0xE143001D` 为既有问题，不在本任务处理。

## 6. 验证

- [ ] 构建：ARM64 原生 MSBuild，`InkeysRepo.sln`，`Debug|ARM64`，超时不少于 5 分钟。与其他工作区并行时用私有 `_MSPDBSRV_ENDPOINT_`、`MSBUILDDISABLENODEREUSE=1`、`-m:1`；遇 `LNK1000` 删 `Build\ARM64\Debug\Inkeys.ilk`。
- [ ] `InkeysHeadlessTests.exe --no-window`。
- [ ] `Inkeys.exe --draw3-pen-taper-test`（用 `& exe | Out-File` 方式运行，避免参数尾空格误启动产品）。
- [ ] `git diff` 检查：源文件保持 UTF-8 BOM 与 CRLF，没有无关改动。
- [ ] 不启动 GUI；实机由用户执行。

## 7. 实机验收（用户）

- [ ] 用反色构建：确认续写段的位置和长度合理，小折线消失，`1` `a` `c` 笔尾正常，小勾保留。
- [ ] 开关关闭：确认结束位置符合预期，并判断观感是否可接受。
- [ ] 断触接续：触摸快速书写，确认接续处没有多出的一段。
- [ ] 停住再抬笔、慢速收笔：末点位置与手感与之前一致。

## 8. 收尾

- [ ] `kDebugCompletedTailVisibility` 改回 `false`，重新构建并跑一遍第 6 节。
- [ ] 更新 spec：`runtime-and-rendering.md` 的抬笔终态合同；`terminal-tail-reconstruction.md` 标注“产品不再调用，源码保留待清理”。
- [ ] 中期总任务地图登记 C2.4 一行与最终集成待验项（Win7、兆芯、WM_POINTER、60 Hz 设备）。
- [ ] 经用户授权后提交；不 push。

## 回滚点

- 第 2 步结束：只多了未被调用的函数和测试，可整体保留或撤掉。
- 第 3 步：恢复两处抬笔分支即可回到现状。
- 第 4 步：恢复 `FinalizeStoredStroke` 里的一处调用。
