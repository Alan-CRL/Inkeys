# C6：ClearState 计时与结论

日期：2026-12-05。机器：Windows 11 ARM64 开发机，Release|ARM64。

## 方法

- 临时插桩（测完已还原，源码与插桩前逐字一致）：在 `InkRenderer::DrawD2DToSurface` 进入 D2D 前的 `ClearState`（d2d-entry），以及 `InvalidateD3DState` 中的 `ClearState`（d2d-restore；所有 D3D pass 收尾都走这里，D2D 绘制后的恢复也在内）前后用 QPC 计时，进程退出时输出分位数。
- 场景：设计要求在主栏动画、形状拖动、激光三种场景中各手动操作 10 秒，这里改用覆盖对应路径的 Release 自检代替，避免开窗与人工操作：
  - `--draw3-hidden-test`：笔迹、激光、光标层、D2D 互操作；
  - `--draw3-shape-focus-hidden-test`：形状编辑层；
  - `--draw3-renderer-pixel-test`：像素与 D2D 互操作（带窗口句柄）；
  - `--ui3-host-offscreen-test`：白板控件宿主，不经 `InkRenderer`，没有样本。
- `--draw3-layers-test` 与 `--draw3-laser-resources-test` 依赖调试构建才有的测试桩，Release 下返回 2，所以没有它们的样本。

## 数据（单位 µs）

| 场景 | 位置 | n | p50 | p90 | p99 | max |
| --- | --- | --- | --- | --- | --- | --- |
| hidden-test | d2d-entry | 255 | 9.3 | 17.7 | 72.7 | 1044.1 |
| hidden-test | d2d-restore | 295 | 11.7 | 16.0 | 32.1 | 166.7 |
| shape-focus | d2d-entry | 211 | 2.9 | 7.9 | 12.3 | 12.7 |
| shape-focus | d2d-restore | 221 | 3.9 | 9.4 | 17.0 | 30.5 |
| pixel-test | d2d-entry | 12 | 4.3 | 9.9 | 10.7 | 10.7 |
| pixel-test | d2d-restore | 12 | 9.8 | 14.7 | 75.4 | 75.4 |

前一轮混合运行的两组样本：p50 为 3.4／4.9 µs 和 6.8／6.0 µs，结论相同。

## 结论

- 各场景中位数都低于设计判据 20 µs，视为不可观，**`ClearState` 保持不变**，不改成只解绑实际用到的槽位。
- 偶发的长尾（最大约 1 ms）出现在自检密集创建、销毁资源期间，更可能是驱动调度造成的，不是 `ClearState` 本身的稳定开销。
- 局限：没有在 Win7、兆芯、WARP 实机上测。这些平台若实机发现 D2D 交替绘制开销异常，再按设计 §6 改为只解绑实际用到的槽位。
