# C2c S0 开工核对

## 结论

**S1 可以开工。S2 接入前有三处设计合同需要定案，未发现需要重做 C2b 的架构阻断。** 环形 L2 可以直接贴回热前像，C2b 的候选重画、就绪代次和滚动脏区也可复用。需要先写清：运动中 Redo 如何在环形 L2 上重新采集，局部热拷回凭什么宣布整个可见写域就绪，以及 DPI 单独变化和运动中 `Replace` 如何失效。已直接读取 `.git/HEAD:1`、`.git/refs/heads/refactoring/draw:1`，核对的是 `refactoring/draw`、`ae58a56e` 当前工作树。全程只读，未编译、运行自检或测量性能。`Draw3.Renderer.cpp:153`、`Draw3.DrawingController.cpp:2311`、`Draw3.DrawingController.cpp:29728`

下文 `Draw3.*` 文件位于 `Inkeys/Inkeys/Drawing/Draw3/`。修订表中的 `design.md`、`implement.md`、`handoff.md` 指当前 C2c 任务目录。

## 1. 热前像生命周期

**事实**

| 入口 | 当前行为及 `NormalizeL2` 顺序 |
|---|---|
| 普通抬笔，含橡皮 | 已登记历史、光栅成功且未延迟到焦点层时，先按排除本笔的切面补齐，再采集，再写 L2。`ensureReadyForPreimage` 和 `CapturePreimage` 各有一次转回检查。提交失败取消票据。`Draw3.DrawingController.cpp:27246`、`Draw3.DrawingController.cpp:27305`、`Draw3.DrawingController.cpp:31642`、`Draw3.DrawingController.cpp:31714`、`Draw3.DrawingController.cpp:31758` |
| 普通 Redo | 用 `CanRedoFromRasterState` 验证 `beforeState`，有编辑历史时走新 token 分支。缺块才调用带转回的补齐包装，随后画 L0、采集隐藏态 L2、混合到 L2，最后提交可见性及票据。采集自身也检查转回。Redo 的查找是 `LastRedoItem`，热票据留给下一次 Undo。`Draw3.DrawingController.cpp:907`、`Draw3.DrawingController.cpp:27718`、`Draw3.DrawingController.cpp:27737`、`Draw3.DrawingController.cpp:27782`、`Draw3.DrawingController.cpp:27824`、`Draw3.DrawingController.cpp:27872` |
| 焦点落定 | `materializeFocusLayer` 入口转回，补齐焦点项之前的切面。仅 `useHotPreimages && rasterState == beforeState && baseReady` 时采集，落定成功才提交。普通 Undo 的目标仍在 L1 时直接丢焦点层。旧构造的直接提交没有独立采集入口，走焦点层的构造可在之后落定时采集。`Draw3.ShapeRuntimeActions.inl:214`、`Draw3.ShapeRuntimeActions.inl:237`、`Draw3.ShapeRuntimeActions.inl:471`、`Draw3.ShapeRuntimeActions.inl:490`、`Draw3.DrawingController.cpp:27554` |
| Undo 查找及消费 | 静止普通 Undo 调 `RestorePreimage`。逆序查找已提交票据，要求画布、项、栅格、`afterState`、视口 `x/y` 和窗口宽高全等。命中后才转回，拷完立即消费，控制器随后才提交 history。`ConsecutiveHotDepth` 仅沿画布、栅格、token 链查询。`Draw3.DrawingController.cpp:27561`、`Draw3.DrawingController.cpp:27585`、`Draw3.InkHistoryGpu.cpp:2046`、`Draw3.InkHistoryGpu.cpp:2082`、`Draw3.InkHistoryGpu.cpp:2089` |

