**仍有阻塞问题。** 关闭过程中，恢复标记可能在原窗口仍存活时被清除。半分辨率门槛也仍可能放行小于 Tracker 下限的实际裁剪。

| 上轮问题 | 复审结论 |
|---|---|
| P0 恢复失败后仍可定格 | **未解决。** `IdtMagnification.cpp:458–483, 794–798` 的 `End(false)` 会清标记，而关停先禁用采集，再停止协调器。两步之间，已取到的定格请求可能绕过恢复检查。应在确认原窗口销毁后才丢弃标记。`EnsureRestored` 重绑当前 HWND 也会把旧尺寸和回调恢复到替换窗口，应保留并核对原目标。常规恢复失败分支会收起、调用 `CompleteWithoutApply` 并按版本撤销，未发现状态卡住。清理失败后 `ready=false` 会挡住下一次 `Begin`。 |
| P1 单槽丢帧使录制失败 | **已解决。** 中途启用录制等待下次会话的 `Initialize`。`AwaitTracking` 入链但回放时跳过 CV。线程和同步路径均在本帧记录后更新 `trackedSequence`。 |
| P1 半分辨率尺寸下限 | **未解决。** `IdtMagnification.cpp:521` 将工作区宽高直接除二，`ScrollFollow.cpp:223–226` 则向上取整左、上边界，并裁掉超出帧的部分。横向 `[1,321)` 预判 160，实得 159，Tracker 会拒绝。选型应复用实际裁剪计算。 |
| P2 持锁回收追踪线程 | **未解决（已接受）。** `Off` 已关闭帧槽，快速重启仍可能持锁等待上一帧结束。 |
| P2 预热最小空隙 | **已解决。** 预热后按 `minimumGap` 调度。 |
| P2 失败的回调 Update 计迟到 | **已解决。** 回调 `Update` 成功才计数。 |
| P2 桌面 ROI 原点 | **已解决。** 两轴均乘采集比例。 |
| P2 实屏测试 | **未解决。** 后端核对和完整矩阵检查已补。`IdtMagnification.cpp:2042` 的轮询在预热后也可能命中 `Update`，继而把错过窗口判成失败。建议在 `PrintWindow` 调用处加测试同步点。 |
| 回调归属与直通 | **已解决。** HWND 限制采集归属，两端均校验 `height <= (cbSize-offset)/stride`，整行拷贝在声明的缓冲区内。 |

**新发现。** `IdtMagnification.cpp:1562,1805` 忽略环境变量读取长度。值超长时缓冲区内容未定义，`strcmp` 可能越界读。应先校验返回长度。 [Win32 API 文档](https://learn.microsoft.com/en-us/windows/win32/api/processenv/nf-processenv-getenvironmentvariablea)

本轮仅静态复审，未改文件、构建或运行。实屏行为仍待验证。