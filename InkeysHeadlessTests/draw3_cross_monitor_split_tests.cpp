#include "../Inkeys/Inkeys/Drawing/Draw3/Draw3.CrossMonitorSplit.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

namespace
{
	using namespace Inkeys::Drawing::Draw3;
	using Point = CrossMonitorPoint;
	using Rect = CrossMonitorRect;
	using Pieces = std::vector<CrossMonitorPiece>;

	constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
	constexpr float kInf = std::numeric_limits<float>::infinity();

	Pieces Split(const std::vector<Point>& points, const std::vector<Rect>& monitors)
	{
		return SplitStrokeByMonitors(points, monitors);
	}

	bool SameBits(const Point& a, const Point& b)
	{
		return std::bit_cast<std::uint32_t>(a.x) == std::bit_cast<std::uint32_t>(b.x) &&
			std::bit_cast<std::uint32_t>(a.y) == std::bit_cast<std::uint32_t>(b.y) &&
			std::bit_cast<std::uint32_t>(a.width) == std::bit_cast<std::uint32_t>(b.width);
	}

	bool SameBits(const std::vector<Point>& actual, const std::vector<Point>& expected)
	{
		if (actual.size() != expected.size()) return false;
		for (std::size_t index = 0; index < actual.size(); ++index)
			if (!SameBits(actual[index], expected[index])) return false;
		return true;
	}

	bool Near(const std::vector<Point>& actual, const std::vector<Point>& expected, float tolerance = 1e-3f)
	{
		if (actual.size() != expected.size()) return false;
		for (std::size_t index = 0; index < actual.size(); ++index)
		{
			const Point& a = actual[index];
			const Point& e = expected[index];
			if (std::abs(a.x - e.x) > tolerance || std::abs(a.y - e.y) > tolerance || std::abs(a.width - e.width) > tolerance)
				return false;
		}
		return true;
	}

	// 第 index 段归 monitor 屏，点列（含外延）与预期一致。
	bool PieceIs(const Pieces& pieces, std::size_t index, std::size_t monitor, const std::vector<Point>& expected)
	{
		return index < pieces.size() && pieces[index].monitor == monitor && Near(pieces[index].points, expected);
	}

	double PathLength(const std::vector<Point>& points, std::size_t first, std::size_t last)
	{
		double length = 0.0;
		for (std::size_t index = first; index < last && index + 1 < points.size(); ++index)
			length += std::hypot(static_cast<double>(points[index + 1].x) - points[index].x,
				static_cast<double>(points[index + 1].y) - points[index].y);
		return length;
	}
}

