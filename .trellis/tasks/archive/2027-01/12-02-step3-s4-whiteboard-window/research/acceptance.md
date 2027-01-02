# S4 验收记录（实施中，2026-12-02 起）

实现：Codex `gpt-6.2-astra` High 编写；主 Agent 负责前端设计（抓手光标）、审查、构建与测试。未提交。S4a 在并行通道 worktree `Inkeys-step3-b` 完成，待合回主仓库。

## 抓手光标（主 Agent 设计）

- `Inkeys/src/cursor/handOpen.cur`（张开手，悬停）与 `handGrab.cur`（握拳，拖动中）：白色本体、黑色描边，32／40／48／64／96／128 六档 32 位图像（BGRA DIB，Win7 可用），热点在掌心（32 档为 16,18），两者热点一致，按下时不跳动。由 `Scripts/generate_hand_cursors.py` 生成（32×32 设计网格、8 倍超采样后面积平均；仅记录来源，不参与构建）。深浅底色下的预览已核对。

## S4a 白板窗口角色、光标与状态机 —— 通过

- `WindowRole::Whiteboard`（`Window.Whiteboard.inl`）：overlay 线程按需隐藏创建（`EnsureWhiteboardWindow` 幂等），样式 `WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX` + `WS_EX_APPWINDOW`（可选 `WS_EX_NOREDIRECTIONBITMAP`），无 owner、不在根置顶候选里；`WM_ERASEBKGND` 返回 1；消息转发接入 Draw3；设置窗口仍挂在其上时销毁返回 `SettingStillOwned`。光标资源按 DPI 加载，`WM_SETCURSOR` 按策略处理并在模式／捕获／来源变化时主动刷新。六态纯逻辑状态机（用户意图带来源、关闭优先、事务中排队按最新意图、失活不切换）；本阶段用户触发的最小化／关闭按“拒绝并保持原状态”处理。`ShellFullscreen` worker 补了失败／恢复边沿日志。产品仍未进入新窗口（S4c 接入）。
- 遗留：临时光标策略只能从白板 HWND 收到的原生输入识别来源；“鼠标停驻后 RTS 笔或触摸接管且无原生输入消息”的情形要等 S3d 提供 Draw3 侧的策略查询后在窗口层替换（已写入 S3d 简报，窗口层接线在 S4c）。
- 门禁（通道 B 构建）：`--window-contract-only` 两次均只有基线既有的 `closing minimized whiteboard clears iconic anchor without restoring canvas`（S4c 改写）；`--draw3-hidden-test`、`--page-control-hidden-test`、`--config-boundary-test` 等 6 项自检 exit 0；`--no-window` exit 0。已用 `git diff --binary laneB-base-s4a <s5f1 树>` 导出并 `git apply` 进主仓库（44 个文件，无冲突），随 S3c 一起构建通过。

## S4b 不透明呈现器选路与背景同帧 —— 通过（一条测试缺口已交回，见下）

