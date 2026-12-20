# C2 基线调查 A：缓存、历史、足迹与冷重建（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读调查，代码基准 `e302280b`；Claude 已抽查 `InkHistoryGpu.cpp:1291`、`DrawingController.cpp:25321` 等关键锚点属实。行号随代码变化，实施前复核。

## 事实

核对的是当前工作树 `refactoring/draw`，HEAD `e302280b`。本次仅直接读取文件，未修改文件或运行构建、自检。**C2 的两个起点不同：热前像仍保存屏幕像素，合成缓存已经使用画布坐标，并能跨纯平移复用。** `.git/HEAD:1`，`.git/refs/heads/refactoring/draw:1`，`Draw3.InkHistoryGpu.cpp:191`、`:230`、`:745`，`Draw3.DrawingController.cpp:25321`

**A1｜热前像。** `HotEntry` 保存票据、提交标志、前后 raster token，以及 `page/slice + screenRect` 列表。画布足迹先投影，再按 128px 屏幕网格去重分块。实际像素在 D3D11 BGRA8 纹理数组，默认 64 MiB / 20 条，按条 FIFO。撤销从新到旧匹配已提交条目，要求 `pageGuid + device`、`RenderItemId{index,generation}`、`rasterKey{device,scale,targetFormat,pipelineGeneration}`、`afterState`、视口 `x/y` 和窗口 `width/height` 全等。命中 GPU 拷回 L2，消费条目并返回 `beforeState`。`Draw3.InkHistory.cppm:19`、`:77`，`Draw3.InkHistory.cpp:1374`，`Draw3.InkHistoryGpu.cppm:25`，`Draw3.InkHistoryGpu.cpp:191`、`:317`、`:1064`、`:1230`、`:1291`，`Draw3.DrawingController.cpp:23819`

- **采集。** 普通抬笔含橡皮，以及追加项 Redo，在改写 L2 前采集，成功后确认，失败取消。新图形走焦点层时推迟到失焦落定，且要求 `rasterState == beforeState`。旧图形编辑、关闭焦点层功能时的构造回放和 Clear 无独立热前像采集。`Draw3.DrawingController.cpp:4941`、`:24054`、`:24122`、`:27677`、`:27781`，`Draw3.ShapeRuntimeActions.inl:111`、`:236`、`:474`，`Draw3.DrawingController.cpp:24181`
- **丢弃清单。** 视口类为白板拖动/惯性、非白板 `TranslateViewport`、窗口 Resize。其余生产整批入口为文档槽切换及经该入口的恢复、白板页切换、旧图形预览/提交、`Replace` Undo/Redo、Clear。设备恢复 `Release/Initialize` 重置，析构释放。单条还有 FIFO/策略收缩、捕获取消、命中消费，禁用策略或重排失败会清空。焦点编辑换 token，旧条目可保留但失配。显式调用另有存储自检、图形像素自检和 benchmark。`Draw3.DrawingController.cpp:22211`、`:25325`、`:25938`、`:23086`、`:25463`、`:23673`、`:24181`、`:25798`、`:716`、`:14541`，`Draw3.ShapeRuntimeActions.inl:111`，`Draw3.InkHistoryGpu.cpp:373`、`:1108`、`:1140`、`:1208`、`:1283`、`:1334`、`:1362`，`Draw3.ShapeRendererEditTests.inl:71`，`Draw3.ShapeRendererBenchmark.inl:126`

**A2｜合成缓存。** 256px 有符号画布瓦片，按历史项每 32 项一叶，隐式二叉节点为 `{firstBlock,blockCount}`。`DecomposeRange` 按先后顺序输出完整无屏障节点、边界逐项段及独立屏障项。叶内按序光栅化，父节点组合或复制子算子。键为 `pageGuid/device + rasterKey + tile + node + tileGeneration`，当前 `scale=1`，视口平移只影响写回投影。每节点一对 BGRA8 Add、R16F Retain，默认 192 MiB，LRU 跳过 pin。橡皮也是按序合成的仿射算子，`Add=0, Retain=1−coverage`。`Draw3.InkHistory.cppm:23`、`:100`，`Draw3.InkHistory.cpp:942`、`:1000`、`:1537`，`Draw3.InkHistoryGpu.cpp:230`、`:501`、`:670`、`:816`、`:932`，`Draw3.DrawingController.cpp:22880`，`Assets/inkPixelShader.hlsl:490`、`:583`、`:689`

追加、可见性变化、屏障变化递增受影响瓦片从叶到根的 generation，几何更新取旧新瓦片并集，旧键可留待淘汰。恢复缺节点时按需建树，运动中预取根，满叶后也排队在空闲时预建。切槽、白板翻页、Clear、旧图形编辑及构造回放会丢弃合成缓存。Resize 通常换 pipeline generation，回绕才显式清空。`Draw3.InkHistory.cpp:808`、`:835`、`:859`、`:912`、`:922`，`Draw3.InkHistoryGpu.cpp:939`、`:977`，`Draw3.DrawingController.cpp:23087`、`:24182`、`:25464`、`:25941`、`:26182`、`:26490`、`:27691`，`Draw3.ShapeRuntimeActions.inl:111`、`:481`

