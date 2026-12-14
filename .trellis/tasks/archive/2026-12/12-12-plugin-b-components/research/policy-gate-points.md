# Research: 策略开关的准入点（主栏按钮与“进入批注”）

- **Query**: 为插件“策略开关”定位两类功能点的执行位置——(a) 主栏按钮（按组件 ID）；(b) 进入批注。逐项回答：工具状态真相与切换入口、进入批注的全部路径、主栏点击分发点、按钮禁用与提示元素、编程退出批注、线程模型、快捷键系统、相关自检。
- **Scope**: internal（只读代码与 `.trellis` 文档；未联网、未构建、未运行）
- **Date**: 2026-12-13
- **基线**: 分支 `feature/plugin`，HEAD `6625df30`。行号按该提交；路径相对仓库根。
- **标注**: 未特别说明的条目均为直接读到的代码事实；“推断”表示由代码事实推出但没有直接证据；“未找到”表示检索后没有命中。

路径缩写：`State` = `Inkeys/IdtState.cpp`；`BarBtn` = `Inkeys/Inkeys/UI/Bar/Bar.Button.cpp`；`BarInt` = `Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp`；`BarKey` = `Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm`；`KbSvc` = `Inkeys/Inkeys/Input/KeyboardShortcuts.cpp`；`KbTr` = `Inkeys/Inkeys/Input/KeyboardShortcuts.Transport.h`；`Ppt` = `Inkeys/IdtPlug-in.cpp`；`Main` = `Inkeys/IdtMain.cpp`；`D3Ctl` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp`；`D3Host` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp`。

---

## 1. 工具/模式状态的真相与切换入口

### 1.1 真相在哪

| 位置 | 内容 |
| --- | --- |
| `State:39`、`Inkeys/IdtState.h:169` | 进程级全局 `StateModeClass stateMode`（`extern`） |
| `Inkeys/IdtState.h:14-23` | `StateModeSelectEnum { IdtSelection, IdtPen, IdtEraser, IdtShape, IdtTouchTest, IdtClickThrough }` |
| `Inkeys/IdtState.h:25-29` | `IsComputerInteractionMode(mode)`：`IdtSelection` 或 `IdtClickThrough` 为“电脑操作”，其余为批注 |
| `Inkeys/IdtState.h:97-103` | 顶层工具 `StateModeSelect`（另有 `StateModeSelectTarget`、`StateModeSelectEcho`，各写入点三者同值）；`laserActive`；`lastAnnotationMode`（穿透退出、快捷键恢复时使用） |
| `Inkeys/IdtState.h:30-38, 108, 138` | 笔型 `Pen.ModeSelect`（软笔 / 硬笔 / 荧光笔）；形状 `Shape.ModeSelect` |
| `State:47, 87` | 一把锁 `stateModeTransitionMutex` 与修订号 `stateModeTransitionRevision`（原子）；`StateModeTransitionRevision()` 在 `State:2592-2595` |
| `State:51-54` | 工具按工作区保存：`stateModeWorkspace`、`workspaceStateModes[3]`（Desktop / Presentation / Whiteboard）、`sharedStyleState` |
| `State:287-330, 430-431` | 工作区协调快照 `WorkspaceHandoff workspaceHandoff`（`desired`、`committed`、`revision`、`pending`），锁 `workspaceHandoffMutex` |
| `State:271-276` | 对外投影：`whiteboardDesired`、`whiteboardInputEpoch`、`whiteboardPhase`（Inactive / Entering / Active / Exiting） |

工具与枚举的对应：选择 = `IdtSelection`；穿透 = `IdtClickThrough`；画笔、荧光笔、激光笔 = `IdtPen` 加 `Pen.ModeSelect` 或 `laserActive`；橡皮 = `IdtEraser`；形状 = `IdtShape`。`IdtTouchTest` 未接入（`ChangeStateModeToTouchTest` 直接返回 false，`State:3088-3092`）。

白板里的“选择”是移动画布模式：主栏按钮换成 `barMove` 图标与“移动”文字（`Inkeys/Inkeys/UI/Bar/Bar.MainContent.cpp:105-109`），Draw3 以 `MoveModePansCanvas(selectionMode, workspace)` 判定（`Inkeys/Inkeys/Drawing/Draw3/Draw3.Bridge.h:280-282`）。

只读快照：`GetStateModeSnapshot`（`State:1637-1641`）、`GetStateModeVersionedSnapshot`（`State:1652-1656`）、`GetCommittedWorkspaceStateSnapshot`（`State:1687-1697`）、`GetWorkspaceSceneSnapshot`（`State:1675-1685`）。都在 `stateModeTransitionMutex` 或 `workspaceHandoffMutex` 下按值复制。

到 Draw3 的投影：`CurrentDraw3Tool`（`State:632-666`）→ `PublishDraw3StateLocked`（`State:700-749`，其中 `state.selectionMode = IsComputerInteractionMode(...)` 在 `:738-739`）→ `Draw3::PublishProductState`（`State:743`）。统一入口 `SyncDraw3State`（`State:1579-1606`）。Draw3 在帧边界消费：`D3Host:3696-3731`（`window.SetSelectionMode`、`window.SetActiveTool`）。

### 1.2 切换工具的函数

全部在 `State`。对工具的写入都在 `stateModeTransitionMutex` 下进行并递增修订号；多数函数随后在锁外调用 `SyncDraw3State()`，工作区恢复一组则在锁内直接 `PublishDraw3StateLocked()`。

| 函数 | 位置 | 结果 | 附加条件 |
| --- | --- | --- | --- |
| `ChangeStateModeToSelection` | `:2582-2590` | 选择 | 无条件 |
| `ChangeStateModeToSelectionFromButton` | `:2431-2439`（实现 `:2396-2415`） | 选择 | 分离式且页面有内容时先发布 `Clear`，被拒则不切换 |
| `ChangeStateModeToSelectionIfRevision` | `:2645-2660` | 选择（登记“真退出”修订） | 修订号与 PPT 工作区身份须匹配 |
| `ChangeStateModeForShortcutIfRevision(restore, …)` | `:2597-2626` | `restore=false` 选择；`restore=true` 恢复 `lastAnnotationMode` | 修订号匹配；`WhiteboardSwitching()` 时拒绝 |
| `ChangeStateModeToClickThrough` / `ToggleClickThroughFromButton` | `:2470-2478`（实现 `:2441-2468`） | 穿透；toggle 且已在穿透时恢复 `lastAnnotationMode` | 分离式设置开、非白板 |
| `SetSelectAndClickThroughMode` | `:2423-2429`（实现 `:2370-2394`） | 仅在选择与穿透之间互换 | — |
| `ToggleFreezeFromButton` | `:2480-2506` | 处于穿透时先恢复 `lastAnnotationMode`，再切定格 | 定格可用 |
| `ToggleFreezeForShortcutIfRevision` | `:2628-2643` | 不写工具 | 仅在批注状态下执行 |
| `SetCanvasDebugEnabled` / `ToggleCanvasDebugVisualFromButton` | `:2547-2561` / `:2563-2580` | 经 `EnterCanvasDebugVisualLocked`（`:2528-2545`）：处于选择或穿透时切到 `lastAnnotationMode` | 画布调试开关 |
| `ChangeStateModeToPen` | `:2662-2670` | 画笔 | 无条件 |
| `ChangeStateModeToPenIfIdle` | `:2672-2682` | 画笔 | 当前为选择或穿透 |
| `ChangeStateModeToPenTool(tool)` | `:2692-2713` | 画笔并设笔型或激光 | — |
| `ChangeStateModeToPptAnnotation(tool, rev)` | `:2715-2734` | 画笔并设笔型或激光 | 修订号匹配；非白板、无白板事务 |
| `ChangeStateModeToShape` | `:2736-2755` | 形状（记录返回工具） | 无条件 |
| `RestoreToolAfterShapeEditing` | `:2757-2779` | 回到进入形状前的工具 | 入口代次与工作区匹配、形状未固定 |
| `ChangeStateModeToEraser` | `:3073-3086` | 橡皮 | 无条件 |
| `ChangeShapeProperty` 族（`SetShapeToolPresetIfRevision` 等） | `:2906-2921, 2971-3005` | 只改形状子型 | 当前已是 `IdtShape` |
| `RestoreWorkspaceStateModeLocked(workspace)` | `:1970-2016` | 换工作区时整份替换 `stateMode` 为该工作区的记忆 | 新工作区默认：白板 = 画笔，其余 = 选择（`:1977-1984`） |
| `SwitchWorkspaceStateMode` | `:2036-2072` | 调上一项，可附带“退出即选择” | 白板事务、PPT 身份门控 |
| `CompletePresentationExitStateMode` | `:2158-2168` | 回 Desktop 并在修订未变时进入选择 | — |