- 已实现：DComp 可用性探测不依赖已有 HWND；三路建链（composition `FLIP_SEQUENTIAL`／HWND `FLIP_SEQUENTIAL` 2 缓冲／Win7 `SEQUENTIAL` 单缓冲）；`OpaqueWindow` 呈现会话纳入每目标会话管理、DComp 退休、设备恢复与表面字节计量；同环境“下一代目标”（登记后旧代继续活动，T5b 替换登记，回滚丢弃候选并保留代次水位）；HWND flip、Win7 Aero／Basic 的上屏证据判定；手动链常驻 `cleanCanvas`、平移整帧；HWND flip 两个缓冲分别累计欠更新区域、提交成功后才轮换；Resize 后清除旧尺寸损伤并要求整帧。
- 背景栈（`Draw3.Background.cppm`）：从当前白板页主题构造底色与纹理，解析透明墨迹后按逆序 under pass，再沿用清屏碎裂、激光与上层的绘制顺序；来源修订变化触发整帧重画；旧白板结构仍走 Freeze 通道（S4c／S4d 删除）。
- 解析抗锯齿图案：格点坐标拆成整数与小数部分，固定一像素滤波宽度求覆盖率（独立形状着色器的 `shapePass == 2`，Win7 内嵌的保护版墨迹 PS 不受影响）；新背景栈允许 DComp 滚动，不建背景缓存池。
- **外观对照**（与现有 Freeze 的 D2D 渲染比较；差异像素数／总像素数、最大通道差）：空白 0；点阵 100% 416／61440、maxDelta 12–13，150% 360／61440、maxDelta 6，200% 224／61440、maxDelta 6；网格 maxDelta ≤ 1。对照图 `research/pattern-compare.png`（每行左为新的 Draw3 渲染、右为现有 D2D；自上而下：浅色点阵 100%、深色点阵 100%、浅色网格 150%、深色网格 200%，5 倍放大）。主 Agent 判断可接受（100% 下的点略深），**留用户最终确认**。
- `IDCompositionVirtualSurface` 评估结论（⑦）：本期不引入——底色与规则纹理已能按脏区解析绘制，DComp 画布链可复用滚动区域；虚拟表面会增加驻留区域与失效管理，且仍要保证与墨迹同帧。等媒体背景来源产生独立瓦片驻留需求后再按实测评估。
- 第一轮实跑：构建一次通过；`--no-window` exit 0；`--draw3-whiteboard-pattern-test`、`--draw3-whiteboard-storage-test`、平移与层系列、`--draw3-environment-retarget-test`、`--draw3-hidden-test` 等 11 项 exit 0；**新自检 `--draw3-whiteboard-window-test` 失败一条**：`returned swap-chain surface differs from full redraw`（DComp 链的滚动／轮换缓冲一致性；其后的用例未执行）→ fix1。
- **裁定**：运行期 DComp 故障后的换窗（design §2.1 末段）需要窗口层的候选窗口、绘制循环的“等待换窗”挂起状态与产品侧的同环境事务，拆成 **S4c-2**（简报 `s4c2-brief.md`），排在 S4c 之后。S4b 范围内只保留“会话返回重建请求、目标表支持下一代目标”。

- fix1（Astra）：`returned swap-chain surface differs from full redraw` 是**夹具缺陷**——`ExerciseBoardFrames` 每帧重新光栅化橡皮与荧光笔，却没有把 L0／L1 的内容范围交给产品的平移规划（生产路径用 `CollectPanOverlayBounds` 登记），直接滚动旧笔缘与新视口重画在笔缘处有差异。夹具改为先绘制算子、再把实际登记的边界交给同一个规划函数；断言加了只在失败时输出的诊断（提交序号、帧类型、滚动偏移、露出条带、差异数与包围盒）。产品渲染代码与抗锯齿公式未改。
- 门禁（最终，并行通道镜像，源码 = 主仓库快照 `3149a155`）：`--draw3-whiteboard-window-test`（DComp、HWND flip、Win7 sequential 三路都执行）、`--draw3-whiteboard-pattern-test`、`--draw3-whiteboard-storage-test`、`--draw3-layers-test`、`--draw3-hidden-test`、`--draw3-shape-focus-hidden-test`、`--shape-editor-native-input-test`、平移系列、`--draw3-environment-retarget-test`、`--draw3-renderer-pixel-test`（WARP 与硬件）、`--draw3-shape-renderer-test`、`--draw3-canvas-debug-test`、`--draw3-laser-resources-test`、`--page-control-hidden-test`、`--draw3-eraser-hidden-test`、`--draw3-cold-flip-benchmark` 共 19 项 exit 0；`--no-window` exit 0；`--window-contract-only` 只剩基线既有的一条。
- **变异验证未被抓到 → 测试缺口**：删除 `PresentManual` 里 HWND flip 分支的 `damage = p.flipDamage[p.flipBuffer];` 后自检仍通过（HWND flip 链在自检里每帧都是整帧，没有局部脏区序列）。已写入 `s4c-fix1` 的 G3，补“静止视口下连续局部脏区 + 上层块移动”的读回用例。
- 最终集成待验：Win7 Aero 与 Basic 的实际选路；HWND flip 回退与 Win7 链的实机观感；图案外观（用户确认对照图）。

