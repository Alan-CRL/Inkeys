# S4 技术设计：独立全屏白板窗口与背景

基线 `8bb70ad2`；前提：S1（只抬根原语）、S2（每目标呈现器、切换事务、视图绑定、卸载口径）、S3（Draw3 D2D、层模型、墨迹解析／最终合成边界、目标输入路由、光标呈现策略）已完成。行号只供定位。2026-12-02 经三轮 Codex 只读审查后整体改写，正文即为定稿。

## 0. 分阶段

S4a 白板窗口角色、样式、光标与状态机 → S4b 不透明呈现器选路与背景同帧 → S4c 环境切换（复用 S2 事务）与任务栏／最小化／关闭 → S4d 删除 Freeze → S4e 日志、规范。S4 完成到 S5 完成之间白板里没有控件（只能经任务栏关闭），这段时间只以自检验证，不做实机交付。

## 1. S4a 白板窗口

### 1.1 角色与样式
- 窗口服务新增 `WindowRole::Whiteboard`，在 overlay 线程创建（消息与其他覆盖层同线程）。
- 样式：`WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX`（无边框全屏；系统菜单用于任务栏右键或 Shift＋右键的窗口菜单与 Win+D 等 Shell 最小化；无标题栏时不承诺 `Alt+Space` 菜单，用户入口以白板“更多”菜单与任务栏为准）；扩展样式 `WS_EX_APPWINDOW`（D8：始终有任务栏按钮）；DComp 选路时加 `WS_EX_NOREDIRECTIONBITMAP`（建窗期决定，§2.1）；不带 `WS_EX_LAYERED/TOOLWINDOW/NOACTIVATE/TOPMOST`；无 owner；不参与 S1 的根置顶。
- 类背景刷为空，`WM_ERASEBKGND` 返回 1，避免显示前闪白。图标与标题沿用 Freeze 现用的应用图标与 `WhiteboardWindowTitle`。
- 几何：主显示器像素矩形（现状）；`WM_DPICHANGED`／显示变化时重设大小并经 S2 视图绑定更新通知 Draw3。
- 消息转发：白板窗口的输入与相关消息接入产品到 Draw3 的转发（S2 §2.4，现 `DrawpadMsgCallback`）。

### 1.2 光标（D15，S3 §4 策略）
- `WM_SETCURSOR`（`HTCLIENT`）：策略为画布光标时 `SetCursor(nullptr)` 并返回 `TRUE`；策略为系统光标时 `SetCursor(对应光标)` 并返回 `TRUE`；非客户区交给默认处理。
- **移动模式**：鼠标为“抓手”——张开手（悬停）、握拳手（拖动中）；Windows 无内置抓手光标，新增两个光标资源（多分辨率 `.cur`，或按当前 DPI 由矢量图生成 `CreateIconIndirect` 光标并在 DPI 变化时重建）；笔为系统默认小圆点（不隐藏系统光标）；触摸无光标。
- **主动刷新**：`WM_SETCURSOR` 在鼠标捕获期间不会随状态变化重发，因此在模式切换、按下取得捕获（立即换握拳）、抬起或失去捕获、输入来源变化时由窗口线程主动 `SetCursor`（沿用 `Draw3.WindowControl.cpp` 现有的主动光标刷新做法）。
- 移动模式下精确触控板拖动经 S2 §2.4 迁移的 DirectManipulation（WM_POINTER）／Win11 触控板方案（RTS）保持现状行为（验收项）。

### 1.3 生命周期与状态机
- 第一次进入白板时创建；关闭白板时销毁（先完成设置窗口改挂再销毁，避免连带销毁设置窗口）；最小化保留。
- 白板窗口状态 `Closed | Opening | Shown | Minimized | Restoring | Closing` 与活动环境分开记录；`SC_MINIMIZE/SC_RESTORE/SC_CLOSE`、`WM_SIZE`（核对实际 `SIZE_MINIMIZED`／`SIZE_RESTORED`）、`WM_CLOSE`、Shell 引起的最小化（如 Win+D）与程序自身发出的重入消息合并进同一状态机；程序发出的消息按事务 ID 识别，不当作用户请求。
- 优先级：最小化期间收到关闭 → 直接关闭（不先进入白板）；还原过程中收到关闭 → 关闭优先；事务进行中的新请求排队到事务结束后按最新意图处理。
- `WM_ACTIVATE` 失活不做环境切换（D8：后台仍是白板）。
- 现以 `Handle(Freeze)==hwnd` 判定的白板消息分派（`Window.cpp:196–229, 737–760`）改到白板角色。

