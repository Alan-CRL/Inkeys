# C2a 结束独立审查（Codex gpt-6.2-sol High，2026-11-28）

> 只读审查全部未提交改动（基准 e302280b）。下方先列 Claude 的裁定，原文附后。

## 裁定

| # | 裁定 | 处理 |
|---|---|---|
| 1 直接回放残留 L1 | 采纳 | `ReplayRangeDirect` 成功与失败出口都清借用的 L1 |
| 2 补齐失败后半成品叠在占位下 | 采纳（显示部分） | 占位对缺失块也先 dest×0；Clear 粒子取样在补齐失败（仅缓存不可用时）可能取到半成品，登记为已知限制 |
| 3 旧图形预览/构造未登记就绪 | 采纳 | 预览/提交与构造成功后 `markTilesReady` |
| 4 淡入块采样旧概览 | 采纳 | 内容戳变化即取消全部淡入并补脏区 |
| 5 开门未绑定真实提交 | 登记 | 翻页首帧强制整帧，ULW 同步完成；按身份结算留待后续 |
| 6 零预算时预取挂起 | 采纳 | 可见区补完且预算为零时退休预取 |
| 7 Replace 全量丢弃热前像 | 登记 | 保守但安全，留待后续 |
| 8 All 返回废弃分支 | 采纳（过滤部分） | All 只附带待重做项；区间身份留给第 7 步 |
| 9 计时口径 | 登记 | 缺 GPU 完成时间，实测时注明口径 |
| 10 换页后沿用亚像素余量 | 采纳 | 换页与视口命令时 `ForgetExactViewport` |

## 原文

## 发现

**C2a 尚未达到验收条件。** 已核对 `refactoring/draw`、基准 `e302280b`，提供的 116 个 diff hunk 均与当前工作树对应。以下行号来自当前工作树，`Draw3.*` 位于 `Inkeys/Inkeys/Drawing/Draw3/`。本次为只读静态审查，未修改文件，未构建或运行产品及测试。

1. **重要｜直接回放残留 L1，最后一笔会再次合成。** 渐进补块在无活动笔或焦点时允许降级。`ReplayRangeDirect` 把最后一项画进 L1 并写入 L2，退出时未清理 L1，帧合成又叠加 L1。例如合成缓存不可用时，半透明笔会变深，橡皮会多擦一次。建议降级回放使用独立暂存，或在成功和失败出口都退休借用层。`Draw3.DrawingController.cpp:27624`、`Draw3.InkHistoryGpu.cpp:805`、`Draw3.InkHistoryGpu.cpp:821`、`Draw3.DrawingController.cpp:19704`

2. **重要｜补齐失败后仍混合到缺块，画面和 Clear 会读到半成品。** 抬笔和焦点落定只用补齐结果控制前像采集，随后仍向 L2 混合。失败块可能已有部分重放像素，但占位在 `f=0` 时跳过清零，直接加概览。此时 Clear 的 GPU 快照和 CPU 取样也没有 Ready 遮罩。触发后可看到半成品叠在概览上，或缺块产生碎片。建议保留 CPU 提交并推迟该块 GPU 落定，呈现与粒子取样都按 Ready 写域屏蔽缺块。`Draw3.DrawingController.cpp:29178`、`Draw3.DrawingController.cpp:29247`、`Draw3.ShapeRuntimeActions.inl:242`、`Draw3.ShapeRuntimeActions.inl:254`、`Draw3.RendererSnapshot.cpp:379`、`Draw3.DrawingController.cpp:26551`、`Draw3.DrawingController.cpp:7225`、`Draw3.RendererLaser.cpp:146`

3. **重要｜旧图形路径整块写入后仍标为 Missing。** `replayShapeEdit` 和旧构造提交成功后均未登记覆盖域。冷翻页未补完时编辑已有图形，下一帧预算恢复可用 CPU 正式历史擦掉 L2 中的预览，拖动时出现回跳。构造提交也会被重复重放。建议提交写入时标记 Ready，预览单独记录覆盖域并排除预算覆盖及前像采集，结束预览时按最终写入更新就绪状态。`Draw3.ShapeRuntimeActions.inl:117`、`Draw3.ShapeRuntimeActions.inl:145`、`Draw3.ShapeRuntimeActions.inl:495`、`Draw3.ShapeRuntimeActions.inl:504`、`Draw3.DrawingController.cpp:27608`

4. **一般｜淡入块继续采样修改前的概览。** Undo、橡皮或 `Replace` 修改已经 Ready、仍在淡入的块后，`fading` 仍保留该块，撤掉或擦掉的墨迹最多残留约 100 ms。建议交互写入成功时取消所有受影响块的淡入，并把这些块计入当帧脏区。`Draw3.DrawingController.cpp:25092`、`Draw3.DrawingController.cpp:25351`、`Draw3.DrawingController.cpp:29720`

