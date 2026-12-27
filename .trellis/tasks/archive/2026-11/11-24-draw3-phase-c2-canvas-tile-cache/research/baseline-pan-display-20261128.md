# C2 基线调查 B：视口、平移显示、缩放与呈现（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读调查，代码基准 `e302280b`；Claude 已抽查 `CanvasNavigation.cpp:102`、`:1654`、`Bridge.h:198`、`DrawingController.cpp:25305` 属实。行号随代码变化，实施前复核。

## 事实

只读核对了 `refactoring/draw`（`e302280b`）的当前工作树，未修改文件，未运行测试。下文 Draw3 源码文件名均相对于 `Inkeys/Inkeys/Drawing/Draw3/`。

**B1｜视口与比例。** `InkViewport` 是 `float x/y/scale`，默认 `(0,0,1)`。`IsValidViewport` 要求 `x/y` 有限、绝对值 ≤ 1,048,576、`scale == 1`。白板手势按内容位移的反方向更新视口，只记会话视角，平移本身不增页版本或触发保存。热页保留自己的视角。冷页按 UInk `{x,y,scale}` 创建画布，白板会话记忆优先于文件值。UInk 导入对越界或非 1 比例回退缺省并计入 Warn 汇总。导出拒绝非 1，原点页可省略 `viewport`。逐笔 Append、白板/PPT 整页和桌面日志快照均写死 1。  
`Draw3.InkDocument.cppm:51` · `Draw3.InkDocument.cpp:17,169,252` · `Draw3.DrawingController.cpp:1830,1860,1988,2394,4282,4499,4569,22204,23175,25420` · `inkStrokeModelerTest/draw3/uink_draw3_v11.cpp:577,838` · `.trellis/spec/native-desktop/uink-storage.md:111,114`

- **渲染与缓存。** `currentRasterKey` 写死 1，键的比较已包含 `scale`。可见世界范围仍用 `x/y + width/height`。`DrawStoredStroke` 的目标只带原点和尺寸，重放时减原点，笔和圆/矩形橡皮沿用存储宽度。图形重放用 `DrawShapeObject` 默认 `displayScale=1`，该参数用于几何构建及缓存键，GPU 批次只接收屏幕尺寸和原点。可信快照只比较 `x/y`，HLSL 常量传屏幕尺寸、目标矩形、UV 和模糊偏移。运行指标也要求 `viewportScale == 1`，并按减原点投影。  
  `Draw3.DrawingController.cpp:1648,1681,5492,5639,22880,28158` · `Draw3.InkHistoryGpu.cppm:38,124` · `Draw3.InkPrediction.cppm:644` · `Draw3.StrokeGeometry.cpp:1154,1175,1199,1215` · `Draw3.Renderer.cppm:315,688` · `Draw3.RendererShapes.cpp:223,275` · `Assets/ink.hlsli:4,33,44`
- **交互。** `ScreenToCanvas` / `CanvasToScreen` 只加减原点。落笔锁存视口，笔与橡皮按屏幕几何建模，入库加原点。图形入库加平移，手柄及命中用减去 `lround(viewport)` 后的窗口原点。激光和光标使用屏幕输入位置及 DPI/工具尺寸。DirectManipulation 拒绝带缩放或旋转的矩阵。  
  `Draw3.CanvasNavigation.cpp:55` · `Draw3.DrawingController.cpp:4835,21115,22328,22396,22421,22500` · `Draw3.StrokeGeometry.cpp:904,974` · `Draw3.ShapeRuntimeActions.inl:2,453,637` · `Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp:377,863` · `Draw3.WindowControl.cpp:658`

**B2｜亚像素。** 手势和惯性均可留下小数视口。拖动只做浮点减法与限位，松手、惯性归零、原生 `Ready` 和显式 `Stop` 路径均未见吸附。L0/L1 活动几何用屏幕像素坐标。L2 缓存回放用浮点矩形、点采样，脏区向外取整。热前像按屏幕块拆分，因为世界 128px 瓦片可能覆盖 129 个屏幕像素。快照用浮点 UV 与线性采样，呈现端接收整数 `RECT`。  
`Draw3.CanvasNavigation.cpp:21,1477,1510` · `Draw3.DrawingController.cpp:4072,4257,4282,4350` · `Draw3.InkHistoryGpu.cpp:121,671,1064` · `Draw3.InkHistoryGpu.cppm:106` · `Draw3.Renderer.cpp:1177` · `Draw3.RendererSnapshot.cpp:85,217` · `Draw3.TransparentPresentation.cpp:2626`

