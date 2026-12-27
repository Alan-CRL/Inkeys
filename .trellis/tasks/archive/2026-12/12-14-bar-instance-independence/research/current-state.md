# 主栏三处实例与白板按钮双击：现状调查（2026-12-14，只读）

路径基准 `Inkeys/Inkeys/`。标注【已确认】的条目由主 Agent 抽查过关键行。

## 结论

- **三处主栏的按钮列表本来就各自独立，不共用。** 用户看到的“同步”来自全局工具状态（`stateMode`）与全局白板请求状态，不是 UI 实例共享。
- **双击退出白板与“共用列表”无关**：白板按钮回调当场读全局 `WhiteboardRequested()` 决定进入还是退出；根因同属“按钮动作看全局状态、不看本实例”。

## 1. 内容实例与组件顺序【已确认】

- 三处各有一个 `BarUISetClass`：桌面 `desktopBar`（静态单例，`UI/Bar/Bar.Main.cpp:564`）；白板 `WhiteboardControlsHost::State::owner`（`Drawing/Draw3/Draw3.WhiteboardControlsHost.cpp:55`）；组件页预览 `BarContentInstance::State::owner`（`UI/Bar/Bar.ContentInstance.cpp:2248`）。策略定义 `UI/Bar/Bar.MainLayoutPolicy.cppm:27-32`，`TrimForWhiteboard()` 在 :34。
- 每个实例自带按钮集（`buttonList`、`preset[]`、`barButtonState`，`Bar.Button.cppm:181-189`），`PresetInitialization` 每次新建按钮对象（`Bar.Button.cpp:294`、`:594`）；`barState` 与点击合并器每实例一份（`Bar.Main.cppm:1316`、`:1956`）。
- 组件顺序：main.json `UI.Bar.FixedButtonsA1/FixedButtonsA2/ExtensionButtons/CompactFixedButtonsA1/CompactFixedButtonsA2`（`Other/Other.Config.cppm:562-566`，读取 `Other.Config.cpp:1315`）。桌面启动载入已提交布局（`Bar.Button.cpp:1309-1335`）；白板按配置重建（`Bar.RenderLoop.cpp:334-336`、`Bar.Button.cpp:1456`）；预览读桌面实例布局、编辑经桌面实例写回（`UI/Setting/Setting.ComponentEditor.cpp:149`、`:397`、`:758`）。

## 2. 选择 / 拖动与工具高亮

- 【已确认】“选择”还是“拖动”只看实例策略：`ResolveSelectStyle(whiteboard, …)`（`Bar.MainContent.cpp:105-110`），`whiteboard` 来自 `ReadPresentationEnvironment()` 的 `owner_.policy.TrimForWhiteboard()`（`Bar.Button.cpp:999`、`:1013`、`:1063`）。白板栏恒为“拖动”，桌面/预览恒为“选择”。
- 【已确认】选中哪个工具来自全局 `stateMode`（`IdtState.cpp:39`）。业务层已按工作区记忆工具（`workspaceStateModes`，`IdtState.cpp:52`），环境提交时保存/恢复（`IdtState.cpp:1978-2025`）：白板首次进入默认软笔，桌面默认选择。
- 【已确认】读取时机不同：白板栏读实时状态（`Bar.RenderLoop.cpp:333`、`Bar.Interaction.cpp:9193`、`Bar.Main.cpp:500`）；桌面栏读已提交工作区记忆（`GetCommittedStateModeSnapshot`，`IdtState.cpp:1694-1704`），白板期间桌面栏暂停更新（`Bar.Main.cpp:490`）。
- 【推测，最可能的现象来源】进入白板时白板栏在环境提交前就已显示（`Drawing/Draw3/Draw3.DrawingController.cpp:24588`），此时实时工具仍是桌面的“选择”→ 白板栏把“拖动”高亮（即用户说的“选择变成拖动”），提交后才变成白板记忆的工具；退出时反向。另外桌面栏在重载布局、切换语言时也读实时状态（`Bar.Button.cpp:1186`、`:1459`）。
- 要做到“白板在橡皮、桌面在选择”互不影响，业务层不用重写；缺的是每个实例只读**自己工作区**的工具记忆。

## 3. 白板按钮双击

- 【已确认】桌面与白板栏里的白板按钮是两个对象，回调相同：按全局 `WhiteboardRequested()` 当场决定开/关（`Bar.Button.cpp:620-628`，`Bar.A2.cppm:14-19`）；该标志在发出请求时同步置位（`IdtState.cpp:452`、`:460-465`）。
- 【已确认】单击与双击第二击都执行按钮动作，第二击固定归属第一击按钮（`Bar.Interaction.cpp:6799-6806` 的 `doubleClickContinuation`，执行在 :6838-6876）。动作校验只比对工作区（`Drawing/Draw3/Draw3.Bridge.h:202-217`），进入未提交时桌面场景仍有效 → 第二击读到“已请求”就关白板，取消正在进行的进入。桌面按钮文字一直是“白板”（`Bar.Button.cpp:1218-1220`），文字与动作不符。
- 【已确认】现有“双击保护”是 `BarToggleClickCoalescer`（`Bar.ToggleClickCoalescer.cppm`，每通道 300 ms 合并窗口，经 `BarUISetClass::TryBeginToggle`，`Bar.Main.cppm:1251`）：没有白板通道，且每实例一份，管不到跨实例连击。快捷键入口只做进入、重复触发无效（`IdtState.cpp:1824-1830`）。
- 【推测】第二击若落到白板栏的“关闭白板”上也会退出（取决于进入耗时与按钮位置）。

## 4. 组件页预览【已确认独立】

预览策略为不执行动作，按钮回调被清空（`Bar.Button.cpp:150`）；自有沙盒工具，默认画笔（`Bar.ContentInstance.cpp:2188`），样式不读实时工具（:2350-2375；规范 `settings-component-editor.md:31-34`）。与实栏共享的只有布局、尺寸档、选择/穿透模式配置和主题字体。

## 5. 可能受影响的测试

- `Bar.Interaction.cpp` `RunSharedInteractionWorkerTests`：`bar-instances-read-their-own-scene-and-reject-late-action`（:2619）、`three-independent-running-presses` 等（:2668-2745）。
- `IdtState.cpp` `RunStateModeProductionTest`：`workspace-tool-isolation`（:3891），其中 `cancel-before-whiteboard-entry-preserves-tool`（约 :3933）与双击保护冲突；`stable-minimized-button-keeps-normal-resume-contract`（:3737）。
- `Bar.Host.Test.cpp:4330-4340`（`bar.hosted.current-tool-cursor-partial`）与 :1218；`Bar.EraserAttribute.Test.cpp:1915-1940`（白板按钮文字）。

## 改法候选

- **A（推荐，改动小）**：`IdtState` 加按工作区读取工具记忆的接口（无记忆时用与 `RestoreWorkspaceStateModeLocked` 相同的默认值）；白板实例三处读取改读白板记忆，桌面 `Load`/`RefreshLocalizedText` 改读已提交记忆；白板按钮按实例固定语义（桌面只进入/恢复，已请求时不动作，保留失败取消路径；白板栏只关闭），再加跨实例的白板请求防连击。约 4–5 个文件、60–100 行，另加测试调整。
- **B（不建议）**：把 `stateMode` 拆成按工作区数组，约 278 处 `GetStateModeSnapshot()` 需改写。
