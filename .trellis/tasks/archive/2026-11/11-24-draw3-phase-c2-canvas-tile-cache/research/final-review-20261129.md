**C2 最终集成验收暂不通过。** 未发现阻断项。确认了三处重要问题：概览异常会污染后续精绘的混合状态，运动中可见缺块仍会同步建树，PPT 同 lane 回翻的常规恢复绕过了保留的合成节点。

审查基于 `refactoring/draw`、HEAD `fb672ca1`。整阶段 diff 的 366 个 hunk 与当前工作树对应行一致。全程只读，未构建、运行程序或执行测试。下文 `Draw3.*` 源码均位于 `Inkeys/Inkeys/Drawing/Draw3/`。

## 发现（按严重度排序）

1. **重要｜概览构建异常会把单目标混合状态留给后续精绘。** 冷翻页或空闲重建概览时，`DrawOverviewItem` 设置 `SetOperatorBlendOverride`，随后调用含向量分配的 `DrawStoredStroke`。若分配抛异常，外层捕获后继续恢复画布，`FinishHistoryOperation` 却未清除 override。紧接着的首帧补块、合成节点光栅化和书写仍可使用概览的双源混合，错误像素可能进入 L2 或被缓存为成功节点。建议用作用域守卫恢复 override，并用一次性异常注入覆盖“概览失败 → 首帧补块 → 下一笔落定”。`Draw3.InkHistoryGpu.cpp:1808`、`:2844`、`:847`、`:1012`；`Draw3.StrokeGeometry.cpp:1217`；`Draw3.RendererPrimitives.cpp:147`

2. **重要｜运动中可见缺块仍会同步建合成树。** 冷页开门后立即平移，或快速平移进入未预建区，`progressiveFlip` 退出，`panStripRestore` 只参与统计。瓦片未命中时依然递归调用 `GetOrBuildNode`，可占用全局槽并替换节点，每帧 4 节点和 1/4 配额只约束预测预建。与父任务和 C2b PRD 的“条带未命中就按序裁剪重画”有实质差异。C2c 检查点已记录满池下补 6 块耗时 20.8 ms；最终恢复保底改善了推进，建树分支仍在。建议运动恢复先查现有节点，缺失区间走独立暂存的有序回放，持久节点由受限预建和停稳补建生成。`Draw3.DrawingController.cpp:31173`、`:31235`；`Draw3.InkHistoryGpu.cpp:2405`、`:2477`、`:1399`；`.trellis/tasks/archive/2026-11/11-28-draw3-c2c-hot-preimage-world/research/checkpoint-s2-20261129.md:31`

3. **重要｜PPT 同 lane 回翻保留了节点，常规恢复却绕过它们。** A→B→A 且 A 的节点仍驻留时，纯换页传入 `keepCompositionCache`，热前像照常退役。首帧补块仍固定传 `preferOrderedReplay=true`，随后无书写的渐进补块也走同一分支，直接逐项重放。`keep_composition_cache` 只证明保留；这些节点仍占全局槽，回翻显示拿不到预期收益。建议渐进恢复先尝试可直接消费的驻留区间，冷区间走有序重放，并记录实际命中。`Draw3.DrawingController.cpp:29884`、`:27687`、`:27651`、`:31235`；`Draw3.InkHistoryGpu.cpp:2362`

4. **一般｜停稳补建会保护已失效的可见节点，并把建失败算作处理完毕。** 重页满池时，在运动中撤回、重做或编辑，使可见瓦片的节点换代。旧代在查找时已失配，后台替换仍按画布、栅格和位置保护它；静止淘汰也保留驻留区内的旧内容代次。`PrebuildCompositionTile` 返回失败后游标照常前进，之后可进入整理，甚至搬迁这些无效节点。下次小幅平移仍可能重复冷建。建议将同画布的失效内容代次列为优先替换项，补建结果区分命中、建成和容量不足。`Draw3.InkHistory.cpp:824`；`Draw3.InkHistoryGpu.cpp:1415`、`:1456`、`:2619`、`:2684`；`Draw3.DrawingController.cpp:3063`、`:28472`

5. **一般｜落笔或静止 Resize 后，驻留回收可能一直等到下一次平移。** 合法 Down 截停惯性后，`servicePostStopCache` 将书写视为取消条件。若此时还未排入淘汰任务，抬笔后没有恢复入口。静止 Resize 同样只换栅格代次并重建 L2，普通 Resize 不丢弃旧合成池，旧代淘汰器也没有被重新调度。桌面和 PPT 当前没有产品平移入口，连续 Resize 后旧槽可一直占用到被替换或切场景。建议将同视口书写处理为暂停，并在 Resize 后重排旧栅格回收。`Draw3.DrawingController.cpp:28435`、`:28484`、`:30966`、`:31118`、`:31708`；`Draw3.InkHistoryGpu.cpp:2618`

