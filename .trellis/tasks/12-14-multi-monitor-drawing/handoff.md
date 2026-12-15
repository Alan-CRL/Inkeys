# 多显示器绘图 · 交接记录

## 1. 当前状态

- 2026-12-14：规划完成并获用户批准开工（挂机执行）。按子任务顺序实施，未提交。
- 分支：`feature/multi-monitors`（基于 `refactoring/draw` 的 `5915f63d5`）。

## 2. 进度（每个子任务完成后更新：快照路径、构建/测试结果、Codex 复审轮次与结论）

| 子任务 | 状态 | 快照 | 备注 |
|---|---|---|---|
| mm-display-sensing | 已完成（未提交） | `%TEMP%\inkeys-codex\mm\mm1\snapshot-end.patch` | 构建通过；display/setting 专项通过；Codex 4 条已修，P1 复核并入子任务 2 复审；锁屏下窗口合同 2 项 Z 序假失败待解锁复测 |
| mm-window-adaptation | 已完成（未提交） | `%TEMP%\inkeys-codex\mm\snapshot-after-mm4.patch`（累计） | 宿主屏跟随（工作区准备、白板返回前、显示快照回调、PPT 轮询兜底）；翻页控件按放映屏；ULW 只提交像素 + NORESIZE；Codex 三轮已修 |
| mm-bar-cross-monitor | 已完成（未提交） | 同上 | 按指针判屏、身份化场景屏、交接帧对齐；已知限制 1 条（越界即刻松手落点） |
| mm-page-device-canvases | 模型原语完成（未提交） | 同上 | 每屏一套运行态 + 页级日志/设备表；多屏编排移交 5/7；设计修订见其 design.md 末节 |
| mm-per-monitor-surfaces | 单窗口跨屏方案已实现（未提交，待用户确认架构） | — | 桌面宿主=全部屏外接矩形（启动即跨屏、显示变化跟随）；PPT 仍在放映屏；落笔按落点所在屏锁存标尺/笔宽（`MonitorDrawingScale`，预设宽度按落笔屏重新解析）；多屏开关关闭=原单屏 |
| mm-whiteboard-per-monitor | **阻塞：待架构裁定** | — | 单窗口方案下“各屏独立平移”需多视图渲染；白板暂仍只在主屏 |
| mm-cross-monitor-strokes | 跨屏实时书写随单窗口天然成立；D7 已实现（识别组跨屏按最新一笔的屏） | — | 内存中跨屏墨迹保持一笔（单窗口内拆段会使半透明接缝叠加），拆段改在 UInk 保存时进行（子任务 8），读回按分组合并 |
| mm-uink-multi-display | 8A/8B/8C（留档）/8D 已实现（未提交，未实机）；8C-5（崩溃日志跨布局重映射）延后 | — | 见 §5.1、§5.2；`--draw3-device-journal-only`、`inkStrokeModelerTestTests` 的 desktop/paged/uink 套件、`--draw3-hidden-test`、`--draw3-parked-desktop-exit-test` 通过；Codex 复审 8C/8D 进行中 |
| mm-per-monitor-freeze | 已实现（未提交，未实机） | — | 放大镜宿主随画布同范围（`ApplyDrawpadBounds` 同步移动；启动即跨屏），源矩形取宿主屏幕范围 |

## 3. 待用户裁定（挂机期间按最保守等价方案继续，记录于此）

- **【2026-12-15 用户纠正，已定】每个显示器一对独立画布窗口。** 原始需求第 4 条和已批准的子任务 5 设计都规定了这种做法：跨屏鼠标笔画由落笔窗口持有 Capture 继续报坐标，RTS 鼠标输入本身没有问题。挂机期间我改用“单窗口跨屏”，并把它记成“待裁定”，这是偏差，不是用户留下的选择。现按子任务 5、7 的原设计改回每屏窗口；单窗口跨屏相关代码须撤除，返工清单见 §6。
- **【已改回，12-15 上午】D9 规定开关关闭时 UInk 仍写新格式（只有一块屏的画布）。** `DesktopInkUsesDisplaySplit` 改为显示布局已知即写显式 Display 设备（单屏也一样），布局未知才写旧格式；对应无头断言已更新。
- 下面一条“待用户确认 · 架构”作废，仅保留作记录。

