# S5a-1 主栏运行状态清单

类型和引用数按通道 B 改动前的工作树记录。出现次数包含声明、同名参数、会话成员和测试源码字符串。

| 文件 | 文本出现次数 | 全局对象引用次数（不含声明、定义） |
| --- | ---: | ---: |
| Inkeys/IdtPlug-in.cpp | 7 | 7 |
| Inkeys/IdtState.cpp | 3 | 3 |
| Inkeys/Inkeys/UI/Bar/Bar.AttributeDirty.Test.cpp | 2 | 2 |
| Inkeys/Inkeys/UI/Bar/Bar.Button.cpp | 45 | 45 |
| Inkeys/Inkeys/UI/Bar/Bar.EraserAttribute.cpp | 1 | 1 |
| Inkeys/Inkeys/UI/Bar/Bar.EraserAttribute.Test.cpp | 18 | 18 |
| Inkeys/Inkeys/UI/Bar/Bar.GeometryAttribute.Test.cpp | 1 | 1 |
| Inkeys/Inkeys/UI/Bar/Bar.Golden.Test.cpp | 7 | 7 |
| Inkeys/Inkeys/UI/Bar/Bar.Host.Test.cpp | 42 | 42 |
| Inkeys/Inkeys/UI/Bar/Bar.Initialization.cpp | 74 | 20 |
| Inkeys/Inkeys/UI/Bar/Bar.Interaction.cpp | 314 | 138 |
| Inkeys/Inkeys/UI/Bar/Bar.KeyboardShortcuts.cppm | 2 | 2 |
| Inkeys/Inkeys/UI/Bar/Bar.Main.cpp | 26 | 25 |
| Inkeys/Inkeys/UI/Bar/Bar.Main.cppm | 3 | 0 |
| Inkeys/Inkeys/UI/Bar/Bar.MultiTarget.Test.cpp | 5 | 5 |
| Inkeys/Inkeys/UI/Bar/Bar.Presentation.Test.cpp | 25 | 25 |
| Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp | 1 | 1 |
| Inkeys/Inkeys/UI/Bar/Bar.State.cpp | 9 | 9 |
| Inkeys/Inkeys/UI/Bar/Bar.StatusIndicator.cpp | 2 | 2 |
| Inkeys/Inkeys/UI/Bar/Bar.Zoom.cppm | 56 | 3 |
| Inkeys/Inkeys/UI/Setting/Setting.ComponentEditor.cpp | 5 | 5 |
| Inkeys/Inkeys/UI/Setting/Setting.cpp | 3 | 3 |
| InkeysHeadlessTests/recall_attribute_tests.cpp | 1 | 0 |

BarInteractionSession::barUISet 已由构造参数绑定。InitializeUI、InitializeWindow、命中辅助等也已有同名引用参数。窗口、设置、产品状态、自检中的自由引用读取或修改桌面实例。

## 全局对象的读写函数

以下数量按基线实际全局对象统计，同一函数内的嵌套回调并入所属函数。两个使用别名的离屏宿主会继续通过 owner 读写成员，表中只计取得全局对象的直接位置。

| 文件 | 读写函数及直接引用数 |
| --- | --- |
| Inkeys/IdtPlug-in.cpp | StartPptTakeoverAnnotation ×1、PptInfo ×6 |
| Inkeys/IdtState.cpp | SetEraserInputPreference ×1、SetGlobalEraserPreference ×1、SetEraserCursorPreference ×1 |
| Bar.AttributeDirty.Test.cpp | RuntimeScope ×1、RunUi3AttributeDirtyTest ×1 |
| Bar.Button.cpp | PresetInitialization ×23、ApplyMainPresentationLocked ×6、ApplyBarLayout ×1、ApplyPanelLayout ×1、ConsumeLayoutReload ×1、PresetHoming ×9、IsCompactSizeBar ×1、RetargetFixedButtonVisual ×1、RetargetButtonInteractionVisual ×1、ConfigureButtonVisualTargets ×1 |
| Bar.EraserAttribute.cpp | Advance ×1 |
| Bar.EraserAttribute.Test.cpp | TestBarLayoutProjection ×6、TestBarLayoutLifetime ×10、TestBarLayoutRestart ×1、RunEraserAttributeOffscreenTest ×1 |
| Bar.GeometryAttribute.Test.cpp | RunGeometryAttributeOffscreenTest ×1 |
| Bar.Golden.Test.cpp | ResetFixture ×3、RenderMain ×1、RunTraceScenario ×1、RuntimeScope ×2 |
| Bar.Host.Test.cpp | CheckMatchingBarButton ×4、PanelMatchMainLayouts::originalSize 默认初始化 ×1、PanelMatchMainLayouts ×1、CheckMatchingEraserPanel ×3、Restore ×1、CheckMatchingGeometryPanel ×1、CheckMatchingDrawPanel ×11、CheckRuntimeDrawPanelOrder ×2、CheckPreviewDrawInput ×2、CheckPreviewGeometryInput ×5、CheckPreviewProjection ×2、CheckPreviewReplica ×1、CheckPreview ×6、RunScene ×1、RuntimeScope ×1 |
| Bar.Initialization.cpp | Initialization ×20 |
| Bar.Interaction.cpp | ApplyBarBottomDockRigidHitTest ×1、ApplyBarBottomDockBodyHitTestFromRigid ×1、BarScreenToLayout ×2、BarLayoutToScreen ×1、ObservePptIdlePointer ×9、FoldBarAutomatically ×5、RunConstructionAutoCollapseProductionTest ×9、Restore ×1、IsAutoCollapsePointerHit ×3、PollGlobalMouseInput ×3、FreezeMainPresentedButtonHit ×17、TryReadBarPointerMessage ×2、TickMainInteractionInput ×3、PublishBarHoverHintSource ×2、RunConstructionPromptTouchRouteTest ×2、RunSharedInteractionWorkerTests ×17、ApplyMainAttributeCapture ×2、ProcessBarTooltipTimer ×19、ProcessBarPointerLeave ×15、barWindowMsgCallback ×18、ReplayMoreLayoutPress ×2、RunThicknessFineDialProductionTest ×2、RefreshBorderCursorVisibleRegions ×2 |
| Bar.KeyboardShortcuts.cppm | UpdateUi ×2 |
| Bar.Main.cpp | SetAnimationOptions ×1、SetEdgeLightingOptions ×1、SetThemeMode ×2、SetSizeMode ×2、AppliedSizeMode ×1、SetResidentOpacity ×3、SetDebugOptions ×1、SetCurrentPageHasContent ×1、NoteRecallHistoryAvailability ×1、RefreshToolState ×1、SetPptPresentationActive ×1、PublishPptSession ×1、UpdateSceneMonitor ×1、SceneBottomDockInsetDip ×1、PptBusinessFocusAllowed ×2、SetWhiteboardActive ×2、CollapseAuxiliaryPanels ×1、RequestWhiteboardBottomDock ×1、SetContentStateUpdatesReady ×1 |
| Bar.MultiTarget.Test.cpp | MeasureRun ×1、RunUi3MultiTargetOffscreenBenchmark ×1、Initialize ×1、RunUi3GeometryTests ×1、RunUi3WorkspaceCenteringTest ×1 |
| Bar.Presentation.Test.cpp | PermitAuthorizedFixtureAction ×1、BindRealSvgObjects ×5、Bootstrap ×14、CleanupAndJoin ×3、WriteAllOutputs ×2 |
| Bar.RenderLoop.cpp | DrawStyle ×1 |
| Bar.State.cpp | PositionUpdate ×8、ThicknessDisplayUpdate ×1 |
| Bar.StatusIndicator.cpp | Queue ×1、PollDeadline ×1 |
| Bar.Zoom.cppm | RefreshScaleBase ×2、SetConfigZoom ×1 |
| Inkeys/Inkeys/UI/Setting/Setting.ComponentEditor.cpp | BarButtons 类型别名 ×1、TestPanelLayoutWatcher ×2、Restore ×1、Draw ×1 |
| Inkeys/Inkeys/UI/Setting/Setting.cpp | RunSettingSession ×3 |