### 1.3 是否有集中入口

**没有一个所有路径都经过的“设置工具”函数。** 对 `stateMode` 顶层工具的写入点在生产代码里有 15 处，分散在上表各函数内：直接赋值 14 处 `State:693, 1960, 1997, 2364, 2382, 2384, 2451, 2457, 2489, 2536, 2612, 2747, 2770, 3078`，加工作区恢复的整份赋值 1 处 `State:1992`（它用到的新工作区默认值写在记忆槽上，`State:1981`）。另有两处自检恢复 `State:3357, 4033`。`State` 之外没有对 `stateMode.StateModeSelect` 的写入（全仓检索 `StateModeSelect\s*=`，其余命中都是自检或局部快照副本）。

共用的只有三段“持锁辅助函数”：
- `ApplyPenModeTransitionLocked`（`State:689-698`）——四个进入画笔的函数共用。
- `ApplySelectionTransitionLocked`（`State:2360-2368`）——普通进入选择。
- `ApplyExitSelectionLocked`（`State:1955-1968`）——PPT 真退出的进入选择。

形状、橡皮、穿透恢复、快捷键恢复、调试可视化、工作区恢复各自内联写入。所有写入点的共同点是：持同一把锁、递增同一个修订号。

设计草案 3.6.3 的表述“状态切换都经过 `IdtState` 里一把锁保护下的内核函数”按代码核对为：**都经过同一把锁，但不是同一个函数**。

---

## 2. “进入批注”的全部触发路径

“进入批注”指 `StateModeSelect` 由 `IdtSelection` / `IdtClickThrough` 变为 `IdtPen` / `IdtEraser` / `IdtShape`。

### 2.1 经过主栏按钮对象的路径（都走 `DispatchButtonAction`，UI3 交互线程）

| # | 触发 | 入口 | 到状态函数 |
| --- | --- | --- | --- |
| A1 | 绘制按钮 `Inkeys.Bar.Draw` | `clickFunc`，`BarBtn:353-388` | `ChangeStateModeToPen()`（`BarBtn:362`） |
| A2 | 橡皮按钮 `Inkeys.Bar.Eraser` | `BarBtn:419-436` | `ChangeStateModeToEraser()`（`BarBtn:428`） |
| A3 | 几何按钮 `Inkeys.Bar.Geometry` | `BarBtn:470-494` | `ChangeStateModeToShape()`（`BarBtn:475`） |
| A4 | 穿透按钮（运行时伴随项，**没有注册 ID**） | `BarBtn:637-655` | `ToggleClickThroughFromButton()`；已在穿透时恢复 `lastAnnotationMode`（`State:2447-2454`） |
| A5 | 定格按钮 `Inkeys.Bar.Freeze` | `BarBtn:706-709` | `ToggleFreezeFromButton()`；处于穿透时先恢复 `lastAnnotationMode`（`State:2487-2496`） |
| A6 | 画布调试按钮（运行时伴随项，**没有注册 ID**） | `BarBtn:657-679` | `ToggleCanvasDebugVisualFromButton()` → `EnterCanvasDebugVisualLocked`（`State:2530-2541`） |
| A7 | 白板按钮 `Inkeys.Bar.Whiteboard` | `BarBtn:620-630` | `RequestWhiteboardActive(true)`（`BarBtn:628`）；工具由状态线程恢复，见 2.3 |

A1、A3 的 `clickFunc` 直接读全局 `stateMode.StateModeSelect`，没有取锁或快照（`BarBtn:359, 472`）。

### 2.2 不经过主栏按钮对象的路径

| # | 触发 | 入口函数与位置 | 线程 | 说明 |
| --- | --- | --- | --- | --- |
| B1 | 全局热键 Ctrl+Alt+X | `KbSvc:88`（`RegisterHotKey`）→ `KbSvc:193-202` → `Matcher::Hotkey`（`KbTr:244-253`）→ 入队；`BarKey:344`（`TryPop`）→ `Dispatch`（`BarKey:202-232`）→ `ChangeStateModeForShortcutIfRevision(true, …)`（`BarKey:215`）→ `State:2605-2618` | 键盘服务线程只入队；业务在 UI3 交互线程 | 恢复 `lastAnnotationMode`，不合法时回落画笔 |
| B2 | PPT 自动接管 | `PptInfo` 循环 `Ppt:1564-1587` → `StartPptTakeoverAnnotation`（`Ppt:1032-1040`）→ `ChangeStateModeToPptAnnotation`（`State:2715-2734`） | `PptInfo` 线程（`Ppt:1635`） | 受 `PlugIn.PPTHelper.AutoTakeOver` 控制。调用顺序：先 `ExitPptSlideShowAnnotationTool(server)`（`Ppt:1578`），后切工具（`Ppt:1581`） |
| B3 | PPT 场次开始或结束引起的工作区同步 | `SyncPrimaryWorkspaceStateMode`（`Ppt:1405, 1438`；`State:2111-2121`）→ `SwitchWorkspaceStateMode` → `RestoreWorkspaceStateModeLocked` | `PptInfo` 线程 | 恢复目标工作区的工具记忆；首次进入该工作区默认选择，已有记忆时可能是批注工具 |
| B4 | 进入白板（非按钮来源） | `RequestWhiteboardFromShortcut`（`State:1817-1823`），调用点 `Main:4680-4690` | 主线程 | 来源：命令管道的白板请求（第二实例或 `-Whiteboard` 参数，`Main:2582, 2653, 4682`）；崩溃恢复 `g_recoveryEnterWhiteboard`（`Main:605-608, 4689`） |
| B5 | 白板窗口原生请求（任务栏还原、关闭、最小化） | `NotifyWhiteboardWindowViewRequested` / `NotifyWhiteboardWindowCloseRequested`（`State:1790-1798`）→ `ConsumeNativeWhiteboardRequests`（`State:559-594`） | 登记方是白板窗口的原生消息处理（调用点未展开）；状态线程消费 | 还原 = 回到白板 |
| B6 | 白板进出时的工具恢复（B4、B5、A7 的落点） | `StateMonitoring`：`State:5446-5451`（事务开始恢复目标工作区工具）、`State:5347-5351`（事务结束按实际工作区恢复）、`State:5334-5337`（返回途中 PPT 已结束） | `StateMonitoring` 线程（`Main:4593`） | 直接调 `RestoreWorkspaceStateModeLocked`，**不经过任何 `ChangeStateModeTo*`**。白板首次进入默认画笔（`State:1979-1984`） |
| B7 | 崩溃恢复后进入绘制 | `RequestRecoveryEnterDrawing`（`Main:611-614`，由 Draw3 启动选项回调 `Main:4452` 置位）→ `Main:4692-4693` → `ChangeStateModeToPenIfIdle`（`State:2672-2682`） | 主线程 | 仅在选择或穿透时切到画笔 |
| B8 | 设置页打开“画布调试” | `Inkeys/Inkeys/UI/Setting/Setting.cpp:5683` → `SetCanvasDebugEnabled(true)` → `EnterCanvasDebugVisualLocked`（`State:2553-2556`） | 设置渲染线程 | 处于选择或穿透时借用 `lastAnnotationMode` 的工具身份 |
| B9 | 形状编辑结束恢复入口工具 | Draw3 快照回调 `Main:154-169` → `QueueInteractionComponentAction` → `RestoreToolAfterShapeEditing`（`State:2757-2779`） | 主栏业务队列线程（线程池） | 起点已是形状（批注），恢复目标可能是画笔、橡皮或选择 |
| B10 | 橡皮面板“清空”后的返回 | `BarEraserAttributePanel::Execute`，`Inkeys/Inkeys/UI/Bar/Bar.EraserAttribute.cpp:835-857`（`:851-853`） | UI3 交互线程 | 面板固定控件，不是按钮对象；起点已是橡皮 |
| B11 | 绘制属性面板的笔型与激光 | `SelectPenTool`，`BarInt:8316-8342`（`:8329`）；激光 `BarInt:8687-8688` | UI3 交互线程 | 面板固定控件；面板只在画笔模式展开（`BarBtn:1606-1612`） |
| B12 | 几何面板选图形、长按固定 | `Inkeys/Inkeys/UI/Bar/Bar.GeometryAttribute.cpp:1517, 364` → `ChangeShapeProperty`（`State:2908-2921`） | UI3 交互线程 | 要求当前已是 `IdtShape`，不构成进入 |

