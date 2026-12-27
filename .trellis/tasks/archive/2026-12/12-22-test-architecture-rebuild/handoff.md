# 交接：重建 Inkeys 测试架构（父任务 + S1–S7）

更新：2026-12-23。状态：**用户验收通过，已提交并归档，未推送**。提交：`877d9f5a`、`17ef1283`、`f7fdd8dc` 及其后的文档与归档提交。分支 `feature/test`，工作树 `D:\Project\Inkeys\Repo\Inkeys-draw`。

## 1. 接手第一步

1. 用法只看一份：`.trellis/spec/native-desktop/testing.md`；硬性要求在 `.trellis/spec/guides/index.md`“运行测试”。
2. 结论与证据：`research/implementation-results.md`；复审意见：`../12-22-test-s7-cleanup-and-docs/review-findings.md`；与原设计的差异：`design.md` §8。
3. 推送没有授权。后续修正如需提交，要用户在场签名（1Password），签名失败不得绕过。

## 2. 还差什么

没有未完成的开发。清单 E 类四项已移到 `11-16-inkeys3-midterm-refactor/prd.md` 的任务地图；窗口置顶问题转 `12-23-overlay-topmost-not-applied`。

## 3. 提交划分

工程文件与 C++ 改动互相依赖，拆开后中间状态无法编译，因此只分两个提交：代码与工程文件一个，规范与任务文档一个。

## 4. 陷阱

- 不要绕过运行器直接启动测试程序：临时目录不会被重定向，会在 `%TEMP%` 留下文件；窗口也会出现在用户桌面。
- 产品里带命令行入口的自检不只在 `IdtMain.cpp`；退出监督那一组就藏在 `ShutdownSupervisor.cpp`，差点漏掉。查入口时搜全部 `CommandLineToArgvW`。
- 测试程序会在满载机器上运行。凡是靠“应该来得及”的等待（0.1 秒、2 秒）都会偶发失败，要等条件而不是等时间。
- 覆盖率与内存检查各是一份独立构建，每份约 4 GB，用完由 `--clean` 收走。
- 对照表 `Tests/coverage-map.json` 是收窄的依据。新增大量用例或大改结构后跑一次 `--all --coverage` 更新。
- `Inkeys.Compile.props`、`Inkeys.Configuration.props` 一改就是全量重编，约 8 分钟。
- 编译器的 `pc-table` 选项与分支标记同时打开会让 `cl.exe` 崩溃，不要改回去。
