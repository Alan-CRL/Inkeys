# Research: UInk 1.1 持久化与页面生命周期（多显示器按 Device 拆分 canvas）

- **Query**：UInk 1.1 在哪里读写、文件结构与规范条款；笔迹坐标空间与已保存的屏幕/DPI 元数据；桌面/PPT/白板页面何时保存与重读、撤回如何持久化、Clear 如何表示；格式与代码是否已支持一页多 canvas；相关归档任务的约束；半透明墨迹的存储与渲染（拆段重叠会不会叠加 alpha）。
- **Scope**：内部（代码 + `.trellis` 规范与任务）。规范只读了仓库内的本地副本，没有联网核对官网。
- **Date**：2026-12-14

> 缩写：`DC` = `Inkeys/Inkeys/Drawing/Draw3/Draw3.DrawingController.cpp`；`V11` = `inkStrokeModelerTest/draw3/uink_draw3_v11.cpp`；`SPEC` = `.trellis/tasks/archive/2026-11/11-24-uink-1-1-adaptation/research/uink-v11-spec.md`（UInk 1.1 Beta 单文件版副本，2685 行；`11-26-ink-append-recovery/research/uink-v11-spec.md` 与它逐字节相同）。

---

## 0. 速览

1. **UInk 1.1 规范本身就支持“一页在多块显示器上各有一个 Canvas”**：Header Extension 的 `devices` 注册 Display（虚拟桌面像素 `x/y/width/height`，可选 `hardware{id,name,physicalWidth/Height,scaleFactor}`），Canvas 用 `deviceGuid` 区分，同页共享 `pageGuid/pageIndex`（SPEC:574、607–642、1146–1149）。坐标单位是“所属 Device 的像素”，**文件不记录 DPI**（DEV-1/DEV-2，SPEC:1015–1016）。
2. **Inkeys 目前三个场景都只写隐式 Device**：不写 `devices`，Canvas 不写 `deviceGuid`，Header `deviceNum = 1`；L3 导出在上下文不是隐式 Device 时直接拒绝（V11:66–72）。L2 写入器只接受一个 Device、页目录以 `pageGuid` 为键；页段读取要求恰好一个 Canvas。桌面快照的读回校验也要求隐式 Device。
3. 笔迹以 **Canvas 本地物理像素**原样写入与读回；没有任何 DPI/分辨率换算或重缩放代码。dpiScale 只影响图形重建精度与旧矩形圆角判定。
4. 撤回持久化：只写“未撤回项（含被纠正隐藏、带 `renderOnlyWhenLatest` 的原稿）+ 最多一个 Clear + 上一区间”，不写重做；自产每笔一个 `undoId` 组，读入时同组多笔会被拆成逐笔撤回。**规范的 `undoId`、Clear、`renderOnlyWhenLatest` 都只在单个 Canvas 内有效**（INK-3、CLEAR-2、INK-15），没有跨 Canvas 撤回组的官方表达。
5. 现有唯一的私有字段通道是图形根对象的 `object.style.extra`（`x-inkeys-*`）。Ink/Canvas/Clear/Device 的 `extra` 在解码时被跳过且模型里没有字段；规范合同写着“不写任何私有 extra，唯一例外是 `object.style.extra`”（uink-storage.md:27）。
6. 渲染按笔画独立合成：笔画内部用 MAX/MIN 合并覆盖，笔画之间逐条 source-over。**拆成两段后，只要两段画在同一张表面上并且有重叠，重叠处就会叠两次 alpha**；规范 INK-10 也要求荧光笔整条一次合成。

---

## 1. UInk 1.1 在哪里读写、文件结构与规范

### 1.1 代码分层（权威合同：`.trellis/spec/native-desktop/uink-storage.md:11–19`）

| 层 | 文件 | 作用 |
|---|---|---|
| L0 模型 | `inkStrokeModelerTest/draw3/uink_model.cppm`（`kUInkVersion = 11` :16，`kUInkMaxCoordinate = 1e7` :21） | `UInkHeader` :67、`UInkHardware` :76–84、`UInkDisplayDevice` :86–92、`UInkDevice` :108–117、`UInkHeaderExtension` :131–137、`UInkViewport` :139–144、`UInkInk` :193–207、`UInkShapeObject` :280–290、`UInkClear` :336–340、`UInkCanvas` :350–371 |
| L1 编解码 | `uink_codec.cpp`（3871 行）、`uink_codec_encode.cpp`（1617 行）、`uink_codec.cppm` | `DecodeUInk/DecodeUInkStream`（整文件或页段两种模式，`UInkStreamContext` 在 uink_codec.cppm:35–42）、`EncodeUInkDocument/EncodeUInkHeaderPrefix/EncodeUInkPage` |
| L2 文件 | `uink_store.cpp/.cppm` | `UInkPagedFileWriter::{Create, AppendPage, AppendContent, RelocatePage, Compact}`、`ReadUInkPage`、`ReadUInkStoreFile`、`ReadUInkStoreFilePrefix`、`PublishUInkSnapshotFile`（uink_store.cppm:70–142） |
| L3 Draw3 适配 | `uink_draw3_v11.cpp/.cppm`、`shape_uink_v11.inl`、`shape_uink_standard.inl` | `ExportDraw3PageToUInkV11`、`ImportUInkV11Page`、`MakeDraw3UInkV11FileHeader`、`SpliceUInkV11PreviousInterval`、`ImportDraw3UInkV11File`（uink_draw3_v11.cppm:211–238） |
| L4 场景服务 | `Inkeys/Inkeys/Drawing/Draw3/Draw3.PagedInkStore.*`（白板 + PPT + desktop-live）、`Draw3.DesktopInkSnapshots.*`（桌面 Clear/退出留档）、`Draw3.PresentationPages.*`（PPT 页元数据纯函数） | 保存、加载、驱逐、整理、逐笔追加 |

