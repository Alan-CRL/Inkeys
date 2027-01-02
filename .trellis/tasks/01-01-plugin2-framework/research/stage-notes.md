# 后续阶段的记录（第 2–4 阶段）

2026-12-31 至 2027-01-01 讨论时查到的现状、待定事项与建议。行号对应 `0eb8fb5f3`；除另注明外，路径相对 `Inkeys/Inkeys/`。已裁定的需求以 `../prd.md` 为准；这里标“建议”的都没有定，开工前要和用户确认。

## 共通

- 插件接口：`Plugin/abi.h` 与 SDK 的 `include/inkeys/plugin/abi.h` 当前逐字节相同，版本 0.2.0。现有服务：log、paths、tasks、hostinfo、bar、settings、policy。
- 宿主给每个插件一条工作线程，回调都在上面串行执行，宿主线程不调用插件代码。事件经 `PostEvent` 排队送达。
- 新服务照 `PolicyService` 的写法：句柄最后一次释放等于撤销；登记后再检查一次插件是否已停止；`RevokeHostRegistrations` 统一收回。

## 第 2 阶段：界面读取与操控

### 现状

- 通用按钮 `UI3::ButtonClass`（`UI/UI3/UI3.Button.cppm` 81）没有 ID；主栏的 `BarButtonClass`（`UI/Bar/Bar.Button.cppm` 53）才有字符串 `id` 与 `clickFunc`。
- 列表容器 `ButtonListOf`（`UI/UI3/UI3.List.cppm` 17）的 `Snapshot()` 能取到强引用快照。
- 主栏按钮分固定区 A1、扩展区、固定区 A2（`Bar.Button.cppm` 112）。固定区是“不允许在界面删除的按钮”清单的来源。溢出与“更多”里的按钮由 `GetMoreButtonSnapshot()` 给出。
- 二级面板的列表有枚举 `PanelListId`（`UI/Bar/Bar.PanelLayoutModel.cppm` 14）：颜色、笔型、三种粗细、图形各页、橡皮尺寸与操作。
- 面板关闭按钮等不在列表里，状态是 `BarContentState` 的零散字段（`UI/Bar/Bar.State.cppm`）。
- 翻页按钮由 `UI/PageControl/` 另行管理，长按是按时间重复翻页（`PageControl.cpp` 3493）。
- 主栏点击的统一入口是 `BarUISetClass::DispatchButtonAction`（`UI/Bar/Bar.Interaction.cpp` 498），在交互线程上执行。
- 桌面主栏与白板主栏是不同实例，设置里的组件预览也是单独实例；预览不应暴露给插件。
- 场景快照 `GetWorkspaceSceneSnapshot()`（`Inkeys/IdtState.h` 183），含切换中与最小化。
- 停靠与位置的策略在 `UI/Bar/Bar.BottomDock.cppm`，已有“进入场景前的状态”与恢复逻辑，做临时停靠时要与它协调。
- 状态指示器：类型是固定枚举，开关是四个固定布尔值，容量 25（`UI/Bar/Bar.StatusIndicatorModel.cppm`）；发布与撤下为 `PublishStatusIndicator`、`RetireStatusIndicator`（`UI/Bar/Bar.Main.cppm` 2332 起）；设置页在 `UI/Setting/Setting.Pages.cpp` 2555 起。

### 开工前要确认（2027-01-01 已全部确认，结论见 `../../archive/2027-01/01-01-plugin2-b-ui/prd.md`）

1. 用户说“长按可以瞬间完成”：对主栏按钮，长按等于直接触发长按结果；对翻页按钮，长按本来是连续翻页，瞬间完成时翻一页还是可指定次数？
2. 桌面与白板各有一套主栏时，查询默认给当前场景的，还是两套都给？建议默认当前场景，并标明所属环境。
3. 二级面板没有展开时，里面的按钮能不能查到、能不能点？
4. 被策略禁用或灰显的按钮，插件点击时返回失败。建议如此，插件不能绕过禁用。
5. 临时停靠与位置：何时恢复（释放句柄、插件停止、场景切换），用户手动拖动之后是否就放弃恢复。建议以用户的拖动为准。
6. 多个插件同时改主栏位置时谁生效。
7. 固定按钮清单的稳定 ID 命名；列表外的关闭按钮怎样命名。
8. 状态通知的分类与内容（`../design.md` 第 2 节）用户说“可以，但要介绍得详细一些”，展开后的表已发给用户，尚未逐项确认。
9. 状态指示器：图标用现有字形还是允许插件自带；点击能否回调插件；常驻与短时两种是否都开放；用户的开关放在现有勾选项之后。

