# S2 技术设计：Draw3 环境宿主与资源释放

基线 `refactoring/draw` `8bb70ad2`。行号只供定位，实施前按当前代码复核。现状见父任务 `research/step3-draw3-host-slots-resources-current-state.md`（下称“调查”）。2026-12-02 经三轮 Codex 只读审查（原文存于父任务 `research/codex-plan-review-round{1,2,3}-20261202.md`）后整体改写，正文即为定稿，不再另附修订节。

## 0. 总体边界

- 只动 Draw3 内部（控制器、Host、呈现器、输入附着、存储编排）与产品边界的少量新入口；窗口创建、窗口组显隐、设置窗口改挂属于 S4，层结构与输入路由属于 S3。
- 行为：桌面与 PPT 仍共用 Drawpad 目标；本任务结束时生产中新增的可见行为只有 D3／D6 的 CPU 卸载口径。换目标事务由自检用第二个测试窗口验证，S4 接入真实白板窗口。
- 阶段：S2a 搬状态与视图绑定 → S2b 每目标呈现器与切换事务 → S2c GPU 释放与计量 → S2d CPU 卸载 → S2e 诊断与规范。每阶段单独构建、门禁、Codex 审查、提交，可单独回滚。

## 1. S2a 环境状态搬出 `Run()` 与视图绑定

### 1.1 环境对象
- 新类型 `DrawingEnvironments`（新模块，例如 `Draw3.Environments.cppm`；纯 CPU 数据与小工具函数，可被 headless 编译）：
  - `desktop`：`DrawingDocumentSlot`、桌面区间状态（`desktopJournal`）与其存储、`desktopClearGeneration`、运行期保留的 Clear 留档路径（§4.3）；
  - `whiteboard`：`DrawingDocumentSlot`、`whiteboardPages`、`whiteboardThemes`、`WhiteboardViewportMemory`、加载状态、`optional<PagedInkStore>`、`whiteboardGeneration`；
  - `presentation`：`isolatedPresentationSlot`、`presentationSlots`、`activePresentation*`、每页冷读状态（§4.1）；
  - `activeWorkspace`。
- `DrawingController` 持有 `DrawingEnvironments environments_` 成员，随 `Run()` 开始重置、结束清理，保持“Host 重启即新会话”与现有 workspace GUID 生成时机。
- 最小 diff：`Run()` 开头为原局部变量名建立同名引用别名（`auto& desktopSlot = environments_.desktop.slot;` 等），216 个 lambda 的捕获与函数体不必改；之后再把 `Run()` 外需要这些状态的成员函数改读成员。
- 生命周期：现有退出路径（`captureExitAutoSave`、存储 Drain、结尾清空形状快照）依赖局部析构顺序；成员化后在 `Run()` 尾部按原顺序显式重置，逐个对照。

### 1.2 内容／视图／目标（D14）
```text
struct CanvasContentRef { CanvasContentIdentity identity; /* 指向环境对象中的文档与页 */ };
struct CanvasView {                      // 本期每个目标一个
  CanvasContentRef content;
  InkViewport viewport;                  // 整数设备像素
  RECT clipInTarget;                     // 目标客户区中的裁剪区（本期 = 整个客户区）
  float opacity = 1.0f;                  // 将来板中板的整体透明度（本期恒 1）
  uint32_t zOrder = 0;
  uint64_t revision;                     // 绑定修订（页、视口、目标尺寸、DPI 任一变化即 +1）
};
struct ViewTransform { POINT clientOriginOnScreen; POINT viewportOffset; float dpiScale; uint64_t revision; };
struct PresentationTarget {
  EnvironmentTarget window;              // §2.1
  small_vector<CanvasView, 1> canvasViews;
  ViewTransform transform;               // 客户区 ↔ 世界的唯一变换（第 0 个视图）
  /* S3 起：上层与输入路由挂在这里 */
};
```
- **唯一更新点**：切页、恢复、平移、Resize、DPI 变化、换目标时，由绘制线程在同一处原子更新“目标 → 视图 → 内容”绑定（页、视口、修订）并发布 `ViewTransform`。`resolveCanvasFrameView()` 改为读当前目标第 0 个视图；形状场景坐标（`Draw3.ShapeRuntimeActions.inl:12–19` 现自行 `ClientToScreen` 减视口）改为读 `ViewTransform`；不再各自从活动文档与窗口取值。
- 输入换算：`TargetPointToContent(target, view, point) -> world`；`HitCanvasView(target, point)` 本期恒返回第 0 个视图（S3 的控件命中在它之前判定）。
- 资源仍按目标一套（单视图），接口命名标为“视图资源”，以便将来按视图拆分。代码中不出现“当前视图／当前目标”单例全局。
- C3 遗留取法收口：历史与命令路径、缓存驱逐、`beginViewportRefresh`、`Run()` 外成员函数（如 `DrawWhiteboardPatternUnder`）改从环境对象的活动槽或视图取当前画布；逐处人工替换，不批量正则。
- 断言：非零窗口原点 + 非零视口下，墨迹、背景、形状编辑命中与光标位置一致（端到端自检）。

