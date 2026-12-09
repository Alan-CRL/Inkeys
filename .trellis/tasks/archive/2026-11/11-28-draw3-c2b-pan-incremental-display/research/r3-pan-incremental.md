# C2b 设计调研 R3：平移增量显示（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读调研，代码基准 `e302280b`。行号随代码变化，实施前复核。

## 事实

基线为当前工作树 `refactoring/draw`、`e302280b`。以下 `Draw3.*` 和 `Assets/*` 锚点相对于 `Inkeys/Inkeys/Drawing/Draw3/`。本次只读文件，未运行构建、自检或实机测试。  
`.git/HEAD:1` · `.git/refs/heads/refactoring/draw:1`

**R3.1｜帧循环。** 绘制循环先尝试 `PrepareFrameLatency`，仅主输出的 DComp waitable 链可能在此等待，普通超时仍可推进。随后按需提前消费输入，用 `max(当前帧 QPC, 最新样本 QPC)` 推进 `CanvasPanInput::Step`。惯性按时间推进，帧尾按目标帧率可打断等待，成功 Present 不是推进条件。提前消费输入会立命令边界，实际画布命令通常在本帧视口推进和恢复之后、合成之前处理，两个处理点均要求 `active.empty()`。  
`Draw3.TransparentPresentation.cpp:2806` · `Draw3.DrawingController.cpp:185,4204,26001,26058,26438,27920,28518,28563`

**视口变化才触发整屏。** 手势平移先落定图形焦点，再按内容位移反方向更新浮点视口，丢弃热前像、保留世界合成缓存。刷新分支全清 L2，从可见历史的瓦片引用表采集候选并排序，强制全屏合成和呈现。可见瓦片即使命中也要写回 L2，缺失可当帧建节点或降级为有序回放。未齐时先复制当前 L2，再把旧可信快照按新旧视口交集垫在下方，权重为 `1 − L2 alpha`，随后叠 L1/L0 和瞬态视觉。超过 300 DIP/s 走 9 tap，6300 DIP/s 达 12 DIP 半径。可见区齐、无焦点且签名变化时整面复制新快照。视口未再变化的恢复尾帧可局部呈现，未齐时恢复脏区走外接矩形。  
`Draw3.DrawingController.cpp:22185,22204,26097,26126,26168,26396,28026,28059,28158,28179,28283` · `Draw3.InkHistory.cpp:1322` · `Draw3.InkHistoryGpu.cpp:1462,1506` · `Draw3.RendererSnapshot.cpp:100,172,197` · `Draw3.CanvasNavigation.cpp:102` · `Draw3.CanvasNavigation.cppm:17` · `Assets/inkPixelShader.hlsl:513`

**4K 工作量与计时。** 3840×2160 BGRA8 单面有效载荷约 **31.6 MiB**。移动刷新帧提交全清、瓦片写回、L2 到输出面的整面复制，再视情况做快照采样、活动层和叠加物合成。普通合成在两活动层为空时跳过算子 pass。DComp 双缓冲 `FLIP_SEQUENTIAL` 与 Win7Dwm 单缓冲 `SEQUENTIAL` 都走 `Present1(0,0,…)`，局部帧才填 dirty rect。ULW 还要 staging 复制、`Map`、逐行写 DIB 和 `UpdateLayeredWindowIndirect`，强制全帧走立即完成。`render` 日志已有瓦片数、yield、`recovery-ms`、`composite-ms`、`work-ms`、`present-ms`、fallback 和提交间隔及样本年龄，计的是 CPU 墙钟。`FrameCostProbe` 有非阻塞 GPU 时间戳，但起点在平移恢复后，不能拆出该段 GPU 成本。  
`Draw3.Renderer.cpp:858` · `Draw3.DrawingController.cpp:7410,7489,18564,26618,28276,28422` · `Draw3.TransparentPresentation.cpp:934,978,1007,1088,1288,2054,2241`

**R3.3 / R3.5｜运动与预建。** 自有 Touch、Pen、Mouse fling 的闭式终点为 `T=τ·log1p(v/(cτ))`、`D=τv−cτT`，沿释放向量，末帧补足差量；限位轴单独清速度。原生 DirectManipulation 与 `WindowRegistration` 都由系统提供惯性，Draw3 消费累计差，`Ready` 结算尾差后清状态。当前普通松手、自然结束、`Ready` 和显式 `Stop` 均保留浮点视口。预测用自有动力学速度乘 150 ms，上限 1.5 倍视口对角线，排序为可见→前缘→预测→后缘，原生累计差未接入速度 getter。每帧预算为 `clamp(目标间隔−上帧工作−上帧 Present−1 ms, 0, 4 ms)`，用单块提交 EWMA 换算块数并向下取整，块间检查输入和 wake generation。屏外请求预建根节点；另一路在抬笔填满 32 项叶时按足迹入队，最多 4096 项。无活动笔、导航或恢复、脏区和动画等时，先完成待提交的 ULW，再检查输入，每轮做一项。抢占粒度是瓦片。合成槽 384 KiB，默认全局 LRU 192 MiB、512 槽；屏外与空闲预建共用额度。热前像为屏幕 128px、64 MiB/20 条，回拷严格匹配视口与尺寸。  
`Draw3.CanvasNavigation.cpp:854,903,1477,1539,1562,1654` · `Draw3.CanvasNavigation.cppm:14` · `Draw3.WindowControl.cpp:638,699,736,2970` · `Draw3.DrawingController.cpp:3982,4072,4269,4282,4332,19391,26143,26182,26490,27691,28495` · `Draw3.InkHistory.cppm:19` · `Draw3.InkHistory.cpp:1503,1644` · `Draw3.InkHistoryGpu.cpp:1291`

