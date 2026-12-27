# C2b S0 开工核对

## 结论

**有设计阻断项，建议先修订设计再启用 S2–S4。** C2a 已交付整数视口、`TranslateViewport` 同批安全点和冷翻页概览合成。C2b 需要先明确三份合同：L2 搬移后部分就绪像素的读写边界，Clear 冻结画面的 Ready-only 取样，以及 DComp 滚动基准的实际提交凭据。源码确认抬笔和焦点落定在补齐失败时仍可能混合进 L2，Clear 仍可整面取样，而现有 Present 布尔值与总提交计数都不足以单独推进滚动基准。按 `implement.md:21`，矛盾应先回写设计。本次直接读取当前树，核对了 `.git/HEAD:1` 与 `.git/refs/heads/refactoring/draw:1` 所指的 `120b754e`。未修改文件或运行构建、自检。下文 `Draw3.*` 文件及 `Assets/inkPixelShader.hlsl` 均位于 `Inkeys/Inkeys/Drawing/Draw3/`。

## 1. 可信快照

- **事实**：生产刷新有一个帧末入口和两个焦点调用点。帧末要求有脏区、无栅格失败、可见区全齐、无焦点，且页、历史 revision 或视口签名变化。焦点共用刷新函数，由 `materializeFocusLayer` 和 `abandonFocusLayer` 调用。生产读取是平移 fallback。白板纹理只在已合成基底下做 under，调试板也只用自己的 SRV。测试另有直接刷新、读回和 fallback 合成。〔`Draw3.DrawingController.cpp:29906,29916,29939,29955`；`Draw3.ShapeRuntimeActions.inl:194,274,291`；`Draw3.RendererDebugOverlay.cpp:232`；`Draw3.RendererPattern.cpp:458,544,552`〕
- **事实**：Clear 有独立的 `canvasClearSnapshot_`。当前在同批停止导航、完成前置焦点处理后，清页前读取当前 L2。GPU 捕获整面 BGRA，再用 `pixelRect` 生成粒子，并以同一快照绘制持续碎裂。CPU 路径整面 staging、Map，将全图传给种子生成器，连 `pixelRect` 也未传入。`l2MayBeOutOfSync` 只扩大取样范围。CPU 历史快照另由 `CaptureCanvasTail` 生成。重做 Clear 不启动碎裂。〔`Draw3.DrawingController.cpp:26335,26733,26752,26770,26783,26804,7193,7231,30000`；`Draw3.RendererLaser.cpp:84,123,150,216`〕
- **推断**：S3 可完整退休可信快照的**纹理、SRV、生产者和 under blend**，其同尺寸 BGRA8 像素预算可抵一张 L2B。概览仍用现有 `b3` 常量、sampler、`t14` 和 shape 20，须从旧 pipeline 生命周期中保留这些部件。Clear 要的是冻结视口下、清页前的**当前 L2 Ready 像素**。GPU 种子、CPU 种子和碎裂底图均须排除无效域。Clear 快照寿命跨帧，S2/S3 并存期和 Clear 活跃期须分别计峰值。〔`Draw3.Renderer.cpp:858,875`；`Draw3.RendererSnapshot.cpp:41,100,118,321,377`；`Draw3.DrawingController.cpp:20964,26808`〕

## 2. L2 持有者与读写边界

**事实**：生产长驻持有者是 `InkRenderer::layerL2Texture` / `layerL2RTV`。创建 L2 时虽含 `D3D11_BIND_SHADER_RESOURCE`，实际只建 RTV。历史缓存持有 renderer，操作时取当前成员。生产中另有 Resize 的局部 `oldL2Texture` 和 D3D11 context 上的 RTV 绑定。〔`Draw3.Renderer.cppm:276,283`；`Draw3.Renderer.cpp:321,858,868,900,977`；`Draw3.InkHistoryGpu.cpp:784,1655,1805`〕

