# C2a 设计调研 R1：瓦片光栅化成本与概览渲染（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读调研，代码基准 `e302280b`。行号随代码变化，实施前复核。

## 事实

只读核对 `refactoring/draw` 的 `e302280b` 工作树。以下 `Draw3.*` 和 `Assets/*` 均相对于 `Inkeys/Inkeys/Drawing/Draw3/`。`.git/HEAD:1`、`.git/refs/heads/refactoring/draw:1`

**R1.1｜冷叶精确账。** 设一块瓦片的冷叶有 `N` 个可见且足迹命中的项。叶开始清累积 Add/Retain 各一次。每项再清独立 Add/Retain 各一次，绑定目标和 256px viewport，光栅化后做一次 `ComposeOperator`，更新 `b0/b2`、绑定四个 SRV、`Draw(6)` 写另一对累积面。叶末复制 Add、Retain 各一次。普通项若只有一个几何批次，每项合计 **2 清、2 Draw、3 次常量更新、1 次几何上传、0 次顶点或索引缓冲上传**。因此普通单批叶是 `2+2N` 清、`2N` Draw、`3N` 常量更新、`N` 几何上传、2 Copy。每多一几何批次，再加 1 Draw、1 常量更新、1 几何上传。`Draw3.InkHistoryGpu.cpp:549–593,636–665,745–762,816–837` · `Draw3.StrokeGeometry.cpp:1154–1157` · `Draw3.RendererPrimitives.cpp:58–155,160–199,210–272`

- **重复工作的粒度。** 每个命中瓦片重新扫描整笔点列，合并相交点段，只重传选中段。跨瓦片重叠段会重复上传，荧光笔重建笔尖 primitive，矩形／方形橡皮重建半宽高数组。通用图形复用 CPU `RenderData`，每瓦片仍重传 primitive。设图形有 `B` 个 GPU 批次、`G` 个材质组，其光栅步骤另计 `B` 次几何上传、`B+G+1` 次 `b4` 更新和同数 Draw，以及最多 `2(G+1)` 次材质／合成暂存清除。首次分配还有贴图及 view 创建。`Draw3.StrokeGeometry.cpp:1012–1102,1190–1228,2191–2204` · `Draw3.RendererShapes.cpp:130–183,223–245,275–364,370–441` · `Draw3.InkHistoryGpu.cpp:457–541`
- **每层、每块恢复。** 未触及瓦片的节点直接返回恒等；热节点零光栅。冷父两侧有内容时加 1 Draw、2 次常量更新，单侧时加 2 Copy，两侧恒等的代码分支加 2 清。父层不再上传笔画。若 953 笔对应 953 项，则为 30 个有效叶组、至多 5 层父节点。恢复按区间片段执行，每个非恒等缓存片段向 L2 加 1 Draw、2 次常量更新；有序散项每项是光栅一次、应用一次。降级改用 L0/L1，每段清 L0 一对，每项清 L1 一对，合成另传矩形和 `b0`。整页翻页预先清 L2、L1、L0、back buffer 共 6 个 RTV，另有条件清激光，正常恢复不逐块清 L2；需要局部清时走一次 `ClearView`，或两次暂存清加一次 Copy。`Draw3.InkHistory.cpp:100–108,987–1054` · `Draw3.InkHistory.cppm:23–27` · `Draw3.InkHistoryGpu.cpp:670–742,765–813,932–1038,1429–1511` · `Draw3.Renderer.cpp:225–272,478–481` · `Draw3.DrawingController.cpp:19783–19789,23058–23072,25476–25486`

**R1.3｜几何与缩放。** `ink.hlsli` 定义 `b0` 目标尺寸、类型、颜色、偏移及算子，`t0` 读点／旧图元，`t3` 读荧光笔；实际 NDC 变换在 VS。`SV_VertexID` 生成三角形，PS 求距离与覆盖率。单笔用 Add MAX、Retain MIN 合并覆盖；橡皮输出 `Add=0, Retain=1−coverage`。通用图形是独立 `b4/t0` 程序，PS 用真实像素中心。`Assets/ink.hlsli:4–16,51–105` · `Assets/inkVertexShader.hlsl:60–69,439–445` · `Draw3.RendererPrimitives.cpp:138–150` · `Assets/inkPixelShader.hlsl:576–625,628–698` · `Assets/shape.hlsli:2–16` · `Assets/shapePixelShader.hlsl:29–32,91–94`

