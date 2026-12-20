# 技术设计：组件库分尺寸预设与属性面板列表

路径相对 `Inkeys/Inkeys/`。现状见 prd.md「Background」。

## 1. 边界

- 封装层 = 配置 schema 与编解码、规范化/默认、布局模型（纯函数）、已提交快照的读写接口、真实主栏与三个面板按快照布局。
- 不改设置组件页的 UI（不加尺寸切换或面板编辑入口）。设置页继续通过 `ReadBarLayout / ApplyBarLayout` 编辑**当前尺寸**的布局，接口签名不变。
- 不改颜色值、粗细数值、形状目录内容、按钮行为与动画参数。

## 2. 配置合同

### 2.1 主栏

| JSON 路径 | 含义 | 变化 |
| --- | --- | --- |
| `UI.Bar.FixedButtonsA1` / `FixedButtonsA2` | **大尺寸** A1/A2 | 语义收窄为大尺寸，格式、校验不变，无迁移 |
| `UI.Bar.CompactFixedButtonsA1` / `CompactFixedButtonsA2` | **小尺寸** A1/A2 | 新增，元素形态同 A1 |
| `UI.Bar.ExtensionButtons` | B1 / More | 两种尺寸共用，不变 |

- 新增官方 ID `BarButtonId::Redo = "Inkeys.Bar.Redo"`，**只在小尺寸 A1** 中是必需的持久化实体（`TwoTwo` 注册尺寸，运行时小尺寸仍投影为 `oneOne`）。大尺寸 A1 不接受 Redo：出现即按现有严校验整区回默认。
- 小尺寸 A1 必需集合 = 大尺寸 A1 必需集合 + Redo；A2 必需集合两种尺寸相同。用户分割线规则两种尺寸相同。
- 小尺寸默认：A1 = Select, Draw, Geometry, Eraser, Recall, Redo, Clean（与当前小尺寸实际显示一致）；A2 = Whiteboard, Freeze, EndShow。
- **首次升级**：两个 Compact 字段都缺失时，在布局初始化中由已规范化的大尺寸 A1/A2 派生：A1 在 Recall 之后插入 Redo，A2 原样复制。随启动期那一次保存写出（沿用现有“初始化共用一次整组替换和一次启动保存”）。只缺其一时缺的那个用小尺寸默认。
- 小尺寸 A 区不合法时只重置小尺寸该区，不影响大尺寸，反之亦然。

### 2.2 面板列表

新增 `UI.Bar.Panels` 组，全部为 `ConfigSequence<std::string>`（复用已有 `JsonValueCodec<std::string>` 与序列适配器），两种尺寸共用：

| JSON 路径 | 必需集合与默认顺序 |
| --- | --- |
| `Panels.Draw.Colors` | `Color1`…`Color11`, `Custom`（12 项；第 k 项占当前第 k 个色块槽，见 §4.1） |
| `Panels.Draw.PenTypes` | `Brush`, `Laser`, `Highlighter`, `HardPen`, `SoftPen` |
| `Panels.Draw.ThicknessBrush` | `Fine`, `Medium`, `Coarse`, `Adjust`（软笔与硬笔共用） |
| `Panels.Draw.ThicknessHighlighter` | `Fine`, `Medium`, `Coarse`, `Adjust` |
| `Panels.Draw.ThicknessLaser` | `Fine`, `Medium`, `Coarse`（激光笔无小三角） |
| `Panels.Geometry.Pages` | `Regular`, `Solid`, `CoordinateFunction` |
| `Panels.Geometry.Regular` / `Solid` / `CoordinateFunction` | 各页 `ShapeCategoryCatalog()` 条目的 `key`，按当前目录顺序 |
| `Panels.Eraser.Sizes` | `Small`, `Medium`, `Large` |
| `Panels.Eraser.Actions` | `Clear`, `Divider`, `Automatic`, `Palm` |

