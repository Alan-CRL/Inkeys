# 识别线程优先级与接触暂停 — 设计

## 1. 档位与语义

| 档位 | 配置值 | 线程优先级 | 有画布接触时 |
|---|---|---|---|
| 低（默认、推荐） | 0 | `THREAD_PRIORITY_BELOW_NORMAL` | 不发新任务；在途任务在下一个检查点暂停 |
| 标准 | 1 | `THREAD_PRIORITY_NORMAL` | 照常计算（现行行为） |

“有画布接触” = 绘制线程在识别暂缓判定里已经使用的条件：`HasPhysicalContact(active) || !gestureContacts.empty()`（任何工具的画布接触与手势；续接等待期间不算接触）。

不选 `IDLE`、不用 EcoQoS：IDLE 在 CPU 忙时只能靠系统防饥饿提升（约每几秒一次）拿到时间片；EcoQoS 只有 Win11，且之前在 GPU 优先级上踩过坑。`SetThreadPriority` 两档在 Win7 都可用。

## 2. 配置与下发

- `Other.Config`：`Drawing.RecognitionPriority : IdtAtomic<int> = 0`（注释写明 0 低 / 1 标准）。
- `Bridge::ProductState::recognitionPriority`（int，默认 0）；`IdtState` 填写与相等比较；`Draw3.Product` 合并；`Draw3.Host` 调 `WindowController::SetRecognitionPriority(int)`。
- `WindowController`：独立的 `std::atomic<int> recognitionPriority_`，读取时夹到 {0,1}。**不并入识别开关快照**：切换档位不应清空窗口、作废结果；只影响后续任务与暂停判定。

## 3. 识别线程（`ShapeRecognitionWorker`）

- 新接口 `SetPaused(bool)`：在 `State::mutex` 下写原子量 `paused` 并 `notify_all`。`CancelJob` 同样改为在锁下写并通知（否则暂停中的等待醒不过来）。`RequestStop` 已通知。
- 暂停发生在取消轮询里：`PollRecognitionCancel` 先无锁读 `paused`；为真时加锁在 `changed` 上等待，直到 `!paused || stop || cancelledJob == job`，再返回是否取消/停止。等待时长累加到本任务的 `pausedMicroseconds`。只在识别线程调用，等待不持有其它锁。
- 优先级：`RecognitionJob` 带 `priority`（0/1）。识别线程接到任务时若与当前已设置的不同，调用 `SetThreadPriority(GetCurrentThread(), ...)`；线程启动时先设为 BELOW_NORMAL（默认档），写日志也在这个优先级上。
- `RecognitionJobResult` 增加 `pausedMicroseconds`；数据集 `pen_up_end` 行末尾追加 `pause_us=`，`compute_us` 改为扣除暂停后的纯计算时间（`elapsed_us` 同样扣除）。绘制线程的 `outcome` 行追加 `pause_us=`。回放解析器若对字段集合严格，同步放宽（实施时核对）。

## 4. 检查点加密（R5）

现有：形状组的后缀循环（`Draw3.ShapeRecognition.cpp` 两处）、单组评估的准备后/过滤后/每个模型初值前（`CV/ShapeRecognition.cpp` 三处）、直线判定两处。两次检查之间最长包含“一次拟合 + 两轮去尾重拟合 + 计分”。

新增（只加轮询，不改计算顺序与结果）：

1. `CancelledSignal` 移到匿名命名空间，提供 `ThrowIfCancelled(const ShapeRecognitionCancellation*)`。
2. `evaluate` 内：每轮去尾重拟合之前、`Measure` 之前、`MeasureStructure` 之前。
3. `FitRectangle` / `FitPolygon` / `FitRegularPolygon` 增加取消参数，在逐边 `fitLine` 之间轮询（这是 Release 下最慢的调用，每次约 0.1–3 ms，对全部点那次约 4–10 ms）。
4. 贴边比例循环每 256 段轮询一次。
5. 直线判定：在重采样、特征计算的主要阶段之间各补一次（它本身 <5 ms，补 1–2 处即可）。

