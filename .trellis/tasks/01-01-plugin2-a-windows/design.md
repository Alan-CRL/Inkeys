# 设计：窗口层级服务

标有【待实验】的结论尚未验证，由 `implement.md` 第 0 步确认；不成立时按第 7 节处理。

## 1. 分层

| 位置 | 职责 |
| --- | --- |
| `Inkeys/Inkeys/Window/Window.External.h`（新） | 纯逻辑：点位、登记项、目标解析、状态推导，不调用 Win32，可单独测试 |
| `Inkeys.Window`（`Window.cpp/.cppm`） | 保管登记表，执行 owner 与层级调整，枚举窗口 |
| `Inkeys.Plugin.Runtime` | `inkeys.windows` 服务与句柄；经 `RuntimeOptions` 的函数指针访问窗口能力，不直接依赖 `Inkeys.Window`（沿用现有约定，便于无界面测试） |
| `Plugin.Host.cpp` | 注入函数指针；在 `pluginStopped` 里解除该插件的全部挂接 |
| `IdtMagnification.cpp` | 排除列表在固定 9 个角色之后，追加插件登记的窗口 |

## 2. 接口草案（`abi.h`，只追加）

```cpp
#define INKEYS_SERVICE_WINDOWS         L"inkeys.windows"
#define INKEYS_SERVICE_WINDOWS_VERSION 1u

// 挂接点位
#define INKEYS_WINDOW_ANCHOR_BAR     L"bar"      // 固定：主栏之上
#define INKEYS_WINDOW_ANCHOR_CANVAS  L"canvas"   // 固定：画布之上
#define INKEYS_WINDOW_ANCHOR_DRAWING L"drawing"  // 自动：与设置窗口一致

// InkeysWindowInfo::flags
#define INKEYS_WINDOW_VISIBLE   0x1u
#define INKEYS_WINDOW_TOPMOST   0x2u
#define INKEYS_WINDOW_MINIMIZED 0x4u

// IInkeysWindowAttachment::GetState
#define INKEYS_ATTACH_ACTIVE    1u // 已挂到目标窗口
#define INKEYS_ATTACH_FREE      2u // “绘制”点位当前不需要挂接（选择状态）
#define INKEYS_ATTACH_SUSPENDED 3u // 暂时解除：目标窗口不存在，或本窗口没有响应；会自动恢复
#define INKEYS_ATTACH_ENDED     4u // 已结束：主动解除，或窗口已销毁

struct InkeysWindowInfo
{
	uint32_t size;
	uint32_t flags;
	HWND hwnd;
	HWND owner;
	RECT bounds;
	uint32_t zOrder;       // 0 为最上，只在本次列表内比较
	uint32_t reserved;
	const wchar_t* id;     // 稳定名称；在列表对象存活期间有效
	const wchar_t* title;
};

IInkeysWindowList       : GetCount(uint32_t*), GetAt(uint32_t, InkeysWindowInfo*)
IInkeysWindowAttachment : SetAnchor(const wchar_t*), GetState(uint32_t*), Detach()
IInkeysWindows          : GetWindows(IInkeysWindowList**),
                          Attach(HWND, const wchar_t* anchor, IInkeysWindowAttachment**),
                          SetFreezeExcluded(HWND, BOOL)  // 与挂接无关，重复设置无害
```

窗口名称：`magnifier`、`canvas.presentation`、`canvas`、`pager.bottom.left`、`pager.bottom.right`、`pager.middle.left`、`pager.middle.right`、`bar`、`settings`、`whiteboard`。当前不存在的窗口不出现在列表里。按名称查找由 SDK 封装在列表上完成。

错误：

| 情况 | 返回 |
| --- | --- |
| 不是窗口、是子窗口、不属于本进程、是 Inkeys 自己的窗口 | `E_INVALIDARG` |
| 窗口由插件工作线程创建 | `HRESULT_FROM_WIN32(ERROR_INVALID_THREAD_ID)` |
| 不认识的点位 | `HRESULT_FROM_WIN32(ERROR_NOT_FOUND)` |
| 已经挂接 | `HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)` |
| 超过每插件 16 个 | `HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA)` |
| 插件已停止 / 退出等待已结束 | `ERROR_INVALID_STATE` / `E_ABORT`（沿用现有句柄） |

`SetFreezeExcluded` 的窗口检查与 `Attach` 相同，但不限制创建线程（只读句柄，不发消息），数量上限单独计 16 个。

目标窗口尚未创建（例如在启动回调里挂接）不算错误，状态为 `SUSPENDED`，目标建好后自动挂上。

## 3. 登记表

每项：凭据号、插件 ID、HWND 与创建线程、点位、原 owner、原置顶标志、当前 owner、是否无响应。HWND 上另设一个带凭据号的窗口属性，防止句柄被系统重新分配后误操作别的窗口。

