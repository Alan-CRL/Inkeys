# 主栏位图容量与白板交互交接

2026-12-19 晚。任务 `bar-bitmap-capacity` 保持 `in_progress`。用户确认第五轮六项全部要处理，本次仅记录，后续 Agent 接手实施。先读[第五轮清单](implement.md#round5-plan)、[四组日志及行号](research/evidence.md#round5-evidence)和[需求](prd.md)。旧 manual-test.md 只作历史参考。

**工作区。** 在共享分支 `refactoring/draw` 上接续，HEAD 为 `fe69a678`。R17–R21 的 10 个 C++ 文件、规范和任务记录仍在工作树，handoff.md 与 manual-test.md 未跟踪。先检查 git status 与 diff，单独检出 HEAD 会缺少这批修复。保留已有工作，当前没有新提交或推送授权。

**建议接手顺序**

1. R22 先核实三次笔迹增量写入失败。入口为 `Inkeys/Inkeys/Drawing/Draw3/Draw3.PagedInkStore.cpp` L1123 以及 `Draw3.DrawingController.cpp` 的白板保存和补写。复现用隔离页，重点验证重新读回的内容。
2. R23、R27 共用指示器回放。运行 `Build/ARM64/Debug/Start-Bar-Diagnostics.cmd`，保留 INKEYS_BAR_INDICATOR_TRACE=1 与 INKEYS_WHITEBOARD_PACING=1。关闭主栏 UI 调试总开关，单关 FPS 仍会阻断。200% 小尺寸、展开吸底且整体居中，等弹性结束后加长文、连续加四项、停靠、选择和删除，再做贴边对照。`UI/Bar/Bar.RenderLoop.cpp` L9933–9938 明确排除调试叠层，L10965 的追踪独立，L10997 的 FullWindowPresent 仅调试时输出。现有日志证实调试开启的帧受阻，关闭后仍需实测。对照 `Bar.StatusIndicatorModel.cppm` 和 `Bar.MultiTarget.Test.cpp`。
3. R24 看 `Bar.RenderLoop.cpp` 的固定拖动、释放及普通窗口分支。R25、R26 从 `Bar.DrawAttribute.cpp`、托管绘制范围、`Draw3.WhiteboardControlsHost.cpp` 到 `Draw3.TransparentPresentation.cpp` 联查。先区分逻辑容量与物理创建，再做复用优化。

**回归与交付。** 保留 R17 让位无追扩、R18 2×1 有效点击一次一命令、R19 冷开一次、末帧收窗、5 秒回收和白板退出重入。按仓库规则构建 InkeysRepo.sln Debug ARM64，按影响运行输入、托管离屏、容量、底栏、图层和白板窗口回归。参照 [第四轮实施记录](implement.md) 中 round4-d/e 结果。前次窗口整套在重做断言之后遇到 DXGI 遮挡超时，需可见桌面复跑。DComp 光标与首次触摸曾失败，单独复跑通过。保留未覆盖的实体兆芯 4K、真实笔、多指、手动合成实机及逐帧延迟验证。

## 第三轮历史交接（fe69a678）

- 分支 `refactoring/draw`，本次实现提交 `fe69a678f4dd1adde916f4d230a6d612c83a187c`。此前 R1–R7 为 `e7b289df`。两份交接文档在提交后写入当前共享工作区，新检出提交时需另取这两份文件。
- 原始反馈为从 20261021a 升至 20261109a 后兆芯 4K 点击主栏约 1 秒才有反馈，过程卡顿。后续实测重点转向白板。原始诊断日志在 `Build/ARM64/Debug/Inkeys/Logs/2026-12-19T09-28-35.log`，属于修复前样本。
- [需求](prd.md)、[设计第 10–14 节](design.md)、[实施与验证记录](implement.md)含分项合同。项目路径以下均从仓库根目录起算。构建产物和日志为本地文件，跨机器时核对测试包版本及架构。

## 实现与排查入口

| 范围 | 关键位置和核验方法 |
| --- | --- |
| R8–R10 | `Inkeys/Inkeys/UI/Bar/Bar.RenderLoop.cpp`、`Bar.SurfaceLayout.cppm` 和 `Inkeys/Inkeys/Drawing/Draw3/Draw3.WhiteboardControlsHost.cpp`。区分实际内容、客户区绘制块、物理容量。隐藏主按钮保留布局继承。先核对同一目标前后四边，再比纹理宽高。 |
| R11–R12 | `Bar.RecallChrome.cppm`、`Bar.Button.cpp`、`Bar.Interaction.cpp`、`UI/PageControl/PageControl.cpp` 和白板宿主。跟踪菜单请求序号、worker 确认、受理命中和捕获取消。旧面板的拒收触点由路由器丢弃至终态。 |
| R13–R14 | `Bar.RenderLoop.cpp` 和 `Bar.MultiTarget.Test.cpp`。分开统计窗口、位图、纹理。紧凑模式以实际损伤和全绘像素对照判断，桌面收窗仍在休眠末帧。 |
| R15–R16 | `Draw3.DrawingController.cpp`、`Draw3.TransparentPresentation.cpp` 和白板宿主。退出核对绑定、预绘撤销和重入代次。追光仅合并无命中且无捕获的连续样本，业务和动画可同批到期。 |

## 证据和剩余问题

1. 原生 ARM64 MSBuild 构建 `InkeysRepo.sln` 的 Debug ARM64 成功。本机程序 `Build/ARM64/Debug/Inkeys.exe`。Sonnet 5.5 已直接复核工作区和日志。修正了旧滑块断言，另补落笔关闭菜单、双指书写、空绘制范围、轮换纹理像素及预绘取消用例。
2. `TestResults/bar-next-l-*.log` 中窗口、无窗口全集、输入、桌面容量、底栏、双后端和橡皮翻页自检通过。托管离屏用 `TestResults/bar-next-k-ui3-host-offscreen-test.log` 和 `Build/ui3-host/results.log`，1206 项通过，其后仅调整窗口夹具。逐帧数据在 `TestResults/ui3-panel-capacity/samples.csv`，复跑前留存需要对照的旧样本。
3. 125% 旧固定提示组合回放比普通绘制属性多 62 px，未出现首帧后增长。旧日志缺少子控件标识，不能据此唯一确定现场来源。两后端各 10 次开合仅一次逻辑增长。按路径分别统计物理创建，轮换或预绘会使用备用资源。重点验证白板右侧 97、113 px 余量和双向切档。
4. 4K 200% 两组桌面 Body 均为 `lateGrowth=0`。紧凑指示器 125% 和 150% 分别通过 228、286 帧像素对照。真实兆芯延迟和帧时间仍缺实测。窗口测试退出码 0，未复现旧退出错误，旧日志没有调用栈。
5. 诊断时按时间、线程、设备代次、hit 和 revision 对齐。重点查 `WhiteboardBarCapacity` 的逻辑变化，`WhiteboardBarRaster` 的 path、created、reason、bounds、capacity、damage、cpuMs、hr，以及 `WhiteboardControlsSchedule` 和 `WhiteboardPacing` 的开批、受理、光照合并。旧例中检查数可高于目标帧率，按原因分组。必要时保留出错前后原始行。

## 交付方式

在原任务下附实测结果或给出证据文件路径，按“通过、失败、未测”列出设备和场景。异常带最小复现、首次异常时间、期望与实际、是否可重复。说明数据来自实屏、录屏、日志或离屏自检。保留未测项和原始证据，不归档任务。本轮只授权了上面这一笔实现提交。

## 归档（2027-01-02）

第五轮 R22–R27 已由 `12-19-bar-capacity-whiteboard-followup` 完成。用户确认扩缓存尺寸造成的卡顿已解决，并同意归档；`manual-test.md` 未逐项回填。
