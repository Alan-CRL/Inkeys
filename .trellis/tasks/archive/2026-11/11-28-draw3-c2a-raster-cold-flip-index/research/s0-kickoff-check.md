# C2a S0 开工核对（2026-11-28）

> 代码基准 `e302280b`（开工时 HEAD，未改动）。由 Claude 主持，两个只读子代理并行核对，Claude 复核关键行。DC = `Draw3.DrawingController.cpp`。L2 入口完整清单沿用 `design-review-1.md` 第 1 条（同一基准，无需重查）。

## 结论

没有阻断项。设计需三处具体化（已写入 `design.md` §12「S0 核对」）：

1. **generation 时钟改为进程级全局单调递增**（同时解决 §7 候选副本撞代次与 §8 新树撞代次）。
2. **空间索引放进 `CanvasRuntimeHistory`**（随区间复制、交换、销毁自动迁移，覆盖全部事务入口）。
3. **开门条件改为“同身份首帧真实提交”**，不再等待整份恢复计划（含预取）完成。

## Q1 同一帧内视口刷新与命令的先后（§2.6）

`DrawingController::Run()` 每帧顺序（DC:25704 起）：设备恢复/Resize/等待 → ULW 帧开始 → **导航 `updateCanvasNavigation`（DC:26072）** → **视口刷新与预算恢复（DC:26082–26226：整屏清 L2 DC:26097、重置计划 DC:26106、预算循环 DC:26150–26204）** → 激光 → **命令批 #1（DC:26438）** → 输入与抬笔落定（DC:27490–27810）→ **命令批 #2（DC:27920）** → 快照刷新与合成（DC:28158–28200）→ Present（DC:28283）→ 成功且 `!viewportRecoveryPending && !viewportRefreshPending` 才 `publishWorkspaceReadyAfterPresent`（DC:28388）。

- **拖动/惯性的视口刷新在两个命令批之前**：同帧 Undo 写入的块不会被本帧刷新作废 → 就绪表中保持 `Ready`（设计中“刷新在命令之前”的分支）。
- **`TranslateViewport`（DC:25305–25333）只置刷新标志**，L2 整清在下一帧顶部 → 同批后续 Undo/Redo/Clear 读旧 L2，Redo 的 `!viewportVisibleClear` 守卫也看不到变化，本帧还可能用混合 L2 刷新可信快照。与联合审查第 10 条一致，S5 的“同批安全点”修复。
- Redo 现有特例：`if (!viewportVisibleClear) restoreHiddenTiles()`（DC:24015），S5 由 `EnsureReady` 取代。

## Q2 操作前历史切面（§2.4）

- 抬笔：`canvas->AppendStroke`（DC:4934）→ `history.AppendStroke`（DC:4942，可见）→ 光栅化到 L0 → `CapturePreimage`（DC:27679）→ 落定 L2 → `CommitPreimage`。已确认 AppendStroke 在采前像之前。
- `PendingL2Item` 是类型（`Draw3.ShapeRuntime.inl:58–65`），实例在 `shapeUi.focus.pending`；`IsVisibleSuffix` 要求焦点项是可见后缀（目前最多一个）。
- 预算恢复用 `rangeEnd = Items().size()`、无排除项、`clearTargetTiles=false`（DC:26172）。
- **切面取法**：`rangeEnd = min(本次追加项索引, 焦点项索引)`。因为焦点项是可见后缀、新项总在末尾，不需要 `excludedItem`。Replace 在原位改几何，切面反映当前几何（与现状一致）。

## Q3 开门（§3）

- IO 门：`whiteboardLoading`（DC:25434 置，DC:25018 内部 `SetPage` 消费时清）、跨 Clear 读取、PPT `loadPending`（DC:24771 清）、`presentationLoadUnresolved()`（持久化初始化后清）——保持不变。
- **场景准入门**：Host `commandScenePending`/`readyPresentationTarget` 只在 `publishWorkspaceReadyAfterPresent` 中清除，而它要求 `!viewportRecoveryPending`——即整份计划（含预取）完成（DC:26205、DC:28388）。**这是 S6 要改的唯一一处准入耦合**：改为同身份首个概览/空白帧真实提交后发布；恢复失败的 `None` 发布（DC:28379）同理拆开。
- 真实提交：`CommittedPresentCount()`（`Draw3.TransparentPresentation.cpp:2920`，DComp `Present1` 成功 / ULW `UpdateLayeredWindowIndirect` 成功）；ULW 异步模式下 `Present` 返回 true 可能只是累计（`:1276–1290`），以计数增量为准。
- 隐藏窗口 `RunMode`：`waitWhiteboardInputReady`（2144–2153）不断言恢复计划完成，只断言 `presentedContentRevision == contentRevision` 与满帧 ready target；冷翻页用例名 “opens only after strict load and real Present”（2190）。S6 改为固定缺块下仍能开门。