| 图元 | 缩放时须保留的语义 |
|---|---|
| 普通笔、圆橡皮 | 端点和半径一起缩放。单点有 `max(0.25,r×0.05)` 短段；宽笔分条和外扩使用像素阈值。普通笔有 `<1px` 半径覆盖分支，圆橡皮仍走 `fwidth`。`Draw3.RendererPrimitives.cpp:42–88` · `Assets/inkVertexShader.hlsl:363–419` · `Assets/inkPixelShader.hlsl:650–689` |
| 荧光笔、矩形／方形橡皮 | 荧光笔先做 0.25px 去重、0.5px 最小半高和 8:1 比例，再取端点半尺寸平均；先缩点再重建会改几何。矩形橡皮半尺寸与 `r` 成比例，打包在 `r/time`，两者都要缩放；分条另有 24px 门槛。`Draw3.HighlighterNib.h:7–20` · `Draw3.StrokeGeometry.cpp:605–642,2191–2204` · `Draw3.SpeedEraser.h:14–20` · `Draw3.RendererPrimitives.cpp:90–108` |
| 旧直线／虚线／矩形、通用图形 | 旧图元还要处理 DPI 圆角与按线宽计算的虚线。通用 `displayScale` 参与曲线容差、旧矩形兼容圆角和 CPU 缓存查找；GPU 仍只减原点。须同时变换宽度、半径、路径长度／虚线相位、裁剪框和 AA；小图形没有普通笔的细线补偿。`Draw3.StrokeGeometry.cpp:335–343,1175–1187` · `Draw3.RendererPrimitives.cpp:204–207,240–251` · `Assets/inkPixelShader.hlsl:203–227` · `Draw3.RendererShapes.cpp:223–245,275–288,370–383` · `inkStrokeModelerTest/draw3/shape_core.cpp:277–282,611–617,694–702` · `Assets/shapePixelShader.hlsl:6–16,91–94` |

