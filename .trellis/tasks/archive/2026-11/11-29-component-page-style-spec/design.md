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

## 7. 第二轮（R9–R16）

### 7.1 R9 / R11 颜色闪烁与按下闪黑（先定位再修）
- 在 `Bar.Host.Test.cpp` 的预览用例中加逐帧采样：首次 `Advance` 起采样选中按钮图标中心像素（R9）；按下后逐帧采样按钮中心像素并与真实主栏同一按钮的按压帧对比（R11）。
- 待验证的候选原因：克隆按钮的颜色/不透明度从原型旧值动画（首帧未直达）；按下触发的局部重画清掉了底板只画按钮（脏区内缺少主栏底板）；页面入场 tint 与按钮动画叠加。按采样结论选最小修复；离屏无法复现时，按惯例加诊断日志交给实机。

### 7.2 R10 跟手按钮底色
- `DrawGhost` 不再覆盖 `button.button.pct`，沿用 `RetargetButtonInteractionVisual(..., duration 0)` 的目标（未选中 0、选中 `SelectedFillOpacity`）；幽灵实例不携带悬停/按压态（`hoverStage` 置 None、`emph` 置 None）。

### 7.3 R12 抓起即移出列表
- `Project()` 跳过 `lifted` 位置的按钮及其伴随项（撤回的 Redo、定格的穿透），不再以 `hide` 保留；删除 Advance 中对 `lifted` 的锚定收拢与淡出代码（原 `:1276-1290`、`:1322-1337`）。装箱本来就不含抓起项，其余按钮靠 `UiSetLayoutPositionTarget` 自动补位。
- 放下（`Place`）、交换与取消（`CancelLift`）时，被抓起的条目换成新克隆实例（单例同步替换 `singletons[id]`），与从组件库添加一样在目标位置出现并播放加入动画；`styleDirty = true` 让新实例取当前沙盒样式。
- `PreviewTestAccess::IsCollapsedTo` 等依赖“隐藏收拢”的离屏断言改为验证“抓起后不在列表、其余按钮目标已补位”。

### 7.4 R13 / R14 / R15 组件库滚动区
- 库 child 左缘仍为页面内容左缘，右缘延伸到外层 `##setting-content` 窗口右缘，下缘延伸到其窗口底边；开 child 前 `PushClipRect` 到外层窗口外框（`OuterRectClipped`），`EndChild` 后恢复。
- child 开启后把 `WorkRect`/`ParentWorkRect`/`ContentRegionRect` 右边夹到页面内容宽（卡片宽不变）。
- 内容开头 `AdvanceGap(24)`（同 `PageContentStart`），结尾补外层底部 `WindowPadding.y` 的留白，两者都在滚动内容内。
- `EndChild` 后把页面 `DC.CursorMaxPos` 的 x 夹回 `WorkRect.Max.x`、y 夹回原先的库底边（外层 `InnerRect.Max.y − WindowPadding.y − Scroll.y`），外层仍不产生滚动范围。

### 7.5 R16 交换
- `Bar.LayoutModel.cppm` 新增 `Swap(model, a, b, catalog)`：`a != b`，且 `CanPlace(model, a, b)` 与 `CanPlace(model, b, a)` 都为 Allowed（单例冲突检查已排除来源位置）；交换两项，进入非组件段时 `Visible = true`（与 `Move` 一致）。
- `ResolveDrop` 增加 `over`（指针所在预览项的位置，来自已呈现命中 `Item`/`UserDivider`）与 `nearGaps`（该项所在段、按距离排序的全部插入缝）。顺序：垃圾桶/区外 → More 入口 → 命中区内插入缝 → 来源为预览项且 `over` 为另一项：`Swap` 合法则 `DropAction::Swap`，否则按原规则（`NotAllowed`/`Invalid` → 预览内“此处不可放置”）→ 来源为库项且 `over` 有效：`nearGaps` 中第一个 `CanPlace` 合法的缝 → `Insert`。
- `BarContentInstance` 新增 `NearestGaps(point, segment)` 与 `PlaceSwap(accepted, target, revision)`：交换 `entries` 两项，被抓起项换新克隆（7.3），另一项沿用原实例、靠布局动画移动。
- 设置宿主：`DropAction::Swap` 提示 `DragSwap`，松手 `Swap` → `ApplyBarLayout` → `PlaceSwap`；插入缝光标不显示。
- i18n：20 个 `Inkeys/src/i18n/*.jsonc` 的 `SettingsUI.Component` 下新增 `DragSwap`，重新生成 `IdtI18nKeys.g.h`（`i18n.ps1`，需 pwsh）。
- 测试：`drag_session_tests.cpp` 补交换合法/非法、库项落在按钮上就近插入；既有 `ResolveDrop` 调用补新参数。
