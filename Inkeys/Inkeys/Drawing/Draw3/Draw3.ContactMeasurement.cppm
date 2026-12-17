module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.SpeedEraser.h"
#include "Draw3.RtsStartup.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <windows.h>

export module Inkeys.Drawing.Draw3.contact_measurement;

import Inkeys.Drawing.Draw3.contact_input;

export namespace Inkeys::Drawing::Draw3
{
	// 一次测量样本（C3d）。测量是输入的消费者，不是简化的绘图：不建墨迹、不写历史、不改产品工具。
	struct ContactMeasurementSample
	{
		std::uint32_t tabletContextId = 0;
		std::uint32_t contactId = 0;
		std::uint64_t generation = 0;
		ContactPhase phase = ContactPhase::Down;
		InputDeviceType deviceType = InputDeviceType::Touch;
		bool isInvertedCursor = false;
		SpeedEraser::SourceKind sourceKind = SpeedEraser::SourceKind::Unknown;
		// 位置：测量会话所绑定窗口的客户区物理像素（进程 PerMonitorHighDPIAware；不是 DIP 或 HIMETRIC）。
		PointF position = {};
		// 接触宽高：同一坐标系的物理像素，屏幕水平×竖直；仅 contactAreaUnits == CanvasPixels 时有效，否则为 -1。
		// 像素面积不是物理面积；需要毫米时由调用方按显示标尺换算并标明是否为估算。
		SizeF contactSize = {};
		SpeedEraser::ContactAreaUnits contactAreaUnits = SpeedEraser::ContactAreaUnits::Missing;
		// 采集路径与原始宽高；原始宽高的单位由路径决定（RawContactUnitsOf），未报告时为 -1。
		SpeedEraser::ContactAreaPath contactAreaPath = SpeedEraser::ContactAreaPath::Unknown;
		SizeF rawContactSize = {};
		// 笔压 0..1；设备或后端未报告时为空，不当作 0。
		std::optional<float> pressure;
		std::int64_t qpc = 0;
		std::uint64_t sequence = 0;

		[[nodiscard]] bool ContactSizeValid() const noexcept
		{
			return contactAreaUnits == SpeedEraser::ContactAreaUnits::CanvasPixels &&
				contactSize.width > 0.0f && contactSize.height > 0.0f;
		}
		[[nodiscard]] SpeedEraser::RawContactUnits RawUnits() const noexcept
		{
			return SpeedEraser::RawContactUnitsOf(contactAreaPath);
		}
	};

	// 测量消费者核心：从一个独立的协调器取出接触，转成样本。只依赖协调器，可在无界面测试中直接驱动。
	// 单线程使用：Drain、Discard 必须在同一线程调用（通常是测量宿主的 UI 线程）。
	class ContactMeasurementReader
	{
	public:
		explicit ContactMeasurementReader(ContactInputCoordinator& input) noexcept;
		ContactMeasurementReader(const ContactMeasurementReader&) = delete;
		ContactMeasurementReader& operator=(const ContactMeasurementReader&) = delete;

		// 只接受在此矩形（客户区物理像素）内落下的接触；空表示整个窗口。区外 Down 直接丢弃到终态，不产生样本。
		void SetRegion(std::optional<RECT> region) noexcept;
		void SetIncludeMouse(bool include) noexcept { includeMouse_ = include; }
		// 取出新落下的接触并读取全部活动接触的最新状态，追加到 out。每个接触先给出 Down，
		// 之后只在序号变化时给出 Move，最后给出 Up 或 Cancelled 并回收。Move 是最新值覆盖，中间点可能合并。
		std::size_t Drain(std::vector<ContactMeasurementSample>& out);
		// 不再关心当前活动接触：交给协调器丢弃到终态，不产生样本。
		std::size_t DiscardActive() noexcept;
		// 取消：已落下但尚未读取的接触与活动接触一并丢弃到终态，之后只测量新落下的接触。
		std::size_t DiscardAll() noexcept;
		std::size_t ActiveContacts() const noexcept { return active_.size(); }
		std::uint64_t RejectedOutsideRegion() const noexcept { return rejectedOutsideRegion_; }
		std::uint64_t RejectedByAdmission() const noexcept { return rejectedByAdmission_; }
		void ResetCounters() noexcept { rejectedOutsideRegion_ = rejectedByAdmission_ = 0; }

