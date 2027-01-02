# S3 验收记录（实施中，2026-12-02 起）

实现：Codex `gpt-6.2-astra` High 编写，`gpt-6.2-sol` High 修复；主 Agent 审查、构建与测试。未提交。

## S3a Draw3 上的 D2D 与 UI3 工厂来源 —— 通过

- `GraphicsDeviceResources` 增加自有单线程 `ID2D1Factory1`／`ID2D1Device`／`ID2D1DeviceContext`（HARDWARE 与 WARP；创建失败只记日志、D3D 启动继续，`D2DAvailable()` 可查询；设备移除恢复复用同一入口）。UI3 的几何与描边改为取实际绘制上下文的工厂（`UIRendering::ContextFactory` 缓存；全仓 `GetGeometryFactory`／`SharedD2DFactory` 零引用），几何缓存按“工厂 + 设备代次”判旧；Draw3 的 D2D 代次最高位为 1，与 UI3 的低 63 位不相交；SVG／PNG 位图缓存在代次不同时先清再上传。受控的 D2D 绘制入口：解除冲突绑定 → `BeginDraw` → 回调 → `EndDraw` → 结果处理 → `SetTarget(nullptr)` → `InvalidateD3DState`。Draw3 生产路径尚不调用 D2D 绘制。
- 修复（Sol）：硬件一轮的互操作像素对照失败——原自检拿 UI3 的 WARP 设备与 Draw3 的硬件设备（本机 Adreno X1-85）作逐像素比较，无抗锯齿描边的覆盖判定在两种光栅器上有整像素差异。改为在被测设备同一适配器上另建独立工厂／设备生成参照，仍要求逐像素相等，并加了失败统计输出。
- 门禁：`--draw3-renderer-pixel-test`（WARP）、`--draw3-renderer-pixel-test-hardware`、`--draw3-whiteboard-pattern-test`（无 HWND 的 WARP）中的 `[Draw3D2D]` 三轮 PASS；`--ui3-host-offscreen-test` 1030 项 0 失败、`--ui3-geometry-attribute-test`、`--ui3-shape-editor-test` 等 22 项自检 exit 0；`--no-window` exit 0。已合入主仓库并通过集成自检。
- 最终集成待验：Win7 SP1 + Platform Update 上 D2D 的 HARDWARE 与 WARP。

## S3b 层模型、DComp 子 visual 与命中版本 —— 通过

- `Draw3.PresentationLayers.h`：`LayerKind`／`LayerTile`／`PresentationLayer`、容量规则（宽高独立按 2 次幂扩容；闲置且容量超过所需两倍、差额 ≥ 256K 像素才收缩）、候选／已提交版本与批次提交（`Submit`：一次失败保留原命中快照并在下轮重建完整批次，连续两次失败进入运行期恢复）。每个目标会话持有自己的层表；层表为空时 DComp 树与现状一致（单 root visual，不建空容器），首次加入块才建立分层树；移动只改偏移，隐藏块从容器摘除；只有上层变化才 `Commit`。上层 surface 纳入有界退休、恢复与 S2c 计量。Win7Dwm／ULW 下有块时返回 `CompositionNotImplemented`（S3c 实现手动合成）。生产路径层表仍为空。
- 一并修正：`--draw3-environment-retarget-test` 的返回后像素断言先等原页冷读就绪再取完整帧（消除 S2d 之后的竞态）。
- 门禁：新自检 `--draw3-layers-test`（`PASS DComp`、`PASS ULW CompositionNotImplemented`）；**变异验证**（提交失败后仍推进已提交版本）被抓到（`FAIL discard rejected candidate`）；另 14 项 Draw3 自检 exit 0；`--no-window` exit 0。

## S3c 墨迹解析／最终合成边界、`cleanCanvas` 与手动合成 —— 通过

