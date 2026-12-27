# 主栏三处实例独立 · 技术设计

路径基准 `Inkeys/`（`IdtState.cpp` 在此目录）；UI 代码在 `Inkeys/UI/Bar/`。事实出处见 `research/current-state.md`。

## 1. 按实例所属工作区读取工具状态（R1、R2）

业务层已经有按工作区记忆的工具状态（`workspaceStateModes`），缺的是按指定工作区读取的接口，以及各 UI 实例改为只读自己的工作区。全局 `stateMode` 的结构不改。

### 新接口（`IdtState.cpp/.h`）

- `StateModeClass GetWorkspaceStateModeSnapshot(Workspace workspace)`，在 `stateModeTransitionMutex` 下读取，规则如下：
  - `stateModeWorkspace == workspace` 时返回实时 `stateMode`；
  - 否则返回 `workspaceStateModes[workspace]`；
  - 两者都没有时，返回与 `RestoreWorkspaceStateModeLocked`（:1978-2000）相同的默认值：白板为软笔，其他为选择。默认值的构造抽成一个共用函数，两处调用，保证不会分叉。
  - 返回前同样做 `ProjectSharedStyles(result, workspace)`，与 `GetCommittedWorkspaceStateSnapshot`（:1694-1704）一致。
- 只读接口，不迁移记忆，不发布 Bridge。

### 读取方改造

- 白板实例（`policy.TrimForWhiteboard()` 为真）：`Bar.RenderLoop.cpp:333`、`Bar.Interaction.cpp:9193`、`Bar.Main.cpp:500` 三处，原来读 `GetStateModeSnapshot()`，改为 `GetWorkspaceStateModeSnapshot(Workspace::Whiteboard)`。白板提交后，实时工作区就是白板，与现状等价；提交前（进入过程中）读到的是白板自己的记忆或默认值，不再借用桌面的“选择”。
- 桌面实例：现在读 `GetCommittedStateModeSnapshot()`。退出白板、尚未提交回桌面时，committed 仍是白板，桌面栏会短暂显示白板的工具。改为读“桌面实例所属的非白板工作区”：
  - 场景 desired 或 committed 中不是白板的那一个（Desktop 或 Presentation）；
  - 两者都是白板时，取进入白板前的工作区，即 `workspaceHandoff` 记录的来源。实现时以 IdtState 现有字段为准，不新增状态。
  - 这个工作区同样经 `GetWorkspaceStateModeSnapshot` 读取。
  - 桌面栏重载布局、切换语言时读实时状态的两处（`Bar.Button.cpp:1186`、`:1459`），同样改为读这个工作区。
- `Bar.Main.cpp:500` 的 `CurrentUi3FiniteMutation()` 分支（有限变更期间读实时状态）：保留它“读最新值”的意图，但限定在本实例所属的工作区。也就是说，当本实例的工作区正是实时工作区时，才等价于读实时状态。
- 组件页预览：不改，仍用沙盒工具。

### 不变量

- 工具记忆的写入、提交、回滚路径全部不改，只改读取方。
- PPT 放映（Presentation）沿用桌面实例的现有行为，只是读取来源改为按工作区显式指定。

## 2. 白板按钮固定语义（R3）

- 按钮回调签名是 `clickFunc(BarUISetClass& owner)`（`Bar.Button.cpp:620-628`），可以直接拿到实例策略。
- 在 `Bar.A2.cppm` 增加按实例解析的纯函数，例如 `ResolveBarWhiteboardButtonActionFor(bool whiteboardInstance, bool requested, bool minimized, failure)`：
  - 白板实例：只有 Close。失败取消的语义按现状保留。
  - 桌面实例：最小化时 Restore；未请求时 Open；已请求（包括正在进入）时 None。失败回滚后的取消按现状保留：`requested && failureRevision` 时走 cancel。
- `DispatchBarWhiteboardButtonAction` 增加实例参数，或新增一个重载，新增 None 分支。旧重载如果只剩测试在用，就一并迁移。

## 3. 跨实例双击保护（R4）

- 在 `Bar.A2.cppm`（或白板按钮所在模块）加一个进程级守卫：原子记录上一次由主栏白板按钮发出“进入/退出/恢复”请求的时刻，用 steady_clock 计时；任何实例的白板按钮在距该时刻 300 ms 内触发时，一律忽略。
- 300 ms 与 `BarToggleClickCoalescer` 的默认合并窗口取同一个常量（导出共用，不新写魔数）。
- 不复用实例内的 `BarToggleClickCoalescer`：它每个实例一份，管不到跨实例的连击。
- 失败取消路径不受这个窗口限制，否则失败后会立刻按不动。

## 4. 测试影响

- `IdtState.cpp` 的 `RunStateModeProductionTest`：`workspace-tool-isolation`（:3891）中 `cancel-before-whiteboard-entry-preserves-tool`（约 :3933）依赖“再点桌面按钮取消进入”，改为验证该操作无效；`stable-minimized-button-keeps-normal-resume-contract`（:3737）核对恢复语义未变。
- `Bar.Interaction.cpp` 的 `RunSharedInteractionWorkerTests`（:2619、:2668-2745）、`Bar.Host.Test.cpp:4330-4340`、`Bar.EraserAttribute.Test.cpp:1915-1940`：按新的读取来源调整期望。
- `Bar.A2` 的解析函数：在已有测试的位置同步改期望；不为覆盖率新增用例。

## 5. 风险与回滚

- 风险：桌面实例的“所属工作区”判定在 PPT 放映与白板之间切换时可能出现边界情况。实现时对照 `IdtState.cpp:2036/2063/5345/5359/5461` 几处 `RestoreWorkspaceStateModeLocked` 的调用顺序核对。
- 风险：读取方改动后，光标或其他读 `GetStateModeSnapshot()` 的地方（共约 278 处）仍按实时状态，这符合预期，因为实时工作区的工具就是生效的工具。本次只改主栏显示的读取点。
- 回滚：第 1 节（读取）与第 2、3 节（按钮）彼此独立，可以分别回退。