- **【待用户确认 · 架构】每屏绘图的实现方式（2026-12-15）**。核对代码后发现：`DrawingController::Run` 是上万行的单目标主循环，L2/热前像/tileReadiness/平移/形状编辑等“按目标”的状态都是其局部变量，且通过引用绑定唯一的 `WindowController`/`InkRenderer`/`TransparentPresentationController`；窗口服务的置顶、穿透、NonRude、工作区事务也都按“一对画布窗口”设计。真正的“每屏一对画布窗口 + 每屏呈现目标”需要重构整个绘制引擎主循环、Host 会话/输入/RTS 与窗口服务，挂机且无法实机观察时风险过高。
  - **挂机期间采用的保守方案（可逆、只在多屏开关开启时生效）**：桌面工作区的画布窗口对覆盖所有显示器的外接矩形（单窗口跨屏），PPT 仍只在放映屏（子任务 2 的宿主屏机制）。效果：每块屏都可书写；鼠标跨屏一笔天然连续（同一窗口持有捕获，等价于你描述的“落笔窗口继续报坐标、墨迹画到另一屏”）；纠正/橡皮/识别在同一逻辑画布上不受影响；参数按落笔点所在屏取。墨迹在内存中保持一笔，**保存时按屏拆分（带接缝外延与分组号），读回时按分组合并**；拓扑变化时按屏变换（必要时才拆段）。
  - **代价**：显示器之间的外接矩形空隙占用显存；跨不同刷新率的屏共用一条交换链（失去每屏独立翻转）；“桌面画布非全屏（底行）”选项只作用于一块屏；白板“各屏独立平移”（D1）在单窗口下需要多视图渲染，**暂未实现**，白板仍只在主屏。
  - **需要你决定**：接受单窗口方案（后续在其上补白板多视图），还是坚持每屏独立窗口（需另立“Draw3 多目标重构”大任务）。
- 实现层面的修订：子任务 4 改为“每屏一套完整运行态 + 页级撤回顺序”，取代原设计的“页级单历史、每项带设备”，理由见该子任务 design.md 末节。

## 3.1 Codex 使用记录

- 子任务 1：1 轮（4 条全修）。子任务 2：首轮提前结束重跑 1 次；共 3 轮（7+3+… 条，已修，余 0）。子任务 3：3 轮（余 1 条记为已知限制）。曾出现 1 次服务端 `max_output_tokens` 提前结束，重试成功。

## 3.2 已知限制（跨屏单窗口方案，挂机期间记录）

- 全部屏外接矩形任一边超过 8192 px 时退回只在主屏绘图（D3D 10 级纹理上限，Codex 复审 P1）。
- RTS 触摸方向按画布窗口所在的一块屏判断：横屏与竖屏触摸屏混用时，另一块屏的触摸面积橡皮可能按错误轴换算。
- “桌面画布非全屏（保留底行）”选项只扣除一块屏的底行（选项默认关闭）。
- UInk 保存时图形整体归其包围盒中心所在屏（不按屏裁剪）；读回缩放时图形只平移、不做非等比缩放。
- 主栏：指针越界后新屏环境上屏前（约一帧）立即松手，落点按“等价局部坐标”。
- 白板仍只在主屏（等待架构裁定）。
- 多屏 8：`desktop-live` 崩溃日志仍是单画布（窗口客户区坐标），崩溃恢复按当前布局直接装入；崩溃前后布局相同时正确，布局变化时墨迹位置可能偏移（不丢失，仍随页保存）。
- 多屏 8：隐藏页（不在场显示器的墨迹）只在内存与 Clear/退出留档中，不进 `desktop-live`；进程崩溃时只在既有留档与旧日志中保留。
- 多屏 8：运行中拓扑变换后撤回降为冷读级（变换前的逐笔撤回不再可用，Clear 撤回点仍可用）；屏回来后跨屏笔的两段各自独立（组号不同，不再拼接）。
- 多屏 8：全部可见墨迹都在不在场屏上时，撤回 Clear 的冷读恢复（只剩隐藏页、可见页为空）可能失败。

## 4. 集成时须提醒用户的实机项

- 实际改分辨率/缩放/插拔时的广播与 5 秒兜底（看日志“显示快照 generation=…”）；混合 DPI（本机两屏均 96 DPI，未改系统设置）。

- Win7 / WARP / 兆芯 / x64 / ULW 回退下的每屏画布与定格；真实副屏触摸与笔；不同刷新率组合；三屏以上；真实 PowerPoint/WPS 副屏放映。
- 第3步遗留的 S3 ULW 尺寸回写修复（子任务 2）需 Win7 实机。

## 5. 子任务 8 剩余步骤（接手按序执行）

