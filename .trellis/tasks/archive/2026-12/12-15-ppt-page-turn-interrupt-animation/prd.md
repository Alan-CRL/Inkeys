# PPT 翻页无法打断放映动画

## Goal

放映中动画正在播放时，点 Inkeys3 翻页控件的上/下一页，要像 Inkeys2 20261019a 一样立即生效、打断当前动画。做法是回到简单的直连翻页，去掉不再需要的结束页拦截与多余排队；墨迹不落错页；所有 COM 取得仍逐笔释放，不让 PowerPoint 进程退不掉。

## Background

- 用户实测（2026-12-15）：同一份 PPT，Inkeys2 1019a 正常，Inkeys3 当前分支动画中翻页一直等待。父任务 `11-16-inkeys3-midterm-refactor` 于 2026-12-02 登记为“第3步后续”。
- 调查见 [research/investigation.md](research/investigation.md)：主因是翻页排在唯一 owner 的观察与描述符读取之后，Office 播动画时每次 COM 往返 16–60 ms，翻页落地时动画已播完。
- 用户第二轮方向（2026-12-15）：偏向 Inkeys2 那种简单设计；结束放映页现在可以绘制，不再需要拦截退出，去掉“翻页后页码对上才允许 Next”的逻辑；只需防止墨迹错页，顺带检查；顺带去掉多余内容，dynamic 照既有规定处理。技术方案见 [design.md](design.md)。

## Requirements

- R1：Next/Previous 在调用线程直接调用 Office，不再进 owner 邮箱、不等 owner 的观察或维护；每次按下只做 View 取得、Invoke、View 释放三次往返。
- R2：去掉托管侧结束页预检、`polling` 与 `check` 语义；结束页上的翻页不再被 Inkeys 拦截。
- R3：直连借用 owner 持有的放映窗口时，与 owner 替换/释放该窗口互斥；临时 View 在 `finally` 中释放，不使用链式 dynamic、GC 或 FinalRelease 代替释放。
- R4：`SlideShowNextSlide` 事件到达即把同场页面标为待定，原生按现有“同场 busy”路径只暂停墨迹输入、保留画布与页码，新页观察完成后恢复；只推进动画不换页时不暂停墨迹。
- R5：删除因翻页移出邮箱而失效的代码（ROT 让出全套、`HasPendingNavigationRequests`、`GetCurrentSlideIndex(object)`）和从未调用的 `DiagnoseComStatus`。
- R6：COM 接口方法顺序、GUID、TLB、描述符 JSON schema 不变；其他 owner 命令、观察内容、ROT 发现逻辑不变。
- R7：原生在途门、等待提示、白板往返 epoch 检查、翻页后焦点交接、结束页按钮映射为“结束放映”、主栏结束放映确认对话框保持不变。

## Acceptance Criteria

- [x] AC1（R1/R3）：托管测试证明 owner 正忙时直连 Next/Previous 仍立即 Invoke 一次；View 取得与释放各一次；owner 释放 root 会等待借用结束。
- [x] AC2（R2/R5/R6）：受影响的旧测试已改写；`PptCOM.Tests` 全部通过；接口与 schema 无变化。
- [x] AC3（R4）：托管测试证明 `MarkPagePending` 发布 TransientBusy 形状并推进 generation，换页前开始的观察结果不会覆盖它；原生 headless 中同场 busy 相关用例通过。
- [x] AC4：`InkeysRepo.sln` `Debug | ARM64` 构建通过；EXE 内嵌的 PptCOM.dll 为本次产物；`--page-control-only` 与 `--state-mode-production-test` 通过。
- [x] AC5（实机，PowerPoint）：动画中翻页立即打断，体感与 Inkeys2 1019a 一致；连按、上一页、末页→结束页→结束放映正常；结束页可绘制；换页瞬间落笔不写到旧页，点出动画后立刻书写不受影响；关闭 PowerPoint 后进程正常退出。

## Out of Scope

- 主栏“结束放映”确认对话框、结束页按钮行为的调整。
- 用模拟键盘消息替代 COM 翻页。
- 无事件轮询模式（部分 WPS）下的错页窗口。
- 优化 PowerPoint 自身动画期间的 COM 响应速度。
