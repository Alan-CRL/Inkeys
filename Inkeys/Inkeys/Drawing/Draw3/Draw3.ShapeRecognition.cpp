module;

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <mutex>
#include <optional>
#include <sstream>
#include <span>
#include <string>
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

namespace Inkeys::Drawing::Draw3
{
	namespace
	{
		constexpr std::size_t kMaximumCandidateStrokeCount = CV::kMaximumShapeStrokeCount;
		// 单次抬笔最多完整评估的后缀组数，限定绘制线程上的最坏耗时。
		constexpr std::size_t kMaximumFullEvaluations = 4;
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
					output << "[ShapeRecognitionDataset] record=startup format_version=5 session_id="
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

		float MedianStrokeWidth(const InkStroke& stroke)
		{
			std::vector<float> widths;
			widths.reserve(stroke.Points().size());
			for (const StoredInkPoint& point : stroke.Points())
			{
				if (std::isfinite(point.width) && point.width > 0.0f)
					widths.push_back(point.width);
			}
			if (widths.empty()) return 0.0f;
			auto median = widths.begin() + widths.size() / 2;
			std::nth_element(widths.begin(), median, widths.end());
			return *median;
		}

		bool StylesMatch(const InkStroke& left, const InkStroke& right) noexcept
		{
			const StoredInkStyle& leftStyle = left.Style();
			const StoredInkStyle& rightStyle = right.Style();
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
			const RenderItemState& item, const InkStroke& stroke, const CV::ShapeRecognitionContext& context)
		{
			ShapeRecognitionStrokePathDiagnostics result;
			result.itemId = item.id;
			result.strokeIndex = item.strokeIndex;
			result.sourcePointCount = stroke.Points().size();
			const std::size_t loggedCount = std::min(
				stroke.Points().size(), kMaximumLoggedPathPointsPerStroke);
			result.pathTruncated = loggedCount != stroke.Points().size();
			result.pointsDip.reserve(loggedCount);
			for (std::size_t index = 0; index < loggedCount; ++index)
			{
				const std::size_t sourceIndex = loggedCount > 1
					? index * (stroke.Points().size() - 1) / (loggedCount - 1) : 0;
				const StoredInkPoint& point = stroke.Points()[sourceIndex];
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
			const RenderItemState* item = nullptr;
			std::array<StoredInkPoint, kLookbackSamplesPerStroke> samples = {};
			std::size_t sampleCount = 0;
			InkPixelBounds bounds = {};
		};

		LookbackStroke MakeLookbackStroke(const RenderItemState& item, const InkStroke& stroke) noexcept
		{
			LookbackStroke result;
			result.item = &item;
			const auto points = stroke.Points();
			result.sampleCount = std::min(points.size(), kLookbackSamplesPerStroke);
			for (std::size_t index = 0; index < result.sampleCount; ++index)
			{
				const std::size_t source = result.sampleCount > 1
					? index * (points.size() - 1) / (result.sampleCount - 1) : 0;
				result.samples[index] = points[source];
			}
			if (!points.empty()) result.bounds = { points[0].x, points[0].y, points[0].x, points[0].y };
			for (const StoredInkPoint& point : points)
			{
				result.bounds.left = std::min(result.bounds.left, point.x);
				result.bounds.top = std::min(result.bounds.top, point.y);
				result.bounds.right = std::max(result.bounds.right, point.x);
				result.bounds.bottom = std::max(result.bounds.bottom, point.y);
			}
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

		// 包围盒外扩连接距离后仍不相交，即“明确不符合”。
		bool BoundsRelated(const InkPixelBounds& group, const InkPixelBounds& stroke, float distance) noexcept
		{
			return stroke.left <= group.right + distance && stroke.right >= group.left - distance &&
				stroke.top <= group.bottom + distance && stroke.bottom >= group.top - distance;
		}

		// 轻量的闭合迹象：每个笔画端点都接到同组其它笔画上，或接回自身较远处。
		// 只用于决定是否值得做完整评估，判定从宽；精确的缺口与尾巴限度由识别器执行。
		bool SuffixLooksClosed(std::span<const LookbackStroke> suffix, float linkDistancePx,
			float minimumShortSidePx) noexcept
		{
			InkPixelBounds bounds = suffix.front().bounds;
			for (const LookbackStroke& stroke : suffix) IncludeBounds(bounds, stroke.bounds);
			if (ShortSide(bounds) < 0.8f * minimumShortSidePx) return false;
			const float join = JoinDistance(bounds, linkDistancePx);
			const float joinSquared = join * join;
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
					if (farthestSquared >= 4.0f * joinSquared)
						for (std::size_t index = skip; index < stroke.sampleCount && !joined; ++index)
							joined = withinJoin(endpoint, atStart ? stroke.samples[index] : stroke.samples[stroke.sampleCount - 1 - index]);
					for (std::size_t other = 0; other < suffix.size() && !joined; ++other)
					{
						if (other == s) continue;
						// 与其它笔画比较用点到线段的距离：采样点稀疏时端点可能落在两个采样点之间。
						const LookbackStroke& target = suffix[other];
						for (std::size_t index = 0; index + 1 < target.sampleCount && !joined; ++index)
						{
							const StoredInkPoint& a = target.samples[index];
							const StoredInkPoint& b = target.samples[index + 1];
							const float ax = b.x - a.x, ay = b.y - a.y;
							const float lengthSquared = ax * ax + ay * ay;
							const float along = lengthSquared > 0.0f
								? std::clamp(((endpoint.x - a.x) * ax + (endpoint.y - a.y) * ay) / lengthSquared, 0.0f, 1.0f) : 0.0f;
							const float dx = endpoint.x - (a.x + ax * along), dy = endpoint.y - (a.y + ay * along);
							joined = dx * dx + dy * dy <= joinSquared;
						}
					}
					if (!joined) return false;
				}
			}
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
			style.strokeRgb = penStyle.fallbackRgb; style.strokeOpacity = penStyle.opacity;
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
			output << "[ShapeRecognitionDataset] record=pen_up_begin format_version=5 session_id=" <<
				sessionId << " pen_up_id=" << penUpId << " qpc=" << qpc <<
				" dpi_scale=" << diagnostics.dpiScale << " collected_strokes=" <<
				diagnostics.collectedStrokeCount << " collected_points=" <<
				diagnostics.collectedPointCount << " collection_stop=" <<
				ShapeCandidateCollectionStopReasonName(diagnostics.collectionStopReason) << '\n';
			// 回找：收集到的笔画即逐笔并入的结果，collection_stop 为停止原因；
			// suffix_closed 第 k 项表示“最近 k 笔”是否有闭合迹象，evaluated 为实际完整评估的后缀笔数。
			output << "[ShapeRecognitionDataset] record=lookback session_id=" << sessionId <<
				" pen_up_id=" << penUpId << " max_strokes=" << kMaximumCandidateStrokeCount <<
				" max_evaluations=" << kMaximumFullEvaluations << " link_distance_px=" <<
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
					" edge_band_dip=" << vision.edgeBandDip << '\n';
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
					" surface_long_edge_mm=" << vision.context.surfaceLongEdgeMillimeters << '\n';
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
				" elapsed_us=" << diagnostics.elapsedMicroseconds << '\n';
			return output.str();
		}
	}