6. **一般｜Resize 后，旧淡入仍可压低已精绘墨迹的透明度。** 在约 100 ms 的渐进淡入期间 Resize，尺寸路径同步重建 L2 并把瓦片设为 Ready，但保留旧 `FadingTile`。内容戳不变时，最后合成继续用旧权重混合新 L2，直到淡入计时结束。建议 RasterKey 换代时退休淡入，或在合成前核对淡入建立时的键。`Draw3.DrawingController.cpp:30973`、`:27345`、`:31584`、`:3003`；`Draw3.RendererSnapshot.cpp:197`

7. **建议｜规格应按实际资源和诊断生命周期表述。** 概览 SRV 由缓存条目持有，结束淡入只清显示状态，离页概览按额度留存。`CanvasPan` 的 GPU 查询、手势统计和整理计时有门禁，配置与滚动禁用开关已有文档；翻页计时、格式化及同 lane 保留计数仍独立执行。建议把“关闭时零开销”限定为 `CanvasPan` 的附加探针，并将概览说明改为缓存持有、呈现临时借用。`.trellis/spec/native-desktop/memory-resource-lifecycle.md:97`、`:99`；`.trellis/spec/native-desktop/draw3-integration.md:813`、`:820`、`:852`；`Draw3.InkHistoryGpu.cpp:1707`、`:1740`；`Draw3.DrawingController.cpp:23285`、`:27797`、`:30369`、`:30731`；`Inkeys/IdtMain.cpp:3508`

## 待确认

- 补块与维护均在绘制线程执行。worker 物化 CPU 页面，绘制线程接管并重发 token；纹理迁移在顶层空闲点执行，下一批前重查输入。静态链路未见跨线程 GPU 操作。仍需在真实设备移除、窗口隐藏及恢复下核对首个可见帧和缓存退役。`Draw3.PagedInkStore.cpp:713`；`Draw3.DrawingController.cpp:3197`、`:15415`、`:28510`、`:30816`、`:31708`
- 滚动合成纳入热贴回、回滚、上一帧平移后的叠加物、缺块和淡入。需用真实交换链核对双缝热撤回与滚动参数拒绝后的整帧重提。`Draw3.DrawingController.cpp:2187`、`:2664`、`:2685`、`:33130`、`:33515`

## 父任务验收核对

| 验收项 | 判定与依据 |
|---|---|
| 1. 无运动模糊，热缓存帧耗时明显下降 | **需实机。** 当前占位路径为半透明概览与淡入。C2b 检查点 2 的绘制线程 CPU p99 从 9.77 降至 2.96 ms，最终 HEAD 仍需复测满池以及热撤回并发场景。`Draw3.DrawingController.cpp:2926`；C2b `research/checkpoint2-20261129.md:9` |
| 2. 平移后撤回、重做可用热前像并有计数 | **满足。** Undo 可热贴回，Redo 重新采集以供下一次 Undo；既有实测记录了运动中命中。`Draw3.DrawingController.cpp:2679`、`:2797`、`:2835`；C2c `research/checkpoint-s2-20261129.md:35` |
| 3. 缩放就绪审查通过 | **不满足。** 约束 1、3 有缺口，见下表。 |
| 4. 历史、图形、翻页、Win7 与 ULW 正确 | **需实机。** 静态确认各后端共用环形 L2 读取，Clear 与撤回 Clear 退役旧票据和显示状态。发现 1、3、6 仍影响验收。`Draw3.DrawingController.cpp:22620`、`:29150`、`:29201`；`Draw3.TransparentPresentation.cpp:2875` |

**跨阶段决定 1–5**

1. **满足。** 冷翻页与平移共用约 50% 概览和 100 ms 淡入；超大页先降采样，到最小比例仍超限时裁剪。`Draw3.DrawingController.cpp:2926`、`:3019`；`Draw3.InkHistoryGpu.cpp:1866`
2. **满足。** 概览已接入按比例光栅化，画布视口仍限制为 1。`Draw3.InkHistoryGpu.cpp:1802`；`Draw3.InkDocument.cpp:15`
3. **满足。** 白板、PPT、冷载入和文档恢复共用画布与视口恢复逻辑；设备重建走同一就绪表和分块恢复，先整清。PPT 暖回翻的缓存复用缺口见发现 3。`Draw3.DrawingController.cpp:27720`、`:29793`、`:29884`、`:30443`、`:30870`、`:31155`
4. **满足。** 普通 Undo/Redo 走运动事务，合法 Down、Clear、翻页和工作区切换有独立停止入口。`Draw3.DrawingController.cpp:25231`、`:28769`、`:28890`、`:29126`、`:29964`、`:30415`
5. **满足。** 生产视口提交时取整；滚动要求同栅格、同倍率且存在重叠，只开放给主画布 DComp。Win7Dwm 和 ULW 的运动帧走整帧路径。`Draw3.DrawingController.cpp:5494`、`:2169`、`:28590`；`Draw3.TransparentPresentation.cpp:2143`、`:2875`

