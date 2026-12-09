# 开工前调查复核与待裁定事项（B–F）

日期：2026-12-07。基线 HEAD `8ac6bcd4`，源码无改动。

## 1. 过程

1. 四路调查（Claude，只读）产出：
   - B `12-06-surface-b-visual-feedback/research/b0-feedback-inventory.md`
   - C `12-06-surface-c-whiteboard-bar/research/c0-external-split.md`
   - D `12-06-surface-d-pagers/research/d0-pager-mapping.md`
   - E `12-06-surface-e-shape-editor/research/e0-editor-members.md`
   - F `12-06-surface-f-preview/research/f0-preview-mapping.md`
2. 两路独立复核：
   - Codex `gpt-6.2-sol` high、`service_tier=default`、只读，结论“修订后可作为开工依据”。报告不进仓库，原文在 `%TEMP%\inkeys-codex\surface\review-prestart-report.md`。
   - 四路 Claude 对抗式核实：Draw3 受理、B 时序、翻页与光照、E/F/C 杂项。
3. 主 Agent 对有分歧的点亲自读码裁断（见 §2.1）。

本文件是权威汇总。五份调查文档中与本文件冲突的地方以本文件为准，各文档末尾已加“复核更正”指引。

## 2. 跨子任务统一合同（已按代码与规范定下，不需裁定）

### 2.1 Draw3 图层块的确认点（C、D、E 共用；若用户在 Q-C1 选乙则作废）

- 规则：块的**像素损伤在光栅成功（`DrawEnded`）时确认**，即 `CompleteAttempt(成功)` 后 `Accept(rev)`；层表拒收、取消、合并、冻结、设备丢失都由 Draw3 的 carry 与 `retry_` 重建补画。**命中、面板、取色器等几何在层表受理时提交**（主栏块的 `AcceptHitLayout`、翻页块的 `AcceptHitLayout` 与面板 `PanelState::CommitPresented`、编辑器块的 `SyncCommitted`），与像素确认拆开，不复用 `acceptRenderedFrame` 布尔参数。
- 读码依据：
  - `Draw3.TransparentPresentation.cpp:1572–1579` 的注释写明“UI 侧可能已按光栅确认损伤，屏上仍是旧内容……carry”，现行合同本来如此，主栏块现在就是按光栅确认（`Draw3.WhiteboardControlsHost.cpp:646–656`）。
  - `beginControlsBatch` 之后重新计算 `dirty`，其中包含 `RasterCarryPending`（3541–3546）。
  - `CancelPreparedLayerWork` 不清除块的 `redraw`（3446–3465），`redraw` 只在 `Submit` 受理时清除（`PresentationLayers.h:408`）。
  - 拒收时设 `retry_`，此时 `LayerChanged` 恒真、整层重建（`PresentationLayers.h:180–191`）。
- Codex 的不同意见及处理：它主张“按层表提交成功确认”，理由是 carry 有条件、只维护像素。读码结论是：命中、面板几何本来就在受理时提交，按上面的拆法不受影响；carry 的条件（块可见、局部、未结清损伤）在下列补充合同下都成立。代价对比：改为按受理确认，需要给管线加“已光栅待受理”的多代状态或在途禁开新计划，与 A 的 §7.1 冲突。
- **必须补写的合同**（写入 `ui3-layers.md` §7.1 与 `whiteboard.md`）：
  1. Draw3 图层宿主每次 `BeginBatch` 都给出能画**当前全状态**的绘制回调；管线无计划时损伤为空，但回调照给。
  2. 取消预绘候选后，生产者必须重新申请批次（`redraw` 或 C 的 `advanceRequested` 不随取消清零）。
  3. 所有终态都要收尾打开的计划：
     - 容量解析失败（3544–3545）与前块失败 `break`（3592）时，由 `Discard` 无条件 `Reject`（过期修订会被忽略）；
     - 没有打开的计划，或本帧没有实际光栅时，`DrawEnded` 不产生副作用（编辑器的 `shapeDrawEnded` 在 DComp 就地路径与是否光栅无关，3649–3650）。
  4. 设备代次变化要在开计划之前交给管线（e0 原写法会在开计划后 `Retain`，导致计划作废）。
  5. 编辑器块从整块改为局部之后，同样由 carry 覆盖。画布原点变化（`.inl:203–205`）属于块坐标变化，走整块，不能当作空计划。

### 2.2 调试框