	ShapeCorrectionPlan::ShapeCorrectionPlan(std::vector<RenderItemId> sources,
		InkStroke stroke, StrokeTileFootprint replacementFootprint,
		float score) noexcept
		: sourceItems(std::move(sources)), replacement(std::move(stroke)),
		footprint(std::move(replacementFootprint)), confidence(score) {}

	bool CanAttemptShapeRecognition(ShapeRecognitionIdleState state) noexcept
	{
		return !state.hasDrawingContact && !state.hasGestureContact &&
			!state.hasReconnectCandidate && !state.navigationActive &&
			!state.inputPending;
	}

	void ShapeRecognitionTriggerLatch::Arm(
		InkGuid pageGuid, std::uint64_t historyRevision) noexcept
	{
		pageGuid_ = pageGuid;
		historyRevision_ = historyRevision;
		pending_ = !pageGuid.IsZero();
	}

	void ShapeRecognitionTriggerLatch::Invalidate() noexcept
	{
		pending_ = false;
		pageGuid_ = {};
		historyRevision_ = 0;
	}

	bool ShapeRecognitionTriggerLatch::Pending() const noexcept
	{
		return pending_;
	}

	bool ShapeRecognitionTriggerLatch::ConsumeIfReady(
		InkGuid pageGuid, std::uint64_t historyRevision,
		ShapeRecognitionIdleState state) noexcept
	{
		if (!pending_) return false;
		if (!SameInkGuid(pageGuid_, pageGuid) || historyRevision_ != historyRevision)
		{
			Invalidate();
			return false;
		}
		if (!CanAttemptShapeRecognition(state)) return false;
		pending_ = false;
		return true;
	}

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
			if (first && (scale.sourceGeneration != first->sourceGeneration || scale.sourceContext != first->sourceContext ||
				scale.sourceCursor != first->sourceCursor || scale.sourceKind != first->sourceKind))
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