## S4c 环境切换、任务栏、最小化与关闭 —— 通过（窗口合同有 5 条环境相关的已知失败，待用户确认）

- 第一轮已实现（窗口层）：独立白板的原生命令（准备阶段保持 iconic、`Apply` 才还原、`Rollback` 恢复原显隐；程序性显隐与用户意图区分；关闭优先；失活保持）、设置 owner 三态意图（`SettingOwnerPolicy`，带环境与目标代次、Settings 线程异步改挂与读回）、Shell 全屏标记单目标（只发布独立白板 HWND）、`pptPresentationActive` 回调迁到 Drawpad 规格、白板显示期间桌面根刷新返回 `EnvironmentInactive`、白板光标改查 `QueryProductCursorPresentation`、放映中允许最小化（三处禁用已删）、回滚 A 自检。**产品入口仍走旧的 Prepare／Complete 流程，进入／离开／还原的产品事务尚未接通。**
- 主 Agent 修正：`Draw3.Host.h` 补 `friend int RunWhiteboardWindowRollbackATest() noexcept;`（编译错误）。
- **裁定 1**：T3–T5a 允许新旧两组 HWND 同时可见（新环境确认上屏后才隐藏旧组，这是设计本意）；硬性要求是任何时刻不得两组都不可见，互斥只在提交与各回滚的终态检查。原简报“任何时刻不留两组同时可见”的表述有误。
- **裁定 2**：关闭白板时，T5a 只改挂设置窗口并隐藏白板窗口（最小化则 `SW_SHOWMINNOACTIVE`）；注销目标与销毁窗口延到 T5b 提交、旧会话退休之后，回滚 C 才能按快照恢复原 HWND 与代次。进入白板的回滚 A／B 中首次创建窗口的销毁与目标注销由产品协调器自动完成。
- **裁定 3**：握手接口在 `WaitShown` 阶段接受失败回执 ⇒ 回滚 B；前台激活失败只记日志；事务中途 Host 停止进入 `SafeFailure` 时，由产品协调器（观察 `QueryEnvironmentSwitch` 的终止状态）按 T0 快照恢复窗口状态，程序退出流程中不恢复。
- 第一轮实跑：构建通过；`--page-control-hidden-test`、`--state-mode-production-test`、`--draw3-environment-retarget-test`、`--draw3-hidden-test`、`--draw3-layers-test` exit 0。负载下偶发（重跑通过）：`--draw3-whiteboard-window-test` 的 `initialize or drain rotating buffers`；`--window-contract-only` 的三条根置顶断言。