### 2.3 检索后确认不构成“进入批注”的输入

| 输入 | 事实 |
| --- | --- |
| 笔的橡皮端、侧键 | Draw3 内按接触处理，不写 `stateMode`。`Inkeys/Inkeys/Drawing/` 下对 `ChangeStateModeTo*` 的调用只有隐藏窗口自检（`Draw3.HiddenWindowTest.cpp:4085-4090`）。桌面与放映的选择态下，新落下的接触（含笔尾）被丢弃到终态（`D3Ctl:4964-4974, 5721-5752`）；右键或笔尾临时橡皮要求非选择态（`D3Ctl:26570`） |
| 触摸手势、触控板导航、手掌橡皮 | 同上，Draw3 内部处理；选择态下白板为平移，其余丢弃 |
| Ctrl+Z / Y / Shift+Z / Delete / Q | 只在批注状态下被认领（`KbTr:230` 要求 `route.annotation`；`BarKey:233` 在电脑操作模式下直接返回） |
| 设置里的“选择 / 穿透”方式 | `SetSelectAndClickThroughMode`（`Setting.cpp:4308`）只在选择与穿透间互换（`State:2380-2384`） |
| 启动时恢复上次工具 | 未找到。`StateModeSelect` 初值为 `IdtSelection`（`Inkeys/IdtState.h:97`） |
| 鼠标钩子（栏外点击、PPT 滚轮）、翻页控件 | 未见对状态函数的调用；翻页控件回调只入队 PPT 业务命令（`Ppt:1608-1616`） |
| `Inkeys/IdtConfiguration.cpp:592-601` 的 `ChangeStateModeToPenTool` | 位于笔宽偏好自检函数内（临时目录 `InkeysPenWidthTest`，`:565`） |

---

## 3. 主栏按钮点击的集中分发点

### 3.1 分发函数

`BarUISetClass::DispatchButtonAction(const BarButtonClass& button)`，`BarInt:494-499`：

```cpp
if (!button.clickFunc || !CanExecuteInputAction(button.id.empty() ? std::string_view{"button"} : std::string_view{button.id})) return false;
button.clickFunc(*this);
return true;
```

- 声明在 `Inkeys/Inkeys/UI/Bar/Bar.Main.cppm:1193`。
- 已有的准入 `CanExecuteInputAction`（`BarInt:476-484`）→ `BarActionCurrent`（`BarInt:435-467`）：校验实例是否允许动作（`policy.actionsLive`）、宿主与内容实例身份、场景修订、动作代次、接触代次。用途是丢弃过期点击；`actionKind` 字符串目前只用于日志（`BarInt:422-434`）。
- 按钮 ID 已随对象携带：`BarButtonClass::id`（`Inkeys/Inkeys/UI/Bar/Bar.Button.cppm:92`），注册时写入（`BarBtn:151`），可多份组件的副本经拷贝构造带上同一 ID（`Bar.Button.cppm:63`）。

### 3.2 调用点（生产代码共两处）

| 位置 | 场景 |
| --- | --- |
| `BarInt:6873-6877` | 主栏列表里的按钮（内置工具按钮与放在主栏上的组件） |
| `BarInt:6639-6640` | “更多”浮层里的按钮 |

桌面主栏与白板宿主主栏用的是同一个类 `BarInteractionSession`（定义 `BarInt:4304`；宿主实例在 `BarInt:9170` 建自己的会话对象），所以这两处调用点同时覆盖两种实例。组件页预览实例 `actionsLive=false`（`Inkeys/Inkeys/UI/Bar/Bar.MainLayoutPolicy.cppm:31-32`）：注册时清空 `clickFunc`（`BarBtn:150, 784-788`），`CanExecuteInputAction` 也直接返回 false（`BarInt:479`）。

### 3.3 不经过 `DispatchButtonAction` 的主栏点击

| 按钮 | 位置 | 说明 |
| --- | --- | --- |
| 清空 `Inkeys.Bar.Clean` | `BarInt:6871-6872` → `ExecuteClearClick`（`BarBtn:85-121`） | 需要双击续接参数，单独分支；内部自带 `CanExecuteInputAction("clear", …)`（`BarBtn:88`）。该按钮的 `clickFunc`（`BarBtn:584-587`）在主栏列表路径上不会被调用；只有它出现在更多浮层里时才会经 `DispatchButtonAction` 调到 |
| 更多入口（ID 为 `Inkeys.Bar.MoreBoundary`，无 `clickFunc`） | `BarInt:6853-6870` | 内联开合浮层 |
| 主按钮（折叠、关闭程序） | `BarInt:6770-6784` 一带 | 不是 `BarButtonClass` 列表项 |
| 各属性面板的固定控件（笔型、激光、颜色、粗细、橡皮项、几何项、撤回浮窗、构造提示、状态指示器） | `BarInt:8316-8342, 8687-8688, 2133-2150`；`Bar.EraserAttribute.cpp:837`；`Bar.GeometryAttribute.cpp:348, 1654`；`Bar.ConstructionPrompt.cpp:322` | 各自调用 `CanExecuteInputAction("pen-tool" / "laser" / "pen-color" / …)`，不带组件 ID |

### 3.4 按钮在到达分发点之前的过滤

命中循环已经跳过 `WidgetState::Disable` 的按钮，被禁用的按钮不会进入按压协程，也就到不了 `DispatchButtonAction`：
- 主栏点击 `BarInt:6795-6797`；更多浮层点击 `BarInt:6605-6607`。
- 悬停 `BarInt:5970-5973, 5992-5995`。

### 3.5 在“点击 → 执行”之间按组件 ID 插入许可检查，涉及的位置

事实清单（不含实现方式）：

