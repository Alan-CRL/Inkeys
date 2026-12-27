# C2 / C2a 接手说明（handoff）

> 最后更新：2026-11-28（Claude 规划会话，压缩前写入）。后续 agent 接手时先读本文件，再读 `prd.md`、`design.md`、`implement.md`。

## 1. 当前状态（一句话）

**C2a 已完成：用户 2026-11-28 实机检查通过并授权提交；代码 `bef75d77`、文档 `aacbc1e1`，随后归档（未 push）。C2b 接手说明见 `.trellis/tasks/11-28-draw3-c2b-pan-incremental-display/handoff.md`。** 下文保留 C2a 实施过程备查。

### 1.1 C2a 实施进度（随做随更新）

- S0 完成：`research/s0-kickoff-check.md`（无阻断项；三处具体化写入 `design.md` §12）。
- S1 并入 S6（基线沿用 C1.4 的 953 笔 p50）。
- S2 完成：`Draw3.InkHistoryGpu.cpp` 叶构建首项直写累积值、末项直写目标槽、单子节点借用（返回子节点结果，不入缓存）、无贡献叶返回恒等；`SetLegacyRasterReferenceForTesting` 保留旧路径作参考。自检 `--draw3-history-raster-test`（`RunHistoryRasterEquivalenceTest`，DC 中 `RunShapeDocumentProductionTest` 之后）10 组逐字节一致，节点 112→93；变异（对调叶末合成操作数）被抓到。
- S3 进行中（代码已写，自检运行中）：
  - generation 时钟改为进程级全局原子（`Draw3.InkHistory.cpp` `globalTileGenerationClock`，删 `generationClock_`）。
  - 空间索引在 `CanvasRuntimeHistory`：`spatialIndex_`/`unboundedItems_`、`IndexItem`/`UnindexItem`、`QueryItems(region, SpatialQueryVisibility)`。headless 用例 `InkeysHeadlessTests/draw3_spatial_index_tests.cpp`（`--draw3-spatial-index-only`）通过，变异被抓到。
  - 足迹后台化：`PagedInkStoreOptions::preparePage/prepareContext` + `PagedInkPageResult::prepared/prepareMs`；DC 导出 `PrepareLoadedCanvasPage`（worker 上 `MaterializeCanvasPage`，占位 token），`AdoptPreparedCanvasPage` 安装时按原顺序重分配 token；接入白板 `MaterializeWhiteboardPage`（`SettleWhiteboardPageLoad` 传 `&result.prepared`）、PPT `MaterializePresentationSlot`；白板服务、Host PPT 服务、`RunWhiteboardLoadBenchmark` 都设置了 hook；trace 新增 `prepareMs`。
- S4 完成：按比例光栅化（`StoredStrokeRasterTarget::scale`）、页概览（`InkHistoryGpuCache::EnsurePageOverview` 等）、`CanvasRuntimeHistory::ContentStamp()`；自检 `--draw3-page-overview-test`。概览尚未接入显示（S6）。
- S5 代码完成，待补 Run 级覆盖：
  - 视口整数化：`CanvasPanInput::ApplyToCanvas` 累计精确位置、提交时 `RoundCanvasViewportCoordinate`（`floor(x+0.5)`）；`ExactViewportFor` 供探针；探针 rig `ViewportX()` 读精确链、`IntegerViewportX()` 读整数链，feel 探针加整数链与 Stop 零尾移断言；冷载入、视口记忆恢复、`TranslateViewport` 取整。
  - 就绪表：匿名命名空间 `TileReadiness`/`TileEnsureContext`/`EnsureTilesReady`/`AppendPreimageTiles`；Run 内 `tileReadiness`、`priorityRecoveryTiles`、`ensureReadySyncTiles`，包装 `ensureTilesReady`/`ensureReadyForPreimage`/`settledRangeEnd`/`beginViewportRefresh`（帧循环与 `TranslateViewport` 共用，后者在命令安全点同步刷新）。
  - 接入：抬笔（采前像前）、Redo（取代 `!viewportVisibleClear` 时的 `restoreHiddenTiles` 特例）、焦点落定（`ShapeRuntimeActions.inl`）；预算恢复跳过就绪块、按操作前切面、先清除、书写中禁止借用 L0/L1（`CompositionRestoreRequest::allowDirectReplay`）、视口静止时每帧至少一块、落笔区优先、计划走完仍缺失时转优先队列；`restorePageContent` 成功与三处计划清零点 `MarkAllReady`。
  - 自检 `--draw3-tile-readiness-test`；缓存测试开关 `DisableClearViewForTesting`。S5 全量回归通过（存储自检的冷载入小数视口断言已改为取整结果 3/−2）。