- 画布合成拆成“墨迹解析（L2 拷贝、冷页占位、L1/L0 算子）”与“最终画布合成（背景 under pass）”，交换链与 `cleanCanvas` 共用同一路径；空上层时三种后端的 GPU pass 与全屏拷贝数不变。`cleanCanvas`：桌面／PPT 只在有可见上层块时分配，全部隐藏超过 3 秒或进入选择态释放；白板常驻（移动模式保留，离场释放）；首次分配或设备重建后先整帧构建再参与合成；字节计入按目标计量。手动提交（`PresentManual`）：损伤 = 画布脏区 ∪ 变化块新旧位置 ∪ 上轮失败的修复区，从 `cleanCanvas` 恢复后按 Z 序叠上相交块，一次提交；Win7Dwm ≤16 矩形；ULW 凡有上层变化就把待完成读回与累计脏区并入一个外接矩形同步提交；提交失败保留旧命中并记录下轮修复区域。
- **裁定（与 design §3.1 字面的出入）**：现有代码在背景 under pass **之后**绘制清屏碎裂、激光粒子与轨迹；S3c 保留该顺序。over 合成满足结合律，保留顺序使输出与改动前逐字节一致；design §3.1 该句也注明“不变”。橡皮与 Retain 仍只作用于墨迹。
- 门禁：`--draw3-layers-test`（`PASS UlwDirtyRect manual composition`、DComp PASS；**Win7Dwm 在本机 SKIP，由 ULW 覆盖，实机留最终集成**）、`--draw3-whiteboard-pattern-test`、`--draw3-pan-shift-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-ulw-pipeline-test`、`--draw3-renderer-pixel-test`、`--draw3-laser-resources-test`、`--draw3-environment-retarget-test`、`--draw3-eraser-hidden-test`、`--draw3-hidden-test` 均 exit 0，`--no-window` exit 0；**变异验证**（手动合成不再从 `cleanCanvas` 恢复损伤区）被抓到（`FAIL deferred canvas fixture`）。
- 最终集成待验：Win7 Aero 下 Win7Dwm 手动合成的真实 `Present1` 回执与多矩形提交；ULW 已有异步读回待提交时上层同时移动。
- 留给 S4b：双缓冲 HWND flip 回退在从 `cleanCanvas` 恢复之前并入当前可写缓冲遗漏的历史损伤，平移整帧重画。

## S3d 光标层 —— 通过

- 光标、激光笔尖、调试标记各为光标层的一块（激光轨迹、粒子、清屏碎裂仍是画布内容）；DComp 下纯光标移动走 `SubmitLayers()`，不重合成画布；光标位置按显示刷新周期限速（`CursorRefreshGate`，S3f 接入层时钟）；`QueryProductCursorPresentation`（画布光标／系统抓手张开／握拳／系统默认／无）供白板窗口查询；帧级诊断（激光笔尖序列、橡皮擦除帧合成耗时、跨档烘焙计时）在画布调试开关下输出。
- 主 Agent 修正的两处**用例缺陷**（非产品缺陷）：(1) 主 ULW 输出带命中底层 alpha（α ≤ 127 时 +1），用例把 DIB 与未换算的参照逐字节比较；(2) 调试标记框边缘恰在半像素，覆盖率 0.5 的 127.5 舍入在不同尺寸渲染目标间摆动 1 LSB——夹具坐标移离半像素。**结论记录：同一图元画进块纹理与画进整张画布，在恰为半覆盖的像素上可能有 1 LSB 的舍入差，其余逐字节一致。**
- 门禁：`--draw3-layers-test`（ULW、DComp PASS；Win7Dwm 本机 SKIP）及 `--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-pan-shift-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-renderer-pixel-test`（WARP 与硬件）、`--draw3-whiteboard-pattern-test`、`--draw3-environment-retarget-test`、`--draw3-hidden-test`、`--draw3-palm-eraser-test`、`--draw3-eraser-hidden-test`、`--draw3-renderer-upload-test` 均 exit 0。
- **变异验证**：A（光标块范围计入画布脏区）被抓到（`moving the committed DComp cursor composes zero canvas pixels`）；B（DComp 下平移规划仍把光标当不可滚动内容）与 C（画布脏区与光标相交时把光标范围并入）**未被抓到** → 交回补断言（`s3d-fix1` X1）。
- 交回复核：接触帧的光标是否随画布帧暂存（现实现只看刷新周期闸门，同一周期内第二个画布帧会带旧光标位置上屏；`s3d-fix1` X2）。
- **④ 橡皮跨档烘焙实测**（Release|ARM64，Snapdragon X Elite，`RasterizeEraserCursor` 单次 CPU 耗时含完整 mip 链，三轮）：

  | 跨档 | 圆形 | 矩形 |
  | --- | --- | --- |
  | 32 → 64 | 0.11–0.12 ms | 0.17–0.27 ms |
  | 64 → 128 | 0.40–0.49 ms | 0.65–1.29 ms |
  | 128 → 256 | 1.49–1.79 ms | 3.00–3.79 ms |
  | 256 → 512 | 6.59–7.59 ms | 11.4–13.0 ms |
  | 512 → 1024 | 26.0–29.3 ms | 43.8–56.8 ms |

  下一档 ≥ 256 时超过 design §4 的 2 ms 阈值 → 实现提前准备（`s3d-fix1` X3）：只对下一档 ≥ 256 的升档；进入 1.0×–1.25× 区间即开始准备；命中时跨档当帧不做 CPU 栅格化；未命中当帧同步得到结果（像素与现状一致）；命中／未命中计量。