5. **一般｜开门条件未绑定同身份真实提交。** `Run` 用 `PresentFrame` 的布尔值发布 `presented`、工作区 ready 和恢复 `None`。ULW 局部帧只累计脏区或发起异步读回也可返回 `true`。正常翻页首帧强制整帧，ULW 会同步完成。静态检查未发现常规路径绕过 IO、PPT UI ACK 或旧接触隔离的证据。建议把准入绑定到携带场景、内容和输出身份的实际提交，并在异步完成点统一结算。`Draw3.DrawingController.cpp:24296`、`Draw3.DrawingController.cpp:29922`、`Draw3.TransparentPresentation.cpp:1278`、`Draw3.Host.cpp:1810`、`Draw3.DrawingController.cpp:23201`

6. **一般｜可见区补齐后，屏外预取仍可能永久挂起。** 例如平移停止后只剩屏外项，最近一次重块把 EWMA 推到 4 ms 以上。预算上限为 4 ms，整数除法持续返回零，EWMA 也因没有新采样而停住。此时 `viewportRecoveryPending` 持续维持帧循环。建议拆开可见恢复和可丢弃的预取任务，允许零预算时退休或移交屏外项。`Draw3.CanvasNavigation.cpp:1549`、`Draw3.DrawingController.cpp:27562`、`Draw3.DrawingController.cpp:27647`、`Draw3.DrawingController.cpp:27665`、`Draw3.DrawingController.cpp:27969`

7. **一般｜`Replace` 仍全量丢弃热前像。** 图形编辑撤回、重做及旧预览路径都会调用 `DiscardHotPreimages()`。预览路径还递增 `compositionDiscards`，即使未清合成缓存。结果是其他历史项也失去热撤回，计数无法判定实际丢弃。建议保留仍兼容的前像，由 token 和预览覆盖域限制使用，并记录实际缓存操作。`Draw3.DrawingController.cpp:25035`、`Draw3.ShapeRuntimeActions.inl:110`

8. **一般｜空间索引返回废弃分支，查询结果缺区间身份。** Undo 后追加，再用 `All` 查询原区域，废弃项仍会返回。返回值只有 `RenderItemId`，不同 Clear 区间也可发出相同编号。后续圈选若跨区间持有结果，可能指到另一对象。建议区分待重做与已废弃项，并返回区间实例、对象身份和可见性。`Draw3.InkHistory.cpp:1112`、`Draw3.InkHistory.cpp:1424`、`Draw3.InkHistory.cppm:225`、`Draw3.InkHistory.cppm:250`

9. **一般｜翻页计时不足以判定三项指标。** `inputOpenMs` 早于准入发布，末块和淡入按合成前 CPU 时刻计，交互补齐最后一块时还可能漏记。`maxFrameMs` 只取前一帧的 CPU 工作并扣除 Present，缺少关联本次翻页的 GPU 完成数据。建议用实际开闸和逐帧提交事件结算，记录末块、最终淡入帧及 GPU 时间戳。`Draw3.DrawingController.cpp:27668`、`Draw3.DrawingController.cpp:27956`、`Draw3.DrawingController.cpp:29825`、`Draw3.DrawingController.cpp:30044`

10. **建议｜换页应显式重同步精确视口。** `ExactViewportFor` 只比较指针与整数坐标。A→B→A 且 B 未平移时，A 可继续使用换页前的亚像素余量，下一次微动可能提前或延后跨越像素边界。建议在换页、安装和外部视口命令处显式退休精确位置，普通 `Stop` 保留余量。`Draw3.DrawingController.cpp:4463`、`Draw3.DrawingController.cpp:26919`

## 验收核对

### C2a PRD，按原顺序

