# PR 278 只读审查（2026-12-13）

对象：`Alan-CRL/Inkeys` 的 PR 278 `feat(ipc): 接入 IslandCaller IpcLite 并复用命名管道组件`，作者 HickoryTrail，单个提交 `8851ee96`，基于 `origin/dev`（`c06697b1`），47 个文件，+423 / −315。本地只读引用 `refs/remotes/pr/278`。

## 改了什么

- **抽出共享命名管道**：`Helper/SecRandom.PipeIo.h` 改名为 `Helper/NamedPipe.h`，命名空间 `Inkeys::SecRandom::Detail` → `Inkeys::NamedPipe`；把原来写在 `Helper.SecRandom.cppm` 里的 `UniqueHandle`、连接循环、整段写入搬进这个头文件（`Connect`、`WriteAll`），新增 `DiscardUntilEof` 和 `TransferPipe` 的 `retainData` 参数、`RemainingPipeWait` 对“无期限”的处理。
- **SecRandom（即作者说的“改了 SR 的代码”）**：`Helper.SecRandom.cppm` 净减约 150 行，全部是把上面这些搬走后改为调用共享实现；协议（一行 JSON、`success` 解析、5000 毫秒整体超时、取消）没有动。错误文案有三处合并：管道被拒绝、设置读取模式失败，现在都归到“连接 SecRandom IPC 通道失败: …”。
- **新增 `Helper.IslandCaller.cppm`**：连 `\\.\pipe\IslandCaller.Lite`，连接预算 100 毫秒，一次写入固定 JSON 请求，然后读到服务端关闭连接为止并丢弃内容，所有失败静默。
- **`Business/ComponentActions.cpp`**：原来只给 SecRandom 闪抽用的后台线程管理改成通用的 `AsyncComponentAction`（每种动作最多一个在途请求、退出时取消并等待），SecRandom 闪抽与 IslandCaller 各用一个实例。
- **删除 IslandCaller 1**：组件注册、动作 `IslandCaller` / `IslandCallerSimple`、配置键 `RollCall.IslandCaller1`、设置开关、图标 `compRollCallRandom.svg`、i18n 键 `IslandCaller1Title`（20 个语言）。IslandCaller 2 保留配置键与组件 ID，动作换成 `IslandCallerIpcLite`，显示名改为“IslandCaller IpcLite 单人点名”。
- 随附：三份规范的相应措辞、一个已归档的 Trellis 任务目录、两处测试引用改名。

## 与协议文档对照

`HickoryTrail/IslandCaller` 仓库 `docs/IpcLiteDocs/README.md`：管道名、UTF-8 JSON 单条消息、`jsonrpc/version/method/params/id` 各字段与取值（`id` 固定 1）、“读到服务端断开为止”都与 PR 里的实现一致。文档写明服务端一次只接一个客户端、每个请求完成后断开连接；`notify=true` 时响应只是“点名已开始”的确认。

## 发现

1. **从未编译、从未运行**（PR 描述与随附任务文件都写明：作者本地没有 C++ 工具链，只做了静态检查）。合入前至少要编译一次。读代码没有看到明显的编译错误：共享头文件自带 `<windows.h>` 等包含项；`Helper.SecRandom.cppm` 里没有残留对已删符号的引用。
2. **等待响应没有上限**：`Helper.IslandCaller.cppm` 把响应期限设为“无期限”，只有退出时才取消。按文档服务端会很快断开，正常没问题；但服务端一旦卡住，这个按钮此后一直无反应（同类请求只允许一个在途），并且一直占用共享管道登记表 4 个名额中的 1 个（与 SecRandom 共用）。建议设一个宽松上限（例如 30 秒）。
3. **失败完全静默**：IslandCaller 没运行或没开 IpcLite 时，点按钮没有任何反应也不写日志。旧的 URL 方式至少会拉起 ClassIsland。
4. **对已有用户的行为变化**：原来启用了“IslandCaller 2”的用户升级后按钮还在，但要求对方开启 IpcLite，否则点了没反应；原来启用“IslandCaller 1”的用户按钮直接消失。
5. SecRandom 部分是等价搬移，未发现行为差异（除上面三处错误文案合并）。
6. 机器人评审：Codex 连接器报告无发现；CodeRabbit 检查通过。

## 挑拣到当前分支

当前分支比 `origin/dev` 多 253 个提交、不落后。用 `git merge-tree` 试算（不动工作区）：5 个文件有内容冲突——`Inkeys/Inkeys.vcxproj`、`Inkeys/Inkeys/UI/Bar/Bar.Button.cpp`、`Inkeys/Inkeys/UI/Setting/Setting.cpp`、`.trellis/spec/native-desktop/canvas-freeze-boundaries.md`、`.trellis/spec/native-desktop/configuration-i18n-and-assets.md`；其余（含 20 个语言文件、`Helper.SecRandom.cppm`、`ComponentActions.*`）可自动合并。当前分支在 PR 之后新增的对 IslandCaller 1 的引用（组件页、默认布局、测试）不会体现在冲突里，挑拣后要全文检索补删。

## 合入方式

PR 只有一个提交。用“创建合并提交”的方式合入 dev，`8851ee96` 原样进入 dev，再把这一个提交挑拣到当前分支（作者保留为 HickoryTrail）。
