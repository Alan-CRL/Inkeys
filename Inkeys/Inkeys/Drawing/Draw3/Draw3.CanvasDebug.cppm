module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <windows.h>

export module Inkeys.Drawing.Draw3.canvas_debug;

// 画布调试覆盖层的纯 CPU 部分：采样、0.5s 快照、帧率曲线、接触表和标记几何，
// 并把背景板/标记标签栅格化为预乘 BGRA 位图。不依赖 D3D；GPU 上传与合成由 InkRenderer 完成。
export namespace Inkeys::Drawing::Draw3::CanvasDebug
{
	inline constexpr std::size_t kMaxContacts = 10;
	inline constexpr std::size_t kChartSamples = 120; // 0.5s 一个样本，共 60 秒。
	inline constexpr double kSnapshotIntervalMs = 500.0;
	inline constexpr double kContactValueRefreshMs = 100.0; // 接触行数值最多 10Hz 重绘。
	inline constexpr double kContactLingerMs = 1000.0;      // 抬起后保留的时间。

	enum class ContactKind : std::uint8_t { Touch, Pen, PenEraser, MouseLeft, MouseRight };
	// 输入通路：与 Host 的 HostInputMode 数值一致（0 未知/不可用，1 RTS 扩展属性，2 RTS 基础 X/Y，3 Win32 鼠标兼容，4 WM_POINTER）。
	enum class InputPath : std::uint8_t { Unknown = 0, RtsExtended = 1, RtsBasicXY = 2, Win32Mouse = 3, Pointer = 4 };
	// 接触生命周期阶段，与 ContactPhase 同序（Unknown 表示尚无快照）。
	enum class ContactStage : std::uint8_t { Unknown, Down, Move, Up, Cancelled };
	// 设备来源分类，与 SpeedEraser::SourceKind 同序，但本单元不依赖它。
	enum class SourceClass : std::uint8_t { Unknown, Mouse, ExternalPen, IntegratedPen, Touch, TouchPad };

	// 绘制线程读取到的单个接触最新状态；负值表示未知。
	struct ContactSample
	{
		std::uint64_t key = 0;
		ContactKind kind = ContactKind::Touch;
		bool terminal = false; // 已观察到 Up/Cancelled。
		float x = 0.0f;
		float y = 0.0f;
		float pressure = -1.0f;
		float tilt = -1.0f;        // 弧度，自竖直方向（高度角 = 90° - 倾斜）
		float orientation = -1.0f; // 弧度（方位角 = 360° - 方向）
		// RTS 输入编号（tablet context id / cursor id）；鼠标兼容通路没有，hasRtsIds=false。
		bool hasRtsIds = false;
		std::uint32_t contactId = 0;         // RTS cursor/stylus id（cid）
		// 断触续接：这条笔画接续自上一个接触时，为上一个接触的 cid；不是续接为 0。
		std::uint32_t previousContactId = 0;
		InputPath path = InputPath::Unknown;
		SourceClass source = SourceClass::Unknown;
		ContactStage stage = ContactStage::Unknown;
		// 接触记录的发布序号（每次发布 +2，奇数表示正在写入）；这里存 序号/2 = 已发布次数。
		std::uint64_t publishCount = 0;
		// 输入到上屏延迟（毫秒）：快照时间戳到承载它的那一帧 Present 返回；由 Overlay 测得，负值未知。
		float latencyMs = -1.0f;
		// 输入时间戳（QPC）；0 表示未知。速度由 Overlay 根据相邻快照测得，调用方不需要填写。
		std::int64_t qpc = 0;
		float speedPxPerSec = -1.0f; // 负值=尚无足够样本
		float speedCmPerSec = -1.0f; // 负值=未知（无可信 EDID 或无样本）
		float areaWidthPx = -1.0f;
		float areaHeightPx = -1.0f;
		// 与手掌橡皮实际判定同源的阈值（px²）；<=0 表示该接触不可能被识别为手掌。
		float palmThresholdAreaPx = 0.0f;
		// 可信物理标尺 cm/px；<=0 表示没有可信 EDID。
		float cmPerPixelX = 0.0f;
		float cmPerPixelY = 0.0f;
	};