| 消费者 | 事实与换对要求 |
|---|---|
| 历史清块、树算子、有序回放 | 用当前 RTV/纹理。算子读取目标底图，标准恢复可先清整块，失败可留下半成品。S2 要让清块、采样 UV 和写入共用裁剪域。〔`Draw3.InkHistoryGpu.cpp:757,800,857,1983,2050`；`Draw3.DrawingController.cpp:2114`〕 |
| 普通、调试、fallback 合成 | 普通合成先复制全部 dirty L2，再叠概览、湿墨、调试板和纹理。fallback 也先复制 L2。两处复制均无 Ready 域裁剪，概览可用时才在后续 pass 将 Missing 底色乘零。调试板本身只读自己的纹理。S2/S3 要让无效区在无概览时也呈透明。〔`Draw3.DrawingController.cpp:19923,29939,29965`；`Draw3.RendererSnapshot.cpp:219,321,360,379`；`Draw3.RendererDebugOverlay.cpp:232,353`〕 |
| 可信快照、Clear GPU/CPU | 可信快照依赖整视口清晰，Clear 两路均整面读取。切换后取当前纹理，Clear 限制到冻结时的有效域。〔`Draw3.DrawingController.cpp:29917,26783`；`Draw3.ShapeRuntimeActions.inl:194`；`Draw3.RendererSnapshot.cpp:167`；`Draw3.RendererLaser.cpp:84,123`〕 |
| 热前像、Redo、抬笔、焦点 | 前像按实际裁过的 128px 屏幕块复制，写前补齐会枚举其覆盖的 256px 瓦片。Redo 补齐失败即退出。抬笔的 `preimageReady` 和焦点的 `baseReady` 只控制前像采集，后续仍可读目标并混合。S2 须明确失败时的落定/恢复边界，并保留视口变化时的屏幕前像失效。〔`Draw3.DrawingController.cpp:2145,23658,25703,25740,29430,29497`；`Draw3.ShapeRuntimeActions.inl:243,257`；`Draw3.StrokeGeometry.cpp:1287`；`Draw3.InkHistoryGpu.cpp:1805,1871`〕 |
| Resize、设备恢复、ULW | Resize 暂持旧面并无掩码地复制左上交集，`Run` 随后整清并从文档重放。设备恢复重建缓存、递增栅格代次、清面并请求重建。ULW 读取最终 `backBufferTexture`。双面随尺寸和设备一起换代，旧面交集及外部全帧合成也须服从有效域。〔`Draw3.Renderer.cpp:968,1000`；`Draw3.DrawingController.cpp:20141,20161,27530,27554,27626,27651`；`Draw3.TransparentPresentation.cpp:2643,2670`〕 |

**推断**：交换前解绑，在绘制线程把 texture、RTV、栅格视口、有效域一起提交。当前按调用取成员的消费者会自然跟随新面，Resize 的局部旧引用仍只服务复制。离屏测试里也有临时裸 RTV 和直接纹理读回，换对用例应覆盖它们所验证的合同。〔`Draw3.InkHistoryGpu.cpp:818,1858`；`Draw3.HiddenWindowTest.cpp:4679,4695`；`Draw3.Renderer.cpp:2661,2684`〕

## 3. 顶层 pass 与最终脏区

- **事实**：直接绑 backbuffer 的顶层 pass 包括激光粒子两遍、点击光波、尖端 `DrawLaserDots`、瞬态光标、调试形状和标签。碎裂按 `frameBounds` 裁，已烘激光按 `frameRects` 逐区解析，活跃激光主体仍吃 `frameBounds`。白板纹理有 scissor，调试板和概览按输入矩形裁切。〔`Draw3.RendererLaser.cpp:559,600,641`；`Draw3.RendererPrimitives.cpp:374,511`；`Draw3.RendererDebugOverlay.cpp:232,246,260`；`Draw3.DrawingController.cpp:29996,30013,30027,30034`；`Draw3.RendererPattern.cpp:98`；`Draw3.RendererSnapshot.cpp:360`〕
- **事实**：C1 已在合成前收粒子、光波、尖端、光标和标记范围，再 `ClipTo`、`Normalize`、按条件折叠，迭代扩展相交叠加物，最后处理整帧及超限兜底。普通合成与 `PresentFrame` 已共用 `frameRects` 输入。合成、呈现器仍各自裁剪，fallback 和部分 pass 用外接矩形，`Present1` 整帧参数为空，ULW 另行规整。〔`Draw3.DrawingController.cpp:29689,29758,29785,29800,29818,29835,29858,29947,29989,30074,19900`；`Draw3.TransparentPresentation.cpp:2244,2629,2653,2684`〕
- **推断**：S4 可以在现有 C1 收口处生成唯一最终写域。仍须保证每个顶层 pass 要么受该域裁剪，要么先把完整写域并入并重合成底图。屏幕叠加物还须补上按滚动偏移搬过来的上一提交范围。〔同上；`Draw3.DrawingController.cpp:30206`；`design.md:54,60`〕

