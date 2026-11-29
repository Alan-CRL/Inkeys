# 组件页样式规范 — 技术设计

## 1. 分割线与滚动区宽度（R1、R2，`Setting.cpp` 组件页分支）

- 目标：组件库内容区宽度等于 `pageWidth`，竖向滚动条落在右侧 gutter（gutter ≥ 24 DIP），与其他页面的卡片边界、滚动条位置一致。
- 首选方案：组件页让 `##setting-page-content` 多给出一条滚动条预留宽；标题、预览等固定区显式限制在原 `pageWidth` 内，位置不变；`##component-library` 宽度 = `pageWidth + 预留`。预留宽取现有滚动条样式（`Setting.Controls.cpp` `ScrollbarStyleScope` 的 ScrollbarSize/Padding），不另设常量。
  - 约束：ImGui 子窗口被父窗口 ClipRect 裁剪，所以父 child 必须一起加宽；居中偏移 `pageOffset` 仍按原 `pageWidth` 计算。
- 备选方案（首选影响页面动效或居中时）：库 child 保持 `pageWidth`，内容宽度采用 `stableBodyLayout` 同款补偿，让滚动条叠在右侧留白内。实现时以 AC2 为准择一，并记录在 `implement.md`。
- 分割线：固定区之后、库 child 之前由外层绘制，高 `Design::Pixels(1.0F)`（与侧栏同一换算），宽度覆盖内容区（与卡片左右边界对齐，不做侧栏那种 16 DIP 内缩），颜色 `ImFluent::GetColorU32(ImFluentCol_DividerStrokeDefault)`。分割线占用库 child 上方 1 DIP 带，库 child 高度相应扣除，避免被滚动内容覆盖；透明度跟随固定区所在的页面块，不单独动画。

## 2. 提示浮窗缩放、圆角、位置（R3、R4、R5）

- `Bar.Metrics.cppm` 新增 `BarHoverHintCornerRadiusDip = 4.0`；`DrawContentHint` 改用它（真实主栏与组件页共用，R4 同步）。
- 预览实例输入新增 `hintScale`（DIP→像素倍率；未设置时回落到 `frame.scale`，保证其他调用方不变）；组件页传 `Design::Pixels(1.0F)`。
  - 悬停提示：`PositionMainBarHoverHint` 与 `DrawContentHint` 改用 `hintScale`；绘制前 `renderer.SetFrameZoom(hintScale)`，之后恢复 `frame.scale`。提示仍画在预览纹理内，按现有可用区夹紧。
  - 拖动提示：`DrawFollowingHint` 用 `hintScale` 计算尺寸、偏移和绘制缩放。
- 真实主栏（R8）：`Bar.RenderLoop.cpp` 定义提示倍率 `hintScale = activeDisplayDpi / 96`，用于 `PositionMainBarHoverHint`（:7561）、脏区外扩（:7563）、`DrawContentHint`（:9820，绘制前后切换 renderer 的 frame zoom）和小尺寸预留容量（:11153-11156）。`DrawContentHint` 已按传入倍率换算形状，只需保证 renderer 的 frame zoom 与传入值一致。
- `DrawGhost` 传给 `DrawFollowingHint` 的偏移改为 `BarHoverHintCursorOffsetDip`（12 DIP），去掉按跟手按钮尺寸外推的部分；提示在跟手按钮之后绘制，自然盖在上方。
- 跟手按钮自身仍按 `frame.scale × 1.05` 绘制，与预览中按钮大小一致；只有提示改用 ImGui 缩放。
- 浮层纹理尺寸（拖动 512×200、固定提示 320×100，单位 ImGui 像素）不变。

## 3. 跟手按钮选中外观（R6，`Bar.ContentInstance.cpp:1491-1509`）

- 只在未选中时保留 `button.button.pct.SetDirect(1)`（维持未选中与组件库卡片的现有外观）；选中时不覆盖，沿用 `RetargetButtonInteractionVisual` 的目标并经 `AdvanceButtonVisual` 直达 `SelectedFillOpacity`。
- 实现后在深色、浅色下各验证一次（离屏截图或在 `Bar.Host.Test.cpp` 幽灵用例里加选中来源断言）；若根因与推断不符，先加诊断日志再改。

## 4. 不可放置提示（R7，`Setting.ComponentEditor.cpp:504-508`）

- 不改 `ResolveDrop` 的动作语义（落点逻辑与测试依赖它），只改文案映射：`CancelAdd` 或 `NotAllowed`，且指针在预览内、不在垃圾桶上 → `DragNotHere`；其余保持原映射。
- 危险描边条件不变（仅 `Delete` 或垃圾桶高亮）。

## 5. 兼容性与风险

- 真实主栏受圆角和提示倍率影响（R4、R8）；倍率变小后提示仍在原预留容量内，预留同步按 DPI 计算后不会裁切。若 UI3 golden 基线包含小尺寸悬停提示，基线需更新（先征得用户同意）。
- `hintScale` 回落值保证非组件页调用方不变；`Bar.Host.Test.cpp` 中涉及 `DrawGhost`/`DrawFollowingHint` 的断言按新偏移与缩放更新（如有）。
- Win7：只涉及 D2D 绘制参数与 ImGui 布局，不引入新 API。

## 6. 回滚

- 四块改动（Setting.cpp 布局、提示缩放/圆角、DrawGhost 底色、文案映射）互相独立，可分别回退。
