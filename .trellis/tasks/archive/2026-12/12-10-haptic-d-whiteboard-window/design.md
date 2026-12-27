# D 设计

见父任务 `design.md` §4、§5。细节：

- 线程：范围表由 WndProc 线程（Window Service overlay owner）写、绘制线程读，短锁保护；不与 `CanvasPointerMailbox` 共锁。
- 对照规则只做精确 cursorId 相等 + 唯一性；不使用时间 / 坐标相近、不回退“最近笔”。RTS 的 cursorId 来自 `SourceForCursor` 已核对 Pointer 设备 cursor 列表（`RealtimeStylus.cpp:941-964`）。
- `RoutedContactEvent` 新字段为 `Haptics::Click`（同属 Draw3，可直接 include `Draw3.HapticRequest.h`）；`BarPointerInput` 新字段同类型（Bar.Haptics 已依赖该头）。
- 白板翻页接收者在绘制线程直接 `Activate` + 发布到 Host `ClickMailbox`，同线程下一轮循环消费；无需经 worker。
- 消费门（`DrawingController.cpp:33890`）：控件接触不在 `active`，不会被画布门禁误丢；若另一手指正在画布书写则按既有规则丢弃。