1. `DispatchButtonAction`（`BarInt:494-499`）——两处调用点的公共函数，入参带 `button.id`。
2. 清空按钮的旁路 `BarInt:6871-6872` / `ExecuteClearClick`（`BarBtn:85-88`）——不经过第 1 项。
3. 穿透按钮与画布调试按钮没有 ID（`BarBtn:637-679`；注释“穿透和画布调试是运行时伴随项，不经过注册表”在 `BarBtn:782-783`），在第 1 项里 `button.id` 为空。
4. 若同时用 `WidgetState::Disable` 表达禁用，3.4 的四处过滤会在第 1 项之前生效；状态写入点见第 4 节。
5. 组件动作的二次检查点：耗时组件经 `QueueComponentAction`（`BarInt:2226-2231`）进业务队列，执行前再做一次 `BarActionCurrent(…, "component")`（`BarInt:2059-2061`）。点击与执行之间存在排队间隔。

---

## 4. 主栏按钮的禁用、灰显与提示元素

### 4.1 状态字段

| 位置 | 内容 |
| --- | --- |
| `Inkeys/Inkeys/UI/UI3/UI3.Button.cppm:30-35` | `WidgetState { None, Disable, Selected }`——三态互斥，**禁用与选中不能同时表达** |
| `UI3.Button.cppm:43-50, 126-127` | `ButtonStateClass { state, emph }`（原子）；按钮经指针 `state` 引用，默认指向自身的 `localState` |
| `Inkeys/Inkeys/UI/Bar/Bar.Button.cppm:186`；`BarBtn:325` 等 | 内置预设按钮的状态放在 `barButtonState[preset]`，同一预设的所有对象共享 |
| `UI3.Button.cppm:84-103` | 组件按钮（无预设）用各自的 `localState`；拷贝时重绑到副本自身 |

### 4.2 谁写状态

- 唯一写入处：`BarButtonSetClass::ApplyMainPresentationLocked`，`BarBtn:1009-1069`。其中 `apply` lambda（`BarBtn:1040-1049`）对每个按钮调用 `ResolveMainBarPresentation(preset, baseSize, input)`，然后写 `size`、`hide`、`state->state`。遍历范围：注册表全部项（`:1050-1053`）、各段多份实例（`:1054-1056`）、交界分割线、更多、穿透、画布调试（`:1057-1059`）。
- 规则函数：`ResolveMainBarPresentation`，`Inkeys/Inkeys/UI/Bar/Bar.MainContent.cpp:24-96`，按 `BarButtonPresetEnum` 分支。现有的 `Disable` 只有两种：清空按钮在“选择且无内容”时（`:51`）、定格按钮在放大 API 不可用时（`:62`）。`default` 分支（组件按钮 `preset == None` 落在这里）恒为 `None`（`:91`）。
- 撤回与重做按钮明确不用 `Disable`（注释 `Bar.MainContent.cpp:79`），灰显由 `ApplyMainBarButtonTargets` 按命令可用性单独判断（`Bar.MainContent.cpp:299-304`）。
- 输入是 `MainBarPresentationInput`（`BarBtn:1036-1039`）与环境快照 `BarPresentationEnvironment`（`Bar.Button.cppm:163-169`；采集在 `BarBtn:995-1007`）；两者都不含按钮 ID。
- 调用链：`StateUpdate`（`BarBtn:965-973`）← `BarUISetClass::UpdateRendering(true)`（`Inkeys/Inkeys/UI/Bar/Bar.Main.cpp:487-505`）；白板宿主实例在 `BarInt:9193`；语言刷新 `BarBtn:1186`；布局重载 `BarBtn:1459`。
- 组件页预览另有一份独立调用：`Inkeys/Inkeys/UI/Bar/Bar.ContentInstance.cpp:2528-2535`。

### 4.3 灰显怎么画

- 主栏按钮：`ApplyMainBarButtonTargets` 计算 `disabled`（`Bar.MainContent.cpp:303-304`）→ `RetargetButtonInteractionVisual(dark, button, visible, enabled, selected, …)`（`Bar.MainContent.cpp:352-353`）→ `RetargetFixedButtonVisual` 把图标与文字的不透明度设为 `DisabledContentOpacity`（`Inkeys/Inkeys/UI/UI3/UI3.Button.cpp:205-219, 222-232`）。数值：深色 0.30、浅色 0.45（`Inkeys/Inkeys/UI/UI3/UI3.Material.cppm:87-88, 129-131`）。
- 更多浮层里的按钮：`Bar.ContentInstance.cpp:287-306`，同一函数加 `GetThemeDisabledContentOpacity()`。
- 命中快照的 `enabled` 位：`BarBtn:1897-1903`；悬停许可 `Bar.RenderLoop.cpp:5432`、`Bar.ContentInstance.cpp:3570`。

### 4.4 能显示文字原因的现成元素

**没有“任意尺寸、任意输入方式都可用的按钮提示”。** 现有元素如下，按与需求的接近程度排列：

| 元素 | 位置 | 能力与限制 |
| --- | --- | --- |
| 主栏悬停提示（`BarHoverHint`） | 文案与计时 `Bar.MainContent.cpp:526-567`；来源发布 `BarInt:5629-5670`；桌面帧 `Bar.RenderLoop.cpp:6499-6529`；绘制 `Bar.ContentInstance.cpp:378` 起；度量 `Inkeys/Inkeys/UI/Bar/Bar.Metrics.cppm:254-268` | 跟随鼠标的小提示框，500 ms 延时，文字宽度上限 240 DIP、高度上限 32 DIP。**仅小尺寸模式、仅真实鼠标**（`Bar.MainContent.cpp:532-534`；`BarInt:5635-5639`）。文字固定取按钮名称（`Bar.MainContent.cpp:537-538`）。命中**包含禁用与选中的按钮**（`BarInt:5629-5630` 注释与 `:5652-5656`）。已有“面板文案优先”的回调位（`panelText`，`Bar.RenderLoop.cpp:6508-6511`）。桌面与白板宿主帧在 `Bar.RenderLoop.cpp:6499-6529`，组件页预览在 `Bar.ContentInstance.cpp:3660-3682`，三种实例都接了 |
| 状态指示器（主按钮旁的胶囊与停靠方块） | 模型 `Inkeys/Inkeys/UI/Bar/Bar.StatusIndicatorModel.cppm:19-40`；发布接口 `Inkeys/Inkeys/UI/Bar/Bar.StatusIndicator.cpp:105-112`；导出 `Bar.Main.cppm:2245-2258` | 任意线程可发布（内部一把锁加队列，`Bar.StatusIndicator.cpp:55-64`）；有持久与通知两种寿命、按 key 更新与撤销；触摸可点。限制：种类是固定枚举（`PptSlideshow, WpsSlideshow, SuperTop, NewVersion, Debug`）；自带文字只对 `Debug` 种类生效，其余种类按语言资源取字（`Bar.StatusIndicator.cpp:83-93`）；胶囊宽度上限 160 DIP（`Bar.StatusIndicatorModel.cppm:51`）；容量 25；指针处理只在桌面实例（`BarInt:8881`）；不与具体按钮关联 |
| 粗细面板的两个提示浮层 | `Bar.Main.cppm:1341, 1351-1352`；常量 `Bar.Main.cpp:355-368` | 带标题、正文、关闭按钮的浮层面板，专属于绘制属性的粗细区域 |
| 构造提示的按钮提示文字 | `Bar.Main.cppm:638`；`Inkeys/Inkeys/UI/Bar/Bar.ConstructionPrompt.cpp:220, 229` | 四个固定按钮各有 `tooltips` 文案，并自行写 `WidgetState::Disable` |
| 按钮角标 | `UI3.Button.cppm:65-79, 124`；用例 `BarBtn:464-466`（几何按钮的大头针） | 按钮右上角 10 DIP 图标，有独立显隐动画；须在按钮发布给渲染线程之前挂载；只能表达图形，不能表达文字 |
| 设置业务队列的提示对话框 | `QueueWorkspaceTransitionFailureNotice`，`Setting.cpp:6406-6423` | 模态对话框，可由业务线程发起 |