| 整批丢弃或绕开 | 当前顺序 |
|---|---|
| 拖动、惯性 | 共用 `updateCanvasNavigation`，实际整数视口变化才丢。提交视口可先推进环形或整清，丢弃本身无需转回。有焦点时在旧视口先失焦，因而可能先转回、采集，随后即被丢弃。旧 R4 的两个平移入口应合为一处。`Draw3.DrawingController.cpp:25428`、`Draw3.DrawingController.cpp:25529`、`Draw3.DrawingController.cpp:25556`、`Draw3.DrawingController.cpp:29900`、`Draw3.DrawingController.cpp:2475` |
| Resize、设备恢复 | `InkRenderer::Resize` 在保留交集前转回，控制器丢热池并递增栅格代次。设备恢复直接 `Release` 两池，再 `Initialize`，无保留旧 L2 的转回步骤。`Draw3.Renderer.cpp:1122`、`Draw3.DrawingController.cpp:29740`、`Draw3.DrawingController.cpp:29759`、`Draw3.DrawingController.cpp:29609`、`Draw3.DrawingController.cpp:29641` |
| 文档槽、跨 Clear、白板翻页、PPT 同 lane | 槽切换与跨 Clear 成功恢复汇入 `restoreAfterDocumentSlotSwitch`，热池先丢。PPT 同 lane 保留合成池，白板翻页显式丢两池。上述丢弃入口无需转回。`Draw3.DrawingController.cpp:26600`、`Draw3.DrawingController.cpp:28004`、`Draw3.DrawingController.cpp:28031`、`Draw3.DrawingController.cpp:28679`、`Draw3.DrawingController.cpp:29210` |
| Clear / Redo Clear、旧图形、`Replace` | 有内容的 Clear / Redo Clear 在取样前转回，实际 Clear 提交丢两池。旧图形 `replayShapeEdit` 按 `useHotPreimages` 丢，静止 `Replace` 直接丢，二者均先丢、后由普通 `RestoreComposition` 在写前转回。运动 `Replace` 进入候选事务，当前**跳过**整批丢弃。`Draw3.DrawingController.cpp:28823`、`Draw3.DrawingController.cpp:28859`、`Draw3.DrawingController.cpp:27953`、`Draw3.ShapeRuntimeActions.inl:113`、`Draw3.DrawingController.cpp:27204`、`Draw3.InkHistoryGpu.cpp:2154`、`Draw3.DrawingController.cpp:2324` |
| C2b 运动命令 | `canvasPan.Active()` 使 Undo/Redo 在普通热路径前返回。运动历史引起的焦点收尾也禁用热票据读写，但仍可能走焦点转回。这里的禁用针对历史命令，首次平移前的 `ViewportChange` 落定仍可采。`Draw3.DrawingController.cpp:27515`、`Draw3.DrawingController.cpp:27710`、`Draw3.ShapeRuntimeActions.inl:217`、`Draw3.ShapeRuntimeActions.inl:359`、`Draw3.DrawingController.cpp:25535` |

单条还可因 FIFO、策略收缩、取消或消费移除。策略重排失败可清池。测试另有直接采集、恢复或丢弃调用，迁移 API 时须更新。`Draw3.InkHistory.cpp:1451`、`Draw3.InkHistory.cpp:1494`、`Draw3.InkHistory.cpp:1517`、`Draw3.InkHistoryGpu.cpp:1874`、`Draw3.DrawingController.cpp:15716`、`Draw3.DrawingController.cpp:17531`、`Draw3.PanHistoryTests.inl:185`、`Draw3.ShapeRendererEditTests.inl:71`、`Draw3.ShapeRendererBenchmark.inl:126`

**推断**　删除平移丢弃后，普通采集和首次位移前的焦点采集都可保留。独立 `WM_DPICHANGED` 目前只触发呈现刷新，`rasterKey` 无独立 DPI 字段。若按 C2c PRD 要求 DPI 单独变化也整体丢弃，需要明确加失效入口。`Draw3.DrawingController.cpp:25535`、`Draw3.WindowControl.cpp:3634`、`Draw3.DrawingController.cpp:29728`、`Draw3.TransparentPresentation.cpp:2980`、`Draw3.InkHistoryGpu.cppm:39`、`.trellis/tasks/11-28-draw3-c2c-hot-preimage-world/prd.md:30`

## 2. 数据布局、坐标与槽账

**事实**　`HotEntry` 存票据、提交标志、`pageGuid/device`、`RenderItemId`、`rasterKey`、前后 token、采集视口与尺寸。`HotTile` 存 `page/slice + screenRect`。现有规划先做世界 128 足迹与视口相交，投影后 `floor/ceil` 并裁窗，再枚举屏幕 128 网格、排序去重，最终采集的是命中的**整个屏幕块裁窗矩形**。采集写入槽 `(0,0)`，贴回源盒也是从 `(0,0)` 到原矩形宽高。`UndoCachePlanner` 每条记 `tileCount`，`Reserve` 增加 `usedSlotCount_`，`Commit` 只改标志，取消、消费、FIFO 和收缩扣槽。`Draw3.InkHistoryGpu.cpp:191`、`Draw3.InkHistoryGpu.cpp:130`、`Draw3.InkHistoryGpu.cpp:1793`、`Draw3.InkHistoryGpu.cpp:1993`、`Draw3.InkHistoryGpu.cpp:2061`、`Draw3.InkHistory.cpp:1451`、`Draw3.InkHistory.cpp:1465`、`Draw3.InkHistory.cpp:1508`