- `SurfacePresenterCaps` 增加 `bool ownsDebugOverlay = false;`，只由 Draw3 图层适配器声明为 `true`。
- 宿主一律传真实的 `debugEnabled`。管线在该能力位下视调试为关：不刷新、不重涂、不出框、覆盖层记为空，但照常维护末帧锁存并给出 `finalCommitted`。
- ULW（桌面、PPT 翻页）与预览纹理保持 `false`：框的范围由管线给出，宿主用 `UI3::StrokeDebugFrames` 描边。
- e0 E-7 的“传 `debugEnabled=false`”作废。
- 白板三块的末帧由各自管线独立锁存（待 Q-D3 确认）。删除宿主的联合 `final` 与自记 `lastDamage`（`WhiteboardControlsHost.cpp:597–620`）。

### 2.3 订阅者光照（D、E 共用一个 UI3 函数）

- UI3 `:Renderer` 只新增一个订阅者阶段，负责读光照域、处理修订与映射变化、比较主光与点光、处理开关；映射或总开关变化时整块。
- 损伤统一定义为“**可见面板 ∩ 光照影响圆**”，取旧与新的并，主光、点光按各自是否变化计入。这是两份现有算法（翻页按边框带、编辑器按外框带后整块）的超集，像素安全。
- 读码发现翻页面板内的选中按钮也有点光描边（`Bar.Scene.cpp:378–380`、`UI3.Button.cpp:187`），现有边框带可能漏刷。D 开工先补“点光扫过翻页按钮，局部累积=整块”的用例确认。
- d0 R-05 的“与现有 `RefreshLighting` 逐条一致”作废。唤醒目标同步改用面板范围。

### 2.4 呈现能力按实例声明

- `BarRenderLoopState` 构造时传入 `SurfacePresenterCaps`：桌面 `{keepAlivePixel=true}`，宿主图 `{ownsDebugOverlay=true}`（c0 C-03）。
- 仓库里不存在 `UlwPresenter`、`Draw3TilePresenter`、`SurfaceLighting` 类型。适配器落地为“能力声明 + 现有提交代码”，不新建类（d0 D-02）；父 `design.md` §1 的适配器表按此修订。

### 2.5 其他已定写法（摘要，细节见各文档与 §5 更正）

- **B**：
  - 每控件一个原子请求（序号、离开方式、按下位），按序号重放最后一条操作。
  - 增加原子的 `LeaveAndPress`，消除按下续接的一帧中间态。
  - 核心放在 `UI3.Interaction.cppm`（headless 可测，需补 `#include <atomic>`）。
  - `ColorPicker` 内部改为对账；与独立目标共用同一组视觉时，帧内顺序要固定。
  - 白板快照补 `forcedOverflow`，列表标识改为三值。
  - 删除 6 个形状悬停遗留字段。
  - `--ui3-input-worker-test` 断言改读请求位，并加入门禁。
  - 翻页 `Scene` 的按下续接需要序号语义（同一目标抬起再按下被同一帧消费）。
- **C**：
  - 宿主分支按 §7.1 调用顺序：`MarkLighting` 移到 `Classify` 之前；删除自更新锁存 7533。
  - `DrawEnded(0,S_FALSE)` 立即做空批次收尾，删除 `FinishSkippedBar`，保留 `Discard` 的 `E_FAIL` 收尾。
  - `advanceRequested` 的清除点：`BeginBatch` 首行（在 `frozen` 判断之前）、`stageControls` 冻结分支、`Prepare` 冻结分支、hidden 取消处。准入估算沿用可见性过滤。
  - 删除非宿主外部帧分支，`CheckExternalFrames` 迁到宿主路径（`MultiTarget` 本来就走宿主，父审计这一条有误）。
  - 修 R1 后用离屏矩阵逐类覆盖快照变化，防止暴露缺登记的变化。
- **D**：
  - 管线放在场景 `Impl` 内（PPT 与白板共用）；移动或重置点共 5 处（5346、5440、6708、6802、6815）。
  - 登记表有损伤时先 `MarkChanged(翻页成员键)` 再 `Classify`（否则动画帧全部整块）。
  - 不变量：开帧前的推进与 `Render` 使用同一 `frameTime`，开帧期间只允许 `RequireFull`。
  - 抽出 `PresentPageFrame`，生产与离屏回调共用。
  - 门禁追加 `--bar-eraser-offscreen-test` 与 `--ui3-golden-dump`（5 个 page 场景必须 OK，不能 SKIP）。