## 状态的访问边界

按定义文件分表。读点列列出取值和观察，写点列包括读改写、加锁、经可变引用提交。函数名后的数量是同一函数内的引用次数。构造初始化见定义本身。只读常量、系统函数地址缓存与普通栈变量不计入运行状态。

### Bar.Interaction.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| pptIdleInputMutex | std::mutex | — | UpdatePptIdleInput、SnapshotPptIdleInput、RunSharedInteractionWorkerTests | 实例运行状态 |
| pptIdleInput | Inkeys::UI::Bar::PptIdleInputSnapshot | UpdatePptIdleInput ×2、SnapshotPptIdleInput、RunSharedInteractionWorkerTests | UpdatePptIdleInput、RunSharedInteractionWorkerTests | 实例运行状态 |
| pptIdleDeadline | Inkeys::UI::UI3::PageLoadingDeadline | RunSharedInteractionWorkerTests（保存旧期限、核实消费结果） | PublishPptIdleDeadline、TickMainInteractionInput、RunSharedInteractionWorkerTests（恢复旧期限） | 实例运行状态 |
| hoverHintDeadline | Inkeys::UI::UI3::PageLoadingDeadline | — | PublishBarHoverHintDeadline、TickMainInteractionInput | 实例运行状态 |
| BarCanvasDrawingActivityCount | std::atomic_uint | NotifyCanvasDrawingEnded | NotifyCanvasDrawingStarted、NotifyCanvasDrawingEnded | 实例运行状态 |
| BarCanvasDrawingStartSerial | std::atomic_uint64_t | HandleCanvasDrawingActivity | NotifyCanvasDrawingStarted | 实例运行状态 |
| BarCanvasDrawingHandledStartSerial | std::uint64_t | HandleCanvasDrawingActivity | HandleCanvasDrawingActivity | 实例运行状态 |
| BarAutoCollapseNativeDownSerial | std::atomic_uint64_t | PollGlobalMouseInput ×2 | EnqueueBarPointerSample、barWindowMsgCallback | 实例运行状态 |
| BarColorPickerEntryPressed | IdtAtomic<bool> | ReadColorPickerEntryPressed | FinishInteraction、HandleColorPickerPointerStage ×3 | 实例运行状态 |
| borderCursorSurfaceRegionMutex | std::mutex | — | SnapshotBorderCursorSurfaceRegions、PublishBorderCursorSurfaceBounds | 实例运行状态 |
| barHapticMutex | std::mutex | — | ObserveBarHapticPointer ×2、PublishBarPointerCancellation、DeliverBarTouch ×2 | 实例运行状态 |
| barHapticTokens | BarHaptics::ContactTokens | DeliverBarTouch | ObserveBarHapticPointer ×3、PublishBarPointerCancellation、DeliverBarTouch ×2 | 实例运行状态 |
| currentHapticMessage | BarHaptics::Click | AcceptBarButtonFeedback ×2、RunSharedInteractionWorkerTests ×3、HandleMorePointerStage、HandleMainButtonAndBarPointerStage ×2 | MakeBarPointerCancel、TryReadBarPointerMessage ×2、ClearBarInteractionMessages | 实例运行状态 |
| barPointerMouse | Pointer::MouseChannel | AcquireBarNativeCapture、barWindowMsgCallback、QueueWindowMessageInLayoutSpace（DiagnosticId） | PublishBarPointerCancellation、FinishBarPointerSession、PrepareBarMouseDragTracking、TryReadBarPointerMessage、RunSharedInteractionWorkerTests、RetireBarTouchProducer、DeliverBarTouch、barWindowMsgCallback、ShutdownWindowInput | 实例运行状态 |
| barTouchContext | Pointer::Touch::Context | AcquireBarNativeCapture ×2、ProbeBarTouch ×2、DeliverBarTouch ×2、CancelBarTouch | RegisterNativeTouchInput | 实例运行状态 |
| barProducerRoute | Pointer::Touch::Identity | EnqueueMainInteractionMessage ×2、RetireBarTouchProducer、DeliverBarTouch ×2、CancelBarTouch | RetireBarTouchProducer、DeliverBarTouch | 实例运行状态 |
| barPointerCancelSerial | std::atomic_uint64_t | EnqueueBarPointerSample、TryReadBarPointerMessage | PublishBarPointerCancellation | 实例运行状态 |
| barPointerActiveOrdinal | std::atomic_uint64_t | RequestBarPointerCancellation、MakeBarPointerCancel、RequestBarDragCancellation、BeginMainGestureCapture、TryReadBarPointerMessage、RunSharedInteractionWorkerTests | FinishBarPointerSession、TryReadBarPointerMessage ×3、~RestoreCancellation、RunSharedInteractionWorkerTests ×4 | 实例运行状态 |
| barPointerRequestedCancel | std::atomic_uint64_t | RequestBarDragCancellation、TryReadBarPointerMessage、RunSharedInteractionWorkerTests ×8 | RequestBarPointerCancellation、RequestBarDragCancellation、~RestoreCancellation、RunSharedInteractionWorkerTests ×2、QueueBarThicknessSliderEnd | 实例运行状态 |
| barPointerNextOrdinal | std::uint64_t | — | TryReadBarPointerMessage | 实例运行状态 |
| barTouchGeneration | std::uint64_t | — | DeliverBarTouch | 实例运行状态 |
| barNativeMouseGeneration | std::uint64_t | — | QueueWindowMessageInLayoutSpace | 实例运行状态 |
| barNativeMouseActiveGeneration | std::uint64_t | QueueWindowMessageInLayoutSpace | QueueWindowMessageInLayoutSpace ×2 | 实例运行状态 |
| barPointerSession | Pointer::Session | BarPointerSessionActive、TryReadBarPointerMessage ×7 | FinishBarPointerSession、TryReadBarPointerMessage ×3 | 实例运行状态 |
| barPointerHapticSession | BarHaptics::Click | AcceptBarButtonFeedback ×2、MakeBarPointerCancel ×2、RunSharedInteractionWorkerTests ×3、ClearBarInteractionMessages ×2 | FinishBarPointerSession、TryReadBarPointerMessage | 实例运行状态 |
| barMouseGesture | Pointer::MouseGesture | RecordBarDragPointerDecision ×3、BarPointerSessionActive、PrepareBarMouseDragTracking、TryReadBarPointerMessage ×7、Seek | FinishBarPointerSession、PrepareBarMouseDragTracking、BeginBarMouseDrag、TryReadBarPointerMessage ×5 | 实例运行状态 |
| barPointerLatest | Pointer::Sample | AcceptBarButtonFeedback ×3、MakeBarPointerCancel、BarPointerSampleTick、BarPointerScreenPoint、TryReadBarPointerMessage、RunSharedInteractionWorkerTests ×2、ClearBarInteractionMessages、HandleMainButtonAndBarPointerStage ×2、Seek ×7 | MakeBarPointerCancel、TryReadBarPointerMessage ×2 | 实例运行状态 |
| barPointerSampleReady | bool | BarPointerSampleTick、BarPointerScreenPoint、HandleThicknessAndFineDialPointerStage ×2 | TryReadBarPointerMessage ×3 | 实例运行状态 |
| barMouseArmed | bool | FinishBarPointerSession、PrepareBarMouseDragTracking、TryReadBarPointerMessage ×2、Seek | FinishBarPointerSession、PrepareBarMouseDragTracking、TryReadBarPointerMessage ×3 | 实例运行状态 |
| barPointerModeRevision | std::uint64_t | MakeBarPointerCancel、TryReadBarPointerMessage ×3、SetInteractionPenColor、ReplayDrawAttributeClick | TryReadBarPointerMessage、~Restore、ReplayDrawAttributeClick、HandleThicknessAndFineDialPointerStage | 实例运行状态 |
| barFixtureTouchGeneration | std::uint64_t | — | TryReadBarPointerMessage | 实例运行状态 |
| barPointerFoldAtDown | bool | TryReadBarPointerMessage ×2 | FoldBarAutomatically、TryReadBarPointerMessage | 实例运行状态 |
| barPointerObservedCancel | std::uint64_t | TryReadBarPointerMessage ×4 | TryReadBarPointerMessage | 实例运行状态 |
| mainNativeCaptureOwnership | MainNativeCaptureOwnership | AcquireBarNativeCapture ×2、DeliverBarTouch、CancelBarTouch、barWindowMsgCallback ×3、ShutdownWindowInput、QueueWindowMessageInLayoutSpace | AcquireBarNativeCapture、ReleaseBarNativeCapture、barWindowMsgCallback | 实例运行状态 |
| mainSliderCaptureTicket | std::atomic_uint64_t | RunSharedInteractionWorkerTests ×4、CloseThicknessSlider | RunSharedInteractionWorkerTests、ApplyMainAttributeCapture、barWindowMsgCallback | 实例运行状态 |
| activeMainGestureCaptureTicket | std::atomic_uint64_t | UpdateMainAttributeCapture、QueueBarThicknessSliderEnd、ApplyMainAttributeCapture | BeginMainGestureCapture、RunSharedInteractionWorkerTests ×4、FinishInteraction | 实例运行状态 |
| mainAttributeCaptureMutex | std::mutex | — | BeginMainGestureCapture、QueueBarThicknessSliderEnd、ApplyMainAttributeCapture、barWindowMsgCallback | 实例运行状态 |
| retiredMainSliderCaptureTicket | std::uint64_t | — | RunSharedInteractionWorkerTests、ApplyMainAttributeCapture、barWindowMsgCallback | 实例运行状态 |
| mainGestureCaptureOrdinal | std::uint64_t | QueueBarThicknessSliderEnd ×2 | BeginMainGestureCapture、RunSharedInteractionWorkerTests | 实例运行状态 |
| acceptedMainCaptureMutex | std::mutex | — | CancelAcceptedMainCapture、EnqueueMainInteractionMessage | 实例运行状态 |
| acceptedMainCaptureWindow | HWND | — | CancelAcceptedMainCapture、EnqueueMainInteractionMessage | 实例运行状态 |
| acceptedMainCaptureTicket | std::uint64_t | — | CancelAcceptedMainCapture、EnqueueMainInteractionMessage | 实例运行状态 |
| acceptedMainTouchRoute | Pointer::Touch::Identity | — | CancelAcceptedMainCapture、EnqueueMainInteractionMessage | 实例运行状态 |
| mainCaptureReleaseTestContext | void* | RequestMainCaptureRelease、RunSharedInteractionWorkerTests | ~RestoreCaptureSink、RunSharedInteractionWorkerTests | 实例运行状态 |
| pendingMainNativeReleaseTicket | std::atomic_uint64_t | barWindowMsgCallback（exchange 取出） | RequestMainCaptureRelease → RetainMainCaptureRelease、barWindowMsgCallback | 实例运行状态 |
| barAcceptedStrokeMutex | std::mutex | — | PollGlobalMouseInput、NotifyCanvasStrokeAccepted | 实例运行状态 |
| barAcceptedStrokes | std::array<AcceptedStrokeBegin, 32> | PollGlobalMouseInput、NotifyCanvasStrokeAccepted ×3 | PollGlobalMouseInput、NotifyCanvasStrokeAccepted | 实例运行状态 |
| barAcceptedStrokeRead | std::size_t | PollGlobalMouseInput、NotifyCanvasStrokeAccepted ×2 | PollGlobalMouseInput ×2、NotifyCanvasStrokeAccepted | 实例运行状态 |
| barOutsideCollapse | Inkeys::UI::Bar::OutsideCollapsePending | PollGlobalMouseInput ×2 | PollGlobalMouseInput ×3 | 实例运行状态 |
| barAutoCollapseContextRevision | std::uint64_t | PollGlobalMouseInput ×4 | PollGlobalMouseInput | 实例运行状态 |
| pendingMainInput | std::deque<SharedInputEnvelope> | DispatchMainInteractionInput ×2、ReplayMoreLayoutPress、ReplayDrawAttributeClick | TryReadQueuedMainInput ×3、TryReadBarPointerMessage、DispatchMainInteractionInput ×5、CancelMainInteractionInputOnOverflow、EndMainInteractionWorkerContext、ResetPendingMainInteractionInput、~Restore ×3、RunSharedInteractionWorkerTests、ReplayMoreLayoutPress、ReplayDrawAttributeClick、Interact | 实例运行状态 |
| mainInteractionAwaitContext | MainInteractionAwaitContext* | InteractionCancelled ×2、MainGestureCaptureTicket ×2、RequestCurrentBarTouchCancellation ×2、BeginMainGestureCapture ×4、await_ready ×4、RunUi3BottomDockInteractionSequence、RunConstructionPromptTouchRouteTest、RunSharedInteractionWorkerTests ×2、CloseThicknessSlider、CloseColorPicker、ReplayMoreLayoutPress、ReplayDrawAttributeClick、HitPresentedButton ×3、PressLayoutGeneration ×3 | BeginMainGestureCapture ×2、TryReadQueuedMainInput、await_suspend ×2、TryReadBarPointerMessage ×2、BeginMainInteractionWorkerContext、EndMainInteractionWorkerContext、RunUi3BottomDockInteractionSequence、~Restore ×4、RunConstructionPromptTouchRouteTest、RunSharedInteractionWorkerTests ×5、ReplayMoreLayoutPress、ReplayDrawAttributeClick、Interact ×2 | 实例运行状态 |
| interactionBusinessMutex | std::mutex | — | InteractionBusinessCancellation、CancelInteractionBusiness、DrainInteractionBusiness、ResetInteractionBusiness、DrainInteractionBusinessQueue ×3、SubmitInteractionBusiness | 实例运行状态 |
| interactionBusinessDrained | std::condition_variable | — | DrainInteractionBusiness、DrainInteractionBusinessQueue、SubmitInteractionBusiness | 实例运行状态 |
| interactionBusinessQueue | std::deque<InteractionBusinessJob> | DrainInteractionBusinessQueue ×2、SubmitInteractionBusiness | DrainInteractionBusinessQueue ×2、SubmitInteractionBusiness ×2 | 实例运行状态 |
| interactionBusinessInFlight | unsigned | DrainInteractionBusiness、ResetInteractionBusiness | DrainInteractionBusinessQueue、SubmitInteractionBusiness ×2 | 实例运行状态 |
| interactionBusinessDrainScheduled | bool | DrainInteractionBusiness、ResetInteractionBusiness、SubmitInteractionBusiness | DrainInteractionBusinessQueue、SubmitInteractionBusiness ×2 | 实例运行状态 |
| interactionBusinessStop | std::stop_source | InteractionBusinessCancellation、CancelInteractionBusiness、DrainInteractionBusinessQueue、SubmitInteractionBusiness | ResetInteractionBusiness | 实例运行状态 |
| interactionMemorySaveRequested | std::atomic_bool | RequestInteractionMemorySave | RequestInteractionMemorySave ×2 | 实例运行状态 |
| interactionMemorySaveScheduled | std::atomic_bool | — | RequestInteractionMemorySave ×4 | 实例运行状态 |
| interactionVisualMutex | std::mutex | — | QueueInteractionVisualFeedback ×3 | 实例运行状态 |
| interactionVisualFeedback | std::vector<InteractionVisualFeedback> | QueueInteractionVisualFeedback ×4 | QueueInteractionVisualFeedback ×3 | 实例运行状态 |
| interactionVisualDrainPosted | bool | QueueInteractionVisualFeedback | QueueInteractionVisualFeedback ×3 | 实例运行状态 |
| barHoverHintFeedbackIdentity | const char | PublishBarHoverHintSource（只取地址，用作合并键） | 静态初始化 | 实例运行状态 |
| mainInteractionHandlerMutex | std::mutex | — | MainInteractionHandlerScope、~MainInteractionHandlerScope | 实例运行状态 |
| mainInteractionHandlerUsers | unsigned | — | MainInteractionHandlerScope、~MainInteractionHandlerScope | 实例运行状态 |
| voluntaryBarCaptureRelease | bool | barWindowMsgCallback ×2 | AcquireBarNativeCapture ×2、ReleaseBarNativeCapture ×2 | 实例运行状态 |
| borderCursorSurfaceRegions | std::array<RECT, BorderCursorSurfaceRoles.size()> | SnapshotBorderCursorSurfaceRegions、PublishBorderCursorSurfaceBounds | PublishBorderCursorSurfaceBounds | 实例运行状态 |
| borderCursorSurfaceRegionVisible | std::array<bool, BorderCursorSurfaceRoles.size()> | SnapshotBorderCursorSurfaceRegions、PublishBorderCursorSurfaceBounds | PublishBorderCursorSurfaceBounds | 实例运行状态 |
| barTouchProducer | BarTouchProducerState | RetireBarTouchProducer、DeliverBarTouch ×9、CancelBarTouch ×7、ShutdownWindowInput | RetireBarTouchProducer、DeliverBarTouch ×5、ShutdownWindowInput | 实例运行状态 |
| barAutoCollapseContext | BarAutoCollapseContext | PollGlobalMouseInput | PollGlobalMouseInput | 实例运行状态 |
| barPointerDragDiagnostics | BarPointerDragDiagnostics | RecordBarDragPointerArrival、RecordBarDragPointerDecision、Seek（日志） | RecordBarDragPointerArrival、RecordBarDragPointerDecision、Seek（重置、更新跟踪） | 实例运行状态 |
| mainColorPickerCaptureTicket | std::atomic_uint64_t | RunSharedInteractionWorkerTests、CloseColorPicker | RunSharedInteractionWorkerTests、ApplyMainAttributeCapture、barWindowMsgCallback | 实例运行状态 |
| retiredMainColorPickerCaptureTicket | std::uint64_t | — | RunSharedInteractionWorkerTests、ApplyMainAttributeCapture、barWindowMsgCallback | 实例运行状态 |
| barAcceptedStrokeCount | std::size_t | PollGlobalMouseInput、NotifyCanvasStrokeAccepted ×2 | PollGlobalMouseInput、NotifyCanvasStrokeAccepted ×2 | 实例运行状态 |
| mainCaptureReleaseTestSink | void (*)(HWND, std::uint64_t, void*) | RequestMainCaptureRelease ×2、RunSharedInteractionWorkerTests ×2 | ~RestoreCaptureSink、RunSharedInteractionWorkerTests | 实例运行状态 |
| bottomDockDirectMoveTestSink | std::function<BOOL(HWND,int,int)> | Seek ×2 | ~Restore、RunUi3BottomDockInteractionSequence ×2 | 实例运行状态 |
| surfaceInputDiagnosticSinkInstalled | const bool | — | 静态初始化 → SetSurfaceInputDiagnosticSink | 进程级共享 |