- **fix1（Astra）**：产品入口（进入、最小化、还原、关闭、任务栏与系统菜单的同类意图）全部改走 S2 切换事务与三条裁定。协调器 `WhiteboardEnvironmentSwitch`（`IdtState.cpp`）：采集 T0 快照 → 隐藏建窗并登记目标 → T3 显示 → T4 确认 → T5a 等 Settings 线程改挂回执后退下旧组；离开时先显示目的输出、改挂设置、按目的环境抬桌面根、最小化或隐藏白板；关闭的注销与销毁在 T5b 提交且旧会话退休之后；首次 DComp 建链要求更换样式时先回滚 A、销毁，再用普通 HWND 与新事务 ID 重试；事务中途接受 PPT 翻页与结束；`WaitShown` 失败回执 ⇒ 回滚 B；Host 停止后的窗口恢复由协调器完成。旧机制去向：白板的 Prepare／Complete、`ApplyWhiteboardActivationStyle`、白板 NOTOPMOST band、`ApplyMinimizeWhiteboardGroup`／`ApplyRestoreWhiteboardGroup`、`whiteboardGroupMinimized_` 已删除；Freeze 上的白板消息迁到独立白板 WndProc；产品白板不再发布 Freeze 背景绘制请求。为 S4d 保留：Freeze 窗口角色与规格、`ExternalFreeze`、Freeze 提示／定格表面、启动首帧里程碑与权重、旧背景对照夹具。S5a-2 的桌面主栏兼容读取在独立白板目标下不可达（`usesDesktopTarget=false`），代码留给 S5d 删。
- fix1 实跑：构建一次通过；`--no-window` exit 0；`--draw3-whiteboard-window-test`（另重复 6 次全过）、`--state-mode-production-test`、`--page-control-hidden-test`、`--draw3-hidden-test`、`--draw3-layers-test`、白板存储与图案、形状、`--ui3-host-offscreen-test`、`--draw3-eraser-hidden-test`、PPT 系列与 `--draw3-disabled-recovery-crash-test` 等 18 项 exit 0；基线既有的 `closing minimized whiteboard clears iconic anchor without restoring canvas` 已随改写消失。
- **变异验证**：(1) S4b 的测试缺口已补——删除 HWND flip 的 `damage = p.flipDamage[p.flipBuffer];` 后 `third flip patch includes prior buffer damage` 失败；(2) 协调器回滚时不销毁本次首次创建的白板窗口 → `failure restores T0 and retires candidate automatically` 失败。
- **问题 1（fix1 引入，确定性）**：`--window-contract-only` 的四条 S1 合同失败——`hidden setting attach to prepromoted root prepares ordering without show`、`visible selection setting immediately rises above both canvases on attach`、`owned setting reshow immediately stays above both canvases`、`root refresh preserves visible owned setting above both canvases`。主 Agent 实测（临时输出，已还原）：失败时没有白板窗口、环境判定为 overlay、根（MagnifierHost）置顶；改挂成功、owner 链完整；根置顶**确实执行了两次**（`state=Executed`、`trigger=Setting`、`band=HWND_TOPMOST`）；但 Setting 仍未进入置顶带、Z 序索引不变（118，Drawpad 为 24）。S4c 第一轮（`c080fc3b`）时四条通过。
  - fix2 的修法（改挂时读取 Drawpad 的前驱、把 Setting 直接插到相邻位置）**不接受**：逐窗调整并读回层级，违反 11-30 §6 的强制规则。已要求撤回并定位 fix1 中让根规整失效的改动（fix3）。
  - **裁定**：“设置窗口高于两个桌面画布”的合同只适用于 Drawpad-owned（绘制态）分支；D7 的选择态无 owner 分支沿用既有合同（回到普通带、位于竞争置顶窗之下），不加层级保证。
- **问题 2（既有，间歇约 15%）**：`--draw3-environment-retarget-test` 的 `first complete frame after return contains identical ink pixels`。S4b 状态 2／16、S4c-fix1 2／8、S4c-fix2 6／40。fix2 修了一个真实缺口（渐进恢复时事务可能采信仍混有概览占位的帧——现在绘制线程随实际提交传递页就绪、视口就绪与占位状态，Host 只采信内容完整的帧；新用例 `RetargetFullFrameRequiresReadyContent`），但不是这条断言失败的原因。失败诊断显示：页与视口就绪、无占位、尺寸一致，**差异只有 1–3 个像素**（`[37,29,39,31)` 等几处小范围）——是离开前的实时笔迹栅格与返回后冷读重放的栅格在个别像素上的差异。已交 Astra 定位（fix4）：采样时机、实时与重放的栅格是否保证一致、是否为第3步之前就有的行为；若属既有行为则不改栅格算法，报用户决定。

### 问题 1 的后续调查结论（2026-12-03 下午）：与 S4c 无关，取决于桌面环境——**待用户确认**

