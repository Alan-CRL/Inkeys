#pragma once

// Timer 与宿主之间唯一的一张表。
// 目标：业务代码不 import Inkeys.UI.Bar，也不直接拿 HWND/ID2D1DeviceContext。
// 现在它是函数指针表；将来若要变成 DLL 插件，把表里每一项换成导出符号即可，上层零改动。
//
// 依赖说明（都是查证过的，不是估计）：
//   BarThemeMaterial.h  header-only，只 include <algorithm> <cmath> <cstdint>，可直接用；
//   Superellipse.Geometry.h  header-only，但内部 radius = min(w,h)/2，只适用于"整颗超椭圆"，
//                            面板 r=20 这种小圆角不能用它，需要带独立圆角参数的版本（见 TODO）。
//   排帧、窗口、设备仍然由宿主提供。

#include <cstdint>

#include "../Bar/Bar.ThemeMaterial.h"

namespace Inkeys::UI::Timer
{
	using Material = BarThemeMaterial::Material;

	// 宿主提供的能力。全部 noexcept，全部在渲染线程外也安全（宿主自己保证）。
	struct HostServices
	{
		// 由 lightWeight（0=深色，1=浅色）解析整套材质；与 Bar 内部同一套 token。
		Material (*resolveMaterial)(double lightWeight) noexcept = nullptr;
		// 等价 Scheduler::Request(Client::TimerPanel)；空闲时调用会制造一帧。
		void (*requestFrame)() noexcept = nullptr;
		// 当前主题的浅色权重（0=深色，1=浅色）。宿主每帧问一次，Bar 上切了立刻跟。
		double (*lightWeight)() noexcept = nullptr;
		// 当前窗口 DPI 缩放；所有布局按 DIP 计算，只有落窗口时才乘它。
		double (*dpiScale)() noexcept = nullptr;
		// 收起/展开要改窗口尺寸；参数是物理像素。
		void (*setWindowBounds)(int x, int y, int width, int height) noexcept = nullptr;
		// 宿主上下文（窗口句柄、Scheduler 指针等），Timer 不解释它。
		void* user = nullptr;

		[[nodiscard]] bool Complete() const noexcept
		{
			return resolveMaterial && requestFrame && dpiScale && setWindowBounds;
		}
	};

	// 圆角超椭圆路径。UI3 面板/chip/列底纹都是"小圆角 + 超椭圆指数"，
	// 用 Inkeys::UI::CreateSuperellipsePath 那个带 cornerRadius 的重载（半径不再写死成 min(w,h)/2）。
	// TODO(render): 路径要缓存到 (w,h,n,r) 键上；禁止每帧新建路径几何。
	struct SuperellipseSpec
	{
		double widthDip = 0.0;
		double heightDip = 0.0;
		double exponent = 4.0;   // n
		double cornerRadiusDip = 8.0;
	};
}