	// 供渲染器绘制的单个可视化标记；数组下标同时是标签位图 slot。
	struct MarkerView
	{
		bool active = false;
		float x = 0.0f;
		float y = 0.0f;
		float dotRadius = 0.0f;
		float ringRadius = 0.0f;
		float ringStroke = 0.0f;
		bool hasBox = false;
		float boxLeft = 0.0f, boxTop = 0.0f, boxRight = 0.0f, boxBottom = 0.0f;
		float boxStroke = 0.0f;
		bool solidBox = false;
		bool hasLabel = false;
		int labelX = 0, labelY = 0, labelWidth = 0, labelHeight = 0;
		std::uint32_t labelRevision = 0; // 标签位图内容版本，用于判断是否需要脏化。
		RECT bounds = {};
	};

	struct FrameParams
	{
		double nowMs = 0.0;
		int canvasWidth = 0;
		int canvasHeight = 0;
		float dpiScale = 1.0f;
		double targetFps = 60.0;
		bool markers = false; // 可视化模式：生成标记。
		InputPath inputPath = InputPath::Unknown; // 当前整体输入通路，显示在性能区。
	};

	// 最近一次 0.5s 结算的快照，仅供测试和诊断读取。
	struct PerformanceSnapshot
	{
		double fps = 0.0;          // 渲染帧率：落进新 DWM 合成周期的提交帧数 / 窗口时长
		double unlimitedFps = 0.0; // 无限制渲染帧率：渲染帧数 / 无限制渲染耗时之和
		double loadPercent = 0.0;  // 平均无限制渲染耗时 / 画布帧间隔
		double cpuPercent = 0.0;
		std::size_t chartCount = 0;
		double computeFps = 0.0;   // 计算帧率：按帧率推进的帧循环数 / 窗口时长
		int displayMinHz = 0;      // 窗口内测得的显示器刷新率范围，0 = 未测到
		int displayMaxHz = 0;
	};

	class Overlay
	{
	public:
		Overlay();

		// 接触采样：每个绘制迭代先 Begin，再对每个活动接触 Observe。
		void BeginContacts() noexcept;
		void ObserveContact(const ContactSample& sample) noexcept;

		// 结算计时、接触表与标记，必要时重绘板子位图。返回本迭代需要并入 frameDirty 的矩形
		// （板子/标记的上一次与当前范围并集）；无变化时为空矩形。
		RECT Update(const FrameParams& params, bool* separateMarkerDamage = nullptr);

		// 每轮帧循环结算一次（绘制线程在下一轮开始时调用，口径与设备性能看板一致）：
		// rendered = 有脏区且 Present 成功（调试自刷新帧为 false）；displayed = 提交落进新的 DWM 合成周期；
		// paced = 本轮以帧率截止等待结束（计算帧）；costMs = 无限制渲染耗时；displayHz = 测得的刷新率，0 = 未知。
		void OnFrame(double costMs, bool rendered, bool displayed, bool paced, int displayHz) noexcept;
		// 承载最新输入的那一帧 Present 返回之后调用（QPC 计数）；每个新输入快照只结算一次延迟。
		void OnPresented(std::int64_t nowQpc) noexcept;
		bool ContactLatency(std::uint64_t key, float& milliseconds) const noexcept;

		// 距离下一次必须更新的毫秒数；没有挂起工作时返回负值。
		double MillisecondsUntilNextUpdate(double nowMs) const noexcept;

		// 板子：位图位于容量位图左上角，行距为 PlateCapacityWidth() 像素。
		bool PlateVisible() const noexcept { return plateWidth_ > 0 && plateHeight_ > 0; }
		RECT PlateRect() const noexcept { return plateRect_; }
		int PlateWidth() const noexcept { return plateWidth_; }
		int PlateHeight() const noexcept { return plateHeight_; }
		int PlateCapacityWidth() const noexcept { return capacityWidth_; }
		int PlateCapacityHeight() const noexcept { return capacityHeight_; }
		const std::uint32_t* PlatePixels() const noexcept { return plate_.data(); }
		// 位图自上次调用后重绘过则返回 true（需要重新上传）。
		bool ConsumePlateUpload() noexcept;

		// 标记。
		std::span<const MarkerView> Markers() const noexcept { return { markers_.data(), markers_.size() }; }
		// 当前全部有效标记的 bounds 并集（已裁剪到画布）；无标记为空矩形。
		RECT MarkerBounds() const noexcept { return markerBounds_; }
		int LabelTileWidth() const noexcept { return labelTileWidth_; }
		int LabelTileHeight() const noexcept { return labelTileHeight_; }
		const std::uint32_t* LabelPixels(std::size_t slot) const noexcept;
		// 标签位图重绘过则返回 true，并给出需要上传的左上角区域尺寸。
		bool ConsumeLabelUpload(std::size_t slot, int& width, int& height) noexcept;

