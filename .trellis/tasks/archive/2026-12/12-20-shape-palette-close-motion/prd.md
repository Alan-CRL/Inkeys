# 形状颜色浮窗关闭动画一致性

## Goal

让形状编辑和形状属性中的预设色浮窗关闭过程更从容，并保留自然回弹，使其关闭动画与绘制属性中的自定义取色窗一致。

## Background

- 形状属性预设色浮窗在 `Inkeys/Inkeys/UI/Bar/Bar.GeometryAttribute.cpp` 中由 `paletteMotion_` 控制，打开使用 `.4` 秒，关闭使用 `.24` 秒。
- 形状编辑预设色浮窗在 `Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp` 中由 `paletteMotion` 控制，打开使用 `.4` 秒，关闭使用 `.24` 秒。
- 绘制属性的自定义取色窗由共享 `ColorPicker` 控制。`Inkeys/Inkeys/UI/UI3/UI3.ColorPicker.cpp` 为开合几何指定 `EaseOutBack` / `EaseInBack`，持续时间为 `.4` 秒。绘制属性从 `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp` 以 `UiDefaultOperationDur` 调用它。
- 绘制属性预设色块属于属性面板本身，并非上述独立取色窗。

## Requirements

- R1：形状编辑与形状属性的预设色浮窗关闭时长调整为 `.4` 秒，关闭几何使用 `EaseInBack`，与用户指定的自定义取色窗一致。
- R2：保持浮窗打开动画、颜色交互、输入命中和其他面板动画行为不变，除非所选参考实现本身要求共享开合参数。

## Acceptance Criteria

- AC1：形状编辑与形状属性的预设色浮窗关闭耗时均为 `.4` 秒，关闭几何曲线均为 `EaseInBack`，与绘制属性自定义取色窗一致。
- AC2：两个形状界面的浮窗关闭过程均可完整呈现曲线末段回弹，结束后进入稳定关闭状态。
- AC3：现有形状浮窗颜色选择、收起和输入命中行为保持通过相关自动化测试。

## Decision

参考对象是绘制属性中的自定义取色窗。只统一形状预设色浮窗的关闭时长和关闭几何曲线，保持形状浮窗的打开动画及其余交互行为不变。

## Out of Scope

- 不调整颜色值、色块顺序、调色浮窗布局、颜色选择语义或无关动画。
- 不创建新的动画抽象或重构其他属性面板。
