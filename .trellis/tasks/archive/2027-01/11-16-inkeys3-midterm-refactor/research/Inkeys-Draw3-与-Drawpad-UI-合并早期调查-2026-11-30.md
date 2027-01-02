# Inkeys3：Draw3 与 Drawpad UI 合并早期调查

调查日期：2026-11-30  
用途：在 `refactoring/drawpad-ui` 完成组件库、`refactoring/draw` 完成 C3 Draw3 封装后，作为合并前复查和集成验收的参考。本文记录的是调查时的快照，不是最终冲突清单。

## 结论

**建议以 `drawpad-ui` 的 UI3 宿主和组件库结构为基底，把 `draw` 新增的行为接到这些结构里，而不是按文件选一边。** 主栏绘制、按钮状态、形状浮层与白板是最需要两边提前对齐的地方。最大的一处文本冲突看起来有上千行，但 Draw 侧真正需要迁过去的是少量帧故障处理，不需要在两套大段绘制代码之间择一保留。

这次合并先以**保住两分支已交付的行为**为目标。C3 是后续第 3 步的准备，不等同于多画布与窗口架构改造；不要在解决分支冲突的同时推进后者。

## 预演基线与结果

| 对象 | 调查快照 |
| --- | --- |
| `refactoring/draw` | `0f68974cb7b4d017217117770e810dfcb72daa9e` |
| `refactoring/drawpad-ui` | `64fceec97997c1dbfb67880118a866ed779c2f5a` |
| 共同基点 | `7047db9419e85e37aaf497297dafa0d6d64b1b5d` |

- Git 三方合并预演：**15 个冲突文件，其中 9 个是代码或测试，6 个是 Trellis 规范、任务元数据或记录**。以 UI 为基底和反向预演，冲突文件名单相同。
- 另将 UI 工作区当时 **20 个已跟踪改动、2 个未跟踪新源码**放入隔离索引及对象目录，排除未提交的 Trellis 内容再次预演。冲突名单没有变化，但改动进一步搬移了主栏绘制内容。两个新源码是 `Bar.DrawAttribute.cpp` 和 `Bar.DrawAttribute.cppm`；正式收尾时要与工程注册一同纳入版本控制。
- 已提交的 UI 代码有分尺寸主栏预设、固定成员的属性面板列表及真实面板换序。调查时，设置页预览中的橡皮和绘制属性面板已有在途实现及测试源码，**形状属性面板仍未完成接入**，不能以代码存在代替验收。Draw 侧 **C3 尚未实现**；本地 C2.3 S1 只有计划，没有未提交的生产源码。

## 已复现的代码和测试冲突

