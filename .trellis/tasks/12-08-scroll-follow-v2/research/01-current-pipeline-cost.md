# 现状：一帧的时间花在哪里

日期：2026-12-08。基于 feature/move `dffe05d7` 的源码阅读，以及 10-23 任务（`10-23-scroll-follow-visual-tracking/research/delivery.md`、`validation.md`）留下的实测数字。本轮没有重新测量产品帧率。

## 管线是完全串行的

一轮采样在原 MagnifierThread 上依次执行，前一步不结束后一步不开始：

1. `Update`：重建排除列表 → `MagSetWindowSource` → `InvalidateRect` → `RedrawWindow(RDW_UPDATENOW)`（`IdtMagnification.cpp:287`）。
2. 固定等待 10 ms（`FreezeCapture.cpp:16` 的 `steadyDelay`）。
3. `Read`：清空整张 DIB → `PrintWindow(child, dc, 2)` → `GdiFlush` → 逐像素把 alpha 置 255（`IdtMagnification.cpp:302`）。
4. `Analyze`：有效性抽样。
5. 回调：`ScrollFollow.cpp:195` 的 `Frame()` 在同一线程里同步调用 `VisualMotionTracker::Process`，算完才返回（`FreezeCapture.cpp:357`）。
6. Tracker 接受后向 Draw3 的 `Follow::Channel` 发布绝对位移；Draw3 owner 被唤醒后直接把视口设为最新目标（`Draw3.DrawingController.cpp:31189`），视口取整到整数像素，没有插值或预测。

调度目标是 50 ms 一轮（`frameInterval`），超时就立即开下一轮，没有补跑队列。

## 已有的实测数字

环境：Debug|ARM64 产品，2880×1920 桌面，Tracker 输入为裁掉任务栏后的 2880×1808 原尺寸 BGRA。锁定目标后关闭调试窗口的 30 秒实测，各阶段平均值：

| 阶段 | 平均 ms | 说明 |
| --- | ---: | --- |
| Update | 46.9 | 其中 RedrawWindow 34.5 |
| PrintWindow | 60.7 | 读回 2880×1919 |
| 像素整理 | 29.5 | 清 DIB 与 alpha 修复，Debug 构建下的逐像素循环 |
| 质量分析 | 0.6 | |
| Tracker 粗匹配 | 98.2 | |
| Tracker 身份与图块验证 | 117.5 | |

同一轮实测的采样率：未锁定、画面静止时 7.5 Hz；锁定后 2.57 Hz。未锁定且画面完全相同时 Tracker 会提前返回（`VisualMotionTracker.cpp:1098`），所以 7.5 Hz 基本就是“只采集不计算”的速度。

Tracker 单独用 /O2 编译时，原尺寸输入的 `Process` 中位数 227 ms、P95 247 ms：粗匹配 99–114，验证 83–96，LK 12–16，补点 12–15。

用户 12-08 反馈“当前设备约 6 FPS”，与上面的 7.5 Hz 是同一量级。Release 产品的分项耗时没有测过。

## 结论

- 采集和计算各自都远超一帧预算。即使 Tracker 耗时为零，采集自身约 120 ms，上限约 8 FPS；即使采集耗时为零，Tracker 约 227 ms，上限约 4.4 FPS。要接近 60 FPS，两边都得降一个数量级以上，只优化其中一边不够。
- 串行放大了问题：Tracker 在采集线程里跑，计算越慢采集越稀。
- 画面每秒只跳几次的另一半原因在显示侧：Draw3 只在收到新目标时跳到新位置，两次目标之间墨迹不动。

## Tracker 里贵的地方

以下按代码位置列出，耗时归属是读代码的判断，没有逐项计时：

- `Gray()`（`:244`）：每帧把 520 万像素 BGRA 转灰度再缩到一半。
- `MatchPatches()`（`:513`）：每帧把参考帧和当前帧各缩一次到长边 640（参考帧的缩图没有缓存），然后 12–24 个模板各做一次整幅搜索区的 `matchTemplate`，每个模板再做最多 4 次半分辨率精修。搜索范围不使用上一帧的速度。
- `IdentityPatterns()` / `IdentityMember()`（`:641`、`:650`）：最多 36 层、每层最多 9 个位置，每个位置都重新算一次 Sobel。
- `CertifyIdentity()`（`:815`）：整幅 `warpAffine`，加三组 11×11 浮点 box filter 的局部相关图；微小位移时还会再跑两次（`:1504`）。
- LK 正反向 320 点、21×21 窗口，加两次 `cornerSubPix`。
- 失配时还会对旧关键帧把上面的流程再走一遍（`:1448`）。

这些步骤大多是为“两帧之间可能隔了很远、且没有任何运动先验”而设的防错手段。采样变密以后，帧间位移小、可以用上一帧速度预测，其中不少可以简化，见 `03-tracker-directions.md`。