### Bar.Main.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| currentPageHasContent | IdtAtomic<bool> | SetCurrentPageHasContent、CurrentPageHasContent | SetCurrentPageHasContent | 按环境的场景事实 |
| laserVisibleOnCanvas | IdtAtomic<bool> | SetCurrentPageHasContent、LaserVisible | SetCurrentPageHasContent | 按环境的场景事实 |
| contentStateUpdatesReady | std::atomic_bool | SetCurrentPageHasContent、RefreshToolState、SetPptPresentationActive、PublishPptSession、SetWhiteboardActive、RequestWhiteboardBottomDock | SetContentStateUpdatesReady | 实例运行状态 |
| pptPresentationActive | std::atomic_bool | PptPresentationActive | SetPptPresentationActive、PublishPptSession | 按环境的场景事实 |
| pptDockSceneActive | std::atomic_bool | — | ConsumePptSceneTransition | 实例运行状态 |
| pptPresentationWindow | std::atomic<HWND> | PptPresentationWindow | PublishPptSession | 按环境的场景事实 |
| pptSceneMonitor | std::atomic<HMONITOR> | PptSceneMonitor | UpdateSceneMonitor | 按环境的场景事实 |
| pptSceneMutex | std::mutex | — | PublishPptSession、ConsumePptSceneTransition | 实例运行状态 |
| pptSceneState | Inkeys::UI::Bar::BarPptSceneState | ConsumePptSceneTransition ×2 | PublishPptSession | 实例运行状态 |
| pptBusinessFocusMutex | std::mutex | — | SetBusinessFocusCallback、NotifyPptBusinessAction | 进程级共享 |
| endShowDispatcher | Inkeys::UI::Bar::BarA2CallbackDispatcher | RequestEndShow、CompleteEndShowRequest | SetEndShowRequestCallback、SetEndShowCallback、RequestEndShow、CompleteEndShowRequest | 进程级共享 |
| autoCollapseSceneRevision | std::atomic_uint64_t | AutoCollapseSceneRevision | SetWhiteboardActive | 按环境的场景事实 |
| whiteboardActive | std::atomic_bool | — | SetWhiteboardActive | 按环境的场景事实 |
| committedChromeScene | std::atomic<WorkspaceScene> | — | SetWhiteboardActive | 按环境的场景事实 |
| whiteboardBottomDockRequested | std::atomic_bool | — | RequestWhiteboardBottomDock、ConsumeWhiteboardBottomDockRequest、ClearWhiteboardDockLock | 实例运行状态 |
| whiteboardDockLockActive | std::atomic_bool | WhiteboardDockLockActive | SetWhiteboardActive、RequestWhiteboardBottomDock、ClearWhiteboardDockLock | 实例运行状态 |
| barUISet | BarUISetClass | 逐文件见上表。宿主、自检、布局、输入与渲染读取成员 | 按钮、窗口、工具、设置和输入路径更新各自字段 | 实例运行状态 |
| pptBusinessFocusCallback | std::function<void()> | NotifyPptBusinessAction | SetBusinessFocusCallback | 进程级共享 |
| themeChangeRegistration | ThemeChangeRegistration | 析构时使用监听 token | 静态构造 → AddThemeChangeListener，析构 → RemoveThemeChangeListener | 进程级共享 |
| mtx | mutex | UpdateRendering | UpdateRendering | 实例运行状态 |

