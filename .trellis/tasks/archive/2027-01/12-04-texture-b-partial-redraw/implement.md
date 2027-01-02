# B 执行计划

前置：A 已完成并通过门禁。读本任务 `prd.md` → `design.md`，父任务 `handoff.md` 与 `research/findings.md` §11–§13。命令见父任务 `research/tooling.md`。

## 步骤

- [ ] B0 基线：A 完成后的树构建 + 门禁，存快照 `texture-b-base`。核实白板主栏现有主光落点（design §5.2“先核实”），结论写入本任务 `research/`。
- [ ] B1 UI3 损伤契约与帧损伤解析（design §1、§3 的 UI3 部分）+ headless 单测。
- [ ] B2 桌面主栏与 PPT 翻页改用 `ResolveFrameDamage`；调试框收口（§6）。桌面门禁全绿（像素基准、调试框、`--page-control-hidden-test`、`--ui3-host-offscreen-test`、`--ui3-attribute-dirty-test`），存快照。
- [ ] B3 观察段原样抽成 `ObserveBarVisuals`，桌面原位调用；桌面门禁全绿，存快照。
- [ ] B4 宿主主栏调用观察段 + 解析，`HostedBarFrame::damage`，`FrameTransaction` 按损伤裁剪；处理非宿主外部帧分支（design §3 末条）。
- [ ] B5 `BarPageSurface`／`WhiteboardPages` 接 `SurfaceDamage`；控件批次拆成“准入信号 / 光栅判定 / 三种收尾”（design §4），三块各自判断重画；拒收保留损伤与待受理命中。
- [ ] B6 Draw3 局部更新（design §2：按纹理已绘修订与坐标映射，历史完整才合并损伤，否则整块；绘制回调收到实际请求区），DComp 与手动合成；读回比对覆盖缩后再扩、连续拒收、顺延、只移位、开关调试框；变异：只用本帧损伤、忽略映射变化，各应被抓到。
- [ ] B7 光照统一（§5.1）：删除重复公式与比较，`SurfaceLighting`；宿主主栏、翻页、形状编辑器迁移。
- [ ] B8 光照域与主光规则（§5.2）：域化读取／发布／订阅／注销与环境退出清理；白板在平移确定后发布；形状编辑器按所在环境订阅；`ReadMainBarLightingInput` 检查按钮真实可见性；预览按沙盒工具定主光；提取桌面接触抑制的通用部分给白板与预览共用。工具按钮恒在主栏上，不加主光回退规则。
- [ ] B9 收尾门禁：Debug 与 Release；全量门禁；白板窗口自检 PNG 逐张看（红框只覆盖变化区域、无残影、光源正确）。
- [ ] B10 规范更新：`ui3-layers.md`（局部更新与按纹理已绘修订合并损伤）、`ui3-render-diagnostics.md`（UI3 调试框与帧损伤解析）、`rendering-and-ui.md`（表面损伤契约、光照域与主光规则）、`whiteboard.md`（白板光照域）。
- [ ] B11 独立审查：Claude 读 diff → Codex（Sol High，read-only）→ 修复；用户实机（白板主栏与翻页观感、三处光源）。

## 回滚点

B2、B3 各自存快照；B4 起出问题可回到 B3 快照（桌面已稳定）。光照（B7–B8）与局部重画（B4–B6）互不依赖，可分别回退。

## 实施记录（2026-12-05，进行中）

