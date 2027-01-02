# 未处理事项盘点（2026-12-08）

> 只读盘点，供 UI3 表面任务树（`12-06-ui3-hosted-surface-parity` 及 A–F）完成后由用户决定后续。本文件没有修改任何源码、规范、任务状态。表面任务树本身的内容不在本盘点范围。
>
> 依据：`python ./.trellis/scripts/task.py list`、各任务 `task.json`／`prd.md`／`handoff.md`／`implement.md`，用户记忆目录 `C:\Users\alan-\.claude\projects\D--Project-Inkeys-Repo-Inkeys\memory\`（下称“记忆”），以及 `git log --oneline -60`、`git status`、`git branch -vv`、`git worktree list`（只读）。任务路径均相对 `.trellis/tasks/`。

## 1. 摘要

- 未归档任务共 37 个，去掉表面任务树 7 个后盘点 30 个：
  - **旧任务（中期重构之前，08-20 至 11-05 创建）14 个**：代码大多已提交并已进入 `dev` 与 `refactoring/draw`，只剩人工验收或已被后来的重构取代，没有收尾归档。
  - **中期重构树 16 个**：总任务 1、组件页链 3（`11-20` → `11-29` → `12-01`）、第3步父任务 1 + S1–S6 共 6、纹理尺寸树（父 + A–D）5。
- 按建议分类（表一）：可直接归档或废弃 10（全是旧任务）；实机或核对后归档 11（`11-01`、`11-02`、第3步 S1–S6、纹理 A–C）；需继续 7（纹理 D、组件页布局、`11-16`／`11-20`／`11-29`／`12-02`／纹理父任务）；需用户裁定 2（`09-22`、`10-28-ui3-workspace-transition-stutter`）。
- 登记但未建任务的后续事项 10 项以上（表三），最终集成实机待验清单约 20 组（表二）。
- `refactoring/draw` 比 `origin/refactoring/draw` 多 15 个本地提交（`47462b63` 至 `8ac6bcd4`，即第3步、纹理树、表面 A）。

**最该先处理的 5 项（表面任务树完成后）**

1. 纹理 D（`12-04-texture-d-ui3-animation`）：用户 12-06 实机“仍有问题待修”，具体问题 Trellis 里没有记录；修完后整棵纹理树收尾（全量门禁 Debug + Release、§11.3／U8 四项提醒、归档 A–D 与父任务）。
2. 第3步 S1–S6 的实机验收与归档：代码与裁定均已提交（`47462b63`、`f8782456` 等），任务仍 in_progress／planning；另有 S5b `SnapshotTileBatches` 去留、窗口合同 5 条环境相关失败两项待用户确认。
3. 推送与提交：15 个本地提交未推送；表面任务树 B–F 的改动全部未提交（按计划最后统一提交）。
4. 14 个旧任务的清理：多数可归档或以“已被第3步／C1.4／C2.3–C2.4 取代”为由废弃，需要用户逐个点头。
5. 第3步之后登记的 4 项新工作（荧光笔多指混合、形状与画笔颜色不同步、PPT 翻页无法打断动画、设置目录整理），以及中期重构最终集成实机验收（表二）。

## 2. 表一：活跃任务

状态取自 `task.json`。“已提交”指提交已在 `refactoring/draw` 的祖先链中（`git merge-base --is-ancestor` 核对）。

### 2.1 旧任务（中期重构之前）

| 任务目录 | 父任务 | 状态 | 剩余工作 | 阻塞／等待 | 建议 |
| --- | --- | --- | --- | --- | --- |
| `08-20-ui3-bar-bottom-dock-feedback` | 无（子任务 `08-23-ui3-centered-bar-collapse-animation-root-fix` 已归档） | in_progress | `implement.md` 全部勾选；只剩“Manual Follow-Up”人工验证（自由主栏进出底栏、DPI、动画开关、脏区调试） | 人工验收（未执行） | 可直接归档；人工项若仍需要，并入最终集成。代码 `9a7d1f12`、`595121fb`、`07849596` 已合入 |
| `09-04-ppt-canvas-uink-lifecycle` | 无 | in_progress | `implement.md` 中“稳定 SlideID 拓扑演进”16 项未勾选；但提交 `8de54747`（fix: restore presentation canvases by slide identity，09-05）已改动这部分代码 | 无明确阻塞 | 可废弃并归档：PPT 存储已由 C1.4（UInk 1.1，归档 `archive/2026-11/11-24-uink-1-1-adaptation`）整体重写为“一文稿一文件夹一 .uink、SlideID／保留页进页面元数据、去索引”。未勾选项是否在 `8de54747` 完成：不明 |
| `09-12-display-physical-size-eraser` | 无（子任务 `09-12-speed-eraser-physical-scale` 已归档） | planning | 父任务验收项未勾选；两阶段代码均已提交（`485519fe`、`c433b6f5`） | 无 | 先归档子任务 `09-12-display-physical-size-validity`，再归档本父任务 |
| `09-12-display-physical-size-validity` | `09-12-display-physical-size-eraser` | in_progress | 实现已提交 `485519fe`；`implement.md` 为执行计划，无勾选项 | 真实多屏／复制拓扑设备验证（不明是否做过） | 可直接归档（设备验证并入最终集成） |
| `09-19-draw3-low-speed-stop-convergence` | 无 | in_progress | prd 顶部：高速抬笔末端拐动未解决，用户要求保持 in_progress 供未来研究 | 无 | 可废弃并归档：该现象（弯道内外偏、抬笔拐动）已由 C2.3（`d7eb5e65`）与 C2.4（`0ff9aa02`，成因“`kUp` 让笔尖追静止抬笔点而甩到外侧”）处理并归档 |
| `09-22-ui3-animation-stutter-investigation` | 无 | in_progress | 第一批 S1–S4 已提交（`1124f57b`）；后续 D1–D3 需新证据；原始偶发卡顿的现场验收未完成 | 无复现证据 | 需用户裁定：建议归档，偶发卡顿若再出现另开任务（UI3 已经过中期第1步、纹理 D、表面管线多轮重构，原调查基线已过时） |
| `10-10-setting-home-design` | 无（子任务 `10-14-setting-entrance-cache` 已归档） | in_progress | 第八轮已实施；剩人工观感、Win7、真实设备失效验收 | 人工验收 | 可直接归档（Win7 并入最终集成） |
| `10-15-whiteboard-v1` | 无（三个子任务 `10-15-whiteboard-*` 已归档） | in_progress | 2 项未勾选：性能预算（27 组中 23 组超标）、原生 ULW/DWM／任务栏／跨屏／PPT 人工验收 | 无 | 可废弃并归档：白板已被第3步 S4 独立全屏白板窗口取代，旧性能预算针对的路径已不存在 |
| `10-27-whiteboard-first-open-visibility` | 无 | in_progress | 三工作区状态机与全屏交接；代码已提交（`ab79dcb9`、`d07d100d`、`87a2df9f`） | 无 | 可废弃并归档：被第3步（S2 环境宿主、S4 白板窗口、环境互斥）取代 |
| `10-28-ui3-workspace-transition-stutter` | 无 | in_progress | P1–P4 已提交（`2c77d79c`、`6c9a693a`）；29 项未勾选（主要是基准测量与 R4 帧预算，仅 1/54 组达标）及真实 Office/WPS 验收 | 无 | 需用户裁定：建议归档，表面任务树完成后若三态切换仍卡，另开新任务重测（基线与窗口结构已变） |
| `10-28-workspace-failure-recovery` | 无 | in_progress | 代码已提交 `1a5e9ff2`；剩人工复核与分平台 DComp 故障验证 | 实机 | 可归档，待验项并入最终集成（第3步已重做环境交接） |
| `11-01-single-instance-safe-relaunch` | 无 | in_progress | 代码已提交 `0ebc4a44`；全部勾选；真实 GUI／UAC／Win7／跨架构未测 | 实机 | 实机后归档，或直接归档并把待验项并入最终集成 |
| `11-02-ui3-status-indicator` | 无 | in_progress | v4 与 PR 审阅修正已提交（`b875b624`、`9dcba277`）；3 项未勾选：全范围 check、规范更新、人工验收 | 规范是否已更新：不明 | 核对规范（rendering-and-ui、configuration-i18n-and-assets、ppt-interop）后归档 |
| `11-05-shape-compat-startup-fixes` | 无 | in_progress | Acceptance 全部勾选，已提交 `a5ba76a6` | 无 | 可直接归档；其中“白板历史孤儿笔迹”一项已因 C1.4 删除历史 JSON 而失去对象 |

### 2.2 中期重构树

| 任务目录 | 父任务 | 状态 | 剩余工作 | 阻塞／等待 | 建议 |
| --- | --- | --- | --- | --- | --- |
| `11-16-inkeys3-midterm-refactor` | 无 | planning | 22 个子任务中 20 个已归档；剩 `11-20` 与 `12-02` 两棵；任务地图里还有多行“未建”（表三）；收尾路线第4步“整理设置目录”未开始 | 第3步收尾、设置目录整理、最终集成实机验收 | 继续；最后归档（归档前须按记忆主动提醒全部最终集成待验项） |
| `11-20-settings-bar-component-editor` | `11-16` | planning | C1–C6 已归档；只剩子任务 `11-29-component-page-polish` | 子任务完成 | 继续（等子任务） |
| `11-29-component-page-polish` | `11-20` | planning | 4 个子任务已归档 3 个；剩 `12-01-component-page-layout-refine` | 子任务完成 | 继续（等子任务） |
| `12-01-component-page-layout-refine` | `11-29` | planning | 仅记录需求：预览占空间过大、考虑移到下方、用户实机小问题（未列出）；Requirements 为 TBD | 用户列出小问题、确定预览位置方案 | 继续（开工时先问用户） |
| `12-02-midterm-step3-whiteboard-window` | `11-16` | planning | 子任务 S1–S6 已提交（`47462b63`／`0683b707`／`8567dfb5`）及 12-04 裁定改动已提交（`f8782456`／`9088b985`）；S7 纹理树与表面任务树仍开；跨子任务验收全部未勾选 | 实机验收（prd“实机待验清单”）；S5b `SnapshotTileBatches` 去留 | 继续：表面树、纹理树完成后统一实机，再归档 S1–S6 与本父任务 |
| `12-02-step3-s1-root-topmost` | `12-02` | in_progress | 已提交；设计偏差 `RootRaiseNeedsSettle` 用户 12-04 已认可（父 prd“收尾待确认事项的裁定”） | 实机（Win7、Wine、外窗插入） | 实机后归档 |
| `12-02-step3-s2-draw3-environment-host` | `12-02` | in_progress | 已提交；`research/acceptance.md`“遗留给后续子任务”所列 S4 项已由 S4 承接 | 实机（Win7 RTS 换窗口、Win7Dwm、OCCLUDED、DComp 退休超时计数） | 实机后归档 |
| `12-02-step3-s3-layered-composition` | `12-02` | in_progress | 已提交；ULW 尺寸回写问题裁定为“后续修”（表三） | 实机（书写手感、激光抽动、橡皮预烘焙命中率） | 实机后归档 |
| `12-02-step3-s4-whiteboard-window` | `12-02` | in_progress | 已提交；4a 已清理、4b 接受；窗口合同 5 条环境相关失败“待用户确认” | 实机（任务栏、Alt+Tab、Explorer 重启等）；干净桌面复测窗口合同 | 实机后归档 |
| `12-02-step3-s5-whiteboard-controls` | `12-02` | in_progress | 已提交；5a 实机再看、5c 后续视觉子任务、5d 不处理、5b 待决定 | 实机；S5b 裁定 | 实机后归档 |
| `12-02-step3-s6-cache-budget` | `12-02` | **planning**（实际已实现并提交，状态未同步） | 阈值、文案按 12-04 裁定已改并提交（`f8782456`） | 实机（低端／低内存设备的档位与 `Auto` 判定） | 实机后归档（归档前把状态改为与实际一致需用户同意） |
| `12-04-step3-layer-texture-size` | `12-02` | planning | 父任务；A–C 完成，D 未完；收尾时须提醒 U8／§11.3 四项 | D 完成 | 继续 |
| `12-04-texture-a-capacity-reuse` | `12-04-step3-layer-texture-size` | in_progress | 已提交 `df7ed5dc`，用户实机基本通过 | 整棵树收尾 | 树收尾时归档 |
| `12-04-texture-b-partial-redraw` | 同上 | in_progress | 已提交 `09573ea9`／`ac139c8f`，用户实机通过；4 项设计偏离未另裁定、按现状提交 | 整棵树收尾 | 树收尾时归档 |
| `12-04-texture-c-draw-object-cache` | 同上 | in_progress | 已提交 `18e245ed`／`f07c3c0f`，用户实机通过 | 整棵树收尾 | 树收尾时归档 |
| `12-04-texture-d-ui3-animation` | 同上 | in_progress | D1–D4、D6、D7 已先行提交 `b518b8df`／`ff6bd0a4`；用户 12-06 实机“仍有问题待修”（问题内容未记录）；D9 再次实机未勾选；主题明暗权重过渡对象待用户决定 | 用户描述实机问题；记忆写明“表面任务树先于 D 剩余实机问题” | 继续（表面树完成后第一优先） |

出处：各任务 `task.json`、`prd.md`、`implement.md`；`12-02-midterm-step3-whiteboard-window/prd.md` 第 66–79、211–220 行；`12-04-step3-layer-texture-size/handoff.md` §3、§6；`12-04-texture-d-ui3-animation/implement.md` 第 16、36、44 行；记忆 `midterm-step3-planning-state.md`、`step3-layer-texture-size-state.md`、`ui3-hosted-surface-parity-state.md`、`component-panel-editor-fixes-state.md`。

## 3. 表二：待实机验证与集成提醒

“最终集成”指中期重构总任务归档前的统一实机验收（`11-16-inkeys3-midterm-refactor/prd.md` 收尾路线第5步）。记忆要求届时主动提醒用户。

| 事项 | 来源 | 需要的设备／环境 | 备注 |
| --- | --- | --- | --- |
| 第3步 Win7 全套：Aero／Basic 白板选路、Win7Dwm 手动合成 `Present1` 回执与多矩形、D2D HARDWARE／WARP、RTS 换窗口、任务栏逐时点、外窗插入、“带切换后二次规整” | `12-02-midterm-step3-whiteboard-window/prd.md` 第 93–101 行；`handoff.md` §6 | Win7 SP1 + KB2670838（Aero 与 Basic） | 本机 SKIP |
| 第3步兆芯与 WARP：白板控件、光标层、形状编辑层外观与帧时 | 同上 | 兆芯、WARP | — |
| 第3步书写手感：光标与笔迹相对时序、激光抽动（预测 0／1／2 对照）、Release 橡皮预烘焙命中率、形状编辑外观与拖动手感 | 同上；S3 `research/acceptance.md` | 本机与其他设备 | — |
| 第3步白板窗口：Alt+Tab、Win 键、Win+D、任务栏右键与 Shift+右键、PPT 放映中进入与最小化、Explorer 重启、前台激活被拒、驱动重置、远程桌面 | 同上；S4 `research/acceptance.md` | Win10／Win11 实机 | — |
| 第3步白板控件：面板动画期间控件批次 4–12 ms 与书写并发、副屏贴边动态边缘光、RTS 短击与捕获释放先后、WM_POINTER 失捕时另一指连续书写 | 同上；S5 `research/acceptance.md` 第 91 行 | 高刷新屏、多屏、触摸屏 | 5a 用户裁定“实机再看” |
| 第3步缓存预算：低端／低内存设备档位与 `Auto` 判定、回收期间连续书写帧表现 | 同上；S6 `research/cache-measurements.md` | 低内存设备、核显设备 | 只有本机 ARM64 数据 |
| 窗口合同 6 条（设置窗口置顶类）随桌面环境时有时无 | 同上；S4 `research/acceptance.md` 第 30、47、89 行 | 干净桌面、正式版 Windows | 原因未定位，判为环境相关 |
| Wine 下 Host 不再因 Z 序严格复核启动失败 | `12-02` prd 跨子任务验收；`11-16` prd“置顶专项”行 | Wine | 置顶专项已并入 S1 |
| 纹理树：手动合成路径的 `cleanCanvas`、白板最小化不释放资源等四项须在第3步收尾时提醒再评估（不是实机项，是提醒项） | `12-04-step3-layer-texture-size/handoff.md` §3 U8；`research/findings.md` §11.3 | — | 见表三 |
| 纹理 D 再次实机：面板开合、换边、状态指示器、组件页预览相机 | `12-04-texture-d-ui3-animation/implement.md` D9 | 本机 | 用户 12-06 实机仍有问题 |
| 阶段 B：Win7 WARP 类型 25 单层合成、兆芯、DComp／Win7Dwm 选择态切换空闪、旧 Intel 核显 4K 抬笔延迟、画布边缘图形预览、Win32/x64 构建 | `11-16` prd 任务地图；归档 `archive/2026-11/11-21-draw3-phase-b-rendering/implement.md`；记忆 `gpu-latency-phase-b-state.md` | Win7、兆芯、旧 Intel 核显 4K | — |
| 阶段 B2 激光：Win7 与兆芯下粒子、光波、清空碎裂过渡；非 Adreno 显卡；低端设备清空飘散开销 | `11-16` prd；记忆 `gpu-latency-phase-b2-laser-state.md` | Win7、兆芯、非 Adreno | — |
| C1 脏区、C1.3 粒子上限：Win7、WARP、兆芯、Win32/x64 | `11-16` prd；记忆 `phase-c1-dirty-regions-state.md`、`phase-c13-particle-limit-state.md` | 同左 | — |
| C2 瓦片缓存：Win7 SP1、WARP、兆芯、ULW、Win32/x64 | 归档 `archive/2026-11/11-24-draw3-phase-c2-canvas-tile-cache/research/final-review-20261129.md`；记忆 `c2-canvas-tile-cache-planning-state.md` | 同左 | — |
| C1.6 教学安全模式与崩溃恢复：开关开启时落笔延迟对比 C1.4、Win7／兆芯三档崩溃处理与恢复询问层级、主栏卡住时恢复询问取消 | `11-16` prd；归档 `archive/2026-11/11-26-ink-append-recovery/design.md` §14–§15.3；记忆 `c16-crash-recovery-planning-state.md` | Win7、兆芯、慢盘 | — |
| C2.1 接触面积公式 E：WM_POINTER 路径、红外屏（含占位小值设备）、竖屏、Win7 RTS、兆芯 | `11-16` prd；记忆 `c21-c22-touch-input-fixes-state.md` | 红外大屏、竖屏、Win7 | 隐藏窗口测试 300/200 断言未跑 |
| C2.3 停笔收敛：8000 Hz 鼠标（关闭“不受画布帧率限制”）、WM_POINTER、60 Hz 与低刷新设备门槛手感 | `11-16` prd | 8000 Hz 鼠标（终端用户）、60 Hz 屏 | — |
| C2.4 抬笔收尾：WM_POINTER、触摸快速书写断触接续、60 Hz／低刷新、Win7、兆芯 | `11-16` prd；记忆 `c24-pen-lift-ending-state.md` | 同左 | 删选项后的最后一版未再实机 |
| C3 封装：Win7 RTS 方向判定、WM_POINTER 真实路径、测量窗口叠全屏 RTS 画布的命中与零落笔、红外屏测量值、DComp／Win7Dwm／ULW 三后端像素 | `11-16` prd；记忆 `c3-encapsulation-planning-state.md` | Win7、红外屏 | — |
| 第4步输入后端：Win8.1 PTP 命中链、Win10 Pointer + DM、Win11 RTS 同窗共存、延迟 p50/p95/p99、Win7 加载 | 记忆 `step4-input-backends-state.md` | Win8.1、Win10、Win7 | 任务已归档（12-01“用户实测基本无问题”）；这些分项是否已覆盖：不明 |
| 设置窗口触摸／笔输入：Win7 SP1 + KB2670838 回退（WM_TOUCH、笔走兼容鼠标、反馈 API 缺失、panning feedback） | 记忆 `setting-pointer-input-state.md`；归档父任务 `11-26-setting-pointer-input` prd | Win7 | — |
| 组件页（含越界绘制）在 Win7 下可用 | `11-29-component-page-polish/prd.md`；`12-01-component-page-layout-refine/prd.md` | Win7 | — |
| Win7 切换状态后卡住约一分钟 | `11-16` prd“待复测”行；记忆 `deferred-topmost-optimus-win7stall.md` | Win7，Debug 级日志 | 前置“日志完善”第0步已完成，可以请用户复现 |
| 旧任务遗留人工项：单实例与安全重启（GUI／UAC／Win7）、三态失败补偿（真实 DComp 故障、Win7–Win11）、主页入场动画（Win7、人工观感）、底栏吸附提示（DPI、动画开关）、显示物理尺寸（多屏／复制拓扑 EDID） | `11-01-*`、`10-28-workspace-failure-recovery`、`10-10-*`、`08-20-*`、`09-12-display-physical-size-validity` 的 `implement.md`／`validation.md` | 多种 | 第3步已改动三态与白板，部分项可能已不适用 |
| feature/move 合并：`Draw3.ProductLiveTest.inl` 实屏夹具未移植（宏关闭） | 记忆 `merge-draw-into-move-state.md` | 实屏 | 在 `Inkeys-draw` 工作树、`feature/move` 分支 |

## 4. 表三：延后的功能与技术债

| 事项 | 来源 | 当前结论 | 前置条件 |
| --- | --- | --- | --- |
| 荧光笔多指混合（多指共用 L1 无透明度叠加，全抬笔才混入 L2） | `11-16` prd“第3步后续”；记忆 `highlighter-multitouch-blend-todo.md` | 未建；现象未核对代码；与“仅擦墨迹、不擦形状”双源混合一起改 | 第3步完成后；记忆要求第3步收尾时主动提起 |
| 形状颜色与画笔颜色不同步 | `11-16` prd“第3步后续” | 未建；未复现 | 第3步完成后 |
| PPT 翻页无法打断 PPT 动画 | `11-16` prd“第3步后续” | 未建；未定位是 Inkeys 排队还是 PptCOM 调用阻塞 | 第3步结束后 |
| 整理并优化设置目录 | `11-16` prd 收尾路线第4步；记忆 `midterm-wrapup-route.md` | 未建 | 第3步收尾后 |
| 第0步后续：白板切换失败诊断闭环 | `11-16` prd 任务地图 | 未建；第3步已重做白板，原 P0 清单需重新核对 | 日志基座（已完成） |
| 第5步：Draw3 4K 橡皮与漫游性能（P0 局部优化、GPU 分段诊断、多矩形脏区） | `11-16` prd 任务地图 | 未建；多矩形脏区已由 C1 部分完成，剩余范围不明 | 需按当前代码重新核对调研文档 |
| UInk 1.2：圈选后改写早层形状并可撤回、PDF／图片阅读器 | `11-16` prd“以后”；记忆 `uink-1-2-plans.md` | 不在中期重构内 | — |
| 白板窗口化、两环境并存、板中板、跨屏连续绘图、交互缩放、PDF／图片底图 | `12-02-midterm-step3-whiteboard-window/prd.md` Out of Scope；记忆 `whiteboard-windowed-future-direction.md` | 第3步只让结构就位（D13、D14） | 中期重构之后 |
| S3 ULW 尺寸回写（旧尺寸帧覆盖新尺寸请求） | `12-02` prd 第 215 行 | 裁定“后续修”；方向待定（ULW 不改尺寸，或尺寸请求带代次） | 修后须 Win7 实机 |
| S5c 从最小化还原时控件晚于画布出现 | `12-02` prd 第 218 行 | 裁定“之后专门开子任务统一调整视觉效果” | 是否被表面任务树覆盖：不明 |
| S5b `SnapshotTileBatches` 去留 | `12-02` prd 第 220 行；代码仍在 `Inkeys/Inkeys/Drawing/Draw3/Draw3.CompositionClock.h:123` | 待用户了解用途后决定 | 用户裁定 |
| S5a 书写与面板动画并发时墨迹晚一个批次 | `12-02` prd 第 217 行 | 先保持；实机能察觉再按损坏区域裁剪或拆块 | 实机 |
| 纹理 U8／§11.3 四项：手动合成 `cleanCanvas` 整屏副本（4K 约 33 MiB）、白板最小化不释放交换链与尺寸资源、形状编辑层每次选中冷启动、尺寸变化丢弃控件设备资源与 `RebindRenderer` 双分配（另有渲染器遮罩缓存未共享，未逐行核实） | `12-04-step3-layer-texture-size/handoff.md` §3；`research/findings.md` §11.3 | 只记录 | 第3步收尾时提醒用户再评估 |
| 纹理 A：形状编辑层近乎静止时纹理由大变小 | `12-04-step3-layer-texture-size/handoff.md` §6 | 先不改；备选“休眠满 300–500 ms 再收” | — |
| 纹理 D：主题明暗权重过渡对象（会让翻页、形状编辑器、预览在切主题时渐变） | `12-04-texture-d-ui3-animation/implement.md` 第 36 行 | 未做，待用户决定 | — |
| C2.4 旧尾段代码清理：`terminal_tail_reconstructor` 与 `FitCompletedPenGeometry` 已停用未删 | 记忆 `c24-pen-lift-ending-state.md`；`11-16` prd C2.4 行 | 代码仍在 `Draw3.StrokeGeometry.cpp`（第 15 行 include） | 验收稳定后另开任务 |
| C2.3 S2 投机收敛（Save/Restore） | 归档 `archive/2026-12/11-30-digitizer-turn-artifacts/prd.md` 第 112 行 | 后续可选 | 出现多指尖角反馈，或 8000 Hz 复测仍有折线 |
| 触摸接触面积后续：占位小值判无效、落下过程过滤、橡皮只增不减与补擦、多指拟合手掌、L0 动态中位数重擦 | 归档 `archive/2026-12/11-30-touch-input-fixes-c21-c22/prd.md` 第 25 行；记忆 `rts-contact-area-state.md` | 中期重构完成后进行 | 记忆另提醒：W/H 量程与 Y 相同而与 X 不同的设备应按 X/Y 网格处理 |
| C2 已知边界：极端擦除边缘的瓦片接缝、运动中重做／Replace 失败清透明、焦点项首次位移前撤回走冷路径 | 记忆 `c2-canvas-tile-cache-planning-state.md` | 登记未修 | — |
| 阶段 B 未做：路径 A/B 命中率调试输出、强制 ClearView 缺失的回退自检 | 记忆 `gpu-latency-phase-b-state.md` | 未做 | — |
| 阶段 A2 既有问题：DComp 退休超时后链可能继续 | 记忆 `gpu-latency-phase-a2-state.md` | 未处理 | — |
| 阶段 B2 激光：点击光波迁 SM4.0 兼容着色器；吸附／扰动设想 | 记忆 `gpu-latency-phase-b2-laser-state.md` | 设想 | — |
| 组件编辑器后续：真实主栏拖拽触发方式、B1 无上限后真实主栏超宽、A 区多支笔、弹出面板按钮自定义顺序、颜色组件 | `11-20-settings-bar-component-editor/implement.md` 末节；`11-29-component-page-polish/prd.md` | 候选，开工前确认 | — |
| 组件编辑器已接受遗留：触摸拖动无捕获丢失检测、越阈值与抬起同帧不交接、Config 锁慢盘时渲染线程等锁、静止组件页不进稳定帧去重 | 记忆 `settings-component-editor-state.md` | 已接受 | — |
| 组件页布局小项：调色盘强调色误选预设、像素对照覆盖收窄、橡皮面板倒转时动作组外观 | `12-01-component-page-layout-refine/prd.md` | 随该任务处理 | — |
| 用户展开倍率（属性窗／More 叠加用户设定倍率） | 记忆 `bar-text-scale-anim-state.md` | 未来功能；约束：倍率须乘在展开态姿态上 | — |
| 第1步已知遗留：翻页字号修正仍整幅、More 同宽换图标顺序无补偿、动画关闭时悬停面板底板透明度往复 | 记忆 `midterm-step1-ui3-layers-state.md` | 基线既有；是否已被纹理树／表面树改变：不明 | — |
| 画布手势遗留：回绘制态时“恢复底行”与“关穿透”可能乱序（瞬时 1px）、Pointer 反馈恢复失败可残留、配置往返测试未补 | 记忆 `canvas-gesture-fullscreen-state.md` | 已向用户说明 | — |
| Drawpad3 同窗：控件窗口与画布间分流同一接触 | 记忆 `drawpad3-unified-overlay-window.md` | 第3步已把形状编辑层迁入 Draw3 层；该类需求是否已可做：不明 | — |
| feature/move：识别原稿跨重载不保留 | 记忆 `merge-draw-into-move-state.md` | 列为后续 | 需 UInk 字段 |
| 诊断工具（`Scripts/LatencyDiag`、StressLoad、GpuLatencyLab）只在 `diagnostic/performance`，未并入 `refactoring/draw` | 记忆 `gpu-latency-phase-a-state.md` | 用户选只加工具，未合并 | — |
| README 暂留项：常见问题无链接、图片集锦后三组无图、Social Preview 手动上传等 | 记忆 `readme-refresh-state.md` | 用户决定暂留 | — |

## 5. 表四：未提交／未 push 状态（只报事实）

数据时间：2026-12-08。`origin/*` 远端引用最后一次 fetch 为 2026-12-08 09:45（`.git/FETCH_HEAD`），之后远端是否变化不明。

### 5.1 分支

| 分支 | 本地头 | 上游 | 与上游关系 | 备注 |
| --- | --- | --- | --- | --- |
| `refactoring/draw`（当前，主工作树 `D:\Project\Inkeys\Repo\Inkeys`） | `8ac6bcd4` | `origin/refactoring/draw`（`336de54b`） | 本地多 15 个提交 | 未推送：`47462b63`、`0683b707`、`8567dfb5`（第3步）、`f8782456`、`9088b985`（第3步裁定）、`df7ed5dc`、`b0d7f94d`（纹理 A）、`09573ea9`、`ac139c8f`（B）、`18e245ed`、`f07c3c0f`（C）、`b518b8df`、`ff6bd0a4`（D）、`d4ac80fa`、`8ac6bcd4`（表面 A） |
| `feature/move`（工作树 `D:\Project\Inkeys\Repo\Inkeys-draw`） | `ebc557b3` | `origin/feature/move` | 本地多 611 个提交 | 12-08 合并 `refactoring/draw`（含 `8ac6bcd4`）的合并提交，已签名未推送；该工作树无未提交改动 |
| `diagnostic/performance` | `ed05bc35` | `origin/diagnostic/performance` | 本地多 188 个提交 | 诊断工具入库提交，未推送 |
| `codex/investigate-rts-contact-area` | `c2eb29c2` | 无 | 仅本地；比 `refactoring/draw` 多 11 个提交 | RTS 调查（demo、日志、分析）；调查数据已导入 draw，demo 提交本身未合入 |
| `feature/pptcom` | `7e4a2e14`（2026-10-10） | 无 | 仅本地；比 `refactoring/draw` 多 4 个提交 | 记忆未提及，用途不明 |
| `refactoring/drawpad-ui` | `1406fd97` | `origin/refactoring/drawpad-ui` | 一致 | 已于 12-01 合入 draw（`10db0ee2`） |
| `dev` | `c06697b1` | `origin/dev` | 一致 | 含 PR #274（chore/setting-item） |
| `main` | `7362ec45` | `origin/main` | 一致 | — |
| `feature/recognition` | `1b8cb4b6` | `origin/feature/recognition` | 一致（按本地远端引用） | — |

`git worktree list` 只有上面两个工作树；记忆中第3步的并行通道 `D:\Project\Inkeys\Repo\Inkeys-step3-b` 已不存在。`git stash list` 有 13 条旧暂存（feature/shape、theme、main、draw 等分支，最晚注明 2026-10-21），未逐条核对内容。

### 5.2 与记忆的对照

- 记忆中大量“未 push”（第1步、第2步、第4步、C1–C3、C2.1–C2.4、合并 `10db0ee2`、隐藏自检 `d81b8400` 等）**与现状不符**：这些提交都是 `origin/refactoring/draw`（`336de54b`）的祖先，已经推送；何时推送不明。真正未推送的只有 5.1 列出的 15 个。
- Optimus 两个提交 `a1eaee6a`、`cd942ed0` 已在 `origin/refactoring/draw`。
- `refactoring/drawpad-ui` 上的组件页、小尺寸等提交已推送并已合入 draw。

### 5.3 工作区未提交改动（主工作树）

- 已修改：5 份规范（`.trellis/spec/native-desktop/` 下 rendering-and-ui、shapes、ui-pointer-session、ui3-layers、whiteboard）、表面任务树 B–F 与父任务的 `prd.md`／`design.md`／`task.json`／`handoff.md`、Draw3 5 个文件、Bar 18 个文件、PageControl 2 个、UI3 13 个、`InkeysHeadlessTests` 3 个。
- 未跟踪：表面 B–F 的 `research/` 目录、父任务 `research/prestart-review.md`（以及本文件）。
- 判断：路径范围与记忆 `ui3-hosted-surface-parity-state.md`（B–F 实现“提交统一放最后”）一致，**没有发现本任务树以外的未提交改动**；但未逐文件核对每处改动都属于表面树。

## 6. 不确定项

1. **纹理 D 的实机问题内容不明**：`12-04-texture-d-ui3-animation/implement.md` 第 44 行与父 `handoff.md` §6 只写“仍有问题待修”，Trellis 与记忆都没有记录具体现象，需要用户重新描述。
2. **“未 push”记录过时**：见 5.2。记忆 `MEMORY.md` 与多份状态记忆仍写“未 push”。
3. **记忆与任务文件的状态矛盾**：
   - `midterm-step3-planning-state.md` 的描述写“全部未提交”，正文写已提交 `47462b63`／`0683b707`／`8567dfb5`；12-04 傍晚“未提交”的裁定改动实际已提交为 `f8782456`／`9088b985`。
   - `12-02-midterm-step3-whiteboard-window/handoff.md` §1、§7 仍写“规划文件均未提交、还没有任何代码改动”，已过时；同 prd 的 S7 行仍写“规划完成、待开工”。
   - `11-16` prd 的 Optimus 行写“自动档已恢复原逻辑（2026-11-22，未提交）”，但 `cd942ed0` 已提交并推送。
   - S1–S6 的 `implement.md` 勾选项全部未勾（共 142 项），实际均已实现并提交；S6 的 `task.json` 仍为 planning。
   - 记忆 `uink-eraser-shape-official-field.md` 要求 1.1 把 `eraserShape` 升为官方字段；归档 C1.4（`archive/2026-11/11-24-uink-1-1-adaptation/prd.md` 第 36 行、`research/codex-investigation-20261125.md`）已改为官方 `nib` 字段并删除私有字段。该记忆可视为已完成，但未逐字段核对代码。
4. **`09-04-ppt-canvas-uink-lifecycle` 的 16 个未勾项**是否已由 `8de54747` 完成不明；C1.4 之后其存储设计已被取代。
5. **`11-02-ui3-status-indicator` 规范更新**是否完成不明（未勾选，但有 PR 审阅修正提交）。
6. **第4步实机分项**（Win8.1 PTP、Win10 Pointer+DM 等）：任务以“用户实测基本无问题”归档，哪些分项已实测不明。
7. **S5c“控件晚于画布”与第1步若干已知遗留**是否已被纹理树或表面任务树覆盖，不明。
8. **记忆索引缺项**：`merge-draw-into-move-state.md`、`tests-only-when-necessary.md`、`unattended-run-commit-at-end.md` 三个记忆文件存在但未列入 `MEMORY.md`。
9. **`feature/pptcom` 分支**与 13 条旧 stash 的用途不明，记忆中没有记录。
10. **窗口合同 5–6 条环境相关失败**原因未定位（S4 `research/acceptance.md`），是否与代码无关只能在干净桌面确认。