	std::optional<ShapeCorrectionPlan> BuildShapeCorrectionPlan(
		const InkCanvas& canvas, const CanvasRuntimeHistory& history,
		const ShapeRecognitionScaleSnapshot& current,
		std::span<const ShapeStrokeProvenance> provenance, ShapeRecognitionDatasetDiagnostics* diagnostics) noexcept
	{
		const float dpiScale = 1 / std::sqrt(current.context.dipPerPixelX * current.context.dipPerPixelY);
		if (diagnostics)
		{
			*diagnostics = {};
			diagnostics->dpiScale = dpiScale;
			diagnostics->context = current.context;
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
		try
		{
			if (!std::isfinite(current.context.dipPerPixelX) || !std::isfinite(current.context.dipPerPixelY) ||
				current.context.dipPerPixelX <= 0 || current.context.dipPerPixelY <= 0)
			{
				if (diagnostics) diagnostics->collectionStopReason =
					ShapeCandidateCollectionStopReason::InvalidDpiScale;
				return std::nullopt;
			}
			const std::span<const InkStroke> strokes = canvas.Strokes();
			// 回找：从最新一笔逐笔向前，样式一致且几何相关才并入；先按从新到旧收集。
			std::vector<LookbackStroke> candidates;
			candidates.reserve(kMaximumCandidateStrokeCount);
			std::optional<RenderItemId> currentId = history.LastVisibleItem();
			float referenceWidth = 0.0f;
			const InkStroke* referenceStroke = nullptr;
			CV::ShapeRecognitionContext referenceContext = current.context;
			float linkDistancePx = 0.0f, minimumShortSidePx = 0.0f;
			InkPixelBounds groupBounds = {};
			if (!currentId && diagnostics) diagnostics->collectionStopReason =
				ShapeCandidateCollectionStopReason::NoActiveItem;
			while (currentId && candidates.size() < kMaximumCandidateStrokeCount)
			{
				const RenderItemState* item = history.Find(*currentId);
				if (!item)
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::MissingHistoryItem;
					break;
				}
				if (!item->active)
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::InactiveItem;
					break;
				}
				if (!item->visible)
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::EffectivelyHiddenItem;
					break;
				}
				if (item->renderOnlyWhenLatest)
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::ConditionalItem;
					break;
				}
				if (item->strokeIndex >= strokes.size())
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::StrokeIndexOutOfRange;
					break;
				}
				const InkStroke& stroke = strokes[item->strokeIndex];
				if (stroke.Style().inkType != StoredInkType::Pen ||
					stroke.RenderOnlyWhenLatest())
				{
					if (diagnostics) diagnostics->collectionStopReason =
						stroke.RenderOnlyWhenLatest()
						? ShapeCandidateCollectionStopReason::ConditionalItem
						: ShapeCandidateCollectionStopReason::NonPenStroke;
					break;
				}
				const LookbackStroke lookback = MakeLookbackStroke(*item, stroke);
				if (!referenceStroke)
				{
					referenceStroke = &stroke;
					referenceWidth = MedianStrokeWidth(stroke);
					if (!std::isfinite(referenceWidth) || referenceWidth <= 0.0f)
					{
						if (diagnostics) diagnostics->collectionStopReason =
							ShapeCandidateCollectionStopReason::InvalidWidth;
						break;
					}
					// 连接距离与尺寸下限取最新一笔所属的参数档。
					referenceContext = ResolveShapeRecognitionContext(current, provenance,
						std::span<const RenderItemId>(&item->id, 1));
					const CV::ShapeRecognitionThresholds thresholds =
						CV::ResolveShapeRecognitionThresholds(referenceContext);
					linkDistancePx = std::max(3.0f * thresholds.minimumEdgeBandDip,
						0.25f * thresholds.minimumShortSideDip) * dpiScale;
					minimumShortSidePx = thresholds.minimumShortSideDip * dpiScale;
					groupBounds = lookback.bounds;
				}
				else if (!StylesMatch(stroke, *referenceStroke))
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::StyleMismatch;
					break;
				}
				else
				{
					// 连接距离按“当前组与待并入笔画的并集”估算：末笔是一条短边时，只看当前组会把合法的接头截断。
					InkPixelBounds combined = groupBounds;
					IncludeBounds(combined, lookback.bounds);
					if (!BoundsRelated(groupBounds, lookback.bounds, JoinDistance(combined, linkDistancePx)))
					{
						// 明确不符合：到此结束，不再处理更早的笔画。
						if (diagnostics) diagnostics->collectionStopReason =
							ShapeCandidateCollectionStopReason::UnrelatedStroke;
						break;
					}
					groupBounds = combined;
				}
				candidates.push_back(lookback);
				if (diagnostics)
				{
					++diagnostics->collectedStrokeCount;
					diagnostics->collectedPointCount += stroke.Points().size();
				}
				if (!item->previousVisibleIndex)
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::HistoryStart;
					break;
				}
				// inactive redo 项位于中间时属于隐藏分支，不能跨过它拼接候选。
				if (*item->previousVisibleIndex + 1 != item->id.index)
				{
					if (diagnostics) diagnostics->collectionStopReason =
						ShapeCandidateCollectionStopReason::HiddenBranch;
					break;
				}
				currentId = history.Items()[*item->previousVisibleIndex].id;
			}
			if (diagnostics && diagnostics->collectionStopReason ==
				ShapeCandidateCollectionStopReason::None &&
				candidates.size() == kMaximumCandidateStrokeCount && currentId)
				diagnostics->collectionStopReason =
					ShapeCandidateCollectionStopReason::MaximumCandidateCount;
			if (candidates.empty() || !referenceStroke) return std::nullopt;
			std::reverse(candidates.begin(), candidates.end());
			if (diagnostics)
			{
				diagnostics->linkDistancePx = linkDistancePx;
				diagnostics->suffixLooksClosed.assign(candidates.size(), 0);
				diagnostics->strokes.reserve(candidates.size());
				for (const LookbackStroke& candidate : candidates)
					diagnostics->strokes.push_back(BuildLoggedStrokePath(
						*candidate.item, strokes[candidate.item->strokeIndex], current.context));
			}

			// 只对有闭合迹象的后缀做完整评估，次数有上限：取最近的几组，并为最大的一组留一个名额，
			// 避免前面几组都被拒时，更大的合法组排不上评估。
			std::array<std::size_t, kMaximumFullEvaluations> scheduled = {};
			std::size_t scheduledCount = 0, largestClosed = 0;
			for (std::size_t count = 1; count <= candidates.size(); ++count)
			{
				const std::span<const LookbackStroke> suffix(candidates.data() + (candidates.size() - count), count);
				if (!SuffixLooksClosed(suffix, linkDistancePx, minimumShortSidePx)) continue;
				if (diagnostics) diagnostics->suffixLooksClosed[count - 1] = 1;
				if (scheduledCount < kMaximumFullEvaluations) scheduled[scheduledCount++] = count;
				largestClosed = count;
			}
			if (scheduledCount == kMaximumFullEvaluations) scheduled[scheduledCount - 1] = largestClosed;
			if (diagnostics)
				diagnostics->evaluatedSuffixes.assign(scheduled.begin(), scheduled.begin() + scheduledCount);
			if (!scheduledCount) return std::nullopt;

			std::array<CV::ShapeHypothesis, 30> hypotheses;
			std::size_t hypothesisCount = 0;
			for (std::size_t slot = 0; slot < scheduledCount; ++slot)
			{
				const std::size_t candidateCount = scheduled[slot];
				const auto beginIndex = candidates.size() - candidateCount;
				ShapeRecognitionAttemptDiagnostics* attempt = nullptr;
				if (diagnostics)
				{
					diagnostics->attempts.emplace_back(); attempt = &diagnostics->attempts.back();
					attempt->strokeCount = candidateCount;
					attempt->style = strokes[candidates.back().item->strokeIndex].Style();
					attempt->bounds = candidates[beginIndex].item->pixelBounds;
				}
				std::array<RenderItemId, kMaximumCandidateStrokeCount> items;
				std::vector<std::vector<CV::InkPoint>> owned(candidateCount);
				std::vector<CV::InkStrokeView> views;
				std::size_t pointCount = 0;
				bool overBudget = false;
				for (std::size_t i = 0; i < candidateCount; ++i)
				{
					const auto& item = *candidates[beginIndex + i].item; items[i] = item.id;
					const auto& stroke = strokes[item.strokeIndex];
					if (stroke.Points().size() > 1024 * 1024 - pointCount) { overBudget = true; break; }
					pointCount += stroke.Points().size();
					owned[i].reserve(stroke.Points().size());
					for (const auto& p : stroke.Points()) owned[i].push_back({ p.x,p.y,p.width });
					views.push_back({ owned[i] });
					if (attempt)
					{
						attempt->sourceItems.push_back(item.id); attempt->sourcePointCount += stroke.Points().size();
						attempt->bounds.left = std::min(attempt->bounds.left, item.pixelBounds.left);
						attempt->bounds.top = std::min(attempt->bounds.top, item.pixelBounds.top);
						attempt->bounds.right = std::max(attempt->bounds.right, item.pixelBounds.right);
						attempt->bounds.bottom = std::max(attempt->bounds.bottom, item.pixelBounds.bottom);
					}
				}
				if (overBudget)
				{
					if (attempt) attempt->vision.rejectionReason = CV::ShapeRecognitionRejectReason::SourcePointLimit;
					continue;
				}
				const auto context = ResolveShapeRecognitionContext(current, provenance, { items.data(),candidateCount });
				auto evaluation = CV::EvaluateInkShapes(views, context, attempt ? &attempt->vision : nullptr);
				for (std::size_t i = 0; i < evaluation.count && hypothesisCount < hypotheses.size(); ++i)
				{
					auto h = evaluation.hypotheses[i]; h.group = candidateCount;
					hypotheses[hypothesisCount++] = h;
				}
				if (attempt && evaluation.result.type != CV::ShapeType::Unknown)
					attempt->outcome = ShapeRecognitionAttemptOutcome::NotSelected;
			}
			// 全部候选组评估完才选结果；未支持输出的闭合模型同样保留竞争资格。
			const auto selection = CV::SelectShapeHypothesis({ hypotheses.data(),hypothesisCount }, referenceContext);
			if (diagnostics) { diagnostics->selectionReason = selection.rejectionReason; diagnostics->selectionMargin = selection.margin; }
			if (selection.rejectionReason != CV::ShapeRecognitionRejectReason::None) return std::nullopt;
			const auto& winner = hypotheses[selection.index];
			const auto beginIndex = candidates.size() - winner.group;
			ShapeRecognitionAttemptDiagnostics* attempt = nullptr;
			if (diagnostics)
				for (std::size_t slot = 0; slot < scheduledCount && slot < diagnostics->attempts.size(); ++slot)
					if (scheduled[slot] == winner.group) attempt = &diagnostics->attempts[slot];
			std::vector<float> widths;
			std::vector<RenderItemId> sourceItems;
			for (std::size_t i = beginIndex; i < candidates.size(); ++i)
			{
				sourceItems.push_back(candidates[i].item->id);
				for (const auto& point : strokes[candidates[i].item->strokeIndex].Points()) if (point.width > 0) widths.push_back(point.width);
			}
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
				strokes[candidates.back().item->strokeIndex].Style(), width, dpiScale);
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
			for (std::size_t i = beginIndex; i < candidates.size(); ++i) IncludeFootprint(*footprint, *candidates[i].item);
			NormalizeTiles(footprint->undoTiles); NormalizeTiles(footprint->compositionTiles);
			if (attempt)
			{
				attempt->outcome = ShapeRecognitionAttemptOutcome::Accepted;
				diagnostics->accepted = true; diagnostics->acceptedStrokeCount = winner.group;
				diagnostics->acceptedType = winner.outputType;
			}
			return ShapeCorrectionPlan(std::move(sourceItems), std::move(*replacement), std::move(*footprint), winner.quality);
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
		const InkCanvas& canvas, const CanvasRuntimeHistory& history, float dpiScale,
		ShapeRecognitionDatasetDiagnostics* diagnostics) noexcept
	{
		ShapeRecognitionScaleSnapshot current;
		current.context.dipPerPixelX = current.context.dipPerPixelY = 1 / dpiScale;
		return BuildShapeCorrectionPlan(canvas, history, current, {}, diagnostics);
	}

}