---

## 5. 编程方式退回选择，以及正在落笔时的行为

### 5.1 现成函数

| 函数 | 位置 | 特点 |
| --- | --- | --- |
| `ChangeStateModeToSelection()` | `State:2582-2590` | 无条件；不清屏；不刷新主栏（调用方自己刷新） |
| `ChangeStateModeForShortcutIfRevision(false, rev, freezeRev)` | `State:2597-2626` | 带修订号校验；白板过渡中拒绝；顺带关闭定格并 `RefreshToolState()` |
| `ChangeStateModeToSelectionFromButton()` | `State:2431-2439` | 分离式且有内容时**先清空页面**（`State:2400-2405`） |
| `ChangeStateModeToSelectionIfRevision` / `CompletePresentationExitStateMode` | `State:2645-2660, 2158-2168` | PPT 真退出专用：登记 `draw3ExitSelectionModeRevision`，窗口交接会等 Draw3 输出就绪（`State:1285-1333, 1410-1417`） |

进入选择后的连带动作：
- `ApplySelectionTransitionLocked`（`State:2360-2368`）写三份工具字段、旧变量 `state`、`BackgroundColorMode`、修订号加一。
- `SyncDraw3State`（`State:1579-1606`）：发布设置窗口 owner 期望（`:1601`）、发布 Draw3 状态（`:1602`）、置 `draw3PresentationRetryPending` 并唤醒状态线程（`:1604-1605`）。
- 状态线程的 `ReconcileDraw3PresentationState`（`State:1204-1436`）：按 `desired.selectionMode` 同步画布窗口穿透（`:1273-1284`），等目标帧就绪后切换画布显隐（`:1313-1364`）。白板事务期间或白板已提交时不执行（`:1208-1209`）。
- 主栏：`PresetHoming` 在工具不是画笔或形状时收起对应属性面板（`BarBtn:1598-1623`）。主栏刷新要靠 `Inkeys::UI::Bar::RefreshToolState()`（`Bar.Main.cpp:676-680`）或 `DesktopBarInstance().UpdateRendering()`；`ChangeStateModeToSelection` 自身不调用。

### 5.2 正在落笔时调用

Draw3 侧读到的事实：

| 对象 | 行为 | 位置 |
| --- | --- | --- |
| 状态应用时机 | 绘制线程在帧边界读桥快照后 `SetSelectionMode` / `SetActiveTool`；注释写明“活动 contact 可能仍锁存旧工具” | `D3Host:3696-3732` |
| 新落下的接触 | 选择态只影响新的 Down：桌面与放映丢弃到终态，白板转为平移 | `D3Ctl:4964-4974, 5721-5752, 28072` |
| 进行中的鼠标笔画 | 下一次移动时收为 `Cancelled`（注释“选择切换不是可靠 Up，收为 Cancelled”） | `Inkeys/Inkeys/Drawing/Draw3/Draw3.MouseInput.h:129-137` |
| 进行中的形状编辑或构造 | 以 `CanvasFocusEndReason::SelectionMode` 结束 | `Inkeys/Inkeys/Drawing/Draw3/Draw3.ShapeRuntimeActions.inl:745-760` |
| 活动笔画的样式 | Down 时锁存，不随后续快照变化 | `.trellis/spec/native-desktop/draw3-integration.md:275` |
| 进行中的触摸或笔的笔画（RTS / 指针后端） | **未找到**因 `selectionMode` 翻转而取消或提前收尾的代码。检索了 `D3Ctl` 中全部 `window_.SelectionMode()` 的使用点（`:24960, 26061, 26261, 26298, 26570, 27951, 28072, 28395, 28426, 33269` 等），都是新接触分流、光标、触觉、计时器与输出目标，没有作用于已建立笔画的分支 | — |
| 画布窗口穿透 | 状态线程在选择态下把画布窗口改为穿透，判断里没有“是否有活动接触”的条件 | `State:1273-1284` |
| “是否有活动接触”的对外事实 | `HostRuntimeSnapshot`（`Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.h:420-498`）没有这样的字段。只有绘制开始与结束的回调，转给主栏用于自动收起（`Main:4481-4487`） | — |

**推断**：调用 `ChangeStateModeToSelection` 本身是线程安全的（锁加修订号），不会破坏状态；但进行中的触摸或笔的笔画不会被它主动结束——笔画按落下时的工具继续，同时画布窗口会被改为穿透。穿透之后该笔画的后续输入如何到达、何时收到终态，取决于输入后端，本次没有读到直接证据。

### 5.3 现有代码在类似场景的收尾方式

| 场景 | 做法 | 位置 |
| --- | --- | --- |
| PPT 结束放映 | 业务请求只发起退出；Selection 与穿透由可信的会话结束边沿统一收尾（注释 `Ppt:1765`）。`EndSession`（`Ppt:1091-1117`）撤会话；随后 `CompletePresentationExitStateMode(exitModeRevision, exitWorkspaceEpoch)`（`Ppt:1425-1437`）只在**修订号仍等于退出时记录的值**时才进入选择（注释“若此后用户主动换工具，旧退出不得覆盖它”，`Ppt:1430`）。内部走 `SwitchWorkspaceStateMode(Desktop, primaryOnly, &exitRevision, …)` → `ApplyExitSelectionLocked`（`State:2036-2072`） | 见左 |
| 切到白板 | 先关 Draw3 的落笔准入，再做别的：`RequestWhiteboardActive` → `CloseWorkspaceAdmission`（`State:1853-1854, 508-518`）→ `SetProductWorkspaceTransitionPending(revision, true, …)`。状态线程开始事务时依次：恢复目标工作区工具并发布（`State:5446-5451`）、`PageControl::CancelPointerCapture()`、`Bar::CollapseAuxiliaryPanels(true)`、`SetProductActivationAllowed(false)`（`State:5452-5454`）。结束时再恢复一次工具并重开准入（`State:5347-5380`） | 见左 |
| 快捷键退出批注（分离式） | 取“快捷键租约”（期间 Draw3 拒收新接触）→ 发布 Clear → 等回执 → 再进入选择；释放租约后若绘制线程尚未应用选择态，继续拒收（`BarKey:184-201, 122-128`；`D3Host:6315-6335`） | 见左 |
| 嵌套手势中的快捷键 | 交互线程在控件按压协程内只收包不执行，先取消当前指针手势，回到顶层再执行（`BarInt:1659-1665`；`BarKey:306-307, 361-363`） | 见左 |
| 画布致命故障 | 只隐藏画布并改穿透，不改工具（`ReleaseFatalDraw3Surfaces`，`State:840-863`；调用 `State:1212-1219`） | 见左 |
| Draw3 意外停止（教学安全模式） | 记日志后受控退出或上报致命故障（`Main:4632-4665`） | 见左 |
| 清空按钮双击进入选择 | `ChangeStateModeToSelection()`（`BarBtn:101-107`） | 见左 |

---

## 6. 线程模型

### 6.1 谁在读写工具状态

