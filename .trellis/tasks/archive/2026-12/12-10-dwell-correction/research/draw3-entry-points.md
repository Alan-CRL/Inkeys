# Draw3 入口调研（只读）

路径相对 `Inkeys/Inkeys/`；DC = `Drawing/Draw3/Draw3.DrawingController.cpp`。行号以 2026-12-10 feature/recognition（93e5f02d）为准。

## 震动
- 配置 `Drawing.Haptics.Drawing` / `.Buttons`，默认均 true（`Other/Other.Config.cppm:708-711`）；设置行 `UI/Setting/Setting.cpp:4593-4605`。
- 后端 `Drawing/Draw3/Draw3.HapticFeedback.cpp/.cppm`：`PenDevice.GetFromPointerId` → `SimpleHapticsController`；绘制线程独占（`Draw3.Host.cpp:4257`）。
- 离散播放 `PlayDiscrete`（.cpp:501）；按钮震动 = `Click`(0x1003)、强度 `kButtonHapticIntensity = 0.5`（.cppm:19），调用点 DC:35239-35261（有笔画/平移等活动时跳过）。
- 连续震动每帧 DC:35157-35238，`AttachPointerId` 绑定当前笔指针；抬笔 `EndHapticContact` → `StopFeedback`。
- 笔识别：WM_POINTER 线程 `hapticPointers_.Observe(pointerId, …, cursorId)`（`Draw3.WindowControl.cpp:3778`），RTS 落笔 `BeginHapticContact(cursorId, contactId, …)`（DC:26578）。

## 形状构造与编辑
- 几何：`inkStrokeModelerTest/draw3/shape_core.h`（ShapeObject、MakePresetShape）、`shape_interaction.h`（EditHandle、EditHandleId、BuildEditHandles、EditSession Begin/Preview/Commit、ConstructionSession）。
- 运行时：`RuntimeShapeState` DC:4264-4291；`RuntimeStroke.shape` DC:4309；`Draw3.ShapeRuntime.inl`。
- 落笔 `InitializeRuntimeShape` DC:6015；移动写 `rawEndpoint` DC:27701；每帧预测 DC:36297-36335 → `ResolveShapeLiveEndpoint`（`Draw3.StrokeGeometry.cpp:1027`）→ `SetShapeVisualEndpoint` DC:6052（`MakePresetShape(tool,start,end)`，预测只改副本）。
- 抬笔 `SetShapeVisualEndpoint(raw)` → `CommitRuntimeStoredStrokeCpu` DC:6278。
- 进入编辑：提交后设 `shapeUi.pendingObject/pendingItem/pendingPage/pendingPageIndex/pendingCompletedQpc`（DC:37160），`publishShapeUi`（`Draw3.ShapeRuntimeActions.inl:386-399`）在 `active.empty()` 后开编辑器。
- 编辑拖拽：UI 线程命中 `UI/Bar/Bar.ShapeEditor.cpp:995`（22 px）；绘制线程 `processShapeUiAction`（ShapeRuntimeActions.inl:607-745）用 `EditSession::Begin(object, handleId, down)` + `Preview`，结果画到 L1 焦点层。
- 现状缺口：没有“笔未抬起时把自由笔迹换成形状并继续拖”的路径；只有起点锚定的 `MakePresetShape(start,end)`，任意顶点拖拽需在运行时持有 `EditSession`。

## 识别
- 直线运动采集落笔锁存：DC:27301（仅 Pen/HardPen 且直线拉直开）。
- 入库后提交：DC:37197（`inkType == Pen`）→ `submitRecognitionRecord` DC:33284 → `RecognitionScheduler::AcceptRecord`。
- 识别线程 `RecognizeJob`（`Draw3.ShapeRecognition.cpp:1762`）：直线 `RecognizeTailLine` :1707 → `BuildLineCorrectionStroke`；形状 `BuildCorrectionStroke`。
- 每帧 `serviceRecognitionProposal` DC:33727；落地 `applyShapeCorrection` DC:30810 / `applyRecognitionTransaction` DC:33380；形状编辑器或焦点层活动时拒绝落地；落地不进入编辑。
- 低优先级档在有接触时暂停识别线程（`SetPaused`）——停留纠正发生在接触中，不能走这条暂停中的线程。
