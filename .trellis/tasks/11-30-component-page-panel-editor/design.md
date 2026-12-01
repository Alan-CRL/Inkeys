# 技术设计：组件页属性面板编辑

路径相对 `Inkeys/Inkeys/`。背景见 prd.md。

## 1. 总体边界（More 面板模式）

每个属性面板拆成三层，真实主栏与预览共用前两层：

| 层 | 内容 | 真实主栏 | 预览 |
| --- | --- | --- | --- |
| 布局 | 纯函数：输入锚点矩形、主栏矩形、尺寸档、上下侧、反向、面板列表、沙盒/真实工具状态、zoom/DPI；输出各部件目标矩形与分割线 | 调用 | 调用 |
| 视觉 | 部件结构（Panel、shape/svg/word/png 引用或自有实例）+ 推进函数（按布局写目标、选中/禁用/悬停/按压视觉、开合与换序动画）+ 绘制函数（`UIRendering&` + device context） | 用现有全局部件（引用） | 自持部件实例 |
| 输入与动作 | 命中、按压、点击执行 | 现有路径不变（真实动作） | 沙盒：只改预览状态；拖动走组件页编辑 |

- 抽取以“行为不变”为第一约束：真实面板改为调用共享函数后，golden 35 场景逐字节、trace 16 场景、`--bar-eraser-offscreen-test`、`--ui3-geometry-attribute-test`、`--ui3-attribute-dirty-test` 必须与抽取前一致。
- 共享函数不得读写 `BarUISetClass` owner、全局 `state`、`barState`、配置或执行业务动作；所需输入全部显式传入。真实面板的 owner 适配（关闭面板写 `barState`、命中表发布、脏区、直拖锁存、工作区）留在真实面板一侧。
- 预览对 owner 依赖的替代：工作区 = 预览 `frame.bounds`，origin = 0，无直拖，面板居中策略按“居中底栏”（预览没有主按钮），尺寸档 = `published->sizeMode`，测字与字体使用预览自己的 `UIRendering`，面板列表 = `ReadPanelLayout()`。

## 2. 各面板

### 2.1 橡皮
- 布局已是纯函数（`ResolveEraserAttributeLayout`、`Bar.EraserAttributeMotion.cppm`）。导出 `InterpolateEraserOrder`、`OffsetEraserOrderLayout` 与 key→item 映射。
- 抽出视觉部件结构与 `Configure/AdvanceVisual/Draw` 共享函数（来源 `Initialize`、`Advance` 视觉段、`Draw`），真实 `BarEraserAttributePanel` 改为调用。灵敏度菜单同样共享。
- 遗留修复：①同侧拖动松手后动画期间保持重定基后的目标（或恢复实时摆放时从当前几何重新定目标），保证松手后连续零时间帧菜单与命中不动；②在业务派发边界把“换序开始”和“动作受理”串行化：受理时校验面板未处于换序运动且换序代次与按下时一致，否则不执行。

### 2.2 绘制
- 新建 `Bar.DrawAttribute.cppm/.cpp`（模块名按现有 Bar 模块命名）：
  - 纯布局：面板 370×185 位置（附着间距、居中/限位）、颜色 12 槽、笔型 5 槽、粗细 3/4 槽与小三角、粗细区/分割线/曲线区域、笔型扩展箭头与菜单位置；输入含 `Panels.Draw.*` 列表、当前笔型/笔族、上下侧、尺寸档。
  - 视觉部件结构：引用或持有 `DrawAttributeBar_*` 对应的 shape/svg/word/png 与按压/悬停/缩放值；推进与绘制从 `Bar.RenderLoop.cpp:3731-4800`（目标写入）与 `7715-8100`（绘制，含 `DrawFeedbackButton` 逻辑）搬出，曲线预览通过传入的 `BarPenPreviewRenderer`（预览持有自己的实例）。
- 真实主栏：RenderLoop 原位置改为构造“引用全局 map 的部件视图”并调用共享函数；交互（`Bar.Interaction.cpp`）不变，仍读部件矩形。

### 2.3 形状
- 抽出纯布局 `ResolveGeometryAttributeLayout`：面板矩形、页签槽、分类网格（`ResolveBarButtonListLayout(GeometryGrid)` 仍由调用方用按钮列表求出后传入或在函数内基于描述求出）、参数行、样式行、关闭按钮；输入含页序与页内列表、当前页、当前工具规格（参数行依赖）、尺寸档、上下侧、测字回调（由调用方提供 `UIRendering` 测字）。
- 抽出视觉推进与绘制共享函数；`UpdateCarousel` 唤醒、长按固定、关闭写 `barState`、友元读取布局留在真实面板一侧（预览侧不调用）。
- 预览持有自己的分类按钮克隆（图标 `ShapeToolIconResource`、标签 `ShapeCategoryLabel`）与沙盒形状工具状态。