锁 `externalMutex_` 是最内层锁：持锁时只做登记表读写与改 owner（`GWLP_HWNDPARENT`），不调用 `SetWindowPos`，不发消息，不写日志，不等待。前提是跨线程改 owner 不阻塞【待实验 E1】。

**在哪个线程做什么**

| 动作 | 线程 | 原因 |
| --- | --- | --- |
| 挂接、解除、换点位时改 owner | 调用方线程，当场完成 | 调用方可能就是窗口自己的线程；若等待窗口线程，而窗口线程正向它发消息，会死锁 |
| 置顶与层级调整 | 只在覆盖层窗口线程，异步投递 | 可能阻塞，须先探测响应 |
| “绘制”点位跟随 | 设置线程，在改挂设置窗口的同一条命令里 | 保证后续步骤（如关闭白板）看到的已是新归属 |

服务的任何方法都不等待窗口线程。

## 4. 各点位的行为

- **固定点位**：owner 恒为主栏或 Drawpad 的当前 HWND。进出白板不变（R6）。
- **“绘制”点位**：不复制 `SettingOwnerPolicy`，直接跟随设置窗口的**实际** owner。在 `SetSettingOwnedByDrawpad` 命令回报结果之前读一次 `GetWindow(setting, GW_OWNER)` 并应用到全部“绘制”项。这样回滚、白板窗口重建、命令失败都自然一致。随后投递一次层级整理：owner 为 Drawpad 时进入覆盖层的置顶带，否则退出。

## 5. 置顶维护

`RaiseEnvironmentRoot` 开头（暂停检查之后）增加 `MaintainExternalWindows`：

1. 清掉已销毁的窗口。
2. 逐个用 `SendMessageTimeoutW(WM_NULL, SMTO_ABORTIFHUNG)` 探测，单次刷新总预算 100 毫秒。没响应的解除挂接并记日志；之前无响应、现在恢复的重新挂上。
3. 桌面与放映：把插件窗口并入 `RejoinStrayedMembers` 的成员，之后照常对根置顶；有补回或新挂接时按 `RootRaiseNeedsSettle` 再调一次。
4. 白板：现有逻辑不抬根，保持不变。只检查固定点位的窗口，标志不对时单独用 `SetWindowPos(…, SWP_NOOWNERZORDER)` 补上，不带动隐藏的桌面组。

置顶带取现有的 `OverlayTopmost()`；用户关闭覆盖层置顶时，插件窗口同样不置顶。

探测与抬升之间仍有极短的空隙，窗口恰好在此时停住会让这一次抬升变慢，接受这个残余风险。

## 6. 生命周期

- **目标销毁**：`DestroyWindowFor` 与 `RollbackCreation` 在 `DestroyWindow` 之前，持锁把该 HWND 标为不可用，并解除所有以它为 owner 的登记项（状态转 `SUSPENDED`）。标记防止另一个线程在两步之间又挂上去。
- **目标重建**：`CreateWindowFor` 成功后重新应用，并投递一次层级整理。
- **插件停止或出错停用**：沿用 `pluginStopped`，幂等。
- **宿主退出**：`ShutdownRuntime` 在投递退出回调**之前**先解除全部挂接。插件在退出回调里往往不再处理窗口消息，若仍挂着会拖住窗口线程。
- **插件自己销毁窗口**：下一次整理时清掉，句柄状态变为 `ENDED`。

## 6.1 定格排除

- 登记表与挂接分开，每项为插件 ID、HWND 与防复用标记；同一把锁保护。同一窗口被多个插件登记时，任意一项有效即排除。
- `BuildCurrentFilterList` 每次提交时取一份快照追加在固定角色之后，仍经过现有的有效性、进程与去重检查。
- 固定角色仍是 9 个，`static_assert` 保留。
- 第 3 阶段的 UI3 窗口在创建选项里提供同名设置，内部登记到同一张表。

## 7. 主要风险与退路

| 风险 | 退路 |
| --- | --- |
| E1 不成立：跨线程改 owner 会等待对方线程 | 改 owner 移到覆盖层窗口线程，先探测再执行；`Attach`/`Detach` 改为异步生效，由 `GetState` 反映 |
| owner 关系使两个线程共用输入队列，插件窗口卡死时连主栏点击也卡 | 解除挂接能否立即恢复由 E2 确认。不能恢复，或默认 3 秒刷新太慢，则加独立探测线程；仍不行就停下来向用户说明取舍 |
| Win7 行为不同 | 本机只能验证 Win11，列为待用户实机项 |

回滚：整项能力只在有插件挂接时生效；登记表为空时 `MaintainExternalWindows` 直接返回。

## 8. 兼容

- 只追加服务与常量，不改现有接口；接口版本号暂不变，第 4 阶段统一提到 0.3.0。
- 旧宿主对 `inkeys.windows` 返回 `E_NOINTERFACE`，SDK 封装返回空句柄与空列表。

