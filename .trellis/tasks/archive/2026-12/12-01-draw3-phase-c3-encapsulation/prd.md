# Draw3 阶段 C3：画布与输入封装（为第3步做准备）

## Goal

把 Draw3 整理成可复用的“绘制能力”和“输入能力”，给中期第三步（独立全屏白板、桌面/PPT 与白板分别组织呈现、环境互斥与资源释放）提供接口。本阶段**不改变产品行为**，不重组产品窗口，也不以出现新白板窗口为完成条件。

## 来源资料

- `research/Inkeys3-C3与中期第三步-画布输入窗口和呈现-背景与需求-2026-11-30.md`：主需求（§1 时间边界、§3 C3 封装边界、§8 日志、§9 C3 验收）
- `research/Inkeys-Draw3-与-Drawpad-UI-合并早期调查-2026-11-30.md`：C3 与 `refactoring/drawpad-ui` 合并的约束
- `research/c3-draw-canvas-overlay-current-state.md`、`research/c3-input-measurement-current-state.md`：现状调查（基线 `f2d19371`，附 file:line）
- 前序约定：C1 叠加物分阶段（`archive/2026-11/11-23-draw3-phase-c1-dirty-regions/prd.md`“光标：三处开销的解释与分阶段处理”）；C2 第 10 条“缓存与显示以画布+视口为单位，三处统一封装在 C3 完成”。

## 现状要点

- 三工作区共用一套活动文档，`DrawingController::Run()` 内整槽交换；停放槽是 `Run()` 栈局部（约 1.14 万行、216 个按引用捕获的 lambda）。合成/呈现主干基本不按工作区分叉，渲染相关的工作区判断约 5 处；“当前画布”取法散落（约 42 处 `PageAt(currentPageIndex_)`、58 处 `kDefaultDeviceKey`）。
- 内容/历史身份 = workspace GUID + 页 GUID + `DeviceKey`（生产恒 0），不含 HWND/显示器；但“一控制器 = 一 HWND = 一 renderer = 一活动文档”是结构绑定，控制器直接写全局形状快照。
- 叠加物已在帧内逐项登记（`FrameOverlayItem`），但只是 `Run()` 局部数据，无对外类型；只画进 backbuffer，不进 L0/L1/L2、热前像、概览、历史；激光笔尖与激光主体已分开。
- 呈现端 `TransparentPresentationController::Present` 只提交已合成的 backbuffer。
- 四种完成状态已有落点（`PublishState`/`appliedProductRevision`、`CommandResult`、`commandProcessed`/`contentRevision`、`ShownFrameKey`/`ConfirmShownFrame`）。
- 输入：`ContactSnapshot` 已在生产者侧带位置、接触尺寸、单位、笔压，但不区分 E 与 `rcContactRaw` 回退，`rawContactSize` 单位随路径变；RTS 绑单 HWND 且有进程全局；WM_POINTER 解码嵌在 `WindowController` 私有成员中。没有 OOBE；手掌橡皮设置页无实时测量；设置窗口指针输入只在 `drawpad-ui` 分支。

## Requirements

### R1 绘制：统一“画布＋视口”（C3b）
- 渲染路径每帧从一处“当前画布视图”取内容身份、视口、raster key、背景种类、可平移、选择态输出，替换散落取法与约 5 处工作区开关。
- L0/L1/L2 仍是 Draw3 内部语义，不拆成通用透明图层；橡皮只擦目标画布墨迹。
- **用户决定（2026-12-01）：只统一绘制路径**；文档槽仍留在 `Run()`，持久化、恢复、场景切换、输入准入的工作区判断不动，搬出留给第三步。
- 覆盖边界（2026-12-01 终审）：5 处工作区开关，以及帧合成、呈现、平移规划与锚点、概览占位与淡出、可见区恢复、写前补齐、后停缓存、空闲概览中的当前页/画布取法，都改由 `resolveCanvasFrameView()` 提供。历史与命令路径、缓存驱逐等维护路径、写视口的 `beginViewportRefresh`、`Run()` 之外的成员函数仍保留各自取法，与原先等价，第三步搬出文档槽时收口。

### R2 叠加物：范围与绘制入口（C3a）
- 对外类型描述本帧叠加物（光标、激光笔尖、调试标记）的种类、范围、是否重画，并提供绘制入口；呈现端能拿到这份描述，现有后端仍画入 backbuffer，第三步可改画独立表面。
- 激光主体、粒子、光波、清屏碎裂、调试板与墨迹交错，属画布合成内容，不入列；激光可见性与清除语义不变。
- 叠加物不进入热前像、页面历史、概览。

### R3 产品边界与身份（C3c）
- 运行快照提供不含 HWND 的内容身份和画布视图修订；形状 UI 快照沿用已有的 `ShapeUiIdentity`（不含 HWND），不加视图修订（design §3.4）。
- 保留 `Draw3.Product.h`、`Draw3.Bridge.h`、形状交互回调现有签名与未使用 API；四种完成状态写成边界合同。
- DComp/Win7Dwm 选绘交接、ULW 选择态穿透、白板选择态平移、PPT 就绪、形状编辑、教学安全模式不回退。

