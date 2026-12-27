# C2a 实施计划

**分工**（用户 2026-11-28 开工时改定，取代规划期的“Codex 写码”）：**Claude 负责实现、修复与逐步审查**；Codex 只在 **C2a 结束（S10）、C2b 结束、C2c 结束与 C2 最终**各做一次只读独立审查（`gpt-6.2-sol` High，`service_tier=fast`；复杂时可用 `gpt-6.2-astra` High，`service_tier=default`）。下文各步骤括号中的模型名为规划期分工，已失效；“每步门禁”中的“Sol 只读审查”改为 Claude 自审（必要时用 Claude 子代理做独立只读复审）。

**规划期分工（已失效，保留备查）**：Claude 只做规划、监督与验收，代码由 Codex 写。复杂步骤用 `gpt-6.2-astra` High（`service_tier=default`，`workspace-write`）；中等或简单步骤与独立复审用 `gpt-6.2-sol` High（`service_tier=fast`）。

**简报固定约束**（来自过往经验）：
- 源文件保持 UTF-8 BOM + CRLF；不改文件末尾换行；不给原本无 BOM 的文件或生成文件（如 `IdtI18nKeys.g.h`）加 BOM。
- 测试不得放进未定义宏的 `#if`（例如 headless 工程未定义 `DRAW3_TESTING`）。
- 新引用的类型、函数、枚举逐个 grep 确认存在与命名空间；改签名后全仓搜索调用点，包括 `InkeysHeadlessTests`。
- 共享头文件中用 `(std::min)` / `(std::max)`；不用 `small` 等 Windows 宏名作标识符；HLSL 不用 `precise`，不用 `point` 等保留字。
- 未列出的行为一律不改；报告中凡是“also/additionally”的改动要单独列出。
- 本轮不要构建或运行产品（避免与 Claude 的门禁抢 exe 和 PDB）。

**构建**：`InkeysRepo.sln`，`Debug|ARM64`，ARM64 原生 MSBuild（先 `Remove-Item Env:PATH`，设 `MSBUILDDISABLENODEREUSE=1`；内存紧张时 `-m:1 -p:CL_MPCount=3`），超时 ≥ 5 分钟。性能测量另做 `Release|ARM64` 构建。

**每步门禁**：Claude 构建 → 相关无窗口与隐藏窗口自检 → 读 diff（核对范围、编码、越界改动）→ 至少一次单点变异验证（故意改坏一处，确认新增用例会失败，然后还原并比对树哈希）→ Sol 只读审查（只给本步 diff、设计路径和“已接受偏差”）→ 修复 → 复审到无阻塞问题。

## 步骤

- [x] **S0 开工核对**（2026-11-28 完成，无阻断项，见 `research/s0-kickoff-check.md`；设计具体化见 `design.md` §12）
  对照 `design.md` 逐节核对当前代码，重点包括：
  - §2.3 的 L2 访问清单：以 `research/design-review-1.md` 第 1 条为起点，输出完整的分类清单与 file:line。
  - §2.4 操作前历史切面的取法：抬笔项、`PendingL2Item`、焦点项的状态位置。
  - §3 开门涉及的全部标志与“真实提交”的判定点。
  - `BuildStrokeTileFootprint` 与最终几何在 worker 上运行的线程安全性。
  - §5 索引所依附的区间实例与全部安装入口。
  - §8 纯换页与重排、重装的区分点。
  - §2.6 同一帧内视口刷新与撤回、重做命令的执行先后。

  发现矛盾即停止，由 Claude 修订设计后再开工。
- [ ] **S1 诊断与基线**（2026-11-28 调整：基线沿用 C1.4 记录的 953 笔 p50；`input_open_ms`/`last_tile_ready_ms`/`fade_done_ms` 等字段依赖 S6 的新流程，计时字段与 GPU 时间戳并入 S6 一起实现）
  实现 design §9 的计时字段与非阻塞 GPU 时间戳（诊断关闭时零开销）。Claude 构建 Release，**请用户用同一个 953 笔重页实测基线**（也可沿用 C1.4 记录的 p50，作为对照）。
- [x] **S2 光栅化恒等消除 + 逐字节门禁**（2026-11-28 完成：`--draw3-history-raster-test` 10 组逐字节一致，节点 112→93，变异有效；产品内没有 `RunInkHistoryTests`，`inkStrokeModelerTestTests` 测的是旧副本，故以新自检 + 图形渲染/存储/隐藏窗口自检为门禁）
  design §6 第 1 组：只做保持分组与写入格式的优化，不做改变分组的捷径。先冻结旧实现为测试专用参考，建立混合页逐字节 A/B 用例，再改实现。单子节点借用要覆盖 pin、父键失效与正常回收。门禁：A/B 全部一致，变异验证有效，现有 `RunInkHistoryTests`、`RunShapeRendererTests`、存储与隐藏窗口自检通过。