## 2. S2b 每目标呈现器与环境切换事务

### 2.1 目标表
```text
struct EnvironmentTarget {
  Bridge::Workspace workspace;           // Desktop / Presentation / Whiteboard
  HWND primary;                          // 主输出窗口
  HWND auxiliary;                        // 选择态辅助输出：桌面/PPT 为 DrawpadPresentation；白板为空
  TargetPresentationKind kind;           // TransparentOverlay（现有 DComp/Win7Dwm/ULW）| OpaqueWindow（S4）
  uint64_t generation;                   // 产品侧窗口代次；过期目标不得应用
};
```
- Host 持有“每环境一个目标”的表与当前活动目标（Host 成员，非全局）。启动注册桌面目标，PPT 复用桌面目标；白板目标由 S4 经 `RegisterEnvironmentTarget`／`UnregisterEnvironmentTarget` 注册，未注册时白板沿用桌面目标（现状）。
- **呈现器每目标一份**：`TransparentPresentationController` 的会话状态（交换链、DComp 树、ULW staging、读回熔断、帧延迟门、交接屏障）归属目标；控制器在切换事务期间同时持有 `active` 与 `retiring` 两个，事务外只有一个。L0/L1/L2 与缓存仍只有一套，只向当前绘制目标写。
- 现 `Impl::primaryWindow/selectionWindow` 只在 `Initialize` 写入（`TP:2426`）的限制随“每目标一份”自然解除。

### 2.2 切换事务（双向通用；S4 的进入、离开、还原白板都走这里）
目标不变（桌面⇄PPT）时走现有换槽流程，不动呈现与输入附着。目标变化时：

| 阶段 | 绘制线程（S2） | 产品侧（S4） | 回滚 |
| --- | --- | --- | --- |
| T0 开始 | 关闭旧目标的新接触准入；旧目标在途的墨迹接触按旧场景以正常抬笔结算（笔迹保留）；已被控件认领的接触发 Cancel（S3 路由）；记录事务 ID 与旧环境的窗口状态快照（由 S4 提供：owner、显隐、全屏） | 记录事务 ID；冻结工作区请求 | — |
| T1 旧场景保存 | 按 D3／D6 排队旧场景的完整记录写入（**不卸载**） | — | — |
| T2 隐藏准备 | **先证实旧输入生产者已停产**（单实例顺序，见 §2.4），再在新目标上附着输入生产者（准入保持关闭）；为新目标建立呈现器；renderer 尺寸切到新目标；换入新场景文档；向**仍隐藏**的新窗口呈现首个完整帧（隐藏窗口的 `Present` 可成功）。旧目标呈现器保留最后一帧、不再绘制 | 白板窗口已创建且隐藏（S4） | **回滚 A**：拆除新呈现器、停止新输入生产者并重新附着旧生产者，换回旧场景文档，renderer 尺寸切回旧目标并整帧重画，重新开放旧准入 |
| T3 显示 | 收到“已显示”后立即请求一张新的完整帧 | 显示新窗口（白板：显示并尝试前台激活） | — |
| T4 确认 | 按 §2.3 的分后端证据确认新目标已上屏 | 等结果 | **回滚 B**（呈现失败）：产品侧隐藏新窗口，再执行回滚 A |
| T5a 窗口准备 | 等待产品侧窗口准备回执 | 按事务给出的**待提交环境**：把设置窗口改挂到新环境 owner 并在 Settings 线程确认；隐藏旧窗口组；调整全屏标记；按显式环境调用 S1 根置顶（失败只记日志，不阻塞）；返回回执 | **回滚 C**（改挂失败或旧组隐藏失败）：恢复 T0 快照中的 owner、显隐、全屏，产品侧隐藏新窗口，再执行回滚 A |
| T5b 最终提交 | 收到窗口准备回执后：开放新目标准入；退休旧呈现器（DComp 有界退休，进程级退休槽）；释放旧目标 GPU 资源（§3）；旧场景写入确认后卸载（§4） | 记录转换日志 | 提交后不回滚 |

