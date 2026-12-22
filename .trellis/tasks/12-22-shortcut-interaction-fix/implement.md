# 实施步骤

用户已于 2026-12-22 批准规划并裁定 R7。先读 `.trellis/spec/native-desktop/keyboard-shortcuts.md`。

## 1. 定位 B（R1、R8）

- [ ] 向用户核对测试时用的设备（触控板、鼠标、触摸、笔）、基础工具，以及是否在 19:58:51–19:59:18 之间测试。
- [x] 加入设计第 1 节的诊断。
- [x] 增加贯通用例：`RunInputProbe` 送入 B，路由已发布，再经隐藏窗口的接触注入落笔，断言最终工具为橡皮且笔迹减少。覆盖三种设备、画笔 / 荧光笔 / 图形。
- [ ] 若贯通用例失败，按首个断点修复。若通过，断点在真实系统输入一侧，请用户开启 `INKEYS_SHORTCUT_TRACE=1` 实测一次。
- [ ] **检查点**：写明根因与证据，再决定后续改动。

## 2. 逐项修复，先写失败用例

- [x] P5 按住状态的暂停与恢复。`KeyboardShortcuts.Bindings.h`、`KeyboardShortcuts.Transport.h`，用例放 `keyboard_shortcut_input_tests.cpp`。
- [x] P2、P6 回执与授权前移。`Draw3.DrawingController.cpp`，用例覆盖构造中的撤销、重做和过期撤销。
- [x] P4 连按与修订归属。`Bar.KeyboardShortcuts.cppm` 的 `ProductionTest`。
- [x] P3 独立行动越过历史等待。同上。
- [x] P8 遗漏的修饰键抬起，由服务线程核对清理。
- [x] R7 设置窗口前台时生效。`Setting.cpp`、`Bar.KeyboardShortcuts.cppm`。

## 3. 验证

开发中只跑相关子集，最后完整构建并跑一次门禁。构建前规范化 PATH，使用原生 ARM64 MSBuild，超时至少 5 分钟。改过 `.cppm` 或跨模块头后先处理过期的导入方目标文件。

~~~powershell
& $msbuild .\InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64 /nr:false
.\Build\ARM64\Debug\InkeysHeadlessTests.exe --no-window --keyboard-shortcuts-only
.\Build\ARM64\Debug\Inkeys.exe --state-mode-production-test
.\Build\ARM64\Debug\Inkeys.exe --ui3-input-worker-test
git diff --check
~~~

各进程互不依赖时可并行。隐藏窗口用例运行前确认不会显示窗口或抢前台。

- [x] 检查 diff、CRLF 与原有 BOM。
- [x] 更新 `keyboard-shortcuts.md` 中按住状态、等待与修订的约定。
- [x] 由 codex/gpt-6.2-sol 只读复审两轮，处理意见。见 [第一轮](research/review-sol-r1.md)、[第二轮](research/review-sol-r2.md)。
- [ ] 交给用户按 A2–A9 实机验收。实机前不标记完成，不提交。

## 回退点

第 1 步的诊断可单独保留。第 2 步每项独立，出现跨页误撤销或按键泄漏时撤回该项。

## 验证结果

最终版本 Debug ARM64 完整构建通过。快捷键键盘用例、主栏业务、共享交互泵、按键到画布四项自检，以及全量无窗口、图形编辑、橡皮隐藏窗口三项回归的结果：

~~~text
focus exit=0 time=2s fails=0
eraser exit=0 time=113s fails=0
full exit=0 time=457s fails=0

[exited with code 0]
~~~

未做：实机按键、x64 Release、Win7、PPT/WPS。