**推断**　改为 `page/slice + 设备栅格 128 tile + validCaptureRect`。采集域为该栅格块与采集视口的交集，仍紧贴槽 `(0,0)` 存储。每个贴回分片的源盒从**该分片对应的栅格坐标减采集矩形左上角**得到。匹配删除视口与尺寸，采集请求仍需完整 `InkViewport` 和尺寸。让生产采集与 `AppendPreimageTiles` 共用同一份采集域计划，写前补齐按实际读域求 256 块。S3 部分删除时同时更新 GPU 条目、空闲槽和 planner 两级计数，空条目可占 FIFO 深度，不能算作有效覆盖。`Draw3.DrawingController.cpp:2721`、`Draw3.InkHistoryGpu.cppm:67`、`Draw3.InkHistoryGpu.cpp:2089`、`Draw3.InkHistory.cpp:1527`、`.trellis/tasks/11-28-draw3-c2d-scale-foundation/prd.md:16`、`.trellis/tasks/11-28-draw3-c2c-hot-preimage-world/design.md:60`

## 3. 环形 L2 与贴回

**事实**　`MapL2Rect` 接收屏幕矩形，返回最多四组 `screen/texture` 坐标。当前贴回只从热池读、向 L2 写，没有比较读回，不借 L0/L1，也没有橡皮专用读路径。测试中有独立的原始 L2 读回先转回；C2b 环形测试也可按环形解读后比较。普通 `ApplyOperatorLayer(s)` 写 L2 自带转回，`readinessRestore` 的裁剪回放走环形路径和专用暂存。`Draw3.Renderer.cpp:153`、`Draw3.Renderer.cpp:201`、`Draw3.InkHistoryGpu.cpp:2059`、`Draw3.DrawingController.cpp:15621`、`Draw3.PanHistoryTests.inl:79`、`Draw3.Renderer.cpp:276`、`Draw3.InkHistoryGpu.cpp:2324`

**推断**　贴回可以直接走环形。先裁到 `validCaptureRect ∩ 当前视口 ∩ 目标写域`，集中换算到屏幕，`piece.texture` 作目标，`piece.screen` 反算对应源盒。常规抬笔与静止 Redo 可以继续先转回再采集。**运动 Redo 若要当场 re-arm，采集也必须支持环形**，用同一映射反向复制到槽内对应偏移，随后用 C2b 候选重画，别走普通 L0 resolve。`Draw3.InkHistoryGpu.cpp:1993`、`Draw3.InkHistoryGpu.cpp:2071`、`Draw3.DrawingController.cpp:2353`、`Draw3.DrawingController.cpp:27839`、`Draw3.Renderer.cpp:297`

转回的成本可从实现推导。原点为零立即返回。每个偏移轴每条带一次读、两段写，总复制像素量相当于 **2 倍全 L2/轴**，双轴 **4 倍**。暂存不可用则整清并回调重置就绪、要求整帧。普通热贴回去掉转回后，静止首帧仍负责正常布局，旧焦点落定和静止冷路径若保留旧入口仍可能转回。实际耗时待测。`Draw3.Renderer.cpp:145`、`Draw3.Renderer.cpp:206`、`Draw3.DrawingController.cpp:2447`、`Draw3.DrawingController.cpp:26495`、`Draw3.ShapeRuntimeActions.inl:217`、`Draw3.InkHistoryGpu.cpp:2154`

## 4. C2b 事务、就绪与滚动脏区

**事实**　`ApplyMovingHistoryOperation` 接收 renderer/cache/readiness、画布栅格身份、canvas/runtime、方向、尺寸、`DirtyRegion`、token 分配器与可选统计。它先建候选历史，`Replace` 合并新旧足迹，再过滤屏外 256 块，剩下按 `readinessRestore=true` 从透明重画。成功才发布 cursor、token、history 和就绪代次。内容戳随候选 history 发布，呈现按戳判定概览新鲜度。候选可见性修改在过滤前给整个足迹的合成树换代，包括屏外。失败保留原历史，局部清透明并置 `Missing`，局部清失败则整清。`Draw3.DrawingController.cpp:2311`、`Draw3.DrawingController.cpp:2353`、`Draw3.DrawingController.cpp:2372`、`Draw3.DrawingController.cpp:2398`、`Draw3.DrawingController.cpp:2595`、`Draw3.InkHistory.cpp:823`、`Draw3.InkHistory.cpp:869`、`Draw3.InkHistory.cpp:1136`

**推断**　保留过滤前的足迹用于屏外判定。对每个可见 256 裁剪域 `D`，以目标项保守受影响域 `T`、旧有效域 `V` 和热拷回实际覆盖 `H` 验证。`H` 须覆盖 `T`，且 `H ∪ (V − T)` 须覆盖 `D`，才能走热并 `MarkReady`。其余整块候选重画。此合同同样覆盖部分有效和全缺块，避免把几个 128 块的外接矩形当作有效域。全屏外只提交历史与树代次。`TileReadiness::Entry` 只有单个 `validWorld`，`readyAt` 属于 `PageOverviewDisplay::FadingTile`，按内容戳过滤。建议命令提交后直接显示，沿用 S6，不为热写制造淡入，也不把旧内容戳的淡入移给新历史。`Draw3.DrawingController.cpp:2205`、`Draw3.DrawingController.cpp:2288`、`Draw3.DrawingController.cpp:2415`、`Draw3.DrawingController.cpp:2507`、`Draw3.DrawingController.cpp:2574`、`.trellis/tasks/archive/2026-11/11-28-draw3-c2a-raster-cold-flip-index/design.md:36`

