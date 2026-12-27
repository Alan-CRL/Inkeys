#pragma once

#include <cstdint>
#include <filesystem>
#include <source_location>
#include <span>
#include <string_view>

// 画面对比：把离屏渲染的结果与仓库内的基准图逐像素比较。
// 基准图放在 Tests/visual/<名字>.png；没有基准图时登记为“待审批”，不算失败也不算通过。
namespace Inkeys::Testing
{
	// 重要程度决定谁能批准更新：Major 只有用户能批准，Minor 可由 agent 批准并写明理由。
	enum class Importance { Major, Minor };

	struct VisualOptions
	{
		Importance importance = Importance::Major;
		// 单个像素任一通道的差值不超过它就视为相同，用来吸收不同机器软件渲染的取整差异。
		int tolerance = 2;
		// 允许超出容差的像素数，默认一个也不允许。
		int allowedPixels = 0;
	};

	// 像素为自上而下的 32 位 BGRA（预乘），无行间填充。不一致时在产物目录写出基准、实际、差异三张图。
	bool MatchImage(std::string_view name, unsigned width, unsigned height, std::span<const std::uint8_t> bgra,
		VisualOptions options = {}, std::source_location where = std::source_location::current());

	// 与 MatchImage 相同，实际画面取自一张已经写好的 PNG。
	bool MatchImageFile(std::string_view name, const std::filesystem::path& png,
		VisualOptions options = {}, std::source_location where = std::source_location::current());
}
