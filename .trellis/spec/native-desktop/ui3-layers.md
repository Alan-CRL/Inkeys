# UI3 四层结构与宿主边界

本文件记录 `Inkeys/Inkeys/UI/UI3/` 的分层、模块组成、依赖方向和宿主接入合同（2026-11-17，任务 `11-16-ui3-layered-encapsulation` 落地）。证据等级沿用 [../index.md](../index.md)；未标注的条目均为 `【直接确认】`。

## 1. Scope / Trigger

- 新增或修改自绘 UI（按钮、面板、列表、取色器、任何用 D2D 画进分层窗口或外部上下文的内容）时必须先读本文件，判断改动属于哪一层、该放在 `UI/UI3/` 还是产品目录。
- 新增一个承载 UI3 内容的窗口或表面（「宿主」）时，按 §4 的帧目标 / 帧事务 / 输入接入合同接入，不得再手写 `BeginDraw → GetDC → UpdateLayeredWindowIndirect → ReleaseDC → EndDraw`。
- 新增或修改任何 UI3 表面的帧编排（何时出帧、脏区、受理/重试、休眠、光照、悬停/按压反馈）时，必须先读 §7「表面封装硬约束」。

## 2. 四层责任与依赖方向

四层是责任划分，不是继承层级：

| 层 | 责任 | 位置 |
| --- | --- | --- |
| L1 基础绘制与动效 | 图元（Shape/Superellipse/SVG/PNG/Word）、动画值、文字格式、材质、主题状态、内容绘制器、脏区包络 | `UI/UI3/` |
| L2 基础控件 | 按钮（视觉/状态/布局/命中）、指针与手势识别、长按进度、扩展内容合同 | `UI/UI3/` |
| L3 序列与面板 | 按钮列表与排布、面板（外框/开合/候选与已呈现范围/留白阻挡）、叠层、共享光照、连续颜色选择器 | `UI/UI3/` |
| L4 宿主与呈现 | 帧目标、帧事务、提交端、坐标映射、输入接入 | `UI/UI3/` |
| 产品层 | 主栏、More、绘制属性、翻页、形状编辑、状态指示、底栏吸附等的内容组织与业务动作 | `UI/Bar/`、`UI/PageControl/`、`UI/SelectionOverlay/`、`UI/Whiteboard/` |

依赖方向只允许：产品层 → L4 → L3 → L2 → L1 → 基础设施（`Inkeys.UI.RenderPipeline`、`Inkeys.Log` 等）。

`UI/UI3/` 内的硬约束（审查时用检索核对，任何一条命中都是缺陷）：

- 不得 `import Inkeys.UI.Bar*`，不得出现 `Inkeys::UI::Bar`；
- 不得 `#include "IdtMain.h"` / `"IdtState.h"`；
- 不得读取 `barUISet`、`floating_window`、`currentBarThemeStyle`；
- 不认识任何产品消息类型、产品配置项或产品窗口角色；需要产品信息时由产品层以参数、回调或服务对象传入（例：`UIRenderingServices`、`MainContentHandler`、`SetSurfaceInputDiagnosticSink`）。

## 3. 模块组成

UI3 基础模块的命名空间统一为 `Inkeys::UI::UI3`。文件名 `UI3.<Name>.cppm`（+ `UI3.<Name>.cpp`）。工程 filter 为 `Modules\Inkeys\UI\UI3`。

独立模块（不依赖 D2D 设备运行时状态，可被 `InkeysHeadlessTests` 单独导入）：