### Bar.RenderLoop.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| requestedPresentationAlpha | std::atomic<std::uint8_t> | RequestedPresentationAlpha、SnapshotPresentationAlphaDiagnostics、WakeAndSnapshot | PrepareInitialPresentationAlpha、RequestPresentationAlpha | 实例运行状态 |
| committedPresentationAlpha | std::atomic<std::uint8_t> | CommittedPresentationAlpha、SnapshotPresentationAlphaDiagnostics | PrepareInitialPresentationAlpha、CalculateDirtyAndDrawPresent | 实例运行状态 |
| presentationAlphaRevision | std::atomic<std::uint64_t> | WakeAndSnapshot | PrepareInitialPresentationAlpha、RequestPresentationAlpha | 实例运行状态 |
| presentationAlphaCommitMask | std::atomic<std::uint32_t> | SnapshotPresentationAlphaDiagnostics | PrepareInitialPresentationAlpha、CalculateDirtyAndDrawPresent ×2 | 实例运行状态 |
| BarVisualRecordChanged | std::atomic<bool> | PrepareBarPanelVisuals | SetBarVisualShadowTestHook | 实例运行状态 |
| barRenderCoordinator | unique_ptr<BarRenderLoopCoordinator> | Rendering、StopRendering ×2、CaptureAuthorizedFixtureFinalBgra ×2 | Rendering、StopRendering | 实例运行状态 |
| BarVisualShadowObserver | std::function<void(const BarVisualShadowFrame&)> | CalculateDirtyAndDrawPresent ×3 | SetBarVisualShadowTestHook | 实例运行状态 |