- [x] **S3 足迹后台化 + 页面级空间索引**（2026-11-28 完成：索引在 `CanvasRuntimeHistory`，headless `--draw3-spatial-index-only` 通过且变异有效；generation 全局化；worker 预物化经 `preparePage` 回调，白板与 PPT lane 接管。Release 基准：绘制线程足迹+安装 6.9→0.03 ms，worker `prepareMs` 6–7 ms，总耗时不变）
  design §3 第 1 点与 §5。worker 计算足迹与索引条目，随回执移交；绘制线程安装时直接接管；追加、Undo/Redo、`Replace`、Clear、PPT lane 物化维护索引；`QueryItems` 接口。门禁：索引的无窗口用例（覆盖生命周期各分支）、`paged_ink_store_tests`、冷载入隐藏自检；Release 实测 `install_ms` 与“足迹不再占绘制线程”。
- [x] **S4 按比例光栅化 + 概览**（2026-11-28 完成：`StoredStrokeRasterTarget::scale`（1x 逐位不变），概览在 `InkHistoryGpuCache`（`EnsurePageOverview`/`AppendPageOverviewItem`/`MarkPageOverviewStale`），沿用现有着色器逐项画进同尺寸暂存算子层再应用，无新着色器；新鲜度键为 `CanvasRuntimeHistory::ContentStamp()`（全局唯一）；`--draw3-page-overview-test` 通过（平均 alpha 误差 0.032），变异有效；概览需 ClearView，无该能力时不可用。首帧关键路径实测并入 S6）
  design §4 的渲染、尺寸规则、增量更新与过期重建、驻留 LRU。此步只建好概览并有离屏像素用例，不接入显示。门禁：概览离屏用例（细线可见、橡皮笔内合并后擦除、图形缩放、超大页降档、修订失效）；新着色器在生产构建与 Win7 WARP 保护版生成器下均编译通过；Release 实测首帧关键路径（`install_ms` + `overview_ms`）。
- [x] **S5 瓦片就绪表 + 写前补齐**（2026-11-28 代码完成，见 handoff 1.1；自动化覆盖：整数链探针、`--draw3-tile-readiness-test` 组合像素（正常/补齐失败/无 ClearView 三变体容差内一致，对照组超差，变异有效）；`TranslateViewport` 同批安全点、零预算推进、落笔优先、惯性边界只做了代码审阅，需 Run 级用例或实机覆盖）
  design §2。**先做视口整数化**（§2.2，内部精确、应用取整；限位、冷载入旧视口、`TranslateViewport` 取整；释放与惯性合同不回归），再替换 `viewportVisibleClear` 的来源；互斥写域；集中封装 `EnsureReady`（操作前历史切面、不破坏活跃 L0/L1），接入 S0 清单中的全部 L2 入口；恢复结果代次校验；落笔区优先；零预算时每帧至少一块。此步同时修正平移恢复期间已有的同类问题（同一条恢复路径）。门禁：
  - 视口在所有运动来源下始终为整数，累计位置量化正确，`Stop` 零尾移；精确链的估速、反向、跟手与 `canvas_pan` 释放、惯性、连续甩动用例不回归；改写逐帧位移 `< 0.5 px` 的探针门槛（`Draw3.DrawingController.cpp:11552`、`:12442`）为精确链与整数链分别断言。
  - `TranslateViewport` 同批命令安全点：平移后消费下一条命令前同步清 L2、重置就绪域与恢复计划（两处命令消费点）。
  - 固定小预算留缺块的组合用例（笔、橡皮、Undo、Redo、图形、Clear，在半透明底图上），与有序全重放逐字节对比。
  - 互斥写域用例：负坐标、透明邻块、失败重试；视口始终为整数。
  - `ClearView` 能力检查，以及无该能力时的局部清除路径。
  - 零预算仍能推进（仅视口静止时），平移中不强制补块。
  - 惯性边界用例（design §2.6）：惯性中落笔（含长笔跨多个缺块）、惯性中撤回与重做（含图形 `Replace` 与重做 Clear）、惯性后连续撤回、同一帧内视口变化与撤回并存的两种先后顺序；均与有序全重放逐字节对比，并断言热前像命中与否符合预期。
  - 平移探针 `--draw3-canvas-pan-feel-test`、`--draw3-control-fence-test`、`--canvas-pan-only` 通过。
- [x] **S6 冷翻页逐块清晰与提前开门**（2026-11-28 实机检查点通过：用户 Release 实测“符合预期”，日志 `Build\ARM64\Release\Inkeys\Logs\2026-11-28T22-11-53.log`，655 笔真实页 19 次冷翻页：概览 4–7 ms，`inputOpenMs` 35–45 ms（个别 50 ms），`lastTileReadyMs` 约 245–268 ms，`fadeDoneMs` 约 350–370 ms，`maxFrameMs` 17–21 ms）（2026-11-28 代码完成：`startProgressivePageRestore` 取代翻页与文档槽切换的整页同步恢复（翻页不预取屏外块）、首帧前限时 4 ms 同步补块、概览占位两遍混合（无新着色器）、淡入 100 ms、交互补齐块不淡入、开门条件在渐进期间放开、S1 计时字段并入 `[page-load]`。隐藏窗口用例与全量回归无 FAIL。**待**：Release 实测三项目标、实机检查点 1、固定缺块下的开门用例改写）
  design §3 第 2–5 点与 §4 的显示合成（50% 占位、按瓦片淡入、不用 `1 − L2 alpha`）。白板、PPT、冷载入、恢复共用一条流程。开门以同身份真实提交为准，IO 与持久化门不变。改写隐藏窗口 `RunMode`（`:2144`、`:2191`）与 `CheckPresentationPersistence` 中依赖“全部清晰后才开门”的断言。门禁：
  - 固定缺块下验证：同身份真实提交后才开门、旧 Down 继续隔离、允许新 Down 时仍有缺块、空页与概览分配失败时仍能开门。
  - Clear 碎裂在缺块时只取样已就绪范围。
  - 隐藏窗口自检通过。
  - Release 实测三项性能目标（按 design §9 分阶段报告）。**实机检查点 1**：请用户看冷翻页观感（概览、淡入、翻页后立即书写）。
