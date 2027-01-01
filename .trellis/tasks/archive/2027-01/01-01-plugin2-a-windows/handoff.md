# 交接：插件能力扩展第 1 阶段（2027-01-01）

给压缩对话之后的自己，或接手的人。先读完这份，再按第 2 节的顺序读其他文档。

> **已实施，最新状态看 [progress.md](progress.md)**。下面第 1 节是开工前的记录。

## 1. 现在到哪了

- 分支 `feature/plugin2`，基于 dev 的 `e7cdea1a7`。dev 比 origin/dev 多 8 个提交，都未推送。
- 只写了规划文档，**没有改产品代码，没有提交**。两个任务目录是未跟踪文件，切换分支或清理时注意别丢。
- 任务状态 `planning`。第 1 阶段的计划已完整发给用户，用户补充了“定格排除要单独登记”，已写进文档；用户明确说过现在不开始。
- 相关仓库（`E:\Project\Inkeys\PlugIn\SDK`、`IslandCaller`、`SecRandom`，`E:\Project\Inkeys\website`）都在 `main`，写本文时工作区干净。

**下一步**：等用户说开工。之后：

1. `git status --short --branch`，确认仍在 `feature/plugin2`，没有别人的改动。
2. `python ./.trellis/scripts/task.py start 01-01-plugin2-a-windows`。
3. 从 `implement.md` 第 0 步的实验开始，实验通过才改产品代码。

## 2. 文档在哪

| 文档 | 内容 |
| --- | --- |
| 本目录 `prd.md` | 第 1 阶段需求 R1–R9、验收 AC1–AC9、已确认事实 F1–F9（带行号） |
| 本目录 `design.md` | 接口草案、线程与锁、置顶维护、销毁顺序、风险与退路 |
| 本目录 `implement.md` | 实验、分步清单、检查点、验证规则 |
| `../01-01-plugin2-framework/prd.md` | 四个阶段的需求与用户裁定 |
| `../01-01-plugin2-framework/design.md` | 跨阶段约定、状态通知与指示器草案 |
| `../01-01-plugin2-framework/research/stage-notes.md` | 第 2–4 阶段的代码位置、开工前要问用户的事 |

## 3. 用户已经定了的，不要再问

**整体**

- 依次做：窗口层级 → 界面读取与操控 → UI3 窗口 → 计时器与 SDK 0.3.0。每个阶段开工前先输出细节给用户确认。
- 用户提的问题在对话里直接问答。

**第 1 阶段**

- 查询只限 Inkeys 自己的窗口。
- 只支持把插件窗口挂到预设点位，不做整个覆盖层的置顶开关，不调整 Inkeys 内部窗口。
- “绘制”点位与设置窗口一样自动切换。
- 固定点位（主栏、画布）的窗口进入白板后继续显示并置顶（用户选 A）。
- 定格排除与设置窗口的效果一样，但要**单独登记**：插件交出自己创建的 HWND；第 3 阶段的 UI3 窗口直接做成窗口设置。挂接不会自动登记。

**后续阶段**

- 第 2 阶段：能枚举、查询、点击、长按界面按钮，包括二级面板、翻页按钮和其他插件的按钮；不做命名动作，不改按钮属性；停靠与位置只临时生效；有状态通知；可注册状态指示器，用户能在设置里开关。
- 第 3 阶段：插件只登记控件、改状态，主渲染线程统一绘制，脏区与调试外框由 UI3 管理；不新增控件种类；自绘区的做法由实现方定；C# 主要用宿主自带图元。
- 第 4 阶段：计时器用 C++，功能以后再定。

**已告诉用户、用户没有提出异议的规则**（没有逐条明确批准，开工时如有变化要说明）

- 插件工作线程上创建的窗口拒绝挂接。
- 插件窗口卡死时暂时解除，恢复后挂回；随置顶刷新检查，默认约 3 秒一次。
- “画布”点位挂接时排在主栏之下，之后先后不作保证。
- 每个插件最多挂 16 个窗口；定格登记另计 16 个。

## 4. 关键代码位置

路径相对 `Inkeys/Inkeys/`，行号对应 `e7cdea1a7`。