## 4. 平移、合成与提交入口

- **事实**：帧初先排输入、推进导航，整数视口变化时置 pending 并丢弃热前像。`beginViewportRefresh` 全清 L2、结束概览、重排计划、强制全帧。`planVisibleRecovery` 按内容和速度加可见、前缘、预测、后缘，同级按中心距离排序。可见块写 L2，屏外块 prime root；渐进冷翻页删去屏外计划，同步建概览并限时补首批。〔`Draw3.DrawingController.cpp:23542,23645,25358,27759,27773,27787,24534,24577,24613,24630,27863,27887`；`Draw3.CanvasNavigation.cpp:1620,1657`〕
- **事实**：平移 fallback 用 `CanvasPanFallbackBlurDip`，300 DIP/s 起、至 12 DIP 上限，shape 20 沿速度方向 9 tap，以 `1 − L2 alpha` 垫底。冷翻页概览在 L2 之后、L1/L0 之前做两遍预乘混合。〔`Draw3.CanvasNavigation.cpp:102`；`Assets/inkPixelShader.hlsl:515`；`Draw3.RendererSnapshot.cpp:100,227,379`；`Draw3.DrawingController.cpp:19925,29939,29963`〕
- **事实**：DComp 根视觉绑定 composition 链，`FLIP_SEQUENTIAL` 双缓冲；Win7Dwm 用 HWND `SEQUENTIAL` 单缓冲。两者共用 `PresentSwapChain`，当前 `DXGI_PRESENT_PARAMETERS` 只填 dirty，未设置 scroll。ULW/Selection ULW 走最终纹理读回。实际调用及 HRESULT 在 `Present1` 返回点，原始结果存入 `lastSwapChainPresent`；链从 `SwapChain()` 取得，输出身份是 target/revision，另有 content revision、`rasterPipelineGeneration` 和显示 generation/revision。`CommittedPresentCount` 混计 GPU 和两个 ULW 输出，`LastPresentObservation` 也在未成功时更新。〔`Draw3.TransparentPresentation.cpp:1464,1983,2066,2241,2267,2643,2693,2747,2920,3050`；`Draw3.DrawingController.cpp:19979,24157,24328`〕
- **推断**：S4 将 viewport、画布身份、链/表面代次、输出版本和叠加范围绑定到同一次实际 DComp 提交。空 dirty 早退、waitable 和 ULW 回执都不能推进它；需明确 `DXGI_STATUS_OCCLUDED` 与交接 `DwmFlush` 失败的处理。Resize 即使链指针相同也须失效。〔`Draw3.TransparentPresentation.cpp:2247,2268,2693,2700,2920`；`Draw3.Renderer.cpp:988`〕

## 5. 运动帧的坐标空间

**事实**：L0/L1 是视口尺寸的屏幕像素算子；活跃笔画持有接触时的 viewport，焦点图形以画布坐标投影进 L1。合法落笔抢停；平移前结束焦点，普通手势刷新不搬 L0/L1 或激光，命令刷新可清它们和激光轨迹。激光主体、粒子、波、尖端、光标及调试标记均以现有屏幕范围合成。白板纹理相位依视口，Freeze 归属路径单独发布视口。〔`Draw3.Renderer.cpp:876`；`Draw3.DrawingController.cpp:22082,22568,23516,23639,25369,29202,29709,30004`；`Draw3.ShapeRuntimeActions.inl:157,175`；`Draw3.DrawingController.cpp:19939`〕

**推断**：S4 需要将实际在同帧出现的湿墨和其他屏幕叠加物纳入新旧范围规则。Draw3 白板纹理后备路径还要验证视口相位变化时的滚动等价。〔`Draw3.DrawingController.cpp:19953,29789,30206`；`design.md:60`〕

## 6. `stopCanvasNavigation("canvas-command")` 与 Clear 分流