| 模块 | 内容 |
| --- | --- |
| `Inkeys.UI.UI3.Animation` | 动画值/颜色/透明度/状态、曲线、时间线、事务、推进上下文、字号修正；`UiAnimationAdvanceContextClass::ForFrame(dt, speed, settle)`（普通帧上下文）、`UiHoldOnZeroDt`（首帧/同帧重定向保持姿态）、`UiActivityTag`／`UiActivityAccumulator`（推进时按标签累计“是否在动”，`touched` 含落地帧、`active` 为推进后仍未到目标） |
| `Inkeys.UI.UI3.Metrics` | 通用控件的间距、圆角、描边、图标与文字槽、按压/hover/禁用/光效/时长常量 |
| `Inkeys.UI.UI3.Material` | 颜色与透明度数学、材质解析、边缘光 |
| `Inkeys.UI.UI3.DirtyRegion` | 脏区跟踪、调试包络与统一描边（`StrokeDebugFrames`、`ResolveDebugBoundaryRect`）；表面损伤契约 `SurfaceDamage{local, full, revision}`；帧损伤解析 `ResolveFrameDamage`（整窗替换、只扩刷新、空损伤整窗兜底；1 px 保活留在 ULW 调用方） |
| `Inkeys.UI.UI3.VisualDirty` | 视觉脏区登记表：对象/组登记、逐帧采样比较、候选提交与淘汰、墓碑、重基准、绘制纯度检查（合同见 `rendering-and-ui.md`「UI3 自动脏区登记表合同」） |
| `Inkeys.UI.UI3.SurfaceFrame` | 表面帧管线（2026-12-06，任务 `12-06-surface-a-pipeline-core`）：`SurfacePresentDecision`（出帧需求累计、整块重试、失败退避；失败类别由呈现适配器给出）、`SurfaceDebugOverlay`（调试开关观察、刷新待定、末帧锁存、上一帧框/文字/窗口范围）、`SurfacePresenterCaps`（呈现能力声明）、`SurfaceFramePipeline`（`RequireFull`／`Classify`／`ObserveFont`／`MarkLighting`／`BeginDamage`／`ResolveBusiness`／`ResolvePresent`／`ResolveDebugPresent`／`Accept`／`Reject`／`Retain`）。任何表面的出帧与脏区规则只此一份（§7） |
| `Inkeys.UI.UI3.Superellipse` | 超椭圆路径 |
| `Inkeys.UI.UI3.LoadingIndicator`、`Inkeys.UI.UI3.FrameRing` | 等待/失败动效状态；沿圆角外框的进度环 |
| `Inkeys.UI.UI3.Interaction` | `InteractionTask`、`InteractionMailbox`、`ButtonPointerState`、`PointerGestureRecognizer` |
| `Inkeys.UI.UI3.Progress` | 长按进度的纯状态 |
| `Inkeys.UI.UI3.ListLayout` | 列表排布算法（Main / GroupedGrid / SingleRow） |
| `Inkeys.UI.UI3.PanelStack` | 面板范围、命中几何、叠层与输入归属裁决 |
| `Inkeys.UI.UI3.WakeSignal`、`Inkeys.UI.UI3.FramePacing` | 唤醒信号；一次性到期 `UiDeadline`（原 `PageLoadingDeadline`，保留别名）、`UiNoDeadline`（“没有下一次”统一为 `time_point::max()`）、`UiEarliest`；帧节拍与动画时钟；共享设备丢失判断 `UiIsDeviceLost` |
| `Inkeys.UI.UI3.AnimationRange` | 动画取值范围预测：`UiScalarRange`、`UiResolveAnimationRange`（当前→目标含中点关键帧的曲线极值）、`UiResolveAnimatedRect`、`UiPredictRange(value)`；桌面与白板宿主主栏的包络预测共用（`Bar.WindowGeometry` 保留原名别名） |
| `Inkeys.UI.UI3.PanelMotion` | 面板开合动效：double 精度矩形 `UiRectD`、姿态 `UiSurfacePose`（`UiResolveSurfacePose`／`UiComposeSurfacePose`／`UiFitSurfacePose`）、开合时间线 `UiPanelMotion`、帧 `UiPanelFrame`／`UiResolvePanelFrame`；换边 `UiResolveSideSwitchDurations`／`UiSideSwitchPlan`；静态包络 `UiPanelEnvelope`（宽高分别插值）、`UiSurfaceEnvelope`（等比）与进度区间 `UiPanelOpenProgressRange`、`UiPanelBounceProgressRange`、`UiPanelReversalPeak`。Bar 保留 `EraserAttributeRect`、`EraserSurfacePose`、`BarAttributePanelMotion`、`BarAttributePanelFrame` 别名 |
| `Inkeys.UI.UI3.SurfaceCapacity` | 表面容量策略 `ResolveSurfaceCapacity`（`Fit`／`Dynamic`／`Viewport`，两轴独立、16 px 步长、1.25 倍余量、设备上限截断）与 `SurfaceCapacityMaxExtent(featureLevel)`；Draw3 层块容量的唯一来源 |
| `Inkeys.UI.UI3.DragSession` | 通用拖放状态机（阈值、接触 ID、点击/放下/取消），不依赖主栏与 ImGui（合同见 `settings-component-editor.md`） |
| `Inkeys.UI.UI3.PresentationProbe` | 有限场景观察协议（`Ui3Finite*`、`Ui3Svg*`） |
| `Inkeys.UI.Bar.PanelLayoutModel` | Bar 产品层独立模块，定义属性面板列表、默认顺序、排列校验与页内移动 |

分区（`Inkeys.UI.UI3:<Name>`，只作为整体使用的重型运行时）：

| 分区 | 层 | 内容 |
| --- | --- | --- |
| `:Primitive`、`:Format`、`:Theme`、`:Envelope` | L1 | 图元、DWrite 格式缓存、主题（产品绑定主题状态来源 `SetThemeStyleSource`，UI3 查询时实时读取；`ScopedThemeStyle` 在当前线程的作用域内覆盖该来源；状态变化在查询路径上经边沿闩锁通知订阅者）、图元可视包络 |
| `:Renderer` | L1 | 内容绘制器 `UIRendering`：设备相关缓存与内容绘制；不拥有目标、不 Begin/End |
| `:Button` | L2 | `ButtonClass` 与标准按钮的配置、推进、命中、绘制入口；固定按钮入口与扩展内容合同 |
| `:VisualDirtySampler` | L2 | 标准图元、按钮、固定按钮的登记表采样器与可见性门槛（与绘制门槛一致） |
| `:List` | L3 | `ButtonListOf` 容器 |
| `:Panel` | L3 | `Panel`：外框、候选/已呈现范围、留白阻挡；开合只经 `SetExternalState` 同步拥有者的 `UiPanelMotion` 结果，自身不再推进动效 |
| `:Lighting` | L3 | 光照状态机、共享光照发布与订阅、指针通知 |
| `:ColorPicker` | L3 | 连续颜色选择器（主栏与形状样式栏共用） |
| `:Host` | L4 | `FrameTarget`、`FrameTransaction`、提交端、`FrameCoordinateMapping` |
| `:HostInput` | L4 | 共享输入邮箱、表面注册表、输入 owner 的所有权与泵、离屏 worker |

根模块 `Inkeys.UI.UI3`（`UI3.cppm`）`export import` 全部分区与全部独立模块，是产品层的唯一常规入口。

Bar 产品分区（`Inkeys.UI.Bar:<Name>`）：

| 分区 | 内容 |
| --- | --- |
| `:MainContent` | 实栏和预览共用的主栏内容布局、视觉目标、绘制及悬停提示 |
| `:ContentInstance` | 设置预览宿主、独立视觉和沙盒状态、确认后的命中 |
| `:DrawAttribute` | 绘制属性的共享布局、目标写入、面板/笔型菜单/曲线与提示绘制 |

### 产品层的引用约定