**事实**　脏区链路为事务 `dirty` → `applyMovingPageHistory` 的 `frameDirty` → 两处命令消费的 `commandRegion` → `PlanPanPresentation` 使用的 `frameRegion` → 收敛后的 `frameRects` → `PresentFrame`。新增热写及失败回滚应沿此链报告**屏幕矩形**。`Draw3.DrawingController.cpp:2369`、`Draw3.DrawingController.cpp:27465`、`Draw3.DrawingController.cpp:30323`、`Draw3.DrawingController.cpp:31899`、`Draw3.DrawingController.cpp:32053`、`Draw3.DrawingController.cpp:32284`

## 5. 票据消费与回滚

**事实**　现在 `RestorePreimage` 在发出最后一笔 Copy 后即 `Consume`、`RemoveHotEntry`，控制器的可见性提交在其后。Copy 是 `void`，现路径没有逐拷贝失败回执。C2b 的失败回滚是透明加 `Missing`，静止冷 Undo 则已有按原历史重放的回滚。`Draw3.InkHistoryGpu.cpp:2072`、`Draw3.InkHistoryGpu.cpp:2082`、`Draw3.DrawingController.cpp:27585`、`Draw3.DrawingController.cpp:27602`、`Draw3.DrawingController.cpp:2375`

**推断**　拆成查找/规划、提交 GPU 写入、事务结算。Undo 成功时退休匹配票据，包括用尽覆盖后仍走冷或全屏外的情形。失败保留票据，用**原历史切面**重画已写或可能部分写过的 256 域，重画成功可按原历史宣布就绪。仍失败则沿 C2b 清透明置 `Missing`，局部清失败走全清恢复。Redo 的新票据失败取消，成功才提交，采集资源不足可降级为成功重做但未 re-arm。设备丢失交给现有整池重置。`Draw3.DrawingController.cpp:2362`、`Draw3.DrawingController.cpp:2372`、`Draw3.DrawingController.cpp:27849`、`Draw3.DrawingController.cpp:27887`、`Draw3.DrawingController.cpp:29609`、`Draw3.InkHistoryGpu.cpp:2020`

## 6. 驻留、预建及淘汰顺序

**事实**　`planVisibleRecovery` 按可见、前缘、预测、后缘排队，预测为速度乘 150 ms，上限 1.5 个视口对角线。屏外分支调用 `PrebuildCompositionTile`，最多占总槽数 1/4，每帧最多四次新节点申请，递归子节点和失败尝试也计入。后台挑牺牲槽时先预测节点、再其他节点，保护当前目标树、同画布同栅格的可见与前缘以及所有 pin。此处按 `residentNodes` 顺序找首个合格者。常规 planner 命中刷新 `lastUse`，满池逐出最久未用的可用非 pin 槽。热条目是 FIFO。`Draw3.DrawingController.cpp:26437`、`Draw3.DrawingController.cpp:30030`、`Draw3.CanvasNavigation.cpp:1555`、`Draw3.CanvasNavigation.cpp:1649`、`Draw3.CanvasNavigation.cppm:14`、`Draw3.InkHistoryGpu.cppm:121`、`Draw3.InkHistoryGpu.cpp:1275`、`Draw3.InkHistoryGpu.cpp:1363`、`Draw3.InkHistory.cpp:1628`、`Draw3.InkHistory.cpp:1494`

**事实**　`EnterPanRest` 先转回再进入 `AtRest`。`servicePostStopCache` 等可见全就绪，用剩余预算补建**可见**树，满池可替换未受保护的屏外冷节点。恢复先按 `ShouldStopCanvasTileRecovery` 截止，静止缺块保底一块；实际花费从补建预算扣除。旧 `compositionMaintenance` 还有独立的 `PrimeCompositionNode` 入口。`Draw3.DrawingController.cpp:2447`、`Draw3.DrawingController.cpp:27319`、`Draw3.DrawingController.cpp:29983`、`Draw3.DrawingController.cpp:30064`、`Draw3.DrawingController.cpp:30426`、`Draw3.DrawingController.cpp:32463`、`Draw3.CanvasNavigation.cppm:547`