	private:
		struct Active
		{
			ContactHandle handle;
			std::uint32_t tabletContextId = 0;
			std::uint32_t contactId = 0;
			InputDeviceType deviceType = InputDeviceType::Touch;
			std::uint64_t lastSequence = 0;
		};
		ContactInputCoordinator& input_;
		std::vector<Active> active_;
		std::optional<RECT> region_;
		bool includeMouse_ = true;
		std::uint64_t rejectedOutsideRegion_ = 0;
		std::uint64_t rejectedByAdmission_ = 0;
	};

	struct ContactMeasurementOptions
	{
		// 与产品画布同一套解析规则。要与产品当前实际后端一致，调用方应传入产品配置的输入偏好与大屏模式。
		InputPreference preference = InputPreference::Automatic;
		bool largeScreen = false;
		std::optional<RECT> region;
		// 是否测量鼠标。默认不测：鼠标消息不转给会话，宿主（如 ImGui）照常收到；RTS 报告的鼠标接触也丢弃。
		bool includeMouse = false;
	};

	struct ContactMeasurementStopReport
	{
		std::size_t drainedSamples = 0;   // 停止时排空的样本（含生产者补发的 Cancelled）
		std::size_t cancelledSamples = 0; // 其中以 Cancelled 结束的接触数
		std::size_t discardedContacts = 0; // 仍未到终态、交给协调器丢弃的接触
		// 生产者已证明停产并完成解除附着与重置。为 false 时保持附着与关闭的准入，可再次调用 Stop 重试。
		bool complete = true;
	};

	// 可绑定到调用方窗口的测量会话：自建协调器与输入生产者（RTS 或 WM_POINTER，按产品同一套后端选择与回退），
	// 不启动 Draw3 绘制线程，也不接触产品 Host 的协调器，因此不会向真实画布送出落笔。
	// 线程：Start/Stop/HandleMessage/Drain/Cancel 都在目标窗口的 owner 线程调用。
	class ContactMeasurementSession
	{
	public:
		ContactMeasurementSession();
		~ContactMeasurementSession();
		ContactMeasurementSession(const ContactMeasurementSession&) = delete;
		ContactMeasurementSession& operator=(const ContactMeasurementSession&) = delete;

		// 需先 Stop 才能再次 Start。会话析构、Stop 与 Start 必须在目标窗口 owner 线程（RTS 的 COM 初始化在同一线程配对）。
		bool Start(HWND target, const ContactMeasurementOptions& options = {});
		// 先关准入，再停生产者（在途接触收到 Cancelled），排空并回收后重置协调器。
		// 停产未证明时不重置、不解除附着，返回 complete=false，可重试。目标窗口收到 WM_DESTROY 时会自动调用。
		ContactMeasurementStopReport Stop() noexcept;
		// 失焦或取消（宿主在 WM_KILLFOCUS、关闭测量区等时调用）：已落下的接触全部丢弃到终态，后端保留。
		void Cancel() noexcept;
		bool Active() const noexcept;
		HostInputMode Backend() const noexcept;
		void SetRegion(std::optional<RECT> region) noexcept;
		std::size_t Drain(std::vector<ContactMeasurementSample>& out);
		// 目标窗口过程先交给会话：只处理输入相关消息（指针、鼠标、捕获、显示变化等），返回 true 表示已消费。
		// 宿主可以只在需要测量时转发（例如指针在测量区内）。窗口管理消息不在此处理。
		// includeMouse 为真时，宿主不得在会话转发的鼠标处理内部同步销毁窗口（例如在 WM_CAPTURECHANGED 中）：
		// 此时 owner 无法证明鼠标生产者停产，WM_DESTROY 触发的 Stop 只能返回 complete=false。
		bool HandleMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result);

		// 仅自检使用：直接向本会话的协调器发布合成接触，验证读取、注销与排空，不需要真实设备。
		ContactInputCoordinator* CoordinatorForTesting() noexcept;

	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};

	int RunContactMeasurementSelfTest() noexcept;
}