**B3｜平移帧。** `updateCanvasNavigation` 先落定图形焦点、改视口、丢热前像。刷新分支整屏清 L2、重置瓦片计划、强制本帧全画布呈现。白板手势本身不置 `viewportRefreshClearsTransient`。命令平移置该标记，清 L0/L1、橡皮临时态及激光。有序直接重放降级也会借用并清 L0/L1。  
`Draw3.DrawingController.cpp:22185,25305,26082,26136` · `Draw3.InkHistoryGpu.cpp:769`

- 每帧预算 `clamp(目标帧间隔 − 上帧工作 − 上帧 Present − 1 ms, 0, 4 ms)`，瓦片数向下取整。单瓦片提交耗时 EWMA 初始 0.5 ms，新样本权重 0.2、下限 0.01 ms。按可见→前缘→预测带→后缘处理。可见瓦片通过 `RestoreComposition` 写 L2，命中也要绘制，缺失可当帧造节点或按序重放。屏外只预建根节点。瓦片之间检查输入和 wake generation，失败保留游标并抑制本帧提交成功。预算限制瓦片数，单块提交可以超预算。  
  `Draw3.CanvasNavigation.cpp:1539,1654` · `Draw3.DrawingController.cpp:19625,26119,26143,26168,26189,28147,28495` · `Draw3.InkHistoryGpu.cpp:1462,1506`
- 可见区未齐时先拷当前 L2，再把旧可信快照按视口差垫在下方，权重为 `1 − L2 alpha`，最后叠活动层和临时视觉。快照只覆盖新旧视口的交集。速度 ≤300 DIP/s 时单次线性采样，超过后走 9 tap，半径按 `(speed−300)/6000` 线性增至 12 DIP，再乘 DPI。可见瓦片齐、无焦点层且签名变化时，整张 `CopyResource` 更新可信快照。恢复尾帧的合成和 Present 仍按当帧脏区决定。  
  `Draw3.DrawingController.cpp:26200,28026,28059,28147,28200,28282` · `Draw3.RendererSnapshot.cpp:100,147,197,227` · `Draw3.CanvasNavigation.cpp:102` · `Draw3.CanvasNavigation.cppm:17` · `Assets/inkPixelShader.hlsl:513`

**B4｜输入与预取。** 产品手势只在白板 `Selection`（移动模式）准入。屏幕单指、多指、鼠标左键、笔尖/笔尾可拖动。右键和桌面/PPT 的 `Selection` 保持隔离。触控板按后端走 DirectManipulation 或 `WindowRegistration`，消费累计位移和系统惯性。移动或惯性中保持 `Selection` 就不会建笔。退出移动模式停止导航，合法绘制 Down 可抢停，触摸拖动期间已被抑制的笔须抬起后重新落笔。  
`Draw3.Bridge.h:198` · `Draw3.DrawingController.cpp:3699,4320,4402,20385,20615,22001` · `Draw3.CanvasNavigation.cpp:668,689` · `Draw3.WindowControl.cpp:2970`

`CanvasPanDynamics::Step` 由 `CanvasPanInput` 驱动。默认上限 12,000 DIP/s，屏幕笔回退 9,000 DIP/s，物理 Touch/笔分别 2,400/1,800 mm/s。现有 `VelocityDip/Pixels` 带方向，预测取 150 ms、最长 1.5 倍视口对角线。触控板累计差未接入这两个速度 getter。  
`Draw3.CanvasNavigation.cppm:14,43,94` · `Draw3.CanvasNavigation.cpp:177,940,1169,1477,1562` · `Draw3.DrawingController.cpp:3982,4218,4263,4336,4384`

