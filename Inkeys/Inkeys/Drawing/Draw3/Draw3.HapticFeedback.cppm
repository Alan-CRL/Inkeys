module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <cstdint>
#include <memory>

export module Inkeys.Drawing.Draw3.haptic_feedback;

export namespace Inkeys::Drawing::Draw3
{
	// 后端默认可用；绘制/按钮偏好由 Host 独立门禁控制。
	inline constexpr bool kPenHapticFeedbackDefaultEnabled = true;
	// 负值表示不覆盖 Windows/设备的触觉强度设置。
	inline constexpr double kSystemDefaultHapticIntensity = -1.0;
	// 按钮使用轻量单次 Click；不覆盖书写时的系统强度。
	inline constexpr double kButtonHapticIntensity = 0.5;

	// 预留给 RTS 书写反馈的连续触觉波形，数值对应 HID usage ID。
	enum class HapticContinuousFeedback : uint16_t
	{
		InkContinuous = 0x100B,
		PencilContinuous = 0x100C,
		MarkerContinuous = 0x100D,
		ChiselMarkerContinuous = 0x100E,
		BrushContinuous = 0x100F,
		EraserContinuous = 0x1010,
		GalaxyPenContinuous = 0x1011
	};

	// 预留给 UI/关键操作反馈的离散触觉波形，数值对应 HID usage ID。
	enum class HapticDiscreteFeedback : uint16_t
	{
		Click = 0x1003,
		Press = 0x1006,
		Release = 0x1007,
		Hover = 0x1008,
		Success = 0x1009,
		Error = 0x100A,
		Collide = 0x1012,
		Align = 0x1013,
		Step = 0x1014,
		Grow = 0x1015
	};

	enum class HapticToolFeedback : uint32_t
	{
		Pen,
		Highlighter,
		Eraser
	};

	// 按当前工具选择连续书写触觉波形。
	HapticContinuousFeedback ResolveContinuousHapticFeedback(HapticToolFeedback tool) noexcept;
	// 可选连续波形统一回退到触觉笔必需支持的 InkContinuous。
	HapticContinuousFeedback FallbackContinuousHapticFeedback(
		HapticContinuousFeedback feedback) noexcept;
	// 可选离散波形统一回退到最基础的 Click。
	HapticDiscreteFeedback FallbackDiscreteHapticFeedback(
		HapticDiscreteFeedback feedback) noexcept;

#if defined(DRAW3_HAPTIC_TESTING)
	int RunPenHapticBackendTests();
#endif

	struct PenHapticFeedbackImpl;

	// 触觉后端接口：生产为 PenHapticFeedback；轨迹自检注入录制后端，按同一签名记录命令。
	class IHapticBackend
	{
	public:
		virtual ~IHapticBackend() = default;
		virtual bool Initialize() noexcept = 0;
		virtual void Shutdown() noexcept = 0;
		virtual void SetEnabled(bool enabled) noexcept = 0;
		virtual void LogDiagnosticsSnapshot() noexcept = 0;
		virtual bool AttachPointerId(uint32_t pointerId) noexcept = 0;
		virtual void DetachPointer() noexcept = 0;
		virtual bool PlayDiscrete(HapticDiscreteFeedback feedback,
			double intensity = kSystemDefaultHapticIntensity) noexcept = 0;
		virtual bool TickContinuous(HapticContinuousFeedback feedback,
			double intensity = kSystemDefaultHapticIntensity) noexcept = 0;
		virtual void StopFeedback() noexcept = 0;
	};

	// 动态探测 WinRT 触觉能力；不可用时所有公开方法都是 no-op。
	class PenHapticFeedback final : public IHapticBackend
	{
	public:
		explicit PenHapticFeedback(bool allowInputManagerFallback = true) noexcept;
		~PenHapticFeedback() override;
		PenHapticFeedback(const PenHapticFeedback&) = delete;
		PenHapticFeedback& operator=(const PenHapticFeedback&) = delete;

		bool Initialize() noexcept override;
		void Shutdown() noexcept override;
		void SetEnabled(bool enabled) noexcept override;
		bool IsEnabled() const noexcept;
		bool IsAvailable() const noexcept;
		void LogDiagnosticsSnapshot() noexcept override;
		bool AttachPointerId(uint32_t pointerId) noexcept override;
		void DetachPointer() noexcept override;
		bool PlayDiscrete(HapticDiscreteFeedback feedback,
			double intensity = kSystemDefaultHapticIntensity) noexcept override;
		bool TickContinuous(HapticContinuousFeedback feedback,
			double intensity = kSystemDefaultHapticIntensity) noexcept override;
		void StopFeedback() noexcept override;

	private:
		std::unique_ptr<PenHapticFeedbackImpl> impl_;
	};
}