- 规范化：每个列表必须恰为其必需集合的一个排列（无缺项、重复、未知）；否则**仅该列表**回默认并在启动保存时写回。版本新增必需项时同样整表回默认（与 A 区“新增 required 整区重置”一致，不猜测插入点）。
- 形状 key 只能出现在所属页的列表中；放到别页视为未知项 → 该页回默认。
- 形状 key 不是合法的扩展点分 ID，主栏 `FromConfig`/`CanPlace` 天然拒收；在面板模型中另以 `CanPlaceOnMainBar(PanelListId) == false` 明确记录该约束，供后续设置页拖放使用。

## 3. 模型与快照

### 3.1 主栏

- `BarLayoutConfigValues` 扩为 `{ a1, a2, compactA1, compactA2, extension }`；`Config::GetBarLayout / ReplaceBarLayout` 整组读写五个字段。
- `Bar.LayoutModel`：`FromConfig(values, catalog, BarSizeMode)` 产出该尺寸的 `BarLayoutModel`（A1/A2 取对应尺寸，B1/More 共用）；`ToConfig(model, size, base)` 只覆盖该尺寸的 A1/A2 与共用的 extension，保留另一尺寸。`Reset(size)` 重置该尺寸的 A1/A2 与共用 B 区（“恢复默认布局”在当前尺寸执行；另一尺寸的 A 区不动）。
- catalog 中 Redo 的描述符：`zone = A1, entity = true, allowMultiple = false`，并带“仅小尺寸”标记；`normalizeFixed` 按尺寸选择必需集合。
- `BarButtonSetClass`：已提交快照保存完整 `BarLayoutConfigValues`；`ReadBarLayout()` 返回**当前 `SizeMode`** 的模型；`ApplyBarLayout(expected, next)` 以当前尺寸写回。`expected` 比较也按当前尺寸模型，尺寸切换后设置页的旧 revision 自然变成 `Stale`。
- 尺寸切换（`SizeMode` 变化）沿现有布局重载路径：命中暂停 → 布局代次 +1 → `Load()`。设置预览每帧 `ReadBarLayout()` 发现变化即取消拖动并 `SetLayout`（现有逻辑）。

### 3.2 Redo 的运行时

- 大尺寸：保持现状，Redo 为 Recall 伴随项（`Bar.Button.cpp:1390-1402`），撤回弹窗与叠放逻辑不变。
- 小尺寸：Redo 由布局条目实例化（单例，复用注册的 Redo 按钮实例），不再注入伴随项；删除 `ResolveBarButtonListLayout` 中的小尺寸 `Redo, Recall` 交换（`Bar.Button.cpp:1886-1897`）与预览中把两者视为一个编辑槽的处理（`Bar.ContentInstance.cpp:1075-1082`），Redo 在预览中成为独立固定项（可在 A1 内拖动排序）。
- `ResolveRecallChrome(compactSize)` 的显隐语义不变（两者常显、无弹窗、精简选择态同时隐藏）。
- 小尺寸启动预览宽度缓存（8 槽）不变。

### 3.3 面板

- 新模块 `Inkeys.UI.Bar.PanelLayoutModel`（纯函数，可进 headless 测试）：`enum class PanelListId`、`DefaultList(id)`、`Normalize(id, values) -> { list, changed }`、`Move(list, from, to)`（唯一的编辑操作：调整顺序）、`CanPlaceOnMainBar(id)`。
- `PanelLayoutValues` 聚合 11 个列表；`Config::GetPanelLayout / ReplacePanelLayout` 整组读写。启动初始化与主栏布局初始化同批规范化、同一次启动保存。
- `BarButtonSetClass::ReadPanelLayout()` 返回已提交快照（渲染线程只读、不取写锁）；`ApplyPanelLayout(expected, next) -> Applied/Unchanged/Stale` 不写盘，调用方 `QueueConfigWrite()`（与 `ApplyBarLayout` 同一约束）。变化后置面板重排请求，面板在下次打开或当前帧重新求布局（面板打开时直接按新顺序动画到新位置，不重建实例）。

## 4. 面板布局改造

