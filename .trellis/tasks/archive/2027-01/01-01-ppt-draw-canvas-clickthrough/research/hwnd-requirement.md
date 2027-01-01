# 为什么要求放映窗口句柄，以及能否放开

## 来历

- 2026-09-25 `10ea1e0d6`：场次身份包含服务代次、场次、绑定、HWND 和 PID，没有窗口就不建立场次。
- 2026-10-18 `0eb1c7c58`：把翻页控制拆出来，HWND 为 0 也能翻页；墨迹仍要求窗口。理由见归档任务 `10-18-pptcom-dynamic-compatibility/design.md`：不能证明文稿、页或窗口身份时，不开放可写目标，避免写进别的文稿。同任务 `session-busy-polling-and-window-plan.md` 写明，弱关联的覆盖模式需要用户批准。

## 句柄实际承担的作用

| 用途 | 书写是否需要 |
|---|---|
| 判断放映窗口已关闭或被复用（`IsPptWindowConfirmedEnded`） | 间接需要：决定画布何时退出 |
| 把键盘焦点交还放映窗口 | 不需要 |
| 主栏按放映所在显示器定位 | 不需要；缺失时用默认位置 |
| 区分未保存文稿（`TargetIdentityFor` 的 sourceIdentity） | 需要替代 |
| 绑定标记 `bindingToken` | 变化会触发重新发布，需要稳定 |
| 确定文稿路径、页码、SlideID | 不使用，全部来自 COM |

画布本来就是覆盖屏幕的独立窗口，不附着在放映窗口上。代码把“窗口可信”和“页面可信”合成一个条件（`IdtPlug-in.cpp`：`!descriptorWindowMatches` 时 `trustedPage=false`），所以限制过严。

## “匹配”实际在比什么

托管侧用放映窗口 HWND 反查 PID，填入 `applicationProcessId`（`ResolveWindowProcessId`）。native 再用同一个 HWND 查一次 PID，与它比较。两边同源，正常必然相等；不等只说明这期间窗口关闭或句柄被复用，不能说明文稿绑错。因此它不是文稿校验，不该用来禁用绘制。

文稿与页的真正校验在托管侧：`ActivePresentation` 与已绑定对象比较 COM 身份，页码取 `SlideShowWindow.View.Slide` 的 `SlideIndex`/`SlideID`，与 `Slides` 拓扑核对；native 再比较描述符页码与原始页码。全部不依赖 HWND。

## 直接放开会引入的两个问题

1. **句柄时有时无**：未保存文稿的身份含 HWND 和 PID，变化后会被当成另一份文稿，墨迹消失；已保存文稿会因 `bindingToken` 变化重新发布，短暂停笔。参考文档称雨糖版会间歇读取失败。
2. **软件被强制结束**：托管侧只把 `80010108/800401FD/80010007/80010012` 认作断开。`800706BA`（服务器不可用）会变成 `Unknown`，native 只在 `Inactive` 或窗口消失时结束场次。没有句柄时可能一直停在放映状态，绘制中的画布会继续挡住桌面。此条来自读代码，实施时先用强制结束验证。

## 各软件的窗口

| 软件 | 句柄 | 放映窗口 | 来源 |
|---|---|---|---|
| WPS 12.1.0.29670（本机） | 类型化读取稳定有效；晚绑定 30/30 失败 `80020003` | `wpp`，`Qt5QWindowIcon`，标题 `WPS Presentation Slide Show - [文件名]`，覆盖全屏，无 owner | 本次实测，原始输出见 [wps-12.1.0.29670-probe.txt](wps-12.1.0.29670-probe.txt) |
| 雨糖版 12.1.0.28488 | 可能为 0 或间歇失败 | 同上 | 用户提供的文档，未复核 |
| WPS 2013 | 未知 | `QWidget` | 用户快照 |

实测还看到：WPS 的 `Application.Name` 返回 `Microsoft PowerPoint`，只有 `Caption` 是 `WPS 演示`；翻页与结束页（State=5）的句柄不变；退出后放映窗口数为 0。
本机 WPS 12 有句柄，所以不能直接在本机复现用户的问题，需要用测试构造无句柄状态。

## 后续适配参考

参考文档的做法：类名以 `Qt` 开头、`WindowIcon` 结尾，标题含“Slide Show/幻灯片放映”和文稿名，覆盖整屏，进程名以 wps/wpp 开头，且唯一。它不覆盖 WPS 2013 的 `QWidget`。进程名前缀不足以证明归属，适配时应结合 `Application.HWND` 的进程再核对。