| 线程 | 证据 | 做什么 |
| --- | --- | --- |
| UI3 交互线程（输入 owner） | 创建 `Inkeys/Inkeys/UI/Bar/Bar.Initialization.cpp:247`；循环 `BarUISetClass::Interact`（`BarInt:9264-9312`） | 按钮 `clickFunc`、面板控件、快捷键业务（`BarInt:8851`）。桌面与白板宿主实例都由它泵（`Inkeys/Inkeys/UI/UI3/UI3.HostInput.cpp:237-254`） |
| 主栏业务队列（线程池上的单个 STA 排空任务） | `BarInt:2040-2107` | 组件的 Shell / COM 动作；`RestoreToolAfterShapeEditing`（`Main:164-166`） |
| `PptInfo` 线程 | `Ppt:1635` | `SyncPrimaryWorkspaceStateMode`、`CompletePresentationExitStateMode`、`ChangeStateModeToPptAnnotation` |
| `StateMonitoring` 线程 | `Main:4593`；`State:5268` | 白板进出时的工具恢复、画布窗口显隐与穿透 |
| 主线程 | `Main:4680-4693` | 白板请求、`ChangeStateModeToPenIfIdle` |
| 设置渲染线程 | `Setting.cpp:4308, 5683` | `SetSelectAndClickThroughMode`、`SetCanvasDebugEnabled`。该线程上 `SyncDraw3State` 不同步执行，改投设置业务队列（`DeferDraw3SyncIfRendering`，`Setting.cpp:6427-6433`；`State:1581`） |
| 键盘服务线程 | `KbSvc:146-219` | 只匹配与入队，不碰状态 |
| Draw3 绘制与输入线程 | `D3Host:3696-3731` | 只读桥快照 |

结论：`IdtState` 的状态函数本来就被多条线程调用，靠 `stateModeTransitionMutex` 加修订号串行；没有“只能在某一条线程上调用”的约束。持锁期间不进入窗口或 UI（多处注释，如 `State:702, 1957, 2649`）。

### 6.2 现有的跨线程设施

| 设施 | 位置 | 性质 |
| --- | --- | --- |
| 状态锁加修订号 | `State:47, 87`；`…IfRevision` 族 | 调用方先取修订号，提交时比对，过期请求被拒 |
| `Inkeys::UI::UI3::QueueInteractionComponentAction(fn)` | `Inkeys/Inkeys/UI/UI3/UI3.HostInput.cppm:59-60`；`UI3.HostInput.cpp:343-349` → `BarInt:2207-2210` → `SubmitInteractionBusiness`（`BarInt:2082-2107`） | 任意线程可投；在主栏业务队列线程上执行（不是交互线程）；容量 128；没有主内容处理器、处于离屏 worker、退出中时返回 false；执行前会校验投递时捕获的主栏动作身份（`BarInt:2059-2061`），场景已变则静默丢弃。现有外部用例：`Main:154-169`，带“拥塞时保留最新一条、下次重试”的写法 |
| `Inkeys::UI::Bar::RefreshToolState()` | `Bar.Main.cpp:676-680` | 任意线程可调；重算桌面主栏按钮状态并请求一帧 |
| `BarUISetClass::UpdateRendering(updateState)` | `Bar.Main.cpp:487-519` | 桌面实例在白板期间停放，此时只递增 `hostedBarInputsRevision` 并唤醒交互线程（`:490-494`），白板宿主实例据此重算（`BarInt:9182-9195`） |
| `NotifyHostedBarInputsChanged()` / `WakeInteractionWorker()` | `Bar.Main.cpp:597-601`；`UI3.HostInput.cpp:389` | 原子修订号加唤醒 |
| 快捷键开关掩码 `Keyboard::SetEnabled(mask)` | `KbSvc:260-273`；原子 `enabledState`（掩码与代次同值发布，`KbSvc:24-25`） | 任意线程可调；键盘线程异步注册或注销热键 |
| 快捷键路由快照 `Keyboard::PublishRoute` | `BarKey:340-342`；`Inkeys/Inkeys/Input/KeyboardShortcuts.h:15-21` | 交互线程发布 `annotation / textInput / modal / businessReady`；键盘线程原子读取 |
| 状态指示器命令队列 | `Bar.StatusIndicator.cpp:55-64, 107-112` | 任意线程发布，渲染时消费 |
| 设置业务队列 | `QueueBusiness`，`Setting.cpp:6422, 6431` | FIFO 单 worker |
| PPT 业务队列 | `QueuePptUiBusinessCommand`，`Ppt:1609-1616, 1645-1660` | 条件变量加 deque |
| 插件运行时 | 每插件一条工作线程；`Post` / `SetTimer`；设置页用 `Host::Snapshot()` 取 `shared_ptr<const View>`（`Inkeys/Inkeys/Plugin/Plugin.Host.cppm:88-89`）；`closed` 标志后服务入口返回 `E_ABORT`（`Inkeys/Inkeys/Plugin/Plugin.Runtime.cpp:99-105, 714` 等） | 规范 `.trellis/spec/native-desktop/plugin-host.md:68-73`：宿主线程不调用插件代码；宿主服务不得持宿主锁调用插件代码（`:32`） |

### 6.3 插件生命周期里可挂“自动解除”的位置

| 事件 | 位置 |
| --- | --- |
| 运行期隔离 | `Quarantine`，`Plugin.Runtime.cpp:366-389`（清队列与定时器、置 `Quarantined`、自动禁用） |
| 阶段回调返回失败 | `SetOutcome(…, StartupFailed, …)`，`Plugin.Runtime.cpp:496, 542` |
| 正常退出回调完成 | `SetOutcome(…, Stopped, …)`，`Plugin.Runtime.cpp:556` |
| 宿主退出 | `ShutdownRuntime`，`Plugin.Runtime.cpp:986`；调用点 `Main:4764` |
| 状态统一出口 | `SetOutcome`，`Plugin.Runtime.cpp:294` |

`Inkeys.Plugin.Runtime` 不依赖宿主全局状态，宿主能力经 `RuntimeOptions` 的函数指针注入（`Inkeys/Inkeys/Plugin/Plugin.Runtime.cppm:23-36`）；现有的 `autoDisable` 回调就是这种形式。

---

## 7. 快捷键系统

### 7.1 注册

| 项 | 位置 |
| --- | --- |
| 全局热键 Ctrl+Alt+X | `RegisterHotKey(nullptr, HotkeyId, MOD_CONTROL \| MOD_ALT \| MOD_NOREPEAT, 'X')`，`KbSvc:88`；线程级注册（窗口句柄为空），在键盘服务线程 |
| 低级键盘钩子 | `SetWindowsHookExW(WH_KEYBOARD_LL, …)`，`KbSvc:167`；匹配 Ctrl+Z、Ctrl+Shift+Z、Ctrl+Y、Ctrl+Delete、Ctrl+Q（`KbTr:126-139`） |
| 服务线程 | `KbSvc:146-219`；启动 `Keyboard::Start()` 在 `Bar.Initialization.cpp:229`，停止 `:242, 254` |
| 命令集 | 固定枚举 `Command { ToggleAnnotation, Undo, RedoY, RedoShiftZ, Clear, Freeze }`，`Inkeys/Inkeys/Input/KeyboardShortcuts.h:7` |
| 开关 | 配置 `Input.Shortcuts.*`（`Inkeys/Inkeys/Other/Other.Config.cppm:650-651`）；启动时 `Bar.Initialization.cpp:221-228`；设置页 `Setting.cpp:4323-4337`。`ToggleAnnotation` 位关闭时热键被注销、组合键交还系统（`KbSvc:59-92`） |

其他键盘入口：全仓检索 `RegisterHotKey`、`WM_HOTKEY`、`TranslateAccelerator`、`WH_KEYBOARD`，除上述外只有消息框与设置窗口自己的 `WM_KEYDOWN` 处理（`Inkeys/Inkeys/UI/MessageBox/MessageBox.Window.cpp:1487, 1510`；`Setting.cpp:2035`），与工具切换无关。**没有窗口内加速键表。**

### 7.2 分发