## C2d 约束 1–9

| 约束 | 判定与依据 |
|---|---|
| 1. 完整视口集中换算 | **不满足。** `MapL2ViewportShift` 和热前像入口有比例防线；概览 UV、淡入反向换算和笔迹写域仍各自加减原点。`Draw3.DrawingController.cpp:2123`、`:2949`、`:2983`、`:28613` |
| 2. 世界索引和历史与比例无关 | **满足。** 查询按世界足迹取候选并按历史索引排序。`Draw3.InkHistory.cpp:1421` |
| 3. 新栅格结构按 `rasterKey` 隔离 | **不满足。** 就绪表、预测计划、驻留任务和热条目已绑定键；逐瓦片淡入只带内容戳，实际跨过 Resize 栅格换代，见发现 6。`Draw3.DrawingController.cpp:2381`、`:27501`、`:2299`、`:2933`；`Draw3.InkHistoryGpu.cpp:2093` |
| 4. 精绘入口带比例 | **满足。** `StoredStrokeRasterTarget::scale` 默认 1，光栅化实际使用此字段。`Draw3.InkPrediction.cppm:645`；`Draw3.StrokeGeometry.cpp:1149` |
| 5. 整数设备原点 | **满足。** 导航保留精确位置，提交、导入及会话视口恢复时取整。`Draw3.DrawingController.cpp:2007`、`:5494`、`:5738` |
| 6. 驻留与余量按设备像素 | **满足。** 四向余量独立，默认宽高各 1/4。`Draw3.InkHistory.cpp:1455`、`:1470` |
| 7. 纯平移才滚动 | **满足。** 倍率、栅格或输出身份变化走整帧。`Draw3.DrawingController.cpp:2165`、`:2123` |
| 8. 热前像按含比例的键隔离 | **满足。** 采集校验比例，查找比较完整键及 `afterState`。`Draw3.InkHistoryGpu.cpp:2039`、`:2152`；`Draw3.InkHistoryGpu.cppm:47` |
| 9. UInk 非 1 回退并告警 | **满足。** 解码读取 `scale`，导入保留默认视口并累计回退，读取日志发出 Warn。`inkStrokeModelerTest/draw3/uink_codec.cpp:1816`、`inkStrokeModelerTest/draw3/uink_draw3_v11.cpp:577`；`Draw3.DesktopInkSnapshots.cpp:195` |

## 最终集成实机验证清单

- **Win11 ARM64 DComp**：用同一重页、轨迹和刷新率复跑热拖、反向甩动、满池和停后立即落笔。冷翻页首帧后立即平移，跨双缝 Undo/Redo，再 Clear、撤回 Clear。对比滚动开启与 `INKEYS_DRAW3_DISABLE_SCROLL_PRESENT=1` 的画面、帧耗时和驻留页数。
- **PPT 与生命周期**：同 lane A→B→A 核对实际节点命中，再做同 GUID 重装、工作区切换。在淡入或整理中 Resize、最小化再恢复、触发设备重建，核对首个可见帧、旧前像退役及显存回收。
- **Win7 SP1 + KB2670838、WARP、兆芯**：在 Win7Dwm `SEQUENTIAL`、WARP 和兆芯硬件分别覆盖环形双缝、缺 `ClearView` 时的补块、概览失败后继续书写、设备恢复或回退。重点看橡皮、荧光笔与透明边缘。
- **ULW**：主窗与 Selection ULW 分别测异步读回尾帧，覆盖冷翻页开门、停稳维护、Clear 碎裂和 Resize 后首帧；核对交接后无旧画面残留。
- **Win32/x64**：构建现有 solution 的 Debug/Release，确认 `/bigobj` 和生成着色器接入；验证环形、滚动、就绪表、热历史和冷页存储用例。`Inkeys/Inkeys.vcxproj:1162`
---

## 主管裁定（Claude，2026-11-29）

