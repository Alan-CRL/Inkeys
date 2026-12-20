# 白板控件与画布解耦：定位结论、现状架构与方案选项

2026-12-17 晚，Claude 接手调查。本文只记调查与选项，**架构尚未裁定**，裁定前不改代码。原有逐轮实测见 [frame-pacing.md](frame-pacing.md)。

## 1. 定位结论

**直接原因（日志可证）。** 书写时，一个 UI 帧被拆成「等准入 → 规划 → 光栅 → 等画布提交」四段，每段各占一个画布周期的空档。[15:25:04 样本](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L250)：到期到开工 11.7 ms，规划 5.7 ms 和光栅 3.5 ms 之间隔了 20.1 ms，就绪到受理 9.9 ms。到期到受理共约 51 ms，加上前一拍，可见 UI 间隔 67 ms。

**同线程对照。** 紧接着的 [15:25:05 窗口](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L251) 画布空闲，`canvas=0`、`maxUiGapMs=17.5`。同样的规划与光栅代码在画布不占线程时能跑满 60 FPS。卡顿来自与画布争同一条线程，不是控件代码本身跑不动。

**为什么必须拆段。** 画布 120 FPS 时 Draw3 线程每 8.33 ms 要交一次墨迹。白板控件每帧工作（Debug）：规划平均约 2.1–3.6 ms、最长 12.5 ms，单块光栅平均 0.8–2.8 ms、最长 16.9 ms（第 249–251 行汇总）（[278](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L278)、[309](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L309) 行）。最长的单项已超过一个完整画布周期，放不进任何一个周期的余量。现行的「画布后额外放行」每个 UI 周期只给一步，规划和光栅至少两步，即至少两个 UI 周期（33 ms）。

**根本原因（架构）。** 父任务 `12-02-midterm-step3-whiteboard-window` 的 D2 规定 Draw3 绘制线程统一光栅白板控件。D4 为兼容 Win7 不开 D3D 多线程保护，设备即时上下文只能由这一条线程使用。两份周期性工作串行在一条线程上，总量超过周期时，调度只能在「UI 降帧」和「画布掉帧」之间取舍。前几轮的预算、保底、额外放行、绝对期限都在这个取舍里调参数。即使调度做到最优（规划与光栅同一空档、去掉多余等待），120/60 下书写时 UI 也只能接近 30 FPS，遇到 17 ms 的光栅仍会挤掉画布帧。不建议继续在同线程调度上迭代。

