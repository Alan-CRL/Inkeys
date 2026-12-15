#pragma once

// 多屏 7：抬笔拆段的纯函数（不依赖 Win32 / D3D / 模块，可无窗口测试）。
// 输入：整笔点列（世界坐标，即虚拟桌面物理像素；width 同单位）与 Down 时锁存的各屏矩形（右/下边不含）。
// 输出：按路径顺序的各段，每段归属一块屏；段端若在屏边界上，则沿原路径向外延长 ceil(宽度/2)+1 像素，
// 使粗笔在接缝两侧各自渲染时仍连续。完全落在一块屏内的笔画原样返回（逐位不变）。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace Inkeys::Drawing::Draw3
{
	struct CrossMonitorPoint
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
	};

	// 半开矩形 [left, right) × [top, bottom)；key 为设备键，拆段本身不使用。
	struct CrossMonitorRect
	{
		std::int32_t left = 0;
		std::int32_t top = 0;
		std::int32_t right = 0;
		std::int32_t bottom = 0;
		std::uint64_t key = 0;
	};

	struct CrossMonitorPiece
	{
		// monitors 中的下标。
		std::size_t monitor = 0;
		std::vector<CrossMonitorPoint> points;
	};

	namespace CrossMonitorDetail
	{
		inline constexpr std::size_t kNoMonitor = (std::numeric_limits<std::size_t>::max)();
		// 路径长度不超过该值（像素）的片段视为长度 0：只用于吸收擦角、重复点与浮点误差造成的极短片段，
		// 远小于可见尺度。
		inline constexpr double kNegligibleLength = 1e-3;

		inline bool IsFinitePoint(const CrossMonitorPoint& point) noexcept
		{
			// 坐标限定在 ±1e7 物理像素内（远超任何虚拟桌面）：更大的值在交点参数上会舍入失真，按无效点跳过。
			constexpr float kLimit = 1.0e7f;
			return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.width) &&
				std::fabs(point.x) <= kLimit && std::fabs(point.y) <= kLimit;
		}

		inline bool IsEmptyRect(const CrossMonitorRect& rect) noexcept
		{
			return rect.left >= rect.right || rect.top >= rect.bottom;
		}

		// 半开判定：左/上边属于本屏，右/下边属于相邻屏，共享边上的点只归一块屏。
		inline bool Contains(const CrossMonitorRect& rect, double x, double y) noexcept
		{
			return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
		}

		// 重叠矩形（镜像/复制显示等）取第一个包含该点的屏。
		inline std::size_t OwnerOf(std::span<const CrossMonitorRect> monitors, double x, double y) noexcept
		{
			for (std::size_t index = 0; index < monitors.size(); ++index)
				if (Contains(monitors[index], x, y)) return index;
			return kNoMonitor;
		}

		// 只有与更靠前的屏重叠时，“各点归同一屏”才不能推出“整条折线归同一屏”。
		inline bool OverlapsEarlier(std::span<const CrossMonitorRect> monitors, std::size_t monitor) noexcept
		{
			const CrossMonitorRect& self = monitors[monitor];
			for (std::size_t index = 0; index < monitor; ++index)
			{
				const CrossMonitorRect& other = monitors[index];
				if (IsEmptyRect(other)) continue;
				if ((std::max)(self.left, other.left) < (std::min)(self.right, other.right) &&
					(std::max)(self.top, other.top) < (std::min)(self.bottom, other.bottom))
					return true;
			}
			return false;
		}

		// Liang–Barsky：线段 (x0, y0) + t·(dx, dy)，t ∈ [0, 1]，与闭矩形 [left, right] × [top, bottom] 的参数区间。
		// 用闭矩形求进出参数；半开归属在各子区间中点上判定（区间内部归属恒定，见调用处）。
		inline bool ClipSegment(double x0, double y0, double dx, double dy, const CrossMonitorRect& rect,
			double& enter, double& exit) noexcept
		{
			enter = 0.0;
			exit = 1.0;
			const double p[4] = { -dx, dx, -dy, dy };
			const double q[4] = { x0 - rect.left, rect.right - x0, y0 - rect.top, rect.bottom - y0 };
			for (int index = 0; index < 4; ++index)
			{
				if (p[index] == 0.0)
				{
					// 与该边平行：在边外则整段不相交。
					if (q[index] < 0.0) return false;
					continue;
				}
				const double t = q[index] / p[index];
				if (p[index] < 0.0)
				{
					if (t > exit) return false;
					if (t > enter) enter = t;
				}
				else
				{
					if (t < enter) return false;
					if (t < exit) exit = t;
				}
			}
			return true;
		}

		// 加入边界交点后的路径节点；length 为自整笔起点的累计路径长度。
		struct PathNode
		{
			double x = 0.0;
			double y = 0.0;
			double width = 0.0;
			double length = 0.0;
			// 原始点原样保存（逐位不变）；插入的交点为双精度结果转 float。
			CrossMonitorPoint point;
			bool original = false;
		};

		// 节点区间 [first, last] 内的边归同一屏（或同在屏外）。
		struct Run
		{
			std::size_t first = 0;
			std::size_t last = 0;
			std::size_t monitor = kNoMonitor;
		};

		inline PathNode OriginalNode(const CrossMonitorPoint& point, double length) noexcept
		{
			return { point.x, point.y, point.width, length, point, true };
		}

		inline PathNode InsertedNode(double x, double y, double width, double length) noexcept
		{
			return { x, y, width, length,
				{ static_cast<float>(x), static_cast<float>(y), static_cast<float>(width) }, false };
		}

		// 在 from → to 这条边上按累计长度 at 线性插值位置与宽度（调用方保证 from.length ≤ at < to.length）。
		inline CrossMonitorPoint InterpolateAt(const PathNode& from, const PathNode& to, double at) noexcept
		{
			const double t = (at - from.length) / (to.length - from.length);
			return { static_cast<float>(from.x + (to.x - from.x) * t), static_cast<float>(from.y + (to.y - from.y) * t),
				static_cast<float>(from.width + (to.width - from.width) * t) };
		}

		// 外延量：该点宽度的一半向上取整再加 1 像素（留给抗锯齿边缘）。
		inline double OverhangLength(double width) noexcept
		{
			return std::ceil((std::max)(width, 0.0) / 2.0) + 1.0;
		}

		// 从节点 start 沿路径向前走到累计长度 limit（不含 start 本身）；中途只保留原始点，末端插值截断；
		// 先到路径终点则停在终点。
		inline void AppendForward(const std::vector<PathNode>& nodes, std::size_t start, double limit,
			std::vector<CrossMonitorPoint>& out)
		{
			for (std::size_t index = start; index + 1 < nodes.size(); ++index)
			{
				const PathNode& from = nodes[index];
				const PathNode& to = nodes[index + 1];
				if (to.length < limit)
				{
					if (to.original) out.push_back(to.point);
					continue;
				}
				out.push_back(to.length == limit ? to.point : InterpolateAt(from, to, limit));
				return;
			}
		}

		// 与 AppendForward 对称：从节点 start 沿路径向回走到累计长度 limit，按路径顺序追加到 out。
		inline void AppendBackward(const std::vector<PathNode>& nodes, std::size_t start, double limit,
			std::vector<CrossMonitorPoint>& out)
		{
			const std::size_t begin = out.size();
			for (std::size_t index = start; index > 0; --index)
			{
				const PathNode& from = nodes[index - 1];
				const PathNode& to = nodes[index];
				if (from.length > limit)
				{
					if (from.original) out.push_back(from.point);
					continue;
				}
				out.push_back(from.length == limit ? from.point : InterpolateAt(from, to, limit));
				break;
			}
			std::reverse(out.begin() + static_cast<std::ptrdiff_t>(begin), out.end());
		}
	}

	// 把一笔按屏拆成若干段（路径顺序；同一屏离开后再进入得到新的一段）。
	// - 非有限点跳过；空输入或无屏返回空。
	// - 整笔在一块屏内：返回一段且点逐位不变。
	// - 单点（或总长近 0）：归包含它的屏，不在任何屏则丢弃。
	// - 不在任何屏内的部分丢弃；在屏内长度为 0 的接触（只擦过角或边）不成段。
	// 除内存分配失败（std::bad_alloc）外不抛异常。
	inline std::vector<CrossMonitorPiece> SplitStrokeByMonitors(std::span<const CrossMonitorPoint> points,
		std::span<const CrossMonitorRect> monitors)
	{
		using namespace CrossMonitorDetail;
		std::vector<CrossMonitorPiece> pieces;
		if (points.empty() || monitors.empty()) return pieces;

		// 快速路径：所有有限点归同一屏，且该屏不与更靠前的屏重叠时，矩形是凸的，
		// 相邻点之间的线段必然整段在该屏内，直接原样返回，不做逐段求交。
		std::size_t finiteCount = 0;
		std::size_t commonOwner = kNoMonitor;
		bool singleOwner = true;
		for (const CrossMonitorPoint& point : points)
		{
			if (!IsFinitePoint(point)) continue;
			const std::size_t owner = OwnerOf(monitors, point.x, point.y);
			if (finiteCount++ == 0) commonOwner = owner;
			else if (owner != commonOwner)
			{
				singleOwner = false;
				break;
			}
		}
		if (finiteCount == 0) return pieces;
		if (singleOwner && commonOwner != kNoMonitor && !OverlapsEarlier(monitors, commonOwner))
		{
			CrossMonitorPiece& piece = pieces.emplace_back();
			piece.monitor = commonOwner;
			piece.points.reserve(finiteCount);
			for (const CrossMonitorPoint& point : points)
				if (IsFinitePoint(point)) piece.points.push_back(point);
			return pieces;
		}

		std::vector<CrossMonitorPoint> clean;
		clean.reserve(points.size());
		for (const CrossMonitorPoint& point : points)
			if (IsFinitePoint(point)) clean.push_back(point);

		// 1. 逐线段求与各屏矩形的进出参数，插入交点节点（位置与宽度线性插值），
		//    并按子区间中点判定每条边的归属屏。相邻交点之间各矩形的半开归属不变，中点即可代表整条边。
		std::vector<PathNode> nodes;
		std::vector<std::size_t> edgeOwners;
		std::vector<double> cuts;
		nodes.reserve(clean.size() * 2);
		edgeOwners.reserve(clean.size() * 2);
		nodes.push_back(OriginalNode(clean.front(), 0.0));
		double travelled = 0.0;
		for (std::size_t index = 0; index + 1 < clean.size(); ++index)
		{
			const CrossMonitorPoint& from = clean[index];
			const CrossMonitorPoint& to = clean[index + 1];
			const double x0 = from.x, y0 = from.y, w0 = from.width;
			const double dx = static_cast<double>(to.x) - x0;
			const double dy = static_cast<double>(to.y) - y0;
			const double dw = static_cast<double>(to.width) - w0;
			const double segmentLength = std::hypot(dx, dy);
			cuts.clear();
			for (const CrossMonitorRect& rect : monitors)
			{
				if (IsEmptyRect(rect)) continue;
				double enter = 0.0, exit = 1.0;
				if (!ClipSegment(x0, y0, dx, dy, rect, enter, exit)) continue;
				if (enter > 0.0 && enter < 1.0) cuts.push_back(enter);
				if (exit > 0.0 && exit < 1.0) cuts.push_back(exit);
			}
			std::sort(cuts.begin(), cuts.end());
			cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
			cuts.push_back(1.0);
			double previous = 0.0;
			for (const double t : cuts)
			{
				const double middle = (previous + t) * 0.5;
				edgeOwners.push_back(OwnerOf(monitors, x0 + dx * middle, y0 + dy * middle));
				if (t < 1.0)
					nodes.push_back(InsertedNode(x0 + dx * t, y0 + dy * t, w0 + dw * t, travelled + segmentLength * t));
				else
					nodes.push_back(OriginalNode(to, travelled + segmentLength));
				previous = t;
			}
			travelled += segmentLength;
		}

		// 2. 相邻同屏的边合并为片段；长度可忽略的片段（擦角、重复点、浮点误差）并入前一片段
		//    （位于开头时并入后一片段），因此不会生成在屏内长度为 0 的段，也不会把同屏一段误拆成两段。
		std::vector<Run> runs;
		std::size_t pendingFirst = kNoMonitor;
		for (std::size_t edge = 0; edge < edgeOwners.size();)
		{
			Run run{ edge, edge + 1, edgeOwners[edge] };
			while (run.last < edgeOwners.size() && edgeOwners[run.last] == run.monitor) ++run.last;
			edge = run.last;
			if (nodes[run.last].length - nodes[run.first].length <= kNegligibleLength)
			{
				if (!runs.empty()) runs.back().last = run.last;
				else if (pendingFirst == kNoMonitor) pendingFirst = run.first;
				continue;
			}
			if (runs.empty() && pendingFirst != kNoMonitor) run.first = pendingFirst;
			if (!runs.empty() && runs.back().monitor == run.monitor) runs.back().last = run.last;
			else runs.push_back(run);
		}

		// 单点或总长可忽略：整笔归第一个落在屏内的点所在的屏，点原样保留。
		if (runs.empty())
		{
			std::size_t owner = kNoMonitor;
			for (const CrossMonitorPoint& point : clean)
				if ((owner = OwnerOf(monitors, point.x, point.y)) != kNoMonitor) break;
			if (owner != kNoMonitor) pieces.push_back({ owner, std::move(clean) });
			return pieces;
		}

		// 3. 输出各屏片段；不在任何屏的片段丢弃。端点在边界上的一侧沿原路径向外延长；
		//    延长不越过本笔再次进入同一屏的位置，避免同屏前后两段在延长区重叠（荧光笔会加深）。
		for (std::size_t index = 0; index < runs.size(); ++index)
		{
			const Run& run = runs[index];
			if (run.monitor == kNoMonitor) continue;
			CrossMonitorPiece piece;
			piece.monitor = run.monitor;
			if (run.first > 0)
			{
				double limit = nodes[run.first].length - OverhangLength(nodes[run.first].width);
				for (std::size_t other = index; other > 0; --other)
				{
					if (runs[other - 1].monitor != run.monitor) continue;
					limit = (std::max)(limit, nodes[runs[other - 1].last].length);
					break;
				}
				AppendBackward(nodes, run.first, limit, piece.points);
			}
			// 片段本身：两端必留（可能是交点），中间只留原始点。
			piece.points.push_back(nodes[run.first].point);
			for (std::size_t node = run.first + 1; node < run.last; ++node)
				if (nodes[node].original) piece.points.push_back(nodes[node].point);
			piece.points.push_back(nodes[run.last].point);
			if (run.last + 1 < nodes.size())
			{
				double limit = nodes[run.last].length + OverhangLength(nodes[run.last].width);
				for (std::size_t other = index + 1; other < runs.size(); ++other)
				{
					if (runs[other].monitor != run.monitor) continue;
					limit = (std::min)(limit, nodes[runs[other].first].length);
					break;
				}
				AppendForward(nodes, run.last, limit, piece.points);
			}
			pieces.push_back(std::move(piece));
		}
		return pieces;
	}
}