**事实**：构造 Back/Forward 在 `26320/26327` 直接处理并 `continue`。随后判 `undoLaser`，执行适用的焦点处理，通过快捷键、场景和加载门；`26733` 统一停导航，`26734` 才判 `redoClear`。之后依次是 Clear/Redo Clear 事务、Undo 的激光分支、普通 Undo 及跨 Clear 恢复/读取、普通 Redo、`TranslateViewport`、页命令。两批都在 `active.empty()` 时调用同一个消费者。〔`Draw3.DrawingController.cpp:26320,26334,26368,26691,26709,26733,26746,26847,26889,26897,26913,26925,26974,26994,27029,28152,29679`〕

**推断**：§7 将停止移到实际 Clear/Redo Clear、跨 Clear 热恢复/冷读、换页和外部平移分支。普通历史、激光撤回和无操作分支继续运动。冷 Undo 已有候选像素先行、成功后 visibility 提交和失败回滚；运动 Redo 还需要替换当前的补底、采前像、叠画路径。图形 `Replace` 可从现有区间重放接入。〔`Draw3.DrawingController.cpp:25518,25539,25571,25698,25740`；`Draw3.ShapeRuntimeActions.inl:117,128,136`〕

## 7. `TranslateViewport`

**事实**：C2a **已实现同批安全点**。焦点结束在门控前；通过快捷键、场景、加载门后，现状先统一停导航，再判工作区、canvas 和有效位移。取整位移和结果，`SetViewport` 成功后 `ForgetExactViewport`，先推进 mutation/revision、丢弃热前像，再置 `viewportRefreshClearsTransient` 并**同步**调用 `beginViewportRefresh`。它全清 L2、清瞬态、重置计划与就绪，消费两个 refresh 标志，保留按计划计算的 `viewportRecoveryPending`。零整数位移不推进 revision；桌面增 journal，PPT 在 `MustPersist()`、有历史项或有图形编辑时增页 revision。白板手势仅记会话视角。〔`Draw3.DrawingController.cpp:26335,26368,26691,26716,26733,26994,27006,25358,24570,20411,23652`〕

**推断**：S7 复用此安全点并替换内部像素更新。§8 应按实际代码写清 revision 在当前同步重建**之前**推进，后续命令只能在重建入口返回后读取。〔`Draw3.DrawingController.cpp:27014,27017,27023,26259`〕

## 8. 系统惯性

**事实**：DirectManipulation 从 `GetContentTransform()[4/5]` 取累计平移，发布时打 QPC；Inertia、Ready 边沿先收尾变换。WindowRegistration 在 `OnOutput` 取 QPC，累加 `delta.translationX/Y`，由系统 inertia 回调继续，终态可和最后一条位移共用 QPC。桥样本含 `epoch/sequence/qpc/admissionRevision`，同 phase 合并保留最新，`epoch` 是取消代，样本无单独 gesture ID。消费者按代次、序号、准入和阶段接纳，累计差直接进像素位移，同时 `StopFling()` 清自有速度。`VelocityPixels()` 只读 `dynamics_.ContentVelocity()`，所以系统惯性给预测带零速。〔`Draw3.WindowControl.cpp:538,611,630,658,736,789,814,846`；`Draw3.TouchpadInput.h:81,109,121,131`；`Draw3.TouchpadNavigation.h:15,67,92,117,196`；`Draw3.DrawingController.cpp:4134,4478,4504,24550`；`Draw3.CanvasNavigation.cpp:1516,1562`〕

**推断**：S5 用同一 Running 手势、同准入代的已接纳样本差分，严格要求正 QPC 差，按轴换算速度，终态仍结算位移。预测预算可复用现有 150 ms、1.5 倍对角线和 prime 入口；要另约束递归构建。〔`Draw3.CanvasNavigation.cppm:14`；`Draw3.CanvasNavigation.cpp:1562`；`Draw3.InkHistoryGpu.cpp:1145,1182,2113`〕

## 9. 测试迁移