- ⑤ 激光抽动：本轮只加了测量手段（帧 QPC、输入 QPC、预测模式与点数、轨迹末端与笔尖坐标；`Drawing.InkPredictionMode` 0／1／2 对照），**数据需实机书写采集，留最终集成**。③ 橡皮下方为空的快路径：只加了擦除帧合成计时，评估同样留实机数据。

### S3d-fix1（Astra）与主 Agent 的收尾 —— 通过

- X1 补断言：DComp 真实绘制循环里新增“光标正下方 1×1 画布脏区：合成面积为 1、光标重画数 0、已提交版本不变”（对应变异 C）与“光标可见时整数平移：带滚动矩形提交”（对应变异 B）。Astra 给变异 B 写的判据是“合成面积等于露出条带（4×96）”，实跑为整幅 9216——**用例对夹具的假设不成立**：夹具画布 96×96 小于一个 512 像素的合成瓦片，露出条带所在瓦片未就绪时其可见部分就是整个视口；另外 L0 的算子内容范围在夹具初始状态下是整幅。主 Agent 改为直接断言“传入平移规划的光标类叠加物面积为 0”（探针字段 `panOverlayPixels`，调用点把实参提成具名局部量 `panFrameOverlays`）。**复验：变异 B、C 同时施加，两条断言各自失败**（`one canvas pixel under the cursor neither expands nor repaints it`、`integer pan with a visible cursor presents a scroll rect and plans no unscrollable cursor bounds`）。
- X2 接触帧节奏：改为在本轮画布脏区确定之后暂存最新光标——整帧、增量平移与可见画布脏区都随画布提交，纯悬停仍受刷新闸门限制；DComp 沿用 `Present1` 返回后紧随 `Commit`。用例：同一刷新周期内第二次悬停移动不新增提交；第二个接触画布帧提交后光标块位置等于最新接触位置。
- X3 橡皮跨档预烘焙：采用后台线程方案（1024 档单次最高约 57 ms，不适合在空闲片段里分步）。下一档 ≥ 256 且绘制短边超过当前档位时开始准备；跨档当帧结果就绪则直接创建纹理（当帧不做 CPU 栅格化）；匹配任务仍在运行时等待剩余计算；直接跳档时同步生成；每个渲染器最多一个准备任务，闲置 5 秒释放；命中／未命中／等待耗时在画布调试开关下输出。用例 `ValidateEraserCursorPreparation`：命中时同步栅格化次数不增加、跳档未命中当帧得到新纹理、外观变化丢弃旧结果、渲染器析构后工作线程已退出、各级 mip 与同步参考逐字节一致；既有“`40 → 40.01` 立即 68×68”断言保留。
- 门禁（最终）：`--draw3-layers-test`、`--draw3-renderer-upload-test`、`--draw3-hidden-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-pan-shift-test`、`--draw3-renderer-pixel-test`、`--draw3-palm-eraser-test`、`--draw3-eraser-hidden-test` exit 0；`--no-window` exit 0（前一次跨过机器休眠，`[HomeWARP] bounded EVENT` 一条限时用例失败，唤醒后重跑通过）。
- 最终集成待验：实机书写时光标与笔迹的相对时序（DComp 下 `Commit` 是否与 `Present1` 落在同一次 DWM 合成）；Release 下预烘焙的命中率与未命中等待（`[Draw3Diag][eraser-bake]`）；“匹配任务尚未完成时只等待剩余计算”没有确定性用例，只做了代码核对；夹具里 L0 算子内容范围初始为整幅的现象是否也出现在真实会话的首笔之前（若是，首笔前的平移会退回整帧，属既有行为，另行评估）。

## S3e 目标输入路由、形状编辑层、删除 SelectionOverlay —— 通过