**推断**　四向余量按设备像素算。在计划生成时裁掉范围外的屏外候选和保护前缘，在执行时重验身份与交集，同时覆盖旧维护队列。停下后先补可见 L2，再补可见合成树，再分批裁剪和整理；需要槽才能继续补建时，优先替换范围外非 pin 节点。余量由近到远尽力保留，预算优先级相同再用 LRU。维护需有独立的待完成状态，因为 `finishPostStopCache` 已把 `AtRest` 置回 `Idle`。PPT 同 lane 的其他页仍可作全局预算下的候选牺牲项，沿用已有回翻复用合同。`Draw3.DrawingController.cpp:22761`、`Draw3.DrawingController.cpp:26478`、`Draw3.DrawingController.cpp:26603`、`Draw3.DrawingController.cpp:30440`、`Draw3.InkHistoryGpu.cpp:1283`、`.trellis/tasks/11-28-draw3-c2c-hot-preimage-world/design.md:46`

## 7. 纹理页、物理引用与迁移安全点

**事实**

- 热池为 128×128 BGRA8，64 KiB/槽、最多 256 槽/页。合成池为 256×256 BGRA8 Add + R16F Retain，384 KiB/槽、最多 64 槽/页，每 slice 有独立 SRV/RTV。两池按需增长。单条淘汰只归还槽，整批丢弃、Reset、禁用或策略收缩重排才释放页。当前收缩重排会先分配新页。另有独立 scratch、叶构建 `itemPool` 和就绪回放暂存。`Draw3.InkHistory.cppm:19`、`Draw3.InkHistoryGpu.cpp:300`、`Draw3.InkHistoryGpu.cpp:357`、`Draw3.InkHistoryGpu.cpp:389`、`Draw3.InkHistoryGpu.cpp:446`、`Draw3.InkHistoryGpu.cpp:527`、`Draw3.InkHistoryGpu.cpp:640`、`Draw3.InkHistoryGpu.cpp:1199`、`Draw3.InkHistoryGpu.cpp:2110`、`Draw3.InkHistoryGpu.cpp:2441`
- 持久物理地址在 `HotTile.slot`、`ResidentNode.slot` 和两张空闲槽表。`CompositionCachePlanner` 的 `slot.value` 是独立逻辑槽。C++ 临时借用包括 `NodeBuildResult.slot`、父子构建与回放中的 `OperatorPage&`/视图，以及现 `RestorePreimage` 的 `HotTile` 副本。合成页的视图由页内 `ComPtr` 持有，绑定到 immediate context 时也有引用。公开接口未暴露合成页视图，另有独立概览 SRV。维护队列仅存 `{pageIndex,node,tile,rasterGeneration}`，消费时重新解析页和树键。`Draw3.InkHistoryGpu.cpp:203`、`Draw3.InkHistoryGpu.cpp:225`、`Draw3.InkHistoryGpu.cpp:262`、`Draw3.InkHistoryGpu.cpp:1321`、`Draw3.InkHistoryGpu.cpp:1394`、`Draw3.InkHistoryGpu.cpp:2057`、`Draw3.InkHistoryGpu.cpp:2283`、`Draw3.InkHistoryGpu.cppm:249`、`Draw3.InkHistoryGpu.cppm:287`、`Draw3.InkHistory.cpp:1641`、`Draw3.DrawingController.cpp:1645`、`Draw3.DrawingController.cpp:30443`
- 父节点构建和回放期间 pin，按 `plannerKey` 解 pin，`Release` 拒绝 pin。未提交的热票据已有真实槽，planner 同时只允许一个待提交 reservation。`Draw3.InkHistoryGpu.cpp:1332`、`Draw3.InkHistoryGpu.cpp:2287`、`Draw3.InkHistory.cpp:1488`、`Draw3.InkHistory.cpp:1684`、`Draw3.InkHistory.cpp:1704`

**推断**　安全点在绘制线程顶层空闲服务，所有 build、restore、capture 调用已返回，事务内的物理槽计划也已销毁。每步重验候选，跳过 pin 与未提交票据，从其他现存页取空闲槽，解绑后在同一 context 依次提交 Add/Retain 两份复制，热池只复制颜色。之后更新唯一持久槽地址。空页清掉自由表记录并保留页号，统计只数仍持有的页与 slice。用现有 `CopyOperator` 和重排路径作参照。每步无需等待 GPU，能验证的是应用持有纹理字节数下降；单步提交和实际帧间隔仍需 Release 实测。`Draw3.DrawingController.cpp:30421`、`Draw3.InkHistoryGpu.cpp:675`、`Draw3.InkHistoryGpu.cpp:738`、`Draw3.InkHistoryGpu.cpp:1238`、`Draw3.InkHistoryGpu.cpp:2427`、`.trellis/tasks/11-28-draw3-c2c-hot-preimage-world/prd.md:29`

