# C2b 设计对抗审查第 1 轮（2026-11-28）

> 来源：Codex `gpt-6.2-sol` High 只读审查，代码基准 `e302280b`。9 条全部采纳，处理见 `design.md` §11。

## 事实

只读核对基于 `refactoring/draw` 的 `e302280b`。下文 `Draw3.*` 路径相对于 `Inkeys/Inkeys/Drawing/Draw3/`。未执行构建、自检或实机测试。  
`.git/HEAD:1` · `.git/refs/heads/refactoring/draw:1`

当前纯平移保留世界坐标合成缓存，作废屏幕热前像，清空 L2 后按预算恢复，缺块时用可信快照垫底。视口仍可为小数，`scale` 固定为 1。C2a 的就绪表、概览和空间索引在本次审查中均按前置设计处理。  
`Draw3.DrawingController.cpp:22204–22211,22880–22887,26082–26187,28158–28200` · `Draw3.InkHistoryGpu.cpp:1291–1305` · `Draw3.InkDocument.cpp:17–22` · `.trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index/design.md:14–48,99–118`

**1.【阻断】§2 的 L2 坐标变更早于写入合同。** 抬笔和失焦按屏幕矩形采前像、把 L0/L1 原位混入 L2。S2 先改变原点，S4 才做抢停取整。期间小数视口下可把屏幕栅格直接写进世界栅格；历史回放还把同一组尺寸传给 L2 和共享暂存。Resize 和设备恢复另有独立入口。  
**改文**「S2 启用整数 L2 前，落笔吸附与对应 L2 搬移须在锁存视口前完成，覆盖帧首及晚到 Down。逐一迁移落定、焦点、前像、历史回放与清块、Resize、设备恢复。L2 写域用 `l2Origin` 与实际纹理尺寸，呈现和输入仍用窗口尺寸。明确冷载入旧小数视口的处理。」  
`Draw3.DrawingController.cpp:20630–20635,21115–21120,25838–25857,25925–25959,26633–26668,27679–27747` · `Draw3.ShapeRuntimeActions.inl:231–244` · `Draw3.InkHistoryGpu.cpp:671–789` · `Draw3.Renderer.cpp:977–1008`

**2.【阻断】§7 的历史提交顺序会改变失败语义。** 当前冷 Undo 成功绘制候选后才提交可见性，失败回画旧历史。Redo 走补底、采前像、叠加路径。构造 Back/Forward 和激光 Undo 各有入口，跨 Clear Undo 还可能发起异步读取。  
**改文**「保留构造、激光、普通历史及 Clear 边界分流。仅实际进入跨 Clear 恢复或发起读取、实际执行 Clear/Redo Clear 时走对应停止路径。运动中普通 Undo/Redo 按候选历史从透明重画当前写域，成功后一起提交历史、就绪状态和概览失效，失败沿用回滚。该路径不读写热前像，静止路径保留。两个消费点均保留准入、快捷键校验和 FIFO。」  
`Draw3.DrawingController.cpp:23857–23905,24015–24083,24631–24689,25002–25048,25158–25254,26438–26446,27920–27927`

**3.【重要】§3 的快照移除还涉及生产者和测试。** 可信快照的生产端有帧末与焦点失焦两处，复制要求尺寸相同。白板纹理是独立 under pass，Clear 碎裂有自己的快照和 CPU 取样路径。  
**改文**「统一冷翻页和平移的就绪遮罩、预乘淡入及最终脏区，然后同时退休两处可信快照刷新与平移读取。保留白板 under pass、Clear 专用取样及场景退休。碎裂取样显式匹配停止前画面与 L2 原点，只读 `Ready` 范围。更新 pattern 测试的快照内容断言和平移段。第二张 L2 分配失败时退回全域 `Missing` 重建。」  
`Draw3.DrawingController.cpp:18564–18593,23081–23109,28158–28211` · `Draw3.ShapeRuntimeActions.inl:189–197,260–261,278` · `Draw3.RendererSnapshot.cpp:147–175` · `Draw3.RendererLaser.cpp:84–102,123–155` · `Draw3.RendererPattern.cpp:458–462,536–582`

## 推断

**4.【阻断】§2 的整瓦片状态无法表达条带交界。** 一块世界瓦片可同时含已搬移像素和新露出的列。整块标 `Missing` 会吞掉有效重叠区，保留 `Ready` 又可能采到交换纹理里的旧像素。双线性在 `Ready/Missing` 边界会同时取两侧，按输出像素只选一次底图仍有漏色风险。  
**改文**「世界瓦片状态附带实际有效写域。仅继承搬移交集及其 `readyAt`，条带和额外一像素采样边单独记缺，斜向交角只写一次。四个采样点分别按就绪状态选预乘底值再插值，站定时把淡入终帧计入屏幕脏区。直接回放用专用暂存。逐字节门禁固定同一树分组和量化路径，混用逐项回放另作像素对照。」  
`Draw3.InkHistoryGpu.cpp:119–148,671–789,1431–1519` · `.trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index/design.md:24–25,101–105,125–140`