### 4.1 绘制属性（`Bar.RenderLoop.cpp:3770-4791`）

- 只把“哪个按钮放在哪个槽”改为查表，槽坐标保持现值：
  - 颜色：12 个槽按当前顺序编号 k = 0..11（列 k/2，行 k%2，x = 5 + 35·col，行 y 按 primaryBar 取 5/40 或 115/150）。`Colors[k]` 决定该槽放哪个色块；色块颜色、选中判断仍按 ID。
  - 笔型：槽 i 的 y = 5 + 35·i；`PenTypes[i]` 决定该槽的笔型按钮。扩展箭头跟随被选中的笔型按钮。
  - 粗细：非激光按当前笔族取 `ThicknessBrush` 或 `ThicknessHighlighter`，4 个槽 x = 110, 145, 180, 215；激光取 `ThicknessLaser`，3 个槽 x = 145, 180, 215（即现行右移 35 的位置）。`Adjust` 落在哪个槽，小三角就画在哪里；档位按钮的数值和选中仍按 Fine/Medium/Coarse 语义取 `PresetDip`。
- 命中与悬停读取布局写入的按钮矩形（实施第一步核实 `Bar.Interaction.cpp` 是否另有字面坐标，若有则改为同一查表）。

### 4.2 形状属性（`Bar.GeometryAttribute.cpp`）

- `categoryList_` 按 `Pages` 顺序、再按各页列表顺序重排（实例不重建，只调整顺序与 `hide`）；页签分段按钮按 `Pages` 顺序排列，点击仍按页的语义值（`ShapeToolbarCategory`）请求，不按下标。
- 打开面板时仍跳到当前工具所在页；网格装箱、常规页末三个占位禁用等行为不变，只是按列表顺序。

### 4.3 橡皮属性（`Bar.EraserAttributeLayout.cppm`）

- `ResolveEraserAttributeLayout` 增加输入 `sizes[3]`、`actions[4]`：
  - 左组：三档预览按 `Sizes` 顺序；随后固定分割线。
  - 右组：按 `Actions` 顺序排列；`Divider` 项产生灵活分割线（与现有分割线同尺寸、同 2 DIP 间隙）；`Automatic` 与其扩展箭头作为一个整体。
  - 大尺寸：整个面板平移，使 `Clear` 的中心对齐主栏橡皮按钮中心（不论它在右组第几位）。
  - 小尺寸：`Clear` 不显示；灵活分割线若因此落在右组首尾或紧邻固定分割线则不绘制（默认顺序正好得到当前的单分割线外观）；面板仍对橡皮按钮居中。
  - `reversed`（2026-11-30 定）：以固定与灵活分割线把整条序列切成若干段，段的顺序反转、段内顺序不变；默认顺序下与现状一致（自动、手掌 | 清空 | 三档预览）。
  - 大尺寸清空对齐优先于主按钮外侧限位（第一轮审查 F1），面板仍受工作区裁剪；该对齐仅对完全展开的布局成立。
  - 面板打开时换序：现有控件从当前位置动画到新位置，运动期间不响应条目点击（G1）。

## 5. 兼容与回滚

- 旧配置：大尺寸布局与面板外观在默认顺序下与现状一致；首次启动写入 Compact 字段与 `Panels` 组。
- 降级到旧版本：旧版本忽略新字段，大尺寸布局不受影响；小尺寸回到旧行为。
- 回滚点按 implement.md 分阶段，各阶段独立可回退；最大风险是绘制面板内联布局（§4.1）与小尺寸 Redo 实体化（§3.2）。

## 6. 权衡

- 面板列表不分尺寸、B 区不分尺寸：用户决定，配置量小；代价是小尺寸无法有独立的 B 区组件集合。
- 只做排序：列表必须是必需集合的排列，规范化可以用最严格的“整表回默认”，实现与测试都简单；以后开放增删时再放宽。
- 绘制面板只做“槽位查表”而不重写成通用列表布局：差异最小，默认顺序下保证像素不变。
