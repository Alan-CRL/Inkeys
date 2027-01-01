# 设计：改挂后抬一次白板

## 根因

- 选择状态下设置没有 owner，是普通窗口。进入时白板在 T3 显示并激活，排到设置之上。
- T5a 只把设置的 owner 改为白板。Win32 修改 owner 不会重排已有顺序，之后也没有任何层级调用，因为白板环境下根置顶不执行。
- 绘制状态正常，是因为设置原在置顶带，改挂时要先切回普通带，这一步顺带把它放到普通窗口的最上面。

## 方案

T5a 改挂成功后，在白板窗口线程对白板调用一次 `SetWindowPos(HWND_TOP, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)`，由系统把设置带到白板之上。白板是这组窗口的根，符合“只对根调用”的现有规则。

- `Window.cppm`：`WhiteboardWindowOperation` 增加 `RaiseBoard`，`PlanWhiteboardWindowOperations(PrepareCommit, entering=true)` 改为 `{ MoveSetting, RaiseBoard }`。`WhiteboardTransitionAction` 增加 `Raise`。
- `Window.cpp` / `Window.Whiteboard.inl`：`Raise` 仅在事务 ID 相符且 `Apply` 已生效时执行。身份或阶段不符返回失败，按现有流程回滚。`SetWindowPos` 本身失败只记警告并按成功返回。
- `IdtState.cpp` 的 `WindowSteps`：把 `RaiseBoard` 映射到 `Raise`。
- 白板重建走候选窗口命令，在 `ApplyWhiteboardCandidate` 的 `PrepareCommit` 中、旧窗隐藏后对候选窗口做同样调用。此时设置已经改挂。两处共用一个小函数。

## 未采用的做法

| 做法 | 原因 |
| --- | --- |
| 设置线程对设置窗口执行 `HWND_TOP` | 实测有效，但与“只对根调用”冲突，需要再开例外 |
| 读取白板前一个窗口再插入设置 | 规范明确禁止 |
| 显示白板前先改挂 | 改变事务顺序和回滚 C 的含义，风险大于收益 |
| 激活设置窗口 | 抢走白板焦点，违反 R3 |

## 影响与风险

- 每次进入白板多一次窗口命令，事务步骤的回滚顺序不变。
- 进入期间用户切到其他程序时，最小实验显示不会抢到前面，但没有用真正的外部程序验证，实施时补测。
- 可整体回退，不涉及配置和数据。