1. 键盘线程：`WM_HOTKEY` → `bridge.HandleHotkey`（`KbSvc:193-202`）→ `Matcher::Hotkey`（`KbTr:244-253`）。条件只有：路由可信、心跳新鲜、非 `modal`、`businessReady`、开关位打开。**不看当前是否在批注**（往返键两个方向都要用）。通过则写入容量 256 的单生产者单消费者环（`KbTr:259`）。
2. 钩子回调与热键处理的约束：只做匹配与有界入队，禁止业务锁、分配、UI、配置、磁盘、日志（`.trellis/spec/native-desktop/keyboard-shortcuts.md:22`）。
3. 交互线程：`BarKeyboardShortcutOwner::Poll`（`BarKey:307-364`）每轮先发布路由（`:340-342`），再 `TryPop` 最多 16 条进入自己的队列（`:343-349`），`dispatch=true` 时 `Drain`（`:274-303`）→ `Dispatch`（`:202-258`）。调用点：顶层循环 `BarInt:8851`（执行）、嵌套等待 `BarInt:1660`（只收包并取消当前手势）。
4. `Dispatch` 的往返分支（`BarKey:204-232`）：
   - 当前为电脑操作 → `ChangeStateModeForShortcutIfRevision(true, …)`（`:213-219`）——**这是快捷键“进入批注”的唯一调用点**。
   - 当前为批注 → 分离式且非白板走“先清空再选择”（`:222-229`），否则直接 `Select`（`:230`）。
5. 状态内核：`ChangeStateModeForShortcutIfRevision`，`State:2597-2626`；进入批注的分支在 `:2605-2618`。

### 7.3 让快捷键“进入批注”也被拒绝，可放检查的位置（事实）

| 位置 | 所在线程 | 现有同类门控 |
| --- | --- | --- |
| `State:2605-2618`（恢复批注分支） | 交互线程，持状态锁 | 修订号、`WhiteboardSwitching()`、当前必须是电脑操作模式 |
| `BarKey:213-219`（`Dispatch` 的进入分支） | 交互线程 | `Current(intent, …)` 的身份校验（`BarKey:103-114`） |
| 路由快照的 `modal` / `businessReady`（`BarKey:316-320, 340-342`） | 交互线程发布、键盘线程读 | 置位后热键与钩子键都不再提交意图——**两个方向一起停**，退出批注的 X 也不再响应 |
| `Keyboard::SetEnabled` 的 `ToggleAnnotation` 位 | 任意线程 | 关闭即注销热键——同样是**两个方向一起停**，并且会改变“组合键是否被 Inkeys 占用” |

热键由系统注册，按下后无论是否执行，这个组合键都不会再传给前台程序（`RegisterHotKey` 的系统行为）。

---

## 8. 相关自检与无界面测试

### 8.1 产品内自检（`Inkeys.exe <开关>`，在配置、单实例、窗口初始化之前早退）

| 开关 | 入口 | 覆盖 |
| --- | --- | --- |
| `--state-mode-production-test` | `Main:2284-2294` → `RunConstructionAutoCollapseProductionTest` → `RunStateModeProductionTest`（`State:3384` 起）→ `RunThicknessFineDialProductionTest`（`BarInt:4427`） | 真实 `IdtState` 与桥。阶段名（`State` 行号）：`workspace-handoff-production` 3462、`workspace-tool-isolation` 3881、`cross-entry-equivalence` 4074、`repeated-intent-and-rapid-switch` 4112、`late-callback-rejection` 4134、`shape-finish-restores-entry-tool` 4192、`select-and-clickthrough-modes` 4217、`shortcut-conditional-roundtrip` 4372、`shortcut-whiteboard` 4406 等。内含快捷键 owner 自检（`State:4405, 4420` → `BarInt:503-511` → `BarKey:443, 638`）与 PPT 焦点自检（`State:3804` → `Ppt:867`）。规范 `.trellis/spec/native-desktop/cpp-conventions.md:182`、`keyboard-shortcuts.md:70` |
| `--shape-tool-state-test` | `Main:2278-2283` → `RunShapeToolStateProductionTest`（`State:3094`） | 形状工具状态 |
| `--ui3-input-worker-test` | `Main:2446-2448` → `RunSharedInteractionWorkerTests`（`BarInt:2576`） | 共享输入泵、按钮点击（自检内替换 `clickFunc`，`BarInt:2684, 2785`）、组件业务队列（`BarInt:2747`） |
| `--ui3-host-offscreen-test` | `Main:2265-2270` → `Inkeys/Inkeys/UI/Bar/Bar.Host.Test.cpp:5943` | 第二宿主；`DispatchButtonAction` 在桌面可执行、在预览被拒（`Bar.Host.Test.cpp:5309-5311`）；`ResolveMainBarPresentation` 对照（`:929`） |
| `--bar-eraser-offscreen-test` | `Main:2433-2435` → `Inkeys/Inkeys/UI/Bar/Bar.EraserAttribute.Test.cpp:776` | 主栏离屏渲染；直接调用按钮 `clickFunc`（`:1332-1352, 2179-2184`） |
| `--ui3-attribute-dirty-test` | `Main:2272-2277` | 主栏自动脏区（改按钮外观时相关） |
| `--pen-width-production-test` | `Main:2313-2322` | 笔宽状态（自检里调用 `ChangeStateModeToPenTool`） |
| `--plugin-host-test <目录>` | `Main:1970-1981` → `RunRuntimeSelfTest` | 插件运行时；只在 `INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` 构建里可用（`plugin-host.md:98`） |
| `--draw3-hidden-test` | `Main:2523` | 隐藏窗口 Draw3，经 `ChangeStateModeTo*` 切工具（`Draw3.HiddenWindowTest.cpp:4085-4090`）。**会创建窗口与 Draw3 Host** |

`Main:2265-2294, 2313-2322` 这几段自身不在 `#if INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` 内（该区间的条件编译只有 `Main:2299-2304`）；被调函数内部是否受该宏影响未逐个核对。

### 8.2 无界面测试工程（`InkeysHeadlessTests.exe`，仓库根 `InkeysHeadlessTests/`）

- 开关解析：`InkeysHeadlessTests/animation_tests.cpp:1771-1845`。相关的有 `--plugin-only`（`:1829`）、`--no-window`（`:1845`）。
- 相关用例文件：`keyboard_shortcut_input_tests.cpp:56`（`Matcher` / `Bridge` 传输）、`keyboard_shortcut_config_tests.cpp:16`、`status_indicator_tests.cpp:59`、`bar_layout_model_tests.cpp:291`、`toggle_click_coalescer_tests.cpp:156`、`draw3_mouse_input_tests.cpp`、`plugin_tests.cpp:309`。
- 键盘快捷键与主栏没有专项开关（在 `:1771-1845` 的开关列表里未找到），随默认全量或 `--no-window` 运行。
- 注意事项（`plugin-host.md:145`）：先构建再跑；不认识某开关的旧测试程序会跑起整套默认用例。

### 8.3 按改动位置对应的最小集合（事实对应，不含建议顺序）

| 改动位置 | 直接覆盖它的自检 |
| --- | --- |
| `IdtState` 的状态函数 | `--state-mode-production-test`、`--shape-tool-state-test` |
| `Dispatch` / 快捷键 owner | `--state-mode-production-test`（内含）；`KbTr` 有改动时加无界面的 `keyboard_shortcut_input_tests` |
| `DispatchButtonAction`、命中循环 | `--ui3-input-worker-test`、`--ui3-host-offscreen-test` |
| `ResolveMainBarPresentation`、按钮灰显 | `--ui3-host-offscreen-test`、`--bar-eraser-offscreen-test`、`--ui3-attribute-dirty-test` |
| 悬停提示 | `--ui3-host-offscreen-test`（三处接入点之一是预览）；`--ui3-attribute-dirty-test` |
| 插件运行时与清单 | `InkeysHeadlessTests.exe --plugin-only`、`--plugin-host-test` |
| PPT 接管 | `--state-mode-production-test`（`ppt-focus-business`、`late-callback-rejection`） |