## 9. 实施后的调整（2027-01-01）

以实验结论为准，以下几处与上文不同，代码按这里实现。依据见 `research/cross-thread-owner.md`。

| 上文 | 实际 | 原因 |
| --- | --- | --- |
| 第 5 节：由覆盖层线程的 `MaintainExternalWindows` 探测、补标志、挂回 | 分成两部分。覆盖层线程只在动 owner 组之前调用 `ProbeExternalWindows`；其余由独立维护线程每 0.5 秒做一次 | 阻塞一旦发生，事后解除救不回来，所以抬根前必须探测；默认 3 秒的刷新又太慢（第 7 节的退路） |
| 第 3 节：置顶与层级调整只在覆盖层窗口线程 | 抬根与随后的排位置都在覆盖层线程（`PlaceExternalWindows`）；维护线程只对不参与抬根的“绘制”窗口用 `SWP_ASYNCWINDOWPOS` | 挂接期间共用输入队列，覆盖层线程异步调整仍会等待；维护线程没有窗口，不会 |
| 第 6 节：防止连带销毁 | 仍先解除，理由改为避免输入队列残留与销毁被卡住 | 别的线程上的 owned 窗口不会被系统连带销毁 |
| 第 3 节：`externalMutex_` 保护登记表 | 登记表自带锁；`externalMutex_` 只保护维护线程的唤醒标志 | 登记表抽成可单独测试的类 |

已接受的残留：探测通过之后、抬根之前，插件窗口恰好停住，会让这一次抬根等到它恢复；用户恰在停住后 0.5 秒内点击白板或设置窗口，激活同样会等待。

## 10. 卡顿修复与小范围重构（2027-01-01 已批准并实施）

### 10.1 卡顿

`ExternalWindowOps::SetOwner` 是改归属的唯一入口。挂上非空 owner 且确认生效后，在同一函数里调用 `AttachThreadInput(插件窗口线程, owner 所在线程, FALSE)`。首次挂接、恢复响应、目标重建、场景切换都经过这里，不会漏。失败只记一条日志，不影响挂接。

实测（`splitprobe.cpp`、`splitprobe2.cpp`，Win11 隐藏桌面）：归属与层级不变；插件一侧的焦点、激活、捕获不丢，画布正在进行的捕获不断；同线程多个窗口、反复挂接不残留；设置线程与窗口线程原有的连接不受影响；插件自己的其他线程连接不受影响；任一方停住时也在 0.1 毫秒内返回。插件自己若事先主动连过窗口线程，拆一次仍会连着，这是插件自己的选择，不多拆。

待验证：插件挂上的瞬间，窗口线程的焦点与激活会被清掉（M6，拆不拆都一样），要确认对白板窗口有没有影响。

### 10.2 重构

现状：`Window.cpp` 多了约 380 行，分散在 12 处；探测靠手工维护的命令表（`TouchesOwnerGroup`）；两条线程各用一种方式调整位置。换点位、时序、卡顿三个问题都出在这些缝隙里。

1. 新建 `ExternalWindowHost`（`Window.ExternalHost.h/.inl`），收进登记表、维护线程、唤醒、探测、排位置与日志。`Window.cpp` 只留：登记与撤下目标、同步“绘制”点位、动归属组的守卫、对外方法的转发。
2. 守卫做成一个作用域对象：进入时探测，离开时排好待整理的窗口。命令表反过来写：默认都加守卫，只列出确认安全的高频命令。
3. 插件窗口的位置只由窗口线程调整；维护线程只探测、判断、提出请求，去掉异步调整的路径。

不做：改接口、改 SDK、改 Inkeys 自己窗口的层级逻辑；不改用“不挂 owner、自己排次序”（每次置顶刷新都会先盖住插件窗口再补回，会闪，而且任务栏会多出按钮）。

### 10.3 顺序与验收

先修卡顿并验证，再重构（行为不变，现有用例不改断言），两步分开。验收：拆开队列的用例覆盖每条挂接路径；停住、慢响应、快速换点位用例通过；真实拖动与不挂接持平；测一次设置窗口在绘制状态下的拖动；全量测试；`gpt-6.3-astra` 复审；用户实机。

### 10.4 实施结果

- `Window.cpp` 中的插件窗口代码从 382 行降到约 120 行，其中约一半是列出 Inkeys 窗口与对外方法的转发。
- 拆队列放在登记表的 `Apply`，不在 `SetOwner`：插件事先自己把窗口挂到主栏上时不会再调用 `SetOwner`，但同样需要拆。
- 例外清单依据 `ownerprobe.cpp`（E2、Q12、Q13）与 `safeprobe.cpp`（N1–N6）。
- “解除后取消置顶”仍由调用方线程异步提交：解除可能发生在窗口服务之外，而且此时窗口已不在 owner 组里，不参与抬根。