- 产品层翻译单元在全局作用域写一行 `using namespace Inkeys::UI::UI3;`，之后不加限定地使用 UI3 名字。不得在 `namespace Inkeys::UI::Bar` 里再写 using 指令或 using 声明把 UI3 名字引进 Bar（迁移期垫片，已全部删除）。
- 需要限定名时写 `Inkeys::UI::UI3::X`（或 `UI3::X`），不得写 `Inkeys::UI::Bar::X` 去指一个 UI3 符号。
- 进入 UI3 的符号不带 `Bar` 前缀（`UiShapeClass`、`UIRendering`、`ButtonVisualParts`、`DirtyRegionTracker`）；留在产品目录的类型保留 `Bar` 前缀（`BarButtonClass`、`BarUISetClass`、`BarPageSurface`）。`BarButtonClass` 继承 `UI3::ButtonClass`，只追加产品元数据。
- 产品层为标准按钮入口补主栏缺省值时，写同名重载并转调 `Inkeys::UI::UI3::` 的入口（例：`AdvanceButtonVisual(BarButtonClass&, …)` 把 `preset == Divider` 作为 `separator` 传入）。UI3 的通用入口不读取产品 `preset`。

## 4. 宿主边界合同（L4）

### 4.1 Signatures

```cpp
// :Host
enum class FrameTargetKind { GdiCompatibleBitmap, PlainBitmap, ExternalContext };
class FrameTarget {
    FrameTarget(UIRendering& renderer, FrameTargetKind kind);
    void BindRenderer(UIRendering*);
    void SetExternalDirtyClipEnabled(bool);             // 仅 ExternalContext
    HRESULT Ensure(const DeviceEpoch&, UINT32 w, UINT32 h);          // 位图形态
    HRESULT AttachExternalContext(ID2D1DeviceContext*, unsigned long long generation, UINT32 w, UINT32 h);
    void Discard();
    void NotifyExternalEndDraw(HRESULT);                // 仅 ExternalContext
};
class FrameTransaction {
    FrameTransaction(FrameTarget&, const D2D1_RECT_F& dirtyRect);   // 构造即开始：裁剪先于清空
    void FinishDrawCommands();                                       // 退出裁剪；之后做提交准备
    FrameTransactionResult Commit(const FramePresentSink&, const FrameCommitStepObserver& = {});
    FrameTransactionResult EndWithoutPresent();                      // 延后/放弃本帧
};
struct FrameTransactionResult {
    bool commitRequested; HRESULT getDc; bool sourceDcMissing;
    bool presentAttempted, presentSucceeded; DWORD presentError;
    bool releaseDcAttempted; HRESULT releaseDc; HRESULT endDraw;
    bool PixelsCommitted() const;   // 四步全部成功
};
struct FrameTransactionLogState { void Report(const char* role, const FrameTransactionResult&) noexcept; };
struct FrameCoordinateMapping { POINT screenOrigin; double layoutScale; POINT targetOrigin; int lightingOutset; };

// :HostInput
bool RegisterInteractionSurface(HWND, uint64_t generation, SurfaceInputHandler, SurfaceInputTick,
    SurfaceInputCancel, void* context, bool nativeWindow = true, uint64_t contentInstance = 0);
void UnregisterInteractionSurface(HWND, uint64_t contentInstance = 0);
bool SubmitSurfaceInput(const SurfaceInputEvent&);
struct MainContentKey { uintptr_t hostId = 0; uint64_t contentInstance = 0; };   // 缺省键 = 桌面主内容
bool RegisterMainContentHandler(const MainContentHandler&, MainContentKey key = {}, std::shared_ptr<void> context = {});
void UnregisterMainContentHandler(MainContentKey key = {}) noexcept;
bool SubmitMainContentInput(std::shared_ptr<void> payload, MainContentCoalesce, MainContentAdmit, MainContentKey key = {});
bool BeginInteractionWorker() noexcept;  void EndInteractionWorker() noexcept;
steady_clock::time_point PumpInteractionWorker(void* mainContext, steady_clock::time_point now);
void WaitInteractionInput(steady_clock::time_point deadline, uint64_t observed);
```

### 4.2 Contracts