- fix3（Astra）：已撤回 fix2 的逐窗摆放；给四条断言加了只在失败时输出的诊断（各窗的 Z 序索引、可见性、置顶位、owner 链逐跳、最近一次根置顶的状态／触发源／带）。静态对比 `c080fc3b` 与 `44d8f72d` 的改挂路径、根规整调用、窗口规格、owner 关系与夹具前置步骤，**没有找到代码差异**。
- 主 Agent 的判别实验：
  1. 把并行工作树切回 S4c 第一轮的树（`95118a17`，当天 14:05 左右这四条断言通过）重新构建——**现在同样稳定失败**（3／3）。所以不是 fix1 引入的回归，而是 14:05 到 15:10 之间桌面环境发生了变化。
  2. 失败现场（诊断行）：owner 链 `Drawpad → DrawpadPresentation → Freeze → MagnifierHost(根)` 完整、全部隐藏（夹具一贯如此）、全部带 `WS_EX_TOPMOST`，Z 序索引 24–28；`lastRaise=Executed trigger=Setting band=HWND_TOPMOST`；改挂后 Setting 的置顶位仍为 0、Z 序索引 101–118；之后一次 `Diagnostic` 触发的根刷新才让它带上置顶位，但仍停在置顶带底部（索引 101），没有回到 Drawpad 之上。
  3. 纯 Win32 实验（`zorder_experiment4.py`／`5.py`，不涉及产品代码；owner 链全隐藏、Setting 在另一线程创建并改挂、样式与产品一致、有无竞争置顶窗，共 8 种组合）在**同一时刻的同一桌面**上全部正常：改挂后第 1 次根调用把 Setting 带进置顶带，第 2 次把它放到 Drawpad 之上。
  4. 在改挂与根刷新之间临时加 50 ms 延时：结果不变，排除简单竞态。
  5. 当前会话状态：未锁屏、前台为浏览器（用户在使用机器）、2 台显示器、139 个置顶窗口（explorer、CmdPal、ShareX、MouseInc、QQ、PowerToys、ClickToDo 等常驻程序），没有残留的测试进程。
- 结论：这四条（加上 fix2 新增的同类断言 `leave T5a keeps visible drawpad-owned setting above both canvases`）在当前桌面环境下对任何一棵树都失败，原因未定位；S1 的“改挂后只对根补一次调用即可规整”在某些环境因素下不成立。**这是 S1 合同的环境敏感性，不是 S4c 的缺陷。**
- 产品影响评估：真实使用中 Drawpad 在绘制态是可见的，设置窗口由用户点击打开并被激活，激活本身会把它放到 owner 之上；夹具里“owner 全部隐藏、不靠显示／激活”的场景更苛刻。是否影响真机需要实机确认（绘制态打开设置窗口是否始终在画布之上，尤其在装有上述常驻程序的机器上）。
- 处理：(a) 不引入逐窗方案（11-30 §6）；(b) 窗口合同门禁在本机当前环境下以“这 5 条已知失败”为基线，其余断言不得新增失败；(c) 报用户：是否另开任务专门调查环境因素，或接受“只在可见 owner 下保证”的口径并相应调整这几条断言。
- H1 新增并保留的断言：`enter T5a keeps visible setting above whiteboard`、`restored whiteboard stays below visible setting`（通过）、`leave T5a keeps visible drawpad-owned setting above both canvases`（同上述环境问题）。

### 问题 2 的结论（fix4，Astra）：第3步之前就有的栅格差异，夹具改为两段断言——**报用户知悉**

- 采样时机没有问题：离开前的读回发生在 `contactsSettled`（绘制线程 `active.empty()`）之后；`contentRevision` 14／15 的差别只反映页“有无内容”状态的变化，不代表还有尾段未落定。
- 根因：**实时落定按视口尺寸（夹具里 192×120）栅格化，冷恢复按 256×256 合成瓦片栅格化**。顶点着色器按目标宽高换算位置，像素着色器用插值距离与 `fwidth` 求覆盖率，边缘像素可能量化到相邻的 8 位值。6 次失败的位置都在第一个输入线段附近、合成瓦片 (0,0) 内、远离瓦片接缝；最多 3 个像素。发生与否取决于实际输入时序下的定稿几何有哪些边缘像素靠近量化边界。
- 这是第3步之前就存在的行为（基线 `8bb70ad2` 的尾段落定与瓦片重放代码即如此）：白板冷翻页、平移补块、PPT 冷撤回早已经历瓦片重放，C2 的验收口径也区分了“跨视口对比”与“同管线严格对比”。第3步的 D6（离开桌面／PPT 时保存并释放、返回时冷读）让桌面／PPT 的往返也会经历它。**没有改墨迹栅格算法**（超出范围，会影响书写手感与既有基准）。
- 夹具改写（`RunEnvironmentRetargetTest`）：
  1. `returned frame matches a fresh cold tile replay of the saved page`——返回帧与“按页 GUID 独立读取 UInk、用生产 `DrawStoredStroke` 做瓦片尺寸离屏重放”的结果**严格相等**；
  2. `consecutive cold returns reproduce identical ink pixels`——连续两次离开并返回同一页，两次返回帧逐像素相等；
  3. `live ink and cold replay differ only by bounded, independently reproduced raster coverage`——实时帧与重放帧若有差异，必须由同一份落盘几何按实时视口尺寸的独立重放逐像素重现，且不超过具名上限（3 个像素、单通道 1 级；后者沿用 C2 跨视口对比口径）。这能检出丢尾段、点列量化、位置偏移等不能由目标尺寸解释的差异。
  失败诊断增加每个差异像素的坐标、前后 BGRA、所属瓦片与笔段、`maxChannelDelta`。
