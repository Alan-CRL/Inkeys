# 形状颜色同步 · 技术设计

路径基准 `Inkeys/Inkeys/`。事实出处见 `research/current-state.md`。

## 1. 面板颜色块（R1–R3、R7、R8）

### 控件与布局

- 在 `Bar.GeometryAttribute.cpp` 的底部属性行最前面插入两项：一个颜色块，一条分隔线。新的行序为：颜色块 | 线框、填充 | 线型×4 | 粗细×3。开放图形和纯填充模式按现有规则隐藏样式或线型按钮，颜色块与它后面的分隔线始终保留（R7）。
- 颜色块占一个 1×1 按钮位（32.5 DIP），内画圆角色块。色块尺寸与圆角对齐浮条（`ShapeEditor.cpp:2208-2216`，20×20、r=4），颜色取 `GetPenColor(snapshot)`，即形状模式下的 `Brush1.color`。
- 需要同步改的硬编码：
  - `Bar.Main.cppm:456-465` 的控件下标和 `GeometryControlCount`，数量 70 → 72，测试 `Bar.GeometryAttribute.Test.cpp:353` 同步改。
  - `Bar.Main.cppm:582-583` 的属性位数组 11 → 12、分隔线数组 2 → 3。
  - 分隔线位置 `index==0?2:7`（`GeometryAttribute.cpp:1130`）改为按新行序计算。
- 面板宽度：属性行约增加 32.5 + 5 + 分隔线宽，仍小于 445 的类别网格宽，面板不变宽（R1）。
- 悬停提示：沿用已预留的“颜色块不提示”过滤（1684-1692），确认新控件命中该过滤。
- 组件页预览：`editorPreview` 已隐藏整条属性行（418-421），颜色块自动不出现（R8）。实现时确认它没有绕过这个条件单独绘制。

### 调色层与取色

- 点颜色块，在颜色块上方弹出调色层：11 个预设色加“自定义”，外观和选中态与浮条调色层一致（`ShapeEditor.cpp:2479-2484、1590-1593`）。优先抽出浮条调色层的布局与绘制参数共用；如果两边绘制路径差异太大，就在主栏侧按同样的常量重写，不改动浮条。
- 预设色：调用 `SetInteractionPenColor(barUISet, color, true)`（`Bar.Interaction.cpp:2133`）。它已支持形状模式，写入当前环境记忆槽的 `Brush1.color`，并请求保存（R3）。
- 自定义：复用主栏已有的 UI3 `ColorPicker` 组件和指针协程（`Bar.Interaction.cpp:5563-5600`，preview/commit 已经写笔色）。现在它的开关挂在 `barState.drawAttributeBar.colorPickerOpen` 上，需要扩展为“绘制面板或形状面板来源”，定位锚点按来源取。
- 关闭规则：再点颜色块、点调色层外、关闭形状面板、开始绘制时都收起，跟随面板现有的收起路径（`CollapseAuxiliaryPanels` 等）。
- 不改浮条正在编辑的形状，不发 ShapeUiAction（R3）。

## 2. 浮条语义（R4）

保持现状：只改当前形状，两色一起写，不写笔色。仅在第 3 节集中做两色一致的保证。

## 3. 填充色跟随线框色（R5、R6）

- 集中点：Draw3 处理浮条 `ShapeUiActionKind::SetStyle` 的入口（`Drawing/Draw3/Draw3.ShapeRuntimeActions.inl` 中 SetStyle 分支，调查定位约 :684），在交给 `RestyleShape` 之前令 `fillRgb = strokeRgb`、`fillOpacity = strokeOpacity`。所有编辑来源（切换、线型、粗细、辅助线、颜色）都经过这里，不必逐个改 emit 点。
- 识别/纠正：`Draw3.ShapeRecognition.cpp:417/617/644` 三处在写 `strokeRgb/strokeOpacity` 的同一行补写 `fillRgb/fillOpacity`。
- 导入：不改（Out of Scope）。
- 诊断（R6）：同一 SetStyle 入口用现有 Log 通道（`Module::...` 形状相关模块，沿用 `shapes.md`/`errors-logging-and-resources.md` 的约定）写一行：对象 id 摘要、修改前后的 stroke/fill 开关、strokeRgb/fillRgb、透明度。禁止控制台和 stdout。

## 4. 兼容与风险

- UInk 存储格式不变：两个颜色字段照旧写入，只是值相同。
- 主栏控件数量变化会牵动布局与命中测试、`Bar.GeometryAttribute.Test.cpp`、可能的金样（`Bar.Golden.Test.cpp`）。按“只修行为缺陷、同步改受影响断言”处理，不为覆盖新增用例。
- 风险：调色层浮在面板上方可能越出主栏窗口或面板包络。需检查主栏窗口尺寸、包络计算（`Bar.PanelLayoutModel.cppm`），必要时把调色层计入面板包络。
- 回滚：三处改动彼此独立（面板 UI、Draw3 SetStyle 归一、识别补字段），可以分别回退。
