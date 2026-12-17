# 组件页布局重排：现状调查（2026-12-14，只读）

路径基准 `Inkeys/Inkeys/UI/`。

## 1. 页面结构

- 组件页代码在 `Setting/Setting.cpp:5143-5395`（不在 Setting.Pages.cpp）。提交顺序：`PageHeader`(5146) → `ComponentEditor::Draw`(5147，预览，提交在 `##setting-page-content` 窗口内) → 分割线(5155-5159) → `PushClipRect`(5164) → `##component-library` 子窗口(5171，高 = 外层窗口底 − 未滚动光标 y，5166-5169) → `EndChild`/`PopClipRect`(5387-5388)；最后把 `CursorMaxPos` 夹到 `componentPageBottom`(5167)。
- 预览高度上限 `Setting.ComponentEditor.cpp:421`；块高由 `Dummy` 占位(582)。
- 垃圾桶：绘制 `Setting.ComponentEditor.cpp:600-640`；几何 `TrashBounds`(`Setting.ComponentEditor.h:363`，主栏下方预留区居中)；命中 `HitsTrash`(h:175)，仅拖动中生效。

## 2. 预览相机与越界绘制

- `overflowTop` = 预览原点 − 页面窗口 ClipRect 顶（cpp:427）；纹理高 = `overflowTop + height`（cpp:557；实例侧 `Bar/Bar.ContentInstance.cpp:3913`）；`bounds.top = overflowTop`（ContentInstance 3603-3606）；面板高过 overflowTop 才加高上方预留（3506-3508）。
- 纹理整块贴进 `##setting-page-content` 自己的 DrawList（cpp:580），不是前景层。ImGui 先画父窗口后画子窗口（`additional/imgui/imgui.cpp:5798-5808`）→ 预览移到下方后，向上展开的面板会被列表子窗口盖住，**必须换绘制层**（列表之后再建透明子窗口，或画在列表 DrawList 末尾；需保住入场动画与淡出顶点处理 h:347，不能用前景层）。
- `PanelArea`（cpp:260）。`windowHovered`（cpp:469）只认当前窗口、不含子窗口（imgui.cpp:8435-8438）→ 指针在列表上时 `over` 为假，盖在列表上的面板部分收不到悬停/按下。按下起始还要求 `!IsAnyItemHovered()`（cpp:516），下面卡片被悬停时也会挡住面板。

## 3. 面板开关

- 首次点工具只选中，再点同一工具才开关面板（ContentInstance.cpp:3101-3118）。
- 现有点外部收起：`DismissPanelOnPress`（h:157-168），要求指针在窗口悬停、裁剪区内、且在 PanelArea 内，排除面板命中和锚点工具（ContentInstance.cpp:3327-3335）→ 现在只有在预览块及其上方标题区按下才收起，点列表不收；只观察按下边沿，不吞点击。
- More：设置客户区内任意位置按下都收起（cpp:495-504；`over` 为假时直接收，ContentInstance.cpp:3318-3325）；与属性面板互斥（2938-2943）。
- 实栏参考：`HandleCanvasDrawingActivity`（`Bar/Bar.Interaction.cpp:9527-9539`）在画布落笔时调用 `CollapseAuxiliaryPanels`（4235），连 More 一起收；触发源是画布落笔，不能直接复用。预览里对应操作 `ClosePanel()`（ContentInstance.cpp:2973）。

## 4. 拖放与输入

- 库卡片：`DragSourceOverlay`（`Setting/Setting.Controls.cpp:2661`）→ `BeginLibraryDrag`（cpp:374-386），直接进入拖动并占用活动项。
- 预览内拖动：按下 516-528，越过阈值后抓起。放下 641-771：垃圾桶优先，预览区外为删除/取消添加。拖动中不自动滚动（规范 §3.2）。
- 触摸/笔由 PointerInput 转成 ImGui 鼠标事件（Setting.cpp:1790/1930）；页面拖动滚动帧首 2987、帧末 6009；业务控件占活动项时不抢（`Setting.Scroll.cpp:470`）。
- 新“点外部收起”只要继续“只观察按下、不改活动项、只取消面板来源的按压”（h:164-166），就不会吃掉卡片按下/长按计时、触摸转滚动、预览项按下、面板项拖动。

## 5. 测试

- `setting_design_tests` 只在导航用例引用组件页（5015、5895-5905）；`CheckDragSourceTouchHold`（6463）用独立夹具；不改侧栏则不受影响。
- 组件页布局本身无像素/结构测试。
- 改收起语义影响 `Bar/Bar.Host.Test.cpp`：`non-dismissal-hits`（2112-2116，断言裁剪外不收起）、`rounded-surface-corner-dismisses`（1771）、`*-outside-dismiss`、`envelope.*.close-fits`（2439/2558）。改 overflowTop/锚定影响 `preview.surface.*`（4998）与 envelope 断言（2420/2493）。

## 改法概要与风险

1. Setting.cpp 删分割线；预览底部对齐 `componentPageBottom`；列表高 = 主栏顶 − 间隙 − 列表顶。预览高度在推进后才知道 → 用上一帧结果，一帧滞后。
2. 预览在底部时 overflowTop ≈ 整页高、纹理变大，且 overflowTop 随块高变化会触发纹理重建和整块重画（cpp:536-558）→ 建议实例加底部锚定或固定纹理高（ContentInstance.cpp:3543-3606、3913）。
3. 换层（见 §2）。
4. 命中：面板（及 More）范围内让列表不可悬停/点击，`windowHovered` 计入子窗口。
5. 放宽 `DismissPanelOnPress` 的 `InsidePreview` 限制，同步改 §5 测试。