**5.【阻断】§4 的取整需与物理运动和输入所有权解耦。** 逐轴尾差可能大于短轴的剩余位移，造成尾段反向。直接改曲线速度还会影响 booster 正投影、有效滚动续期和 `ClearAxis`。原生 `Ready` 已关闭 Running 区间，DM 随即重置，迟到 Down 仍按历史 QPC 判重叠。  
**改文**「基于 boost 后实际曲线、每轴比例及限位计算落点。尾修正不写入释放、booster 或 Touch 位移确认，已限位轴取消修正，定义无单调整数落点时的吸附规则。自然结束后的缓动只维持渲染节拍与 Freeze `moving`，不延长原生 Running。新手势取消旧缓动，绘制 Down 当场吸附，翻页、准入变更、工作区变更和 Resize 取消旧场景缓动。探针分别断言原生尾差一次结算、同 QPC Pen 仲裁及视觉落定。」  
`Draw3.CanvasNavigation.cpp:784–846,854–933,1522–1529` · `Draw3.DrawingController.cpp:4072–4089,4282–4351,12436–12545,13146–13157,21881–21889,22079–22085,26473–26477` · `Draw3.WindowControl.cpp:630–656` · `.trellis/spec/native-desktop/canvas-pan.md:39–51`

**6.【重要】§8 已指出发布风险，仍漏了同批命令读写。** `TranslateViewport` 在恢复阶段之后改视口、推进 revision、设 pending。同一批随后消费的 Undo 或 Clear 可立即按新视口读旧 L2。  
**改文**「通过场景、加载和快捷键门后，先在命令安全点完成视口、L2 原点及就绪写域的同步提交，再允许后续命令或合成读取。保留无位移不推进 revision、桌面 journal 与有内容 PPT 页的推进规则，以及原瞬态清理。」  
`Draw3.DrawingController.cpp:19048–19063,24570–24592,25002–25044,25094–25106,25305–25332,26082–26105,26438–26446`

**7.【重要】§5 只给预绘排优先级，未限制淘汰。** 全局 LRU 会淘汰最旧的未 pin 槽，屏外根预建也可能递归建子节点。原生样本会合并，`Ready` 还可能和上一样本同 QPC，按消费帧差分会误估。  
**改文**「为预测预建设槽位和每帧工作上限，保护快露出和可见重画所需节点，分别计预绘命中与导致的重建。原生预测只用同一手势、同一准入代内已接受的累计值与正 QPC 差，按当前轴比例转换，取消、换源、终态或停报时清零。」  
`Draw3.InkHistory.cpp:1537–1590` · `Draw3.InkHistoryGpu.cpp:932–1003` · `Draw3.DrawingController.cpp:3982–3987,4315–4351` · `Draw3.TouchpadNavigation.h:92–130` · `Draw3.TouchpadInput.h:109–131`

## 待实测

**8.【重要】4 ms、1.5 个刷新周期、150 ms 均缺对应基线。** 4K 小步搬移加全帧合成约有 127 MiB/帧的逻辑读写量，实际带宽和执行耗时待测。953 笔 Release 的 239.2 ms 是 2880×1920 冷翻页的 GPU 命令提交口径。现有 GPU 探针从恢复后开始，提交间隔也只是 Present 返回间隔。每帧至少一块只保证推进。  
**改文**「S1/S2 按实际输出分辨率与刷新率，分别记录 CPU 工作、GPU 搬移/补画/合成、等待与显示节拍，并报告采样数、占位面积及就绪吞吐。热命中、缺块、反向和 Undo/Redo 例外帧分开报告。150 ms 从最后一次视口应用计至最后可见块精绘完成，另报淡入结束。用实测决定 S8。」  
`Draw3.Renderer.cpp:858–868` · `Draw3.DrawingController.cpp:26001–26004,26143–26154,26618,28419–28442` · `.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/s7b-load-benchmark-20261126.md:53–71` · `.trellis/tasks/archive/2026-11/11-24-whiteboard-uink-load-speed/research/load-timing-logs.md:49–60`

## 对 C2 设计的影响与风险

**9.【阻断】`implement.md` 的前置和合入门禁有缺口。** “C2a S5/S6 已合入”不足以承诺 C2b S6 的 `Replace` 区间路径。S2 若单独保留旧垫底，还需解决快照尺寸与坐标；保护版运行时使用独立字节码。  
**改文**「C2b S6 依赖 C2a S8。S2 启用前完成第 1 条写入合同，S2 单独合入须证明旧回退等价，否则与 S3 同门禁启用。新增像素 pass 合入时验证生产与 Win7 WARP 保护版字节码，并覆盖 FL11.0、无 `ClearView` 的清块回退、DComp/Win7Dwm/ULW 最后一帧，以及分配失败、Resize、设备恢复。`CheckHiddenControllerMousePan` 另配离屏像素差分。」  
`.trellis/tasks/11-28-draw3-c2b-pan-incremental-display/implement.md:3,19–39` · `.trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index/implement.md:46–55` · `Draw3.Renderer.cpp:1193–1212` · `Draw3.GraphicsInitialization.cpp:95–98` · `Draw3.InkHistoryGpu.cpp:713–741` · `Draw3.HiddenWindowTest.cpp:481–540`

**已核对，可保留**

- 一次小数采样只作用于底图，随后按屏幕坐标合成算子与叠加物。首次实际平移前会落定焦点，触摸平移中的笔接触只跟踪到终态，Selection 隐藏绘制光标。存量激光仍走独立屏幕合成。`Draw3.DrawingController.cpp:20615–20623,22185–22198,22328–22351,28212–28259`
- 概览只参与呈现、透明精绘也替换占位，这两条与冷翻页契约一致。C2a 的世界坐标有序查询也已为第 7 步保留稳定项身份、长笔分段和橡皮候选入口。`.trellis/tasks/11-28-draw3-c2a-raster-cold-flip-index/design.md:8,101–105,113–118` · `.trellis/tasks/11-16-inkeys3-midterm-refactor/research/第7步 Inkeys3_墨迹圈选与擦除兼容编辑_需求及技术调查_20261124.md:177–183`