- **B0**：基线（HEAD `b0d7f94d`）构建 + B 门禁 12 项自检 + headless 全部通过（快照记 `texture-b-base`）。主光落点核实见 `research/b0-primary-light.md`：白板主光现已落在当前工具按钮，B8 只需补可见性检查与断言。
- **B1**：`UI3.DirtyRegion.cppm` 增 `SurfaceDamage`、`FrameDamageInputs`／`ResolveFrameDamage`（整窗替换 `replaceWindow`、只扩刷新 `forceFullPresent`、`alphaOnly`、调用方自管空刷新 `allowEmpty`；1 px 保活留在 Bar）与 `ResolveDebugBoundaryRect`、`StrokeDebugFrames`（统一描边，模块加 `d2d1_1.h`）。headless `TestFrameDamageResolution`。与 design §3 的差异：没有 `DamageKind`／`unclassified` 字段（未分类兜底已由 `DirtyRegionTracker::ResolveDamage` 负责）。
- **B2**：桌面主栏 `CalculateDirtyAndDrawPresent` 与 PPT 翻页改用 `ResolveFrameDamage`（逻辑逐条等价：保活条件并入 `allowEmpty`，`debugEmptyFallback = fallback`）；三处调试框描边（Bar `DrawBarDebugFrames`、PageControl、Draw3 `DrawTileDebugFrames`）改用 `StrokeDebugFrames`，PageControl 蓝色改用 UI3 常量。Bar 描边由 `DrawRoundedRectangle(r=0)` 改为 `DrawRectangle`。**偏离**：`DebugOverlayState` 未引入——Bar 与 PageControl 的框状态字段改名约 60 处、无行为收益，描边与几何已只有一份。
- **B3**：观察段（原 `CalculateDirtyAndDrawPresent` 内“固定视觉键观察”一段，约 505 行）原样搬成 `BarRenderLoopCoordinator::ObserveBarVisuals(state, BarVisualObservationInputs)`，返回 `statusBounds`；函数内的 `BottomDockBoundsTransform` 枚举与变换 lambda 提到文件级 `TransformBarBottomDockBoundsAt`。比对脚本确认搬移文本逐行一致。快照 `texture-b-b1b3-unbuilt`。
- **B4**：宿主分支（`RenderExternal` hosted）在测量 `bounds` 后：并入面板登记损伤、按光照状态机标记主光／点光键、结构性输入（布局、面板、缩放、样式、场景投影、重试、定格）或“活动但无登记”时按未分类整块，调用 `ObserveBarVisuals` 与 `ResolveDamage`，写 `HostedBarFrame::damage`（块局部，`full` = 解析为整窗）。非宿主外部帧分支（仅测试使用）保持原样。`CompleteExternalFrame/CompleteExternal` 增 `rasterized` 参数：未光栅的帧不调用 `NotifyExternalEndDraw`。
- **B5（宿主）**：`WhiteboardControlsHost::BeginBatch` 三块各自判定：主栏取 `frame.damage`；翻页取 `WhiteboardPages::PendingDamage(side)`（新增），动画中无登记或整批定格时整块。`partial`／`damage`／`redraw`，红框 = 本批损伤，无新损伤沿用上次框（末帧重涂绿框）。主栏判定无需光栅时 Draw3 回调 `controlsDrawEnded(j, S_FALSE)`，宿主在受理、取消或下一批开始前 `FinishSkippedBar`（无光栅收尾）。`TileChanged` 计入 `mainBarHitVersion`：三块都无需光栅的批次仍提交受理（命中版本、续帧排期）。**与 design §4 的差异**：没有拆“准入信号”——准入仍靠 `Prepare` 预标 `redraw`，`BeginBatch` 推进后再按块改判；主栏提交时机仍是光栅结束（见 B6 的 carry）。
- **B6（Draw3）**：`SurfaceContent{revision, bounds, frame, debug}` 随 DComp 三个 surface（屏上／retired／spare）与手动块移动；每块 `TileRasterHistory`（深度 8，按修订环形存放，记相对上次光栅的损伤、块坐标、调试开关、是否整块）。`PlanTileRaster`：纹理内容修订到当前之间历史完整、坐标与调试开关一致时请求区 = 历史损伤之并（调试框开启时再并入纹理内旧框与新框），否则整块；请求区为空时不 BeginDraw。**carry**：未受理的光栅损伤并入后续光栅，受理后（屏上内容修订 = 最新修订）清零——翻页按受理确认损伤、主栏按光栅确认，两种语义都不漏画。`PaintLayerTile` 改收块局部 `RECT request`（清除与裁剪都用它）；DComp `BeginDraw(&request)`，绘制原点 = offset − 请求区左上角。手动合成在复用纹理上同样按请求区重画；合成仍按整块输出（未按块内损伤缩小输出损伤，记为后续可选）。就地更新（非预绘）路径始终整块，但同样记一次光栅以延续历史链。
- **B6 测试**：`CheckTileRasterPlans`（纯逻辑：一级轮换补画中间损伤、carry、坐标平移、历史溢出、整块中断、空损伤、调试框开关与旧框）；手动合成读回用例（控件块按屏幕列画色格：连续局部更新、拒收重试、原点平移只报新露出一格仍整块）。
- **B7（光照统一）**：`UI3.Lighting` 导出 `ResolvePointLightInfluence`（状态机、绘制器、共享订阅三处影响范围公式只此一份）、`ResolveSharedLightInfluence`、`SameSharedLighting`（取代 UI3 内 `SameLighting` 与形状编辑器 `SameEditorLighting`）、`SharedPrimaryLightChanged`／`SharedCursorLightChanged`（取代 `NeedsLightingUpdate` 与 `BarPageSurface::RefreshLighting` 的手写比较）、`ResolveSharedLightBorderDamage`（`NeedsLightingUpdate` 改用它）。翻页主光变化不再整块：主光与点光各自只并入受影响面板边框带（旧 ∪ 新），映射或总开关变化才整块。形状编辑器光照变化只在经过面板边框（`panelVisualBounds` 外框、内缩 8 DIP 为内框）时才置 `presentPending`。**偏离**：未做 `SurfaceLighting` 类与 `SnapshotFrameLighting` 去重（两类成员字段不同，收益小）；以函数收口。
- **B8（光照域与主光）**：`LightingDomain{Desktop, Whiteboard}`，注册表每域一份，令牌跨域唯一，`Add/Publish/Read` 带域参数（默认桌面）。白板宿主 `BeginBatch` 在平移确定后把主栏光照（布局坐标 + 平移 + 客户区原点）发布到白板域，`Withdraw` 时清空。白板翻页 `SetSharedLightingDomain(Whiteboard)`；形状编辑器两域都订阅、按 `ShapeEditorLayer` 目标（白板窗口 = 白板域）读取。主光：主按钮锚点按 `policy.showMainButton` 提供（白板不借隐藏主按钮），工具按钮不加可见性检查（见 `research/b0-primary-light.md`）；组件页预览改为沙盒当前工具对应的按钮（原为第一个可见按钮）。点光落笔抑制：UI3 `PointLightContactGate`（落笔熄灭；进入表面才恢复；落笔时在表面上须先离开），白板宿主 `UpdateMouseLighting(client, inContact)` 使用（表面 = 主栏或翻页命中）；预览没有画布落笔，未接。
- **新增测试**：`--page-control-hidden-test` 加光照域隔离与接触抑制断言；`--ui3-host-offscreen-test` 加 `bar.hosted.partial-damage-matches-full`（点光扫过白板主栏 40 帧，局部重画累积结果与每帧整块重画逐像素一致）。
- **变异（2026-12-05）**：`b6-current-only`、`b6-ignore-mapping`、`b6-no-carry` 均被 `CheckTileRasterPlans` 抓到；`b4-no-offset`（宿主损伤不换算到块局部）被 `bar.hosted.partial-damage-matches-full` 抓到；`b4-no-observe`（宿主不调用 `ObserveBarVisuals`）**未被抓到**——点光与按钮按压在宿主路径已由面板登记表覆盖，观察段负责的其余固定键（悬停提示、属性面板组、状态指示、构造提示等）读回用例未覆盖，留作已知局限并请审查判断。脚本：工作目录 `mutate.py`（B6，`run-mutations.sh`）、`mut_rl.py` + `run-mut-b4.sh <id>`（B4，读 `$TEMP/inkeys-codex/texture/Build/ui3-host/results.log`——离屏宿主测试把结果写到**当前目录**下的 `Build/ui3-host`）。
- **门禁**：B1–B6 全量 B 门禁一次 `--draw3-layers-test` 偶发失败（“DComp production cursor frames”，该次耗时 18 s，单独连跑 3 次通过），其余全过；B1–B4 时 `--ui3-host-offscreen-test` 的 `bar.external.*` 两条失败即上面的画刷缓存问题，已修。
- **规范（B10）**：`ui3-layers.md`（DirtyRegion 模块行、层块局部更新合同）、`ui3-render-diagnostics.md`（统一描边与画刷缓存注意、帧损伤兜底）、`rendering-and-ui.md`（光照域、主光规则、光照损伤只此一份、翻页主光边框带）、`whiteboard.md`（3.1 三块各自重画、S_FALSE 收尾、调试框；新增 3.1a 白板光照域）。
- **独立审查（第一轮）**：Codex（`gpt-6.2-sol` high、`service_tier=default`、read-only），简报 `review-b-brief.md`，报告 `review-b-report.md`（工作目录），结论“修复后交付”：2 阻塞、5 重要。处理：
  1. 阻塞“取消后用旧像素受理”成立：carry 只在光栅时读取，块被判“无需光栅”时未上屏损伤丢失。修复：`RasterCarryPending` 在预绘、手动提交、就地更新三处强制光栅。新用例（DComp 取消后无损伤一批必须绘制；手动拒收后无损伤一批）；变异 `r1-no-carry-raster` 被抓到。顺带修正原拒收用例的列号/坐标错位。
  2. 阻塞“点光接线漏笔/触摸、远端翻页被范围过滤”成立：改为 `CanvasContactStarted()`（`publishedDrawingActivity` 由假变真时调用），点光范围取已提交全部控件块并集外扩。
  3. 重要“光照发布暴露未受理候选、注销未清”成立：改在 `Accept` 发布，`Freeze` 也清空；形状编辑器只对所在域 `enabled`。
  4. 重要“红框低报”成立：新增 `LayerDebugFrames::drawn`（Draw3 光栅时按实际重画范围写），局部块红框画 `drawn`；`damage` 只用于变化判定。
  5. 重要“字号策略变化被小损伤掩盖”合理：宿主记录 `UpdateFontRenderingPolicy` 返回值，变化时整块。
  6. 重要“测试缺口”：宿主用例加 `small`（≥10 帧局部面积 ≤ 整块一半，当前 17）；恢复光栅耗时探针原条件。
  7. 重要“UI3 收口缺项”（`SurfaceDamage::revision` 未进确认链、翻页返回 `RECT`、无独立准入信号、无 `SurfaceLighting` 类、无 `DebugOverlayState`）：未改，作为设计偏离交用户裁定。