## 8. 测试更新

| 当前断言 | C2c 应补的断言 |
|---|---|
| `TestVisibleTileIndexAndHotScreenRects` 验可见索引随 Undo、几何更新和负坐标移动；后半验小数视口的屏幕块去重及 `{128,128,130,130}` 裁边。`inkStrokeModelerTestTests/ink_history_tests.cpp:421`、`inkStrokeModelerTestTests/ink_history_tests.cpp:449` | 保留索引断言。产品版本加整数负坐标、裁窗、去重、源偏移和跨缝。该测试工程链接 `inkStrokeModelerTest/draw3/` 副本，单独改断言不能验证产品实现。`inkStrokeModelerTestTests/inkStrokeModelerTestTests.vcxproj:170` |
| `TestPoliciesAndUndoBudget` 验 1024 槽、20 条 FIFO、单 pending、超预算拒绝和缩容。`TestCompositionLru` 验 512 槽、命中更新淘汰顺序、全 pin 拒绝与延迟缩容。`inkStrokeModelerTestTests/ink_history_tests.cpp:49`、`inkStrokeModelerTestTests/ink_history_tests.cpp:472` | 加部分释放、空元数据、四向余量、优先级及 pin。产品 planner 可在已编入生产 `Draw3.InkHistory` 的 headless 工程验证，GPU 行为走产品探针。`InkeysHeadlessTests/InkeysHeadlessTests.vcxproj:149` |
| `RunWhiteboardStorageProductionTest` 当前探针验证两池实际分配、整批清后资源计数归零。`RunShapeRendererTests` 用无窗口 WARP，覆盖有序图形、`Replace` 预览/提交/失败恢复及焦点 L1。`Draw3.DrawingController.cpp:16894`、`Draw3.DrawingController.cpp:17531`、`Draw3.ShapeRendererTests.cpp:41`、`Draw3.ShapeRendererTests.cpp:545`、`Draw3.ShapeRendererEditTests.inl:96`、`Draw3.ShapeRendererEditTests.inl:140`、`Draw3.ShapeRendererEditTests.inl:210` | 存储探针使用确实可腾空多页的夹具，验证迁移后像素、无新增纹理、页与字节下降、pin/pending 保护及设备重置。像素用例覆盖半透明、橡皮与冷热交界；同路径要求逐字节，跨路径需明确量化基线，现图形夹具容差为 2。`Draw3.ShapeRendererEditTests.inl:54`、`Draw3.InkHistoryGpu.cppm:162` |
| `--draw3-pan-shift-test` 的运动历史夹具覆盖拖动与惯性、环形原点不变、FIFO、内容戳与代次、全写域脏区、屏外不写、失败清透明。旧票据故意用**目标视口键标记旧画面**，并断言运动中不消费、不采集。`Inkeys/IdtMain.cpp:2044`、`Draw3.PanHistoryTests.inl:165`、`Draw3.PanHistoryTests.inl:180`、`Draw3.PanHistoryTests.inl:228`、`Draw3.PanHistoryTests.inl:243`、`Draw3.PanHistoryTests.inl:304`、`Draw3.PanHistoryTests.inl:326` | 用真正的隐藏态 L2 按采集视口种票据，再提交目标、平移、Undo。分别断言热/混合/冷/屏外与 Redo re-arm 后再 Undo。热分支脏区断言改为覆盖实际改变区域。保留原点、回滚、过时代次断言，并在滚动夹具加热写脏区与整帧对照。`Draw3.PanScrollTests.inl:176`、`Draw3.PanScrollTests.inl:355`、`Draw3.PanScrollTests.inl:382` |

## 9. 诊断

**事实**　`[Undo] ... path= ... hot_remaining=` 与 `[Redo] ... path=direct_draw hot_rearmed=` 在普通成功路径末尾。默认 `DiagnosticOutput::Line` 在产品走 `Draw3` 模块、`Debug` 等级、无调试 channel；测试标准流模式走 stdout。运动路径提前返回，主要由 `CanvasPan` 输出重画量与耗时。当前 `hotRemaining` 在构造日志对象前就已计算。`Draw3.DrawingController.cpp:27673`、`Draw3.DrawingController.cpp:27683`、`Draw3.DrawingController.cpp:27910`、`Draw3.DrawingController.cpp:27466`、`Draw3.DrawingController.cpp:32504`、`Draw3.DiagnosticOutput.h:19`、`Draw3.DiagnosticOutput.h:87`、`Draw3.Diagnostics.cpp:43`

**推断**　成功提交点可复用业务已有的热写、冷写、屏外决策生成四类。用帧级 `CanvasPan` 开关保护附加计数、取时、格式化和热链扫描。关闭时只保留开关判断与业务本来需要的分流。焦点 L1-only 保留 `focus_layer`，避免计成 L2 冷重画。`Draw3.DrawingController.cpp:27568`、`Draw3.DrawingController.cpp:29524`、`Draw3.Diagnostics.cpp:838`

