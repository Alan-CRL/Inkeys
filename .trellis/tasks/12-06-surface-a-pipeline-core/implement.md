# A 执行计划

前置：用户批准整个任务树；父 `handoff.md` §4 的 Q4（分工）已确认。命令见 `.trellis/tasks/12-04-step3-layer-texture-size/research/tooling.md`（构建、自检、headless、快照、变异、Codex 审查脚本均复用 `%TEMP%\inkeys-codex\texture\`，本任务新建工作目录 `%TEMP%\inkeys-codex\surface\` 并复制脚本）。

## 步骤

- [x] A0 基线：HEAD 构建 + A 门禁存快照 `surface-a-base`；完成字段归属表 `research/a0-field-ownership.md`（design §0），有疑义先问用户。
- [x] A1 新建 `UI3.SurfaceFrame.cppm`（类型 + 空管线骨架）与 headless 测试骨架；构建通过。
- [x] A2 原样搬移分类（`PrepareLightingAndDemand` 6388–6446）与字号需求（11250–11260）进管线，桌面调用；比对文本；桌面门禁全绿，存快照。
- [x] A3 原样搬移损伤解析（9295–9310、9862–10000 的业务部分）进管线，ULW 部分留 `UlwPresenter`；比对；桌面门禁全绿，存快照。
- [x] A4 修订确认链（`Accepted/Rejected/DeviceLost`）接桌面提交与重试路径；门禁全绿。
- [x] A5 `SurfaceLighting`、`SurfaceDebugOverlay` 落地，桌面与 PageControl 的框状态迁入（PageControl 只迁框状态，帧管线留给 D）；门禁全绿。
- [x] A6 headless 矩阵测试 + 最小离屏宿主测试；变异 3 项均被抓到。
- [x] A7 规范：`ui3-layers.md`（模块表加 `SurfaceFrame`、§4 宿主合同改为“表面 = 阶段 + 管线 + 呈现适配”）、`rendering-and-ui.md`（出帧需求分类合同迁到 UI3 名下）、`ui3-render-diagnostics.md`（调试框状态）。
- [x] A8 审查：Claude 逐行读 diff →（若 Q4 用 Codex）Codex 只读审查 → 修复；Release 构建；请用户授权提交（提交前不实机也可，桌面行为不变；实机放到 C 之后一起）。——六轮 Codex 复核后“可以交付”，2026-12-07 用户授权提交：`d4ac80fa`。A 保持 in_progress，A+B+C 合并实机后归档。

## 门禁

A 门禁（tooling.md）+ `--page-control-hidden-test,--ui3-attribute-dirty-test` + headless `--no-window`。

## 回滚点

A2、A3 各存快照；A4 起出问题回到 A3 快照。

## 实施记录（2026-12-06 起）

- **A0**：基线（HEAD `ff6bd0a4`，树记 `surface-a-base`）构建 + A 门禁 11 项 + headless `--no-window` 全部通过（`--draw3-hidden-test` 首次两条激光已知偶发，单独重跑通过）。字段归属表 `research/a0-field-ownership.md`。
- **A1**：新模块 `UI3.SurfaceFrame.cppm`（独立模块，主工程、headless 均登记，`UI3.cppm` 导出）。`BarPresentDecision` 的需求累计、整块重试、失败退避原样搬为 `UI3::SurfacePresentDecision`（失败类别改为适配器给的 `std::uint8_t`），主栏保留 `BarPresentDecision` 作为薄适配：只把 ULW 四步结果换算为 `SurfacePresentOutcome`；`BarPresentDemand`／`BarPresentCompletion(Kind)` 改为别名，原测试不改。
- **A2**：`SurfaceFramePipeline::Classify` 原样搬入 `PrepareLightingAndDemand` 的分类段（调试开关观察、`hasActiveRendering`、末帧锁存、未分类/保活判定、`AddDemand`）；`ObserveFont` 搬入 `RenderFrame` 字号需求。主栏状态字段 `unclassifiedDamagePending`、`debugUnclassifiedSource`、`visualPanelsKeepAlive`、`fontRegistryOnlyPending`、`debugFrameSleepLatch`、`debugOverlayRefreshPending`、`observedDebug*`、`lastPresentedDebug*` 移入管线（`state.surface`，跟踪器与需求决策以引用持有）；16 处 `= true` 改 `RequireFull()`。sustain 四组键与光照键仍由主栏在调用分类前标记（与原顺序等价：这两段不读写锁存与调试状态）。
- **A3**：`BeginDamage`（开帧、并入登记表、强制整块）、`ResolveBusiness`、`ResolvePresent`（`registryOnlyNoDamage`、`debugRecolorOnly`、`keepAliveEligible`、`ResolveFrameDamage`）原样搬入；1 px 保活像素与调试框范围组合留在主栏 ULW 段。
- **A4**：`CommitDamage`（跟踪器 + 登记表提交）、`CommitOverlay`（调试范围、刷新待定、末帧、清未分类）、`Retain`（8 处 `RetainForRetry(true)`）。**偏离**：计划里的“修订号进确认链”放到 C（只有 Draw3 图层的光栅与受理分离，桌面 ULW 事务同步完成，没有修订号可确认）；显式的呈现适配接口（`SurfacePresenterCaps`）也随 C 引入，A 的桌面 ULW 段就是现成的适配实现。
- **A5**：`UI3::AdvanceSurfaceLighting`（`:Renderer` 导出）收口光照阶段：主栏 `BarUISetClass::PrepareFrameLighting` 与组件页预览的三行副本改为调用它；`SurfaceFramePipeline::MarkLighting` 收口主光/点光键登记，桌面与白板宿主两处改用。**偏离**：PageControl 的调试框状态不在 A 迁，D 把翻页整体接入管线时一并迁（避免同一处改两遍）。
- **A6**：headless `TestSurfaceDemandClassification`（8 组）；`--ui3-host-offscreen-test` 增 `surface.minimal-host`（只用 UI3 公开接口：两个图元 + 登记表 + 管线 + 光照 + 帧目标，局部累积 = 整块逐像素，静止不出帧）。
- **门禁**：A1–A5 的 A 门禁 11 项 + headless `--no-window` 全部通过（快照 `surface-a15`）；加入 A6 后 `--ui3-host-offscreen-test` 1075 项全过（含 `surface.minimal-host`）。
- **变异（`mutate_a.py`）**：`a-keepalive`（保活改整块）、`a-font`（未覆盖字号不整块）、`a-retain`（失败不保留）3/3 被 headless 抓到；源码按字节还原。
- **规范（A7）**：`ui3-layers.md` 模块表加 `SurfaceFrame`、§7.1 固定调用顺序；`rendering-and-ui.md` 脏区事务合同注明分类与解析的唯一实现；`ui3-render-diagnostics.md` 调试覆盖层状态。

- **独立复审（2026-12-07）**：Codex `gpt-6.2-sol` high、`service_tier=default`、只读（第一次登录失效、第二次直连 WebSocket 失败，走本机 7890 代理成功）。报告 `%TEMP%\inkeys-codex\surface
eview-a2-report.md`，结论“修复后交付”：3 阻塞、3 重要；作者陈述 1–5（搬移等价、BarPresentDecision 适配、光照收口、预览缩放、白板未变）判定成立。逐条核实后全部采纳：
  1. 阻塞“静止表面只有结构变化不出帧”成立：`RequireFull` 只标整块不加需求。改为公开 `RequireFull` 同时 `AddDemand(visual)`；分类与字号内部改用私有 `MarkFull`（保持原需求组成）。桌面 15 处 `RequireFull` 中 11 处紧跟 `RequireVisualRetry`，其余 4 处（显示变化、拖动中、底栏初置）所在帧本就因显示过渡、sustain 或首帧出帧，行为不变。
  2. 阻塞“确认链缺失”成立（对延迟受理的宿主）：`ResolvePresent` 分配 `revision`；`CommitDamage(revision, …)` 只接受最近一次计划且未确认过的修订，过期/重复确认按失败保留并返回 false；`CommitOverlay(revision, …)` 只认已确认修订；`Retain` 作废当前计划。白板宿主在 C 迁入前沿用原提交（无计划、无修订号）。显式呈现适配接口仍随 C（呈现能力目前只体现在“谁提供保活像素”）。
  3. 阻塞“桌面仍保留管线规则”成立：桌面 8 处直接 `ForceFullDamage`（均紧跟 `RequireFull`，开帧时已强制整块）删除；调试覆盖层并入提交范围（开关刷新整窗、旧框擦除、裁剪、防御兜底）搬为 `ResolveDebugPresent`。白板宿主那一处属于 C。
  4. 重要“复制/移动悬空引用”成立：管线删除复制与赋值（移动随之不可用）。
  5. 重要“测试漏变异”成立：headless 新增结构变化出帧、修订确认（过期/重复/覆盖层）、只切 FPS 子项重新武装末帧、休眠恢复、调试末帧重涂、开关刷新整窗、覆盖层字段记录、来源位清除；变异扩到 12 项。
  6. 重要“最小宿主比较盲区”成立：参考图改为每帧整块重画并逐帧比较（含不出帧的帧）；A-R5 措辞改为“UI3 公开接口 + RenderPipeline 设备入口”（UI3 帧目标本身以 RenderPipeline 设备代次为参数）。
  - 变异（修复后，`mutate_a.py` 12 项，结果 `mutation-results-a2.txt`）：11 项被 headless 抓到；`a-debug-refresh`（删去调试开启时并入整窗那一行）为等价变异——调试开启且刷新时框目标本身就是整窗，已在 `ResolveDebugDamage` 的提交区里。源码按字节还原。
- **修复复核（第二轮，2026-12-07）**：报告 `review-a-fix-report.md`，结论“修复后交付”：3 阻塞、3 重要，逐条核实后全部采纳：
  1. 修订号未绑定整套候选：跟踪器只有一份在途候选，改为“单一在途计划”——`BeginDamage` 开新一帧即作废未确认的计划与未完成的覆盖层确认；`CommitOverlay` 只在计划之后没有新的整块请求时清除整块（整块纪元）；`Retain`／新增 `Reject(revision)` 作废计划。登记表对过期序号自有墓碑处理，其返回值不参与确认（注释说明）。
  2. 桌面行为差异成立（静止浮动主栏只有工作区变化时，原来不出帧、改后立即出帧）：`RequireFull(source, SurfaceFullRequest{requestFrame, immediate})`，独立宿主用默认（立即整块 + 出帧）；主栏 16 处按 HEAD 逐点还原：原“未分类 + 直接整块 + 视觉重试”4 处用默认，原“未分类 + 直接整块、无出帧”4 处 `{false, true}`，原“未分类 + 视觉重试、开帧才整块”7 处 `{true, false}`，白板宿主 1 处 `{false, false}`。由此也消除了第 4 条的诊断来源位差异，桌面不再有直接 `ForceFullDamage`。
  3. 空范围兜底成立：`ResolveDebugPresent` 在输入范围为空、覆盖层也无新旧内容时返回空（不提供保活像素的呈现本帧不光栅）；桌面因保活像素或重涂必然非空，行为不变。显式呈现能力声明仍随 C（目前唯一差异“是否提供保活像素”由调用方在 `ResolvePresent` 与 `ResolveDebugPresent` 之间决定）。
  4. 诊断来源位差异：见第 2 条，已按原调用点逐条还原。
  5. 测试：新增“新帧作废旧计划且不提交跟踪器（检查已标记键仍在）”“Reject 后确认无效”“覆盖层确认保留计划后的整块请求 / 被新帧作废”“两个开关”“空保活帧不兜底”。
  6. 最小宿主：首帧也比较；按 §7.1 调用 `ResolveDebugPresent`；断言最后一次出帧不晚于第 94 帧（实测 74）。
- **修复复核（第三轮，2026-12-07）**：报告 `review-a-fix2-report.md`，结论“修复后交付”：3 阻塞、2 重要，16 处调用点映射与空范围修复判定通过。核实后全部采纳，事务改为同步、原子受理：
  1. 计划后的整块请求丢出帧需求成立：`RequireFull` 的出帧要求改为随整块标记持久（`fullFrameRequested_`，分类每次重新提出，`ClearFull` 清除）；计划已生成未受理时不立即改跟踪器（避免局部计划按整块提交）。桌面：带出帧的 11 处原本就伴随视觉重试，同帧成功即清除，行为不变。
  2. 登记表候选未绑定成立：`BeginDamage(表面范围, 登记表, 本帧候选, …)` 记下候选序号，受理时只确认这一份。
  3. 确认拆两步有窗口、`Reject` 忽略修订成立：`CommitDamage`／`CommitOverlay` 合并为 `Accept(revision, SurfaceOverlayCommit)`，一次确认跟踪器、登记表候选与覆盖层；`Reject(revision)` 只作废当前计划，过期修订忽略；`Retain` 用于无计划的失败。桌面把受理移到原 `CommitDamage` 处（两点之间只读登记表名称与本次候选字段，无提前返回，已核对）。
  4. 测试：重写 `TestSurfaceDemandClassification`（计划后整块请求的持久出帧与延后整块、登记表候选绑定、过期拒收不作废当前计划、重复受理、末帧受理报告、保活像素能力）。
  5. 呈现能力声明在 A 落地：`SurfacePresenterCaps{keepAlivePixel}`，`ResolvePresent` 给出 `keepAlivePixel`，桌面不再自己判断何时补保活像素。光栅与受理分离（多份在途计划）的扩展明确划给 C，规范 §7.1 写明同步合同。
  - 变异（第三轮修复后，23 项，`mutation-results-a4.txt` + 补跑 `mutation-results-a4-recheck.txt`）：22 项被抓到，`a-debug-refresh` 等价。
- **修复复核（第四轮，2026-12-07）**：报告 `review-a-fix3-report.md`，结论“修复后交付”：3 阻塞、2 重要，判定桌面 11 处、受理前移、保活等价均通过。核实后全部采纳：
  1. 登记表候选被淘汰时 `Accept` 仍报部分成功：改为登记表先确认，不认这份候选（淘汰或早于已提交）时整次按失败保留、不确认跟踪器与覆盖层。桌面同步路径每帧只准备一次，候选必在队列中，行为不变。
  2. 开帧后、生成修订前的整块请求被吞：计划窗口从 `BeginDamage` 打开（`planOpen_`），整块纪元在开帧时记下；窗口内的请求一律推迟到下一帧。桌面所有 `RequireFull` 都在开帧前，行为不变。
  3. 计划后的整块请求被末帧休眠截断：`Accept` 在整块仍待定时重新要求出帧，`finalCommitted` 只在可休眠时为真。
  4. 桌面计划之后的两处失败（装饰帧让出、提交失败）改用 `Reject(frameDamage.revision)`（与 `Retain` 等效）。
  5. 测试：新增“开帧与生成修订之间的整块请求保留”“末帧后整块请求保持唤醒”“登记表候选被淘汰整次失败”“有保活能力时调试末帧不补保活像素”。变异表扩到 27 项。
  - 变异（第四轮修复后，27 项，`mutation-results-a5.txt`）：26 项被抓到，`a-debug-refresh` 等价；`a-epoch` 因脚本锚点未随新增 `else if` 更新而编译失败，修正锚点后补跑被抓到。
- **修复复核（第五轮，2026-12-07）**：报告 `review-a-fix4-report.md`，结论“修复后交付”：2 阻塞、1 重要；判定登记表先确认、桌面 `RequireFull` 均在开帧前、两处 `Reject` 为终止分支均通过。核实后全部采纳：
  1. 开帧后的整块请求仍改变当前计划成立（`ResolveBusiness`／`ResolvePresent` 读实时 `fullPending_`，空损伤会按整窗兜底并按整窗确认跟踪器）：开帧时记下 `planFull_`，本次计划的两段解析只看它。桌面在 `BeginDamage` 与两段解析之间不改整块状态（其间只有 `Retain`），行为不变。
  2. 受理与完成的顺序未定成立（桌面先 `CompleteAttempt` 后 `Accept`，最小宿主相反，后者会清掉受理补回的出帧需求）：规范 §7.1 定为“先 `CompleteAttempt(成功)`，再 `Accept`”，最小宿主改为此顺序；`Accept` 失败时自己保留损伤并 `RequireVisualRetry()`，表面不会带着待定损伤休眠（桌面同步路径不会走到受理失败）。
  3. 候选淘汰用例漏测整块重试成立：用例补断言计划关闭前为局部、失败后跟踪器转整块、已报告成功后仍要求整块出帧。
  4. 变异新增 `a-plan-full-business`、`a-plan-full-present`、`a-registry-retain`、`a-accept-retry`，共 31 项。
  - 变异（第五轮修复后，新增 4 项 + 受理失败相关 6 项，`mutation-results-a6.txt`）：10 项全部被抓到。
- **修复复核（第六轮，2026-12-07）**：报告 `review-a-fix5-report.md`，结论“可以交付”；桌面等价性（`Classify` 读实时、`BeginDamage` 采当时值、两段解析用开帧快照、先完成后受理）核对通过。采纳两条测试补强：
  1. 两条开帧边界用例改为按 §7.1 先 `CompleteAttempt(成功)` 再受理，并断言之后仍要求出帧。
  2. 过期受理用例补断言“已报告成功后仍要求整块出帧”；变异新增 `a-stale-retry`（只把修订校验失败分支改回 `Retain()`），共 32 项。
  - 变异（`mutation-results-a7.txt`）：`a-stale-retry`、`a-accept-demand` 均被抓到；还原后 headless 0 FAIL。
- **最终门禁（2026-12-07，fix8）**：Debug 全量构建 EXIT=0；11 项自检全部 exit=0；headless `--no-window` exit=0、0 FAIL；Release 构建 EXIT=0。Claude 逐行通读完整 diff，未发现问题。待用户授权提交。
