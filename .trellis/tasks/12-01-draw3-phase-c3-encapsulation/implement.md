# C3 实施计划

分工（2026-12-01 用户确认）：Claude 写代码、修复与自审；Codex 只读独立审查（`gpt-6.2-sol`，`model_reasoning_effort=high`，`service_tier=default`，`--sandbox read-only`）。Astra 不可用、fast 不可用（沿用 11-29 说明）。子代理一次一个，不并行写代码。构建与跑测由 Claude 执行。

源文件规则：改动的 `.cpp/.cppm/.h/.inl` 保持 UTF-8 BOM + CRLF；不用 `sed -i` 改源码（会转 LF）；新增源文件同时注册 `Inkeys.vcxproj`/`.filters`（及 headless 工程，如需）。

## 0. 基线

- [x] `InkeysRepo.sln` `Debug|ARM64` 完整构建（ARM64 原生 MSBuild，超时 ≥ 5 分钟）。
- [x] 跑基线门禁并记录结果到 `research/baseline-gates.md`：`InkeysHeadlessTests.exe --no-window`；`Inkeys.exe --draw3-hidden-test`、`--draw3-control-fence-test`、`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-history-raster-test`、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`、`--draw3-whiteboard-pattern-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-palm-eraser-test`、PPT 系列（`--draw3-ppt-completion-delivery-test`、`--draw3-ppt-current-load-retry-test`、`--draw3-parked-ppt-retained-test`、`--draw3-fallback-stable-lane-test`）、`--draw3-whiteboard-storage-test`。
  - 产品自检用 `& $exe <参数> | Out-File`，参数不得带尾随空格（见记忆：自检全等匹配，误匹配会启动产品 GUI）。
  - 已有失败（如 `0xE143001D`）写明为基线既有，之后只比较是否新增失败。

## 1. C3a 叠加物描述与绘制入口

- [x] 读 `composeFrame` 帧尾完整绘制顺序，确定入口是否需分阶段调用。
- [x] 新增 `Draw3.FrameOverlay.h`（`FrameOverlayKind`、`FrameOverlay`、`FrameOverlaySet`）。
- [x] 帧内三段组装改为填 `FrameOverlaySet`；收敛循环与 `CollectPanOverlayBounds` 改读它。
- [x] 新增 `DrawFrameOverlays` 入口，替换原三段绘制调用，顺序不变。
- [x] `TransparentPresentationController::Present` 增加 `const FrameOverlaySet* overlays = nullptr`，三后端只记诊断。
- [x] headless 用例：排序、范围、种类计数；`PanScrollTests.inl` 现有用例改用新类型后仍通过。
- [x] 门禁：完整构建；headless 全量；`--draw3-pan-scroll-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--draw3-hidden-test`。
- [x] Claude 自审 diff → Codex 审查 → 修复 → 提交（回滚点 R1：`26111c30`）。Codex Sol 审查无行为差异；摘要改为只统计非空项、补 L2 隔离 GPU 断言。

## 2. C3b 当前画布视图

- [x] 新增 `Draw3.CanvasFrameView.h`（`CanvasContentIdentity`、`CanvasFrameView`、`ResolveCanvasFrameTraits`）。
- [x] headless：`ResolveCanvasFrameTraits` 全组合与原 5 处判断结果逐一相等。
- [x] `Run()` 内 `resolveCanvasFrameView()`，在切工作区、翻页、视口、选择态、主题变化点重算。
- [x] 渲染路径逐处替换（白板图案门控、平移准入、视口外发、选择态输出、计帧，以及合成/平移规划中的当前页取法）；持久化、恢复、场景切换、输入准入不动。逐处人工替换，不批量正则。
- [x] 门禁：完整构建；headless 全量；`--draw3-history-raster-test`、`--draw3-page-overview-test`、`--draw3-tile-readiness-test`、`--draw3-pan-shift-test`、`--draw3-whiteboard-pattern-test`、`--draw3-hidden-test`。
- [x] 自审 → Codex 审查 → 修复 → 提交（回滚点 R2，见 C3b 提交）。两轮 Codex Sol 审查无行为差异；首轮指出的 4 处只读取法已补替换。
- 实施备注：`resolveCanvasFrameView()` 每次按此刻活动文档求值、不缓存，保持各点原有求值时机；`beginViewportRefresh` 写视口（可变指针）不改；raster key 仍只来自 `currentRasterKey()`。

## 3. C3c 产品边界与身份

- [x] `HostRuntimeSnapshot` 增加 `activeCanvas` 与 `canvasViewRevision`，绘制线程在视图变化时发布。
- [x] ~~形状 UI 快照附带 `CanvasContentIdentity`~~：不做，已有 `ShapeUiIdentity` 满足 R3（design §3.4）。
- [x] 事件级 `[Draw3Diag][canvas-view]`（身份变化时一行）；叠加物计数留在呈现端摘要（design §3.4）。
- [x] 新断言：hidden test 白板切换与白板翻页后 `activeCanvas` 一致（均在基线中途退出点之前执行）。
- [x] spec：`draw3-integration.md` 新增 “C3 画布视图、屏幕叠加物与产品边界四态” 场景（按 Codex 审查修正四态表）。
- [x] 门禁：完整构建；headless 全量；`--draw3-control-fence-test`、PPT 系列、`--draw3-whiteboard-storage-test`、`--draw3-hidden-test`。
- [x] 自审 → Codex 审查 → 修复 → 提交（回滚点 R3，见 C3c 提交）。Codex 无代码缺陷；规范四态表与身份采样措辞、翻页身份断言已按审查修正。

## 4. C3d 输入测量会话

- [x] `ContactSnapshot` 增加 `ContactAreaPath`（原始单位由路径推出）；RTS 与 WM_POINTER 生产者填值；画布调试样本不扩展（design §4.3）。
- [x] ~~抽出 `Draw3.PointerDecode`~~：改为测量会话持有独立 `WindowController`（design §4.3）。
- [x] RTS 方向判定按实例窗口（插件记录 `Initialize` 的窗口）；显示修订号保持进程级。
- [x] 新增 `Draw3.ContactMeasurement.cppm/.cpp`（读取器，产品与 headless 共用）与 `Draw3.ContactMeasurementSession.cpp`（会话与自检，仅产品）。
- [x] headless：`TestContactMeasurementReader`（读取器生命周期、缺失值、区域/鼠标/准入过滤、丢弃未读与活动接触、路径到单位）。
- [x] 产品自检 `--draw3-contact-measurement-test`（`IdtMain.cpp` 只加注册与导入）：RTS 与 WM_POINTER 两后端、并行产品式 RTS 实例零事件；真实路由留实机（PRD AC6 调整）。
- [x] spec：`input-and-ink.md` 新增 “C3d 接触尺寸路径与可脱离绘制会话的测量” 场景。
- [x] 门禁：完整构建；headless 全量；`--draw3-contact-measurement-test`、`--draw3-palm-eraser-test`、`--draw3-control-fence-test`、`--draw3-hidden-test`。
- [x] 自审 → Codex 审查 → 修复 → 提交（回滚点 R4，见 C3d 提交）。两轮 Codex Sol 审查后修复：取消丢弃未读接触、停产未证明可重试、WM_DESTROY 自动停止、按指针类型转发、握手身份核对、RTS 实例窗口、并行产品式 RTS 自检。

## 5. 收尾

- [x] 全量门禁复跑与基线对比；`git diff --check`（见 `research/final-review-20261201.md`）。
- [x] Codex 对 C3 整体做最终只读审查；Claude 独立终审；发现已处理或写入文档。
- [x] 父任务 `11-16-inkeys3-midterm-refactor/prd.md` 任务地图更新 C3 行，登记最终集成待验项：Win7 RTS（实例化后）、WM_POINTER 真实消息路径、RTS 全屏 drawpad 与上层窗口并存时的输入命中、红外屏测量值、现代 DComp/Win7Dwm/ULW 三后端像素不变。
- [x] 归档前由用户确认（2026-12-01）；不 push。
