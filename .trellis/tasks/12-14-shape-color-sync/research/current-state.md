# 形状颜色两项：现状调查（2026-12-14，只读）

路径基准 `Inkeys/Inkeys/`（`IdtState.cpp` 在 `Inkeys/` 下）。标注【已确认】的条目由主 Agent 抽查过关键行。

## 问题 1：形状属性面板加颜色块

### 面板现状

- 自上而下：类别页签 + 关闭（`UI/Bar/Bar.GeometryAttribute.cpp:533-541`）→ 类别网格（513-532）→ 可选参数行（圆的绘制方式、边数、约束、辅助线，546-568）→ 底部属性行 `attributeTop = panel.bottom - g - buttonSide`（569、577-584）。
- 属性行成员：线框、填充、分隔线、实线/虚线/点线/点划线、分隔线、粗细 3 档（73-74），SingleRow 靠左排列。左下角现为“线框”；开放图形（直线/箭头）无样式按钮，左下角是“实线”（420）；纯填充模式只剩线框与填充（421、940-941）。
- 尺寸常量：间距 5、1×1 边长 32.5、2×2 边长 70（`UI/UI3/UI3.Metrics.cppm:11-13`）。面板宽取最大值（458）；类别网格两档都 445 宽（`Bar.Button.cpp:1996-1998`），属性行约 354.5 → 右侧约空 100 DIP，加一个颜色块不撑宽面板。
- 加控件牵动的硬编码：控件下标与 `GeometryControlCount`（`Bar.Main.cppm:456-465`，测试断言等于 70，`Bar.GeometryAttribute.Test.cpp:353`）；两个数组固定 11 个属性位、2 个分隔线（`Bar.Main.cppm:582-583`）；分隔线位置写死 `index==0?2:7`（GeometryAttribute.cpp:1130）。
- 大/小尺寸差异：小尺寸类别 1×1、每行 12 个（`Bar.Button.cpp:1955-1960、1993-1999`）；小尺寸只显示图标（GeometryAttribute.cpp:1063-1066、1087）；与主栏间隙 10/5（449）。属性行不随尺寸变化（279、942）。
- 粗细 3 档已与软笔共用（692-693、1541）。悬停提示已预留“颜色块不提示”过滤（1684-1692）。

### 浮条颜色块

- 浮条第一个控件 `Color=1`（`UI/Bar/Bar.ShapeEditor.cpp:93、101`），始终显示（1248）。绘制 20×20 DIP、圆角 4（2208-2216）。
- 点击弹出 215×75 调色层：11 个预设色 + 自定义入口（2479-2484、1590-1593）；“自定义”再弹 300×209 取色器（2486、1588），UI3 `ColorPicker`，浮条自持一个实例（604）。
- 【已确认】写入：点预设色（2535）与取色器提交（2906-2911）都同时写 `strokeRgb` 与 `fillRgb`，发 `SetStyle`；Draw3 `RestyleShape` 整体替换样式（`Drawing/Draw3/ShapeInteraction.h:71-72`、`shape_interaction.inl:478-482`）。
- 【已确认】**浮条只改当前形状，不写笔色**：全仓库未见其调用 `SetPenColor`；规范 `shapes.md:56` 明写“只改当前对象”。“看起来同步”只因新形状创建时取当前笔色（`IdtState.cpp:2895-2906`）。
- 取色器提交用按下时捕获的 `pickerBaseStyle`（ShapeEditor.cpp:2905），取色期间若改了线框/填充，提交会把样式回退到按下时（潜在小问题，非本次需求）。

### 统一笔色

- 软笔、硬笔、普通笔共用 `Pen.Brush1.color`（`PenToolState.hpp:20-26`、`IdtState.cpp:2268-2285`）；形状模式写颜色也写 `Brush1.color`（2282-2285）；【已确认】形状模式取色 `GetPenColor` 返回 `Brush1.color`（`IdtState.cpp:2346-2348`）。该颜色按桌面/浅色白板/深色白板分开记忆（`IdtState.cpp:55-62、69、85`）。

### 可复用

- 绘制属性面板色块是旧 shapeMap 写法（`Bar.DrawAttribute.cpp:202-360`），点击在 `Bar.Interaction.cpp:8347-8382`，取色器协程 5565-5596；无现成可搬的色块控件。绘制属性面板只在笔模式可开（`Bar.Button.cpp:359-386`），一开形状面板就关（GeometryAttribute.cpp:613-615），无法借用其弹出层。
- 可直接复用：UI3 `ColorPicker`；`SetInteractionPenColor`（`Bar.Interaction.cpp:2133-2139`，已支持形状模式）。

### 组件页预览

- 预览 `editorPreview=true`（`Bar.ContentInstance.cpp:1568`）：不显示参数行，样式/线型/粗细全部隐藏（GeometryAttribute.cpp:418-421）→ 整条底部属性行消失，高度变小（462），网格下分隔线不画（544）。用户说的“那一排”即底部属性行，靠标志位去除 → 新颜色块放进这一行、随同样显隐条件，组件页自然不出现。

## 问题 2：线框切填充时颜色不一致

- 【已确认】形状线框色与填充色是两个独立字段，透明度也分开；填充色默认 0（黑）（`shape_core.h:79-92`）。UInk 1.1 分开存 `strokeColor`/`fillColor`（`shape_uink_v11.inl:133-141`）。64 字节 GPU 图元不含颜色；渲染按“是否填充”选色（`Drawing/Draw3/Draw3.RendererShapes.cpp:301`，合批比较 446-448）。
- 【已确认】形状工具创建：两色都等于当时笔色、透明度相同（`IdtState.cpp:2895-2906` `GetShapeStyle`）。
- 【已确认】点“填充”：复制快照里的对象样式，只改 `stroke/fill` 开关（`Bar.ShapeEditor.cpp:2495-2503`）→ 填充色取形状自存的 `fillRgb`，不读当前笔色。
- 排除项：旧画面状态覆盖（操作身份带修订号，旧操作被丢弃：`ShapeInteraction.h:12-19`、`ShapeRuntime.inl:163`、`ShapeRuntimeActions.inl:656`）；透明度不同（形状模式透明度恒 1，`IdtState.cpp:2352-2363`）。
- 已知能产生“填充色 ≠ 线框色”的数据来源：手绘识别形状只写线框色、填充色留默认黑（调查 agent 报告 `CV/ShapeRecognition.cpp` 若干处，行号未复核）；导入的标准 UInk 形状若原无填充，填充色为 0（`shape_uink_v11.inl:532-536`）。但浮条目前只对形状工具刚画完的形状打开（`ShapeRuntimeActions.inl:386-399` 的 `pendingObject`）。
- **根因未定位**：形状工具画出的形状在代码里找不到让两色不同的路径。11-16 父任务 prd.md:38 也登记过“形状/画笔颜色不同步，尚未复现”。
- 不依赖根因的修法：切填充（及任何 SetStyle）时令 `fillRgb = strokeRgb`；识别/导入路径创建时也令两色一致 → 不一致在结构上不可能出现。