| 验收项 | 判定与依据 |
|---|---|
| 1. Release 三项实测 | **不满足**。S6 仍列待测，现有计时也有第 9 条缺口。 |
| 2. 概览、淡入、立即书写及空页降级 | **不满足**。主流程已接通，缺块混合及淡入有第 2、4 条问题。无 `ClearView` 会进入无概览分支。`Draw3.InkHistoryGpu.cpp:1427` |
| 3. 缺块交互逐字节一致、整数互斥写域 | **不满足**。整数写域已实现。生产路径见第 1–3 条，组合用例实际允许每通道差 2。`Draw3.InkHistoryGpu.cpp:140`、`Draw3.DrawingController.cpp:14940` |
| 4. 平移探针及恢复期间书写 | **不满足**。有整数探针，同批安全点走共同命令处理器。恢复期间仍有第 1、2、6 条问题。`Draw3.DrawingController.cpp:13282`、`Draw3.DrawingController.cpp:26789`、`Draw3.DrawingController.cpp:29427` |
| 5. 光栅提速逐字节与变异 | **满足（据已有记录）**。A/B 有紧预算和非空检查，S2 记录了逐字节通过及有效变异。`Draw3.DrawingController.cpp:14270`、`Draw3.DrawingController.cpp:14304` |
| 6. PPT 同 lane 回翻命中、热前像退休、重装隔离 | **不满足**。纯切换保留合成缓存，重绑与同 GUID 新树有隔离依据。现有计数只统计保留次数，未证明回翻命中。`Draw3.DrawingController.cpp:1359`、`Draw3.DrawingController.cpp:24434`、`Draw3.InkHistory.cpp:836` |
| 7. 图形撤回／重做区间重建及焦点回归 | **不满足**。合成树已局部重建，前像和生产预览见第 3、7 条。 |
| 8. 空间索引生命周期无窗口用例 | **不满足**。覆盖追加、可见性、替换和副本。缺 Clear 事务、实际冷载入、崩溃恢复、PPT 保留和驱逐的索引断言。`InkeysHeadlessTests/draw3_spatial_index_tests.cpp:77` |
| 9. 着色器及既有回归 | **无法确认**。本次复用 type 20，无新增 HLSL。实施记录报告现有回归通过，本轮未复验。`Draw3.RendererSnapshot.cpp:340` |
| 10. 两个实机检查点 | **不满足**。交接记录仍列待确认。 |

### C2d 九条缩放就绪约束

| 约束 | 判定与依据 |
|---|---|
| 1. 坐标集中换算 | **不满足**。前像、就绪写域和概览 UV 各自换算，GPU 映射只接收 x/y。`Draw3.DrawingController.cpp:2142`、`Draw3.DrawingController.cpp:20813`、`Draw3.DrawingController.cpp:29723`、`Draw3.InkHistoryGpu.cpp:119` |
| 2. 世界索引独立于比例 | **满足**。查询按世界足迹与历史层序。`Draw3.InkHistory.cpp:1378`、`Draw3.InkHistory.cpp:1406` |
| 3. 设备栅格按 `rasterKey` 区分 | **不满足**。合成键含 scale；就绪表和恢复队列只有坐标，计划直接消费世界足迹。`Draw3.InkHistoryGpu.cppm:40`、`Draw3.DrawingController.cpp:2066`、`Draw3.DrawingController.cpp:24329` |
| 4. 精绘目标带 scale | **满足**。共用 `StoredStrokeRasterTarget::scale`，精绘使用默认 1。`Draw3.InkPrediction.cppm:645`、`Draw3.InkHistoryGpu.cpp:785` |
| 5. 原点为整数设备像素 | **满足**。内部累计，提交、载入和命令出口取整。换页重同步见第 10 条。`Draw3.DrawingController.cpp:2003`、`Draw3.DrawingController.cpp:4447`、`Draw3.DrawingController.cpp:26773` |
| 6. 驻留与余量按设备像素 | **满足（C2a 现状）**。计划使用窗口像素与瓦片边长。四向比例余量尚属 C2c。`Draw3.CanvasNavigation.cpp:1583` |
| 7. 滚动矩形只用于纯平移 | **满足（C2a 现状）**。当前 Present 只设置脏矩形，尚无滚动矩形。`Draw3.TransparentPresentation.cpp:2241` |
| 8. 热前像按 `rasterKey` 隔离 | **满足**。恢复检查完整键，键比较包含 scale。`Draw3.InkHistoryGpu.cpp:1683`、`Draw3.InkHistoryGpu.cppm:47` |
| 9. UInk 非 1 回退并告警 | **满足**。导入保留默认比例并计入 fallback，读盘日志按 fallback 发出 warning。`inkStrokeModelerTest/draw3/uink_draw3_v11.cpp:577`、`Draw3.DesktopInkSnapshots.cpp:201` |

## 测试覆盖缺口

- **生产帧循环**：固定缺块下真实提交与首笔、旧 Down 隔离、空页及概览分配失败、零预算与优先队列、两处命令消费点、惯性中断，以及淡入中的擦除、Undo、`Replace`、Clear 和 Resize。组合像素夹具自行驱动补块，并在排空后比较，无法捕获中间帧。`Draw3.DrawingController.cpp:14830`、`Draw3.DrawingController.cpp:14930`
- **缓存与后台接管**：缺同 lane 往返的实际命中断言、同 GUID 重装的 GPU 条目隔离、worker 载荷接管与同步物化的等价断言。静态检查确认 token 按相同顺序重新分配，worker 准备路径未触及 renderer。`Draw3.DrawingController.cpp:2174`、`Draw3.DrawingController.cpp:14080`、`Draw3.PagedInkStore.cpp:713`

编码检查通过。diff 涉及的 C++ 源文件均为 UTF-8 BOM + CRLF，项目文件保持无 BOM 的 CRLF，共享模块与 `.inl` 未发现未加括号的 `std::min` / `std::max` 调用。