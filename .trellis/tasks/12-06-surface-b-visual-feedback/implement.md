# B 执行计划

前置：A 已提交；父 Q1 已确认。

- [ ] B0 清单 `research/b0-feedback-inventory.md`（design §0）；构建基线存快照 `surface-b-base`。
- [ ] B1 UI3 对账对象 + headless 单测（进入、离开、切换、按下续接、隐藏、不允许悬停）。
- [ ] B2 新模式 7 处改用对账对象（行为应完全不变）；门禁全绿。
- [ ] B3 桌面旧模式控件迁移：交互线程改写状态，渲染侧对账；删视觉闭包；桌面读回逐帧比对。
- [ ] B4 白板：快照改带状态与出帧信号序号，`ApplyExternalFeedback` 只抄状态，删 `feedback` lambda；正式宿主用例。
- [ ] B5 遗留字段核实并清理；检索验收（prd）。
- [ ] B6 规范：`rendering-and-ui.md`「主栏按钮统一状态派生合同」补“悬停/按压只经对账”；`ui-pointer-session.md` 补“交互线程不得直接驱动渲染图视觉”。
- [ ] B7 变异、审查、Release 构建；授权后提交（实机与 C 合并进行）。

门禁：A 门禁 + `--ui3-attribute-dirty-test,--page-control-hidden-test,--ui3-shape-editor-test,--ui3-geometry-attribute-test,--bar-eraser-offscreen-test` + headless `--no-window`。
回滚点：B2、B3 各存快照。
