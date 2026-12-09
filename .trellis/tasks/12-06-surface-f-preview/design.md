# F 设计：组件页预览

## 0. 开工先核实（F0）

- 读 `Bar.ContentInstance.cpp`（`Advance` 3246–3565、`Draw` 3566 起、`ConfirmFrame` 3738、悬停 1193 一带、相机 3299–3330）、`Setting.ComponentEditor.cpp`（`Advance`/`Draw` 调用点约 292、543–551、789，`dirty` 写入点）、规范 `settings-component-editor.md` §3.1。
- 对照桌面 `RenderFrame` 推进顺序，列出预览推进里与主栏重复的部分（改调共享入口）与预览特有的部分（相机、沙盒、拖放）。写 `research/f0-preview-mapping.md`；预览与主栏推进顺序存在有意差异的地方先问用户。

## 1. 结构

- 预览实例的 `BarUISetClass` 使用与桌面同一套推进函数（经 A 后 Bar 的表面阶段），相机与沙盒作为输入；`Setting.ComponentEditor` 只按管线的 `NextDue`/计划决定是否重画，不再自累 `dirty || frame.active || ...`（约 545）。
- `TexturePresenter` 在设置宿主侧实现提交（纹理局部更新 + 已有 ImGui 贴图）。

## 2. 测试

- 预览离屏：局部累积 = 整块逐像素；静止不出帧。
- 变异：预览恢复自写主光锚点、恢复 `frame.active` 自累，各应被抓到。

## 开工前复核裁定（2026-12-07，优先于上文）

Q-F1 选 1：预览光照采用桌面主栏规则，共享入口接受工具快照（含激光映射与 Shape 取色，桌面两处调用点一并改用）；Q-F1b：预览沙盒新增图形颜色（初值取桌面默认）；Q-F2 选 1：F1a 主栏/More/形状/橡皮登记抽共享入口（加 pressed/lifted/returning/returnOpacity 等参数），F1b 绘制属性登记改按共享绘制输入采样（单独门禁与复审）。预览调试框由管线给出范围、`StrokeDebugFrames` 描边。
权威汇总：`12-06-ui3-hosted-surface-parity/research/prestart-review.md`（§2 统一合同、§5 更正）。