		PerformanceSnapshot Performance() const noexcept
		{
			return { fps_, unlimitedFps_, loadPercent_, cpuPercent_, chartCount_, computeFps_, displayMinHz_, displayMaxHz_ };
		}
		// 读取指定接触当前的测得速度（供测试/诊断）；找不到接触返回 false，未知值为负。
		bool ContactSpeed(std::uint64_t key, float& pxPerSec, float& cmPerSec) const noexcept;
		int GlyphCellWidth() const noexcept { return atlas_.cellWidth; }
		int GlyphCellHeight() const noexcept { return atlas_.cellHeight; }

		// GPU 资源重建后调用：强制重新上传板子与全部标签并脏化板子区域。
		void MarkGpuStale() noexcept;
		// 关闭时用于清除残影：当前板子矩形与已提交标记范围的并集。
		RECT VisibleBounds() const noexcept;

	private:
		struct GlyphAtlas
		{
			float dpi = 0.0f;
			int cellWidth = 0;
			int cellHeight = 0;
			std::vector<std::uint8_t> coverage; // 95 个 ASCII 字符，每个 cellWidth*cellHeight。
		};

		struct Slot
		{
			bool used = false;
			bool seen = false;
			bool terminal = false;
			std::uint32_t order = 0;
			double terminalMs = 0.0;
			ContactSample sample = {};
			ContactSample rasterized = {}; // 上次写入板子位图的值，用于判断数值是否变化。
			std::vector<std::uint32_t> label;
			bool labelValid = false;
			int labelKey[6] = {};
			int labelWidth = 0;
			int labelHeight = 0;
			bool labelUpload = false;
			std::uint32_t labelRevision = 0;
			// 速度：用相邻输入快照的坐标差和 QPC 差测得，指数平滑；Update 负责停止输入后的衰减。
			std::int64_t speedQpc = 0;
			float speedAnchorX = 0.0f;
			float speedAnchorY = 0.0f;
			float speedPx = -1.0f;
			float speedCm = -1.0f;
			bool speedAdvanced = false;
			double speedAdvanceMs = 0.0;
			std::int64_t latencyQpc = 0;
			float latencyMs = -1.0f;
		};

		void BuildAtlas(float dpiScale);
		void SettleSnapshot(double nowMs, double targetFps);
		void RasterizePlate();
		void UpdateMarkers(const FrameParams& params);
		void RasterizeLabel(Slot& slot, const MarkerView& view);

		GlyphAtlas atlas_;
		float dpiScale_ = 0.0f;
		int canvasWidth_ = 0;
		int canvasHeight_ = 0;

		// 性能窗口与快照。
		bool perfStarted_ = false;
		double windowStartMs_ = 0.0;
		std::uint64_t frameCount_ = 0;     // 渲染帧
		std::uint64_t displayedCount_ = 0; // 落进新 DWM 合成周期的帧
		std::uint64_t computeCount_ = 0;   // 按帧率推进的帧循环
		double costSumMs_ = 0.0;
		int windowDisplayMinHz_ = 0;
		int windowDisplayMaxHz_ = 0;
		double fps_ = 0.0;
		double computeFps_ = 0.0;
		double unlimitedFps_ = 0.0;
		double loadPercent_ = 0.0;
		int displayMinHz_ = 0;
		int displayMaxHz_ = 0;
		double cpuPercent_ = 0.0;
		std::array<float, kChartSamples> chart_ = {};
		std::size_t chartCount_ = 0;
		std::uint64_t previousCpu100ns_ = 0;
		double previousCpuWallMs_ = 0.0;
		bool cpuBaselineValid_ = false;
		int processorCount_ = 1;
		double qpcFrequency_ = 1.0;
		InputPath shownInputPath_ = InputPath::Unknown;
		InputPath inputPath_ = InputPath::Unknown;
		bool perfDirty_ = false;
		// 上次绘制到板子上的性能文本与曲线；仅显示内容变化时才重绘，静止画布无多余脏区。
		std::array<long, 7> shownPerf_ = {};
		std::array<float, kChartSamples> shownChart_ = {};
		std::size_t shownChartCount_ = 0;

