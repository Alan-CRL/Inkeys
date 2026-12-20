# 执行计划

## 步骤

1. `Inkeys/Inkeys/Window/Window.cppm`：按 design §2 改 `PlanWhiteboardWindowOperations` 的 ShowDestination 与 PrepareCommit，更新注释。
2. `Inkeys/IdtState.cpp`
   - `WindowSteps`：确认 `MoveSetting` 在 T3 也能取到 `status`（离开方向 `presentationEnded` 判断沿用）；`HideDesktop` 在 T3 执行时定格关闭逻辑不变。
   - `Tick`：按 design §3.1 改为当轮继续提交新派发的动作。
   - `StateMonitoring`：`Begin`／`BeginRecreationIfRequested` 成功后跳过下一次等待。
   - 自检 `workspace-failure-wait-and-window-rollback` 一段补上 ShowDestination／PrepareCommit 的新计划断言（只改既有断言所在处，不另加用例）。
3. `Inkeys/Inkeys/Window/Window.cpp`：按 design §3.3 加唤醒判断并替换两处条件，补 `CaptureEnvironmentSnapshot` 早退路径与 Settings 线程直接通知。
4. `Inkeys/Inkeys/Drawing/Draw3/Draw3.Host.cpp`：按 design §3.4 在呈现回调里补控制唤醒。
5. 编码：改动文件保持 UTF-8 BOM + CRLF；`git diff` 检查无整文件变化。

## 验证

- 构建：`"C:/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/arm64/MSBuild.exe" InkeysRepo.sln -m -p:Configuration=Debug -p:Platform=ARM64`（超时 ≥ 5 分钟）。
- 无窗口自检（`& exe | Out-File` 方式，避免尾空格误启动产品）：
  - `Inkeys.exe --state-mode-production-test`
  - `Inkeys.exe --draw3-environment-retarget-test`
  - `Inkeys.exe --draw3-whiteboard-window-test`（若会弹出可见窗口，先问用户时间）
- 不跑全量 headless 套件，除非上面出现与本改动相关的失败需要扩大范围。
- 实机：请用户进出白板（普通进入、最小化/还原、关闭、放映中进入并返回），读取日志 `[WhiteboardWindow]` 的 `elapsedMs` 与 `[Draw3Diag][environment]`，对比改前 1.6–2.6 s；观察有无重叠、空白帧，以及设置窗口是否全程可见。

## 收尾

- 更新 `.trellis/spec/native-desktop/whiteboard.md` §3.5 表格、裁定 1、§“Good/Correct” 示例；`rendering-and-ui.md` 第 1977 行附近的离开顺序描述。
- 提交需用户授权；不 push。

## 回退点

- 显隐顺序（步骤 1）与即时推进（步骤 2–4）互相独立：顺序实机有问题时可单独还原步骤 1，保留延迟修正。
