# D 执行计划

前置：A、B、C 已提交。

- [ ] D0 映射表 `research/d0-pager-mapping.md`；基线快照 `surface-d-base`。
- [ ] D1 PPT 翻页窗口改走管线 + `UlwPresenter`；`--page-control-hidden-test` 全绿、像素基准不变。
- [ ] D2 白板翻页改走管线 + `Draw3TilePresenter`；`SurfaceDamage` 与修订确认。
- [ ] D3 `BarPageSurface::RefreshLighting` 改用 `SurfaceLighting`。
- [ ] D4 删除 `PageControl.cpp` 残余自写规则；检索验收；变异 2 项。
- [ ] D5 规范：`rendering-and-ui.md`「PageControl 与 Bar 按钮单一来源合同」补帧管线；`whiteboard.md` 翻页块。
- [ ] D6 审查、Release；用户实机（PPT 放映 + 白板翻页）；授权后提交。

门禁：`--page-control-hidden-test,--ui3-host-offscreen-test,--draw3-layers-test,--draw3-environment-retarget-test` + headless `--no-window`；PPT 实机项按第3步父任务集成清单提醒用户。