---

## 实现时要注意的风险

以下只列由代码事实直接推出的风险，不含做法。

1. **“进入批注”没有单一函数可拦。** 写入点 15 处；其中工作区恢复（`RestoreWorkspaceStateModeLocked`，`State:1970-2016`）是整份替换 `stateMode`，由状态线程在白板进出、PPT 场次变化时调用，不经过任何 `ChangeStateModeTo*`。白板首次进入的默认工具就是画笔（`State:1979-1984`）。只在按钮和快捷键处拦，进白板、PPT 接管、穿透恢复、定格恢复、崩溃恢复这几条都会漏。
2. **“进入批注”与“进入白板”在代码里是耦合的。** 白板工作区默认批注；而白板的“选择”是平移画布。起步清单把“进入白板”列为以后的功能点，但禁用“进入批注”时白板怎么算，需要先有定义。
3. **PPT 自动接管的调用顺序**：先让 PowerPoint 退出自己的批注工具（`Ppt:1578`），再切 Inkeys 的工具（`Ppt:1581`）。若拒绝发生在后一步，放映端的原生批注已经被关掉。
4. **两个运行时伴随按钮没有组件 ID**：穿透、画布调试（`BarBtn:637-679`）。穿透按钮与定格按钮都能把状态从穿透带回批注，画布调试按钮能从选择进入批注工具身份；按组件 ID 禁用覆盖不到没有 ID 的这两个。主按钮也不是带 ID 的按钮对象。
5. **清空按钮不走 `DispatchButtonAction`**（`BarInt:6871-6872`）。
6. **`WidgetState` 是三态互斥**（`UI3.Button.cppm:30-35`），内置预设按钮的状态按预设共享（`Bar.Button.cppm:186`）。一个按钮无法同时是“选中”和“禁用”；例如正在批注时禁用绘制按钮，选中高亮与灰显只能取其一。`ResolveMainBarPresentation` 的输入不含按钮 ID（`Bar.MainContent.cpp:24-25`），组件按钮一律落到 `default`。
7. **禁用的按钮现在收不到点击**（`BarInt:6797, 6606`）。“点一下灰按钮弹出原因”这类交互在现有命中循环里走不到。悬停提示能命中禁用按钮，但只在小尺寸模式加鼠标下出现；教室大屏以触摸和笔为主。
8. **主栏有桌面、白板宿主、组件页预览三种实例**。状态刷新入口不同：桌面 `RefreshToolState`；白板宿主靠 `hostedBarInputsRevision`（桌面实例停放时 `UpdateRendering` 会自动转发，`Bar.Main.cpp:490-494`）；预览实例单独调用 `ResolveMainBarPresentation`（`Bar.ContentInstance.cpp:2528-2535`）且 `actionsLive=false`。
9. **正在落笔时退出**：鼠标笔画与形状编辑会被结束；触摸与笔的进行中笔画没有找到主动收尾，画布窗口却会被改为穿透（见 5.2）。现有的“切白板”“快捷键清空后退出”都是先关 Draw3 的落笔准入再动状态；`ChangeStateModeToSelection` 单独调用不含这一步。
10. **`ChangeStateModeToSelectionFromButton` 带清空副作用**：分离式且页面有内容时它先发布 `Clear`（`State:2400-2405`），不是单纯的“回到选择”。
11. **旧请求覆盖新意图**：现有代码一律用修订号防这类问题（PPT 退出 `Ppt:1430-1432`、快捷键 `BarKey:103-114`）。策略触发的强制退出若不带修订号，会与用户同时进行的切换竞争。
12. **`QueueInteractionComponentAction` 会静默丢弃**：执行前校验投递时刻的主栏场景身份（`BarInt:2059-2061`），场景一变就不执行；队列满、退出中、没有主内容处理器时返回 false。它也不在交互线程上执行。用它投递“必须生效”的动作需要自己处理失败与重试（现有用例 `Main:154-169` 就带重试）。
13. **快捷键的两个“总闸”都是双向的**：路由的 `modal` 位与 `SetEnabled` 掩码会连“退出批注”一起停掉；后者还会注销热键，改变组合键的系统占用。
14. **键盘线程不能读带锁的策略表**（`keyboard-shortcuts.md:22`）。检查点若放在键盘线程，只能是原子读。
15. **设置渲染线程的限制**：该线程上 `SyncDraw3State` 被改投业务队列（`Setting.cpp:6427-6433`）；`SetCanvasDebugEnabled` 这条进入批注的路径就在这条线程上。
16. **持状态锁时不能进窗口或 UI**（`State:702, 1957, 2649` 的注释约束），也不能调用插件代码（`plugin-host.md:32`）。策略表若在状态锁内读取，读取本身不能再取会回调插件或进 UI 的锁。
17. **A1、A3 的 `clickFunc` 不加锁读全局 `stateMode`**（`BarBtn:359, 472`）。强制退出与点击并发时，按钮分支判断用的可能是旧值；最终状态仍由锁内事务决定。
18. **画布调试是借用工具身份的隐藏路径**（`State:2526-2545`）：对外显示为调试按钮高亮，底层却是批注工具，Draw3 会接收接触。

---

## Caveats / Not Found

- **任务指向不一致**：`python ./.trellis/scripts/task.py current --source` 返回的当前任务是 `.trellis/tasks/12-12-plugin-a-skeleton`；本文件按调用方明确给出的路径写在 `12-12-plugin-b-components/research/` 下。
- **未运行任何程序**：所有“运行时行为”均出自读代码。
- **进行中的触摸或笔的笔画在选择态翻转后的去向**：只确认了“没有找到主动取消的代码”和“画布窗口会被改穿透”。RTS 与 `WM_POINTER` 后端在窗口变为穿透后是否继续送达该接触的后续点与终态，没有追到（`D3Ctl` 约 3.7 万行，只按 `SelectionMode()` 的使用点核对）。
- **`HostRuntimeSnapshot` 之外是否有“当前有活动接触”的可读事实**：只查了该结构体与 `Draw3.Product.h` 的导出名，未找到；`ContactInputCoordinator` 内部接口未展开。
- **自检开关与 `INKEYS_ENABLE_UI3_PRESENTATION_HARNESS` 的关系**：只核对了 `Main:1930-2530` 的条件编译行；被调自检函数体是否整体受该宏控制未逐个核对。
- **无界面测试工程的默认用例清单**：只读了开关解析段，没有逐项列出默认运行哪些用例。
- **主按钮（折叠、关闭）与状态指示器的点击路径**：只定位到入口（`BarInt:6770-6784, 8881`），未展开。
- **`PageControl`（白板与 PPT 翻页控件）**：按状态函数名检索无命中，据此认为它不切换工具；控件内部未逐行阅读。
- **`Bar.ShapeEditor.cpp`、`Bar.RecallAttribute.cpp`**：按状态函数名检索无命中，未逐行阅读。
- **早期调查 `12-12-plugin-framework/research/inkeys-current-state.md` 的行号**：其 D11、D12 引用的行号多数已偏移（例如 `IdtMain.cpp` 的线程创建由 4561-4588 变为 4590-4612，插件初始化由 3855 变为 3885 附近）；本文行号均为重新核对后的值。
- **同目录的其他研究文件**：写入时发现 `research/` 下已有 `pr-278-review.md` 与 `settings-and-shortcut-guard.md`（非本次产出），未读取、未改动；两者与本文是否有重叠或出入未核对。
