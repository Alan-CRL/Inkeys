# C2a 设计调研 R2：逐块清晰、输入、足迹、空间索引与区间查询（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读调研，代码基准 `e302280b`。Claude 已核实 R2.2：抬笔在 `Draw3.DrawingController.cpp:27679` 直接采集前像，不检查瓦片是否已恢复。行号随代码变化，实施前复核。

## 事实

只读核对了 `refactoring/draw`，HEAD 为 `e302280b`。未改文件、运行可执行文件或做像素实测。下文 `Draw3.*` 路径相对于 `Inkeys/Inkeys/Drawing/Draw3/`。`.git/HEAD:1` · `.git/refs/heads/refactoring/draw:1`

**R2.1 冷翻页门控。** 白板发命令即置 `commandScenePending`，准入代次变化封口旧接触，迟到的 Move/Up 隔离到终态。`whiteboardLoadPending()` 覆盖冷页和跨 Clear 读取。回执校验加载代次、页 GUID、确认修订和 Clear 边界，装入后排内部 `SetPage`，消费它时才清 `whiteboardLoading`。PPT 另有 `activePresentationLoadPending` 和 `presentationLoadUnresolved()`，lane 未确认时拒绝新接触和破坏性命令。`Draw3.Host.cpp:3029` · `Draw3.DrawingController.cpp:21881,21981,21993,18878,1976,4535,4600,25013,24769,24920`

白板 `SetPage` 和 PPT 切页／冷装入都同步恢复 L2，再暂存 `pendingWorkspaceReady`。发布 ready 要求 Present 成功且 `viewportRefreshPending`、`viewportRecoveryPending` 都清零，后者还包括屏外预取。`ObserveWorkspace` 清 `commandScenePending`、发布 PPT ready 身份。Host 另查 PPT 目标、挂起、按配置要求的同身份 UI ACK、退出 PPT 交接、白板样式 ACK、工作区交接、恢复状态、停止及 fatal。工作区 UI 还验输出尺寸、工具、实际提交的内容修订及窗口交接，快捷键交接也有独立准入位。设备恢复走预算路径，CPU 崩溃恢复则由桌面、停放白板和 PPT 分别装入。`Draw3.DrawingController.cpp:19026,25478,24809,24903,26182,26205,28376,25829,24305,24374` · `Draw3.Host.cpp:1805,2221,2948,5006` · `Draw3.PresentationState.h:17` · `Inkeys/IdtState.cpp:755,1565,4915`

**R2.2 平移恢复期间的写入。** 合法笔尖 Down 停导航，瓦片计划继续。恢复循环在待处理输入或 wake 变化时让出，每块读取当时的历史，缓存路径传 `clearTargetTiles=false`，直接重放降级会先清块。`Draw3.DrawingController.cpp:20375,20630,26143,26168` · `Draw3.InkHistoryGpu.cpp:1434,1479,1506`

- **笔和橡皮。** Up 先追加 CPU 历史，再栅格化、复制当前 L2 作前像、合成并确认票据。此路径没有先补受影响瓦片，也不检查这些块是否已齐。`CapturePreimage` 直接复制像素。`Draw3.DrawingController.cpp:1728,4921,4942,27514,27543,27677,27738,27781` · `Draw3.InkHistoryGpu.cpp:1245`
- **Undo / Redo。** Undo 先试热拷回，命中条件没有瓦片完整性。冷 Undo 清影响块、排除撤销项重放，成功再隐藏。Redo 在 `!viewportVisibleClear` 时先清块重建隐藏态，再采前像、合成、提交可见性，失败回滚。两者的局部写入都没有从预算计划核销对应块。`Draw3.DrawingController.cpp:23788,23857,23889,23990,24015,24054,24079,24102,24131,26200` · `Draw3.InkHistoryGpu.cpp:1299`
- **图形 / Clear。** 焦点形状先入历史、留在 L1，失焦按 token 决定采前像并直接落定。旧编辑、`Replace` Undo/Redo 和旧构造提交会清受影响块、按序重放。Clear 换 CPU 区间、取消恢复计划并清 L2。启用碎裂时，未齐只把取样范围扩大到全屏，粒子仍取当前 L2。`Draw3.DrawingController.cpp:27732,23673,24156,24181,25095,6998,7046` · `Draw3.ShapeRuntimeActions.inl:111,237,353,475` · `Draw3.RendererLaser.cpp:84,123`