## 第 3 阶段：UI3 窗口

### 现状

- UI3 是 C++ 模块，接口里有 `std::function`、模板与 `ComPtr`，不能直接跨 DLL 或给 C# 用，需要另做一层声明式接口。
- 渲染管线客户端是固定枚举 `Client`（`UI/RenderPipeline/RenderPipeline.cppm` 68），一个调度线程串行出帧，只支持 30 / 60 帧。插件窗口要能动态登记，并保证一个窗口出错或过慢不拖住主栏。
- D2D 工厂是多线程类型（`RenderPipeline.cpp` 1154）。
- 分层窗口的绘制与提交已有现成封装：`FrameTarget`、`FrameTransaction`（`UI/UI3/UI3.Host.cppm` 33、148），输入走 `RegisterInteractionSurface`（`UI3.HostInput.cppm`）。
- 新增承载 UI3 的窗口必须遵守 `.trellis/spec/native-desktop/ui3-layers.md` 第 4、7 节，走 `SurfaceFramePipeline`；脏区调试外框由其中的 `SurfaceDebugOverlay` 统一提供。
- 现有控件与图元：按钮、列表、面板、取色器、长按进度、等待动效；矩形、超椭圆、SVG、PNG、文字。

### 开工前要确认

1. 自定义绘制区：建议插件录制 D2D 命令列表，主渲染线程回放。先做原型，看性能、设备重建、软硬件后端切换，以及插件录制错误命令时的后果。
2. 控件标识与更新方式：建议句柄加一次性提交，一批改动在同一帧生效。
3. 窗口的拖动、缩放、边界限制、焦点与键盘输入、DPI 与多显示器、位置记忆各由谁负责。
4. 窗口的创建选项要包含第 1 阶段的点位，以及“不进入定格画面”。
5. 窗口位于谁的线程。放在宿主线程上可以避开第 1 阶段“插件窗口卡死”的问题。
6. 每个插件的窗口数、控件数与图像尺寸上限。

已定（用户 2027-01-01）：深浅色等外观变化时，插件窗口即使空闲也要被唤醒重绘一次；配色由宿主的 UI 负责，插件不必自己换色。

## 第 4 阶段：计时器与 0.3.0