- **独立审查（复核）**：简报 `review-b-fix-brief.md`，报告 `review-b-fix-report.md`，结论“修复后交付”：2 阻塞、4 重要，全部处理：
  1. 手动合成补画后未进输出损伤：`PresentManual` 判定变化前把 carry 非空的块标为 `redraw`（无专门的双块读回用例，已知局限）。
  2. 点光：接触中的样本不送恢复门（`UpdateMouseLighting(nullopt)`）；落笔改按起点计数 `drawingStartSerial` 比较，两笔之间不漏。
  3. 形状编辑器换回桌面漏收通知：`SetLightingDomain` 总是同步全局订阅域。
  4. 红框范围：去掉 `LayerDebugFrames::drawn`，改为纹理内容 `SurfaceContent::mark`（DComp 光栅时用计划里的范围画进纹理；手动合成合成时按当前纹理的 `mark` 画框），未光栅块保留旧框（与独立窗口一致，规范已写明）。
  5. 平移变化批次的点光偏移：发布时点光按换算时的平移 `cursorTranslation` 还原。
  6. 测试：DComp 用例增加“取消后的预绘不得准入一个不光栅该块的批次”；变异 `r1-prep-only`（只去预绘判定）与 `r1-no-carry-raster` 均被抓到。
  - 另外两处收敛：`RasterCarryPending` 只对**局部且可见**的块生效（整块块的生产者自己保留重画请求，隐藏块不光栅）；DComp 局部更新不再调用整块读回探针 `probe->inspect`（图集只保证请求区，区外像素不属于该 surface——曾导致测试里的局部光栅被判失败并整树重建）。
