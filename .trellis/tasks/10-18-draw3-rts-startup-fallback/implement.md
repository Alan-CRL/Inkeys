# 实现与验证计划

状态：in_progress；最新方案已获用户明确批准。实施、独立检查、规范同步、ARM64 solution构建及完整无窗口测试已完成；保留现场验收项，见 research/validation.md。

## 执行顺序

1. 审阅通过后执行 task.py start，按仓库工作流加载实现上下文；实现/检查代理使用本任务 jsonl。记录源码编码/换行和初始 git status，保留既有变更。
2. 先补生产共享的输入模式/RTS尝试编排最小接缝和无窗口故障注入，覆盖配置成功而 Enable失败这一现场路径。测试必须调用生产决策，不能复制 if/else。
3. 为 RTS 尝试引入独立失败清理 scope 和业务 callback 准入/drain，先证明旧 producer 与借用对象的寿命，再接第二次基础 X/Y 初始化。安全停机未证明时继续既有 fatal 合同。
4. 编排 Extended→BasicXY→Win32Mouse，保留早期错误和各次 HRESULT；正常完整 RTS 不额外重新初始化。基础配置至多尝试一次。
5. 增加生产鼠标流状态与真实 Coordinator接线，覆盖 Down/Move/Up/Cancel、左右键交接、重复/迟到消息、admission、捕获和Stop。默认后端不发布 WM_MOUSE Contact。
6. 在 WindowController/Host/Product 串行接入鼠标 mode启闭与owner停止屏障；核对 productCallMutex、owner线程和drawing join无等待环；覆盖直接 Host测试路径。
7. Host 用真实 input-ready放行启动；改后端无关进度里程碑、记录实际模式，修正泛化的DComp失败日志。检查正常模式的光标/Pointer过滤不回归。
8. 更新受影响规范中的历史鼠标回退表述与新生命周期合同，只改本任务范围。
9. 执行下面的最小构建、无窗口测试和静态diff审核；独立检查阶段关注UAF/重复笔画/旧deadline污染新mode。
10. 记录验证结果和现场待验项，向用户交付；无当前明确授权不commit/push。

## 必须覆盖的自动验证矩阵

| ID | 输入/故障 | 预期结果 |
|---|---|---|
| T1 | Extended配置和启用成功 | 仅一次RTS实例/配置；不进入X/Y或WM_MOUSE绘制 |
| T2 | Extended SetDesired失败 | 旧attempt清理完成，新实例X/Y一次成功，模式BasicXY |
| T3 | Extended SetDesired成功、Enable=0x80070057 | 清理旧attempt后X/Y一次；不遗漏此回退入口 |
| T4 | 两档RTS均失败且安全清理 | Win32Mouse就绪，Host输入门可放行；不报rts_ready成功 |
| T5 | COM/HWND/公共前置失败 | 记录真实阶段，无重复组合试错；可安全切鼠标时切换 |
| T6 | Disable/Remove/drain失败或清理deadline已Expired | 不启用X/Y或鼠标；原监督收口，不延长deadline |
| T7 | 前一attempt失败、下一输入模式健康运行 | 旧Signal已Cancelled/monitor已join，不迟到强退 |
| T8 | RTS成功同时收到WM_MOUSE | 只有RTS一次Down/Move/Up，不重复绘制 |
| T9 | 鼠标左/右Down→Move→Up | 实际Coordinator队列收到同一生命周期；复用MouseRight现有语义 |
| T10 | 重复Down/Up、另一键接管、迟到旧键Up | 无重复Down、无新笔被旧Up结束、无残留contact |
| T11 | 捕获丢失/Cancel/Stop/隐藏/销毁 | Cancelled恰好一次；不伪造Up；捕获/活动状态收敛 |
| T12 | 选择模式/页代次拒收、负坐标、Move无Down | 不误落笔，不跨页串笔，不截断坐标 |
| T13 | 正常RTS与兼容模式的promoted鼠标/Pointer | 正常过滤保持；兼容模式接受单一路径，不由Pointer再发第二笔 |
| T14 | owner消息与Stop交错、直接Host停止、重新Start | producer关闭并drain先于Reset，旧消息/模式不进入新代次 |
| T15 | 三输入模式和既有启动进度 | 同一输入就绪权重恰好完成一次；不会滞留或伪称RTS成功 |
| T16 | Enable返回失败前已经发生callback / Down | startup发布门拦截旧Down，候选清理后不残留；不能Reset活跃consumer或把旧Down带入新后端 |

## 验证命令与边界

1. 使用 vswhere 或已有 Visual Studio 定位方式查询安装根，在对应安装下选择 `MSBuild/Current/Bin/arm64/MSBuild.exe`，不得硬编码VS版本。
2. 在同一PowerShell invocation中：

```powershell
Remove-Item Env:PATH -ErrorAction SilentlyContinue
$env:MSBUILDDISABLENODEREUSE = '1'
& $arm64Msbuild InkeysRepo.sln /m /p:Configuration=Debug /p:Platform=ARM64 /nodeReuse:false
```

使用runner会话持续等待构建完成，至少允许5分钟；检查真实退出码和第一个有意义的错误。具体日志置于既有TestResults或任务research，不改工具链/依赖。

3. `Build/ARM64/Debug/InkeysHeadlessTests.exe --no-window`，确认退出0并核对本任务新增测试实际被运行；若生产RTS编排只能由既有无窗口CLI覆盖，使用严格验参、进入任何产品初始化前退出的现有模式，记录该CLI真实运行证据。
4. `git diff --check --ignore-submodules=all`，检查编码/BOM/CRLF与范围；任务jsonl执行 `task.py validate`。
5. 不启动主程序普通入口或任何GUI/隐藏HWND harness。编译/纯逻辑通过不能升级为“现场RTS修复”或“真实窗口捕获通过”。

## 必须单列的现场验收

- 必现设备：Extended失败时是否由BasicXY成功，若仍失败是否Win32Mouse进入首帧并可实际绘制。
- 正常设备：RTS完整属性、压力/多点及正常鼠标仍正常，没有双笔画或光标残留。
- 兼容模式：左右键、窗外拖动后Up、捕获丢失、模式/页面切换、退出/重启；系统提升的Pen/Touch仅承诺可得鼠标流。
- Desktop/PPT的撤销、重做、清屏及最终保存沿用原链且无残留活动笔。

这些项目需要用户另行授权GUI或在现场自行执行，不在当前无窗口授权中运行。
