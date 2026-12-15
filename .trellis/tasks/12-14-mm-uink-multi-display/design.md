# 多屏 8 · 设计

## 1. 分层改动（r4 §1.1、§4）

| 层 | 文件 | 改动 |
|---|---|---|
| L0 模型 | `inkStrokeModelerTest/draw3/uink_model.cppm` | `UInkInk`、`UInkClear`、（图形根部件）增加 `extra` 保留字段（仅存 `x-inkeys-*` 键值）；`UInkHardware` 已有 `id/name/physical*/scaleFactor` |
| L1 编解码 | `uink_codec.cpp`、`uink_codec_encode.cpp` | Ink/Clear 的 `extra` 由 `SkipExtra` 改为“保留 `x-inkeys-` 键、跳过其余”；编码写出；页段解码允许一页多个 Canvas（按 `(pageGuid, deviceGuid)`）；首块 `undoId` 归零逻辑（`uink_codec.cpp:2950-2979`）保持按 Canvas |
| L2 文件 | `uink_store.cpp/.cppm` | 写入器不再锁定单一 device（`:731-733, 851-852`）；页目录键 `(pageGuid, deviceGuid)`（`uink_store.cppm:37`）；`AppendPage/AppendContent/RelocatePage/Compact` 多设备；新增“完整重写为新文件”（写新 Header Extension） |
| L3 适配 | `uink_draw3_v11.cpp/.cppm`、`shape_uink_v11.inl` | 导出写显式 Device（替换 `:66-72` 的隐式）、文件头写 `devices`（`:841-850`）；`Draw3UInkCanvasSnapshot` 按设备；分组号写入/读出；Clear 每设备一个；读回按设备导入 |
| L4 场景 | `Draw3.PagedInkStore.*`、`Draw3.DesktopInkSnapshots.*`、`Draw3.RecoverySession.*` | 页读取身份检查（`Draw3.PagedInkStore.cpp:593-625`）改为每设备；确认记录与驱逐许可按 `(pageGuid, device)`；桌面快照读回（`Draw3.DesktopInkSnapshots.cpp:437-456`）接受显式设备；崩溃恢复读新格式 |
| Draw3 | `DrawingController.cpp`（`CaptureCanvasTail :1722-1758`、`CaptureStrokeForAppend :1761-1786`、冷读 `:3163-3204`） | 按设备导出/追加；冷读按匹配结果把各设备 Canvas 放进设备表与对应 `InkCanvas`，分组号交给子任务 4 的冷读分组 |

## 2. 分组号

- 页内分组号 `x-inkeys-group`（uint）：同一操作的各段/各 Clear 同号；单段操作也可写（或省略，读回按单项）。编号在页内单调，跨 Canvas 共享编号空间。
- 写在：Ink 根 `extra`、图形根部件 `extra`（图形多部件仍按 SHAPE-11 同 Canvas 同 `undoId`）、Clear `extra`。
- 读回：同页各设备 Canvas 中同分组号的块合为一个撤回组（顺序按分组号）；不在场设备的块不进撤回栈（子任务 4）。
- `undoId` 仍按 Canvas 内规则编号（规范合规）；第三方读取器按 Canvas 各自撤回（可接受）。

## 3. 设备与匹配

- 文件设备 GUID：每个文档设备表条目一个稳定 `deviceGuid`（随文档持久，重写时不变）。
- 匹配（读回时）：
  1. `hardware.id` 精确匹配当前快照身份；同 id 多块按保存时 `(y, x)` 顺序与当前同 id 屏的 `(y, x)` 顺序配对。
  2. 保存时主屏（`x == 0 && y == 0`）未匹配，且当前主屏未被第 1 步占用 → 映射到当前主屏。
  3. 其余未匹配 → 不在场。
  4. 开关关闭时：只有一个绘图面；文件中与其匹配的设备显示，其余不在场（同规则）。
- PPT：唯一设备直接映射到当前放映屏。
- 旧文件隐式 Device：视为“保存时主屏、几何未知”→ 映射到当前绘图面所在屏，不做 D6 变换。

## 4. 拓扑变换

- 变换入口：子任务 4 的 `TransformDeviceContent(page, device, scale(sx, sy), widthScale)`。
- 运行中：Display 订阅检测某在场设备的 `pixelWidth/Height` 或 DPI 变化 → `sx = 新宽/旧宽`、`sy = 新高/旧高`、`widthScale = 新DPI/旧DPI` → 对当前已加载页（含清空撤回快照）变换；设备表更新保存几何 → 标记文件头已变 → 下一个安全点整文件重写。旋转（方向变化导致宽高互换）按新宽高比例处理，不旋转内容（记为已知限制）。
- 读回：`sx = 当前宽/文件宽`、`sy = 当前高/文件高`、`widthScale = 当前 DPI/(文件 scaleFactor×96)`；`scaleFactor` 缺失时 `widthScale = 1`。
- 白板视口：随坐标同比例缩放（视口是设备像素）。

## 5. 整文件重写与逐笔追加

- `PagedInkStore` 增加“文件头已变”标志：设为真后，逐笔追加停用（改为整页写），在下一个安全点（翻页、离开环境、空闲定时）把全部页（含未加载页：从旧文件读出后按新设备表重写）写入新文件并原子替换；完成后清标志。
- 跨设备两段逐笔追加：沿用“多块追加前写前登记”，登记扩为多设备片段；恢复时按登记截断，保证要么全有要么全无。
- 桌面 desktop-live 的 `RotateFile` 机制复用。

## 6. 合同更新

- `uink-storage.md`：显式设备、每设备 Canvas、私有分组键 `x-inkeys-group` 的位置与语义、每 Canvas 最多一个 Clear、整文件重写时机、读回匹配与变换规则、1.2 升官方字段计划。
