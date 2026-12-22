# 键盘快捷键、往返与清空事务

## 1. Scope / Trigger

修改 KeyboardShortcuts 输入服务、Bar 快捷键 owner、快捷键条件画布命令、独立开关或设置说明时应用本合同。旧 IdtDrawpad.cpp 仍为未编译历史路径，不恢复 PPT 键盘翻页接管；鼠标/PPT 滚轮、私有 Raw 拖动与 WM_TOUCH 沿各自既有合同。

## 2. Signatures

- `Input/KeyboardShortcuts.h`：`Start/Stop/SetEnabled/GetStatus/PublishRoute/TryPop/GetGestureState`。
- `KeyboardShortcuts.Transport.h`：生产 Matcher、RoutePublisher、Bridge、固定 SPSC；输入回调只调用这条纯传输路径。
- `Bar.KeyboardShortcuts.cppm` 由交互线程处理意图，Poll(false) 仅收包，Poll(true) 在顶层分发。
- `ChangeStateModeForShortcutIfRevision`、`ToggleFreezeForShortcutIfRevision`：普通用户快捷键状态事务；不调用带真实 PPT 退出标识的 SelectionIfRevision。
- `Draw3.Shortcut.h`：Scope/Context、固定64个具名回执槽、租约、只读 Fence；Product/Host 条件 API 将身份传到实际 Controller。
- `Input/ShortcutBindings.h` 定义 Trigger、Binding、Config。Defaults(mask) 将 Input.Shortcuts 的六个旧 NoUpload 开关按 ToggleAnnotation、Undo、RedoY、RedoShiftZ、Clear、Freeze 分别迁移，Clear 对应 ClearOrSelect。新配置保留明确的空列表。
- ReadConfig / SaveConfig 负责本机持久化。Configure 发布生效版本。录入只改草稿，取消保持原配置。停用或注销的插件保留绑定和原启停偏好，释放键位，恢复时优先保留后来的有效绑定。

## 3. Contracts

### 输入与归属

- 输入服务线程负责注册与注销全局组合并泵消息。系统注册与 Hook 各自报告成功或失败，注册失败不得默默改为拦截该组合。
- 全局键盘注册与普通键盘匹配必须只有一个业务来源。关闭或更改后拒绝旧消息，注销失败不能假称系统已归还组合。
- 回调固定键位状态、一次全原子快照读取及有界提交；禁止业务锁、分配、UI/State/Host/HiMsg、配置/磁盘、格式化日志和任意业务 callback。SPSC256槽有效255；Bar mailbox有界128，有限batch消费。
- 首次 Down 固定整次按压 Forward/Owned。不能先放行后在 repeat 中途接管；Owned repeat/Up 不因松Ctrl、模式/配置/前台变化泄漏。注入事件不建立物理动作或清除物理票据；注入修饰键另作阻止精确匹配的状态。
- 精确区分左右修饰、额外修饰和 Shift+Z；Undo/Redo 可跟随系统 repeat，Delete/Q/X 每次物理按压仅一次。队列满时已确认属于批注的组合保持消费但不执行，避免撤回/删除下层文档。普通 owner 汇总饱和计数，限频日志，不在回调记录。
- 路由心跳250ms；过期/不稳时不提交新业务。只在同前台且已有可信批注归属时延续已知按压所有权；无可信身份不能用旧路由执行业务。

- 当前场景内已启用且精确匹配的终键先确定归属，再检查功能是否可用。功能暂不可用时仍消费 Down、repeat、Up。首次被阻止的撤销不因长按时画布恢复而补做。未绑定的 PageUp/PageDown、方向键等整次放行。已注销组件按原规则释放键位。
- 低级钩子只匹配、有界入队和合并通知。服务事件由模块持有，WakeService 只读原子句柄并 SetEvent。服务循环在回调返回后通知 UI3。共享交互线程每轮发布路由，空闲最多等待 100 ms。等待画布结果不产生指针取消。桌面和白板主栏的控件协程都须回到顶层等待，手势结束后再分发。画布历史准入仅用于撤销、重做、清空，其他行动由执行线程按自身条件复核。
- 同侧真实 Up 可清除残留的模拟修饰位。模拟 Up 不释放物理记录。按住绑定依据真实修饰键变化收尾。
- 锁屏或前台权限更高时，钩子可能收不到修饰键 Up。有修饰键按下期间，服务线程每 500 ms 在回调外采样一次，沿用启动校准的桌面、前台和完整性检查。连续两次可信采样均为抬起才清理，启动时已按住的修饰键同样适用。录入期间被拦截的修饰键不参与，因为系统状态不会随之更新。
- 画布请求在授权之后才允许改动画面，授权也早于图形预览合并，每个分支恰好回执一次。多步构造的撤销和重做也算 Applied。`ShortcutCompletionGuard` 必须位于首个提前返回之前，异步加载须转移请求号。
- 撤销、重做只以页面身份为准，切换工具不撤回它们。它们等待画布时，工具、图形、导航和组件可以先行。清空、空页选择和往返保持串行。选择、穿透和切换橡皮须等此前的撤销完成。外部离开批注时，尚未执行的撤销和重做一并作废。画布授权还会核对 `annotationEpoch`，不依赖主栏先完成作废。此代次不属于页面身份，不能并入 `Scope`，否则往返的后续操作会失效。定格不受等待中的撤销阻挡。撤销超时不带走独立的清空。
- 快捷键自身引起的模式修订记入连续区间，区间内按下的键继续有效。增量超出应有次数或最终工具不符时，按外部变化作废。组件操作不计入区间。清空事务保存执行时的修订，不沿用按键时的旧值。
- 画布请求和后继往返等待上限分别为 2 秒。超时停止依赖操作，不自动重试。已授权且仍在执行的请求由完成路径收回退休槽及复合租约，不补切选择。诊断可用 INKEYS_SHORTCUT_TRACE 启用，按秒输出计数和准入原因，不记录按键内容。