- `TargetInputRouter`（属于目标，只在绘制线程运行）与协调器的“已路由”接触：命中用层的已提交版本；Down 固定提供者、接触代次、来源、坐标换算与捕获票据；同轮 Down／Up 成对交付；取消先于终态；邮箱型提供者认领 Down 时预留 Down＋终态，预留失败则“拒收至终态”（不落墨、不交付）；失焦、失捕获、环境切换 T0、提供者注销时对已认领接触发 Cancel（邮箱型注销确认预算 250 ms，超时记日志后强制回收）；多指轨迹按输入顺序交错交付（复用 2048 样本历史环，遇到已覆盖的缺口取消编辑）；DM 与 Win11 触控板入口在接管前读同一份已提交命中快照。控件输入不使用拒收观察通道。
- 形状编辑层：`ShapeEditorSurface`、输入、本地预测与绘制都由 Draw3 绘制线程持有（`Draw3.ShapeEditorLayer.inl`），用 Draw3 的 D2D 画进形状编辑层的块；动作进控制器本地队列，与 Host 命令共用 `shapePreviewSlot`，同轮生效；无编辑会话时不创建编辑器、不分配块，内容稳定时沿用已提交纹理；桌面避让读主栏窗口矩形；主栏刷新与“完成编辑后恢复工具”接到快照发布回调。桌面选择态、页身份变化与环境交接时隐藏旧层；工作区 ready 仍只由画布成功提交推进。
- 删除：`UI/SelectionOverlay/**`、`WindowRole::SelectionOverlay`、`Client::SelectionOverlay`、`Log::Module::SelectionOverlay`、`PlaceSelectionOverlayBelowBar`、对应的启动失败分支与工程登记；全仓无残留引用（`StartupPreview.cpp` 独立使用的 `0xB003` 保留）。
- **裁定（修正 design §5.1 的表述）**：不启用 `EnableMouseInPointer`（进程级、一次性，会改变所有 HWND 的鼠标消息形态）。“唯一按下来源”按代码事实为：RTS 模式取 RTS 鼠标包（窗口的 `WM_LBUTTON*` 只更新光标反馈）；WM_POINTER 模式取兼容鼠标生产者 `HandleCompatibilityMouse`（系统不会把真实鼠标作为指针消息送达；笔／触摸提升出的鼠标消息在此之前被过滤）；纯 Win32Mouse 回退取同一个 `WM_MOUSE` 生产者。三种模式下兼容鼠标的 Down 都照常进入路由并可被编辑层认领。
- fix1（Astra）：按上面的裁定去掉“兼容鼠标 Down 命中编辑层时拒收”的分支；`SF16a` 是**用例缺陷**（在已有内容的页面上再落一笔，`HostRuntimeSnapshot::contentRevision` 不变，改为观察新的活动笔画、`Drawing` 终态与文档编辑修订递增）；新增 `SF08c`（WM_POINTER 后端下用鼠标消息拖动缩放点：恰好一个 Down 一个终态、按下持有捕获、抬起释放、不建笔）。
- 门禁（最终，在并行通道的镜像工作树上构建运行，源码与主仓库 `s3e-fix1` 快照 `44e883e5` 一致）：`--no-window` exit 0；`--window-contract-only` 只剩基线既有的 `closing minimized whiteboard clears iconic anchor without restoring canvas`；`--ui3-shape-editor-test`、`--shape-editor-native-input-test`、`--draw3-shape-focus-hidden-test`、`--draw3-shape-core-test`、`--draw3-shape-renderer-test`、`--shape-tool-state-test`、`--draw3-layers-test`、`--draw3-hidden-test`、`--draw3-control-fence-test`、`--draw3-environment-retarget-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-canvas-debug-test`、`--draw3-palm-eraser-test`、`--draw3-eraser-hidden-test`、`--page-control-hidden-test`、`--ui3-host-offscreen-test`、`--ui3-geometry-attribute-test`、`--config-boundary-test`、`--state-mode-production-test` exit 0。
- **变异验证**：邮箱预留失败时不拒收而让接触落到画布 → 全量里恰好一条失败 `RoutedMailboxReservationAndRetirement`。
- 负载下的偶发（单独重跑均通过，与本阶段改动无直接关联）：`--draw3-hidden-test` 的 `resize rebuilt and presented real Draw3 resources`、`completed laser maps to the drawing kind`、`cancelled stroke does not update the last completed kind`；`--draw3-eraser-hidden-test` 的 8 条面积辅助断言（与 Codex 并发运行时）。
- 最终集成待验：形状编辑的外观、动画与拖动手感（实机）；书写时编辑层动画对墨迹帧的影响；WM_POINTER 后端下真实鼠标操作控制点；快速多圈旋转与多指同轮按下抬起。