### Bar.Atomic.cppm

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| wait | Inkeys::UI::UI3::WakeSignal | Bar.RenderLoop.cpp·WakeAndSnapshot | Bar.Initialization.cpp·Initialization、Bar.Main.cpp·UpdateRendering | 实例运行状态 |
| sustainFlag | IdtAtomic<bool> | Bar.RenderLoop.cpp·PrepareLightingAndDemand、Bar.RenderLoop.cpp·CalculateDirtyAndDrawPresent | Bar.Golden.Test.cpp·ResetFixture | 实例运行状态 |
| renderOnceFlag | IdtAtomic<bool> | — | Bar.Golden.Test.cpp·ResetFixture、Bar.Golden.Test.cpp·RenderMain ×4、Bar.Interaction.cpp·HandleOverlayPointerStage、Bar.RenderLoop.cpp·PrepareLightingAndDemand、Bar.Zoom.cppm·ApplyConfigZoom、Bar.Zoom.cppm·FitInitialAfterMainBarLayout | 实例运行状态 |

### Bar.Haptics.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| acceptedClick | Click | GetAcceptedClick、RejectButtonAction | AcceptedClickScope、~AcceptedClickScope | 实例运行状态 |
| buttonActionAccepted | bool | IsButtonActionAccepted | RejectButtonAction、AcceptedClickScope、~AcceptedClickScope | 实例运行状态 |