UInk 库源码同时编进 `Inkeys.vcxproj`、`inkStrokeModelerTest.vcxproj`、`inkStrokeModelerTestTests.vcxproj`（uink-storage.md:9）。日志模块 `Log::Module::UInk`（`[UInkRead]/[UInkWrite]/[UInkQueue]/[UInkCompact]`，uink-storage.md:107、117）。

### 1.2 文件结构

- **主文件 `*.uink` 是连续的 MessagePack 对象流**，没有外层数组（FILE-6，SPEC:538–543）。没有 JSON 清单，也不是 ZIP 容器。可选的同名资源包 `*.uink.extra` 是 ZIP，只放 Media 资源（SPEC:99–113、753–777）；Draw3 跳过 Media（`mediaSkipped`，uink_draw3_v11.cppm:172），所以不使用资源包。
- 对象顺序：`Header`（Type 0，固定 `array(7)`：`type, version, guid, deviceNum, workspaceNum, pageNum, time`，SPEC:832–866）→ 可选 `Header Extension`（Type 1，Map：`devices`、`workspaces`、`extra`，SPEC:902–911）→ 若干 `Canvas`（Type 2）→ 各 Canvas 之后的内容块 `Ink`（3）/`Media`（4）/`Shape`（5）/`Clear`（6）（FILE-3，SPEC:540）。
- 每个 Canvas 只代表“某页在某个 Device 上的某个图层”。**唯一键是 `(Workspace, Device, pageGuid, layerIndex)`**（CANVAS-5，SPEC:1149）。同一个键再次出现时，后一个连同全部内容整体替代前一个（FILE-8，SPEC:558），按页追加就靠这条规则。
- 场景类型 `workspaceType`：`0` 屏幕批注、`1` 白板、`2` PPT，`128+` 私有（SPEC:925–931）。

### 1.3 规范文档在哪里

- 本地副本：`SPEC`（规划时下载，网页版 `https://www.inkeys.top/standard/intro.html`，单文件 `https://www.inkeys.top/dist-standard/uink-v11/spec.md`，SPEC:77、143）。旧版 1.0：`.trellis/tasks/archive/2026-09/09-01-uink-file-persistence/research/uink-v10-spec.md`。
- 项目权威合同：`.trellis/spec/native-desktop/uink-storage.md`，场景行为见 `draw3-integration.md` 与 `whiteboard.md`。

### 1.4 与多显示器相关的规范条款（摘自 SPEC）

**Device / Display**
- DEV-1：Display 的 `x/y/width/height` 用**系统虚拟桌面像素**；Canvas 的坐标与笔宽用**所属 Device 的像素**（SPEC:1015）。
- DEV-2：**文件不记录 DPI 缩放**。需要保持视觉大小的软件可以调整 `viewport.scale`（SPEC:1016）。
- DEV-3：Device 的 `x/y` 不得当作 viewport 使用（SPEC:1017）。
- Display 字段：`x,y` int32（可为负），`width,height` uint32（>0）（SPEC:1029–1036）。`hardware`（只用于 Display）：`name`、`id`、`identifiers`、`physicalWidth/Height`（原生分辨率）、`scaleFactor`（float32，“保存时系统的显示缩放比例，仅供参考”），SPEC:1038–1049。
- DEV-4：`hardware` 不参与坐标计算；硬件匹配不上时，读取器仍用保存的几何或当前显示区域继续加载（SPEC:1051）。
- 回退：完整级以下的读取器只显示第一个注册 Device 的 Canvas，“或由软件让用户选择”（SPEC:1097）。

**注册表与隐式单例**
- HEXT-3/4：没有注册表时为隐式单例（隐式 Device = 当前渲染目标的整个显示区域），Canvas 省略 `deviceGuid`（SPEC:942–943）。
- HEXT-5：一旦注册了显式 Device，每个 Canvas 都必须写能查到的 `deviceGuid`；**同一注册表内不得混用显式与隐式**（SPEC:944）。
- HEXT-6：隐式时 Header `deviceNum = 1`（SPEC:945）。

**页面、Canvas 与多 Device**
- FILE-7：页由 `pageGuid` 标识，在 Workspace 内按 `pageIndex` 排序（SPEC:557）。
- FILE-9：核心级读取器每页取第一个注册 Device 上的 Canvas；没有就按注册顺序找第一个有该页的 Device（SPEC:559）。
- FILE-10 / CANVAS-23：一页在某个 Device 上的视口始终铺满该 Device，Canvas 不保存边界（SPEC:560、1223）。
- CANVAS-2：同一页在多个 Device 上的 Canvas 共享 `pageGuid` 与 `pageIndex`（SPEC:1146）。CANVAS-15：同一张幻灯片在多个 Device 上时共享 `pageGuid` 与 `slideId`，**内容各自独立**（SPEC:1189）。
- 常见场景表：“双屏同步翻页的白板：一个 Workspace；同一页在两个 Device 上各有一个 Canvas，共享 `pageGuid` 与 `pageIndex`，笔迹各自独立”（SPEC:574）；“双屏各自翻页：每块屏幕一个 Workspace”（SPEC:575）。完整示例是“两块显示器上的同一页 PPT”（SPEC:607–642，第二块 Display `x = 3840`）。
- CANVAS-8：`viewport`、`background`、`pageState`、`pageKind`、`binding` 只写在第 0 层，属于“某页在某个 Device 上”（SPEC:1155–1157）。所以白板背景和 PPT 绑定要在每个 Device 的 Canvas 上各写一份。