- **当前状态（2026-12-05）**：第二批修复版全量 B 门禁（12 项自检 + headless `--no-window`）全部通过，Release 构建通过；快照 `texture-b-fix2`。未跑白板开窗自检（需先问用户）；待用户实机（白板主栏与翻页红/绿框与桌面一致、无残影、三处光源）与提交授权。待用户裁定的设计偏离：`DebugOverlayState`、`SurfaceLighting` 类、独立准入信号、`SurfaceDamage::revision` 进确认链（翻页仍返回 `RECT`）。
- **实机反馈修正（2026-12-05，非 B 引入）**：白板主栏从按钮 A 移到按钮 B（或移出控件区）时 A 走 5 秒慢淡。原因：宿主渲染树按 worker 快照跟随悬停阶段，只在渲染侧仍为 Showing 时才快速收起；渲染侧亮起 0.24 秒后已自行转入 Fading（5 秒慢淡），离开被跳过。修正（`Bar.RenderLoop.cpp` 外部反馈 `feedback`）：上一快照为 Showing 而本次不是（worker 刚离开）时，渲染侧处于 Fading 也执行 `StopButtonHoverVisual(false)`，与桌面直接收起一致。验证：Debug 构建通过，`--ui3-host-offscreen-test`（1074 项）与 `--draw3-hidden-test` 通过；无专门用例，待实机。属性面板按钮的悬停转发方式不同，未改。
- **实机验收（2026-12-05）**：用户实机验证 B（白板主栏与翻页局部重画、红/绿框、光源）及悬停离开修正，结论没有问题，授权提交。白板开窗自检 `--draw3-whiteboard-window-test` 未跑，由用户实机替代。4 项设计偏离（`DebugOverlayState`、`SurfaceLighting` 类、独立准入信号、`SurfaceDamage::revision` 进确认链）用户未另行裁定，按现状提交。
