# D 设计：翻页

## 0. 开工先核实（D0）

- 读 `PageControl.cpp` PPT 窗口帧（约 1400–1760：推进、`businessDamage`、`debugFrameSleepLatch`、`ResolveFrameDamage`、事务提交与失败保留）、`PresentScene`（约 4053）、多窗口调度（约 2300–2900）、白板 `WhiteboardPages`（约 3790–4060）；`Bar.Scene.cpp` `BarPageSurface` 推进、登记表、`PendingDamage`、`CommitPresentationCandidate`、`AcceptHitLayout`。
- 对照 A 管线逐条映射现有规则：哪些是与主栏相同规则的重复（删）、哪些是翻页特有事实（转为 `SurfaceAdvanceFacts`）、哪些是 ULW 差异（进适配器）。发现无法映射的规则先问用户。写 `research/d0-pager-mapping.md`。

## 1. 结构

- PPT 窗口：`PageSurfaceStages`（推进 = `Scene::Advance` + 闲置淡化 + 中键吸附；观察 = 场景登记表；绘制 = `Scene::Draw`）+ `UlwPresenter`。
- 白板翻页：同一 `PageSurfaceStages` + `Draw3TilePresenter`；`WhiteboardControlsHost::BeginBatch` 的翻页判定（`index` 分支）改为管线计划。

## 2. 测试

- 既有 `--page-control-hidden-test` 用例不改断言；新增白板翻页拒收后重试、转圈与主栏互不牵连计数。
- 变异：翻页恢复自写空损伤整块、受理前确认损伤，各应被抓到。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-D1 A：PPT 像素 ULW 成功即受理，回执只确认命中/窗口/拖动/页 ACK；Q-D2 A：提交阶段 UI3 帧计数退避，布局阶段与 window-receipt 保留时间退避；Q-D3 A：白板三块末帧各自独立锁存；Q-D4：统一后的调试/保活差异按预期差异接受并核对计数用例。白板翻页按 §2.1 光栅确认、命中与面板在受理时提交；订阅者光照按 §2.3（面板 ∩ 影响圆，与 E 共用）。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。