1. **8B 编解码**：`uink_model.cppm` 的 `UInkInk`、`UInkClear` 增加 `std::optional<uint64_t> inkeysGroup`；`uink_codec.cpp` 解码 Ink/Clear 时在跳过 `extra` 处读出键 `x-inkeys-group`（uint），`uink_codec_encode.cpp` 有值时写 `extra: {"x-inkeys-group": n}`；L3 `ExportDraw3PageToUInkV11`/`ImportUInkV11Page` 在快照 `group` 与模型字段之间映射；图形根部件同样处理（`shape_uink_v11.inl`）。更新 `.trellis/spec/native-desktop/uink-storage.md`（放宽“只允许 object.style.extra”，登记键名语义，1.2 升官方）。
2. **8C 存储与桌面接入**：`uink_store` 目录键改为 `(pageGuid, deviceGuid)`，去掉写入器的单设备锁，`ReadUInkPage` 按键读；`MakeDraw3UInkV11FileHeader` 支持显式 Display 设备列表（`hardware.id` = 显示器身份、`scaleFactor` = DPI/96）；`Draw3.PagedInkStore`（Desktop）每页写 N 条设备记录、读回 N 条后经 `MatchDraw3UInkDisplays` + `MergeDraw3PageDisplays` 合并；不在场设备的页保留原样随保存写回（运行时放在 `InkPage` 的其他 `DeviceKey` 画布，不渲染，清空时一并清掉——需把 `ApplyCanvasClearDocument` 的“只清默认画布”改为全部画布）；设备集合或几何变化时换新文件整写（参照 `RotateFile`）；逐笔追加（C1.6b）在跨屏笔或多设备文件上先退化为整页写。`DesktopInkSnapshots` 与 `RecoverySession` 读回接受显式设备。白板/PPT 本期仍单设备（隐式），不改。
3. **8D 运行中拓扑变换**：显示快照变化时对桌面活动页按 D5 变换——推荐实现：用 8A 的拆分（旧布局）+ 合并（新布局）重建当前页并冷装（撤回降为冷读级），重建后发布足迹与缓存。
4. 每步：构建、`--draw3-device-journal-only`、UInk 相关回归（inkStrokeModelerTest.sln 的 `uink_*` 测试需单独构建该解决方案）、Codex 复审。

### 5.1 8C 实施方案修订（2026-12-15，挂机期间按风险取舍）

- **已完成**：
  - **8A/8B 复审修正**：Codex 复审共 6 条，第 5 条不适用（运行时每个操作一个撤回步），其余已修正：
    - 新增私有键 `x-inkeys-part`（段序，0 不写）；图形首部件写 `x-inkeys-group`。
    - 合并按 (group, part) 排序，接缝用 0.5 px 容差；布局变化后已分开的段保持为独立笔画。
    - 两个采样点之间穿过的中间屏也能分到该段。
    - 图形中心随分辨率移动，按 √(sx·sy) 等比缩放；线宽乘 sw/s，抵消 √|det| 的放大。
  - **L3**：
    - 新增 `Draw3UInkV11PageContext::displays`；`implicitDevice=false` 时登记 Display 设备（`hardware.id` 存身份，`hardware.scaleFactor` 存缩放）。
    - 导出时写 `deviceGuid`；新增 `ReadDraw3UInkDisplayDevices`。
  - **L2**：新增 `PublishUInkSnapshotFile(span<const UInkCanvas>)`，一页的多个设备画布一次性发布。
  - **测试**：`--draw3-device-journal-only`（含落盘往返）通过；`inkStrokeModelerTestTests` 的 `--uink-file-only`、`--uink-store-only`、`--uink-v11-draw3-only` 通过。