- **绘制器与目标分离**：`UIRendering` 只持有设备相关缓存并执行内容绘制。目标位图、设备上下文、Begin/End、脏区裁剪归 `FrameTarget`；绘制器经 `NotifyFrameTargetReady/Discarded`、`NotifyFrameDirtyClipPushed/Popped`、`NotifyFrameBegunWithoutClip`、`NotifyFrameEnded` 得知设备与帧状态。帧目标重建、丢弃、换上下文都先通告「已丢弃」（绘制器清设备缓存并触发 `resetDeviceCaches` 服务），再通告「就绪」。
- **三种形态**：`GdiCompatibleBitmap`（分层窗口，提交端拿到 `GetDC(COPY)` 的源 DC）；`PlainBitmap`（事务先 EndDraw，提交端拿到已结算的目标位图，用于读回类提交端）；`ExternalContext`（上下文与目标归宿主，事务不 BeginDraw/Clear/EndDraw，宿主 EndDraw 后必须调 `NotifyExternalEndDraw`）。
- **事务顺序固定**：Begin → 推入脏区裁剪 → Clear → 绘制 → `FinishDrawCommands`（退出全部裁剪/图层）→ 宿主的提交准备 → GetDC → 提交端 → `ReleaseDC`（空修改矩形）→ EndDraw。每帧恰好一次 Begin/End；析构时未结束的事务自动 `EndWithoutPresent`。
- **异常收尾**：提交端或分步观察回调抛出异常时，`Commit` 仍先归还 DC、再 EndDraw（各一次），异常照常传播；下一帧可以正常开始。
- **成功判定归宿主**：事务只如实返回四步结果。只有 `PixelsCommitted()` 且宿主自己的后续步骤（窗口几何交接、回执核对等）成功，宿主才可以消费脏区、发布命中与已呈现范围。失败时保留旧的成功快照并保留全脏重试。
- **视口裁剪**：内容绘制不保证自己限制在视口内（柔和阴影会画到视口之外）。位图形态由帧目标的脏区裁剪保证；`ExternalContext` 若 `SetExternalDirtyClipEnabled(false)`，宿主必须自己裁到视口。
- **内容绘制入口不认识宿主**：一段内容（例：主栏的 `DrawMainBarContent`）只依赖传入的绘制器、设备上下文、`FrameCoordinateMapping` 和本帧状态，不读窗口句柄、不读某个特定帧目标的成员、不依赖 GDI 兼容标志。
- **输入**：一个有界邮箱、一个输入 owner。表面事件与宿主主内容的消息共用同一 FIFO，保序、每批最多 32 条、溢出即取消全部已准入的捕获。表面注册键是「HWND + 内容实例」；同键的新注册使旧注册失效。主内容消息在 UI3 里是不透明载荷（`shared_ptr<void>`），合并与准入由宿主回调在邮箱锁内判定，只在相邻两条都是主内容消息时才询问合并。生产输入循环留在宿主线程，所有权、等待与泵由 `:HostInput` 提供。
- **多个主内容实例**：主内容处理器按 `MainContentKey{hostId, contentInstance}` 注册，同一时刻允许多个活动（桌面主栏、白板主栏、设置预览各一个）。缺省键（桌面）与表面事件共用上面那条 FIFO；其余键各有自己的邮箱、续接上下文（注册时交来的 `context`）与截止时间，由同一个输入 owner 在每轮泵里依次轮询（`pollInstance`），单个实例每轮最多续接 32 次，不让一个实例饿死其它实例。注销某个键只取消该键的捕获与在途输入，不影响其它键。自带已路由邮箱的实例（白板主栏：Down 时预留 Down 与终态槽、只合并 Move）由 `pollInstance` 直接从该邮箱续接，不经 `SubmitMainContentInput` 二次入队，以免失去预留。
- **几何工厂来源**：几何、描边样式等与工厂绑定的 D2D 资源一律从**实际绘制的设备上下文**取工厂（`UIRendering::ContextFactory(context)`），不使用进程级共享工厂。同一份内容可能被画进 UI3 自己的设备，也可能画进宿主提供的外部上下文（Draw3 的 D2D）；两者工厂不同，混用会得到 `D2DERR_WRONG_FACTORY`。几何缓存按「工厂 + 设备代次」判旧；Draw3 的 D2D 代次最高位恒为 1，与 UI3 的代次（低 63 位）不相交，换上下文时缓存必然失效。SVG／PNG 位图缓存在代次不同时先清再上传。
- **面板输入归属**：面板登记进 `PanelStack`；点落在谁的已呈现范围内、谁在前，由叠层统一裁决。面板的已呈现范围与成员命中快照在同一把锁内一起提交和读取。
- **主题来源与多实例**：进程级主题来源（`UI3.Theme.cpp` 的 `themeStyleSource`）只绑定桌面主栏实例的 `barStyle`（`Bar.Initialization.cpp`，仅 `GdiCompatibleBitmap` 目标），外部上下文实例不得改绑。其它实例（白板主栏与白板翻页）在自己的绘制作用域内用 `ScopedThemeStyle`（线程局部，按作用域恢复）提供本批的深浅色与透明度；同一批里的所有块使用同一份值。合同见 [whiteboard.md](whiteboard.md)“白板控件层、D10 布局与外观”3.5。

- **层块局部更新（Draw3 上层）**：`LayerTile::partial` 为真时 `damage` 是相对该块上一次光栅的块局部损伤（空 = 无像素变化）。每张纹理（DComp 屏上／retired／spare surface、手动合成纹理）记 `SurfaceContent{已绘修订, 块坐标, 纹理内调试框}`，每块记最近 8 次光栅的 `TileRasterHistory`。复用纹理时 `PlanTileRaster` 只在“纹理修订 → 当前修订”的历史完整、块坐标与调试开关一致时把这段历史的损伤之并作为请求区（调试框开启时再并入纹理内旧框与新框），否则整块；不能只取“上一帧 ∪ 这一帧”（顺延、取消、拒收、只移位都会打断严格轮换）。未受理光栅的损伤并入后续光栅（carry），受理后清零：按受理确认损伤的表面（翻页）与按光栅确认的表面（主栏）都不漏画；carry 非空的块即使本批没有新损伤也强制光栅（`RasterCarryPending`，预绘、手动提交、就地更新三处）。局部块的红框画纹理内容里记下的实际重画范围 `SurfaceContent::mark`（DComp 光栅时画进纹理，手动合成合成时按当前纹理画），业务报告的 `damage` 只参与变化判定；手动合成在判定变化前把 carry 非空的块标为重画，使补画进入输出损伤。`PaintLayerTile` 的清除与裁剪都用请求区（块局部）；DComp `BeginDraw(&request)`，绘制原点 = 返回 offset − 请求区左上角；请求区为空时不 BeginDraw。

### 4.3 Validation & Error Matrix