**R1.4–5｜设备与计时。** 产品 Hardware/WARP 只请求 FL11_1/11_0，两级 Texture2D 每轴上限均为 **16384**。Win7 SP1 + KB2670838 按 FL11_0 设计，WARP 默认用保护版 PS。动态 SRV `NO_OVERWRITE` 和局部 `ClearView` 仍需查能力。`Draw3.GraphicsInitialization.cpp:30–41,90–116,290–305` · `Inkeys/Inkeys.vcxproj:1541–1564` · `Draw3.Renderer.cpp:1034–1042,1192–1210` · `Draw3.ShaderCompatibility.h:8–17` · [Microsoft FL 上限](https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-devices-downlevel-intro) · [Win7 Platform Update](https://learn.microsoft.com/en-us/windows/win32/direct3darticles/platform-update-for-windows-7)

`gpuMs` 是清页至恢复返回的 CPU 墙钟，包含筛选、分配、上传及驱动调用。现有 `frameCost` GPU 时间戳起点在翻页恢复之后，会漏掉该批命令。DXGI 有帧延迟等待及 `Present1` 排队，输出交接另有 `DwmFlush`。ULW 拷 staging，异步批次 `Flush` 后仍可因背压阻塞 Map，强制整帧立即完成读回。`Flush` 只是提交。`totalMs` 记到 `PresentFrame` 返回，不能据此确认实际显示时刻。`Draw3.DrawingController.cpp:7495–7509,19214–19231,25476–25486,26618,28282–28286` · `Draw3.TransparentPresentation.cpp:934–978,1205–1238,1288–1291,2241–2275,2690–2700` · [Microsoft Flush](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-flush)

## 推断

- **概览可绕过合成树。** 给离屏目标单独传比例，按 `(canvas−origin)×scale` 生成目标像素几何，裁剪反算 `width/scale`，先确定世界空间笔尖，再缩放并按目标像素计算 AA。保留 `scale=1` 原路径和缓存键。953 项全可见、每项单批且每项 resolve 一次时，约 **1,906 Draw、3,812 次上传**，另有清除和最终呈现。瓦片路径的对应基数是相交项次数 `ΣNtile`，另加叶复制和树节点成本；全页还可能包含现有视口之外的笔迹。相同覆盖范围缩至 1/8，像素面积约 1/64，提交次数不会同比下降。`Draw3.InkPrediction.cppm:643–650` · `Draw3.StrokeGeometry.cpp:1021–1042,1190–1228` · `Draw3.Renderer.cpp:225–272` · `Draw3.DrawingController.cpp:22880–22921`
- **概览的尺寸与失效。** 可从可见历史项 `pixelBounds` 并集起算。`VisibleContentBounds` 会按传入区域裁剪，结果是保守范围，含橡皮且可能含已擦空区域。候选从 1/8 起按半降档，取最长边 1024；长条页可比较最长边 2048、面积仍限 104 万像素的档位。两档 BGRA8 成品约 ≤4 MiB，加一对 Add/Retain 暂存约 ≤10 MiB，图形暂存另计。远端孤笔会压低整页细节，可比较稀疏分区。边界和比例固定时，追加笔或橡皮可按序增量作用；Undo、Replace、Clear 或边界重映射应使旧概览失效并按序重建。`Draw3.InkHistory.cpp:691–719,1267–1292` · `Draw3.InkHistoryGpu.cpp:501–505` · `Draw3.RendererShapes.cpp:130–147` · `Draw3.DrawingController.cpp:645–714,24181–24203`

## 待实测

- ARM64 Release 953 笔历史记录的 p50 为 worker **22.1 ms**、足迹 **38.0 ms**、安装 **5.8 ms**、`gpuMs` **239.2 ms**；足迹 p90 **53.9 ms**。旧 Debug 98/246 笔的 121–184 ms 只作历史参照。按同一重页测实际 `ΣNtile`、段扫描／上传字节、逐层 Draw/Copy、最慢单块、足迹和安装最大帧。把非阻塞时间戳放到冷恢复前，并单记概览首次可见、首次可写、末块清晰、ULW Map、DXGI 排队。覆盖硬件、WARP 与 Win7 呈现。`.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/s7b-load-benchmark-20261126.md:53–69` · `.trellis/tasks/archive/2026-11/11-24-whiteboard-uink-load-speed/research/load-timing-logs.md:47–60` · `Draw3.DrawingController.cpp:2031–2044,7489–7509,26143–26189`
- 验收需明确 **150 ms 时末块已达到原分辨率，还是已完成渐入**。若要求约 100 ms 渐入也在 150 ms 内结束，则末块约在 50 ms 就得开始渐入。现有隐藏窗口用例可作为冷页隔离和新 Down 准入的回归入口。`Draw3.HiddenWindowTest.cpp:2190–2213` · `Draw3.DrawingController.cpp:28376–28389`

## 对 C2 设计的影响与风险

像素等价取决于**分组、采样相位和中间量化**。树的 BGRA8/R16F 在每级写回量化，逐笔直接写 BGRA8 L2 会改变舍入位置；整笔上传代替裁剪段也会改变批首邻段与 AA。现有图形 crop/辅助线用例有逐字节断言，编辑回放部分允许每通道差 2。需补混合笔、荧光笔、橡皮、多级树跨瓦片的逐字节 A/B。`Draw3.InkHistoryGpu.cpp:501–505,816–837,1006–1030` · `Assets/inkVertexShader.hlsl:371–419` · `Assets/inkPixelShader.hlsl:485–510` · `Draw3.ShapeRendererTests.cpp:524–531` · `Draw3.ShapeRendererEditTests.inl:52–59,294–303`

渐入应按瓦片就绪状态替换概览。现有 `1−L2 alpha` 垫底会在擦净处露出占位，也会叠深半透明墨迹。首帧开门后，旧恢复批次可能覆盖新笔或新橡皮。第 7 步需要保留页级稳定项 ID、Z 序、局部笔段及橡皮候选，供粗筛与区间查询复用。`Draw3.RendererSnapshot.cpp:100–108` · `Draw3.DrawingController.cpp:21993–21999,26168–26180,27672–27691` · `.trellis/tasks/11-16-inkeys3-midterm-refactor/research/第7步 Inkeys3_墨迹圈选与擦除兼容编辑_需求及技术调查_20261124.md:177–183`

### 推荐的 C2a 光栅化方案组合

1. **优先切开首帧路径。** 低分辨率概览独立提交，足迹移出单帧关键路径，可见精绘可中断。现有预算在瓦片之间让位，单块本身仍可超时；先以最重瓦片和首个真实呈现验收。`Draw3.DrawingController.cpp:2031–2044,25478–25486,26143–26189` · `Draw3.HiddenWindowTest.cpp:2199–2213`
2. **精绘先保留合成顺序，削减恒等工作。** 首项直接作为累积值候选可省每叶 2 清、1 Draw、2 CB；末次写入目标槽可省 2 Copy；单孩子转交子结果可省每级 2 Copy，须保持 pin/LRU 正确。只需叶时延后父节点；有两个有效子树时保留原归约。局部清先沿用已知写域和能力回退。`Draw3.InkHistoryGpu.cpp:816–837,847–859,960–1038` · `Draw3.RendererShapes.cpp:151–183` · `inkStrokeModelerTestTests/ink_history_tests.cpp:472`
3. **再试几何复用及多瓦片批处理。** 保持点段和批边界后，共用段上传可从每瓦片一次降到每段一次，Draw 仍逐瓦片。Atlas／数组实例化可进一步合并提交，须验证接缝、采样相位和 SRV/RTV 重叠。FL11_0 数组路由可由 GS 输出 slice；VS 直接输出依赖额外能力。逐笔直写 L2 后空闲建树也只列为对照，先过混合页逐字节测试。`Draw3.RendererPrimitives.cpp:110–155` · `Draw3.InkHistoryGpu.cpp:477–496,765–813` · `inkStrokeModelerTestTests/highlighter_geometry_tests.cpp:78–111` · `inkStrokeModelerTestTests/thin_stroke_gpu_tests.cpp:324–355` · [Microsoft HLSL 系统语义](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/dx-graphics-hlsl-semantics)

本次仅做源码与历史记录核对，未修改文件或运行测试。性能收益与新增路径的逐字节等价性均待验证。