**R3.4 / R3.7｜命令。** `stopCanvasNavigation("canvas-command")` 清自有及原生运动并压制已登记触点，也发生在 `redoClear` 分流之前。普通 Undo 在当前视口试热回拷，冷路径清受影响瓦片并按排除目标项的区间重放，成功后才提交可见性。Redo 在视口未齐时先恢复隐藏态背景，再借 L0 光栅化、采前像、混入 L2、提交历史。跨 Clear Undo 可整体换历史区间，Redo Clear 复用 Clear 事务。产品 `TranslateViewport` 拒绝白板，在桌面/PPT 经场景及加载门后设刷新、清瞬态、记 `path=budgeted`，推进桌面 journal 或有内容 PPT 页的 revision。白板手势只记会话视角。实际找到的方向键生产者在 `inkStrokeModelerTest`，每次 ±64，白板产品手势仍由 `Selection` 门控。当前 `scale` 校验和 raster key 都固定为 1。  
`Draw3.DrawingController.cpp:20375,23779,23857,23889,24015,24031,24054,24074,24102,24237,25002,25044,25200,25305,19048,22204,22880` · `Draw3.Bridge.h:198` · `Draw3.InkDocument.cpp:17` · `inkStrokeModelerTest/draw3/window_control.cpp:1553`

## 推断

- **整数落点。** 自有 fling 可在释放时计算设备像素终点，对限位后的目标逐轴取整，并在尾段平滑吸收每轴不超过 0.5 px 的修正。固定方向的标量 `D` 通常无法同时对齐两轴。原生系统尾段、无 fling 松手及显式中止，应在最后有效位移后吸附。绘制 Down 抢停时，吸附须先于笔画锁存视口。是否可察觉需实测。  
  `Draw3.CanvasNavigation.cpp:854,871,903` · `Draw3.DrawingController.cpp:4282,4350,20630,21115`
- **空块。** 若 C2a 对当前历史切面和保守 AA 足迹的查询确认无贡献，清掉复用槽的旧像素后即可标透明 `Ready`，无需回放。纯橡皮从透明起步仍透明，但不能忽略它对同块较早墨迹的作用。已擦空不能靠几何候选数判定。背景独立于 L2，默认由 Freeze 持有，Draw3 后备也是 under pass。空间索引应保留历史顺序、稳定项身份、橡皮与长笔分段查询入口，供第 7 步使用。  
  `Draw3.InkHistoryGpu.cpp:775` · `Assets/inkPixelShader.hlsl:490` · `Draw3.WhiteboardModel.h:27` · `Draw3.DrawingController.cpp:18565` · `.trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index/design.md:113` · `.trellis/tasks/11-16-inkeys3-midterm-refactor/research/第7步 Inkeys3_墨迹圈选与擦除兼容编辑_需求及技术调查_20261124.md:177`

## 待实测

- **先定位 4K 帧耗时。** 在同页同轨迹比较静止、热命中、冷条带、斜向反转和无重叠大步。分开记录计划/提交、GPU 搬移/回放/合成、waitable 等待和真实显示节拍，报告 p50/p90 与超帧比例。已有 953 笔 Release 冷翻页 p50 为 worker 22.1、足迹 38.0、GPU 命令提交 239.2 ms，旧 Debug 小页为 121–184 ms。这两组是冷页数据，无法定位 4K 平移瓶颈。ULW、Win7Dwm 验像素及终帧，另测原生 `Ready` 吸附和预绘命中。  
  `Draw3.DrawingController.cpp:25476,26618,28422` · `.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/s7b-load-benchmark-20261126.md:53` · `.trellis/tasks/archive/2026-11/11-24-whiteboard-uink-load-speed/research/load-timing-logs.md:60`

## 对 C2b 设计的影响与风险

**历史修改先于复用发布。** 运动中普通 Undo/Redo 应提交历史，立即从复用区剔除受影响的可见写域，并禁用过期概览。预算允许时当帧按新历史区间从透明重建，否则留空待补。`Replace` 用新旧覆盖并集，跨 Clear Undo 要退休整个旧区间，Redo Clear 仍停止。C2b 期间热前像继续按屏幕视口校验。条带双轴交角只写一次，精绘与概览按就绪遮罩交接，已擦透明像素也须完全替换占位。`TranslateViewport` 可共用像素更新入口，保留其停止、门控和 revision 语义。它目前在刷新阶段之后设 pending，迁移时需防止新视口签名与旧 L2 在同一帧发布。  
`Draw3.InkHistoryGpu.cpp:119,1291,1431` · `Draw3.DrawingController.cpp:24237,25044,25321,26082,26442,28158` · `.trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index/design.md:99,108,134` · `.trellis/tasks/11-28-draw3-c2b-pan-incremental-display/prd.md:13`

