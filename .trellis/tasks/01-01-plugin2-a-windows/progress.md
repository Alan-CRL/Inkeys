# 第 1 阶段进展（2027-01-01）

代码、测试、示例、规范都已写完，**没有提交**。用户当时不在电脑前。

## 做了什么

- 窗口服务：`Window.External.h`（新）、`Window.cpp/.cppm`；定格排除接在 `IdtMagnification.cpp`。
- 插件服务：`abi.h`、`Plugin.Runtime`、`Plugin.Host`（`WindowFunctions`）。
- SDK 仓库：`abi.h`、`plugin.hpp`、C# 封装；两份 Hello 新增“窗口层级示例”按钮。
- 测试：`platform/external-window*` 五项、`app/plugin-windows`。逐一去掉三处关键保护后，对应用例都会失败。
- 规范：`plugin-host.md` 3.9.1，`canvas-freeze-boundaries.md`“插件窗口与覆盖层”。

## 验证结果

- 最终代码全量：265 通过，2 失败。失败的 `modeler/contact`、`modeler/thin-stroke` 在改动前的 dev 上每次都失败。`app/draw3-layers` 偶尔不稳定，改动前也有。
- 编译：x64 Test、Win32 Release、ARM64 Release 都通过。32 位与 ARM64 只编译，没有运行。
- 独立复审（codex/gpt-6.3-astra）两轮：第一轮 3 条，1 条成立并已修（取消置顶前再核对句柄），2 条经核对不成立；第二轮没有发现成立的缺陷。
- 覆盖率那轮 `external-window-drawing-anchor` 首跑失败过一次：窗口线程首次激活时加载系统文字输入组件，超过 1.5 秒命令时限。用例里已禁用输入法。

## 实机反馈

- 2027-01-01：示例窗口换点位没有反应。原因：已置顶的窗口换点位时只改归属、没有重排；对当前点位再按一次被忽略。已修，补了按用户操作顺序的用例；宿主与示例补了日志，示例显示当前点位。
- 2027-01-01：挂接后拖动卡顿。已查明是共用输入队列所致，**尚未修**，等用户同意；证据与验证过的修法见 `research/cross-thread-owner.md` 末节。
- 2027-01-01：第三轮复审指出换点位的修复有时序缺陷，用例复现后已修：位置调整改到窗口线程、抬根之后执行。

## 没有查清的问题

C# Hello 的 `--tool plugin` 自检崩溃过**一次**（访问冲突），原因未知。

- 已知：发生在插件运行期间，不是进程收尾；输出里没有 .NET 的致命错误文字，所以出错线程上没有托管代码；当时刚编译完，是 .NET 约 80 分钟来第一次冷启动，与 C++ 自检同时运行。
- 之后 180 多次没有复现，含并行、低优先级、启动超时、随机打乱线程时序。
- 不能断定是本次改动引入，也不能排除。
- 再出现时用 `research/probe/crashwatch.cpp`（`build.cmd crashwatch` 编译）运行，会打印出错线程的调用栈。

## 等用户

1. 实机验收：AC2–AC6、AC8，含真实放映、白板、定格画面。Win7 单列。
2. 插件窗口停住时主栏能否照常点击：需要真实鼠标操作。
3. 是否提交：主仓库与 SDK 仓库各一次，需要 1Password 确认。

本机默认 Python 3.9 跑测试运行器会在清理时报错，用 `py -3.13 Tests/run.py`。