| 条件 | 结果 |
| --- | --- |
| `Ensure` 用于 `ExternalContext` / `AttachExternalContext` 用于位图形态 | `E_UNEXPECTED` |
| `Ensure` 宽或高为 0 | `E_INVALIDARG` |
| 新目标资源任一步创建失败 | 返回该 HRESULT，旧目标保持可用；每设备代次每个 API 记一次 Error |
| `Commit` 时事务未激活（没有上下文或已结束） | 返回缺省结果：`commitRequested=true`，`PixelsCommitted()==false` |
| `GetDC` 成功但没有给出 DC | `sourceDcMissing=true`，`getDc=E_POINTER`，不调用提交端，仍 EndDraw |
| 提交端为空（`ExternalContext` 宿主自行呈现） | `presentAttempted=false`、`presentSucceeded=true` |
| `EndDraw` 返回 `D2DERR_RECREATE_TARGET` | 宿主丢弃本地帧目标（`Discard`）；共享设备丢失另经 RenderPipeline 上报，两者分开处理 |
| 表面事件的注册代次与当前注册不符、或没有活动注册 | 丢弃该事件；诊断开启时经宿主登记的诊断出口输出 |
| 输入邮箱溢出 | 清空在途输入、建立取消屏障、先取消主内容捕获再取消表面捕获；记一次 Warn |
| 同一个 `MainContentKey` 已有处理器、或缺少必需回调时 `RegisterMainContentHandler` | 返回 `false`；其它键的注册不受影响 |
| `SubmitMainContentInput` 用非缺省键，而该键没有活动注册，或该实例自带已路由邮箱（由 `pollInstance` 直接续接，不接受二次入队） | 返回 `false`，载荷丢弃 |
| 把一个工厂创建的几何画进另一个工厂的上下文 | 禁止；一律经 `ContextFactory(context)` 取工厂（全仓不再有 `GetGeometryFactory`／`SharedD2DFactory`） |

### 4.4 Good / Base / Bad Cases

- Good：新宿主持有自己的 `FrameTarget` 与 `UIRendering`，每帧 `Ensure` → 构造 `FrameTransaction` → 调内容绘制入口 → `Commit(提交端)` → `FrameTransactionLogState::Report(角色, 结果)` → 仅在 `PixelsCommitted()` 且自身后续步骤成功后发布命中。
- Base：延后或放弃本帧时调 `EndWithoutPresent()`；EndDraw 成功时它不算失败，日志闩锁也不把它当成恢复；EndDraw 失败仍按失败记录。
- Bad：在事务之外对同一上下文 `BeginDraw`；提交失败后仍推进已呈现范围；把绘制器从一个帧目标直接借给另一个帧目标使用而不经 `BindRenderer`。

### 4.5 Tests Required

| 入口 | 断言点 |
| --- | --- |
| `Inkeys.exe --ui3-host-offscreen-test`（`Bar.Host.Test.cpp`，不创建窗口） | 同一帧主栏内容画进普通位图目标、外部上下文（两种裁剪方式），与 GDI 兼容路径逐字节相同；视口外全透明；连续多帧不漂移；丢弃目标后绘制器清缓存并能重建；`transaction-unwind.*`：四种抛出点之后下一帧四步全部成功；`log.*`：UI3 生命周期记录落盘 |
| `Inkeys.exe --ui3-golden-dump <目录>` | 35 个场景的 BGRA 与基线逐字节相同（纯迁移类改动必须保持） |
| `Inkeys.exe --ui3-input-worker-test` | 生产邮箱、派发、续接、截止时间、取消；多个主内容键并存时互不影响（按压、展开、面板）、两实例交错输入与同号触点、注销一个键时另一个键的手势继续 |
| `Inkeys.exe --draw3-renderer-pixel-test`（WARP）与 `--draw3-renderer-pixel-test-hardware` 的 `[Draw3D2D]` | 同一段 UI3 内容画进 Draw3 的 D2D 上下文，与同一适配器上独立设备的参照逐像素相等；换上下文后几何缓存重建 |
| `InkeysHeadlessTests.exe --no-window` | `Interaction`、`Progress`、`ListLayout`、`PanelStack`、`FramePacing` 等独立模块的单元测试 |

所有 `Inkeys.exe --…-test` 入口都在产品的日志启动点之前返回。需要核对日志落盘的入口自己开测试专用日志会话：`--ui3-host-offscreen-test` 把 `Inkeys::Log::Start` 的根目录指向隔离目录 `Build/ui3-host/runtime-config/`，结束前 `FlushAndStop` 并断言 `[UI3]` 的 `frame target recreated / attached / discarded` 各至少出现一次（`log.session`、`log.ui3-frame-target-lifecycle`）。日志入口非阻塞、可能丢弃，断言只要求「至少一次」，不核对条数。其余入口不启动日志，其日志调用为空操作。

### 4.6 Wrong vs Correct

#### Wrong

```cpp
// 宿主自己管理 Begin/End 与 GDI 互操作，失败分支各写一遍
context->BeginDraw();
context->PushAxisAlignedClip(dirty, D2D1_ANTIALIAS_MODE_ALIASED);
context->Clear(&transparent);
DrawContent(renderer, context);
context->PopAxisAlignedClip();
HDC dc = nullptr; interop->GetDC(D2D1_DC_INITIALIZE_MODE_COPY, &dc);
const BOOL ok = UpdateLayeredWindowIndirect(hwnd, &info);   // 这里抛出或提前 return 就漏 ReleaseDC/EndDraw
interop->ReleaseDC(nullptr);
context->EndDraw();
PublishHitTargets();                                         // 没有核对四步结果
```

#### Correct

```cpp
if (FAILED(target.Ensure(epoch, width, height))) return Retry();
FrameTransaction transaction(target, dirty);
DrawContent(renderer, transaction.DeviceContext(), mapping);
transaction.FinishDrawCommands();
// 提交准备（租约、几何核对……）放在这里；被否决时 transaction.EndWithoutPresent()
const auto result = transaction.Commit([&](const FramePresentSource& source) -> FramePresentOutcome
{
    info.hdcSrc = source.sourceDc;
    const BOOL ok = UpdateLayeredWindowIndirect(hwnd, &info);
    return { ok != FALSE, ok ? ERROR_SUCCESS : GetLastError() };
});
presentLog.Report("my-host", result);
if (result.PixelsCommitted()) PublishHitTargets();
else RetainDamageForRetry();
```

## 5. 有意保留在产品层的专有绘制

