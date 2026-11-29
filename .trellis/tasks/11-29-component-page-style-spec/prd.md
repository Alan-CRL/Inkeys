# 组件页样式规范

## Goal

把设置 → 组件页的视觉与拖动反馈对齐到设置窗口（ImGui）和系统规范：分割线、滚动区宽度、拖动/悬停提示浮窗的尺寸、圆角、位置，以及从主栏拖出按钮时的外观和不可放置提示。本任务是父任务 `11-29-component-page-polish`（组件页完善）的第一个子任务，分支 `refactoring/drawpad-ui`。

## Requirements

- 统一规则（R3、R4、R5、R8 共用）：提示浮窗仍画在宿主自己的表面上（真实主栏为主栏分层窗口，组件页为浮层纹理），与鼠标的相对距离和方位、浮窗大小、圆角全部按系统 DIP 缩放——真实主栏取目标显示器 DPI，组件页取设置窗口的 ImGui 缩放（同为系统 DPI）——不跟随主栏缩放或尺寸档位。

- R1 分割线：组件页固定预览区与下方组件库滚动区之间加一条分割线，与侧栏分割线同色（`ImFluentCol_DividerStrokeDefault`）、同粗细（1 DIP 按 DPI 换算为像素）。
  - 侧栏分割线见 `Setting.Design.h:332-336` `separator()`（1 DIP 高）与 `Setting.Shell.cpp:195-201`（经 `Pixels()` 绘制）。11-28 撤销掉的实现只画 1 物理像素，高 DPI 下只有侧栏的一半粗。
- R2 滚动区宽度：组件库区域的卡片宽度与其他设置页一致。
  - 现状：`Setting.cpp:4537-4552` 的 `##component-library` 内层 child 宽度取 `##setting-page-content` 的可用宽（`pageWidth`，上限 1040 DIP），而它的竖向滚动条占用内容宽度；其他页面的滚动条在外层 `##setting-content` 的右侧 gutter 里（`Setting.Controls.cpp:662-678`）。所以组件库比其他页面窄了一条滚动条宽。
- R3 提示浮窗尺寸：组件页内的悬停提示和拖动提示，字号、内边距、圆角、与指针的偏移都按设置窗口（ImGui）的 DPI 缩放，不随主栏/预览缩放。
  - 现状：`DrawContentHint`（`Bar.ContentInstance.cpp:349`）在组件页里以 `s.frame.scale` 绘制（悬停 `:1441`，拖动 `:1538`），小尺寸模式下会跟着主栏缩放变大。悬停提示按现有合同只在小尺寸出现（`rendering-and-ui.md` “悬停提示”）。
- R4 提示浮窗圆角：改为 4 DIP（WinUI `ControlCornerRadius`）；真实主栏悬停提示共用同一绘制函数，同步改为 4 DIP。
  - 现状：`DrawContentHint` 用 `BarCompactSizeMetrics.barCornerRadius` = 8 DIP（`Bar.Metrics.cppm:25`），真实主栏调用点在 `Bar.RenderLoop.cpp:9820`。
- R8 真实主栏小尺寸悬停提示：字号、内边距、圆角、与指针的偏移改为按系统 DPI（目标显示器有效 DPI / 96）缩放，不再跟随主栏缩放。
  - 现状：提示不是独立子窗口，而是画在主栏自己的分层窗口里（固定脏区键 `HoverHint`，包络并入窗口内容）。定位 `Bar.RenderLoop.cpp:7561` 与绘制 `:9820` 都用 `frameZoom`（主栏缩放，来自 `ResolveUiScaleBase`：按 DPI 或任务栏高度，小尺寸按 48/42.5 放大），所以小尺寸下偏大。渲染线程已有 `state.activeDisplayDpi`（`Bar.RenderLoop.cpp:666`、`:2308`）。
  - 小尺寸窗口为提示常驻预留的容量（`Bar.RenderLoop.cpp:11153-11156`，按 `BarHoverHintMaxTextWidthDip`/`MaxHeightDip` × `frameZoom`）须同步改用同一 DPI 倍率。
