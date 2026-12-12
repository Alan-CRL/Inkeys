# B 设计

见父任务 `design.md` §2、§4。细节：

- 接收者：`static void BarActivated(void* owner) noexcept`，取 `BarUISetClass&`，读取 `interaction->barPointerHapticSession` 与 `CurrentWorkerContext(owner)->currentHapticMessage`，二者非空且相同（同一接触）才 `BarHaptics::Activate(click, GetTickCount64())` 后 `Draw3::PublishProductHapticClick(click)`。按下与抬起消息都可（凭据在 Down 与 Up 都随消息传入，`:1832/:1886`）。
- 绑定：`ResumeMainInteraction` 内 `UI3::ActivationFeedbackScope scope({&barOwner, &BarActivated}); continuation.resume();`。桌面与 routed owner 同一路径；routed owner 在 D 之前无凭据，自然无震动。
- 删除旧机制时，原 `if (accepted) AcceptBarButtonFeedback(...)` 只删震动调用，不改 `accepted` 的其他用途（如 `SuppressHoverUntilPointerMove`）。
- 去重：同接触多次 `NotifyActivation`（如外层主栏与内层面板原语都激活、色块 Down 后 Up）由 `submitted` 吸收；诊断 `duplicate` 属正常。
- 主按钮在 Preview 布局下按下即认定点击：在 `allowClick` 确定后的同一处调用，自然覆盖两种布局。