以下内容没有标准按钮对应物，通过固定按钮的扩展内容合同（`FixedButtonDrawOptions::underlay/content`）接入，不搬进 UI3：线宽斜向胶囊预览、粗细连续预览、滑块与精调拨盘；翻页主题色与网格/点阵预览；橡皮示例与自动粗细分隔线/箭头；状态指示器及其超椭圆进度环、主 Logo；多步形状提示的步骤圆环与文字；Geometry 滚动条。

带扩展回调但没有声明内容范围（`contentExtent`）的按钮不做整体剔除，按保守方式绘制。

## 6. UI3 日志规则

- `UI/UI3/` 内一律 `Inkeys::Log::Module::UI3`；在全局模块片段以相对路径包含 `Log/Log.h`。
- UI3 的代码可能运行在渲染线程、输入 owner、窗口过程：**只用 `TryFormat` / `TryWrite`**，不用可能等锁的 `Info/Warn/Error`。
- 不做逐帧日志，只在边沿或经闩锁后记录：

| 事件 | 级别 | 频率 |
| --- | --- | --- |
| 帧目标重建 / 附着外部上下文 / 丢弃（形态、像素尺寸、设备代次） | Info | 每次发生 |
| 设备相关资源创建失败（API 名、HRESULT） | Error | 每设备代次每类资源一次 |
| 精确遮罩失败回退 | Warn | 每设备代次一次 |
| 帧事务失败（四步各自的结果） | Error | 首次失败记录，持续失败不重复 |
| 帧事务从失败恢复（连续失败次数） | Info | 每次恢复一次 |
| 输入表面注册/注销、主内容处理器注册/注销、光照订阅者登记/注销 | Info | 每次发生 |
| 输入邮箱溢出 | Warn | 每次发生 |
| 输入回调或离屏输入 owner 抛出异常 | Error | 每次发生 |
| 主题状态发布、面板开合、颜色选择器打开/提交/取消 | Debug | 值或状态变化时 |
| 长按进度资源失败后停止尝试 | Warn | 每次手势一次 |
| SVG / PNG 图元生成或上传位图失败（阶段、尺寸、内容长度、HRESULT） | Error | 每个图元每设备代次一次 |
| SVG / PNG 资源提取失败（资源类型与名称）、SVG 尺寸解析失败、PNG 解码失败 | Error | 资源提取每资源每进程一次；其余在设置内容时每次发生 |

宿主绑定/解绑帧目标的日志由产品层用自己的 Module 记录（`role=…`）。日志不包含用户文档内容。`RenderPipeline` 的 `[UI3Diag]` 聚合机制见 [ui3-render-diagnostics.md](ui3-render-diagnostics.md)。

## 7. 表面封装硬约束（禁止自写简化实现）

来源：用户裁定（2026-12-06，任务 `12-06-ui3-hosted-surface-parity`）。白板宿主主栏曾另写一套简化的“何时出帧/何时整块”规则，并且只桥接了部分悬停反馈，导致无变化时整块重画、属性面板悬停丢失。封装审计见该任务 `research/ui3-encapsulation-audit.md`。

**规则：任何承载 UI3 内容的表面（桌面主栏、白板宿主主栏、翻页、形状编辑器、组件页预览、以后的插件或新窗口）一律使用 UI3 的封装实现，不得自写、复制或缩水实现以下任何一项。** 缺封装时先把完整实现抽进 UI3（或产品层的共享入口），再接入；不得为了“先跑起来”在宿主里写简化版。

| 能力 | 唯一实现（迁移完成后） | 宿主允许提供的只有 |
| --- | --- | --- |
| 推进后的出帧需求分类（推进、光照、字号、renderOnce、sustain、结构变化、保活、未分类兜底、末帧锁存） | UI3 表面帧管线 | 推进结果与结构变化事实（输入），不写分类规则 |
| 损伤解析（视觉键、成员登记表、整块兜底、空损伤、调试框范围） | UI3 表面帧管线 + `DirtyRegionTracker` + `VisualDirtyRegistry` | 视口/块坐标与呈现能力（是否支持局部、是否需要保活像素） |
| 受理/重试/设备丢失/修订确认链 | UI3 表面帧管线 + `FrameTransaction` | 实际提交结果（成功、拒收、取消、设备丢失） |
| 休眠、到期唤醒、动画时钟 | UI3（`UiDeadline`、动画时钟、活动标签） | 宿主调度器的唤醒入口 |
| 光照（主光、点光、笔色光、共享光照域、接触抑制、光照损伤） | UI3 `:Lighting`；订阅共享光照的表面（翻页、形状编辑器）用 `:Renderer` 的订阅者光照阶段 `AdvanceSubscribedSurfaceLighting`（损伤 = 可见面板 ∩ 光照影响圆，取旧 ∪ 新，主光、点光按各自变化计入；映射或总开关变化整块） | 光标样本、坐标换算、所属域；订阅者只提供受光面板范围 |
| 悬停/按压视觉反馈 | 输入只写状态，渲染侧用 UI3 悬停/按压对账对象派生视觉 | 命中结果与状态写入 |
| 主光锚点、笔色光等主栏规则 | 主栏共享入口（如 `ResolveMainBarFrameLightingInput`） | 沙盒或宿主的工具值 |

判定方法（审查时逐条检索，命中即缺陷）：

- 宿主代码里出现“`changed || active` 之类自己累计需求再决定整块/局部”的分支。
- 宿主代码里出现对 `ForceFullDamage`、`unclassified*`、`ResolveFrameDamage` 的直接调用（帧管线内部除外）。
- 宿主或产品层出现各自的 `appliedHover_` 对账、或交互线程直接对渲染图调用 `StartButtonHoverVisual`/`StopButtonHoverVisual`。
- 复制主栏的工具→按钮映射、光照输入拼装、包络或面板几何公式。
- 只给测试用的另一条帧路径（测试必须走生产路径）。

