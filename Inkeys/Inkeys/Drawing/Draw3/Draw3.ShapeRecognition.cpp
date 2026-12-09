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
					output << "[ShapeRecognitionDataset] record=startup format_version=6 session_id="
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
			output << "[ShapeRecognitionDataset] record=pen_up_begin format_version=6 session_id=" <<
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
				" compute_us=" << diagnostics.computeMicroseconds;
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
			// 回找：从最新一笔逐笔向前，样式一致且几何相关才并入；先按从新到旧收集。
			std::vector<LookbackStroke> candidates;
			candidates.reserve(kMaximumCandidateStrokeCount);
			const RecognitionStroke* reference = nullptr;
			float linkDistancePx = 0.0f, minimumShortSidePx = 0.0f;
			InkPixelBounds groupBounds = {};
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
					minimumShortSidePx = thresholds.minimumShortSideDip * dpiScale;
					groupBounds = lookback.bounds;
				}
				else if (!StylesMatch(record.style, reference->style))
				{
					stop = ShapeCandidateCollectionStopReason::StyleMismatch;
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
						stop = ShapeCandidateCollectionStopReason::UnrelatedStroke;
						break;
					}
					groupBounds = combined;
				}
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
				const auto context = ResolveRecognitionGroupContext(group);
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
			const auto selection = CV::SelectShapeHypothesis(hypotheses, referenceContext);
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
				record.motion.modeled.size() * sizeof(RecognitionMotionSample);
		}

		std::int64_t QpcMicroseconds(std::int64_t from, std::int64_t to) noexcept
		{
			LARGE_INTEGER frequency = {};
			if (!from || !to || !QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return -1;
			return (to - from) * 1000000 / frequency.QuadPart;
		}

		// 取消轮询：任务代次变了或已请求停止。只读原子量，不取锁。
		struct RecognitionCancelState
		{
			const std::atomic<std::uint64_t>* taskGeneration = nullptr;
			const std::atomic<bool>* stop = nullptr;
			std::uint64_t expected = 0;
		};

		bool PollRecognitionCancel(const void* state) noexcept
		{
			const auto* cancel = static_cast<const RecognitionCancelState*>(state);
			return cancel->stop->load(std::memory_order_acquire) ||
				cancel->taskGeneration->load(std::memory_order_acquire) != cancel->expected;
		}
	}

	struct ShapeRecognitionWorker::State
	{
		struct Message
		{
			std::uint64_t resetGeneration = 0;
			RecognitionStrokeRef record;
			std::optional<RecognitionAppliedNotice> applied;
			std::size_t bytes = 0;
			std::int64_t enqueueQpc = 0;
		};
		struct Entry
		{
			RecognitionStrokeRef record;
			// 0 表示普通笔画；否则是所属“被代表的组”的编号。
			std::uint32_t group = 0;
			std::int64_t enqueueQpc = 0;
		};
		struct Group
		{
			std::uint32_t id = 0;
			RenderItemId representative = {};
		};
		// 按“页面 GUID + 场景代次”的最近 20 条记录；连续性靠内容戳衔接。
		struct Window
		{
			bool valid = false;
			InkGuid pageGuid = {};
			std::uint64_t sceneGeneration = 0;
			std::uint64_t lastStamp = 0;
			std::vector<Entry> entries;
			std::vector<Group> groups;
			std::uint32_t nextGroup = 1;

			void Restart(const InkGuid& page, std::uint64_t scene) noexcept
			{
				valid = true; pageGuid = page; sceneGeneration = scene; lastStamp = 0;
				entries.clear(); groups.clear();
			}
		};

		Options options;
		mutable std::mutex mutex;
		std::condition_variable changed;
		std::deque<Message> queue;
		std::size_t queuedBytes = 0;
		// 以下控制信号都在 mutex 之下修改；taskGeneration 与 stop 另供取消轮询无锁读取。
		std::uint64_t resetGeneration = 1;
		std::atomic<std::uint64_t> taskGeneration = 1;
		std::atomic<bool> stop = false;
		bool failed = false;
		std::optional<RecognitionProposal> mailbox;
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

		// 线程私有。
		Window window;
		std::uint64_t windowResetGeneration = 0;

		explicit State(Options value) : options(value) {}

		void ResetLocked() noexcept
		{
			++resetGeneration;
			taskGeneration.fetch_add(1, std::memory_order_acq_rel);
			mailbox.reset();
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

		void Evict()
		{
			while (window.entries.size() > kMaximumCandidateStrokeCount)
			{
				const std::uint32_t group = window.entries.front().group;
				if (group == 0) { window.entries.erase(window.entries.begin()); continue; }
				// 被代表的组整体淘汰，不拆开。
				std::erase_if(window.entries, [&](const Entry& entry) { return entry.group == group; });
				std::erase_if(window.groups, [&](const Group& value) { return value.id == group; });
			}
		}

		void AcceptRecord(const RecognitionStrokeRef& record, std::int64_t enqueueQpc)
		{
			const RecognitionStroke& value = *record;
			// 追加前内容戳接不上（中间有撤回、擦除、别的提交等），或换了场景：先清空再放入。
			const bool continuous = window.valid && SameInkGuid(window.pageGuid, value.pageGuid) &&
				window.sceneGeneration == value.sceneGeneration && window.lastStamp == value.contentStampBefore;
			if (!continuous) window.Restart(value.pageGuid, value.sceneGeneration);
			window.entries.push_back({ record, 0, enqueueQpc });
			window.lastStamp = value.contentStampAfter;
			Evict();
		}

		void AcceptApplied(const RecognitionAppliedNotice& notice, std::uint64_t baseStamp)
		{
			const auto restartAfter = [&]
			{
				window.Restart(notice.pageGuid, notice.sceneGeneration);
				window.lastStamp = notice.contentStampAfter;
			};
			const bool continuous = window.valid && SameInkGuid(window.pageGuid, notice.pageGuid) &&
				window.sceneGeneration == notice.sceneGeneration && window.lastStamp == baseStamp;
			const std::size_t count = notice.origins.size();
			// 不做再识别时，纠正落地后窗口从头开始（只接上内容戳）。
			if (!options.reRecognition || !continuous || count == 0 || count > window.entries.size()) { restartAfter(); return; }
			// 回执的来源须正好是窗口末尾的若干条。
			const std::size_t begin = window.entries.size() - count;
			for (std::size_t i = 0; i < count; ++i)
				if (window.entries[begin + i].record->originId != notice.origins[i]) { restartAfter(); return; }
			// 再识别落地时，后来各笔被重新追加，换上新的历史项。
			for (const auto& [origin, item] : notice.reappended)
			{
				for (std::size_t i = begin; i < window.entries.size(); ++i)
				{
					Entry& entry = window.entries[i];
					if (entry.record->originId != origin) continue;
					auto copy = std::make_shared<RecognitionStroke>(*entry.record);
					copy->item = item;
					entry.record = std::move(copy);
				}
			}
			// 这些原稿合成一个新组，由纠正图形代表；被吸收的旧组随之消失。
			for (std::size_t i = begin; i < window.entries.size(); ++i)
			{
				const std::uint32_t old = window.entries[i].group;
				if (old) std::erase_if(window.groups, [&](const Group& value) { return value.id == old; });
			}
			const std::uint32_t id = window.nextGroup++;
			for (std::size_t i = begin; i < window.entries.size(); ++i) window.entries[i].group = id;
			window.groups.push_back({ id, notice.representative });
			window.lastStamp = notice.contentStampAfter;
		}

		const Group* FindGroup(std::uint32_t id) const noexcept
		{
			for (const Group& group : window.groups) if (group.id == id) return &group;
			return nullptr;
		}

		// 对窗口末尾识别一次；被取消时 cancelled 为真。
		std::optional<RecognitionProposal> Recognize(std::uint64_t task, bool& cancelled, std::string& dataset,
			std::optional<ShapeRecognitionDatasetDiagnostics>& diagnostics)
		{
			const std::size_t count = window.entries.size();
			std::vector<const RecognitionStroke*> view(count);
			for (std::size_t i = 0; i < count; ++i) view[i] = window.entries[i].record.get();
			// 允许的后缀起点：普通笔画且其后没有组（普通提案）；或一个组的首条、其后没有别的组且至少跟着一笔（再识别）。
			std::vector<std::uint8_t> allowed(count, 0);
			// 从末尾往前扫：离末尾最近的组之后的普通笔画可作起点；那个组的首条在其后有笔画时也可作起点；
			// 更早的位置都不行（多个组交错不做再识别）。
			std::uint32_t nearestGroup = 0;
			bool olderGroupSeen = false;
			for (std::size_t i = count; i-- > 0 && !olderGroupSeen;)
			{
				const std::uint32_t group = window.entries[i].group;
				if (group == 0) { allowed[i] = nearestGroup == 0; continue; }
				if (nearestGroup == 0) nearestGroup = group;
				else if (group != nearestGroup) { olderGroupSeen = true; break; }
				const bool first = i == 0 || window.entries[i - 1].group != group;
				const bool followed = window.entries.back().group != group;
				allowed[i] = options.reRecognition && first && followed && FindGroup(group) != nullptr;
			}
			const bool diagnosticsEnabled = ShapeRecognitionDiagnosticsEnabled();
			diagnostics.reset();
			if (diagnosticsEnabled) diagnostics.emplace();
			RecognitionCancelState cancelState{ &taskGeneration, &stop, task };
			const CV::ShapeRecognitionCancellation cancellation{ &PollRecognitionCancel, &cancelState };
			ShapeGroupRecognitionOptions recognitionOptions;
			recognitionOptions.maximumFullEvaluations = 0;
			recognitionOptions.suffixStartAllowed = allowed;
			recognitionOptions.cancellation = &cancellation;
			const std::int64_t startQpc = CurrentQpc();
			std::optional<ShapeGroupRecognition> result = RecognizeShapeGroup(view, recognitionOptions,
				diagnostics ? &*diagnostics : nullptr);
			const std::int64_t completeQpc = CurrentQpc();
			if (PollRecognitionCancel(&cancelState))
			{
				// 被取消的识别不写完整数据集，只记一行。
				cancelled = true;
				diagnostics.reset();
				if (diagnosticsEnabled)
					dataset = "[ShapeRecognition] recognition=cancelled strokes=" + std::to_string(count) +
						" compute_us=" + std::to_string(QpcMicroseconds(startQpc, completeQpc)) + "\n";
				return std::nullopt;
			}
			const Entry& newest = window.entries.back();
			std::optional<RecognitionProposal> proposal;
			if (result)
			{
				proposal.emplace();
				RecognitionProposal& value = *proposal;
				value.id = nextRecognitionProposalId.fetch_add(1, std::memory_order_relaxed);
				value.pageGuid = newest.record->pageGuid;
				value.sceneGeneration = newest.record->sceneGeneration;
				value.interactionGeneration = newest.record->interactionGeneration;
				value.contentStamp = newest.record->contentStampAfter;
				value.correctionVersion = newest.record->correctionVersion;
				const std::size_t begin = count - result->strokeCount;
				for (std::size_t i = begin; i < count; ++i) value.sourceOrigins.push_back(window.entries[i].record->originId);
				const std::uint32_t group = window.entries[begin].group;
				if (group != 0)
				{
					RecognitionRepresentedGroupProposal represented;
					represented.representative = FindGroup(group)->representative;
					for (std::size_t i = begin; i < count; ++i)
						(window.entries[i].group == group ? represented.originals : represented.followers)
							.push_back(window.entries[i].record->item);
					value.expectedVisibleItems.push_back(represented.representative);
					value.expectedVisibleItems.insert(value.expectedVisibleItems.end(),
						represented.followers.begin(), represented.followers.end());
					value.represented = std::move(represented);
				}
				else
					for (std::size_t i = begin; i < count; ++i) value.expectedVisibleItems.push_back(window.entries[i].record->item);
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
			}
			return proposal;
		}

		void Run() noexcept
		{
			try
			{
				std::unique_lock lock(mutex);
				for (;;)
				{
					changed.wait(lock, [&]
					{
						return stop.load(std::memory_order_acquire) || !queue.empty() || !pendingLog.empty();
					});
					if (stop.load(std::memory_order_acquire)) break;
					if (queue.empty())
					{
						// 没有待识别任务时才写诊断，一次一批；批与批之间回来检查新任务与停止。
						std::string chunk = PeekLogChunkLocked();
						lock.unlock();
						WriteShapeRecognitionStartupMarker();
						const bool written = ::Inkeys::Log::WriteReliable(::Inkeys::Log::Channel::ShapeRecognition,
							::Inkeys::Log::Module::Draw3, ::Inkeys::Log::Level::Info, chunk, kLogWriteTimeoutMilliseconds);
						lock.lock();
						FinishLogChunkLocked(chunk.size(), written);
						continue;
					}
					std::deque<Message> messages;
					messages.swap(queue);
					queuedBytes = 0;
					const std::uint64_t reset = resetGeneration;
					const std::uint64_t task = taskGeneration.load(std::memory_order_acquire);
					lock.unlock();
					std::optional<RecognitionProposal> proposal;
					std::optional<ShapeRecognitionDatasetDiagnostics> datasetDiagnostics;
					std::string dataset;
					bool cancelled = false;
					try
					{
						bool recognize = false;
						for (Message& message : messages)
						{
							// 旧重置代次的记录与回执一律丢弃：旧回执不得恢复代表关系。
							if (message.resetGeneration < reset) continue;
							if (windowResetGeneration < message.resetGeneration)
							{
								window = {};
								windowResetGeneration = message.resetGeneration;
							}
							if (message.record)
							{
								AcceptRecord(message.record, message.enqueueQpc);
								recognize = true;
							}
							else if (message.applied)
							{
								AcceptApplied(*message.applied, message.applied->baseContentStamp);
								recognize = false;
							}
						}
						if (windowResetGeneration < reset)
						{
							window = {};
							windowResetGeneration = reset;
						}
						if (recognize && !window.entries.empty())
							proposal = Recognize(task, cancelled, dataset, datasetDiagnostics);
					}
					catch (...)
					{
						// 单个任务失败只丢弃该任务，窗口从头开始。
						window = {};
						proposal.reset();
					}
					lock.lock();
					bool publish = false;
					// 发布前在同一把锁下复查停止、重置代次与任务代次。
					if (proposal && !stop.load(std::memory_order_acquire) && resetGeneration == reset &&
						taskGeneration.load(std::memory_order_acquire) == task)
					{
						mailbox = std::move(proposal);
						publish = true;
					}
					lock.unlock();
					if (publish && options.wake) options.wake(options.wakeContext);
					// 数据集排在提案交付之后格式化与排队，不拖延交付。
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
				// 线程本身无法继续：停用识别，绘制不受影响。
				try
				{
					std::scoped_lock lock(mutex);
					failed = true;
					mailbox.reset();
				}
				catch (...) {}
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

	void ShapeRecognitionWorker::Submit(RecognitionStrokeRef record) noexcept
	{
		if (!record) return;
		State& state = *state_;
		std::unique_lock<std::mutex> lock;
		try { lock = std::unique_lock<std::mutex>(state.mutex); }
		catch (...) { return; }
		if (state.stop.load(std::memory_order_acquire) || state.failed) return;
		const std::size_t bytes = RecognitionRecordBytes(*record);
		// 放不下时不排队：这一组笔画不参与识别，窗口从头开始。
		if (state.queue.size() >= state.options.maximumQueuedMessages ||
			state.queuedBytes + bytes > state.options.maximumQueuedBytes)
		{
			state.ResetLocked();
			state.changed.notify_one();
			return;
		}
		try
		{
			state.queue.push_back({ state.resetGeneration, std::move(record), std::nullopt, bytes, CurrentQpc() });
		}
		catch (...)
		{
			state.ResetLocked();
			state.changed.notify_one();
			return;
		}
		state.queuedBytes += bytes;
		state.taskGeneration.fetch_add(1, std::memory_order_acq_rel);
		state.changed.notify_one();
	}

	void ShapeRecognitionWorker::SubmitApplied(RecognitionAppliedNotice notice) noexcept
	{
		State& state = *state_;
		std::unique_lock<std::mutex> lock;
		try { lock = std::unique_lock<std::mutex>(state.mutex); }
		catch (...) { return; }
		if (state.stop.load(std::memory_order_acquire) || state.failed) return;
		try
		{
			State::Message message;
			message.resetGeneration = state.resetGeneration;
			message.applied = std::move(notice);
			message.enqueueQpc = CurrentQpc();
			state.queue.push_back(std::move(message));
		}
		catch (...)
		{
			state.ResetLocked();
		}
		state.changed.notify_one();
	}

	void ShapeRecognitionWorker::Reset() noexcept
	{
		try
		{
			std::scoped_lock lock(state_->mutex);
			state_->ResetLocked();
			state_->changed.notify_one();
		}
		catch (...)
		{
			// 取不到锁时至少作废在途任务：发布前的复查会看到任务代次变化。
			state_->taskGeneration.fetch_add(1, std::memory_order_acq_rel);
		}
	}

	void ShapeRecognitionWorker::RequestStop() noexcept
	{
		// 停止标志先置上：即使取锁失败，线程在下一次轮询或等待复查时也会退出。
		state_->stop.store(true, std::memory_order_release);
		state_->taskGeneration.fetch_add(1, std::memory_order_acq_rel);
		try
		{
			std::scoped_lock lock(state_->mutex);
			state_->mailbox.reset();
		}
		catch (...) {}
		state_->changed.notify_all();
	}

	std::optional<RecognitionProposal> ShapeRecognitionWorker::TakeProposal() noexcept
	{
		try
		{
			std::scoped_lock lock(state_->mutex);
			std::optional<RecognitionProposal> proposal = std::move(state_->mailbox);
			state_->mailbox.reset();
			return proposal;
		}
		catch (...) { return std::nullopt; }
	}

	std::uint64_t ShapeRecognitionWorker::ResetGeneration() const noexcept
	{
		try
		{
			std::scoped_lock lock(state_->mutex);
			return state_->resetGeneration;
		}
		catch (...) { return 0; }
	}

	std::size_t ShapeRecognitionWorker::QueuedMessageCount() const noexcept
	{
		try
		{
			std::scoped_lock lock(state_->mutex);
			return state_->queue.size();
		}
		catch (...) { return 0; }
	}
}