- **不改 L2 分页写入器的页目录。** 改键会牵动整页写、逐笔追加、搬页、整理、半页截断等崩溃安全协议，挂机期间无法实测，风险过高。改为以下方案：
  1. **留档 `desktop\`（Clear/退出）真正按屏分画布。**
     - 保存请求带上布局（各屏 Display 设备 + 画布窗口原点）和隐藏页。
     - 共有 ≥2 个设备时拆分并多画布发布；否则仍写旧格式，字节不变。
     - 读回（Clear 撤回重载、冷返上一区间）按身份匹配后合并，不在场的进隐藏页。
  2. **`desktop-live` 崩溃日志保持单画布逐笔追加。**
     - 多屏时文件头登记一个覆盖画布窗口的 Display 设备（身份 `inkeys:canvas`，画布挂在它上面），并登记各物理屏（不带画布）。
     - 布局变化时换新文件整写。
     - 读回（冷返、崩溃恢复）先按文件内布局拆分，再按当前布局合并，不在场的进隐藏页。
     - 隐藏页不进日志（已知限制：崩溃时只在既有留档和旧日志中保留）。
  3. **运行时隐藏页。**
     - DrawingController 持有桌面页的隐藏设备页（设备描述 + 快照）。
     - 保存留档时作为额外的设备画布写入。
     - 清空时一并清掉（清掉前已写进 Clear 留档）。
  4. **8D 运行中拓扑变换。**
     - 显示布局变化时，桌面页 = 合并(拆分(当前页, 旧布局) ∪ 隐藏页, 新布局)，然后冷装（撤回降为冷读级）。
     - 未匹配的设备页进隐藏页：拔屏后墨迹隐藏，插回后恢复。
- **布局来源**：Host `PumpDisplayScale` 已有窗口客户区的屏幕坐标和 Display 快照（身份、主屏、DPI）。把它们扩展为 `DesktopDisplayLayout` 发布到 WindowController，绘制线程取快照使用。

### 5.2 8C/8D 实施记录（2026-12-15）

- Host `PumpDesktopDisplayLayout`（每次 `PumpBridgeState`）：按 Start 时登记的桌面画布 HWND（与活动目标无关）计算客户区原点与相交显示器（身份 UTF-8、边界、DPI/96、主屏），内容变化才递增 revision 发布到 `WindowController::SetDesktopDisplayLayout`。
- DrawingController：
  - `appliedDesktopLayout` 记录桌面页坐标所属的布局。
  - `desktopInkLayout()` 用这个已应用布局加隐藏页构造 `DesktopInkDisplayLayout`；显示器 GUID 由 `DesktopInkDisplayGuid(身份)` 确定。
  - Clear/退出（含冷态退出）的留档保存和两条留档读回（撤回 Clear 重载、冷返上一区间）都带上布局。
  - Clear 时清空 `environments_.desktop.hiddenDisplays`，隐藏页记在 `DesktopClearRecovery::hidden`；撤回 Clear 时放回。
  - `applyDesktopDisplayLayout` 放在命令循环中（`active.empty()`、settleRecoveryDurable 之后）。仅在桌面为当前场景且页常驻时执行；几何不变且没有隐藏页时只更新已应用布局。
  - 执行重排的步骤：结束图形焦点 → 拆分旧布局并合并新布局 → `MaterializeCanvasPage` 冷装 → 整页写 desktop-live → 同样变换 Clear 撤回点。
  - 失败时按 revision 记下，不再重试；日志行为 `[DesktopLayout] remap …`。
- DesktopInkSnapshots：
  - 保存时设备数（在场 + 隐藏）≥ 2 走 `SaveSplitSnapshot`（多画布发布，逐画布冷读预检），否则仍走旧路径，字节不变。
  - 读回时，文件头有显式设备就走 `LoadSplitSnapshot`（校验同页、设备已登记且不重复、无 Clear、隐式 Workspace），合并结果放回执的 `snapshot`，不在场的放 `hidden`。
- **自检结果须重跑**：此前用 `& exe '--x' *> log` 记录的自检不等待 GUI 进程，那批“通过”无效。现用 `%TEMP%\inkeys-codex\mm\selftest.ps1`（管道等待，只跑 IdtMain.cpp 中逐字出现的参数）。12-15 已用它重跑 `--draw3-hidden-test`、`--draw3-parked-desktop-exit-test`，均通过。最终门禁须按此脚本重跑全部相关自检。
- 12-15 误把两个不存在的参数当自检运行，它们以产品模式在 Build\ARM64\Debug 启动，已 `taskkill /F` 结束。该目录的 `Inkeys\Save\Ink` 可能留下这两次的会话记录（仅调试构建目录）。
- **Codex 复审 8C/8D**：
  - 一轮 8 条，全部已修：只剩隐藏页时退出留档；拼不上的段把接缝点裁到本屏边界；崩溃恢复接受多画布 Clear 留档；旧格式留档按保存布局重排；重排后作废旧坐标的热撤回记录；图形手柄拖动、多笔构造、多指手势期间延后重排；无 object 的图形写组号；设备与画布一一对应。
  - 二轮复核：5 条确认修好；3 条部分修好、1 条新 P2，已补：只穿过中间屏的两点段两端都裁到本屏、裁剪时笔宽按比例插值、清前快照已落盘释放时也作废旧坐标热撤回记录、Host 与发布端按“是否显式设备”判定格式。
  - 三轮复核：4 项确认修好，新发现 1 条（合并循环中先裁剪会破坏后续段的接缝拼接），已改为全部拼接后统一裁首尾。
  - 四轮复核：确认修好，又发现 1 条边界情形（末段只在边界点上相交时未裁剪），已改为允许退化区间。
- **最终验证（2026-12-15，锁屏状态下）**：
  - Debug ARM64 整解决方案构建通过。
  - `InkeysHeadlessTests --no-window` 全量通过（无 FAIL，`PASS animation correctness`）。
  - `inkStrokeModelerTestTests` 的 `--uink-file-only/--uink-store-only/--uink-v11-draw3-only/--desktop-ink-snapshots-only/--paged-ink-store-only/--presentation-pages-only` 全部通过。
  - 产品自检 15 项按 selftest.ps1 在最终构建上重跑：14 项一次通过。`--draw3-eraser-hidden-test` 首次在 `actual size-boundary points survive UInk save/read/import` 失败，单独重跑两次都通过；该检查走单设备导出、发布、读回，不经过多屏分支，结果还依赖实时擦除诊断，判定为时序偶发。
  - Release ARM64 整解决方案构建通过（5 分 12 秒）。
  - 机器全程锁屏，窗口合同类测试的锁屏假失败本次未出现（全量无头测试通过）；GUI 实机项仍待用户解锁后验证。
- 8C-5（`desktop-live` 文件头登记布局，崩溃恢复跨布局重映射）延后。原因：需要在 PagedInkStore 里按布局换文件并处理“先写新文件、再退旧登记”的崩溃窗口，属于崩溃安全协议，挂机期间无法实测。

## 6. 改回每屏独立窗口：返工清单（2026-12-15 晚，调查中，待补全）

- **保留（与窗口架构无关）**：
  - **子任务 1**：显示身份、拓扑兜底、DisplayObserver 顶层窗口、设置开关与多语言。
  - **子任务 3**：主栏跨屏。
  - **子任务 2**：PageControl 按放映屏、ULW 只提交像素加 `ULW_EX_NORESIZE`、`WM_DPICHANGED` 触发刷新、`RequestSetBounds` 基础设施（宿主范围改为按屏）。
  - **子任务 4**：`DeviceJournal.h`、`SwitchPageDevice`、`SetActiveDevice`（每屏窗口要用到）。
  - **D7 识别组**（落笔屏标尺）。
  - **UInk L1–L3**：`x-inkeys-group`/`x-inkeys-part`、显式 Display 设备头、多画布发布、`MatchDraw3UInkDisplays`、`ReadDraw3UInkDisplayDevices`。
- **撤除（单窗口跨屏专用）**：
  - `IdtMain.cpp` 的 `spanCanvas`。
  - `ResolveCanvasHostBounds` 的 virtualBounds 分支。
  - 放大镜随画布跨屏（`ApplyDrawpadBounds` 移动 Mag 宿主，`SubmitSource` 取宿主矩形）——改按子任务 9 方案 A 每屏一组。
  - 运行时整页拆分/合并：`applyDesktopDisplayLayout`、隐藏页旁挂、`SplitDesktopInkPage`/`MergeDesktopInkPages`、`SaveSplitSnapshot` 的拆分写法。改为每屏设备画布直接导出；不在场设备的画布留在 InkPage 里不渲染（子任务 4 §5）。
- **返工 / 新做**：
  - **子任务 5（核心）**：每屏一对画布窗口，Draw3 多目标（渲染资源组、呈现会话、视图、帧节拍、输入按 HWND 分派、每窗口 RTS、按目标的显示标尺）。
  - **子任务 7**：跨屏鼠标笔（落笔窗口 Capture，世界坐标换算到各目标绘制；抬笔按屏拆段并外延，同组撤回）。
  - **子任务 6**：白板每屏窗口与独立视口。
  - **子任务 8**：
    - 改为每设备画布直接保存/读回。
    - 拓扑变化按设备变换（`TransformDeviceContent`）。
    - D9：开关关闭时也写显式设备（单屏画布）。
  - **子任务 9**：每屏一组放大镜宿主。

### 6.1 分阶段实施计划（2026-12-15 晚，依据 `12-14-mm-per-monitor-surfaces/research/engine-multitarget-map.md` 与 `window-input-map.md`）

每阶段都要求单屏行为不变：只有一个目标时，绑定为空操作、状态交换为恒等。每阶段跑构建、全量无头测试与产品自检，做完由 Codex 复审。

- **P0 撤除跨屏单窗口的窗口几何**：
  - `IdtMain.cpp` 的 `spanCanvas`/放大镜改写；
  - `ResolveCanvasHostBounds` 的 virtualBounds 分支；
  - `ApplyDrawpadBounds` 移动 Mag 宿主；
  - `SubmitSource` 宿主矩形。

  运行时拆分/合并与隐藏页旁挂在单窗口只覆盖一块屏时不生效，留到 P7 换成每设备实现时一并删除。
- **P1 渲染资源组**：
  - 把 `InkRenderer` 按尺寸的表面抽成 `TargetSurfaceResources`，`Bind(group)` 用成员交换换入（照 `SwapManualCanvasTarget`）；
  - 会话持有自己的组，ULW/DComp 读会话组而不是 `renderer->backBufferTexture`；
  - 按 DPI 的形状圆角与激光常量随组设置。
- **P2 多目标会话与目标表**：
  - `PresentationSessions` 改为按 `DeviceKey` 的列表；`EnvironmentTargetTable` 每个环境一组目标；
  - Host 允许启动后增删副屏目标；T0–T5 按目标组推进；`PumpDisplayScale` 按目标算 `DisplayScale`/`PenWidth::Context`。
- **P3 窗口层每屏画布对**：
  - 副屏画布对用旁表记录（仿白板候选窗口，不扩角色枚举）；随显示订阅在 owner 线程创建、销毁、重定位；owner 设为主屏 `DrawpadPresentation`；
  - 穿透、选择态、NonRude、区域、工作区事务、PPT/白板显隐、`CaptureCommandSnapshot` 都扩到组；定格排除列表加入副屏画布；
  - 产品侧把每屏目标交给 Draw3。
  - 风险：主栏不以副屏 Drawpad 为 owner，Z 序须实机验证。
- **P4 输入按窗口分派**：
  - `WindowController` 每个 HWND 一组生产者状态（`pointerContacts_`、`mouseInput_` 等），消息按 HWND 分派；
  - 每个画布窗口一个 RTS，接触键加窗口序号；
  - 鼠标兼容与 WM_POINTER 鼠标由落笔窗口 `SetCapture`，继续上报客户区外坐标。
- **P5 DrawingController 逐目标循环**：
  - `presentation_` 改指针；按目标的局部量打包成 `TargetFrameState`，在边界交换；同一边界 `SetActiveDevice`；
  - `kDefaultDeviceKey`/`currentRasterKey` 改用活动设备；笔画光栅按目标分组；
  - 合成与呈现逐个有脏区的目标；只等驱动目标的可等待对象，其他目标未就绪则跳过；
  - 落笔锁存目标及其标尺与笔宽上下文。
- **P6 跨屏实时笔（子任务 7）**：
  - 实时 L1/L0 加平移（着色器常量的空闲 padding）与每目标 L1 记账，越界后墨迹实时画到另一屏；
  - 抬笔时按屏拆段并外延，经 `PageDeviceJournal` 同组撤回；
  - 图形跨屏裁剪；橡皮对各设备画布生效。
- **P7 UInk 每设备（子任务 8 返工）**：
  - 每个设备画布直接导出与读回；不在场设备的画布留在 InkPage、不渲染，保存照写，清空照清；
  - 拓扑变化按设备变换（`TransformDeviceContent`）；
  - D9：单屏也写显式 Display 设备；
  - 删除整页拆分/合并的运行时路径。
- **P8 白板每屏窗口（子任务 6）**。
- **P9 定格每屏一组放大镜宿主（子任务 9 方案 A，先做双控件最小验证）**。

### 6.2 进度（2026-12-15 晚）

- **P0 完成**：
  - 撤除 `IdtMain.cpp` 的 `spanCanvas`（画布与放大镜覆盖外接矩形）；
  - 撤除 `ResolveCanvasHostBounds` 的 virtualBounds 分支（现为 PPT 放映屏，否则主屏）。
  - 放大镜随主画布对移屏、`SubmitSource` 取宿主矩形，属于子任务 2 的宿主屏跟随，保留并改注释。
- **P1 完成**：
  - `InkRenderer::SurfaceGroup` 与 `BindSurfaceGroup` 成员交换（`Draw3.Renderer.cppm` 类末尾、`Renderer.cpp` 的 `SwapSurfaceGroup`）；
  - `--draw3-renderer-upload-test` 新增往返切换断言并通过。
- **回归**：Debug 构建通过；`--draw3-hidden-test`、`--draw3-environment-retarget-test`、`--state-mode-production-test`、`--page-control-hidden-test`、`--draw3-parked-desktop-exit-test`、`--draw3-whiteboard-storage-test`、`--draw3-ulw-pipeline-test`、`--draw3-history-raster-test` 均通过。
- **下一步 P3**：窗口服务新增副屏画布对旁表与命令（创建/销毁/移动；穿透、显隐、NonRude、区域、置顶、工作区事务、`CaptureCommandSnapshot`、定格排除列表）。

### 6.3 进度（2026-12-15 早，在场实施，最多 4 路并行）

- **P2 完成（我）**：
  - Host 附属目标表：每个副屏一个会话加一个资源组；后端与桌面主会话一致，只保留样式回调。
  - 退休失败时保留，等成功再销毁。
  - 设备、后端或尺寸变化时重建，会话代次随之递增。
  - 落笔按 `down.target` 锁存所在屏的标尺。
- **P3 完成（子代理）**：
  - 窗口服务副屏旁表：`RequestSecondaryCanvasPairs`、`SetSecondaryCanvasesSuppressed`、`SetSecondaryExtendedStyleFlags` 等。
  - Z 序：副屏排在主 Drawpad 下方，主栏等弹出窗口始终在上。
  - PPT、白板与切换期间隐藏副屏并发空集合；定格排除列表包含副屏。
  - 报告：`12-14-mm-per-monitor-surfaces/research/p3-window-layer-report.md`。
- **P4 完成（子代理）**：
  - `AttachSecondaryWindow`、每窗口 RTS、接触键 (target, tcid, cid)。
  - 报告：`research/p4-input-report.md`。
  - Codex 复审 3 条，已交回该子代理修正。
- **P5 完成第一版（我）**：
  - `withTargetScope`：渲染资源组、会话 impl、`SetActiveDevice`、帧状态与尺寸一起交换。
  - F18 与 F20/F21 按目标分区；`currentRasterKey` 与 `Run` 内设备键改用活动设备；提交与清空按笔或运行态所属设备进行。
  - 副屏首次显示整页重放；副屏合成后直接 `Present`；空闲门禁加入副屏待做工作；失败有重试上限。
  - 撤回取最新文档序号所在设备；重做按撤回目标栈逆序；清空连带清掉副屏。
  - 副屏上暂不支持激光与图形工具。
- **Host 输入对齐**：
  - 输入 owner 线程在 `ServiceInputOwner` 开头按期望集合挂接副屏窗口；RTS 模式下每窗口建一个 RTS。
  - 停产时 `StopSecondaryInput`。
- **构建与测试**：全量 Debug 构建通过（`Draw3.ContactMeasurementSession.obj` 未随模块接口变化重编，touch 后通过）。
- **待办**：
  - P5/Host 的 Codex 复审；
  - 无头全量测试与自检门禁；
  - **P7 留档与崩溃日志包含副屏设备**（现在只写主设备，副屏墨迹不落盘，优先）；
  - P6 跨屏实时笔与抬笔拆段；
  - P8 白板；
  - P9 定格。

### 6.4 进度（2026-12-15 上午，在场实施，最多 4 路并行）

- **Codex 复审（P5/Host 11 条、P3 4 条、P4 3 条）已全部修正**：
  - 清空保留其他设备运行态；
  - 被拒副屏接触交出到物理终态；
  - 批次只在同一目标内继承，解析后再查副屏准入；
  - 重做栈改为（页 GUID, 设备键, 组）并以锚点序号作废；
  - 可用性、撤回、清空统一为“已绑定设备”集合，不在场设备只在 CPU 侧清空；
  - `SetActiveDevice` 强异常保证并前置；
  - 输出目标变化强制整帧；
  - 消失目标的接触直接按取消退役；
  - 视图身份带设备键；
  - 副屏初始化失败走挂起退休；
  - 附属目标接触键改为别名表；
  - 副屏首帧通知（`SetSecondaryCanvasPresentedCallback`，带窗口代次）；
  - `DetachSecondaryWindow` 返回 bool，Host 保留未确认的解除挂接；
  - 首帧连续失败后 500 ms 退避重试。
- **第二轮 Codex（P3/P4）新提 5 条**：
  - 首帧通知代次、首帧退避由我修；
  - 输入层 3 条交回输入子代理。
- **P7**：
  - 退出留档带上附属屏设备页（`desktopInkLayout(page, runtime)`，与同屏旧隐藏页合并）；
  - 恢复/撤回整页替换时搬运其他设备画布与运行态（`CarrySecondaryCanvases`/`CarrySecondaryRuntime`）；
  - 桌面页有附属屏墨迹时不逐出；
  - 读回时附属屏的隐藏页在该屏目标绑定且设备画布为空时装回（`restoreHiddenSecondaryPages`）。
  - Clear 留档仍只含主设备（附属屏清空不可撤回，已知限制）。
- **P6（第一版，抬笔后生效）**：
  - 落笔屏保留整笔（越界部分由窗口裁掉）；
  - 越界部分用 `SplitStrokeByMonitors`（`Draw3.CrossMonitorSplit.h`，子代理实现并带无头测试）按屏拆段外延，帧末在各目标作用域内以与落笔段相同的操作序号追加（`AppendCrossMonitorPieceCpu`），该目标 L2 权威重建；
  - 撤回时同序号的其他屏最新操作一并撤回，重做按组一次完成并统一重新编号。
  - 未做：越界部分的实时显示、图形裁剪、多笔识别跨屏。
- **P9**：交窗口层子代理按方案 A 实施（先做双放大镜控件最小验证）。
- **P8 白板**：未开始。

### 6.5 进度（2026-12-15 中午）

- **P6 实时预览**：
  - 书写中越出落笔屏的部分每帧画进对方目标的 L1。
  - 抬笔后等该目标按历史重建完成再擦，空闲门禁等预览擦净。
- **P7 补充**：
  - 撤回清空能装回附属屏（只在内存留底）。
  - 读回隐藏页时按屏几何变换。
  - 退出合并同屏隐藏页时先变换再追加。
  - D9 已改回。
- **P9 完成（子代理）**：
  - 每个副屏画布对附带一组放大镜，定格事务按组执行；拓扑变化先退出定格。
  - 同进程双放大镜控件已用半屏探针验证，双物理屏未验。
- **P8**：
  - 窗口层与产品层由子代理完成：副屏白板窗口归主白板所有，带 TOOLWINDOW|NOACTIVATE，显隐跟随主白板，首帧门不豁免；白板期间发布白板目标。
  - Draw3 侧：
    - Host 按工作区建会话（`SecondaryModeFor`）；
    - 绘制线程按工作区筛目标（`SyncSecondaryWorkspace`）；
    - 书写、撤回、重做、清空放行白板；
    - 翻页与背景变化后整页重绑重放；
    - 背景按屏 DPI（`targetDpiScale_`）；
    - 平移锁定起始屏，在其作用域内平移、整页重放；
    - 视口记忆只存主屏；
    - 白板页有副屏墨迹时不逐出；
    - 重建提交与故障封口跳过附属目标笔画；
    - 控件输入只在主屏注册。
  - **未做**：
    - 白板副屏墨迹落盘（白板多设备 UInk，子任务 8）。退出时只记日志 `secondary_device_strokes=… not_persisted`。
    - 副屏光标与形状编辑浮条按屏（R6/R7）。
    - 平移惯性按主屏标尺。
    - 白板跨屏拆段。
- **自动化覆盖**：
  - `--draw3-hidden-test` 新增双目标用例 MM00–MM16，覆盖：副屏书写、跨屏拆段、成组撤回/重做、清空与撤回清空、撤下目标。
  - 由此发现并修正：销毁中的副屏窗口解除挂接等满 5 s。
- **门禁（锁屏前后）**：
  - 无窗口全量 0 失败；建模器 6 组全过；产品自检均过。
  - `--draw3-eraser-hidden-test` 偶发 1 次（尺寸边界往返），重跑通过，属既有偶发项。
  - 锁屏下 `--draw3-whiteboard-window-test` 的截图检查失败，结果无效，须解锁后重跑。
  - `--window-contract-only` 的 5 条设置窗 Z 序失败经排除实验确认与本树无关。
- **本机限制**：当前只检测到一块活动显示器（`SM_CMONITORS=1`），所有双屏实机验证待副屏接上。

### 6.6 纠正子任务 8 的偏差（2026-12-15 中午）

- §5.1 中“不改 L2 分页写入器的页目录”是挂机期间按风险自定的取舍，不是用户裁定；它偏离了子任务 8 已批准的设计（design §1 的 L2/L4、§5）。后果：白板与 PPT 的副屏墨迹不能落盘，`desktop-live` 仍是单画布。
- 现在按原设计补做：
  - **L2**：页目录按 (pageGuid, deviceGuid) 建键，整页写、追加、搬页、整理、截断恢复、整文件重写都支持多设备。交新子代理实施。
  - **L4 与 DrawingController 接线**（白板、PPT 按设备存读，desktop-live 按设备）：由我随后完成。

### 6.7 进度（2026-12-15 下午）

- **L2（子代理）**：
  - 分页文件层页目录按 (pageGuid, deviceGuid) 建键，提供 `Create(span)`、`AppendPage(span)`、`AppendContent(span)`、`RelocatePage(key)`、`BeginRewrite`/`RewriteCanvas`/`CommitRewrite`/`AbortRewrite`、`ReadUInkPage(key)`。
  - 单设备字节不变。
  - Codex 复审两轮共 4 条已修：多画布写前登记必须持久化、同页 pageIndex 一致、替换后重开核对文件身份、临时文件删不掉时保留所有权重试。
- **L4（子代理）**：
  - `PagedInkSaveRequest::deviceSnapshots`：Full/Clear/Append 整页原子写，页修订仍按页。
  - `PagedInkPageResult::deviceSnapshots`：各读页路径都返回。
  - `SetDisplayDevices(devices, primary)`：设备表变化时在安全点整文件重写。
  - `ImportPagedInkRecoveredPages`：崩溃恢复按页分组。
- **DrawingController/Host 接线（我）**：
  - **设备键**：附属设备键按显示器 GUID 登记（`EnsureSecondaryDeviceForGuid`），身份 → 键另有缓存。
  - **保存**：白板整页保存与桌面活动区间整页写带上副屏设备画布（`CaptureDeviceSnapshots`）。有墨迹却拿不到 GUID 时拒写、页保持为脏。
  - **读回**：冷读与崩溃恢复装回副屏画布（`installDeviceSnapshots`，先准备再提交）；装回失败的页标 `devicesIncomplete`，不做整页写入。
  - **设备表**：每圈按显示器变化调用 `SetDisplayDevices`（主屏在前）。恢复时先登记文件头里的显示器设备。
  - **逐出**：只有写不出去的副屏墨迹阻止逐出。
  - 桌面恢复在本次已有副屏墨迹时不覆盖。
- **已知限制**：
  - 两次启动之间更换主显示器时，与主屏同 GUID 的副屏画布跳过写出并记日志。
  - 副屏的逐笔追加未接（副屏墨迹靠整页写落盘，崩溃窗口为一次空闲保存的间隔）。
- **门禁**（下午，已解锁时）：
  - 无窗口全量 0 失败；建模器 6 组全过；隐藏类产品自检全过。
  - `--draw3-whiteboard-window-test`、`--draw3-eraser-hidden-test`、UI3 三项在解锁状态下全过：锁屏期间的失败确认是锁屏所致。
  - `--window-contract-only` 新用例全过，只剩 5 条既有设置窗 Z 序失败。
  - 用户使用机器时不再跑会弹窗的自检。

### 6.8 剩余（2026-12-15 晚）

- L4 接线的 Codex 第三轮核验已确认修复，无新 P1/P2；线程局部设备表现在由 `Run` 入口设置、退出时清除。
- **R7 副屏画布光标未做**：副屏窗口目前一律显示系统箭头（`Draw3.WindowControl.cpp` 中副屏的 `WM_SETCURSOR`）。要实现需要两件事：
  - 副屏窗口按目标发布笔与鼠标的光标采样（`SecondaryRtsSinkAdapter` 现为空实现）；
  - 每个附属目标有自己的 `CursorLayerFrame` 与上层光标槽，在其作用域内暂存并随副屏呈现提交。
- **R6 形状浮条按屏**：副屏禁用图形工具，暂不适用。
- 双屏实机验收与最终签名提交待用户在场。
