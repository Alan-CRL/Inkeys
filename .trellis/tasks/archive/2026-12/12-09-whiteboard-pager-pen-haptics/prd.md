# 按钮笔震动：动作执行即震（白板主栏、PPT/白板翻页及全部 UI3 按钮）

## Goal

用支持震动的笔操作任何可交互的 UI3 按钮时，在按钮动作开始执行的瞬间得到一次轻微震动。补上白板主栏（第3步回归）、白板翻页与 PPT 放映翻页的缺口，并把能力封装进 UI3 供各控件复用；同时不回归 11-02 修好的数位板笔 / 屏幕笔点击问题。

## 背景

- 桌面主栏现状：`barWindowMsgCallback` 被动旁观笔 Pointer 生成凭据（`Bar.Interaction.cpp:3858` → `ObserveBarHapticPointer` `:740`），凭据随共享 FIFO 按值传递，worker 在约 40 个业务接受点调用 `AcceptBarButtonFeedback`（`:988`）→ `Draw3::PublishProductHapticClick` → Host `ClickMailbox` → 绘制线程 `PlayDiscrete`（`DrawingController.cpp:33878-33899`）。合同见 `.trellis/spec/native-desktop/pen-haptics.md`。
- 白板主栏（第3步回归）：由 Draw3 白板窗口内 `WhiteboardControlsHost` 宿主，输入走 `RoutedContactEvent` → `BarPointerInput`（`Bar.RoutedInput.h:19`，无凭据字段）→ `RoutedInputMailbox`；worker 消费（`Bar.Interaction.cpp:1625`）不设凭据，`AcceptBarButtonFeedback` 恒为 `no_pen_session`。第3步文档未提触觉，属遗漏。
- 翻页无震动的来历：10-20 按钮震动扩展只列“主栏及所有属性面板”；11-02 平板输入修复任务按最小改动把“分页新增震动”列为范围外（`11-02-shape-style-tablet-bar/prd.md` R2f/R3d），并非产品否决。用户记得当时还因融合路径支持触摸长按、翻页需自行处理凭据而搁置。

## 用户决策

- D1（12-10）**动作开始执行的瞬间震**：
  - PPT 方向键按下即翻页 → 按下时震；其他抬起执行的按钮 → 抬起认定为点击时震。
  - 主按钮：抬起时判定移动距离不够、认定为点击时震；拖动不震。
  - 粗细滑块 / 预览 / FineDial、调色板等连续控件：认定为点击时震，发生移动则不震。
  - 两处“长按固定”（粗细滑块长按锁定、图形类别长按固定工具）：长按成功的瞬间震。
  - 色块按下即改色 → 按下时震，拖到其他色块不再震。
- D2（12-10）**禁用只看按钮自身状态**：UI3 灰色、不可交互的按钮不震；只要按钮有点击交互（如“清空”），动作执行时就震，不因业务能否执行而取消。旧合同“业务接受点 / `RejectButtonAction` / 动作被拒不发”废止。
- D3（12-10）**能力封装到 UI3**，主栏、面板、PPT 翻页、白板控件复用。
- D4（12-10）**PPT 长按连续翻页只在首次翻页时震**，后续自动翻页不震（长按重复对鼠标/触摸/笔均生效，由“启用翻页按钮长按翻页”控制）。

## Requirements

