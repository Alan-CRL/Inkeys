# Draw3 RTS 启动回退与鼠标兼容输入

日期：2026-10-18。任务状态：in_progress；用户于2026-10-18批准本版方案。代码修正与自动验证已完成，保留现场验收；详见 research/validation.md。

## 目标与用户价值

让能使用基础输入的设备在 RTS 完整初始化失败后仍能启动 Draw3：优先保留 RTS 的基础 X/Y 输入，RTS 不可用时恢复独立鼠标兼容输入；避免用户只有初始化错误提示且无法使用画板。

## 背景与直接证据

现场日志包为 D:/Personal/Downloads/Inkeys-Draw3-Diagnostics（无法启动）.zip，软件 3.0.0-dev.9924 / 3.0.0-20261014a。用户确认该设备必现；开发者本机仅偶发一次且无日志，暂不判定同源或由高占用造成。

现场同一进程内两次 Host 分别成功建立 DComp 和 ULW 图形资源，RTS put_Enabled(TRUE) 均返回 0x80070057；两次首帧/输入数均为0。completion记录 startup_failed、0xD201、exit 1，导出完整且未掉样。当前仅定位失败调用，尚未确认底层驱动/能力触发原因。

本次调查证据见 research/mouse-migration.md 和 research/rts-lifecycle.md。历史规格对 IdtRts 的鼠标回退描述不能作为 Draw3 已迁移的证明。

## 用户授权与边界

- 用户要求修正 RTS 基础 X/Y 回退，并核实/恢复 Inkeys2 的鼠标兼容兜底。
- 用户先选择建立任务并审阅方案，随后明确回复“批准”；已授权按本版设计开始实现与非GUI验证。
- 保持 minimal diff、原编码/BOM/换行，关键逻辑适量中文注释；不commit/push。
- 当前不运行 GUI / Computer Use、普通产品入口或隐藏 HWND 测试。

## 需求与验收映射

| ID / 级别 | 需求与依据 | 可观察验收 |
|---|---|---|
| R1 / P1 | RTS 扩展属性设置或最终启用失败后，基础 X/Y 档必须可达且至多尝试一次。现状 Draw3.RealtimeStylus.cpp:2582-2601 仅处理设置失败，:2723-2736 启用失败直接退出。 | AC1、AC2 |
| R2 / P1 | 各次可恢复尝试完整停止、清理后才进入下一档；不延长失败截止，不将未证明静止的 producer 当作降级成功。现状 :2730 使用 Host 外层signal，:2752-2775 有 Disable/Remove 失败致命边界。 | AC3、AC4 |
| R3 / P1 | RTS 均不可用但已安全清理时自动启用独立鼠标模式，使 Host 正常进入 Controller 和首帧。历史 IdtRts.cpp:673-679 有鼠标兜底，产品 Facade.cpp:64-92 为存根/转发，Host.cpp:1598-1616、1792-1838 仍以 RTS 成功作为硬门。 | AC5 |
| R4 / P1 | 鼠标模式提供单一左右键绘制流，沿用 Draw3 工具、页边界、撤销/重做/清屏/保存；正常 RTS 模式不得重复绘制。现状 WindowControl.cpp:1562-1744 只更新光标，RealtimeStylus.cpp:1220-1234 才是当前鼠标绘制来源。 | AC6、AC7 |
| R5 / P1 | 覆盖完整输入终态、捕获丢失、退出和 Host代次隔离。Product.cpp:32-47、75-83 有转发关门/drain，Host.cpp:1884-1886 仅停止RTS，新增鼠标不能绕过退出屏障。 | AC8、AC9 |
| R6 / P2 | 输入就绪及启动进度准确描述最终输入后端，保持原权重/顺序。Startup.Progress.cppm:38、IdtMain.cpp:3416-3417 当前仅名为RtsReady。 | AC10 |
| R7 / P2 | 保留每次失败stage/HRESULT、最终模式；不将RTS失败误写成DComp故障。IdtMain.cpp:1015-1025 当前把Host整体失败泛化为DComp失败。 | AC11 |

