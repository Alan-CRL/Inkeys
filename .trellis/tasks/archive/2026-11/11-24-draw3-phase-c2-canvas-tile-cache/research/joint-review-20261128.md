# C2b/C2c/C2d 联合对抗审查（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读审查，代码基准 `e302280b`。对象：整数视口后的 C2b、C2c、C2d 缩放就绪约束，并核对与 C2a 的一致性。10 条全部采纳：C2a 见 `design.md` §2.2/§5/§8/§12，C2b 见 §2.1/§2.2/§3.1/§11，C2c 见 §2–§4/§7，父任务验收第 9 条改为缩放就绪审查。

## 事实

- 直接读取 Git 引用确认 `refactoring/draw` 指向 `e302280b`。本次只读核对，未运行构建、自检或 GUI。锚点以当前工作树为准。`.git/HEAD:1` · `.git/refs/heads/refactoring/draw:1`
- 热前像仍是 **128px 屏幕块、64 MiB / 20 条**，匹配视口与窗口尺寸，平移即清空。合成缓存已是 **256px 画布瓦片、32 项一叶、192 MiB / 512 槽**，纯平移可复用。当前平移整清 L2，按 0–4 ms 预算恢复，未齐时用快照和运动模糊垫底。焦点编辑走 L1，旧图形编辑及 `Replace` 撤回、重做仍会清缓存。`Draw3.InkHistory.cppm:19,27,31,37` · `Draw3.InkHistoryGpu.cpp:230,1291` · `Draw3.DrawingController.cpp:22211,23673,25324,26097,28179` · `Draw3.CanvasNavigation.cpp:1539` · `Draw3.ShapeRuntimeActions.inl:163`
- C1.5 小页 Debug 的冷重建提交为 121–184 ms。C1.4 后 953 笔、2880×1920 Release 的 p50 为后台 22.1、足迹 38.0、GPU 命令提交 239.2、合计 306.8 ms。Freeze 的 22–35 新像素帧/s、落后 3–4 个样本来自屏外 WARP 记录。`load-timing-logs.md:47,60` · `s7b-load-benchmark-20261126.md:53,59,65` · `.trellis/spec/native-desktop/whiteboard.md:308`

## 推断

- 整数化后，每轴**绝对位置**的舍入误差至多 0.5 px，但相邻帧误差相减可接近 1 px。现有探针用应用后的**逐帧二维位移**检查 `<0.5 px`，把同一门槛直接留给整数输出会误判。`Draw3.DrawingController.cpp:11552,11567,12442,12622` · `C2a implement.md:40,46`
- 当前 GPU 恢复同步取槽、提交、解 pin，维护队列保存节点和瓦片键。只在绘制线程安全点整理可避免 CPU 侧悬空引用，也能依靠同一 immediate context 的命令顺序复用槽位。若未来队列保留物理槽或视图，这一结论就失效。`Draw3.InkHistoryGpu.cpp:949,1015,1479,1551` · `Draw3.DrawingController.cpp:26502`

## 待实测

- **C2b S4** 的离屏像素对照只能验证合成。另用真实 `CreateSwapChainForComposition` 链对照最终合成像素，覆盖 `Present1(0,0)` 排队丢帧、waitable 超时和熔断、输出交接、失败恢复。PresentMon 用于测模式和节拍，像素对照用于证明滚动正确。`C2b implement.md:32,37` · `Draw3.HiddenWindowTest.cpp:5674,5692` · `Draw3.TransparentPresentation.cpp:2267,2694,2812`。[Microsoft Present1](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgiswapchain1-present1)
- 在指定 Release 重页上分开测 CPU 提交、GPU 搬移或补画、真实显示间隔。停稳同时记录最后一次整数位移和 `Active()` 结束，再记录精绘及淡入完成。C2c 的释放门禁使用确有可释放整页的夹具，帧时门禁写明测试后端和负载。`C2b prd.md:20,26` · `C2b design.md:98,102` · `C2c implement.md:24,28` · `Draw3.DrawingController.cpp:22081,26001`

## 对 C2 设计的影响与风险

1. **阻断｜C2a/C2b：明确取整边界和反馈合同。** §2.2 / §2.1 改为：“`ApplyToCanvas` 按画布身份累计精确位置并先限位，提交 `SetViewport` 时才取整。`ConfirmAppliedMotion` 使用限位后、取整前实际接受的增量，整数未变也确认。仅精确越界清相应轴。Stop 冻结两份位置，外部换页、载入或视口命令才重新同步。首次整数位移前按旧投影完成必要失焦。”同步更新释放规范与探针，精确链验证估速、反向和跟手，整数链验证累计位置量化与 Stop 零尾移。直接从整数 `Viewport()` 重算会丢小步，也会改变 Touch 距离预算。`Draw3.DrawingController.cpp:4282,4299,22185` · `Draw3.CanvasNavigation.cpp:303,400,1158` · `.trellis/spec/native-desktop/canvas-pan-release-quality.md:34`