**viewport**
- 换算公式：`deviceX = (canvasX − viewport.x) × scale`（SPEC:1203–1211）。缺省为 `{0,0,1}`（CANVAS-16）。笔宽也乘 `scale`（CANVAS-17）。Device 尺寸变化时左上角不动，可见范围向右下扩大或缩小（CANVAS-18，SPEC:1215）。**不支持旋转、错切与非等比缩放**（CANVAS-20，SPEC:1217）。

**内容与撤回**
- INK-3：`undoId` 从 0 开始只增不减；“对象流中 `undoId` 相同且连续的内容块”是一个撤回组（SPEC:1344）。FILE-15：`contentId` 在每个 Canvas 内从 0 连续编号（SPEC:582）。SAVE-12：按页追加的新版本中，两者都从 0 开始（SPEC:692）。**这些编号都只在单个 Canvas 内有意义，规范没有跨 Canvas 撤回组。**
- INK-6：坐标和宽度以 Device 像素为单位（SPEC:1350）。
- INK-10：荧光笔必须先生成整条覆盖区，再作为整体以 alpha source-over 合成一次，不得逐段合成（SPEC:1357）。
- INK-11：Erase 只作用于**同一 Canvas** 中在它之前的 Ink 与 Shape（SPEC:1358）。
- INK-15 `renderOnlyWhenLatest`：末尾最新组按**每个 Canvas** 判定（SPEC:1369–1377）。
- SHAPE-11：一个图形对象的全部部件必须在**同一个 Canvas** 中连续出现并共享 `undoId`（SPEC:1668）。SHAPE-14：`id` 重复时相关部件退化为独立 Shape（SPEC:1671）。L3 把图形 UUID 的作用域视为整个文件（V11:1104–1113）。
- CLEAR-2：Clear **只作用于它所在的 Canvas**，不影响同一页的其他 Device（SPEC:2028）。CLEAR-4：Clear 独占一个撤回组（SPEC:2033）。CLEAR-8：不得用新 Canvas、新图层、全屏 Erase 或私有字段模拟 Clear（SPEC:2043）。CLEAR-9：Inkeys 每页最多保留一个 Clear（SPEC:2044）。

**保存与追加**
- SAVE-7：只有文件中**最后一个 Canvas** 可以继续追加内容块（SPEC:681）。SAVE-10/11：按页追加时，一页在多个 Device 上的每个 Canvas 单独替代，只追加改过的那些（SPEC:690–691）。
- SAVE-18：**新增、删除或修改 Device 与 Workspace 注册项必须完整保存**，因为 Header Extension 在文件开头，无法追加（SPEC:704–708）。SAVE-20：增量写入不得修改 Header（SPEC:716）。
- TYPE-4：软件私有字段必须放进所在 Map 的 `extra`（SPEC:2273）。PRESET-5：私有预设名用 `x-厂商-名称`（SPEC:2311）。VER-7：完整保存同一逻辑文件时，不得改变已有 Device 的 GUID（SPEC:2576）。

### 1.5 产品目录布局（uink-storage.md:50–57）

```
<root>\desktop\YYYY-MM-DD\HHmmssfff_<请求GUID8>[_n].uink        桌面每次 Clear / 退出一个快照
<root>\desktop-live\YYYY-MM-DD\HHmmssfff_<文件GUID8>[_n].uink   桌面活动区间与进程内返场暂存
<root>\whiteboard\YYYY-MM-DD\HHmmssfff_<文件GUID8>.uink         每个 Draw3 运行实例一个
<root>\presentation\<文稿名≤40>_<key8>\YYYYMMDD-HHmmssfff_<文件GUID8>.uink  每个运行实例每份文稿一个
```

`root = <exe>\Inkeys\Save\Ink`。每个进程只写自己用 `CREATE_NEW` 新建的文件。

---

## 2. 笔迹坐标空间与已保存的屏幕/DPI 元数据

### 2.1 内存中的坐标

- `StoredInkPoint{x,y,width}` 的 `x/y` 是 **Canvas 本地物理像素**，`width` 是完整直径，模型不做 DPI 换算、视口变换或裁剪（`.trellis/spec/native/runtime-and-rendering.md:1039`）。Canvas 没有固定宽高（:1041）。输入样本是绑定窗口的客户区物理像素，进程是 PerMonitorHighDPIAware（input-and-ink.md:836）。
- 笔宽配置以 DIP 计，只在 `CanvasDiameterForTool → CanvasWidthPx` 转换一次：`idealCanvasWidthPx = widthDip × systemScale`（pen-width.md:19、23）。**“历史 uink/撤销几何保持原物理语义，不对读取墨迹重乘 DPI”**（pen-width.md:25）。
- `InkViewport{x,y,scale}` 只接受有限坐标、`|x|,|y| ≤ 1048576` 且 `scale == 1`（`Draw3.InkDocument.cpp:15–21`；`kInkCanvasViewportLimitDip` 在 `Draw3.InkDocument.cppm:51`）。
- 白板窗口覆盖主显示器的完整 `rcMonitor`（whiteboard.md:88），桌面和 PPT 的画布对应各自窗口的客户区。坐标原点就是窗口左上角。窗口几何由其他调研负责。

### 2.2 写出时保存了什么