// 多屏 7：抬笔按屏拆段（交点插值、接缝外延、空隙丢弃、半开归属、非有限点）的纯函数测试。
int RunDraw3CrossMonitorSplitTests()
{
	int checks = 0;
	int failures = 0;
	const auto check = [&checks, &failures](bool condition, const char* name)
	{
		++checks;
		if (condition) return;
		std::cerr << "[CrossMonitorSplit] failed: " << name << '\n';
		++failures;
	};

	// 单屏：原样返回（逐位不变，含 -0.0 与边界点）。
	{
		const std::vector<Rect> single{ { 0, 0, 1920, 1080, 7 } };
		const std::vector<Point> stroke{ { 10.25f, 20.5f, 3.0f }, { 0.0f, 0.0f, 2.5f }, { 1919.75f, 1079.5f, 4.0f },
			{ -0.0f, 500.0f, 1.0f }, { 960.125f, 540.0625f, 0.0f } };
		const auto pieces = Split(stroke, single);
		check(pieces.size() == 1 && pieces[0].monitor == 0 && SameBits(pieces[0].points, stroke),
			"a stroke inside one monitor is returned bit-identical");
		const std::vector<Rect> pair{ { 0, 0, 1920, 1080, 1 }, { -1280, 0, 0, 1024, 2 } };
		const std::vector<Point> left{ { -1000.5f, 100.25f, 2.0f }, { -1.0f, 1023.0f, 6.0f }, { -1280.0f, 0.0f, 3.0f } };
		const auto leftPieces = Split(left, pair);
		check(leftPieces.size() == 1 && leftPieces[0].monitor == 1 && SameBits(leftPieces[0].points, left),
			"a stroke inside a negative-coordinate monitor keeps its points and monitor index");
		const std::vector<Point> tap{ { 5, 5, 2 }, { 5, 5, 2 }, { 5, 5, 2 } };
		const auto tapPieces = Split(tap, pair);
		check(tapPieces.size() == 1 && tapPieces[0].monitor == 0 && SameBits(tapPieces[0].points, tap),
			"a zero-length tap stays one piece");
	}

	// 水平跨屏（负坐标屏 → 主屏）：交点宽度插值，外延 ceil(宽/2)+1 沿路径量取。
	{
		const std::vector<Rect> monitors{ { -100, 0, 0, 100, 1 }, { 0, 0, 100, 100, 2 } };
		const std::vector<Point> stroke{ { -50, 50, 3 }, { 50, 50, 7 } };
		const auto pieces = Split(stroke, monitors);
		check(pieces.size() == 2, "a horizontal crossing gives two pieces");
		check(PieceIs(pieces, 0, 0, { { -50, 50, 3 }, { 0, 50, 5 }, { 4, 50, 5.16f } }),
			"the leaving piece ends with the boundary point and a ceil(5/2)+1 overhang");
		check(PieceIs(pieces, 1, 1, { { -4, 50, 4.84f }, { 0, 50, 5 }, { 50, 50, 7 } }),
			"the entering piece starts with the overhang and widths are interpolated");
		check(pieces.size() == 2 && SameBits(pieces[0].points.front(), stroke[0]) && SameBits(pieces[1].points.back(), stroke[1]),
			"the true stroke ends keep their original bits");
		check(pieces.size() == 2 && std::abs(PathLength(pieces[0].points, 1, 2) - 4.0) < 1e-4 &&
			std::abs(PathLength(pieces[1].points, 0, 1) - 4.0) < 1e-4, "the overhang length is measured along the path");

		const std::vector<Point> bend{ { -10, 50, 4 }, { 2, 50, 4 }, { 2, 60, 4 } };
		const auto bent = Split(bend, monitors);
		check(bent.size() == 2 && PieceIs(bent, 0, 0, { { -10, 50, 4 }, { 0, 50, 4 }, { 2, 50, 4 }, { 2, 51, 4 } }) &&
			SameBits(bent[0].points[2], bend[1]), "the overhang follows the original path around a vertex and keeps it");
		check(PieceIs(bent, 1, 1, { { -3, 50, 4 }, { 0, 50, 4 }, { 2, 50, 4 }, { 2, 60, 4 } }),
			"the entering piece overhangs backward by ceil(4/2)+1");
	}

	// 斜向跨屏，以及穿过四屏公共角（只碰到角的两块屏不成段）。
	{
		const std::vector<Rect> monitors{ { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 } };
		const auto pieces = Split({ { 40, 20, 2 }, { 160, 80, 2 } }, monitors);
		const float ux = 2.0f * 0.894427191f, uy = 2.0f * 0.447213595f;
		check(pieces.size() == 2 && PieceIs(pieces, 0, 0, { { 40, 20, 2 }, { 100, 50, 2 }, { 100 + ux, 50 + uy, 2 } }) &&
			PieceIs(pieces, 1, 1, { { 100 - ux, 50 - uy, 2 }, { 100, 50, 2 }, { 160, 80, 2 } }),
			"a diagonal crossing cuts at the boundary intersection and overhangs along the stroke direction");

		const std::vector<Rect> grid{ { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 }, { 0, 100, 100, 200, 3 },
			{ 100, 100, 200, 200, 4 } };
		const auto corner = Split({ { 50, 50, 2 }, { 150, 150, 2 } }, grid);
		const float d = 1.41421356f;
		check(corner.size() == 2 && PieceIs(corner, 0, 0, { { 50, 50, 2 }, { 100, 100, 2 }, { 100 + d, 100 + d, 2 } }) &&
			PieceIs(corner, 1, 3, { { 100 - d, 100 - d, 2 }, { 100, 100, 2 }, { 150, 150, 2 } }),
			"a diagonal through a four-monitor corner skips the two monitors it only touches");
	}

	// 往返跨屏：再次进入同一屏得到新段；短暂越界时外延在重新进入处截止。
	{
		const std::vector<Rect> monitors{ { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 } };
		const auto pieces = Split({ { 50, 50, 2 }, { 150, 50, 2 }, { 150, 60, 2 }, { 50, 60, 2 } }, monitors);
		check(pieces.size() == 3 && PieceIs(pieces, 0, 0, { { 50, 50, 2 }, { 100, 50, 2 }, { 102, 50, 2 } }) &&
			PieceIs(pieces, 1, 1, { { 98, 50, 2 }, { 100, 50, 2 }, { 150, 50, 2 }, { 150, 60, 2 }, { 100, 60, 2 }, { 98, 60, 2 } }) &&
			PieceIs(pieces, 2, 0, { { 102, 60, 2 }, { 100, 60, 2 }, { 50, 60, 2 } }),
			"re-entering a monitor starts a new piece");

		const auto poked = Split({ { 50, 50, 6 }, { 101, 50, 6 }, { 101, 51, 6 }, { 50, 51, 6 } }, monitors);
		check(poked.size() == 3 &&
			PieceIs(poked, 0, 0, { { 50, 50, 6 }, { 100, 50, 6 }, { 101, 50, 6 }, { 101, 51, 6 }, { 100, 51, 6 } }) &&
			PieceIs(poked, 1, 1, { { 96, 50, 6 }, { 100, 50, 6 }, { 101, 50, 6 }, { 101, 51, 6 }, { 100, 51, 6 }, { 96, 51, 6 } }) &&
			PieceIs(poked, 2, 0, { { 100, 50, 6 }, { 101, 50, 6 }, { 101, 51, 6 }, { 100, 51, 6 }, { 50, 51, 6 } }),
			"overhangs stop where the stroke re-enters the same monitor");
	}

	// 屏间空隙：空隙中的部分丢弃，外延仍伸入空隙。
	{
		const std::vector<Rect> monitors{ { 0, 0, 100, 100, 1 }, { 200, 0, 300, 100, 2 } };
		const auto across = Split({ { 50, 50, 2 }, { 250, 50, 2 } }, monitors);
		check(across.size() == 2 && PieceIs(across, 0, 0, { { 50, 50, 2 }, { 100, 50, 2 }, { 102, 50, 2 } }) &&
			PieceIs(across, 1, 1, { { 198, 50, 2 }, { 200, 50, 2 }, { 250, 50, 2 } }),
			"the part in the gap between monitors is dropped");
		check(Split({ { 120, 50, 2 }, { 180, 50, 2 } }, monitors).empty(), "a stroke entirely in the gap gives nothing");
		const auto entering = Split({ { 150, 50, 2 }, { 50, 50, 2 } }, monitors);
		check(entering.size() == 1 && PieceIs(entering, 0, 0, { { 102, 50, 2 }, { 100, 50, 2 }, { 50, 50, 2 } }),
			"a stroke starting in the gap overhangs backward into it");
		const auto over = Split({ { -50, 50, 2 }, { 150, 50, 2 } }, { { 0, 0, 100, 100, 1 } });
		check(over.size() == 1 && PieceIs(over, 0, 0, { { -2, 50, 2 }, { 0, 50, 2 }, { 100, 50, 2 }, { 102, 50, 2 } }),
			"a segment crossing a monitor without any point inside still gives the crossed piece");
	}

	// 上下排列（上屏为负坐标）与 L 形排列（角部空隙）。
	{
		const std::vector<Rect> stack{ { 0, -1080, 1920, 0, 1 }, { 0, 0, 1920, 1080, 2 } };
		const auto vertical = Split({ { 50, -50, 4 }, { 50, 50, 4 } }, stack);
		check(vertical.size() == 2 && PieceIs(vertical, 0, 0, { { 50, -50, 4 }, { 50, 0, 4 }, { 50, 3, 4 } }) &&
			PieceIs(vertical, 1, 1, { { 50, -3, 4 }, { 50, 0, 4 }, { 50, 50, 4 } }),
			"a vertical stack splits at the shared horizontal edge");
		const std::vector<Rect> ell{ { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 }, { 0, 100, 100, 200, 3 } };
		const auto around = Split({ { 50, 150, 2 }, { 150, 150, 2 }, { 150, 50, 2 } }, ell);
		check(around.size() == 2 && PieceIs(around, 0, 2, { { 50, 150, 2 }, { 100, 150, 2 }, { 102, 150, 2 } }) &&
			PieceIs(around, 1, 1, { { 150, 102, 2 }, { 150, 100, 2 }, { 150, 50, 2 } }),
			"an L-shaped layout drops the corner gap and keeps both monitor pieces");
	}

	// 擦角：只碰到邻屏角点或越界不足千分之一像素，不成段且笔画不变。
	{
		const std::vector<Rect> diagonal{ { 0, 0, 100, 100, 1 }, { 100, 100, 200, 200, 2 } };
		const std::vector<Point> graze{ { 50, 50, 2 }, { 100, 100, 2 }, { 50, 90, 2 } };
		const auto touched = Split(graze, diagonal);
		check(touched.size() == 1 && touched[0].monitor == 0 && SameBits(touched[0].points, graze),
			"touching a neighbour's corner neither creates a piece nor changes the stroke");
		check(Split({ { 150, 50, 2 }, { 100, 100, 2 }, { 50, 150, 2 } }, diagonal).empty(),
			"a stroke in the gap that only touches monitor corners gives nothing");
		const std::vector<Point> nudge{ { 50, 50, 2 }, { 100.0004f, 50, 2 }, { 50, 50.5f, 2 } };
		const auto nudged = Split(nudge, { { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 } });
		check(nudged.size() == 1 && nudged[0].monitor == 0 && SameBits(nudged[0].points, nudge),
			"a sub-millipixel poke into the neighbour is not a separate piece");
	}

	// 非有限点跳过；空输入、无屏、空矩形。
	{
		const std::vector<Rect> monitors{ { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 } };
		const std::vector<Point> noisy{ { 10, 10, 2 }, { kNaN, 20, 2 }, { 30, kInf, 2 }, { 40, 40, kNaN }, { 50, 50, 2 } };
		const auto cleaned = Split(noisy, monitors);
		check(cleaned.size() == 1 && cleaned[0].monitor == 0 && SameBits(cleaned[0].points, { noisy[0], noisy[4] }),
			"non-finite points are skipped");
		const auto bridged = Split({ { 50, 50, 2 }, { kNaN, kNaN, kNaN }, { 150, 50, 2 } }, monitors);
		check(bridged.size() == 2 && PieceIs(bridged, 0, 0, { { 50, 50, 2 }, { 100, 50, 2 }, { 102, 50, 2 } }) &&
			PieceIs(bridged, 1, 1, { { 98, 50, 2 }, { 100, 50, 2 }, { 150, 50, 2 } }),
			"the finite neighbours of a skipped point are joined directly");
		check(Split({ { kNaN, 1, 1 }, { 1, -kInf, 1 } }, monitors).empty(), "an all non-finite stroke gives nothing");
		check(Split({}, monitors).empty() && Split({ { 1, 1, 1 } }, {}).empty(), "empty input or no monitors gives nothing");
		check(Split({ { 1, 1, 1 }, { 2, 2, 1 } }, { { 0, 0, 0, 100, 1 }, { 10, 10, 5, 5, 2 } }).empty(),
			"empty monitor rectangles contain nothing");
	}

	// 共享边与重叠：半开矩形决定归属，重叠时取第一个包含的屏。
	{
		const std::vector<Rect> monitors{ { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 } };
		const Point seam{ 100, 50, 3 };
		const auto onSeam = Split({ seam }, monitors);
		check(onSeam.size() == 1 && onSeam[0].monitor == 1 && SameBits(onSeam[0].points, { seam }),
			"a point on the shared edge belongs to the monitor whose left edge it is");
		const auto onLeft = Split({ { 0, 50, 3 } }, monitors);
		check(onLeft.size() == 1 && onLeft[0].monitor == 0, "a point on a monitor's left edge belongs to it");
		check(Split({ { 200, 50, 3 } }, monitors).empty() && Split({ { 50, 100, 3 } }, monitors).empty(),
			"right and bottom edges are exclusive for single points");
		const std::vector<Point> toSeam{ { 50, 50, 2 }, { 100, 50, 2 } };
		const auto ending = Split(toSeam, monitors);
		check(ending.size() == 1 && ending[0].monitor == 0 && SameBits(ending[0].points, toSeam),
			"a stroke ending exactly on the seam stays whole without an overhang");
		const std::vector<Point> alongSeam{ { 100, 10, 2 }, { 100, 90, 2 } };
		const auto along = Split(alongSeam, monitors);
		check(along.size() == 1 && along[0].monitor == 1 && SameBits(along[0].points, alongSeam),
			"a stroke along the shared edge belongs to the monitor owning that edge");
		const std::vector<Point> vertexOnSeam{ { 50, 50, 2 }, { 100, 50, 2 }, { 150, 50, 2 } };
		const auto split = Split(vertexOnSeam, monitors);
		check(split.size() == 2 && PieceIs(split, 0, 0, { { 50, 50, 2 }, { 100, 50, 2 }, { 102, 50, 2 } }) &&
			PieceIs(split, 1, 1, { { 98, 50, 2 }, { 100, 50, 2 }, { 150, 50, 2 } }) &&
			SameBits(split[0].points[1], vertexOnSeam[1]) && SameBits(split[1].points[1], vertexOnSeam[1]),
			"a vertex on the seam ends one piece and starts the next");

		const std::vector<Rect> overlapping{ { 0, 0, 100, 100, 1 }, { 50, 0, 150, 100, 2 } };
		const auto first = Split({ { 75, 50, 2 } }, overlapping);
		check(first.size() == 1 && first[0].monitor == 0, "a point in overlapping monitors belongs to the first");
		const auto handover = Split({ { 60, 50, 2 }, { 140, 50, 2 } }, overlapping);
		check(handover.size() == 2 && PieceIs(handover, 0, 0, { { 60, 50, 2 }, { 100, 50, 2 }, { 102, 50, 2 } }) &&
			PieceIs(handover, 1, 1, { { 98, 50, 2 }, { 100, 50, 2 }, { 140, 50, 2 } }),
			"overlapping monitors hand over where the first one ends");
		const std::vector<Point> exclusive{ { 110, 50, 2 }, { 140, 60, 2 } };
		const auto onlySecond = Split(exclusive, overlapping);
		check(onlySecond.size() == 1 && onlySecond[0].monitor == 1 && SameBits(onlySecond[0].points, exclusive),
			"a stroke in the second monitor's exclusive part stays whole");
		const auto nested = Split({ { 10, 50, 2 }, { 90, 50, 2 } }, { { 40, 40, 60, 60, 1 }, { 0, 0, 100, 100, 2 } });
		check(nested.size() == 3 && nested[0].monitor == 1 && nested[1].monitor == 0 && nested[2].monitor == 1,
			"a segment through an earlier overlapping monitor is handed to it in between");
	}

	// 外延超过剩余路径：停在整笔真正的首尾。
	{
		const std::vector<Rect> monitors{ { 0, 0, 100, 100, 1 }, { 100, 0, 200, 100, 2 } };
		const std::vector<Point> shortTail{ { 50, 50, 20 }, { 103, 50, 20 } };
		const auto pieces = Split(shortTail, monitors);
		check(pieces.size() == 2 && PieceIs(pieces, 0, 0, { { 50, 50, 20 }, { 100, 50, 20 }, { 103, 50, 20 } }) &&
			SameBits(pieces[0].points.back(), shortTail[1]), "an overhang longer than the remaining path stops at the stroke end");
		check(PieceIs(pieces, 1, 1, { { 89, 50, 20 }, { 100, 50, 20 }, { 103, 50, 20 } }),
			"the entering piece still overhangs ceil(20/2)+1 backward");
		const std::vector<Point> shortHead{ { 97, 50, 20 }, { 150, 50, 20 } };
		const auto head = Split(shortHead, monitors);
		check(head.size() == 2 && PieceIs(head, 1, 1, { { 97, 50, 20 }, { 100, 50, 20 }, { 150, 50, 20 } }) &&
			SameBits(head[1].points.front(), shortHead[0]), "a backward overhang longer than the path start stops at the stroke start");
	}

	std::cout << "[CrossMonitorSplit] checks=" << checks << " failures=" << failures << '\n';
	return failures;
}
