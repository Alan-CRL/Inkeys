# 总体设计：UI3 激活反馈驱动的按钮笔震动

调查证据与行号见 `research/investigation.md`；实施前复核行号。

## 1. 分层与职责

```
宿主（拥有笔凭据）            UI3（不认识 Draw3）                 Draw3（播放）
Bar worker / PageControl  →  ActivationFeedbackScope 绑定本线程  →  ClickMailbox → 绘制线程 PlayDiscrete
worker / 白板绘制线程         按钮原语激活 → NotifyActivation()
```

- **UI3 只知道“按钮此刻被激活了”**，不知道笔、凭据或 Draw3。宿主在分派某次接触的输入期间，用线程局部作用域绑定一个反馈接收者；原语或控件在激活瞬间调用 `NotifyActivation()`，接收者自己核对当前接触的笔凭据并发布 Click。未绑定时为空操作。
- **禁用判定不在震动层**：UI3 命中已排除 `enabled=false` 按钮（`UI3.Button.cpp:791`；翻页场景 `Bar.Scene.cpp:754-759` 已并入可交互状态），禁用按钮不会产生激活。业务结果（`RejectButtonAction`、`CanExecuteInputAction` 等）不影响震动（D2）。
- **凭据与播放合同仍归 Draw3**：`ClickSource`、`ClickMailbox`、同接触去重、有效期、代际、取消。

## 2. UI3 接口（子任务 A）

`UI3.Interaction.cppm`（模块已承载 `ButtonPointerState` / `PointerGestureRecognizer`）新增：

```cpp
// 宿主实现：在本线程当前接触上发布一次激活反馈；必须 noexcept、只做内存与入队。
struct ActivationFeedbackSink { void* context = nullptr; void (*activated)(void* context) noexcept = nullptr; };
class ActivationFeedbackScope { // 线程局部、可嵌套、析构恢复外层
public: explicit ActivationFeedbackScope(ActivationFeedbackSink sink) noexcept; ~ActivationFeedbackScope(); };
void NotifyActivation() noexcept; // 未绑定 → 空操作
```

- 原语自动调用：`ButtonPointerState::Update` 在 Up 产生 `activate != 0` 时；`PointerGestureRecognizer` 发出主键 `Click` / `DoubleClick` 时（`Secondary*`、`LongPressStarted` 不调用；`LongPressCompleted` 不自动调用，长按成功是否为“动作执行”由控件判定后显式调用）。
- 自行判定点击的控件显式调用 `NotifyActivation()`：主按钮认定点击、滑块 / 预览 / FineDial / 调色板认定为轻点、两处长按固定成功、色块按下改色、PPT 方向键按下翻页。
- 同一接触多次调用（嵌套原语、按下已震后的 Up 激活）由 Draw3 `submitted` 去重吸收，UI3 不做去重。

## 3. Draw3 合同（子任务 A）

`Draw3.HapticRequest.h`：

- `ClickSource` 新增 `std::atomic<std::uint64_t> activatedAt`；`Current()` 改为以激活时刻判定：`run`/`context` 匹配、`pointerId`、`activatedAt != 0`、`now - activatedAt <= ClickLifetimeMs`、`now - downAt <= ContactLifetimeMs`、`valid`。不再要求 `upAt`，因此接触仍按下时（按下激活、长按成功）可发布，且随后抬起不会让已播放的源失效（避免 `DrawingController.cpp:33815` 提前断开）。
- `upAt` 保留，仅供 `ContactTokens` 的 Up 精确匹配与诊断。`ClickInactiveReason` 的 `not_released` 改为 `not_activated`。
- 新增发布辅助（Bar.Haptics 侧）：`Activate(const Click&, now)` 以 CAS 写入首个 `activatedAt` 后调用现有发布链；`AcceptedClick`（要求 `WM_LBUTTONUP`）删除（子任务 B 完成迁移后）。
- 保留：取消原子失效、Host 启停 / 按钮开关代际、8 槽、消费门（画布活动接触 / Pan / 隔离时丢弃）。

## 4. 各宿主的接收者

