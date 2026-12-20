module;

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

export module Inkeys.UI.UI3.SurfaceCapacity;

// 表面（纹理）容量策略：内容范围 bounds 与实际分配的容量分开管理。
// 宽、高两轴各自独立判定与取整，避免一轴收缩时连带另一轴重新取整而来回重建。
export namespace Inkeys::UI::UI3
{
	enum class SurfaceCapacityPolicy : std::uint8_t
	{
		Fit,      // 固定内容：容量 = 内容尺寸。
		Dynamic,  // 动态内容：不够时按 1.25 倍扩，休眠或某轴小于一半时收。
		Viewport, // 视口：动画中按预测包络只扩，末帧收回到内容。
	};

	struct SurfaceCapacityInput
	{
		SIZE current{};      // 已分配容量
		SIZE required{};     // 本帧内容尺寸
		SIZE reserve{};      // Viewport：动画包络尺寸（为空表示无预测）
		SurfaceCapacityPolicy policy = SurfaceCapacityPolicy::Fit;
		bool idle = false;       // 层已休眠
		bool animating = false;  // Viewport：本帧仍在动画
		LONG maxExtent = 0;      // 设备允许的最大纹理边长（0 表示不限）
	};

	inline constexpr LONG SurfaceCapacityStep = 16;
	inline constexpr double SurfaceCapacityGrowth = 1.25;

	namespace SurfaceCapacityDetail
	{
		inline constexpr LONG Limit = (std::numeric_limits<LONG>::max)();

		// 向上取到步长；极端输入饱和到 LONG 上限，不溢出。
		inline LONG RoundUp(double value) noexcept
		{
			if (!(value < double(Limit))) return Limit;
			const double stepped = std::ceil(std::ceil(value) / SurfaceCapacityStep) * SurfaceCapacityStep;
			return stepped < double(Limit) ? LONG(stepped) : Limit;
		}

		inline LONG Axis(LONG current, LONG required, LONG reserve, const SurfaceCapacityInput& input) noexcept
		{
			LONG result = current;
			switch (input.policy)
			{
			case SurfaceCapacityPolicy::Fit:
				result = required;
				break;
			case SurfaceCapacityPolicy::Dynamic:
			{
				// 同一帧内可能解析多次（预绘与提交），规则必须幂等：f(f(x)) == f(x)。
				const LONG headroom = RoundUp(double(required) * SurfaceCapacityGrowth);
				// 休眠时精确贴合，不取整，安定后蓝框与内容一致；从休眠醒来的变大也先贴合，下一帧活动中再留余量。
				if (input.idle) result = required;
				else if (required > current) result = headroom;
				// 与 1.25 倍扩容形成滞回：小于一半才收，收到与扩容相同的余量，避免来回重建。
				else if (std::int64_t(required) * 2 < current && headroom < current) result = headroom;
				break;
			}
			case SurfaceCapacityPolicy::Viewport:
				result = input.animating ? (std::max)({current, required, reserve}) : required;
				break;
			}
			// 余量被设备上限截断时以内容尺寸为准；内容本身超限时交给分配失败路径处理。
			if (input.maxExtent > 0) result = (std::max)((std::min)(result, input.maxExtent), required);
			return (std::max)(result, LONG(1));
		}
	}

	inline SIZE ResolveSurfaceCapacity(const SurfaceCapacityInput& input) noexcept
	{
		if (input.required.cx <= 0 || input.required.cy <= 0) return input.current;
		return {
			SurfaceCapacityDetail::Axis(input.current.cx, input.required.cx, input.reserve.cx, input),
			SurfaceCapacityDetail::Axis(input.current.cy, input.required.cy, input.reserve.cy, input)};
	}

	// D3D11 各特性级别的最大二维纹理边长（WARP 按其报告的特性级别）。
	inline LONG SurfaceCapacityMaxExtent(unsigned featureLevel) noexcept
	{
		if (featureLevel >= 0xb000) return 16384; // D3D_FEATURE_LEVEL_11_0
		if (featureLevel >= 0xa000) return 8192;  // D3D_FEATURE_LEVEL_10_0
		if (featureLevel >= 0x9300) return 4096;  // D3D_FEATURE_LEVEL_9_3
		return featureLevel ? 2048 : 0;
	}
}
