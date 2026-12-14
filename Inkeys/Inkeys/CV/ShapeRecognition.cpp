module;

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#pragma comment(lib, "opencv_core4.lib")
#pragma comment(lib, "opencv_imgproc4.lib")

module Inkeys.CV.ShapeRecognition;

namespace Inkeys::CV
{
	namespace
	{
		constexpr std::size_t kMaximumSourcePoints = 1024 * 1024;
		constexpr std::size_t kMaximumPolygonEdges = 8;
		constexpr float kPi = 3.14159265358979323846f;
		// 边中段净转向取样的两个方向中点相距 0.30 条边长。
		constexpr float kCurvatureSpan = 0.30f;
		// 严格残差所用容差占常规容差的比例。
		constexpr float kStrictToleranceRatio = 0.40f;
		// 正多边形只做五边形与六边形：七、八边形手绘时与圆、正方形难以区分。
		constexpr std::size_t kMaximumRegularSides = 6;
		// 角点结构成立的条件：每个内角都是真实的角、没有过短的边、自由多边形贴得足够紧，
		// 并且比矩形与椭圆的严格残差至少低这个量。
		constexpr float kStructureMinimumAngleDegrees = 60.0f;
		constexpr float kStructureMaximumAngleDegrees = 150.0f;
		constexpr float kStructureMinimumEdgeRatio = 0.35f;
		constexpr float kStructureMaximumResidual = 0.15f;
		constexpr float kStructureResidualMargin = 0.05f;
		// 四边形的最短边不低于平均边长的这个比例，内角不小于这个角度。
		constexpr float kQuadrilateralMinimumEdgeRatio = 0.25f;
		constexpr float kQuadrilateralMinimumAngleDegrees = 30.0f;
		// 四个角与直角的偏差都不超过这个值的四边形归矩形处理。
		constexpr float kRectangleAngleToleranceDegrees = 10.0f;
		// 贴边比例过滤：离凸包边界超过 max(2×容差, 该比例×凸包短边) 的笔迹长度，占比超过上限即不是单个闭合图形。
		// 用三份实测日志标定：已识别出的图形占比均为 0，手写段约一半被滤掉；距离放宽到短边的 25%，
		// 使笔画在角上冲出头（不超过短边一半）的矩形不被误伤。
		constexpr float kOffHullShortSideRatio = 0.25f;
		constexpr float kMaximumOffHullRatio = 0.25f;
		// 角点结构确认的正多边形，边中段的圆弧证据达到此值即视为“歪圆”，整组不纠正。
		// 实测识别正确的五、六边形都不超过 0.28；被误纠正成多边形的手绘圆为 0.34、0.63。
		constexpr float kArcLikeStructureEvidence = 0.30f;
		using Reason = ShapeRecognitionRejectReason;
		using Thresholds = ShapeRecognitionThresholds;

		// 取消信号：识别被取消时从任何检查点抛出，由 EvaluateInkShapes 统一接住。
		// 取消轮询同时是后台识别的暂停点，检查点越密，暂停与取消的反应越快；一次正在执行的 OpenCV 调用不能中断。
		struct CancelledSignal {};
		void ThrowIfCancelled(const ShapeRecognitionCancellation* cancellation)
		{
			if (cancellation && cancellation->Requested()) throw CancelledSignal{};
		}

		struct SampledStroke
		{
			std::vector<cv::Point2f> points;
			std::vector<float> widths;
			float length = 0;
			float step = 0;
			std::size_t offset = 0;
		};

		struct PreparedInk
		{
			std::vector<SampledStroke> strokes;
			std::vector<cv::Point2f> points;
			std::vector<float> weights;
			cv::Point2d origin;
			ShapeRecognitionContext context;
			Thresholds thresholds;
			float medianWidth = 0;
			float length = 0;
		};

		// 参与拟合的采样点子集（去尾后）。
		struct ActivePoints
		{
			std::vector<cv::Point2f> points;
			std::vector<float> weights;
		};

		struct Model
		{
			ShapeModelKind kind = ShapeModelKind::Rectangle;
			std::vector<cv::Point2f> vertices;
			std::vector<float> arc;
			// 角区：每个顶点沿相邻边的长度、内切圆和外角；仅凸多边形使用。
			std::vector<float> cornerZone;
			std::vector<cv::Point2f> cornerCenter;
			std::vector<float> cornerRadius;
			std::vector<float> cornerReach;
			std::vector<float> exterior;
			float perimeter = 0;
			float shortSide = 0;
			float longSide = 0;
			float angle = 0;
			float orientation = 1;
			bool closed = true;
			// 椭圆按解析曲线投影，折线仅用于有界的周长参数化。
			cv::RotatedRect ellipse;
			// 正多边形参数：中心、外接圆半径、首顶点方位角与顶点绕向。
			cv::Point2f center = {};
			float radius = 0;
			float phase = 0;
			float winding = 1;
			float vertexDeviation = 0;
			// 规整为正多边形之前、各边自由拟合出的顶点。
			std::vector<cv::Point2f> freeVertices;
		};

		struct Projection
		{
			float distance = (std::numeric_limits<float>::max)();
			float arc = 0;
			float cornerArc = 0;
			std::size_t edge = 0;
			cv::Point2f normal = { 0, 1 };
			// 落在角区的尖角与内切圆弧之间，距离已按圆角放宽。
			bool rounded = false;
		};

		struct Interval { float begin; float end; };

		struct TailStats
		{
			float longest = 0;
			std::size_t count = 0;
			std::size_t trimmed = 0;
			// 有笔画过半不在轮廓带内：它不属于这个图形，不能当作尾巴去掉。
			bool unexplainedStroke = false;
		};

		struct Metrics
		{
			ShapeHypothesis hypothesis;
			std::array<float, kMaximumPolygonEdges> edgeCoverage = {};
			std::array<float, kMaximumPolygonEdges> edgeGap = {};
			std::array<float, kMaximumPolygonEdges> coveredLength = {};
			std::array<std::vector<float>, 4> distances;
			std::array<float, kMaximumShapeStrokeCount> strokeInlier = {};
			std::array<std::array<float, 4>, kMaximumShapeStrokeCount> contribution = {};
			float tolerance = 0;
			float minimumStrokeInlier = 1;
			// 不为 None 时，这个模型只参与竞争（保护原稿不被别的模型顶替），不用它来纠正。
			Reason correctionBlock = Reason::None;
			// 只因尺寸被否决，且规整与变形检查都能通过：去掉尺寸限制后本来可以纠正。
			bool sizeOnlyRejection = false;
		};

		float Length(cv::Point2f p) { return std::hypot(p.x, p.y); }
		float Dot(cv::Point2f a, cv::Point2f b) { return a.x * b.x + a.y * b.y; }
		float Cross(cv::Point2f a, cv::Point2f b) { return a.x * b.y - a.y * b.x; }
		float Clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
		bool Finite(cv::Point2f p) { return std::isfinite(p.x) && std::isfinite(p.y); }
		float WrapAngle(float angle, float period)
		{
			angle = std::fmod(angle, period);
			if (angle > period * 0.5f) angle -= period;
			if (angle <= -period * 0.5f) angle += period;
			return angle;
		}

		float Percentile(std::vector<float> values, float q)
		{
			if (values.empty()) return 0;
			std::sort(values.begin(), values.end());
			const float position = q * static_cast<float>(values.size() - 1);
			const auto index = static_cast<std::size_t>(position);
			return values[index] + (values[std::min(index + 1, values.size() - 1)] - values[index]) *
				(position - static_cast<float>(index));
		}

		float WeightedMedian(std::vector<std::pair<float, float>>& values)
		{
			std::sort(values.begin(), values.end());
			double total = 0;
			for (const auto& value : values) total += value.second;
			double sum = 0;
			for (const auto& value : values)
			{
				sum += value.second;
				if (sum >= total * 0.5) return value.first;
			}
			return values.back().first;
		}

		cv::Point2f ToDip(const InkPoint& p, const PreparedInk& ink)
		{
			return { static_cast<float>((static_cast<double>(p.x) - ink.origin.x) * ink.context.dipPerPixelX),
				static_cast<float>((static_cast<double>(p.y) - ink.origin.y) * ink.context.dipPerPixelY) };
		}

		InkPoint ToPixel(cv::Point2f p, const PreparedInk& ink)
		{
			return { static_cast<float>(p.x / ink.context.dipPerPixelX + ink.origin.x),
				static_cast<float>(p.y / ink.context.dipPerPixelY + ink.origin.y), 0 };
		}

		// 旋转图形的尺寸换算使用几何平均比例；x/y 标尺不同时仅轴对齐输出保持逐轴精确。
		float PixelsPerDip(const ShapeRecognitionContext& context)
		{
			return 1 / std::sqrt(context.dipPerPixelX * context.dipPerPixelY);
		}

		bool PhysicalScaleValid(const ShapeRecognitionContext& context)
		{
			return context.physicalScaleTrusted &&
				std::isfinite(context.millimetersPerDipX) && std::isfinite(context.millimetersPerDipY) &&
				context.millimetersPerDipX >= 0.01f && context.millimetersPerDipY >= 0.01f &&
				context.millimetersPerDipX <= 10 && context.millimetersPerDipY <= 10;
		}

