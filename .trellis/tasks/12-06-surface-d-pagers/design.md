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