呈现差异（ULW 窗口、Draw3 图层块、ImGui 纹理、离屏位图）只能体现为呈现适配器的**能力声明**与**提交实现**，不得体现为另一套分类或解析规则。迁移完成前已知的存量分叉见上述审计 §3，由该任务树（子任务 A–F）逐项删除。迁移进度：桌面主栏（A）、白板宿主主栏（C）、翻页（D：PPT 翻页窗口经 `PresentPageFrame`、白板翻页块经 `WhiteboardPages::Plan`，两者共用 `BarPageSurface` 场景内置管线，场景自有损伤账本已删除）、形状编辑器（E：桌面与白板都只走 Draw3 `ShapeEditor` 图层块，`ShapeEditorSurface::PlanFrame` 开计划、`NotifyLayerDrawEnded` 按光栅确认，成员登记表 + 订阅者光照；`presentPending` 自写判定、整块写法与测试专用的非图层 ULW 路径 `PresentShapeEditorFrame`/`HostedShapeEditor` 已删除，golden 改走图层路径）、组件页预览（F：`BarContentInstance` 内置管线，`Plan`/`Complete` 为生产入口，成员用主栏/面板共享登记入口，纹理按计划局部更新、调试框由管线给范围后 `StrokeDebugFrames` 描边；设置宿主自累重画判定已删除）已迁，全部表面迁移完成，存量分叉表清空。

### 7.1 表面帧的固定调用顺序（`SurfaceFramePipeline`）

每帧按以下顺序调用；表面只提供推进事实、视觉键与绘制，规则全部在管线里：

1. 推进（动画、面板、属性）→ 成员登记表 `Prepare()`；有成员损伤时标记一个分类键。字号需求 `ObserveFont(pending, uncovered)`；无登记的结构变化 `RequireFull()`（默认立即让跟踪器整块并要求出帧，静止表面也会出这一帧；`SurfaceFullRequest` 的两个开关只为主栏既有调用点与搬移前逐条等价，新宿主不用；不得直接调用跟踪器的 `ForceFullDamage`）。
2. 光照阶段 `AdvanceSurfaceLighting(machine, renderer, …)` → 变化时 `MarkLighting(primary, cursor, 主光键, 点光键)`；订阅共享光照的表面改用 `AdvanceSubscribedSurfaceLighting`（`full` 时 `RequireFull`，局部损伤并入跟踪器并作为本帧光照事实）。表面自己需要的直接驱动键（如整栏拖动）也在此前标记。
3. `Classify(SurfaceDemandInputs)`；`SurfacePresentDecision::ShouldPresent()` 为假时本帧不出帧。
4. `BeginDamage(表面范围, 登记表, 本帧登记表候选, alphaOnly, 根布局替换)` → 观察段（`ShouldObserve` 的键 `Observe` 当前包络）→ `ResolveBusiness()` → `ResolvePresent(SurfacePresentInputs)`（得到本次计划的 `revision`；声明了保活能力的呈现在 `keepAlivePixel` 为真时并入 1 px 保活像素）→ `ResolveDebugPresent(...)` 得到最终提交范围与调试框（开关刷新整窗、旧框擦除、防御兜底都在这里；范围为空时本帧不光栅）。
5. 按最终提交范围裁剪绘制并提交；成功：先 `SurfacePresentDecision::CompleteAttempt(成功)`，再 `Accept(revision, SurfaceOverlayCommit{…})`（同一次调用里确认跟踪器、开帧时记下的登记表候选与调试覆盖层；出帧需求由受理做最后决定，顺序反过来会被 `CompleteAttempt` 清掉；受理失败时它自己保留损伤并要求一次整块重试帧）；失败：`Reject(revision)`（只作废当前计划，过期修订忽略）或 `Retain()`（设备丢失等无计划的失败）+ `CompleteAttempt(失败)`。事务是同步的：同一时刻只有一份计划，`BeginDamage` 开新一帧即作废未受理的旧计划，迟到或重复的受理按失败保留（整块重画）。计划从 `BeginDamage` 开始打开：本次计划的 `ResolveBusiness`／`ResolvePresent` 只看开帧时的整块状态；开帧之后、受理之前提出的 `RequireFull` 不属于本次计划（不改本次解析与跟踪器提交），留到下一帧，出帧要求保持到它被成功提交（受理时若仍有它，重新要求出帧，且不报告末帧）。登记表已淘汰开帧时记下的候选时，受理整体按失败保留。Draw3 图层块按光栅确认（光栅成功即 Accept，层表拒收/取消由 Draw3 carry 与重建补画；命中与面板在层表受理时提交）。管线仍是同步单计划，Draw3 图层块另需满足以下五条（任务 12-06 C 白板主栏块、D 白板翻页块、E 形状编辑器块已落地）：
   1. 宿主每次 `BeginBatch` 都给出能画**当前全状态**的绘制回调；管线无计划时损伤为空，但回调照给（就地重建、手动合成补画都靠它）。
   2. 取消预绘候选后生产者必须重新申请批次：`LayerTile::redraw` 与独立准入信号 `PresentationLayer::advanceRequested` 不随取消清零，只在重新成批（`BeginBatch` 首行）、冻结/最小化、隐藏取消时清除；`BeginBatch` 未成批（外部帧不可开）时保留信号。
   3. 所有终态都要收尾打开的计划：光栅成功受理、光栅失败拒收；`DrawEnded(S_FALSE)`（本批无需光栅）立即按空批次受理；容量解析失败与前块失败时经 `controlsRejected` → `Discard` 拒收（过期修订被忽略）。没有打开的计划或本帧未实际光栅时，`DrawEnded` 不产生副作用。
   4. 设备代次变化要在开计划之前交给管线（`Retain`/整块），不能在开计划后作废计划。
   5. 局部块的未受理光栅由 carry 覆盖（`RasterCarryPending` 使下一批必然重画）；块坐标变化（如画布原点）走整块，不能当作空计划。