## 3. 预览（`Bar.ContentInstance`）

- 状态：`openPanel ∈ {None, Draw, Geometry, Eraser}`、沙盒笔型/颜色/粗细选中、沙盒形状工具与当前页、沙盒橡皮档位/自动/手掌/灵敏度菜单开关；各面板的部件实例与动画值。
- `Activate`：工具未选中 → 选中（现状）；已选中 → 切换对应面板开合；打开时收起 More 与其他面板。面板内点击走沙盒处理（R3）。点面板外（预览内）收起；`ShouldDismissMoreOnPress` 同类逻辑扩展到面板。
- `Advance`：主栏推进后，按 `openPanel` 调用共享布局与视觉推进；锚点 = 预览中对应工具按钮的矩形。相机包络加入展开面板的目标外接矩形（含阴影与回弹峰值），沿现有 `EaseOutCubic` 过渡；面板在主栏上方或下方按预览可用空间选择（与真实主栏上下侧规则一致：默认按真实主栏当前的 primaryBar 侧）。
- `Draw`：按层级绘制（面板在主栏之上，与真实一致），调用共享绘制函数。
- 命中：新增 `PreviewHitKind::PanelItem`，携带 `PanelItemRef { PanelListId list; size_t index; }` 与矩形；面板底板为 `PanelSurface`（吞点击）；非排序控件（页签以外的形状参数行、粗细曲线区等）为 `PanelControl`（只给沙盒点击）。几何仍只在 `ConfirmFrame(id,true)` 后发布。
- 缝隙：`PanelGaps(point)` 按列表空间排列返回本列表的插入缝（颜色列优先两行网格、笔型单列、粗细单行、橡皮两组各自单行、形状网格按行、页签单行）。
- 抓起/放下：`LiftPanelItem(ref, revision)`、`PlacePanelItem(...)`、`CancelLift()` 复用面板自己的换序动画（与真实面板实时换序同一插值）。

## 4. 设置宿主（`Setting.ComponentEditor`）

- `PreviewPressInput` 泛化：按下记录的身份从 `Position` 扩展为 `variant<Position, PanelItemRef>`（比较、抓起、点击判定按身份类型分派）；阈值、长按、取消规则不变。
- 新纯函数 `ResolvePanelDrop(values, source, target)`：同列表缝隙 → `Insert`（`Move`），压在同列表条目上 → `Swap`（在 `PanelLayoutModel` 增加 `Swap`），其他 → `NotAllowed`（显示 `DragNotHere`，垃圾桶/预览外同样回位）。垃圾桶在面板拖动时不显示危险态（面板项不可删除）。
- 提交：`ApplyPanelLayout(snapshotAtPress, next)`，`Applied` → `queueWrite()` + 预览放下动画；`Stale/Unchanged` → 回位。每帧比较 `ReadPanelLayout()` 与上次发布，变化即取消拖动并刷新预览。
- 幽灵：`DrawGhost` 扩展面板项来源，用对应部件的当前视觉绘制（色块、笔型行、粗细按钮、橡皮圆/动作按钮、形状按钮/页签），叠加跟随提示。

## 5. 测试

- 抽取回归：golden 35 逐字节、trace 16、三个面板离屏测试、属性脏区测试。
- 新增 `preview.match.panel.*`：预览面板与真实第二宿主在同等状态（尺寸档、上下侧、深浅色、默认与非默认列表）下像素一致。
- 预览交互：二次点击展开/收起、互斥、面板外收起、沙盒点击不改全局状态、笔型切换粗细列表。
- 拖放：每类列表插入与互换、跨列表/面板外/垃圾桶回位、固定分割线不可抓起、小尺寸隐藏清空保位、外部变化取消。
- headless：`ResolvePanelDrop`、`PanelLayoutModel::Swap`。
- 橡皮遗留两项回归。

## 6. spec

- `settings-component-editor.md`：预览面板展开、沙盒交互、命中种类、相机预留、面板拖放表、提交与同步。
- `eraser-attributes.md`、`shapes.md`、`rendering-and-ui.md`（绘制面板段）：共享函数边界与遗留修复。
- `ui3-layers.md`：新增模块登记。

## 7. 回滚

按 implement.md 阶段提交；每阶段独立可回退。抽取阶段若 golden/trace 有任何差异，先定位差异再继续，不以更新基线代替。
