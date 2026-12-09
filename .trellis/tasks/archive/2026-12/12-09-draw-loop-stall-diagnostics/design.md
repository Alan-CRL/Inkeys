# 设计：绘制循环慢窗口诊断（阶段 A）

## 新增文件

`Inkeys/Inkeys/Drawing/Draw3/Draw3.LoopStallTrace.h`：纯 C++ 头文件，不依赖 Windows 与日志模块，便于 InkeysHeadlessTests 直接包含测试。登记到 `Inkeys.vcxproj`（ClInclude + filters）。InkeysHeadlessTests 与 `Draw3.CompositionClock.h` 一样直接相对路径包含，不改测试工程。

```cpp
namespace Inkeys::Drawing::Draw3::LoopStall
{
	enum class Section : std::uint8_t {
		Other, EnvPump, Ingress, Commands, ShapeActions, Recovery, Raster,
		LayerStage, LayerPrepare, LayerWait, Present,
		IdleBudget, IdleMaintenance, IdlePostStop, IdleOverview, IdleResidency, IdleSave, IdleWait, Count };
	enum class Trigger : std::uint8_t { Present, FirstFrame };
	inline constexpr double kSlowWindowMs = 50.0;

	class Window
	{
	public:
		void Reset(double nowMs);                 // 新窗口：清零累计，current=Other
		Section Enter(Section s, double nowMs);   // 把 [mark, now) 记给当前段，切到 s，返回原段
		void Leave(Section previous, double startMs, double nowMs); // 记本段并回到原段；单次耗时取 now-start 更新最大值与次数
		void NoteIteration() noexcept;            // 圈数
		void NoteInterest() noexcept;             // 窗口内有书写接触、形状手势
		void NoteDown(double nowMs) noexcept;     // 新 Down：若窗口尚无关注则从此刻重开窗口，并挂起首帧判定
		bool Slow(double nowMs) const noexcept;   // interest && now-start > kSlowWindowMs
		std::string Format(Trigger, double nowMs, const Extras&) const; // 一行文本
	};
	struct Extras { std::size_t maintenanceQueue, postStopPending, missingTiles; std::uint32_t previews; };

	// RAII：window 为空时不读时钟、不做任何事。
	class Scope { Scope(Window*, Section, double (*clock)()); ~Scope(); void End(); };
}
```

- **独占计时**：段可以嵌套（如帧内的画布命令、形状动作），内层进入时外层暂停，时间只记一次；未被任何段覆盖的时间记在 `Other`。这样各段之和等于窗口时长，可以直接看出 1 s 去了哪里。
- 时钟用 `GetQpcTimeMilliseconds`（`Draw3.Diagnostics.cppm`），测试注入假时钟。

## 接入 `DrawingController::Run`

- 状态：在 `ensureReadySyncTiles` 附近声明 `LoopStall::Window loopStall; bool loopStallTracing = false; std::uint64_t loopStallPresents = 0;`。
- 每圈循环开头（`Fatal::Beat` 之后）：
  - `loopStallTracing = Inkeys::Log::ChannelEnabled(Channel::Draw3)`；关闭时以下全部短路。
  - 读 `presentation_.CommittedPresentCount()`，与上次不同即为一次上屏边界：若 `Slow` 则写一行，然后 `Reset`。首帧判定挂起且 Down 后超过 50 ms 时触发类型记 `first-frame`。
  - `NoteIteration`；若 `!active.empty() || shapeUi.editor.gestureActive` 则 `NoteInterest`。
- 段位置（RAII，`continue` 自动结束）：

| 段 | 位置 |
|---|---|
| EnvPump | 环境泵分支（`environmentInProgress() && observer_.environmentPump`） |
| Ingress | `drainIngressBatch`、`tryConsumeOneIngress` 两个 lambda 体内 |
| Commands | `processCanvasCommands` lambda 体内 |
| ShapeActions | `processShapeUiAction`、`drainLocalShapeActions` 体内 |
| Recovery | 可见区恢复块（`if (navigationRefreshed \|\| viewportRefreshPending \|\| viewportRecoveryPending)`） |
| LayerStage | `stageControls`、`stageShapeEditor` 调用处 |
| IdleBudget / IdleMaintenance / IdleOverview / IdleResidency / IdleSave / IdlePostStop | 各自的空闲分支调用处 |
| IdleWait | 空闲 `WaitDequeue` / `WaitForWake`（含激光 Hold 等待与挂起白板的 250 ms 等待） |
| Raster | 帧路径开头（`frameHadActiveContact` 处）到 `geometryCost.Finish()`，用 `std::optional<Scope>` 手动结束 |
| LayerPrepare / LayerWait | `prepareLayerSubmit` 体内；其中 `WaitForWake(frameWakeGeneration, waitMs)` 单独记 LayerWait |
| Present | `geometryCost.Finish()` 之后到本圈结束 |

- Down：在接受新书写接触处（落笔区优先登记之后）调用 `NoteDown(now)`。

## 日志格式

通道 `Channel::Draw3`、模块 `Draw3`，级别 Debug，经 `DiagnosticOutput::Printf({Stream::Output, Channel::Draw3, Module::Draw3}, ...)`：

```
[Draw3Diag][loop-stall] trigger=present gapMs=1148.2 iterations=37 previews=3 maintQueue=812 postStop=0 missing=0 ms{other=.. envPump=.. ingress=.. ... idleWait=..} max{...} calls{...}
```

只写非零段，单行。

## 不做的事

- 不改任何调度、预算、等待或队列行为。
- 不复用 `[Draw3Diag][layers]` 的开关（它依赖日志等级与画布调试板）。