## 10. 已完成项与设计差异

**事实**　C2a/C2b 已交付整数视口、世界 256 合成键、叶到根失效、读前补齐、候选区间回放、环形清写、概览按内容戳失效和滚动脏区。C2c 可复用这些入口。当前仍缺按栅格保存的热采集域、混合事务提交、部分槽扣账、驻留调度与无分配页整理。`Draw3.DrawingController.cpp:5028`、`Draw3.InkHistoryGpu.cpp:245`、`Draw3.InkHistory.cpp:823`、`Draw3.DrawingController.cpp:2696`、`Draw3.InkHistoryGpu.cpp:2119`、`Draw3.DrawingController.cpp:2595`、`Draw3.DrawingController.cpp:32053`、`Draw3.InkHistoryGpu.cpp:203`、`Draw3.InkHistoryGpu.cpp:1199`

**推断**　首要差异是静止采集与运动 Redo 的冲突、`readyAt` 的实际归属，以及静止与运动 `Replace` 丢弃策略不同。另一个性能风险是直接把每次静止全热 Undo 迁入 S6 的整份 history 深拷贝。建议先测重页 CPU 成本，只有需要候选重画时才构建候选副本的优化可独立评估。`Draw3.DrawingController.cpp:2347`、`Draw3.DrawingController.cpp:2507`、`Draw3.DrawingController.cpp:27204`、`Draw3.DrawingController.cpp:27710`

## handoff §4 四个设计点的建议定案

| 点 | 建议 → 理由 → 备选 |
|---|---|
| 1. 环形 | **贴回支持环形，运动 Redo 的采集也支持环形。** 静止采集保留先转回。这样运动历史保持原点且能即时 re-arm。备选是先只交付环形 Undo，运动 Redo 暂冷，直到下一子步补齐。`Draw3.Renderer.cpp:201`、`Draw3.DrawingController.cpp:2353`、`Draw3.InkHistoryGpu.cpp:1950` |
| 2. 就绪与事务 | **复用 S6 的写入和提交边界，按 256 域选择热或整块冷。** 只有完整覆盖证明才 `MarkReady`，命令写入立即显示。运动与静止 `Replace` 都走区间重放，建议成功提交时统一丢热。备选是首版仅接受 `H` 覆盖整个 `D`，以较低命中率换取更简单的覆盖判定。`Draw3.DrawingController.cpp:2324`、`Draw3.DrawingController.cpp:2398`、`Draw3.DrawingController.cpp:27204` |
| 3. 驻留 | **计划和执行都过滤，先可见恢复和补建，再扫除、整理。** 满池先用范围外槽，保留 C2b 额度与让出顺序。备选是在可见区就绪后先做一小批纯 CPU 驻留淘汰，为同帧补建腾槽，迁移仍放最后。`Draw3.DrawingController.cpp:27339`、`Draw3.DrawingController.cpp:30064`、`Draw3.DrawingController.cpp:30426` |
| 4. 整理 | **只在顶层空闲点迁移，每步一槽，页号稳定。** pin、pending 与在途借用排除。可见、前缘与预测标记随逻辑节点保留，迁移不改变配额；如果出现页号重用需求，再单独验证滞留引用。备选是先交付零存活页释放，随后按池启用活槽迁移。`Draw3.InkHistoryGpu.cpp:262`、`Draw3.InkHistoryGpu.cpp:675`、`Draw3.InkHistoryGpu.cpp:1275`、`Draw3.DrawingController.cpp:30421` |

## 对 design.md 的修订建议

| 原文位置 | 建议改法 → 理由 |
|---|---|
| `design.md:3`、`:7`、`:19` | 换当前锚点；把拖动和惯性的删除点合并到整数视口变化分支。`Draw3.DrawingController.cpp:25556` |
| `design.md:16`、`:17`、`:35` | 写清槽内紧凑原点和双向环形映射；显式列出 DPI 单独变化的丢弃合同；运动 Redo 先补隐藏态并采集，再候选重画。`Draw3.InkHistoryGpu.cpp:1993`、`Draw3.WindowControl.cpp:3634`、`Draw3.DrawingController.cpp:2347` |
| `design.md:23`、`:31`、`:32`、`:36` | 写明覆盖证明、实际 `readyAt` 归属、原历史重画失败后的降级。建议“部分在屏外”按目标保守足迹计算，含跨过视口边缘但还在同一 256 域的情况；若采用整域口径，应明确其与 PRD 的区别。`Draw3.DrawingController.cpp:2208`、`Draw3.DrawingController.cpp:2507`、`Draw3.DrawingController.cpp:2353`、`.trellis/tasks/11-28-draw3-c2c-hot-preimage-world/prd.md:12` |
| `design.md:48`、`:58`、`:60`、`:65` | 明确后台替换与前台 LRU 的关系、旧维护队列也受限制、热条目部分减账、两池复制次数分别为二和一。驻留页统计区分稳定页号与实际存活页。`Draw3.InkHistoryGpu.cpp:1275`、`Draw3.DrawingController.cpp:30440`、`Draw3.InkHistory.cpp:1527`、`Draw3.InkHistoryGpu.cpp:675`、`Draw3.InkHistoryGpu.cpp:2427` |

