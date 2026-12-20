# 实施计划

由 Claude 实施（改动很小，不委派 Codex）。

## 步骤

1. [x] `PptCOM.cs`：
   - 按 `INKEYS_PPTCOM_TRACE` 的写法，新增静态只读开关，读取环境变量 `INKEYS_PPT_NAV_NO_OBSERVE`；
   - 在 `NavigateSlideShow` 的 finally 里：开关打开且 `result == 1` 时，写一个零时长 perf 标记 `nav-observe-skip`，跳过唤醒 owner 去观察和刷新描述信息；
   - 开关关闭时，代码路径与 HEAD 相同。
2. [x] 构建 PptCOM Release（`%TEMP%\inkeys-codex\ppt-nav\pptcom-build.ps1`），把 `PptCOM/bin/Release/PptCOM.dll` 拷到 `Inkeys/PptCOM.dll`，并更新它的时间戳以触发资源重编译。
3. [x] 构建 `InkeysRepo.sln` Debug|ARM64（`solution-build.ps1`），用 `verify-embedded.ps1` 核对内嵌哈希。（12-16 17:39 完成，实验 DLL SHA256 `64EC2AEA…`，内嵌一致）
4. [x] 用户做实验：A、B 两种模式，各长按连翻 3–5 次，都设 `INKEYS_PPT_PERF=1`。
5. [x] 分析日志：
   - 两种模式下 `invoke` 超过 200 ms 的次数、p90/p99/最大值；
   - 慢调用前最近一次 owner 读取的结束时刻与它的间隔；
   - 每步的 owner 读取次数；
   - 确认 B 模式日志里有 `nav-observe-skip` 标记。

   结论写入 `research/experiment-result.md`。
6. [x] 还原：
   - `git restore PptCOM/PptCOM.cs Inkeys/PptCOM.dll`；
   - 更新 DLL 时间戳后重建 solution，内嵌哈希应与 HEAD 中的 DLL 一致；
   - 确认 `git status` 里没有代码改动。
7. [x] 把结论和下一步建议交给用户裁定。提交只包含任务记录。

## 回滚

实验代码与 DLL 都不提交，第 6 步完成后即回到 HEAD 状态。

## v2：彻底静默（12-16 用户批准）

第一轮的结果见 `research/experiment-result.md`：去掉逐步读取后停顿率不变，但 owner 在长按期间仍有 52% 的时间在调 Office，隔离不彻底。v2 让 owner 在连续翻页期间完全不调 Office。

1. [x] `PptCOM.cs` 新增临时开关 `INKEYS_PPT_NAV_QUIET=1`（第一轮的 `INKEYS_PPT_NAV_NO_OBSERVE` 代码保留，v2 测试时不设）：
   - `NavigateSlideShow` 进入时 `navigationsInFlight++`；finally 中先把 `navigationQuietUntil` 设为"现在 + 400 ms"，再 `--`。
   - owner 主循环开头：开关打开，且有翻页在进行或尚在 400 ms 静默窗口内时，只 `Wait` 后 `continue`，不做观察、命令、描述信息、维护（ROT / 批注）中的任何一项。静默结束后照常补做，挂起的观察和刷新标志都还保留着。
   - 进入和退出静默时各写一个零时长 perf 标记：`nav-quiet-enter` / `nav-quiet-exit`。
   - 开关关闭时，代码路径与第一轮的实验版相同（也就是不设两个变量时与 HEAD 相同）。
2. [x] 构建 PptCOM，同步 DLL，构建 solution，核对内嵌哈希（做法同第 2–3 步）。（12-16 18:14 完成，v2 DLL SHA256 `1E939AEE…`，内嵌一致）
3. [x] 用户只测 v2，命令一行设好 `INKEYS_PPT_PERF=1` 和 `INKEYS_PPT_NAV_QUIET=1`，测试幻灯片和页面与 A 相同。
4. [x] 分析：
   - 确认按住期间 owner 没有任何叶子 COM 调用（只允许静默结束后出现）；
   - 统计 `Next` 超过 200 ms 的次数，与 A（7/202）、B（8/234）对比。
5. [x] 结论写入 `research/experiment-result.md`，然后进入上面的第 6、7 步（还原两组实验代码、重建、核对哈希、交用户裁定）。

已知副作用（实验版正常现象）：按住期间跨页时，页码、画布、批注状态都要等松手约 400 ms 后才更新；按住期间发出的结束放映、激活等命令也会推迟到那时执行。
