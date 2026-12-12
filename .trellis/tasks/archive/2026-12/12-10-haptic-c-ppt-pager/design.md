# C 设计

见父任务 `design.md` §4、§5。细节：

- 观察函数签名：`void ObservePenHapticPointer(std::mutex&, ContactTokens&, UINT message, WPARAM wParam, const char* surface) noexcept`；Bar 原实现改为转调，诊断前缀保持 `[PenHaptics]`，按 surface 区分来源。
- PageControl 的 `WM_CANCELMODE` 自派（`:3628` 等）按 Bar 规则作废本窗凭据，符合“取消不发”。
- `SurfaceInputEvent::feedback` 为 `std::shared_ptr<void>`，由 PageControl 用 `std::static_pointer_cast<ClickSource>` 还原；UI3 不 include Draw3 头。`acceptedNative` 复制导致的槽复用推迟可接受（8 槽）。
- 接收者：`PageActivated(void* event)` 读取当前事件的 `feedback`，有效且 `valid` 才 `Activate` + `PublishProductHapticClick`。笔的 Up 事件携带同一凭据（`Touch` 校验 Up 精确匹配），不匹配时 Up 不带凭据——方向键已在 Down 发过，页码按钮此时只是不震。
- 跨窗 Up（笔从一个翻页窗移到另一个）：凭据无法在 Up 完成，只会缺震动，不会误发。