**R2.3–R2.4 足迹与索引。** `BuildStrokeTileFootprint` 从 `InkStroke` 的样式、点、宽度或 CPU 图形几何计算 `pixelBounds`、128/256 瓦片和 `boundsLimitedToViewport`，可传视口裁剪，极端值保守退化。生产冷装入传整笔，函数没有 GPU、renderer、DPI 或 pipeline 参数。`VisibleCompositionTiles` 依赖全页可见瓦片引用，`tileBlocks_` 依赖各项 256 足迹。热撤销只在采集时投影该项 128 足迹，按屏幕块数计预算。C1.3 的 `VisibleContentBounds` 逐项裁剪后求并集。`Draw3.InkHistory.cpp:602,691,835,1267,1322` · `Draw3.InkDocument.cpp:98` · `Draw3.DrawingController.cpp:2032` · `Draw3.InkHistoryGpu.cpp:1199`

`PagedInkStore` worker 已导入并把拥有所有权的快照移交回执，PPT 一批可带多页，`MaterializeCanvasPage` 仍逐笔生成几何、足迹及运行时 token。`RenderItemId{index,generation}` 可跨同一运行时内的可见性切换和 Replace，冷装入重新编号。普通笔迹快照只有 `undoId` 等字段，图形另有对象 ID。`Draw3.PagedInkStore.cpp:697,707,744,1608` · `Draw3.PagedInkStore.cppm:105,147` · `Draw3.DrawingController.cpp:1988,2631,692` · `Draw3.InkHistory.cpp:1085,1124,1149` · `inkStrokeModelerTest/draw3/uink_draw3_v11.cppm:44`

**R2.5–R2.6 区间与 PPT。** 冷 Undo 已用 `DecomposeRange` 拼排除项两侧。整节点走缓存，叶边界和屏障按序重放。改几何已递增旧新瓦片从叶到根的代次。普通同 lane 翻页保留 CPU 页，更新页索引后仍经 `restoreSwitchedDocument`，整清两缓存并递增全局 pipeline generation。两种 GPU 键已含画布身份，合成键还含节点、瓦片及代次。预算全局共享，合成 192 MiB / 512 槽，热前像 64 MiB / 20 条。`Draw3.InkHistoryGpu.cpp:191,230,939,1441` · `Draw3.InkHistory.cpp:808,912,1000,1642` · `Draw3.DrawingController.cpp:1348,1359,24903,24288,23085` · `Draw3.InkHistory.cppm:19`

**R2.7 现有测试。** `RunMode` 从 `:1357` 开始，白板冷翻页断言在 `:2144,2191`，覆盖严格加载、Present、旧接触隔离和新 Down。`:921` 是 `CheckPresentationPersistence`，覆盖 PPT 冷回载、重排和旧 ACK，另有同 lane 的 UI 门测试。`RunShapeRendererTests` 的编辑夹具每次重放先清缓存，顶部夹具是半透明图形。`RunShapeFocusHiddenTest` 的 SF06–08 锁定焦点路径行为。`RunWhiteboardStorageProductionTest` 的 GPU 探针显式调用整批释放，断言资源引用归零。`Draw3.HiddenWindowTest.cpp:921,1148,1357,2027,2144,2191,5799,5953` · `Draw3.ShapeRendererTests.cpp:544` · `Draw3.ShapeRendererEditTests.inl:29,68,119,138` · `Draw3.DrawingController.cpp:13926,14530,14541`

## 推断

- **已有错像素路径。** 缺块上 Up 可能采到空或半成品前像，之后热 Undo 会原样拷回。预算恢复若再走缓存路径，会把完整历史叠到 Up、Redo、冷 Undo 或旧图形路径已写过的块上，半透明像素可能重复混合。Redo 虽补了 256 影响块，采集的完整 128 屏幕块在偏移视口下仍可能伸进相邻未齐块。焦点项也可能被历史恢复提前写入 L2，再叠 L1。直接重放虽清块，却借用活动层。上述均为代码推导。`Draw3.DrawingController.cpp:24015,26172,27679,27734,28192` · `Draw3.InkHistoryGpu.cpp:765,1064,1324,1434,1479` · `Draw3.Renderer.cpp:1102`
- **索引成本。** 设 `K` 为笔画与瓦片的关联数。256 网格追加随单笔覆盖数增长，Replace 更新旧新集合。按每笔 4 块、每关联 4 B 槽号估算，1k–10k 笔约 16–156 KiB，未计容器，存完整 `RenderItemId` 则翻倍。跨千块长笔有千条关联。复用 `tileBlocks_` 基本免新增关联，每命中叶至多筛 32 项，稀疏页会多扫。R-tree 每笔一个 AABB 可把关联降至 `O(N)`，长斜笔的大框会多报，分段后空间随段数增。`Draw3.InkHistory.cpp:849,874,987` · `Draw3.InkHistory.cppm:23,51,77,179`