### 1.4 全屏标记
- 切换时点：S4a 期间保留旧的 Freeze／Drawpad 全屏路径，到 S4c 接管环境事务时再整体切换为下面的单目标。
- `ShellFullscreenState` 目标改为白板窗口单项（`Shown` 且非最小化时 TRUE）；桌面根与 Drawpad 恒 FALSE（删除 `ResolveTargets` 的三目标逻辑）；`ShellFullscreen` worker 补失败边沿日志（现无日志）。

## 2. S4b 不透明呈现器与背景同帧

### 2.1 白板链选路（与桌面透明后端分开探测，D17）
| 环境 | 窗口 | 交换链 | waitable | DWM 相位 | 上层合成 |
| --- | --- | --- | --- | --- | --- |
| Win8+，DComp 可用 | 带 `WS_EX_NOREDIRECTIONBITMAP` | `CreateSwapChainForComposition`，`B8G8R8A8_UNORM`、`DXGI_ALPHA_MODE_IGNORE`、`FLIP_SEQUENTIAL`、2 缓冲 | 沿用现有画布 waitable 策略（只约束画布） | 对齐 | DComp 子 visual（S3 §2） |
| Win8+，DComp 失败（建窗期或运行期） | **不带**该样式重建（窗口代次 +1，走 S2 事务） | `CreateSwapChainForHwnd`，`B8G8R8A8_UNORM`、`FLIP_SEQUENTIAL`、2 缓冲、`DXGI_SCALING_NONE`、alpha `IGNORE`；**不用滚动矩形**（平移整帧） | 无 | 对齐（DWM 合成时序） | 手动合成（S3 §3.3） |
| Win7（Aero 与 Basic，均不依赖 DWM） | 普通 | `CreateSwapChainForHwnd`，`SEQUENTIAL`、单缓冲、`DXGI_SCALING_STRETCH`、alpha `UNSPECIFIED`，无滚动矩形 | 无 | Aero 对齐；Basic 只按帧节拍 | 手动合成，`cleanCanvas` 常驻（D16） |
| Win7 链也失败 | — | — | — | — | 留在原环境，按工作区切换失败提示（可回滚出口），不进入白板 |

- 运行期重建白板窗口（例如 DComp 设备运行期失败）复用 S2 切换事务（新旧目标为同一环境的新旧白板窗口），并以实际 Shell 状态验收任务栏按钮仍恰好一个。
- 白板目标没有辅助选择输出（白板选择态从主画布输出，现状）。

### 2.2 背景栈（D13）
```text
struct BackgroundSource {                // 接口形状；本期实现底色与纹理
  virtual BackgroundKind Kind() const;   // Solid | Pattern | Media（将来 PDF 页、图片对象）
  virtual RECT WorldBounds() const;      // 世界坐标范围（Solid/Pattern 无界）
  virtual bool Render(BackgroundRenderContext&, const InkViewport&, std::span<const RECT> dirty);
  virtual uint64_t Revision() const;     // 内容变化使对应区域失效
};
struct BackgroundStack { small_vector<BackgroundSource*, 4> sources; };  // 视觉自下而上：底色 → 纹理 → 媒体
```
- 归属：属于页内容（S2 画布内容），由页主题（S2 后在环境对象中的 `whiteboardThemes`）构造；对应 UInk Canvas 的 `background`（格式不变）。桌面／PPT 的栈为空。
- 合成：按 S3 §3.1——先解析透明墨迹，再把背景栈以 under pass 依次垫到墨迹之下（从最靠近墨迹的来源开始：媒体 → 纹理 → 底色）；橡皮与 Retain 只作用于墨迹。DComp 画布链与手动合成 `cleanCanvas` 同一合同。
- 媒体来源（将来）：自带解码与瓦片缓存、按世界坐标与脏区叠入；本期只用一个测试来源验证顺序与脏区调用。
- 主题变化：来源 `Revision` 变化使整个视图失效、整帧重画。
- `CanvasFrameTraits.background` 删去 `ExternalFreeze`，改为“背景栈是否为空”；`publishWhiteboardViewport` 到 Freeze 的跨线程通道删除。

