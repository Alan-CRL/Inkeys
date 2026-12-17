# PptCOM 后续改进：退出与服务换代的既有竞态

## 背景

任务 `12-16-ppt-longpress-owner-yield`（长按连续翻页时 owner 让出 View）复审时，发现三个**本任务之前就存在**的问题。用户裁定（12-17）当时不修，记录在此，等到下一次改进 PptCOM 模块（多线程动态绑定，见 spec `ppt-interop/com-contract.md`「调查结论与后续架构边界」）时一并修复。

用户原话：“后面那三个问题先记录到 trellis，然后后面再进一步改进 pptcom 模块的时候一并修复吧。”

## 待修问题

1. **旧翻页路径中途重新取服务槽**（阶段一独立复审 #4，major）
   - 普通单击和旧 DLL 退回路径会经过 `NextPptSlides` / `PreviousPptSlides`（`Inkeys/IdtPlug-in.cpp`）。这条路径在编辑器失焦之后会重新取一次 PptCOM 服务快照。
   - 如果在这期间服务换代，按下时属于旧服务的请求会被发给新服务。
   - 单击翻页一直是这样；长按的新路径（`DispatchPptRepeat`）在每次调用前都会复核服务代次，不受影响。
2. **退出时 owner 仍在 Office 调用中就卸载 DLL**（阶段一独立复审 #5，major）
   - 退出时 owner 线程是 detached 的，业务线程只做有界等待（约 2.5 s）。如果 owner 正卡在 Office 调用里，主线程仍会继续卸载（`FreeLibrary`）PptCOM。
   - 这与用户重视的“退出后正常清理”相关。
3. **关闭时迟到的业务命令入队**（阶段二独立复审 minor #3）
   - 主栏会先复制已注册的 PPT 业务回调（`Inkeys/Inkeys/UI/Bar/Bar.Main.cpp` 约 789 行附近）。如果它在复制之后被调度暂停，PPT 线程可能已经清空回调、交换队列并退出（`IdtPlug-in.cpp` 关闭 drain）。
   - 主栏恢复后，仍可通过手中的回调副本向队列写入命令。普通命令入队时（`QueuePptUiBusinessCommand`）在队列锁内没有做关闭检查，最终的 drain 也覆盖不到这类迟到写入。
   - 复审建议：在业务队列锁内拒绝关闭后到达的普通命令；如果翻页命令已经抢到 outstanding，要归还这个占位；关闭流程中最后一次设置保存请求的入队路径要保留。

## 相关但不在本记录范围

- PowerPoint 放映结束后后台进程不及时退出：用户确认这是 PowerPoint 的默认行为（Inkeys 不启动也会这样），WPS 能立即退出说明清理到位。它的影响是：下一个 PPT 打开后无法立即联动。用户计划在多线程化后再想办法解决（见 `12-16-ppt-longpress-owner-yield/prd.md` 用户裁定）。
- 归档任务 `archive/2026-12/12-16-ppt-longpress-stall-pptcom-audit/research/` 中的 PptCOM 清理审计与约束草案，留待 PptCOM 改进时一并参考。

## 验收（开工时细化）

- [ ] 三个问题分别有可复现的交错说明或测试，修复后不再出现。
- [ ] COM 注册损坏（ROT + dynamic）时基本功能不受影响；退出后清理到位（以 WPS 立即退出为准）。
