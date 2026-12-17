# 现状调查（2026-12-15，只读）

路径基准 `Inkeys/Inkeys/UI/`，行号对应 `refactoring/draw2` 的 c9681f4d。

## 1. 页面布局（R1）

- 组件页在 `Setting/Setting.cpp:5143-5400`。顺序：`PageHeader` → `ComponentEditor::ClaimOverlayHover()`（5150）→ `PushClipRect` 放宽到正文窗口外框（5158-5160）→ `##component-library` 滚动子窗口（5171）→ 列表内容 → 底部留白 `Dummy(WindowPadding.y)`（5386）→ `EndChild`/`PopClipRect` → `ComponentEditor::Draw(..., componentPreviewBottom)`（5391）→ 页面 `CursorMaxPos.y` 夹到 `componentPageBottom`（5397）。
- 列表高 = 主栏本体顶 − `RowGap` − 列表顶（5167-5169）。本体顶 = `BlockBottom(InnerRect.Max.y)` − `ReservedHeight()`，两者取上一帧预览几何（`Setting.ComponentEditor.cpp:389-404`）。宽度已经伸到正文窗口右缘（5170-5179）。
- `ClaimOverlayHover`（`Setting.ComponentEditor.cpp:405-423`）只在属性面板或 More 展开时生效：指针下的上一帧呈现命中非空，就把 `HoveredWindow` 改回页面窗口，列表控件不再悬停与受理按下。
- 预览的悬停与按下以页面窗口悬停为前提（`Draw` 内 `windowHovered`，cpp:511-516）。预览层子窗口 `##component-preview-layer` 带 `NoInputs`（cpp:628-630），本身不取悬停。
- `HitGeometry`（`Bar/Bar.ContentInstance.cpp:3289-3313`）只返回按钮、交界、More、面板等条目；主栏本体的空白内边距返回 `Empty`。要让整块本体挡住列表，需要另外判断本体矩形（`Geometry().body`）。
- 滚轮：ImGui 在 `NewFrame` 按当时的悬停窗口分派，早于 `ClaimOverlayHover` 的改写；预览层 `NoInputs`，所以指针在主栏上方时滚轮落到列表。触摸拖动滚动在帧末判定（`Setting.Scroll.cpp:470-485`），活动项为预览捕获时不抢。

## 2. 点击闪烁（R2）

- 用户描述：点击预览主栏时，消失一帧的是整个页面或组件列表。
- 静态读码未锁定原因。排查过、但没有证据成立的方向：
  - `Draw` 的提前返回（布局未发布、设备失败、宽度 < 1、`Present` 失败，cpp:436-453、600-614）只会让预览消失，不会让列表消失。
  - 列表高度取上一帧预览几何（`ReservedHeight`/`BlockBottom`）。若某帧几何异常，列表可能塌成 1 像素高（5169、5172 的 `max(1, …)`），与“列表消失”吻合，但还没找到点击时让几何异常的路径。
  - 设置帧的重复帧跳过（`Setting.cpp:6056-6070`）在有输入的帧强制提交（2938）；开屏缓存（`BeginHomeEntryFrame`、`CancelHomeEntryOnInput`，`Setting.Pages.cpp:317、497`）只在开屏动画期间生效。
  - 页面区块动画：输入时 `BeginPageMotion` 把进度直接设为结束（`Setting.Controls.cpp:941`），不会回到 0。
- 结论：需要运行期诊断（见 design §2）。

### 2.1 诊断结论（2026-12-15 开窗实测）

- 方法：在设置帧（`Setting.cpp`）、组件页分支与 `ComponentEditor::Draw` 加临时日志（只写日志通道），开窗后用脚本点击预览工具按钮、主栏交界、列表卡片、页面标题各数次；测完已用 `git restore` 移除诊断。
- 现象：只有会改变预览状态的点击（选中工具）在松手后的下一帧出现异常，交界、卡片、标题点击都没有。以“橡皮”点击为例：松手帧 f=4027 结束时 `ReservedHeight()` 从 144 变成 804；下一帧 f=4028 列表高度从 605 缩到 315（顶点数 3176→2420），`BlockBottom()` 从 879 变成 1249，预览块被放到窗口外（origin.y 632→1002，纹理重建为 830×1344）；f=4029 恢复。用户看到的就是列表与预览同时闪一帧。
- 根因：页面在预览推进之前就用 `ReservedHeight()`/`BlockBottom()` 排布列表与预览块，两者读的是实例的呈现命中几何 `Geometry().body`。松手时 `Activate` 改变状态并调用 `State::Invalidate()`（`Bar/Bar.ContentInstance.cpp:2481-2486`），把 `presented` 清空（本体矩形变成 0），直到下一帧预览确认新像素才恢复。于是下一帧的页面排布拿到全零本体：保留高度等于整个预览块高、块底按“下方预留”算到窗外。
- 修复：组件页编辑器缓存最近一次已确认帧的主栏本体（`Present` 成功、几何 `frameId` 非零时更新），`ReservedHeight()`/`BlockBottom()` 改读缓存；命中作废的语义不变。复测：12 次工具、面板开合与 More 点击，日志中没有任何异常帧。

## 3. 颜色排列（R3）

