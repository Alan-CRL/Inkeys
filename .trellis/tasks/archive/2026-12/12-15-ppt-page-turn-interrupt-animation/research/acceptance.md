# 验收记录（2026-12-15）

## 实施分工

- 并行子代理（Claude，trellis-implement）：B `SlideShowSession.cs` + 会话缓存测试；C `ManagedCompatibilityTests.cs`；D 规范两份。A（`PptCOM.cs`）两次因 API 过载（529）未落任何改动，由主 Agent 直接实现。
- 主 Agent：`PptCOM.cs` 全部改动、原生 `IdtPlug-in.cpp/.h`、集成、构建、测试、变异核对、Codex 复核与修正。

## 自动验证

| 项目 | 结果 |
| --- | --- |
| `PptCOM.csproj` Release\|AnyCPU（ARM64 原生 MSBuild） | 0 warning / 0 error |
| TLB | 与 `Inkeys/PptCOM.tlb` 逐字节一致（接口未变，不同步） |
| `Inkeys/PptCOM.dll` | 同步为最终构建产物，SHA256 `B92C8100…`；EXE 内嵌资源核对一致（`verify-embedded.ps1`） |
| `InkeysRepo.sln` `Debug\|ARM64`，目标 `Inkeys;InkeysHeadlessTests` | 0 error（首次全量约 42 分钟；每轮修正后重链 0 error） |
| `PptCOM.Tests` Release\|AnyCPU | `PASS PptCOM descriptor ownership and session/owner contracts` |
| `InkeysHeadlessTests.exe --page-control-only` | exit 0 |
| `Inkeys.exe --state-mode-production-test` | exit 0，`[PptFocusProduction] failures=0`（重链后复跑同样通过） |
| `git diff --check`、BOM 与 HEAD 一致 | 通过 |
| 完整 headless `--no-window` | 未跑（原生只改了 `NextPptSlides` 签名，按“测试只做必要的”略过） |

## 变异核对

| 变异 | 结果 |
| --- | --- |
| 删除 `NavigateSlideShow` 锁内场次复核 | 1 条失败（session ended while waiting for rootGate…），已还原 |
| 直连改用私有锁代替 `rootGate` | 3 条失败（cleanup 等待借用、换场竞态两条），已还原 |

还原后源码逐字节一致，并重新构建、测试通过。

## Codex 复核（gpt-6.2-sol，reasoning high，service_tier default，只读）

第一轮（`review-r1`）7 问：

| 项 | Codex | 处理 |
| --- | --- | --- |
| Q1 场次在取锁前核对，换场后旧按下可能落到新窗口 | 问题 | **已修**：锁内复核场次（owner 先推进场次再持锁换窗） |
| Q2 ROT `enumMoniker.Next` 在逐项 try 外 | 问题（既有） | 不修，HEAD 既有，超出本任务 |
| Q3 事件后开始的观察若仍读到旧页会发布旧页 Valid | 问题 | 接受风险，实机验证：PowerPoint 触发换页事件时放映位置已更新，且改动前同一事件已用于触发观察 |
| Q4 删除代码的行为回归 | 无问题 | — |
| Q5 直连与 owner 的共享状态 | 无问题 | — |
| Q6 清理用例由测试自己持锁 | 问题 | **已补**：生产直连卡在 `view.Next` 时清理须等待；换场竞态用例 |
| Q7 真实 Office 行为、拒绝结果不回传原生 | 无法确认 | 接受，与 Inkeys2 一致；实机验证 |

第二轮（`review-r2`，只看修正）：

| 项 | Codex | 处理 |
| --- | --- | --- |
| A Q1 修正 | 部分解决：owner 先推进场次、后持锁换窗，按下若用新场次核对通过仍会落到旧窗口 | **已修**：Observe 两处提交把 `ObserveWindow`（场次推进）与窗口清空/替换放进同一次 `rootGate`；锁顺序统一为 rootGate → 会话 gate，事件回调只取会话 gate，无反向路径 |
| B 新测试 | 部分解决：cleanup 未调度可能假通过；不验释放顺序；2 秒调度过紧 | **已改**：先等 cleanup 推进 binding（它在取锁前做）再断言被挡；用 `ReleaseOrder` 验证 View 先于 window 释放；等待放宽到 5 秒 |
| C Q2/Q7 | 同意 | — |
| C Q3 | 不同意：建议记录事件前页、读回同页时保持待定并重读 | 不采纳，保留实机验证：任何交错下都不比改动前更差（改动前同一事件已触发观察，旧页在整段观察期间都是 Valid）；重读循环在单页循环放映时会永久待定，还需额外超时，复杂度不值 |
| D 测试短路 | `&&` 短路跳过 `cleanup.Join`，夹具可能先释放页码槽 | **已改**：两个线程分别 Join 后再断言 |

修正后：托管测试连跑 5 次全部 PASS；DLL 重新同步并重链（内嵌 SHA256 `B92C8100…` 与 `Inkeys/PptCOM.dll` 一致）；`--state-mode-production-test` 通过；规范 `com-contract.md` 补上锁内复核与“场次推进与换窗同锁、锁顺序”。

第三轮（只核对 A/B/D 修正）：**未能运行**——Codex 返回 `403 Forbidden: Insufficient user quota`（额度用尽），重连 5 次后退出，报告为空。A/B/D 的修正改由主 Agent 自行核对（锁顺序逐路径检查、测试连跑 5 次）；额度恢复后可补跑 `review3-brief.md`。

## 实机（AC5，PowerPoint）

2026-12-16 用户实测通过，授权提交并结束任务。测试项：

- 带 ≥2 s 动画的页：动画中按下一页立即打断；连按、上一页；末页 → 结束页 → 结束放映。
- 结束页上绘制与翻回。
- 换页瞬间落笔不写到旧页（控件、键盘、翻页笔各一次）；点出动画后立刻书写不被暂停、不闪“等待”。
- 放映结束、关闭 PowerPoint 后进程正常退出。
- WPS 如有条件另测，不计入验收。
