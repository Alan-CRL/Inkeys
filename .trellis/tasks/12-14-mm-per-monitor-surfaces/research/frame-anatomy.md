# DrawingController::Run 每帧结构与多目标插入点（2026-12-15 调查，DC 行号为当日工作树，后续编辑会漂移，以 lambda 名定位为准）

## 帧阶段
- **主目标**：F0 环境推进 T0–T5；F1 帧设置；F3 激光资源；F4 `ProcessPendingResize`；F10 导航 `publishCanvasView`；F12/F13 命令、识别、控件、形状编辑；F17/F19 激光；F22 形状构造与 `processCanvasCommands`；F23 叠加物、光标、upperLayers；F24/F25 合成与 `PresentFrame`；F26。
- **按目标**：
  - F5 `PrepareManualCanvas`；F7 `BeginUlwFrame`；F8 `activeLayerRebuildPending`；
  - F11 L2 视口恢复（tileReadiness/viewportTilePlan，约 36037–36230）；
  - F18 每笔循环（L1 稳定前缀提交，约 37288–37601）；
  - F20 L0 实时（`refreshSharedLiveLayer` 约 37791–37828）；
  - F21 完成提交（`hasEndedStroke` 约 37829–38273）。
- **驱动目标**：F6 `PrepareFrameLatency` 阻塞等待（只等主目标）；F27 节拍等待（ULW 服务按目标）。
- **入口管线**：`processCommand` 28694（Down：`SceneTarget` 28737 → `RouteDown` 28766 → `initializeStroke` 28825）；`processCommandAndReconcile` 28827 在 28844 调用 `processCommand(record)`。

## 落笔
- **创建**：`initializeStroke` 27024 → `acquireStroke` 27670 → 锁存（27687–27790）→ `active.push_back` 27958。
- **锁存内容**：视口（`RefreshCanvasBinding` 27694 → `HitCanvasView` 27695）；标尺 `downMonitor`；笔宽上下文 27717–27727。画布不锁存，提交时用 `FindCanvas(kDefaultDeviceKey)` 重新取（6543、37901）。
- **插入点**：
  - `RuntimeStroke::target`（4400 附近）；落笔时设置（27690 后）；`retireEndedContacts` 里复位（35199）；
  - 续接候选只在同一目标内找（27296）；
  - 手掌与独立触摸检查只比较同一目标内的接触（27624/27640/27659）；
  - 28844 用 `withTarget(record->DownSnapshot().target, ...)` 包住 `processCommand`。
- **模块外**：`UpdateCanvasViewBinding`（`Environments.cppm:982`）改用 `activeDevice`；`RefreshCanvasBinding` 改用当前绑定组的尺寸。

## 实时笔与提交
- **F18 / F20+F21 不复制帧体，按目标分区**：
  - `all.swap(active)`；每个有笔的目标：`active = 过滤(all, T)`，绑定 T，执行该阶段，按成员记录存活；最后 `active` = 存活者。
  - 存活按成员判断，不按 `ended`：`retireEndedContacts` 会复位 `ended`。
  - F19 激光夹在中间，只在主目标执行，不能挪动：F21 要读激光的 `visibleDirty`。
- **F21 里默认设备的调用点**：
  - `CommitRuntimeStoredStrokeCpu` → `FindCanvas(kDefaultDeviceKey)`（6543）；`ActivePage()->FindCanvas(kDefaultDeviceKey)`（37900）；
  - `CapturePreimage` 38087、`compositionMaintenance` 38123、`appendCurrentOverviewItem` 25804；
  - `currentRasterKey` 25376。

  一律改用 `activeDevice`。`SetActiveDevice` 期间不得持有 `pageRuntime&`。
- **只在主目标执行**：`metricsState_`、`focusLayerCandidate`、`submitRecognitionRecord`。
- **崩溃恢复日志**：`submitStrokeAppend` 是页级的，副屏笔的恢复留给 P7。

## 合成与呈现
- 主目标的 F24/F25 原样保留。
- 在其后（约 38785）为副屏加一段：有脏区或须整帧时，`withTarget(T)` → `PrepareManualCanvas` → 非阻塞的就绪检查（尚无此接口，未就绪就跳过并保留脏区）→ `presentation_.DrawCanvas(force, Composite…)` → `presentation_.Present(rects, …)`（不走 `PresentFrame`，避免 `observer_.presented` 等主目标回执）。

## TargetFrameState（交换的状态）
- **Run 作用域**：`viewportRefreshPending`、`failedSettleGeneration`、`viewportTilePlan`、`viewportPlanRasterKey`、`viewportPlanCanvas`、`viewportTilePlanIndex`、`viewportRecoveryPending`、`sharedLayersRebuiltEpoch`、`viewportVisibleClear`、`tileReadiness`、`page/panOverviewDisplay`、`gesturePanRestore`、`panCachePhase`、`postStop*`、`pendingResidencyEviction`、`leadingCacheTiles`、`displayedOverviewStamp`、`idleOverviewAttempt`、`priorityRecoveryTiles`、`l2NormalizeNeedsFullPresent`、`activeLayerRebuildPending`、成员 `lastBoundViewRevision_`。
- **每帧局部**：`frameRegion`、`forceFullPresent`、`size`、`frameRects/frameBounds`。
- **共享**：`historyGpuCache`（键带 DeviceKey）、`rasterPipelineGeneration`、`compositionMaintenance`。
- **只属主目标**：`canvasClock`、`layerSlot`、`cursorClock`、`cursorLayer`、`frameOverlays`、滚动、选择态、激光。

## 步骤（约 350–450 行 DC + 40 行模块外）
1. `RuntimeStroke::target` 及其锁存、复位、续接与手掌过滤。
2. `TargetFrameState` + 交换 + `withTarget(T, fn)`：绑定资源组、交换会话 impl、`SetActiveDevice`、字段交换、`lastBoundViewRevision_`。
3. Down 包装；副屏拒绝激光与多段图形构造。
4. 设备键改用 `activeDevice`（`currentRasterKey` 与上文各点）。
5. 尺寸改用当前绑定组的 `viewportWidth/Height`。
6. F11 抽成 `serviceViewportRecovery(primary)`，主目标之后再对每个副屏调用。
7. F18 分区。
8. F20+F21 分区（含 `SetActiveDevice`）。
9. 副屏合成与呈现，加非阻塞就绪检查。
10. ULW 按目标服务（29168/29189 两个 lambda 与 35932）。
11. 空闲门禁加上“副屏有待做工作”。
12. 副屏尺寸变化（Host 已按尺寸变化重建会话）。
13. 设备丢失后重建全部资源组（Host 已按设备换代重建）。

## 难以按目标的部分
- **只在主目标**：激光（CPU 状态与粒子系统各一份）、形状编辑/焦点层/构造/识别 UI、光标时钟与叠加物。
- **仍取主目标值**：`window_.Size()`、`configuration_.dpiScale`（模型预测）。
- **撤回/重做/清空**：按 `PageDeviceJournal` 编排（子任务 4 设计）。清空清掉全部设备画布。
- **崩溃恢复日志**：按设备的恢复留给 P7。