- 事务期间两边准入都关闭的区间是 T0→T5；用户在此期间的接触被拒收（不落墨）。正常事务时长目标 < 300 ms（不含首次创建 RTS），超出写日志；失败判定只按上述无进展预算。
- PPT 场景在事务中途翻页、结束或显示变化：不排队到提交后，而是立即作用于**目标场景**（例如返回 PPT 时换成最新页），并使当前回执作废，回到 T3 重新请求完整帧并确认；PPT 结束且目标是 PPT 时，目标改为桌面并重新准备。
- 运行期重建窗口（例如白板 DComp 运行期失败，S4）复用同一事务协议，不另写流程。
- 失败分类：新目标呈现或输入建立失败 → 回滚；**旧输入生产者无法证实停产**（C3d 的 `complete=false` 语义）→ 走既有失败清理（安全失败）路径，不作普通回滚。

### 2.3 分后端上屏证据（T4）
现 `ConfirmShownFrame` 只接受当前 GPU 模式并调用 `DwmFlush`（`TP:2900–2915`），且 flip 链不会返回 `DXGI_STATUS_OCCLUDED`。改为按后端给出证据：

| 新目标后端 | 证据 |
| --- | --- |
| DComp composition 链（Win8+，桌面与白板） | 显示后的完整帧 `Present1 == S_OK`；`IsWindowVisible && !IsIconic`；`DwmFlush` 成功 |
| HWND `FLIP_SEQUENTIAL`（Win8+ 白板 DComp 回退，S4） | 同上 |
| HWND `SEQUENTIAL`，DWM 合成开启（Win7 Aero） | `Present1 == S_OK`（非 `DXGI_STATUS_OCCLUDED`）；可见且非最小化；`DwmFlush` 成功 |
| HWND `SEQUENTIAL`，DWM 合成关闭（Win7 Basic） | `Present1 == S_OK`（非 `DXGI_STATUS_OCCLUDED`）；可见且非最小化；不调 `DwmFlush` |
| ULW（桌面透明回退） | 完整帧 `UpdateLayeredWindowIndirect` 成功；可见 |

- **超时复用现有工作区交接的“无进展预算”**（`IdtState.cpp:220`、`:275–297`：按类别各自计时 15 s，退避 250 ms 起翻倍、上限 2 s，该类别有真实进展才清零）。**进展的定义**：当前回执身份第一次取得某一项新证据（完整帧呈现成功、窗口可见、`DwmFlush` 完成）才算进展；同一身份重复的 `S_OK` 不重置计时。`DwmFlush` 是同步调用，放在每轮一次的有界尝试里，不在事务计时内阻塞等待。
- 结果三态：`Confirmed`；`Failed`（呈现失败或该类别预算耗尽且当前身份没有任何完整帧呈现证据 → 回滚 B）；`Unconfirmed`（当前身份已有完整帧呈现成功的证据，但可见或 `DwmFlush` 证据在预算内始终取不到）→ 按已呈现继续提交并写 Warn 日志，不回滚。Win7 返回 `DXGI_STATUS_OCCLUDED` 视为**本帧未呈现**（不算呈现证据），按有界重试处理。
- 回执身份：事务 ID、HWND 与其代次、**实际显示的输出**（主输出或选择态辅助 ULW）与输出修订、环境、PPT 场次与页、视口修订、内容修订、设备代次；任何一项变化即作废并重新请求。返回桌面／PPT 的选择态时，确认的是辅助 ULW 输出（沿用现有选绘确认对 `outputTarget/outputRevision` 的核对，`IdtState.cpp:1070` 一带）。