| 文件 | 两侧差异与建议解法 |
| --- | --- |
| `Bar.RenderLoop.cpp` | UI 提取了 `DrawMainBarContent` 等共享绘制入口，并采用 UI3 帧事务；Draw 在旧路径加入教学安全模式的失败计时。保留 UI 绘制、脏区和事务，把 Draw 的记账迁到新事务：**真正提交成功才清失败计时；主动延后或放弃不算成功也不算失败；共享设备丢失单独走设备恢复计数**。注销时也要清掉该宿主的失败状态。 |
| `Bar.Button.cpp` | 将 Draw 新规则补进 UI 的 `ResolveMainBarPresentation`，让真实主栏和预览继续共用。仅有激光时算有可见内容，不能折叠为无内容主栏，但“清空墨迹”不应清激光。Freeze API 不可用时按原布局保留按钮、禁用操作；不要把“是否支持”混入决定可见性的“是否可用”。 |
| `SelectionOverlay.cpp` | 保留 UI 的帧目标与宿主所有权、输入注册和注销顺序；移植 Draw 的失败分类、成功清除和跨线程场景访问保障。**预演中冲突标记之外还有对 `Bar.PresentDecision.h` 的引用，但该头文件已被 UI 迁成模块**；手工消掉标记并不能修掉所有陈旧引用。 |
| `Whiteboard.cpp` | 以 UI 的帧事务框架为底，保留 Draw 的真实提交失败计数，以及提交之后复核 Freeze 表面仍是同一个表面的行为；表面被替换、设备丢失和提交 API 真实失败不应混为一类。白板背景仍要跟随 Draw3 发布的视口。 |
| `IdtMain.cpp` | 按 UI 侧的新模块和宿主入口整理引用，不要把已迁移的 `Bar.Presentation.Source.h`、`Bar.InteractionWorker.h` 或 `StartupPlacement.h` 原样恢复。另一边要保留 Draw3 启停、诊断、教学安全模式接线，以及两侧的独立测试入口。 |
| `Other.Config.cpp` | 合并两套配置行为：Draw 的旧呈现、输入、渲染加速设置迁移及退役键清理；UI 的紧凑布局和面板列表启动期修复。尤其要保留布局注册前那次写回对缺失或格式错误字段的保护，不要先写成默认值、再让初始化以为原迁移已经完成。 |
| `Setting.Controls.cpp` | 保留 UI 的 `Setting.Scroll.h` 依赖及触笔、触摸滚动消费、重置和惯性状态。冲突虽小，不能按空块直接解决。 |
| `InkeysHeadlessTests/animation_tests.cpp` | 保留 Draw 的 `--fatal-watchdog-only` 和 UI 的 `--visual-dirty-only`，不要用一个测试入口覆盖另一个。 |
| `InkeysHeadlessTests/setting_design_tests.cpp` | Draw 和 UI 对启动预览、入场动画的页面归属不同；UI 另有界面尺寸条目。对照最终实际页面调整断言，两类功能都应保留。 |

其余 6 处是 Trellis 冲突：3 份规范、中期重构任务的 PRD 与元数据、工作区索引。后续合并中期路线时按内容合并两侧的交付状态和待验项，不以一侧的整份记录覆盖另一侧。本次调查没有创建或更新 Trellis 任务。

## Git 未报冲突也要检查的地方

- **宿主、输入、就绪与上屏。** `IdtState.cpp`、`PageControl.cpp`、`RenderPipeline.cpp` 在当前快照可自动合并，但必须核对模式和工具发布、回调注销、输入接管、设备恢复和上屏回执。PPT 页码就绪、画布就绪和实际成功上屏不能合并成一个信号。DComp/Win7Dwm 选绘交接应确认目标窗上屏后再退旧窗；主 ULW 选择态穿透、白板选择态可平移等现有行为应保留。设置窗口的本地触摸／触笔滚动，也不要跟 Draw3 的画布输入路径一起搬迁。
- **组件预览不能操作真实绘制会话。** 预览已有自己的按钮实例和动作，但仍有全局状态读取：内容层调用 `GetStateModeSnapshot()`，在途绘制面板调用 `ReadPenWidthContext()`。建议把需要的样式和笔宽上下文作为显式宿主输入。形状面板可以复用分类、布局、测字和视觉，不能复用真实形状对象编辑器；后者会调用 `PublishShapeUiAction()`、读取 `ProductShapeUiSnapshot()`，并经选择浮层绑定真实窗口与输入生命周期。
- **配置、模块、资源和翻译。** `.vcxproj`、`.vcxproj.filters`、无界面测试项目及 i18n 文件能自动合并，不等于可构建。检查新增 `.cppm` 与实现文件成对注册、着色器从干净环境生成并嵌入资源、测试模块未丢。当前预演中 20 份语言文件的键集合、生成头和基准快照在结构上对齐，合并结果共有 **1,137 个键**；未验证翻译质量。最终应以合并后的 `zh-CN.jsonc` 为主源，保留双方各语言译文，重新核对 `IdtI18nKeys.g.h` 和 `Scripts/i18n.zh-CN.snapshot.jsonc`，不要整文件择边。

## 两个分支的合并前准备

### `refactoring/drawpad-ui`

