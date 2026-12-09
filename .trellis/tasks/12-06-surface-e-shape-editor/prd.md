# E 形状编辑器迁入管线

父任务：`12-06-ui3-hosted-surface-parity`。前置：A、B、C、D 完成。父 Q3 已答（2026-12-07）：需要；严格来说形状编辑器应直接使用 UI3 的封装（帧管线、登记表、光照、交互反馈与主栏同一套），只是渲染目标替换为 Draw3 负责的纹理。

## Goal

形状编辑器（桌面与白板两种环境，Draw3 `ShapeEditor` 图层）接入成员登记表与 A 的帧管线，按变化局部重画；光照经过面板时只重画受影响区；不再“任何变化整块”。

## Requirements

- E-R1 编辑器面板、样式栏、手柄、构造提示等可见成员登记到 `VisualDirtyRegistry`（采样器沿用 UI3 标准图元/按钮采样器，产品专有绘制按扩展内容合同声明范围）。
- E-R2 `presentPending` 自写判定（`Bar.ShapeEditor.cpp` 约 737、1037–1149、1812–1852）改为 `SurfaceAdvanceFacts` + 管线计划；光照经 `SurfaceLighting` 的边框损伤并入，不再“经过边框就整块”。
- E-R3 Draw3：编辑器块 `partial` 由管线计划决定（现 `TransparentPresentation.cpp` 约 6539–6574 的整块写法删除），单块容量策略（A 纹理任务已定）不变。
- E-R4 取色器（UI3 `:ColorPicker`）在编辑器里的悬停/按压用 B 的对账对象（B 已覆盖则核实）。

## Acceptance Criteria

- [ ] `--ui3-shape-editor-test`、`--draw3-shape-focus-hidden-test` 通过；新增“局部重画累积 = 整块”逐像素用例（悬停手柄、样式栏按钮、点光扫过、拖动手柄）。
- [ ] 计数：点光不经过编辑器时 0 光栅；经过时损伤只含受影响边框带。
- [ ] 检索：编辑器无自写出帧判定与整块写法。
- [ ] 用户实机：桌面与白板形状编辑红/绿框局部、交互与外观不变。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-E1 选 2：删除测试专用非图层编辑器路径（含 1537、1565–1576、1956–1963、2444、2618、3493 相关分支与用例改造），7 个 golden 场景改走生产图层路径并重做基线（基线由用户实机确认）。编辑器块按 §2.1 光栅确认、`SyncCommitted` 只提交几何；调试框 `ownsDebugOverlay`；光照按 §2.3；E1 先把 Draw 中对视觉对象的写入前移到准备阶段。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。