- 计时器用 C++，与 IslandCaller、SecRandom 一样放在 `E:\Project\Inkeys\PlugIn\` 下单独成仓库。是否随主程序内置提供：曾建议内置，用户说“具体的后面再定”。
- 待定功能：倒计时、正计时、当前时间，全屏大字、结束铃声、缩成小窗、随放映自动开始。
- 0.3.0 要改的地方：两份 `abi.h`、`plugin.hpp`、`dotnet/src/Inkeys.Plugin`（含包版本）、C++ 与 C# 模板、两个 Hello 示例、`schema/`、README。
- 0.x 要求次版本完全相等，所以 IslandCaller 与 SecRandom 的清单 `sdk` 字段和二进制都要更新，再放进主仓库 `Inkeys/src/plugin/builtin/`（资源在 `Inkeys/Inkeys.rc` 503 起）。用户目录里已安装的 0.2.0 版本如何升级，也要核对。
- 官网文档在 `E:\Project\Inkeys\website\docs\plugin\`（`abi.md`、`bar.md`、`csharp.md`、`samples.md`、`versioning.md`、`ai.md` 等），需新增窗口、界面、UI3 窗口三页。
- 官网还要改日志的说法（第 1.5 阶段起插件日志写进插件目录下的 `Logs\`）：`README.md`、`lifecycle.md` 的服务表与“日志写进 Inkeys 的日志文件”一句、`csharp.md`、`safety.md` 中讲异常写到哪里的段落，并补上 `Open`、`Started`、`State`、`FilePath`、`Directory`。
- 实机：Win7 与 Win11、x86 / x64 / ARM64，PowerPoint 与 WPS 放映，白板。

## 第 1 阶段留下的事（2027-01-01）

**还没有定论或没有测过**

- 每个插件单独的日志文件：已在第 1.5 阶段完成，见 `../../archive/2027-01/01-01-plugin2-a2-log/`。
- C# Hello 的 `--tool plugin` 自检崩溃过一次，原因未知，之后 180 多次没有复现。抓栈工具是第 1 阶段任务的 `research/probe/crashwatch.cpp`。
- 用户同意收尾时没有逐项说明实机结果。没有记录的有：停住时点主栏、放映、白板全过程、定格画面、挂接时的绘制与主栏动画、绘制状态下拖动设置窗口、Win7。

**后面阶段用得上的经验**

- 跨线程的 owner 关系会共用输入队列，并让抬根等待对方线程。第 3 阶段的 UI3 窗口若与窗口线程不在同一条线程上，也要走 `ExternalWindowHost`，不要另写一套挂接。
- 层级类改动要测“已经在位的窗口再换位置”和“对方反应慢”，只测首次挂接会漏。三轮静态复审也没发现换点位与卡顿，都是实机才暴露的。
- 隐藏桌面上的测试线程先调用 `ImmDisableIME(0)`；测试运行器用 `py -3.13`；不要用时限中断编译，会留下损坏的中间文件。

## 第 1.5 阶段留下的事（2027-01-01）

- 没有实测的项：只读目录、进程崩溃后的日志内容、更新与卸载时日志的去留、在设置页改日志等级。依据见归档任务 `prd.md` 的验收标准。
- 插件新实现的回调（例如第 2 阶段的状态通知）要把返回值交给 `ReportCallbackResult`，否则主日志看不到它出错。
- 给已有服务加能力时，可照 `inkeys.log` 的做法出第 2 版：C++ 派生自第 1 版，C# 把第 1 版的方法直接列在最前。
- `Tests/run.py --clean` 偶尔误报“回收站里找不到记录”并中断（核对早于回收站刷新），文件其实在回收站里，重跑即可。归档之后要带任务名：`--clean <任务目录名>`。

## 第 2 阶段留下的事（2027-01-01）

**没有测过或没有记录的**

- 用户同意提交时没有逐项说明实机结果：三种点位与进出放映、放映与白板里由插件翻页、指示器关闭后重启。
- 多显示器下移动主栏没有自动用例。
- 两个抢前台的用例没有跑（`app/draw3-whiteboard-window`、`platform/window-foreground`）。

**后面阶段用得上的经验**

- 第 3 阶段要让空闲的插件窗口在外观变化时重绘，可直接用 `INKEYS_STATE_APPEARANCE`；宿主侧唤醒窗口不要依赖插件是否订阅。
- 交互协程停在顶层不等于没有手势，很多面板逐条消息处理按住。凡是“没人操作时才做”的事都要再看 `BarPointerSessionActive`。
- 插件在启动回调里就会调用服务。结果与通知要用 `PostEventTo` 的 `whileStarting`，否则会丢。
- 交给宿主保管的插件对象都要能在正常停止时释放、在隔离或超时后放弃，照 `Instance::uiResults` 的做法。
- 借用场景切换的动画标志时，要分清动画来源，否则会影响进出放映的位置记忆。

**第 4 阶段要改的说明**：官网新增“界面”页，按钮清单以 SDK `README.md` 为准；`lifecycle.md` 的服务表补 `inkeys.ui`、`inkeys.state`、`inkeys.indicators`。

## 第 2.5、2.6 阶段留下的事（2027-01-02）

**后面阶段要注意的**

- 版本规则：0.y 相同即兼容，只增加服务时提高 z；发布前用去掉注释的 `abi.h` 与上一个发布标签逐行比较。C# 插件用不了 WinForms 与 WPF。
- 第 3 阶段的 UI3 窗口若放在宿主线程上，仍要遵守跨窗口层的规则（`plugin-host.md` 3.9.1）：超级置顶开启时，不同层的窗口不能直接改挂。隐藏桌面上的测试没有 UIAccess，必须用真机探测（归档任务 `01-02-plugin2-window-layer-fixes` 的 `research/probe`）。
- 官网插件文档只有简体中文，顶栏没有入口；第 3 阶段新增能力时同步补页。

**没有改、以后可以做的**

- 从白板返回绘制状态后，“绘制”点位的插件窗口排在主栏之下。接口没有约定两者的先后。
- 窗口挂接第三轮复审的 4 条改进与 1 条未确认项，见归档任务的 `research/review.md`。
- `app/page-control-hidden` 有用例自身的竞态：对“拿不到锁就先返回”的函数只试一次就断言，偶发失败。
- 没有实测：Windows 7 / 10、ARM64、超级置顶下的真实放映。