### 启动基线

- LL 事件没有可靠的首次Down/repeat位，不能把所有首次按压永久当未知而让初次 Ctrl+Z 落到外部应用，也不能无条件用 GetAsyncKeyState 的零值假造 Up。
- 安装 Hook 后仅在回调之外校准：证明活动输入桌面与线程桌面同名、成功取得桌面 HookControl 访问、前台 HWND/PID 在采样前后保持一致且前台完整性级别不高于本进程，再采样所需修饰/终键。只初始化尚未观察到任何边沿的条目，已按住的键保持 Forward/未知直到真实 Up。
- 校准失败保留保守状态，至多每500ms在普通服务循环重试，设置报告 synchronizationPending；不能显示成普通快捷键已就绪。自然 Up 可逐项建立可信状态。此 API 不用于运行期按键匹配，不能宣称初始化管理员前台、安全桌面或所有布局都已验证。

### 行为与优先级

| 组合 | 合同 |
| --- | --- |
| Ctrl+Alt+X | 合成式批注→Selection保留墨迹；分离式先清空当前页再Selection；Selection/已有ClickThrough→最近批注工具，无有效记忆用Pen |
| Ctrl+Z | 当前页Undo，无SuperRecovery |
| Ctrl+Y / Ctrl+Shift+Z | 同一Redo，两个独立开关 |
| Ctrl+Delete | ClearOrSelect。执行前为空才进入选择，有内容时只清空并保留当前工具 |
| 自定义 Clear | 普通清空，空白页也保留工具 |
| Ctrl+P / Ctrl+E | 批注时直选画笔或橡皮。ToggleEraser 是独立行动，往返还原具体笔型或图形 |
| Ctrl+Q | 批注且Freeze可用时切换；PPT/白板不可用不执行 |

- Alt 导航仅限真实批注环境。按最深可见层的前九个可见按钮编号，灰项占号，隐藏项跳过。松 Alt 仅隐藏角标。0 逐层返回，桌面根层可收起，白板根层保持展开。
- 仅批注绑定按真实 Pen/Shape/Eraser 状态归属，选择或穿透放行。全局字母和数字须含 Ctrl、Alt、Win 之一。导航开启时保留 Alt+0–9。
- 白板稳定打开（阶段Active且请求一致、未最小化）按普通批注处理：Z/Y/Shift+Z/Delete作用于当前白板页；X 与空页进入选择的效果与主栏选择按钮一致，分离式在白板内不清空直接Selection；Q因Freeze不可用仅消费。owner以`WhiteboardSwitching()`（Entering/Exiting或请求与稳定阶段不一致）及白板最小化计入modal，`ChangeStateModeForShortcutIfRevision`仅在`WhiteboardSwitching()`时拒绝；不得再以覆盖整个白板会话的`WhiteboardTransactionActive()`暂停快捷键。设置窗口在前台时快捷键仍生效，只有正在输入文字、录入按键或打开弹窗时才让出（用户 2026-12-22 裁定），由设置每帧经 `SetSettingsKeyInput` 发布窗口身份，隐藏重置和停止时清零。钩子和落笔读取直接与当前前台比较，不等主栏发布路由。全局 Ctrl+Alt+X 在设置输入时仍可用。模态输入优先。
- 录入和设置的文字输入优先，模态与退出期间暂停业务。AltGr 可能与 Ctrl+Alt 重叠，不模拟重放。
- 返回保留工具子型、Laser、宽色；退出只按捕获Freeze版本收尾，返回不恢复定格。全局X连续按压按owner合法顺序串行，不把同一旧快照重复解释为清空；前一失败退休其依赖切换。

### 条件命令和空页选择