| 入口 | 需改写的断言与保留的门禁 |
|---|---|
| `RunWhiteboardPatternValidation` | 改写 `snapshot refresh`、`trusted L2 snapshot contains no pattern pixels`，以及 pan 分支有/无纹理合成、纯纹理参考、`snapshot fills the transparent gaps`、`pattern sits under both ...`。新用例验证概览/有效 L2 的 under 顺序、Ready 擦空、无可用概览时 Missing 透明；保留 L2 无纹理及 renderer 层相位对照。〔`Draw3.RendererPattern.cpp:456,458,525,536,561,568,581`；`Inkeys/IdtMain.cpp:2003`〕 |
| `canvas_navigation_tests.cpp` | 替换 300 DIP/s 零模糊与极高速饱和两条；旧快照相交的存在、left/right/bottom、无交集五条改测搬移源/目标与条带。〔`inkStrokeModelerTestTests/canvas_navigation_tests.cpp:369,419`〕 |
| `--canvas-pan-only` / `RunDraw3CanvasPanTests` | 入口在 headless。`fallback blur` 旧文案改为预测速度语义，保留重复样本后零速与独立释放估速断言。〔`InkeysHeadlessTests/animation_tests.cpp:1781,1839`；`InkeysHeadlessTests/draw3_canvas_pan_tests.cpp:1504,3131`〕 |
| Feel、Control Fence、隐藏窗口 | 三组现有断言可保留。Feel 测精确链、整数链和 Stop 零尾移；Fence 测准入和回收；`CheckHiddenControllerMousePan` 测右键隔离、左键真实移动、终态和退出后冻结。按 S2/S7 门禁增加离屏像素差分与同批 `TranslateViewport` + Undo/Clear。〔`Inkeys/IdtMain.cpp:2280,2283,2316`；`Draw3.DrawingController.cpp:11773,11780,11911,13519`；`Draw3.HiddenWindowTest.cpp:481,521,536,548,2109`；`implement.md:30,46`〕 |

## 10. `TileReadiness` 与 L2 shift

**事实**：现状只有排序去重的 `missing` 向量和表级 `generation`。未登记的可见瓦片隐式全 Ready，依赖刷新时整面透明。`Reset` / `MarkAllReady` 加代，`MarkReady` 删条目。当前逐块恢复同步执行，`EnsureTilesReady` 和预算结算直接标记；淡入时间存于 `PageOverviewDisplay.fading`，仅在首呈后的预算恢复中登记。`markTilesReady` 整块删缺失，`refreshVisibleClearFromReadiness` 只测向量为空。〔`Draw3.DrawingController.cpp:2062,2066,2116,21001,25319,25325,27878,27909`〕

**推断**：可以加有效矩形，但须保住三个不变量：隐式 Ready 必须有实际透明或已写像素，部分 Ready 仍留在缺失集合，整块标 Ready 只在当前裁剪域全部有效时发生。搬移按原有效域与新视口求交，继承可复用区域的淡入时刻；形状无法用单矩形表达时整块重画并补脏。纹理对、`rasterKey`、视口与代次一起提交，真正引入延迟任务时再用同一身份验收结果。坐标集中到收完整 `InkViewport` 的映射入口。〔`Draw3.DrawingController.cpp:2062,21041,24328,25325`；`Draw3.InkHistoryGpu.cpp:119`；`.trellis/tasks/11-28-draw3-c2d-scale-foundation/prd.md:16`〕

## 11. 矛盾、已完成项与现有复制

**事实**：生产导航、冷载入与 `TranslateViewport` 已取整；底层 `InkCanvas::SetViewport` 仍走通用校验，测试可写小数。冷翻页概览、静止缺块至少一块、屏外 prime、冷 Undo 候选回放及图形区间回放均已有入口。平移仍全清，现有 Resize 只有左上交集复制，`Run` 随即重建。`CopySubresourceRegion` 已用于 L2→backbuffer/Resize 同坐标矩形、暂存透明→L2、L2→热前像及热前像→L2。当前平移路径没有 overlap 搬移加条带重画。〔`Draw3.DrawingController.cpp:1991,2004,4436,9473,25358,25539,27006,27651,27794,27887`；`Draw3.InkDocument.cpp:17,169`；`Draw3.ShapeRuntimeActions.inl:117`；`Draw3.Renderer.cpp:151,1006`；`Draw3.InkHistoryGpu.cpp:826,1805,1871`〕

**推断**：S2 应直接复用现有裁剪回放与空块语义，补上“以局部写域恢复”的入口。现有 `RestoreComposition` 缓存 miss 会 `GetOrBuildNode`，与“运动缺缓存则有序直画、静止再建缓存”仍有差别。〔`Draw3.InkHistoryGpu.cpp:1983,1991,2032`；`design.md:35,81,88`〕

## 对 design.md 的修订建议