### R4 输入测量会话（C3d）
- **用户决定（2026-12-01）：只交付能力和测试**，真实 OOBE/手掌橡皮设置页在两分支合并后另开任务接入。
- 可绑定调用方 HWND 的独立测量会话：自有协调器，不启动 Draw3 绘制、不建墨迹、不改产品工具、不生成历史；样本给位置（标明坐标系）、接触尺寸及单位与路径（E / `rcContactRaw` 回退 / 未报告 / RTS 换算或无效）、原始尺寸及单位、可选笔压（未报告不当零）。
- 复用 RTS/WM_POINTER 既有采集与换算；后端按现有配置解析；不改后端选择、触控板导航或断触接续匹配；产品手掌/速度橡皮行为不变。
- 关闭、失焦或取消后注销并排空在途事件，不向真实画布送出落笔。
- 语义细化（2026-12-01 终审）：`Cancel()`（失焦、取消时由宿主调用）立即停止报告全部已落下的接触（含尚未读取的），不再产生样本；这些接触由会话自己的协调器保留到后端终态、同 ID 再落下或 `Stop()`，从不进入产品协调器。`Stop()` 注销：关准入、停生产者、把在途接触关闭为 Cancelled 并排空、解除附着与重置；未证明停产时返回 `complete=false` 可重试。目标窗口 `WM_DESTROY` 自动 `Stop()`。
- 红外占位小值判无效不在 C3（沿用 C2.1 决定）。

### R5 诊断
- 现有事件级诊断补充视图修订、内容身份、呈现后端、提交结果分类；测量会话开始/结束各一条日志。不加逐帧/逐包普通日志，不阻塞热路径。
- 调整（2026-12-01，C3c）：叠加物计数不写入事件日志，保留在呈现端只读摘要 `LastFrameOverlaySummary()`；身份变化写 `[Draw3Diag][canvas-view]` 一行（见 design §3.4）。
- 调整（2026-12-01，终审）：`[Draw3Diag][present]` 事件行加 `canvasView=` 与身份日志对齐；呈现结果分类沿用既有的 success/recovery/failure 与各自的设备恢复、上屏确认日志，C3 不新增“主动放弃”等分类（避免增加日常日志量），留给第三步按需要补。

## 约束

- 最小修改；不碰 `Bar.*`、`SelectionOverlay.cpp`、`Whiteboard.cpp`、`Other.Config.cpp`、`Setting.Controls.cpp`；`IdtMain.cpp` 只加自检注册行。
- 源文件 UTF-8 BOM + CRLF；`InkeysRepo.sln` `Debug|ARM64`；Win7 SP1 兼容不变。
- 分工（用户确认）：Claude 写代码、修复与自审；Codex `gpt-6.2-sol` High 只读审查；Astra、fast 不可用。

## Out of Scope

- 重组产品窗口、新建白板合成树、复制 UI3 主栏；把叠加物真正拆到独立表面；窗口置顶、任务栏、环境互斥与资源释放（第三步）。
- 把文档槽搬出 `Run()`；消除 Host 单例与全局形状快照。
- 板中板、跨屏/多窗口绘图、缩放交互；UInk 格式改动。
- 真实测量 UI 页面；红外占位小值判定；C1 转入的橡皮光标跨档烘焙尖峰与激光抽动（第三步）。

## Acceptance Criteria

- [x] AC1：三个工作区行为不变——基线门禁（见 `implement.md` §0）无新增失败，含 hidden test DComp/ULW 两轮、PPT 系列、白板存储、平移与缓存系列。（2026-12-01：基线门禁无新增失败；hidden test 与基线同样在第一轮以 0xE143001D 提前退出，其后的 DComp/ULW、工作区与选择态轮次在基线与 C3 上都无执行证据，见 research/final-review-20261201.md）
- [x] AC2：叠加物通过新类型与入口绘制，像素与脏区不变；呈现端 `Present` 能拿到本帧叠加物；新增用例确认叠加物不进热前像/概览/历史。
- [x] AC3：渲染路径只从“当前画布视图”取当前画布与工作区相关开关；`ResolveCanvasFrameTraits` 的 headless 用例覆盖全组合并与原判断一致。（覆盖边界见 R1“覆盖边界”）
- [x] AC4：运行快照带内容身份与视图修订，切工作区/翻页后与控制器内部一致；形状 UI 快照沿用已有 `ShapeUiIdentity`（工作区、页 ID、页序号，不含 HWND），不加视图修订（design §3.4）；四态合同写入 spec。
- [x] AC5：测量会话在无界面用例中正确给出位置、接触尺寸、单位、路径与缺失值；`Stop` 时已读取的在途接触以 Cancelled 结束并回收，未读取的在途落下丢弃到终态（计入丢弃数、无样本）；`Cancel` 后旧接触不再产生样本，新接触照常测量。
- [x] AC6：测量会话自建协调器与生产者，结构上不接触产品 Host 的协调器；`--draw3-contact-measurement-test` 在另一窗口同时运行产品式 RTS 实例与协调器，测量会话启动、停止、重启后它仍在运行且收到零个事件。（2026-12-01 调整：自检无法注入真实触摸，真实叠窗下的系统命中路由与“产品画布零落笔”留实机验证，见 AC8。）
- [x] AC7：`InkeysRepo.sln` `Debug|ARM64` 完整构建通过；`git diff --check` 干净；每个子阶段经 Codex 审查后单独提交。
- [x] AC8：父任务地图登记 C3 状态与最终集成待验项（Win7 RTS、WM_POINTER 真实路径、RTS 与上层窗口并存命中及测量时产品画布零落笔、红外测量值、三后端像素）。