单个 OpenCV 调用不中断；反应时间上限约为对全部点的一次 `fitLine`。

## 5. 绘制线程

- 每轮循环在调用识别服务之前计算 `pause = level == 低 && 有画布接触`，与上次不同才调 `recognitionWorker->SetPaused(pause)`。
- `issueNextJob`：`pause` 为真时不发新任务（抬起后的下一轮自然发出）。
- `NextJob` 填 `job.priority = level`。
- 重置、停止路径不需要额外处理：取消与停止都会唤醒暂停中的等待。退出时先 `RequestStop` 再汇合，暂停不会卡住。

## 5a. 平移不作废（R8、R9）

现状（`Draw3.DrawingController.cpp` 识别服务开头）：平移/惯性进行中与图形焦点每帧调用 `advanceCanvasInteraction()`（默认记为阻断）；视口变化（覆盖同帧开始又结束的触控板平移）也记阻断。提案之后有阻断即 `new_interaction` 作废。

改为：

- `advanceCanvasInteraction` 的第二个参数语义改为“是否阻断识别结果”（现名 `strokeContact`，改名或加具名常量，避免误读）。平移/惯性进行中、视口变化：推进交互代次但**不阻断**；图形焦点仍阻断（拆开现有的 `canvasPan.Active() || shapeUi.focus.Active()` 合并判断）。
- 推进代次仍然保留：落地准备期间若开始平移，提交前复查会拦住（返回重试），下一帧因 `navigationActive` 暂缓，平移与惯性结束后再走正式校验并落地。
- 正式校验：内容戳不变、无阻断时，现有逻辑已允许以当前交互代次落地（`followers` 为空且内容戳相同 → 通过）；平移期间新画的笔画由 `CollectFollowers` 照常收集，延后落地。
- 落地时机：`navigationActive`（含 `canvasPan.Active()`，惯性也算）为假的第一帧。即“完全停下”，不在松手而惯性仍在滑时落地。
- 需核对（实施第一步）：落地路径的热前像（`hot_captured`）在视口变化后的匹配与回退。规范写明热前像按采集时的设备栅格与视口记录、匹配失败走冷重画（仅性能）；实施时逐项确认事务路径与普通路径在视口变化后都不会贴回错位的像素，否则改为视口变化后不使用热前像。
- “低”档暂停条件改为：`HasPhysicalContact(active) || !gestureContacts.empty() || canvasPan.Active()`。

## 6. 设置页

- `UI/Setting/Setting.cpp` 绘制分区“直线拉直”之后：`Design::ComboRow("##draw-recognition-priority", N, E, 图标, index, { Low + RecommendedSuffix, Standard })`；改动时写配置、`SyncDraw3State()`、`QueueConfigWrite()`。
- i18n 键 `SettingsUI.Draw.General.RecognitionPriority.{N, E, Low, Standard}`，20 种语言，`Scripts/i18n.ps1 sync` 生成（需 pwsh）。
  - zh-CN：N“后台识别优先级”；E“形状纠正与直线拉直在后台计算时的优先级。“低”会在书写时暂停计算，避免造成书写卡顿；只影响纠正出现的快慢，不影响识别结果。”；Low“低”；Standard“标准”。

## 7. 测试

- 线程协议（`draw3_shape_recognition_tests.cpp` 的 worker 用例，真实线程）：暂停后提交 → 一段时间内无结果 → 解除后交回且结果与不暂停一致；暂停中取消 → 交回 Cancelled；暂停中停止 → 析构及时汇合；`pausedMicroseconds` 大于 0。
- 识别断言与三份用户日志回放与基线一致（检查点只加轮询）。
- 设置界面测试：新增一行可能影响导航/布局相关用例，按需修正测试，不改设计。

## 8. 风险与回退

- 低档下“接触期间有在途任务”时，落地会多等抬笔后的剩余计算（Release 估计几十毫秒，极端 100–200 ms）。
- 回退：配置改为“标准”即恢复现行行为；代码层面三部分（暂停、优先级、设置）可分别回退。