| 原文位置 | 建议改法与理由 |
|---|---|
| §1、§2.1、§8 `design.md:7,17,106` | 将亚像素基线、同批旧 L2 问题改为 C2a 已解决。注明焦点当前在非零精确增量、`ApplyToCanvas` 前处理，可能早于首次整数位移。〔`Draw3.DrawingController.cpp:23633,23639,23645,27023`〕 |
| §2.2–2.4、§4 `design.md:24,31,35,72` | 按稀疏缺失表描述部分域，明确抬笔/焦点补齐失败、Clear 三个取样消费者、无概览时 Missing 清零和 S2 单独启用的前置。保留概览共用管线部件，单列独立 Clear 快照峰值。〔`Draw3.DrawingController.cpp:2066,7231,29433,29503`；`Draw3.ShapeRuntimeActions.inl:245,257`；`Draw3.RendererSnapshot.cpp:321,379`〕 |
| §3.1 `design.md:46,56` | 写明复用 C1 的合成前收口，新增按实际 DComp 提交的滚动基准，并明确 `OCCLUDED`、交接失败、表面换代、叠加物旧位置及 Win7Dwm/ULW 全帧回退。〔`Draw3.DrawingController.cpp:29785,29858,30206`；`Draw3.TransparentPresentation.cpp:2241,2693,2920`〕 |
| §4–6 `design.md:74,80,86` | 将冷翻页 vs 平移的概览生命周期分开。当前内容戳变化只清淡入项，显示所持 SRV 仍可被 Missing 使用，且推进在第二批命令之前；S3 需在最终合成读取时核对新鲜度。S5 分清已有 prime、可见补齐保底和新增的受限预建。〔`Draw3.DrawingController.cpp:28189,28198,29679,29965,27887`；`Draw3.InkHistoryGpu.cpp:2189`〕 |
| §7、§8 `design.md:96,104` | 标清真实分流顺序、跨 Clear 各读取出口和两批消费点。S7 只替换已建立安全点内的像素更新，并验证同批后续读写。〔`Draw3.DrawingController.cpp:26320,26733,26897,26913,26925,27023,28156,29682`〕 |

## 实施入口速查表

| 步骤 | 主要函数与当前锚点 |
|---|---|
| S1 诊断 | `FrameCostProbe`、帧初恢复计时、`PresentFrame`、pan 日志。〔`Draw3.DrawingController.cpp:7616,27783,19969,30236`〕 |
| S2 双面与条带 | `CreateSizeDependentResources` / `Resize`、`beginViewportRefresh`、`TileReadiness`、`EnsureTilesReady`、`MapTileToScreen` / `RestoreComposition`。〔`Draw3.Renderer.cpp:858,968`；`Draw3.DrawingController.cpp:25358,2066,2116`；`Draw3.InkHistoryGpu.cpp:119,1983`〕 |
| S3 概览与快照 | `CompositeLayersToBackBuffer`、`PageOverviewDisplay`、`CompositeOverviewPlaceholder`、焦点快照刷新、`PrepareCanvasClearParticles` / `VisitCanvasPixels`。〔`Draw3.DrawingController.cpp:19900,21001,7183,29916`；`Draw3.RendererSnapshot.cpp:321`；`Draw3.ShapeRuntimeActions.inl:194`；`Draw3.RendererLaser.cpp:84,123`〕 |
| S4 滚动呈现 | C1 `frameRegion` 收口、顶层 pass、`PresentFrame`、`Present` / `PresentSwapChain`。〔`Draw3.DrawingController.cpp:29785,29858,29996,19969`；`Draw3.TransparentPresentation.cpp:2626,2241`〕 |
| S5 预绘与静止补建 | `ConsumeTouchpad`、`VelocityPixels`、`planVisibleRecovery`、预算恢复和维护队列。〔`Draw3.DrawingController.cpp:4478,4135,24534,27789,28241`；`Draw3.InkHistoryGpu.cpp:2113`〕 |
| S6 运动中历史 | `processCanvasCommands`、`undoCurrentPage`、`redoCurrentPage`、`Replace` 回放。〔`Draw3.DrawingController.cpp:25964,26733,26889,26978,25413,25698`；`Draw3.ShapeRuntimeActions.inl:117`〕 |
| S7 命令共用 | `TranslateViewport` → `beginViewportRefresh`，覆盖两批消费和 revision。〔`Draw3.DrawingController.cpp:26994,27023,25358,28156,29682,20411`〕 |