### Bar.Main.cppm

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| BarUiEdgeLightingEnabled | IdtAtomic<bool> | Bar.EraserAttribute.Test.cpp·RunEraserAttributeOffscreenTest ×8、Bar.Host.Test.cpp·CheckMatchingDrawPanel、Bar.Interaction.cpp·ActivateBorderCursorTracking、Bar.Interaction.cpp·RegisterBorderCursorLight、Bar.Main.cpp·GetBarEdgeLightingEnabled、Bar.Main.cpp·ResolveMainBarFrameLightingInput、Bar.RenderLoop.cpp·SyncMainBarRendererFrameInputs、Bar.RenderLoop.cpp·CalculateDirtyAndDrawPresent ×3、Bar.Scene.cpp·RefreshLighting、Bar.Scene.cpp·Render、Bar.ShapeEditor.cpp·Advance、Bar.ShapeEditor.cpp·Draw、Bar.StatusIndicator.cpp·DrawStroke | Bar.EraserAttribute.Test.cpp·RunEraserAttributeOffscreenTest ×5、Bar.Golden.Test.cpp·ResetFixture、Bar.Golden.Test.cpp·RenderMain、Bar.Host.Test.cpp·~Restore、Bar.Main.cpp·SetEdgeLightingOptions、Bar.MultiTarget.Test.cpp·RunUi3MultiTargetOffscreenBenchmark、Bar.MultiTarget.Test.cpp·RunUi3GeometryTests、Bar.MultiTarget.Test.cpp·RunUi3WorkspaceCenteringTest | 进程级共享 |
| BarUiDynamicEdgeLightingEnabled | IdtAtomic<bool> | Bar.EraserAttribute.Test.cpp·RunEraserAttributeOffscreenTest、Bar.Interaction.cpp·ActivateBorderCursorTracking、Bar.Interaction.cpp·RegisterBorderCursorLight、Bar.Main.cpp·ResolveMainBarFrameLightingInput、Bar.RenderLoop.cpp·CalculateDirtyAndDrawPresent ×2 | Bar.EraserAttribute.Test.cpp·RunEraserAttributeOffscreenTest ×6、Bar.Golden.Test.cpp·ResetFixture、Bar.Main.cpp·SetEdgeLightingOptions、Bar.MultiTarget.Test.cpp·RunUi3MultiTargetOffscreenBenchmark、Bar.MultiTarget.Test.cpp·RunUi3GeometryTests、Bar.MultiTarget.Test.cpp·RunUi3WorkspaceCenteringTest | 进程级共享 |
| BarUiDebugModeEnabled | IdtAtomic<bool> | Bar.Main.cpp·DebugModeEnabled、Bar.RenderLoop.cpp·PrepareLightingAndDemand、Bar.RenderLoop.cpp·PaceFrame | Bar.Golden.Test.cpp·ResetFixture、Bar.Main.cpp·SetDebugOptions、Bar.MultiTarget.Test.cpp·RunUi3MultiTargetOffscreenBenchmark、Bar.MultiTarget.Test.cpp·RunUi3GeometryTests、Bar.MultiTarget.Test.cpp·RunUi3WorkspaceCenteringTest | 进程级共享 |
| BarUiDebugFrameRateEnabled | IdtAtomic<bool> | Bar.RenderLoop.cpp·PrepareLightingAndDemand、Bar.RenderLoop.cpp·PaceFrame | Bar.Golden.Test.cpp·ResetFixture、Bar.Main.cpp·SetDebugOptions | 进程级共享 |

### Bar.StatusIndicator.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| commandsMutex | std::mutex | — | Queue、Advance、RunOffscreenTest | 实例运行状态 |
| commands | std::deque<Command> | — | Queue、Advance、RunOffscreenTest | 实例运行状态 |
| countSnapshot | std::atomic_size_t | StatusIndicatorCount | Advance、RunOffscreenTest | 实例运行状态 |
| debugCountSnapshot | std::atomic_size_t | DebugStatusIndicatorCount | Advance、RunOffscreenTest | 实例运行状态 |
| random | std::mt19937 | Advance（生成调试项颜色） | Advance（推进随机数生成器） | 进程级共享 |
| serial | std::uint64_t | Advance | Advance（生成调试项 key） | 进程级共享 |

### Bar.KeyboardShortcuts.cppm

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| barKeyboardShortcuts | BarKeyboardShortcutOwner<> | TryReadBarPointerMessage、BarInteractionSession::Run | TryReadBarPointerMessage、BarInteractionSession::Run（推进、退休快捷键手势） | 进程级共享 |

### Bar.Button.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| mtx | mutex | UpdateDrawButtonStyle、UpdateEraserButtonStyle、UpdateGeometryButtonStyle | UpdateDrawButtonStyle、UpdateEraserButtonStyle、UpdateGeometryButtonStyle | 实例运行状态 |

### Bar.ShapeEditor.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| shapeLightingRegistration | ShapeLightingRegistration | 析构时使用订阅 token | 静态构造 → AddSharedLightingSubscriber，析构 → RemoveSharedLightingSubscriber | 进程级共享 |