- **E**：
  - 只需要一个 Draw3 适配器（桌面与白板编辑器都走图层，唯一的生产声明在 `.inl:279`）。
  - 生产中的整块写法在 `Draw3.ShapeEditorLayer.inl:211–217`；`TransparentPresentation.cpp:6534–6590` 是测试。
  - **`Draw` 会改写视觉对象**（`Bar.ShapeEditor.cpp:1896–1903`、`2043–2047`），E1 先把这些写入前移到准备阶段，否则纯度检查失败、采样滞后一帧。
- **F**：
  - 纹理是 RT 兼 SRV，内容跨帧保留，局部更新可行；`Texture::Ensure` 要区分新建和复用，新建纹理要作为计划输入在开帧前报告。
  - `Suspend()` 也要改为写状态。
  - 空计划也要发布命中几何。
  - 预览改由管线给出调试框，用 `StrokeDebugFrames` 描边。
  - 交互协程中的预览分支（`Bar.Interaction.cpp:9059–9147`）先核实生产不可达，再删除。

## 3. 需要用户裁定（每项附推荐；两路复核的倾向一并列出）

| 编号 | 问题 | 选项 | 推荐 | 复核倾向 |
| --- | --- | --- | --- | --- |
| Q-B1 | 桌面悬停对账时机：实时调度下，帧首读取可能比旧闭包**早一帧**（不会晚），确定性测试中逐帧一致 | A 帧首读取，悬停提示来源也并入，`QueueInteractionVisualFeedback` 整体删除；B 在旧取出边界锁存请求，时序与旧路径完全相同，但保留控制任务通道 | A | Claude 核实：A；Codex：B |
| Q-B2 | 桌面已有缺陷：`forcedOverflow` 按钮的悬停提示不可达 | 只记录不修；在 B 补快照列表时一并修（属于行为变化） | 只记录 | — |
| Q-C1 | Draw3 图层块（白板主栏、白板翻页、形状编辑器）的确认点（§2.1） | 甲 光栅成功即确认，几何在受理时提交，零合同扩展；乙 层表提交成功才确认，需扩展 A 的管线合同（多代或在途禁开新计划） | 甲 | Claude 核实：甲；Codex：乙；主 Agent 读码：甲 |
| Q-C2 | 白板尺寸档切换：原 C-R2 要求“与桌面同一路径（含动画）”，但白板换档是定格帧、没有主按钮，动画看不见 | 甲 共用入口、保持定格，由 worker 收起附属面板；乙 白板也做尺寸动画（需搬显示过渡，超出 C） | 甲 | 一致：甲 |
| Q-D1 | PPT 翻页像素的受理时机：现为窗口回执时，ULW 成功时像素已上屏 | A ULW 成功即受理，回执只确认命中、窗口、拖动和页 ACK，需改写 4 条旧断言（意图不变）；B 保留回执受理（超出 §7.1，D 要等扩展） | A | 一致：A |
| Q-D2 | 失败退避两套：PageControl 时间退避（0、0、100、200、400 ms，上限实为 400）与 UI3 帧计数退避 | A 提交阶段改用 UI3 帧计数退避，布局阶段与 `window-receipt` 保留时间退避；B 全保留；C 全改 UI3 | A | 一致：A |
| Q-D3 | 白板三块的末帧（绿框） | A 每块独立锁存，已静止的块不等其他块；B 保留三块联合判定（宿主继续写覆盖层规则） | A | 一致：A |
| Q-D4 | 统一后的可观察差异。调试关闭时不可见，但每段活动结束会多一轮 1 px ULW 及窗口候选/回执/页 ACK，白板多一个空批次。调试开启时：保活帧显示 8 px 红框，开关刷新帧标整窗，绿框按块出现 | 接受（记为预期差异，并核对计数类用例）；不接受（需要为翻页保留特例，违反单一实现） | 接受 | 一致：接受 |
| Q-E1 | 测试专用的非图层编辑器绘制路径（`Bar.ShapeEditor.cpp:2693–2753`，以及 1537、1565–1576、1956–1963、2444、2618、3493），只被 7 个 golden 场景和离屏测试使用，不含出帧分类，但含一条只在测试路径生效的尺寸滞后规则 | 1 保留为绘制基线，在 §7 存量分叉表中登记；2 golden 改走生产图层路径后删除，7 个 golden 基线需重做并由用户确认 | 2（符合“测试只走生产路径”硬约束） | Claude 核实：1；Codex：2 |
| Q-F1 | 预览光照改用桌面主栏规则：边缘光默认开，绘制面板收起时 Pen 模式与 Shape 模式的主光会从中性变成笔色或图形色，开合面板不再有换色淡入淡出 | 1 采用桌面规则，共享入口接受工具快照（含激光映射与 Shape 取色），桌面两处调用点一并改用；2 给共享函数加“预览模式”参数（违反 §7）；3 预览只留点光 | 1 | 一致：1 |
| Q-F1b | 选 1 时预览 Shape 模式的颜色来源（沙盒目前没有图形颜色） | 沙盒新增图形颜色（初值取桌面默认）；用沙盒软笔色；用主题强调色 | 沙盒新增图形颜色 | — |
| Q-F2 | 预览局部重画需要成员登记，但桌面登记绑在桌面状态上 | 1 抽成以部件为参数的共享入口：F1a 主栏/More/形状/橡皮（加参数，风险低），F1b 绘制属性登记改为按共享绘制输入采样（约 490 行桌面代码重写，单独门禁与复审）；2 预览只支持整块（违反 F-R4 与父验收）；3 预览自写登记（违反 §7） | 1 | 一致：1 |
| Q-X1 | 范围外发现：白板重发快照修好后“0 光栅”，但每次鼠标移动仍有一次无光栅的 DComp 提交（命中版本每批递增） | 只记录，另开任务；纳入 C | 只记录 | — |