### 2.3 平移不变的图案
- 现后备图案 PS 用 `1.5*fwidth(d)` smoothstep 抗锯齿（`shaders/cpu-gpu-contracts.md:177`），`fwidth` 取决于 2×2 quad 对齐，整数平移后边缘覆盖率可能不同（`DC:2181`）。
- 改为解析抗锯齿：在世界像素坐标（屏幕像素 + 整数视口偏移）中求点到圆心／线的距离，滤波宽度取常量 1 像素（视口为 1×，C2d 只做缩放就绪），覆盖率为确定函数；同一世界像素在任何整数平移下得到相同结果。非整数 DPI 下间距按现有常量（24 DIP）换算，相位只取决于世界坐标。
- 删除 `PlanPanPresentation` 中因图案退整帧的条件（`anchor.whiteboardPatternActive || frame.whiteboardPatternActive`）；滚动露出条带按世界坐标重画背景 + 墨迹，与平移部分逐像素拼接。
- 不建常驻背景缓存池（纯色／点阵／网格按需在脏区内光栅化）。
- 外观与 D2D 现状可能有细微差异（点的边缘柔和度）：截图对照现 Freeze 渲染，差异记录待用户确认。

## 3. S4c 环境切换、任务栏、最小化、关闭

### 3.1 进入白板（来自桌面或 PPT）——复用 S2 §2.2 事务
- 产品侧发起事务（事务 ID），按 S2 的 T0–T5 执行；S4 负责产品侧动作：
  - T2 前：`EnsureWhiteboardWindow()`（隐藏）；设置窗口 owner **意图**登记为 `Whiteboard`（尚不执行）。
  - T3：显示白板窗口并尝试前台激活（失败只记日志，不抢焦点）；全屏标记。
  - T0：向 S2 提供旧环境窗口状态快照（设置 owner、各窗显隐、全屏标记）。
  - T5a（窗口准备，返回回执）：在 Settings 线程把设置窗口改挂到白板窗口并确认成功 → 显式隐藏桌面覆盖层组（放大镜宿主、DrawpadPresentation、Drawpad、PPT 四窗、主栏；owned popup 不随 owner 隐藏，逐个隐藏；定格若开启先关闭）→ 全屏标记；白板窗口不在置顶组，进入后不抬桌面根。任一步失败返回失败回执，S2 执行回滚 C（按快照恢复）。
  - T5b：S2 最终提交后记录转换日志。
- 回滚 A／B：首次创建的白板窗口销毁、已存在的窗口恢复原状态；设置 owner 意图回到原值；桌面组保持显示。

### 3.2 离开白板（最小化或关闭）——同一事务反向
- T2：Draw3 在仍显示桌面组之前，于隐藏的桌面目标上准备首帧（桌面组此时仍隐藏）；白板按 D3 保存（不卸载）。
- T3：显示桌面／PPT 覆盖层组（各窗按原显隐规则）。
- T4：桌面目标上屏确认（S2 §2.3 分后端证据）。
- T5a：设置窗口改挂到桌面 owner（绘制态 Drawpad，选择态无 owner）并在 Settings 线程确认 → 以显式的待提交环境（桌面或 PPT）调用 S1 根置顶（`Workspace`，失败只记日志）→ 白板最小化（`SW_SHOWMINNOACTIVE`，保留任务栏按钮、撤销全屏标记）或销毁（关闭）→ 白板确认写入后卸载 → 放映有效时按现有 `CompleteWhiteboardReturnFocus` 交还前台 → 转换日志。
- PPT 放映中允许最小化（D8）：删除三处禁用（`IdtMain.cpp:4071`、`IdtState.cpp:1714`、`PageControl.cpp:1083`）。

### 3.3 还原（任务栏、Alt+Tab 选中最小化的白板）
- 状态机收到还原且当前环境不是白板 → 发起进入白板事务；窗口保持最小化直到 T2 准备完成，T3 再还原显示。

### 3.4 设置窗口 owner 意图（D7）
- 现协调器用一个布尔位表达 Drawpad／无 owner（`IdtState.cpp:152–188`），切工具时可重新发布。扩为 `Whiteboard | Drawpad | None`，携带环境与目标代次；事务只在 T5 应用并确认；工具切换引起的重发按当前环境解析，不得覆盖事务结果；白板窗口重建（§2.1）时同样在事务内改挂。

### 3.5 替换的现有机制
- 工作区 Prepare/Complete 中 Freeze／Drawpad／Presentation 的白板样式切换、`ApplyWhiteboardActivationStyle`、`ApplyMinimizeWhiteboardGroup`／`ApplyRestoreWhiteboardGroup`、白板 NOTOPMOST band、`whiteboardGroupMinimized_` 与 `WhiteboardWindowGroupMinimized()` 的读者（Bar、PageControl、Whiteboard、IdtState）改为基于“活动环境 + 白板窗口状态”的新事实；Drawpad 不再需要白板激活样式（始终 `NOACTIVATE|TOOLWINDOW`）。
- 白板菜单“最小化”、任务栏最小化、系统菜单最小化统一走 §3.2；S1 保留的工作区样式与 region 读回校验随事务重写删除，只处理 API 失败。

