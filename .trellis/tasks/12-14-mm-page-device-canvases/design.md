# 多屏 4 · 设计

## 1. 现状（r2）

- `InkPage{pageGuid_, canvases_}` 已支持按 `DeviceKey` 多画布（`Draw3.InkDocument.cppm:157-172`）；`InkCanvas{device_, viewport_, strokes_}`（`:126-155`）。
- `ActivePage()/ActiveCanvas()` 固定取 `kDefaultDeviceKey`（`Draw3.Environments.cppm:590-599`）；生产代码 183 处。
- 每页运行态 `CanvasPageRuntimeState`（`Draw3.Environments.cppm:46-71`）：`history`、journal（`operations`、`operationCursor`、`operationFloor`、`appendOperationSequences`）、`beforeStates/afterStates`、`undoFloor`、Clear 边界、识别旁挂。
- `RenderItemState.strokeIndex`（`Draw3.InkHistory.cppm:110-125`）只指向单画布；`CanvasOperation{kind, item, before, after, operationSequence}` 每项一个 item（`:213-221`）。
- 提交 `CommitRuntimeStoredStrokeCpu`（`DrawingController.cpp:6461-6600`）；撤回 `undoCurrentPage`（`:31544-31670`）；纠正 `applyShapeCorrection`（`:31302-31420`）；识别事务 `applyRecognitionTransaction`（`:34045`）；清空 `ApplyCanvasClearDocument`（`:4225-4269`）；冷读拆组测试（`:19433-19438`）。

## 2. 设备表

- `DocumentDeviceTable`（放在 Environments 或 InkDocument 侧，开工核对决定）：`vector<Entry{DeviceKey key; wstring identity; SavedGeometry saved{x,y,w,h,scaleFactor}; bool present; optional<当前屏快照片段>}>`；按身份查找/分配；单屏或开关关闭时只有一个条目，身份 = 当前绘图面所在屏。
- 设备表随文档生命周期（桌面文档常驻；白板文档；每个 PPT 槽）。冷读时由子任务 8 的匹配结果填充；本子任务提供接口与默认填充（当前在场屏）。

## 3. 历史与 journal 的设备维度

- `RenderItemState` 增加 `DeviceKey device`；所有经 `strokeIndex` 取笔画处改为 `page.FindCanvas(device)->Strokes()[strokeIndex]`。
- **分组方案（开工核对二选一，倾向 A）**：
  - A：`CanvasOperation` 的 `item` 改为小向量 `items`（单项时与现在等价）；`Append` 撤回检查“组内各项均为各自设备最后可见项”，按逆序撤；`Replace` 保持单项。
  - B：`CanvasOperation` 保持单项，增加 `groupId`；撤回循环弹出直到组首。
  - 选择依据：热前像（`beforeStates/afterStates` 栅格令牌）是按操作还是按项记录；哪种对 `applyMovingPageHistory`、Redo、`appendOperationSequences` 改动更小。
- 条件原稿（`renderOnlyWhenLatest`）：可见性规则“后方不存在 active 非条件项”按**页级顺序**判定（跨设备），保持纠正语义不变。
- 识别回找（`LastVisibleItem` 前驱链、最近 6 笔 provenance）按页级顺序，跨设备。
- 热前像与合成缓存：键已带设备（`HistoryCanvasIdentity`、`InkHistoryRasterKey`），`currentRasterKey()` 改为按目标/设备取；本子任务内单目标，只需把 `kDefaultDeviceKey` 换成当前设备。

## 4. 清空

- `ApplyCanvasClearDocument`：快照整页（现已如此）；对页内全部画布 `ClearStrokes()`；不在场设备同样清空。跨清空撤回（`clearUndoHistory`、`boundaryFallback`、`LoadPreviousInterval`、桌面 `desktopClearRecovery`）恢复整页。

## 5. 不在场设备

- 设备表条目 `present = false` 的画布：渲染与命中跳过；冷读不为其建撤回项（子任务 8 调用时传入“仅在场设备建撤回项”）；保存照写；清空照清。
- 运行中 `present` 由 false 变 true：画布开始渲染；撤回栈不补项。

## 6. 内部入口（供 7、8）

- `AppendGroupedStrokes(page, span<{DeviceKey, InkStroke}>)`：一次提交多设备多笔为一个操作，走与单笔相同的足迹、热前像、识别旁挂、Redo 丢弃路径。
- `TransformDeviceContent(page, DeviceKey, Affine2D positionScale, float widthScale)`：变换该设备画布全部笔画（点坐标、逐点宽度、图形几何与样式线宽）与清空撤回快照中该设备画布；重建足迹；使该设备的热前像/合成缓存失效。非等比缩放下的图形：`Circle → Ellipse`，`Rectangle` 等保持，弧类按几何变换规则（开工核对 `shape_core` 的变换能力后定）。

## 7. 单屏不变的保证

- 先做“机械替换”（`kDefaultDeviceKey` → 设备表唯一条目）并跑全部单屏回归，确认零行为变化后再加分组与多设备逻辑。
- 新增分组逻辑只在“一个操作多项”时生效；单项路径保持原样。

## 开工核对修订（2026-12-15，取代 §3 的“历史项带设备维度”写法）

核对发现：撤回、热前像、`rasterState`/`beforeStates`/`afterStates`、`tileReadiness`、合成缓存全部建立在“一份运行态历史 ↔ 一个 L2”上；若改成页级单历史 + 每项带设备，每屏目标的光栅状态都要按设备过滤重算，改动面遍及约 100 处历史遍历。改为：

1. **每屏一套完整运行态（与现单画布等价）**：`CanvasPageRuntimeState` 增加 `device` 与 `inactiveDevices`（其他屏的运行态暂存）。`SwitchPageDevice(runtime, d)` 把设备 d 的运行态换到原位、原运行态进暂存；`DrawingEnvironments::SetActiveDevice(d)` 对当前环境所有已加载页执行切换并记录 `activeDevice`。现有约 160 处 `pageRuntimeStates[...]` 与 183 处默认画布访问因此自动作用于“当前屏”，不逐处改写；`ActiveCanvas()` 改为取 `activeDevice` 的画布（单屏恒为 `kDefaultDeviceKey`）。环境切换整体换入换出运行态向量，暂存随之迁移。
2. **页级共享部分**：跨屏撤回顺序与分组放在 `std::shared_ptr<PageLevelRuntime>`（含 `PageDeviceJournal`），切换设备时由换入的运行态继承同一指针，不随设备交换。
3. **`PageDeviceJournal`（纯逻辑，可无窗口测试）**：记录页级操作条目 `{设备列表, 分组号}`；撤回/重做给出要依次处理的设备序列（逆序）；清空条目覆盖页内全部设备；与各设备自身 journal 的 floor/游标对齐由调用方负责。单屏时不记录（零开销）。
4. **设备表 `DeviceKeyTable`（纯逻辑）**：显示器身份 ↔ `DeviceKey`（自 1 起分配；`kDefaultDeviceKey`=0 保留给单屏/开关关闭与旧文件），可序列化给 UInk（子任务 8）。
5. **编排在使用方**：多屏撤回/重做/清空的编排（按 `PageDeviceJournal` 结果逐设备切换并调用现有单设备路径）在子任务 5、7 落地时接入 DrawingController；本子任务提供模型、切换原语与纯逻辑测试，并保证单屏零行为变化。
6. 跨屏多笔识别（D7）、条件原稿跨屏的页级可见性：由子任务 7 在页级 provenance 上处理（本子任务不改识别）。