- [x] **S7 PPT 同 lane 保留缓存**（2026-11-28 完成：`PresentationCpuSwitchResult::pureSameLanePageSwitch` → `restoreAfterDocumentSlotSwitch(..., keepCompositionCache)`，跳过整体丢弃与 pipeline generation 递增，热前像/维护队列/计划/快照照样退休；安全性依赖 S0 的全局 generation；日志 `[InkHistory] ppt-same-lane-switch`。未写专门的切槽单元用例，靠隐藏窗口 PPT 流程覆盖）
  design §8。门禁：同 lane 回翻命中计数；重排与同 GUID 重装不复用旧条目；退役释放；保留缓存时旧恢复计划与快照已退休；迟到回执与 lane 取消的存储用例。
- [x] **S8 图形编辑区间重建**（2026-11-28 完成：`applyReplacementHistory`、图形预览/提交、构造图形三处不再在重放前整体丢弃合成缓存（失败回滚仍整体丢弃）；`--draw3-history-raster-test` 增加“暖缓存 + 失败候选后区间重建 = 冷全重放”逐字节与 generation 不复用断言，变异（generation 改为按树内容确定）被抓到）
  design §7。门禁：与“用当前树按序全重放”的像素对比（含上方橡皮、失败换候选、保留缓存后重试、预览区域不被热前像采用），generation 不复用，焦点路径用例 SF06–08 不变。
- [x] **S9（条件）几何复用与多瓦片批处理**（2026-11-28 执行：离屏基准定位到清除与调用开销，改做概览双源直接应用、叶暂存池、渐进冷恢复池化有序重放、翻页期放宽预算；详见 design §12 S9。几何复用/多瓦片批处理未做——计时显示上传不是主要成本）
  只有在 S6 实测未达到三项目标之一时才做。先定位超标来自 IO、概览提交还是精绘：概览超标优先降比例档位或分两帧完成；精绘超标才做几何复用与多瓦片批处理。门禁同 S2。
- [x] **S10 终审与收尾**（spec 已更新；实机检查点通过；用户 2026-11-28 授权提交）（2026-11-28：Codex 独立审查完成，7 条采纳已修、3 条登记，见 `research/c2a-final-review.md`；修复后全量回归无 FAIL。待实机检查点 1/2、spec 更新、用户授权提交）
  Sol 只读终审（全部 diff，逐条对照 `prd.md` 验收给出“满足/不满足/无法确认”，并逐条核对 C2d `prd.md` 的缩放就绪约束）→ 修复 → 完整构建与全部相关自检 → Release 最终实测。**实机检查点 2**：请用户确认观感与数据。更新 spec（`draw3-integration.md`、`whiteboard.md`、`memory-resource-lifecycle.md`、`runtime-and-rendering.md` 中相应部分），提交需用户授权。Win7、WARP、兆芯、ULW 与 Win32/x64 构建登记到中期重构最终集成清单。

## 回滚点

- S1–S4 不改变产品行为（诊断、等价提速、后台数据准备、未接入显示的概览），可单独保留。
- S5 改变恢复期间的写入顺序；出错时可临时让 `EnsureReady` 覆盖整个可见区来定位。
- S6 改变冷翻页显示与开门时机，是观感变化最大的一步，单独提交。
- S7、S8 各自独立，可以单独撤回。

## 验证命令（实施时按实际自检参数 grep 核实后再运行，避免误启动产品主窗）

- 构建：`InkeysRepo.sln` `Debug|ARM64`（门禁）与 `Release|ARM64`（性能）。
- 无窗口：`InkeysHeadlessTests`（完整约 5 分钟以上，后台运行并落盘日志，`-Encoding utf8`）；模型器测试中的 `ink_history_tests`、`paged_ink_store_tests`。
- 产品自检：`--draw3-hidden-test`、`--draw3-canvas-pan-feel-test`、`--draw3-control-fence-test`、`--canvas-pan-only`、白板存储与图形渲染自检。自检参数是全等匹配，用 `& exe | Out-File` 调用，不用 `Start-Process`。
- 已知基线问题：`--draw3-hidden-test` / `--draw3-eraser-hidden-test` 的 `0xE143001D` 在基线上同样出现；`inkStrokeModelerTestTests` 荧光笔 line 663 为既有失败。
