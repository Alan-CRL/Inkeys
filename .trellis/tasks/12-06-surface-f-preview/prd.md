# F 组件页预览迁入管线

父任务：`12-06-ui3-hosted-surface-parity`。前置：A–E 完成。

## Goal

设置组件页的预览实例（`BarContentInstance`，内部持有预览策略的 `BarUISetClass`）改走主栏同一帧管线、光照与交互对账；删除自写推进编排、主光锚点与笔色光规则复制、自写悬停。预览纹理按管线计划局部重画。

## Requirements

- F-R1 `BarContentInstance::Advance`（`Bar.ContentInstance.cpp` 约 3246–3565）的帧编排改为表面阶段 + 管线；预览特有内容（相机、沙盒、拖放幽灵、越界绘制 `overflowTop`、面板横向限位）作为推进与呈现适配输入保留，不写分类规则。
- F-R2 光照：主光锚点与绘制面板笔色光改用主栏共享入口（`ResolveMainBarFrameLightingInput` 或从中抽出的共享函数，以沙盒工具值为输入），删除 3520–3561 的复制。
- F-R3 悬停/按压：预览输入（`PreviewPressInput`、`DragSession`）只写状态，渲染侧用 B 的对账对象（删 1193 一带自写 `UpdateButtonHoverVisual` 路径）。
- F-R4 呈现：`TexturePresenter`（ImGui DX11 纹理）；`caps.partial=true`（纹理局部更新），设置页整贴纹理不变；`ConfirmFrame` 接入修订确认链。
- F-R5 行为与 `settings-component-editor.md` 的现有合同（相机只增不减、越界、拖放、沙盒）全部保持。

## Acceptance Criteria

- [ ] 组件页相关自检（`--ui3-host-offscreen-test` 中 `preview.*`、组件页编辑器自检）通过，预览像素基准不变。
- [ ] 预览局部重画累积 = 整块逐像素（悬停、按压、面板开合、拖放、点光）。
- [ ] 检索：预览无自写帧编排、无主光规则复制、无自写悬停。
- [ ] 用户实机：组件页预览观感、拖放、悬停、光影不变。