2. **阻断｜C2b：滚动以实际提交帧为基准。** §3.1 写成：“以同一交换链、输出和画布身份的最后一次实际成功提交计算 `o = oldViewport − newViewport`，`pScrollRect = B ∩ (B + o)` 是目标区，源区为 `pScrollRect − o`。零位移走普通脏区，无交集走全帧。空脏区早退、ULW 回执及 waitable 令牌均不推进基准。场景、链、输出或坐标变换换代及提交失败后，先完整重合成。滚动参数被拒且设备可用时，关闭滚动并走整帧重试。”坐标用交换链像素。当前 DComp 根视觉直接绑定链，源码没有给该视觉设变换。`Draw3.TransparentPresentation.cpp:1458,1989,2062,2241,2267,2643,2693`。[DXGI_PRESENT_PARAMETERS](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/ns-dxgi1_2-dxgi_present_parameters) · [CreateSwapChainForComposition](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforcomposition)

3. **阻断｜C2b：最终写域须覆盖所有 pass。** §3.1 增补：“用最后成功提交的叠加范围加滚动偏移，与本帧范围一起算脏区。激光粒子、光波、尖点、光标、调试标记须裁剪到最终矩形，或把整个写域并入后重合成底图。C1 裁剪、折叠和叠加扩区在合成前完成，合成与 Present 共用结果。概览失效、换版、淡入结束及就绪域缩减都补齐对应损伤。”现有 L2/L1/L0 和 under pass 已按矩形，部分顶层 pass 直接绑定 backbuffer。设置页性能面板独立，Freeze 也独立。ULW 运动帧明确走 `presentFull`，保留最后一帧收尾。`Draw3.DrawingController.cpp:18563,28028,28057,28205,28257` · `Draw3.RendererLaser.cpp:581,622,644` · `Draw3.RendererDebugOverlay.cpp:264` · `Inkeys/Inkeys/UI/Setting/Setting.cpp:4849` · `Draw3.TransparentPresentation.cpp:2664` · `.trellis/spec/native-desktop/draw3-integration.md:515`

4. **阻断｜C2b：S2 单独启用会暴露备用 L2 的旧像素。** §2.2 / S2 改为：“交换前解绑，成对交换 `layerL2Texture` 与 `layerL2RTV`，同时提交视口和有效域。任何消费者只能读取有效像素。S2 若单启，须先清除备用面的无效域并验证旧快照路径，否则与 S3 同时启用。不同淡入起点的区域合并时明确失效并补脏。”现有 L2 无常驻 SRV。历史、调试合成、可信快照、Clear 快照和取样都读取当前 L2，ULW staging 读取最终 `backBufferTexture`。计显存峰值时包括 S2/S3 过渡期并存资源。`Draw3.Renderer.cppm:257,264,642,653` · `Draw3.Renderer.cpp:868,977` · `Draw3.RendererSnapshot.cpp:172,199` · `Draw3.RendererLaser.cpp:86,146` · `Draw3.InkHistoryGpu.cpp:1261,1325` · `Draw3.TransparentPresentation.cpp:2670` · `C2b implement.md:24`

5. **阻断｜C2c：混合恢复须证明覆盖并延迟消费。** §2–3 改为：“按采集有效域、当前视口与目标写域的交集拷贝，源偏移相对槽内采集矩形原点。只有热覆盖与仍有效的旧像素共同覆盖所申报的 `Ready` 区域时才能提交，否则按候选历史重画该写域。复用 C2b 事务，提交前保留票据，失败回滚所有已写域，回滚失败则置 `Missing`。Redo 在候选写入前采隐藏态，成功提交后计 `hot_rearmed`。焦点未落定保留 L1 分流，`Replace` 走区间路径。统计仅计已提交的实际拷回、混合、冷、屏外。”当前拷贝以槽 `(0,0)` 为原点，`RestorePreimage` 当场消费，冷撤回已有像素回滚。`Draw3.InkHistoryGpu.cpp:1257,1307,1334` · `Draw3.DrawingController.cpp:23788,23878,24054,24121` · `Draw3.ShapeRuntimeActions.inl:237` · `C2a design.md:139`

6. **重要｜C2c：部分淘汰要同步前像账本。** §4.3 增补：“批量删 `HotTile` 时同步扣减 `UndoCachePlanner` 的条目槽数和 `usedSlotCount_`。空条目可占 FIFO 条数，但不计有效热深度。`混合` 至少发生一次热拷回，另有可见域冷重画或受影响域在屏外。”否则物理槽已经归还，逻辑预算仍能提前逐出有用票据。`Draw3.InkHistoryGpu.cpp:354,1341` · `Draw3.InkHistory.cpp:1364,1403,1412` · `C2c prd.md:12,18`