- R5 拖动提示位置：组件页拖动时（主栏按钮或组件库卡片），提示浮窗与指针的距离和方位与悬停提示相同（右上 12 DIP，`BarHoverHintCursorOffsetDip`，按 ImGui 缩放），与跟手按钮叠加、画在其上方，不为避让跟手按钮而外推；靠边时按 `ResolveBarHoverHintRect` 翻转或夹紧。
  - 现状：`Bar.ContentInstance.cpp:1530-1531` 用 `(按钮高/2 + ButtonGapDip)×1.05 + 12 DIP` 放在跟手按钮外侧，离指针太远。
- R6 跟手按钮外观：从主栏拖出选中按钮时保留选中外观（与主栏里看到的一致：半透明选中底色 + 强调色图标与文字）；未选中按钮和组件库卡片的外观不变。
  - 根因（读代码推断，实现时确认）：`UI3.Button.cpp:181-186` 选中态底色为 `SelectedFill`，不透明度 `SelectedFillOpacity(lightWeight)`；`Bar.ContentInstance.cpp:1509` 把 `button.button.pct` 强制设为 1，深色模式下变成不透明亮青，盖住同为强调色的图标和文字（用户截图：拖出选中的“选择”按钮整块亮青）。
- R7 不可放置提示：拖到预览内不能放置的位置时，提示统一为“此处不可放置”（`DragNotHere`）。包括：
  - 组件库卡片落在预览内不允许的位置（现为“松开以取消添加” `DragCancelAdd`）；
  - 区域锁定的主栏按钮落在别的区（现为“只能在所在区域内移动” `DragNotAllowed`）。
  - 指针在预览外或垃圾桶上时保持现有文案与危险描边规则。
  - 现状判定见 `Setting.ComponentEditor.h:124-152` `ResolveDrop`，文案映射见 `Setting.ComponentEditor.cpp:504-508`。

## Acceptance Criteria

- [ ] AC1（R1）组件页分割线与侧栏分割线在 100%/150%/200% 缩放下粗细、颜色一致，深浅色都正常。
- [ ] AC2（R2）组件库卡片区左右边界与其他设置页的卡片对齐；滚动条出现时卡片宽度不变，滚动条位置与其他页面一致。
- [ ] AC3（R3）大尺寸、小尺寸两档下，组件页悬停提示与拖动提示的字号和浮窗尺寸相同，并随设置窗口 DPI 变化。
- [ ] AC4（R4）组件页与真实主栏（小尺寸悬停）的提示浮窗圆角为 4 DIP。
- [ ] AC9（R8）真实主栏小尺寸悬停提示大小只随显示器 DPI 变化：切换“任务栏高度作为缩放基准”或大/小尺寸档位时提示大小不变；提示完整显示、不被窗口边界裁掉。
- [ ] AC5（R5）拖动时提示浮窗位于指针右上约 12 DIP 处，盖在跟手按钮上方；靠窗口右/上边缘时翻转或夹紧，不被裁掉。
- [ ] AC6（R6）浅色、深色模式下从主栏拖出选中按钮，跟手按钮与主栏中的选中外观一致，图标和文字可见；拖出未选中按钮、从组件库拖出卡片的外观与改动前相同。
- [ ] AC7（R7）组件库卡片或区域锁定按钮拖到预览内不能放置的位置时显示“此处不可放置”；移出预览或到垃圾桶时文案与改动前相同。
- [ ] AC8 `InkeysRepo.sln` `Debug|ARM64` 构建通过；组件编辑器与主栏相关离屏测试通过（见 `implement.md`）。

## Out of Scope

- 弹出面板按钮自定义顺序、多支画笔、颜色组件等新功能（父任务后续子任务）。
- 真实主栏的拖拽编辑触发方式；真实主栏悬停提示的显示时机、定位规则（只改缩放倍率与圆角）。
- 提示文案本身的改写与新增 i18n 键（复用现有 `DragNotHere`）。