- R1 UI3 激活反馈：UI3 提供与 Draw3 无耦合的激活反馈接口；`ButtonPointerState` 的 `activate` 与 `PointerGestureRecognizer` 的主键 `Click`/`DoubleClick` 在产生的瞬间调用它；自行判定点击或长按成功的控件显式调用同一接口。未绑定宿主（鼠标 / 手指 / 键盘 / 程序化 / 测试）时为空操作。→ 子任务 A
- R2 触觉合同：`ClickSource` 有效期从“抬起时刻”改为“激活时刻”，允许接触仍按下时（按下激活、长按成功）发出；同接触至多一次（`submitted` 去重）；有效期、代际、取消、Host 启停、按钮开关语义保留；不得用全局最近笔、RTS contactId 或 `TOUCHINPUT.dwID` 猜设备。修订 `pen-haptics.md`、`ui-pointer-session.md:164`。→ 子任务 A
- R3 桌面主栏与面板：按 D1/D2 迁移全部按钮；删除 `AcceptBarButtonFeedback` 业务接受点、`AcceptedClickScope` / `IsButtonActionAccepted` / `RejectButtonAction`（仅服务于震动，`Bar.Button.cpp` 14 处、`Bar.Interaction.cpp` 7 处）。→ 子任务 B
- R4 PPT 翻页：四个 PPT 翻页窗口生成笔凭据并随输入传给 worker；方向键按下即震（D4 只首次），其余按钮点击即震。→ 子任务 C
- R5 白板窗口：白板主栏与白板翻页按 D1/D2 震动；凭据在绘制线程以 tablet cursorId 精确对照当前笔范围生成。→ 子任务 D
- R6 不回归：主栏、PPT 翻页、白板控件的笔 / 触摸 / 鼠标点击、长按、拖动行为不变；11-02 修复的 Pointer-only 数位板（M6 类）与 Pointer+WM_TOUCH 屏幕笔无漏点、无重复触发；观察 Pointer 只能被动进行，不改消息返回、capture、光标与默认处理。

## Acceptance Criteria

- [ ] AC1（R1/R2）真实笔点击任一可交互 UI3 按钮，在动作执行瞬间发布一次 Click；禁用按钮、拖出取消、拖动、鼠标、手指、键盘、程序化调用零次；同一接触至多一次。
- [ ] AC2（D2）业务被拒的按钮（如无内容可清空时的“清空”）只要按钮可交互，仍震动一次。
- [ ] AC3（D1）主按钮点击震、拖栏不震；粗细滑块 / 预览 / FineDial / 调色板轻点震、拖动不震；两处长按固定在成功瞬间震；色块按下震、跨块拖选不再震。
- [ ] AC4（R4/D4）PPT 方向键笔按下即震一次，长按连续翻页后续不震；页码 / 预览等按钮点击震；禁用按钮不震。
- [ ] AC5（R5）白板主栏与白板翻页笔点击震（Pointer 与 RTS 两种后端），鼠标兼容后端与非笔输入不震。
- [ ] AC6（R6）既有输入回归测试通过；用户实机：Pointer-only 数位板与屏幕笔点击主栏、PPT 翻页、白板控件均正常、无重复触发。
- [ ] AC7 完整 `InkeysRepo.sln Debug|ARM64` 构建、`InkeysHeadlessTests.exe --no-window` 通过；`git diff --check`、BOM/CRLF 检查通过；实体震感由用户实机验收，不以编译结果代替。

## Out of Scope

- PPT 长按翻页无法打断 PPT 动画的问题（后续单独修复）。
- 震动强度、波形、设置开关语义；画布书写的连续震动。
- 改变任何按钮的业务逻辑、点击判定门限、长按时长。

## 任务地图

| 子任务 | 内容 | 依赖 |
| --- | --- | --- |
| `12-10-haptic-a-ui3-activation-core` | R1、R2：UI3 接口、原语接入、Draw3 合同、规范 | 无 |
| `12-10-haptic-b-bar-migration` | R3：桌面主栏与面板迁移、删除旧接受机制 | A |
| `12-10-haptic-c-ppt-pager` | R4：PPT 翻页凭据与激活 | A |
| `12-10-haptic-d-whiteboard-window` | R5：白板绘制线程凭据、白板主栏与翻页 | A、B（复用 B 在 worker 上的宿主绑定） |

父任务负责跨子任务验收（AC6、AC7 与实机清单）和最终集成审查。技术设计见 `design.md`，调查证据见 `research/investigation.md`。