## S3f 层时钟与调度、休眠、调试框 —— 通过

- 层时钟：画布按 `target_fps`，编辑层读 UI 的 30／60 Hz 设置，光标按显示周期；唤醒新增 `Layer` 种类；帧尾取活动层的最早期限（30 fps 画布与 60 Hz 编辑动画同时活动时，中间的编辑帧单独提交）；全部静止时阻塞在 `WaitDequeue`（开启画布性能 HUD 或有 `cleanCanvas` 回收期限时保留各自独立的等待）。会话与内容修订会立即唤醒编辑层，层频率只限制连续动画帧。
- **裁定 1（批次与调度单位，已实现）**：一致性单位是层的一个批次，调度单位是一次块光栅化。直接读可变状态绘制的层（光标层、形状编辑层）为 `WholeBatch`：批次不跨轮，按本批待画块的耗时 EMA 之和判定；从不可变快照绘制的层（留给 S5d 的白板主栏等，本期由 headless 提供者驱动）为 `SnapshotTiles`：批次固定版本 V 后逐轮按块推进，新状态只覆盖排队中的下一版（最新者胜），只在设备／目标／窗口代次变化、隐藏、Resize 布局重建、提供者注销时作废；整批受理后像素与命中按同一版本发布。每轮先按画布合成与提交的 EMA 预留时间（本轮已完成的合成从预留中扣除，仍留足输出提交时间）；连续顺延严格超过 50 ms 的层在本轮提交之后、进入等待之前执行一个调度单位，结果在下一轮受理后发布；记录最长顺延与耗时分布。随画布帧提交的光标不参与预算判定。
- **裁定 2**：DComp 相位来源以代码为准是 `IDCompositionDevice::GetFrameStatistics`（design §6.2 写成“交换链”是笔误）；Win7Dwm 用 `DwmGetCompositionTimingInfo`，Win7 Basic 按帧节拍。
- 手动合成路径每轮一次提交：更新 `cleanCanvas` → 上层在剩余预算内准备候选（顺延的层沿用已提交纹理）→ 相位对齐的截止时刻一次提交（画布损伤 + 已完成批次的层 + ULW 挂起的读回损伤）→ 发布受理层的命中。去掉了“墨迹提交后追加一次编辑层提交”的路径。
- 休眠与调试框：最终帧成功提交后休眠，提交失败保留待办；红框＝本帧实际重画的块、绿框＝休眠前最终帧、蓝框＝块的纹理容量边界（蓝色提为 UI3 公共常量）；DComp 画在块纹理内，手动合成画在输出上方；调试显示开关变更处（设置页，一行调用）即时唤醒休眠中的 Draw3。
- 诊断（画布调试开关下汇总）：块的创建／扩容／释放、`cleanCanvas` 生命周期、实际 `Present1` 与上层 `Commit` 次数、块与整批耗时分档、最长顺延；路由日志带 `tx`／`env`／`page`／`viewportRevision`／`generation`，触点代次记 `contactGeneration`。
- 规范（Astra 写、主 Agent 抽查）：`draw3-integration.md` “分层合成”场景、`shapes.md`、`input-and-ink.md`（唯一按下来源、已路由接触不进墨迹准入）、`ui3-render-diagnostics.md`（层调试框）。
- **fix1 的回归修正**：第一轮后 `SF08b`／`SF08c`／`SF21`／`SF22`／`SF28` 时序性失败——旧频率闸门推迟了新快照的首次提交，夹具又在旧命中未撤下时注入下一笔。产品改为：新快照代次跳过动画限频；Clear／Undo 使会话失效后当轮重新发布快照；夹具等待“目标代次的命中受理”或“旧命中退场”。
- **fix2 的根因分析（`--draw3-shape-focus-hidden-test` 间歇失败，S3e 起约 10%）**：
  - 统计：S3d 状态 0／16，S3e-fix1 2／12，S3f-fix1 1／16；失败签名固定为 `SF25`＋两条 `SF28`，失败那次多出约 9 秒（三处各 3 秒的等待超时）。
  - 失败日志显示矩形已画出并打开编辑器，但 SF25 的 resize 没有生效（销毁前仍是 320×240、没有 L2 重建记录）。夹具现在在发 resize 之前等待本矩形最终帧受理、编辑层休眠且 ULW 尾帧排空。
  - 同时确认并修正两个**产品缺口**：(1) 会话结束后、撤下批次受理前，旧命中仍会把 Down 交付给已结束的编辑器——现在申请票据时核对已提交会话与当前会话，会话已结束或被替换则“拒收至终态”，不登记 owner、不交付；(2) 撤下命中的首个批次可能被旧的已准备批次或普通动画预算推迟——现在它可取代旧批次并绕过动画限频与普通光栅预算，在当轮尝试提交（一般动画批次仍按预算与保底）。新增确定性用例 `RunSleepingShapeEditorWithdrawalTest`（同一控制点依次 `Claimed → Rejected → Canvas`）。
  - 夹具的 46 处条件等待统一加了只在超时输出的诊断行（工具、会话与命中代次、候选／已提交版本、休眠、待提交与顺延时长、活动认领数、最近路由、HWND 客户区尺寸与 resize 计数）。
  - **复验**：`--draw3-shape-focus-hidden-test` 40／40 通过，`--shape-editor-native-input-test` 20／20 通过。
