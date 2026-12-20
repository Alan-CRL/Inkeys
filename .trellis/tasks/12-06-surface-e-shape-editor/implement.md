# E 执行计划

前置：A–D 已提交；父 Q3 已答（需要，编辑器直接用 UI3 封装、渲染到 Draw3 纹理）。

- [ ] E0 成员清单 `research/e0-editor-members.md`；基线快照 `surface-e-base`。
- [ ] E1 编辑器成员登记（不改出帧逻辑），登记表纯度检查通过。
- [ ] E2 改走管线 + `Draw3TilePresenter`，删除 `presentPending` 自写判定与 Draw3 整块写法。
- [ ] E3 光照边框损伤经 `SurfaceLighting`。
- [ ] E4 逐像素用例、计数用例、变异 2 项；检索验收。
- [ ] E5 规范：`shapes.md`（编辑器局部重画）、`ui3-layers.md` §7 存量分叉表更新。
- [ ] E6 审查、Release；用户实机（桌面与白板形状编辑）；授权后提交。

门禁：`--ui3-shape-editor-test`（约 6 分钟）、`--draw3-shape-focus-hidden-test`、`--draw3-layers-test`、`--draw3-hidden-test` + headless `--no-window`。