**R3.8｜测试改动。** `RunWhiteboardPatternValidation` 的平移像素分支断言快照填透明洞，应改成按就绪范围显示概览。`RunCanvasNavigationTests` 锁定模糊阈值、预算和旧全局清晰语义，属于 `inkStrokeModelerTest` 参考实现。产品整屏清除、强制全呈现是主循环行为，应补条带写域与最终像素回归。`RunCanvasPanProductionProbe`、`RunCanvasPanFeelProductionProbe`、`RunDraw3ControlFenceProductionProbe`、`RunDraw3CanvasPanTests` 和 `CheckHiddenControllerMousePan` 保留输入、节拍及命令边界覆盖，并补小数 `Ready`、停止取整、移动中 Undo/Redo。  
`Draw3.RendererPattern.cpp:157,536,581` · `inkStrokeModelerTestTests/canvas_navigation_tests.cpp:20,369` · `Draw3.DrawingController.cpp:11709,12045,12436,13017,13146,26097,26138` · `InkeysHeadlessTests/draw3_canvas_pan_tests.cpp:3131` · `Draw3.HiddenWindowTest.cpp:481,528`

### C2b 方案建议（按优先级）

1. **(a) 先验证双纹理整数搬移。** 最接近现有屏幕对齐 L2。小位移的重叠复制仍接近 31.6 MiB 有效载荷，第二面同量级，可评估以原快照的资源额度抵消。普通 `CopySubresourceRegion` 要求不同子资源，即使同面区域互不重叠也如此。`CopySubresourceRegion1` 的同面复制依赖 `CopyWithOverlap`。保留世界整数栅格，余数只在最终合成做一次双线性采样，避免逐帧累计模糊。  
   `Draw3.Renderer.cpp:142,858` · `Draw3.RendererSnapshot.cpp:85,172` · [D3D11 复制契约](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-copysubresourceregion) · [D3D11.1 重叠能力](https://learn.microsoft.com/en-us/windows/win32/api/d3d11_1/nf-d3d11_1-id3d11devicecontext1-copysubresourceregion1)
2. **(c) 单独验证 DComp `Present1` scroll。** 两份 API 文档合读，composition 链要求 `FLIP_SEQUENTIAL`，符合 scroll 的 flip 契约。当前 Draw3 未提交 scroll 参数，实机正确性与收益待证。它滚动最终合成像素，L2 仍须独立维护。L0/L1、光标及激光有屏幕坐标语义，需修补被卷走的旧范围与当前范围，并计入淡入和历史变化。分数余量变化时，整数 scroll 无法表达重叠区变化。Win7Dwm 与 ULW 继续按实际变化提交。  
   `Draw3.TransparentPresentation.cpp:1989,2067,2241` · `Draw3.DrawingController.cpp:18564,28030,28247` · [Composition 交换链契约](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforcomposition) · [DXGI 滚动矩形契约](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-1-2-presentation-improvements)
3. **(d) 用实测决定是否加边距。** 整数对齐的大 L2 可在边距内移动采样窗、预画意图条带，节省搬移。代价是驻留面积、重定位和反向预绘浪费，最终仍需合成。先对照已有根缓存预取的命中收益。  
   `Draw3.Renderer.cpp:858` · `Draw3.DrawingController.cpp:26119,26182`
4. **(b) 搬移被证实是瓶颈时再评估环形 L2。** 整数世界坐标取模可省重叠复制，分数余量仍只在呈现采样。改动面最大，涉及跨缝采样、缓存 quad/直接回放/清块、屏幕脏区、抬笔落定、热前像、快照与 Resize。跨缝的坐标转换和拆矩形都要像素对照。  
   `Assets/inkPixelShader.hlsl:502` · `Draw3.InkHistoryGpu.cpp:671,713,769,1199,1291` · `Draw3.DrawingController.cpp:18564,27744` · `Draw3.RendererSnapshot.cpp:172` · `Draw3.Renderer.cpp:1006`

**用户决定**是热命中和缺缓存各自的帧耗时目标、高速时可接受的占位面积与持续时间，以及停止后何时开始缓存补建。若实测必须以整数显示换取 scroll 收益，再请用户选平滑跟手或整数像素运动。**技术决定**是纹理布局、scroll 适用条件、预取距离与显存上限，以及如何按预算实现上述体验。兼容性维持 Win7 SP1 + KB2670838、v143/C++20，绘制热路径保持无新增阻塞。  
`.trellis/tasks/11-28-draw3-c2b-pan-incremental-display/prd.md:15` · `.trellis/tasks/11-16-inkeys3-midterm-refactor/prd.md:51`