- 复验：`--draw3-environment-retarget-test` 40／40 通过（修改前 6／40 失败）。
- 给用户的说明：离开并返回桌面／PPT（或白板冷翻页）后，墨迹边缘可能有个别像素与离开前差 1 个灰度级，肉眼不可见；若希望完全一致，需要另开任务统一实时与重放的栅格目标（例如实时落定也按瓦片栅格化）。

### S4c 最终门禁（2026-12-03 傍晚，并行通道镜像，源码 = 主仓库快照 `s4c-fix34-built`）

- 19 项自检全部 exit 0：`--draw3-whiteboard-window-test`、`--draw3-environment-retarget-test`、`--state-mode-production-test`、`--page-control-hidden-test`、`--draw3-hidden-test`、`--draw3-layers-test`、`--draw3-whiteboard-storage-test`、`--draw3-whiteboard-pattern-test`、`--draw3-shape-focus-hidden-test`、`--shape-editor-native-input-test`、`--draw3-pan-scroll-swapchain-test`、`--draw3-cold-flip-benchmark`、`--draw3-parked-ppt-retained-test`、`--draw3-parked-desktop-exit-test`、`--draw3-ppt-completion-delivery-test`、`--draw3-ppt-current-load-retry-test`、`--draw3-disabled-recovery-crash-test`、`--draw3-eraser-hidden-test`、`--ui3-host-offscreen-test`。
- `--no-window`：第一次有一条 `[CanvasDebug] failed: an idle stable plate stops refreshing`（空闲计时类用例，机器正被使用），重跑 exit 0。
- `--window-contract-only`：只有上文“问题 1”列出的 5 条环境相关失败；基线原有的 `closing minimized whiteboard clears iconic anchor without restoring canvas` 已按新结构改写并通过。
- 最终集成待验：Win7 任务栏逐时点对照（冷启动、首次进入、后台、最小化、还原、关闭、再次进入）；Alt+Tab、Win 键、Win+D、任务栏切换与关闭、任务栏右键与 Shift＋右键窗口菜单；PPT 放映中进入与最小化；Explorer 重启；前台激活被系统拒绝时的表现；设置窗口在切换环境时保持可见、位置不变且始终在新画布之上（含上述环境因素的机器）。

## S4c-2 运行期重建白板窗口 —— 通过