### 2.4 输入与窗口消息的 owner 职责
逐项落实，不能只改 `WindowController`：
- **单实例停启顺序**：Host 只有一个 `WindowController` 与一个 `RealTimeStylusInput`，`AttachExternal` 拒绝第二个 HWND 并清命令队列（`Draw3.WindowControl.cpp:901` 一带），RTS `Shutdown` 会关闭协调器中该生产者的全部接触（`Draw3.RealtimeStylus.cpp:3064`）。因此换窗口采用“**先证实旧生产者停产、再在新窗口启动**”的顺序（T2），新增 `RetargetExternal(HWND)` 复用停产证明但**不清空命令队列**；回滚时反向执行。事务 T0–T5 两边准入本就关闭，先停旧生产者不影响用户。
- **RTS**：由 Host 启动线程初始化，`Shutdown()` 配对 `CoUninitialize()`（`Draw3.RealtimeStylus.cpp:3064–3114`）；停止与重新初始化派发到其所有者线程与 COM 套间。
- **WM_POINTER／鼠标／触控板**：窗口 owner 停产握手沿用 C3d；**精确触控板导航一并迁移**——WM_POINTER 下的 DirectManipulation 视口、RTS 下 Win11 触控板方案（第4步与 `11-20` 画布手势任务已交付）要在新窗口上重新建立并在旧窗口上停止，使白板（含移动模式）的触控板拖动与现状一致；新窗口的消息由产品转发（现 `DrawpadMsgCallback`，`Draw3.Product.cpp:384`）——S4 为白板窗口接入同一转发。
- **Host 过滤与回调**：`attachedWindow` 的 DPI／显示消息过滤（`Draw3.Host.cpp:4523–4531`）与样式回调接线（`:3291`、`:3400`）改为按当前目标的主／辅助 HWND；白板目标没有辅助 HWND，选择态穿透回调不适用。
- **旧代排空**：T2 停止旧生产者前排空旧代接触与捕获；新准入在 T5b 开放。
- **门禁**：Win7 RTS 与 Win7Dwm 真实路径列入最终集成；自检不能只以注入消息证明附着。

## 3. S2c 非活动环境 GPU 释放与计量

- 目标变化提交（T5）后释放：旧目标呈现会话（交换链／DComp 树／ULW staging 与 DIB）；renderer 尺寸相关纹理（L0/L1/L2、backbuffer、窄带、激光、清屏快照、形状材质等）在 T2 已按新目标重建；热前像池与合成缓存池 `Release`（归还页纹理；现 `DiscardHotPreimages`／`DiscardCompositionCache` 已清空页数组并重建 planner，`Draw3.InkHistoryGpu.cpp:2295`、`:2687`）；概览纹理全部丢弃，返回后按页重建。
- 保留：D3D／D2D 设备、着色器与管线状态、尺寸无关的设备级资源。
- 目标不变的桌面⇄PPT 切换保持现状（PPT 同 lane 保留合成缓存的条件在 `DC:28174–28186`；`:28212–28214` 只是统计与日志）。
- **计量口径**：区分“应用已释放引用”与“DComp 尚待退休”；按目标提供 `SizeDependentBytes()`、两池分配水位（页数、字节）、命中／缺失计数、`PageOverviewBytes()`、`QueryVideoMemoryUsageMiB()`；在切换前后各取一次写入切换日志（§6），并供 S6 使用。

## 4. S2d CPU 卸载

