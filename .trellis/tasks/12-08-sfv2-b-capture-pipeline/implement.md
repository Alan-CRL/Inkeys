# B：执行计划

## 步骤

0. **实测门**：扩展探针，量 60、45、30 Hz 三档节拍下 Mag 窗口所属线程的消息延迟。运行前问用户是否方便。结果写入本任务 `research/owner-thread-latency.md`，定下采集频率上限。不达标则停下报告，不进入后续步骤。
1. 读 `IdtMagnification.cpp` 的后端与定格协调器、`FreezeCapture.cpp` 全文、`ScrollFollow.cpp` 的 `Frame()` 与 `Tick()`，以及 `scroll-follow-capture.md` 规范。
2. 后端：回调登记、确认、回退、恢复；`Update` 去掉 `RedrawWindow`；`Readback` 模式保留原读回。
3. 调度：`steadyDelay`、节拍与最小空隙；新增统计字段。
4. `freeze_capture_tests.cpp`：假后端用例覆盖回调模式、首轮未触发回退、已确认后单轮未触发计为失败、强制回读、节拍与空隙。
5. 帧槽与追踪线程；业务控制测试改为测试端口下同步处理。
6. 调试窗口显示后端类别与新计时项。
7. 构建完整解决方案；跑定向入口：`--freeze-capture-only`、`--scroll-follow-only`、`--visual-target-only`、`--scroll-follow-debug-only`、业务协议与持久化测试。
8. 实屏检查，各一次，运行前问用户：`--freeze-capture-live-test`（回调后端）；同一入口加强制回读；启停 20 轮与定格前后重入已包含在该入口内。
9. 记录实际交付帧率与各阶段耗时到 `research/results.md`。
10. 可选：Mag 缩小图与 `INTER_AREA` 的差异比较，只记数字。
11. 收尾：`--no-window` 一次；`git diff` 自查；更新 `scroll-follow-capture.md`。

## 审查要点

- 回调函数里有没有任何可能阻塞或分配的操作。
- 会话结束、异常结束、几何变化、定格抢占四条路径上回调是否都已恢复，缓冲是否不会被迟到的回调写入。
- 已确认后端之后是否存在任何会话中途切换。
- 追踪线程退出时是否可能持有已失效的 `Context` 或向已封口的通道发布。
- Tracker 输入是否与改动前逐位相同。

## 回退点

强制回读开关即回到接近现状的行为。整个任务的改动可以按文件回到 `dffe05d7`。

## 依赖与后续

- 不依赖 C。建议在 A 之后做，便于用同一套数字对照。
- 完成后 C 可以把采集端改为直接交付灰度，并决定是否启用倍率 0.5。