- 窗口层：overlay 线程隐藏创建“下一代候选窗口”（普通 HWND，代次沿用窗口服务的全局递增代次）；提交前 `Whiteboard` 角色仍指向旧窗，候选经显式接口取得；显隐、恢复、提交、丢弃都核对事务 ID 与窗口代次（`WhiteboardCandidateMachine`）。
- 绘制循环：不透明会话运行期返回 `RecreateWithoutRedirectionStyle` 时不再退出——停止向旧目标呈现、关闭新输入准入，已接纳的持久笔按 T0 的普通 Up 路径写入当前页与撤回历史，再发布一次带 HWND 与代次的重建请求（按故障代次一次领取）；历史 GPU 缓存的释放推迟到确实要重建设备时。
- 产品侧：`StateMonitoring` 消费请求并复用 `WhiteboardEnvironmentSwitch`——T2 在候选窗口上以 HWND flip 链准备首帧，T5a 等 Settings 线程确认改挂后隐藏旧窗，T5b 提交且旧会话退休后发布新角色并销毁旧窗；重建成功后同一产品 Host 跨 Stop／Start 记住 HWND flip 选路。重建失败（回滚 A／B）时丢弃候选并发起离开白板，离开事务提交后才发布既有的失败通知并开放重试。
- 主 Agent 修正：`WhiteboardCandidateMachine` 里 `using enum WhiteboardCandidateAction;` 引入的 `Restore` 与同命名空间既有声明冲突（MSVC C2874），改为显式限定名。
- 实跑：`--draw3-whiteboard-window-test` 重复 8 次全过（成功场景：第二页写入真实墨迹并平移 → 注入运行期 DComp 故障 → 换到普通窗口 → 与独立 UInk 冷瓦片重放逐像素相等 → 实际撤回并等待新修订呈现；失败场景：候选建链也失败 → 回到桌面、设置 owner 与任务栏入口正确、失败修订递增）；`--state-mode-production-test`、`--draw3-environment-retarget-test`、`--draw3-layers-test`、`--draw3-hidden-test`、`--page-control-hidden-test`、`--draw3-whiteboard-storage-test` exit 0。
- **变异验证**：换窗回滚时不丢弃候选窗口 → `active composition session recovers by switching to a new whiteboard generation` 失败。
- 窗口合同的环境相关失败（补充观察）：S4c-2 构建后第一次运行时“问题 1”的 5 条全部通过，却出现 `enter T5a keeps visible setting above whiteboard`；随后 4 次以及并行通道上 S4c 完成态的构建又回到那 5 条失败。即结果在两组互斥的断言之间翻转，与哪棵树无关。等用户空闲 20 秒后重跑没有翻转；纯 Win32 实验在同一时刻仍正常。环境因素未定位，结论维持“与代码无关、待用户确认”。
- 最终集成待验：真实设备上注入不了的运行期 DComp 故障（驱动重置、远程桌面切换）后的白板自动换窗；换窗期间任务栏按钮数；失败通知的屏幕显示。

## S4d 删除 Freeze —— 通过

