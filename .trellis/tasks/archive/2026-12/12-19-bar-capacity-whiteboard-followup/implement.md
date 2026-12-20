# 实施计划

## 阶段 1：基线与测试夹具

- [x] 核对当前 HEAD、工作区和上一任务 handoff，建立本任务证据目录。
- [x] 2026-12-20 解锁后复跑白板开窗测试。Composition、HwndFlip、Win7Sequential 均通过，详见 [验证记录](research/evidence.md)。
- [x] 记录当前构建的无窗口、存储与隐藏图层结果及历史失败，见 research/baseline.md。
- [x] 为页面 revision、append 回执、补写、旧回执和退出重入补充可重复测试夹具。
  - Debug ARM64 构建及 --draw3-whiteboard-storage-test 通过。撤回后续写使内存基准 r4 与盘上 r3 失配，覆盖离页、重复退出、补写期间追加、Clear 后迟到回执。通过同一存储实例冷读核对修订、逐笔数据、撤回顺序和 Clear 前后区间。第二阶段补测零在途拒收、关闭文件后的会话重扫与重新导入。第三至第五阶段已增加独立子进程重扫与导入。日常主程序的交互式启动恢复仍需实机验证。

## 阶段 2：白板持久化 P0

- [x] 审计 `PagedInkStore::AppendStroke`、`ApplyWhiteboardSaveCompletion / CompleteWhiteboardPageSave`、`saveRequestedWhileWriting` 和 recovery pending 的所有转移。
- [x] 验证既有补写链路，针对已证实的缺口修复，保护最新 revision、页 GUID、槽和清页边界代次。
- [x] 覆盖连续写、撤回后再写、快速重做、切页、卸载、关闭重入及迟到回执。
- [x] 重新加载隔离文件，比较笔迹内容、顺序、撤回状态和页版本。

## 阶段 3：主栏与白板容量 P1

- [x] 追踪反向拖动、释放和靠边展开。实证为预测已含弹簧，修复再次按相同误差扩边，并验证旧窗口透明边距不会累积。
- [x] 修复白板反向布局的统一取整和成功容量重试基准。
- [x] 记录窗口、位图、白板纹理的逻辑变化和物理创建，验证固定段零追加。

## 阶段 4：指示器与 DComp P1/P2

- [x] 锁存紧凑指示器首帧 envelope，验证文字、停靠、扇形选择、删除补位和追光。
- [x] 给 DComp 资源加入用途与代次诊断，区分必要轮换和冗余创建。
- [x] 仅在有证据确认安全时复用同规格资源，保留拒收、取消和设备重建隔离。
- [x] 对比诊断关闭、仅追踪、完整调试三组提交行为。

## 阶段 5：验证与交付

- [x] 按影响范围运行最小自动化测试，再运行 InkeysRepo.sln Debug ARM64。
- [x] 执行 `git diff --check`，检查没有无关格式、编码或换行变化。
- [x] 运行 trellis-check，覆盖跨层一致性、错误路径和回归风险。
- [x] 更新相关 spec，记录持久化回执和容量计算的新合同。
- [x] 整理通过、失败、未测和实机前置项，提交前单独列出未识别改动。

复审使用 OpenCode 两轮只读检查，复验覆盖混合队列、DComp 调用后失败、跨进程重载和超阈值弹簧。详见 [验证记录](research/evidence.md)。已核对工作区，未发现无关改动。可见桌面复验已通过。任务保持进行中，等待用户最终复审。

## 验证命令

- `Build/ARM64/Debug/InkeysHeadlessTests.exe --no-window`
- `Build/ARM64/Debug/InkeysHeadlessTests.exe --no-window --status-indicator-only`
- UI3、Draw3 存储和容量测试结果与复审见 [验证记录](research/evidence.md)。
- 使用 ARM64 原生 MSBuild 构建 `InkeysRepo.sln`，配置 `Debug | ARM64`
- 对日志执行 revision、append_base_mismatch、full present、capacity growth、resource create 统计

## 实施门槛

阶段 2 的数据正确性测试通过后才能进入容量优化。任何无法证明像素等价的局部提交优化不得阻塞持久化修复，也不得通过删除断言交付。

## 2026-12-20 实测与验收

用户实测后确认本轮可结束，未反馈阻塞问题。后续如发现小问题，另行跟进。主要修复提交为 83714d92。