### Bar.Presentation.Test.cpp

| 符号 | 类型 | 读点 | 写点／同步点 | 归类 |
| --- | --- | --- | --- | --- |
| installed | std::atomic<FixtureState*> | AuthorizedState、AuthorizedUi3FixtureSourceInstalled、RejectAuthorizedFixtureSource、PrepareStorageAndDefaults | PrepareStorageAndDefaults、CleanupAndJoin | 实例运行状态 |
| interactionState | FixtureState* | Fail、LeaveAuthorizedFixtureInteraction、ObserveAuthorizedFixtureDequeue、ObserveAuthorizedFixtureClear、PermitAuthorizedFixtureAction、PermitAuthorizedFixturePointerStages | EnterAuthorizedFixtureInteraction、LeaveAuthorizedFixtureInteraction | 实例运行状态 |
| currentConsumed | std::uint32_t | Fail、ObserveAuthorizedFixtureClear、PermitAuthorizedFixtureAction、PermitAuthorizedFixturePointerStages | EnterAuthorizedFixtureInteraction、LeaveAuthorizedFixtureInteraction、ObserveAuthorizedFixtureDequeue | 实例运行状态 |
| finiteContext | Ui3FiniteOwnerContext | EnterAuthorizedFixtureInteraction（经 SetUi3FiniteOwnerContext 借出） | EnterAuthorizedFixtureInteraction、LeaveAuthorizedFixtureInteraction、ObserveAuthorizedFixtureDequeue | 实例运行状态 |

## 测试专用静态数据

| 文件 | 符号 | 类型 | 读点 | 写点 | 归类 |
| --- | --- | --- | --- | --- | --- |
| Bar.EraserAttribute.Test.cpp | clearCommand | std::optional<CommandType> | TestEraserPanelReorder | TestEraserPanelReorder 及其替代发布回调 | 实例运行状态 |
| Bar.EraserAttribute.Test.cpp | numericClockReads | std::int64_t | RunEraserAttributeOffscreenTest | 同一函数安装的 numericClock、测试复位 | 实例运行状态 |
| Bar.MultiTarget.Test.cpp | liveLocaleVerified | bool | RunUi3MultiTargetOffscreenBenchmark | RunUi3MultiTargetOffscreenBenchmark | 实例运行状态 |
| Bar.KeyboardShortcuts.cppm | BarShortcutTestBackend::state | ShortcutCanvas::Shortcuts::State | Capture、Acquire、WhiteboardProductionTest、ProductionTest | Reset、Publish、Fence、Take、Retire、Acquire、Release、Finish 及两个 ProductionTest | 实例运行状态 |
| Bar.KeyboardShortcuts.cppm | gesture、request、clears、undos、redos、pauseOnRelease、foreground | Keyboard::GestureState、std::uint64_t、unsigned ×3、bool、std::uint64_t | Gesture、Publish、Fence、Release、Foreground、Finish 及两个 ProductionTest | Reset、Publish、Fence 及两个 ProductionTest | 实例运行状态 |

## 外部宿主及事实发布入口

| 位置（迁移前） | 入口与作用 | 归类 |
| --- | --- | --- |
| IdtState.cpp:1264、1266 | Draw3 可见内容、激光与历史变更回调调用 SetCurrentPageHasContent、NoteRecallHistoryAvailability | 按环境的场景事实 |
| IdtMain.cpp:4320–4321、4333 | 画布落笔、抬笔与接受笔画通知进入主栏交互队列，供边缘光和自动折叠使用 | 实例运行状态 |
| IdtMain.cpp:4089、4109 | 窗口注册触摸生产者，通过 QueueWindowMessageInLayoutSpace 固化屏幕到布局坐标 | 实例运行状态 |
| PageControl.cpp:2156、2536、2627、6482 | PublishBorderCursorSurfaceBounds 写入四个分页窗口的边缘光区域 | 实例运行状态 |
| Ppt.cpp:422、IdtState.cpp 白板切换路径 | PublishPptSession、SetWhiteboardActive 发布工作区状态 | 按环境的场景事实 |
| IdtPlug-in.cpp:762 | PptBusinessFocusAllowed 读取属性面板门禁 | 实例运行状态 |
| IdtPlug-in.cpp:1627、1760 | SetBusinessFocusCallback 注册/移除放映业务焦点回调 | 进程级共享 |
| IdtMain.cpp:3365 | RequestPresentationAlpha 请求主栏启动透明度 | 实例运行状态 |
| IdtMain.cpp:3623，Setting.cpp:3909 | SetThemeMode 发布主题设置 | 进程级共享 |

## 发布与共享来源

- Draw3 的页内容和激光可见值通过 SetCurrentPageHasContent 写入。撤回能力通过 NoteRecallHistoryAvailability 写入主栏的 recallChrome。PPT/白板页序号由相应页快照提供，主栏没有独立页号副本。
- 工具及笔属性通过 stateMode、GetStateModeSnapshot 和已提交的版本快照读取，由现有产品动作修改。config.UI.Bar 等配置、布局和主题选项继续由配置发布方维护，按进程共享。
- BarUISetClass 已持有 barButtonSet、barState、barStyle、窗口与 dock 位置、面板、命中快照和设备资源。渲染协调器从 owner 建立成员引用，桌面注册和注销另用 barRenderCoordinator 持有。
- UI3 HostInput 负责共享 worker、输入邮箱和主内容处理器单槽。Interaction 中的 pendingMainInput 是 worker 筛选消息的暂存 FIFO。
- 原生窗口线程推进触摸生产者、捕获票据和释放状态。交互 worker 消费指针会话、暂存 FIFO 和协程等待上下文。跨线程取消与票据使用原子量，接纳捕获、触觉 token、业务队列和视觉反馈各自有锁。

## 进程共享来源的定义

