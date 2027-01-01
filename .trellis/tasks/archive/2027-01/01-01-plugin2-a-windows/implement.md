# 实施步骤：窗口层级服务

用户明确同意开工后才执行 `task.py start`。

## 0. 先做实验（不改产品代码）

写在 `research/probe/`，参考 `../12-23-overlay-topmost-not-applied/research/probe/`。默认在隐藏桌面运行，需要时可在真实桌面开窗；各项可并行，单项不超过一分钟。结论写入 `research/cross-thread-owner.md`。

- [x] E1 对另一线程的窗口改 owner（挂上、解除），对方线程正常与停住时各耗时多少。
- [x] E2 对方线程停住时，对根 `SetWindowPos` 阻塞多久；解除挂接后是否立即恢复；`SWP_ASYNCWINDOWPOS` 是否有用。
- [x] E3 销毁 owner 是否连带销毁另一线程的 owned 窗口；先解除是否能避免。
- [x] E4 `SendMessageTimeoutW(SMTO_ABORTIFHUNG)` 在 20–50 毫秒时限下能否稳定识别停住的线程。
- [ ] 主栏点击是否受影响需要真实桌面与真实输入：开窗已获允许，抢前台或模拟输入之前再告知用户并取得同意；没同意就列为实机项。

**关口**：任何一项与设计前提不符，按 `design.md` 第 7 节修改设计；影响用户可见行为时先问用户。

## 1. 窗口服务

- [x] `Window.External.h`：点位、登记项、目标解析、状态推导。
- [x] `Inkeys.Window`：枚举、挂接、解除、按插件解除、状态、挂接窗口快照。
- [x] 销毁与重建的接入点：`DestroyWindowFor`、`RollbackCreation`、`CreateWindowFor`。
- [x] 设置窗口改挂命令里应用“绘制”点位。
- [x] `MaintainExternalWindows` 与 `RejoinStrayedMembers` 扩展；白板环境的单独补回。
- [x] 定格排除：独立登记表，`BuildCurrentFilterList` 追加；扩展 `TestFilterListValidationAndRefresh` 一类用例。
- [x] 测试 `platform/`（`[window]`，隐藏桌面，新文件）：固定点位层级、断链恢复、白板期间置顶、“绘制”三态与回退、目标销毁与重建、线程停住与恢复、句柄复用。纯逻辑另写 `[pure]` 用例。

检查点：默认测试通过后提交。

## 2. 插件接口

- [x] `abi.h` 追加接口；主仓库与 SDK 仓库两份逐字节一致（UTF-8 BOM、CRLF）。
- [x] `RuntimeOptions` 增加窗口能力的函数指针；服务与句柄实现；登记后二次检查是否已停止（照 `PolicyService::Deny` 的写法）。
- [x] 识别“窗口属于插件工作线程”，任意一个插件的工作线程都算。
- [x] 退出时先解除再投递退出回调。
- [x] 扩展 `platform/plugin`：错误码、数量上限、停止与出错后的收回、退出顺序。

检查点：默认测试通过后提交。

## 3. SDK

- [x] `plugin.hpp`：窗口列表、`WindowAttachment`（可移动，析构即解除）、`SetFreezeExcluded`。
- [x] C#：接口声明、结构体、`PluginBase` 方法，与 C++ 逐项对应。
- [x] 两个 Hello 示例：在自己的线程上创建一个小窗口，能切换三个点位、列出窗口、开关定格排除、模拟停住。
- [x] `--tool plugin` 自检分别加载两个 Hello。
- [x] 注释写明：窗口必须建在自己处理消息的线程上；C# 用 WinForms 或 WPF 时同理。

检查点：SDK 仓库单独提交。

## 4. 收尾

- [x] 更新规范：`plugin-host.md`（新增 `inkeys.windows` 一节）、`canvas-freeze-boundaries.md`（置顶成员与白板期间的例外、定格排除表的动态部分）。
- [x] `python Tests/run.py --all` 一次；新增用例后再跑 `--all --coverage`；最后 `--clean`。
- [x] `trellis-check`。
- [x] 独立复审：模型 `codex/gpt-6.3-astra`，用 `delegate_task` 新开。交给它需求、设计和完整差异，不附带自己的结论；主仓库与 SDK 仓库都要覆盖。复审提出的问题逐条核实，小问题自己改；复查时附上原任务说明、上轮发现与不同意见。
- [ ] 交用户实机：AC2–AC6、AC8，含真实放映与白板。Win7 单列。

## 验证规则

- 测试只用 `python Tests/run.py`；每轮开始前先执行 `--board` 并把地址发给用户（见 `testing.md`）。
- 已知的旧失败（`modeler/contact`、`platform/window` 的 `setting detaches from whiteboard before it closes` 及其连带）单独列出，不算本次造成，也不能报成“全部通过”。
- 重点回归：`platform/window`、`app/setting-owner-retry`、`app/whiteboard-command`、`platform/plugin`。

## 高风险文件

`Window/Window.cpp`（锁与线程、销毁顺序）、`Plugin/Plugin.Runtime.cpp`（停止与退出竞态）。这两处改完先单独看一遍差异，再继续下一步。
