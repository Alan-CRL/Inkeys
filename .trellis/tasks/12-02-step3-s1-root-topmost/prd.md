# 第3步 S1：只抬根置顶与全屏策略

## Goal

在现有窗口结构上落实 11-30 需求 §6 的强制规则“只抬升当前环境的根窗口”：去掉逐窗 `HWND_TOP`、全局 Z 序连续性复核和以层级读回为条件的启动门槛，让 Wine 等环境不再因严格复核阻止 Draw3 Host 启动；同时补齐根窗置顶失败日志和一次性窗口快照（11-30 §8 Window 行）。S4 新建白板窗口后沿用同一规则。

## 来源

- 父任务 `12-02-midterm-step3-whiteboard-window/prd.md`（11-30 需求 §6、§7“PPT 或其他应用：外窗插在画布与主栏之间”、§8）。
- 现状调查：父任务 `research/step3-window-topmost-taskbar-current-state.md`（基线 `8bb70ad2`）§1–§2、§6–§8。
- 历史：11-16 父任务“第3步后续 置顶专项”行（2026-11-30 改为并入第3步）；`11-16-inkeys3-midterm-refactor/research/实机日志问题记录_置顶_Win7卡顿_Optimus_2026-11-21.md` §1（Wine `RefreshTopmost error=31 → root-refresh → Draw3 Host 初始化失败`）。

## 现状要点（基线 `8bb70ad2`）

- owner 链 `Mag → Freeze → DrawpadPresentation → Drawpad → {PPT×4, Bar, SelectionOverlay}`；根由 `OverlayRoot()`（`Window.cpp:394`）决定：正常为 MagnifierHost，Wine/WinPE/无放大镜时为 Freeze。白板与桌面共用这棵树，白板模式整组 `HWND_NOTOPMOST`。
- 非白板 `RefreshOverlayGroup`（`Window.cpp:2594–2678`）最多两轮：修 owner → 根设 TOPMOST → 逐成员 `SetWindowPos(HWND_TOP)`（`:2663`）→ `EnumWindows` 全局连续性等复核（`:2395–2459`、`:2475–2481`），两轮失败返回 `ERROR_GEN_FAILURE`。白板模式与工作区 Prepare 的 `ApplyBand`、回滚走 `ReconcileRelativeOverlayGroup`（`:2492–2564`，相对校正，不要求连续）。
- 门槛：`PrepareDraw3WindowTopmost`（`IdtMain.cpp:1473–1560`）在 `StartProduct` 前要求根刷新成功，并逐个核验四个画布链窗口的 owner 与 `WS_EX_TOPMOST`，失败为 `0xD201`；Host 首帧后再次要求根刷新成功，失败为 `0xD102`（`IdtMain.cpp:4417–4436`）。工作区 Complete 的 `WorkspaceNativePolicyMatches`（`Window.cpp:3251–3278`）含 Z 序与 owner 读回校验；Setting 接入画布链时 `PrepareSettingZOrder`（`:671–704`）按读回结果补抬。
- 置顶失败日志只有总错误码，看不出原因；周期刷新与 PPT 刷新各有一份失败／恢复边沿日志。
- 现行 spec `canvas-freeze-boundaries.md:260–304` 要求严格全树连续，与 11-30 §6 相反；`rendering-and-ui.md:2072` 写“只对链根调用一次”，与代码不符。

## Requirements

### R1 只抬根
- 启动、周期刷新、PPT 进入、退出放映、定格开启、工作区切换、Setting 接入画布链、异常恢复与回滚：只对当前环境的根窗口调用一次 `SetWindowPos`（桌面／PPT：`HWND_TOPMOST`；白板：`HWND_NOTOPMOST`），不带 `SWP_NOOWNERZORDER`，由 Windows 带动 owned 窗口。不对其他成员 `HWND_TOP`／`HWND_TOPMOST`。
- 根窗角色按环境与可用性决定（现结构仍为 `OverlayRoot()`），不写死某个 HWND。
- 白板模式保持现有行为：整组非置顶，周期刷新不把白板抬到其他应用之上。
- 保留两种局部相对放置（不是抬升）：PPT 页控件被按下时置于主栏下方（`PromotePpt`），PPT 页控件与形状编辑浮层首次显示时置于主栏下方。