		// 接触表。
		std::array<Slot, kMaxContacts> slots_ = {};
		std::uint32_t orderCounter_ = 0;
		bool rowsStructureDirty_ = false;
		bool rowValuesDirty_ = false;
		double lastRowRasterMs_ = 0.0;

		// 板子。
		std::vector<std::uint32_t> plate_;
		int capacityWidth_ = 0;
		int capacityHeight_ = 0;
		int plateWidth_ = 0;
		int plateHeight_ = 0;
		RECT plateRect_ = {};
		RECT committedPlateRect_ = {};
		bool plateUpload_ = false;
		bool gpuStale_ = false;

		// 标记。
		std::array<MarkerView, kMaxContacts> markers_ = {};
		std::array<MarkerView, kMaxContacts> committedMarkers_ = {};
		RECT markerBounds_ = {};
		RECT committedMarkerBounds_ = {};
		int labelTileWidth_ = 0;
		int labelTileHeight_ = 0;
	};

	// 帧脏区统计（阶段 C1 诊断）：只记录、不改变脏区。约每秒给出一份汇总，
	// 用来比较“单个外接矩形”与“相交才合并的多个区域”的面积差距。
	struct DirtyStatsSummary
	{
		std::uint32_t frames = 0;        // 有脏区且未强制整屏的帧
		std::uint32_t fullFrames = 0;    // 强制整屏的帧（不计入下面的面积）
		std::uint32_t multiFrames = 0;   // 区域数不少于 2 的帧
		std::uint32_t untracked = 0;     // 脏区被未登记的路径扩大的次数（按外接矩形保守计入）
		std::uint32_t overflow = 0;      // 单帧来源超过容量的次数
		std::uint32_t regionsMax = 0;
		double rawAvg = 0.0;             // 平均每帧来源矩形数
		double regionsAvg = 0.0;         // 平均每帧区域数
		double boundsPercent = 0.0;      // 外接矩形面积占画布的平均百分比
		double regionPercent = 0.0;      // 区域面积之和占画布的平均百分比
		double multiBoundsPercent = 0.0; // 同上，只统计多区域帧
		double multiRegionPercent = 0.0;
	};

	class DirtyStatsProbe
	{
	public:
		void BeginFrame(bool enabled) noexcept;
		bool Enabled() const noexcept { return enabled_; }
		// 在矩形并入帧脏区之前调用；frameDirty 为并入前的值。
		void Add(const RECT& frameDirty, const RECT& rect) noexcept;
		// 帧脏区被未登记的路径扩大时，按当前外接矩形保守计入一个来源。
		void Reconcile(const RECT& frameDirty) noexcept;
		// 调试覆盖层自身并入的范围不计入统计，只同步镜像。
		void Resync(const RECT& frameDirty) noexcept { mirror_ = frameDirty; }
		// 帧脏区定稿后调用；窗口满一秒且有数据时填充 summary 并返回 true。
		bool EndFrame(bool forcedFull, int canvasWidth, int canvasHeight,
			std::uint64_t nowMs, DirtyStatsSummary& summary) noexcept;

	private:
		static constexpr std::size_t kCapacity = 64;
		std::array<RECT, kCapacity> rects_ = {};
		std::size_t count_ = 0;
		RECT mirror_ = {};
		bool enabled_ = false;
		std::uint64_t windowStartMs_ = 0;
		DirtyStatsSummary window_ = {};
		double rawSum_ = 0.0, regionsSum_ = 0.0;
		double boundsSum_ = 0.0, regionSum_ = 0.0;
		double multiBoundsSum_ = 0.0, multiRegionSum_ = 0.0;
	};

	// 纯函数，便于离屏测试直接断言（无 GDI/D3D 依赖）。
	// 手掌框是否应显示为实线：阈值有效且面积大于阈值，且宽高比不超过手掌识别使用的 3.5。
	bool ShouldShowSolidAreaBox(float areaWidthPx, float areaHeightPx,
		float palmThresholdAreaPx) noexcept;
	// 预乘 BGRA 像素下 src-over（颜色为非预乘 RGB，alpha 0..255），供测试与栅格化共用。
	std::uint32_t BlendPremultipliedOver(std::uint32_t destination,
		std::uint8_t red, std::uint8_t green, std::uint8_t blue, std::uint32_t alpha) noexcept;
}