## 4. S4d 删除 Freeze

- 按 S5 任务调查 §6.2 清单逐类删除：窗口角色与激活样式分支；owner 链（`DrawpadPresentation` 的 owner 改为 MagnifierHost，缺失时无 owner）；`OverlayRoot()` 回退顺序（`MagnifierHost → DrawpadPresentation → Drawpad → …`）；TopWindow 线程 `Show(Freeze)`；`IdtFreezeFrame` 的 Freeze 提交（定格画面由放大镜窗口显示；PPT 加载页 `kPptLoadingPageEnabled=false` 与“超级恢复”提示 `FreezeRecall` 为死代码，一并删除；定格开关逻辑保留）；故障槽 `FailureSlot::Freeze`／`Reason::FreezeFailures` 与 fatal 测试；放大镜排除表（长度改 9）；UI3 `Client::WhiteboardFreeze` 与调度探针；白板背景模块 `Whiteboard.cpp` 的 Freeze 分支（剩余职责交 S5 收口）；Draw3 `ExternalFreeze`；PageControl Freeze 夹具；headless 测试。
- **启动权重**：启动里程碑权重表有 `static_assert(NominalTotal() == 1000)`（`Startup.Progress.cpp:45`）；删除 `FreezeFirstFrameCommitted` 时把其权重并入 `Draw3FirstFrameCommitted`，总和保持 1000。
- S1 窗口快照（`[WindowSnapshot]`）的角色表同步去掉 Freeze、加入白板窗口。
- 删除后全仓 `grep WindowRole::Freeze` 为空。

## 5. 日志
- `[WhiteboardWindow] event=enter|minimize|restore|close|create|destroy|rebuild tx=… state=… result=… from=… to=… shown=[…] hidden=[…] taskbar=present|absent fullscreen=0|1 setting=owner:<role>|none elapsedMs=…`（Info，事件级；`tx` 与 S2 事务 ID 一致）。
- 创建／销毁／重建失败、`MarkFullscreenWindow` 失败：首次 Warn、恢复 Info。

## 6. 测试
- headless：白板窗口状态机（最小化、还原、关闭、失活不切换、重入消息识别、关闭优先级）；全屏标记单目标；设置 owner 三态意图；白板链选路表；图案世界坐标抗锯齿的平移不变性（CPU 参考，多 DPI、多偏移）。
- 真实 HWND（`window_tests.cpp`）：白板窗口样式（APPWINDOW、SYSMENU、非 TOPMOST、无 owner）；进入后桌面组全部隐藏；最小化后桌面组可见、白板 iconic；关闭后白板销毁；设置窗口改挂；删除 Freeze 相关旧用例。
- 产品自检 `--draw3-whiteboard-window-test`（新）：进入／平移／最小化／还原／关闭；回滚 A／B；DComp 失败选路（注入）；滚动帧占比——**只在 DComp 路径断言**滚动增量不下降（HWND flip 回退与 Win7 `SEQUENTIAL` 链不用滚动矩形，只断言像素正确）；图案 GPU 读回：“滚动复用 + 露出条带”与“同一新视口完整重画”逐像素一致，覆盖正负奇数像素偏移、分数 DPI、极限视口、Resize。
- 回归：`--draw3-whiteboard-pattern-test`、`--draw3-whiteboard-storage-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-cold-flip-benchmark`。
- 实机（最终集成）：Win7 Aero 与 Basic 实际选路；Win7 任务栏逐时点对照（冷启动、首次进入、后台、最小化、还原、关闭、再次进入）；Alt+Tab、Win 键、Win+D、任务栏切换与关闭、任务栏右键与 Shift＋右键窗口菜单、PPT 放映中进入与最小化、Explorer 重启，记录实际任务栏按钮；移动模式抓手光标与精确触控板拖动；外窗插入。

## 7. 风险
- 删除 Freeze 涉及约 150 处与启动权重表，必须一次删干净；以 grep、构建与启动自检为证据。
- 激活失败（前台锁）时白板在后台：按 D8 用户可从任务栏切回，不重试抢焦点（11-30 §6）。
- 解析抗锯齿与现 D2D 图案外观的细微差异：截图对比并在审阅时确认。
- 现状同样存在、实机核对的两点：PPT 放映窗若为置顶窗口（部分放映软件），非置顶的白板可能被盖住（现白板组同样是 NOTOPMOST）；放映在副屏时白板仍在主屏（白板几何固定主显示器，现状）。
- S4 与 S5 之间白板无控件：只以自检验证，不交实机。
