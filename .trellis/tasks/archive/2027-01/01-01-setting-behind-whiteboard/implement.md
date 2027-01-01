# 实施计划

前提：用户批准本规划后再执行 `task.py start`。在 `12-27-issue-302-whiteboard-shortcut-exit` 提交后实施。

1. 先写回归用例，确认修复前失败：
   - `Tests/app/setting_owner_whiteboard.test.cpp` 增加选择状态：设置可见时，首次进入和最小化后还原都在白板之上；设置隐藏时保持隐藏。
   - 增加白板重建后设置在新白板之上的检查，优先放进 `platform/window` 已有的候选窗口用例。
   - 隐藏桌面若不能稳定复现层级，改为断言动作顺序，并以主程序实测为准。
2. 实现 `RaiseBoard`、`Raise` 和重建路径。
3. 更新 `Tests/draw3/environment.test.cpp` 的动作模拟：抬白板时设置必须已挂白板，且白板可见。
4. 验证，先把看板地址发给用户：
   - `py -3.13 Tests/run.py`，再单独跑 `platform/window`、`app/setting-owner-retry`、`app/bar-state-mode` 和 `app/setting-owner-whiteboard-*`，层级相关用例 `--repeat 5`。
   - 产品构建后实测 AC1–AC3、AC5，超级置顶开、关各一轮，并用一个外部程序窗口在前台时从命令行进入白板，确认 R3。
   - 两个任务合并跑一次 `--all`，失败项与改动前基线对比。前台用例 `platform/window-foreground`、`app/draw3-whiteboard-window` 会抢占桌面，运行前征得用户同意。
5. 更新 `whiteboard.md` 3.5 的 T5a 与 `rendering-and-ui.md` 的窗口层级规则。

回退点：第 2、3 步为单独提交。