		Reason Prepare(std::span<const InkStrokeView> input, const ShapeRecognitionContext& context,
			PreparedInk& ink, ShapeRecognitionDiagnostics* diagnostics)
		{
			ink.thresholds = ResolveShapeRecognitionThresholds(context);
			const Thresholds& t = ink.thresholds;
			if (input.empty() || input.size() > t.maximumStrokeCount) return Reason::InvalidStrokeCount;
			if (!std::isfinite(context.dipPerPixelX) || !std::isfinite(context.dipPerPixelY) ||
				context.dipPerPixelX <= 0 || context.dipPerPixelY <= 0) return Reason::InvalidDpiScale;
			if (input.front().points.empty()) return Reason::StrokeResamplingFailed;
			ink.context = context;
			ink.context.physicalScaleTrusted = PhysicalScaleValid(context);
			ink.context.scaleFallbackReason = ink.context.physicalScaleTrusted ? ShapeScaleFallbackReason::None :
				context.physicalScaleTrusted ? ShapeScaleFallbackReason::InvalidPhysicalScale : context.scaleFallbackReason;
			ink.origin = { input.front().points.front().x, input.front().points.front().y };
			std::size_t sourceCount = 0;
			std::vector<float> widths;
			const float widthScale = std::sqrt(context.dipPerPixelX) * std::sqrt(context.dipPerPixelY);
			// 先给每笔保留预算，避免较长的前几笔耗尽总点数而丢掉闭合边。
			const std::size_t budget = std::min(t.maximumPointsPerStroke,
				t.maximumTotalSampledPoints / input.size());
			for (const auto& source : input)
			{
				if (source.points.size() > kMaximumSourcePoints - sourceCount) return Reason::SourcePointLimit;
				sourceCount += source.points.size();
				if (source.points.size() < 2) return Reason::StrokeResamplingFailed;
				std::vector<double> arc(source.points.size(), 0);
				bool positiveWidth = false;
				for (std::size_t i = 0; i < source.points.size(); ++i)
				{
					const auto& p = source.points[i];
					if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.width) || p.width < 0)
						return Reason::InvalidSampleSet;
					positiveWidth |= p.width > 0;
					if (i) arc[i] = arc[i - 1] + Length(ToDip(p, ink) - ToDip(source.points[i - 1], ink));
				}
				if (!positiveWidth) return Reason::InvalidMedianWidth;
				const double length = arc.back();
				if (!std::isfinite(length) || length <= 0 || length > (std::numeric_limits<float>::max)())
					return Reason::StrokeResamplingFailed;
				const std::size_t count = static_cast<std::size_t>(std::clamp(
					std::ceil(length / t.resampleSpacingDip) + 1, 2.0, static_cast<double>(budget)));
				SampledStroke stroke;
				stroke.length = static_cast<float>(length);
				stroke.step = static_cast<float>(length / static_cast<double>(count - 1));
				stroke.offset = ink.points.size();
				std::size_t segment = 1;
				for (std::size_t i = 0; i < count; ++i)
				{
					const double target = length * i / static_cast<double>(count - 1);
					while (segment + 1 < arc.size() && arc[segment] < target) ++segment;
					const double span = arc[segment] - arc[segment - 1];
					const float fraction = span > 0 ? static_cast<float>(std::clamp((target - arc[segment - 1]) / span, 0.0, 1.0)) : 0;
					const auto a = ToDip(source.points[segment - 1], ink);
					const auto b = ToDip(source.points[segment], ink);
					const cv::Point2f point = a + (b - a) * fraction;
					const float width = (source.points[segment - 1].width * (1 - fraction) + source.points[segment].width * fraction) * widthScale;
					if (!Finite(point) || !std::isfinite(width)) return Reason::InvalidSampleSet;
					stroke.points.push_back(point);
					stroke.widths.push_back(width);
					if (width > 0) widths.push_back(width);
					ink.points.push_back(point);
					ink.weights.push_back(stroke.step * ((i == 0 || i + 1 == count) ? 0.5f : 1.0f));
				}
				ink.length += stroke.length;
				ink.strokes.push_back(std::move(stroke));
			}
			if (widths.empty()) return Reason::InvalidMedianWidth;
			ink.medianWidth = Percentile(std::move(widths), 0.5f);
			if (diagnostics)
			{
				diagnostics->sourcePointCount = sourceCount;
				diagnostics->sampledPointCount = ink.points.size();
				diagnostics->context = ink.context;
				diagnostics->thresholds = ink.thresholds;
				const float pixelScale = 1 / widthScale;
				diagnostics->medianWidth = ink.medianWidth * pixelScale;
				diagnostics->sourcePathLength = ink.length * pixelScale;
				for (std::size_t s = 0; s < ink.strokes.size(); ++s)
				{
					auto& report = diagnostics->strokes[s];
					report.sourcePointCount = input[s].points.size();
					report.sampledPointCount = ink.strokes[s].points.size();
					report.pathLength = ink.strokes[s].length * pixelScale;
					for (std::size_t i = 0; i < ink.strokes[s].points.size(); ++i)
					{
						auto point = ToPixel(ink.strokes[s].points[i], ink);
						point.width = ink.strokes[s].widths[i] * pixelScale;
						report.sampledPoints.push_back(point);
					}
				}
			}
			return Reason::None;
		}

		ActivePoints MakeActive(const PreparedInk& ink, const std::vector<std::uint8_t>* mask)
		{
			ActivePoints active;
			if (!mask) { active.points = ink.points; active.weights = ink.weights; return active; }
			active.points.reserve(ink.points.size()); active.weights.reserve(ink.points.size());
			for (std::size_t i = 0; i < ink.points.size(); ++i)
				if ((*mask)[i]) { active.points.push_back(ink.points[i]); active.weights.push_back(ink.weights[i]); }
			return active;
		}

		// 每笔两端各去掉一小段后的点集：用于在有尾巴时仍能取得干净的初值。
		std::vector<cv::Point2f> CorePoints(const PreparedInk& ink)
		{
			std::vector<cv::Point2f> core;
			core.reserve(ink.points.size());
			for (const auto& stroke : ink.strokes)
			{
				const float drop = std::min(ink.thresholds.maximumTailPerimeterRatio * ink.length, 0.10f * stroke.length);
				const auto skip = static_cast<std::ptrdiff_t>(stroke.step > 0 ? drop / stroke.step : 0);
				if (skip * 2 + 2 > static_cast<std::ptrdiff_t>(stroke.points.size())) continue;
				core.insert(core.end(), stroke.points.begin() + skip, stroke.points.end() - skip);
			}
			return core;
		}

		bool FinishModel(Model& model, float cornerZoneRatio)
		{
			model.arc = { 0 };
			model.perimeter = 0;
			const std::size_t count = model.vertices.size();
			const std::size_t edges = model.closed ? count : count - 1;
			for (std::size_t i = 0; i < edges; ++i)
			{
				const float length = Length(model.vertices[(i + 1) % count] - model.vertices[i]);
				if (!std::isfinite(length) || length < 0.001f) return false;
				model.perimeter += length;
				model.arc.push_back(model.perimeter);
			}
			model.cornerZone.clear(); model.cornerCenter.clear(); model.cornerRadius.clear();
			model.cornerReach.clear(); model.exterior.clear();
			if (model.closed)
			{
				const auto box = cv::minAreaRect(model.vertices);
				model.shortSide = std::min(box.size.width, box.size.height);
				model.longSide = std::max(box.size.width, box.size.height);
				if (model.kind != ShapeModelKind::Ellipse && count >= 3 && count <= kMaximumPolygonEdges)
				{
					double area = 0;
					for (std::size_t i = 0; i < count; ++i) area += Cross(model.vertices[i], model.vertices[(i + 1) % count]);
					model.orientation = area >= 0 ? 1.0f : -1.0f;
					model.cornerZone.assign(count, 0); model.cornerRadius.assign(count, 0);
					model.cornerCenter.assign(count, {}); model.exterior.assign(count, 0);
					model.cornerReach.assign(count, 0);
					for (std::size_t v = 0; v < count; ++v)
					{
						const auto previous = model.vertices[(v + count - 1) % count] - model.vertices[v];
						const auto next = model.vertices[(v + 1) % count] - model.vertices[v];
						const float previousLength = Length(previous), nextLength = Length(next);
						const float cosine = std::clamp(Dot(previous, next) / (previousLength * nextLength), -1.0f, 1.0f);
						const float interior = std::acos(cosine);
						model.exterior[v] = kPi - interior;
						// 过尖或接近平角的顶点不设圆角放宽。
						if (interior < 20 * kPi / 180 || interior > 170 * kPi / 180) continue;
						const cv::Point2f bisector = previous * (1 / previousLength) + next * (1 / nextLength);
						const float bisectorLength = Length(bisector);
						if (bisectorLength < 1e-4f) continue;
						const float zone = cornerZoneRatio * std::min(previousLength, nextLength);
						model.cornerZone[v] = zone;
						model.cornerRadius[v] = zone * std::tan(interior * 0.5f);
						model.cornerReach[v] = zone / std::cos(interior * 0.5f);
						model.cornerCenter[v] = model.vertices[v] + bisector * (model.cornerReach[v] / bisectorLength);
					}
				}
			}
			else model.longSide = model.perimeter;
			return std::isfinite(model.perimeter) && model.perimeter > 0;
		}

		Projection Project(const Model& model, cv::Point2f point)
		{
			Projection result;
			if (model.kind == ShapeModelKind::Ellipse)
			{
				const float angle = model.ellipse.angle * kPi / 180;
				const float c = std::cos(angle), s = std::sin(angle);
				const auto delta = point - model.ellipse.center;
				const float x = delta.x * c + delta.y * s, y = -delta.x * s + delta.y * c;
				const float a = model.ellipse.size.width * 0.5f, b = model.ellipse.size.height * 0.5f;
				float theta = std::atan2(y / b, x / a);
				for (int iteration = 0; iteration < 6; ++iteration)
				{
					const float ct = std::cos(theta), st = std::sin(theta);
					const float f = (b * b - a * a) * st * ct + a * x * st - b * y * ct;
					const float df = (b * b - a * a) * (ct * ct - st * st) + a * x * ct + b * y * st;
					if (std::abs(df) < 1e-6f) break;
					theta -= std::clamp(f / df, -0.5f, 0.5f);
				}
				theta = std::fmod(theta + 4 * kPi, 2 * kPi);
				const float ct = std::cos(theta), st = std::sin(theta);
				result.distance = std::hypot(x - a * ct, y - b * st);
				const float position = theta * static_cast<float>(model.vertices.size()) / (2 * kPi);
				if (!std::isfinite(position) || !std::isfinite(result.distance)) return Projection{};
				result.edge = std::min(static_cast<std::size_t>(position), model.vertices.size() - 1);
				result.arc = model.arc[result.edge] + (position - static_cast<float>(result.edge)) *
					(model.arc[result.edge + 1] - model.arc[result.edge]);
				cv::Point2f normal{ ct / a, st / b };
				normal *= 1 / Length(normal);
				result.normal = { normal.x * c - normal.y * s, normal.x * s + normal.y * c };
				return result;
			}
			const std::size_t count = model.vertices.size();
			float nearestSquared = (std::numeric_limits<float>::max)();
			float nearestAlong = 0, nearestLength = 1;
			for (std::size_t i = 0; i + 1 < model.arc.size(); ++i)
			{
				const auto a = model.vertices[i];
				const auto delta = model.vertices[(i + 1) % count] - a;
				const float length = model.arc[i + 1] - model.arc[i];
				const float fraction = std::clamp(Dot(point - a, delta) / (length * length), 0.0f, 1.0f);
				const auto offset = point - a - delta * fraction;
				const float squared = Dot(offset, offset);
				if (squared < nearestSquared)
				{
					nearestSquared = squared;
					result.edge = i;
					nearestAlong = fraction * length; nearestLength = length;
					result.arc = model.arc[i] + nearestAlong;
					result.normal = { -delta.y / length, delta.x / length };
				}
			}
			result.distance = std::sqrt(nearestSquared);
			if (!model.cornerZone.empty())
			{
				const std::size_t edge = result.edge;
				const bool nearStart = nearestAlong <= nearestLength - nearestAlong;
				const std::size_t vertex = nearStart ? edge : (edge + 1) % count;
				const float fromVertex = nearStart ? nearestAlong : nearestLength - nearestAlong;
				const auto corner = model.vertices[vertex];
				const auto before = model.vertices[(vertex + count - 1) % count];
				const auto after = model.vertices[(vertex + 1) % count];
				// 必须在该顶点两条邻边的内侧且不超出角区；只看最近边会把顶点外侧很远的点误判为在圆角内。
				const bool inside = Cross(corner - before, point - before) * model.orientation > 0 &&
					Cross(after - corner, point - corner) * model.orientation > 0 &&
					Length(point - corner) <= model.cornerReach[vertex];
				if (inside && model.cornerRadius[vertex] > 0 && fromVertex < model.cornerZone[vertex])
				{
					// 尖角与内切圆弧之间视为在轮廓上；越过圆弧向内的部分按到圆弧的距离计。
					const float toArc = model.cornerRadius[vertex] - Length(point - model.cornerCenter[vertex]);
					if (toArc <= 0) { result.distance = 0; result.rounded = true; }
					else if (toArc < result.distance) { result.distance = toArc; result.rounded = true; }
					if (result.rounded) result.cornerArc = nearStart ? model.arc[edge] : model.arc[edge + 1];
				}
			}
			return result;
		}

		float ToleranceFor(const Model& model, const PreparedInk& ink)
		{
			const Thresholds& t = ink.thresholds;
			const float upper = t.maximumEdgeBandShortSideRatio > 0
				? std::max(t.minimumEdgeBandDip, model.shortSide * t.maximumEdgeBandShortSideRatio)
				: t.maximumEdgeBandDip;
			return std::clamp(std::max({ t.minimumEdgeBandDip, model.shortSide * t.edgeBandShortSideRatio,
				ink.medianWidth * t.edgeBandWidthMultiple }), t.minimumEdgeBandDip, std::max(t.minimumEdgeBandDip, upper));
		}

		Model Rectangle(float left, float top, float right, float bottom, float angle, float cornerZoneRatio)
		{
			Model result;
			result.angle = angle;
			const cv::Point2f u{ std::cos(angle), std::sin(angle) }, v{ -u.y, u.x };
			result.vertices = { u * left + v * top, u * right + v * top,
				u * right + v * bottom, u * left + v * bottom };
			FinishModel(result, cornerZoneRatio);
			return result;
		}

		Model RectangleAround(cv::Point2f center, float width, float height, float angle, float cornerZoneRatio)
		{
			const cv::Point2f u{ std::cos(angle), std::sin(angle) }, v{ -u.y, u.x };
			const float cu = Dot(center, u), cvv = Dot(center, v);
			return Rectangle(cu - width * 0.5f, cvv - height * 0.5f, cu + width * 0.5f, cvv + height * 0.5f, angle, cornerZoneRatio);
		}

		bool EllipseModel(const cv::RotatedRect& e, Model& model)
		{
			if (!Finite(e.center) || !std::isfinite(e.angle) || !(e.size.width > 0.01f) || !(e.size.height > 0.01f) ||
				!std::isfinite(e.size.width) || !std::isfinite(e.size.height)) return false;
			model = {};
			model.kind = ShapeModelKind::Ellipse;
			model.ellipse = e;
			const float angle = e.angle * kPi / 180;
			for (int i = 0; i < 128; ++i)
			{
				const float theta = 2 * kPi * i / 128;
				const float x = e.size.width * 0.5f * std::cos(theta), y = e.size.height * 0.5f * std::sin(theta);
				model.vertices.push_back(e.center + cv::Point2f{ x * std::cos(angle) - y * std::sin(angle), x * std::sin(angle) + y * std::cos(angle) });
			}
			return FinishModel(model, 0);
		}

		bool RegularModel(cv::Point2f center, float radius, float phase, std::size_t sides, float winding,
			float cornerZoneRatio, Model& model)
		{
			if (!Finite(center) || !std::isfinite(radius) || !std::isfinite(phase) || radius <= 0.01f) return false;
			model = {};
			model.kind = ShapeModelKind::RegularPolygon;
			model.center = center; model.radius = radius; model.phase = phase; model.winding = winding;
			for (std::size_t i = 0; i < sides; ++i)
			{
				const float theta = phase + winding * 2 * kPi * static_cast<float>(i) / static_cast<float>(sides);
				model.vertices.push_back(center + cv::Point2f{ std::cos(theta), std::sin(theta) } * radius);
			}
			return FinishModel(model, cornerZoneRatio);
		}

		bool FitRectangle(const std::vector<cv::Point2f>& seed, const ActivePoints& active,
			const Thresholds& t, Model& result, const ShapeRecognitionCancellation* cancellation)
		{
			const auto delta = seed[1] - seed[0];
			float angle = std::atan2(delta.y, delta.x);
			angle = std::atan2(std::sin(4 * angle), std::cos(4 * angle)) * 0.25f;
			cv::Point2f u{ std::cos(angle), std::sin(angle) }, v{ -u.y, u.x };
			float left = Dot(seed[0], u), right = left, top = Dot(seed[0], v), bottom = top;
			for (const auto p : seed)
			{
				left = std::min(left, Dot(p, u)); right = std::max(right, Dot(p, u));
				top = std::min(top, Dot(p, v)); bottom = std::max(bottom, Dot(p, v));
			}
			// 初值阶段不使用圆角放宽，边归属只看最近边。
			result = Rectangle(left, top, right, bottom, angle, 0);
			if (result.arc.size() != 5) return false;
			float previousAngle = angle;
			std::array<float, 4> previousPositions = { top, right, bottom, left };
			for (std::size_t iteration = 0; iteration < t.maximumFitIterations; ++iteration)
			{
				// 每轮四次稳健直线拟合，是拟合里最重的部分：每轮开始前检查一次。
				ThrowIfCancelled(cancellation);
				std::array<std::vector<cv::Point2f>, 4> groups;
				std::array<std::vector<std::size_t>, 4> indices;
				for (std::size_t i = 0; i < active.points.size(); ++i)
				{
					const auto edge = Project(result, active.points[i]).edge;
					groups[edge].push_back(active.points[i]); indices[edge].push_back(i);
				}
				double c = 0, s = 0;
				for (std::size_t edge = 0; edge < 4; ++edge)
				{
					if (groups[edge].size() < 2) return false;
					cv::Vec4f line;
					cv::fitLine(groups[edge], line, cv::DIST_HUBER, 0, 0.01, 0.001);
					const double direction = std::atan2(line[1], line[0]);
					const float weight = result.arc[edge + 1] - result.arc[edge];
					c += std::cos(4 * direction) * weight; s += std::sin(4 * direction) * weight;
				}
				angle = static_cast<float>(std::atan2(s, c) * 0.25);
				u = { std::cos(angle), std::sin(angle) }; v = { -u.y, u.x };
				std::array<float, 4> positions = {};
				for (std::size_t edge = 0; edge < 4; ++edge)
				{
					std::vector<std::pair<float, float>> values;
					for (const auto i : indices[edge]) values.emplace_back(Dot(active.points[i], edge % 2 ? u : v), active.weights[i]);
					positions[edge] = WeightedMedian(values);
				}
				if (positions[1] <= positions[3] || positions[2] <= positions[0]) return false;
				result = Rectangle(positions[3], positions[0], positions[1], positions[2], angle, 0);
				if (result.arc.size() != 5) return false;
				// 已收敛就停：稳健直线拟合是这里的主要开销，多数样本两三轮即稳定。
				float moved = 0;
				for (std::size_t edge = 0; edge < 4; ++edge) moved = std::max(moved, std::abs(positions[edge] - previousPositions[edge]));
				const bool converged = iteration > 0 && std::abs(angle - previousAngle) < 1e-3f && moved < 0.05f;
				previousAngle = angle; previousPositions = positions;
				if (converged) break;
			}
			if (result.shortSide <= 0.001f) return false;
			result = Rectangle(Dot(result.vertices[0], u), Dot(result.vertices[0], v),
				Dot(result.vertices[2], u), Dot(result.vertices[2], v), angle, t.cornerZoneEdgeRatio);
			return result.arc.size() == 5 && result.shortSide > 0.001f;
		}

		// 自由凸多边形：按最近边分组拟合直线，相邻直线求交得顶点。
		bool FitPolygon(const std::vector<cv::Point2f>& seed, const ActivePoints& active,
			const Thresholds& t, Model& result, const ShapeRecognitionCancellation* cancellation)
		{
			result = {};
			result.kind = seed.size() == 3 ? ShapeModelKind::Triangle :
				seed.size() == 4 ? ShapeModelKind::Quadrilateral : ShapeModelKind::RegularPolygon;
			result.vertices = seed;
			if (!FinishModel(result, 0)) return false;
			for (std::size_t iteration = 0; iteration < t.maximumFitIterations; ++iteration)
			{
				ThrowIfCancelled(cancellation);
				std::vector<std::vector<cv::Point2f>> groups(seed.size());
				for (const auto point : active.points) groups[Project(result, point).edge].push_back(point);
				std::vector<cv::Vec4f> lines(seed.size());
				for (std::size_t e = 0; e < seed.size(); ++e)
				{
					if (groups[e].size() < 2) return false;
					cv::fitLine(groups[e], lines[e], cv::DIST_HUBER, 0, 0.01, 0.001);
				}
				float moved = 0;
				for (std::size_t e = 0; e < seed.size(); ++e)
				{
					const auto a = lines[(e + seed.size() - 1) % seed.size()], b = lines[e];
					const float det = a[0] * b[1] - a[1] * b[0];
					if (std::abs(det) < 0.05f) return false;
					const float along = ((b[2] - a[2]) * b[1] - (b[3] - a[3]) * b[0]) / det;
					const cv::Point2f vertex{ a[2] + a[0] * along, a[3] + a[1] * along };
					if (!Finite(vertex)) return false;
					moved = std::max(moved, Length(vertex - result.vertices[e]));
					result.vertices[e] = vertex;
				}
				if (!cv::isContourConvex(result.vertices) || !FinishModel(result, 0)) return false;
				if (iteration > 0 && moved < 0.05f) break;
			}
			return FinishModel(result, t.cornerZoneEdgeRatio);
		}

		// 由自由拟合的各边求正多边形：先定相位，再对中心与边心距做最小二乘。
		bool FitRegularPolygon(const std::vector<cv::Point2f>& seed, const ActivePoints& active,
			const Thresholds& t, Model& result, const ShapeRecognitionCancellation* cancellation)
		{
			Model free;
			if (!FitPolygon(seed, active, t, free, cancellation)) return false;
			const std::size_t sides = free.vertices.size();
			cv::Point2f centroid{};
			for (const auto v : free.vertices) centroid += v;
			centroid *= 1.0f / static_cast<float>(sides);
			std::vector<float> normalAngle(sides);
			std::vector<cv::Point2f> middle(sides);
			std::vector<float> weight(sides);
			for (std::size_t e = 0; e < sides; ++e)
			{
				const auto a = free.vertices[e], b = free.vertices[(e + 1) % sides];
				const auto delta = b - a;
				cv::Point2f normal{ delta.y, -delta.x };
				middle[e] = (a + b) * 0.5f;
				if (Dot(normal, middle[e] - centroid) < 0) normal = -normal;
				normalAngle[e] = std::atan2(normal.y, normal.x);
				weight[e] = Length(delta);
			}
			const float winding = WrapAngle(normalAngle[1] - normalAngle[0], 2 * kPi) >= 0 ? 1.0f : -1.0f;
			const float stepAngle = winding * 2 * kPi / static_cast<float>(sides);
			double c = 0, s = 0;
			for (std::size_t e = 0; e < sides; ++e)
			{
				const float base = normalAngle[e] - stepAngle * static_cast<float>(e);
				c += std::cos(base) * weight[e]; s += std::sin(base) * weight[e];
			}
			const float firstNormal = static_cast<float>(std::atan2(s, c));
			cv::Matx33d normalMatrix = cv::Matx33d::zeros();
			cv::Vec3d right(0, 0, 0);
			for (std::size_t e = 0; e < sides; ++e)
			{
				const float theta = firstNormal + stepAngle * static_cast<float>(e);
				const cv::Vec3d row(std::cos(theta), std::sin(theta), 1.0);
				const double offset = row[0] * middle[e].x + row[1] * middle[e].y;
				for (int i = 0; i < 3; ++i)
				{
					for (int j = 0; j < 3; ++j) normalMatrix(i, j) += weight[e] * row[i] * row[j];
					right[i] += weight[e] * row[i] * offset;
				}
			}
			if (std::abs(cv::determinant(normalMatrix)) < 1e-9) return false;
			const cv::Matx31d solution = normalMatrix.solve(cv::Matx31d(right[0], right[1], right[2]), cv::DECOMP_LU);
			const cv::Point2f center{ static_cast<float>(solution(0)), static_cast<float>(solution(1)) };
			const float apothem = static_cast<float>(solution(2));
			if (!(apothem > 0.01f)) return false;
			const float radius = apothem / std::cos(kPi / static_cast<float>(sides));
			// 顶点 e 位于边 e-1 与边 e 之间。
			const float phase = firstNormal - stepAngle * 0.5f;
			if (!RegularModel(center, radius, phase, sides, winding, t.cornerZoneEdgeRatio, result)) return false;
			float deviation = 0;
			for (std::size_t e = 0; e < sides; ++e)
				deviation = std::max(deviation, Length(result.vertices[e] - free.vertices[e]));
			result.vertexDeviation = deviation / radius;
			result.freeVertices = free.vertices;
			return true;
		}

		float MergeCoverage(const std::vector<Interval>& intervals, float begin, float end, float* gap = nullptr)
		{
			float cursor = begin, covered = 0, largest = 0;
			for (const auto interval : intervals)
			{
				const float a = std::clamp(interval.begin, begin, end), b = std::clamp(interval.end, begin, end);
				if (b <= a) continue;
				largest = std::max(largest, a - cursor);
				covered += std::max(0.0f, b - std::max(cursor, a)); cursor = std::max(cursor, b);
			}
			largest = std::max(largest, end - cursor);
			if (gap) *gap = largest;
			return covered;
		}

		// 每笔两端连续离开轮廓带的部分是尾巴：从拟合与计分中去掉，长度另行限制。
		TailStats FindTails(const Model& model, const PreparedInk& ink, float tolerance, std::vector<std::uint8_t>& mask)
		{
			TailStats stats;
			mask.assign(ink.points.size(), 1);
			for (const auto& stroke : ink.strokes)
			{
				const std::size_t count = stroke.points.size();
				std::size_t lead = 0, trail = 0;
				while (lead < count && Project(model, stroke.points[lead]).distance > tolerance) ++lead;
				if (lead < count)
					while (trail < count - lead && Project(model, stroke.points[count - 1 - trail]).distance > tolerance) ++trail;
				if ((lead + trail) * 2 > count) stats.unexplainedStroke = true;
				for (std::size_t i = 0; i < lead; ++i) mask[stroke.offset + i] = 0;
				for (std::size_t i = 0; i < trail; ++i) mask[stroke.offset + count - 1 - i] = 0;
				for (const std::size_t run : { lead, trail })
				{
					if (!run) continue;
					++stats.count; stats.trimmed += run;
					stats.longest = std::max(stats.longest, static_cast<float>(run) * stroke.step);
				}
			}
			return stats;
		}

		void Fail(ShapeHypothesis& h, Reason reason)
		{
			if (h.rejectionReason == Reason::None) h.rejectionReason = reason;
			if (h.failureCount < h.failures.size()) h.failures[h.failureCount++] = reason;
		}

		// 唯一的否决原因是“太小”。
		bool OnlyTooSmall(const ShapeHypothesis& h)
		{
			return !h.eligible && h.failureCount == 1 && h.failures[0] == Reason::ShapeTooSmall &&
				h.rejectionReason == Reason::ShapeTooSmall;
		}

		float DeformationP90(const Model& model, const PreparedInk& ink, const std::vector<std::uint8_t>& mask)
		{
			std::vector<float> distances;
			distances.reserve(ink.points.size());
			for (std::size_t i = 0; i < ink.points.size(); ++i)
				if (mask[i]) distances.push_back(Project(model, ink.points[i]).distance);
			return Percentile(std::move(distances), 0.9f);
		}

		bool IsPolygonKind(ShapeModelKind kind)
		{
			return kind == ShapeModelKind::Rectangle || kind == ShapeModelKind::Triangle ||
				kind == ShapeModelKind::Quadrilateral || kind == ShapeModelKind::RegularPolygon;
		}

		int ParameterCount(ShapeModelKind kind)
		{
			switch (kind)
			{
			case ShapeModelKind::Line: return 4;
			case ShapeModelKind::Triangle: return 6;
			case ShapeModelKind::Quadrilateral: return 8;
			case ShapeModelKind::RegularPolygon: return 4;
			default: return 5;
			}
		}

		Metrics Measure(const Model& model, const PreparedInk& ink, const std::vector<std::uint8_t>& mask,
			const TailStats& tails, bool reportDistances)
		{
			const Thresholds& t = ink.thresholds;
			Metrics metrics;
			auto& h = metrics.hypothesis;
			h.model = model.kind; h.closed = model.closed; h.strokeCount = ink.strokes.size();
			h.rejectionReason = Reason::None;
			h.sides = model.kind == ShapeModelKind::RegularPolygon ? static_cast<std::uint32_t>(model.vertices.size()) : 0;
			metrics.tolerance = ToleranceFor(model, ink);
			const float tolerance = metrics.tolerance;
			h.toleranceDip = h.toleranceDipX = h.toleranceDipY = tolerance;
			h.perimeterDip = model.perimeter;
			const bool polygon = model.closed && IsPolygonKind(model.kind);
			const std::size_t edgeCount = model.arc.size() - 1;

			std::vector<Interval> intervals;
			// 边中段四个区间的点和，用于估计沿边的净转向。
			std::array<std::array<cv::Point2f, 4>, kMaximumPolygonEdges> binSum = {};
			std::array<std::array<float, 4>, kMaximumPolygonEdges> binWeight = {};
			double error = 0, strictError = 0, inlier = 0, total = 0, longestStroke = 0;
			float longestDetour = 0;
			for (std::size_t s = 0; s < ink.strokes.size(); ++s)
			{
				const auto& stroke = ink.strokes[s];
				const auto& points = stroke.points;
				double strokeInlier = 0, strokeLength = 0;
				// 尾巴已去掉，剩余部分里连续离开轮廓带的一段就是“中途绕出去”。
				float detour = 0;
				for (std::size_t i = 1; i < points.size(); ++i)
				{
					if (!mask[stroke.offset + i - 1] || !mask[stroke.offset + i]) continue;
					const float length = Length(points[i] - points[i - 1]);
					const auto a = Project(model, points[i - 1]), b = Project(model, points[i]);
					const auto middlePoint = (points[i] + points[i - 1]) * 0.5f;
					const auto mid = Project(model, middlePoint);
					const float residual = mid.distance / tolerance;
					error += std::min(residual * residual, 1.0f) * length; total += length; strokeLength += length;
					const float strict = residual / kStrictToleranceRatio;
					strictError += std::min(strict * strict, 1.0f) * length;
					if (reportDistances && mid.edge < 4) metrics.distances[mid.edge].push_back(mid.distance);
					if (mid.distance > tolerance) { detour += length; longestDetour = std::max(longestDetour, detour); }
					else detour = 0;
					if (mid.distance <= tolerance)
					{
						inlier += length; strokeInlier += length;
						if (polygon && mid.edge < 4 && s < metrics.contribution.size()) metrics.contribution[s][mid.edge] += length;
						if (polygon && mid.edge < kMaximumPolygonEdges)
						{
							const float edgeLength = model.arc[mid.edge + 1] - model.arc[mid.edge];
							const float along = (mid.arc - model.arc[mid.edge]) / edgeLength;
							const int bin = along < 0.20f ? -1 : along < 0.35f ? 0 : along < 0.50f ? 1 :
								along < 0.65f ? 2 : along <= 0.80f ? 3 : -1;
							if (bin >= 0) { binSum[mid.edge][bin] += middlePoint * length; binWeight[mid.edge][bin] += length; }
						}
					}
					if (a.distance > tolerance || b.distance > tolerance || mid.distance > tolerance) continue;
					float begin = a.arc, end = b.arc;
					if (begin > end) std::swap(begin, end);
					if (model.closed && end - begin > model.perimeter * 0.5f)
					{
						if (model.perimeter - end + begin <= 2 * length + 0.01f)
						{
							intervals.push_back({ end, model.perimeter }); intervals.push_back({ 0, begin });
						}
					}
					else if (end - begin <= 2 * length + 0.01f) intervals.push_back({ begin, end });
					// 沿圆角走的笔迹投影不到顶点附近，把顶点到投影之间补为已覆盖。
					for (const auto& projection : { a, b })
						if (projection.rounded)
							intervals.push_back({ std::min(projection.arc, projection.cornerArc), std::max(projection.arc, projection.cornerArc) });
				}
				longestStroke = std::max(longestStroke, strokeLength);
				if (s < metrics.strokeInlier.size())
				{
					metrics.strokeInlier[s] = strokeLength > 0 ? static_cast<float>(strokeInlier / strokeLength) : 0;
					metrics.minimumStrokeInlier = std::min(metrics.minimumStrokeInlier, metrics.strokeInlier[s]);
				}
			}
			std::sort(intervals.begin(), intervals.end(), [](const auto& a, const auto& b) { return a.begin < b.begin; });
			h.residual = total > 0 ? static_cast<float>(error / total) : 1;
			h.strictResidual = total > 0 ? static_cast<float>(strictError / total) : 1;
			h.inlierRatio = total > 0 ? static_cast<float>(inlier / total) : 0;

			// 覆盖与缺口：闭合轮廓首尾相接处的缺口合并计算。
			float covered = 0, largestGap = 0, cursor = 0, firstBegin = model.perimeter;
			bool any = false;
			for (const auto interval : intervals)
			{
				if (interval.end <= interval.begin) continue;
				if (!any) { firstBegin = interval.begin; cursor = interval.begin; any = true; }
				largestGap = std::max(largestGap, interval.begin - cursor);
				covered += std::max(0.0f, interval.end - std::max(cursor, interval.begin));
				cursor = std::max(cursor, interval.end);
			}
			if (!any) largestGap = model.perimeter;
			else if (model.closed) largestGap = std::max(largestGap, model.perimeter - cursor + firstBegin);
			else largestGap = std::max({ largestGap, firstBegin, model.perimeter - cursor });
			h.coverage = Clamp01(covered / model.perimeter);
			h.largestGapDip = largestGap;
			h.totalGapDip = std::max(0.0f, model.perimeter - covered);
			h.gapLimitDip = std::max(2 * tolerance, t.maximumGapPerimeterRatio * model.perimeter);
			h.totalGapLimitDip = std::max(2 * tolerance, t.maximumTotalGapPerimeterRatio * model.perimeter);
			h.longestTailDip = tails.longest; h.tailCount = tails.count; h.trimmedPointCount = tails.trimmed;
			h.tailLimitDip = std::max(2 * tolerance, t.maximumTailPerimeterRatio * model.perimeter);
			h.pathPerimeterRatio = static_cast<float>(total) / model.perimeter;
			h.longestDetourDip = longestDetour;
			h.detourLimitDip = std::max(2 * tolerance, t.maximumDetourPerimeterRatio * model.perimeter);
			h.minimumStrokeOnEdgeRatio = metrics.minimumStrokeInlier;

			h.baseQuality = 0.50f * (1 - h.residual) + 0.30f * h.coverage + 0.20f * h.inlierRatio -
				0.01f * static_cast<float>(ParameterCount(model.kind) - 2);
			h.quality = h.baseQuality;

			const float minimum = std::max(t.minimumShortSideDip, t.minimumShortSideWidthMultiple * ink.medianWidth);
			if ((model.closed ? model.shortSide : model.longSide) + 0.001f < minimum) Fail(h, Reason::ShapeTooSmall);
			if (model.closed && model.longSide / model.shortSide > t.maximumAspectRatio + 0.001f) Fail(h, Reason::AspectRatioTooLarge);
			if (h.pathPerimeterRatio < t.minimumPathPerimeterRatio || h.pathPerimeterRatio > t.maximumPathPerimeterRatio)
				Fail(h, Reason::PathLengthRatioOutOfRange);
			if (model.closed)
			{
				// 以下三项保护随意圈画：绕圈、尾巴过长、缺口过大。
				// 绕圈按单笔判断：多笔重描允许，任何一笔自己绕过一圈半都算涂画。
				if (longestStroke > t.maximumSingleStrokePathRatio * model.perimeter) Fail(h, Reason::LoopedStroke);
				// 无关笔画：去尾去掉过半，或去尾后仍有一半以上不在轮廓带内。
				if (tails.unexplainedStroke || metrics.minimumStrokeInlier < t.minimumStrokeOnEdgeRatio)
					Fail(h, Reason::StrokeEdgeRatioTooLow);
				if (h.longestDetourDip > h.detourLimitDip) Fail(h, Reason::DetourTooLong);
				if (h.longestTailDip > h.tailLimitDip) Fail(h, Reason::TailTooLong);
				if (h.largestGapDip > h.gapLimitDip) Fail(h, Reason::GapTooLarge);
				if (h.totalGapDip > h.totalGapLimitDip) Fail(h, Reason::TotalGapTooLarge);
			}
			else if (h.coverage < 1 - t.maximumTotalGapPerimeterRatio) Fail(h, Reason::TotalCoverageTooLow);
			if (polygon)
			{
				// 缺边保护：不能用其余边的覆盖掩盖整条边的缺失。
				float turn = 0, expected = 0;
				for (std::size_t e = 0; e < edgeCount && e < kMaximumPolygonEdges; ++e)
				{
					const float edgeLength = model.arc[e + 1] - model.arc[e];
					metrics.coveredLength[e] = MergeCoverage(intervals, model.arc[e], model.arc[e + 1], &metrics.edgeGap[e]);
					metrics.edgeCoverage[e] = metrics.coveredLength[e] / edgeLength;
					h.minimumEdgeCoverage = std::min(h.minimumEdgeCoverage, metrics.edgeCoverage[e]);
					const auto& weights = binWeight[e];
					if (weights[0] <= 0 || weights[1] <= 0 || weights[2] <= 0 || weights[3] <= 0) continue;
					const auto first = binSum[e][1] * (1 / weights[1]) - binSum[e][0] * (1 / weights[0]);
					const auto second = binSum[e][3] * (1 / weights[3]) - binSum[e][2] * (1 / weights[2]);
					if (Length(first) < 1e-3f || Length(second) < 1e-3f) continue;
					// 圆弧向外鼓：沿顶点绕向前进时方向持续同向偏转。
					const float edgeTurn = std::atan2(Cross(first, second), Dot(first, second));
					h.largestEdgeBendDegrees = std::max(h.largestEdgeBendDegrees, std::abs(edgeTurn) * 180 / kPi);
					turn += edgeTurn * model.orientation;
					expected += kCurvatureSpan * 0.5f * (model.exterior[e] + model.exterior[(e + 1) % edgeCount]);
				}
				if (h.minimumEdgeCoverage < t.minimumEdgeCoverage) Fail(h, Reason::EdgeCoverageTooLow);
				if (expected > 0.5f * kCurvatureSpan * 2 * kPi) h.curvatureEvidence = Clamp01(turn / expected);
			}
			// 顶点偏离的上限取决于角点结构是否确认，在全部模型评估之后判定。
			h.vertexDeviationRatio = model.kind == ShapeModelKind::RegularPolygon ? model.vertexDeviation : 0;
			h.eligible = h.failureCount == 0;
			return metrics;
		}

		float SideDifference(float a, float b) { return std::abs(a - b) / std::max({ a, b, 1e-6f }); }

		float InteriorAngle(cv::Point2f previous, cv::Point2f vertex, cv::Point2f next)
		{
			const auto a = previous - vertex, b = next - vertex;
			const float lengths = Length(a) * Length(b);
			return lengths < 1e-6f ? 0.0f : std::acos(std::clamp(Dot(a, b) / lengths, -1.0f, 1.0f));
		}

		cv::Point2f Rotated(cv::Point2f vector, float angle)
		{
			const float c = std::cos(angle), s = std::sin(angle);
			return { vector.x * c - vector.y * s, vector.x * s + vector.y * c };
		}

		cv::Point2f Unit(cv::Point2f vector)
		{
			const float length = Length(vector);
			return length < 1e-6f ? cv::Point2f{ 1, 0 } : vector * (1 / length);
		}

		// 把最接近水平的一条边转到水平。整体刚性旋转，不破坏已经吸附好的等长、平行、直角。
		template <std::size_t N>
		void LevelRigid(std::array<cv::Point2f, N>& vertices, float snapAngle, float snapLimit, ShapeHypothesis& h)
		{
			cv::Point2f center{};
			for (const auto v : vertices) center += v;
			center *= 1.0f / static_cast<float>(N);
			float smallest = snapAngle, rotation = 0;
			bool found = false;
			for (std::size_t e = 0; e < N; ++e)
			{
				const auto delta = vertices[(e + 1) % N] - vertices[e];
				const float tilt = WrapAngle(std::atan2(delta.y, delta.x), kPi);
				if (std::abs(tilt) <= smallest) { smallest = std::abs(tilt); rotation = -tilt; found = true; }
			}
			if (!found) return;
			float reach = 0;
			for (const auto v : vertices) reach = std::max(reach, Length(v - center));
			const float displacement = reach * 2 * std::sin(std::abs(rotation) * 0.5f);
			if (displacement > snapLimit) return;
			for (auto& v : vertices) v = center + Rotated(v - center, rotation);
			h.fittedAngleDegrees = -rotation * 180 / kPi; h.snapDisplacementDip = displacement; h.rotationSnapped = true;
		}

		struct TriangleCandidate { ShapeVariant variant; std::array<cv::Point2f, 3> vertices; };
		struct QuadCandidate { ShapeVariant variant; std::array<cv::Point2f, 4> vertices; };

		// 三角形的规整阶梯：等边 → 等腰，等腰直角 → 直角，最后是不改形状的一般三角形。
		std::vector<TriangleCandidate> TriangleLadder(const std::array<cv::Point2f, 3>& v, const Thresholds& t)
		{
			std::vector<TriangleCandidate> ladder;
			// side[i] 是顶点 i 的对边；顶点 i 的两条邻边是 side[(i+1)%3] 与 side[(i+2)%3]。
			std::array<float, 3> side = {}, angle = {};
			for (std::size_t i = 0; i < 3; ++i)
			{
				side[i] = Length(v[(i + 1) % 3] - v[(i + 2) % 3]);
				angle[i] = InteriorAngle(v[(i + 2) % 3], v[i], v[(i + 1) % 3]);
			}
			const float longest = std::max({ side[0], side[1], side[2] }), shortest = std::min({ side[0], side[1], side[2] });
			std::size_t apex = 0, corner = 0;
			for (std::size_t i = 1; i < 3; ++i)
			{
				if (SideDifference(side[(i + 1) % 3], side[(i + 2) % 3]) < SideDifference(side[(apex + 1) % 3], side[(apex + 2) % 3])) apex = i;
				if (std::abs(angle[i] - kPi * 0.5f) < std::abs(angle[corner] - kPi * 0.5f)) corner = i;
			}
			const auto legsEqual = [&](std::size_t i) { return SideDifference(side[(i + 1) % 3], side[(i + 2) % 3]) <= t.isoscelesSideTolerance; };
			const bool right = std::abs(angle[corner] - kPi * 0.5f) <= t.rightAngleToleranceDegrees * kPi / 180;
			// 以顶点 i 为顶角：底边不动，顶角移到底边的中垂线上。
			const auto isosceles = [&](std::size_t i) -> std::array<cv::Point2f, 3>
			{
				const auto b = v[(i + 1) % 3], d = v[(i + 2) % 3], middle = (b + d) * 0.5f;
				const auto along = Unit(d - b);
				const cv::Point2f normal{ -along.y, along.x };
				return { middle + normal * Dot(v[i] - middle, normal), b, d };
			};
			// 以顶点 i 为直角：斜边不动，直角顶点移到以斜边为直径的圆上；等腰直角再移到中垂线上。
			const auto rightAngled = [&](std::size_t i, bool equalLegs) -> std::array<cv::Point2f, 3>
			{
				const auto q = v[(i + 1) % 3], r = v[(i + 2) % 3], middle = (q + r) * 0.5f;
				const float radius = Length(r - q) * 0.5f;
				cv::Point2f direction = Unit(v[i] - middle);
				if (equalLegs)
				{
					const auto along = Unit(r - q);
					const cv::Point2f normal{ -along.y, along.x };
					direction = Dot(v[i] - middle, normal) >= 0 ? normal : -normal;
				}
				return { middle + direction * radius, q, r };
			};
			if (longest > 0 && (longest - shortest) / longest <= t.equilateralSideTolerance)
			{
				cv::Point2f center = (v[0] + v[1] + v[2]) * (1.0f / 3);
				const float radius = (Length(v[0] - center) + Length(v[1] - center) + Length(v[2] - center)) / 3;
				const float step = (Cross(v[1] - v[0], v[2] - v[0]) >= 0 ? 1.0f : -1.0f) * 2 * kPi / 3;
				double c = 0, s = 0;
				for (std::size_t i = 0; i < 3; ++i)
				{
					const auto delta = v[i] - center;
					const float base = std::atan2(delta.y, delta.x) - step * static_cast<float>(i);
					c += std::cos(base); s += std::sin(base);
				}
				const float phase = static_cast<float>(std::atan2(s, c));
				std::array<cv::Point2f, 3> regular;
				for (std::size_t i = 0; i < 3; ++i)
				{
					const float theta = phase + step * static_cast<float>(i);
					regular[i] = center + cv::Point2f{ std::cos(theta), std::sin(theta) } * radius;
				}
				ladder.push_back({ ShapeVariant::EquilateralTriangle, regular });
			}
			// 各档独立判定：前一档因改动过大被放弃时，后面符合条件的档仍有机会。
			if (right && legsEqual(corner)) ladder.push_back({ ShapeVariant::IsoscelesRightTriangle, rightAngled(corner, true) });
			if (legsEqual(apex)) ladder.push_back({ ShapeVariant::IsoscelesTriangle, isosceles(apex) });
			if (right) ladder.push_back({ ShapeVariant::RightTriangle, rightAngled(corner, false) });
			ladder.push_back({ ShapeVariant::None, v });
			return ladder;
		}

		// 四边形的规整阶梯：菱形 → 平行四边形，等腰梯形或直角梯形 → 梯形，最后是不改形状的一般四边形。
		std::vector<QuadCandidate> QuadrilateralLadder(const std::array<cv::Point2f, 4>& q, const Thresholds& t)
		{
			std::vector<QuadCandidate> ladder;
			// 对边方向相反，偏差取一条边与另一条反向之间的夹角。
			const auto deviation = [&](std::size_t e)
			{
				const auto a = q[(e + 1) % 4] - q[e], b = q[(e + 2) % 4] - q[(e + 3) % 4];
				const float lengths = Length(a) * Length(b);
				return lengths < 1e-6f ? kPi : std::acos(std::clamp(Dot(a, b) / lengths, -1.0f, 1.0f));
			};
			const float parallel = t.parallelToleranceDegrees * kPi / 180;
			const bool first = deviation(0) <= parallel, second = deviation(1) <= parallel;
			if (first && second)
			{
				// 最小二乘的平行四边形：中心不动，两条半对角线各取对角顶点差的一半。
				const auto center = (q[0] + q[1] + q[2] + q[3]) * 0.25f;
				const auto d1 = (q[0] - q[2]) * 0.5f, d2 = (q[1] - q[3]) * 0.5f;
				float longest = 0, shortest = (std::numeric_limits<float>::max)();
				for (std::size_t e = 0; e < 4; ++e)
				{
					const float length = Length(q[(e + 1) % 4] - q[e]);
					longest = std::max(longest, length); shortest = std::min(shortest, length);
				}
				// 是否菱形看拟合出的四条边：规整成平行四边形之后对边已被平均，会把不等的边抹平。
				if (SideDifference(longest, shortest) <= t.rhombusSideTolerance)
				{
					// 菱形的对角线互相垂直：两条半对角线各转一半的偏差。
					const float between = std::atan2(Cross(d1, d2), Dot(d1, d2));
					const float half = ((between >= 0 ? kPi * 0.5f : -kPi * 0.5f) - between) * 0.5f;
					const auto r1 = Rotated(d1, -half), r2 = Rotated(d2, half);
					ladder.push_back({ ShapeVariant::Rhombus, { center + r1, center + r2, center - r1, center - r2 } });
				}
				ladder.push_back({ ShapeVariant::Parallelogram, { center + d1, center + d2, center - d1, center - d2 } });
			}
			else if (first || second)
			{
				// 调整顶点顺序，使 v0→v1 与 v3→v2 是同向的两底。
				const std::size_t shift = first ? 0 : 1;
				const std::array<cv::Point2f, 4> v = { q[shift], q[(shift + 1) % 4], q[(shift + 2) % 4], q[(shift + 3) % 4] };
				const auto along = Unit((v[1] - v[0]) + (v[2] - v[3]));
				const auto topMiddle = (v[0] + v[1]) * 0.5f, baseMiddle = (v[3] + v[2]) * 0.5f;
				const auto onLine = [&](cv::Point2f middle, cv::Point2f point) { return middle + along * Dot(point - middle, along); };
				std::array<cv::Point2f, 4> trapezoid = { onLine(topMiddle, v[0]), onLine(topMiddle, v[1]), onLine(baseMiddle, v[2]), onLine(baseMiddle, v[3]) };
				const auto offset = baseMiddle - topMiddle;
				const float height = Length(offset - along * Dot(offset, along));
				if (height > 1e-3f)
				{
					// 两腰相对于“垂直于底”的倾斜量；等腰时一正一负、大小相等。
					const float leftSkew = Dot(trapezoid[3] - trapezoid[0], along), rightSkew = Dot(trapezoid[2] - trapezoid[1], along);
					const float leftAngle = std::atan2(leftSkew, height), rightAngle = std::atan2(rightSkew, height);
					const float rightTolerance = t.rightAngleToleranceDegrees * kPi / 180;
					if (std::abs(leftAngle + rightAngle) <= t.trapezoidBaseAngleToleranceDegrees * kPi / 180)
					{
						// 两底中点对齐：上底与下底各移一半。
						auto shaped = trapezoid;
						const auto move = along * (Dot(topMiddle - baseMiddle, along) * 0.5f);
						shaped[0] -= move; shaped[1] -= move; shaped[2] += move; shaped[3] += move;
						ladder.push_back({ ShapeVariant::IsoscelesTrapezoid, shaped });
					}
					if (std::min(std::abs(leftAngle), std::abs(rightAngle)) <= rightTolerance)
					{
						// 让更接近垂直的那条腰垂直于两底：它的两个端点沿底边方向各移一半。
						auto shaped = trapezoid;
						if (std::abs(leftAngle) <= std::abs(rightAngle))
						{ shaped[0] += along * (leftSkew * 0.5f); shaped[3] -= along * (leftSkew * 0.5f); }
						else
						{ shaped[1] += along * (rightSkew * 0.5f); shaped[2] -= along * (rightSkew * 0.5f); }
						ladder.push_back({ ShapeVariant::RightTrapezoid, shaped });
					}
					ladder.push_back({ ShapeVariant::Trapezoid, trapezoid });
				}
			}
			ladder.push_back({ ShapeVariant::None, q });
			return ladder;
		}

		// 出头的笔画会让凸包多出接近平角的顶点；逐个去掉最平的，剩下的才是笔迹真正的角。
		void PruneFlatVertices(std::vector<cv::Point2f>& polygon)
		{
			while (polygon.size() > 4)
			{
				const std::size_t count = polygon.size();
				std::size_t flattest = count;
				float largest = kStructureMaximumAngleDegrees * kPi / 180;
				for (std::size_t v = 0; v < count; ++v)
				{
					const auto previous = polygon[(v + count - 1) % count] - polygon[v];
					const auto next = polygon[(v + 1) % count] - polygon[v];
					const float lengths = Length(previous) * Length(next);
					const float interior = lengths < 1e-6f ? kPi : std::acos(std::clamp(Dot(previous, next) / lengths, -1.0f, 1.0f));
					if (interior > largest) { largest = interior; flattest = v; }
				}
				if (flattest == count) break;
				polygon.erase(polygon.begin() + static_cast<std::ptrdiff_t>(flattest));
			}
		}

		// 角点结构：用规整之前的自由多边形衡量“笔迹是否真的画了这么多个角”。
		void MeasureStructure(const Model& model, const PreparedInk& ink, const std::vector<std::uint8_t>& mask, ShapeHypothesis& h)
		{
			Model free;
			free.kind = ShapeModelKind::RegularPolygon;
			free.vertices = model.freeVertices;
			if (free.vertices.size() < 3 || !FinishModel(free, ink.thresholds.cornerZoneEdgeRatio)) return;
			const std::size_t count = free.vertices.size();
			float minimumAngle = 180, maximumAngle = 0, minimumEdge = free.perimeter;
			for (std::size_t v = 0; v < count; ++v)
			{
				const float interior = (kPi - free.exterior[v]) * 180 / kPi;
				minimumAngle = std::min(minimumAngle, interior); maximumAngle = std::max(maximumAngle, interior);
				minimumEdge = std::min(minimumEdge, free.arc[v + 1] - free.arc[v]);
			}
			h.structureMinimumAngleDegrees = minimumAngle; h.structureMaximumAngleDegrees = maximumAngle;
			h.structureMinimumEdgeRatio = minimumEdge * static_cast<float>(count) / free.perimeter;
			const float tolerance = ToleranceFor(model, ink) * kStrictToleranceRatio;
			double error = 0, total = 0;
			for (const auto& stroke : ink.strokes)
			{
				const auto& points = stroke.points;
				for (std::size_t i = 1; i < points.size(); ++i)
				{
					if (!mask[stroke.offset + i - 1] || !mask[stroke.offset + i]) continue;
					const float length = Length(points[i] - points[i - 1]);
					const float residual = Project(free, (points[i] + points[i - 1]) * 0.5f).distance / tolerance;
					error += std::min(residual * residual, 1.0f) * length; total += length;
				}
			}
			if (total > 0) h.structureResidual = static_cast<float>(error / total);
		}

		bool StructureValid(const ShapeHypothesis& h)
		{
			return h.model == ShapeModelKind::RegularPolygon &&
				h.structureMinimumAngleDegrees >= kStructureMinimumAngleDegrees &&
				h.structureMaximumAngleDegrees <= kStructureMaximumAngleDegrees &&
				h.structureMinimumEdgeRatio >= kStructureMinimumEdgeRatio &&
				h.structureResidual <= kStructureMaximumResidual;
		}

		void SetCorners(ShapeHypothesis& h, std::span<const cv::Point2f> points, const PreparedInk& ink)
		{
			for (std::size_t i = 0; i < h.fittedCorners.size(); ++i)
				h.fittedCorners[i] = ToPixel(points[std::min(i, points.size() - 1)], ink);
		}

		// 规整并生成输出几何；规整只在不明显偏离原迹时进行。
		void Normalize(const Model& model, Metrics& metrics, const PreparedInk& ink, const std::vector<std::uint8_t>& mask)
		{
			const Thresholds& t = ink.thresholds;
			auto& h = metrics.hypothesis;
			const float tolerance = metrics.tolerance;
			const float snapAngle = t.maximumSnapAngleDegrees * kPi / 180;
			const float snapLimit = std::max(2 * tolerance, t.maximumSnapDisplacementRatio * model.shortSide);
			const float scale = PixelsPerDip(ink.context);
			h.deformationLimitDip = t.maximumDeformationToleranceMultiple * tolerance;
			// x/y 标尺不同时，DIP 里等长、垂直的图形换算到画布像素后不再等长、垂直，无法按带约束的预设构造；
			// 这时仍按子类规整，但只把顶点交出去。
			const bool constrainable = std::abs(ink.context.dipPerPixelX - ink.context.dipPerPixelY) <=
				1e-4f * std::max(ink.context.dipPerPixelX, ink.context.dipPerPixelY);
			Model shaped;
			bool built = false;
			switch (model.kind)
			{
			case ShapeModelKind::Rectangle:
			{
				const auto center = (model.vertices[0] + model.vertices[2]) * 0.5f;
				float width = model.arc[1], height = model.arc[2] - model.arc[1];
				if (std::abs(width - height) <= t.squareAspectTolerance * std::max(width, height))
				{
					width = height = (width + height) * 0.5f;
					h.aspectSnapped = true; h.geometry.square = true;
				}
				shaped = RectangleAround(center, width, height, model.angle, t.cornerZoneEdgeRatio);
				built = shaped.arc.size() == 5;
				h.fittedAngleDegrees = model.angle * 180 / kPi;
				h.snapDisplacementDip = std::hypot(width, height) * std::sin(std::abs(model.angle) * 0.5f);
				float rotation = model.angle;
				if (std::abs(rotation) <= snapAngle && h.snapDisplacementDip <= snapLimit) { rotation = 0; h.rotationSnapped = true; }
				const auto pixelCenter = ToPixel(center, ink);
				h.geometry.center = pixelCenter; h.geometry.rotation = rotation;
				if (rotation == 0)
				{
					// 摆正后的矩形逐轴换算，x/y 标尺不同时仍与屏幕对齐。
					h.outputType = ShapeType::AxisAlignedRectangle;
					h.geometry.width = width / ink.context.dipPerPixelX; h.geometry.height = height / ink.context.dipPerPixelY;
					h.correction = { pixelCenter.x - h.geometry.width * 0.5f, pixelCenter.y - h.geometry.height * 0.5f,
						pixelCenter.x + h.geometry.width * 0.5f, pixelCenter.y + h.geometry.height * 0.5f };
				}
				else
				{
					h.outputType = ShapeType::RotatedRectangle;
					h.geometry.width = width * scale; h.geometry.height = height * scale;
				}
				break;
			}
			case ShapeModelKind::Ellipse:
			{
				auto e = model.ellipse;
				float width = e.size.width, height = e.size.height;
				float rotation = e.angle * kPi / 180;
				if (std::abs(width - height) <= t.circleAspectTolerance * std::max(width, height))
				{
					width = height = (width + height) * 0.5f; rotation = 0;
					h.aspectSnapped = true; h.geometry.circle = true;
					e.size = { width, height };
					built = EllipseModel(e, shaped);
				}
				else
				{
					built = true; shaped = model;
					// 主轴接近水平或竖直时摆正；相差 90° 等价于交换两轴。
					const float reduced = WrapAngle(rotation, kPi * 0.5f);
					const float displacement = std::max(width, height) * std::sin(std::abs(reduced) * 0.5f);
					h.fittedAngleDegrees = reduced * 180 / kPi; h.snapDisplacementDip = displacement;
					if (std::abs(reduced) <= snapAngle && displacement <= snapLimit)
					{
						const int quarter = static_cast<int>(std::lround((rotation - reduced) / (kPi * 0.5f)));
						if (quarter % 2 != 0) std::swap(width, height);
						rotation = 0; h.rotationSnapped = true;
					}
					else rotation = WrapAngle(rotation, kPi);
				}
				h.outputType = ShapeType::Ellipse;
				h.geometry.center = ToPixel(e.center, ink); h.geometry.rotation = rotation;
				if (rotation == 0)
				{
					h.geometry.width = width / ink.context.dipPerPixelX; h.geometry.height = height / ink.context.dipPerPixelY;
					if (h.geometry.circle) h.geometry.width = h.geometry.height = width * scale;
				}
				else { h.geometry.width = width * scale; h.geometry.height = height * scale; }
				h.geometry.radius = h.geometry.width * 0.5f;
				break;
			}
			case ShapeModelKind::Triangle:
			{
				const std::array<cv::Point2f, 3> fitted = { model.vertices[0], model.vertices[1], model.vertices[2] };
				// 从约束最多的一档开始试，规整后的改动超过变形限度就退到下一档。
				for (const auto& candidate : TriangleLadder(fitted, t))
				{
					auto vertices = candidate.vertices;
					h.rotationSnapped = false; h.fittedAngleDegrees = 0; h.snapDisplacementDip = 0;
					if (candidate.variant != ShapeVariant::None) LevelRigid(vertices, snapAngle, snapLimit, h);
					else
					{
						// 一般三角形只把最接近水平的一条边摆平，其余顶点不动。
						std::size_t level = 3;
						float smallest = snapAngle;
						for (std::size_t e = 0; e < 3; ++e)
						{
							const auto delta = vertices[(e + 1) % 3] - vertices[e];
							const float tilt = std::abs(std::atan2(delta.y, std::abs(delta.x)));
							if (tilt <= smallest && std::abs(delta.y) * 0.5f <= snapLimit) { smallest = tilt; level = e; }
						}
						if (level < 3)
						{
							auto& a = vertices[level]; auto& b = vertices[(level + 1) % 3];
							h.snapDisplacementDip = std::abs(a.y - b.y) * 0.5f;
							h.fittedAngleDegrees = smallest * 180 / kPi;
							a.y = b.y = (a.y + b.y) * 0.5f; h.rotationSnapped = true;
						}
					}
					// 带约束的档按摆平之前的轮廓检查变形，与矩形、正多边形一致：摆平带来的位移已由摆正限度单独限制。
					const auto& outline = candidate.variant != ShapeVariant::None ? candidate.vertices : vertices;
					shaped = {};
					shaped.kind = ShapeModelKind::Triangle;
					shaped.vertices.assign(outline.begin(), outline.end());
					built = FinishModel(shaped, t.cornerZoneEdgeRatio);
					h.geometry.variant = constrainable ? candidate.variant : ShapeVariant::None;
					cv::Point2f center{};
					for (std::size_t i = 0; i < 3; ++i) { h.geometry.triangle[i] = ToPixel(vertices[i], ink); center += vertices[i]; }
					h.geometry.center = ToPixel(center * (1.0f / 3), ink);
					if (candidate.variant == ShapeVariant::None) break;
					if (built && DeformationP90(shaped, ink, mask) <= h.deformationLimitDip) break;
				}
				h.outputType = ShapeType::Triangle;
				break;
			}
			case ShapeModelKind::Quadrilateral:
			{
				if (metrics.correctionBlock != Reason::None)
				{
					h.outputType = ShapeType::Unknown; h.rejectionReason = metrics.correctionBlock;
					return;
				}
				const std::array<cv::Point2f, 4> fitted = { model.vertices[0], model.vertices[1], model.vertices[2], model.vertices[3] };
				for (const auto& candidate : QuadrilateralLadder(fitted, t))
				{
					auto vertices = candidate.vertices;
					h.rotationSnapped = false; h.fittedAngleDegrees = 0; h.snapDisplacementDip = 0;
					LevelRigid(vertices, snapAngle, snapLimit, h);
					shaped = {};
					shaped.kind = ShapeModelKind::Quadrilateral;
					shaped.vertices.assign(candidate.vertices.begin(), candidate.vertices.end());
					built = FinishModel(shaped, t.cornerZoneEdgeRatio) && cv::isContourConvex(shaped.vertices);
					h.geometry.variant = constrainable ? candidate.variant : ShapeVariant::None;
					cv::Point2f center{};
					for (std::size_t i = 0; i < 4; ++i) { h.geometry.quad[i] = ToPixel(vertices[i], ink); center += vertices[i]; }
					h.geometry.center = ToPixel(center * 0.25f, ink);
					if (candidate.variant == ShapeVariant::None) break;
					if (built && DeformationP90(shaped, ink, mask) <= h.deformationLimitDip) break;
				}
				h.outputType = ShapeType::Quadrilateral;
				break;
			}
			case ShapeModelKind::RegularPolygon:
			{
				const std::size_t sides = model.vertices.size();
				const float sector = 2 * kPi / static_cast<float>(sides);
				// 标准朝向为底边水平：某条边的外法线正对下方。
				const float offset = WrapAngle(model.phase + model.winding * sector * 0.5f - kPi * 0.5f, sector);
				const float displacement = model.radius * 2 * std::sin(std::abs(offset) * 0.5f);
				h.fittedAngleDegrees = offset * 180 / kPi; h.snapDisplacementDip = displacement;
				float phase = model.phase;
				if (std::abs(offset) <= snapAngle && displacement <= snapLimit) { phase -= offset; h.rotationSnapped = true; }
				shaped = model; built = true;
				h.outputType = ShapeType::RegularPolygon;
				h.geometry.center = ToPixel(model.center, ink);
				h.geometry.sides = static_cast<std::uint32_t>(sides);
				h.geometry.radius = model.radius * scale;
				h.geometry.rotation = WrapAngle(phase, 2 * kPi);
				h.geometry.width = h.geometry.height = h.geometry.radius * 2;
				break;
			}
			default:
				return;
			}
			// 只因尺寸被否决的模型：把规整后的变形检查也跑完，“去掉尺寸限制后本来可以通过”才算数。
			if (OnlyTooSmall(h) && metrics.correctionBlock == Reason::None)
				metrics.sizeOnlyRejection = built && DeformationP90(shaped, ink, mask) <= h.deformationLimitDip;
			if (!h.eligible) { h.outputType = ShapeType::Unknown; return; }
			if (!built)
			{
				h.outputType = ShapeType::Unknown; h.rejectionReason = Reason::DeformationTooLarge;
				return;
			}
			// 变形检查针对吸附后的轮廓；摆正带来的位移已由 snapLimit 单独限制。
			h.deformationDip = DeformationP90(shaped, ink, mask);
			if (h.deformationDip > h.deformationLimitDip)
			{
				h.outputType = ShapeType::Unknown; h.rejectionReason = Reason::DeformationTooLarge;
				if (h.failureCount < h.failures.size()) h.failures[h.failureCount++] = Reason::DeformationTooLarge;
				return;
			}
			h.canCorrect = true;
		}

		// 同一模型且特征点互相落在容差内，视为对同一图形的重复解释。
		bool EquivalentHypothesis(const ShapeHypothesis& a, const ShapeHypothesis& b, const ShapeRecognitionContext& context)
		{
			if (a.model != b.model || a.sides != b.sides) return false;
			const float tolerance = std::min(a.toleranceDip, b.toleranceDip);
			for (const auto& p : a.fittedCorners)
			{
				float nearest = (std::numeric_limits<float>::max)();
				for (const auto& q : b.fittedCorners)
					nearest = std::min(nearest, std::hypot((p.x - q.x) * context.dipPerPixelX, (p.y - q.y) * context.dipPerPixelY));
				if (nearest > tolerance) return false;
			}
			return true;
		}

		void ReportRectangle(const Model& model, const Metrics& metrics, const PreparedInk& ink, ShapeRecognitionDiagnostics& d)
		{
			const float pixels = PixelsPerDip(ink.context);
			const Thresholds& t = ink.thresholds;
			const auto& h = metrics.hypothesis;
			d.shortSide = model.shortSide * pixels; d.longSide = model.longSide * pixels;
			d.minimumShortSide = std::max(t.minimumShortSideDip, t.minimumShortSideWidthMultiple * ink.medianWidth) * pixels;
			d.aspectRatio = model.longSide / model.shortSide;
			d.rectanglePerimeter = model.perimeter * pixels; d.pathPerimeterRatio = h.pathPerimeterRatio;
			d.rectangularity = d.hullArea / (model.shortSide * model.longSide * pixels * pixels);
			d.edgeBandDip = metrics.tolerance; d.edgeBand = metrics.tolerance * pixels;
			d.totalCoverage = h.coverage; d.offEdgeRatio = 1 - h.inlierRatio;
			d.minimumStrokeOnEdgeRatio = metrics.minimumStrokeInlier;
			d.confidence = h.quality;
			d.fittedAngleDegrees = h.fittedAngleDegrees; d.snapDisplacementDip = h.snapDisplacementDip;
			d.failedConditionCount = 0;
			for (std::size_t i = 0; i < h.failureCount && d.failedConditionCount < d.failedConditions.size(); ++i)
				d.failedConditions[d.failedConditionCount++] = h.failures[i];
			for (std::size_t e = 0; e < 4; ++e)
			{
				d.edgeCoverage[e] = metrics.edgeCoverage[e];
				d.edgeCoveredLength[e] = metrics.coveredLength[e] * pixels; d.edgeLargestGap[e] = metrics.edgeGap[e] * pixels;
				d.edgeDistanceP50[e] = Percentile(metrics.distances[e], 0.50f) * pixels;
				d.edgeDistanceP90[e] = Percentile(metrics.distances[e], 0.90f) * pixels;
				d.edgeDistanceP95[e] = Percentile(metrics.distances[e], 0.95f) * pixels;
				for (std::size_t s = 0; s < ink.strokes.size(); ++s)
				{
					d.strokes[s].onEdgeRatio = metrics.strokeInlier[s];
					d.strokes[s].edgeContributionLength[e] = metrics.contribution[s][e] * pixels;
				}
			}
		}

		// 大屏触摸的场景权重，与笔速橡皮同源：长边 320 mm 起、1200 mm 满，平滑过渡；被设成大屏模式的小面板不低于 0.25。
		float LargeTouchSceneWeight(float longEdgeMillimeters)
		{
			float value = std::isfinite(longEdgeMillimeters) ? (longEdgeMillimeters - 320.0f) / (1200.0f - 320.0f) : 0.0f;
			value = Clamp01(value);
			return std::max(0.25f, value * value * (3.0f - 2.0f * value));
		}
	}

	// 抬笔档的门槛；停留放宽在 ResolveShapeRecognitionThresholds 里统一叠加。
	ShapeRecognitionThresholds ResolveLiftShapeRecognitionThresholds(const ShapeRecognitionContext& context) noexcept
	{
		ShapeRecognitionThresholds t;
		t.inputClass = context.inputClass;
		// 鼠标、触摸板、外接数位板：两种设备模式都按 DIP 的默认档（56 DIP、6 DIP）。
		if (context.inputClass == ShapeInputClass::Indirect) return t;
		const bool touch = context.inputClass == ShapeInputClass::DirectTouch;
		if (touch)
		{
			t.edgeBandShortSideRatio = 0.07f;
			t.minimumConfidence = 0.68f;
		}
		t.maximumEdgeBandShortSideRatio = 0.12f;
		if (context.deviceMode != ShapeDeviceMode::LargeTouch)
		{
			// 桌面绘制：屏幕笔与手指都按 DIP，不使用物理尺寸。
			t.minimumShortSideDip = touch ? 80.0f : 72.0f;
			t.minimumEdgeBandDip = touch ? 12.0f : 10.0f;
			return t;
		}
		// 大屏触摸：屏幕笔与手指同一档。EDID 可信时按物理尺寸随屏幕长边增长（52–150 mm）；
		// 不可信时按屏幕短边的比例，屏幕尺寸也未知时取 1080 DIP 屏幕的对应值。
		float minimumShortSide = 151.0f, bandFloor = 6.0f;
		if (PhysicalScaleValid(context))
		{
			const float millimetersPerDip = std::sqrt(context.millimetersPerDipX * context.millimetersPerDipY);
			const float weight = LargeTouchSceneWeight(context.surfaceLongEdgeMillimeters);
			minimumShortSide = (20.0f + 130.0f * weight) / millimetersPerDip;
			bandFloor = (3.0f + 3.0f * weight) / millimetersPerDip;
			t.physicalScaleApplied = true;
		}
		else if (std::isfinite(context.screenShortSideDip) && context.screenShortSideDip > 0.0f)
		{
			minimumShortSide = 0.14f * context.screenShortSideDip;
			bandFloor = 0.0055f * context.screenShortSideDip;
		}
		// 大屏档只保留 32 DIP 的下限，不套用 480 DIP 的上限：高密度大屏要能达到 150 mm。
		t.minimumShortSideDip = std::max(32.0f, minimumShortSide);
		t.minimumEdgeBandDip = std::clamp(bandFloor, 4.0f, 48.0f);
		return t;
	}

	ShapeRecognitionThresholds ResolveShapeRecognitionThresholds(const ShapeRecognitionContext& context) noexcept
	{
		ShapeRecognitionThresholds t = ResolveLiftShapeRecognitionThresholds(context);
		if (context.dwell)
		{
			// 停留纠正放宽（初值，靠实机标定）：轮廓带容差 ×1.3、最低置信度 −0.08、最小短边各档减半；长宽比、闭合门槛不变。
			constexpr float kDwellBandScale = 1.3f, kDwellConfidenceDrop = 0.08f, kDwellShortSideScale = 0.5f;
			t.minimumEdgeBandDip *= kDwellBandScale;
			t.maximumEdgeBandDip *= kDwellBandScale;
			t.edgeBandShortSideRatio *= kDwellBandScale;
			t.maximumEdgeBandShortSideRatio *= kDwellBandScale;
			t.minimumConfidence -= kDwellConfidenceDrop;
			// 只缩绝对短边；“短边不低于 8 倍笔宽”保留，粗笔仍挡住过小的图形。
			t.minimumShortSideDip *= kDwellShortSideScale;
		}
		return t;
	}

	const char* ShapeRecognitionRejectReasonName(
		ShapeRecognitionRejectReason reason) noexcept
	{
		switch (reason)
		{
		case ShapeRecognitionRejectReason::None: return "none";
		case ShapeRecognitionRejectReason::InvalidStrokeCount: return "invalid_stroke_count";
		case ShapeRecognitionRejectReason::InvalidDpiScale: return "invalid_dpi_scale";
		case ShapeRecognitionRejectReason::SourcePointLimit: return "source_point_limit";
		case ShapeRecognitionRejectReason::StrokeResamplingFailed: return "stroke_resampling_failed";
		case ShapeRecognitionRejectReason::InvalidSampleSet: return "invalid_sample_set";
		case ShapeRecognitionRejectReason::InvalidMedianWidth: return "invalid_median_width";
		case ShapeRecognitionRejectReason::HullTooSmall: return "hull_too_small";
		case ShapeRecognitionRejectReason::InvalidHullGeometry: return "invalid_hull_geometry";
		case ShapeRecognitionRejectReason::HullIsNotQuadrilateral: return "hull_not_quadrilateral";
		case ShapeRecognitionRejectReason::InvalidBounds: return "invalid_bounds";
		case ShapeRecognitionRejectReason::ShapeTooSmall: return "shape_too_small";
		case ShapeRecognitionRejectReason::AspectRatioTooLarge: return "aspect_ratio_too_large";
		case ShapeRecognitionRejectReason::RectangularityTooLow: return "rectangularity_too_low";
		case ShapeRecognitionRejectReason::PathLengthRatioOutOfRange: return "path_ratio_out_of_range";
		case ShapeRecognitionRejectReason::StrokeEdgeRatioTooLow: return "stroke_edge_ratio_too_low";
		case ShapeRecognitionRejectReason::OffEdgeRatioTooHigh: return "off_edge_ratio_too_high";
		case ShapeRecognitionRejectReason::EdgeCoverageTooLow: return "edge_coverage_too_low";
		case ShapeRecognitionRejectReason::InvalidLineFit: return "invalid_line_fit";
		case ShapeRecognitionRejectReason::AxisDeviationTooLarge: return "axis_deviation_too_large";
		case ShapeRecognitionRejectReason::TotalCoverageTooLow: return "total_coverage_too_low";
		case ShapeRecognitionRejectReason::ConfidenceTooLow: return "confidence_too_low";
		case ShapeRecognitionRejectReason::OpenCvException: return "opencv_exception";
		case ShapeRecognitionRejectReason::NoViableModel: return "no_viable_model";
		case ShapeRecognitionRejectReason::AmbiguousModels: return "ambiguous_models";
		case ShapeRecognitionRejectReason::UnsupportedShape: return "unsupported_shape";
		case ShapeRecognitionRejectReason::CornerSupportTooLow: return "corner_support_too_low";
		case ShapeRecognitionRejectReason::EdgeGapTooLarge: return "edge_gap_too_large";
		case ShapeRecognitionRejectReason::SnapAngleTooLarge: return "snap_angle_too_large";
		case ShapeRecognitionRejectReason::SnapDisplacementTooLarge: return "snap_displacement_too_large";
		case ShapeRecognitionRejectReason::EquivalentModel: return "equivalent_model";
		case ShapeRecognitionRejectReason::TailTooLong: return "tail_too_long";
		case ShapeRecognitionRejectReason::GapTooLarge: return "gap_too_large";
		case ShapeRecognitionRejectReason::TotalGapTooLarge: return "total_gap_too_large";
		case ShapeRecognitionRejectReason::LoopedStroke: return "looped_stroke";
		case ShapeRecognitionRejectReason::DeformationTooLarge: return "deformation_too_large";
		case ShapeRecognitionRejectReason::IrregularPolygon: return "irregular_polygon";
		case ShapeRecognitionRejectReason::StructureMismatch: return "structure_mismatch";
		case ShapeRecognitionRejectReason::DetourTooLong: return "detour_too_long";
		case ShapeRecognitionRejectReason::Cancelled: return "cancelled";
		default: return "unexpected_exception";
		}
	}


	const char* ShapeScaleFallbackReasonName(ShapeScaleFallbackReason reason) noexcept
	{
		switch (reason)
		{
		case ShapeScaleFallbackReason::None: return "none";
		case ShapeScaleFallbackReason::PhysicalUnavailable: return "physical_unavailable";
		case ShapeScaleFallbackReason::IndirectInput: return "indirect_input";
		case ShapeScaleFallbackReason::UnrecognizedSource: return "unrecognized_source";
		case ShapeScaleFallbackReason::MappingMismatch: return "mapping_mismatch";
		case ShapeScaleFallbackReason::MissingProvenance: return "missing_provenance";
		case ShapeScaleFallbackReason::DisplayChanged: return "display_changed";
		case ShapeScaleFallbackReason::SourceChanged: return "source_changed";
		case ShapeScaleFallbackReason::InvalidPhysicalScale: return "invalid_physical_scale";
		default: return "unknown";
		}
	}

	const char* ShapeModelKindName(ShapeModelKind model) noexcept
	{
		switch (model)
		{
		case ShapeModelKind::Rectangle: return "rectangle";
		case ShapeModelKind::Line: return "line";
		case ShapeModelKind::Ellipse: return "ellipse";
		case ShapeModelKind::Triangle: return "triangle";
		case ShapeModelKind::Quadrilateral: return "quadrilateral";
		case ShapeModelKind::RegularPolygon: return "regular_polygon";
		default: return "unknown";
		}
	}

	const char* ShapeTypeName(ShapeType type) noexcept
	{
		switch (type)
		{
		case ShapeType::AxisAlignedRectangle: return "rectangle";
		case ShapeType::RotatedRectangle: return "rotated_rectangle";
		case ShapeType::Ellipse: return "ellipse";
		case ShapeType::Triangle: return "triangle";
		case ShapeType::RegularPolygon: return "regular_polygon";
		case ShapeType::Quadrilateral: return "quadrilateral";
		case ShapeType::Line: return "line";
		default: return "unknown";
		}
	}

	const char* ShapeVariantName(ShapeVariant variant) noexcept
	{
		switch (variant)
		{
		case ShapeVariant::EquilateralTriangle: return "equilateral_triangle";
		case ShapeVariant::IsoscelesTriangle: return "isosceles_triangle";
		case ShapeVariant::RightTriangle: return "right_triangle";
		case ShapeVariant::IsoscelesRightTriangle: return "isosceles_right_triangle";
		case ShapeVariant::Rhombus: return "rhombus";
		case ShapeVariant::Parallelogram: return "parallelogram";
		case ShapeVariant::IsoscelesTrapezoid: return "isosceles_trapezoid";
		case ShapeVariant::RightTrapezoid: return "right_trapezoid";
		case ShapeVariant::Trapezoid: return "trapezoid";
		default: return "none";
		}
	}

	const char* ShapeInputClassName(ShapeInputClass inputClass) noexcept
	{
		switch (inputClass)
		{
		case ShapeInputClass::Indirect: return "indirect";
		case ShapeInputClass::ScreenPen: return "screen_pen";
		case ShapeInputClass::DirectTouch: return "direct_touch";
		default: return "unknown";
		}
	}

	ShapeSelection SelectShapeHypothesis(std::span<const ShapeHypothesis> hypotheses,
		const ShapeRecognitionContext& context) noexcept
	{
		ShapeSelection selection;
		// 每个后缀笔数一组、每组每个模型一个假设；仲裁无需分配或依赖模型注册顺序。
		if (hypotheses.size() > kMaximumShapeHypothesisCount) return selection;
		const ShapeRecognitionThresholds thresholds = ResolveShapeRecognitionThresholds(context);
		std::array<bool, kMaximumShapeHypothesisCount> hidden = {};
		bool hasClosed = false;
		for (const auto& h : hypotheses) hasClosed |= h.eligible && h.closed;
		for (std::size_t i = 0; i < hypotheses.size(); ++i)
		{
			const auto& a = hypotheses[i];
			if (!a.eligible || !std::isfinite(a.quality) || (hasClosed && !a.closed)) { hidden[i] = true; continue; }
			for (std::size_t j = 0; j < i; ++j)
			{
				if (hidden[j] || !EquivalentHypothesis(a, hypotheses[j], context)) continue;
				const auto& b = hypotheses[j];
				const bool preferA = std::abs(a.quality - b.quality) <= 0.02f
					? a.strokeCount > b.strokeCount : a.quality > b.quality;
				if (preferA) hidden[j] = true;
				else hidden[i] = true;
			}
		}
		std::size_t best = hypotheses.size(), second = hypotheses.size();
		for (std::size_t i = 0; i < hypotheses.size(); ++i)
		{
			if (hidden[i]) continue;
			if (best == hypotheses.size() || hypotheses[i].quality > hypotheses[best].quality)
			{ second = best; best = i; }
			else if (second == hypotheses.size() || hypotheses[i].quality > hypotheses[second].quality) second = i;
		}
		if (best == hypotheses.size()) return selection;
		selection.index = best;
		selection.margin = second == hypotheses.size() ? 1.0f : hypotheses[best].quality - hypotheses[second].quality;
		const auto& winner = hypotheses[best];
		if (winner.quality < thresholds.minimumConfidence) selection.rejectionReason = Reason::ConfidenceTooLow;
		else if (selection.margin + 1e-6f < thresholds.minimumModelMargin) selection.rejectionReason = Reason::AmbiguousModels;
		else if (winner.model == ShapeModelKind::Line)
			selection.rejectionReason = Reason::UnsupportedShape;
		else if (!winner.canCorrect || winner.outputType == ShapeType::Unknown)
			selection.rejectionReason = winner.rejectionReason != Reason::None ? winner.rejectionReason : Reason::UnsupportedShape;
		else selection.rejectionReason = Reason::None;
		return selection;
	}

	ShapeEvaluation EvaluateInkShapes(std::span<const InkStrokeView> strokes,
		const ShapeRecognitionContext& context, ShapeRecognitionDiagnostics* diagnostics,
		const ShapeRecognitionCancellation* cancellation) noexcept
	{
		ShapeEvaluation result;
		// 取消在准备与过滤之后、每个拟合初值与每轮拟合迭代之前、去尾重拟合与计分之前检查（也是暂停点）。
		const auto checkCancelled = [cancellation] { ThrowIfCancelled(cancellation); };
		if (diagnostics)
		{
			*diagnostics = {}; diagnostics->thresholds = ResolveShapeRecognitionThresholds(context);
			diagnostics->inputStrokeCount = strokes.size(); diagnostics->context = context;
			diagnostics->dpiScale = 1 / std::sqrt(context.dipPerPixelX * context.dipPerPixelY);
		}
		auto reject = [&](Reason reason)
		{
			result.selection.rejectionReason = reason;
			if (diagnostics)
			{
				diagnostics->rejectionReason = reason;
				bool recorded = false;
				for (std::size_t i = 0; i < diagnostics->failedConditionCount; ++i) recorded |= diagnostics->failedConditions[i] == reason;
				if (!recorded && diagnostics->failedConditionCount < diagnostics->failedConditions.size())
					diagnostics->failedConditions[diagnostics->failedConditionCount++] = reason;
			}
			return result;
		};
		try
		{
			PreparedInk ink;
			if (const auto reason = Prepare(strokes, context, ink, diagnostics); reason != Reason::None) return reject(reason);
			checkCancelled();
			const Thresholds& t = ink.thresholds;
			std::vector<cv::Point2f> hull;
			cv::convexHull(ink.points, hull, true, true);
			if (hull.size() < 2) return reject(Reason::InvalidHullGeometry);
			const float perimeter = static_cast<float>(cv::arcLength(hull, true));
			const std::vector<cv::Point2f> core = CorePoints(ink);
			std::vector<cv::Point2f> coreHull;
			if (core.size() >= 3) cv::convexHull(core, coreHull, true, true);
			if (diagnostics)
			{
				diagnostics->hullPointCount = hull.size();
				const float pixels = PixelsPerDip(context);
				diagnostics->hullArea = static_cast<float>(std::abs(cv::contourArea(hull))) * pixels * pixels;
				diagnostics->hullPerimeter = perimeter * pixels;
				float l = ink.points[0].x, r = l, top = ink.points[0].y, b = top;
				for (const auto p : ink.points) { l = std::min(l, p.x); r = std::max(r, p.x); top = std::min(top, p.y); b = std::max(b, p.y); }
				const auto a = ToPixel({ l,top }, ink), c = ToPixel({ r,b }, ink);
				diagnostics->bounds = { a.x,a.y,c.x,c.y };
			}
			// 闭合图形的前置过滤，都在任何拟合之前；只看重采样后的全部点（去尾之前），带尾巴的笔迹凸包偏大，只会放行。
			{
				const cv::RotatedRect box = cv::minAreaRect(hull);
				const float hullShortSide = std::min(box.size.width, box.size.height);
				if (diagnostics) diagnostics->hullShortSideDip = hullShortSide;
				// 一：凸包的最小外接矩形短边低于书写大小保护，任何闭合模型都不可能通过。
				const float minimumSize = std::max(t.minimumShortSideDip, t.minimumShortSideWidthMultiple * ink.medianWidth);
				if (hullShortSide + 0.001f < minimumSize)
				{
					if (diagnostics)
					{
						// 没有拟合：短边与门槛按凸包报告。
						const float pixels = PixelsPerDip(context);
						diagnostics->shortSide = hullShortSide * pixels;
						diagnostics->minimumShortSide = minimumSize * pixels;
					}
					return reject(Reason::ShapeTooSmall);
				}
				// 二：贴边比例。单个凸图形的笔迹都贴着自己的凸包；一行手写有大量笔迹在凸包内部远离边界。
				// 容差按凸包短边套用与模型相同的公式，限度另以凸包短边的一定比例为下限。
				const float upper = t.maximumEdgeBandShortSideRatio > 0
					? std::max(t.minimumEdgeBandDip, hullShortSide * t.maximumEdgeBandShortSideRatio) : t.maximumEdgeBandDip;
				const float tolerance = std::clamp(std::max({ t.minimumEdgeBandDip, hullShortSide * t.edgeBandShortSideRatio,
					ink.medianWidth * t.edgeBandWidthMultiple }), t.minimumEdgeBandDip, std::max(t.minimumEdgeBandDip, upper));
				const float limit = std::max(2 * tolerance, kOffHullShortSideRatio * hullShortSide);
				double off = 0, total = 0;
				std::size_t polled = 0;
				for (const auto& stroke : ink.strokes)
					for (std::size_t i = 1; i < stroke.points.size(); ++i)
					{
						// 每段一次点到凸包的距离测试，最多几千段：每 256 段检查一次。
						if ((++polled & 255u) == 0) checkCancelled();
						const float length = Length(stroke.points[i] - stroke.points[i - 1]);
						total += length;
						const cv::Point2f middle = (stroke.points[i] + stroke.points[i - 1]) * 0.5f;
						if (std::abs(cv::pointPolygonTest(hull, middle, true)) > limit) off += length;
					}
				const float offRatio = total > 0 ? static_cast<float>(off / total) : 0.0f;
				if (diagnostics) diagnostics->hullOffEdgeRatio = offRatio;
				if (offRatio > kMaximumOffHullRatio) return reject(Reason::OffEdgeRatioTooHigh);
			}
			checkCancelled();
			std::array<Model, kShapeModelKindCount> bestModels;
			std::array<Metrics, kShapeModelKindCount> bestMetrics;
			std::array<std::vector<std::uint8_t>, kShapeModelKindCount> bestMasks;
			std::array<bool, kShapeModelKindCount> present = {};
			const ActivePoints everything = MakeActive(ink, nullptr);
			// 先用全部点拟合，再按该模型去掉尾巴重拟合一次，最后以去尾后的点计分。
			auto evaluate = [&](auto&& fit, bool trimTails)
			{
				checkCancelled();
				Model model;
				if (!fit(everything, model)) return;
				std::vector<std::uint8_t> mask(ink.points.size(), 1);
				TailStats tails;
				for (int pass = 0; trimTails && pass < 2; ++pass)
				{
					tails = FindTails(model, ink, ToleranceFor(model, ink), mask);
					if (!tails.trimmed || pass == 1) break;
					checkCancelled();
					const ActivePoints trimmed = MakeActive(ink, &mask);
					Model refit;
					if (trimmed.points.size() < 5 || !fit(trimmed, refit)) break;
					model = std::move(refit);
				}
				const auto index = static_cast<std::size_t>(model.kind);
				checkCancelled();
				Metrics metrics = Measure(model, ink, mask, tails, diagnostics && model.kind == ShapeModelKind::Rectangle);
				if (model.kind == ShapeModelKind::RegularPolygon) MeasureStructure(model, ink, mask, metrics.hypothesis);
				// 正多边形的多个初值（五边、六边）里，角点结构成立的优先。
				const bool valid = StructureValid(metrics.hypothesis);
				const bool better = !present[index] || (valid != StructureValid(bestMetrics[index].hypothesis) ? valid :
					metrics.hypothesis.eligible != bestMetrics[index].hypothesis.eligible
					? metrics.hypothesis.eligible : metrics.hypothesis.quality > bestMetrics[index].hypothesis.quality);
				if (better)
				{
					bestModels[index] = std::move(model); bestMetrics[index] = std::move(metrics);
					bestMasks[index] = std::move(mask); present[index] = true;
				}
			};
			std::vector<std::vector<cv::Point2f>> rectangleSeeds, polygonSeeds;
			const auto newSeed = [](const auto& seed, auto& seen)
			{
				for (const auto& previous : seen)
				{
					if (previous.size() != seed.size()) continue;
					bool equivalent = true;
					for (const auto p : seed)
					{
						float nearest = (std::numeric_limits<float>::max)();
						for (const auto q : previous) nearest = std::min(nearest, Length(p - q));
						equivalent &= nearest <= 0.25f;
					}
					if (equivalent) return false;
				}
				seen.push_back(seed);
				return true;
			};
			const auto fitRectangleFrom = [&](const std::vector<cv::Point2f>& seed)
			{
				// 等价初值只拟合一次，避免多尺度简化重复消耗抬笔预算。
				if (!newSeed(seed, rectangleSeeds)) return;
				evaluate([&](const ActivePoints& active, Model& model) { return FitRectangle(seed, active, t, model, cancellation); }, true);
			};
			const auto seedFromHull = [&](const std::vector<cv::Point2f>& source, bool report)
			{
				if (source.size() < 3) return;
				const auto box = cv::minAreaRect(source);
				std::array<cv::Point2f, 4> corners;
				box.points(corners.data());
				fitRectangleFrom(std::vector<cv::Point2f>(corners.begin(), corners.end()));
				const float sourcePerimeter = static_cast<float>(cv::arcLength(source, true));
				for (std::size_t e = 0; e < t.approximationEpsilonRatios.size(); ++e)
				{
					std::vector<cv::Point2f> polygon;
					cv::approxPolyDP(source, polygon, sourcePerimeter * t.approximationEpsilonRatios[e], true);
					if (report && diagnostics) diagnostics->approximationCornerCounts[e] = polygon.size();
					if (polygon.size() > 4 && polygon.size() <= kMaximumPolygonEdges)
					{
						// 去掉假角后不足五个角的，按原先的四边形近似处理即可，这里不重复。
						PruneFlatVertices(polygon);
						if (polygon.size() < 5) continue;
					}
					if (polygon.size() < 3 || polygon.size() > kMaximumRegularSides || !cv::isContourConvex(polygon)) continue;
					if (polygon.size() == 4)
					{
						fitRectangleFrom(polygon);
						if (report && diagnostics && !std::isfinite(diagnostics->selectedApproximationEpsilonRatio))
						{
							diagnostics->selectedApproximationEpsilonRatio = t.approximationEpsilonRatios[e];
							diagnostics->approximatedCornerCount = 4; diagnostics->selectedQuadCornerCount = 4;
							for (std::size_t i = 0; i < 4; ++i) diagnostics->selectedQuad[i] = ToPixel(polygon[i], ink);
						}
					}
					if (!newSeed(polygon, polygonSeeds)) continue;
					if (polygon.size() <= 4)
						evaluate([&](const ActivePoints& active, Model& model) { return FitPolygon(polygon, active, t, model, cancellation); }, true);
					else
						evaluate([&](const ActivePoints& active, Model& model) { return FitRegularPolygon(polygon, active, t, model, cancellation); }, true);
				}
			};
			// 整体凸包在多笔拼接时保留完整的角；去端凸包在有尾巴时不被撑大。两者都作为初值来源。
			seedFromHull(hull, true);
			// 整体凸包已经给出高质量且没有尾巴的闭合解释时，去端凸包不会带来更好的初值，省掉这一半拟合。
			bool needCoreSeeds = true;
			for (std::size_t i = 0; i < present.size(); ++i)
			{
				const auto& h = bestMetrics[i].hypothesis;
				if (present[i] && h.closed && h.eligible && h.baseQuality >= 0.85f && h.trimmedPointCount == 0) needCoreSeeds = false;
			}
			if (needCoreSeeds) seedFromHull(coreHull, false);

			evaluate([&](const ActivePoints& active, Model& model)
			{
				model = {};
				model.kind = ShapeModelKind::Line; model.closed = false;
				cv::Vec4f direction;
				cv::fitLine(active.points, direction, cv::DIST_HUBER, 0, 0.01, 0.001);
				const cv::Point2f u{ direction[0],direction[1] }, center{ direction[2],direction[3] };
				float first = Dot(active.points[0] - center, u), last = first;
				for (const auto p : active.points) { first = std::min(first, Dot(p - center, u)); last = std::max(last, Dot(p - center, u)); }
				model.vertices = { center + u * first, center + u * last };
				return FinishModel(model, 0);
			}, false);
			if (ink.points.size() >= 5 && hull.size() >= 5)
			{
				bool first = true;
				evaluate([&](const ActivePoints& active, Model& model)
				{
					// 首次拟合用去端点集，尾巴不参与最小二乘。
					const auto& source = first && core.size() >= 5 ? core : active.points;
					first = false;
					if (source.size() < 5) return false;
					return EllipseModel(cv::fitEllipseDirect(source), model);
				}, true);
			}

			const auto rectangleIndex = static_cast<std::size_t>(ShapeModelKind::Rectangle);
			const auto quadIndex = static_cast<std::size_t>(ShapeModelKind::Quadrilateral);
			const auto ellipseIndex = static_cast<std::size_t>(ShapeModelKind::Ellipse);
			if (present[quadIndex] && (bestMetrics[quadIndex].hypothesis.eligible || OnlyTooSmall(bestMetrics[quadIndex].hypothesis)))
			{
				// 有过短的边或接近平角、过尖的角的四边形，多半是三角形切了一个角或矩形某条边鼓了一下。
				// 只因尺寸被否决的四边形同样检查：它要据此判断“去掉尺寸限制后本来可以通过”。
				const auto& quad = bestModels[quadIndex];
				float minimumEdge = quad.perimeter, minimumAngle = kPi, maximumAngle = 0;
				for (std::size_t i = 0; i < 4; ++i)
				{
					minimumEdge = std::min(minimumEdge, quad.arc[i + 1] - quad.arc[i]);
					const float interior = kPi - quad.exterior[i];
					minimumAngle = std::min(minimumAngle, interior); maximumAngle = std::max(maximumAngle, interior);
				}
				if (minimumEdge * 4 < kQuadrilateralMinimumEdgeRatio * quad.perimeter ||
					minimumAngle < kQuadrilateralMinimumAngleDegrees * kPi / 180 || maximumAngle > kStructureMaximumAngleDegrees * kPi / 180)
				{
					Fail(bestMetrics[quadIndex].hypothesis, Reason::IrregularPolygon);
					bestMetrics[quadIndex].hypothesis.eligible = false;
				}
			}
			if (present[quadIndex])
			{
				const auto& quad = bestModels[quadIndex];
				float angleDeviation = 0;
				for (std::size_t i = 0; i < 4; ++i)
				{
					const auto a = quad.vertices[(i + 1) % 4] - quad.vertices[i];
					const auto b = quad.vertices[(i + 2) % 4] - quad.vertices[(i + 1) % 4];
					angleDeviation = std::max(angleDeviation, std::asin(std::clamp(std::abs(Dot(a, b)) / (Length(a) * Length(b)), 0.0f, 1.0f)) * 180 / kPi);
				}
				auto& quadHypothesis = bestMetrics[quadIndex].hypothesis;
				if (angleDeviation <= kRectangleAngleToleranceDegrees)
				{
					// 四个角都接近直角：这是矩形的事。
					if (present[rectangleIndex] && bestMetrics[rectangleIndex].hypothesis.eligible)
					{
						quadHypothesis.eligible = false;
						quadHypothesis.rejectionReason = Reason::EquivalentModel;
					}
					else
					{
						// 矩形自己没有通过（例如低于书写大小）：四边形留在竞争里，免得被椭圆之类顶替，但不用它来纠正。
						const Reason rectangleReason = present[rectangleIndex] ? bestMetrics[rectangleIndex].hypothesis.rejectionReason : Reason::None;
						bestMetrics[quadIndex].correctionBlock = rectangleReason != Reason::None ? rectangleReason : Reason::UnsupportedShape;
					}
				}
				else if (present[rectangleIndex] && bestMetrics[rectangleIndex].hypothesis.eligible)
				{
					// 矩形合格时保持优先：四边形的质量分须比矩形高出足够多，才算另一种解释。
					// 不再凭“严格残差更低”让矩形退出——手绘矩形的四边形自由拟合总能贴得更紧。
					// 门槛与仲裁的最小差距一致，并且用仲裁时的最终质量分（多边形按自身的圆弧证据扣分）比较：
					// 领先不足这个差距时，仲裁本来也只能判为“难以区分”，矩形优先。
					auto& rectangleHypothesis = bestMetrics[rectangleIndex].hypothesis;
					const auto finalQuality = [&](const ShapeHypothesis& h)
					{
						return h.curvatureEvidence >= 0 ? h.baseQuality - t.curvatureEvidenceWeight * h.curvatureEvidence : h.baseQuality;
					};
					if (finalQuality(quadHypothesis) - finalQuality(rectangleHypothesis) < t.minimumModelMargin)
					{
						quadHypothesis.eligible = false;
						quadHypothesis.rejectionReason = Reason::EquivalentModel;
					}
				}
			}
			// 角点结构：笔迹确实画了五个或六个角时，矩形（靠圆角放宽）与椭圆（靠宽容差）也能勉强贴上，
			// 但它们解释不了这些角，不再参与竞争；同时放宽规整为正多边形的幅度。
			const auto regularIndex = static_cast<std::size_t>(ShapeModelKind::RegularPolygon);
			Reason groupVeto = Reason::None;
			if (present[regularIndex])
			{
				auto& h = bestMetrics[regularIndex].hypothesis;
				bool confirmed = StructureValid(h);
				for (const auto other : { rectangleIndex, ellipseIndex })
					if (present[other]) confirmed = confirmed &&
						h.structureResidual + kStructureResidualMargin <= bestMetrics[other].hypothesis.strictResidual;
				// 自由四边形贴得不比它差时，多出来的角没有依据（四边形可能正替一个没通过的矩形保护着原稿）。
				if (present[quadIndex]) confirmed = confirmed && h.structureResidual <= bestMetrics[quadIndex].hypothesis.strictResidual;
				h.structureConfirmed = confirmed;
				// 角点结构虽然成立，但“边”明显是圆弧：介于圆与多边形之间，画得不标准。整组不纠正，
				// 不给多边形，也不把椭圆放回来顶替。
				if (confirmed && h.curvatureEvidence >= kArcLikeStructureEvidence) groupVeto = Reason::AmbiguousModels;
				const float limit = confirmed ? t.maximumConfirmedPolygonVertexDeviationRatio : t.maximumPolygonVertexDeviationRatio;
				if (h.vertexDeviationRatio > limit) { Fail(h, Reason::IrregularPolygon); h.eligible = false; }
				if (confirmed)
				{
					for (std::size_t i = 0; i < present.size(); ++i)
					{
						if (!present[i] || i == regularIndex || !bestModels[i].closed) continue;
						Fail(bestMetrics[i].hypothesis, Reason::StructureMismatch);
						bestMetrics[i].hypothesis.eligible = false;
					}
				}
			}
			// 圆弧证据：直边多边形的边中段不转向，圆弧则均匀转向。
			// 多边形按自身的转向扣分；椭圆按最有竞争力的多边形“不转向”的程度扣分。
			float straightEvidence = -1;
			float straightQuality = -1;
			for (std::size_t i = 0; i < present.size(); ++i)
			{
				if (!present[i] || !IsPolygonKind(bestModels[i].kind)) continue;
				auto& h = bestMetrics[i].hypothesis;
				if (h.curvatureEvidence < 0) continue;
				h.curvaturePenalty = t.curvatureEvidenceWeight * h.curvatureEvidence;
				h.quality = h.baseQuality - h.curvaturePenalty;
				if (h.eligible && h.baseQuality > straightQuality) { straightQuality = h.baseQuality; straightEvidence = h.curvatureEvidence; }
			}
			if (present[ellipseIndex] && straightEvidence >= 0)
			{
				auto& h = bestMetrics[ellipseIndex].hypothesis;
				if (straightQuality >= h.baseQuality - 0.15f)
				{
					h.curvaturePenalty = t.curvatureEvidenceWeight * (1 - straightEvidence);
					h.quality = h.baseQuality - h.curvaturePenalty;
				}
				h.curvatureEvidence = straightEvidence;
			}
			for (std::size_t i = 0; i < present.size(); ++i)
			{
				if (!present[i]) continue;
				auto& metrics = bestMetrics[i];
				const auto& model = bestModels[i];
				if (model.kind == ShapeModelKind::Ellipse)
				{
					const float angle = model.ellipse.angle * kPi / 180;
					const cv::Point2f u{ std::cos(angle), std::sin(angle) }, v{ -u.y, u.x };
					const std::array<cv::Point2f, 4> axes = {
						model.ellipse.center + u * (model.ellipse.size.width * 0.5f), model.ellipse.center - u * (model.ellipse.size.width * 0.5f),
						model.ellipse.center + v * (model.ellipse.size.height * 0.5f), model.ellipse.center - v * (model.ellipse.size.height * 0.5f) };
					SetCorners(metrics.hypothesis, axes, ink);
				}
				else if (model.kind == ShapeModelKind::RegularPolygon)
				{
					// 相位不同的顶点集不便逐点比较，改用外接圆的四个方位点。
					const std::array<cv::Point2f, 4> compass = {
						model.center + cv::Point2f{ model.radius, 0 }, model.center - cv::Point2f{ model.radius, 0 },
						model.center + cv::Point2f{ 0, model.radius }, model.center - cv::Point2f{ 0, model.radius } };
					SetCorners(metrics.hypothesis, compass, ink);
				}
				else SetCorners(metrics.hypothesis, model.vertices, ink);
				Normalize(model, metrics, ink, bestMasks[i]);
				result.hypotheses[result.count++] = metrics.hypothesis;
			}
			// 尺寸判定以贴合最好的闭合模型为准：它只因太小被否决时，整组不纠正，别的模型不得顶替
			// （例如矩形太小被否决、椭圆量出来刚好够大）。
			std::size_t bestClosed = present.size();
			for (std::size_t i = 0; i < present.size(); ++i)
				if (present[i] && bestModels[i].closed && (bestClosed == present.size() ||
					bestMetrics[i].hypothesis.baseQuality > bestMetrics[bestClosed].hypothesis.baseQuality)) bestClosed = i;
			Reason veto = bestClosed < present.size() && bestMetrics[bestClosed].sizeOnlyRejection ? Reason::ShapeTooSmall : groupVeto;
			// 椭圆贴合最好、却只因闭合检查（尾巴、缺口、中途绕出）被否决：这是一个没画好的圆，
			// 多边形靠角区与更宽的容差吸收了起笔回钩，但它解释不了圆弧，不得顶替。宁可不纠正。
			if (veto == Reason::None && bestClosed == ellipseIndex && !bestMetrics[ellipseIndex].hypothesis.eligible)
			{
				const auto& ellipse = bestMetrics[ellipseIndex].hypothesis;
				bool closureOnly = ellipse.failureCount > 0;
				for (std::size_t i = 0; i < ellipse.failureCount; ++i)
					closureOnly = closureOnly && (ellipse.failures[i] == Reason::TailTooLong || ellipse.failures[i] == Reason::GapTooLarge ||
						ellipse.failures[i] == Reason::TotalGapTooLarge || ellipse.failures[i] == Reason::DetourTooLong);
				if (closureOnly) veto = ellipse.rejectionReason;
			}
			result.vetoed = veto != Reason::None;
			result.selection = SelectShapeHypothesis({ result.hypotheses.data(),result.count }, ink.context);
			if (result.vetoed) result.selection.rejectionReason = veto;
			if (result.selection.rejectionReason == Reason::None)
			{
				const auto& winner = result.hypotheses[result.selection.index];
				result.result = { winner.outputType,winner.quality,winner.correction,winner.geometry };
			}
			if (diagnostics)
			{
				if (present[rectangleIndex]) ReportRectangle(bestModels[rectangleIndex], bestMetrics[rectangleIndex], ink, *diagnostics);
				diagnostics->hypotheses = result.hypotheses; diagnostics->hypothesisCount = result.count;
				diagnostics->modelMargin = result.selection.margin; diagnostics->accepted = result.result.type != ShapeType::Unknown;
			}
			if (result.selection.rejectionReason == Reason::NoViableModel)
			{
				// 没有任何模型通过时，报告质量最高的闭合模型的首个否决原因。
				const ShapeHypothesis* closest = nullptr;
				for (std::size_t i = 0; i < result.count; ++i)
				{
					const auto& h = result.hypotheses[i];
					if (h.closed && h.rejectionReason != Reason::None && (!closest || h.baseQuality > closest->baseQuality)) closest = &h;
					// 角点结构已确认时，其它模型都是因它而退出的，报告这个多边形自己的原因。
					if (h.structureConfirmed && h.rejectionReason != Reason::None) { closest = &h; break; }
				}
				if (closest) return reject(closest->rejectionReason);
			}
			if (result.selection.rejectionReason != Reason::None) return reject(result.selection.rejectionReason);
			return result;
		}
		catch (const CancelledSignal&) { result = {}; return reject(Reason::Cancelled); }
		catch (const cv::Exception&) { result = {}; return reject(Reason::OpenCvException); }
		catch (...) { result = {}; return reject(Reason::UnexpectedException); }
	}

	ShapeResult RecognizeInkShape(std::span<const InkStrokeView> strokes,
		const ShapeRecognitionContext& context, ShapeRecognitionDiagnostics* diagnostics) noexcept
	{
		return EvaluateInkShapes(strokes, context, diagnostics).result;
	}

	ShapeResult RecognizeInkShape(std::span<const InkStrokeView> strokes,
		float dpiScale, ShapeRecognitionDiagnostics* diagnostics) noexcept
	{
		ShapeRecognitionContext context;
		context.dipPerPixelX = context.dipPerPixelY = 1 / dpiScale;
		return RecognizeInkShape(strokes, context, diagnostics);
	}
}
