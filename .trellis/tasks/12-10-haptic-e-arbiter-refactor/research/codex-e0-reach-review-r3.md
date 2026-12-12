**结论：不可以开始实现。**

1. **否。** 普通 `PublishControlWake` 能唤回仍在运行的绘制线程，但从 `WaitDequeue` 返回后会在 `iter` 前执行协调逻辑，若此时准入代际已变化就可能触发触觉 `Detach`，因此步间事件不能保证为空（`Draw3.DrawingController.cpp:34597–34602、27837–27844、27744–27779`）。
2. **是。** §9.2 的回执可用现有身份和分支结果放置，画布消费可用 `syntheticTerminal` 区分合成终态，路由交付与取消可在回收前记录（`Draw3.DrawingController.cpp:27348–27367`，`Draw3.Environments.cppm:794–805、838–875`）。
3. **否。** Pointer 替身仅按 ID 分流无法覆盖按 `HANDLE` 查询并缓存的设备描述，且 `DM_POINTERHITTEST` 会把消息携带的 ID 直接交给系统 API，绕过两处替换点（`Draw3.WindowControl.cpp:1384–1409、1433–1445、3330–3339`）；Host 标志也须先按原公式算出 `contactId` 再赋给 `cursorId`，否则现有公式会用改写后的 `cursorId` 再加一次高字偏移（`Draw3.Host.cpp:5452–5462`）。
4. **是。** 合成变化和手动画布可在当轮 `continue` 截止，白板可用现有故障入口并以真实目标替换取证（`Draw3.DrawingController.cpp:33419–33428、33487–33491、33096–33102`，`Draw3.Host.cpp:4396–4406`）。

**§9.5**　接受其余降级，拒绝移除 X7 的帧延迟和 ULW **返回边界轨迹**，因为 E2a 会改变这两个 `continue` 前的触觉服务时点，仍需冻结现状（`design.md:58`，`Draw3.DrawingController.cpp:33525–33529、33546–33551`）。

**新增阻塞**　§9.6 要求 S14/X1 在泵内屏障发布，§9.1 却只允许在 `iter` 注入且未列泵内例外，两条规则无法同时执行（`e0-scenario-reachability.md:258–259、307`，`Draw3.DrawingController.cpp:33047–33065`）。