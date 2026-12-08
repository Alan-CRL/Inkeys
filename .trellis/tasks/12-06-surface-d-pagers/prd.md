# D 翻页迁入管线

父任务：`12-06-ui3-hosted-surface-parity`。前置：A、B、C 完成。

## Goal

PPT 翻页窗口（ULW）与白板翻页（Draw3 图层块）改用 A 的帧管线；删除 `PageControl.cpp` 自有出帧需求分类与损伤解析；`BarPageSurface` 的成员登记表接入管线；白板翻页返回 `SurfaceDamage` 并接入修订确认链。

## Requirements

- D-R1 PPT 翻页窗口：`PageControl.cpp` 约 1560–1720 的需求判定、`ResolveFrameDamage` 调用、调试框状态改为管线 + `UlwPresenter`（与桌面主栏同一个适配器类型；窗口差异只在适配器参数）。
- D-R2 白板翻页：`WhiteboardPages::Prepare/Draw/DrawEnded/Accept/PendingDamage`（`PageControl.cppm` 约 1013–1017）改为表面阶段 + `Draw3TilePresenter`；`PendingDamage` 返回 `SurfaceDamage`，受理确认按修订号。
- D-R3 `BarPageSurface`（`Bar.Scene.cpp`）的 `RefreshLighting` 改用 `SurfaceLighting`；悬停/按压已在 B 改用对账对象。
- D-R4 闲置淡化、加载转圈、中键吸附等翻页特有推进只作为 `SurfaceAdvanceFacts` 的输入，不写分类。

## Acceptance Criteria

- [ ] `--page-control-hidden-test` 全部通过，含“局部 = 整块”逐像素用例；PPT 翻页像素基准不变。
- [ ] 白板翻页：转圈期间不连带重画主栏、主栏动画不连带重画翻页（B 已有计数用例保持）。
- [ ] 检索：`PageControl.cpp` 无自写需求分类、无直接 `ResolveFrameDamage`/`ForceFullDamage`。
- [ ] 用户实机：PPT 放映翻页与白板翻页红/绿框、悬停、加载转圈、闲置淡化不变。
