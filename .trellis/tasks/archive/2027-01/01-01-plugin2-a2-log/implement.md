# 实施步骤：插件自己的日志文件

用户明确同意开工后才执行 `task.py start`。

## 1. 抽出共用的日志文件逻辑

- [x] `Log.Files.h`：文件名生成与解析、清理；`Log.cpp` 改为调用它，行为不变。
- [x] 无界面用例：命名、同秒重名、超期与超量、当前文件不删、无关文件不删。

## 2. `PluginLogFile`

- [x] 首次写入才建立、路径检查、行格式、多行、截断、上限、失败只报一次、恢复 `LastError`。
- [x] 无界面用例：不写、只查询都不建目录；主动建立只有文件头且不重复；四种状态与路径；多线程写入行数与内容完整；只读目录；`Logs` 为目录联接；达到上限（上限可由测试传小值）；另一句柄能同时读与删除。

## 3. 接入运行时与宿主

- [x] `inkeys.log` v2（`Open`、`GetState`、`GetFilePath`、`GetDirectory`）与 `QueryService` 版本分支；v1 仍可取得。
- [x] `LogService::Write` 改道；`RuntimeOptions` 两个函数；启动完成后清理一次。
- [x] 回调失败写主日志并限频。
- [x] `--tool plugin` 自检改读插件日志文件，并检查主日志里没有插件主动写的行。

检查点：默认测试与两份 Hello 自检通过后再做界面。

## 4. 设置页

- [x] `Host::PreparePluginLogDirectory`、属性页一行、20 种语言文案与键值头文件。
- [x] 设置页版式样张补上这一行（只在设置 INKEYS_PLUGIN_ROW_SHOTS 时运行）。真实页面依赖插件宿主，无界面工程测不到，显示条件与打开动作留给实机。

## 5. SDK 与规范

- [x] 两份 `abi.h` 逐字节一致；C++ 与 C# 封装（含退回 v1）、两份 Hello、README、模板说明。
- [x] `.trellis/spec/native-desktop/plugin-host.md` 与 `errors-logging-and-resources.md`。
- [x] 父任务 `stage-notes.md`：官网需改的页（`plugin/README.md`、`lifecycle.md`、`csharp.md`、`safety.md` 中提到日志位置的地方）。

## 6. 验证

- `py -3.13 Tests/run.py --board` 后把地址发给用户，再跑默认测试。编译不设时限。
- 两份 Hello 自检；x64 Test、Win32 Release、ARM64 Release 编译。
- 用 IslandCaller、SecRandom 现有二进制各跑一次，核对 AC1、AC3。
- 独立复审：`codex/gpt-6.3-astra`。
- 实机请用户看：属性页按钮，装有写日志与不写日志的插件各一个。

## 风险点

- `Log.cpp` 是启动最早期的代码，抽取时不得引入动态初始化。
- 自检会写用户的插件目录，只删自己产生的文件。
