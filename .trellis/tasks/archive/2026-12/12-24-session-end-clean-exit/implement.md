# 实施清单

- [x] 撤回第一版的画布改动
- [x] `Helper.SessionEndGuard.cppm`，登记到 `InkeysBase`
- [x] `IdtMain.cpp` 接线
- [x] 文案 `Dialogs/SessionEnd/SavingInk`，20 种语言
- [x] 用例 `platform/关机时等退出完成才放行`
- [x] 规范 `uink-storage.md`、`errors-logging-and-resources.md`
- [x] `python Tests/run.py --all --product`（Test|ARM64，编号 1225-003114-da6b）：262 通过，`modeler/contact` 为登记过的既有失败，2 项抢前台用例未跑；文案 `i18n.ps1 check` 20 种语言通过
- [x] `--all --coverage` 更新对照表
- [x] 实机 AC5、AC6
- [x] Codex `gpt-6.2-sol` 复审第二版并处理意见
- [x] 按用户 12-25 新要求去掉“切换到选择”
- [x] 用户 12-25 授权提交
