# 多屏 5 · P3 窗口层报告（2026-12-15）

## 新 API（`Inkeys.Window`）

- `struct SecondaryCanvasRequest { std::wstring identity; RECT bounds; }`
- `struct SecondaryCanvasPair { std::wstring identity; RECT bounds; HWND drawpad, presentation; std::uint64_t generation; }`
  - `generation` 取副屏 Drawpad 的窗口代次。
- `CommandReceipt Service::RequestSecondaryCanvasPairs(std::vector<SecondaryCanvasRequest> desired)`
  - 只入队、不等待。
  - 在 overlay owner 线程按 identity 新建、销毁或移屏。新请求会取代仍在排队的旧请求。
  - 只有全部成功才算 Committed，否则 Rejected。
- `std::vector<SecondaryCanvasPair> Service::SecondaryCanvasPairs() const`：线程安全的快照。
- `void Service::SetSecondaryCanvasesSuppressed(bool)`：原子记值并唤醒 owner。用于 PPT、白板与切换途中隐藏副屏（D10）。
- `void Service::SetSecondaryCanvasPresented(HWND drawpad, bool)`：首帧门。
  - 只对带重定向表面的副屏 Drawpad 生效，即既非 `WS_EX_LAYERED` 也无 `WS_EX_NOREDIRECTIONBITMAP` 的窗口。
  - 这类窗口要在 Draw3 首帧呈现后才允许显示，避免整屏露出未绘制底色。
  - 分层窗口与 DComp 窗口不受此门限制。
- `bool Service::SetSecondaryExtendedStyleFlags(HWND drawpad, DWORD set, DWORD clear)`
  - 在 owner 线程核对旁表后执行，写后核对，与主 Drawpad 的 `SetExtendedStyleFlags` 等价。
  - 传入的不是副屏 Drawpad 时返回 false。
- `WindowSpec::secondaryCanvasCreated`：按规格复制创建副屏窗口时，用它代替 `created`。

## 改动文件

- `Inkeys/Inkeys/Window/Window.cppm`：上述类型、API 与规格字段。
- `Inkeys/Inkeys/Window/Window.cpp`
  - 副屏旁表 `secondaryCanvases_` 与两条新命令（`ReconcileSecondaryCanvases`、`SecondaryCanvasStyle`）。
    - 两条命令都不建主画布恢复事务，不作废 UI 候选，也不推进工作区凭据。
  - `CreateWindowFor` 新增 `alternate` 记录参数。
  - 同步、层级、策略、销毁、HideAll 与 CancelPointerCapture 都覆盖副屏。
- `Inkeys/IdtMain.cpp`
  - Drawpad 规格设置 `secondaryCanvasCreated`，只关闭边缘手势。
  - Draw3 样式回调接受副屏 Drawpad：先对照快照，非副屏 HWND 照旧立即返回 false；主屏路径不变。
- `Inkeys/IdtState.cpp`
  - 计算期望集合，按工作区计算 suppressed。
  - `UpdateSecondaryCanvasPairs()` 由 `RequestCanvasHostFollow` 调用（显示回调与 PPT 轮询），并在 `StateMonitoring` 每轮调用。
  - `PublishSecondaryCanvasTargets()` 只在状态线程调用，集合或 hostGeneration 变化时调用 `SetSecondaryCanvasTargets`。
- `Inkeys/IdtMagnification.cpp`：定格排除列表加入全部副屏 HWND。
- `InkeysHeadlessTests/window_tests.cpp`：新增副屏用例，覆盖以下内容：
  - 创建与同身份去重；
  - owner 与 Z 序；
  - 跟随 Primary/Presentation/Hidden 与穿透；
  - suppressed；
  - 样式入口与首帧门；
  - 原位移屏，与主画布重叠时保持隐藏；
  - 空请求时全部销毁。

## Owner 与 Z 序

- 副屏两窗都以主 `DrawpadPresentation` 为 owner，与主 Drawpad 同为它的 owned 窗口。
- 用 `SWP_NOOWNERZORDER` 把副屏两窗显式排在主 Drawpad 正下方，得到：主 Drawpad > 副屏 Drawpad > 副屏辅助窗 > 主 DrawpadPresentation。
- 主栏、翻页窗，以及挂入画布链的设置窗都以主 Drawpad 为 owner，所以总在全部副屏画布之上，主栏拖到副屏时也一样。
- 以下时机会重新排一次：
  - 建窗后；
  - `RaiseEnvironmentRoot` 每次成功执行后（覆盖周期刷新、PPT 进出、工作区切换与恢复）。
- 置顶带随 owner 继承，不单独设置 `TOPMOST`。

## 显隐策略、D10 与白板