6. 呈现能力只在构造时以 `SurfacePresenterCaps` 声明：`keepAlivePixel`（ULW 为真，其余为假）；`ownsDebugOverlay`（Draw3 图层块为真：呈现按实际重画范围自绘红/绿框，管线在该能力位下视调试为关——不刷新、不重涂、不出框、覆盖层记为空，但照常维护末帧锁存并给出 `finalCommitted`；宿主一律传真实的调试开关）。宿主不得自己判断何时需要保活像素或怎样画框。

参照实现：桌面主栏 `Bar.RenderLoop.cpp`；最小示例：`Bar.Host.Test.cpp` 的 `CheckMinimalUi3Surface`（只用 UI3 公开接口与 `Inkeys.UI.RenderPipeline` 的设备入口，插件可照此接入）。管线持有表面成员的引用，不可复制或移动。

### 7.2 悬停/按压对账（`Inkeys.UI.UI3.Interaction`，任务 12-06 B）

- 请求：`HoverPressRequest` 一个原子字打包进程级单调序号、离开方式（`HoverLeave::Fade/Immediate/PressContinue`，对应 `StopButtonHoverVisual(immediate, preserveVisual)`）、hovered、pressed；`Enter/Leave/Press/LeaveAndPress` 由输入侧调用，`Read/Assign` 供渲染侧与白板快照。
- 对账：逐控件 `HoverPressReconciler`（序号变化只重放最后一条进入/离开，按下位变化才 Press，复刻旧“按身份合并、每身份最后一条”队列）；列表+目标 `HoverTargetReconciler<Key>`（`Prepare/Commit` 保持站点原有循环内顺序，`Hoverable` 门控，`ReconcilePress` 含序号重载）。取色器内部悬停按部位各一个 `HoverPressRequest`（色调、关闭；切换部位时旧部位 `Leave(Fade)`、新部位 `Enter`），渲染侧每部位一个 `HoverPressReconciler`，经过另一个按钮再返回时两部位各自重放最后一条。视觉翻译只在 `:Button` 的 `ApplyHoverLeave`/`ButtonHoverOps`/`PartsHoverOps`。
- 合同：同一宿主的所有请求写入与渲染侧读取共用一把锁，渲染一次读出全部快照后再施加，保证读到的是请求写入序列的前缀（与旧 drain 同语义；面板自有的按下字段如色块 `pressed` 不在请求通道内，与悬停请求的先后沿用原写入顺序，同旧闭包一样可能单帧交错）；对账在帧首、一切早退之前；每帧只读一次取色器内部请求（`ReconcileHover` 后同帧 `Advance` 不再对账）。
- 判定（检索即缺陷）：产品层出现 `appliedHover_`、交互线程调用 `Start/StopButtonHoverVisual` 或直接写视觉阶段（如笔型菜单关闭改为写阶段清理请求、帧首施加）、闭包式视觉投递（`QueueInteractionVisualFeedback` 已删除）。组件页预览的悬停/按压已由任务 12-06 F 迁入同一对账（输入只写请求，推进开头施加）。

## 8. 主栏受理几何与动画预约

- **适用范围**  桌面折叠点击、紧凑指示器、白板撤回浮窗让位。
- **接口**  `BarRecallAttributePanel::Advance` 分别发布 MotionBounds 和 CapacityBounds，`BarUISetClass::BindInputFrame` 绑定外部已受理命中。桌面由 `CalculateDirtyAndDrawPresent` 决定位图与窗口。
- **约束**  让位时合并移动按钮中心与退出进度的极值。白板交互侧按相同布局代次的受理快照同步两个历史键的显隐，同一快照重复绑定也须同步。命令仍核对当前页和历史可用性。桌面 Down 需要新建拖动表面时可一并预约展开位图，确认展开并吸收尾输入后才切换普通窗口预测。
- **异常**  提交拒收不更新成功几何。重试延续原动画段的增长统计。迟到抬起、取消、历史耗尽均不能发命令。溢出按真实边界安全扩容并排查预测。
- **拖动范围**  首次 Down 合并实际内容、含回弹的预测和相同显示代次与倍率下的成功可见内容。独立余量只按抓取阈值和视觉上限计算。后续手势不继承旧透明边距，预测越屏时必须保留实际所需范围。
- **紧凑提示**  按未加宽的底板夹取停靠点。普通通知只淡出，持久项飞行随同批文字的已知宽度变化。首帧预留同批已测量的文字和持久项飞行，停留期仅保留成功窗口内尚未交接的范围，先扣掉已有边距再由视口控制器统一扩边。仅剩停靠图标时清除预约。扇形删除到退场结束都用冻结槽位。扇形与底板相交时完整光栅化相交底板以保持像素一致，ULW 仍提交原损伤。
- **诊断**  `INKEYS_BAR_INDICATOR_TRACE=1` 记录队首、选中项和叠层状态。稳定居中变宽允许局部移动，完整调试叠层下仍整窗校准。`INKEYS_UI3_TEST_NATIVE_ULW=1` 让容量夹具额外向隐藏分层窗口提交。比对需同时覆盖自动交接和拒收，不能把每条到期都当新输入。
- **判定**  允许新目标首帧扩容和休眠末帧收紧。固定段后续增长、用历史容量扩张命中或为未知指示项常驻最大窗口均应排查。
- **回归**  `--ui3-host-offscreen-test` 检查让位四边和热重开，`--ui3-input-worker-test` 检查同快照重绑，`--draw3-whiteboard-window-test` 核对图标、文字和历史修订，`--ui3-bottom-dock-transition-test` 从 Down 前统计重建，`--ui3-idle-capacity-test` 与全绘逐像素对照。
- **易错示例**  折叠按钮放在屏幕中心只能作为对照。展开居中正例应同帧出现 widthChanged、rootMoved、partialRoot，且实际提交面积小于窗口。
