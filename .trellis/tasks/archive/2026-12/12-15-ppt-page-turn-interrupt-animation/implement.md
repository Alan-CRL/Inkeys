# 实施计划：PPT 翻页直连

前置：prd.md、design.md 经用户确认后 `task.py start`。Claude 写代码；如用户需要，Codex（gpt-6.2-sol high、只读、service_tier=default）只做审查。不提交，提交等用户在场签名。

编码约定：`PptCOM/PptCOM.cs`、`Inkeys/IdtPlug-in.cpp`、`Inkeys/IdtPlug-in.h` 为 UTF-8 BOM + CRLF；`PptCOM/SlideShowSession.cs` 为 UTF-8 无 BOM + CRLF。含中文的修改用 Edit 工具，不用 sed/heredoc 改源码。

## 步骤

- [x] 1. 托管直连：`NextSlideShow`/`PreviousSlideShow` 改为调用线程执行（design §3.1），新增 `rootGate`。偏差：未加 MTA 断言（原生线程进入托管代码时 `GetApartmentState` 结果不可靠，线程模型本次未变）；Codex 复核后补了锁内场次复核。
- [x] 2. root 互斥：`FullCleanup`、Observe Count=0、Observe 换窗三处的“字段赋值 + 释放”包进 `lock (rootGate)`（design §3.2）。
- [x] 3. 删除：结束页预检、`polling`、`GetCurrentSlideIndex(object)`、`ExecuteOwnerCommandCore` 的 Next/Previous 分支、`HasPendingNavigationRequests` 与 ROT 让出全套、`DiagnoseComStatus`（design §3.3）。删除 ROT 检查点后逐个确认原 `finally` 释放路径不变。
- [x] 4. 防错页：`SlideShowSessionCache` 保存上次发布描述符副本并新增 `MarkPagePending()`；`SlideShowChange` 改调它（design §4.2）。
- [x] 5. 原生：`NextPptSlides()` 去掉 `check`（design §5）。
- [x] 6. 测试（只改受影响的，不为覆盖率补用例）：
  - 删除/改写 `ManagedCompatibilityTests.cs` 中 `polling` 断言（约 `:229-237`）、`TestOwnerCommandPriority` 的翻页部分、`TestNavigationPerfDiagnostics` 的邮箱区段期望（约 `:1238-1273`、`:1746`）；
  - 新增最少用例：owner 正忙（模拟阻塞）时直连 Next 仍立即 Invoke 一次；View 取得/释放各一次、账本配平；`FullCleanup` 等待借用结束后才释放 root；`MarkPagePending` 发布 TransientBusy 形状且 generation 推进、换页前的观察结果不再发布；
  - 原生：确认现有 headless 中“同场 busy 只暂停输入、保留目标与页码”的用例仍通过，无需新增。
- [x] 7. 规范更新（design §6）。
- [x] 8. 验证（最小范围，最后一次全量）：
  - `PptCOM` Release AnyCPU 构建 0 error；`PptCOM.Tests` Release AnyCPU 运行 PASS；
  - `InkeysRepo.sln` `Debug|ARM64` 全量构建（ARM64 原生 MSBuild，超时 ≥ 5 分钟）；
  - 确认 EXE 内嵌的 PptCOM.dll 是本次构建产物（参照 10-30 的 `verify-embedded.ps1`）；
  - `InkeysHeadlessTests.exe --page-control-only`；`Inkeys.exe --state-mode-production-test`（含 `[PptFocusProduction] failures=0`）；
  - `git diff --check`，BOM/EOL 与 HEAD 一致。
- [x] 9. 用户实机（PowerPoint）：2026-12-16 用户实测通过。
  - 带 ≥2 s 动画的页：动画中按下一页立即打断；连按、上一页、末页→结束页→结束放映；
  - 结束页上绘制与翻回；
  - 换页瞬间落笔不写到旧页（控件、键盘、翻页笔各试一次）；点出动画后立刻书写不被暂停、不闪“等待”；
  - 放映结束、关闭 PowerPoint 后进程能正常退出（释放检查）；
  - 确认“上一页”是否触发 `SlideShowNextSlide`（决定 design §4.4 的补充是否需要）；
  - WPS 如有条件另测，不计入验收。

## 回退点

- 步骤 1–4（托管）、步骤 5（原生）、步骤 7（规范）各自独立，可分别回退。
- 若实机发现直连有问题，可只回退步骤 1–3，保留步骤 4 的防错页改进。
