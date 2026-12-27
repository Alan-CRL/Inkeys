# 调查记录与设计建议

## 现场时间线

附件 2026-12-25T07-56-03.log，共 1886 行，时间为 UTC+8。版本 3.1.2-20261224a，x64 Release，Windows 10 19045。以下源码行号以 3.1.2 标签为准。

| 时间 | 日志行 | 观察 |
| --- | --- | --- |
| 07:56:05 | 32–34 | 自动选中 RtsExtended，初始化成功 |
| 07:57:31 起 | 143–190 等 | 首次挂到画布时报 87，之后有多轮退避 |
| 15:00:27 | 1196–1199 | 中间左右翻页栏短暂停用，分别 1137、1135 ms 后恢复 |
| 18:23:19 | 1753–1758 | PPT 绘制态改挂失败，Draw3Gate 随后 ready |
| 18:27:40 | 1765–1782 | tx=49 从 PPT 进入白板，设置挂到白板成功 |
| 18:39:24–25 | 1805–1820 | tx=50 关闭，改挂失败，1076 ms 后结束回滚 |
| 18:39:38 | 1829–1840 | tx=54 最小化，同样回滚，866 ms |
| 18:39:45–46 | 1849–1861 | tx=58 再关闭，同样回滚，998 ms |
| 18:39:50–18:40:02 | 1863–1886 | 白板栏还在更新，随后注销输入、销毁窗口、反初始化 COM 并正常关闭。无法判断由谁发起退出 |

三次返回 PPT（日志 page=28）及回滚时均有 RTS ready。三次设置窗口都隐藏，目标是画布 0x2069E，失败后 1–3 ms 记录 command recovered，实际 owner 仍为白板 0x12B0AD6。三次的 T3 confirm=failed、rolledBackB、state=shown 均一致。此会话没有进程异常终止证据，不能排除另一次会话崩溃。

## 代码路径与版本

1. Inkeys/IdtState.cpp:5694–5699 在事务开始前恢复目的工作区的工具。5242–5248 从 Bridge 读取选择状态。Inkeys/Inkeys/Window/Window.cppm:58–85 将选择解析为无 owner，绘制解析为 Drawpad，白板固定为 Whiteboard。
2. Window.cppm:238–256 中离开白板的 T3 依次执行 MoveSetting、ApplyBoard、ShowDesktop。IdtState.cpp:5198–5201、5324–5331、5394–5428 逐项等待，失败即停止。只有 T5a 的抬根是可选动作。
3. Window.cpp:4531–4591 在设置线程调用 SetWindowLongPtrW(GWLP_HWNDPARENT)。本次目标为 Drawpad，已启用挂接，不走后续取消置顶的 SetWindowPos 分支。即时失败记录与命令回执相符。
4. Draw3.Host.cpp:1988 把失败回复交给 Draw3.EnvironmentTransaction.h:179–187、206–210 的 Shown(false)，转入回滚 B。这里 confirm=failed 并不能证明渲染或上屏超时。恢复顺序为恢复白板、恢复设置归属、隐藏桌面组。
5. c2048fb06 的离开顺序已在 3.1.0。3.1.1 包含 7b860c4a4 的 Pointer 修复，旧现场是输入 owner StartFailed 后 Host 停止。3.1.1 到 3.1.2 未变更这段交接顺序或 Pointer 注册逻辑。e4c6d74de 处理常规改挂退避和界面回执，未取消白板交接要求。5c7bbe9f9 修改了置顶维护，尚无同机跨版本数据证明它影响复现概率。

## 87 的证据边界