| 要改的事 | 位置 |
| --- | --- |
| 归属链与建窗 | `Window/Window.cpp` 1706 `CreateWindowFor`、4880 `CreateDynamic` |
| 销毁 | `Window/Window.cpp` 2003 `DestroyGroup`、2029 `DestroyWindowFor`、其后的 `RollbackCreation`、4930 `DestroyDynamic` |
| 置顶 | `Window/Window.cpp` 2769 `RejoinStrayedMembers`、2790 `RaiseEnvironmentRoot`；`Window/Window.ZOrderPolicy.h` |
| 设置窗口改挂 | `Window/Window.cpp` 763 `RequestSettingOwner`、4531 命令执行处；策略在 `Window/Window.cppm` 58，驱动在 `Inkeys/IdtState.cpp` 160–300 |
| 定格排除 | `Inkeys/IdtMagnification.cpp` 95 起；`UI/Freeze/Freeze.MagnifierCoordinator.h` |
| 插件服务的写法 | `Plugin/Plugin.Runtime.cpp` 1595 `PolicyTokenHandle` 与其后的 `PolicyService::Deny`、1737 `QueryService` |
| 停止时收回 | `Plugin/Plugin.Runtime.cpp` 845 `RevokeHostRegistrations`；`RuntimeOptions::pluginStopped` |
| 退出顺序 | `Inkeys/IdtMain.cpp` 3168，插件先于窗口服务停止 |

## 5. 最容易踩的坑

1. **插件工作线程不处理窗口消息**。在插件回调里直接建的窗口不能挂，必须拒绝；示例要另开线程并自己处理消息。
2. **服务方法不能等待窗口线程**，否则会与“窗口线程正向插件窗口发消息”互相等待而死锁。
3. **设置窗口有三种状态**，选择状态下没有 owner，也不置顶。“绘制”点位跟随它的实际 owner，不要另写一套判断。
4. **系统会连带销毁 owned 窗口**。所有 `DestroyWindow` 之前都要先解除，包括白板候选窗口与创建失败的回滚。
5. **宿主退出时先解除挂接，再通知插件退出**。
6. 对根置顶救不回断开的链，必须逐个补。
7. 白板期间不抬桌面根，固定点位的窗口要单独补置顶，并且不能带出已隐藏的桌面组。
8. 挂接与定格排除是两张互不相关的表。
9. 两份 `abi.h` 必须逐字节一致（UTF-8 BOM、CRLF）；接口版本号现在不要改。

## 6. 还没有验证的假设

跨线程改 owner 是否立即返回，以及插件窗口卡死时对主栏的影响，都没有实测。设计依赖它们，所以实验排在最前面；不成立时的退路在 `design.md` 第 7 节，影响使用效果时先问用户。Win7 本机测不了，列为用户实机项。

## 7. 做事方式

- 用中文，写得直白。
- 测试只用 `python Tests/run.py`；每轮开始前先执行 `--board`，把地址发给用户。
- 慢命令拆成互不依赖的部分并行跑，自己写的测量脚本控制在一分钟左右；该做的检查一项不少。
- **开窗测试已获允许**（用户 2027-01-01 原话：“同时过程中开窗测试也可用”）。用户没有明说是否包括抢前台和模拟输入，所以 `[desktop]` 用例仍按 `testing.md` 走申请。
- **独立复审用模型 `codex/gpt-6.3-astra`**（用户指定）：先查 `orchestrator_capabilities`，再用 `delegate_task` 派发。该模型不可用时告诉用户，不要自行换模型。
- 没有用户要求不提交、不推送。本机提交由 1Password 签名，需要用户在场确认；失败时不要绕过签名。
- 用 Python 改中文文档时走标准输入并设 `PYTHONUTF8=1`；存成脚本文件直接运行时出过编码错误。

## 8. 规范要直接读原文

下面三份超过自动注入上限，子代理只会看到被截断的前半部分，派发时要让它自己打开对应章节：

- `.trellis/spec/native-desktop/plugin-host.md`：3.1、3.4、3.9、第 4 节。
- `.trellis/spec/native-desktop/canvas-freeze-boundaries.md`：“Overlay 根窗口置顶”一节（约 216–280 行），定格排除表（约 398–438 行）。
- `.trellis/spec/native-desktop/whiteboard.md`：独立白板窗口与事务步骤（约 222–340 行）。