| 文件 | 符号 | 类型 | 读点 | 写点 | 归类 |
| --- | --- | --- | --- | --- | --- |
| IdtState.cpp | stateMode | StateModeClass | GetStateModeSnapshot、GetStateModeVersionedSnapshot、主栏预设动作 | ChangeStateModeTo*、笔色/粗细/工具产品操作 | 进程级共享 |
| UI/UI3/UI3.Animation.cpp | UiAnimationEnabled、UiAnimationSpeedRate | IdtAtomic<bool>、IdtAtomic<double> | 主栏协调器帧推进、面板与按钮动画、离屏夹具 | Bar::SetAnimationOptions、离屏夹具覆盖与恢复 | 进程级共享 |
| UI/UI3/UI3.Theme.cpp | themeStyleSource | ThemeStyleState* | UI3 主题颜色、材质与浅色权重查询 | SetThemeStyleSource 绑定桌面主题或夹具 | 进程级共享 |
| UI/UI3/UI3.Theme.cpp | GetThemeChangeListenerRegistry()::registry | ThemeChangeListenerRegistry | NotifyThemeChangeListeners | AddThemeChangeListener、RemoveThemeChangeListener | 进程级共享 |
| Other/Other.Config.cppm | Inkeys::config | Config | BarButtonSetClass::Load、InitializeBarLayout、ReadBarLayout、ReadPanelLayout，渲染协调器和缩放/停靠策略 | ApplyBarLayout、ApplyPanelLayout、配置读入与设置页发布 | 进程级共享 |

### 页与历史事实的实际载体

| 文件 | 符号 | 类型 | 读点 | 写点 | 归类 |
| --- | --- | --- | --- | --- | --- |
| Bar.Main.cppm | BarUISetClass::recallChrome.availability | RecallHistoryAvailability | RecallChromeView、EngageRecallCommand、ApplyMainPresentationLocked（经视图） | NoteRecallHistoryAvailability、RefreshRecallAvailabilityLocked | 按环境的场景事实 |
| UI/Whiteboard/Whiteboard.cpp | pageTransaction | PageStateTransaction | PublishPageControlSnapshot、PublishPageState | Initialize、Shutdown、PublishPageSnapshot、PublishPageState | 按环境的场景事实 |
| UI/Ppt/Ppt.cpp | pageState、stablePageNumbers | PagePresentationState、StablePageNumbers | PublishSnapshot、PagePresented | Initialize、Shutdown、PublishPageState、PublishSession | 按环境的场景事实 |

## S5a-1 迁移后桌面访问器

按源码调用表达式计数，排除声明和定义。Initialization、Zoom、Interaction 的窗口入口以及快捷键和状态指示向桌面宿主投递。无 owner 参数的 UI3 离屏入口沿用桌面处理器。分页、形状编辑和设置预览沿用已有主题来源。测试按原来选取的桌面宿主执行，独立 owner 的计算和按钮动作显式传入实例。

| 文件 | DesktopBarInstance() 调用数 |
| --- | ---: |
| Inkeys/IdtPlug-in.cpp | 7 |
| Inkeys/IdtState.cpp | 3 |
| Bar.AttributeDirty.Test.cpp | 2 |
| Bar.ContentInstance.cpp | 2 |
| Bar.EraserAttribute.Test.cpp | 23 |
| Bar.GeometryAttribute.Test.cpp | 1 |
| Bar.Golden.Test.cpp | 7 |
| Bar.Host.Test.cpp | 45 |
| Bar.Initialization.cpp | 1 |
| Bar.Interaction.cpp | 23 |
| Bar.KeyboardShortcuts.cppm | 2 |
| Bar.MultiTarget.Test.cpp | 5 |
| Bar.Presentation.Test.cpp | 25 |
| Bar.Scene.cpp | 1 |
| Bar.ShapeEditor.cpp | 2 |
| Bar.StatusIndicator.cpp | 1 |
| Bar.Zoom.cppm | 3 |
| Inkeys/Inkeys/UI/Setting/Setting.ComponentEditor.cpp | 5 |
| Inkeys/Inkeys/UI/Setting/Setting.cpp | 3 |

真实 worker 的等待状态和当前触觉消息位于所属实例的 workerContext。boundWorkerContext 是线程局部的非拥有绑定，窗口线程不会取到 worker 的协程票据；离屏回放可以绑定其栈上夹具。原生窗口回调通过触摸注册的 user 参数取得 owner，消息准入回调通过信封取得 owner。UI3 主内容处理器继续使用单槽。

桌面实例仍在 Bar.Main.cpp 原全局定义的位置静态构造；DesktopBarInstance() 返回该对象。协调器、呈现透明度及呈现测试钩子留在 RenderLoop，按环境的页/历史发布留待后续阶段。

## S5b 协调器状态补记

- requestedPresentationAlpha 还有两个间接读点，均在 AdvanceAnimationsAndDeriveLayout。小尺寸悬停提示门禁和 PPT 闲置淡化门禁原经无参 RequestedPresentationAlpha() 读取，现直接读取本帧 owner。启动请求和对外诊断仍明确路由到桌面实例。
- barRenderCoordinator 改由实例的 renderCoordinator 持有。呈现透明度、修订和提交掩码随实例持有。BarVisualShadowObserver 改为实例观察者，原 BarVisualRecordChanged 直接从该观察者是否有效派生。原址重建的 Golden 夹具在新实例上重新安装观察者。


## S5a-2 场景事实补充

| Draw3 场景字段 | 生产来源 | 主栏用途 |
| --- | --- | --- |
| 工作区、活动状态、场景修订、激活代次 | 控制器内容发布点与 Host 环境提交 | 实例选槽，拒绝迟到动作 |
| 页 GUID、页序号、页数、页代次、内容修订 | 画布绑定、文档与快捷键内容修订 | 页面身份与清空校验。主栏本身不显示页码 |
| 内容是否非空、激光可见、激光是否留栏 | 当前页历史与激光生命周期 | 主栏按留栏位投影，窗口仍按实际可见位保留 |
| 可撤回、可重做 | Draw3 历史可用性观察点 | 撤回按钮、面板、点击校验 |
| PPT 文稿键、场次、目标与绑定修订、SlideID、结束页 | Draw3 已应用的 PPT 目标 | 场景身份。PPT pageState 与 stablePageNumbers 继续为现有分页宿主提供展示状态 |
| 白板页代次、载入中、未保存 | Draw3 白板状态观察点 | 随环境保存。现有白板分页仍通过 pageTransaction，由 S5d 替换 |

原表中 PPT 窗口 HWND、窗口监视器、COM 放映边沿、已提交窗口 chrome 和自动折叠通知也归为“按环境的场景事实”。它们描述的是桌面宿主窗口状态或 COM 业务状态，先后顺序独立于 Draw3 内容的应用时点。主栏的窗口位置、PPT 焦点和白板最小化仍走现有宿主通知。旧白板暂借桌面 HWND 时，由该 HWND 的主栏消费活动白板槽。独立白板目标由白板策略实例读取。