**A3｜足迹与查询。** 绘制线程在提交、物化及编辑时调用 `BuildStrokeTileFootprint`，生成 `pixelBounds`、`undoTiles`、`compositionTiles` 和极端坐标回退标记。消费者包括前像裁块、落定脏区、合成树和局部恢复。未发现返回区域内笔画 ID 的查询。最接近的是 `VisibleContentBounds` 逐项求可见项边界并集、`VisibleCompositionTiles` 按可见项引用计数枚举瓦片，以及 `tileBlocks_` 的 Tile→历史叶组。`Draw3.DrawingController.cpp:692`、`:2031`、`:4921`、`:23707`，`Draw3.InkHistory.cpp:691`、`:849`、`:987`、`:1267`、`:1322`，`Draw3.InkHistoryGpu.cpp:1199`

**A4｜冷重建。** 白板冷翻页提交 `Load`，`PagedInkStore` worker 读页、解码、导入，唤醒绘制线程。后者核对页身份、加载代次、确认修订和 Clear 边界，物化整个当前区间、重算足迹和 token，恢复会话视口，再走内部 `SetPage`。PPT `LoadLane` 可物化多页，**同 lane 翻页仍调用 `restoreSwitchedDocument` 并丢弃两类缓存**。随后清 L2/L1/L0 与 back buffer，在同帧同步提交所有有内容的可见瓦片，合成后 Present。设备恢复则释放旧 GPU 缓存，进入有预算的视口恢复。`Draw3.PagedInkStore.cpp:679`、`:1495`、`:1612`，`Draw3.DrawingController.cpp:1966`、`:1987`、`:4535`、`:19293`、`:22903`、`:23058`、`:23081`、`:24769`、`:24848`、`:24903`、`:25478`、`:25798`、`:25843`、`:28283`

冷叶每个相交项清 Add/Retain 两次，按瓦片原点重做笔画上传和 Draw，再做一次算子合成及两次常量上传。跨瓦片重复这些工作，父节点另有合成或复制，最后逐瓦片写 L2。历史 PRD 的约 3 Draw / 3–4 次上传是量级，具体随笔型、批次和树结构变化。旧 Debug 98/246 笔、77/78 块的 `gpuMs` 为 121–184 ms。C1.4 后 Release 953 笔 p50 为 worker 22.1、足迹 38.0、GPU 提交 239.2、总计 306.8 ms，Debug 923 笔分别为 48.0、95.4、288.7、453.2 ms。`gpuMs` 计 CPU 提交。`Draw3.InkHistoryGpu.cpp:549`、`:577`、`:636`、`:745`、`:816`、`:1006`，`Draw3.RendererPrimitives.cpp:120`，`Draw3.DrawingController.cpp:25485`， [旧基准:47](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/archive/2026-11/11-24-whiteboard-uink-load-speed/research/load-timing-logs.md:47) · [C1.4 后基准:53](D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/s7b-load-benchmark-20261126.md:53)

**A5–A6｜编辑、冷 Undo/Redo。** 图形保留原 `strokeIndex`、`RenderItemId` 和对象 ID，用 `Replace` 日志记录前后版本。焦点路径只重画 L1，旧路径及 `Replace` Undo/Redo 清两缓存，在旧新足迹并集按完整 Z 序恢复。普通 Undo 未命中时，清相交瓦片，把被撤项两侧区间按序写回，成功后才改可见性，失败回滚。禁用缓存或建树失败时退化为逐瓦片扫历史、筛可见项和足迹后直放。普通 Redo 重画一笔，L2 未清晰时先恢复隐藏态背景，再为下一次 Undo 采集。Clear 换历史区间，白板驱逐保留同 GUID 空壳，PPT 移除的幻灯片可转入保留页。未见文档集合的删页入口。`Draw3.DrawingController.cpp:692`、`:862`、`:2692`、`:2885`、`:23646`、`:23857`、`:23990`、`:24031`，`Draw3.ShapeRuntimeActions.inl:90`、`:354`，`Draw3.InkHistoryGpu.cpp:765`、`:1400`、`:1506`，`Draw3.InkDocument.cppm:165`

**A7｜C1.6。** CPU 历史提交后、L2 写入前，开启恢复时才提交异步追加。worker 校验 `baseRevision`，分配顺序 `contentId` 和单笔 `undoId`，多部件图形同组。搬页或多块写入的写前登记供恢复截取完整前缀。恢复重新物化运行时 ID/token，桌面、白板装入后的旧记录结算依赖重新落盘。看门狗按绘制心跳和失败状态复验并走重启监督，受控 GPU 致命退出还有 CPU 封笔及保存。`Draw3.DrawingController.cpp:2036`、`:23219`、`:23316`、`:23583`、`:23642`、`:27543`，`Draw3.PagedInkStore.cpp:1099`、`:1206`，`Draw3.Host.cpp:793`，`Helper.Fatal.cpp:71`，`Helper.CrashHandler.cpp:573`