| 条目 | 裁定 |
| --- | --- |
| 1 重要：概览异常遗留混合 override | 修（作用域守卫 + 异常注入测试） |
| 2 重要：运动中可见缺块同步建持久合成树 | 暂不修，交用户决定（倾向登记为后续性能优化；四次实测用户“基本没问题”，S2f 已保证推进） |
| 3 重要：PPT 同 lane 回翻绕过保留节点 | 修（先消费驻留区间，冷区间有序重放，记录命中） |
| 4 一般：停稳补建保护内容过期节点、失败算完成 | 修 |
| 5 一般：落笔截停或静止 Resize 后驻留回收等到下次平移 | 修 |
| 6 一般：Resize 后旧淡入压低新 L2 | 修（栅格换代退休淡入，兼补 C2d 约束 3） |
| 7 建议：spec 表述 | Claude 改文档 |
| C2d 约束 1：概览 UV、淡入反向换算、笔迹写域内联减原点 | 修（改走集中换算） |

## 修复轮验收（Claude，2026-11-30）

Sol 实现 1、3、4、5、6 与 C2d 约束 1。Claude 验收时另改四处：

- 测试变量重名导致编译失败，已改名。
- 发现 5：Sol 在每次抬笔都重启停稳补建，静止书写的每一笔之后都会建树。改为仅在合法落笔确实截停惯性时置位；书写打断进行中的维护仍由 `newInteraction` 分支覆盖。
- PPT A→B→A 用例的冷撤回原沿用整屏逐笔参照。视口原点为奇数时，瓦片光栅与整屏落定的 fwidth 四像素块奇偶不同，笔帽差到 23 级；撤回前已存在，属夹具问题。改为与同奇偶的瓦片有序参照比较，容差 2。
- 静止 Resize 回收断言约 1/3 失败：分页存储异步完成向输入队列投递控制唤醒，离屏探针无主循环确认，回收一直按待处理输入让出。探针在回收循环里确认这些唤醒；`--draw3-pan-shift-test` 连跑 10 次全过。

验证：Debug/Release ARM64 构建、16 项门禁、`InkeysHeadlessTests --no-window` 全量通过；每项修复做单点变异，均被对应断言抓到。条目 2 仍待用户决定。

## 条目 2 修复（Claude 实现、Sol 独立审核，2026-11-30）

用户决定在 C2 内修。`ConfigureVisibleRecovery` 让渐进翻页与运动中的可见缺块走 `RestoreComposition` 有序分支（贴有效驻留区间、空档池化逐项回放，不建不淘汰节点）；运动判定 `VisibleRecoveryMoving` = 阶段 `Moving` ∨ 本帧导航提交整数位移 ∨ 导航手势进行中。有序分支命中预测节点时计入 `prebuildHits`。

Sol 审核两轮（gpt-6.2-sol High，read-only）：

- 采纳：最后一段位移与停止同帧时阶段已转 `AtRest`，补 `navigationRefreshed`；复核又指出新手势接管旧缺块、拖动中整清置 `Idle` 两种残余，补 `cacheMotionActive()`。
- 驳回（Sol 坚持）：逐项回放与合成树在极端擦除边缘叠加（约 320 次、每次约 1% 覆盖）时差异可达数十级，Resize 后平移可在瓦片边界出现接缝。裁定理由：逐项回放与实时书写逐笔落定 L2 的量化一致，偏离实时结果的是合成树；渐进翻页与就绪补块自 C2a 即用此路径，实时书写区与合成恢复区之间本已可出现同类接缝。登记为已知边界，根治需让合成树量化与逐笔落定一致，超出 C2 范围。
- 驳回（Sol 接受）：冷块逐项 `ItemContributesToTile` 扫描的 CPU 开销可忽略。

验证：Debug/Release ARM64 构建、16 项门禁、pan-shift 连跑 5 次、headless 全量通过；4 个变异（判定退回仅渐进翻页、去掉预建命中计数、去掉 `navigationRefreshed`、去掉手势进行中）均被对应断言抓到。待用户在重页实测平移（快速甩入新区、满池、来回甩动）。

实测（Release，日志 `2026-11-30T09-38-08.log`，用户：基本没有大的问题）：视口变化帧 2605，其中 1913 帧补块；运动中 `cache-rebuild-tiles` 合计 0（修复前 `2026-11-29T20-33-43.log` 为 131）；补块 `recovery-ms` p50 0.78、p95 2.03、p99 2.96、最大 8.2（会话起始帧），修复前 p95 3.78、p99 4.73；`work-ms` 最大 8.8；超过 8.33 ms 的 46 帧中 43 帧由 waitable 等待构成；最长连续 5 帧有缺块未补（修复前 9），占位最长 9 帧（修复前 37）；预测预建命中 16970 次，预建驱逐重建 0。