1. 收尾组件页属性面板编辑，尤其是形状分类面板预览。保持主栏和设置预览共用策略、布局和视觉，状态由各自宿主提供；真实画布的形状快照、编辑命令、HWND 和浮层生命周期留在生产路径。
2. 给共享主栏策略保留区分“有墨迹／激光可见”和“Freeze 可见条件／Freeze 受支持”的输入，不让组件依赖 Draw3 内部类型或全局状态。
3. 合并前确认大／紧凑尺寸各自的 A1/A2 和共享 B1/More、面板列表换序与重启保留、拖放取消、设置页触屏或触笔滚动均有可复查的用例。核对新源码和工程项是否一起提交。

### `refactoring/draw`

1. C3 优先在 Draw3 内部封装。兼容保留 `Draw3.Product.h`、`Draw3.Bridge.h`、形状交互回调等外部入口；如果确实要改签名，用薄适配跨过这次合并。调用方要继续区分状态发布、命令是否受理、应用结果和实际成功上屏。
2. 现有路线已明确 C3 要描述光标、激光等叠加物的范围与绘制入口；不要在同一批次提前重组多画布、窗口所有权或将叠加物拆成独立呈现表面。暂时保持 WindowService 管窗口、Draw3 管绘制和呈现的边界。
3. C2.3（若先做）与 C3 的文件搬迁分开验证，便于定位输入回归。保住已交付的 C2 冷页概览和逐块补齐、增量平移、历史语义，以及 C2.1 触摸面积公式 E 和 C2.2 输入诊断。不要把 C2.2 误当作已更改触点接续匹配。

## 两边收尾后的集成建议

1. 按现有路线，以 `drawpad-ui` 为起点建立独立集成分支；两边交付后重新固定两端提交和共同基点，再跑一次三方预演。优先处理 UI3 帧事务、主栏共享策略与 Draw3 宿主接口，然后处理设置与生成产物。
2. 用 `InkeysRepo.sln` 的 **Debug | ARM64** 做干净构建，再跑双方无界面用例：UI3 离屏宿主／视觉脏区、组件布局／拖放、教学安全模式、Draw3 冷页与平移、PPT 就绪与提交失败。不要因为合并成功、单分支通过或编译通过而省掉另一侧用例。
3. 实机优先检查：组件布局排序重启后保留；形状浮层打开、关闭与选绘切换不闪烁；白板冷翻页和平移时背景一致；PPT 页切换不会提前退旧窗；教学安全模式不误判、真实故障能触发保护且墨迹可恢复。Win7、WM_POINTER 和其他已登记的平台待验项仍应留在最终集成清单中。

### 证据定位（路径以仓库根目录为基准）

- Draw 提交态：`Inkeys/Inkeys/UI/Bar/Bar.Button.cpp:999–1060`（可见内容、Freeze），`Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp:9371–9373,12284–12307`（故障记账），`Inkeys/IdtMain.cpp:4265–4274`（白板视口转发）。
- UI 提交态：`Inkeys/Inkeys/UI/Bar/Bar.MainContent.cpp:24–59`（共享按钮策略），`Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp:7548,9587,11843–11935`（共享绘制和事务），`Inkeys/Inkeys/UI/UI3/UI3.Host.cppm:105–187`（帧提交与放弃）。
- 形状生产边界：`Inkeys/Inkeys/UI/Bar/Bar.ShapeEditor.cpp:515–546`；UI 在途预览读取：`Inkeys/Inkeys/UI/Bar/Bar.ContentInstance.cpp:2100`、`Inkeys/Inkeys/UI/Setting/Setting.ComponentEditor.cpp:397`（在途行号仅供定位）。
- C3 叠加物方向：`.trellis/tasks/archive/2026-11/11-23-draw3-phase-c1-dirty-regions/prd.md:231–250`；当前私有实现见 `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp:8502–8524`。

**调查边界：** 本文基于本地隔离 Git 预演和静态代码核对。预演未写入实际工作区、索引或分支；未创建 Trellis 任务，未拉取远端，未编译、执行测试或启动 GUI。未来 C3 和剩余组件库改动的具体冲突需以完成后的提交重新确认。