**B5–B6｜呈现与背景。** C1 对脏区做裁剪、归并。视口刷新帧强制整屏，后续恢复先合成瓦片脏区的外接矩形，快照活动时同样走单矩形。白板用主 Drawpad。DComp 双缓冲 FLIP、Win7Dwm 单缓冲 SEQUENTIAL 均用 `Present1`，局部提交带 dirty rect。ULW 按脏区拷到 staging，经 `Map` 逐行写 DIB，再调 `UpdateLayeredWindowIndirect`。强制全帧绕过异步节流并立即完成，4K 每次有效像素载荷约 31.6 MiB。Freeze 默认用独立 UI3 D2D/WARP 场景画点阵/网格，异步接收 `x/y/moving`。22–35 像素帧/s、落后最多 3–4 个样本是旧屏外记录。  
`Draw3.DrawingController.cpp:22061,25716,26396,28026` · `Draw3.Bridge.h:191` · `Draw3.TransparentPresentation.cpp:934,976,1011,1088,1276,2054,2241,2643` · `Draw3.WhiteboardModel.h:27` · `Inkeys/Inkeys/UI/Whiteboard/Whiteboard.cpp:207,1366` · `.trellis/spec/native-desktop/whiteboard.md:218,244,308` · `.trellis/tasks/11-24-draw3-phase-c2-canvas-tile-cache/prd.md:41`

**B7｜内存。** 3840×2160 原始载荷，L2 和可信快照各 31.6 MiB，L0/L1 各 47.5 MiB（BGRA8 + R16F）。最终面每张 31.6 MiB。主 ULW 最多另有两张 staging 加一个 DIB，合约 94.9 MiB。按需图形材质及合成两对整屏纹理另约 94.9 MiB。热前像 128px、64 MiB/20 条 FIFO，严格匹配视口和尺寸。合成缓存 256px、192 MiB LRU，32 项一叶，按画布、栅格键、节点、瓦片及 generation 命中，另有三对瓦片 scratch，约 1.125 MiB。找到控制器策略 setter，未找到设置页接线或按显存压力动态调预算。快照分配失败可无垫底，缓存失效可走有序重放。  
`Draw3.Renderer.cpp:303,728,838` · `Draw3.RendererSnapshot.cpp:41` · `Draw3.RendererShapes.cpp:130` · `Draw3.TransparentPresentation.cpp:707,2068` · `Draw3.InkHistory.cppm:19` · `Draw3.InkHistory.cpp:811,1503` · `Draw3.InkHistoryGpu.cpp:511,1050,1145,1291,1506` · `Draw3.DrawingController.cpp:18501,25900` · `.trellis/spec/native/runtime-and-rendering.md:1082`

**B8–B9｜通用性与用例。** 恢复按 `{pageGuid, device}` 和当前 Canvas 工作。白板翻页显式丢两种 GPU 缓存，再同步恢复可见瓦片。桌面/PPT 另有 `TranslateViewport` 命令分支，复用恢复并调用版本变更逻辑。`--canvas-pan-only` 测坐标、限位、释放、顺序及 Freeze 跟随。`--draw3-canvas-pan-feel-test` 测 30–240 Hz、DPI、轻点刹停和惯性。`--draw3-control-fence-test` 测 Clear 前后 Down 顺序、拒收接触不复活、工作区门禁和每页视角。`--draw3-hidden-test` 用隐藏 HWND 验证左拖改视角、右键隔离和退出停止。`--draw3-whiteboard-pattern-test` 的离屏像素用例验证快照垫底及背景混合顺序。  
`Draw3.DrawingController.cpp:11709,13089,13247,13332,19048,22890,25305,25458` · `InkeysHeadlessTests/animation_tests.cpp:1778,1835` · `InkeysHeadlessTests/draw3_canvas_pan_tests.cpp:683,3131` · `Inkeys/IdtMain.cpp:2003,2252,2288` · `Draw3.HiddenWindowTest.cpp:481,542` · `Draw3.RendererPattern.cpp:536`

## 推断