### R2 去掉读回校验与门槛
- 不做全局 Z 序连续性检查，不核对兄弟窗排名，不因读回顺序不合预期补抬或重排，不把层级读回作为启动、绘制、工作区切换或 Setting 显示的成功条件。
- `PrepareDraw3WindowTopmost` 与首帧后刷新不再阻止启动：根置顶的 API 失败只记日志，交给周期刷新重试。窗口身份校验（Drawpad 句柄与代次一致）保留，它不是层级判断。
- 工作区 Complete 校验去掉 Z 序与 owner 读回部分；样式与 region 部分本步不动（S4 重写窗口事务）。
- owner 关系在创建、动态重建与 Setting 改挂时显式建立，不靠周期刷新修复。

### R3 日志（11-30 §8 Window 行）
- 根窗置顶调用失败至少一条普通日志：在调用线程立即保存 Win32 错误码，带环境、根窗角色、HWND／代次、触发原因、所用 flags。
- 区分未执行（暂停、无根、命令过期）、请求已受理（异步入队）、原生 API 已执行、失败。相同失败只记首次，恢复记一次；不写周期成功日志。

### R4 一次性窗口快照（用户决定 2026-12-02）
- 设置调试页“软件调试”区加“记录窗口快照”按钮；按下后延时几秒采集（留出切回 PPT 或复现现场的时间），写一条日志。
- 内容：根窗、Bar、Drawpad、DrawpadPresentation、Freeze 的 HWND／代次／owner／可见／TOPMOST／矩形；外部前台 HWND（类名、进程 ID，不记录窗口标题）；采集时光标位置的命中窗口；同一时刻 Draw3 的输入状态（取产品已有的运行快照）。
- 快照只在主动触发时采集，不参与重排、重试或启动判定。

### R5 规范与测试
- 更新 `canvas-freeze-boundaries.md`、`rendering-and-ui.md` 中与 R1／R2 相反或不符的条文。
- 窗口测试与策略测试改为新合同：刷新后根为期望 band、owned 窗高于自己的 owner、不对其他成员做全局抬升、外窗穿插不导致刷新失败、根置顶失败不阻止 Host 启动。

## Out of Scope

- 子窗不报全屏、任务栏按钮与最小化／恢复／关闭行为、窗口组转换日志：随 S4 新白板窗口实施（现结构下改全屏标记会让激活的 Drawpad 失去全屏判定）。
- 工作区事务中的样式与 region 读回校验：S4。
- 外窗插入与 Win7 任务栏的实机对照：最终集成。
- PPT 翻页后把前台交还放映窗的 `SetForegroundWindow`：保持不变，只作为快照与日志中可对齐的时间点。

## Acceptance Criteria

- [ ] AC1：生产路径中对覆盖层窗口的置顶写入只剩根窗一次 `SetWindowPos`，以及 R1 列出的两种相对放置；`EnumWindows` 连续性复核与逐成员 `HWND_TOP` 已删除。
- [ ] AC2：模拟根窗置顶失败（测试注入）时，Draw3 Host 仍完成启动，日志有一条带错误码、环境、根窗角色、HWND／代次、触发原因、flags 的失败记录；恢复后有一条恢复记录；连续相同失败不刷屏。
- [ ] AC3：工作区桌面⇄PPT⇄白板切换、Setting 接入画布链与 PPT 页控件提升在有外部竞争窗口时不因 Z 序读回而失败。
- [ ] AC4：调试页“记录窗口快照”按钮延时采集，日志包含 R4 所列字段，不含外部窗口标题。
- [ ] AC5：`window_tests` 与 `whiteboard_ui_tests` 的窗口合同按新规则更新并通过；`InkeysHeadlessTests --no-window` 全量与既有产品自检无新增失败。
- [ ] AC6：两份 spec 已更新；父任务地图登记 S1 状态与最终集成待验项（Win7／现代系统外窗插入、Wine 启动）。
- [ ] AC7：`InkeysRepo.sln` `Debug|ARM64` 构建通过；改动源文件保持 UTF-8 BOM + CRLF；`git diff --check` 干净。