- 槽位：`ResolveDrawAttributeLayout`（`Bar/Bar.DrawAttribute.cpp:135-141`）按列优先摆放，`x = 5 + 35 × (slot / 2)`，`slot % 2` 决定上下行。
- 默认顺序 `DefaultList(DrawColors)` = Color1…Color11、Custom（`Bar/Bar.PanelLayoutModel.cppm:49-51`）。列优先下的默认外观：上排 Color1、3、5、7、9、11（白、橙、黄、青、浅绿、洋红），下排 Color2、4、6、8、10、Custom（黑、深蓝、红、蓝、深绿、自定义）。色值见 `Bar/Bar.Theme.cppm:42-52`。
- 颜色身份依赖默认列表下标：`ResolveDrawAttributeLayout` 用 `DefaultList(DrawColors)[i]` 对应 `colorSlots[i]` 与 `ColorSelect(i+1)`（DrawAttribute.cpp:109、139）；预览 `PreviewDrawPanel::ItemAt` 用默认列表下标换色块形状（ContentInstance.cpp:737-741）。改默认顺序必须先把身份与默认顺序拆开。
- 插入线：颜色用列优先专用的 `BuildPanelPairGaps`（ContentInstance.cpp:526-552，只有颜色使用）；行优先多行网格的 `BuildPanelGridGaps`（554-578）已有，形状分类在用。
- 配置：`UI.Bar.Panels.Draw.Colors`（`Other/Other.Config.cppm:569`），读写在 `Other/Other.Config.cpp:1379、1403`；校验 `Normalize`（PanelLayoutModel.cppm:76-91）只认排列是否完整，不区分新旧排布。
- 规范记录：`rendering-and-ui.md:1691`（颜色槽列优先公式）、`settings-component-editor.md:78-79`（列优先插入线）。

## 4. 末端空位（R4）

- 抓起项被移到本列表末尾隐藏，其余项收拢（绘制面板 ContentInstance.cpp:1164-1171，形状面板 1675-1682）。
- 单行/单列插入线 `BuildPanelLineGaps`（ContentInstance.cpp:501-525）的候选带两端只外扩半格（`half`，514-516），末端空位只有靠近上一项的一半在候选带内。调用方：绘制面板的笔型（单列）与粗细档（单行）（979），形状页签（1655）。

## 5. 预览笔型展开入口（R5）

- 预览：`extensionVisible = open && !laser && PenModeSupportsAnnotationLine(pen)`（ContentInstance.cpp:1097），连带 `menuOpen` 与 `DeriveDrawAttributeExtension(..., extensionVisible, ...)`（1281）。
- 共享目标写入 `SubmitDrawAttributeTargets`：`buttonShowsExtension` 决定笔型文字宽度（DrawAttribute.cpp:999-1018），`extensionVisible` 决定三个笔族的扩展进度目标（1038-1055）。两者都只看笔型能力，预览无从关闭。`DrawAttributeTargets`（`Bar/Bar.DrawAttribute.cppm:81-91`）没有对应开关；其中 `fold` 只在 1038 使用。
- 绘制：扩展箭头与分割线按 `extensionProgress[slot]` 逐笔族画在该笔型形状的位置（DrawAttribute.cpp:1872-1936）。抓起笔型时，扩展视觉按笔型槽位画出，形成“留在原位”的残影。
- 测试：`preview.match.panel.draw.*`（`Bar/Bar.Host.Test.cpp:1173-1336`）逐像素对照预览与实栏，软笔、硬笔用例的实栏带扩展入口；`draw-panel-has-no-controls`（1490-1496）已断言预览没有扩展命中。

## 6. 形状面板放下（R6）

- 放下与取消都走 `RestoreLift`：`joining = lifted`，`returnOpacity` 从 0 淡到 1（ContentInstance.cpp:1768-1775）。
- 下一帧 `Advance` 先调用共享 `AdvanceVisuals`，再处理 `joining`：把 `buttons_[joining]->button` 的 x/y/w/h 直接设为目标（1717-1724）。
- 但按钮几何每帧由位置值重写：分类按钮的位置值是 `categoryX_/categoryY_`，布局变化时 `SetTar` 到新槽并推进（`Bar/Bar.GeometryAttribute.cpp:949-963`）；之后 `Place(b.button, next.items[i])` 用 `SetDirect` 覆盖按钮几何（106-111、1174-1175）。`joining` 改的按钮几何在下一帧即被覆盖，放下项仍从末尾隐藏槽动画到新槽。
- 页签的位置值是 `categoryTabSlots_[tab]`（GeometryAttribute.cpp:965-977），同样问题。页签条目号为 `SegmentBegin + tab`（`GeometryItemForKey`，630-642）。
- 现有的“新分类直接落在目标”规则：`categoryChanged` 时位置值 `SetDirect`（956）。
- 规范 `settings-component-editor.md` §3.1（2026-12-01 条）已约定“形状面板把按钮几何直接设到新目标并淡入”，现实现与规范不符。
- 绘制面板的 `joining`（ContentInstance.cpp:1189-1205）在目标写入之后、推进之前直接设置形状 x/y/w/h，形状几何就是位置来源，行为正确。