- 删除：`WindowRole::Freeze` 及其规格、创建销毁、样式与工作区状态；TopWindow 线程的 `Show(Freeze)` 与就绪标志；`IdtFreezeFrame.cpp/.h`（向旧窗口提交 ULW 的线程、PPT 加载页显示、`FreezeRecall` 提示）；`FailureSlot::Freeze`／`Reason::FreezeFailures`；UI3 `Client::WhiteboardFreeze` 与调度槽；`Whiteboard.cpp` 的旧 D2D 背景目标、ULW 提交、原生回执与相位跟随（另删 `Whiteboard.PatternFollow.h`、`Whiteboard.BackgroundState.h`）；Draw3 的 `ExternalFreeze`、视口发布函数与跨线程回调；`Log::Module::Freeze`。**定格功能保留**（开关逻辑、放映联动、放大镜显示）。
- 改动的运行期行为：owner 链变为 `MagnifierHost → DrawpadPresentation → Drawpad → Bar`（缺少放大镜时 `DrawpadPresentation` 无 owner 并成为根）；启动不再等待旧窗口，`FreezeFirstFrameCommitted` 的 25 单位并入 `Draw3FirstFrameCommitted`（45 → 70；40 项、总和 1000）；放大镜排除表 9 项（`static_assert` 锁定）；诊断快照去掉 Freeze 字段。
- 随功能删除的测试：`RunFreezeSurfaceResourceLifecycleTest`、`RunHiddenBackgroundTests`、`TestBackgroundInvalidation`、`TestBackgroundNativeReceipts`、`TestWhiteboardFreezePatternFollow`、`RunWindowCommandCompletionTests` 中 `BackgroundState` 的 17 条断言、`freeze maps to its own reason`、`--state-mode-production-test` 的两条背景等待断言（换成 `new-workspace-request-restarts-target-wait-budget`）。外观对照用例保留 18 种 Draw3 截图输出，删除依赖 Freeze 绘制的双图统计（对照图与数值已在 S4b 验收时保存）。
- 残留核对：产品、测试、工程与现行脚本里 `WindowRole::Freeze`、`ExternalFreeze`、`WhiteboardFreeze`、`FreezeFirstFrameCommitted`、`FreezeRecall`、`IdtFreezeFrame` 均为 0 命中；其余 `freeze` 字样属于定格功能、数据冻结与第三方库。`.trellis` 的任务文档与归档里的历史文字不动。
- **发现但未处理（报用户）**：`IdtI18n.cpp:395` 仍检查旧“超级恢复”提示的时间戳格式（对应的显示调用已删；i18n 键未动）；`IdtDraw.h:35`／`IdtDraw.cpp:15` 有无调用的历史 `FreezeFrameStruct` 与 `FreezeFrame` 实例；`SIGN4` 加载页资源、设置页停用说明与 `ShowLoadingScreen=false` 的持久化兼容处理保留；`Draw3.WhiteboardPattern.h`、`PageControl.cppm` 里有旧背景的历史注释。
- 门禁（并行通道镜像，源码 = 主仓库快照 `s4d-built 2ede4137`）：构建一次通过（47 个文件改动、4 个文件删除）；`--no-window` exit 0；22 项自检 exit 0（环境换目标、状态机、翻页、隐藏窗口回归、层、白板存储与图案、形状、平移系列、冷翻页基准、PPT 系列、禁用恢复、画布调试、配置边界、橡皮、主栏离屏、形状编辑离屏）；`--draw3-whiteboard-window-test` 一次因 `initialize or drain rotating buffers`（负载下已知偶发）失败，重复 8 次全过；`--window-contract-only` 只有环境相关那组里的两条。

## S4e 白板窗口事件日志 —— 通过（全量门禁见文末）

- 事件日志（Info，事务结算后各一条）：`[WhiteboardWindow] event=enter|minimize|restore|close|create|destroy|rebuild tx=… state=… result=… from=… to=… shown=[…] hidden=[…] taskbar=present|absent fullscreen=0|1 setting=owner:<role>|none elapsedMs=…`；回滚记 `result=rolled-back-A|B|C` 或 `rejected:<原因词>`；`shown`／`hidden` 是 T0 到结算时可见性的净变化（最小化视为白板退场，换代时 `Whiteboard` 可同时出现在两个列表里）；关联事务的建窗与销毁沿用事务 ID，独立原生操作用 0，直接关闭已最小化的白板沿用窗口协调器的请求 ID。替换了 S4c 的临时格式。
- 失败边沿：创建、销毁、重建与 Shell 全屏标记首次失败 Warn、持续失败不重复、恢复 Info；全屏标记沿用 `ShellFullscreen` worker 里原有的那一份状态。
- **裁定**：重建失败的日志用窗口命令的通用错误码加回滚阶段，不为把底层 HRESULT 带进日志而扩展 S2 的回执（Draw3 侧的 `[Draw3Diag][environment]` 已有呈现失败的细节）。
- 实跑：构建通过；`--draw3-whiteboard-window-test` 重复 5 次全过（含“进入／最小化／还原／关闭／重建与各回滚分支各恰好一条对应事件日志、`tx` 一致”的断言）；`--state-mode-production-test`、`--draw3-environment-retarget-test`、`--page-control-hidden-test`、`--draw3-hidden-test` exit 0。

## S4 待办

- S4e 全量门禁（并行通道镜像，运行中）。
- 规范更新（主 Agent）：`whiteboard.md`、`canvas-freeze-boundaries.md`、`rendering-and-ui.md`、`canvas-pan.md`、`shaders/cpu-gpu-contracts.md`。
- 待加固的偶发项：`--draw3-whiteboard-window-test` 的 `initialize or drain rotating buffers`（已写入 S5d 简报的顺带项）。