**A8｜现有自检。**

- `RunInkHistoryTests` 中 `TestPoliciesAndUndoBudget`、`TestHistoryAndRangeTree`、`TestVisibleTileIndexAndHotScreenRects`、`TestCompositionLru` 覆盖 FIFO、局部代次、区间、分块与 LRU。`inkStrokeModelerTestTests/ink_history_tests.cpp:49`、`:205`、`:421`、`:472`
- `RunWhiteboardStorageProductionTest` 验证真实 GPU 前像和合成节点分配、整批释放，未断言热拷回像素。`RunShapeRendererTests` 的无窗口 WARP 用例对照同层编辑、取消、失败回滚和冷回放像素。`Draw3.DrawingController.cpp:13926`、`:14530`，`Draw3.ShapeRendererTests.cpp:544`，`Draw3.ShapeRendererEditTests.inl:96`、`:138`、`:303`
- 隐藏窗口 `RunMode` 验证白板冷页读完且真实 Present 后才开放输入，`CheckPresentationPersistence` 覆盖 PPT 冷回载，`RunShapeFocusHiddenTest` 验证焦点编辑不触发瓦片回放。`Draw3.HiddenWindowTest.cpp:921`、`:1148`、`:2191`、`:5799`、`:5954`

## 推断

冷页热点更可能随**相交的笔画×瓦片及重复上传量**增长，单看总笔数或命中率会掩盖长笔和密集瓦片的成本。仅减少缓存节点重建，仍会留下屏幕 L2 写回成本。`Draw3.InkHistoryGpu.cpp:670`、`:816`，`Draw3.DrawingController.cpp:26168`

## 待实测

- 对当前 HEAD 重测冷页、PPT 同 lane、平移后 Undo/Redo，分别记录足迹、命令提交、首个清晰 Present、热命中、局部回退和资源占用。旧 `gpuMs` 只计提交，缓存计数只证明程序持有的引用。`Draw3.DrawingController.cpp:23916`、`:24140`、`:25485`，`Draw3.InkHistoryGpu.cppm:145`
- 平移仍整清 L2、按 0–4 ms 预算恢复，未清晰时用旧快照，超过 300 DIP/s 启用九点模糊，惯性上限 12000 DIP/s。Freeze 的 22–35 新像素帧/s、滞后 3–4 样本是历史屏外 WARP 数据。需测真实 Win7、ULW、硬件与 WARP 的帧时、接缝及背景相位。`Draw3.DrawingController.cpp:26095`、`:28158`，`Draw3.CanvasNavigation.cpp:1539`，`Draw3.CanvasNavigation.cppm:17`、`:43`，`Assets/inkPixelShader.hlsl:530`，`.trellis/spec/native-desktop/whiteboard.md:308`

## 对 C2 设计的影响与风险

- **前像正确性。** 规划时先确认部分移出后，混合恢复是否算热命中，以及缺片时撤销延迟的目标。现有前像是带采样相位的屏幕像素，当前平移保留小数坐标，停止路径未见取整。缩放还涉及 `IsValidViewport`、写回投影和 UInk 非 1 回退。`Draw3.InkHistoryGpu.cpp:1064`、`:1291`，`Draw3.CanvasNavigation.cpp:21`，`Draw3.DrawingController.cpp:4282`、`:20375`，`Draw3.InkDocument.cpp:17`，`inkStrokeModelerTest/draw3/uink_draw3_v11.cpp:577`
- **释放与调度。** 要明确“释放”按缓存条目、D3D 纹理数组引用还是实际显存验收。现有逐项淘汰只归还槽位。静止建缓存还须能让位于落笔，并保留 Win7 SP1 + KB2670838、MSVC v143、ULW 和无热路径阻塞约束。`Draw3.InkHistoryGpu.cpp:354`、`:847`、`:1571`，`Draw3.DrawingController.cpp:26490`，`Draw3.TransparentPresentation.cpp:978`，`.trellis/tasks/11-16-inkeys3-midterm-refactor/prd.md:53`
- **索引与中层编辑。** 第 7 步需要的是可按页、稳定对象身份和层序查询的粗筛，另有几何与擦除可见性精筛。规划须确认索引生命周期如何跨追加、Undo/Redo、同层替换、Clear 和冷装入，及长笔候选粒度。中层移动要验证旧新范围和上方橡皮的顺序，避免拿焦点层顶端编辑的结果外推；预览、提交与回滚也须避免复用错误代次。`Draw3.InkHistory.cpp:874`、`:1218`，`Draw3.DrawingController.cpp:23673`，`Draw3.ShapeRuntimeActions.inl:354`， [第 7 步研究 §5.1:177](<D:/Project/Inkeys/Repo/Inkeys/.trellis/tasks/11-16-inkeys3-midterm-refactor/research/第7步 Inkeys3_墨迹圈选与擦除兼容编辑_需求及技术调查_20261124.md:177>)