- 副屏跟随主画布对的实际状态，而不是复制每条命令。
  - overlay 消息循环每轮末尾比较一个输入键，变化时统一收敛。输入键包括：
    - 主两窗显隐与 `WS_EX_TRANSPARENT`；
    - 主 Drawpad 矩形；
    - suppressed、白板组隐藏、退出状态；
    - 非全屏偏好。
  - 也可由请求或 250 ms 重试触发收敛。
  - 收敛时先同步穿透，再收敛显隐；撤下或转为穿透时发送 `WM_CANCELMODE` 并释放捕获。
  - 每窗按自身所在屏应用 NonRude 与底行裁剪；失败时保持隐藏并重试。
- 产品侧 suppressed 的取值：
  - committed 不是 Desktop；
  - 或切换途中目的地不是 Desktop；
  - 或 `PptPresentationActive()`。
  
  在此期间副屏一律隐藏，Draw3 收到空集合，与 `Draw3.Product.h` 中的约定一致。
- 白板：组隐藏期间（`WhiteboardWindowMode()`）同样隐藏。
- 与主画布对矩形相交的副屏对一律不显示（移屏或切换途中的兜底）。
- 期望集合 = 全部在场屏去掉“宿主屏”（切换途中取目的工作区的宿主屏），同一矩形只保留一项。以下情况期望集合为空：开关关闭、回退快照、启动故障子进程。

## 编译

- 按文件编译通过，0 个错误；obj 时间戳已核对。
  - 主工程：`Window.cppm`、`Window.cpp`、`IdtState.cpp`、`IdtMagnification.cpp`、`IdtMain.cpp`。
  - InkeysHeadlessTests：`Window.cppm`、`Window.cpp`、`window_tests.cpp`。
- 警告均为既有问题：hashlib、`Draw3.DiagnosticOutput.h` C4702、`IdtMain.cpp:3911` C4244。
- 未做完整解决方案构建，未运行测试。

## 已知缺口与风险

1. 移除副屏对是先销毁 HWND、再由状态线程发布新集合（≤250 ms，或被工作区进度通知唤醒）。Draw3 可能短暂持有已销毁窗口的会话或 RTS，需要 P2 能容忍死 HWND，或补一个先退休再销毁的确认协议。
2. 首帧门只有在 Draw3 对重定向窗口（Win7 DWM、HWND flip）调用 `SetSecondaryCanvasPresented` 后才会放行；DComp 预置与 ULW（分层）路径不需要调用。尚未接线。
3. 副屏显隐直接镜像主画布结果，没有走主画布 Primary↔Presentation 两段交接（上屏确认）。切换瞬间副屏可能有一帧旧内容。
4. Hidden 判定来自主画布的“当前页有内容”。如果 Draw3 的内容事实只看主设备画布，选择态下副屏有墨迹而主屏没有时会被一起隐藏，需要 P2/P5 改成页级判断。
5. PPT 未接管（工作区仍为 Desktop）但正在放映时，也按 D10 隐藏副屏。
6. 定格排除列表只在定格建立时取值，之后新建的副屏窗口不会补入（子任务 9）。
7. Z 序与主栏跨屏遮挡未实机验证。headless 用例只验证了创建时与显隐切换后的次序。

## Codex 复审修正（2026-12-15）

1. P1 首帧回报接线
   - `IdtMain.cpp` 在样式回调旁注册 `Draw3::SetSecondaryCanvasPresentedCallback`，转发到 `SetSecondaryCanvasPresented`。
   - 退出时，在停止窗口服务之前传 `{}` 清空。
   - `SetSecondaryCanvasPresented` 可在外部线程调用：
     - 在快照锁与首帧锁下只接受当前快照中的副屏 Drawpad；
     - 未知 HWND 或已退休的 HWND 直接忽略；
     - 每次发布快照时剔除已不在旁表中的记录。
   - 缺口 2 因此关闭。
2. P1 事件句柄生命期
   - 新增 `wakeEventMutex_`（shared_mutex）与 `WakeOwner()`。
   - 下列外部线程的投递都在共享锁下进行：
     - `Submit` / `SubmitNoWait`；
     - 副屏同步请求；
     - 候选发布与取消；
     - 非全屏偏好；
     - 原生事件。
   - Start 建句柄、Stop 关句柄时持独占锁。
   - `IdtMain` 退出时，在 `main-window` 之前注销显示订阅；Reset 会等待在途回调退出。
3. P2 抑制状态被旧读覆盖
   - `UpdateSecondaryCanvasPairs` 在同一临界区内依次完成：读工作区、更新抑制、计算并发出期望集合。
4. P2 穿透未确认
   - `ApplyCanvasClickThrough` 失败时，该副屏窗口隐藏并在 250 ms 后重试。
   - 隐藏或转为穿透时释放本窗口持有的鼠标捕获。
