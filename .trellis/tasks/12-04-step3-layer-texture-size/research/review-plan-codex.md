已完成只读审核。分支 `refactoring/draw` 的 HEAD 为 `9088b985`，未修改文件、构建或运行程序。

## 阻塞

1. **A｜备用纹理必须在提交受理后轮换。已证实。** `ApplyLayer` 在 `Commit` 前覆盖 `gpu.surface` 并调用 `SetContent`。拒收时只回退逻辑版本，随后清理 prepared。按 §6 在 `ApplyLayer` 内把旧纹理放进 spare，会把仍在屏上的纹理交给下一轮候选，尤其危险的是重试期间穿插画布提交。手动路径同样要区分复制 `candidate` 时共享的纹理与独占写入的 spare。应在受理后交换所有权，统一处理取消、部分绘制失败、拒收及环境退役。**推测待验证**：成功 `Commit` 后立即对换下的面做 `BeginDraw`。文档保证更新经 `EndDraw` 和后续原子提交才可见，现有代码只在退役时等待 DWM 处理。用延迟消费、拒收与画布交错用例验证。`Draw3.TransparentPresentation.cpp:1842,1905,2058,3325,3972,4002`。[DirectComposition 更新契约](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositionsurface-begindraw)

2. **A｜去掉末帧变化条件会卡住休眠。已证实。** `Submit` 无变化时提前返回，锁存只在受理后推进。`finalFramePending` 又参与唤醒，可能持续唤醒且动态容量迟迟不收。白板末帧还会被宿主的 `redraw=true` 单独触发。把无像素变化的休眠推进写成必做步骤，并分别断言无空提交、最终停止唤醒、实际容量收缩。`Draw3.PresentationLayers.h:282,372,402`，`Draw3.DrawingController.cpp:24135`，`Draw3.WhiteboardControlsHost.cpp:533`。

3. **B｜批次准入与屏上回执需要拆开。已证实。** 当前依靠 `Prepare` 预标 `redraw`，才会获准进入 `BeginBatch` 推进动画、读取损伤。提前去掉预标会漏推进，推进后判定无需光栅又缺少空批次收尾。另有 `DrawEnded → CompleteExternal` 在 GPU 光栅结束就提交脏区、面板状态和休眠，早于层受理。保留推进需求作为准入信号，将光栅结束、无像素变化收尾和真正受理分别接线，拒收保留损伤及待受理命中。`Draw3.TransparentPresentation.cpp:3173,3234`，`Draw3.WhiteboardControlsHost.cpp:425,560,578`，`Bar.RenderLoop.cpp:7705`。

4. **B｜两帧并集只适用于严格轮换的有效纹理。已证实。** 预算顺延、位置提交、取消和拒收会打断轮换。按块记录纹理已绘修订与覆盖范围，仅在历史完整且坐标映射一致时合并错过的损伤，否则整绘。绘制回调须收到**实际请求区**，否则上层只画本帧损伤，会漏画下层刚清掉的历史损伤。A 整绘新 extent 时新露区域已清，开启蓝框时须覆盖容量及旧框。B 另需覆盖缩后再扩、旧红框擦除和手动底图恢复。`Draw3.TransparentPresentation.cpp:1492,1725,1867,3153,3890`，`Bar.RenderLoop.cpp:7601`。

5. **C／D｜两处确定的生命周期遗漏。已证实。** C 的后备缓冲位图须在 `ResizeBuffers` **之前**释放，交换链指针可以保持不变。D 删除 `Panel` 须同步处理 `UI3.cppm` 的再导出、`UI3.Panel.cpp` 实现及工程登记，保留 `PanelStack` 的公共导出和测试。`Draw3.Renderer.cpp:1151,1257`，`UI3.cppm:16`，`UI3.Panel.cpp:10`，`Inkeys.vcxproj:1041`，`ui3_panel_stack_tests.cpp:7`。[DXGI 缩放契约](https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiswapchain-resizebuffers)

## 重要

6. **A｜容量规则有可构造的抖动。已证实。** 高 7、容量高 16 时，宽 128↔129 可让容量宽在 128↔176 间反复分配。按轴定义减半判定、取整与增长优先级。翻页安定仍按 16 取整，可能多 15 px，超过 R1 的 2 px 口径。收缩后还须丢弃超档 spare，否则蓝框变小但旧大纹理仍驻留。形状单块未见其他 512 限制，实际分配受设备限制，增长余量须按实际 D3D／D2D 上限截断，覆盖 Win7／WARP 临界用例。删除橡皮容量分支时保留共享精灵升档触发的重绘。`Bar.RenderLoop.cpp:9136`，`Draw3.ShapeEditorLayer.inl:207`，`Draw3.TransparentPresentation.cpp:1633,3258`，`Draw3.GraphicsInitialization.cpp:97`，`Draw3.DrawingController.cpp:8765`。[D3D11 资源上限](https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-resources-limits)