- 点原样写入：`ink.points.push_back({point.x, point.y, width})`（V11:125–139）。只有矩形/方形橡皮会在边界做等面积换算（V11:36–45、136–137）。
- **Device**：导出上下文 `Draw3UInkV11PageContext{workspaceGuid, workspaceType, implicitDevice = true, dpiScale}`（uink_draw3_v11.cppm:95–102）。`ValidPageContext` 在 `implicitDevice == false` 时直接返回失败（V11:66–72）。`MakeDraw3UInkV11FileHeader` 只生成 `workspaces`，从不生成 `devices`（V11:841–850）。`ExportDraw3PageToUInkV11` 只设置 `canvas.workspaceGuid`，从不设置 `deviceGuid`（V11:876–881）。
- **viewport**：只有 `scale == 1` 才能导出（V11:868–870），而且只在平移非 0 时写（V11:881）。白板平移写 `{x, y, 1}`（uink-storage.md:33）。
- **DPI**：`dpiScale` 只传给图形重建，作为 `shapes::BuildOptions.displayScale`（V11:622、938；`shape_core.h:134–139`）。它不进文件。文件里没有分辨率、显示器、DPI 或 `hardware`。会话恢复记录（`Draw3.RecoverySession.*`）里也没有屏幕字段（grep `dpi|monitor|resolution|screen` 无命中）。
- 生产调用方传入的是当前 `configuration_.dpiScale`：白板 `DC:29739–29744`，PPT `Draw3.Host.cpp:140–146`，桌面快照 `Draw3.DesktopInkSnapshots.cpp:347、373、460`。
- 历史：C1.4 需求 R10 曾要求“1.1 需要记录 DPI 缩放或统一单位”（`11-24.../research/uink-1-1-draw3-requirements.md:45、93`）。定稿规范选择不记录（DEV-2）。

### 2.3 读回如何映射到屏幕

- `ImportUInkV11Page` → `ReadCanvasContent` → `ReadV11Ink`，点直接成为 `Draw3UInkStrokeSnapshot.points`，没有任何坐标变换（V11:589–711、145 起）。`ReadPageMetadata` 保留 `canvas.deviceGuid`（V11:563）。viewport 只在 `scale == 1` 且平移在 ±1048576 以内时采用，否则回退并计 `counts.viewport`（V11:578–586）。
- 在 Draw3 目录内 grep `rescale|ScaleStroke|TransformStroke|resizeCanvas` 没有生产代码命中。`WM_DISPLAYCHANGE/WM_DPICHANGED` 只用于窗口与 RTS 通知（`Draw3.Host.cpp:5715–5731`），不会改写笔迹。
- **所以分辨率或 DPI 与保存时不同，或运行中发生变化时**，墨迹仍在相同的 Canvas 物理像素位置、保持相同的像素宽度。屏幕变小时，超出部分看不见但不会删除（另见 draw3-integration.md:708“区域外笔迹不删除、不改写持久化”）。DPI 变化后，笔迹相对 DIP 界面会显得变粗或变细。
- 唯一与 DPI 相关的读回差异是旧版矩形：只有当 `cornerRadius == min(4 × displayScale, 半短边)` 时才还原为旧矩形，否则作为 Compound 显示并计 `legacyRectangle`（`shape_uink_v11.inl:1274–1277、1084–1092`；设计依据 `11-24.../design.md:258`）。

---

## 3. 页面生命周期、撤回持久化与 Clear

### 3.1 白板与 PPT（`PagedInkStore`，uink-storage.md:170–177；draw3-integration.md:204–209、693–700）

- **写入时机**：
  - Clear 时追加“上一区间 + Clear”。**确认落盘后**才释放上一区间的内存副本 `boundaryFallback`。
  - 翻页、离开工作区或文稿、退出时，追加该页完整记录。能撤回到上一区间时写“上一区间 + Clear + 当前区间”，否则只写当前区间。
  - 空白页不写，不写重做，不做任何“修正”（uink-storage.md:170）。
  - `Application.CrashRecoverInk` 开启（默认开）时，每次抬笔还会异步追加单笔（C1.6b，uink-storage.md:227–251）。
- **驱逐/卸载**（第 3 步 D3，`.trellis/tasks/12-02-midterm-step3-whiteboard-window/prd.md:120–130`）：PPT 与白板翻页即卸载非当前页，离开环境时卸载整个环境；返回时冷读 UInk。重做（含 Clear 后的重做续接）可以丢，撤回靠重读恢复。**写入时机就是卸载的时候**：卸载前写完整记录，确认后才丢内存。冷读后只能逐笔撤回（含橡皮）以及跨最近一次 Clear 撤回；形状编辑的旧版本不保留（:126、129）。卸载条件与许可见 uink-storage.md:174、draw3-integration.md:1072。
- **冷读**：worker 线程上 `ReadUInkPage`（按页目录读页段）→ 校验身份 → `ImportUInkV11Page`（`Draw3.PagedInkStore.cpp:581–629、697`）→ 绘制线程上 `MaterializeWhiteboardPage`。最后一步把 Clear 之前的笔画放进 `runtime.boundaryFallback`，并设 `intervalOrdinal = 1`、`previousClearUndoAvailable = true`（DC:3176–3204）。PPT 跨 Clear 撤回用 `LoadPreviousInterval`，只读该页最后一个版本中 Clear 之前的部分（draw3-integration.md:208）。
- **页读取的身份检查**（`Draw3.PagedInkStore.cpp:593–625`）：页段必须恰好一个 Canvas；拒绝 `temporaryDevice/temporaryWorkspace`；`workspaceGuid`、`layerIndex == 0`、`pageIndex`、`binding`、`slideId` 必须与确认记录一致；Clear 的位置必须等于确认记录的 `clearContentId`。确认记录按 `pageGuid` 存，每页只有一个边界。
- PPT 补充：一份文稿一个显式 Workspace（`workspaceType = 2`，`hostId = PresentationKey`）；两个 lane 各用自己的 `pageGuid`；删除的幻灯片写 `pageState = 1`（Retained）；结束页写 `pageKind = 1`（draw3-integration.md:204）。首次进入 lane 用 `LoadLane` 批量读取（:207）。

### 3.2 桌面（`DesktopInkSnapshots` 与 desktop-live）

