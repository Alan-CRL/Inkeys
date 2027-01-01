# 实施计划

前提：用户批准本规划后再执行 `task.py start`。本任务先于 `setting-behind-whiteboard` 实施，两者都改 `IdtState.cpp` 与 `Window.cppm`，不并行。

1. 核对快捷键在启动里程碑完成前能否请求白板；能则在 design.md 补充结论并按需要加保护。
2. 先写回归用例（`Tests/app/`，真实窗口服务、隐藏桌面），主栏从未显示过：
   - 进入白板，期间 `Show(Bar)` 被拒绝，离开后主栏可见，分别测关闭和最小化。
   - 进入失败回滚后主栏可见。
   - 白板显示期间主栏不可见。
   确认修复前失败。
3. 加共用函数和 `Prepare()` 中的调用。
4. 验证，先把看板地址发给用户：
   - `py -3.13 Tests/run.py`，再单独跑 `platform/window`、`app/bar-state-mode`、`app/whiteboard-command` 和五个 `app/setting-owner-whiteboard-*`。
   - `py -3.13 Tests/run.py --product --build-only` 后实测 AC1、AC2、AC4，超级置顶开、关各一轮（关用 `--plugin-safe-mode`）。核对日志：进入 `hidden=[]`，离开的 `shown` 含 `Bar`。
   - 驱动脚本只结束完整路径等于被测程序的进程。
5. 更新 `whiteboard.md` 3.5：离开白板时主栏固定显示，不照搬快照。
6. 全量 `--all` 与 `setting-behind-whiteboard` 合并跑一次，失败项与改动前基线对比。

回退点：第 3 步为单独提交。