**桌面/PPT 为何没有这个问题。** 桌面主栏与 PPT 翻页是 UI3 RenderPipeline 的客户端：独立串行渲染线程、WARP 设备、ULW 分层窗口，由 DWM 合成两个窗口。同一会话 [UI3Diag 第 106 行](../../../../Build/ARM64/Debug/Inkeys/Logs/2026-12-17T15-24-43.log#L106)：桌面主栏每帧回调平均约 6.3 ms、最长 29 ms，与白板控件的量级相当，只是不占画布线程。

## 2. 现状架构

| 项 | 桌面 / PPT | 白板 |
| --- | --- | --- |
| 窗口 | Draw3 画布窗口 + UI3 主栏窗口、翻页窗口（各自 ULW） | 单个白板窗口（DComp 路线带 `WS_EX_NOREDIRECTIONBITMAP`） |
| 主栏/翻页的绘制线程 | UI3 RenderPipeline 串行线程 | Draw3 绘制线程（`WhiteboardControlsHost` → `RenderExternalFrame` + `paint`） |
| 主栏/翻页的设备 | RenderPipeline 共享 WARP 设备（生产只用 WARP，`Backend::Hardware` 未启用）、多线程 D2D factory | Draw3 硬件设备、单线程 D2D factory（`Draw3.GraphicsInitialization.cpp:303`） |
| 合成 | DWM 合成多个窗口，互不等待 | DComp 路线：同一棵 visual 树、单一 DComp 设备、Draw3 线程一次 `Commit`；手动路线：Draw3 用 `cleanCanvas` 合成后 `Present` |

**白板 DComp 树**（`Draw3.TransparentPresentation.cpp:2007`、`:2185`）：

```text
白板 HWND ── IDCompositionTarget（topmost=TRUE，唯一 DComp 设备，建于 Draw3 的 DXGI 设备）
  └─ root visual
       ├─ canvas visual ← composition 交换链（FLIP_SEQUENTIAL，2 缓冲，waitable）
       ├─ ShapeEditor 容器 ─ 各块 visual ← IDCompositionSurface
       ├─ Controls 容器 ─ 主栏块 / 左翻页块 / 右翻页块 visual ← IDCompositionSurface（候选用备用 surface，受理后 SetContent 交换）
       └─ Cursor 容器 ─ 光标块 visual ← IDCompositionSurface
```

画布渲染与 `Present1`、控件规划与光栅、`SetContent`、`Commit` 都在 Draw3 线程。命中在层表受理（`Commit` 成功）后发布。DComp 目前只被当作「同一线程产出的多个层」的合成器，各层可以按不同频率更新，但生产与提交都串在一条线程上，DWM 的独立合成能力没有用上。

**手动路线**：Win8+ DComp 失败时回退 HWND flip，Win7 用 Sequential 单缓冲。`cleanCanvas` 常驻，每次提交先从它恢复区域，再合成上层纹理。控件纹理也由 Draw3 线程光栅。

## 3. 已查证的平台事实

- **跨设备 visual 树（Win8 DComp v1 起）**：官方文档 [Basic concepts › Cross-device visual trees](https://learn.microsoft.com/en-us/windows/win32/directcomp/basic-concepts) 写明，不同 DComp 设备创建的 visual 可以组合进同一棵树。某个 visual 的改动只在创建它的设备 `Commit` 时生效。需要多个同时进行的事务时，应使用多个设备、可分属多个线程，各自提交。除 visual 外，一个组合里的其他对象（surface 等）须来自同一设备，所以控件的 visual 与 surface 要由同一个生产设备创建。同一文档说明一次 `Commit` 内的 surface 内容（BeginDraw/EndDraw）与 visual 属性在同一帧生效。
- **同一 HWND 的 target**：[CreateTargetForHwnd](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositiondevice-createtargetforhwnd) 规定每个窗口最多一个 topmost、一个非 topmost target。跨设备子树不需要第二个 target。
- **WARP 与 DComp**：微软示例 [DirectComposition_WAM.cpp](https://github.com/microsoft/Windows-classic-samples/blob/main/Samples/DirectCompositionWindowsAnimationManager/cpp/DirectComposition_WAM.cpp) 在硬件失败时用 WARP 设备建 DComp 设备与 surface。官方文档没有直接写明，需原型确认。
- **Win7**：没有 DComp。两个硬件设备之间可以用 `D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX` 共享纹理（DXGI 1.1）。WARP 与硬件设备之间不能共享，需要 CPU 中转。

## 4. 方案

共同前提：白板控件的规划与光栅离开 Draw3 线程，由一个「控件生产线程」完成。主栏、翻页、UI3 的绘制与帧管线代码基本不动，宿主、线程归属与上屏方式改变。这需要修订 D2，部分修订 D1 的「控件画进白板交换链、使用白板设备」。

### 推荐：分线程生产，Win8+ 交给 DWM，Win7 由 Draw3 只做贴图合成

1. **生产线程**：独占白板主栏实例的渲染图与两侧翻页场景，按界面帧率（30/60）用自身期限推进，持有自己的 D3D11 设备与 D2D。交互 worker 仍只发布不可变快照，唤醒对象改为生产线程。
2. **Win8+ DComp 路线（跨设备子树）**：生产线程用自己的 DXGI 设备建第二个 DComp 设备，创建控件 visual 与 surface。Draw3 把生产线程的根 visual 挂到现有 Controls 容器下，只在建树、重建、撤下时 `Commit` 一次。之后每帧由生产线程 BeginDraw/EndDraw、设置偏移与裁剪，再提交自己的设备，DWM 直接合成。Draw3 每个 UI 帧的成本为零，Z 序不变（光标层仍在最上）。命中在生产线程 `Commit` 成功后发布，仍是「像素与命中同批受理」，只是受理方换成生产线程。冻结、T5b 撤下、最小化时，由 Draw3 从容器摘下该 visual 并提交，立即隐藏，不依赖生产线程进度。
3. **手动路线（Win7、Win8+ HWND flip 回退）**：生产线程把完成帧放进交接缓冲（最新完成帧可取，过时帧合并，记录累计损伤）。Draw3 每次呈现时取最新完成帧，把损伤区拷到自己的控件纹理，再沿用现有 `cleanCanvas` 合成。画布空闲时按 UI 期限唤醒 Draw3 出帧（沿用 D1 的统一辅助循环）。两侧都是同一适配器的硬件设备时用 keyed mutex 共享纹理，由 GPU 拷贝。任一侧为 WARP 或共享失败时走 CPU 位图，只上传损伤区。命中仍在 Draw3 受理该帧时发布，保留现有合同。Draw3 每个 UI 帧只多一次损伤区拷贝，预计远小于 1 ms，需实测。

预期：书写时 UI 不再与画布争线程，帧率只受生产线程自身成本限制（Debug 下每帧约 3–12 ms，低于 16.7 ms）。画布线程卸掉 UI 工作，P99 应回到无 UI 窗口的水平（14.8–16.3 ms）。偶发 17 ms 光栅只让 UI 那一帧延后，不影响画布。

### 备选

- **统一贴图**：所有路线都走交接缓冲，由 Draw3 拷贝进 DComp surface 并提交。只有一套上屏代码，生命周期与命中合同几乎不变。代价是 UI 上屏仍跟随 Draw3 的提交节拍，60/60 时可能出现相位抖动；Draw3 每帧多一次拷贝。可以作为分步实施的第一步，再把 DComp 路线换成跨设备子树。
- **控件另开窗口**（白板也像桌面那样用独立分层窗口）：解耦最彻底，但推翻 D1 的单 HWND 输入路由、光标层置顶和白板窗口层级合同，改动面最大，不推荐。
- **保持同线程，只优化调度与成本**：上限约为书写时 UI 30 FPS，且 17 ms 光栅仍会挤掉画布帧。只适合作为 Win7 的降级兜底，例如书写时 UI 降档或直接落到终值。

## 5. 待用户裁定

1. 是否修订 D2，让白板控件的规划与光栅离开 Draw3 线程。这是所有解耦方案的前提。
2. 生产线程的归属与设备：
   - A（推荐）：Draw3 为白板控件新建专属线程与独立硬件设备，无硬件时用 WARP。生命周期跟随白板目标，由 Draw3 统一协调。光栅走硬件，不受设置窗口占用 UI3 串行线程的影响。代价是多一个设备和一套设备恢复。
   - B：挂到 UI3 RenderPipeline（WARP，与桌面主栏同一路径），复用 UI3 的调度、恢复与诊断。代价是 CPU 光栅；串行线程会被设置窗口阻塞，实测单批可到 100 ms（第 449 行）；DComp 要建在 WARP 设备上（待原型确认）。
3. Win8+ 上屏方式：跨设备子树（推荐）或统一贴图（可作为第一步）。
4. Win7 方式：交接缓冲加 Draw3 贴图合成（推荐）、同线程降级，或独立窗口。
5. 现有 16 个未提交文件（见第 6 节）的去留。

## 6. 现有未提交改动的分类

| 类别 | 文件 | 新架构下 |
| --- | --- | --- |
| 落笔自动收起（功能修复） | `Bar.Interaction.cpp`、`Bar.Main.cppm` 的 `NotifyCanvasContactStarted`、宿主 `CanvasContactStarted` 接线 | 保留 |
| 动画按真实间隔推进、业务期限拆分 | `Bar.Scene.cpp`、`Bar.RenderLoop.cpp`、`PageControl.*`、`HostedBarWake` | 生产线程仍需要，基本保留 |
| 同线程调度实验 | `Draw3.CompositionClock.h` 的 `WhiteboardWorkAfterCanvas`，`Draw3.TransparentPresentation.cpp` 的分步候选与画布后放行，`Draw3.DrawingController.cpp` 的相关接线 | 作废，随新架构移除 |
| 诊断与回归 | `Draw3.PresentationLayers.h` 的 `WhiteboardPacingDiagnostics`、`HiddenWindowTest.*`、`ui3-render-diagnostics.md`、`draw3_composition_clock_tests.cpp` | 诊断可留作前后对照的基线，调度实验的测试随之移除 |

## 7. 实施前需原型确认

- 跨设备子树在本机 DComp 上的实际表现：挂接、摘下、Draw3 重建树后重新挂接、两设备各自 `Commit` 的帧一致性。
- 生产设备用硬件还是 WARP 时，DComp surface 的局部更新成本与 DWM 合成成本。
- 主栏、翻页渲染图搬离 Draw3 线程后，Draw3 侧仍读取的数据（形状编辑器避让的 `mainBarBody`、白板光照域、命中快照）改为跨线程快照发布。
- Win7 共享纹理在常见旧驱动上的可用性；失败时 CPU 位图回退的上传成本。

## 8. 用户裁定后的三个细节（2026-12-17 晚）

用户已裁定修订 D2，生产线程选 B（UI3 RenderPipeline，WARP）。原话见 prd「用户裁定」。

### 8.1 本机能否走非 DComp 的白板路径

- 性能页「透明呈现方式」（`Experimental.Inkeys3.Draw3.PresentationMode`）只作用于桌面透明画布。白板选路由 `SelectWhiteboardRoute(!IsBelowWindows8() && !forceWhiteboardSequential, styled)` 决定（`Draw3.TransparentPresentation.cpp:4156`），只看系统版本和白板窗口是否带 `WS_EX_NOREDIRECTIONBITMAP`。窗口样式取 `ProductHost().InitialWhiteboardRoute()`（`IdtState.cpp:5204`），后者只做 DComp 探测（`Draw3.Host.cpp:4334`）。产品里没有可切换的入口。
- HWND flip：只有 `--draw3-whiteboard-window-test` 用 `hiddenTestFailWhiteboardComposition` 注入 DComp 建链失败时才会进入，运行期 DComp 故障换窗后也会进入。
- Win7 Sequential：Win8+ 上不可达。`TransparentPresentationOptions::forceWhiteboardSequential` 已声明，但没有任何调用方置位。
- 要在本机测手动合成，需要加一个诊断开关，例如沿用 `INKEYS_WHITEBOARD_PACING` 的环境变量方式，把首选路线改成「普通窗口 + HWND flip」或「普通窗口 + 置位 `forceWhiteboardSequential`」。HWND flip 与 Win7 链共用 `cleanCanvas` 手动合成，Win11 也支持 `DXGI_SWAP_EFFECT_SEQUENTIAL`。性能页「软件加速」可以把 Draw3 设备换成 WARP，用来模拟无驱动或弱显卡。本机模拟不了 Win7 的 DXGI 1.1 / D2D 平台更新运行时、Win7 驱动行为、Basic 主题下没有 DWM 的情况及 Win7 机器的性能，这几项仍须实机验证。

### 8.2 形状编辑栏与白板背景是否每帧绘制

都不是每帧重画，但都在 Draw3 线程。

- **形状编辑层**：Draw3 线程用单线程 D2D 工厂光栅 `ShapeEditorSurface`，走 UI3 表面帧管线。只在会话或内容修订、悬停按压、光照或连续动画时出帧，连续动画受界面 30/60 FPS 限制，末帧后休眠，并且平时只重画局部损伤。块一移动（拖动形状、平移视口）就 `RequireFull` 整块重画（`Bar.ShapeEditor.cpp:2720`）。桌面与白板一致。它和画布共线程的风险与控件层同类，但触发场景主要是编辑形状，很少与书写并发。
- **白板背景**：不是独立的层，在画布这一帧里垫在墨迹下面，用 scissor 只画本帧的脏区，与墨迹同帧（`whiteboard.md`「白板背景栈与同帧合成」）。主题、纹理或明暗类别变化时整帧重画。DComp 平移用滚动矩形，只补新露出的条带；HWND flip 与 Win7 链平移整帧。画布没有变化时不提交。
- **划分建议**：形状编辑层与光标层跟随画布视口，需要和墨迹同帧移动，留在 Draw3。固定在窗口上的主栏和翻页移到 UI 线程。这次只迁控件层。

### 8.3 Win7 路径下两台设备各按各的帧率时如何合成到一个窗口

Win7 没有 DComp，窗口里只有 Draw3 的一条交换链（Sequential 单缓冲；HWND flip 回退为 2 缓冲）。DWM（Aero）或 Basic 下的 GDI 只看到这条链。所以最终合成由 Draw3 完成，UI 线程只负责供应像素。

1. **UI3 线程（WARP）按界面帧率出帧。** 在自己的位图（`FrameTargetKind::PlainBitmap`）里推进、规划、光栅。提交端把本帧损伤区拷进交接缓冲，记录修订号、累计损伤和候选命中，并发出就绪信号。WARP 的像素在系统内存里，读回就是一次内存拷贝。
2. **交接缓冲用三槽。** 三个槽分别给 UI 写、已就绪、Draw3 读，双方都不阻塞，也不会读到半帧。UI 连续出了多帧而 Draw3 还没取时，只保留最新一帧，损伤取自上次被取走以来的并集。
3. **Draw3 在自己的节拍取最新一帧。** 时机是画布帧，或者画布空闲时被就绪信号唤醒。Draw3 把累计损伤区上传到自己设备上的控件纹理，再沿用现有手动合成：从 `cleanCanvas` 恢复该区域，混合控件纹理，带脏区 `Present`。提交成功后受理该修订：发布命中，并通知 UI 侧这一修订已经上屏，供它的损伤历史使用。
4. **帧率。** 画布 120、界面 60 时，大约每两次画布提交带上一版新 UI。画布空闲时，Draw3 只为 UI 的脏区做一次小合成。画布 60、界面 60 时，若 UI 在两帧画布之间就绪，Draw3 余量足够就单独提交，否则并入下一帧画布，后者最多晚一个画布周期。
5. **代价。** 和现在相比，Draw3 每个 UI 帧的工作从「规划 + 光栅」（Debug 下 3–12 ms，最长 17 ms）降为「损伤区上传 + 小块混合」。预计远低于 1 ms，需实测。

Win8+ DComp 路线不需要第 3 步：UI3 线程用自己的 DComp 设备提交，DWM 负责合成。HWND flip 回退与 Win7 走同一套交接缓冲。

### 8.4 追问：Draw3 帧循环里各层怎样按自己的频率更新；交接缓冲会不会读不到帧

**Draw3 帧循环。** 「Draw3 120 FPS」指的是画布时钟。上层每层另有一个 `LayerClock`（`Draw3.CompositionClock.h:227`），循环每轮做三步：

1. 等到最早的期限。候选有画布期限（有墨迹变化时每 8.33 ms 一次）、各层 `clock.nextDue`（`layerWait`，`Draw3.DrawingController.cpp:24674`）、重试和保底期限，输入也能提前唤醒循环。
2. 醒来后只做到期的部分。形状编辑层在 `Stage`（`Draw3.ShapeEditorLayer.inl:170`）里判断：快照代次没变、时钟也没到期，就直接跳过，不推进也不光栅。代次变了（拖动控制点、会话变化）就立即更新，不受 30/60 限制。只有出现、悬停之类的连续动画按 `clock.Submitted(now, 30|60)` 的节拍推进。
3. 画布有脏区就渲染并 `Present1`。上层有变化的块经预算准入后光栅，在同一轮 `Commit`。画布没到期时，上层可以单独 `SubmitLayers`。

**没变化的层不重画。** DComp 里它的 surface 一直挂在 visual 上，DWM 每次合成照常使用。手动合成用已提交的纹理。以 120/60 连续动画为例：t=0 画布和编辑层都画，t=8.3 只画画布，t=16.7 两者都画，依此类推。代价是编辑层和控件层用的是同一套预算准入与 50 ms 保底，和画布同线程的结构性风险也一样，只是很少与书写并发。

**交接缓冲（Win7 / HWND flip）用三槽信箱，不会读不到帧。** 三个槽分别是：

- 后槽：UI 线程正在写；
- 就绪槽：最近一帧写完的；
- 前槽：Draw3 正在用的。

UI 线程写完后，原子交换后槽和就绪槽，并标记「有新帧」。Draw3 取帧时，仅在有新帧时原子交换就绪槽和前槽，否则继续用前槽。正在写的帧永远在后槽，不会占用就绪槽。所以 Draw3 不会因为 UI 线程正在写而跳过；它在任何时刻都能拿到最近一帧完整的帧，不等待也不阻塞对方。UI3 将来升到 120 FPS，UI 线程几乎一直在写，这一点也不变。

跳过的只会是 Draw3 来不及取的中间帧，比如 UI 120、画布 60 时每两帧取一帧，这是有意的合并。为保证像素正确，UI 线程发布时拷入槽的范围是「自 Draw3 上次取走的修订以来的累计损伤」，Draw3 上传这块就和最新帧一致。命中只发布 Draw3 实际呈现的那一版，被跳过的版本永不发布。Win8+ DComp 路线没有这个缓冲：UI 线程直接提交自己的 DComp 设备，DWM 一直显示最近一次提交的内容。

## 9. 方向变更（2026-12-17 夜）

用户改选同线程方案，原话见 prd「用户裁定更新」。本文第 4–8 节的分线程推荐与生产线程 B 作废，相关事实描述（第 2、3、8.1、8.2、8.4 节的帧循环部分）仍然有效。新方向：

- 白板控件仍由 Draw3 光栅，到期即画，不再按画布预算顺延。
- 性能页新增「白板呈现方式」（自动 / DirectComposition / 传统叠加），用于在 Win11 上测手动合成路径。

依据：15:24:43 会话中纯书写、UI 无动画的窗口（第 210、211 行）每秒只有 2–3 次 UI 规划、0 次光栅，UI 基本处于休眠。