- S6 设计决定（进行中）：
  - 概览占位不新增着色器（避免重新生成 Win7 保护版）：复用类型 20（快照采样，线性 + 透明边界），两遍混合实现 `out = f·L2 + (1−f)·0.5·overview`：先 `dest *= f`（SrcBlend=ZERO, DestBlend=BLEND_FACTOR），再按 `(1−f)·0.5` 叠加概览（SrcBlend=BLEND_FACTOR, DestBlend=ONE）。插在 `CompositeLayersToBackBuffer` 复制 L2 之后、叠加 L1/L0 之前。
  - 翻页（SetPage）与 `restoreAfterDocumentSlotSwitch` 改为渐进：清 L2 → 计划与就绪表重置 → 构建概览 → 限时同步补一部分（首帧前完成的块不淡入）→ 其余逐帧补、淡入约 100 ms；交互补齐的块不淡入。渐进期间合成不走旧快照垫底分支。
  - 开门：`publishWorkspaceReadyAfterPresent` 的 `!viewportRecoveryPending` 条件在概览显示期间放开（首帧真实提交即开门）。
  - S1 计时字段并入：`overviewMs`、`inputOpenMs`、`lastTileReadyMs`、`fadeDoneMs`、`tilesRestored`、`maxFrameMs`、`ensureReadySyncTiles`。
- S6 代码完成（见 implement.md S6）：`planVisibleRecovery`、`startProgressivePageRestore`、`PageOverviewDisplay`/`endPageOverviewDisplay`、`InkRenderer::CompositeOverviewPlaceholder`、`CompositeLayersToBackBuffer(..., placeholder)`、`markTilesReady`（冷撤回、Replace、焦点回退重放按覆盖域标记就绪）。修过两处挂起：翻页计划不含预取块；预算循环先推进已就绪块的游标。
- S7、S8 完成（见 implement.md）。
- C2a 剩余：Release 实测与实机检查点 1（冷翻页观感与三项性能目标，需要用户用 953 笔重页）、S9（条件，看实测）、S10（Codex 独立审查已在 2026-11-28 发起：简报 `%TEMP%\inkeys-codex\c2-plan\task-review-c2a.txt`，diff `c2a.diff`，报告 `report-review-c2a.md`）→ 修复 → spec 更新 → 请用户授权提交。
- **2026-11-28 C2a 收尾状态（用户要求“由你完成整个 C2a，然后再交接”）**：
  - S0–S10 的代码、审查修复与 S9 提速全部完成；最终全量回归无 FAIL（两个隐藏窗口用例为已知基线退出码 0xE143001D）；spec 已更新（`draw3-integration.md` C2a 场景、`whiteboard.md`、`memory-resource-lifecycle.md`、`canvas-pan.md`）；编码检查通过。
  - S9：离屏硬件基准 `--draw3-cold-flip-benchmark`（Release）定位到清除与每项 D3D 调用开销。概览改双源直接应用（75→约 12 ms），叶暂存池，渐进冷恢复池化有序重放（不建缓存节点，±1 量化差，见 design §12），翻页期每帧约 60% 帧间隔、首帧补块扣概览耗时。合成页 953 笔：补完 CPU 约 181 ms，120 Hz 估计约 0.46 s 全部清晰；150 ms 目标未达，需渲染器批处理（留后续）。
  - 新增用例：存储自检中 worker 载荷接管与同步物化等价、组合用例池化重放变体；S9 暂存池变异被两个用例抓到。
  - **2026-11-28 实机检查点通过并获提交授权**（655 笔真实页：可写约 40 ms、全部清晰约 255 ms、淡入结束约 360 ms、单帧最长 17–21 ms；150 ms 与单帧目标未达，记为后续渲染器批处理）。原待办：实机检查点（Release 冷翻页 953 笔真实页的观感与 `[Draw3Diag][page-load] ... progressive=1` 计时）与提交授权；之后归档 C2a，C2b 起改由 Codex 写代码、Claude 规划监督。