## 待实测

- 分记冷读、准备、首个概览实际提交、首笔反馈和全清晰时间，覆盖 DComp、ULW、Win7/WARP 与快速连翻。953 笔旧基准足迹 p50 38 ms、GPU 提交 239.2 ms，后者是 CPU 提交计时。测 PPT lane 峰值和多页回翻命中率。`.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/s7b-load-benchmark-20261126.md:53` · `Draw3.DrawingController.cpp:25485` · `Draw3.TransparentPresentation.cpp:1278,2691`
- 固定预算故意留缺块，在半透明底图上做笔、橡皮、Undo、Redo、图形和 Clear。对照有序全重放，检查交接帧、前像拷回、焦点双绘及清空后旧块复活。扩展现有 WARP 编辑夹具，加上方橡皮、失败后换候选和保留缓存的重试。`Draw3.InkHistoryGpu.cpp:765,1506` · `Draw3.ShapeRendererEditTests.inl:83,119,132` · `InkeysHeadlessTests/draw3_canvas_pan_tests.cpp:3131`

## 对 C2 设计的影响与风险

- **概览、输入和权威像素需分别确认。** 现有快照按 L2 透明度垫底，擦空区也会露出旧墨。概览应按瓦片就绪状态交接。采前像前要覆盖其实际复制的全部矩形。后台恢复必须识别已由命令写完的块，且按页和内容代次拒绝迟到结果。`Draw3.RendererSnapshot.cpp:100,197` · `Draw3.InkHistoryGpu.cpp:1064,1258` · `Draw3.DrawingController.cpp:26162`
- **Replace 做局部有序重建。** 清旧、新及上一预览的覆盖并集，按 `[0,i)` → 替换项 → `[i+1,n)` 施加算子。上方橡皮以 `Add=0, Retain=1−coverage` 乘到新下层。复用完全位于两侧的节点。旧新覆盖的叶到根须更新，候选、失败回滚及下一候选还须防止复制树时重用同一代次。创建时的前像不适用于 Replace，现有状态 token 可让旧票据失配，Replace Undo/Redo 走区间。`Draw3.ShapeRuntimeActions.inl:90,124` · `Draw3.DrawingController.cpp:675,680,23659,23673` · `Draw3.InkHistory.cpp:808,912` · `Draw3.InkHistoryGpu.cpp:1299,1450` · `Assets/inkPixelShader.hlsl:485,583`

## C2a 设计建议

1. **先锁定开闸与像素合同。** 同一画布流程在目标 CPU 内容安装、目标概览实际提交后释放场景／恢复门，保留同身份 UI、样式和旧接触隔离。约 50% 概览之后分帧淡入，笔下块优先，其他块让出。先问清无概览时首个可交互帧的定义。保持 Win7 SP1 + KB2670838、v143 与热路径无阻塞约束。`Draw3.DrawingController.cpp:19035,26153,28376` · `Draw3.Host.cpp:1796` · `.trellis/tasks/11-16-inkeys3-midterm-refactor/prd.md:51`
2. **冷载优先在 worker 准备整页 256 足迹和索引。** 移交独占 CPU 数据，按回执身份验收。已有加载预算可约束大页，128 足迹可按需评估。局部懒算 256 足迹会牵动可见枚举、树和远区查询。索引可用稀疏网格，追加登记，Undo/Redo 共享可见性，Replace 换覆盖，Clear 换区间，冷读和 lane 物化整批安装。查询返回页内身份及层序，为第 7 步保留长笔分段和几何精筛入口。若身份须跨重载，单独确认持久化需求。`Draw3.InkHistory.cpp:691,1124,1149,1218,1322` · `Draw3.DrawingController.cpp:1988,2631,2885` · `.trellis/spec/native-desktop/uink-storage.md:112` · [.trellis 第 7 步 §5.1](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/11-16-inkeys3-midterm-refactor/research/第7步 Inkeys3_墨迹圈选与擦除兼容编辑_需求及技术调查_20261124.md:177>)
3. **同 lane 先保留既有全局池中的同页缓存。** 纯切索引不换 pipeline 代次。CPU 历史重物化、Clear、设备变化仍须隔离同 GUID 的旧条目，维护任务也须防页序变化。多页只分摊现有额度，并会争抢驻留。测试分别断言同 lane 回翻命中和真正退役释放，存储补测迟到回执、预算降级及 lane 取消。`Draw3.DrawingController.cpp:1359,23085,26505` · `Draw3.InkHistoryGpu.cpp:939,1571` · `inkStrokeModelerTestTests/paged_ink_store_tests.cpp:1807,1987,2254`