| 宿主 | 线程 | 绑定位置 | 凭据来源 | 子任务 |
| --- | --- | --- | --- | --- |
| 桌面主栏、属性面板 | Bar 交互 worker | `ResumeMainInteraction` 的 `continuation.resume()`（`Bar.Interaction.cpp:1943`）外包作用域 | 现有 `barPointerHapticSession` 与 `currentHapticMessage`（同接触才发） | B |
| 白板主栏 | 同一 worker（routed owner） | 同上，按 owner 绑定 | routed 消费（`:1625`）从 `BarPointerInput.haptic` 写入同一对字段 | D |
| PPT 翻页 | 共享 worker 的 surface 回调 | `PageControlInputEvent`（`PageControl.cpp:2973`）外包作用域 | `SurfaceInputEvent` 新增不透明凭据字段 | C |
| 白板翻页 | Draw3 绘制线程 | `WhiteboardControlsHost::Deliver/Cancel` 调 `pages.Pointer*` 外包作用域 | 路由 Down 时生成、存于 `Press` | D |

接收者统一规则：只对 `source` 有效、`valid`、与当前消息属同一接触（Bar 现有 `down == message` 比较）的笔凭据调用 `Activate`；鼠标 / 手指 / 程序化消息无凭据 → 不发。

## 5. 凭据生成

- **桌面主栏**：不变（`ObserveBarHapticPointer` + `BindDown/Touch`）。
- **PPT 翻页（C）**：把 `ObserveBarHapticPointer` 抽成以 `(std::mutex&, ContactTokens&)` 为参数的共用函数，Bar 与 PageControl 共用；`PointerClient` 各持一份 `ContactTokens` 与锁；WndProc 在 `HandlePointer`（`:3606`）之前被动调用，不改任何返回路径；`DeliverTouch` 仿照 `DeliverBarTouch`（`Bar.Interaction.cpp:3745-3773`）`BindDown/Hold/Touch`，取消路径失效凭据。`SurfaceInputEvent`（UI3）新增 `std::shared_ptr<void> feedback`，保持 UI3 不依赖 Draw3，PageControl 侧还原为 `Click`。
- **白板窗口（D）**：`WindowController` 新增独立的按钮笔范围表（不复用会被 `ResetHapticPointer` 清空的画布范围），在同一 WndProc 观察点对 `PT_PEN`、cursorId 已知、未取消的 Enter/Down/Update 记录 `{pointerId, cursorId, sourceDevice}`，Leave/Cancel/CaptureChanged 删除；绘制线程 `RouteDown` 对 `source == Pen`、`ContactRecord.cursorId != 0` 且识别可信（RTS `PointerCursor`、非 Unknown/Conflict）的接触，按 cursorId 查找**唯一**在范围内的笔得到 pointerId（Pointer 后端另要求 pointerId == contactId），生成 `ClickSource{ButtonContext(run), pointerId, downAt}`，经 `RoutedContactEvent` 新字段交控件层；Up 写 `upAt`，Cancel 置失效。多笔歧义、鼠标兼容后端、非笔 → 无凭据。规范按钮条款相应修订为“精确 Pointer Down/Up 关联，或 tablet cursorId 唯一对照当前笔范围”。

## 6. 规范修订（A 起草，各子任务补充）

- `pen-haptics.md`：按钮章节改为“UI3 激活即震、禁用只看按钮状态、业务结果不影响”；删除“业务接受点 / 动作被拒不发 / Consumed 不代表点击”等条款；补 `activatedAt` 有效期、白板 cursorId 对照、PPT 翻页接入、长按重复只首次。
- `ui-pointer-session.md:164`：删除“不新增分页触觉”。

## 7. 风险与回退

- **M6 / 屏幕笔回归（最高风险）**：PageControl 只新增被动观察与凭据绑定，不改 `HandlePointer`、兼容鼠标过滤、capture、返回值；回归靠既有 `ui_pointer_tests` 来源矩阵与用户实机。
- **震动与动作脱节**：按 D2 预期行为，不是缺陷。
- **凭据驻留**：`acceptedNative` 复制会延长凭据引用、推迟 token 槽复用（8 槽），只影响可选反馈。
- 回退：各子任务独立提交；回退 B/C/D 任一不影响其他宿主，A 的 `activatedAt` 语义兼容抬起激活。