- **变异验证**：预算准入去掉画布预留 → `[CompositionClock]` 3 条断言失败（`whole batch waits for every tile and leaves the canvas reserve` 等）。
- **发现但未处理的既有问题（交用户决定）**：生产 ULW 提交会把当前 DIB 尺寸写给同一 HWND，`WM_SIZE` 邮箱只保留最新请求，绘制线程忽略与当前逻辑尺寸相同的请求。因此“窗口刚被要求改成新尺寸、随后又有一帧旧尺寸的 ULW 提交”时，新尺寸会被写回、重建被跳过（ULW 后端、显示器分辨率或 DPI 变化的瞬间仍有帧在提交时才可能触发）。该协议早于第3步；S3e 之后编辑层的收尾帧让隐藏夹具更容易撞上。本次只在夹具里避开，未改全局 ULW 尺寸协议。
- 最终集成待验：书写延迟与改动前对照（输入到提交）、上层最长顺延 ≤ 100 ms、DComp 多块编辑动画的分配与耗时、慢块（不可中断的整批超过一个帧间隔）对下一轮的影响、空闲零唤醒（任务管理器或 ETW）、红／绿／蓝框的实机观感、Win7 Aero／Basic 下的手动时间线。

## S3 最终门禁（2026-12-03，并行通道镜像，源码 = 主仓库快照 `5cc378f1`）

- `InkeysHeadlessTests.exe --no-window` exit 0；`--window-contract-only` 只剩基线既有的 `closing minimized whiteboard clears iconic anchor without restoring canvas`（S4c 改写）。
- 22 项自检全部 exit 0：`--draw3-layers-test`、`--draw3-hidden-test`、`--draw3-shape-focus-hidden-test`、`--shape-editor-native-input-test`、`--draw3-control-fence-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-pan-shift-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-palm-eraser-test`、`--draw3-environment-retarget-test`、`--draw3-renderer-upload-test`、`--draw3-ulw-pipeline-test`、`--draw3-whiteboard-pattern-test`、`--draw3-renderer-pixel-test`、`--page-control-hidden-test`、`--state-mode-production-test`、`--draw3-eraser-hidden-test`、`--ui3-host-offscreen-test`、`--ui3-shape-editor-test`、`--ui3-geometry-attribute-test`。
- S3 的 AC 对照：AC1（DComp 光标移动不重合成画布）✔ 自检；AC3（形状编辑并入画布窗口、SelectionOverlay 删除）✔；AC4（多指与笔速橡皮各块独立、跨档不阻塞）✔ 自检 + Release 实测数据；AC5（休眠与红／绿／蓝框）✔ 自检，观感留实机；AC6（选绘切换、放映页交接不闪旧画面）✔ 回执仍只由画布呈现驱动（自检），观感留实机；AC7／AC8（构建、门禁、BOM＋CRLF）✔。Win7 Aero／Basic、Win7 PU 上的 D2D、Independent Flip 观察、激光抽动数据采集留最终集成。
