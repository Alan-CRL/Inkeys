# 静态复审记录（2026-12-21）

复审方式：只读阅读 `git diff`（9 个文件）并对照未改动的周边代码。本轮未重新构建、未运行测试。

## 结论

修复正确，未发现阻断问题。

- Pointer 通知注册：全仓库唯一调用点在 `Draw3.WindowControl.cpp` 的 `kMouseInputOwnerMessage` 处理。每个存活 HWND 只注册一次，以专用 comctl32 子类作标记；注册失败先保存 last-error 再撤销标记，可重试；`WM_NCDESTROY` 时子类自行移除，句柄复用不会误判。判断、安装和注册都在窗口 owner 线程执行。
- `SetWindowSubclass` 早已被同一 exe 导入（`Draw3.HiddenWindowTest.cpp` 自 47462b63 起在所有配置编译，HiMsg 也链接 Comctl32），不新增 Win7/Win10 加载风险。
- 顺带修正：同一 HWND 上 Host 重启时，旧代码也会重复注册并在启动阶段静默退到 RTS。
- 来源快照：只有 `StopOldInput` 记录实际后端类别和触控板能力，`StopNewInput` 不覆盖；正向与回滚都按快照严格启动。启动时已退到 RTS 的进程，重绑仍用 RTS。DrainPending 重试时第二次停止看到 `Disabled`，不会写坏快照。首次启动回退顺序不变。
- 去掉 `RequestExternalRetarget` 的同句柄短路是必要的：`StopTouchpadNavigation` 会永久关闭当前 attach 代的触控板入口，同 HWND 回滚必须重新走 `BindExternalWindow` 才能恢复。前置条件（mouse/touchpad owner 已停）在 Stop 步骤后成立；投递的 resize 请求由环境事务在准备首帧时消费；被清掉的 `activationAllowed_` 没有生产调用方（`SetProductActivationAllowed` 无调用者），不是新问题。
- `OwnerResult::TouchpadFailed = 6` 与 spec 中 3/4/6 一致；既有代码只判断 `Done` 与 `DrainPending`。
- 测试注入：拒绝换窗消息走跨线程路径，覆盖同 HWND 回滚；拒绝触控板启动消息时返回 0（`BackendDisabled`），正确落到 `InitFailed` 与 reason=6。
- 文件格式：7 个 C++ 源文件为 UTF-8 BOM + CRLF，spec 为 CRLF 无 BOM，与原文件一致；`git diff --check` 通过。

## 结构性检查

未发现“绕开既有机制自行实现”或“多余窗口检查影响运行环境”类问题：改动限于 Draw3 输入层，不涉及 UI3，不创建/销毁窗口、不改 owner，不读回 Z 序、不判断前台或可见性；输入停启仍走输入 owner 邮箱与环境事务，同 HWND 回滚复用 `BindExternalWindow`。

两处有意的约定偏离（不阻断）：

1. Draw3 首次在产品 HWND 上挂 comctl32 子类，且解绑后保留，偏离“脱离时只恢复本对象改过的属性”。原因是 Pointer 通知注册本身无法撤销，标记必须随 HWND 生命周期；spec 已记录此例外。更彻底的归属是让创建 HWND 的 Window Service 在建窗时注册一次，现写法不妨碍日后迁移。
2. `Host::StopTargetInputOnOwner(bool captureSourceSnapshot)` 让事务步骤概念出现在 `Host.h` 公开接口上；仅内部输入 owner 调用，影响小。

Wine：新增的 `SetWindowSubclass`/`GetWindowSubclass` 在 Wine comctl32 中有实现；严格重绑只复用启动时已提交的后端，启动若已退到鼠标兼容，重绑不会再试 Pointer。未实测。既有风险（非本次引入）：若 Wine 的 `RegisterPointerDeviceNotifications` 是返回成功的空实现，启动会认为 Pointer 可用但收不到 `WM_POINTER`。

## 后续：运行期从 WM_POINTER 自动回退 RTS（用户裁定未来再做）

目标形态：Win10 及以下 Pointer 重绑失败时退到 RTS，放弃触控板以保证可用。现写法不挡路，届时需注意：

1. 严格重绑策略分散在三处：`StartTargetInputOnOwner` 传给 `InitializeInputProducers` 的 `allowFallback=false`、`retiringTargetInput.backend`、以及“来源有触控板而结果不是 Ok 即失败”的硬检查。建议合成一个策略对象（例如 `RebindInputPolicy { backend, allowFallback, requireTouchpad }`），按系统版本与设置统一计算，并把布尔参数换成枚举；漏改任一处会出现“已退到 RTS 又因触控板检查回滚”。
2. 第三处硬检查是旧有逻辑（原 `retiringTargetHasTouchpad`），正是“放弃触控板”要放宽的条件：build < 22000 上 RTS 只能得到 `RtsOnLegacyOs`，应让 `requireTouchpad` 为 false，而不是删除检查；Win11 上 RTS 仍可保留触控板。
3. `CaptureCanvasInputInformation` 只在启动时调用。运行期一旦换后端，设置页“实际使用方式及原因”会过期；`run.fallback` 会经运行快照带出，但画布信息文字和“回退发生在环境切换时”的来源需补发布。
4. 快照取实际后端，因此运行期退到 RTS 后会一直保持 RTS；若需要“下次切换再试 Pointer”，需在策略中另定规则。
5. 有利点：HWND 的 Pointer 注册标记与当前后端相互独立，切到 RTS 无需撤销注册，切回 Pointer 时直接复用。

## 仍未完成的验证

- Windows 10 22H2 build 19045 实机反复进出白板与双指手势。
- 完整 `--draw3-hidden-test` 在 `CheckPenDwellAndResume` 抬笔断言失败；未改动的 `8ce97e93` 同样失败，与本修复无关，需另行处理。
