# 第一阶段执行计划

用户已批准清理独立 demo 并进入项目内复现。原对照结果见 design.md。本阶段只做复现和诊断，未更改权限或启动链。

1. 使用现有测试框架的隐藏桌面与真实窗口服务，按选择、绘制、进入白板、返回桌面或放映的顺序检查设置窗口归属。覆盖关闭、最小化和设置显隐。只模拟场景，不依赖真实 PowerPoint 或前台交互。
2. 在测试构建采集实际 UIAccess、窗口层、归属与调用结果。使用真实归属回读验证，区分正常对照、模拟故障与现场跨层失败。
3. 首先运行新增用例及相邻窗口测试。记录环境和未验证项，不以普通置顶代替 UIAccess。产品逻辑和超级置顶路径均保持原样。

## 修复交接（由后续 agent 负责）

第一阶段已完成，本阶段包含 Window.cpp 测试探针、Tests/app/setting_owner_whiteboard.test.cpp 和 Tests/coverage-map.json。产品修复尚未实施。先读 design.md 最后一节及“建议方案，待确认”。本机日志位于 Build/ARM64/Test/Inkeys/Logs/2026-12-27T11-24-24.log，构建目录可能被清理，关键行号与结果已摘录在文档中。

1. 已有真实 UIAccess 开启时的桌面复现。补同机同一 Test 主程序关闭超级置顶的对照，保持设置隐藏，从选择切到绘制再进入白板，分别验证关闭和最小化。用 [SettingOwnerProbe] 的 uiAccess、bandBefore、targetBand、actual 和事务结果核对。独立 app.exe 的普通权限测试及人为成环 87 仅作对照。真实 PPT 和可见设置仍待验证。
2. 在现有平台窗口测试和白板交接测试中先复现隐藏设置改挂失败。覆盖无 owner、白板 owner、目标代次过期、解绑失败、设置变为可见、T5a 再核定、PPT 中途结束及 T0 回滚。验证正常选择、绘制和可见设置路径。
3. 设置无 owner 时也能报 87，不能假定先解绑再挂接即可修复。优先验证隐藏设置安全解绑后能否完成退出，并保留画布挂接重试。修复时重点检查 Window.cpp 的设置线程命令以及 IdtState.cpp 的事务与实际归属记录，按需调整回执。检查 Window.cppm 的既有顺序。独立验证解除归属、正常改挂和失败三种结果。出现可见设置丢失或错误销毁风险时保留原回滚。
4. 按测试规范，每次测试前先运行 `python Tests/run.py --board` 并告知实际地址和预计用时。重点运行 `python Tests/run.py platform/window platform/window-command-completion app/setting-owner-retry app/bar-state-mode app/page-control-hidden setting-owner-whiteboard` 和相关新增用例。收尾执行 `python Tests/run.py --all`，新增用例时更新覆盖对照。需要主程序编译时用 InkeysRepo.sln 的 Debug ARM64 配置。
5. 真实前台测试 app/draw3-whiteboard-window、超级置顶切换和 GUI 验证需要另行授权。分别报告模拟失败与真实跨层验证结果。核对规范、文件格式与 git diff，不自动提交。
