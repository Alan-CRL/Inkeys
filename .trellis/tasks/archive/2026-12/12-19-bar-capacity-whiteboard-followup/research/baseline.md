# 第一阶段基线调查

日期：2026-12-19
任务：12-19-bar-capacity-whiteboard-followup
分支：refactoring/draw

## 工作区状态

任务激活后工作区只新增本任务规划文件和 research 目录。上一任务提交 `c6ccb31e` 已包含 handoff、manual-test、R22-R27 记录及既有实现改动。本阶段未修改产品源码。

## 当前构建与验证

HEAD c6ccb31e6e148a92b6cccfa8b9b08dff8bc88389。此前首次运行的二进制早于 HEAD，排除其结果。ARM64 原生 MSBuild 对 InkeysRepo.sln 执行 Debug | ARM64 Rebuild，退出 0，有编译警告和找不到 pwsh.exe 的提示。Build/ARM64/Debug 下产物的 UTC 时间及 SHA-256 如下。

- Inkeys.exe 2026-12-19 14:18:26 7A97861711A988AFD04BD8CDAE2BE5FA21872B8409734CF64897688C89BD16C7
- InkeysHeadlessTests.exe 2026-12-19 14:19:38 38C82C3BA2FF9E8322A54719352B235646B8A112A9C70B399CDB088F2F5957AD

InkeysHeadlessTests.exe --no-window 在恢复会话后通过本工作区 PID 33284 等待退出，ExitCode 为 0。baseline-headless-current.log 仅保留到 HomeMotionCull，缺最终 PASS 行，不能按日志逐项确认。另一个工作区的测试不计入。

Inkeys.exe 各参数对应同目录下去掉前导短横和末尾 -test 的 .log，首行为进程退出码。

- --draw3-whiteboard-storage-test 退出 0，100 页、释放、v11 字段、Clear、重试和退出通过。未证明 Append 失配后的逐笔等价。
- --draw3-layers-test 使用隐藏 HWND，退出 0，手动合成和 DComp 均通过。

- --ui3-host-offscreen-test 退出 0，1226 项检查，0 失败。
- --ui3-input-worker-test 退出 0，邮箱、分发、延续、截止与取消通过。
- --ui3-bottom-dock-transition-test 退出 0，summary failures=0 result=PASS。

## 持久化核对

Draw3.DrawingController.cpp:30419–30437 白板首次无确认且无在途时先整页保存，后续 Append 传入 baseRevision。队列拒收时仅在仍有在途写入时置补写标志，应单测零在途拒收和后续保存。25193–25242 按稳定槽和页 GUID 分发生产回执。20534 是退出测试，PresentationPersistenceCompleted 属于演示路径。

778–815 ApplyWhiteboardSaveCompletion 先结算在途数，再按边界代次过滤。有效 Append 成功且修订推进时更新确认值，其他非 Merged 结果置 saveRequestedWhileWriting。1887–1914 CompleteWhiteboardPageSave 在在途清零后取走请求，文件未失败才调用保存，可能先重试 Clear 再 Full。需要验证旧回执、文件失败、切页、卸载和退出重入时最新修订仍能落盘。

Draw3.PagedInkStore.cpp:1123 的 append_stroke.base 仅检查已有记录的修订、降级或前缀降级，以及无记录时基准非零。后续导出失败、空内容、跳过图形和冷读预算另行判断，不能据相同错误码反推现场触发条件。

## 上轮证据和限制

来源为上一任务 research/evidence.md 第 118–133 行及 implement.md 第 171–186 行。

- R22 两组白板共三次 append_stroke.base 失配，附近有撤回，离开时未确认和写失败均为零。未证明撤回导致失配，也未证明丢笔或重载一致。
- R23 缺正常居中变宽局部提交正例，须同帧核对移动、损伤、整窗替换及像素差异。
- R24 已有快速反向和拖动样本，旧位置是否重复计入仍待逐帧核查。
- R25 白板反向约 4×5 px 追加，尚未定位到取整或其他原因。
- R26 两组 DComp 创建 22、32 次，需区分预绘、备用与冗余分配。
- R27 指示器 2022 次成功提交，234 次宽变伴随移动且整窗替换。高度追加 17 px、结算后宽增 1 px 需对照队列身份。
- 上轮两次白板窗口测试遇到 DXGI 遮挡超过 15 秒，DComp 光标与首次触摸断言曾失败后单跑通过。本轮未运行可见窗口，隐藏测试不能关闭这些问题。

阶段 1 的持久化夹具仍待补充，优先覆盖连续写、撤回再写、快速重做、迟到回执和关闭重入，隔离重载比较笔迹内容、顺序、撤回结果与页版本。R22–R27 均未关闭。

## 复审

codex/ccs-xxy-codex/gpt-6.2-sol 首次读取工作区失败，随后基于提供的生产代码摘录和测试摘要复核。旧代回执先扣计数是否影响新代、空队列拒收后能否重试均待验证。优先覆盖追加失败立即离页、清空后续写和退出重启，逐页核对补写结果。