- **Clear 留档**：每次 Clear（以及重做 Clear）在 CPU Clear 成功后，把被清空的当前区间写成一个快照文件，文件里不带 Clear；退出时写当前区间（uink-storage.md:171）。写入时快照里含 Clear 就拒绝（`Draw3.DesktopInkSnapshots.cpp:363–367`）。发布用 `PublishUInkSnapshotFile`（:398）。
- **读回校验很严**（`Draw3.DesktopInkSnapshots.cpp:437–456`）：恰好一个 Canvas；`usesImplicitWorkspace && usesImplicitDevice`；Header 的 `pageNum/workspaceNum/deviceNum == 1`；Canvas 没有 `workspaceGuid/deviceGuid`；`pageIndex = 0`；不含 Clear。只要写入显式 Device，现有读回就会判为 `InvalidFile`。
- **desktop-live**：`PagedInkFileKind::Desktop`，隐式 Workspace 与 Device。离开桌面时写 Full，返场时读回。C1.6b 下首笔建文件，之后续接；Clear 时 `RotateFile` 换文件（uink-storage.md:248–249）。跨 Clear 撤回用 `desktop\` 留档快照（uink-storage.md:171；draw3-integration.md:1072）。

### 3.3 撤回历史如何写进文件

- 运行时：每页一个 `CanvasPageRuntimeState`，包含 `history`（`CanvasRuntimeHistory`）、`operations`、`undoFloor`、`intervalOrdinal`、`boundaryFallback`、`clearRedoContinuation/clearUndoHistory`（`Draw3.Environments.cppm:46–71`）。操作只有 `Append | Replace` 两种，每个操作对应一个 `RenderItemId`（`Draw3.InkHistory.cppm:214–221`）。**没有多项撤回组**，撤回一次只撤一个可见项（`UndoLastVisible`，:231–232）。
- 导出快照 `CaptureCanvasTail`（DC:1722–1758）只读取 `kDefaultDeviceKey` 那个 Canvas（:1726），只取 `item.active` 的项，**每项一个 `undoId = output.strokes.size()`**（:1751），被纠正隐藏的原稿带 `renderOnlyWhenLatest` 导出（:1737–1752）。单笔追加用 `CaptureStrokeForAppend`（DC:1761–1786），同样只读默认 Canvas。
- 快照结构 `Draw3UInkCanvasSnapshot{deviceGuid, pageGuid, pageIndex, pageNumber, slideId, viewport, retained, strokes, operations, intervalOrdinal, background, endScreen, binding}`（uink_draw3_v11.cppm:67–85）。`operations` 是含 Clear 的有序日志，`intervalOrdinal` 表示当前投影位于第几个 Clear 之后。
- 读回时 L3 的 `UndoNumbering` 会重新编号（V11:544–558、699）。产品层把同组多笔**拆成逐笔撤回**并计数（`CountWhiteboardSplitUndoStrokes`，DC:3163–3173、3181、3196；uink-storage.md:114“外来多笔同组读成逐笔撤回”）。只有图形对象的多个部件仍作为一项（SHAPE-11）。
- 编号规则：每个 Canvas 版本 `contentId` 从 0 连续；`undoId` 从 0 单调；自产每笔一组，图形全部部件同组；Clear 独占一组；**每页最多一个 Clear**（uink-storage.md:28）。L1 解码会把首块 `undoId != 0` 改回 0，倒退的改为前值，并记 `ContentSequenceRecovered`（`uink_codec.cpp:2950–2979`）。Clear 与相邻块同组时该块无效（:3528–3530）。

### 3.4 Clear 的表示

- 文件中是 `UInkClear{contentId, undoId}`（uink_model.cppm:336–340），解码只读 `type/contentId/undoId/extra` 四个键（`uink_codec.cpp:2809`），`extra` 被跳过。
- 运行时快照是 `Draw3UInkClearSnapshot{undoId}`（uink_draw3_v11.cppm:53–59），写在 `operations` 里。
- 导出时，按 `intervalOrdinal` 找到页日志范围，最多保留一个 Clear 及其之前一个区间，多出来的会给 `multipleClears` 警告（V11:909–924、947–950）。读入时 `ReadCanvasContent` 遇到 Clear 就推进 `page.intervalOrdinal`（V11:673–678）。
- 桌面文件永远不含 Clear，白板和 PPT 文件最多含一个。

### 3.5 逐笔追加（C1.6b）的约束

- 只能向文件中**最后一个 Canvas** 续接（SAVE-7）。页不是最后一个 Canvas 时，先 `RelocatePage` 把该页最新版本原样复制到文件末尾（uink_store.cppm:89–96；uink-storage.md:242）。编号平移到目录里的 `nextContentId` 与 `lastUndoId + 1`。基准修订不一致时返回 `AppendBaseMismatch`，之后补整页。每次写入前都要先登记 `{fileId, start}`（uink-storage.md:246）。

---

## 4. 格式与代码是否已支持“一页多 canvas”

| 层 | 现状 | 证据 |
|---|---|---|
| 规范 | **支持**：显式 Display Device、每个 Device 一个 Canvas、共享 `pageGuid` | §1.4 |
| L1 编解码 | **支持** Device 注册表（Display/Window/Unknown + `hardware`）与 Canvas `deviceGuid` 的读写和校验；`deviceGuid` 找不到时标记 `temporaryDevice`。**所有 `extra` 都只做 wire 级跳过，不保留**（`SkipExtra`）。模型里 Ink、Canvas、Clear、Device 都没有 `extra` 字段，编码器也不写这些 `extra` | 编码 `uink_codec_encode.cpp:424–527、570–578`；解码 `uink_codec.cpp:1352–1371、1469–1567、1860–1922`；模型 uink_model.cppm:108–117、193–207、350–371 |
| 私有字段通道 | 只有图形根对象的 `object.style`。它在模型里是完整 Map，内部的 `extra` 因此保留下来；键为 `x-inkeys-dashLength/dashGap/arrowHeadLength/arrowHeadWidth` | `shape_uink_v11.inl:150–158、386、439–461`；uink-storage.md:25 |
| L2 文件 | `Create` 允许注册多个 Device，但首页必须引用其中一个（`uink_store.cpp:345–360`）。写入器**锁定首页的 workspace 与 device**，`AppendPage/AppendContent` 遇到不同的 `deviceGuid` 一律拒绝（:731–733、851–852）。**页目录以 `pageGuid` 为键**（uink_store.cppm:37 注释：“同一个写入器只写一个 Workspace、一个 Device 的第 0 层，故用 pageGuid 作键”）。页段解码遇到第二个 Canvas 就拒绝（uink_codec.cppm:45；uink_store.cpp:882）。整文件读取则按完整唯一键（含 `deviceGuid`）去重（:585–603） | |
| L3 适配 | 导出只能用隐式 Device（V11:66–72）；文件头不写 `devices`（V11:841–850）；导入会保留 `deviceGuid`（V11:563）。整文件导入按 FILE-9 每页**只取第一个注册 Device** 的 Canvas，并计 `multiDevice`（V11:1087–1150；uink_draw3_v11.cppm:158）。产品不走整文件导入，用的是按页的 `ImportUInkV11Page` | |
| L4 场景 | PagedInkStore 拒绝 `temporaryDevice` 并要求恰好一个 Canvas（`Draw3.PagedInkStore.cpp:593–606`）。桌面快照要求隐式 Device（§3.2）。确认记录与驱逐许可都按 `pageGuid` | |
| Draw3 内存模型 | **结构上支持**：`InkPage` 按不透明的 `DeviceKey` 持有多个 `InkCanvas`（`Draw3.InkDocument.cppm:36–50、126–172`），`ink_document_tests.cpp:76–116` 测过多个 DeviceKey。但产品**处处只用 `kDefaultDeviceKey`**（DC:1726、1764、3215 等数十处）。运行时历史按页一份，`RenderItemId` 只引用默认 Canvas 的 `strokeIndex` | |
| 架构意向 | 第 3 步 D14：“多显示器为同一内容在多个目标中各一个视图，视口偏移为显示器在世界坐标中的位置”；同一持续接触跨视图边界仍是同一笔（`12-02-midterm-step3-whiteboard-window/prd.md:185–190`）。11-13 背景调研 §2.4 曾提出“跨屏应是一条笔迹对象”（`11-16-inkeys3-midterm-refactor/research/第3步 Inkeys3_多画布与窗口架构_需求及现状记录_20261113.md:72–80`）；§5.3 写有约束：“不能靠旧读取器忽略未知字段，就假装共享历史和跨屏连续墨迹已经实现”（:186）。**本任务 PRD 第 5 部分改为“落笔后存为两段、撤回仍一并”，需要与这些早期意向协调** | |

**最省改动、仍在 UInk 1.1 内的扩展点**：
1. 多显示器本身用官方字段表达：显式 Display Device + 每个 Device 一个 Canvas。
2. 只有规范无法表达的语义才用私有字段：跨 Canvas 的撤回组与顺序；如有需要，再加保存时的 DPI。规范里 `hardware.scaleFactor` 是官方字段，但只供参考。按 TYPE-4，私有字段写进所在块的 `extra`，键用 `x-inkeys-` 前缀；用户的规则是 1.1 先用私有字段，1.2 再转为官方字段（记忆 `uink-1-2-plans.md`；uink-storage.md:25）。
3. 注意 uink-storage.md:27 明确规定“不写任何私有 `extra`，唯一例外是 `object.style.extra`”，:78 也把“写私有 extra”列为 Bad case。**在 Ink、Clear 或 Canvas 上新增 `extra` 属于合同变更**，需要用户裁定并更新该规范。

---

## 5. 相关归档或历史任务的关键决定

- **`archive/2026-11/11-24-uink-1-1-adaptation`**（C1.4 + C1.5，已提交 4585469e/89baa9a3，归档 a1937fb5）：
  - 三个场景共用一套 UInk 逻辑；白板与 PPT 都是单文件、按页追加。
  - 重做不进文件；每页最多一个 Clear；去掉 SHA、回读与历史 JSON；只写 1.1；旧私有字段一律改为官方字段或删除；读取 version 10 时按 1.1 尽力而为。
  - 存储根 `Inkeys\Save\Ink`；每个进程只写自己新建的文件。
  - 以上见 prd.md:17–58。**design.md:46 决定三个场景都用隐式 Device 单例**；:274 规定多 Device 文件读取时每页取第一个注册 Device（FILE-9）。
  - 规范副本与需求整理在 `research/`。R10（记录 DPI）未被规范采纳。
- **`archive/2026-11/11-26-ink-append-recovery`**（C1.6b）：逐笔追加、`RelocatePage`、写前登记与崩溃恢复，合同见 uink-storage.md:223–277。
- **`12-02-midterm-step3-whiteboard-window`**（第 3 步父任务，未归档）：
  - D3：翻页即卸载，重读恢复撤回，重做可丢（prd.md:120–130）。
  - D14：内容、视图、目标三层，多显示器作为同一内容的多个视图（:185–190）。
  - 本期不做跨屏绘图（:12、61）。
- **`11-16-inkeys3-midterm-refactor/prd.md:40`**：UInk 1.2 计划圈选后改写早层形状、PDF/图片阅读器；第 3 步不为形状编辑历史保留页面。
- **`09-04-ppt-canvas-uink-lifecycle`**（v10 时代，`task.json` 仍为 in_progress，**存储部分已被 C1.4 取代**：索引、多轨与覆盖保存已删除，uink-storage.md:3）。仍然有效的是概念：SlideID 绑定；删除的页作为 Retained 保留；同一 PPT 的全部页在一个文件里（prd.md:13、34、43）。
- **`archive/2026-09/09-01-uink-file-persistence`**（v10）：导出曾显式处理 `DeviceKey`、单 Workspace、`scale = 1`（prd.md:82）。读取保留多 Workspace、Device 与图层的全部语义（:78）。
- 记忆（用户级）：
  - 私有参数放 `object.style.extra`，键带 `x-inkeys-`，1.2 再升为官方字段（`uink-1-2-plans.md`）。
  - 橡皮形状已在 1.1 中作为官方 `nib`（`uink-eraser-shape-official-field.md`）。

---

## 6. 半透明墨迹（荧光笔、带 alpha 的笔）的存储与渲染

- **存储**：块级 `opacity` 等于工具颜色的 alpha（`StoredStyleForTool`，DC:1653–1670；Pen 与 Highlighter 都取 `color.w`）。荧光笔写 `inkType = 2`、`nib{shape:1, aspect:0.125}`（竖直矩形 1:8），点 `width` 是笔尖高度（V11:110–114；uink-storage.md:43）。产品荧光笔的最终有效 alpha 是 `opacity × fillAlpha = 0.35`（draw3-integration.md:393、404）。
- **渲染**：每条笔画独立 resolve。
  - 笔画写入临时 operator 层时，Add 用 `BLEND_OP_MAX`，Retain 用 `MIN`，因此同一笔自身交叠的地方不会变深。
  - resolve 时用 `Add + Retain × Destination` 合成到 L2（`.trellis/spec/shaders/cpu-gpu-contracts.md:270–285`；“同一几何重复绘制 MAX/MIN 幂等，不重复加深”:333）。
  - “同帧只共享最终 backbuffer composite/present，**不共享跨 Stroke coverage**”（runtime-and-rendering.md:751）。两支半透明荧光笔逐条 resolve，交叠处按顺序叠加（:1065）。
  - 荧光笔几何是固定矩形沿 `p1→p2` 扫掠（`HighlighterPrimitive{p1,p2,halfSize}`，cpu-gpu-contracts.md:33–43）。普通笔是圆胶囊，零长度时退化为端点圆（:303）。
- **对拆段的含义**：
  - 两段在边界点相接时，各自端点的圆帽（半径 r）或荧光笔矩形（半宽）都会越过边界。只要两段被画在**同一张表面**上，接缝处就有一条宽约笔宽的重叠带，被 source-over 两次，alpha 约从 0.35 变为 0.58。
  - 如果为了连续性故意让段尾超出边缘一点，重叠更多。
  - 第三方读取器按 INK-10 也会把两条 Ink 分别合成，结果相同。
  - 只有当**每段只在自己 Device 的矩形内显示**（显示器窗口天然裁剪，或者渲染时按 Device 矩形裁剪）时，超出边缘的部分才不可见，也就不会双重叠加。
  - 风险场景：
    1. 内存里仍是一张世界坐标的逻辑画布，各显示器视图从同一内容取景，而段没有按 Device 裁剪。
    2. 第三方读取器把多个 Device 合成到一张视图上。
    3. 拓扑变化后两个 Device 的 Canvas 被映射到相邻或重叠的屏幕区域。
- 普通不透明笔的接缝重叠看不出来。带 alpha 的普通笔与荧光笔有相同问题。

---

## 7. 对“UInk 1.1 按显示器拆分 canvas”的影响与选项

### 7.1 Device 注册与坐标

- **A1 官方多 Device**：每台显示器在 Header Extension 注册为 Display（虚拟桌面 `x/y/width/height`）。`hardware.id/name/identifiers/physicalWidth/Height` 可用于恢复时匹配显示器，`scaleFactor` 可记录保存时的缩放（仅供参考）。每页每个 Device 一个第 0 层 Canvas，共享 `pageGuid/pageIndex`。
  - 优点：完全使用官方字段；完整级读取器能按位置显示，核心级读取器显示第一个 Device（FILE-9）。“显示器不存在就不显示”可以直接实现为不安装该 Device 的 Canvas（DEV-4 允许保留数据）。
  - 缺点：
    - SAVE-18 规定 Device 增删或几何修改必须完整保存。现有每进程 `CREATE_NEW` 分页文件没有重写 Header Extension 的接口（`Compact()` 无参数，只原样复制页字节并刷新 Header 时间，uink-storage.md:176）。热插拔或改分辨率只能换新文件（类似桌面的 `RotateFile`）并重写全部页，或者给 Compact 增加带新前缀的完整保存。
    - HEXT-5 不允许隐式与显式 Device 混用，所以开启多显示器后，单屏也要写显式 Device。
    - 需要修改的地方：L3 `ValidPageContext` 与文件头、L2 写入器的 Device 锁定、`pageGuid` 目录键、页段单 Canvas 检查、PagedInkStore 的确认记录与驱逐（每页多个 Canvas、多个 Clear 边界）、桌面快照读回的隐式 Device 校验。
- **A2 坐标基准有两种写法**，都合规：
  - (a) Device 本地像素，`viewport = {0,0,1}`，最贴近 DEV-1/INK-6。墨迹跟着显示器走，显示器移动后相对它不变。
  - (b) 虚拟桌面（世界）坐标，`viewport = {devX, devY, 1}`。按 DEV-3/CANVAS-19，Device 的 `x/y` 不得当作 viewport 用，但 viewport 取相同数值是允许的。这种写法与第 3 步 D14 的世界坐标意向一致，但拓扑变化时需要决定墨迹是跟随显示器还是跟随世界坐标。
  - Draw3 的视口上限是 ±1048576，负坐标需要允许。
- **A3 不可行的替代**：
  - 用 `layerIndex` 区分显示器：FILE-11 规定图层在同一 Device 上叠加显示，第三方读取器会把两屏墨迹叠在一起；CANVAS-8 也规定视口和背景只写在第 0 层。
  - 用不同的 `pageGuid` 区分显示器：违反 CANVAS-2，外部会显示成多页。
  - 在隐式 Device 下写两个同 `pageGuid` 的 Canvas：唯一键相同，按 FILE-8 后者替代前者。
- **A4 每显示器一个文件**（每个 Device 一个 PagedInkStore）：L2 几乎不用改，但一个逻辑页分散在多个文件里，跨文件的撤回组、Clear 与崩溃恢复都不原子，也违背“一块白板一个文件”的集合原则（SPEC:93–95；C1.4 第一条决定）。

### 7.2 跨 Canvas 撤回组与顺序（PRD 要求两段一并撤回）

规范没有跨 Canvas 撤回组。由于第 3 步 D3 的翻页即卸载，**所有非当前页都靠冷读恢复撤回**，所以这项信息必须持久化，否则冷读后两段会分开撤回。

- **B1 每块写私有 `extra`**：在 Ink、Shape 根部件、Clear 上写 `x-inkeys-*`，例如页级操作序号或组 ID。
  - 优点：符合 TYPE-4；随 SAVE-7 逐笔追加天然正确；1.2 可升为官方字段。
  - 缺点：要改模型（加字段）、解码（目前 `SkipExtra` 丢弃）、编码、L3 和拼接逻辑；违反现行“只允许 `object.style.extra`”的合同（uink-storage.md:27、78），需要用户裁定；第三方读取器仍会按 Canvas 各自撤回。
- **B2 页级统一 `undoId` 编号跨 Canvas 共享**（不同 Canvas 上相同 `undoId` 视为同组）：
  - 优点：只用官方字段。
  - 缺点：规范没有这种跨 Canvas 语义，它是 Inkeys 自己的约定；L1 会把每个 Canvas 首块的 `undoId` 强制改为 0（`uink_codec.cpp:2962–2966`）；L3 和产品都会重新编号或拆组；SAVE-12 要求新版本从 0 开始。这个方案脆弱，也接近 11-13 文档中“假装共享历史”的反例。
- **B3 Canvas 级 `extra` 存撤回顺序表**：逐笔追加只能追加内容块、不能改 Canvas 头，表会过期，必须频繁整页重写。
- **B4 不持久化**：冷页上的两段会退化为逐笔撤回，不满足 PRD 第 5 部分。

### 7.3 Clear

- 一次逻辑 Clear 要在该页**每个 Device 的 Canvas**（包括当前不存在的显示器）各写一个 Clear（CLEAR-2），每个独占自己的撤回组。“每页最多一个 Clear”相应变成每个 Canvas 最多一个。
- 不可见显示器的 Canvas 也要追加 Clear，所以它的内容必须仍在内存中，或者从盘上拼接（`splice_prefix`）。
- 确认边界（`clearContentId`、边界代次）要从每页一个改为每个 Canvas 一个。
- 这 N 个 Clear 要一并撤回，同样需要 7.2 的跨 Canvas 组。CLEAR-8 不允许用私有字段模拟 Clear，但 Clear 块本身仍是官方的，只是给它加组标记。

### 7.4 运行中分辨率、DPI 或位置变化

- 官方手段 `viewport.scale` 只能等比缩放（DEV-2、CANVAS-20）。Draw3 目前只接受 `scale == 1`，内存模型 `IsValidViewport` 和 L3 导入回退都是这样。
- 非等比“拉伸”只能写进点坐标，并整页重写（SHAPE-6 也要求图形保存最终尺寸）。点 `width` 在非等比拉伸下如何取值需要另定。
- 文件中记录的 Device 几何变化属于 SAVE-18，必须完整保存（见 A1 的缺点）。

### 7.5 图形、橡皮与形状纠正

- SHAPE-11 要求一个图形对象的部件在同一个 Canvas。跨屏图形拆分后要成为**两个独立对象**（不同 `id`，否则按 SHAPE-14 退化为独立部件），`preset/construction` 的整体可编辑性会丢失，除非再用私有字段关联。
- INK-15 的末尾最新组按 Canvas 判定，因此纠正前的原稿与纠正结果要按 Canvas 一致地拆分。
- Erase 只作用于自己所在的 Canvas（INK-11），跨屏橡皮也必须拆段。
- 直线拉直与延后落地都发生在运行时，与本主题无关。

### 7.6 逐笔追加与原子性

- 一笔跨屏会产生两次写入：第一段可以续接最后一个 Canvas，第二段要先 `RelocatePage` 另一个 Device 的 Canvas，再续接。
- 两次写入之间崩溃，就只会恢复出半笔。可以借用现有的“多块图形追加前写前登记”，按组登记后截断，但页目录键和接口都要改为按 `(pageGuid, deviceGuid)` 区分。

### 7.7 半透明接缝

- 若采用“在边缘像素断开”，还要保证每段只在自己的 Device 矩形内渲染（冷读后同样如此），才能避免接缝处 alpha 叠两次。
- 若采用“超出边缘一点以保持连续”，渲染必须按 Device 矩形裁剪。不能依赖叠加混合来掩盖接缝，cpu-gpu-contracts.md:322 禁止这种做法。
- 第三方读取器把多个 Device 合成到同一视图时，按 INK-10 仍会出现叠加；规范层面无法完全避免。

---

## Caveats / Not Found

- 规范只读了本地副本（2026-11-25 下载），官网可能已有更新，未联网核对。
- 没有调研 PPT 放映在多屏时画布属于哪块显示器，以及显示器的几何与输入，这些由其他调研负责。
- 会话恢复记录（`Draw3.RecoverySession.*`）中没有找到任何屏幕或 DPI 字段（grep 无命中），恢复时 DPI 按值传入，只用于图形重建。
- 没有运行任何构建或测试，行号以当前工作树 `feature/multi-monitors`（HEAD 5915f63d5）为准。