- 27 条 SettingOwner 失败明细是按失败起点记录的。24 段常规退避以 abandoned 结束，attempts 合计 3873，不能当作 3873 条逐次确认的 87。另三条对应白板离场。未见 SettingOwner result=recovered。
- 27 条均为同进程、有效句柄、DPI 感知级别均为 2、目标链深度 3 且未包含设置窗口。设置 band=1，画布 band=2。画布可见和隐藏时都有失败。没有同条件成功的样本。
- [Windows 窗口层研究](https://blog.adeltax.com/window-z-order-in-windows-10/) 将 1、2 对应到桌面层和 UIAccess 层。[微软 API 文档](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowlongptrw) 说明该调用更改顶层窗口归属，未说明跨层必定返回 87。因此跨层限制是待验证推断。GetWindowBand 仅用于诊断。
- Inkeys/Launch/IdtLaunchState.h:13 的 superTop 默认 false，启动摘要 Inkeys/IdtMain.cpp:1929 读取它，未找到赋值。实际检测为 IdtMain.cpp:1709 的 hasSuperTop，设置页 Setting.cpp:5882 据此显示。不能拿启动头的 superTop=0 排除超级置顶。

## 建议方案，待确认

先用同一台机器验证实际超级置顶开关与归属关系。应用侧可独立消除本次隐藏设置窗口导致的退出阻塞，无须把未公开的窗口层编号作为业务判断。

- 仅对白板离场改挂 Drawpad 的特定失败考虑降级。设置线程确认仍隐藏、目标身份有效且错误为 87，按已有无 owner 路径安全解绑并读回验证。设置可见、归属不符或解绑失败仍走原回滚。不能仅跳过 MoveSetting，白板最小化会连带隐藏设置窗口，销毁也要求先解除归属。
- T3 与 T5a 必须一致处理。提交时明确区分实际无 owner 与期望 Drawpad，避免 FinishSettingOwnerSwitch 把未成功的目标缓存为已应用。之后交回现有退避，真实恢复再记录成功。回滚仍按 T0 恢复，PPT 结束时重新解析目的地。
- 不改窗口创建权限、置顶策略或输入后端。降级不能保证绘制中打开设置时位于画布之上。可见设置窗口的跨层改挂需先验证，未经确认不放宽现有保护。

## 12 月 26 日补充实验

反馈用户关闭超级置顶后问题消失。未收到关闭后的日志，无法从反馈直接读出窗口层或断定 87 已消失。

原独立 demo 已按用户要求清理，以下保留历史实验结果。使用本机 MSVC ARM64 的 C++20、/W4、/MT、user32.lib 和 advapi32.lib 编译。仅创建本进程隐藏窗口，分线程模拟设置窗口和画布窗口组，不加载产品或读写用户配置。只读当前 TokenUIAccess，不修改权限。Windows 11 ARM64 26300 上运行 10 次，退出码均为 0。

- 普通进程 TokenUIAccess=0。初始无归属直接挂画布，以及从白板直接改挂、先解绑、先置顶、先解绑再置顶，均能挂到画布并恢复到白板。置顶标志变化不使普通进程的窗口离开 band=1。
- 在独立成环对照中得到 87，失败后设置仍由白板拥有。成功解绑并核实无 owner 后可重新挂回白板。这不是用户的跨层故障复现。
- 独立的同线程销毁对照中，87 后不解除归属就销毁白板，隐藏的设置窗口也被销毁。先解绑后销毁，设置窗口存活、仍隐藏且无 owner。不能将此项当作跨线程产品验收。
- 未运行产品中的特殊令牌启动链，无 TokenUIAccess=1 的实验数据。需使用合规的 UIAccess 测试宿主验证。以实际权限和 band 为准，不能由普通置顶推断跨层改挂。尚未验证真正的跨层修复、可见设置层级、最小化或 PPT。

## 第一阶段项目内复现

独立 demo 已移除。测试改用项目窗口服务与测试运行器的隐藏桌面。测试程序和 Test 配置的主程序共用窗口实现，测试程序不会走主程序启动流程。仅在 INKEYS_TESTING 下追加 [SettingOwnerProbe]，不修改超级置顶、设置归属决策或回滚分支。

- uiAccess 是本进程实际 TokenUIAccess，读取失败记 -1。from、target、actual 分别为命令前、期望以及处理结束后实际 GW_OWNER；changed 表示归属是否真的发生变化。
- bandBefore、bandAfter 是设置窗口操作前后的层，targetBand 是期望 owner 操作前的层。没有目标或读取失败时为 -1。exBefore、exAfter 用于对照置顶标志变化。
- success 与 error 记录窗口命令结果。成功时 error 固定为 0。实测解除归属成功时 GetLastError 仍可为 1400，不能当成命令失败。连续失败沿用原有去重，结合 [SettingOwner] 的 ownerChain、cycle、重试次数和 [WhiteboardWindow] 的事务结算判断。
- 会话日志已有 [SettingOwner] result=failed 提供详细信息。实际进程存在 uiAccess=1，设置层 1、画布层 2，非成环改挂报 87，且事务回滚，才能视为复现本次现场特征。普通权限或人为成环仅作对照。

### 2026-12-26 普通权限结果

- Test ARM64 主程序及测试程序构建通过。主程序内含同一诊断，未启动。测试入口位于 Tests/app/setting_owner_whiteboard.test.cpp，使用真实窗口服务、窗口操作计划和 Win32 归属回读，测试端模拟绘制阶段推进。未运行真实 PowerPoint 或完整 Draw3 Host 呈现事务。
- 使用 python Tests/run.py --keep --repeat 5 setting-owner-whiteboard，报告 1226-095258-03a3，退出码 0。每轮四个正常用例各查隐藏和显示两种状态，外加一个人为成环用例。五轮共 25 次测试、45 组场景。日志中 220 次成功命令的实际归属均匹配，5 次成环改挂失败均保留白板归属，窗口回滚后仍可见。回滚的成功回执并不表示改挂画布成功。
- 起初多个场景共用同一隐藏桌面时，第 4 组请求前台会阻塞约 2 秒，超过窗口命令时限。已将各退出路径分开在独立隐藏桌面运行，显示设置时不请求焦点。两条窗口线程按产品设为每显示器 DPI 感知，日志核实 dpi=2。
- 五轮均为 uiAccess=0，设置和画布 band=1，错误样本均 cycle=true。用户日志是不同层且 cycle=false，本轮没有复现该系统条件。下一步仍需真实 UIAccess 环境的非成环对照，不能从这里选择修复方案。
- 相关用例 app/setting-owner-retry、platform/window-command-completion、app/bar-state-mode、platform/window 和 app/page-control-hidden 通过。python Tests/run.py --all --coverage（1226-095329-b832）退出码 0，257 项通过，前台用例 app/draw3-whiteboard-window、platform/window-foreground 未运行。Tests/coverage-map.json 已含 5 个新用例。保留 --keep 产生的对照日志供比对。

### 2026-12-27 真实 UIAccess 主程序复现

本机 Windows 11 26300 ARM64，Build/ARM64/Test/Inkeys.exe，日志版本 3.1.3-20261224a Dev。用户启动并手动操作，按同一 PID 9292 的 Inkeys/Logs/2026-12-27T11-24-24.log 核验。日志时间为 UTC+8。第 5 行启动参数 superTop=0 与第 48 行探针 uiAccess=1 同时存在，应以探针为准。

| 操作 | 行号 | 实际结果 |
| --- | --- | --- |
| 桌面选择切绘制 | 48–51 | 隐藏设置窗口原无 owner，挂画布失败，error=87，实际仍无 owner |
| 进入白板 | 56–72 | tx=7，设置与白板均为 band=1，归属改为白板，进入成功 |
| 关闭白板 | 82–96、151–165 | tx=8、20，均在 T3 失败并回滚，耗时 66、75 ms |
| 最小化白板 | 105–119、128–141 | tx=12、16，均在 T3 失败并回滚，耗时 64、66 ms |

- 本地 5 条失败明细与 3.1.2 附件 27 条均为设置 band=1、画布 band=2、双方 dpi=2、cycle=false。四次退出中设置均隐藏，目标画布为 0x1921302，实际 owner 在失败前后均为白板 0x71165A。随后成功的是维持白板归属的命令，changed=false。RTS 初始化均 ready。四次事务均为 rolledBackB、state=shown，用户确认最后手动强制结束进程，本轮未复现自行崩溃。
- 复现不依赖 PPT，且设置无 owner 时挂画布也会报 87。因此仅先解绑再挂画布不能作为可靠修复。已确认本次退出被设置改挂失败阻断，尚未证明所有跨层改挂必然失败。上一轮普通权限用例运行在独立测试宿主，尚缺同一主程序关闭超级置顶的同路径对照。真实 PPT、显示设置窗口及修复方案未在这一轮测试。