## Q4 足迹后台化（§3 第 1 点）

- `BuildStrokeTileFootprint`（`Draw3.InkHistory.cpp:691`）是 `InkStroke` 的纯函数：无静态可变状态、无设备、无缓存；`BuildAuxiliaryGeometry` 用的注册表是冻结的函数局部静态。生产调用均不传 `visibleBounds`。
- 绘制线程上的冷安装：`MaterializeCanvasPage`（DC:1988–2049），调用方含白板冷读（DC:4569）、PPT lane（DC:2634）、Clear 快照恢复（DC:2100）、两类崩溃恢复（DC:24357、24408）。其中 `allocateRasterStateToken()` 是绘制线程非原子计数器（DC:18852）。
- `PagedInkStore` worker（`PagedInkStore.cpp:1442`）回执 `PagedInkCompletion` 只带原始快照，不 import 文档/历史模块；`inkStrokeModelerTestTests`、`InkeysHeadlessTests` 也编译 `PagedInkStore.cpp`。
- **S3 方案**：不给 `PagedInkStore` 增加模块依赖，改为由 DrawingController 注入类型擦除的“载入后准备”回调，在 worker 上构造 `InkStroke` 与足迹，结果以不透明载荷随回执带回；raster token 仍在绘制线程安装时分配。

## Q5 空间索引挂点（§5）

- 区间所有者是 `CanvasPageRuntimeState`（DC:530），其中 `history` 是 `CanvasRuntimeHistory`；所有区间事务（物化、追加、Undo/Redo、Replace、Clear 热/冷互换、Clear 继续、崩溃恢复、PPT 活动/保留页、PPT 重排复制、驱逐空壳、候选副本）都以复制/移动整个 runtime 或调用 `CanvasRuntimeHistory` 的 `AppendStroke`/`UpdateItemGeometry` 实现。
- **因此索引作为 `CanvasRuntimeHistory` 的成员**，在 `AppendStroke`、`UpdateItemGeometry` 内维护，其余事务自动随对象迁移；可见性由查询时过滤（被丢弃的 redo 分支项保持不可见）。`RestoreVisibility`、`SetItemBarrier` 无生产调用者。

## Q6 PPT 纯换页（§8）

- 判定点：`SetPresentationTarget`（DC:24818–24925），同 lane 时 `SwitchPresentationCpuSlot`（DC:1270–1364）；纯换页 = 未重绑（`rebound` 空）、未替换空 lane；之后无条件 `restoreSwitchedDocument()`（DC:24903）→ `restoreAfterDocumentSlotSwitch`（DC:23081）：丢弃两类缓存、清维护队列、**递增 `rasterPipelineGeneration`**。
- `PresentationCpuSwitchResult`（DC:1261）没有报告是否重绑/替换，需要加一个“文档已替换”标志。
- **撞代次风险**：合成缓存键含每棵树自己的 `generationClock_`（从 0 起）。非当前 PPT 页被重新物化（`SettlePresentationPreviousInterval` DC:2815 不丢缓存）后，同 GUID 新树会产生相同的 generation，之后纯换页到该页可能命中旧条目。**解决：generation 时钟改为进程级全局单调递增**，任何树、任何副本发出的 generation 都不重复；候选副本回滚后也不会复用（§7）。
- 纯换页保留合成缓存时还要：跳过 pipelineGeneration 递增，丢弃热前像，清空维护队列（以 `pageIndex` 为键），退休恢复计划与快照。

## 对 S2 的影响

无。S2 只改 `InkHistoryGpu.cpp` 中节点构建的 GPU 工作，不涉及以上各项。
