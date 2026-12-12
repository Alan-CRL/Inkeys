W7p 的顺序场景已修复，现有轨迹确认重入时 B12 正常 Tick，W7o 仍只登记绑定。r9 的并发场景还有缺口。

- `Draw3.HapticArbiter.inl:229,245`、`Draw3.HapticRequest.h:147`：若 Leave 和重入发生在 `TakePointerLeave()` 与 `TakePointer()` 之间，后者会清掉 Leave 标志，仲裁器漏记该次 QPC，旧控件样本仍可能压掉 B12。
- `Draw3.RealtimeStylus.cpp:1533`、`Draw3.HapticRequest.h:87,99,117,160`、`Draw3.HapticArbiter.inl:550`：RTS 解包和 `ClearRange()` 共用 QPC，但两个线程的处理时刻无法保证物理事件顺序。若 B 的控件样本先于 A 的 Leave 处理入槽，B 仍悬停也会被全局截点判旧。`Begin` 失配、`End` 取消和 `Reset` 同样会推进截点，静止笔没有新样本时，后续绑定可能误触发 B12。

时钟注入本身未见数据竞争。生产回调无共享状态，邮箱内的调用和时间戳读写由同一互斥锁保护。本次只读核对源码及 W7o/W7p 轨迹，未重跑构建或测试。

E2b approved — no