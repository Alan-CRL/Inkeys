module;

#include "../../Business/PenWidthPolicy.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <string_view>

export module Inkeys.UI.Bar.I18nFormat;

export namespace Inkeys::UI::Bar::Detail
{
	[[nodiscard]] inline std::wstring FormatThicknessText(
		std::wstring_view format, int thickness)
	{
		try
		{
			return std::vformat(format, std::make_wformat_args(thickness));
		}
		catch (const std::format_error&)
		{
			// 本地化格式串损坏时仍保留数值，避免异常逃逸到渲染线程。
			return std::to_wstring(thickness);
		}
	}

	[[nodiscard]] inline std::wstring FormatWidthDipNumber(double widthDip)
	{
		using namespace Inkeys::Business::PenWidth;
		const double safeDip = IsValidDip(widthDip) ? widthDip : 1.0;
		const auto displayed = RoundPositiveCanvasPx(safeDip);
		// 整数仅用于展示，不回写业务粗细；有效的小于 1 DIP 值仍显示 1。
		return std::to_wstring(displayed);
	}

	[[nodiscard]] inline std::wstring FormatWidthDipText(
		std::wstring_view format, double widthDip)
	{
		const auto number = FormatWidthDipNumber(widthDip);
		try
		{
			return std::vformat(format, std::make_wformat_args(number));
		}
		catch (const std::format_error&)
		{
			return number;
		}
	}

	// 粗细读数：一位小数，整数省去 .0（12.8 / 16）；只用于展示，不回写业务粗细。
	[[nodiscard]] inline std::wstring FormatWidthDipDecimal(double widthDip)
	{
		using namespace Inkeys::Business::PenWidth;
		const double safeDip = IsValidDip(widthDip) ? (std::min)(widthDip, MaximumDip) : 1.0;
		const long long tenths = (std::max)(1LL, std::llround(safeDip * 10.0));
		if (tenths % 10 == 0) return std::to_wstring(tenths / 10);
		return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10);
	}

	[[nodiscard]] inline std::wstring FormatWidthDipDecimalText(
		std::wstring_view format, double widthDip)
	{
		const auto number = FormatWidthDipDecimal(widthDip);
		try
		{
			return std::vformat(format, std::make_wformat_args(number));
		}
		catch (const std::format_error&)
		{
			return number;
		}
	}

	[[nodiscard]] inline double StepFineDialDip(
		double originDip, double requestedDip, double minimum, double maximum)
	{
		using namespace Inkeys::Business::PenWidth;
		if (!IsValidDip(originDip)) return 1.0;
		if (!std::isfinite(requestedDip) || !IsValidDip(minimum)
			|| !IsValidDip(maximum) || minimum > maximum) return QuantizeDip(originDip);
		// 起点先落到 0.1 DIP 网格，再按 0.1 步进；刻度与指针因此始终对齐。
		const double origin = QuantizeDip(originDip);
		// 在十分位单位上求差：起点十分位是整数，避免 1.85-1.9 这类减法误差让半步正反不对称。
		const double delta = requestedDip * 10.0 - std::round(origin * 10.0);
		// 步数按绝对值半步向上，正反拨动对称。
		const double steps = std::copysign(std::floor(std::abs(delta) + 0.5), delta);
		return (std::clamp)(QuantizeDip(origin + steps * WidthStepDip), minimum, maximum);
	}

	[[nodiscard]] inline std::wstring FormatFrameRateText(
		std::wstring_view format, double actualFramesPerSecond,
		double unlimitedFramesPerSecond, std::wstring_view fallback)
	{
		try
		{
			return std::vformat(format, std::make_wformat_args(
				actualFramesPerSecond, unlimitedFramesPerSecond));
		}
		catch (const std::format_error&)
		{
			return std::wstring(fallback);
		}
	}
}