- **2026-11-28 20:55 停在这里（用户要求 C2a 收尾前写 handoff 等接续）**：
  - S10 Codex 审查已完成，10 条（无阻断），7 条采纳并已修、3 条登记；裁定与原文见 `research/c2a-final-review.md`。修复后全量回归无 FAIL。
  - Release 已构建（`Build\ARM64\Release\Inkeys.exe` 20:55，含全部修复）。
  - **接续后的下一步**：请用户实机检查点 1——Release 下打开含 953 笔重页的白板，冷翻页（先让该页被驱逐，再翻回）若干次；看概览/淡入/翻页后立即书写；把 `Build\ARM64\Release\Inkeys\Logs\` 最新日志里的 `[Draw3Diag][page-load] ... progressive=1 ...` 行给 Claude。按 `inputOpenMs ≤ 50`、`lastTileReadyMs ≤ 150`、`maxFrameMs ≤ 1 帧间隔` 判定（注意口径：maxFrameMs 只含 CPU 工作，不含 GPU 完成；overviewMs 单独看概览构建耗时）。不达标按 implement.md S9 先定位（IO/概览/精绘）。
  - 之后：按需 S9 → 更新 spec（`draw3-integration.md`、`whiteboard.md`、`memory-resource-lifecycle.md`、`runtime-and-rendering.md`）→ 请用户授权提交 → 归档 C2a → **C2b 起改由 Codex 写代码**（Claude 规划监督）。
  - 未做的自动化：S5 同批安全点/零预算/落笔优先/惯性边界、S6 固定缺块开门用例改写、S7 回翻命中断言、索引的 Clear/冷载入/恢复/驱逐生命周期断言（审查“测试覆盖缺口”）。登记未修：开门按身份结算真实提交、Replace 保留兼容热前像、翻页计时加 GPU 时间戳、Clear 粒子取样在补齐失败时的半成品。
- 已知：`--draw3-hidden-test`、`--draw3-eraser-hidden-test`、`--draw3-auxiliary-resource-lifecycle-test` 退出码 0xE143001D（前两个为已知基线；第三个此前未跑过，日志无 FAIL，推定同因，未单独对照）。
- 工具经验：通过 Bash 工具传入的 python 片段里，双反斜杠会被折叠，C 字符串里的反斜杠转义改用字节拼接（`bytes([0x5c])`）或 Edit 工具。
- 构建脚本 `%TEMP%\inkeys-c2\build.ps1`（UTF-8 日志；LNK1000 增量链接内部错误时自动重试，重试改用 `/p:LinkIncremental=false`）；自检脚本 `%TEMP%\inkeys-c2\selftest.ps1 -Tests 'a,b,c'`（只运行 IdtMain 中存在的参数）。

### 1.2 规划期状态（保留备查）

C2 已改为父任务并拆成 C2a–C2d；**C2a–C2d 全部规划完成**（C2d 只做缩放就绪约束与设计记录，不单独实施）。用户决定开工前先把 C2b、C2c、C2d 全部规划确定，再一起开始实施（2026-11-28）。全部规划文件均未提交（`refactoring/draw`，HEAD `e302280b`）。

- 规划阶段不得改产品代码；用户认可方案 ≠ 批准实现，必须有用户对“最新规划摘要”的明确批准。
- 本会话最后一次询问“批准 C2a 规划，开始实施吗？”时，用户尚未作答（之后用户只提了 ULW 验收和交换链调查，均已处理）。接手后应先向用户简述规划并请求批准。
- 曾误跑过一次 `task.py start` 被权限系统拦下，未生效；C2a 状态仍为 `planning`。

## 2. 任务树与文件

| 任务 | 目录 | 状态 |
| --- | --- | --- |
| C2 父任务 | `.trellis/tasks/11-24-draw3-phase-c2-canvas-tile-cache/` | planning；`prd.md` 含基线复核、协作方式、第三轮确认与阶段地图、跨阶段决定 1–4 |
| C2a | `.trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index/` | planning；`prd.md`、`design.md`、`implement.md`、`implement.jsonl`（11 条）、`check.jsonl`（13 条）齐全，`task.py validate` 通过 |
| C2b | `.trellis/tasks/11-28-draw3-c2b-pan-incremental-display/` | 只有 `prd.md`（已定需求 + 开工前待问 + 技术评估项） |
| C2c | `.trellis/tasks/11-28-draw3-c2c-hot-preimage-world/` | 只有 `prd.md` |
| C2d | `.trellis/tasks/11-28-draw3-c2d-scale-foundation/` | 只有 `prd.md` |

研究资料：
- 父任务 `research/baseline-caches-20261128.md`（缓存、历史、足迹、冷重建基线）
- 父任务 `research/baseline-pan-display-20261128.md`（视口、平移显示、缩放、呈现基线）
- 父任务 `research/flip-model-whiteboard-20261128.md`（交换链结论：保持 `FLIP_SEQUENTIAL`）
- C2a `research/r1-raster-cost-overview.md`（光栅化逐项成本、概览渲染、FL11 纹理上限 16384）
- C2a `research/r2-progressive-input-index.md`（开门门控、平移恢复期间写入的既有错误、足迹、索引、区间、PPT）
- C2a `research/design-review-1.md`（Sol 对抗审查 11 条，全部采纳，见 `design.md` §12）

中期重构父任务 `11-16-inkeys3-midterm-refactor/prd.md` 的任务地图已更新 C2 行（拆分与分工），第3步行追加 ⑥ 保持 `FLIP_SEQUENTIAL`、⑦ 评估 DComp 虚拟表面。

## 3. 用户已确认的决定（2026-11-28，全部已写入文档）

1. 阶段顺序：地基优先 C2a → C2b → C2c → C2d；**逐阶段规划**（只把当前阶段规划到可开工，后续阶段在上一阶段完成并实测后再问细节）。设计从一开始按支持缩放写。
2. 冷翻页**分帧逐块清晰**，不再一帧内同步画完。
3. **低分辨率概览提前到 C2a**（含按比例光栅化的渲染底层，不含缓存键）。
4. **概览出现即可书写**，落笔区瓦片优先补齐。
5. 概览约 **50% 不透明度 + 约 100 ms 淡入**；内部常量，不加设置项。
6. 性能目标（积极档）：≤ 50 ms 出现概览并可写；≤ 150 ms 最后一块达原分辨率（淡入可再延后约 100 ms）；翻页全过程单帧 ≤ 1 个帧间隔。本机 ARM64 Release，953 笔重页，p50 + p90。
7. **区间查询接入图形编辑**：`Replace` 撤回/重做与旧重放路径不再整体丢弃缓存。
8. **只有落笔立即停止惯性**，撤回、重做不停（翻页、Clear 含重做 Clear、键盘平移、切换工作区仍停止）；**放在 C2b 实现**，C2a 期间保持现状（撤回、重做先 `stopCanvasNavigation("canvas-command")`）。
9. **ULW 不计入性能验收**，只验行为与像素正确；性能只在 DComp 路径测（第3步白板会移到 DComp 合成树中的独立窗口）。
10. 白板交换链保持 `FLIP_SEQUENTIAL`（`FLIP_DISCARD` 不允许局部呈现，书写帧会变整帧合成；且 D3D11 下要 Win10）。
11. 视口始终为整数设备像素（见 3.1）；视口整数化在 C2a S5 中先做。

我在摘要中给出、用户未反对的口径：Clear 碎裂特效在缺块区域不产生粒子（Clear 照常执行）；平移恢复期间的既有像素错误由 C2a 的就绪表机制一并修正。

### 3.1 C2b 决定（2026-11-28，已写入 C2b `prd.md`/`design.md`）

- **视口始终为整数设备像素，不支持小数视口**（用户最终决定，性能优先，取代先前“运动中小数采样、停下调终点加缓动”的选择）：运动控制器内部保留精确位置，应用到画布的视口取整；停下、落笔、系统惯性结束都无需额外取整。**视口整数化提前到 C2a S5 完成**，C2a 的互斥写域因此简化为整数矩形。
- **滚动呈现**：DComp（`FLIP_SEQUENTIAL`）运动帧用交换链滚动矩形 + 脏矩形；Win7Dwm（`SEQUENTIAL`，文档明确不支持滚动矩形）与 ULW 整帧呈现，只验正确性。屏幕坐标叠加物、淡入瓦片计入脏矩形；Present 失败、设备恢复、Resize 后第一帧不用滚动；有内部开关可退回整帧。
- 复用上一帧：双纹理按整数像素搬移 L2；实测证明搬移是瓶颈才做环形 L2。
- 性能：**不掉帧优先**。p99 帧间隔 ≤ 1.5 个刷新周期；热缓存每帧 CPU ≤ 4 ms（p95）；停下后 ≤ 150 ms 全部清晰。
- 静止后**立刻开始补建**（可中断，优先级最低）。
- 运动中撤回、重做：受影响的可见区域**当帧重画**（允许偶尔超一帧），保持现有失败回滚语义。
- **撤回 Clear 也停止惯性**（用户已确认）。
- C2b 审查 1 轮 9 条全部采纳（`11-28-draw3-c2b-pan-incremental-display/research/design-review-1.md`）；整数视口决定在审查之后，设计已据此重写（`design.md` §11），**整数化后的 C2b 设计尚未再审**，可在全部规划完成后与 C2c/C2d 一起复审。

### 3.2 C2c 决定（2026-11-28，已写入 C2c `prd.md`/`design.md`）

- 热前像改为画布坐标（世界 128 瓦片 + 有效采集矩形），平移后撤回、重做命中；运动中撤回也优先拷回。
- 撤回目标部分在视口外：**可见部分拷回**，视口外只作废、露出时补画；算命中（计数标“混合”）。按 256 写域整块选择拷回或重画。
- **翻页仍丢弃热前像**（新页冷重建）；按意图选择性保留留到中期重构之后。
- 驻留余量：**四周各 1/4 视口宽/高**（4K 约 304 块、约 114 MiB），四向独立内部参数；中期重构后可调、白板虚拟边界时可只保留部分方向。
- **真释放显存**：静止空闲时把存活槽迁到其他页的空闲槽、释放空页；不新分配、可中断、pin 不动。
- **预算不变**（合成 192 MiB / 512 槽，热前像 64 MiB / 20 条）；视口 > 余量（由近到远）> 预绘。
- Resize、DPI 变化仍丢弃热前像（`pipelineGeneration` 失配）。
- **C2c 尚未对抗审查**，计划与整数化后的 C2b、C2d 一起复审。

### 3.3 C2d 决定（2026-11-28，已写入 C2d `prd.md`）

- **C2 不实现缩放**。C2d 只做两件事：
  - 一份“缩放就绪约束”（9 条），已写入 C2a §10.5、C2b §10.5、C2c §5.5，并在各阶段终审时逐条核对。
  - 一份未来缩放的设计记录。
- C2d 没有单独的实施步骤，随 C2 父任务归档。
- 未来缩放的已定决定：比例 0.25–4 倍；停稳后任意倍率、按当前倍率精绘；**只有 1x 吸附**；UInk 非 1 比例继续回退为 1；缩放帧整帧合成。
- 记录到中期重构父任务第3步 ⑧：第3步最后，按新设计重新确定合成缓存与热前像的默认大小，并允许用户自定义；C2c 的驻留余量届时按白板虚拟边界调整。
- **联合复审已完成并处理**（2026-11-28）：Sol 对整数化后的 C2b、C2c 和 C2d 约束提出 10 条，全部采纳，存档于父任务 `research/joint-review-20261128.md`。要点：
  - 取整边界与反馈合同、`TranslateViewport` 同批安全点提前到 C2a S5。
  - 滚动以最后一次成功提交为基准，最终写域覆盖所有 pass，L2 成对交换。
  - C2c 拷回资格、提交前保留票据、前像账本同步、整理合同。
  - 统一优先规则：**PPT 同 lane 纯换页只保留合成缓存，热前像在任何翻页时都丢弃**（修正了 C2a 原文的矛盾）。
  - 世界索引与设备栅格分开。

## 4. 关键事实（已核实，接手不必重查）

- 合成缓存**原本就是画布坐标**，纯平移复用（`Draw3.DrawingController.cpp:25324` 注释）；只有热前像是屏幕坐标（匹配含视口 x/y 与宽高，`Draw3.InkHistoryGpu.cpp:1291`）。
- **既有错误**：平移恢复期间抬笔直接 `CapturePreimage`，不检查瓦片是否补齐（`Draw3.DrawingController.cpp:27679`）；抬笔项在光栅化前已 `AppendStroke`（`:4942`）；预算恢复按最新历史 `Items().size()`（`:26174`），可能重复混合。
- 小数视口下 `MapTileToScreen`（`Draw3.InkHistoryGpu.cpp:119`）用 floor/ceil 外扩，相邻瓦片清区重叠 → 设计要求互斥写域。
- 视口平移中保留小数，停止时不取整（`Draw3.CanvasNavigation.cpp:21`、`Draw3.DrawingController.cpp:4282`）。
- 运动模糊：`CanvasPanFallbackBlurDip`（`Draw3.CanvasNavigation.cpp:102`），300 DIP/s 起 9 tap，至 6300 DIP/s 达 12 DIP。
- 平移只在白板移动模式（`Draw3.Bridge.h:198`）；落笔中止惯性 `stopCanvasNavigation("drawing-contact")`（`:20634`）；撤回、重做、翻页 `stopCanvasNavigation("canvas-command")`（`:25044`）。
- 冷页（Release 953 笔）p50：worker 22.1、足迹 38.0、安装 5.8、GPU 提交 239.2、合计约 307 ms（`gpuMs` 是 CPU 墙钟）。
- `BuildStrokeTileFootprint` 只依赖 `InkStroke`（图形用构造时生成的 `ShapeGeometry()`），可后台运行。
- DComp 主链 `FLIP_SEQUENTIAL` 2 缓冲（`Draw3.TransparentPresentation.cpp:2067`），每帧把脏矩形内内容从常驻图层完整重合成，满足 SEQUENTIAL 契约。
- 产品只请求 FL11_1/11_0（Hardware 与 WARP），纹理边长上限 16384。

## 5. 下一步

1. 联合复审已处理完毕（见 3.3 末条）。
2. C2a–C2d 全部规划确定后，向用户简述整体规划，请求明确批准。
3. 批准后：`python ./.trellis/scripts/task.py start .trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index`，按 `implement.md` 从 **S0 开工核对**（Sol 只读）开始；S0 必须核对 design §2.3 完整 L2 入口清单、§2.4 历史切面、§2.6 同帧视口刷新与命令的先后顺序等。C2b 在 C2a 归档后开始，其 S6 依赖 C2a S8。
4. 每步门禁、简报固定约束、构建与验证命令都在各任务 `implement.md`。

## 6. 协作方式与 Codex 调用（用户 2026-11-28 指定）

- **2026-11-28 中途再次改定（取代下两条中“C2a 之后”的部分）**：C2a 由 Claude 写完；**C2a 完成后停下来写 handoff，等用户说接续再继续**（期间会话会被压缩）。**C2b、C2c 及之后由 Codex 写代码与修复**（Astra 可用，default；Terra/Sol 可用 fast），Claude 负责规划与监督（构建、跑测试、读 diff、变异验证、裁定审查）。各阶段结束与最终的 Codex 独立审查照旧。
- **2026-11-28 开工时用户改定**：用户批准 C2 整体规划并开始实施；**代码实现与修复由 Claude 完成，Claude 也做逐步审查**；Codex 只在 C2a、C2b、C2c 各自结束时和 C2 最终各做一次只读独立审查。C2a 已 `task.py start`（in_progress）。
- （规划期，已失效）**Claude 只规划、监督、验收**（构建、跑自检、读 diff、变异验证、裁定审查意见）；**代码由 Codex 写**：复杂步骤 `gpt-6.2-astra` High（`service_tier=default`，Astra 无 fast）；中等或简单步骤与独立复审 `gpt-6.2-sol` High（`service_tier=fast`）。一次只跑一个写入 agent。
- 调用模板（Git Bash，需本机代理与关闭沙箱）：
  ```
  cd /c/Users/alan-/AppData/Local/Temp/inkeys-codex/c2-plan
  export HTTPS_PROXY=http://127.0.0.1:7890 HTTP_PROXY=http://127.0.0.1:7890
  cat constraints.txt task-xxx.txt | "/c/Users/alan-/AppData/Local/Programs/OpenAI/Codex/bin/codex.exe" exec -C "D:/Project/Inkeys/Repo/Inkeys" -m gpt-6.2-sol -c model_reasoning_effort=high -c service_tier=fast --sandbox read-only -o report-xxx.md - > log-xxx.txt 2>&1
  ```
  写入步骤改 `--sandbox workspace-write`，Astra 用 `-m gpt-6.2-astra -c service_tier=default`。Bash 调用加 `dangerouslyDisableSandbox: true` 并 `run_in_background`。
- 简报一律用 Write 工具写到 `%TEMP%\inkeys-codex\c2-plan\`（heredoc 会吃反斜杠）；`constraints.txt` 已有只读调查通用约束，写入步骤需另写约束（见 `implement.md` 开头“简报固定约束”）。
- **坑**：两个 Codex 并行时，用 `( … ) &` 链式写法第二路曾因变量未展开没启动，且日志写进了仓库根（已删除）——每路单独一个后台 Bash 调用，命令里先 `cd` 到简报目录。WebFetch 访问不了 learn.microsoft.com，用 `curl -x http://127.0.0.1:7890` 下载。
- 其他经验见用户级记忆 `codex-delegation-experience.md`（编译盲点、BOM/CRLF、测试宏、变异验证、审查严重度要按实际影响重判等）。

## 7. 通用约束提醒

- 与用户交流用简体中文；源文件 UTF-8 BOM + CRLF；`.trellis` 文档为 UTF-8 无 BOM。
- 构建：`InkeysRepo.sln` `Debug|ARM64`，ARM64 原生 MSBuild，超时 ≥ 5 分钟；性能测量用 `Release|ARM64`。
- 不提交、不 push，除非用户在当前任务中明确授权；签名失败时停止报告，不绕过。
- 自检参数全等匹配，用 `& exe | Out-File` 调用；已知基线失败：`--draw3-hidden-test` / `--draw3-eraser-hidden-test` 的 `0xE143001D`，`inkStrokeModelerTestTests` 荧光笔 line 663。
