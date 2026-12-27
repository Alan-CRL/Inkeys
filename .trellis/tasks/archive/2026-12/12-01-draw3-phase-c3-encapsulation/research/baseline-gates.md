# C3 基线门禁记录（2026-12-01，HEAD f2d19371，Debug|ARM64）

- 完整 Solution 构建：通过。
- `InkeysHeadlessTests.exe --no-window`：exit 0（约 6–8 分钟）。
- 产品自检全部 exit 0：`--draw3-control-fence-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-pan-shift-test`、`--draw3-history-raster-test`、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`、`--draw3-whiteboard-pattern-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-palm-eraser-test`、`--draw3-ppt-completion-delivery-test`、`--draw3-ppt-current-load-retry-test`、`--draw3-parked-ppt-retained-test`、`--draw3-fallback-stable-lane-test`、`--draw3-whiteboard-storage-test`。
- **`--draw3-hidden-test` 基线既有失败**：约 30 秒后以 `0xE143001D` 退出（第一轮 `RunMode` 中途），退出前的 FAIL 来自 `CheckPenPhysicalRelease`（C2.4 后的抬笔/断触接续断言）：
  - `release time and raw endpoint are authoritative`（每次都出现）
  - `successful Touch reconnect clears physical Up lock`、`reconnected Touch continues on the same unlocked stroke`（时有时无，时序相关）
  - 因此 hidden test 后续的 DComp/ULW 多轮、工作区与选择态用例在基线上**不会执行**。C3 以“FAIL 集合不新增、退出码不变”作为对比口径；该既有问题不在 C3 范围内修复，已在最终报告中提示用户。
- 环境：本机增量链接偶发 `LNK1000 Internal error during IncrBuildImage`，重跑构建即可完成链接，非源码问题。