## 兼容能力与范围

- 顺序为完整 RTS → 基础 X/Y RTS → 独立 Win32 鼠标；不新增多点关闭试探档、属性组合枚举或固定延迟重试。
- 基础 X/Y 档只改变请求属性，保留现有 all-tablets / 多点设置。缺失压力、倾斜和面积按现有未知值处理。
- 鼠标兜底接收真实鼠标/触摸板及系统已转换的单点 Pen/Touch 鼠标消息，沿用历史左右键映射；不直接增加第二条 Pointer/Touch 绘制链。
- 同一代 Host 只有一个活动绘制 producer；模式仅在启动选择，成功后不后台反复探测切换。
- 启动输入未就绪期间不接纳绘制 Down；若在该阶段按下，需要抬起后重新按下，不能把旧失败尝试中的接触带入成功后端。
- 普通降级成功仅记录 warning、继续启动，不增加阻塞弹窗或设置项。

## 验收条件

- AC1：完整 RTS 成功保持原行为，不多创建/启用基础实例，不打开WM_MOUSE绘制。
- AC2：扩展SetDesired失败，以及扩展设置成功但Enable=0x80070057失败，均能在安全清理后进入基础X/Y；基础成功时不进入鼠标。测试必须驱动真实生产尝试编排。
- AC3：旧attempt监督已取消且monitor已join，新的成功后端不被旧失败计时器迟到终止；每次失败保留原绝对截止。
- AC4：Disable/Remove失败、callback排空未完成或deadline已Expired时，不启用新后端、不释放仍借用对象，沿用受控致命收口。
- AC5：两档RTS失败并已安全停产后，Win32Mouse被选择，输入就绪/Controller/首帧逻辑可继续；不会冒报RTS成功。真实首帧须现场/授权窗口验证单列。
- AC6：通过生产鼠标适配器向真实Coordinator发布左右键Down/Move/Up，坐标、工具及terminal正确；重复Down/终态、另一键接管、迟到旧Up不产生双笔或残留。
- AC7：RTS模式WM_MOUSE不产生第二个contact；兼容模式不被RTS专用promoted过滤丢弃，不从Pointer/Touch再发第二笔；选择/页边界拒收保持。
- AC8：捕获丢失/Cancel/隐藏/销毁/Stop可靠取消活动流，WM_MOUSELEAVE不代替Up，未完成取消笔不伪装正常提交；不跨线程SetCapture/ReleaseCapture。
- AC9：启动未就绪回调不会遗留旧Down；Stop与回调/owner消息交错排空后才Reset，新Host不继承上一代mode/contact，旧Up不能取消新笔。
- AC10：三种成功后端均恰好完成同一输入就绪进度权重，兼容模式不滞留进度且诊断不谎报RTS。
- AC11：日志能区分Extended/BasicXY/Win32Mouse、失败stage/HRESULT/attempt，保留最初失败原因，Host/ULW回退描述准确。
- AC12：InkeysRepo.sln Debug|ARM64及新增/既有无窗口测试通过；源文件编码/换行与diff检查通过。环境失败单列，不改SDK/依赖绕过。

## 不在本任务范围

- 通用进程级自动重启一次机制，以及其它初始化组件的重试策略。
- 根据单一日志认定或修改现场驱动、Windows、远程软件配置；证明开发者本机偶发失败同源。
- 更换DComp/ULW/GPU后端、调整绘制算法/性能或恢复Draw2为产品后端。
- 新建原生Pointer/Touch全功能输入后端；鼠标兜底不承诺压感、多点、触觉、笔尾及原生触摸手势。
- 当前执行真实GUI/硬件验收；计划中列出现场验证，但须后续授权或由用户运行。

## 规划收敛记录

已将初始事实、需求和边界按R1-R7/AC1-AC12合并，移除临时待收敛列表；实现设计和验证顺序分别置于design.md、implement.md。阻塞技术问题均有设计约束和验证出口，用户已批准本版提案，实施阶段门已通过。若用户改变范围/兼容行为，更新三份文档后重新审阅。
