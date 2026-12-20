# C2b 接手说明（handoff）

> 写于 2026-11-28（C2a 收尾时，会话压缩前）。接手先读本文件，再读本任务 `prd.md`、`design.md`、`implement.md`，以及已归档的 C2a `handoff.md`（`.trellis/tasks/archive/2026-11/11-28-draw3-c2a-raster-cold-flip-index/`）。

## 0. 进度（2026-11-29 更新，接手先读这里）

- C2b 已 `task.py start`（in_progress）。分工：Codex 写代码（Astra default；Sol/Terra fast），Claude 规划监督；简报与报告在 `%TEMP%\inkeys-codex\c2-plan\`（`constraints-c2b-rw.txt`、`constraints-c2b-ro.txt`、`task-c2b-s*.txt`、`report-c2b-s*.md`）。
- S0 完成：`research/s0-kickoff-check.md`，设计补 `design.md` §12（S3 时又补“无效域一律替换”）。
- S1 完成（诊断字段 `render`/`render-gpu`/`pan-summary`）；用户实测基线已完成（`research/baseline-s1-20261129.md`，触控板轨迹用户决定不测；`Release\Inkeys\Config\main.json` 的 `CanvasPan` 已被 Claude 改为 true）：用的是 S1 时构建的 `Build\ARM64\Release\Inkeys.exe`（之后未重建 Release）。
- S2 完成（双纹理平移、条带补画、有效矩形；`--draw3-pan-shift-test`）。
- S3 完成（去模糊与快照、无效域占位与淡入、概览增量追加；Win7 保护版着色器已重新生成，`Draw3.Win7GuardedShader.h` 保持 LF）。
- 回滚点：`%TEMP%\inkeys-c2\c2b-patches\`（`s1.diff`、`s1-s2.diff`、`s1-s3.diff`、`Draw3.CanvasPanDiagnostics.h`）。全部未提交。
- S4 完成（滚动呈现，Astra；修复一轮：Draw3 自绘白板纹理时整帧）；**实机检查点 1 通过**（`research/checkpoint1-20261129.md`）。回滚点 `s1-s4.diff`。
- S5 完成（含按时间截止的修复），回滚点 `s1-s5.diff`。S6 完成，回滚点 `s1-s6.diff`。S8 环形 L2 完成，回滚点 `s1-s8.diff`。S7 完成，回滚点 `s1-s7.diff`（含全部 S1–S8）。S9：审查与修复完成，实机检查点 2 通过，`TranslateViewport` 已删除，spec 已更新；回滚点 `c2b-final.diff`。**C2b 只剩用户授权提交与归档。** C2c 接手说明已写（C2c `handoff.md`），等用户批准再开始。2026-11-29 用户决定做环形 L2（design §13）：顺序 S6 → S8 环形 L2 → S7 → S9。
- 验收工具：`%TEMP%\inkeys-c2\build.ps1`、`selftest.ps1`、`build-modeler.ps1`（`inkStrokeModelerTest.sln`）；保护版着色器生成与强制方法见 `implement.md` S3 条目（环境变量 `INKEYS_DRAW3_WIN7_DIAGNOSTICS=1` + `INKEYS_DRAW3_WIN7_GUARDED_SHADER=1`）。

## 1. 当前状态

- C2a 已完成：用户实机检查通过并授权提交，代码 `bef75d77`、文档 `aacbc1e1`，已归档（归档提交见 `git log`）。全部未 push。
- C2b 仍为 `planning`，`prd.md`、`design.md`、`implement.md`、两个 jsonl 齐全，`task.py validate` 通过。
- **用户要求在 C2a 完成后停下，等用户说“接续”再开始 C2b。** 接续后先确认用户是否要求重新审批 C2b 规划；C2 整体规划已于 2026-11-28 获批，不需要重新审批，可直接 `task.py start` 后从 S0 开始。

## 2. 分工（用户 2026-11-28 指定，取代 C2a `implement.md` 开头的约定）

- **Codex 写代码与修复**：复杂步骤 `gpt-6.2-astra` High（`service_tier=default`），中等或简单步骤用 `gpt-6.2-sol` 或 `gpt-6.1-terra`（可用 `service_tier=fast`）。一次只跑一个写入 agent。
- **Claude 负责规划与监督**：写简报、构建、跑自检、读 diff（范围、编码、越界改动）、变异验证、裁定审查意见。Claude 不直接写产品代码（简单的文档与 spec 除外）。
- C2b 结束时另做一次 Codex 只读独立审查，C2c 结束与 C2 最终同理。
- 调用模板、简报目录和已知坑见 C2a `handoff.md` §6；简报固定约束见 C2a `implement.md` 开头。

## 3. C2a 交付中 C2b 直接依赖的部分（`Draw3.DrawingController.cpp` 的 Run 内）

- 视口整数化：`CanvasPanInput::ApplyToCanvas` 累计精确位置，提交时 `RoundCanvasViewportCoordinate`（`floor(x+0.5)`）；`ExactViewportFor` / `ForgetExactViewport`。
- 就绪表：匿名命名空间 `TileReadiness`、`TileEnsureContext`、`EnsureTilesReady`、`AppendPreimageTiles`；Run 内 `tileReadiness`、`ensureTilesReady`、`ensureReadyForPreimage`、`markTilesReady`、`settledRangeEnd`、`refreshVisibleClearFromReadiness`、`beginViewportRefresh`（帧循环与 `TranslateViewport` 共用）。
- 冷翻页渐进：`planVisibleRecovery`、`startProgressivePageRestore`、`PageOverviewDisplay pageOverviewDisplay`、`endPageOverviewDisplay`；常量 `kOverviewPlaceholderOpacity`、`kOverviewFadeMilliseconds`、`kProgressiveFirstFrameRestoreMilliseconds`。
- 概览：`InkHistoryGpuCache::EnsurePageOverview` / `AppendPageOverviewItem` / `MarkPageOverviewStale`；显示用 `InkRenderer::CompositeOverviewPlaceholder`（两遍混合，无新着色器），在 `CompositeLayersToBackBuffer` 中插在 L2 之后、L1/L0 之前。**C2a 只在冷翻页使用概览**，C2b S3 把平移的 `Missing` 区域从快照垫底与运动模糊改为概览占位。
- 预算恢复：优先块、跳过已就绪块、翻页期每帧约 60% 帧间隔；渐进冷恢复走池化有序重放（`preferOrderedReplay`，与树路径有 ±1 量化差）。
- 区间重建（C2b S6 依赖）：图形 `Replace` 与预览不再整体丢弃合成缓存。
- 补块顺序：`PlanCanvasRenderTiles`（`Draw3.CanvasNavigation.cpp`）先按优先级（可见 → 前缘 → 预测 → 后缘），再按离视口中心距离排序，所以冷翻页是从中间向四周变清晰。用户建议的“手动指定顺序”已记入 C2d `prd.md`，C2 不实现。

## 3.5 C2b 审查登记未修（2026-11-29）

- 审查第 1 条（基线既有）：快捷键撤回/重做在构造激活时，先执行构造 Back/Forward 并 `continue`，绕过消费时的快捷键/场景校验与完成回执；普通撤回/重做也可能在判为过期前关闭编辑器或落定焦点。S6 按“准入顺序保持现状”未改；需单独任务调整命令消费顺序（先装回执与校验，再做构造与焦点副作用）。

## 4. C2a 留下的、与 C2b 相关的未完成项

- 未自动化：S5 的同批安全点、零预算推进、落笔优先、惯性边界用例；S6 固定缺块下的开门用例改写；S7 同 lane 回翻命中断言；空间索引在 Clear、冷载入、恢复、驱逐上的生命周期断言。C2b 改动平移路径时，至少补上惯性边界与零预算推进的用例。
- 登记未修：开门按身份结算真实提交；`Replace` 保留兼容的热前像；翻页计时加 GPU 时间戳；Clear 粒子取样在补齐失败时的半成品。
- 性能：真实 655 笔页冷翻页全部清晰约 255 ms、单帧最长 17–21 ms，150 ms 与单帧目标未达，需要渲染器批处理（每项约 45 µs 调用开销），没有排进 C2b。
- 最终集成时须提醒用户实机验证：Win7、WARP、兆芯、ULW、Win32/x64 构建。

## 5. 接续后的第一步

1. `python ./.trellis/scripts/task.py start .trellis/tasks/11-28-draw3-c2b-pan-incremental-display`。
2. S0 开工核对：写只读简报交给 Sol（High，fast），对照 `design.md` 核对 C2a 合入后的代码（清单见 `implement.md` S0）。C2a 已经改变了平移刷新分支（`beginViewportRefresh`）、合成函数签名和恢复计划，S0 必须按 C2a 之后的代码重新确认 design 中的行号与入口。
3. S1 需要用户在 953 笔重页上按六种轨迹实测基线，届时请用户操作。

## 6. 工具

- 构建：`%TEMP%\inkeys-c2\build.ps1`（UTF-8 日志；LNK1000 时自动重试并改用 `/p:LinkIncremental=false`）。
- 自检：`%TEMP%\inkeys-c2\selftest.ps1 -Tests 'a,b,c'`（只运行 IdtMain 中存在的参数；自检参数全等匹配，误传会启动产品主窗）。
- 已知基线失败：`--draw3-hidden-test`、`--draw3-eraser-hidden-test`（`--draw3-auxiliary-resource-lifecycle-test` 推定同因）退出码 `0xE143001D`；`inkStrokeModelerTestTests` 荧光笔 line 663。