### 4.1 PPT（D3）
- **逐页卸载** `EvictPresentationPage`（与 `EvictWhiteboardPage` 同口径）：非当前页、非加载目标、`pendingWrites == 0`、确认修订 == 修订、文件健康、未降级、无区间加载在途；在 `ScopedPagedInkEviction` 许可下执行；保留 `retainedSlides` 处理。去掉 `HasPresentationHistoryBranch` 对卸载的阻止（重做与 Clear redo 续接可丢）。
- 触发：翻页时对全部非当前页尝试；保存回执确认后对该页尝试；重试沿用 `presentationEvictionWake`；离开 PPT 环境时逐页卸载全部页，槽成为保留 lane 拓扑的空壳。
- **单页冷读**（现只有整 lane `LoadLane`，`Draw3.PagedInkStore.cpp:751`，发起条件要求槽未初始化）：
  - 每页状态 `Resident | Cold | Loading | Failed`；回翻到 Cold 页发起单页 `Load`（按页 GUID；白板已用同一请求种类）；回执按文稿键、场次、绑定、页 GUID、修订、请求代次核对，只安装目标页，不触碰驻留脏页；Ready 前该页输入准入关闭（与白板冷页一致）；失败按现有 PPT 重试规则（250/500/1000/2000 ms）。
  - 整 lane 读取仍用于首次进入文稿。
  - 冷页显示沿用 C2：冷页概览先显示 → 逐块补清 → 合成缓存与热前像建立。合成缓存复用按内容修订与栅格版本核对，不能只看页 GUID；离开 PPT 环境时随 §3 释放。
- 用例：A→B→A 快翻、加载中离开、未确认邻页、跨 Clear 撤回；`--draw3-cold-flip-benchmark` 增加 PPT 场景，与白板基线对照（PPT 无平移，预期不慢于白板）。

### 4.2 白板
- 离开白板时当前页也在确认后卸载（现状当前页永不卸载）。
- 首次进入白板才 `createBlankSlot(whiteboard)` 并 `startWhiteboardPagedStore`（`Run()` 开头不再预建，`DC:27897–27898`）；离开后存储 worker 保留到 Host 结束；确认停放期间回执处理（`DC:23696` 丢弃 Load 回执）仍正确。

### 4.3 桌面（D6，方案 a）
- 现状：桌面整页保存只接受活动桌面且要求恢复开关打开，写入未结束时只置补写标志（`DC:28258`）；恢复开关关闭时 `RecoveryRegisterFile` 仍会尝试登记（`Draw3.Host.cpp:1130`）。
- 合同：
  - 离开桌面（进入 PPT 或白板）时，画布有内容则向 `desktopJournalStore`（`desktop-live`，`PagedInkFileKind::Desktop`）排队一次完整记录；保存与回执按“停放槽身份 + Clear 代次 + 修订”结算，**允许对停放中的桌面槽补写**，与恢复开关无关；确认后卸载桌面槽 CPU 副本（保留页 GUID 与视口）；返回桌面时冷读该页。
  - 恢复开关关闭：不做逐笔追加、不做写前登记、**不调用恢复会话的文件登记**；开关开启时维持 C1.6b 现状。Clear 时 `RotateFile` 不受开关限制（现状）。
  - 跨 Clear 撤回点：运行期在环境对象中保留已确认的 Clear 留档快照路径（不经恢复会话），冷读时一并装入；Clear 后未再落笔（空尾区间）也保留撤回点。
  - 桌面 Clear／退出留档快照（`DesktopInkSnapshots`）不变。
- 用例：Clear 后未落笔即离开、写入未完成就返回、写失败、开关运行期切换、关闭恢复后强退重启。

### 4.4 写入底线与保留原因
- 统一判定 `EvaluateUnload(page) -> {Unload, KeepUnconfirmed, KeepWriteFailed, KeepPersistenceOff, KeepLoading, KeepCurrent}`，三环境共用，headless 可测。
- 写入时机即卸载时：翻页与离开环境时排队完整记录，回执确认后才卸载；与恢复开关无关。
- 冷读后撤回边界：三环境都能逐笔撤回并撤回到上一个区间（白板经 `boundaryFallback`／`LoadPreviousInterval`，PPT 经 `LoadPreviousInterval`，桌面经运行期保留的上一区间快照）。
- 持久化根为空：白板现状未核实（调查 §3.5 推断写入失败→常驻）；实施时实测并统一为 `KeepPersistenceOff`。