- 稳定页作用域包含Host生命周期、页epoch、工作区/PPT完整身份以及Bridge页面意图epoch；内容修订单独记录。Clear→Undo→Redo同页FIFO不应因Clear自身修订而失效，A→B→A仍拒绝旧事件。
- 条件与入队共锁验证，Controller实际消费再次核验；快捷键不能借普通 captured-scene 重放切回旧页。Accepted仅为入队，不证明Clear成功。
- 回执预约固定slot后接纳，requestId关联 Applied/NoContent/Stale/Blocked/Failed。只有有效画布实际空页可回NoContent；退休/停止不回调已销毁owner。磁盘durable完成不作为选择切换前提。
- 分离式往返保留租约、清空回执与条件 Selection。ClearOrSelect 仅在 Clear 返回 NoContent 后取得对应内容修订的租约，Controller 只读 Fence 确认空态，再切换到选择。Applied 仅代表本次成功清空。
- 租约仅短期阻止新contact；已接纳contact须由Controller active收尾后再验证Fence。Selection已发布但绘制线程尚未应用时保留短期交接门。快捷键门禁与PPT/load/fatal基础门独立组合，释放自己的租约不能打开别人的门。
- 复合租约期间普通Clear/Undo/Redo在同一发布同步边界拒绝新入队，防止Fence确认空态之后被别的编辑恢复墨迹；先前已接纳命令保持FIFO。外部新工具/页面等意图退休旧快捷键事务。
- 普通清空不长期持租约。Fence 前后的新墨迹和页切换按 Stale 拒绝选择。两次独立按下串行处理，每次按执行时的页面状态判断，键位、上一次触发和 Ctrl 会话均不参与判断。

### 多绑定与按住工具

- 按行动分组显示，每条绑定使用独立标识。相同键位且生效范围相交时先确认。两条按住绑定只替换交集设备。设置不可因列表重排改错记录。
- 每次无接触后的首次落笔从适用设备中选仍按住且最近按下的绑定。自动重复不重排，松开不改变当前笔。边擦边写保留每个接触的实际工具，激光按多指规则继承。临时笔型不可改写主栏原工具及最近非激光笔型。
- 退出批注、录入、改绑、模态、设置输入和服务换代会结束按住状态，必须重新按下。前台变化只暂停，按下时路由过期则暂不生效，两者都由后续真实重复按下恢复，并保留首次按下的顺序。修饰键松开后也须重新按下主键。鼠标和笔侧键没有重复事件，暂停后需要重按。
- 数位板可把笔侧键映射成键盘键，并在笔尖落下时抬起它。因此笔落下前 100 ms 内的抬键仍算按住（`Holds::PenReleaseGrace`）。仅限笔，且结束、暂停和配置代次须一致。追踪字段 `releasedFor` 为抬键距落笔的毫秒数。输入线程在读取路由前取得结束和暂停代次，发布方在换路由前后各推进一次，防止旧路由写入新代次。

## 4. Validation & Error Matrix

- Hook安装/注册/注销失败、初始同步失败分别显示真实状态，不冒充成功或透传。
- 回执/输入/mailbox饱和、owner暂停、重复Start/Stop、配置切换、DWORD回绕和注入交错均须有纯生产路径覆盖。
- 清空失败、真实空页、晚到新页/工具、普通清空与空页选择、排队期间的新笔迹、临时交接不可用与后继X均须生产owner回归。
- 跨C++ module global fragment的自由函数不必然随接口类型可达；实现单元调用头内函数时显式include该头，不删除IFC缓存或改工具链掩盖源码依赖。

## 5. Good / Base / Bad Cases

- 同一个 B 绑定笔和触摸擦除，给笔改为临时画笔后，触摸仍然擦除。
- Ctrl+Delete 首次在空页执行可进入选择，任何方式恢复笔迹后再执行只清空。
- 过期页、失效组件、已取消录入、注册失败都不能作为有效行动执行。

## 6. Tests Required

- `InkeysHeadlessTests.exe --no-window`：生产Matcher/Bridge/Scope/回执/门禁、六bool严格读写/ReadMini/冻结快照/NoUpload。
- `Inkeys.exe --draw3-shortcut-hidden-test`：从模块按键入口到真实 Host 落笔工具，以及构造中撤销、重做和作废请求。不显示窗口，不安装钩子。
- `Inkeys.exe --state-mode-production-test`：初始化前真实IdtState和同一Bar owner Dispatch/Drain，延迟后端测试真实回执策略；不创建窗口、Host或安装Hook。
- `Scripts/i18n.ps1 sync/check`、完整InkeysRepo.sln Debug|ARM64原生MSBuild、编码/BOM/CRLF及最小diff检查。
- 真正系统钩子、实际按键手感、PPT/WPS、管理员焦点/UIPI、Win7、布局/AltGr、设置三语缩放另列人工验收；纯策略或桥时延不能代替实机结论。

## 7. Wrong vs Correct

错误做法是按两次按键的时间差、连续 Ctrl 会话或清空后的空白状态切入选择。正确做法是区分 Clear 和 ClearOrSelect，在后者收到同一请求的 NoContent 回执且复核通过后才进入选择。