7. **重要｜C2c：整理合同须覆盖借用、页号和设备恢复。** §4.3–4.4 增补：“绘制线程在无在途借用的安全点迁移，未提交票据和 pin 槽跳过。队列仅存带代次的逻辑键。解绑相关视图，同一 context 提交 Add/Retain 两份拷贝后更新物理槽引用，清除退役页的空闲槽，页号稳定。目标页沿用各自单 slice SRV/RTV，独立 scratch 不入池。设备丢失整体废弃，期间不等待 GPU。仅对存在可迁移页和足够目标空槽的夹具要求字节下降。”`Draw3.InkHistoryGpu.cpp:213,247,275,561,624,949,1479` · `Draw3.DrawingController.cpp:25839,26502` · `C2c implement.md:25,27`。[CopySubresourceRegion](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-copysubresourceregion)

8. **重要｜C2b/C2c/C2a：统一驻留和翻页优先级。** C2c §4.2 增补：“可见恢复优先，运动中的必需前缘预绘受统一槽位预算约束，空间不足就跳过。根及递归子节点都计入额度。静止先取消旧预绘再整理。明确 PPT 同 lane 回页的合成缓存保留条件，并确认热前像是否包括在翻页清空规则内。”C2a 明写保留两类，C2c 明写翻页仍清热前像。现有 LRU 仅看 pin 和最后使用时间，建根会递归申请槽。`C2a design.md:145` · `C2c prd.md:14` · `C2c design.md:46,53` · `Draw3.InkHistory.cpp:1574` · `Draw3.InkHistoryGpu.cpp:960,977` · `Draw3.DrawingController.cpp:24903,23086`

9. **重要｜C2a/C2c/C2d：区分世界索引和栅格瓦片。** 将 C2a §5“同网格、直接复用足迹”和 C2c §2“世界 128 瓦片”改为：“世界索引独立于倍率。就绪、热前像、驻留和预绘使用 `rasterKey` 下的设备栅格，1x 可共用数值；精绘写域经完整 `InkViewport` 映射，驻留查询反投影。`MapTileToScreen` 等现有入口要扩签。”缩放帧整呈现的约束与滚动设计一致。父 PRD 的“缩放能力用例”应同步改为“缩放就绪审查”。`Draw3.CanvasNavigation.cpp:55` · `Draw3.InkHistoryGpu.cpp:119` · `C2a design.md:116,172` · `C2c design.md:16,70` · `C2d prd.md:16,22` · `11-24-draw3-phase-c2-canvas-tile-cache/prd.md:84,98`

10. **重要｜C2a/C2b：把同批命令安全点提前到 S5。** C2a S5 增补：“`TranslateViewport` 应用后，消费下一条命令前同步清 L2、重置就绪域和恢复计划。”C2b S7 再把该安全点的整清替换成搬移。否则同批 Undo 或 Clear 可按新视口读取旧 L2，早于 C2b S7 就会影响 `EnsureReady`。现有两处消费都须覆盖。S2→C2a S5/S6、S6→C2a S8、C2c→C2b 的依赖顺序正确。`Draw3.DrawingController.cpp:25317,26086,26442,27923` · `C2a implement.md:38,47,55` · `C2b implement.md:3,42` · `C2c implement.md:3`

**checked and fine**

- Freeze 可以直接消费提交后的整数 `x/y`，`moving` 继续取 `canvasPan.Active()`，停稳标志可在坐标未变时发布。命中、形状和落笔应继续使用已应用视口，激光余迹按屏幕叠加处理。白板会话视角侧表与既有持久化修订规则可以保留。`Draw3.DrawingController.cpp:4489,19048,21120,22079,22207,28219` · `Draw3.ShapeRuntimeActions.inl:17,171` · `Whiteboard.PatternFollow.h:142`
- Resize 已清热前像并推进 `rasterPipelineGeneration`。UInk 导入对非 1 倍已有回退。C2a 空间索引的页内身份、层序和可见性筛选满足第 7 步粗筛接口需求。Win7Dwm `SEQUENTIAL` 和 ULW 整帧分流成立。`Draw3.DrawingController.cpp:25938` · `inkStrokeModelerTest/draw3/uink_draw3_v11.cpp:577` · `C2a design.md:117` · `第7步 Inkeys3_墨迹圈选与擦除兼容编辑_需求及技术调查_20261124.md:177` · `Draw3.TransparentPresentation.cpp:2066,2650`。