### 4.5 恢复开关关闭时的崩溃
- 开关关闭时启动不扫描恢复（现状），`desktop-live` 只写不登记，崩溃后重启既不恢复也不应出错。
- 核对点：启动阶段会话目录与 `session\*.lock/json` 在开关关闭时不触碰残留；`desktop-live` 新文件按时间戳与 GUID 命名（`CREATE_NEW` 冲突加 `_n`）；崩溃回调与教学安全模式重启在开关关闭时不读取恢复记录。
- 自检：开关关闭、写入 `desktop-live` 后以测试钩子模拟崩溃退出，重启进程断言无恢复询问、无 Error/Warn 级存储或会话日志、首次写入成功。

## 5. 线程与时序
- 切换事务、卸载、回执消费都在绘制线程；设备即时上下文只有这一条线程使用（D4）。产品侧步骤（显示窗口、设置改挂、隐藏旧组）在窗口线程与 Settings 线程执行，通过事务 ID 与绘制线程握手。
- 存储回执由绘制线程消费（现状），不新增锁。

## 6. 诊断（R5）
- `[Draw3Diag][environment]`（Info，事件级）：`tx=`、`from=`、`to=`、`targetChanged=`、`kind=`、`hwnd=`、`phase=T0..T5`、`confirm=confirmed|timedout|failed`、`released={surface,sizeBytes,undoBytes,compositionBytes,overviewBytes,pendingRetire}`、`vramMiB={before,after}`、`elapsedMs=`、`result=committed|rolledBackA|rolledBackB|safeFailure`。
- `[Draw3Diag][unload]`（Info，事件级）：`env=`、`trigger=page-turn|leave|receipt`、`unloaded=`、`kept={unconfirmed,writeFailed,persistenceOff,loading,current}`。
- 与 S1 的 `[WindowTopmost]`、S4 的 `[WhiteboardWindow]`、S3 的路由诊断共用事务 ID 与场景身份（页、视口修订、目标代次），以便最终集成按时间线对齐（父任务跨子任务验收）。
- 不新增逐帧日志；缓存驻留的逐帧诊断仍只在平移诊断开关下输出。

## 7. 测试
- headless：`EvaluateUnload` 全组合；`DrawingEnvironments` 重置与别名不变式；视图绑定与 `ViewTransform` 更新；切换事务状态机（T0–T5b、三个回滚点（A 准备失败、B 呈现失败、C 窗口准备失败）、安全失败、超时提交）；PPT 单页冷读状态机；PPT 逐页卸载后冷读的撤回能力（逐笔、橡皮、跨 Clear、无重做）——复用 `DC:19405–19450` 一带白板用例写法。
- 产品自检：
  - `--draw3-environment-retarget-test`（新）：两个测试窗口分别作桌面与白板目标，DComp 与 ULW 各一轮；隐藏状态只断言 T2 准备完成；可见窗口断言 T3–T5b、三个回滚点（A 准备失败、B 呈现失败、C 窗口准备失败）、旧目标资源计数归零（区分待退休）、输入准入在 T5b 才开放、命令队列未被清空。
  - 改写 `DC:19430–19447` 白板驱逐用例与 PPT 驻留用例（`--draw3-parked-ppt-retained-test` 等）为新口径；新增 PPT 快翻与加载中离开用例。
  - 桌面暂存往返用例（含持久化根为空、开关关闭、崩溃后重启）。
- 回归门禁：headless 全量；`--draw3-hidden-test`、`--draw3-control-fence-test`、PPT 系列、`--draw3-whiteboard-storage-test`、`--draw3-parked-desktop-exit-test`、平移与缓存系列、`--draw3-contact-measurement-test`、`--draw3-palm-eraser-test`。

## 8. 风险
- `Run()` 1.14 万行、216 个按引用捕获的 lambda：同名引用别名可把 diff 压到最小，但成员化改变析构时机，退出与崩溃路径须逐一核对。
- 呈现器改为每目标一份，涉及读回熔断、帧延迟门、交接屏障等会话状态的归属，须逐项迁移。
- 换目标涉及输入生产者停启（Win7 只有 RTS），回归只能靠本机 RTS 与最终集成实机。
- PPT 翻页卸载后回翻需要冷读，比现状慢；用户已接受（D3）。
- 白板目标在 S4 前不存在，事务的生产首次使用在 S4。
