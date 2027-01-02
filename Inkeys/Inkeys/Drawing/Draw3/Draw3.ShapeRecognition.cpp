module;

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include "../../../../inkStrokeModelerTest/draw3/shape_core.h"
#include "../../Log/Log.h"

module Inkeys.Drawing.Draw3.shape_recognition;

import Inkeys.CV.ShapeRecognition;
import Inkeys.CV.LineRecognition;

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		constexpr std::size_t kMaximumCandidateStrokeCount = CV::kMaximumShapeStrokeCount;
		constexpr std::size_t kLookbackSamplesPerStroke = 32;
		constexpr std::size_t kMaximumLoggedPathPointsPerStroke = 1024;
		// 日志单条记录上限为 16 KB：点列按此数量分段成多条记录，成批提交时每批不超过下面的字节数。
		constexpr std::size_t kLoggedPointsPerRecord = 128;
		constexpr std::size_t kLogBatchBytes = 12 * 1024;
		std::atomic<bool> shapeRecognitionDiagnosticsEnabled = false;
		std::atomic<std::uint64_t> nextShapeRecognitionPenUpId = 1;

		// 数据集写入日志的 ShapeRecognition 通道。按行成批提交，缓冲暂时放不下时等待写线程，不丢数据；
		// 日志未在接收或等待超时则放弃本次剩余内容。
		bool WriteShapeRecognitionLogText(std::string_view text) noexcept
		{
			using namespace ::Inkeys::Log;
			while (!text.empty())
			{
				std::size_t length = (std::min)(text.size(), kLogBatchBytes);
				if (length < text.size())
				{
					// 在行边界切分；单行超过一批时整行单独提交（由日志服务截断并标注）。
					const std::size_t lineEnd = text.rfind('\n', length);
					if (lineEnd != std::string_view::npos && lineEnd > 0) length = lineEnd + 1;
					else
					{
						const std::size_t next = text.find('\n', length);
						length = next == std::string_view::npos ? text.size() : next + 1;
					}
				}
				if (!WriteReliable(Channel::ShapeRecognition, Module::Draw3, Level::Info, text.substr(0, length)))
					return false;
				text.remove_prefix(length);
			}
			return true;
		}

		const std::string& ShapeRecognitionSessionId()
		{
			static const std::string value = []
			{
				FILETIME fileTime = {};
				LARGE_INTEGER qpc = {};
				GetSystemTimeAsFileTime(&fileTime);
				QueryPerformanceCounter(&qpc);
				ULARGE_INTEGER timestamp = {};
				timestamp.LowPart = fileTime.dwLowDateTime;
				timestamp.HighPart = fileTime.dwHighDateTime;
				std::ostringstream text;
				text << std::hex << GetCurrentProcessId() << '-' << timestamp.QuadPart << '-'
					<< static_cast<std::uint64_t>(qpc.QuadPart);
				return text.str();
			}();
			return value;
		}

		std::int64_t CurrentQpc() noexcept
		{
			LARGE_INTEGER qpc = {};
			return QueryPerformanceCounter(&qpc) ? qpc.QuadPart : 0;
		}

		void WriteShapeRecognitionStartupMarker() noexcept
		{
			// 只有真正写进日志才算写过：日志尚未接收时不能把这唯一的一次标识用掉。
			static std::atomic<bool> written = false;
			if (written.load(std::memory_order_acquire)) return;
			try
			{
				{
					FILETIME fileTime = {};
					GetSystemTimeAsFileTime(&fileTime);
					ULARGE_INTEGER timestamp = {};
					timestamp.LowPart = fileTime.dwLowDateTime;
					timestamp.HighPart = fileTime.dwHighDateTime;
					std::ostringstream output;
					output << "[ShapeRecognitionDataset] record=startup format_version=7 session_id="
						<< ShapeRecognitionSessionId() << " pid=" << GetCurrentProcessId()
						<< " start_filetime_utc=" << timestamp.QuadPart
						<< " qpc=" << CurrentQpc() << "\n";
					if (WriteShapeRecognitionLogText(output.str()))
						written.store(true, std::memory_order_release);
				}
			}
			catch (...)
			{
				// 启动标识失败不改变诊断或绘制状态。
			}
		}

		bool SameInkGuid(const InkGuid& left, const InkGuid& right) noexcept
		{
			const auto& leftBytes = left.Bytes();
			const auto& rightBytes = right.Bytes();
			for (std::size_t index = 0; index < leftBytes.size(); ++index)
			{
				if (leftBytes[index] != rightBytes[index]) return false;
			}
			return true;
		}

		float MedianStrokeWidth(std::span<const StoredInkPoint> points)
		{
			std::vector<float> widths;
			widths.reserve(points.size());
			for (const StoredInkPoint& point : points)
			{
				if (std::isfinite(point.width) && point.width > 0.0f)
					widths.push_back(point.width);
			}
			if (widths.empty()) return 0.0f;
			auto median = widths.begin() + widths.size() / 2;
			std::nth_element(widths.begin(), median, widths.end());
			return *median;
		}

		bool StylesMatch(const StoredInkStyle& leftStyle, const StoredInkStyle& rightStyle) noexcept
		{
			return leftStyle.inkType == StoredInkType::Pen &&
				rightStyle.inkType == StoredInkType::Pen &&
				leftStyle.fallbackRgb == rightStyle.fallbackRgb &&
				leftStyle.opacity == rightStyle.opacity &&
				leftStyle.texture == rightStyle.texture;
		}

		void NormalizeTiles(std::vector<SignedTileCoordinate>& tiles)
		{
			std::sort(tiles.begin(), tiles.end());
			tiles.erase(std::unique(tiles.begin(), tiles.end()), tiles.end());
		}

		void IncludeFootprint(StrokeTileFootprint& destination,
			const RenderItemState& source)
		{
			destination.pixelBounds.left = std::min(
				destination.pixelBounds.left, source.pixelBounds.left);
			destination.pixelBounds.top = std::min(
				destination.pixelBounds.top, source.pixelBounds.top);
			destination.pixelBounds.right = std::max(
				destination.pixelBounds.right, source.pixelBounds.right);
			destination.pixelBounds.bottom = std::max(
				destination.pixelBounds.bottom, source.pixelBounds.bottom);
			destination.undoTiles.insert(destination.undoTiles.end(),
				source.undoTiles.begin(), source.undoTiles.end());
			destination.compositionTiles.insert(destination.compositionTiles.end(),
				source.compositionTiles.begin(), source.compositionTiles.end());
		}

		ShapeRecognitionStrokePathDiagnostics BuildLoggedStrokePath(
			const RecognitionStroke& record, const CV::ShapeRecognitionContext& context)
		{
			const std::span<const StoredInkPoint> points = record.points;
			ShapeRecognitionStrokePathDiagnostics result;
			result.itemId = record.item;
			result.strokeIndex = record.strokeIndex;
			result.sourcePointCount = points.size();
			const std::size_t loggedCount = std::min(
				points.size(), kMaximumLoggedPathPointsPerStroke);
			result.pathTruncated = loggedCount != points.size();
			result.pointsDip.reserve(loggedCount);
			for (std::size_t index = 0; index < loggedCount; ++index)
			{
				const std::size_t sourceIndex = loggedCount > 1
					? index * (points.size() - 1) / (loggedCount - 1) : 0;
				const StoredInkPoint& point = points[sourceIndex];
				result.pointsDip.push_back({
					point.x * context.dipPerPixelX, point.y * context.dipPerPixelY,
					point.width * std::sqrt(context.dipPerPixelX * context.dipPerPixelY) });
			}
			return result;
		}

		std::int64_t ElapsedMicroseconds(std::int64_t startQpc) noexcept
		{
			LARGE_INTEGER frequency = {};
			if (!startQpc || !QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return 0;
			return (CurrentQpc() - startQpc) * 1000000 / frequency.QuadPart;
		}

		// 回找用的轻量表示：等间隔抽取的少量点与包围盒，画布 px。
		struct LookbackStroke
		{
			const RecognitionStroke* record = nullptr;
			std::array<StoredInkPoint, kLookbackSamplesPerStroke> samples = {};
			std::size_t sampleCount = 0;
			InkPixelBounds bounds = {};
		};

		LookbackStroke MakeLookbackStroke(const RecognitionStroke& record) noexcept
		{
			LookbackStroke result;
			result.record = &record;
			const std::span<const StoredInkPoint> points = record.points;
			result.sampleCount = std::min(points.size(), kLookbackSamplesPerStroke);
			// 点多于样本数时按弧长等距取样：点密度随笔速变化，按序号取样会让慢速段（起收笔、停留）占满样本，漏掉图形主体。
			double total = 0.0;
			if (points.size() > kLookbackSamplesPerStroke)
				for (std::size_t index = 1; index < points.size(); ++index)
					total += std::hypot(static_cast<double>(points[index].x) - points[index - 1].x,
						static_cast<double>(points[index].y) - points[index - 1].y);
			if (total > 0.0 && std::isfinite(total))
			{
				std::size_t source = 0;
				double walked = 0.0;
				for (std::size_t index = 0; index < result.sampleCount; ++index)
				{
					const double target = total * static_cast<double>(index) / static_cast<double>(result.sampleCount - 1);
					while (source + 1 < points.size())
					{
						const double next = walked + std::hypot(static_cast<double>(points[source + 1].x) - points[source].x,
							static_cast<double>(points[source + 1].y) - points[source].y);
						if (next > target) break;
						walked = next;
						++source;
					}
					result.samples[index] = points[source];
				}
				result.samples[result.sampleCount - 1] = points.back();
			}
			else
				for (std::size_t index = 0; index < result.sampleCount; ++index)
				{
					const std::size_t source = result.sampleCount > 1
						? index * (points.size() - 1) / (result.sampleCount - 1) : 0;
					result.samples[index] = points[source];
				}
			result.bounds = record.bounds;
			return result;
		}

		void IncludeBounds(InkPixelBounds& destination, const InkPixelBounds& source) noexcept
		{
			destination.left = std::min(destination.left, source.left);
			destination.top = std::min(destination.top, source.top);
			destination.right = std::max(destination.right, source.right);
			destination.bottom = std::max(destination.bottom, source.bottom);
		}

		float ShortSide(const InkPixelBounds& bounds) noexcept
		{
			return std::min(bounds.right - bounds.left, bounds.bottom - bounds.top);
		}

		// 判断“接得上”的距离：按包围盒周长的 9% 估计，要容得下识别器允许的缺口（周长 8%）与尾巴（周长 6%）。
		// 细长图形只看短边会把合法的接头挡在外面。只用于回找与预检，判定从宽。
		float JoinDistance(const InkPixelBounds& bounds, float linkDistancePx) noexcept
		{
			const float width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
			return std::max({ linkDistancePx, 0.3f * std::min(width, height), 0.18f * (width + height) });
		}

		// 轻量的闭合迹象：每个笔画端点都接到同组其它笔画上，或接回自身较远处；并且整组笔画连成一体
		// （端点接到哪一笔就与它相连，整组只有一个连通分量）。夹着无关笔画、两个互不相接的图形都不成立，
		// 所以回找不必按笔顺提前结束。只用于决定是否值得做完整评估，判定从宽；精确的缺口与尾巴限度由识别器执行。
		bool SuffixLooksClosed(std::span<const LookbackStroke> suffix, float linkDistancePx,
			float minimumShortSidePx) noexcept
		{
			if (suffix.empty() || suffix.size() > kMaximumCandidateStrokeCount) return false;
			InkPixelBounds bounds = suffix.front().bounds;
			for (const LookbackStroke& stroke : suffix) IncludeBounds(bounds, stroke.bounds);
			if (ShortSide(bounds) < 0.8f * minimumShortSidePx) return false;
			const float join = JoinDistance(bounds, linkDistancePx);
			const float joinSquared = join * join;
			// “先远离端点再绕回”的距离要求另按笔迹主方向上的尺寸估算：斜放的细长图形，轴对齐包围盒会把连接距离估大，
			// 笔迹离端点最远也达不到两倍。取两者中较小的，只放宽、不比按包围盒估算更严。
			float awaySquared = 4.0f * joinSquared;
			{
				double count = 0.0, meanX = 0.0, meanY = 0.0;
				for (const LookbackStroke& stroke : suffix)
					for (std::size_t index = 0; index < stroke.sampleCount; ++index)
					{
						meanX += stroke.samples[index].x; meanY += stroke.samples[index].y; count += 1.0;
					}
				if (count >= 2.0)
				{
					meanX /= count; meanY /= count;
					double xx = 0.0, xy = 0.0, yy = 0.0;
					for (const LookbackStroke& stroke : suffix)
						for (std::size_t index = 0; index < stroke.sampleCount; ++index)
						{
							const double dx = stroke.samples[index].x - meanX, dy = stroke.samples[index].y - meanY;
							xx += dx * dx; xy += dx * dy; yy += dy * dy;
						}
					const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
					const double ux = std::cos(angle), uy = std::sin(angle);
					double alongLow = std::numeric_limits<double>::infinity(), alongHigh = -alongLow, acrossLow = alongLow, acrossHigh = -alongLow;
					for (const LookbackStroke& stroke : suffix)
						for (std::size_t index = 0; index < stroke.sampleCount; ++index)
						{
							const double dx = stroke.samples[index].x - meanX, dy = stroke.samples[index].y - meanY;
							const double along = dx * ux + dy * uy, across = -dx * uy + dy * ux;
							alongLow = (std::min)(alongLow, along); alongHigh = (std::max)(alongHigh, along);
							acrossLow = (std::min)(acrossLow, across); acrossHigh = (std::max)(acrossHigh, across);
						}
					InkPixelBounds oriented = {};
					oriented.right = static_cast<float>(alongHigh - alongLow);
					oriented.bottom = static_cast<float>(acrossHigh - acrossLow);
					const float orientedJoin = JoinDistance(oriented, linkDistancePx);
					if (std::isfinite(orientedJoin)) awaySquared = (std::min)(awaySquared, 4.0f * orientedJoin * orientedJoin);
				}
			}
			// 连通分量（并查集）：笔画数不超过回找上限。
			std::array<std::size_t, kMaximumCandidateStrokeCount> parent{};
			for (std::size_t s = 0; s < suffix.size(); ++s) parent[s] = s;
			const auto rootOf = [&](std::size_t s)
			{
				while (parent[s] != s) s = parent[s] = parent[parent[s]];
				return s;
			};
			// 注意 windows.h 把 near 定义成了宏，不能用作标识符。
			const auto withinJoin = [&](const StoredInkPoint& a, const StoredInkPoint& b)
			{
				const float dx = a.x - b.x, dy = a.y - b.y;
				return dx * dx + dy * dy <= joinSquared;
			};
			for (std::size_t s = 0; s < suffix.size(); ++s)
			{
				const LookbackStroke& stroke = suffix[s];
				if (stroke.sampleCount < 2) return false;
				for (const bool atStart : { true, false })
				{
					const StoredInkPoint& endpoint = atStart ? stroke.samples[0] : stroke.samples[stroke.sampleCount - 1];
					bool joined = false;
					// 自身：笔画必须先远离该端点再绕回来才算接回自身；短笔画的两端本来就挨着，不算闭合。
					float farthestSquared = 0.0f;
					for (std::size_t index = 0; index < stroke.sampleCount; ++index)
					{
						const float dx = stroke.samples[index].x - endpoint.x, dy = stroke.samples[index].y - endpoint.y;
						farthestSquared = std::max(farthestSquared, dx * dx + dy * dy);
					}
					// 只看沿路径相隔至少四成的部分，并且不与端点自身比较。
					const std::size_t skip = std::max<std::size_t>(1, stroke.sampleCount * 2 / 5);
					if (farthestSquared >= awaySquared)
						for (std::size_t index = skip; index < stroke.sampleCount && !joined; ++index)
							joined = withinJoin(endpoint, atStart ? stroke.samples[index] : stroke.samples[stroke.sampleCount - 1 - index]);
					// 其它笔画：即使已接回自身也逐一检查，接到的笔画与它连成一体。
					for (std::size_t other = 0; other < suffix.size(); ++other)
					{
						if (other == s) continue;
						// 与其它笔画比较用点到线段的距离：采样点稀疏时端点可能落在两个采样点之间。
						const LookbackStroke& target = suffix[other];
						bool touches = false;
						for (std::size_t index = 0; index + 1 < target.sampleCount && !touches; ++index)
						{
							const StoredInkPoint& a = target.samples[index];
							const StoredInkPoint& b = target.samples[index + 1];
							const float ax = b.x - a.x, ay = b.y - a.y;
							const float lengthSquared = ax * ax + ay * ay;
							const float along = lengthSquared > 0.0f
								? std::clamp(((endpoint.x - a.x) * ax + (endpoint.y - a.y) * ay) / lengthSquared, 0.0f, 1.0f) : 0.0f;
							const float dx = endpoint.x - (a.x + ax * along), dy = endpoint.y - (a.y + ay * along);
							touches = dx * dx + dy * dy <= joinSquared;
						}
						if (!touches) continue;
						joined = true;
						parent[rootOf(s)] = rootOf(other);
					}
					if (!joined) return false;
				}
			}
			const std::size_t root = rootOf(0);
			for (std::size_t s = 1; s < suffix.size(); ++s)
				if (rootOf(s) != root) return false;
			return true;
		}

		// 由规整后的几何生成预设图形对象，存为图形笔画；与形状工具画出的对象同类。
		std::optional<InkStroke> BuildCorrectionStroke(const CV::ShapeHypothesis& winner,
			const StoredInkStyle& penStyle, float width, float dpiScale)
		{
			using namespace draw3::shapes;
			GUID guid{};
			if (FAILED(CoCreateGuid(&guid))) return std::nullopt;
			ObjectId id{};
			std::memcpy(id.data(), &guid, id.size());
			ShapeStyle style;
			style.stroke = true; style.fill = false;
			style.strokeRgb = style.fillRgb = penStyle.fallbackRgb; style.strokeOpacity = style.fillOpacity = penStyle.opacity;
			style.width = width; style.linePattern = LinePattern::Solid;
			const CV::ShapeGeometry& geometry = winner.geometry;
			const Vec2 center{ geometry.center.x, geometry.center.y };
			const Vec2 half{ geometry.width * 0.5f, geometry.height * 0.5f };
			std::optional<ShapeObject> object;
			// 倾斜的图形以原点为中心构造，旋转与平移放在对象变换上。
			const auto placeRotated = [&](std::optional<ShapeObject>& target)
			{
				if (!target) return;
				const float cosine = std::cos(geometry.rotation), sine = std::sin(geometry.rotation);
				target->transform = Transform{ cosine, sine, -sine, cosine, center.x, center.y };
			};
			// 带约束的图形在局部坐标里构造，使约束在浮点下精确成立；位置与朝向放在对象变换上。
			const auto place = [](std::optional<ShapeObject>& target, float angle, Vec2 origin)
			{
				if (!target) return;
				const float cosine = std::cos(angle), sine = std::sin(angle);
				target->transform = Transform{ cosine, sine, -sine, cosine, origin.x, origin.y };
			};
			const auto toLocal = [](Vec2 point, float angle, Vec2 origin)
			{
				const float cosine = std::cos(angle), sine = std::sin(angle);
				const float x = point.x - origin.x, y = point.y - origin.y;
				return Vec2{ x * cosine + y * sine, -x * sine + y * cosine };
			};
			// 以顶点为真值的预设；起止点取顶点的包围盒。
			const auto construct = [&](const ToolSpec& tool, std::vector<Vec2> points)
			{
				Construction construction;
				construction.tool = tool;
				construction.start = construction.end = points.front();
				for (const Vec2 point : points)
				{
					construction.start = { std::min(construction.start.x, point.x), std::min(construction.start.y, point.y) };
					construction.end = { std::max(construction.end.x, point.x), std::max(construction.end.y, point.y) };
				}
				construction.parameters = VertexConstruction{ std::move(points) };
				return MakeConstructedShape(construction, style, id);
			};
			switch (winner.outputType)
			{
			case CV::ShapeType::AxisAlignedRectangle:
			case CV::ShapeType::RotatedRectangle:
			{
				ToolSpec tool{ PresetKind::Rectangle, CreationMode::Drag };
				// 与形状工具默认矩形及旧修正矩形一致的名义 4 DIP 圆角。
				tool.rectangleCornerRadius = 4.0f * dpiScale;
				if (winner.outputType == CV::ShapeType::AxisAlignedRectangle)
					object = MakePresetShape(tool, { center.x - half.x, center.y - half.y },
						{ center.x + half.x, center.y + half.y }, style, id);
				else
				{
					object = MakePresetShape(tool, { -half.x, -half.y }, { half.x, half.y }, style, id);
					placeRotated(object);
				}
				break;
			}
			case CV::ShapeType::Ellipse:
			{
				if (geometry.circle)
					object = MakePresetShape({ PresetKind::Circle, CreationMode::CenterRadius }, center,
						{ center.x + geometry.radius, center.y }, style, id);
				else if (geometry.rotation == 0.0f)
					object = MakePresetShape({ PresetKind::Ellipse, CreationMode::Drag },
						{ center.x - half.x, center.y - half.y }, { center.x + half.x, center.y + half.y }, style, id);
				else
				{
					object = MakePresetShape({ PresetKind::Ellipse, CreationMode::Drag },
						{ -half.x, -half.y }, { half.x, half.y }, style, id);
					placeRotated(object);
				}
				break;
			}
			case CV::ShapeType::Triangle:
			{
				const auto vertex = [&](std::size_t index) { return Vec2{ geometry.triangle[index].x, geometry.triangle[index].y }; };
				if (geometry.variant == CV::ShapeVariant::EquilateralTriangle)
				{
					// 等边三角形由中心与一个顶点确定。
					ToolSpec tool{ PresetKind::Triangle, CreationMode::CenterRadius };
					tool.constraint = PlanarConstraint::Equilateral;
					object = MakePresetShape(tool, center, vertex(0), style, id);
					break;
				}
				if (geometry.variant == CV::ShapeVariant::IsoscelesTriangle ||
					geometry.variant == CV::ShapeVariant::IsoscelesRightTriangle)
				{
					// 底边放在局部 x 轴上、顶角放在局部 y 轴上，等腰约束精确成立。
					const Vec2 b = vertex(1), d = vertex(2), middle{ (b.x + d.x) * 0.5f, (b.y + d.y) * 0.5f };
					const float angle = std::atan2(d.y - b.y, d.x - b.x);
					const float half = std::hypot(d.x - b.x, d.y - b.y) * 0.5f;
					ToolSpec tool{ PresetKind::Triangle, CreationMode::Drag };
					tool.constraint = PlanarConstraint::Isosceles;
					tool.constraintVertex = 0;
					object = construct(tool, { { 0, toLocal(vertex(0), angle, middle).y }, { -half, 0 }, { half, 0 } });
					place(object, angle, middle);
					break;
				}
				object = construct(ToolSpec{ PresetKind::Triangle, CreationMode::Drag }, { vertex(0), vertex(1), vertex(2) });
				break;
			}
			case CV::ShapeType::Quadrilateral:
			{
				const auto vertex = [&](std::size_t index) { return Vec2{ geometry.quad[index].x, geometry.quad[index].y }; };
				switch (geometry.variant)
				{
				case CV::ShapeVariant::Parallelogram:
				{
					// 以中心为原点，对角顶点互为相反数，平行四边形约束精确成立。
					const Vec2 a{ vertex(0).x - center.x, vertex(0).y - center.y }, b{ vertex(1).x - center.x, vertex(1).y - center.y };
					object = construct(ToolSpec{ PresetKind::Parallelogram, CreationMode::Drag }, { a, b, { -a.x, -a.y }, { -b.x, -b.y } });
					place(object, 0.0f, center);
					break;
				}
				case CV::ShapeVariant::Rhombus:
				{
					// 两条对角线放在局部坐标轴上，四边等长精确成立。
					const Vec2 first{ vertex(1).x - vertex(3).x, vertex(1).y - vertex(3).y }, second{ vertex(0).x - vertex(2).x, vertex(0).y - vertex(2).y };
					const float a = std::hypot(first.x, first.y) * 0.5f, b = std::hypot(second.x, second.y) * 0.5f;
					object = construct(ToolSpec{ PresetKind::Rhombus, CreationMode::Drag }, { { 0, -b }, { a, 0 }, { 0, b }, { -a, 0 } });
					place(object, std::atan2(first.y, first.x), center);
					break;
				}
				case CV::ShapeVariant::IsoscelesTrapezoid:
				case CV::ShapeVariant::RightTrapezoid:
				case CV::ShapeVariant::Trapezoid:
				{
					// 两底沿局部 x 轴；等腰梯形再以下底中点为原点，使两底中点对齐。
					const bool isosceles = geometry.variant == CV::ShapeVariant::IsoscelesTrapezoid;
					const float angle = std::atan2(vertex(2).y - vertex(3).y, vertex(2).x - vertex(3).x);
					const Vec2 origin = isosceles ? Vec2{ (vertex(2).x + vertex(3).x) * 0.5f, (vertex(2).y + vertex(3).y) * 0.5f } : center;
					const std::array<Vec2, 4> local = { toLocal(vertex(0), angle, origin), toLocal(vertex(1), angle, origin),
						toLocal(vertex(2), angle, origin), toLocal(vertex(3), angle, origin) };
					const float top = (local[0].y + local[1].y) * 0.5f, bottom = (local[2].y + local[3].y) * 0.5f;
					ToolSpec tool{ PresetKind::Trapezoid, CreationMode::Drag };
					if (isosceles)
					{
						const float halfTop = (local[1].x - local[0].x) * 0.5f, halfBase = (local[2].x - local[3].x) * 0.5f;
						tool.constraint = PlanarConstraint::Isosceles;
						object = construct(tool, { { -halfTop, top }, { halfTop, top }, { halfBase, bottom }, { -halfBase, bottom } });
					}
					else object = construct(tool, { { local[0].x, top }, { local[1].x, top }, { local[2].x, bottom }, { local[3].x, bottom } });
					place(object, angle, origin);
					break;
				}
				default:
				{
					// 一般四边形没有可保持的约束，按多边形保存四个顶点。
					Construction construction;
					construction.tool = ToolSpec{ PresetKind::Polygon, CreationMode::Points };
					construction.start = vertex(0); construction.end = vertex(3);
					construction.parameters = VertexConstruction{ { vertex(0), vertex(1), vertex(2), vertex(3) } };
					object = MakeConstructedShape(construction, style, id);
					break;
				}
				}
				break;
			}
			case CV::ShapeType::RegularPolygon:
			{
				ToolSpec tool{ PresetKind::RegularPolygon, CreationMode::CenterRadius };
				tool.sides = geometry.sides;
				object = MakePresetShape(tool, center, { center.x + geometry.radius * std::cos(geometry.rotation),
					center.y + geometry.radius * std::sin(geometry.rotation) }, style, id);
				break;
			}
			default:
				break;
			}
			if (!object) return std::nullopt;
			const std::uint32_t rgb = object->style.strokeRgb;
			const float opacity = object->style.strokeOpacity;
			InkStroke stroke({ StoredInkType::Shape, rgb, opacity, 0 }, {}, std::nullopt, std::move(object));
			if (!stroke.IsValid()) return std::nullopt;
			return stroke;
		}

		// 虚线按平均密度铺满线长：节数取整、节长与间隔同比例伸缩，首节从起点开始、末节结束在终点（结果写进样式，线宽单位）。
		// 拟合失败时保持预设节长。
		void FitDashedStyle(draw3::shapes::ShapeStyle& style, CV::InkPoint start, CV::InkPoint end, double dash, double gap)
		{
			const CV::DashFitResult fit = CV::FitDashPattern(
				std::hypot(static_cast<double>(end.x) - start.x, static_cast<double>(end.y) - start.y), dash, gap, style.width);
			style.dashLength = fit.valid ? fit.dashUnits : 0.0f;
			style.dashGap = fit.valid ? fit.gapUnits : 0.0f;
		}

		// 箭头纠正的暂定替换（识别线程）：杆两端与线宽取识别时的杆，箭尖在 tipAtEnd 一端，头部取手绘尺寸（线宽单位）。
		// 落地前绘制线程按杆的真实直线图形重建（RebuildArrowReplacement），这里只用于结果与诊断。
		std::optional<InkStroke> BuildArrowCorrectionStroke(CV::InkPoint start, CV::InkPoint end, bool tipAtEnd,
			const StoredInkStyle& penStyle, float width, draw3::shapes::LinePattern pattern, float headLength, float headWidth)
		{
			using namespace draw3::shapes;
			GUID guid{};
			if (FAILED(CoCreateGuid(&guid))) return std::nullopt;
			ObjectId id{};
			std::memcpy(id.data(), &guid, id.size());
			ShapeStyle style;
			style.stroke = true; style.fill = false;
			style.strokeRgb = style.fillRgb = penStyle.fallbackRgb; style.strokeOpacity = style.fillOpacity = penStyle.opacity;
			style.width = width; style.linePattern = pattern;
			style.arrowHeadLength = headLength; style.arrowHeadWidth = headWidth;
			if (!tipAtEnd) std::swap(start, end);
			std::optional<ShapeObject> object = MakePresetShape({ PresetKind::Arrow, CreationMode::Drag },
				{ start.x, start.y }, { end.x, end.y }, style, id);
			if (!object) return std::nullopt;
			const std::uint32_t rgb = object->style.strokeRgb;
			const float opacity = object->style.strokeOpacity;
			InkStroke stroke({ StoredInkType::Shape, rgb, opacity, 0 }, {}, std::nullopt, std::move(object));
			if (!stroke.IsValid()) return std::nullopt;
			return stroke;
		}

		// 直线拉直的替换：与形状工具画出的直线同类（PresetKind::Line），两端是判定给出的端点，样式与笔宽取法同其它纠正图形。
		// 虚线纠正用同一构造：dash/gap 是手绘各节的平均节长与间隔（画布 px），按它们铺满线长；为 0 时用预设节长。
		std::optional<InkStroke> BuildLineCorrectionStroke(CV::InkPoint start, CV::InkPoint end,
			const StoredInkStyle& penStyle, float width, draw3::shapes::LinePattern pattern = draw3::shapes::LinePattern::Solid,
			float dash = 0.0f, float gap = 0.0f)
		{
			using namespace draw3::shapes;
			GUID guid{};
			if (FAILED(CoCreateGuid(&guid))) return std::nullopt;
			ObjectId id{};
			std::memcpy(id.data(), &guid, id.size());
			ShapeStyle style;
			style.stroke = true; style.fill = false;
			style.strokeRgb = style.fillRgb = penStyle.fallbackRgb; style.strokeOpacity = style.fillOpacity = penStyle.opacity;
			style.width = width; style.linePattern = pattern;
			if (pattern == LinePattern::Dashed && dash > 0.0f && gap > 0.0f) FitDashedStyle(style, start, end, dash, gap);
			std::optional<ShapeObject> object = MakePresetShape({ PresetKind::Line, CreationMode::Drag },
				{ start.x, start.y }, { end.x, end.y }, style, id);
			if (!object) return std::nullopt;
			const std::uint32_t rgb = object->style.strokeRgb;
			const float opacity = object->style.strokeOpacity;
			InkStroke stroke({ StoredInkType::Shape, rgb, opacity, 0 }, {}, std::nullopt, std::move(object));
			if (!stroke.IsValid()) return std::nullopt;
			return stroke;
		}
	}

	bool RebuildLineReplacement(ShapeGroupRecognition& result, CV::InkPoint start, CV::InkPoint end) noexcept
	{
		using namespace draw3::shapes;
		// 箭头不按直线重建（相邻拼接不处理箭头）。
		if (const std::optional<ShapeObject>& current = result.replacement.Shape();
			current && current->construction && current->construction->tool.preset == PresetKind::Arrow) return false;
		using namespace draw3::shapes;
		try
		{
			const std::optional<ShapeObject>& current = result.replacement.Shape();
			if (!current) return false;
			ShapeStyle style = current->style;
			// 自定义虚线：线长变了（相邻拼接），按原来的密度重新铺满，首尾仍是完整一节。
			if (style.linePattern == LinePattern::Dashed && style.dashLength > 0.0f && style.dashGap > 0.0f)
				FitDashedStyle(style, start, end, static_cast<double>(style.dashLength) * style.width,
					static_cast<double>(style.dashGap) * style.width);
			std::optional<ShapeObject> object = MakePresetShape({ PresetKind::Line, CreationMode::Drag },
				{ start.x, start.y }, { end.x, end.y }, style, current->id);
			if (!object) return false;
			const std::uint32_t rgb = object->style.strokeRgb;
			const float opacity = object->style.strokeOpacity;
			InkStroke stroke({ StoredInkType::Shape, rgb, opacity, 0 }, {}, std::nullopt, std::move(object));
			if (!stroke.IsValid()) return false;
			std::optional<StrokeTileFootprint> footprint = BuildStrokeTileFootprint(stroke);
			if (!footprint) return false;
			result.replacement = std::move(stroke);
			result.replacementFootprint = std::move(*footprint);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool ReadLineShapeEndpoints(const InkStroke& stroke, CV::InkPoint& start, CV::InkPoint& end) noexcept
	{
		using namespace draw3::shapes;
		const std::optional<ShapeObject>& object = stroke.Shape();
		if (stroke.Style().inkType != StoredInkType::Shape || !object || object->kind != Kind::Line || !object->parts.empty())
			return false;
		// 构造信息存在时必须是直线预设（箭头的主干也是线，但带 parts，上面已排除）。
		if (object->construction && object->construction->tool.preset != PresetKind::Line) return false;
		const Vec2 a = ApplyTransform(object->transform, object->geometry.start);
		const Vec2 b = ApplyTransform(object->transform, object->geometry.end);
		if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) return false;
		start = { a.x, a.y, 0.0f };
		end = { b.x, b.y, 0.0f };
		return true;
	}

	bool RebuildArrowReplacement(ShapeGroupRecognition& result, const InkStroke& shaft, bool tipAtEnd,
		float headLength, float headWidth) noexcept
	{
		using namespace draw3::shapes;
		try
		{
			const std::optional<ShapeObject>& line = shaft.Shape();
			const std::optional<ShapeObject>& current = result.replacement.Shape();
			CV::InkPoint start = {}, end = {};
			if (!line || !current || !ReadLineShapeEndpoints(shaft, start, end)) return false;
			// 杆的样式照抄（颜色、线型、自定义虚线、偏移），只加头部尺寸。在画布空间重建（两端取变换后的位置、
			// 线宽乘变换的等效比例、变换为单位矩阵）：头部尺寸是按画布量的，杆带非等比变换时也不会被再次拉伸。
			const Transform& t = line->transform;
			// 与几何层同样用 double 求行列式，避免大系数矩阵相减时的舍入。
			const float scale = static_cast<float>(std::sqrt(std::abs(double(t.m11) * t.m22 - double(t.m12) * t.m21)));
			ShapeStyle style = line->style;
			style.width *= scale;
			style.arrowHeadLength = headLength;
			style.arrowHeadWidth = headWidth;
			if (!tipAtEnd)
			{
				// 箭尖在起点：杆的起终点对调后线型从另一端起算。各线型的可见性关于首个实段（点）的中心 c 对称，
				// 新偏移取 2c − L − 原偏移，可见段的位置因此不变（纠正得到的虚线首尾都是整节，结果恰好不变）。
				std::swap(start, end);
				const float w = style.width;
				const auto dashed = DashedPatternUnits(style);
				const float period = (style.linePattern == LinePattern::Dashed ? dashed[0] + dashed[1] :
					style.linePattern == LinePattern::Dotted ? 3.0f : 14.0f) * w;
				const float center = style.linePattern == LinePattern::Dashed ? dashed[0] * w * 0.5f :
					style.linePattern == LinePattern::Dotted ? 0.0f : 2.0f * w;
				const float length = std::hypot(end.x - start.x, end.y - start.y);
				if (style.linePattern != LinePattern::Solid && period > 0.0f && std::isfinite(period))
				{
					float offset = std::fmod(2.0f * center - length - style.dashOffset, period);
					if (offset < 0.0f) offset += period;
					style.dashOffset = offset;
				}
			}
			std::optional<ShapeObject> object = MakePresetShape({ PresetKind::Arrow, CreationMode::Drag },
				{ start.x, start.y }, { end.x, end.y }, style, current->id);
			if (!object || !Validate(*object)) return false;
			const std::uint32_t rgb = object->style.strokeRgb;
			const float opacity = object->style.strokeOpacity;
			InkStroke stroke({ StoredInkType::Shape, rgb, opacity, 0 }, {}, std::nullopt, std::move(object));
			if (!stroke.IsValid()) return false;
			std::optional<StrokeTileFootprint> footprint = BuildStrokeTileFootprint(stroke);
			if (!footprint) return false;
			result.replacement = std::move(stroke);
			result.replacementFootprint = std::move(*footprint);
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	void SetShapeRecognitionDiagnosticsEnabled(bool enabled) noexcept
	{
		shapeRecognitionDiagnosticsEnabled.store(enabled, std::memory_order_release);
		if (enabled) WriteShapeRecognitionStartupMarker();
	}

	bool ShapeRecognitionDiagnosticsEnabled() noexcept
	{
		return shapeRecognitionDiagnosticsEnabled.load(std::memory_order_acquire);
	}

	const char* ShapeCandidateCollectionStopReasonName(
		ShapeCandidateCollectionStopReason reason) noexcept
	{
		switch (reason)
		{
		case ShapeCandidateCollectionStopReason::None: return "none";
		case ShapeCandidateCollectionStopReason::InvalidDpiScale: return "invalid_dpi_scale";
		case ShapeCandidateCollectionStopReason::NoActiveItem: return "no_active_item";
		case ShapeCandidateCollectionStopReason::MissingHistoryItem: return "missing_history_item";
		case ShapeCandidateCollectionStopReason::InactiveItem: return "inactive_item";
		case ShapeCandidateCollectionStopReason::EffectivelyHiddenItem: return "effectively_hidden_item";
		case ShapeCandidateCollectionStopReason::ConditionalItem: return "conditional_item";
		case ShapeCandidateCollectionStopReason::StrokeIndexOutOfRange: return "stroke_index_out_of_range";
		case ShapeCandidateCollectionStopReason::NonPenStroke: return "non_pen_stroke";
		case ShapeCandidateCollectionStopReason::InvalidWidth: return "invalid_width";
		case ShapeCandidateCollectionStopReason::StyleMismatch: return "style_mismatch";
		case ShapeCandidateCollectionStopReason::HiddenBranch: return "hidden_branch";
		case ShapeCandidateCollectionStopReason::HistoryStart: return "history_start";
		case ShapeCandidateCollectionStopReason::MaximumCandidateCount: return "maximum_candidate_count";
		case ShapeCandidateCollectionStopReason::UnrelatedStroke: return "unrelated_stroke";
		default: return "unexpected_exception";
		}
	}

	void WriteShapeRecognitionDatasetDiagnostics(
		const ShapeRecognitionDatasetDiagnostics& diagnostics) noexcept
	{
		try
		{
			WriteShapeRecognitionStartupMarker();
			(void)WriteShapeRecognitionLogText(FormatShapeRecognitionDatasetDiagnostics(diagnostics));
		}
		catch (...)
		{
			// 数据集诊断失败不能中断 Draw3 绘制线程。
		}
	}

	std::string FormatShapeRecognitionDatasetDiagnostics(
		const ShapeRecognitionDatasetDiagnostics& diagnostics)
	{
		{
			const std::uint64_t penUpId = nextShapeRecognitionPenUpId.fetch_add(
				1, std::memory_order_relaxed);
			const std::string& sessionId = ShapeRecognitionSessionId();
			const std::int64_t qpc = CurrentQpc();
			std::ostringstream output;
			output << std::fixed << std::setprecision(4) << std::boolalpha;
			output << "[ShapeRecognitionDataset] record=pen_up_begin format_version=7 session_id=" <<
				sessionId << " pen_up_id=" << penUpId << " qpc=" << qpc <<
				" dpi_scale=" << diagnostics.dpiScale << " collected_strokes=" <<
				diagnostics.collectedStrokeCount << " collected_points=" <<
				diagnostics.collectedPointCount << " collection_stop=" <<
				ShapeCandidateCollectionStopReasonName(diagnostics.collectionStopReason) << '\n';
			// 回找：收集到的笔画即逐笔并入的结果，collection_stop 为停止原因；
			// suffix_closed 第 k 项表示“最近 k 笔”是否有闭合迹象，evaluated 为实际完整评估的后缀笔数。
			output << "[ShapeRecognitionDataset] record=lookback session_id=" << sessionId <<
				" pen_up_id=" << penUpId << " max_strokes=" << kMaximumCandidateStrokeCount <<
				" max_evaluations=" << diagnostics.maximumFullEvaluations << " link_distance_px=" <<
				diagnostics.linkDistancePx << " suffix_closed=[";
			for (std::size_t index = 0; index < diagnostics.suffixLooksClosed.size(); ++index)
			{
				if (index != 0) output << ',';
				output << static_cast<int>(diagnostics.suffixLooksClosed[index]);
			}
			output << "] evaluated=[";
			for (std::size_t index = 0; index < diagnostics.evaluatedSuffixes.size(); ++index)
			{
				if (index != 0) output << ',';
				output << diagnostics.evaluatedSuffixes[index];
			}
			output << "]\n";
			for (const ShapeRecognitionStrokePathDiagnostics& stroke : diagnostics.strokes)
			{
				output << "[ShapeRecognitionDataset] record=stroke session_id=" << sessionId <<
					" pen_up_id=" << penUpId << " stroke_id=" << stroke.itemId.generation << ':' <<
					stroke.itemId.index << " stroke_index=" << stroke.strokeIndex <<
					" source_points=" << stroke.sourcePointCount << " logged_points=" <<
					stroke.pointsDip.size() << " path_truncated=" << stroke.pathTruncated << '\n';
				// 点列分段成多条 stroke_points 记录，按 offset 拼接即还原整条路径。
				for (std::size_t offset = 0; offset < stroke.pointsDip.size(); offset += kLoggedPointsPerRecord)
				{
					const std::size_t count = (std::min)(kLoggedPointsPerRecord, stroke.pointsDip.size() - offset);
					output << "[ShapeRecognitionDataset] record=stroke_points session_id=" << sessionId <<
						" pen_up_id=" << penUpId << " stroke_id=" << stroke.itemId.generation << ':' <<
						stroke.itemId.index << " offset=" << offset << " count=" << count << " points_dip=[";
					for (std::size_t pointIndex = 0; pointIndex < count; ++pointIndex)
					{
						const CV::InkPoint& point = stroke.pointsDip[offset + pointIndex];
						if (pointIndex != 0) output << ',';
						output << '(' << point.x << ':' << point.y << ':' << point.width << ')';
					}
					output << "]\n";
				}
			}
			// 格式 7：末尾那笔的运动块。坐标为画布 px（已加视口），回放按 dip_per_px 换算；分段写出，单行不超过日志上限。
			if (const RecognitionStroke* motionRecord = diagnostics.motionRecord.get();
				motionRecord && motionRecord->motion.captured)
			{
				const RecognitionMotionBlock& motion = motionRecord->motion;
				const auto strokeId = [&](std::ostringstream& line)
				{
					line << " stroke_id=" << motionRecord->item.generation << ':' << motionRecord->item.index;
				};
				output << "[ShapeRecognitionDataset] record=motion_meta session_id=" << sessionId <<
					" pen_up_id=" << penUpId;
				strokeId(output);
				output << " origin=" << motionRecord->originId << " block_version=" << motion.formatVersion <<
					" truncated=" << motion.truncated << " qpc_origin=" << motion.qpcOrigin <<
					" qpc_frequency=" << motion.qpcFrequency << " viewport_x=" << motion.viewportX <<
					" viewport_y=" << motion.viewportY << " dip_per_px_x=" << motionRecord->scale.context.dipPerPixelX <<
					" dip_per_px_y=" << motionRecord->scale.context.dipPerPixelY <<
					" end_reason=" << RecognitionStrokeEndReasonName(motionRecord->endReason) <<
					" modeled=" << motion.modeled.size() << " input=" << motion.input.size() <<
					" nominal_width_px=" << motionRecord->nominalWidth << '\n';
				constexpr std::size_t kModeledPerRecord = 48, kInputPerRecord = 96;
				for (std::size_t offset = 0; offset < motion.modeled.size(); offset += kModeledPerRecord)
				{
					const std::size_t count = (std::min)(kModeledPerRecord, motion.modeled.size() - offset);
					output << "[ShapeRecognitionDataset] record=motion_modeled session_id=" << sessionId <<
						" pen_up_id=" << penUpId;
					strokeId(output);
					output << " offset=" << offset << " count=" << count << " samples=[";
					for (std::size_t i = 0; i < count; ++i)
					{
						const RecognitionMotionSample& sample = motion.modeled[offset + i];
						if (i != 0) output << ',';
						// (x:y:vx:vy:ax:ay:模型时间:偏移:阶段:段)
						output << '(' << sample.x << ':' << sample.y << ':' << sample.velocityX << ':' <<
							sample.velocityY << ':' << sample.accelerationX << ':' << sample.accelerationY << ':' <<
							std::setprecision(6) << sample.modelTime << ':' << sample.timeOffset << std::setprecision(4) <<
							':' << static_cast<int>(sample.phase) << ':' << static_cast<int>(sample.segment) << ')';
					}
					output << "]\n";
				}
				for (std::size_t offset = 0; offset < motion.input.size(); offset += kInputPerRecord)
				{
					const std::size_t count = (std::min)(kInputPerRecord, motion.input.size() - offset);
					output << "[ShapeRecognitionDataset] record=motion_input session_id=" << sessionId <<
						" pen_up_id=" << penUpId;
					strokeId(output);
					output << " offset=" << offset << " count=" << count << " samples=[";
					for (std::size_t i = 0; i < count; ++i)
					{
						const RecognitionInputSample& sample = motion.input[offset + i];
						if (i != 0) output << ',';
						// (x:y:qpc:阶段:合成:段)
						output << '(' << sample.x << ':' << sample.y << ':' << sample.qpc << ':' <<
							static_cast<int>(sample.phase) << ':' << (sample.synthetic ? 1 : 0) << ':' <<
							static_cast<int>(sample.segment) << ')';
					}
					output << "]\n";
				}
				for (std::size_t offset = 0; offset < motionRecord->points.size(); offset += kLoggedPointsPerRecord)
				{
					const std::size_t count = (std::min)(kLoggedPointsPerRecord, motionRecord->points.size() - offset);
					output << "[ShapeRecognitionDataset] record=motion_points session_id=" << sessionId <<
						" pen_up_id=" << penUpId;
					strokeId(output);
					output << " offset=" << offset << " count=" << count << " points_px=[";
					for (std::size_t i = 0; i < count; ++i)
					{
						const StoredInkPoint& point = motionRecord->points[offset + i];
						if (i != 0) output << ',';
						output << '(' << point.x << ':' << point.y << ':' << point.width << ')';
					}
					output << "]\n";
				}
			}
			// 直线判定的上下文：设备模式、输入方式、标尺，以及书写语境用到的前几笔（画布 px 包围盒、笔宽、起止秒）。
			if (diagnostics.lineTrace)
			{
				const ShapeRecognitionDatasetDiagnostics::LineTrace& trace = *diagnostics.lineTrace;
				const CV::ShapeRecognitionContext& c = trace.context;
				output << "[ShapeRecognitionDataset] record=line_context session_id=" << sessionId << " pen_up_id=" << penUpId <<
					" device_mode=" << (c.deviceMode == CV::ShapeDeviceMode::LargeTouch ? "large_touch" : "desktop") <<
					" input_class=" << (c.inputClass == CV::ShapeInputClass::DirectTouch ? "direct_touch" :
						c.inputClass == CV::ShapeInputClass::ScreenPen ? "screen_pen" : "indirect") <<
					" dip_per_pixel_x=" << c.dipPerPixelX << " dip_per_pixel_y=" << c.dipPerPixelY <<
					" physical_trusted=" << c.physicalScaleTrusted << " mm_per_dip_x=" << c.millimetersPerDipX <<
					" mm_per_dip_y=" << c.millimetersPerDipY << " screen_short_side_dip=" << c.screenShortSideDip <<
					std::setprecision(6) << " start_time=" << trace.startTime << " previous=[";
				for (std::size_t i = 0; i < trace.previous.size(); ++i)
				{
					const CV::LineContextStroke& s = trace.previous[i];
					if (i != 0) output << ',';
					output << '(' << s.left << ':' << s.top << ':' << s.right << ':' << s.bottom << ':' << s.width << ':' <<
						s.startTime << ':' << s.endTime << ')';
				}
				output << "]\n" << std::setprecision(4);
			}
			// 直线判定：档位、全部特征、容差与修正证据、端点修正量、结果与否决原因。
			if (diagnostics.line)
			{
				const CV::LineRecognitionResult& line = *diagnostics.line;
				const CV::LineRecognitionFeatures& f = line.features;
				output << "[ShapeRecognitionDataset] record=line session_id=" << sessionId << " pen_up_id=" << penUpId <<
					" accepted=" << line.accepted << " reason=" << CV::LineRejectReasonName(line.reason) <<
					" tier=" << CV::LineTierName(f.tier) << " physical_unit=" << f.physicalUnit <<
					" unit_per_px_x=" << f.unitPerPixelX << " unit_per_px_y=" << f.unitPerPixelY <<
					" chord=" << f.chord << " path=" << f.pathLength << " min_length=" << f.minimumLength <<
					" writing_chain=" << f.writingChain << " writing_size=" << f.writingSize <<
					" max_dev=" << f.maxDeviation << " mean_dev=" << f.meanDeviation <<
					" tolerance=" << f.tolerance << " relaxed_tolerance=" << f.relaxedTolerance <<
					" backtrack_ratio=" << f.backtrackRatio << " backtrack_max=" << f.backtrackMax <<
					" wave_extrema=" << f.waveExtrema << " corner_deg=" << f.cornerAngleDegrees <<
					" corner_pos=" << f.cornerPosition << " corner_concentration=" << f.cornerConcentration <<
					" corner_speed_valley=" << f.cornerSpeedValley << " bow_coverage=" << f.bowCoverage <<
					" bow_peak_pos=" << f.bowPeakPosition << " bow_one_sided=" << f.bowOneSided << " bow_humps=" << f.bowHumps << " bow_reversals=" << f.bowReversals <<
					" peak_speed=" << f.peakSpeed << " lift_speed=" << f.liftSpeed << " lift_ratio=" << f.liftSpeedRatio <<
					" lift_low_confidence=" << f.liftLowConfidence << " bell=" << f.bell << " bell_threshold=" << f.bellThreshold <<
					" speed_peaks=" << f.speedPeaks << " curvature_spread=" << f.curvatureSpread <<
					" total_turn_deg=" << f.totalTurnDegrees << " net_turn_deg=" << f.netTurnDegrees <<
					" correction=" << f.correction << " correction_pos=" << f.correctionPosition <<
					" miss_before=" << f.missBefore << " miss_after=" << f.missAfter <<
					" start_shift=" << f.startShift << " end_shift=" << f.endShift << " quality=" << line.quality <<
					" start_px=(" << line.start.x << ':' << line.start.y << ") end_px=(" << line.end.x << ':' << line.end.y << ")\n";
			}
			// 多笔线形：种类、笔数、结果与主要特征（判定单位）。
			for (const ShapeRecognitionDatasetDiagnostics::LineGroupTrace& trace : diagnostics.lineGroups)
			{
				const CV::LineGroupResult& group = trace.result;
				const CV::LineGroupFeatures& f = group.features;
				output << "[ShapeRecognitionDataset] record=line_group session_id=" << sessionId << " pen_up_id=" << penUpId <<
					" kind=" << trace.kind << " pieces=" << trace.pieces << " accepted=" << group.accepted <<
					" reason=" << CV::LineGroupRejectReasonName(group.reason) << " tier=" << CV::LineTierName(f.tier) <<
					" length=" << f.length << " tolerance=" << f.tolerance << " max_dev=" << f.maxDeviation <<
					" mean_dev=" << f.meanDeviation << " max_angle_deg=" << f.maxAngleDegrees << " polyline_deg=" << f.polylineDegrees <<
					" min_piece=" << f.minPiece << " median_piece=" << f.medianPiece << " max_piece=" << f.maxPiece <<
					" min_gap=" << f.minGap << " median_gap=" << f.medianGap << " max_gap=" << f.maxGap <<
					" max_time_gap=" << f.maxTimeGap << " width=" << f.width << " measured=" << f.measured <<
					" failed_piece=" << f.failedPiece << " piece_reason=" << CV::LineRejectReasonName(f.pieceReason) <<
					" extension=" << f.extension << " quality=" << group.quality <<
					" start_px=(" << group.start.x << ':' << group.start.y << ") end_px=(" << group.end.x << ':' << group.end.y << ")\n";
			}
			// 箭头：杆来源、头部笔数、结果与主要特征（判定单位，角度为度）。
			if (diagnostics.arrowTrace)
			{
				const CV::ArrowHeadResult& arrow = diagnostics.arrowTrace->result;
				const CV::ArrowHeadFeatures& f = arrow.features;
				output << "[ShapeRecognitionDataset] record=arrow session_id=" << sessionId << " pen_up_id=" << penUpId <<
					" source=" << diagnostics.arrowTrace->source << " pieces=" << diagnostics.arrowTrace->pieces <<
					" accepted=" << arrow.accepted << " reason=" << CV::ArrowRejectReasonName(arrow.reason) <<
					" tier=" << CV::LineTierName(f.tier) << " tip=" << (arrow.tipAtEnd ? "end" : "start") <<
					" shaft_length=" << f.shaftLength << " shaft_width=" << f.shaftWidth << " apex_distance=" << f.apexDistance <<
					" wing_limit=" << f.wingLimit << " wing_length=(" << f.wingLength[0] << ':' << f.wingLength[1] <<
					") wing_deg=(" << f.wingAngle[0] << ':' << f.wingAngle[1] << ") opening_deg=" << f.opening <<
					" head_length=" << arrow.headLength << " head_width=" << arrow.headWidth << " quality=" << arrow.quality << "\n";
			}
			for (std::size_t index = 0; index < diagnostics.attempts.size(); ++index)
			{
				const ShapeRecognitionAttemptDiagnostics& attempt = diagnostics.attempts[index];
				const CV::ShapeRecognitionDiagnostics& vision = attempt.vision;
				const CV::ShapeRecognitionThresholds& threshold = vision.thresholds;
				const char* outcome = "vision_rejected";
				switch (attempt.outcome)
				{
				case ShapeRecognitionAttemptOutcome::Accepted: outcome = "accepted"; break;
				case ShapeRecognitionAttemptOutcome::NotSelected: outcome = "not_selected"; break;
				case ShapeRecognitionAttemptOutcome::MissingReplacementWidth:
					outcome = "missing_replacement_width"; break;
				case ShapeRecognitionAttemptOutcome::InvalidReplacement:
					outcome = "invalid_replacement"; break;
				case ShapeRecognitionAttemptOutcome::FootprintFailed:
					outcome = "footprint_failed"; break;
				case ShapeRecognitionAttemptOutcome::UnexpectedException:
					outcome = "unexpected_exception"; break;
				default: break;
				}
				const auto toDip = [&](float pixels) noexcept
				{
					return std::isfinite(vision.dpiScale) && vision.dpiScale > 0.0f
						? pixels / vision.dpiScale
						: (std::numeric_limits<float>::quiet_NaN)();
				};
				const auto xDip = [&](float p) { return p * vision.context.dipPerPixelX; };
				const auto yDip = [&](float p) { return p * vision.context.dipPerPixelY; };
				output << "[ShapeRecognitionDataset] record=attempt session_id=" << sessionId <<
					" pen_up_id=" << penUpId << " candidate_id=" << index <<
					" strokes=" << attempt.strokeCount << " source_points=" <<
					attempt.sourcePointCount << " sampled_points=" << vision.sampledPointCount <<
					" bounds_px=[" << attempt.bounds.left << ',' << attempt.bounds.top << ',' <<
					attempt.bounds.right << ',' << attempt.bounds.bottom << "] bounds_dip=[" <<
					xDip(static_cast<float>(attempt.bounds.left)) << ',' <<
					yDip(static_cast<float>(attempt.bounds.top)) << ',' <<
					xDip(static_cast<float>(attempt.bounds.right)) << ',' <<
					yDip(static_cast<float>(attempt.bounds.bottom)) << "] stroke_ids=[";
				for (std::size_t itemIndex = 0; itemIndex < attempt.sourceItems.size(); ++itemIndex)
				{
					if (itemIndex != 0) output << ',';
					output << attempt.sourceItems[itemIndex].generation << ':' <<
						attempt.sourceItems[itemIndex].index;
				}
				output << "] style_rgb=0x" <<
					std::hex << attempt.style.fallbackRgb << std::dec << " opacity=" <<
					attempt.style.opacity << " texture=" << attempt.style.texture <<
					" dpi_scale=" << vision.dpiScale << " median_width_px=" <<
					vision.medianWidth << " median_width_dip=" << toDip(vision.medianWidth) <<
					" replacement_width_px=" << attempt.representativeWidth <<
					" replacement_width_dip=" << toDip(attempt.representativeWidth) << '\n';
				output << "[ShapeRecognitionDataset] record=geometry session_id=" << sessionId <<
					" pen_up_id=" << penUpId << " candidate_id=" << index <<
					" hull_points=" << vision.hullPointCount <<
					" quad_corners=" << vision.approximatedCornerCount <<
					" quad_corner_counts=[" << vision.approximationCornerCounts[0] << ',' <<
					vision.approximationCornerCounts[1] << ',' <<
					vision.approximationCornerCounts[2] << ',' <<
					vision.approximationCornerCounts[3] << "] quad_epsilon_ratio=" <<
					vision.selectedApproximationEpsilonRatio <<
					" quad_corner_distance_px=" << vision.maximumQuadCornerDistance <<
					" quad_corner_distance_ratio=" << vision.maximumQuadCornerDistanceRatio <<
					" selected_quad_px=[";
				for (std::size_t corner = 0; corner < vision.selectedQuadCornerCount; ++corner)
				{
					if (corner != 0) output << ',';
					output << '(' << vision.selectedQuad[corner].x << ':' <<
						vision.selectedQuad[corner].y << ')';
				}
				output << "] selected_quad_dip=[";
				for (std::size_t corner = 0; corner < vision.selectedQuadCornerCount; ++corner)
				{
					if (corner != 0) output << ',';
					output << '(' << toDip(vision.selectedQuad[corner].x) << ':' <<
						toDip(vision.selectedQuad[corner].y) << ')';
				}
				output << "] hull_area_px2=" << vision.hullArea <<
					" hull_perimeter_px=" << vision.hullPerimeter <<
					" vision_bounds_px=[" << vision.bounds.left << ',' << vision.bounds.top << ',' <<
					vision.bounds.right << ',' << vision.bounds.bottom << ']' <<
					" short_side_px=" << vision.shortSide << " short_side_dip=" <<
					toDip(vision.shortSide) << " minimum_short_side_px=" <<
					vision.minimumShortSide << " minimum_short_side_dip=" <<
					toDip(vision.minimumShortSide) << " long_side_px=" << vision.longSide <<
					" long_side_dip=" << toDip(vision.longSide) <<
					" aspect_ratio=" << vision.aspectRatio << " rectangularity=" <<
					vision.rectangularity << " source_path_px=" << vision.sourcePathLength <<
					" source_path_dip=" << toDip(vision.sourcePathLength) <<
					" rectangle_perimeter_px=" << vision.rectanglePerimeter <<
					" rectangle_perimeter_dip=" << toDip(vision.rectanglePerimeter) << " path_ratio=" <<
					vision.pathPerimeterRatio << " edge_band_px=" << vision.edgeBand <<
					" edge_band_dip=" << vision.edgeBandDip << " hull_short_side_dip=" << vision.hullShortSideDip <<
					" hull_off_edge_ratio=" << vision.hullOffEdgeRatio << '\n';
				output << "[ShapeRecognitionDataset] record=fit session_id=" << sessionId <<
					" pen_up_id=" << penUpId << " candidate_id=" << index <<
					" edge_coverage=[" <<
					vision.edgeCoverage[0] << ',' << vision.edgeCoverage[1] << ',' <<
					vision.edgeCoverage[2] << ',' << vision.edgeCoverage[3] <<
					"] total_coverage=" << vision.totalCoverage << " minimum_stroke_on_edge=" <<
					vision.minimumStrokeOnEdgeRatio << " off_edge_ratio=" << vision.offEdgeRatio <<
					" confidence=" << vision.confidence << '\n';
				for (std::size_t edge = 0; edge < 4; ++edge)
				{
					output << "[ShapeRecognitionDataset] record=edge session_id=" << sessionId <<
						" pen_up_id=" << penUpId << " candidate_id=" << index << " edge=" << edge <<
						" coverage=" << vision.edgeCoverage[edge] << " covered_px=" <<
						vision.edgeCoveredLength[edge] << " covered_dip=" <<
						toDip(vision.edgeCoveredLength[edge]) << " largest_gap_px=" <<
						vision.edgeLargestGap[edge] << " largest_gap_dip=" <<
						toDip(vision.edgeLargestGap[edge]) << " residual_p50_px=" <<
						vision.edgeDistanceP50[edge] << " residual_p50_dip=" <<
						toDip(vision.edgeDistanceP50[edge]) << " residual_p90_px=" <<
						vision.edgeDistanceP90[edge] << " residual_p90_dip=" <<
						toDip(vision.edgeDistanceP90[edge]) << " residual_p95_px=" <<
						vision.edgeDistanceP95[edge] << " residual_p95_dip=" <<
						toDip(vision.edgeDistanceP95[edge]) << '\n';
				}
				for (std::size_t strokeIndex = 0;
					strokeIndex < vision.inputStrokeCount && strokeIndex < vision.strokes.size();
					++strokeIndex)
				{
					const CV::ShapeRecognitionStrokeDiagnostics& stroke = vision.strokes[strokeIndex];
					output << "[ShapeRecognitionDataset] record=stroke_fit session_id=" << sessionId <<
						" pen_up_id=" << penUpId << " candidate_id=" << index <<
						" candidate_stroke_index=" << strokeIndex;
					if (strokeIndex < attempt.sourceItems.size())
						output << " stroke_id=" << attempt.sourceItems[strokeIndex].generation << ':' <<
							attempt.sourceItems[strokeIndex].index;
					output << " source_points=" << stroke.sourcePointCount << " sampled_points=" <<
						stroke.sampledPointCount << " path_px=" << stroke.pathLength << " path_dip=" <<
						toDip(stroke.pathLength) << " on_edge_ratio=" << stroke.onEdgeRatio <<
						" edge_contribution_px=[" << stroke.edgeContributionLength[0] << ',' <<
						stroke.edgeContributionLength[1] << ',' << stroke.edgeContributionLength[2] <<
						',' << stroke.edgeContributionLength[3] << "] edge_points=[" <<
						stroke.edgePointCount[0] << ',' << stroke.edgePointCount[1] << ',' <<
						stroke.edgePointCount[2] << ',' << stroke.edgePointCount[3] << "]\n";
					for (std::size_t offset = 0; offset < stroke.sampledPoints.size(); offset += kLoggedPointsPerRecord)
					{
						const std::size_t count = (std::min)(kLoggedPointsPerRecord, stroke.sampledPoints.size() - offset);
						output << "[ShapeRecognitionDataset] record=stroke_fit_points session_id=" << sessionId <<
							" pen_up_id=" << penUpId << " candidate_id=" << index <<
							" candidate_stroke_index=" << strokeIndex << " offset=" << offset <<
							" count=" << count << " sampled_points_dip=[";
						for (std::size_t pointIndex = 0; pointIndex < count; ++pointIndex)
						{
							if (pointIndex != 0) output << ',';
							const CV::InkPoint& point = stroke.sampledPoints[offset + pointIndex];
							output << '(' << xDip(point.x) << ':' << yDip(point.y) << ':' <<
								toDip(point.width) << ')';
						}
						output << "]\n";
					}
				}
				for (std::size_t m = 0; m < vision.hypothesisCount; ++m)
				{
					const auto& model = vision.hypotheses[m];
					output << "[ShapeRecognitionDataset] record=model session_id=" << sessionId <<
						" pen_up_id=" << penUpId << " candidate_id=" << index <<
						" model=" << CV::ShapeModelKindName(model.model) << " sides=" << model.sides <<
						" quality=" << model.quality << " base_quality=" << model.baseQuality <<
						" curvature_evidence=" << model.curvatureEvidence << " curvature_penalty=" << model.curvaturePenalty <<
						" residual=" << model.residual << " coverage=" << model.coverage << " inlier_ratio=" << model.inlierRatio <<
						" eligible=" << model.eligible << " can_correct=" << model.canCorrect <<
						" output=" << CV::ShapeTypeName(model.outputType) <<
						" variant=" << CV::ShapeVariantName(model.geometry.variant) <<
						" reject_reason=" << CV::ShapeRecognitionRejectReasonName(model.rejectionReason) <<
						" failed_conditions=[";
					for (std::size_t failure = 0; failure < model.failureCount; ++failure)
					{
						if (failure) output << ',';
						output << CV::ShapeRecognitionRejectReasonName(model.failures[failure]);
					}
					// 闭合：缺口、尾巴与路径长度比，连同各自的限度；规整：摆正与吸附及其位移。
					output << "] tolerance_dip=" << model.toleranceDip <<
						" perimeter_dip=" << model.perimeterDip << " path_ratio=" << model.pathPerimeterRatio <<
						" largest_gap_dip=" << model.largestGapDip << " gap_limit_dip=" << model.gapLimitDip <<
						" total_gap_dip=" << model.totalGapDip << " total_gap_limit_dip=" << model.totalGapLimitDip <<
						" tail_count=" << model.tailCount << " longest_tail_dip=" << model.longestTailDip <<
						" tail_limit_dip=" << model.tailLimitDip << " trimmed_points=" << model.trimmedPointCount <<
						" min_edge_coverage=" << model.minimumEdgeCoverage <<
						" min_stroke_on_edge=" << model.minimumStrokeOnEdgeRatio <<
						" longest_detour_dip=" << model.longestDetourDip << " detour_limit_dip=" << model.detourLimitDip <<
						" largest_edge_bend_deg=" << model.largestEdgeBendDegrees <<
						" vertex_deviation=" << model.vertexDeviationRatio <<
						" strict_residual=" << model.strictResidual <<
						" structure_confirmed=" << model.structureConfirmed <<
						" structure_residual=" << model.structureResidual <<
						" structure_angle_deg=[" << model.structureMinimumAngleDegrees << ',' << model.structureMaximumAngleDegrees << ']' <<
						" structure_min_edge_ratio=" << model.structureMinimumEdgeRatio <<
						" deformation_dip=" << model.deformationDip << " deformation_limit_dip=" << model.deformationLimitDip <<
						" fitted_angle_deg=" << model.fittedAngleDegrees <<
						" snap_displacement_dip=" << model.snapDisplacementDip <<
						" rotation_snapped=" << model.rotationSnapped << " aspect_snapped=" << model.aspectSnapped <<
						" geometry_center_px=(" << model.geometry.center.x << ':' << model.geometry.center.y <<
						") geometry_size_px=(" << model.geometry.width << ':' << model.geometry.height <<
						") geometry_rotation_deg=" << model.geometry.rotation * 57.29578f <<
						" geometry_radius_px=" << model.geometry.radius <<
						" square=" << model.geometry.square << " circle=" << model.geometry.circle <<
						" geometry_vertices_px=[";
					// 三角形与四边形规整后的顶点；其它图形为空。
					const std::size_t outputVertices = model.outputType == CV::ShapeType::Triangle ? 3 :
						model.outputType == CV::ShapeType::Quadrilateral ? 4 : 0;
					for (std::size_t v = 0; v < outputVertices; ++v)
					{
						const CV::InkPoint& point = outputVertices == 3 ? model.geometry.triangle[v] : model.geometry.quad[v];
						output << (v ? "," : "") << '(' << point.x << ':' << point.y << ')';
					}
					output << "] fitted_corners_px=[";
					for (std::size_t c = 0; c < model.fittedCorners.size(); ++c)
					{
						if (c) output << ',';
						output << '(' << model.fittedCorners[c].x << ':' << model.fittedCorners[c].y << ')';
					}
					output << "] correction_bounds_px=[" << model.correction.left << ',' << model.correction.top << ',' <<
						model.correction.right << ',' << model.correction.bottom << "]\n";
				}
				output << "[ShapeRecognitionDataset] record=selection session_id=" << sessionId <<
					" pen_up_id=" << penUpId << " candidate_id=" << index << " scalar_px_basis=geometric_mean_dpi model_margin=" << vision.modelMargin <<
					" dip_per_pixel_x=" << vision.context.dipPerPixelX << " dip_per_pixel_y=" << vision.context.dipPerPixelY <<
					" physical_trusted=" << vision.context.physicalScaleTrusted <<
					" scale_fallback=" << CV::ShapeScaleFallbackReasonName(vision.context.scaleFallbackReason) <<
					" mm_per_dip_x=" << vision.context.millimetersPerDipX << " mm_per_dip_y=" << vision.context.millimetersPerDipY <<
					" surface_long_edge_mm=" << vision.context.surfaceLongEdgeMillimeters <<
					" device_mode=" << (vision.context.deviceMode == CV::ShapeDeviceMode::LargeTouch ? "large_touch" : "desktop") <<
					" context_input_class=" << CV::ShapeInputClassName(vision.context.inputClass) <<
					" screen_short_side_dip=" << vision.context.screenShortSideDip << '\n';
				// 当次生效的参数档：按输入类别与物理标尺解析后的全部数值。
				output << "[ShapeRecognitionDataset] record=thresholds session_id=" << sessionId <<
					" pen_up_id=" << penUpId << " candidate_id=" << index <<
					" input_class=" << CV::ShapeInputClassName(threshold.inputClass) <<
					" physical_applied=" << threshold.physicalScaleApplied << " max_strokes=" <<
					threshold.maximumStrokeCount << " max_points_per_stroke=" <<
					threshold.maximumPointsPerStroke << " max_sampled_points=" <<
					threshold.maximumTotalSampledPoints << " resample_spacing_dip=" <<
					threshold.resampleSpacingDip << " min_short_dip=" <<
					threshold.minimumShortSideDip << " min_short_width_multiple=" <<
					threshold.minimumShortSideWidthMultiple << " max_aspect=" <<
					threshold.maximumAspectRatio << " quad_epsilon_ratios=[" <<
					threshold.approximationEpsilonRatios[0] << ',' <<
					threshold.approximationEpsilonRatios[1] << ',' <<
					threshold.approximationEpsilonRatios[2] << ',' <<
					threshold.approximationEpsilonRatios[3] << "] edge_band_dip=[" <<
					threshold.minimumEdgeBandDip << ',' << threshold.maximumEdgeBandDip <<
					"] edge_band_short_ratio=" << threshold.edgeBandShortSideRatio <<
					" max_edge_band_short_ratio=" << threshold.maximumEdgeBandShortSideRatio <<
					" edge_band_width_multiple=" << threshold.edgeBandWidthMultiple <<
					" min_edge_coverage=" << threshold.minimumEdgeCoverage << " path_ratio=[" <<
					threshold.minimumPathPerimeterRatio << ',' <<
					threshold.maximumPathPerimeterRatio << "] max_single_stroke_path_ratio=" <<
					threshold.maximumSingleStrokePathRatio << " min_confidence=" <<
					threshold.minimumConfidence << " min_model_margin=" << threshold.minimumModelMargin <<
					" max_gap_perimeter_ratio=" << threshold.maximumGapPerimeterRatio <<
					" max_total_gap_perimeter_ratio=" << threshold.maximumTotalGapPerimeterRatio <<
					" max_tail_perimeter_ratio=" << threshold.maximumTailPerimeterRatio <<
					" corner_zone_edge_ratio=" << threshold.cornerZoneEdgeRatio <<
					" max_snap_angle_deg=" << threshold.maximumSnapAngleDegrees <<
					" max_snap_displacement_ratio=" << threshold.maximumSnapDisplacementRatio <<
					" square_aspect_tolerance=" << threshold.squareAspectTolerance <<
					" circle_aspect_tolerance=" << threshold.circleAspectTolerance <<
					" max_deformation_tolerance_multiple=" << threshold.maximumDeformationToleranceMultiple <<
					" max_polygon_vertex_deviation_ratio=" << threshold.maximumPolygonVertexDeviationRatio <<
					" max_confirmed_polygon_vertex_deviation_ratio=" << threshold.maximumConfirmedPolygonVertexDeviationRatio <<
					" equilateral_side_tolerance=" << threshold.equilateralSideTolerance <<
					" isosceles_side_tolerance=" << threshold.isoscelesSideTolerance <<
					" right_angle_tolerance_deg=" << threshold.rightAngleToleranceDegrees <<
					" parallel_tolerance_deg=" << threshold.parallelToleranceDegrees <<
					" rhombus_side_tolerance=" << threshold.rhombusSideTolerance <<
					" trapezoid_base_angle_tolerance_deg=" << threshold.trapezoidBaseAngleToleranceDegrees <<
					" curvature_evidence_weight=" << threshold.curvatureEvidenceWeight <<
					" min_stroke_on_edge=" << threshold.minimumStrokeOnEdgeRatio <<
					" max_detour_perimeter_ratio=" << threshold.maximumDetourPerimeterRatio << '\n';
				output << "[ShapeRecognitionDataset] record=outcome session_id=" << sessionId <<
					" pen_up_id=" << penUpId << " candidate_id=" << index << " outcome=" <<
					outcome << " accepted=" << vision.accepted << " reject_reason=" <<
					CV::ShapeRecognitionRejectReasonName(vision.rejectionReason) <<
					" primary_reject_reason=" <<
					CV::ShapeRecognitionRejectReasonName(vision.rejectionReason) <<
					" failed_conditions=[";
				for (std::size_t failure = 0; failure < vision.failedConditionCount; ++failure)
				{
					if (failure != 0) output << ',';
					output << CV::ShapeRecognitionRejectReasonName(vision.failedConditions[failure]);
				}
				output << "]\n";
			}
			output << "[ShapeRecognitionDataset] record=pen_up_end session_id=" << sessionId <<
				" pen_up_id=" << penUpId << " accepted=" << diagnostics.accepted <<
				" accepted_strokes=" << diagnostics.acceptedStrokeCount <<
				" accepted_type=" << CV::ShapeTypeName(diagnostics.acceptedType) <<
				" selection_reason=" << CV::ShapeRecognitionRejectReasonName(diagnostics.selectionReason) <<
				" selection_margin=" << diagnostics.selectionMargin <<
				" full_evaluations=" << diagnostics.attempts.size() <<
				" elapsed_us=" << diagnostics.elapsedMicroseconds <<
				" proposal_id=" << diagnostics.proposalId << " queue_us=" << diagnostics.queueMicroseconds <<
				" compute_us=" << diagnostics.computeMicroseconds << " pause_us=" << diagnostics.pausedMicroseconds;
			// 块的行数（含本行）：回放据此识别被截断的块。
			std::string text = output.str();
			const std::size_t lines = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n')) + 1;
			text += " lines=" + std::to_string(lines) + "\n";
			return text;
		}
	}

	ShapeCorrectionPlan::ShapeCorrectionPlan(std::vector<RenderItemId> sources,
		InkStroke stroke, StrokeTileFootprint replacementFootprint,
		float score) noexcept
		: sourceItems(std::move(sources)), replacement(std::move(stroke)),
		footprint(std::move(replacementFootprint)), confidence(score) {}

	ShapeRecognitionScaleSnapshot CaptureShapeRecognitionScale(
		const SpeedEraser::DisplayScale& display, const SpeedEraser::InputSource& source) noexcept
	{
		ShapeRecognitionScaleSnapshot result;
		result.context.dipPerPixelX = display.dipPerPixelX;
		result.context.dipPerPixelY = display.dipPerPixelY;
		result.displayGeneration = display.generation; result.monitor = display.monitor;
		result.sourceGeneration = source.generation; result.sourceContext = source.contextId;
		result.sourceCursor = source.cursorId; result.sourceKind = static_cast<std::uint32_t>(source.kind);
		result.physicalAvailable = display.physicalAvailable && display.logicalOutputKnown &&
			display.monitor != 0 && display.pixelWidth > 0 && display.pixelHeight > 0 &&
			std::isfinite(display.dipPerPixelX) && std::isfinite(display.dipPerPixelY) &&
			display.dipPerPixelX > 0 && display.dipPerPixelY > 0 &&
			std::isfinite(display.cmPerPixelX) && std::isfinite(display.cmPerPixelY) &&
			display.cmPerPixelX > 0 && display.cmPerPixelY > 0;
		if (result.physicalAvailable && display.dipPerPixelX > 0 && display.dipPerPixelY > 0)
		{
			result.context.millimetersPerDipX = 10 * display.cmPerPixelX / display.dipPerPixelX;
			result.context.millimetersPerDipY = 10 * display.cmPerPixelY / display.dipPerPixelY;
		}
		const bool direct = source.kind == SpeedEraser::SourceKind::IntegratedPen || source.kind == SpeedEraser::SourceKind::Touch;
		const bool recognized = source.recognition != SpeedEraser::SourceRecognition::Unknown && source.recognition != SpeedEraser::SourceRecognition::Conflict;
		const bool mapped = source.mappedMonitor == display.monitor && source.mappedMonitor != 0 &&
			source.mappedWidth == display.pixelWidth && source.mappedHeight == display.pixelHeight &&
			source.mappedLeft == display.desktopLeft && source.mappedTop == display.desktopTop;
		result.context.physicalScaleTrusted = result.physicalAvailable && direct && recognized && mapped;
		result.context.scaleFallbackReason = !result.physicalAvailable ? CV::ShapeScaleFallbackReason::PhysicalUnavailable :
			!direct ? CV::ShapeScaleFallbackReason::IndirectInput : !recognized ? CV::ShapeScaleFallbackReason::UnrecognizedSource :
			!mapped ? CV::ShapeScaleFallbackReason::MappingMismatch : CV::ShapeScaleFallbackReason::None;
		// 输入类别只取可靠识别的来源；识别不出时按间接输入的参数档。
		result.context.inputClass = !recognized ? CV::ShapeInputClass::Indirect :
			source.kind == SpeedEraser::SourceKind::IntegratedPen ? CV::ShapeInputClass::ScreenPen :
			source.kind == SpeedEraser::SourceKind::Touch ? CV::ShapeInputClass::DirectTouch : CV::ShapeInputClass::Indirect;
		if (result.physicalAvailable)
			result.context.surfaceLongEdgeMillimeters = 10 * std::max(
				display.cmPerPixelX * static_cast<float>(display.pixelWidth),
				display.cmPerPixelY * static_cast<float>(display.pixelHeight));
		return result;
	}

	CV::ShapeRecognitionContext ResolveShapeRecognitionContext(
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance,
		std::span<const RenderItemId> items) noexcept
	{
		auto result = current.context;
		result.physicalScaleTrusted = false;
		// 全部笔画都有来源记录且类别一致时才采用该类别。
		result.inputClass = CV::ShapeInputClass::Indirect;
		bool classKnown = !items.empty();
		CV::ShapeInputClass inputClass = CV::ShapeInputClass::Indirect;
		for (std::size_t index = 0; classKnown && index < items.size(); ++index)
		{
			const auto entry = std::find_if(provenance.begin(), provenance.end(), [&](const auto& value) { return value.item == items[index]; });
			if (entry == provenance.end()) classKnown = false;
			else if (index == 0) inputClass = entry->scale.context.inputClass;
			else classKnown = entry->scale.context.inputClass == inputClass;
		}
		if (classKnown) result.inputClass = inputClass;
		if (!current.physicalAvailable) return result;
		result.scaleFallbackReason = CV::ShapeScaleFallbackReason::MissingProvenance;
		if (items.empty()) return result;
		const ShapeRecognitionScaleSnapshot* first = nullptr;
		for (const auto id : items)
		{
			const auto entry = std::find_if(provenance.begin(), provenance.end(), [&](const auto& value) { return value.item == id; });
			if (entry == provenance.end()) return result;
			const auto& scale = entry->scale;
			if (!scale.context.physicalScaleTrusted)
			{
				result.scaleFallbackReason = scale.context.scaleFallbackReason;
				return result;
			}
			if (scale.monitor != current.monitor ||
				scale.displayGeneration != current.displayGeneration ||
				scale.context.dipPerPixelX != current.context.dipPerPixelX || scale.context.dipPerPixelY != current.context.dipPerPixelY ||
				scale.context.millimetersPerDipX != current.context.millimetersPerDipX ||
				scale.context.millimetersPerDipY != current.context.millimetersPerDipY)
			{
				result.scaleFallbackReason = CV::ShapeScaleFallbackReason::DisplayChanged;
				return result;
			}
			// 手指多笔：每次接触的编号与代次本来就不同，只比较来源种类。
			if (first && scale.sourceKind != first->sourceKind)
			{
				result.scaleFallbackReason = CV::ShapeScaleFallbackReason::SourceChanged;
				return result;
			}
			first = &scale;
		}
		result.physicalScaleTrusted = true;
		result.scaleFallbackReason = CV::ShapeScaleFallbackReason::None;
		return result;
	}

	const char* RecognitionStrokeEndReasonName(RecognitionStrokeEndReason reason) noexcept
	{
		switch (reason)
		{
		case RecognitionStrokeEndReason::PenUp: return "pen_up";
		case RecognitionStrokeEndReason::ReconnectExpired: return "reconnect_expired";
		case RecognitionStrokeEndReason::Evicted: return "evicted";
		case RecognitionStrokeEndReason::AdmissionSeal: return "admission_seal";
		case RecognitionStrokeEndReason::PalmInterrupt: return "palm_interrupt";
		default: return "unknown";
		}
	}

	bool FinalizeRecognitionStrokeBounds(RecognitionStroke& stroke) noexcept
	{
		if (stroke.points.empty()) return false;
		const StoredInkPoint& first = stroke.points.front();
		stroke.bounds = { first.x, first.y, first.x, first.y };
		for (const StoredInkPoint& point : stroke.points)
		{
			stroke.bounds.left = std::min(stroke.bounds.left, point.x);
			stroke.bounds.top = std::min(stroke.bounds.top, point.y);
			stroke.bounds.right = std::max(stroke.bounds.right, point.x);
			stroke.bounds.bottom = std::max(stroke.bounds.bottom, point.y);
		}
		return true;
	}

	CV::ShapeRecognitionContext ResolveRecognitionGroupContext(
		std::span<const RecognitionStroke* const> group) noexcept
	{
		if (group.empty()) return {};
		const RecognitionStroke& newest = *group.back();
		// 显示快照与设备模式取最新一笔。
		auto result = newest.scale.context;
		result.deviceMode = newest.deviceMode;
		result.screenShortSideDip = newest.screenShortSideDip;
		result.physicalScaleTrusted = false;
		// 全部笔画都有来源记录且类别一致时才采用该类别，否则按间接输入的档。
		bool classKnown = true;
		const CV::ShapeInputClass firstClass = group.front()->scale.context.inputClass;
		for (const RecognitionStroke* stroke : group)
			classKnown = classKnown && stroke->hasProvenance && stroke->scale.context.inputClass == firstClass;
		result.inputClass = classKnown ? firstClass : CV::ShapeInputClass::Indirect;
		if (!newest.scale.physicalAvailable) return result;
		result.scaleFallbackReason = CV::ShapeScaleFallbackReason::MissingProvenance;
		for (const RecognitionStroke* stroke : group)
		{
			const ShapeRecognitionScaleSnapshot& scale = stroke->scale;
			if (!stroke->hasProvenance)
			{
				result.scaleFallbackReason = CV::ShapeScaleFallbackReason::MissingProvenance;
				return result;
			}
			if (!scale.context.physicalScaleTrusted)
			{
				result.scaleFallbackReason = scale.context.scaleFallbackReason;
				return result;
			}
			if (scale.monitor != newest.scale.monitor ||
				scale.displayGeneration != newest.scale.displayGeneration ||
				scale.context.dipPerPixelX != newest.scale.context.dipPerPixelX ||
				scale.context.dipPerPixelY != newest.scale.context.dipPerPixelY ||
				scale.context.millimetersPerDipX != newest.scale.context.millimetersPerDipX ||
				scale.context.millimetersPerDipY != newest.scale.context.millimetersPerDipY)
			{
				result.scaleFallbackReason = CV::ShapeScaleFallbackReason::DisplayChanged;
				return result;
			}
			// 手指多笔：每次接触的编号与代次本来就不同，只比较来源种类。
			if (scale.sourceKind != newest.scale.sourceKind)
			{
				result.scaleFallbackReason = CV::ShapeScaleFallbackReason::SourceChanged;
				return result;
			}
		}
		result.physicalScaleTrusted = true;
		result.scaleFallbackReason = CV::ShapeScaleFallbackReason::None;
		return result;
	}

	ShapeGroupRecognition::ShapeGroupRecognition(std::size_t count, const CV::ShapeHypothesis& winner,
		InkStroke stroke, StrokeTileFootprint footprint) noexcept
		: strokeCount(count), type(winner.outputType), variant(winner.geometry.variant),
		quality(winner.quality), replacement(std::move(stroke)), replacementFootprint(std::move(footprint)) {}

	std::vector<RecognitionStroke> CollectRecognitionStrokes(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance,
		ShapeCandidateCollectionStopReason& chainStop)
	{
		chainStop = ShapeCandidateCollectionStopReason::None;
		std::vector<RecognitionStroke> records;
		const std::span<const InkStroke> strokes = canvas.Strokes();
		std::optional<RenderItemId> currentId = history.LastVisibleItem();
		if (!currentId)
		{
			chainStop = ShapeCandidateCollectionStopReason::NoActiveItem;
			return records;
		}
		// 从最新一笔沿可见前驱链向前；历史条件不满足处即链条的终点。样式与几何相关性由识别本身判断。
		while (currentId && records.size() < kMaximumCandidateStrokeCount)
		{
			const RenderItemState* item = history.Find(*currentId);
			if (!item) { chainStop = ShapeCandidateCollectionStopReason::MissingHistoryItem; break; }
			if (!item->active) { chainStop = ShapeCandidateCollectionStopReason::InactiveItem; break; }
			if (!item->visible) { chainStop = ShapeCandidateCollectionStopReason::EffectivelyHiddenItem; break; }
			if (item->renderOnlyWhenLatest) { chainStop = ShapeCandidateCollectionStopReason::ConditionalItem; break; }
			if (item->strokeIndex >= strokes.size()) { chainStop = ShapeCandidateCollectionStopReason::StrokeIndexOutOfRange; break; }
			const InkStroke& stroke = strokes[item->strokeIndex];
			if (stroke.Style().inkType != StoredInkType::Pen || stroke.RenderOnlyWhenLatest())
			{
				chainStop = stroke.RenderOnlyWhenLatest()
					? ShapeCandidateCollectionStopReason::ConditionalItem
					: ShapeCandidateCollectionStopReason::NonPenStroke;
				break;
			}
			RecognitionStroke& record = records.emplace_back();
			record.item = item->id;
			record.strokeIndex = item->strokeIndex;
			record.itemBounds = item->pixelBounds;
			record.style = stroke.Style();
			record.points.assign(stroke.Points().begin(), stroke.Points().end());
			const auto entry = std::find_if(provenance.begin(), provenance.end(),
				[&](const ShapeStrokeProvenance& value) { return value.item == item->id; });
			record.hasProvenance = entry != provenance.end();
			record.scale = record.hasProvenance ? entry->scale : current;
			// 适配入口的设备模式与屏幕尺寸随标尺快照的上下文带入（回放据此还原大屏档）。
			record.deviceMode = record.scale.context.deviceMode;
			record.screenShortSideDip = record.scale.context.screenShortSideDip;
			if (!record.hasProvenance)
			{
				// 只有显示快照可用：不带来源的笔不能证明物理标尺可信。
				record.scale.context.physicalScaleTrusted = false;
			}
			(void)FinalizeRecognitionStrokeBounds(record);
			if (!item->previousVisibleIndex) { chainStop = ShapeCandidateCollectionStopReason::HistoryStart; break; }
			// inactive redo 项位于中间时属于隐藏分支，不能跨过它拼接候选。
			if (*item->previousVisibleIndex + 1 != item->id.index) { chainStop = ShapeCandidateCollectionStopReason::HiddenBranch; break; }
			currentId = history.Items()[*item->previousVisibleIndex].id;
		}
		if (chainStop == ShapeCandidateCollectionStopReason::None &&
			records.size() == kMaximumCandidateStrokeCount && currentId)
			chainStop = ShapeCandidateCollectionStopReason::MaximumCandidateCount;
		std::reverse(records.begin(), records.end());
		return records;
	}

	std::optional<ShapeGroupRecognition> RecognizeShapeGroup(
		std::span<const RecognitionStroke* const> window,
		const ShapeGroupRecognitionOptions& options,
		ShapeRecognitionDatasetDiagnostics* diagnostics) noexcept
	{
		const RecognitionStroke* newest = window.empty() ? nullptr : window.back();
		const CV::ShapeRecognitionContext baseContext = newest ? newest->scale.context : CV::ShapeRecognitionContext{};
		const float dpiScale = 1 / std::sqrt(baseContext.dipPerPixelX * baseContext.dipPerPixelY);
		if (diagnostics)
		{
			*diagnostics = {};
			diagnostics->dpiScale = dpiScale;
			diagnostics->context = baseContext;
			diagnostics->maximumFullEvaluations = options.maximumFullEvaluations;
		}
		// 仅诊断开启时计时；任何返回路径都记录本次识别耗时。
		struct ElapsedRecorder
		{
			ShapeRecognitionDatasetDiagnostics* diagnostics;
			std::int64_t startQpc;
			~ElapsedRecorder()
			{
				if (diagnostics) diagnostics->elapsedMicroseconds = ElapsedMicroseconds(startQpc);
			}
		} elapsedRecorder{ diagnostics, diagnostics ? CurrentQpc() : 0 };
		const auto cancelled = [&] { return options.cancellation && options.cancellation->Requested(); };
		try
		{
			if (!newest)
			{
				if (diagnostics) diagnostics->collectionStopReason = options.chainStop;
				return std::nullopt;
			}
			if (!std::isfinite(baseContext.dipPerPixelX) || !std::isfinite(baseContext.dipPerPixelY) ||
				baseContext.dipPerPixelX <= 0 || baseContext.dipPerPixelY <= 0)
			{
				if (diagnostics) diagnostics->collectionStopReason =
					ShapeCandidateCollectionStopReason::InvalidDpiScale;
				return std::nullopt;
			}
			// 回找：从最新一笔逐笔向前收集连续、样式一致的笔画；先按从新到旧收集。
			std::vector<LookbackStroke> candidates;
			candidates.reserve(kMaximumCandidateStrokeCount);
			const RecognitionStroke* reference = nullptr;
			float linkDistancePx = 0.0f, minimumShortSidePx = 0.0f;
			CV::ShapeRecognitionContext referenceContext = baseContext;
			ShapeCandidateCollectionStopReason stop = ShapeCandidateCollectionStopReason::None;
			for (std::size_t offset = 0; offset < window.size(); ++offset)
			{
				if (candidates.size() == kMaximumCandidateStrokeCount)
				{
					stop = ShapeCandidateCollectionStopReason::MaximumCandidateCount;
					break;
				}
				const RecognitionStroke& record = *window[window.size() - 1 - offset];
				const LookbackStroke lookback = MakeLookbackStroke(record);
				if (!reference)
				{
					reference = &record;
					const float referenceWidth = MedianStrokeWidth(record.points);
					if (!std::isfinite(referenceWidth) || referenceWidth <= 0.0f)
					{
						stop = ShapeCandidateCollectionStopReason::InvalidWidth;
						break;
					}
					// 连接距离与尺寸下限取最新一笔所属的参数档。
					const RecognitionStroke* single[] = { &record };
					referenceContext = ResolveRecognitionGroupContext(single);
					const CV::ShapeRecognitionThresholds thresholds =
						CV::ResolveShapeRecognitionThresholds(referenceContext);
					linkDistancePx = std::max(3.0f * thresholds.minimumEdgeBandDip,
						0.25f * thresholds.minimumShortSideDip) * dpiScale;
					// 闭合预筛的尺寸下限要与完整评估一致：停留时取停留档（最小短边减半）。
					// 闭合迹象要求笔迹离端点至少两倍连接距离：低于抬笔下限的小图形按“短边 / 抬笔下限”缩小连接距离（不低于停留下限的比例），
					// 不缩小时停留档允许的小图形永远过不了预筛；不小于抬笔下限时沿用原值，不比抬笔时更严。
					CV::ShapeRecognitionContext sizeContext = referenceContext;
					sizeContext.dwell = options.dwell;
					const float sizeMinimumDip = CV::ResolveShapeRecognitionThresholds(sizeContext).minimumShortSideDip;
					if (thresholds.minimumShortSideDip > 0.0f && sizeMinimumDip < thresholds.minimumShortSideDip)
						linkDistancePx *= std::clamp(ShortSide(lookback.bounds) / (thresholds.minimumShortSideDip * dpiScale),
							sizeMinimumDip / thresholds.minimumShortSideDip, 1.0f);
					// 尺寸下限还不得严于整组的档：多笔来源不一致时完整评估按间接输入档，标尺不一致时按屏幕比例档，取其中最宽松的。
					float prefilterMinimumDip = sizeMinimumDip;
					CV::ShapeRecognitionContext fallback = sizeContext;
					fallback.inputClass = CV::ShapeInputClass::Indirect;
					prefilterMinimumDip = (std::min)(prefilterMinimumDip, CV::ResolveShapeRecognitionThresholds(fallback).minimumShortSideDip);
					fallback = sizeContext;
					fallback.physicalScaleTrusted = false;
					prefilterMinimumDip = (std::min)(prefilterMinimumDip, CV::ResolveShapeRecognitionThresholds(fallback).minimumShortSideDip);
					minimumShortSidePx = prefilterMinimumDip * dpiScale;
				}
				else if (!StylesMatch(record.style, reference->style))
				{
					stop = ShapeCandidateCollectionStopReason::StyleMismatch;
					break;
				}
				// 不按“与已并入的笔是否相邻”提前结束：图形的笔画只要求是连续的一段，与笔顺无关
				// （先画两条对边时，它们要靠更早的笔才连得上）。夹着无关笔画的后缀由下面的连通判断排除。
				candidates.push_back(lookback);
				if (diagnostics)
				{
					++diagnostics->collectedStrokeCount;
					diagnostics->collectedPointCount += record.points.size();
				}
			}
			if (stop == ShapeCandidateCollectionStopReason::None) stop = options.chainStop;
			if (diagnostics) diagnostics->collectionStopReason = stop;
			if (candidates.empty() || !reference) return std::nullopt;
			std::reverse(candidates.begin(), candidates.end());
			if (diagnostics)
			{
				diagnostics->linkDistancePx = linkDistancePx;
				diagnostics->suffixLooksClosed.assign(candidates.size(), 0);
				diagnostics->strokes.reserve(candidates.size());
				for (const LookbackStroke& candidate : candidates)
					diagnostics->strokes.push_back(BuildLoggedStrokePath(*candidate.record, baseContext));
			}

			// 只对有闭合迹象的后缀做完整评估。有上限时取最近的几组，并为最大的一组留一个名额，
			// 避免前面几组都被拒时，更大的合法组排不上评估。
			const std::size_t limit = options.maximumFullEvaluations;
			const bool constrained = options.suffixStartAllowed.size() == window.size();
			std::vector<std::size_t> scheduled;
			std::size_t largestClosed = 0;
			for (std::size_t count = 1; count <= candidates.size(); ++count)
			{
				// 被代表的组整体进入或整体不进入：后缀只能从允许的位置开始。
				if (constrained && !options.suffixStartAllowed[window.size() - count]) continue;
				const std::span<const LookbackStroke> suffix(candidates.data() + (candidates.size() - count), count);
				if (!SuffixLooksClosed(suffix, linkDistancePx, minimumShortSidePx)) continue;
				if (diagnostics) diagnostics->suffixLooksClosed[count - 1] = 1;
				if (limit == 0 || scheduled.size() < limit) scheduled.push_back(count);
				largestClosed = count;
			}
			if (limit != 0 && scheduled.size() == limit) scheduled.back() = largestClosed;
			if (diagnostics) diagnostics->evaluatedSuffixes = scheduled;
			if (scheduled.empty()) return std::nullopt;

			std::vector<CV::ShapeHypothesis> hypotheses;
			hypotheses.reserve(std::min(CV::kMaximumShapeHypothesisCount, scheduled.size() * CV::kShapeModelKindCount));
			for (std::size_t slot = 0; slot < scheduled.size(); ++slot)
			{
				if (cancelled()) return std::nullopt;
				const std::size_t candidateCount = scheduled[slot];
				const auto beginIndex = candidates.size() - candidateCount;
				ShapeRecognitionAttemptDiagnostics* attempt = nullptr;
				if (diagnostics)
				{
					diagnostics->attempts.emplace_back(); attempt = &diagnostics->attempts.back();
					attempt->strokeCount = candidateCount;
					attempt->style = candidates.back().record->style;
					attempt->bounds = candidates[beginIndex].record->itemBounds;
				}
				std::vector<const RecognitionStroke*> group;
				std::vector<std::vector<CV::InkPoint>> owned(candidateCount);
				std::vector<CV::InkStrokeView> views;
				group.reserve(candidateCount); views.reserve(candidateCount);
				std::size_t pointCount = 0;
				bool overBudget = false;
				for (std::size_t i = 0; i < candidateCount; ++i)
				{
					const RecognitionStroke& record = *candidates[beginIndex + i].record;
					group.push_back(&record);
					if (record.points.size() > 1024 * 1024 - pointCount) { overBudget = true; break; }
					pointCount += record.points.size();
					owned[i].reserve(record.points.size());
					for (const auto& p : record.points) owned[i].push_back({ p.x,p.y,p.width });
					views.push_back({ owned[i] });
					if (attempt)
					{
						attempt->sourceItems.push_back(record.item); attempt->sourcePointCount += record.points.size();
						attempt->bounds.left = std::min(attempt->bounds.left, record.itemBounds.left);
						attempt->bounds.top = std::min(attempt->bounds.top, record.itemBounds.top);
						attempt->bounds.right = std::max(attempt->bounds.right, record.itemBounds.right);
						attempt->bounds.bottom = std::max(attempt->bounds.bottom, record.itemBounds.bottom);
					}
				}
				if (overBudget)
				{
					if (attempt) attempt->vision.rejectionReason = CV::ShapeRecognitionRejectReason::SourcePointLimit;
					continue;
				}
				auto context = ResolveRecognitionGroupContext(group);
				context.dwell = options.dwell;
				auto evaluation = CV::EvaluateInkShapes(views, context, attempt ? &attempt->vision : nullptr, options.cancellation);
				if (evaluation.selection.rejectionReason == CV::ShapeRecognitionRejectReason::Cancelled) return std::nullopt;
				// 整组因尺寸否决时，它的假设只留作诊断，不进入跨后缀的仲裁。
				if (!evaluation.vetoed)
					for (std::size_t i = 0; i < evaluation.count && hypotheses.size() < CV::kMaximumShapeHypothesisCount; ++i)
					{
						auto h = evaluation.hypotheses[i]; h.group = candidateCount;
						hypotheses.push_back(h);
					}
				if (attempt && evaluation.result.type != CV::ShapeType::Unknown)
					attempt->outcome = ShapeRecognitionAttemptOutcome::NotSelected;
			}
			if (cancelled()) return std::nullopt;
			// 全部候选组评估完才选结果；未支持输出的闭合模型同样保留竞争资格。
			// 最终仲裁按本次任务的档位：停留时最低置信度与组内评估一样放宽，不能退回抬笔档。
			CV::ShapeRecognitionContext selectionContext = referenceContext;
			selectionContext.dwell = options.dwell;
			const auto selection = CV::SelectShapeHypothesis(hypotheses, selectionContext);
			if (diagnostics) { diagnostics->selectionReason = selection.rejectionReason; diagnostics->selectionMargin = selection.margin; }
			if (selection.rejectionReason != CV::ShapeRecognitionRejectReason::None) return std::nullopt;
			const auto& winner = hypotheses[selection.index];
			const auto beginIndex = candidates.size() - winner.group;
			ShapeRecognitionAttemptDiagnostics* attempt = nullptr;
			if (diagnostics)
				for (std::size_t slot = 0; slot < scheduled.size() && slot < diagnostics->attempts.size(); ++slot)
					if (scheduled[slot] == winner.group) attempt = &diagnostics->attempts[slot];
			std::vector<float> widths;
			for (std::size_t i = beginIndex; i < candidates.size(); ++i)
				for (const auto& point : candidates[i].record->points) if (point.width > 0) widths.push_back(point.width);
			if (widths.empty())
			{
				if (attempt) attempt->outcome = ShapeRecognitionAttemptOutcome::MissingReplacementWidth;
				return std::nullopt;
			}
			auto median = widths.begin() + widths.size() / 2;
			std::nth_element(widths.begin(), median, widths.end());
			const float width = *median;
			if (attempt) attempt->representativeWidth = width;
			std::optional<InkStroke> replacement = BuildCorrectionStroke(winner,
				candidates.back().record->style, width, dpiScale);
			if (!replacement)
			{
				if (attempt) attempt->outcome = ShapeRecognitionAttemptOutcome::InvalidReplacement;
				return std::nullopt;
			}
			auto footprint = BuildStrokeTileFootprint(*replacement);
			if (!footprint)
			{
				if (attempt) attempt->outcome = ShapeRecognitionAttemptOutcome::FootprintFailed;
				return std::nullopt;
			}
			if (attempt)
			{
				attempt->outcome = ShapeRecognitionAttemptOutcome::Accepted;
				diagnostics->accepted = true; diagnostics->acceptedStrokeCount = winner.group;
				diagnostics->acceptedType = winner.outputType;
			}
			return ShapeGroupRecognition(winner.group, winner, std::move(*replacement), std::move(*footprint));
		}
		catch (...)
		{
			if (diagnostics)
			{
				if (diagnostics->attempts.empty())
					diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::UnexpectedException;
				else
					diagnostics->attempts.back().outcome =
						ShapeRecognitionAttemptOutcome::UnexpectedException;
			}
			return std::nullopt;
		}
	}

	std::optional<ShapeCorrectionPlan> BuildShapeCorrectionPlan(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance, ShapeRecognitionDatasetDiagnostics* diagnostics) noexcept
	{
		if (diagnostics)
		{
			*diagnostics = {};
			diagnostics->dpiScale = 1 / std::sqrt(current.context.dipPerPixelX * current.context.dipPerPixelY);
			diagnostics->context = current.context;
		}
		try
		{
			if (!std::isfinite(current.context.dipPerPixelX) || !std::isfinite(current.context.dipPerPixelY) ||
				current.context.dipPerPixelX <= 0 || current.context.dipPerPixelY <= 0)
			{
				if (diagnostics) diagnostics->collectionStopReason =
					ShapeCandidateCollectionStopReason::InvalidDpiScale;
				return std::nullopt;
			}
			ShapeCandidateCollectionStopReason chainStop = ShapeCandidateCollectionStopReason::None;
			const std::vector<RecognitionStroke> records =
				CollectRecognitionStrokes(canvas, history, current, provenance, chainStop);
			if (records.empty())
			{
				if (diagnostics) diagnostics->collectionStopReason = chainStop;
				return std::nullopt;
			}
			std::vector<const RecognitionStroke*> window;
			window.reserve(records.size());
			for (const RecognitionStroke& record : records) window.push_back(&record);
			ShapeGroupRecognitionOptions options;
			options.chainStop = chainStop;
			// 与识别线程一致：不限完整评估的次数（识别不再占用绘制线程）。
			options.maximumFullEvaluations = 0;
			std::optional<ShapeGroupRecognition> recognized = RecognizeShapeGroup(window, options, diagnostics);
			if (!recognized) return std::nullopt;
			// 来源是窗口末尾的若干笔；足迹并上来源项在历史里的足迹。
			std::vector<RenderItemId> sourceItems;
			StrokeTileFootprint footprint = std::move(recognized->replacementFootprint);
			for (std::size_t i = records.size() - recognized->strokeCount; i < records.size(); ++i)
			{
				const RenderItemState* item = history.Find(records[i].item);
				if (!item) return std::nullopt;
				sourceItems.push_back(item->id);
				IncludeFootprint(footprint, *item);
			}
			NormalizeTiles(footprint.undoTiles); NormalizeTiles(footprint.compositionTiles);
			return ShapeCorrectionPlan(std::move(sourceItems), std::move(recognized->replacement),
				std::move(footprint), recognized->quality);
		}
		catch (...)
		{
			if (diagnostics && diagnostics->attempts.empty())
				diagnostics->collectionStopReason = ShapeCandidateCollectionStopReason::UnexpectedException;
			return std::nullopt;
		}
	}

	std::optional<ShapeCorrectionPlan> BuildShapeCorrectionPlan(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history, float dpiScale,
		ShapeRecognitionDatasetDiagnostics* diagnostics) noexcept
	{
		ShapeRecognitionScaleSnapshot current;
		current.context.dipPerPixelX = current.context.dipPerPixelY = 1 / dpiScale;
		return BuildShapeCorrectionPlan(canvas, history, current, {}, diagnostics);
	}

	namespace
	{
		std::atomic<std::uint64_t> nextRecognitionProposalId = 1;

		std::size_t RecognitionRecordBytes(const RecognitionStroke& record) noexcept
		{
			return sizeof(RecognitionStroke) + record.points.size() * sizeof(StoredInkPoint) +
				record.motion.modeled.size() * sizeof(RecognitionMotionSample) +
				record.motion.input.size() * sizeof(RecognitionInputSample);
		}

		std::int64_t QpcMicroseconds(std::int64_t from, std::int64_t to) noexcept
		{
			LARGE_INTEGER frequency = {};
			if (!from || !to || !QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return -1;
			return (to - from) * 1000000 / frequency.QuadPart;
		}

		// 取消轮询：指定任务被取消或已请求停止。只读原子量，不取锁。
		struct RecognitionCancelState
		{
			const std::atomic<std::uint64_t>* cancelledJob = nullptr;
			const std::atomic<bool>* stop = nullptr;
			std::uint64_t job = 0;
			// 暂停：绘制线程置位后，计算在轮询处于这把锁上等待；恢复、取消与停止都在同一把锁下同步后通知。
			const std::atomic<bool>* paused = nullptr;
			std::mutex* mutex = nullptr;
			std::condition_variable* changed = nullptr;
			std::int64_t* pausedMicroseconds = nullptr;
		};

		bool PollRecognitionCancel(const void* state) noexcept
		{
			const auto* cancel = static_cast<const RecognitionCancelState*>(state);
			const auto requested = [cancel]
			{
				return cancel->stop->load(std::memory_order_acquire) ||
					cancel->cancelledJob->load(std::memory_order_acquire) == cancel->job;
			};
			if (requested()) return true;
			// 取消轮询兼作暂停点：计算是对任务快照的纯函数，在这里停住再继续不改变结果。
			if (cancel->paused && cancel->paused->load(std::memory_order_acquire))
			{
				const std::int64_t start = CurrentQpc();
				try
				{
					std::unique_lock lock(*cancel->mutex);
					cancel->changed->wait(lock, [&]
					{
						return !cancel->paused->load(std::memory_order_acquire) || requested();
					});
				}
				catch (...)
				{
					// 等待本身失败：不暂停，继续计算。
				}
				const std::int64_t waited = QpcMicroseconds(start, CurrentQpc());
				if (cancel->pausedMicroseconds && waited > 0) *cancel->pausedMicroseconds += waited;
			}
			return requested();
		}

		// 多笔线形的一笔：持有换算后的点列与运动样本，piece 引用它们（不可复制，避免悬空）。
		struct LinePieceData
		{
			std::vector<CV::InkPoint> points;
			std::vector<CV::LineModelSample> modeled;
			std::vector<CV::LineInputSample> input;
			CV::LinePiece piece;
			LinePieceData() = default;
			LinePieceData(const LinePieceData&) = delete;
			LinePieceData& operator=(const LinePieceData&) = delete;
		};

		void FillLinePiece(const RecognitionStroke& record, double fallbackFrequency, LinePieceData& data)
		{
			const RecognitionMotionBlock& motion = record.motion;
			const double frequency = motion.qpcFrequency > 0 ? static_cast<double>(motion.qpcFrequency) : fallbackFrequency;
			const auto seconds = [&](std::int64_t qpc) { return frequency > 0.0 ? static_cast<double>(qpc) / frequency : 0.0; };
			data.points.reserve(record.points.size());
			for (const StoredInkPoint& point : record.points) data.points.push_back({ point.x, point.y, point.width });
			data.modeled.reserve(motion.modeled.size());
			for (const RecognitionMotionSample& sample : motion.modeled)
				data.modeled.push_back({ sample.x, sample.y, sample.velocityX, sample.velocityY, sample.accelerationX, sample.accelerationY,
					sample.modelTime + static_cast<double>(sample.timeOffset), sample.phase, sample.segment });
			data.input.reserve(motion.input.size());
			for (const RecognitionInputSample& sample : motion.input)
				data.input.push_back({ sample.x, sample.y, frequency > 0.0 ? static_cast<double>(sample.qpc - motion.qpcOrigin) / frequency : 0.0,
					sample.phase, sample.synthetic, sample.segment });
			data.piece.points = data.points;
			data.piece.modeled = data.modeled;
			data.piece.input = data.input;
			data.piece.motionComplete = motion.captured && !motion.truncated && frequency > 0.0;
			data.piece.startTime = seconds(motion.captured ? motion.qpcOrigin : record.commitQpc);
			data.piece.endTime = seconds(motion.input.empty() ? record.commitQpc : motion.input.back().qpc);
		}

		// 书写语境用的一笔（画布 px 包围盒、平均笔宽、起止秒）：与末尾单笔直线判定同一取法。
		CV::LineContextStroke LineContextOf(const RecognitionStroke& record, double frequency)
		{
			const auto seconds = [&](std::int64_t qpc) { return frequency > 0.0 ? static_cast<double>(qpc) / frequency : 0.0; };
			CV::LineContextStroke stroke;
			stroke.left = record.bounds.left; stroke.top = record.bounds.top;
			stroke.right = record.bounds.right; stroke.bottom = record.bounds.bottom;
			double width = 0.0;
			for (const StoredInkPoint& point : record.points) width += point.width;
			stroke.width = record.points.empty() ? 0.0f : static_cast<float>(width / static_cast<double>(record.points.size()));
			stroke.startTime = seconds(record.motion.captured ? record.motion.qpcOrigin : record.commitQpc);
			stroke.endTime = seconds(record.motion.input.empty() ? record.commitQpc : record.motion.input.back().qpc);
			return stroke;
		}

		// 对任务窗口末尾那一笔做直线判定：点列与运动样本换算成判定输入；窗口里更早的笔画提供书写语境。
		// 时间轴统一为“QPC ÷ 频率”的秒；运动样本的时间是相对落笔的真实时间（模型时间 + 偏移、QPC − 落笔 QPC）。
		CV::LineRecognitionResult RecognizeTailLine(const RecognitionJob& job,
			const CV::ShapeRecognitionCancellation* cancellation, ShapeRecognitionDatasetDiagnostics::LineTrace* trace)
		{
			const RecognitionStroke& tail = *job.entries.back().record;
			const RecognitionMotionBlock& motion = tail.motion;
			const double frequency = motion.qpcFrequency > 0 ? static_cast<double>(motion.qpcFrequency) : 0.0;
			const auto seconds = [&](std::int64_t qpc) { return frequency > 0.0 ? static_cast<double>(qpc) / frequency : 0.0; };
			std::vector<CV::InkPoint> points;
			points.reserve(tail.points.size());
			for (const StoredInkPoint& point : tail.points) points.push_back({ point.x, point.y, point.width });
			std::vector<CV::LineModelSample> modeled;
			modeled.reserve(motion.modeled.size());
			for (const RecognitionMotionSample& sample : motion.modeled)
				modeled.push_back({ sample.x, sample.y, sample.velocityX, sample.velocityY, sample.accelerationX, sample.accelerationY,
					sample.modelTime + static_cast<double>(sample.timeOffset), sample.phase, sample.segment });
			std::vector<CV::LineInputSample> input;
			input.reserve(motion.input.size());
			for (const RecognitionInputSample& sample : motion.input)
				input.push_back({ sample.x, sample.y, frequency > 0.0 ? static_cast<double>(sample.qpc - motion.qpcOrigin) / frequency : 0.0,
					sample.phase, sample.synthetic, sample.segment });
			std::vector<CV::LineContextStroke> previous;
			previous.reserve(job.entries.size());
			for (std::size_t i = 0; i + 1 < job.entries.size(); ++i)
			{
				const RecognitionStroke& record = *job.entries[i].record;
				CV::LineContextStroke stroke;
				stroke.left = record.bounds.left; stroke.top = record.bounds.top;
				stroke.right = record.bounds.right; stroke.bottom = record.bounds.bottom;
				double width = 0.0;
				for (const StoredInkPoint& point : record.points) width += point.width;
				stroke.width = record.points.empty() ? 0.0f : static_cast<float>(width / static_cast<double>(record.points.size()));
				stroke.startTime = seconds(record.motion.captured ? record.motion.qpcOrigin : record.commitQpc);
				stroke.endTime = seconds(record.motion.input.empty() ? record.commitQpc : record.motion.input.back().qpc);
				previous.push_back(stroke);
			}
			const RecognitionStroke* group[] = { &tail };
			CV::LineRecognitionInput value;
			value.points = points;
			value.modeled = modeled;
			value.input = input;
			value.motionComplete = motion.captured && !motion.truncated && frequency > 0.0;
			value.context = ResolveRecognitionGroupContext(group);
			value.startTime = seconds(motion.qpcOrigin);
			value.previous = previous;
			value.cancellation = cancellation;
			value.dwell = job.dwell;
			value.holdPoint = job.holdPoint;
			if (trace)
			{
				trace->context = value.context;
				trace->startTime = value.startTime;
				trace->previous = previous;
			}
			return CV::RecognizeLine(value);
		}
	}

	bool CountsAsLiftLatency(const RecognitionProposal& proposal, std::uint64_t currentInteraction,
		bool hasFollowers) noexcept
	{
		return proposal.liftQpc > 0 && proposal.kind != RecognitionProposalKind::DashedLine && !hasFollowers &&
			!proposal.waitedForUser && proposal.pausedMicroseconds == 0 && proposal.interactionGeneration == currentInteraction;
	}

	std::optional<RecognitionProposal> RecognizeJob(const RecognitionJob& job,
		const CV::ShapeRecognitionCancellation* cancellation, bool& cancelled,
		ShapeRecognitionDatasetDiagnostics* diagnostics) noexcept
	{
		cancelled = false;
		try
		{
			const std::size_t count = job.entries.size();
			if (count == 0 || !job.entries.back().record || job.entries.back().group != 0) return std::nullopt;
			const auto findGroup = [&](std::uint32_t id) -> const RecognitionWindowGroup*
			{
				for (const RecognitionWindowGroup& group : job.groups) if (group.id == id) return &group;
				return nullptr;
			};
			std::vector<const RecognitionStroke*> view(count);
			for (std::size_t i = 0; i < count; ++i) view[i] = job.entries[i].record.get();
			// 允许的后缀起点：任何普通笔画；或任何被代表的组的首条（组在窗口里连续，后缀因此只会整组进出）。
			// 末尾总是新入库的普通笔画，所以从组首开始的后缀至少跟着一笔。多个组与普通笔画交错时同样可以一起再识别。
			std::vector<std::uint8_t> allowed(count, 0);
			for (std::size_t i = 0; i < count; ++i)
			{
				const std::uint32_t group = job.entries[i].group;
				if (group == 0) { allowed[i] = 1; continue; }
				const bool first = i == 0 || job.entries[i - 1].group != group;
				allowed[i] = job.reRecognition && first && findGroup(group) != nullptr;
			}
			// 停留纠正只纠正笔仍按着的这一笔：更早的笔只作直线判定的书写语境，不参与图形组合。
			if (job.dwell) for (std::size_t i = 0; i + 1 < count; ++i) allowed[i] = 0;
			// 虚线组的原稿是一串短节，不参与图形后缀：它与它之前的位置都不能作为图形后缀的起点。
			std::vector<std::uint8_t> shapeAllowed = allowed;
			for (std::size_t i = 0; i < count; ++i)
			{
				const RecognitionWindowGroup* group = job.entries[i].group ? findGroup(job.entries[i].group) : nullptr;
				// 箭头组同样不参与图形后缀。
				if (group && (group->kind == RecognitionGroupKind::DashedLine || group->kind == RecognitionGroupKind::Arrow))
					for (std::size_t k = 0; k <= i; ++k) shapeAllowed[k] = 0;
			}
			const RecognitionWindowEntry& newest = job.entries.back();
			const bool shapeEnabled = (job.switches & 1u) != 0;
			const std::int64_t startQpc = CurrentQpc();
			std::optional<ShapeGroupRecognition> result;
			if (shapeEnabled)
			{
				ShapeGroupRecognitionOptions options;
				options.maximumFullEvaluations = 0;
				options.suffixStartAllowed = shapeAllowed;
				options.cancellation = cancellation;
				options.dwell = job.dwell;
				result = RecognizeShapeGroup(view, options, diagnostics);
			}
			// 线形纠正（直线拉直位）：闭合图形没有胜出时，先看虚线，再看多笔直线与延伸，最后才是末尾单笔的直线判定。
			// 都只对普通笔迹（普通笔与硬笔都存成 Pen）、真实抬笔或续接到期结束的末尾；停留任务只做末尾单笔。
			std::optional<CV::LineRecognitionResult> line;
			bool lineResult = false;
			RecognitionProposalKind lineKind = RecognitionProposalKind::Line;
			CV::InkPoint lineStart = {}, lineEnd = {};
			float lineWidth = 0.0f;
			CV::LineUnits lineUnits = {};
			// 箭头结果：箭尖端、头部尺寸（线宽单位）、窗口之外的杆锚点。
			bool arrowTipAtEnd = true;
			float arrowHeadLength = 0.0f, arrowHeadWidth = 0.0f;
			std::optional<RenderItemId> arrowAnchor;
			const RecognitionStroke& tail = *newest.record;
			const bool lineTail = (job.switches & 2u) != 0 && tail.style.inkType == StoredInkType::Pen &&
				(tail.endReason == RecognitionStrokeEndReason::PenUp || tail.endReason == RecognitionStrokeEndReason::ReconnectExpired);
			// 线宽下限：参与笔画里最大的笔设定宽度（旧日志回放没有，为 0）。
			const auto nominalFloor = [&](std::size_t from)
			{
				float floor = 0.0f;
				for (std::size_t i = from; i < count; ++i)
					if (job.entries[i].record && std::isfinite(job.entries[i].record->nominalWidth))
						floor = (std::max)(floor, job.entries[i].record->nominalWidth);
				return floor;
			};
			// 被接受的多笔线形：构造替换并作为结果，胜出的是窗口末尾的 strokeCount 笔。
			// 线宽取判定给出的中位数，不低于笔的设定宽度；fixedWidth 非 0 时沿用落地线宽（延长、延伸）。虚线按平均密度铺满。
			const auto acceptLineGroup = [&](std::size_t strokeCount, const CV::LineGroupResult& group, RecognitionProposalKind kind,
				float fixedWidth = 0.0f)
			{
				const float width = fixedWidth > 0.0f ? fixedWidth : (std::max)(group.width, nominalFloor(count - strokeCount));
				const bool dashed = kind == RecognitionProposalKind::DashedLine;
				std::optional<InkStroke> replacement = BuildLineCorrectionStroke(group.start, group.end, tail.style, width,
					dashed ? draw3::shapes::LinePattern::Dashed : draw3::shapes::LinePattern::Solid,
					dashed ? group.dashLength : 0.0f, dashed ? group.dashGap : 0.0f);
				std::optional<StrokeTileFootprint> footprint = replacement ? BuildStrokeTileFootprint(*replacement) : std::nullopt;
				if (!footprint) return false;
				CV::ShapeHypothesis winner;
				winner.outputType = CV::ShapeType::Line;
				winner.quality = group.quality;
				result.emplace(strokeCount, winner, std::move(*replacement), std::move(*footprint));
				lineResult = true;
				lineKind = kind;
				lineStart = group.start;
				lineEnd = group.end;
				lineWidth = width;
				lineUnits = { group.features.tier, group.features.unitPerPixelX, group.features.unitPerPixelY };
				return true;
			};
			if (!result && lineTail && !job.dwell && !(cancellation && cancellation->Requested()))
			{
				// 末尾向前连续、样式相同的普通笔画；紧挨在它们前面的一个组（虚线组或直线组）可以整组带上（延长、延伸）。
				std::size_t runStart = count - 1;
				while (runStart > 0 && job.entries[runStart - 1].group == 0 && job.entries[runStart - 1].record &&
					StylesMatch(job.entries[runStart - 1].record->style, tail.style)) --runStart;
				const RecognitionWindowGroup* leading = nullptr;
				std::size_t groupBegin = runStart;
				if (runStart > 0 && job.entries[runStart - 1].group != 0)
				{
					const std::uint32_t id = job.entries[runStart - 1].group;
					const RecognitionWindowGroup* found = findGroup(id);
					groupBegin = runStart - 1;
					while (groupBegin > 0 && job.entries[groupBegin - 1].group == id) --groupBegin;
					bool styled = found != nullptr && allowed[groupBegin] != 0;
					for (std::size_t i = groupBegin; styled && i < runStart; ++i)
						styled = job.entries[i].record && StylesMatch(job.entries[i].record->style, tail.style);
					if (styled) leading = found;
				}
				const std::size_t first = leading ? groupBegin : runStart;
				const double fallbackFrequency = tail.motion.qpcFrequency > 0 ? static_cast<double>(tail.motion.qpcFrequency) : 0.0;
				std::vector<LinePieceData> data(count - first);
				std::vector<CV::LinePiece> pieces;
				pieces.reserve(data.size());
				for (std::size_t i = 0; i < data.size(); ++i)
				{
					FillLinePiece(*job.entries[first + i].record, fallbackFrequency, data[i]);
					pieces.push_back(data[i].piece);
				}
				// 续画已落地的虚线：组的原稿映射到落地时的那条线上（落地可能经过相邻拼接，有横移、沿线移动或旋转）——
				// 先投影到那条线，再沿线线性伸缩使原稿两端与落地两端重合，组内节长与间隔的比例不变；
				// 新节与组的接缝因此按看得见的端点量。只改判定用的副本，原稿不改，撤回仍显示原稿。
				if (leading && leading->kind == RecognitionGroupKind::DashedLine && leading->lineWidth > 0.0f)
				{
					const double ax = leading->lineStart.x, ay = leading->lineStart.y;
					const double dx = leading->lineEnd.x - ax, dy = leading->lineEnd.y - ay;
					const double length2 = dx * dx + dy * dy;
					double low = std::numeric_limits<double>::infinity(), high = -std::numeric_limits<double>::infinity();
					const auto along = [&](const CV::InkPoint& point) { return ((point.x - ax) * dx + (point.y - ay) * dy) / length2; };
					if (length2 > 0.0)
						for (std::size_t i = groupBegin; i < runStart; ++i)
							for (const CV::InkPoint& point : data[i - first].points)
							{
								low = (std::min)(low, along(point));
								high = (std::max)(high, along(point));
							}
					if (length2 > 0.0 && high - low > 1e-6)
						for (std::size_t i = groupBegin; i < runStart; ++i)
							for (CV::InkPoint& point : data[i - first].points)
							{
								const double t = (along(point) - low) / (high - low);
								point.x = static_cast<float>(ax + t * dx);
								point.y = static_cast<float>(ay + t * dy);
							}
				}
				const auto piecesFrom = [&](std::size_t from) { return std::span<const CV::LinePiece>(pieces).subspan(from - first); };
				const auto contextFrom = [&](std::size_t from)
				{
					return ResolveRecognitionGroupContext(std::span<const RecognitionStroke* const>(view).subspan(from));
				};
				std::optional<ShapeRecognitionDatasetDiagnostics::LineGroupTrace> dashedTrace, multiTrace;
				const auto trace = [&](std::optional<ShapeRecognitionDatasetDiagnostics::LineGroupTrace>& slot, const char* kind,
					std::size_t from, const CV::LineGroupResult& value)
				{
					if (diagnostics && (!slot || value.accepted)) slot = ShapeRecognitionDatasetDiagnostics::LineGroupTrace{ kind, count - from, value };
				};
				// 箭头：杆是紧挨着的直线组或虚线组；或者窗口从头部第一笔开始、这笔记录带着前一条形状直线的锚点。
				// 头部是杆之后的 1–4 笔普通笔画，颜色与杆一致（组杆由上面的样式检查保证）。成立时优先于虚线与多笔直线。
				{
					const std::size_t headCount = count - runStart;
					const RecognitionLineAnchor& anchor = job.entries[runStart].record->lineAnchor;
					const bool groupShaft = leading && leading->lineWidth > 0.0f &&
						(leading->kind == RecognitionGroupKind::Line || leading->kind == RecognitionGroupKind::DashedLine);
					const bool anchorShaft = !groupShaft && runStart == 0 && anchor.valid && anchor.width > 0.0f &&
						anchor.rgb == tail.style.fallbackRgb && anchor.opacity == tail.style.opacity;
					if ((groupShaft || anchorShaft) && headCount >= 1 && headCount <= 4)
					{
						CV::ArrowHeadInput input;
						input.shaftStart = groupShaft ? leading->lineStart : anchor.start;
						input.shaftEnd = groupShaft ? leading->lineEnd : anchor.end;
						input.shaftWidth = groupShaft ? leading->lineWidth : anchor.width;
						input.pieces = piecesFrom(runStart);
						input.context = contextFrom(runStart);
						input.cancellation = cancellation;
						const CV::ArrowHeadResult value = CV::RecognizeArrowHead(input);
						if (diagnostics) diagnostics->arrowTrace = ShapeRecognitionDatasetDiagnostics::ArrowTrace{
							groupShaft ? "group" : "anchor", headCount, value };
						if (value.accepted)
						{
							const bool dashedShaft = groupShaft && leading->kind == RecognitionGroupKind::DashedLine;
							std::optional<InkStroke> replacement = BuildArrowCorrectionStroke(input.shaftStart, input.shaftEnd,
								value.tipAtEnd, tail.style, input.shaftWidth,
								dashedShaft ? draw3::shapes::LinePattern::Dashed : draw3::shapes::LinePattern::Solid,
								value.headLength, value.headWidth);
							std::optional<StrokeTileFootprint> footprint = replacement ? BuildStrokeTileFootprint(*replacement) : std::nullopt;
							if (footprint)
							{
								CV::ShapeHypothesis winner;
								winner.outputType = CV::ShapeType::Line;
								winner.quality = value.quality;
								result.emplace(groupShaft ? count - groupBegin : count, winner, std::move(*replacement), std::move(*footprint));
								lineResult = true;
								lineKind = RecognitionProposalKind::Arrow;
								lineStart = input.shaftStart;
								lineEnd = input.shaftEnd;
								lineWidth = input.shaftWidth;
								lineUnits = { value.features.tier, value.features.unitPerPixelX, value.features.unitPerPixelY };
								arrowTipAtEnd = value.tipAtEnd;
								arrowHeadLength = value.headLength;
								arrowHeadWidth = value.headWidth;
								if (anchorShaft) arrowAnchor = anchor.item;
							}
						}
					}
				}
				// 虚线：续画延长已落地的虚线（组整体带上），否则末尾若干节从长到短找第一条成立的。
				if (!result && leading && leading->kind == RecognitionGroupKind::DashedLine)
				{
					CV::DashedLineInput input;
					input.pieces = piecesFrom(groupBegin);
					input.leadingGroupCount = runStart - groupBegin;
					input.context = contextFrom(groupBegin);
					input.cancellation = cancellation;
					const CV::LineGroupResult value = CV::RecognizeDashedLine(input);
					trace(dashedTrace, "dashed_extend", groupBegin, value);
					if (value.accepted) (void)acceptLineGroup(count - groupBegin, value, RecognitionProposalKind::DashedLine, leading->lineWidth);
				}
				for (std::size_t from = runStart; !result && from + 3 <= count; ++from)
				{
					CV::DashedLineInput input;
					input.pieces = piecesFrom(from);
					input.context = contextFrom(from);
					input.cancellation = cancellation;
					const CV::LineGroupResult value = CV::RecognizeDashedLine(input);
					trace(dashedTrace, "dashed", from, value);
					if (value.accepted) (void)acceptLineGroup(count - from, value, RecognitionProposalKind::DashedLine);
					if (value.reason == CV::LineGroupRejectReason::Cancelled) break;
				}
				// 多笔直线：先延伸紧挨着的已纠正直线（新笔不做运动判定），再看末尾若干笔原始手绘合成一条。
				if (!result && leading && leading->kind == RecognitionGroupKind::Line && leading->lineWidth > 0.0f && runStart < count)
				{
					CV::MultiStrokeLineInput input;
					input.pieces = piecesFrom(runStart);
					input.hasAnchor = true;
					input.anchorStart = leading->lineStart;
					input.anchorEnd = leading->lineEnd;
					input.anchorWidth = leading->lineWidth;
					input.context = contextFrom(runStart);
					input.cancellation = cancellation;
					const CV::LineGroupResult value = CV::RecognizeMultiStrokeLine(input);
					trace(multiTrace, "line_extend", groupBegin, value);
					if (value.accepted) (void)acceptLineGroup(count - groupBegin, value, RecognitionProposalKind::Line, leading->lineWidth);
				}
				if (!result && runStart + 2 <= count)
				{
					std::vector<CV::LineContextStroke> previous;
					previous.reserve(count);
					for (std::size_t i = 0; i < count; ++i) previous.push_back(LineContextOf(*job.entries[i].record, fallbackFrequency));
					for (std::size_t from = runStart; !result && from + 2 <= count; ++from)
					{
						CV::MultiStrokeLineInput input;
						input.pieces = piecesFrom(from);
						input.context = contextFrom(from);
						input.previous = std::span<const CV::LineContextStroke>(previous).first(from);
						input.cancellation = cancellation;
						const CV::LineGroupResult value = CV::RecognizeMultiStrokeLine(input);
						trace(multiTrace, "multi", from, value);
						if (value.accepted) (void)acceptLineGroup(count - from, value, RecognitionProposalKind::Line);
						if (value.reason == CV::LineGroupRejectReason::Cancelled) break;
					}
				}
				if (diagnostics)
				{
					if (dashedTrace) diagnostics->lineGroups.push_back(*dashedTrace);
					if (multiTrace) diagnostics->lineGroups.push_back(*multiTrace);
				}
			}
			if (!result && (job.switches & 2u) != 0 && tail.style.inkType == StoredInkType::Pen &&
				(job.dwell || tail.endReason == RecognitionStrokeEndReason::PenUp || tail.endReason == RecognitionStrokeEndReason::ReconnectExpired) &&
				!(cancellation && cancellation->Requested()))
			{
				if (diagnostics) diagnostics->lineTrace.emplace();
				line = RecognizeTailLine(job, cancellation, diagnostics ? &*diagnostics->lineTrace : nullptr);
				if (line->accepted)
				{
					std::vector<float> widths;
					widths.reserve(tail.points.size());
					for (const StoredInkPoint& point : tail.points) if (point.width > 0) widths.push_back(point.width);
					if (!widths.empty())
					{
						auto median = widths.begin() + static_cast<std::ptrdiff_t>(widths.size() / 2);
						std::nth_element(widths.begin(), median, widths.end());
						// 不低于笔的设定宽度：快画时笔宽随速度变细，中位数会偏细。
						if (std::isfinite(tail.nominalWidth) && tail.nominalWidth > *median) *median = tail.nominalWidth;
						std::optional<InkStroke> replacement = BuildLineCorrectionStroke(line->start, line->end, tail.style, *median);
						std::optional<StrokeTileFootprint> footprint = replacement ? BuildStrokeTileFootprint(*replacement) : std::nullopt;
						if (footprint)
						{
							CV::ShapeHypothesis winner;
							winner.outputType = CV::ShapeType::Line;
							winner.quality = line->quality;
							result.emplace(1, winner, std::move(*replacement), std::move(*footprint));
							lineResult = true;
							lineKind = RecognitionProposalKind::Line;
							lineStart = line->start;
							lineEnd = line->end;
							lineWidth = *median;
							lineUnits = { line->features.tier, line->features.unitPerPixelX, line->features.unitPerPixelY };
						}
					}
				}
			}
			const std::int64_t completeQpc = CurrentQpc();
			if (cancellation && cancellation->Requested())
			{
				cancelled = true;
				return std::nullopt;
			}
			std::optional<RecognitionProposal> proposal;
			if (result)
			{
				proposal.emplace();
				RecognitionProposal& value = *proposal;
				value.id = nextRecognitionProposalId.fetch_add(1, std::memory_order_relaxed);
				value.jobId = job.id;
				value.rewriteVersion = job.rewriteVersion;
				value.kind = lineResult ? lineKind : RecognitionProposalKind::Shape;
				if (lineResult)
				{
					value.hasLineGeometry = true;
					value.lineStart = value.lineFinalStart = lineStart;
					value.lineEnd = value.lineFinalEnd = lineEnd;
					value.lineWidth = lineWidth;
					value.lineUnits = lineUnits;
					value.arrowTipAtEnd = arrowTipAtEnd;
					value.arrowHeadLength = arrowHeadLength;
					value.arrowHeadWidth = arrowHeadWidth;
					value.anchorItem = arrowAnchor;
				}
				// 暂扣从最后一节的真实抬起算起（续接到期结束的笔，提交比抬起晚一个续接窗口）。
				// 运动采集被截断时最后的抬起可能没进数组，改用提交时刻。
				value.tailLiftQpc = newest.record->commitQpc;
				if (!newest.record->motion.truncated)
					for (auto it = newest.record->motion.input.rbegin(); it != newest.record->motion.input.rend(); ++it)
						if (it->phase == 2 && !it->synthetic) { value.tailLiftQpc = it->qpc; break; }
				value.liftQpc = newest.record->liftQpc;
				value.pageGuid = newest.record->pageGuid;
				value.sceneGeneration = newest.record->sceneGeneration;
				value.interactionGeneration = newest.record->interactionGeneration;
				value.contentStamp = newest.contentStampAfter;
				value.correctionVersion = job.switches;
				value.hapticCursorId = newest.record->hapticCursorId;
				const std::size_t begin = count - result->strokeCount;
				// 按入库顺序分段：连续属于同一个组的原稿合成一段，普通笔画各自一段；预期的可见末尾按段给出（组给代表项）。
				for (std::size_t i = begin; i < count; ++i)
				{
					const RecognitionWindowEntry& entry = job.entries[i];
					value.sourceOrigins.push_back(entry.record->originId);
					if (entry.group == 0)
					{
						value.segments.push_back({ false, {}, { entry.item }, { entry.record->originId } });
						value.expectedVisibleItems.push_back(entry.item);
						continue;
					}
					if (i == begin || job.entries[i - 1].group != entry.group)
					{
						const RecognitionWindowGroup* found = findGroup(entry.group);
						if (!found) return std::nullopt;
						value.segments.push_back({ true, found->representative, {}, {} });
						value.expectedVisibleItems.push_back(found->representative);
					}
					value.segments.back().items.push_back(entry.item);
					value.segments.back().origins.push_back(entry.record->originId);
				}
				// 窗口之外的杆：排在预期可见末尾的最前面，落地时与头部各笔一起原地标为条件原稿（不进入原稿身份）。
				if (value.anchorItem) value.expectedVisibleItems.insert(value.expectedVisibleItems.begin(), *value.anchorItem);
				value.result = std::move(result);
				value.enqueueQpc = newest.enqueueQpc;
				value.startQpc = startQpc;
				value.completeQpc = completeQpc;
			}
			if (diagnostics)
			{
				diagnostics->proposalId = proposal ? proposal->id : 0;
				diagnostics->queueMicroseconds = QpcMicroseconds(newest.enqueueQpc, startQpc);
				diagnostics->computeMicroseconds = QpcMicroseconds(startQpc, completeQpc);
				diagnostics->motionRecord = newest.record;
				diagnostics->line = std::move(line);
				if (lineResult)
				{
					diagnostics->accepted = true;
					diagnostics->acceptedStrokeCount = result ? result->strokeCount : 1;
					diagnostics->acceptedType = CV::ShapeType::Line;
				}
			}
			return proposal;
		}
		catch (...)
		{
			return std::nullopt;
		}
	}

	void RecognitionScheduler::Restart(const InkGuid& page, std::uint64_t scene) noexcept
	{
		valid_ = true;
		pageGuid_ = page;
		sceneGeneration_ = scene;
		lastStamp_ = 0;
		entries_.clear();
		groups_.clear();
		recordBytes_ = 0;
	}

	void RecognitionScheduler::Reset() noexcept
	{
		valid_ = false;
		lastStamp_ = 0;
		entries_.clear();
		groups_.clear();
		recordBytes_ = 0;
		// 在途任务的结果之后按编号被拒收；游标不回退，之后入库的记录原稿身份更大，照常处理。
		if (inFlightJob_) cursorOrigin_ = (std::max)(cursorOrigin_, inFlightTailOrigin_ + 1);
		inFlightJob_ = 0;
		inFlightTailOrigin_ = 0;
		++rewriteVersion_;
	}

	void RecognitionScheduler::Evict() noexcept
	{
		// 超过 20 条或记录总量超限时从最旧的一端淘汰；被代表的组整体淘汰，不拆开。
		while (entries_.size() > kMaximumCandidateStrokeCount ||
			(recordBytes_ > kMaximumRecordBytes && entries_.size() > 1))
		{
			const std::uint32_t group = entries_.front().group;
			const auto remove = [&](const RecognitionWindowEntry& entry)
			{
				const bool hit = group == 0 ? &entry == &entries_.front() : entry.group == group;
				if (hit && entry.record) recordBytes_ -= (std::min)(recordBytes_, RecognitionRecordBytes(*entry.record));
				return hit;
			};
			if (group == 0)
			{
				(void)remove(entries_.front());
				entries_.erase(entries_.begin());
				continue;
			}
			std::erase_if(entries_, remove);
			std::erase_if(groups_, [&](const RecognitionWindowGroup& value) { return value.id == group; });
		}
	}

	void RecognitionScheduler::AcceptRecord(RecognitionStrokeRef record, std::int64_t enqueueQpc) noexcept
	{
		if (!record) return;
		try
		{
			const RecognitionStroke& value = *record;
			// 追加前内容戳接不上（中间有撤回、擦除、别的提交等），或换了场景：先清空再放入。
			const bool continuous = valid_ && SameInkGuid(pageGuid_, value.pageGuid) &&
				sceneGeneration_ == value.sceneGeneration && lastStamp_ == value.contentStampBefore;
			if (!continuous) Restart(value.pageGuid, value.sceneGeneration);
			const std::size_t bytes = RecognitionRecordBytes(value);
			entries_.push_back({ record, value.item, value.contentStampBefore, value.contentStampAfter, 0, enqueueQpc });
			recordBytes_ += bytes;
			lastStamp_ = value.contentStampAfter;
			Evict();
		}
		catch (...)
		{
			Reset();
		}
	}

	std::optional<RecognitionJob> RecognitionScheduler::NextJob(std::uint64_t switches, bool reRecognition,
		std::int64_t nowQpc) noexcept
	{
		if (inFlightJob_ || entries_.empty()) return std::nullopt;
		// 游标处（原稿身份不小于游标的第一条普通笔画）；被代表的原稿不再作为末尾。
		std::size_t tail = entries_.size();
		for (std::size_t i = 0; i < entries_.size(); ++i)
		{
			const RecognitionWindowEntry& entry = entries_[i];
			if (entry.record && entry.record->originId >= cursorOrigin_ && entry.group == 0) { tail = i; break; }
		}
		if (tail == entries_.size()) return std::nullopt;
		const std::uint64_t origin = entries_[tail].record->originId;
		try
		{
			RecognitionJob job;
			job.id = nextJob_++;
			job.rewriteVersion = rewriteVersion_;
			job.switches = switches;
			job.reRecognition = reRecognition;
			job.entries.assign(entries_.begin(), entries_.begin() + static_cast<std::ptrdiff_t>(tail + 1));
			job.groups = groups_;
			job.issueQpc = nowQpc;
			inFlightJob_ = job.id;
			inFlightTailOrigin_ = origin;
			return job;
		}
		catch (...)
		{
			// 构造失败只跳过这一笔。
			cursorOrigin_ = origin + 1;
			return std::nullopt;
		}
	}

	std::uint64_t RecognitionScheduler::InFlightJob() const noexcept
	{
		return inFlightJob_;
	}

	void RecognitionScheduler::RewindCursor(std::uint64_t origin) noexcept
	{
		if (!inFlightJob_) cursorOrigin_ = (std::min)(cursorOrigin_, origin);
	}

	bool RecognitionScheduler::HasPendingRecord() const noexcept
	{
		for (const RecognitionWindowEntry& entry : entries_)
			if (entry.record && entry.record->originId >= cursorOrigin_ && entry.group == 0) return true;
		return false;
	}

	void RecognitionScheduler::Settle(std::uint64_t jobId) noexcept
	{
		if (!jobId || jobId != inFlightJob_) return;
		cursorOrigin_ = (std::max)(cursorOrigin_, inFlightTailOrigin_ + 1);
		inFlightJob_ = 0;
		inFlightTailOrigin_ = 0;
	}

	void RecognitionScheduler::ApplyLanding(const RecognitionLanding& landing) noexcept
	{
		const std::uint64_t tailOrigin = inFlightJob_ == landing.jobId ? inFlightTailOrigin_ : 0;
		Settle(landing.jobId);
		++rewriteVersion_;
		const auto restartAfter = [&]() noexcept
		{
			// 窗口接不上时从头开始，只接上内容戳；之后入库的笔照常识别。
			const InkGuid page = pageGuid_;
			const std::uint64_t scene = sceneGeneration_;
			const bool wasValid = valid_;
			Restart(page, scene);
			valid_ = wasValid;
			lastStamp_ = landing.contentStampAfter;
		};
		if (!valid_ || lastStamp_ != landing.baseContentStamp || landing.origins.empty()) { restartAfter(); return; }
		try
		{
			const auto find = [&](std::uint64_t origin) -> RecognitionWindowEntry*
			{
				for (RecognitionWindowEntry& entry : entries_)
					if (entry.record && entry.record->originId == origin) return &entry;
				return nullptr;
			};
			for (const std::uint64_t origin : landing.origins) if (!find(origin)) { restartAfter(); return; }
			for (const auto& restored : landing.restored) if (!find(restored.origin)) { restartAfter(); return; }
			// 参与识别的原稿合成一个新组，由纠正图形代表；被吸收的旧组随之消失。
			for (const std::uint64_t origin : landing.origins)
			{
				const std::uint32_t old = find(origin)->group;
				if (old) std::erase_if(groups_, [&](const RecognitionWindowGroup& value) { return value.id == old; });
			}
			const std::uint32_t id = nextGroup_++;
			for (const std::uint64_t origin : landing.origins) find(origin)->group = id;
			for (const auto& [origin, item] : landing.reappended)
				if (RecognitionWindowEntry* entry = find(origin)) entry->item = item;
			groups_.push_back({ id, landing.representative, landing.kind, landing.lineStart, landing.lineEnd, landing.lineWidth });
			// 原样恢复的后来各笔：仍是普通笔画，换上新的历史项与内容戳。
			for (const auto& restored : landing.restored)
			{
				RecognitionWindowEntry& entry = *find(restored.origin);
				entry.item = restored.item;
				entry.contentStampBefore = restored.contentStampBefore;
				entry.contentStampAfter = restored.contentStampAfter;
				entry.group = 0;
			}
			lastStamp_ = landing.contentStampAfter;
			// 被恢复的笔要按新窗口重新识别：游标回到第一笔被恢复的笔（严格晚于本次任务末尾）。
			if (!landing.restored.empty() && landing.restored.front().origin > tailOrigin)
				cursorOrigin_ = landing.restored.front().origin;
			Evict();
		}
		catch (...)
		{
			restartAfter();
		}
	}

	std::uint64_t RecognitionScheduler::RewriteVersion() const noexcept
	{
		return rewriteVersion_;
	}

	bool RecognitionScheduler::CollectFollowers(std::span<const std::uint64_t> sourceOrigins, std::uint64_t currentStamp,
		std::vector<RecognitionFollower>& followers) const noexcept
	{
		followers.clear();
		// 窗口的内容戳一直接到现在：其间每次历史变化都是一笔带记录的普通提交（撤回、擦除、图形工具等都会打断这条链）。
		if (!valid_ || lastStamp_ != currentStamp || sourceOrigins.empty()) return false;
		const auto find = [&](std::uint64_t origin)
		{
			for (std::size_t i = 0; i < entries_.size(); ++i)
				if (entries_[i].record && entries_[i].record->originId == origin) return i;
			return entries_.size();
		};
		// 提案的全部来源都还在窗口里：后来的笔太多、把来源挤出窗口时不延后（否则落地后窗口接不上，恢复的笔会漏识别）。
		for (const std::uint64_t origin : sourceOrigins) if (find(origin) == entries_.size()) return false;
		const std::size_t tail = find(sourceOrigins.back());
		try
		{
			for (std::size_t i = tail + 1; i < entries_.size(); ++i)
			{
				if (entries_[i].group != 0 || !entries_[i].record) return false;
				followers.push_back({ entries_[i].record->originId, entries_[i].item });
			}
		}
		catch (...)
		{
			followers.clear();
			return false;
		}
		return true;
	}

	std::size_t RecognitionScheduler::EntryCount() const noexcept
	{
		return entries_.size();
	}

	std::size_t RecognitionScheduler::GroupCount() const noexcept
	{
		return groups_.size();
	}

	std::uint64_t RecognitionScheduler::CursorOrigin() const noexcept
	{
		return cursorOrigin_;
	}

	struct ShapeRecognitionWorker::State
	{
		Options options;
		mutable std::mutex mutex;
		std::condition_variable changed;
		// 已接收、尚未开始计算的任务；同一时刻最多一个任务未交回（busy）。
		std::optional<RecognitionJob> job;
		bool busy = false;
		std::deque<RecognitionJobResult> results;
		// 以下控制信号：stop 与 cancelledJob 另供取消轮询无锁读取。
		std::atomic<std::uint64_t> cancelledJob = 0;
		std::atomic<bool> stop = false;
		// 绘制线程发布的暂停请求（后台识别优先级为“低”且画布有接触或平移时为真）。
		std::atomic<bool> paused = false;
		bool failed = false;
		// 待写的诊断文本：整块为单位，frontOffset 是首块已写出的字节数。
		std::deque<std::string> pendingLog;
		std::size_t pendingLogBytes = 0;
		std::size_t frontOffset = 0;
		std::size_t logWriteFailures = 0;
		std::size_t droppedLogBlocks = 0;
		// 每次写入最多等 50 ms，同一批最多试 20 次：新任务与停止不会被一次长时间的写入拖住。
		static constexpr unsigned kLogWriteTimeoutMilliseconds = 50;
		static constexpr std::size_t kMaximumLogWriteAttempts = 20;
		std::thread thread;
		int threadPriority = THREAD_PRIORITY_NORMAL; // 只由绘制线程读写

		explicit State(Options value) : options(value) {}

		// 识别线程的优先级只由绘制线程设置（启动、发任务、停止）。识别线程若自己降低，可能恰好晚于停止时的提升，
		// 或在持锁时降低后立刻被抢占，绘制线程都会等在一个得不到调度的线程上。
		void SetPriority(int desired) noexcept
		{
			if (desired != threadPriority && thread.joinable() && SetThreadPriority(thread.native_handle(), desired))
				threadPriority = desired;
		}

		void QueueLogLocked(std::string text) noexcept
		{
			try
			{
				pendingLogBytes += text.size();
				pendingLog.push_back(std::move(text));
				std::size_t dropped = 0;
				// 超限时丢弃最旧的整块；写了一半的块也整块丢弃（回放按缺少结尾跳过它）。
				while (pendingLogBytes > options.maximumPendingLogBytes && pendingLog.size() > 1)
				{
					pendingLogBytes -= pendingLog.front().size();
					pendingLog.pop_front();
					frontOffset = 0;
					logWriteFailures = 0;
					++dropped;
				}
				if (dropped)
				{
					std::string note = "[ShapeRecognition] dataset_dropped blocks=" + std::to_string(dropped) + "\n";
					pendingLogBytes += note.size();
					pendingLog.push_front(std::move(note));
				}
			}
			catch (...)
			{
				// 诊断文本分配失败只丢这一块。
			}
		}

		// 取下一批要写的文本（行边界，不超过一批），不推进位置；调用方持锁。
		// 待写队列只由识别线程自己改动，写入期间不会被别人改。
		std::string PeekLogChunkLocked()
		{
			std::string& front = pendingLog.front();
			std::string_view rest = std::string_view(front).substr(frontOffset);
			std::size_t length = (std::min)(rest.size(), kLogBatchBytes);
			if (length < rest.size())
			{
				const std::size_t lineEnd = rest.rfind('\n', length);
				if (lineEnd != std::string_view::npos && lineEnd > 0) length = lineEnd + 1;
				else
				{
					const std::size_t next = rest.find('\n', length);
					length = next == std::string_view::npos ? rest.size() : next + 1;
				}
			}
			return std::string(rest.substr(0, length));
		}

		void FinishLogChunkLocked(std::size_t length, bool written)
		{
			if (!written && ++logWriteFailures < kMaximumLogWriteAttempts) return;
			if (!written)
			{
				// 日志一直写不进去：放弃这一块的剩余部分（回放按缺少结尾跳过它），等之后有写入成功时再报告丢了几块。
				pendingLogBytes -= pendingLog.front().size();
				pendingLog.pop_front();
				frontOffset = 0;
				logWriteFailures = 0;
				++droppedLogBlocks;
				// 重试期间的超时不计丢弃，最终放弃时计一次。
				::Inkeys::Log::RecordDropped(::Inkeys::Log::Level::Info);
				return;
			}
			logWriteFailures = 0;
			if (droppedLogBlocks)
			{
				const std::size_t dropped = droppedLogBlocks;
				droppedLogBlocks = 0;
				try
				{
					std::string note = "[ShapeRecognition] dataset_dropped reason=log_write_failed blocks=" + std::to_string(dropped) + "\n";
					pendingLogBytes += note.size();
					pendingLog.push_back(std::move(note));
				}
				catch (...) {}
			}
			frontOffset += length;
			if (frontOffset >= pendingLog.front().size())
			{
				pendingLogBytes -= pendingLog.front().size();
				pendingLog.pop_front();
				frontOffset = 0;
			}
		}

		// 交回一个终态并唤醒绘制线程；结果放不下时仍要清掉 busy，绘制线程靠 Running() 与在途编号发现异常。
		void PostLocked(RecognitionJobResult result) noexcept
		{
			busy = false;
			try { results.push_back(std::move(result)); }
			catch (...) { failed = true; }
		}

		void Wake() noexcept
		{
			if (options.wake) options.wake(options.wakeContext);
		}

		void Run() noexcept
		{
			std::uint64_t currentJob = 0;
			try
			{
				std::unique_lock lock(mutex);
				for (;;)
				{
					changed.wait(lock, [&]
					{
						return stop.load(std::memory_order_acquire) || job.has_value() || !pendingLog.empty();
					});
					if (stop.load(std::memory_order_acquire))
					{
						// 已接收、尚未开始的任务也交回终态（取消）。
						if (job)
						{
							PostLocked({ job->id, RecognitionJobOutcome::Cancelled, std::nullopt });
							job.reset();
						}
						break;
					}
					if (!job)
					{
						// 没有待识别任务时才写诊断，一次一批；批与批之间回来检查新任务与停止。
						std::string chunk = PeekLogChunkLocked();
						lock.unlock();
						WriteShapeRecognitionStartupMarker();
						const bool written = ::Inkeys::Log::WriteReliable(::Inkeys::Log::Channel::ShapeRecognition,
							::Inkeys::Log::Module::Draw3, ::Inkeys::Log::Level::Info, chunk, kLogWriteTimeoutMilliseconds, false);
						lock.lock();
						FinishLogChunkLocked(chunk.size(), written);
						continue;
					}
					RecognitionJob task = std::move(*job);
					job.reset();
					currentJob = task.id;
					lock.unlock();
					RecognitionJobResult result;
					result.jobId = task.id;
					std::optional<ShapeRecognitionDatasetDiagnostics> datasetDiagnostics;
					if (ShapeRecognitionDiagnosticsEnabled()) datasetDiagnostics.emplace();
					std::int64_t pausedMicroseconds = 0;
					RecognitionCancelState cancelState{ &cancelledJob, &stop, task.id, &paused, &mutex, &changed, &pausedMicroseconds };
					const CV::ShapeRecognitionCancellation cancellation{ &PollRecognitionCancel, &cancelState };
					bool cancelled = false;
					const std::int64_t computeStartQpc = CurrentQpc();
					result.proposal = RecognizeJob(task, &cancellation, cancelled,
						datasetDiagnostics ? &*datasetDiagnostics : nullptr);
					if (result.proposal)
					{
						result.proposal->pausedMicroseconds = pausedMicroseconds;
						result.proposal->computeMicroseconds = (std::max)(std::int64_t{ 0 },
							QpcMicroseconds(computeStartQpc, CurrentQpc()) - pausedMicroseconds);
					}
					if (datasetDiagnostics) datasetDiagnostics->pausedMicroseconds = pausedMicroseconds;
					result.outcome = cancelled ? RecognitionJobOutcome::Cancelled :
						result.proposal ? RecognitionJobOutcome::Proposal : RecognitionJobOutcome::NoProposal;
					std::string dataset;
					if (task.dwell && datasetDiagnostics)
					{
						const auto& d = *datasetDiagnostics;
						dataset = "[ShapeRecognition] dwell_job job=" + std::to_string(task.id) +
							" outcome=" + (cancelled ? "cancelled" : result.proposal ? "proposal" : "none") +
							" type=" + (result.proposal && result.proposal->kind == RecognitionProposalKind::Line ? "line" :
								result.proposal ? "shape" : "none") +
							" shape_reason=" + CV::ShapeRecognitionRejectReasonName(d.selectionReason) +
							" line_reason=" + (d.line ? CV::LineRejectReasonName(d.line->reason) : "none") +
							" line_dev=" + std::to_string(d.line ? d.line->features.maxDeviation : 0.0f) +
							" line_tol=" + std::to_string(d.line ? d.line->features.tolerance : 0.0f) +
							" line_chord=" + std::to_string(d.line ? d.line->features.chord : 0.0f) +
							" compute_us=" + std::to_string(d.computeMicroseconds) +
							" context_strokes=" + std::to_string(task.entries.size() - 1) + "\n";
						datasetDiagnostics.reset();
					}
					if (cancelled)
					{
						// 被取消的识别不写完整数据集，只记一行。
						datasetDiagnostics.reset();
						if (ShapeRecognitionDiagnosticsEnabled())
							dataset = "[ShapeRecognition] recognition=cancelled job=" + std::to_string(task.id) +
								" strokes=" + std::to_string(task.entries.size()) + "\n";
					}
					lock.lock();
					PostLocked(std::move(result));
					currentJob = 0;
					lock.unlock();
					Wake();
					// 数据集排在终态交付之后格式化与排队，不拖延交付。
					if (datasetDiagnostics)
					{
						try { dataset = FormatShapeRecognitionDatasetDiagnostics(*datasetDiagnostics); }
						catch (...) { dataset.clear(); }
						datasetDiagnostics.reset();
					}
					lock.lock();
					if (!dataset.empty()) QueueLogLocked(std::move(dataset));
				}
			}
			catch (...)
			{
				// 线程本身无法继续：停用识别，在途任务交回失败终态，绘制不受影响。
				try
				{
					std::scoped_lock lock(mutex);
					failed = true;
					if (currentJob || job)
						PostLocked({ currentJob ? currentJob : job->id, RecognitionJobOutcome::Failed, std::nullopt });
					job.reset();
				}
				catch (...) {}
				Wake();
				(void)WriteShapeRecognitionLogText("[ShapeRecognition] worker=failed\n");
			}
		}
	};

	ShapeRecognitionWorker::ShapeRecognitionWorker(Options options)
		: state_(std::make_unique<State>(options))
	{
		if (!options.startThread) return;
		try
		{
			state_->thread = std::thread([state = state_.get()] { state->Run(); });
			state_->SetPriority(THREAD_PRIORITY_BELOW_NORMAL); // 默认档“低”
		}
		catch (...)
		{
			state_->failed = true;
		}
	}

	ShapeRecognitionWorker::~ShapeRecognitionWorker()
	{
		RequestStop();
		if (state_->thread.joinable()) state_->thread.join();
	}

	bool ShapeRecognitionWorker::Running() const noexcept
	{
		try
		{
			std::scoped_lock lock(state_->mutex);
			return state_->thread.joinable() && !state_->failed && !state_->stop.load(std::memory_order_acquire);
		}
		catch (...) { return false; }
	}

	bool ShapeRecognitionWorker::SubmitJob(RecognitionJob job) noexcept
	{
		State& state = *state_;
		std::unique_lock<std::mutex> lock;
		try { lock = std::unique_lock<std::mutex>(state.mutex); }
		catch (...) { return false; }
		if (state.stop.load(std::memory_order_acquire) || state.failed || state.busy || !state.thread.joinable())
			return false;
		// 随任务档位切换；诊断日志也在最近一次任务的优先级上写。
		const int priority = job.priority == RecognitionPriority::Standard ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL;
		try { state.job = std::move(job); }
		catch (...) { return false; }
		state.busy = true;
		state.SetPriority(priority);
		state.changed.notify_one();
		return true;
	}

	void ShapeRecognitionWorker::CancelJob(std::uint64_t jobId) noexcept
	{
		if (!jobId) return;
		state_->cancelledJob.store(jobId, std::memory_order_release);
		// 暂停中的计算在等待用的锁上：同步一次后通知，被取消的任务立即醒来交回终态。
		try { std::scoped_lock lock(state_->mutex); }
		catch (...) {}
		state_->changed.notify_all();
	}

	void ShapeRecognitionWorker::SetPaused(bool paused) noexcept
	{
		// 只有绘制线程写：值不变时不打扰识别线程。写入后在同一把锁下同步再通知，与 RequestStop 同样不会丢失唤醒。
		if (state_->paused.load(std::memory_order_relaxed) == paused) return;
		state_->paused.store(paused, std::memory_order_release);
		try { std::scoped_lock lock(state_->mutex); }
		catch (...) {}
		state_->changed.notify_all();
	}

	void ShapeRecognitionWorker::RequestStop() noexcept
	{
		// 停止标志先置上（计算中的取消轮询立刻看到），再在等待用的同一把锁下同步一次后通知：
		// 线程要么还没检查谓词（会看到停止），要么已经在等待（会被唤醒），不会丢失这次通知。
		state_->stop.store(true, std::memory_order_release);
		// 处理器占满时，低优先级线程可能几秒都得不到调度，绘制线程会一直等它退出：停止时提升到绘制线程的工作优先级，
		// 此后它只做收尾。实测满载下 95% 分位由约 2.6 秒降到 14 毫秒；只恢复到普通优先级仍有秒级个例。
		// 在取锁之前提升，让可能正持锁的识别线程尽快放锁。
		state_->SetPriority(THREAD_PRIORITY_ABOVE_NORMAL);
		try { std::scoped_lock lock(state_->mutex); }
		catch (...) {}
		state_->changed.notify_all();
	}

#if INKEYS_TESTING
	int ShapeRecognitionWorker::ThreadPriorityForTesting() const noexcept
	{
		return state_->thread.joinable() ? GetThreadPriority(state_->thread.native_handle()) : THREAD_PRIORITY_ERROR_RETURN;
	}
#endif

	std::optional<RecognitionJobResult> ShapeRecognitionWorker::TakeResult() noexcept
	{
		try
		{
			std::scoped_lock lock(state_->mutex);
			if (state_->results.empty()) return std::nullopt;
			RecognitionJobResult result = std::move(state_->results.front());
			state_->results.pop_front();
			return result;
		}
		catch (...) { return std::nullopt; }
	}
}
