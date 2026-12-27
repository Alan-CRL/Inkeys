# C 设计：白板宿主主栏

## 0. 开工先核实（C0）

- 读 `RenderExternal`（`Bar.RenderLoop.cpp` 约 7365–7832，含 `CompleteExternal`）与 `Draw3.WhiteboardControlsHost.cpp` 全文（`Prepare`、`BeginBatch`、`Paint`、`DrawEnded`、`Accept`、`FinishSkippedBar`、`Discard`）；Draw3 `TransparentPresentation.cpp` 控件批次（`PrepareWorkUnit` 调 `beginControlsBatch` 处，约 3173、3234）与 `PlanTileRaster`（约 1583）、`RasterCarryPending`。
- 列出宿主分支每一行归属：状态应用（留）、推进（共用）、分类（删，交管线）、包络/外框测量（留，属呈现适配）、绘制回调（留）。写 `research/c0-external-split.md`。

## 1. 宿主帧

1. 快照状态应用（含 B 的状态与出帧信号）→ `SurfaceAdvanceFacts::structural`（布局/面板/缩放/样式/场景/尺寸档/首帧/重试）。
2. 尺寸档切换：与桌面同一函数（从 `RenderFrame` 约 11080–11112 抽成共享入口，桌面与宿主都调用），宿主不再 `SetDirect`。
3. 推进 `AdvanceAnimationsAndDeriveLayout` → `advanced/progressOnly`；光照 `SurfaceLighting` → `ApplyLighting`。
4. 外框与包络测量（现 7609–7650）留在宿主，作为呈现适配输入（块 bounds、reserve、animating）。
5. `pipeline.Plan(facts, observe=ObserveBarVisuals)` → `HostedBarFrame::{damage, revision, finalFrame}`；`Kind::Idle` 时不申请光栅。

## 2. Draw3 准入与确认

- `PresentationLayer::advanceRequested`：宿主有推进需求（快照到达、到期、光标、样式）时申请批次；`BeginBatch` 推进后由管线给出各块计划。
- 主栏块：`Raster` → 光栅 → `Rasterized`；层表受理 → `Accepted(revision)`；拒收/取消 → `Rejected`。`Idle` → 不光栅，受理时按空批次收尾（管线内部）。
- 翻页块：保持现状直到 D。

## 3. 测试

- 宿主离屏：把实验场景（快照重发、当前工具按钮内移动、属性面板悬停/按压、尺寸档切换）做成正式用例，计数光栅帧与损伤面积，并与整块重画逐像素比对。
- Draw3：`--draw3-layers-test` 增“推进但无光栅的批次不提交像素、仍推进休眠与命中版本”。
- 变异：快照到达算需求（恢复旧规则）、拒收时提交跟踪器、尺寸档 SetDirect，各应被抓到。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-C1 甲：主栏块像素在 DrawEnded 光栅成功时确认，命中在层表受理时提交，补写 prestart-review §2.1 的五条合同；C-R4 原文“按层表受理确认”作废。Q-C2 甲：白板换档保持定格，共用尺寸应用入口，worker 收起附属面板；C-R2“含动画”作废。调试框用 `ownsDebugOverlay`；宿主图能力按实例声明。Q-X1（每次移动仍一次无光栅提交）只记录。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。