7. **A／B｜主栏接缝要固定坐标与语义。已证实。** 宿主先测量，桌面则先同步图形按钮、面板及子视觉继承。把同步放到宿主测量与观察之前，明确布局→客户区→块局部映射。桌面视口保留带原点的矩形，宿主仅取预测宽高，只能表达容量预算。用首帧向左／上展开和安定蓝框验证。观察段迁移还须保留桌面吸附映射与宿主实际光照损伤。`Bar.RenderLoop.cpp:7557,7597,8105,8549,9358`，`Bar.WindowGeometry.cppm:517`。

8. **B｜光照域要覆盖订阅和输入生命周期。已证实。** 白板保留隐藏的主按钮作布局锚点，工具锚点还须检查按钮真实可见性。More／渐隐是缺席时的设计提议，按 B 的确认节点处理。共享发布须在宿主平移确定后换算屏幕坐标，按域迁移读取、发布、订阅、注销及环境退出清理，尤其是形状编辑器的静态全局订阅。桌面落笔后可能要等真实离开才恢复，单查 `inContact` 不够。B §5.1 让形状编辑仍报整块，与 B 的点光局部验收冲突。`Bar.Main.cpp:109,164`，`Bar.RenderLoop.cpp:6657,7524`，`Draw3.WhiteboardControlsHost.cpp:518`，`Bar.ShapeEditor.cpp:54`，`Bar.Scene.cpp:1055`，`Bar.Interaction.cpp:9774`。

9. **C｜图集缓存仍需实机证明。推测。** 每次从当前 `BeginDraw` 重新取得资源、子资源及偏移。API 只承诺当次更新对象的使用范围，跨 `EndDraw` 缓存其派生位图／RTV 要验证多块共图集、不同偏移和重分配。普通纹理键应绑定资源身份及代次，避免裸地址复用。手动单位图可先作为目标，再在 `EndDraw`、解绑后作为不同目标的源。另须补齐状态指示器遮罩的相对位置、遮挡顺序及渐变停止点键。`Draw3.TransparentPresentation.cpp:1537,1736,1775`，`Draw3.Renderer.cpp:498,524`，`Bar.StatusIndicator.cpp:519,534,562`。[Direct2D 目标绑定契约](https://learn.microsoft.com/en-us/windows/win32/api/d2d1_1/nf-d2d1_1-id2d1devicecontext-settarget)

10. **D｜隔离包络、动效与相机变化。已证实。** `EraserAttributeRect` 属于 Bar，UI3 接口应使用通用几何类型。A 的旧预测包含完整段，D 须按实际相位续接语义取极值。`1.12` 是状态指示器布局预留，预览包络还直接决定缩放。两档静态数值不足以证明像素不变，补中途反向、父子联动、换边和相机重置逐帧对照。`Bar.EraserAttributeLayout.cppm:16`，`Bar.WindowGeometry.cppm:66`，`UI3.Animation.cppm:150`，`Bar.StatusIndicatorModel.cppm:1343`，`Bar.ContentInstance.cpp:3361`。

## 建议

11. **合入顺序与验收。意见。** 一次性完成时按 **A → B → C → D** 合入。B/C 共改层位图和调试绘制，C/D 共用状态指示器布局输出。可并行准备独立代码，但每次合入后按新基线复核。计数明确区分双缓冲预热与稳定帧，再用两条呈现路径的读回证明拒收、缩后再扩和奇数偏移像素正确。`Draw3.TransparentPresentation.cpp:1560,1627,1729`，`Bar.StatusIndicator.cpp:523`。

其余抽查事实成立，包括 2 的幂旧规则、橡皮烘焙档耦合、512 切块、预备路径逐脏块分配、奇数偏移临时分配、宿主跳过观察和包络、桌面主栏是唯一产品光照发布端，以及七处包络计算位置。`Draw3.PresentationLayers.h:63`，`Draw3.PenCursor.cpp:718`，`Draw3.ShapeEditorLayer.inl:207`，`Draw3.TransparentPresentation.cpp:1751,3258`，`Bar.RenderLoop.cpp:6296,7582,8155,7847,9474`，`Bar.WindowGeometry.cppm:66`，`Bar.EraserAttributeMotion.cppm:43`，`Bar.ContentInstance.cpp:803,3315`，`Bar.StatusIndicatorModel.cppm:1343`。

**总体结论：修改后开工**