桌面/PPT 的非零视口在共用重放路径有基础。直接 `SetViewport` 会跳过热前像退休、L2 刷新和版本通知。复用命令也要区分白板只记会话视角与桌面/PPT 的日志、恢复及输入门禁。现有图形焦点层可只重画 L1，旧 PRD 所述“每次编辑清两种缓存”适用于旧重放路径及编辑撤回/重做，不能作为所有预览的成本基线。  
`Draw3.InkDocument.cpp:169` · `Draw3.DrawingController.cpp:19048,21993,22204,23655,25305` · `Draw3.ShapeRuntimeActions.inl:102,353,687`

## 待实测

用现有 `render` 日志量化热命中、冷瓦片、原生触控板的提交间隔、模糊占比和恢复时间。分开测 4K Hardware/WARP、DComp/ULW/Win7Dwm 的 GPU 工作、ULW `Map`/行拷贝和真实上屏延迟。已有冷页记录给出 Release 953 笔约 240 ms（78%）、Debug 923 笔约 290 ms（64%），Release 足迹 35–60 ms。旧 C1.5 的 121–184 ms 是较小页面的命令提交数据。  
`Draw3.DrawingController.cpp:28422` · `Draw3.TransparentPresentation.cpp:976,1007,1102` · `.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/s7b-load-benchmark-20261126.md:53,68,73,90` · `.trellis/tasks/archive/2026-11/11-24-whiteboard-uink-load-speed/research/load-timing-logs.md:47,60`

## 对 C2 设计的影响与风险

1. **增量 L 形条带。** 重用重叠区和缩小呈现脏区是两件事。L2 内部搬移后，重叠区在屏幕上也可能改像素，当前 Present 路径只传 dirty rect。小数位移累计重采样、拐角重复混合、已擦透明区与未恢复区混淆，都可能破坏像素。空间索引可复用足迹粗筛，仍需稳定 Stroke ID、历史顺序、橡皮候选和旧/新覆盖范围，为第 7 步及区间重放留接口。  
   `Draw3.TransparentPresentation.cpp:2241,934` · `Draw3.InkHistoryGpu.cpp:1429` · `.trellis/spec/native-desktop/draw3-integration.md:754` · `.trellis/tasks/11-16-inkeys3-midterm-refactor/research/第7步 Inkeys3_墨迹圈选与擦除兼容编辑_需求及技术调查_20261124.md:177`
2. **半透明全页概览。** 稀疏远端笔迹会放大全页包围盒。需确认尺寸/显存上限、降采样后细笔可辨性、页版本失效，以及只在缺失区显示的规则。沿用 `1 − alpha` 垫底可能让半透明墨迹变深或让已擦区域显出旧墨迹。  
   `Draw3.InkHistory.cppm:40` · `Draw3.RendererSnapshot.cpp:100,205` · `.trellis/tasks/11-24-draw3-phase-c2-canvas-tile-cache/prd.md:37`
3. **`scale != 1`。** 只放开校验会让可见瓦片、直接重放、缓存、快照和指标使用不同变换。UInk 导入兑现非 1 后，需明确该视图如何维持交互禁用，尤其是恢复后落笔、橡皮和图形命中。Win7 SP1 + KB2670838、v143/C++20 和热路径无阻塞仍是边界。  
   `Draw3.DrawingController.cpp:1681,5492,21120,22880,28158` · `Draw3.StrokeGeometry.cpp:1199` · `.trellis/tasks/11-24-draw3-phase-c2-canvas-tile-cache/prd.md:40,49` · `.trellis/tasks/11-16-inkeys3-midterm-refactor/prd.md:51`
4. **移除运动模糊。** 去掉 9 tap 可降低快照采样成本，整屏清除、复制、冷重放和 ULW 读回仍各有成本。验收应覆盖高速下占位交接、反向、无重叠与停止后整数落点，确认最后一帧会清掉旧占位。  
   `Assets/inkPixelShader.hlsl:513` · `Draw3.RendererSnapshot.cpp:172,197,215` · `Draw3.DrawingController.cpp:26097,26200` · `Draw3.TransparentPresentation.cpp:1288` · `.trellis/tasks/11-24-draw3-phase-c2-canvas-tile-cache/prd.md:34,58`