## 实施入口速查表与拆分建议

以下每步可独立编译和验收。S2、S4 由 **Sol High** 按子步推进。共用构建门禁为 `InkeysRepo.sln`、`Debug | ARM64`、ARM64 原生 MSBuild，至少五分钟。新增像素 pass 若有，沿用生产和 Win7 保护版门禁。`.trellis/tasks/archive/2026-11/11-28-draw3-c2a-raster-cold-flip-index/implement.md:15`、`.trellis/tasks/archive/2026-11/11-28-draw3-c2b-pan-incremental-display/implement.md:5`

| 步骤 | 入口与独立门禁 |
|---|---|
| **S1** | 普通与运动成功出口接诊断，现阶段输出实际冷/热/屏外基线。验证关闭时无额外取时、扫描、格式化。`Draw3.DrawingController.cpp:27466`、`Draw3.DrawingController.cpp:27683`、`Draw3.DrawingController.cpp:27910` |
| **S2a** | 换采集计划、`HotTile` 和读前补齐三处调用，先保留旧匹配门槛与平移丢弃，旧路径照常可跑。门禁为静止笔/橡皮、Redo、焦点及负坐标裁剪。`Draw3.InkHistoryGpu.cpp:203`、`Draw3.InkHistoryGpu.cpp:1793`、`Draw3.DrawingController.cpp:2721`、`Draw3.ShapeRuntimeActions.inl:237` |
| **S2b** | 拆查找、环形贴回和消费 API，先接静止成功提交。门禁为跨双缝源盒、原点不变、取消与成功消费，保留 C2b 运动测试的旧行为。`Draw3.InkHistoryGpu.cpp:2039`、`Draw3.DrawingController.cpp:27561`、`Draw3.Renderer.cpp:201` |
| **S2c** | 接静止和运动混合 Undo，共用 256 域计划及回滚；同一步移除平移丢弃与视口匹配，保留翻页等失效，补 DPI 合同。门禁为真前像、四类、`Replace`、失败保票据及 scroll 像素。`Draw3.DrawingController.cpp:2311`、`Draw3.DrawingController.cpp:25556`、`Draw3.DrawingController.cpp:27454`、`Draw3.PanHistoryTests.inl:180` |
| **S2d** | 给运动 Redo 加隐藏态补齐与环形采集，在候选提交后 re-arm。门禁为 Undo→Redo→Undo、失败取消、补齐失败降级、同批 FIFO 和原点不变。`Draw3.DrawingController.cpp:2345`、`Draw3.DrawingController.cpp:2674`、`Draw3.DrawingController.cpp:27887` |
| **S3** | 接四向驻留、过滤两条预建入口和旧维护、分批淘汰及槽减账。门禁为余量独立、近远顺序、可见优先、递归配额和输入让出。`Draw3.DrawingController.cpp:26437`、`Draw3.DrawingController.cpp:27319`、`Draw3.DrawingController.cpp:30440`、`Draw3.InkHistory.cpp:1465` |
| **S4a** | 两池先支持稳定页号和释放已空页，更新增长、策略重排和 `Residency` 遍历。验证无迁移也能回收空页，以及释放后再增长可用。`Draw3.InkHistoryGpu.cpp:389`、`Draw3.InkHistoryGpu.cpp:640`、`Draw3.InkHistoryGpu.cpp:1199`、`Draw3.InkHistoryGpu.cpp:2427` |
| **S4b** | 接合成池单槽迁移与空闲调度。用多页夹具验证 Add/Retain 等价、pin 不动、零新纹理、输入一步内让出。`Draw3.InkHistoryGpu.cpp:675`、`Draw3.InkHistoryGpu.cpp:1239`、`Draw3.DrawingController.cpp:30421` |
| **S4c** | 接热池单槽迁移与联合统计。验证 pending 跳过、迁移后热贴回、设备重置、页字节下降，再做 Release 帧间隔验收。`Draw3.InkHistoryGpu.cpp:498`、`Draw3.InkHistoryGpu.cpp:2020`、`Draw3.DrawingController.cpp:17531`、`Draw3.DrawingController.cpp:29609` |