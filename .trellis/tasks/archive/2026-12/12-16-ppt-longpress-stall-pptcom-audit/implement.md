# 实施计划

分工（用户 12-16 指定）：Claude 负责规划、进度监督和最终核验；实现与独立审查交给 T3 原生委派的 `codex / gpt-6.2-sol`（reasoningEffort=high），实现与审查各开一个独立子任务。只改 `Inkeys/Inkeys/UI/PageControl/PageControl.cpp`（UTF-8 BOM + CRLF，保持原编码与换行）和 `native-session-ui3.md` 的一行规范。

## 步骤

1. [x] 在匿名命名空间新增 `PressRecoveryIdentity`，位置在 `CommitInputPresentationLocked` 之前，附中文注释。
2. [x] `CommitInputPresentationLocked`（`:518`）：`same` 判断改用归一化身份；`inputPresentations` 仍保存原始 `pptRecovery`。
3. [x] `NativePointerCurrent`（`:3409`）：恢复状态比较改用归一化身份。
4. [x] worker WM_MOUSEMOVE：
   - `:3014` 的取消条件改用归一化身份；
   - 在长按命中判断前（`:3051` 之后、`:3052` 之前），加"已接纳按压 + 例行 Recovering → 本次 Move 不做命中判定"。
5. [x] 离屏测试：扩展 `RunOffscreenTests` 中"PPT repeat survives normal page revisions"一段（`:5585-5589`），覆盖：
   - 例行 `Kind::Recovering` 发布并提交一帧：语义修订号不变，`NativePointerCurrent` 为真（临时设置 `pointerClients[0].semanticRevision`，用完还原）；
   - 恢复中期间命中为空的 WM_MOUSEMOVE 不清除 `pressStarted`，tick 继续重复；
   - 实时恢复状态已变化、尚未提交帧时，新 Down 仍被原始比较拒绝；
   - `Kind::Failed` 使 `NativePointerCurrent` 为假。

   之后还原 `publishedPpt.recovery`，不影响后续用例。
6. [x] 规范：`native-session-ui3.md:57` 补一句（见 design §规范）。
7. [x] 构建：`InkeysRepo.sln` Debug|ARM64，目标 `Inkeys;InkeysHeadlessTests`，使用 ARM64 原生 MSBuild 和 PATH 规范化脚本（`%TEMP%\inkeys-codex\ppt-nav\solution-build.ps1`）。
8. [x] 验证（只跑最小集合）：
   - `Inkeys.exe --bar-eraser-offscreen-test`（含 PageControl `RunOffscreenTests`）；
   - `InkeysHeadlessTests.exe --page-control-only`、`--ui-pointer-only`；
   - `git diff --check`，确认 BOM/CRLF 未变。
8b. [x] 独立审查四轮（gpt-6.2-sol High），最后一轮只剩已接受的残留
9. [x] 用户实机：鼠标和触摸长按跨页；松手、拖出、白板切换、结束放映回归。（12-16 用户实机通过）
10. [x] 用户确认后提交、归档。

## 回滚

回滚 fix 提交即可：`PageControl.cpp` 与 `Bar.Scene.cpp/.cppm`（第一轮审查后经用户批准加入的只读查询）一起还原，规范一行同理。