## 4. 工作量与流程影响

- C、D、E 的变异点都不在 headless 工程里，每项变异都要构建整个解决方案再跑对应产品自检，约 10 分钟一项（A 为 2.6 分钟），需要新写变异脚本。
- F 增加 F1a、F1b（F1b 的等价风险最高，单独复审）；E 增加“`Draw` 写入前移”；D 增加订阅者光照函数和 `PresentPageFrame` 抽取。
- 门禁追加：B 加 `--ui3-input-worker-test`；D 加 `--bar-eraser-offscreen-test`、`--ui3-golden-dump`。`--page-control-hidden-test` 与 `--draw3-layers-test` 会创建隐藏窗口，不算纯离屏。
- 父 handoff §5 的“D：PageControl 只迁了调试框状态”与事实相反（A 没有迁移 PageControl），修订为“PageControl 未迁移，调试框状态由 D 一并迁入”。

## 5. 对五份调查文档的更正摘要

- c0：“冻结时跳过 Accept”应为“冻结时仍调用 Accept，但 frozen 分支只撤下命中版本”；停放期间能否继续准备要先看环境事务与恢复条件；C-04 采用 §2.2。
- d0：
  - R-05 按 §2.3 改；R-06/Q-D2 的退避序列最大为 400 ms，`window-receipt` 归宿主时间退避；
  - D-04 中“必须”改为“宜”，移动点为 5 处；
  - D-07 补“多一轮候选/回执/页 ACK、多一个空批次”；
  - 补“登记表损伤先 `MarkChanged`”与“开帧期间不写跟踪器”两条。
- e0：E-3 按 §2.1 改为光栅确认，`SyncCommitted` 只提交几何；E-7 按 §2.2；E-4 按 §2.3；E-5 补 `Draw` 改写视觉对象的约束；E-Q1 清单补 2444、2618、3493，行号更正为 1565–1576、1956–1963。
- f0：F-Q1 的差异应为 4 处画面差异加 1 处无画面差异，另补光标来源（预览接受触摸和笔）、激光与 Shape 取色在桌面调用方的两处复制；`preview.match.*` 实际开着边缘光，基准可能受影响，需实跑；F-Q2 的登记函数要加 `pressed/lifted/returning/returnOpacity` 参数；补 `Suspend()` 与纹理新建先于计划。
- b0：§3.7 的重建描述更正为三种情况（尺寸档或布局变化时单实例按钮复用、设备丢失不重建、白板重进时整体换新），并更正“布局外的当前悬停按钮仍会收到 Stop”这一前提；“必须 64 位字”应为“需要序号、离开方式、按下位，打包方式任选”。

## 6. 裁定结果（2026-12-07）

用户：§3 全部 13 项**按推荐**（Q-B1 A、Q-B2 只记录、Q-C1 甲、Q-C2 甲、Q-D1 A、Q-D2 A、Q-D3 A、Q-D4 接受、Q-E1 选 2 删除并迁 golden、Q-F1 选 1、Q-F1b 沙盒新增图形颜色、Q-F2 选 1（F1a+F1b）、Q-X1 只记录）。同时批准 B–F 与父收尾开工；提交统一放到最后（1Password 签名需用户在场）；子代理最多 4 个。
