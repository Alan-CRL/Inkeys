#include <algorithm>
#include "../support/Record.h"
#include <array>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <initializer_list>
#include <iostream>
#include <optional>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <limits>
#include <chrono>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iterator>
#include <system_error>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.SpeedEraser.h"
#include "../../Inkeys/Inkeys/Drawing/Draw3/Draw3.DwellDetector.h"
#include "../../Inkeys/Inkeys/Log/Log.h"
#include "../../inkStrokeModelerTest/draw3/shape_core.h"

import Inkeys.CV.ShapeRecognition;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.ink_history;
import Inkeys.Drawing.Draw3.shape_recognition;

int RunDraw3ShapeRecognitionReplay(const char* logPath, const char* outputPath);

namespace
{
	int assertionCount = 0;
	int failedAssertionCount = 0;

	bool Expect(bool condition, std::string_view name, std::source_location where = std::source_location::current())
	{
		(void)Inkeys::Testing::Record(condition, name, where);
		++assertionCount;
		if (!condition)
		{
			++failedAssertionCount;
			std::cerr << "[Draw3ShapeRecognition] failed: " << name << '\n';
		}
		return condition;
	}

	using CvPoint = Inkeys::CV::InkPoint;
	using CvStroke = std::vector<CvPoint>;

	constexpr float kPi = 3.14159265358979f;

	float Radians(float degrees) { return degrees * kPi / 180.0f; }
	float Degrees(float radians) { return radians * 180.0f / kPi; }
	bool Near(float actual, float expected, float epsilon) { return std::abs(actual - expected) <= epsilon; }

	CvStroke Line(float x0, float y0, float x1, float y1, float width = 5.0f)
	{
		return { { x0, y0, width }, { x1, y1, width } };
	}

	struct Vertex { float x = 0.0f; float y = 0.0f; };
	using Path = std::vector<Vertex>;

	Path Closed(Path path)
	{
		path.push_back(path.front());
		return path;
	}

	Vertex RotatePoint(Vertex point, Vertex center, float degrees)
	{
		const float angle = Radians(degrees);
		const float x = point.x - center.x, y = point.y - center.y;
		return { center.x + x * std::cos(angle) - y * std::sin(angle),
			center.y + x * std::sin(angle) + y * std::cos(angle) };
	}

	// 沿折线每约 4 px 取一点，并叠加确定性的手抖：每段两端为零、中间呈 S 形摆动，最大幅度为 amplitude。
	CvStroke HandDrawn(const Path& path, float amplitude, float width = 5.0f, float phase = 0.0f)
	{
		CvStroke stroke;
		for (std::size_t s = 1; s < path.size(); ++s)
		{
			const Vertex a = path[s - 1], b = path[s];
			const float dx = b.x - a.x, dy = b.y - a.y;
			const float length = std::hypot(dx, dy);
			if (length <= 0.0f) continue;
			const int steps = (std::max)(1, static_cast<int>(std::ceil(length / 4.0f)));
			// 很短的线段（内勾、尾巴）按长度缩小摆动。
			const float scaled = amplitude * (std::min)(1.0f, length / 80.0f);
			for (int i = stroke.empty() ? 0 : 1; i <= steps; ++i)
			{
				const float t = static_cast<float>(i) / static_cast<float>(steps);
				const float wobble = scaled * std::sin(kPi * t) *
					std::sin(3.0f * kPi * t + 1.3f * static_cast<float>(s) + phase);
				stroke.push_back({ a.x + dx * t - dy / length * wobble,
					a.y + dy * t + dx / length * wobble, width });
			}
		}
		return stroke;
	}

	// 多边形一边一笔。trim > 0 时每笔两端各缩短 trim（接头留缺口），trim < 0 时两端各出头。
	std::vector<CvStroke> EdgeStrokes(const Path& polygon, float amplitude, float trim = 0.0f, float width = 5.0f)
	{
		std::vector<CvStroke> strokes;
		for (std::size_t i = 0; i < polygon.size(); ++i)
		{
			Vertex a = polygon[i], b = polygon[(i + 1) % polygon.size()];
			const float dx = b.x - a.x, dy = b.y - a.y;
			const float length = std::hypot(dx, dy);
			a = { a.x + dx / length * trim, a.y + dy / length * trim };
			b = { b.x - dx / length * trim, b.y - dy / length * trim };
			strokes.push_back(HandDrawn({ a, b }, amplitude, width, 0.9f * static_cast<float>(i)));
		}
		return strokes;
	}

	// 椭圆弧，每 3° 一点；半径叠加确定性的相对摆动。sweep 为 360 时首尾重合。
	CvStroke EllipseArc(Vertex center, float radiusX, float radiusY, float rotationDegrees,
		float startDegrees, float sweepDegrees, float amplitude, float wobbleFrequency = 3.0f, float width = 5.0f)
	{
		CvStroke stroke;
		const int steps = (std::max)(8, static_cast<int>(std::ceil(std::abs(sweepDegrees) / 3.0f)));
		const float rotation = Radians(rotationDegrees);
		const float relative = amplitude / (std::min)(radiusX, radiusY);
		for (int i = 0; i <= steps; ++i)
		{
			const float theta = Radians(startDegrees + sweepDegrees * static_cast<float>(i) / static_cast<float>(steps));
			const float factor = 1.0f + relative * std::sin(wobbleFrequency * theta + 0.7f);
			const float x = radiusX * factor * std::cos(theta), y = radiusY * factor * std::sin(theta);
			stroke.push_back({ center.x + x * std::cos(rotation) - y * std::sin(rotation),
				center.y + x * std::sin(rotation) + y * std::cos(rotation), width });
		}
		return stroke;
	}

	// 底边水平的正多边形顶点（y 轴向下，90° 朝下），再整体旋转 rotationDegrees。
	Path RegularPolygonVertices(Vertex center, float radius, int sides, float rotationDegrees = 0.0f)
	{
		Path vertices;
		for (int k = 0; k < sides; ++k)
		{
			const float angle = Radians(90.0f - 180.0f / static_cast<float>(sides) +
				360.0f * static_cast<float>(k) / static_cast<float>(sides) + rotationDegrees);
			vertices.push_back({ center.x + radius * std::cos(angle), center.y + radius * std::sin(angle) });
		}
		return vertices;
	}

	std::vector<CvStroke> Rotated(std::vector<CvStroke> strokes, Vertex center, float degrees)
	{
		for (CvStroke& stroke : strokes)
			for (CvPoint& point : stroke)
			{
				const Vertex rotated = RotatePoint({ point.x, point.y }, center, degrees);
				point.x = rotated.x;
				point.y = rotated.y;
			}
		return strokes;
	}

	Inkeys::CV::ShapeResult RecognizeShape(const std::vector<CvStroke>& strokes,
		Inkeys::CV::ShapeRecognitionDiagnostics* diagnostics = nullptr,
		float dpiScale = 1.0f)
	{
		std::vector<Inkeys::CV::InkStrokeView> views;
		views.reserve(strokes.size());
		for (const CvStroke& stroke : strokes) views.push_back({ stroke });
		return Inkeys::CV::RecognizeInkShape(views, dpiScale, diagnostics);
	}

	bool RecognizesRectangle(const std::vector<CvStroke>& strokes)
	{
		return RecognizeShape(strokes).type ==
			Inkeys::CV::ShapeType::AxisAlignedRectangle;
	}

	std::vector<CvStroke> StandardRectangle()
	{
		return {
			Line(10.0f, 20.0f, 130.0f, 20.0f),
			Line(130.0f, 20.0f, 130.0f, 100.0f),
			Line(130.0f, 100.0f, 10.0f, 100.0f),
			Line(10.0f, 100.0f, 10.0f, 20.0f)
		};
	}

	std::vector<CvStroke> ScaleStrokes(
		std::vector<CvStroke> strokes, float scale)
	{
		for (CvStroke& stroke : strokes)
		{
			for (CvPoint& point : stroke)
			{
				point.x *= scale;
				point.y *= scale;
				point.width *= scale;
			}
		}
		return strokes;
	}

	std::vector<CvStroke> RectangleSample(float width, float height,
		float angleDegrees = 0.0f)
	{
		std::vector<CvStroke> result = {
			Line(0, 0, width, 0, 3), Line(width, 0, width, height, 3),
			Line(width, height, 0, height, 3), Line(0, height, 0, 0, 3)
		};
		const float angle = angleDegrees * 3.14159265359f / 180.0f;
		for (auto& stroke : result)
			for (auto& point : stroke)
			{
				const float x = point.x - width * 0.5f;
				const float y = point.y - height * 0.5f;
				point.x = x * std::cos(angle) - y * std::sin(angle) + width * 0.5f;
				point.y = x * std::sin(angle) + y * std::cos(angle) + height * 0.5f;
			}
		return result;
	}

	// 四笔矩形，每边带约 3 DIP 的弯曲和压感宽度变化。
	std::vector<CvStroke> RoughRectangle()
	{
		auto rough = RectangleSample(180, 100);
		for (auto& stroke : rough)
		{
			const auto a = stroke.front(), b = stroke.back();
			stroke.clear();
			const float length = std::hypot(b.x - a.x, b.y - a.y);
			for (int i = 0; i <= 20; ++i)
			{
				const float t = i / 20.0f;
				const float noise = 2 * std::sin(3.14159265359f * t) + 0.7f * std::sin(12.5663706144f * t);
				stroke.push_back({ a.x + (b.x - a.x) * t - (b.y - a.y) / length * noise,
					a.y + (b.y - a.y) * t + (b.x - a.x) / length * noise,
					3 + 1.2f * std::sin(i * 0.73f) });
			}
		}
		return rough;
	}

	Inkeys::CV::ShapeEvaluation EvaluateSample(const std::vector<CvStroke>& strokes,
		const Inkeys::CV::ShapeRecognitionContext& context = {},
		Inkeys::CV::ShapeRecognitionDiagnostics* diagnostics = nullptr)
	{
		std::vector<Inkeys::CV::InkStrokeView> views;
		for (const auto& stroke : strokes) views.push_back({ stroke });
		return Inkeys::CV::EvaluateInkShapes(views, context, diagnostics);
	}

	CvStroke RoundedRectangleSample(float width, float height, float radius)
	{
		CvStroke stroke;
		const std::array<std::pair<float, float>, 4> centers = {
			std::pair{width-radius,radius}, {width-radius,height-radius},
			{radius,height-radius}, {radius,radius} };
		for (int corner = 0; corner < 4; ++corner)
			for (int i = 0; i <= 16; ++i)
			{
				const float angle = (corner - 1 + i / 16.0f) * 1.57079632679f;
				stroke.push_back({ centers[corner].first + radius * std::cos(angle),
					centers[corner].second + radius * std::sin(angle), 3 });
			}
		stroke.push_back(stroke.front());
		return stroke;
	}

	void DumpHypothesis(const Inkeys::CV::ShapeHypothesis& h)
	{
		using namespace Inkeys::CV;
		std::cerr << "    model=" << ShapeModelKindName(h.model) << " sides=" << h.sides <<
			" strokes=" << h.strokeCount << " quality=" << h.quality << " base_quality=" << h.baseQuality <<
			" curvature_evidence=" << h.curvatureEvidence << " curvature_penalty=" << h.curvaturePenalty <<
			" residual=" << h.residual << " coverage=" << h.coverage << " inlier=" << h.inlierRatio <<
			" eligible=" << h.eligible << " can_correct=" << h.canCorrect <<
			" output=" << ShapeTypeName(h.outputType) <<
			" reject=" << ShapeRecognitionRejectReasonName(h.rejectionReason) << " failures=[";
		for (std::size_t i = 0; i < h.failureCount; ++i)
			std::cerr << (i ? "," : "") << ShapeRecognitionRejectReasonName(h.failures[i]);
		std::cerr << "] tolerance_dip=" << h.toleranceDip << " perimeter_dip=" << h.perimeterDip <<
			" path_ratio=" << h.pathPerimeterRatio <<
			" largest_gap_dip=" << h.largestGapDip << '/' << h.gapLimitDip <<
			" total_gap_dip=" << h.totalGapDip << '/' << h.totalGapLimitDip <<
			" longest_tail_dip=" << h.longestTailDip << '/' << h.tailLimitDip <<
			" tails=" << h.tailCount << " trimmed_points=" << h.trimmedPointCount <<
			" min_edge_coverage=" << h.minimumEdgeCoverage <<
			" deformation_dip=" << h.deformationDip << '/' << h.deformationLimitDip <<
			" fitted_angle_deg=" << h.fittedAngleDegrees << " snap_displacement_dip=" << h.snapDisplacementDip <<
			" rotation_snapped=" << h.rotationSnapped << " aspect_snapped=" << h.aspectSnapped << '\n';
	}

	// 失败时输出样本概况、选择结果与全部候选模型的指标，供判断是样本还是产品的问题。
	void DumpEvaluation(const std::vector<CvStroke>& strokes, const Inkeys::CV::ShapeEvaluation& evaluation)
	{
		using namespace Inkeys::CV;
		std::size_t points = 0;
		float left = (std::numeric_limits<float>::max)(), top = left;
		float right = (std::numeric_limits<float>::lowest)(), bottom = right;
		for (const CvStroke& stroke : strokes)
			for (const CvPoint& point : stroke)
			{
				++points;
				left = (std::min)(left, point.x); right = (std::max)(right, point.x);
				top = (std::min)(top, point.y); bottom = (std::max)(bottom, point.y);
			}
		const ShapeGeometry& g = evaluation.result.geometry;
		std::cerr << "  sample strokes=" << strokes.size() << " points=" << points <<
			" bounds=[" << left << ',' << top << ',' << right << ',' << bottom << "]\n" <<
			"  result=" << ShapeTypeName(evaluation.result.type) <<
			" selection=" << ShapeRecognitionRejectReasonName(evaluation.selection.rejectionReason) <<
			" margin=" << evaluation.selection.margin << " winner=";
		if (evaluation.selection.index < evaluation.count)
			std::cerr << ShapeModelKindName(evaluation.hypotheses[evaluation.selection.index].model);
		else std::cerr << "none";
		std::cerr << " geometry center=(" << g.center.x << ',' << g.center.y << ") size=(" << g.width << ',' << g.height <<
			") rotation_deg=" << Degrees(g.rotation) << " sides=" << g.sides << " radius=" << g.radius <<
			" square=" << g.square << " circle=" << g.circle << " triangle=[";
		for (const CvPoint& vertex : g.triangle) std::cerr << '(' << vertex.x << ',' << vertex.y << ')';
		std::cerr << "] rectangle=[" << evaluation.result.rectangle.left << ',' << evaluation.result.rectangle.top << ',' <<
			evaluation.result.rectangle.right << ',' << evaluation.result.rectangle.bottom << "]\n";
		for (std::size_t i = 0; i < evaluation.count; ++i) DumpHypothesis(evaluation.hypotheses[i]);
	}

	Inkeys::CV::ShapeEvaluation CheckShape(int& failures, const std::vector<CvStroke>& strokes,
		Inkeys::CV::ShapeType expected, std::string_view name,
		const Inkeys::CV::ShapeRecognitionContext& context = {})
	{
		const auto evaluation = EvaluateSample(strokes, context);
		if (!Expect(evaluation.result.type == expected, name))
		{
			++failures;
			DumpEvaluation(strokes, evaluation);
		}
		return evaluation;
	}

	void CheckDetail(int& failures, bool condition, std::string_view name,
		const std::vector<CvStroke>& strokes, const Inkeys::CV::ShapeEvaluation& evaluation)
	{
		if (Expect(condition, name)) return;
		++failures;
		DumpEvaluation(strokes, evaluation);
	}

	// 断言保留原稿；allowed 非空时还要求拒绝原因属于预期类别。
	Inkeys::CV::ShapeEvaluation CheckRejected(int& failures, const std::vector<CvStroke>& strokes,
		std::string_view name,
		std::initializer_list<Inkeys::CV::ShapeRecognitionRejectReason> allowed = {},
		const Inkeys::CV::ShapeRecognitionContext& context = {})
	{
		const auto evaluation = EvaluateSample(strokes, context);
		bool ok = evaluation.result.type == Inkeys::CV::ShapeType::Unknown;
		if (ok && allowed.size() != 0)
			ok = std::find(allowed.begin(), allowed.end(), evaluation.selection.rejectionReason) != allowed.end();
		if (!Expect(ok, name))
		{
			++failures;
			DumpEvaluation(strokes, evaluation);
		}
		return evaluation;
	}

	bool BoundsNear(const Inkeys::CV::AxisAlignedRectangle& rectangle,
		float left, float top, float right, float bottom, float epsilon)
	{
		return Near(rectangle.left, left, epsilon) && Near(rectangle.top, top, epsilon) &&
			Near(rectangle.right, right, epsilon) && Near(rectangle.bottom, bottom, epsilon);
	}

	// A1：矩形的各种画法与规整。
	int RunRectangleTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;
		const Path corners = { { 0, 0 }, { 260, 0 }, { 260, 170 }, { 0, 170 } };
		const std::vector<CvStroke> single = { HandDrawn(Closed(corners), 2.5f) };

		auto evaluation = CheckShape(failures, single, ShapeType::AxisAlignedRectangle,
			"A1 single closed stroke becomes a rectangle");
		if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
			CheckDetail(failures, BoundsNear(evaluation.result.rectangle, 0, 0, 260, 170, 6.0f),
				"A1 single-stroke rectangle follows the drawn outline", single, evaluation);

		const std::vector<CvStroke> fourStrokes = EdgeStrokes(corners, 2.5f);
		evaluation = CheckShape(failures, fourStrokes, ShapeType::AxisAlignedRectangle,
			"A1 one stroke per side becomes a rectangle");
		if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
			CheckDetail(failures, BoundsNear(evaluation.result.rectangle, 0, 0, 260, 170, 6.0f),
				"A1 four-stroke rectangle follows the drawn outline", fourStrokes, evaluation);

		std::vector<CvStroke> unordered = { fourStrokes[2], fourStrokes[0], fourStrokes[3], fourStrokes[1] };
		std::reverse(unordered[0].begin(), unordered[0].end());
		std::reverse(unordered[3].begin(), unordered[3].end());
		CheckShape(failures, unordered, ShapeType::AxisAlignedRectangle,
			"A1 unordered and reversed sides become a rectangle");

		const std::vector<CvStroke> tilted5 = Rotated(single, { 130, 85 }, 5.0f);
		evaluation = CheckShape(failures, tilted5, ShapeType::AxisAlignedRectangle,
			"A1 rectangle tilted 5 degrees is straightened");
		if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
			CheckDetail(failures, Near(evaluation.result.geometry.width, 260, 8.0f) &&
				Near(evaluation.result.geometry.height, 170, 8.0f) &&
				Near(evaluation.result.geometry.center.x, 130, 6.0f) &&
				Near(evaluation.result.geometry.center.y, 85, 6.0f),
				"A1 straightening keeps the drawn size rather than the rotated bounding box", tilted5, evaluation);

		const std::vector<CvStroke> tilted25 = Rotated(single, { 130, 85 }, 25.0f);
		evaluation = CheckShape(failures, tilted25, ShapeType::RotatedRectangle,
			"A1 rectangle tilted 25 degrees keeps its tilt");
		if (evaluation.result.type == ShapeType::RotatedRectangle)
			CheckDetail(failures, Near(Degrees(evaluation.result.geometry.rotation), 25.0f, 3.0f) &&
				Near(evaluation.result.geometry.width, 260, 8.0f) &&
				Near(evaluation.result.geometry.height, 170, 8.0f),
				"A1 tilted rectangle reports about 25 degrees and the drawn size", tilted25, evaluation);

		const std::vector<CvStroke> nearSquare = {
			HandDrawn(Closed({ { 0, 0 }, { 200, 0 }, { 200, 190 }, { 0, 190 } }), 2.5f) };
		evaluation = CheckShape(failures, nearSquare, ShapeType::AxisAlignedRectangle,
			"A1 rectangle with 5 percent side difference is recognised");
		if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
			CheckDetail(failures, evaluation.result.geometry.square &&
				Near(evaluation.result.geometry.width, evaluation.result.geometry.height, 0.01f) &&
				Near(evaluation.result.geometry.width, 195, 6.0f),
				"A1 nearly equal sides snap to a square", nearSquare, evaluation);

		// 以下为沿用的既有样本：理想线段拼成的矩形及其轻微变化。
		if (!Expect(RecognizesRectangle(StandardRectangle()),
			"standard four-stroke rectangle")) ++failures;
		if (!Expect(RecognizesRectangle({ {
			{ 10.0f, 20.0f, 5.0f }, { 130.0f, 20.0f, 5.0f },
			{ 130.0f, 100.0f, 5.0f }, { 10.0f, 100.0f, 5.0f },
			{ 10.0f, 20.0f, 5.0f } } }), "single closed stroke")) ++failures;
		if (!Expect(RecognizesRectangle({ {
			{ 10.0f, 100.0f, 5.0f }, { 10.0f, 20.0f, 5.0f },
			{ 130.0f, 20.0f, 5.0f } }, {
			{ 130.0f, 20.0f, 5.0f }, { 130.0f, 100.0f, 5.0f },
			{ 10.0f, 100.0f, 5.0f } } }), "two L-shaped strokes")) ++failures;
		if (!Expect(RecognizesRectangle({
			Line(130.0f, 100.0f, 130.0f, 20.0f),
			Line(10.0f, 20.0f, 10.0f, 100.0f),
			Line(130.0f, 20.0f, 10.0f, 20.0f),
			Line(10.0f, 100.0f, 130.0f, 100.0f) }),
			"reverse and unordered edges")) ++failures;
		if (!Expect(RecognizesRectangle({ {
			{ 10.0f, 20.0f, 5.0f }, { 50.0f, 19.0f, 5.0f },
			{ 90.0f, 21.0f, 5.0f }, { 130.0f, 20.0f, 5.0f } },
			{ { 130.0f, 20.0f, 5.0f }, { 129.0f, 60.0f, 5.0f },
			{ 131.0f, 100.0f, 5.0f } },
			{ { 131.0f, 100.0f, 5.0f }, { 70.0f, 99.0f, 5.0f },
			{ 10.0f, 100.0f, 5.0f } },
			{ { 10.0f, 100.0f, 5.0f }, { 11.0f, 60.0f, 5.0f },
			{ 10.0f, 20.0f, 5.0f } } }), "slight jitter")) ++failures;
		auto repeated = StandardRectangle();
		repeated.push_back(Line(10.0f, 20.5f, 130.0f, 20.5f));
		if (!Expect(RecognizesRectangle(repeated), "repeated edge")) ++failures;
		if (!Expect(RecognizesRectangle(RoughRectangle()), "3 DIP curved pressure-varying rectangle")) ++failures;

		for (const float angle : { 2.0f, 5.0f })
			if (!Expect(RecognizesRectangle(RectangleSample(600, 200, angle)),
				"long hand-drawn rectangle tolerates slight rotation")) ++failures;
		const auto straightened = RecognizeShape(RectangleSample(600, 200, 5));
		if (!Expect(straightened.type == ShapeType::AxisAlignedRectangle &&
			std::abs(straightened.rectangle.right - straightened.rectangle.left - 600) < 1 &&
			std::abs(straightened.rectangle.bottom - straightened.rectangle.top - 200) < 1,
			"snapping preserves fitted dimensions rather than rotated AABB")) ++failures;
		// 明显倾斜的矩形保留倾斜角输出，不再作为负例。
		for (const float angle : { 15.0f, 30.0f })
			if (!Expect(RecognizeShape(RectangleSample(240, 120, angle)).type == ShapeType::RotatedRectangle,
				"intentional rotation is preserved as a rotated rectangle")) ++failures;
		return failures;
	}

	// A2：四角圆钝的手绘矩形按直角矩形输出，圆角大小不参与判定。
	int RunRoundedCornerTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;
		for (const float ratio : { 0.10f, 0.20f, 0.28f })
		{
			const std::vector<CvStroke> rounded = { RoundedRectangleSample(240, 160, 160 * ratio) };
			const auto evaluation = CheckShape(failures, rounded, ShapeType::AxisAlignedRectangle,
				ratio < 0.15f ? "A2 corners rounded by 10 percent of the short side stay a rectangle" :
				ratio < 0.25f ? "A2 corners rounded by 20 percent of the short side stay a rectangle" :
				"A2 corners rounded by 28 percent of the short side stay a rectangle");
			if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
				CheckDetail(failures, BoundsNear(evaluation.result.rectangle, 0, 0, 240, 160, 8.0f),
					"A2 rounded rectangle is output with the drawn extents", rounded, evaluation);
		}
		return failures;
	}

	// A3：正圆、椭圆与倾斜椭圆。
	int RunEllipseTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;
		const std::vector<CvStroke> circle = { EllipseArc({ 300, 300 }, 110, 110, 0, 20, 360, 1.6f) };
		auto evaluation = CheckShape(failures, circle, ShapeType::Ellipse, "A3 single-stroke circle is recognised");
		if (evaluation.result.type == ShapeType::Ellipse)
			CheckDetail(failures, evaluation.result.geometry.circle &&
				Near(evaluation.result.geometry.radius, 110, 5.0f) &&
				Near(evaluation.result.geometry.width, evaluation.result.geometry.height, 0.01f) &&
				Near(evaluation.result.geometry.center.x, 300, 5.0f) &&
				Near(evaluation.result.geometry.center.y, 300, 5.0f),
				"A3 circle snaps to a true circle at the drawn position", circle, evaluation);

		const std::vector<CvStroke> ellipse = { EllipseArc({ 300, 300 }, 180, 90, 0, 20, 360, 1.4f) };
		evaluation = CheckShape(failures, ellipse, ShapeType::Ellipse, "A3 horizontal 2:1 ellipse is recognised");
		if (evaluation.result.type == ShapeType::Ellipse)
			CheckDetail(failures, !evaluation.result.geometry.circle &&
				evaluation.result.geometry.rotation == 0.0f &&
				Near(evaluation.result.geometry.width, 360, 8.0f) &&
				Near(evaluation.result.geometry.height, 180, 8.0f),
				"A3 2:1 ellipse is not snapped to a circle and stays axis aligned", ellipse, evaluation);

		const std::vector<CvStroke> tilted = { EllipseArc({ 300, 300 }, 180, 90, 30, 20, 360, 1.4f) };
		evaluation = CheckShape(failures, tilted, ShapeType::Ellipse, "A3 2:1 ellipse tilted 30 degrees is recognised");
		if (evaluation.result.type == ShapeType::Ellipse)
		{
			const ShapeGeometry& g = evaluation.result.geometry;
			// 主轴方向与旋转角、宽高的对应关系由实现决定，这里统一折算成主轴方位（0–180°）。
			float axis = Degrees(g.rotation) + (g.width >= g.height ? 0.0f : 90.0f);
			axis = std::fmod(std::fmod(axis, 180.0f) + 180.0f, 180.0f);
			CheckDetail(failures, !g.circle && Near(axis, 30.0f, 4.0f) &&
				Near((std::max)(g.width, g.height), 360, 8.0f) &&
				Near((std::min)(g.width, g.height), 180, 8.0f),
				"A3 tilted ellipse keeps about 30 degrees and the drawn axes", tilted, evaluation);
		}
		return failures;
	}

	// 输出三角形的三个顶点与期望顶点一一对应，距离不超过 epsilon。
	bool TriangleMatches(const std::array<CvPoint, 3>& actual, const std::array<Vertex, 3>& expected, float epsilon)
	{
		std::array<bool, 3> used = {};
		for (const CvPoint& point : actual)
		{
			bool found = false;
			for (std::size_t i = 0; i < 3 && !found; ++i)
				if (!used[i] && std::hypot(point.x - expected[i].x, point.y - expected[i].y) <= epsilon)
				{
					used[i] = true;
					found = true;
				}
			if (!found) return false;
		}
		return true;
	}

	// A4：三角形保持画出的三个顶点，只把接近水平的底边摆平。
	int RunTriangleTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;
		// 三边约 250、290、200，既不等腰也不带直角：规整只摆平底边。
		const std::array<Vertex, 3> vertices = { Vertex{ 106, 30 }, Vertex{ 290, 200 }, Vertex{ 0, 200 } };
		const Path path(vertices.begin(), vertices.end());

		const std::vector<CvStroke> single = { HandDrawn(Closed(path), 2.5f) };
		auto evaluation = CheckShape(failures, single, ShapeType::Triangle, "A4 single-stroke triangle is recognised");
		if (evaluation.result.type == ShapeType::Triangle)
			CheckDetail(failures, TriangleMatches(evaluation.result.geometry.triangle, vertices, 10.0f),
				"A4 single-stroke triangle keeps the drawn vertices", single, evaluation);

		const std::vector<CvStroke> threeStrokes = EdgeStrokes(path, 2.5f);
		evaluation = CheckShape(failures, threeStrokes, ShapeType::Triangle, "A4 three-stroke triangle is recognised");
		if (evaluation.result.type == ShapeType::Triangle)
			CheckDetail(failures, TriangleMatches(evaluation.result.geometry.triangle, vertices, 10.0f),
				"A4 three-stroke triangle keeps the drawn vertices", threeStrokes, evaluation);

		// 整体绕重心转 4°：底边两端的 y 相差约 18 px。
		const Vertex centroid = { 132.0f, 430.0f / 3.0f };
		const std::vector<CvStroke> tilted = Rotated(single, centroid, 4.0f);
		const Vertex apex = RotatePoint(vertices[0], centroid, 4.0f);
		const Vertex baseRight = RotatePoint(vertices[1], centroid, 4.0f);
		const Vertex baseLeft = RotatePoint(vertices[2], centroid, 4.0f);
		evaluation = CheckShape(failures, tilted, ShapeType::Triangle, "A4 triangle with a 4 degree base is recognised");
		if (evaluation.result.type == ShapeType::Triangle)
		{
			const auto& output = evaluation.result.geometry.triangle;
			// 找出 y 相同的一对顶点作为底边，剩下的是第三个顶点。
			std::size_t third = 3;
			for (std::size_t i = 0; i < 3; ++i)
				if (std::abs(output[(i + 1) % 3].y - output[(i + 2) % 3].y) < 0.01f) third = i;
			bool ok = third < 3;
			if (ok)
			{
				const CvPoint& a = output[(third + 1) % 3];
				const CvPoint& b = output[(third + 2) % 3];
				const float baseY = (baseLeft.y + baseRight.y) * 0.5f;
				ok = std::hypot(output[third].x - apex.x, output[third].y - apex.y) <= 10.0f &&
					Near(a.y, baseY, 8.0f) &&
					Near((std::min)(a.x, b.x), baseLeft.x, 10.0f) &&
					Near((std::max)(a.x, b.x), baseRight.x, 10.0f);
			}
			CheckDetail(failures, ok,
				"A4 nearly horizontal base is levelled while the third vertex stays", tilted, evaluation);
		}
		return failures;
	}

	// 正多边形是否为“底边水平”的标准朝向：最靠下的两个顶点 y 相同。
	bool BottomEdgeHorizontal(const Inkeys::CV::ShapeGeometry& geometry)
	{
		if (geometry.sides < 3) return false;
		std::vector<float> ys;
		for (std::uint32_t i = 0; i < geometry.sides; ++i)
			ys.push_back(geometry.center.y + geometry.radius * std::sin(geometry.rotation +
				2.0f * kPi * static_cast<float>(i) / static_cast<float>(geometry.sides)));
		std::sort(ys.begin(), ys.end());
		return std::abs(ys[ys.size() - 1] - ys[ys.size() - 2]) < 0.05f;
	}

	// A5：正五边形与正六边形（单笔）；七、八边形与圆、正方形难以区分，不输出正多边形。
	int RunRegularPolygonTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;
		const std::array<std::string_view, 2> names = {
			"A5 single-stroke regular pentagon is recognised", "A5 single-stroke regular hexagon is recognised" };
		const std::array<std::string_view, 2> detailNames = {
			"A5 pentagon reports five sides at the drawn size", "A5 hexagon reports six sides at the drawn size" };
		for (int sides = 5; sides <= 6; ++sides)
		{
			const std::vector<CvStroke> polygon = {
				HandDrawn(Closed(RegularPolygonVertices({ 300, 300 }, 120, sides)), 2.0f) };
			const auto evaluation = CheckShape(failures, polygon, ShapeType::RegularPolygon, names[sides - 5]);
			if (evaluation.result.type != ShapeType::RegularPolygon) continue;
			const ShapeGeometry& g = evaluation.result.geometry;
			CheckDetail(failures, g.sides == static_cast<std::uint32_t>(sides) && Near(g.radius, 120, 6.0f) &&
				Near(g.center.x, 300, 6.0f) && Near(g.center.y, 300, 6.0f) && BottomEdgeHorizontal(g),
				detailNames[sides - 5], polygon, evaluation);
		}
		const std::array<std::string_view, 2> unsupportedNames = {
			"A5 heptagon is not turned into a regular polygon", "A5 octagon is not turned into a regular polygon" };
		for (int sides = 7; sides <= 8; ++sides)
		{
			const std::vector<CvStroke> polygon = {
				HandDrawn(Closed(RegularPolygonVertices({ 300, 300 }, 120, sides)), 2.0f) };
			const auto evaluation = EvaluateSample(polygon);
			CheckDetail(failures, evaluation.result.type != ShapeType::RegularPolygon,
				unsupportedNames[sides - 7], polygon, evaluation);
		}

		// 手绘的五边形很少规整：一边一笔、各边长短不一，仍应规整为正五边形，而不是斜矩形或椭圆。
		const Path uneven = { { 150, 0 }, { 300, 118 }, { 236, 268 }, { 92, 262 }, { 0, 128 } };
		const std::vector<CvStroke> unevenPentagon = EdgeStrokes(uneven, 1.5f);
		const auto unevenEvaluation = CheckShape(failures, unevenPentagon, ShapeType::RegularPolygon,
			"A5 uneven five-stroke pentagon is corrected to a regular polygon");
		if (unevenEvaluation.result.type == ShapeType::RegularPolygon)
			CheckDetail(failures, unevenEvaluation.result.geometry.sides == 5,
				"A5 uneven pentagon keeps five sides", unevenPentagon, unevenEvaluation);

		const std::vector<CvStroke> rotated = {
			HandDrawn(Closed(RegularPolygonVertices({ 300, 300 }, 120, 6, 5.0f)), 2.0f) };
		const auto evaluation = CheckShape(failures, rotated, ShapeType::RegularPolygon,
			"A5 hexagon rotated 5 degrees is recognised");
		if (evaluation.result.type == ShapeType::RegularPolygon)
			CheckDetail(failures, evaluation.result.geometry.sides == 6 && BottomEdgeHorizontal(evaluation.result.geometry),
				"A5 slightly rotated hexagon is turned to a horizontal bottom edge", rotated, evaluation);
		return failures;
	}

	// B：闭合的“差一点”与“多一点”。基准矩形 240×160，周长 800，容差约 9.6 DIP。
	int RunClosureTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;
		const Path corners = { { 0, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 } };

		// B6 差一点：收笔处留 4% 周长的缺口（32 px）。
		const std::vector<CvStroke> gapRectangle = { HandDrawn(
			{ { 100, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 }, { 0, 0 }, { 68, 0 } }, 2.0f) };
		auto evaluation = CheckShape(failures, gapRectangle, ShapeType::AxisAlignedRectangle,
			"B6 single-stroke rectangle with a 4 percent closing gap is corrected");
		if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
			CheckDetail(failures, BoundsNear(evaluation.result.rectangle, 0, 0, 240, 160, 6.0f),
				"B6 gap does not change the corrected rectangle", gapRectangle, evaluation);

		CheckShape(failures, { EllipseArc({ 300, 300 }, 110, 110, 0, 10, 360.0f * 0.96f, 1.6f) },
			ShapeType::Ellipse, "B6 single-stroke circle with a 4 percent closing gap is corrected");

		// 每笔两端各缩短 8 px：每个角的缺口沿周长 16 px（2%）。
		CheckShape(failures, EdgeStrokes(corners, 2.0f, 8.0f), ShapeType::AxisAlignedRectangle,
			"B6 four-stroke rectangle with a small gap at every corner is corrected");

		// 起笔从图形内侧勾入、收笔向外翘出，偏离边线 14.4 px（约 1.5 倍容差），勾长不到 19 px。
		const std::vector<CvStroke> hooked = { HandDrawn(
			{ { 30, 14.4f }, { 42, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 }, { 0, 0 }, { 10, 0 }, { 20, -14.4f } }, 2.0f) };
		evaluation = CheckShape(failures, hooked, ShapeType::AxisAlignedRectangle,
			"B6 endpoints hooking in and out still close the rectangle");
		if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
			CheckDetail(failures, BoundsNear(evaluation.result.rectangle, 0, 0, 240, 160, 6.0f),
				"B6 endpoint hooks do not change the corrected rectangle", hooked, evaluation);

		// B7 多一点：越过起点沿上边重描 80 px（周长 10%）。
		CheckShape(failures, { HandDrawn(
			{ { 0, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 }, { 0, 0 }, { 80, 0 } }, 2.0f) },
			ShapeType::AxisAlignedRectangle, "B7 retracing 10 percent of the perimeter past the start is corrected");

		// 收笔越过左上角继续向上伸出 24 px（周长 3%）。前四段与无尾巴样本逐点相同。
		const std::vector<CvStroke> plain = { HandDrawn(Closed(corners), 2.0f) };
		const std::vector<CvStroke> tailed = { HandDrawn(
			{ { 0, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 }, { 0, 0 }, { 0, -24 } }, 2.0f) };
		const auto plainEvaluation = CheckShape(failures, plain, ShapeType::AxisAlignedRectangle,
			"B7 reference rectangle without a tail is corrected");
		evaluation = CheckShape(failures, tailed, ShapeType::AxisAlignedRectangle,
			"B7 short tail past the closing corner is corrected");
		if (plainEvaluation.result.type == ShapeType::AxisAlignedRectangle &&
			evaluation.result.type == ShapeType::AxisAlignedRectangle)
		{
			const float tolerance = evaluation.hypotheses[evaluation.selection.index].toleranceDip;
			const auto& a = plainEvaluation.result.rectangle;
			const auto& b = evaluation.result.rectangle;
			CheckDetail(failures, tolerance > 0.0f && Near(a.left, b.left, tolerance) && Near(a.top, b.top, tolerance) &&
				Near(a.right, b.right, tolerance) && Near(a.bottom, b.bottom, tolerance) &&
				b.top > -12.0f,
				"B7 short tail does not enlarge the corrected rectangle", tailed, evaluation);
		}

		// 每笔两端各出头 16 px（周长 2%），四个角都成十字交叉。
		evaluation = CheckShape(failures, EdgeStrokes(corners, 2.0f, -16.0f), ShapeType::AxisAlignedRectangle,
			"B7 four-stroke rectangle overshooting at every corner is corrected");
		if (evaluation.result.type == ShapeType::AxisAlignedRectangle)
			CheckDetail(failures, BoundsNear(evaluation.result.rectangle, 0, 0, 240, 160, 6.0f),
				"B7 corner overshoots do not enlarge the corrected rectangle",
				EdgeStrokes(corners, 2.0f, -16.0f), evaluation);

		// 沿用的既有样本：理想线段、缺口在角上或边中。
		if (!Expect(RecognizesRectangle({
			Line(16.0f, 20.0f, 124.0f, 20.0f),
			Line(130.0f, 26.0f, 130.0f, 94.0f),
			Line(124.0f, 100.0f, 16.0f, 100.0f),
			Line(10.0f, 94.0f, 10.0f, 26.0f) }), "small corner gaps")) ++failures;
		const std::vector<CvStroke> nearCornerGap = { {
			{0,0,3}, {240,0,3}, {240,140,3}, {0,140,3}, {0,36,3} } };
		if (!Expect(RecognizesRectangle(nearCornerGap), "single endpoint closure gap near a corner")) ++failures;
		auto reverseGap = nearCornerGap;
		std::reverse(reverseGap[0].begin(), reverseGap[0].end());
		if (!Expect(RecognizesRectangle(reverseGap), "closure evidence does not depend on drawing direction")) ++failures;
		if (!Expect(RecognizesRectangle({ {{0,36,3},{0,140,3},{240,140,3}}, {{0,0,3},{240,0,3},{240,140,3}} }),
			"unordered reversed strokes retain one endpoint closure")) ++failures;
		auto extended = RectangleSample(180, 100);
		extended[0] = Line(-4, 0, 185, 0, 3);
		if (!Expect(RecognizesRectangle(extended), "small endpoint overshoots do not set rectangle extrema")) ++failures;
		return failures;
	}

	// C：意图保护。书写大小、随意圈画与非目标图形一律保留原稿。
	int RunIntentProtectionTests()
	{
		using namespace Inkeys::CV;
		using Reason = ShapeRecognitionRejectReason;
		int failures = 0;

		// C8 书写大小：短边 30 DIP。
		CheckRejected(failures, { HandDrawn(Closed({ { 0, 0 }, { 50, 0 }, { 50, 30 }, { 0, 30 } }), 0.5f, 3.0f) },
			"C8 writing-sized closed rectangle keeps the ink", { Reason::ShapeTooSmall });
		CheckRejected(failures, { EllipseArc({ 100, 100 }, 15, 15, 0, 20, 360, 0.4f, 3.0f, 3.0f) },
			"C8 writing-sized circle keeps the ink", { Reason::ShapeTooSmall });
		if (!Expect(!RecognizesRectangle(RectangleSample(180, 54)) && RecognizesRectangle(RectangleSample(180, 58)),
			"56 DIP short-side boundary filters writing")) ++failures;
		if (!Expect(RecognizeShape(RectangleSample(600, 40)).type == ShapeType::Unknown,
			"large area cannot bypass the short-side limit")) ++failures;

		// C9 随意圈画：缺口为周长 20% 的 C 形。
		CheckRejected(failures, { EllipseArc({ 300, 300 }, 110, 110, 0, 40, 288, 1.6f) },
			"C9 circle with a 20 percent opening keeps the ink", { Reason::GapTooLarge, Reason::TotalGapTooLarge });
		CheckRejected(failures, { HandDrawn(
			{ { 200, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 }, { 0, 0 }, { 40, 0 } }, 2.0f) },
			"C9 rectangle with a 20 percent opening keeps the ink",
			{ Reason::GapTooLarge, Reason::TotalGapTooLarge, Reason::EdgeCoverageTooLow });

		// 闭合的圈在收笔处沿径向向外甩出 104 px 的尾巴（周长 691 的 15%）。
		CvStroke tailedCircle = EllipseArc({ 300, 300 }, 110, 110, 0, 0, 360, 1.6f);
		const CvPoint tailStart = tailedCircle.back();
		for (int i = 1; i <= 26; ++i)
			tailedCircle.push_back({ tailStart.x + 4.0f * static_cast<float>(i), tailStart.y, 5.0f });
		CheckRejected(failures, { tailedCircle }, "C9 circle with a long tail keeps the ink", { Reason::TailTooLong });

		// 单笔绕两圈，两圈的摆动不同相。
		CheckRejected(failures, { EllipseArc({ 300, 300 }, 110, 110, 0, 20, 720, 3.0f, 2.5f) },
			"C9 single stroke looping twice keeps the ink", { Reason::LoopedStroke });

		// C10 其它负例。
		const Path rectangle = { { 0, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 } };
		const auto edges = EdgeStrokes(rectangle, 2.0f);
		CheckRejected(failures, { edges[1], edges[2], edges[3] }, "C10 open U drawn with three strokes keeps the ink");
		CheckRejected(failures, { HandDrawn({ { 0, 0 }, { 0, 160 }, { 240, 160 }, { 240, 0 } }, 2.0f) },
			"C10 open U drawn with one stroke keeps the ink");
		CheckRejected(failures, { HandDrawn({ { 0, 0 }, { 240, 160 } }, 2.0f), HandDrawn({ { 240, 0 }, { 0, 160 } }, 2.0f) },
			"C10 X strokes keep the ink");
		CheckRejected(failures, { HandDrawn({ { 0, 0 }, { 300, 20 } }, 2.0f) }, "C10 single straight line keeps the ink");
		// 房子形的五边形：边长与内角都明显不等。
		CheckRejected(failures, { HandDrawn(Closed({ { 0, 60 }, { 120, 0 }, { 240, 60 }, { 240, 200 }, { 0, 200 } }), 2.0f) },
			"C10 clearly irregular pentagon keeps the ink");
		// 另一种不规则五边形：边长 98–220 不等，外形既不像矩形也不像三角形。
		CheckRejected(failures, { HandDrawn(Closed({ { 0, 120 }, { 90, 0 }, { 300, 60 }, { 260, 200 }, { 40, 210 } }), 2.0f) },
			"C10 skewed irregular pentagon keeps the ink");

		// 沿用的既有负例。
		if (!Expect(RecognizeShape({
			Line(10.0f, 20.0f, 10.0f, 100.0f),
			Line(10.0f, 100.0f, 130.0f, 100.0f),
			Line(130.0f, 100.0f, 130.0f, 20.0f) }).type == ShapeType::Unknown, "open U")) ++failures;
		if (!Expect(RecognizeShape({ {
			{ 10.0f, 20.0f, 5.0f }, { 130.0f, 20.0f, 5.0f },
			{ 130.0f, 100.0f, 5.0f }, { 10.0f, 100.0f, 5.0f } } }).type == ShapeType::Unknown,
			"open C")) ++failures;
		if (!Expect(RecognizeShape({ {
			{ 30.0f, 20.0f, 5.0f }, { 130.0f, 20.0f, 5.0f },
			{ 110.0f, 100.0f, 5.0f }, { 10.0f, 100.0f, 5.0f },
			{ 30.0f, 20.0f, 5.0f } } }).type == ShapeType::Quadrilateral, "parallelogram")) ++failures;
		if (!Expect(RecognizeShape({
			Line(10.0f, 20.0f, 130.0f, 100.0f),
			Line(130.0f, 20.0f, 10.0f, 100.0f) }).type == ShapeType::Unknown, "X strokes")) ++failures;
		auto interior = StandardRectangle();
		interior.push_back({ { 20.0f, 30.0f, 5.0f }, { 120.0f, 90.0f, 5.0f },
			{ 20.0f, 90.0f, 5.0f }, { 120.0f, 30.0f, 5.0f } });
		if (!Expect(RecognizeShape(interior).type == ShapeType::Unknown, "interior scribble")) ++failures;
		if (!Expect(RecognizeShape({ Line(30,0,150,0,3), Line(180,30,180,70,3),
			Line(150,100,30,100,3), Line(0,70,0,30,3) }).type == ShapeType::Unknown,
			"four isolated stubs do not establish a rectangle")) ++failures;

		// 前置过滤：在任何拟合之前否决，不产生任何模型假设。
		ShapeRecognitionContext screenPen;
		screenPen.inputClass = ShapeInputClass::ScreenPen;
		{
			// 一行连笔手写：高 90 DIP、宽 420 DIP 的锯齿，凸包够大，但大部分笔迹在凸包内部。
			CvStroke cursive;
			for (int i = 0; i <= 14; ++i)
				cursive.push_back({ 30.0f * static_cast<float>(i), (i % 2) ? 90.0f : 0.0f, 3.0f });
			ShapeRecognitionDiagnostics diagnostics;
			const auto evaluation = EvaluateSample({ cursive }, screenPen, &diagnostics);
			if (!Expect(evaluation.result.type == ShapeType::Unknown && evaluation.count == 0 &&
				diagnostics.rejectionReason == Reason::OffEdgeRatioTooHigh,
				"a row of handwriting is rejected before any fitting")) ++failures;
		}
		{
			// 凸包短边低于书写大小保护（屏幕笔桌面档 72 DIP）的小方块。
			ShapeRecognitionDiagnostics diagnostics;
			const auto evaluation = EvaluateSample({ HandDrawn(Closed({ { 0, 0 }, { 64, 0 }, { 64, 64 }, { 0, 64 } }), 0.5f, 3.0f) },
				screenPen, &diagnostics);
			if (!Expect(evaluation.result.type == ShapeType::Unknown && evaluation.count == 0 &&
				diagnostics.rejectionReason == Reason::ShapeTooSmall,
				"a shape whose hull is below the writing size is rejected before any fitting")) ++failures;
		}
		{
			// 尺寸判定以贴合最好的模型为准：一边一笔、四角各冲出 10 DIP 的 66×110 矩形，凸包 86×130 过了门槛，
			// 去掉出头后矩形短边 66 DIP 低于屏幕笔桌面档的 72 DIP。矩形只因太小被否决，整组不纠正。
			ShapeRecognitionDiagnostics diagnostics;
			const auto evaluation = EvaluateSample(EdgeStrokes({ { 0, 0 }, { 66, 0 }, { 66, 110 }, { 0, 110 } }, 0.5f, -10.0f, 3.0f),
				screenPen, &diagnostics);
			if (!Expect(evaluation.result.type == ShapeType::Unknown && evaluation.vetoed &&
				diagnostics.rejectionReason == Reason::ShapeTooSmall && evaluation.count > 0,
				"when the best-fitting model is only too small, no other model replaces it")) ++failures;
		}
		{
			// 笔画在角上冲出头（短边的 20%）的矩形不被贴边比例过滤误伤。
			const auto overshoot = EvaluateSample(EdgeStrokes({ { 0, 0 }, { 300, 0 }, { 300, 120 }, { 0, 120 } }, 2.0f, -24.0f), screenPen);
			if (!Expect(overshoot.result.type == ShapeType::AxisAlignedRectangle,
				"a rectangle whose strokes overshoot the corners passes the off-hull filter")) ++failures;
		}
		{
			// 实测（2026-12-09 20:46 日志第 134、137、141、146 次抬笔）：想画圆，却被纠正成斜矩形、四边形、正六边形、正五边形。
			// 前两个起笔带回钩，椭圆只因尾巴或缺口被否决，多边形靠角区吸收了回钩；后两个画得不圆，“角”是圆弧。
			// 宁可不纠正，也不能纠正成错误的图形：整组否决、保留原稿。点列取自日志（DIP），按每笔约 120 点抽样。
			const std::vector<CvStroke> circles = {
				{ { 512.1f, 435.7f, 1.3f }, { 512.1f, 435.8f, 1.3f }, { 512.2f, 435.9f, 1.3f }, { 512.5f, 436.2f, 1.3f }, { 513.0f, 436.6f, 1.3f }, { 513.8f, 437.4f, 1.4f }, { 515.0f, 438.4f, 1.4f }, { 516.4f, 439.6f, 1.4f }, { 518.0f, 441.0f, 1.5f }, { 520.2f, 442.9f, 1.5f }, { 523.2f, 445.3f, 1.5f }, { 526.6f, 447.9f, 1.6f }, { 530.1f, 450.6f, 1.6f }, { 533.5f, 453.3f, 1.7f }, { 537.8f, 456.4f, 1.7f }, { 542.0f, 459.3f, 1.8f }, { 546.1f, 462.0f, 1.8f }, { 550.3f, 464.8f, 1.9f }, { 554.3f, 467.3f, 1.9f }, { 558.3f, 469.6f, 1.9f }, { 561.9f, 471.7f, 2.0f }, { 565.5f, 473.5f, 2.0f }, { 569.0f, 475.1f, 2.0f }, { 571.9f, 476.4f, 2.0f }, { 575.0f, 477.5f, 2.0f }, { 578.7f, 478.7f, 1.9f }, { 582.6f, 479.8f, 1.9f }, { 586.7f, 480.6f, 1.9f }, { 590.1f, 481.1f, 1.8f }, { 593.7f, 481.5f, 1.8f }, { 597.6f, 481.7f, 1.8f }, { 601.4f, 481.8f, 1.7f }, { 605.4f, 481.6f, 1.7f }, { 609.4f, 481.1f, 1.6f }, { 613.6f, 480.4f, 1.6f }, { 617.3f, 479.6f, 1.6f }, { 620.6f, 478.6f, 1.6f }, { 623.6f, 477.6f, 1.7f }, { 626.4f, 476.4f, 1.7f }, { 629.6f, 474.8f, 1.8f }, { 632.8f, 472.9f, 1.8f }, { 635.8f, 470.9f, 1.8f }, { 638.5f, 468.8f, 1.9f }, { 641.2f, 466.6f, 1.9f }, { 644.1f, 463.8f, 2.0f }, { 646.8f, 461.0f, 2.0f }, { 649.2f, 458.0f, 2.0f }, { 651.4f, 455.2f, 2.0f }, { 653.4f, 452.5f, 2.0f }, { 655.8f, 448.6f, 2.0f }, { 658.1f, 444.8f, 2.0f }, { 660.0f, 441.1f, 2.0f }, { 661.8f, 437.4f, 2.1f }, { 663.5f, 433.7f, 2.1f }, { 665.2f, 429.3f, 2.1f }, { 666.8f, 424.7f, 2.1f }, { 668.2f, 419.9f, 2.2f }, { 669.5f, 414.9f, 2.2f }, { 670.6f, 409.9f, 2.3f }, { 671.5f, 404.8f, 2.3f }, { 672.1f, 399.9f, 2.3f }, { 672.7f, 394.8f, 2.4f }, { 673.0f, 389.5f, 2.4f }, { 673.1f, 384.6f, 2.5f }, { 673.0f, 379.9f, 2.5f }, { 672.8f, 375.6f, 2.6f }, { 672.4f, 371.5f, 2.6f }, { 671.8f, 367.7f, 2.6f }, { 670.9f, 363.0f, 2.7f }, { 669.6f, 358.6f, 2.7f }, { 668.2f, 354.4f, 2.7f }, { 666.5f, 350.4f, 2.8f }, { 664.7f, 346.6f, 2.8f }, { 662.7f, 343.0f, 2.8f }, { 660.3f, 339.1f, 2.8f }, { 657.8f, 335.5f, 2.8f }, { 655.1f, 332.1f, 2.8f }, { 652.0f, 328.4f, 2.8f }, { 648.7f, 324.9f, 2.8f }, { 645.4f, 321.6f, 2.8f }, { 641.9f, 318.4f, 2.7f }, { 638.2f, 315.2f, 2.7f }, { 634.3f, 312.2f, 2.7f }, { 630.5f, 309.5f, 2.6f }, { 626.3f, 306.8f, 2.6f }, { 621.8f, 304.1f, 2.6f }, { 617.5f, 301.8f, 2.6f }, { 613.1f, 299.7f, 2.6f }, { 608.7f, 297.9f, 2.6f }, { 604.1f, 296.2f, 2.6f }, { 599.4f, 294.9f, 2.6f }, { 594.6f, 293.8f, 2.6f }, { 589.5f, 292.9f, 2.7f }, { 584.6f, 292.4f, 2.7f }, { 579.9f, 292.1f, 2.7f }, { 575.6f, 292.2f, 2.7f }, { 571.3f, 292.5f, 2.7f }, { 567.0f, 293.0f, 2.7f }, { 562.2f, 294.0f, 2.7f }, { 556.9f, 295.6f, 2.7f }, { 551.9f, 297.4f, 2.6f }, { 546.8f, 299.7f, 2.6f }, { 541.6f, 302.6f, 2.6f }, { 536.5f, 306.0f, 2.7f }, { 531.1f, 310.0f, 2.7f }, { 525.6f, 314.8f, 2.7f }, { 520.8f, 319.4f, 2.8f }, { 516.4f, 324.2f, 2.8f }, { 512.5f, 328.8f, 2.8f }, { 508.8f, 333.8f, 2.9f }, { 505.2f, 339.1f, 2.9f }, { 501.2f, 346.0f, 2.9f }, { 497.8f, 352.5f, 2.9f }, { 495.0f, 358.8f, 2.9f }, { 492.1f, 366.6f, 2.9f }, { 489.8f, 374.1f, 2.9f }, { 488.0f, 381.2f, 2.8f }, { 486.5f, 390.0f, 2.7f }, { 485.4f, 398.9f, 2.5f }, { 484.9f, 407.5f, 2.4f }, { 484.9f, 415.7f, 2.2f }, { 485.3f, 423.5f, 2.1f }, { 486.1f, 430.4f, 2.0f }, { 487.0f, 436.5f, 1.9f }, { 488.6f, 443.6f, 1.8f }, { 490.8f, 450.5f, 1.7f }, { 493.0f, 456.0f, 1.7f }, { 493.5f, 456.8f, 1.7f } },
				{ { 985.1f, 252.7f, 1.0f }, { 985.1f, 252.7f, 1.0f }, { 985.0f, 253.0f, 1.0f }, { 985.0f, 253.3f, 1.0f }, { 985.0f, 253.8f, 1.0f }, { 984.9f, 254.4f, 1.0f }, { 984.9f, 255.3f, 1.0f }, { 984.8f, 256.6f, 1.1f }, { 984.8f, 258.5f, 1.1f }, { 984.7f, 260.8f, 1.1f }, { 984.7f, 263.6f, 1.1f }, { 984.6f, 267.3f, 1.2f }, { 984.7f, 271.3f, 1.2f }, { 984.8f, 275.9f, 1.3f }, { 985.1f, 280.9f, 1.3f }, { 985.4f, 285.5f, 1.4f }, { 985.9f, 290.1f, 1.4f }, { 986.5f, 294.8f, 1.5f }, { 987.1f, 299.2f, 1.5f }, { 988.0f, 303.9f, 1.5f }, { 988.9f, 308.7f, 1.6f }, { 989.9f, 313.1f, 1.6f }, { 991.0f, 317.4f, 1.7f }, { 992.2f, 321.4f, 1.7f }, { 993.4f, 325.3f, 1.7f }, { 994.6f, 328.9f, 1.8f }, { 995.9f, 332.3f, 1.8f }, { 997.5f, 336.0f, 1.9f }, { 999.5f, 340.1f, 1.9f }, { 1001.4f, 343.6f, 2.0f }, { 1003.6f, 347.2f, 2.0f }, { 1006.1f, 350.7f, 2.0f }, { 1008.5f, 353.8f, 2.1f }, { 1011.1f, 356.8f, 2.1f }, { 1013.9f, 359.8f, 2.2f }, { 1016.7f, 362.4f, 2.2f }, { 1019.6f, 364.6f, 2.3f }, { 1022.3f, 366.6f, 2.3f }, { 1025.6f, 368.6f, 2.4f }, { 1029.0f, 370.3f, 2.4f }, { 1032.4f, 371.7f, 2.4f }, { 1035.8f, 372.9f, 2.4f }, { 1038.9f, 373.8f, 2.4f }, { 1042.2f, 374.5f, 2.4f }, { 1045.8f, 375.0f, 2.4f }, { 1048.8f, 375.3f, 2.4f }, { 1052.0f, 375.5f, 2.4f }, { 1054.8f, 375.6f, 2.5f }, { 1057.8f, 375.5f, 2.5f }, { 1061.0f, 375.4f, 2.5f }, { 1064.2f, 375.2f, 2.5f }, { 1067.4f, 374.9f, 2.5f }, { 1071.5f, 374.3f, 2.5f }, { 1075.4f, 373.6f, 2.5f }, { 1078.9f, 372.8f, 2.5f }, { 1082.3f, 371.9f, 2.5f }, { 1085.6f, 370.9f, 2.6f }, { 1088.8f, 369.8f, 2.6f }, { 1092.1f, 368.5f, 2.6f }, { 1095.0f, 367.2f, 2.7f }, { 1097.5f, 365.9f, 2.7f }, { 1100.2f, 364.4f, 2.7f }, { 1102.9f, 362.7f, 2.7f }, { 1105.3f, 361.0f, 2.8f }, { 1107.7f, 359.2f, 2.8f }, { 1109.8f, 357.4f, 2.8f }, { 1112.1f, 355.2f, 2.9f }, { 1114.5f, 352.5f, 2.9f }, { 1116.4f, 350.0f, 3.0f }, { 1118.2f, 347.4f, 3.0f }, { 1119.8f, 344.7f, 3.0f }, { 1121.2f, 341.9f, 3.0f }, { 1122.4f, 339.0f, 3.1f }, { 1123.4f, 335.8f, 3.1f }, { 1124.3f, 332.5f, 3.1f }, { 1124.9f, 329.4f, 3.1f }, { 1125.4f, 326.6f, 3.1f }, { 1125.7f, 323.6f, 3.1f }, { 1125.9f, 320.4f, 3.1f }, { 1126.0f, 316.3f, 3.1f }, { 1125.9f, 312.5f, 3.2f }, { 1125.7f, 309.0f, 3.2f }, { 1125.4f, 305.6f, 3.2f }, { 1125.0f, 302.2f, 3.2f }, { 1124.5f, 298.8f, 3.2f }, { 1123.9f, 295.3f, 3.2f }, { 1123.1f, 291.7f, 3.3f }, { 1122.2f, 288.2f, 3.3f }, { 1121.1f, 284.7f, 3.3f }, { 1119.7f, 280.9f, 3.3f }, { 1118.0f, 277.1f, 3.3f }, { 1116.1f, 273.4f, 3.3f }, { 1114.0f, 269.8f, 3.3f }, { 1111.6f, 266.2f, 3.3f }, { 1109.1f, 262.8f, 3.3f }, { 1106.2f, 259.5f, 3.3f }, { 1103.3f, 256.4f, 3.3f }, { 1100.5f, 253.6f, 3.3f }, { 1097.3f, 250.6f, 3.3f }, { 1093.9f, 247.7f, 3.3f }, { 1090.5f, 244.8f, 3.3f }, { 1086.6f, 241.6f, 3.3f }, { 1082.6f, 238.5f, 3.3f }, { 1078.8f, 235.5f, 3.3f }, { 1074.7f, 232.4f, 3.3f }, { 1070.6f, 229.4f, 3.3f }, { 1066.5f, 226.5f, 3.3f }, { 1062.4f, 223.9f, 3.3f }, { 1058.7f, 221.5f, 3.3f }, { 1054.8f, 219.2f, 3.3f }, { 1050.7f, 217.1f, 3.3f }, { 1047.0f, 215.3f, 3.3f }, { 1043.2f, 213.6f, 3.3f }, { 1039.3f, 212.2f, 3.3f }, { 1035.3f, 211.0f, 3.3f }, { 1031.5f, 210.1f, 3.3f }, { 1027.8f, 209.4f, 3.3f }, { 1024.2f, 209.0f, 3.3f }, { 1020.5f, 208.8f, 3.3f }, { 1016.9f, 208.8f, 3.3f }, { 1013.3f, 209.0f, 3.3f }, { 1009.6f, 209.4f, 3.3f }, { 1005.8f, 210.0f, 3.3f }, { 1002.5f, 210.6f, 3.3f }, { 999.0f, 211.3f, 3.3f }, { 995.5f, 212.2f, 3.3f }, { 992.1f, 213.2f, 3.3f }, { 989.1f, 214.2f, 3.3f }, { 986.4f, 215.1f, 3.3f }, { 983.6f, 216.1f, 3.3f }, { 981.1f, 217.1f, 3.3f }, { 978.9f, 218.1f, 3.3f }, { 976.7f, 219.2f, 3.3f }, { 974.7f, 220.3f, 3.2f }, { 972.9f, 221.4f, 3.2f }, { 971.2f, 222.6f, 3.2f }, { 969.8f, 223.7f, 3.2f }, { 968.5f, 224.8f, 3.2f }, { 967.3f, 226.0f, 3.2f }, { 966.1f, 227.3f, 3.2f }, { 965.1f, 228.7f, 3.2f }, { 964.2f, 230.1f, 3.3f }, { 963.5f, 231.5f, 3.3f }, { 962.8f, 233.0f, 3.3f }, { 962.4f, 234.4f, 3.3f }, { 962.1f, 235.6f, 3.3f }, { 961.8f, 237.1f, 3.3f }, { 961.7f, 238.6f, 3.3f }, { 961.6f, 240.1f, 3.3f }, { 961.6f, 241.5f, 3.4f }, { 961.7f, 242.9f, 3.4f }, { 961.9f, 244.3f, 3.4f }, { 962.1f, 245.5f, 3.4f }, { 962.3f, 246.9f, 3.4f }, { 962.7f, 248.2f, 3.4f }, { 963.2f, 249.6f, 3.4f }, { 963.7f, 250.8f, 3.4f }, { 964.2f, 251.9f, 3.4f }, { 964.8f, 252.9f, 3.4f }, { 965.5f, 253.9f, 3.4f }, { 966.2f, 254.9f, 3.4f }, { 967.0f, 255.8f, 3.4f }, { 967.7f, 256.6f, 3.4f }, { 968.5f, 257.3f, 3.3f }, { 969.2f, 258.0f, 3.3f }, { 969.9f, 258.6f, 3.2f }, { 970.5f, 259.2f, 3.1f }, { 971.1f, 259.7f, 2.9f }, { 971.7f, 260.2f, 2.8f }, { 972.3f, 260.6f, 2.7f }, { 973.0f, 261.2f, 2.6f }, { 973.7f, 261.7f, 2.4f }, { 974.3f, 262.1f, 2.3f }, { 974.9f, 262.5f, 2.2f }, { 975.6f, 263.0f, 2.1f }, { 976.3f, 263.4f, 2.0f }, { 976.7f, 263.5f, 2.0f } },
				{ { 416.8f, 564.8f, 1.3f }, { 416.8f, 564.8f, 1.3f }, { 416.7f, 564.9f, 1.4f }, { 416.5f, 565.0f, 1.4f }, { 416.1f, 565.4f, 1.5f }, { 415.7f, 566.1f, 1.6f }, { 415.3f, 567.1f, 1.7f }, { 414.9f, 568.3f, 1.8f }, { 414.7f, 569.9f, 1.9f }, { 414.6f, 572.0f, 2.0f }, { 414.6f, 574.3f, 2.1f }, { 414.6f, 576.8f, 2.2f }, { 414.7f, 579.1f, 2.3f }, { 414.8f, 581.0f, 2.3f }, { 415.1f, 582.9f, 2.4f }, { 415.4f, 584.6f, 2.5f }, { 416.0f, 586.7f, 2.6f }, { 416.8f, 588.7f, 2.7f }, { 417.6f, 590.7f, 2.7f }, { 418.6f, 592.8f, 2.7f }, { 419.5f, 594.8f, 2.7f }, { 420.7f, 597.0f, 2.6f }, { 421.7f, 598.9f, 2.6f }, { 422.7f, 600.6f, 2.6f }, { 423.8f, 602.0f, 2.6f }, { 424.8f, 603.2f, 2.6f }, { 426.1f, 604.3f, 2.6f }, { 427.3f, 605.3f, 2.6f }, { 428.4f, 606.1f, 2.6f }, { 429.9f, 607.0f, 2.6f }, { 431.3f, 607.9f, 2.6f }, { 432.8f, 608.8f, 2.6f }, { 434.2f, 609.7f, 2.6f }, { 435.7f, 610.6f, 2.6f }, { 437.0f, 611.4f, 2.6f }, { 438.3f, 612.2f, 2.6f }, { 439.6f, 612.8f, 2.6f }, { 440.9f, 613.5f, 2.6f }, { 442.3f, 614.1f, 2.6f }, { 443.9f, 614.7f, 2.6f }, { 445.9f, 615.2f, 2.6f }, { 447.9f, 615.5f, 2.6f }, { 449.9f, 615.7f, 2.6f }, { 452.1f, 615.8f, 2.6f }, { 453.8f, 615.8f, 2.6f }, { 456.1f, 615.7f, 2.6f }, { 458.2f, 615.6f, 2.6f }, { 460.5f, 615.5f, 2.6f }, { 462.8f, 615.4f, 2.6f }, { 465.0f, 615.4f, 2.6f }, { 467.1f, 615.4f, 2.6f }, { 469.3f, 615.5f, 2.6f }, { 471.2f, 615.6f, 2.7f }, { 473.3f, 615.7f, 2.7f }, { 475.2f, 615.9f, 2.7f }, { 476.8f, 615.9f, 2.7f }, { 478.8f, 615.7f, 2.8f }, { 480.7f, 615.3f, 2.8f }, { 482.5f, 614.9f, 2.8f }, { 484.5f, 614.2f, 2.8f }, { 486.6f, 613.4f, 2.8f }, { 488.8f, 612.5f, 2.8f }, { 491.3f, 611.4f, 2.8f }, { 493.5f, 610.2f, 2.8f }, { 495.7f, 608.8f, 2.8f }, { 497.6f, 607.3f, 2.8f }, { 499.2f, 605.7f, 2.8f }, { 500.7f, 603.7f, 2.8f }, { 502.3f, 601.0f, 2.8f }, { 503.8f, 598.3f, 2.8f }, { 505.2f, 595.4f, 2.8f }, { 506.3f, 592.9f, 2.9f }, { 507.3f, 590.2f, 2.9f }, { 508.1f, 587.6f, 2.9f }, { 508.6f, 585.1f, 2.9f }, { 508.9f, 582.4f, 2.9f }, { 509.0f, 579.6f, 2.9f }, { 508.8f, 577.0f, 3.0f }, { 508.4f, 574.4f, 3.0f }, { 507.6f, 571.7f, 3.0f }, { 506.7f, 569.2f, 3.0f }, { 505.6f, 566.6f, 3.1f }, { 504.4f, 564.1f, 3.1f }, { 502.9f, 561.4f, 3.2f }, { 501.4f, 558.8f, 3.2f }, { 499.8f, 556.3f, 3.1f }, { 497.9f, 554.0f, 3.2f }, { 495.9f, 551.9f, 3.2f }, { 493.7f, 550.0f, 3.1f }, { 491.6f, 548.4f, 3.2f }, { 489.2f, 546.7f, 3.2f }, { 486.9f, 544.9f, 3.1f }, { 484.6f, 543.1f, 3.2f }, { 482.8f, 541.7f, 3.2f }, { 481.0f, 540.3f, 3.2f }, { 479.4f, 539.0f, 3.2f }, { 477.5f, 537.7f, 3.2f }, { 475.9f, 536.7f, 3.2f }, { 474.7f, 536.1f, 3.2f }, { 473.3f, 535.7f, 3.2f }, { 471.0f, 535.4f, 3.2f }, { 468.2f, 535.2f, 3.2f }, { 465.0f, 535.2f, 3.2f }, { 462.3f, 535.3f, 3.2f }, { 459.9f, 535.6f, 3.2f }, { 457.4f, 536.0f, 3.2f }, { 454.9f, 536.5f, 3.2f }, { 452.4f, 536.9f, 3.2f }, { 450.1f, 537.3f, 3.2f }, { 447.6f, 537.8f, 3.2f }, { 445.4f, 538.3f, 3.2f }, { 443.4f, 538.9f, 3.2f }, { 441.4f, 539.6f, 3.2f }, { 440.0f, 540.3f, 3.2f }, { 438.2f, 541.2f, 3.2f }, { 436.8f, 542.1f, 3.2f }, { 435.0f, 543.4f, 3.2f }, { 433.3f, 544.9f, 3.2f }, { 431.7f, 546.5f, 3.2f }, { 430.0f, 548.4f, 3.2f }, { 428.5f, 550.1f, 3.2f }, { 427.2f, 551.8f, 3.2f }, { 426.1f, 553.3f, 3.2f }, { 425.0f, 554.9f, 3.2f }, { 424.0f, 556.4f, 3.2f }, { 423.0f, 557.9f, 3.2f }, { 422.3f, 559.0f, 3.2f }, { 421.7f, 560.1f, 3.2f }, { 421.2f, 561.2f, 3.2f }, { 420.6f, 562.4f, 3.2f }, { 420.1f, 563.4f, 3.2f }, { 419.6f, 564.6f, 3.2f }, { 418.9f, 565.9f, 3.2f }, { 418.1f, 567.2f, 3.2f }, { 417.5f, 568.3f, 3.2f }, { 416.8f, 569.3f, 3.2f }, { 416.0f, 570.2f, 3.2f }, { 415.3f, 571.1f, 3.2f }, { 414.5f, 571.9f, 3.2f }, { 413.9f, 572.6f, 3.2f }, { 413.4f, 573.2f, 3.1f }, { 413.0f, 573.7f, 3.1f }, { 412.8f, 573.9f, 3.1f }, { 412.7f, 574.0f, 3.1f }, { 412.8f, 573.9f, 3.0f }, { 413.2f, 573.6f, 2.8f }, { 413.6f, 573.2f, 2.6f }, { 414.1f, 572.7f, 2.3f }, { 414.6f, 572.1f, 2.2f }, { 414.7f, 572.0f, 2.2f } },
				{ { 1235.1f, 406.0f, 1.8f }, { 1235.0f, 406.0f, 1.8f }, { 1234.8f, 406.0f, 1.8f }, { 1234.3f, 406.0f, 1.9f }, { 1233.4f, 406.1f, 2.0f }, { 1231.6f, 406.3f, 2.1f }, { 1229.2f, 406.9f, 2.1f }, { 1226.3f, 407.7f, 2.2f }, { 1223.3f, 408.9f, 2.3f }, { 1220.5f, 410.1f, 2.4f }, { 1218.1f, 411.4f, 2.5f }, { 1216.1f, 412.7f, 2.6f }, { 1213.9f, 414.5f, 2.7f }, { 1211.6f, 417.0f, 2.8f }, { 1209.5f, 420.0f, 2.8f }, { 1207.5f, 423.8f, 2.9f }, { 1205.8f, 427.8f, 3.0f }, { 1204.5f, 431.8f, 3.1f }, { 1203.4f, 435.8f, 3.1f }, { 1202.8f, 439.1f, 3.1f }, { 1202.4f, 442.3f, 3.1f }, { 1202.3f, 445.6f, 3.1f }, { 1202.5f, 449.2f, 3.1f }, { 1202.9f, 452.3f, 3.1f }, { 1203.8f, 455.8f, 3.1f }, { 1204.8f, 459.2f, 3.1f }, { 1206.2f, 462.7f, 3.1f }, { 1207.7f, 466.0f, 3.1f }, { 1209.2f, 469.2f, 3.0f }, { 1210.9f, 472.1f, 3.0f }, { 1212.4f, 474.6f, 3.0f }, { 1214.0f, 476.6f, 3.0f }, { 1216.1f, 478.9f, 3.0f }, { 1218.0f, 480.7f, 3.1f }, { 1219.9f, 482.1f, 3.2f }, { 1222.1f, 483.6f, 3.3f }, { 1224.8f, 485.2f, 3.3f }, { 1227.3f, 486.4f, 3.2f }, { 1229.6f, 487.3f, 3.1f }, { 1231.9f, 487.8f, 3.1f }, { 1234.7f, 487.7f, 3.1f }, { 1237.5f, 487.3f, 3.1f }, { 1240.5f, 486.7f, 3.1f }, { 1243.7f, 485.9f, 3.1f }, { 1246.6f, 484.9f, 3.1f }, { 1249.4f, 483.7f, 3.1f }, { 1252.0f, 482.2f, 3.0f }, { 1254.6f, 480.3f, 3.0f }, { 1257.4f, 477.9f, 3.0f }, { 1260.5f, 475.0f, 2.9f }, { 1263.4f, 472.0f, 2.8f }, { 1266.4f, 468.8f, 2.7f }, { 1269.4f, 465.8f, 2.6f }, { 1272.7f, 462.8f, 2.6f }, { 1276.0f, 460.2f, 2.6f }, { 1279.5f, 457.8f, 2.7f }, { 1282.4f, 455.7f, 2.7f }, { 1284.6f, 453.9f, 2.8f }, { 1286.0f, 451.9f, 2.9f }, { 1286.6f, 450.0f, 3.0f }, { 1286.4f, 447.7f, 3.1f }, { 1285.6f, 445.6f, 3.2f }, { 1284.2f, 443.2f, 3.3f }, { 1282.2f, 440.6f, 3.4f }, { 1279.8f, 437.9f, 3.4f }, { 1277.3f, 435.2f, 3.4f }, { 1274.6f, 432.5f, 3.4f }, { 1272.0f, 429.7f, 3.4f }, { 1269.5f, 426.9f, 3.4f }, { 1266.8f, 423.7f, 3.4f }, { 1264.2f, 420.5f, 3.4f }, { 1261.6f, 417.3f, 3.4f }, { 1259.0f, 414.2f, 3.4f }, { 1256.4f, 411.2f, 3.3f }, { 1254.5f, 409.1f, 3.3f }, { 1252.6f, 407.1f, 3.3f }, { 1250.9f, 405.3f, 3.3f }, { 1249.0f, 403.6f, 3.3f }, { 1247.5f, 402.3f, 3.3f }, { 1246.0f, 401.3f, 3.3f }, { 1244.9f, 400.7f, 3.3f }, { 1244.0f, 400.5f, 3.3f }, { 1243.2f, 400.5f, 3.3f }, { 1242.6f, 400.7f, 3.2f }, { 1242.1f, 401.1f, 3.2f }, { 1241.6f, 401.5f, 3.2f }, { 1241.0f, 402.0f, 3.2f }, { 1240.5f, 402.5f, 3.2f }, { 1240.0f, 403.1f, 3.2f }, { 1239.4f, 403.6f, 3.2f }, { 1239.0f, 404.1f, 3.2f }, { 1238.5f, 404.6f, 3.2f }, { 1238.1f, 405.1f, 3.2f }, { 1237.8f, 405.4f, 3.2f }, { 1237.6f, 405.6f, 3.2f }, { 1237.3f, 405.8f, 3.2f }, { 1237.2f, 405.8f, 3.2f }, { 1237.0f, 405.9f, 3.2f }, { 1237.0f, 405.9f, 3.2f }, { 1236.9f, 405.9f, 3.2f }, { 1236.8f, 405.9f, 3.2f }, { 1236.7f, 405.9f, 3.2f }, { 1236.5f, 405.8f, 3.2f }, { 1236.3f, 405.8f, 3.2f }, { 1236.1f, 405.7f, 3.2f }, { 1236.0f, 405.7f, 3.2f }, { 1235.9f, 405.7f, 3.2f }, { 1235.8f, 405.7f, 3.2f }, { 1235.7f, 405.7f, 3.2f }, { 1235.7f, 405.7f, 3.2f }, { 1235.7f, 405.6f, 3.2f }, { 1235.8f, 405.4f, 3.2f }, { 1235.9f, 405.2f, 3.2f }, { 1236.0f, 405.1f, 3.2f }, { 1236.0f, 404.9f, 3.2f }, { 1236.1f, 404.9f, 3.2f }, { 1236.1f, 404.8f, 3.2f }, { 1236.1f, 404.8f, 3.2f }, { 1236.1f, 404.9f, 3.2f }, { 1236.3f, 405.0f, 3.1f }, { 1236.5f, 405.3f, 3.1f }, { 1237.0f, 405.8f, 2.9f }, { 1237.0f, 405.8f, 2.9f } },
			};
			for (std::size_t i = 0; i < circles.size(); ++i)
			{
				const auto evaluation = EvaluateSample({ circles[i] }, screenPen);
				if (!Expect(evaluation.result.type == ShapeType::Unknown && evaluation.vetoed,
					"a badly drawn circle is left as ink instead of becoming a polygon"))
				{
					++failures;
					std::cerr << "  sample=" << i << '\n';
					DumpEvaluation({ circles[i] }, evaluation);
				}
			}
		}
		{
			// 矩形优先：左边向内斜了约 11° 的手绘矩形（对应 14:56 第 7 次抬笔）仍纠正成矩形，不让四边形以细小的领先顶替。
			const auto skewed = EvaluateSample({ HandDrawn(Closed({ { 36, 0 }, { 300, 0 }, { 300, 180 }, { 0, 180 } }), 1.5f) });
			if (!Expect(skewed.result.type == ShapeType::AxisAlignedRectangle || skewed.result.type == ShapeType::RotatedRectangle,
				"a hand-drawn rectangle with one skewed edge stays a rectangle"))
			{
				++failures;
				DumpEvaluation({ HandDrawn(Closed({ { 36, 0 }, { 300, 0 }, { 300, 180 }, { 0, 180 } }), 1.5f) }, skewed);
			}
		}
		return failures;
	}

	// 模型仲裁与输入健壮性（沿用的既有合同）。
	int RunModelSelectionTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;
		const auto rough = RoughRectangle();

		ShapeHypothesis rectangle;
		rectangle.eligible = rectangle.canCorrect = true; rectangle.quality = 0.94f;
		rectangle.toleranceDip = 6; rectangle.strokeCount = 4; rectangle.group = 4;
		rectangle.rejectionReason = ShapeRecognitionRejectReason::None;
		rectangle.outputType = ShapeType::AxisAlignedRectangle;
		rectangle.fittedCorners = { CvPoint{0,0,0},CvPoint{180,0,0},CvPoint{180,100,0},CvPoint{0,100,0} };
		// 自由四边形与直线只参与竞争，不能输出。
		auto quadrilateral = rectangle; quadrilateral.model = ShapeModelKind::Quadrilateral;
		quadrilateral.canCorrect = false; quadrilateral.outputType = ShapeType::Unknown; quadrilateral.quality = 0.82f;
		auto line = rectangle; line.model = ShapeModelKind::Line; line.closed = false; line.quality = 0.99f; line.group = 1;
		line.canCorrect = false; line.outputType = ShapeType::Unknown;
		std::array<ShapeHypothesis, 3> models = { rectangle,quadrilateral,line };
		for (int i = 0; i < 6; ++i)
		{
			const auto selected = SelectShapeHypothesis(models, {});
			if (!Expect(selected.rejectionReason == ShapeRecognitionRejectReason::None &&
				models[selected.index].model == ShapeModelKind::Rectangle,
				"model ordering and a final straight edge do not change the winner")) ++failures;
			std::rotate(models.begin(), models.begin() + 1, models.end());
			if (i == 2) std::reverse(models.begin(), models.end());
		}
		quadrilateral.quality = 0.90f;
		models = { rectangle,quadrilateral,line };
		if (!Expect(SelectShapeHypothesis(models, {}).rejectionReason == ShapeRecognitionRejectReason::AmbiguousModels,
			"close model scores reject automatic correction")) ++failures;
		quadrilateral.quality = 0.99f; models = { rectangle,quadrilateral,line };
		if (!Expect(SelectShapeHypothesis(models, {}).rejectionReason == ShapeRecognitionRejectReason::AmbiguousModels,
			"unsupported model cannot be filtered out before arbitration")) ++failures;
		rectangle.quality = 0.82f; models = { rectangle,quadrilateral,line };
		if (!Expect(SelectShapeHypothesis(models, {}).rejectionReason == ShapeRecognitionRejectReason::UnsupportedShape,
			"clear unsupported winner keeps original ink")) ++failures;
		rectangle.quality = 0.94f;
		auto duplicate = rectangle; duplicate.group = duplicate.strokeCount = 5; duplicate.quality = 0.93f;
		models = { rectangle,duplicate,line };
		auto selected = SelectShapeHypothesis(models, {});
		if (!Expect(selected.rejectionReason == ShapeRecognitionRejectReason::None && models[selected.index].strokeCount == 5,
			"equivalent suffixes include valid retracing")) ++failures;
		for (auto& corner : duplicate.fittedCorners) corner.x += 1000;
		models = { rectangle,duplicate,line };
		if (!Expect(SelectShapeHypothesis(models, {}).rejectionReason == ShapeRecognitionRejectReason::AmbiguousModels,
			"different plausible rectangle groups are ambiguous")) ++failures;

		auto anisotropic = rough;
		for (auto& stroke : anisotropic) for (auto& p : stroke) { p.x *= 2; p.y *= 1.25f; p.width *= std::sqrt(2.5f); }
		ShapeRecognitionContext context;
		context.dipPerPixelX = 0.5f; context.dipPerPixelY = 0.8f;
		if (!Expect(EvaluateSample(anisotropic, context).result.type == ShapeType::AxisAlignedRectangle,
			"XY display scales are applied independently")) ++failures;
		auto translated = rough;
		for (auto& stroke : translated) for (auto& p : stroke) { p.x += 1000000; p.y -= 1000000; }
		if (!Expect(RecognizesRectangle(translated), "local fitting is stable in a distant viewport")) ++failures;

		context = {}; context.physicalScaleTrusted = true;
		context.millimetersPerDipX = std::numeric_limits<float>::quiet_NaN(); context.millimetersPerDipY = 0.30f;
		ShapeRecognitionDiagnostics invalidPhysical;
		if (!Expect(EvaluateSample(rough,context,&invalidPhysical).result.type == ShapeType::AxisAlignedRectangle &&
			!invalidPhysical.context.physicalScaleTrusted && invalidPhysical.context.scaleFallbackReason == ShapeScaleFallbackReason::InvalidPhysicalScale,
			"invalid physical scale falls back to DIP")) ++failures;
		context = {}; context.dipPerPixelY = 0;
		if (!Expect(EvaluateSample(rough,context).result.type == ShapeType::Unknown,
			"invalid logical scale fails closed")) ++failures;
		auto invisible = RectangleSample(180,100);
		for (auto& p : invisible.back()) p.width = 0;
		if (!Expect(RecognizeShape(invisible).type == ShapeType::Unknown, "an invisible zero-width edge is not shape evidence")) ++failures;
		auto invalid = rough; invalid[0][0].x = std::numeric_limits<float>::quiet_NaN();
		if (!Expect(RecognizeShape(invalid).type == ShapeType::Unknown, "invalid source geometry fails closed")) ++failures;
		auto dense = RectangleSample(600,200);
		for (auto& stroke : dense)
		{
			const auto a = stroke.front(), b = stroke.back(); stroke.clear();
			for (int i = 0; i < 5000; ++i)
			{
				const float t = i / 4999.0f;
				stroke.push_back({a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,3});
			}
		}
		ShapeRecognitionDiagnostics budget;
		const auto started = std::chrono::steady_clock::now();
		if (!Expect(EvaluateSample(dense,{},&budget).result.type == ShapeType::AxisAlignedRectangle && budget.sampledPointCount <= 4096,
			"dense input remains within the shared sample budget")) ++failures;
		std::cout << "[Draw3ShapeRecognition] dense_sample_ms=" <<
			std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count() << '\n';

		Inkeys::CV::ShapeRecognitionDiagnostics acceptedDiagnostics;
		const Inkeys::CV::ShapeResult accepted = RecognizeShape(
			StandardRectangle(), &acceptedDiagnostics);
		if (!Expect(accepted.type == Inkeys::CV::ShapeType::AxisAlignedRectangle &&
			acceptedDiagnostics.accepted &&
			acceptedDiagnostics.failedConditionCount == 0 &&
			acceptedDiagnostics.strokes[0].sampledPoints.size() ==
				acceptedDiagnostics.strokes[0].sampledPointCount &&
			acceptedDiagnostics.rejectionReason ==
				Inkeys::CV::ShapeRecognitionRejectReason::None &&
			acceptedDiagnostics.sourcePointCount == 8 &&
			acceptedDiagnostics.sampledPointCount >= 4 &&
			acceptedDiagnostics.sampledPointCount <=
				acceptedDiagnostics.thresholds.maximumTotalSampledPoints &&
			acceptedDiagnostics.confidence >=
				acceptedDiagnostics.thresholds.minimumConfidence,
			"accepted sample exposes complete diagnostics")) ++failures;

		Inkeys::CV::ShapeRecognitionDiagnostics tinyDiagnostics;
		const Inkeys::CV::ShapeResult tiny = RecognizeShape({
			Line(0.0f, 0.0f, 20.0f, 0.0f), Line(20.0f, 0.0f, 20.0f, 20.0f),
			Line(20.0f, 20.0f, 0.0f, 20.0f), Line(0.0f, 20.0f, 0.0f, 0.0f) },
			&tinyDiagnostics);
		// 凸包已低于书写大小保护：在任何拟合之前否决，短边与门槛按凸包报告。
		if (!Expect(tiny.type == Inkeys::CV::ShapeType::Unknown &&
			!tinyDiagnostics.accepted &&
			tinyDiagnostics.rejectionReason ==
				Inkeys::CV::ShapeRecognitionRejectReason::ShapeTooSmall &&
			Near(tinyDiagnostics.shortSide, 20.0f, 0.01f) &&
			tinyDiagnostics.minimumShortSide == 56.0f &&
			tinyDiagnostics.thresholds.minimumShortSideWidthMultiple == 8.0f &&
			std::string_view(Inkeys::CV::ShapeRecognitionRejectReasonName(
				tinyDiagnostics.rejectionReason)) == "shape_too_small" &&
			tinyDiagnostics.failedConditionCount >= 1 && tinyDiagnostics.hypothesisCount == 0 &&
			Near(tinyDiagnostics.hullShortSideDip, 20.0f, 0.01f),
			"rejected sample exposes reason metric and threshold")) ++failures;
		return failures;
	}

	bool GeometryEquivalent(const Inkeys::CV::ShapeGeometry& a, const Inkeys::CV::ShapeGeometry& b,
		float scale, float epsilon)
	{
		bool ok = Near(a.center.x * scale, b.center.x, epsilon) && Near(a.center.y * scale, b.center.y, epsilon) &&
			Near(a.width * scale, b.width, epsilon) && Near(a.height * scale, b.height, epsilon) &&
			Near(a.radius * scale, b.radius, epsilon) && Near(a.rotation, b.rotation, 0.01f) &&
			a.sides == b.sides && a.square == b.square && a.circle == b.circle;
		for (std::size_t i = 0; i < a.triangle.size(); ++i)
			ok = ok && Near(a.triangle[i].x * scale, b.triangle[i].x, epsilon) &&
				Near(a.triangle[i].y * scale, b.triangle[i].y, epsilon);
		return ok;
	}

	// D11、D12：参数分档与 DPI 等价。
	int RunParameterProfileTests()
	{
		using namespace Inkeys::CV;
		int failures = 0;

		// 间接输入：默认值，且不受物理标尺与面板尺寸影响。
		const ShapeRecognitionThresholds base = ResolveShapeRecognitionThresholds({});
		ShapeRecognitionContext indirect;
		indirect.physicalScaleTrusted = true;
		indirect.millimetersPerDipX = indirect.millimetersPerDipY = 0.5f;
		indirect.surfaceLongEdgeMillimeters = 1900.0f;
		const ShapeRecognitionThresholds indirectPhysical = ResolveShapeRecognitionThresholds(indirect);
		if (!Expect(base.inputClass == ShapeInputClass::Indirect && base.minimumShortSideDip == 56.0f &&
			base.minimumEdgeBandDip == 6.0f && base.maximumEdgeBandDip == 20.0f &&
			Near(base.minimumConfidence, 0.70f, 1e-6f) && Near(base.minimumModelMargin, 0.06f, 1e-6f) &&
			!indirectPhysical.physicalScaleApplied &&
			indirectPhysical.minimumShortSideDip == base.minimumShortSideDip &&
			indirectPhysical.minimumEdgeBandDip == base.minimumEdgeBandDip &&
			indirectPhysical.maximumEdgeBandDip == base.maximumEdgeBandDip &&
			indirectPhysical.maximumEdgeBandShortSideRatio == base.maximumEdgeBandShortSideRatio &&
			indirectPhysical.minimumConfidence == base.minimumConfidence,
			"D11 indirect input uses the default profile and ignores the physical scale")) ++failures;

		// 桌面绘制：屏幕笔 72/10 DIP、手指 80/12 DIP，不受物理标尺影响。
		ShapeRecognitionContext pen;
		pen.inputClass = ShapeInputClass::ScreenPen;
		pen.physicalScaleTrusted = true;
		pen.millimetersPerDipX = pen.millimetersPerDipY = 0.2f;
		const ShapeRecognitionThresholds penDesktop = ResolveShapeRecognitionThresholds(pen);
		pen.physicalScaleTrusted = false;
		const ShapeRecognitionThresholds penDesktopNoScale = ResolveShapeRecognitionThresholds(pen);
		if (!Expect(penDesktop.inputClass == ShapeInputClass::ScreenPen && !penDesktop.physicalScaleApplied &&
			penDesktop.minimumShortSideDip == 72.0f && penDesktop.minimumEdgeBandDip == 10.0f &&
			penDesktopNoScale.minimumShortSideDip == 72.0f && penDesktopNoScale.minimumEdgeBandDip == 10.0f,
			"desktop mode screen pen uses 72/10 DIP regardless of the physical scale")) ++failures;
		ShapeRecognitionContext touch;
		touch.inputClass = ShapeInputClass::DirectTouch;
		touch.physicalScaleTrusted = true;
		touch.millimetersPerDipX = touch.millimetersPerDipY = 0.5f;
		touch.surfaceLongEdgeMillimeters = 1900.0f;
		const ShapeRecognitionThresholds touchDesktop = ResolveShapeRecognitionThresholds(touch);
		if (!Expect(touchDesktop.inputClass == ShapeInputClass::DirectTouch && !touchDesktop.physicalScaleApplied &&
			touchDesktop.minimumShortSideDip == 80.0f && touchDesktop.minimumEdgeBandDip == 12.0f,
			"desktop mode touch uses 80/12 DIP regardless of the panel size")) ++failures;
		ShapeRecognitionContext desktopMouse = indirect;
		desktopMouse.deviceMode = ShapeDeviceMode::LargeTouch;
		const ShapeRecognitionThresholds largeMouse = ResolveShapeRecognitionThresholds(desktopMouse);
		if (!Expect(largeMouse.minimumShortSideDip == 56.0f && largeMouse.minimumEdgeBandDip == 6.0f && !largeMouse.physicalScaleApplied,
			"large-touch mode mouse input keeps the 56/6 DIP profile")) ++failures;

		// 大屏触摸、EDID 可信：最小短边 20 mm + 130 mm×w、容差下限 3 mm + 3 mm×w；w 随长边 320→1200 mm 平滑增长，不低于 0.25。
		touch.deviceMode = ShapeDeviceMode::LargeTouch;
		touch.surfaceLongEdgeMillimeters = 1200.0f;
		const ShapeRecognitionThresholds largeTouch = ResolveShapeRecognitionThresholds(touch);
		ShapeRecognitionContext largePen = touch;
		largePen.inputClass = ShapeInputClass::ScreenPen;
		const ShapeRecognitionThresholds largePenThresholds = ResolveShapeRecognitionThresholds(largePen);
		touch.surfaceLongEdgeMillimeters = 280.0f;
		const ShapeRecognitionThresholds smallPanel = ResolveShapeRecognitionThresholds(touch);
		touch.surfaceLongEdgeMillimeters = 760.0f;
		const ShapeRecognitionThresholds middlePanel = ResolveShapeRecognitionThresholds(touch);
		if (!Expect(largeTouch.physicalScaleApplied &&
			Near(largeTouch.minimumShortSideDip * 0.5f, 150.0f, 0.5f) && Near(largeTouch.minimumEdgeBandDip * 0.5f, 6.0f, 0.1f) &&
			largePenThresholds.minimumShortSideDip == largeTouch.minimumShortSideDip &&
			largePenThresholds.minimumEdgeBandDip == largeTouch.minimumEdgeBandDip &&
			Near(smallPanel.minimumShortSideDip * 0.5f, 52.5f, 0.5f) &&
			Near(middlePanel.minimumShortSideDip * 0.5f, 20.0f + 130.0f * 0.5f, 0.5f),
			"large-touch mode with EDID scales from 52 mm to 150 mm, pen and touch alike")) ++failures;
		// 高密度大屏：150 mm 换算超过 480 DIP 也不截断。
		touch.surfaceLongEdgeMillimeters = 1900.0f;
		touch.millimetersPerDipX = touch.millimetersPerDipY = 0.25f;
		if (!Expect(Near(ResolveShapeRecognitionThresholds(touch).minimumShortSideDip, 600.0f, 0.5f),
			"large-touch mode does not cap the minimum size at 480 DIP")) ++failures;

		// 大屏触摸、EDID 不可信：按屏幕短边的 14% 与 0.55%；屏幕尺寸也未知时 151/6 DIP。
		touch.physicalScaleTrusted = false;
		touch.screenShortSideDip = 2160.0f;
		const ShapeRecognitionThresholds noEdid = ResolveShapeRecognitionThresholds(touch);
		touch.screenShortSideDip = 0.0f;
		const ShapeRecognitionThresholds unknownScreen = ResolveShapeRecognitionThresholds(touch);
		if (!Expect(!noEdid.physicalScaleApplied && Near(noEdid.minimumShortSideDip, 302.4f, 0.1f) &&
			Near(noEdid.minimumEdgeBandDip, 11.88f, 0.05f) &&
			unknownScreen.minimumShortSideDip == 151.0f && unknownScreen.minimumEdgeBandDip == 6.0f,
			"large-touch mode without EDID falls back to the screen size, not to the desktop profile")) ++failures;

		// D12：同一几何（含笔宽）放大 2 倍并按 2x DPI 识别，类型一致、几何按比例等价。
		const Path triangle = { { 130, 0 }, { 260, 200 }, { 0, 200 } };
		const Path rectangle = { { 0, 0 }, { 260, 0 }, { 260, 170 }, { 0, 170 } };
		struct ScaleCase
		{
			std::vector<CvStroke> strokes;
			std::string_view name;
		};
		const std::vector<ScaleCase> samples = {
			ScaleCase{ { HandDrawn(Closed(rectangle), 2.5f) },
				"D12 rectangle is equivalent at 1x and 2x DPI" },
			ScaleCase{ Rotated({ HandDrawn(Closed(rectangle), 2.5f) }, { 130, 85 }, 25.0f),
				"D12 tilted rectangle is equivalent at 1x and 2x DPI" },
			ScaleCase{ { EllipseArc({ 300, 300 }, 110, 110, 0, 20, 360, 1.6f) },
				"D12 circle is equivalent at 1x and 2x DPI" },
			ScaleCase{ { HandDrawn(Closed(triangle), 2.5f) },
				"D12 triangle is equivalent at 1x and 2x DPI" },
			ScaleCase{ { HandDrawn(Closed(RegularPolygonVertices({ 300, 300 }, 120, 6)), 2.0f) },
				"D12 hexagon is equivalent at 1x and 2x DPI" } };
		ShapeRecognitionContext doubled;
		doubled.dipPerPixelX = doubled.dipPerPixelY = 0.5f;
		for (const auto& [strokes, name] : samples)
		{
			const auto one = EvaluateSample(strokes);
			const auto scaled = ScaleStrokes(strokes, 2.0f);
			const auto two = EvaluateSample(scaled, doubled);
			if (!Expect(one.result.type != ShapeType::Unknown && one.result.type == two.result.type &&
				GeometryEquivalent(one.result.geometry, two.result.geometry, 2.0f, 0.5f), name))
			{
				++failures;
				DumpEvaluation(strokes, one);
				DumpEvaluation(scaled, two);
			}
		}

		// 沿用：粗糙矩形在分数缩放下等价；可信的物理标尺不改变间接输入的结果。
		const auto rough = RoughRectangle();
		for (float scale : { 1.0f, 1.25f, 1.5f, 2.0f })
		{
			const auto result = RecognizeShape(ScaleStrokes(rough, scale), nullptr, scale);
			if (!Expect(result.type == ShapeType::AxisAlignedRectangle,
				"rough rectangle is equivalent at fractional DPI")) ++failures;
		}
		ShapeRecognitionDiagnostics dpi1Diagnostics, dpi2Diagnostics;
		const ShapeResult dpi1 = RecognizeShape(rough, &dpi1Diagnostics, 1.0f);
		const ShapeResult dpi2 = RecognizeShape(ScaleStrokes(rough, 2.0f), &dpi2Diagnostics, 2.0f);
		if (!Expect(dpi1.type == ShapeType::AxisAlignedRectangle && dpi2.type == ShapeType::AxisAlignedRectangle &&
			std::abs(dpi1.rectangle.left - dpi2.rectangle.left / 2.0f) < 0.01f &&
			std::abs(dpi1Diagnostics.edgeBandDip - dpi2Diagnostics.edgeBandDip) < 0.01f &&
			dpi1Diagnostics.edgeBandDip >= dpi1Diagnostics.thresholds.minimumEdgeBandDip,
			"DPI-scaled recognition is DIP-equivalent")) ++failures;
		ShapeRecognitionContext physical;
		physical.physicalScaleTrusted = true;
		physical.millimetersPerDipX = 0.25f; physical.millimetersPerDipY = 0.30f;
		if (!Expect(EvaluateSample(rough, physical).result.type == ShapeType::AxisAlignedRectangle,
			"trusted physical prior retains a clear hand-drawn rectangle")) ++failures;
		return failures;
	}

	// D13：来源记录到识别上下文的解析。
	int RunRecognitionScaleTests()
	{
		using namespace Inkeys::Drawing::Draw3;
		using Inkeys::CV::ShapeInputClass;
		int failures = 0;
		SpeedEraser::DisplayScale display;
		display.monitor = 1; display.generation = 7;
		display.pixelWidth = 1920; display.pixelHeight = 1080;
		display.logicalOutputKnown = display.physicalAvailable = true;
		display.cmPerPixelX = display.cmPerPixelY = 0.025f;
		SpeedEraser::InputSource pen;
		pen.kind = SpeedEraser::SourceKind::IntegratedPen;
		pen.recognition = SpeedEraser::SourceRecognition::PointerCursor;
		pen.contextId = 2; pen.cursorId = 3; pen.generation = 4;
		pen.mappedMonitor = 1; pen.mappedWidth = 1920; pen.mappedHeight = 1080;
		const auto scale = CaptureShapeRecognitionScale(display,pen);
		const std::array<RenderItemId,2> ids = { RenderItemId{1,3},RenderItemId{2,3} };
		std::array<ShapeStrokeProvenance,2> provenance = { ShapeStrokeProvenance{ids[0],scale},ShapeStrokeProvenance{ids[1],scale} };
		const auto current = CaptureShapeRecognitionScale(display,{});
		if (!Expect(ResolveShapeRecognitionContext(current,provenance,ids).physicalScaleTrusted,
			"matching direct-input strokes enable EDID scale")) ++failures;
		if (!Expect(!ResolveShapeRecognitionContext(current,{provenance.data(),1},ids).physicalScaleTrusted,
			"loaded or missing provenance uses DIP")) ++failures;

		// 输入类别：捕获时按来源分类，解析时要求全部笔画一致。
		SpeedEraser::InputSource touch = pen;
		touch.kind = SpeedEraser::SourceKind::Touch;
		touch.cursorId = 9;
		SpeedEraser::InputSource mouse = pen;
		mouse.kind = SpeedEraser::SourceKind::Mouse;
		const auto touchScale = CaptureShapeRecognitionScale(display, touch);
		if (!Expect(scale.context.inputClass == ShapeInputClass::ScreenPen &&
			touchScale.context.inputClass == ShapeInputClass::DirectTouch &&
			CaptureShapeRecognitionScale(display, mouse).context.inputClass == ShapeInputClass::Indirect &&
			current.context.inputClass == ShapeInputClass::Indirect &&
			Near(touchScale.context.surfaceLongEdgeMillimeters, 480.0f, 0.5f),
			"D13 capture classifies the source and reports the panel long edge")) ++failures;
		if (!Expect(ResolveShapeRecognitionContext(current,provenance,ids).inputClass == ShapeInputClass::ScreenPen,
			"D13 strokes from one input class resolve to that class")) ++failures;
		std::array<ShapeStrokeProvenance,2> touchProvenance = {
			ShapeStrokeProvenance{ids[0],touchScale},ShapeStrokeProvenance{ids[1],touchScale} };
		if (!Expect(ResolveShapeRecognitionContext(current,touchProvenance,ids).inputClass == ShapeInputClass::DirectTouch,
			"D13 touch strokes resolve to the direct touch class")) ++failures;
		std::array<ShapeStrokeProvenance,2> mixedProvenance = {
			ShapeStrokeProvenance{ids[0],scale},ShapeStrokeProvenance{ids[1],touchScale} };
		if (!Expect(ResolveShapeRecognitionContext(current,mixedProvenance,ids).inputClass == ShapeInputClass::Indirect,
			"D13 mixed input classes fall back to the indirect profile")) ++failures;
		if (!Expect(ResolveShapeRecognitionContext(current,{provenance.data(),1},ids).inputClass == ShapeInputClass::Indirect,
			"D13 missing provenance falls back to the indirect profile")) ++failures;

		// 手指多笔：每次接触的代次、上下文与光标号本来就不同，物理标尺仍可信；只有来源种类变化才退回。
		provenance[1].scale.sourceGeneration++; provenance[1].scale.sourceContext++; provenance[1].scale.sourceCursor++;
		if (!Expect(ResolveShapeRecognitionContext(current,provenance,ids).physicalScaleTrusted,
			"D7 separate contacts of one source kind keep the physical scale")) ++failures;
		provenance[1].scale.sourceKind++;
		if (!Expect(!ResolveShapeRecognitionContext(current,provenance,ids).physicalScaleTrusted &&
			ResolveShapeRecognitionContext(current,provenance,ids).scaleFallbackReason == Inkeys::CV::ShapeScaleFallbackReason::SourceChanged,
			"mixed source kinds use DIP")) ++failures;
		{
			// 识别记录：手指多笔与单笔同档；上下文的设备模式与屏幕取最新一笔。
			std::array<RecognitionStroke, 2> fingers;
			for (std::size_t i = 0; i < fingers.size(); ++i)
			{
				fingers[i].hasProvenance = true;
				fingers[i].scale = touchScale;
				fingers[i].scale.sourceCursor = static_cast<std::uint32_t>(10 + i);
				fingers[i].scale.sourceGeneration = 20 + i;
				fingers[i].deviceMode = i == 0 ? Inkeys::CV::ShapeDeviceMode::Desktop : Inkeys::CV::ShapeDeviceMode::LargeTouch;
				fingers[i].screenShortSideDip = 1080.0f;
			}
			const RecognitionStroke* both[] = { &fingers[0], &fingers[1] };
			const RecognitionStroke* single[] = { &fingers[1] };
			const auto multi = ResolveRecognitionGroupContext(both);
			const auto one = ResolveRecognitionGroupContext(single);
			const auto multiThresholds = Inkeys::CV::ResolveShapeRecognitionThresholds(multi);
			const auto oneThresholds = Inkeys::CV::ResolveShapeRecognitionThresholds(one);
			if (!Expect(multi.physicalScaleTrusted && multi.inputClass == ShapeInputClass::DirectTouch &&
				multi.deviceMode == Inkeys::CV::ShapeDeviceMode::LargeTouch &&
				multiThresholds.minimumShortSideDip == oneThresholds.minimumShortSideDip &&
				multiThresholds.minimumEdgeBandDip == oneThresholds.minimumEdgeBandDip,
				"D7 a multi-stroke finger group resolves to the single-stroke tier")) ++failures;
		}
		provenance[1].scale = scale;
		display.generation++;
		if (!Expect(!ResolveShapeRecognitionContext(CaptureShapeRecognitionScale(display,{}),provenance,ids).physicalScaleTrusted,
			"changed display epoch cannot reuse old physical provenance")) ++failures;
		display.generation--;
		for (auto kind : { SpeedEraser::SourceKind::Mouse,SpeedEraser::SourceKind::ExternalPen,SpeedEraser::SourceKind::Unknown })
		{
			pen.kind = kind;
			if (!Expect(!CaptureShapeRecognitionScale(display,pen).context.physicalScaleTrusted,
				"indirect and unknown sources cannot use physical scale")) ++failures;
		}
		pen.kind = SpeedEraser::SourceKind::IntegratedPen;
		pen.mappedMonitor = 2;
		if (!Expect(!CaptureShapeRecognitionScale(display,pen).context.physicalScaleTrusted,
			"mismatched input mapping uses DIP")) ++failures;
		pen.mappedMonitor = 1; display.physicalAvailable = false;
		if (!Expect(!CaptureShapeRecognitionScale(display,pen).context.physicalScaleTrusted,
			"missing EDID scale uses DIP")) ++failures;
		display.physicalAvailable = true; display.dipPerPixelX = 0.5f; display.dipPerPixelY = 0.8f;
		const auto fractional = CaptureShapeRecognitionScale(display,pen);
		if (!Expect(std::abs(fractional.context.millimetersPerDipX - 0.5f) < 0.0001f &&
			std::abs(fractional.context.millimetersPerDipY - 0.3125f) < 0.0001f,
			"physical conversion respects separate XY DIP scales")) ++failures;
		return failures;
	}

	Inkeys::Drawing::Draw3::StrokeTileFootprint Footprint(int tileX)
	{
		using namespace Inkeys::Drawing::Draw3;
		return { { static_cast<float>(tileX * 256), 0.0f,
			static_cast<float>((tileX + 1) * 256), 128.0f },
			{ { tileX * 2, 0 } }, { { tileX, 0 } } };
	}

	int RunConditionalHistoryTests()
	{
		using namespace Inkeys::Drawing::Draw3;
		int failures = 0;
		CanvasRuntimeHistory history;
		const auto first = history.AppendStroke(0, Footprint(0));
		const auto second = history.AppendStroke(1, Footprint(1));
		if (!Expect(first.has_value() && second.has_value(), "history sources append"))
			return failures + 1;
		const std::array<RenderItemId, 2> sources = { *first, *second };
		if (!Expect(history.SetRenderOnlyWhenLatest(sources, true),
			"mark conditional sources")) ++failures;
		const auto correction = history.AppendStroke(2, Footprint(2));
		if (!Expect(correction.has_value(), "correction append")) return failures + 1;
		if (!Expect(!history.Find(*first)->visible && !history.Find(*second)->visible &&
			history.Find(*correction)->visible, "correction hides sources")) ++failures;
		if (!Expect(history.VisibleCompositionTiles({ -1.0f, -1.0f, 1024.0f, 256.0f }) ==
			std::vector<SignedTileCoordinate>{ { 2, 0 } },
			"correction tile visibility")) ++failures;
		if (!Expect(history.UndoLastVisible(*correction) &&
			history.Find(*first)->visible && history.Find(*second)->visible,
			"undo correction restores all sources")) ++failures;
		if (!Expect(history.VisibleCompositionTiles({ -1.0f, -1.0f, 1024.0f, 256.0f }) ==
			std::vector<SignedTileCoordinate>{ { 0, 0 }, { 1, 0 } },
			"undo restores source tile references")) ++failures;
		if (!Expect(history.UndoLastVisible(*second) && history.Find(*first)->visible &&
			!history.Find(*second)->active, "source undo remains per stroke")) ++failures;
		if (!Expect(history.RedoLastUndone(*second) && history.Find(*second)->visible,
			"source redo restores conditional tail")) ++failures;
		if (!Expect(history.RedoLastUndone(*correction) &&
			!history.Find(*first)->visible && !history.Find(*second)->visible,
			"correction redo hides sources")) ++failures;
		if (!Expect(history.VisibleCompositionTiles({ -1.0f, -1.0f, 1024.0f, 256.0f }) ==
			std::vector<SignedTileCoordinate>{ { 2, 0 } },
			"redo restores correction tile references")) ++failures;

		CanvasRuntimeHistory metadataResetHistory;
		const auto resetSource = metadataResetHistory.AppendStroke(0, Footprint(5));
		if (!resetSource || !metadataResetHistory.SetRenderOnlyWhenLatest(
			std::span<const RenderItemId>(&*resetSource, 1), true) ||
			!metadataResetHistory.AppendStroke(1, Footprint(6))) return failures + 1;
		if (!Expect(!metadataResetHistory.Find(*resetSource)->visible &&
			metadataResetHistory.SetRenderOnlyWhenLatest(
				std::span<const RenderItemId>(&*resetSource, 1), false) &&
			metadataResetHistory.Find(*resetSource)->active &&
			metadataResetHistory.Find(*resetSource)->visible,
			"clearing final conditional metadata restores active visibility")) ++failures;

		if (!Expect(history.UndoLastVisible(*correction), "undo before branching")) ++failures;
		const std::vector<RenderItemId> cleared = history.ClearLatestConditionalGroup();
		history.DiscardRedoBranch();
		const auto branch = history.AppendStroke(3, Footprint(3));
		if (!Expect(cleared.size() == 2 && branch.has_value() &&
			history.Find(*first)->visible && history.Find(*second)->visible &&
			!history.Find(*first)->renderOnlyWhenLatest && history.RedoDepth() == 0,
			"new branch solidifies restored sources")) ++failures;

		CanvasRuntimeHistory otherPage;
		const auto other = otherPage.AppendStroke(0, Footprint(4));
		if (!Expect(other.has_value() && otherPage.Find(*other)->visible &&
			history.Revision() != 0, "page histories remain isolated")) ++failures;
		return failures;
	}

	Inkeys::Drawing::Draw3::StoredInkStyle PenStyle()
	{
		return { Inkeys::Drawing::Draw3::StoredInkType::Pen, 0x123456u, 0.75f, 0 };
	}

	// 一页画布加运行时历史；Append 按落笔顺序追加普通笔画。
	struct CanvasFixture
	{
		Inkeys::Drawing::Draw3::InkPage page;
		Inkeys::Drawing::Draw3::InkCanvas* canvas = nullptr;
		Inkeys::Drawing::Draw3::CanvasRuntimeHistory history;
		std::vector<Inkeys::Drawing::Draw3::RenderItemId> items;

		static Inkeys::Drawing::Draw3::InkGuid Guid(std::uint8_t tag)
		{
			std::array<std::uint8_t, 16> bytes = {};
			bytes[0] = 0x5A;
			bytes[15] = tag;
			return Inkeys::Drawing::Draw3::InkGuid(bytes);
		}

		explicit CanvasFixture(std::uint8_t tag) : page(Guid(tag))
		{
			canvas = page.GetOrCreateCanvas(Inkeys::Drawing::Draw3::kDefaultDeviceKey);
		}

		bool Append(const CvStroke& input, Inkeys::Drawing::Draw3::StoredInkStyle style = PenStyle())
		{
			using namespace Inkeys::Drawing::Draw3;
			if (!canvas) return false;
			std::vector<StoredInkPoint> points;
			points.reserve(input.size());
			for (const CvPoint& point : input) points.push_back({ point.x, point.y, point.width });
			const auto index = canvas->AppendStroke(InkStroke(style, std::move(points)));
			const auto footprint = index ? BuildStrokeTileFootprint(canvas->Strokes()[*index]) : std::nullopt;
			if (!index || !footprint) return false;
			const auto id = history.AppendStroke(*index, *footprint);
			if (!id) return false;
			items.push_back(*id);
			return true;
		}

		bool AppendAll(const std::vector<CvStroke>& strokes, Inkeys::Drawing::Draw3::StoredInkStyle style = PenStyle())
		{
			for (const CvStroke& stroke : strokes)
				if (!Append(stroke, style)) return false;
			return true;
		}
	};

	void DumpDataset(const Inkeys::Drawing::Draw3::ShapeRecognitionDatasetDiagnostics& dataset)
	{
		using namespace Inkeys::Drawing::Draw3;
		std::cerr << "  lookback collected=" << dataset.collectedStrokeCount << " stop=" <<
			ShapeCandidateCollectionStopReasonName(dataset.collectionStopReason) <<
			" link_distance_px=" << dataset.linkDistancePx << " suffix_closed=[";
		for (std::size_t i = 0; i < dataset.suffixLooksClosed.size(); ++i)
			std::cerr << (i ? "," : "") << static_cast<int>(dataset.suffixLooksClosed[i]);
		std::cerr << "] evaluated=[";
		for (std::size_t i = 0; i < dataset.evaluatedSuffixes.size(); ++i)
			std::cerr << (i ? "," : "") << dataset.evaluatedSuffixes[i];
		std::cerr << "] attempts=" << dataset.attempts.size() << " accepted=" << dataset.accepted <<
			" accepted_strokes=" << dataset.acceptedStrokeCount <<
			" accepted_type=" << Inkeys::CV::ShapeTypeName(dataset.acceptedType) <<
			" selection=" << Inkeys::CV::ShapeRecognitionRejectReasonName(dataset.selectionReason) <<
			" margin=" << dataset.selectionMargin << '\n';
		for (const ShapeRecognitionAttemptDiagnostics& attempt : dataset.attempts)
		{
			std::cerr << "  attempt strokes=" << attempt.strokeCount << " outcome=" << static_cast<int>(attempt.outcome) <<
				" vision_reject=" << Inkeys::CV::ShapeRecognitionRejectReasonName(attempt.vision.rejectionReason) << '\n';
			for (std::size_t i = 0; i < attempt.vision.hypothesisCount; ++i) DumpHypothesis(attempt.vision.hypotheses[i]);
		}
	}

	// 生成修正计划并断言被替换的笔画数（0 表示不应产生计划）；被替换的必须是最近的若干笔。
	// 每个后缀至多完整评估一次（不再限 4 次）。
	std::optional<Inkeys::Drawing::Draw3::ShapeCorrectionPlan> CheckPlan(int& failures, const CanvasFixture& fixture,
		std::size_t expectedSources, std::string_view name,
		Inkeys::Drawing::Draw3::ShapeRecognitionDatasetDiagnostics* output = nullptr)
	{
		using namespace Inkeys::Drawing::Draw3;
		ShapeRecognitionDatasetDiagnostics dataset;
		auto plan = BuildShapeCorrectionPlan(*fixture.canvas, fixture.history, 1.0f, &dataset);
		bool ok = expectedSources == 0 ? !plan.has_value() :
			plan.has_value() && plan->sourceItems.size() == expectedSources && expectedSources <= fixture.items.size();
		if (ok && expectedSources != 0)
			ok = std::equal(plan->sourceItems.begin(), plan->sourceItems.end(),
				fixture.items.end() - static_cast<std::ptrdiff_t>(expectedSources));
		if (!Expect(ok, name))
		{
			++failures;
			std::cerr << "  plan=" << (plan ? "present" : "absent") << " sources=" << (plan ? plan->sourceItems.size() : 0) << '\n';
			DumpDataset(dataset);
		}
		// 完整评估不再限 4 次，但每个后缀至多评估一次。
		if (dataset.attempts.size() > dataset.collectedStrokeCount || dataset.evaluatedSuffixes.size() > dataset.collectedStrokeCount)
		{
			++failures;
			Expect(false, "each suffix is fully evaluated at most once");
			std::cerr << "  case=" << name << '\n';
			DumpDataset(dataset);
		}
		if (output) *output = std::move(dataset);
		return plan;
	}

	std::optional<draw3::shapes::PresetKind> ReplacementPreset(const Inkeys::Drawing::Draw3::ShapeCorrectionPlan& plan)
	{
		const auto& shape = plan.replacement.Shape();
		if (!shape || !shape->construction) return std::nullopt;
		return shape->construction->tool.preset;
	}

	// A6：三角形与四边形的子类。先看识别器给出的子类与规整后的几何，再看它们能构造成对应的图形对象。
	int RunVariantTests()
	{
		using namespace Inkeys::CV;
		using draw3::shapes::PresetKind;
		using draw3::shapes::PlanarConstraint;
		int failures = 0;
		const auto distance = [](const CvPoint& a, const CvPoint& b) { return std::hypot(a.x - b.x, a.y - b.y); };
		// 以 b 为顶点的夹角与 90° 的偏差，度。
		const auto offRight = [](const CvPoint& a, const CvPoint& b, const CvPoint& c)
		{
			const float ux = a.x - b.x, uy = a.y - b.y, vx = c.x - b.x, vy = c.y - b.y;
			return std::abs(90.0f - Degrees(std::acos((ux * vx + uy * vy) / (std::hypot(ux, uy) * std::hypot(vx, vy)))));
		};
		// 两条线段方向的夹角，度（不分正反）。
		const auto offParallel = [](const CvPoint& a, const CvPoint& b, const CvPoint& c, const CvPoint& d)
		{
			const float ux = b.x - a.x, uy = b.y - a.y, vx = d.x - c.x, vy = d.y - c.y;
			return Degrees(std::asin((std::min)(1.0f, std::abs(ux * vy - uy * vx) / (std::hypot(ux, uy) * std::hypot(vx, vy)))));
		};

		struct Case
		{
			std::string_view name;
			Path path;
			ShapeType type;
			ShapeVariant variant;
			PresetKind preset;
			PlanarConstraint constraint;
		};
		const float shear = 160.0f * std::tan(Radians(20.0f));
		const std::array<Case, 11> cases = { {
			{ "equilateral triangle", { { 150, 0 }, { 300, 260 }, { 0, 260 } },
				ShapeType::Triangle, ShapeVariant::EquilateralTriangle, PresetKind::Triangle, PlanarConstraint::Equilateral },
			{ "isosceles triangle", { { 130, 0 }, { 220, 220 }, { 40, 220 } },
				ShapeType::Triangle, ShapeVariant::IsoscelesTriangle, PresetKind::Triangle, PlanarConstraint::Isosceles },
			{ "right triangle", { { 0, 0 }, { 300, 200 }, { 0, 200 } },
				ShapeType::Triangle, ShapeVariant::RightTriangle, PresetKind::Triangle, PlanarConstraint::Free },
			{ "isosceles right triangle", { { 0, 0 }, { 220, 220 }, { 0, 220 } },
				ShapeType::Triangle, ShapeVariant::IsoscelesRightTriangle, PresetKind::Triangle, PlanarConstraint::Isosceles },
			{ "scalene triangle", { { 106, 30 }, { 290, 200 }, { 0, 200 } },
				ShapeType::Triangle, ShapeVariant::None, PresetKind::Triangle, PlanarConstraint::Free },
			{ "parallelogram", { { shear, 0 }, { shear + 240, 0 }, { 240, 160 }, { 0, 160 } },
				ShapeType::Quadrilateral, ShapeVariant::Parallelogram, PresetKind::Parallelogram, PlanarConstraint::Free },
			{ "rhombus", { { 150, 0 }, { 300, 90 }, { 150, 180 }, { 0, 90 } },
				ShapeType::Quadrilateral, ShapeVariant::Rhombus, PresetKind::Rhombus, PlanarConstraint::Free },
			{ "isosceles trapezoid", { { 50, 0 }, { 190, 0 }, { 240, 160 }, { 0, 160 } },
				ShapeType::Quadrilateral, ShapeVariant::IsoscelesTrapezoid, PresetKind::Trapezoid, PlanarConstraint::Isosceles },
			{ "right trapezoid", { { 0, 0 }, { 160, 0 }, { 260, 160 }, { 0, 160 } },
				ShapeType::Quadrilateral, ShapeVariant::RightTrapezoid, PresetKind::Trapezoid, PlanarConstraint::Free },
			{ "scalene trapezoid", { { 30, 0 }, { 170, 0 }, { 280, 160 }, { 0, 160 } },
				ShapeType::Quadrilateral, ShapeVariant::Trapezoid, PresetKind::Trapezoid, PlanarConstraint::Free },
			{ "general quadrilateral", { { 0, 30 }, { 200, 0 }, { 270, 170 }, { 10, 150 } },
				ShapeType::Quadrilateral, ShapeVariant::None, PresetKind::Polygon, PlanarConstraint::Free },
		} };
		std::uint8_t tag = 0x60;
		for (const Case& item : cases)
		{
			const std::vector<CvStroke> strokes = { HandDrawn(Closed(item.path), 2.0f) };
			const auto evaluation = EvaluateSample(strokes);
			const ShapeGeometry& g = evaluation.result.geometry;
			if (!Expect(evaluation.result.type == item.type && g.variant == item.variant, item.name))
			{
				++failures;
				std::cerr << "  variant=" << ShapeVariantName(g.variant) << '\n';
				DumpEvaluation(strokes, evaluation);
				continue;
			}
			// 规整后的几何满足该子类的约束。
			bool exact = true;
			const auto& tri = g.triangle;
			const auto& quad = g.quad;
			switch (item.variant)
			{
			case ShapeVariant::EquilateralTriangle:
				exact = Near(distance(tri[0], tri[1]), distance(tri[1], tri[2]), 0.05f) &&
					Near(distance(tri[1], tri[2]), distance(tri[2], tri[0]), 0.05f);
				break;
			case ShapeVariant::IsoscelesTriangle:
				exact = Near(distance(tri[0], tri[1]), distance(tri[0], tri[2]), 0.05f);
				break;
			case ShapeVariant::RightTriangle:
				exact = offRight(tri[1], tri[0], tri[2]) < 0.05f;
				break;
			case ShapeVariant::IsoscelesRightTriangle:
				exact = offRight(tri[1], tri[0], tri[2]) < 0.05f && Near(distance(tri[0], tri[1]), distance(tri[0], tri[2]), 0.05f);
				break;
			case ShapeVariant::Parallelogram:
				exact = offParallel(quad[0], quad[1], quad[3], quad[2]) < 0.05f && offParallel(quad[1], quad[2], quad[0], quad[3]) < 0.05f;
				break;
			case ShapeVariant::Rhombus:
				exact = Near(distance(quad[0], quad[1]), distance(quad[1], quad[2]), 0.05f) &&
					Near(distance(quad[1], quad[2]), distance(quad[2], quad[3]), 0.05f) &&
					Near(distance(quad[2], quad[3]), distance(quad[3], quad[0]), 0.05f);
				break;
			case ShapeVariant::IsoscelesTrapezoid:
				exact = offParallel(quad[0], quad[1], quad[3], quad[2]) < 0.05f &&
					Near(distance(quad[0], quad[3]), distance(quad[1], quad[2]), 0.05f);
				break;
			case ShapeVariant::RightTrapezoid:
				exact = offParallel(quad[0], quad[1], quad[3], quad[2]) < 0.05f &&
					(std::min)(offRight(quad[1], quad[0], quad[3]), offRight(quad[0], quad[1], quad[2])) < 0.05f;
				break;
			case ShapeVariant::Trapezoid:
				exact = offParallel(quad[0], quad[1], quad[3], quad[2]) < 0.05f;
				break;
			default:
				break;
			}
			CheckDetail(failures, exact, item.name, strokes, evaluation);

			// 同一笔迹走完整的修正计划，得到对应预设与约束的图形对象。
			CanvasFixture fixture(tag++);
			if (!Expect(fixture.AppendAll(strokes), "fixture: variant strokes append")) return failures + 1;
			const auto plan = CheckPlan(failures, fixture, 1, item.name);
			if (!plan) continue;
			const auto& shape = plan->replacement.Shape();
			if (!Expect(shape && shape->construction && shape->construction->tool.preset == item.preset &&
				shape->construction->tool.constraint == item.constraint, item.name))
			{
				++failures;
				continue;
			}
			// 图形对象的实际轮廓（局部顶点经对象变换）与识别器规整出的顶点逐个对得上：
			// 预设与约束都对、但对象转错了方向或镜像了的情况在这里暴露。
			const std::size_t count = item.type == ShapeType::Triangle ? 3 : 4;
			bool sameOutline = shape->geometry.vertices.size() == count;
			for (std::size_t i = 0; sameOutline && i < count; ++i)
			{
				const CvPoint& expected = item.type == ShapeType::Triangle ? tri[i] : quad[i];
				float nearest = (std::numeric_limits<float>::max)();
				for (const auto& local : shape->geometry.vertices)
				{
					const auto placed = draw3::shapes::ApplyTransform(shape->transform, local);
					nearest = (std::min)(nearest, std::hypot(placed.x - expected.x, placed.y - expected.y));
				}
				sameOutline = nearest <= 0.05f;
			}
			if (!Expect(sameOutline, item.name))
			{
				++failures;
				std::cerr << "  replacement outline differs from the recognised vertices: " << item.name << '\n';
			}
		}

		// 四个角都接近直角的四边形仍然是矩形：一条边倾斜 5°。
		const std::vector<CvStroke> nearRectangle = { HandDrawn(Closed({ { 0, 0 }, { 240, 0 }, { 240, 160 }, { 14, 160 } }), 2.0f) };
		CheckShape(failures, nearRectangle, ShapeType::AxisAlignedRectangle, "A6 quadrilateral with near-right angles stays a rectangle");
		return failures;
	}

	// E：回找（逐笔向前、无关即停、20 笔上限、完整评估次数上界）。
	int RunLookbackTests()
	{
		using namespace Inkeys::Drawing::Draw3;
		int failures = 0;
		const Path corners = { { 0, 0 }, { 260, 0 }, { 260, 170 }, { 0, 170 } };
		ShapeRecognitionDatasetDiagnostics dataset;

		// A5：一边一笔的八边形，回找超过旧的 6 笔上限。
		{
			CanvasFixture fixture(0x21);
			if (!Expect(fixture.AppendAll(EdgeStrokes(RegularPolygonVertices({ 400, 400 }, 120, 8), 1.5f)),
				"fixture: eight octagon sides append")) return failures + 1;
			// 八边形不再输出正多边形（会按圆处理或不纠正）；这里只核对 8 笔全部被收集。
			const auto plan = BuildShapeCorrectionPlan(*fixture.canvas, fixture.history, 1.0f, &dataset);
			if (!Expect(dataset.collectedStrokeCount == 8 &&
				(!plan || ReplacementPreset(*plan) != draw3::shapes::PresetKind::RegularPolygon),
				"A5 eight-stroke octagon is collected in full and is not turned into a regular polygon"))
			{
				++failures;
				DumpDataset(dataset);
			}
		}

		// E14：最新一笔（圆）与前一笔（矩形）相距很远。
		{
			CanvasFixture fixture(0x22);
			if (!Expect(fixture.Append(HandDrawn(Closed(corners), 2.5f)) &&
				fixture.Append(EllipseArc({ 1100, 700 }, 110, 110, 0, 20, 360, 1.6f)),
				"fixture: distant rectangle and circle append")) return failures + 1;
			const auto plan = CheckPlan(failures, fixture, 1, "E14 a distant earlier stroke is left out of the correction", &dataset);
			// 回找不再按几何提前结束：远处的旧图形会被收集，但它与圆不连通，只评估圆自己这一组。
			if (!Expect(dataset.collectedStrokeCount == 2 && dataset.evaluatedSuffixes == std::vector<std::size_t>{ 1 } &&
				dataset.attempts.size() <= 1,
				"E14 the distant stroke is never evaluated together with the circle"))
			{
				++failures;
				DumpDataset(dataset);
			}
			if (plan && !Expect(ReplacementPreset(*plan) == draw3::shapes::PresetKind::Circle,
				"E14 the latest circle is corrected on its own")) ++failures;
		}

		// E15：书写式的一串小笔画，12 条短横依次排开，相邻间隔 12 px。
		{
			CanvasFixture fixture(0x23);
			bool appended = true;
			for (int k = 0; k < 12; ++k)
			{
				const float x = 100.0f + 34.0f * static_cast<float>(k);
				const float y = 300.0f + (k % 2 ? 6.0f : -4.0f);
				appended = appended && fixture.Append(Line(x, y, x + 22.0f, y + 3.0f));
			}
			if (!Expect(appended, "fixture: writing-like dashes append")) return failures + 1;
			CheckPlan(failures, fixture, 0, "E15 a run of small writing strokes is not corrected", &dataset);
			if (!Expect(dataset.evaluatedSuffixes.empty() && dataset.attempts.empty(),
				"E15 writing strokes trigger no full evaluation"))
			{
				++failures;
				DumpDataset(dataset);
			}
		}

		// E16：同一矩形重描六遍，每个后缀都有闭合迹象；后台识别不再限 4 次，每个后缀各评估一次。
		{
			CanvasFixture fixture(0x24);
			bool appended = true;
			for (int k = 0; k < 6; ++k)
				appended = appended && fixture.Append(HandDrawn(Closed(corners), 1.5f + 0.4f * static_cast<float>(k)));
			if (!Expect(appended, "fixture: retraced rectangles append")) return failures + 1;
			ShapeRecognitionDatasetDiagnostics retraced;
			(void)BuildShapeCorrectionPlan(*fixture.canvas, fixture.history, 1.0f, &retraced);
			// 六个后缀都通过预检，全部各评估一次。
			if (!Expect(retraced.collectedStrokeCount == 6 &&
				retraced.suffixLooksClosed == std::vector<std::uint8_t>(6, 1) &&
				retraced.evaluatedSuffixes == std::vector<std::size_t>{ 1, 2, 3, 4, 5, 6 } &&
				retraced.attempts.size() == 6,
				"E16 every closed-looking suffix is fully evaluated exactly once"))
			{
				++failures;
				DumpDataset(retraced);
			}
		}

		// E17：四笔矩形的中间夹着远处的一条线。
		{
			CanvasFixture fixture(0x25);
			const auto edges = EdgeStrokes(corners, 2.5f);
			if (!Expect(fixture.Append(edges[0]) && fixture.Append(edges[1]) &&
				fixture.Append(Line(1200, 900, 1400, 950)) &&
				fixture.Append(edges[2]) && fixture.Append(edges[3]),
				"fixture: interrupted rectangle appends")) return failures + 1;
			CheckPlan(failures, fixture, 0, "E17 a rectangle interrupted by an unrelated stroke is not corrected", &dataset);
			// 回找按笔顺不再提前结束；夹着无关线的后缀都不连通，一个也不评估。
			if (!Expect(dataset.collectedStrokeCount == 5 && dataset.evaluatedSuffixes.empty(),
				"E17 no suffix spanning the unrelated stroke is evaluated"))
			{
				++failures;
				DumpDataset(dataset);
			}
		}

		// E18：四笔矩形最后两笔是对边（左、右、上、下；细长矩形上、下、左、右），与笔顺无关都要纠正。
		{
			const Path square = { { 0, 0 }, { 200, 0 }, { 200, 200 }, { 0, 200 } };
			const auto edges = EdgeStrokes(square, 2.0f); // 上、右、下、左
			CanvasFixture fixture(0x2C);
			if (!Expect(fixture.Append(edges[3]) && fixture.Append(edges[1]) &&
				fixture.Append(edges[0]) && fixture.Append(edges[2]),
				"fixture: left-right-top-bottom square appends")) return failures + 1;
			const auto plan = CheckPlan(failures, fixture, 4, "E18 a square drawn left, right, top, bottom is corrected", &dataset);
			if (plan && !Expect(ReplacementPreset(*plan) == draw3::shapes::PresetKind::Rectangle,
				"E18 the left-right-top-bottom square becomes a rectangle")) ++failures;

			const Path slim = { { 0, 0 }, { 400, 0 }, { 400, 100 }, { 0, 100 } };
			const auto slimEdges = EdgeStrokes(slim, 2.0f);
			CanvasFixture slimFixture(0x2D);
			if (!Expect(slimFixture.Append(slimEdges[0]) && slimFixture.Append(slimEdges[2]) &&
				slimFixture.Append(slimEdges[3]) && slimFixture.Append(slimEdges[1]),
				"fixture: top-bottom-left-right slim rectangle appends")) return failures + 1;
			const auto slimPlan = CheckPlan(failures, slimFixture, 4,
				"E18 a 4:1 rectangle drawn top, bottom, left, right is corrected", &dataset);
			if (slimPlan && !Expect(ReplacementPreset(*slimPlan) == draw3::shapes::PresetKind::Rectangle,
				"E18 the slim rectangle becomes a rectangle")) ++failures;
		}

		// E19：连续画两个互不相接的圆，不作为一组评估；最新的圆单独纠正。
		{
			CanvasFixture fixture(0x2E);
			if (!Expect(fixture.Append(EllipseArc({ 300, 300 }, 80, 80, 0, 20, 360, 1.2f)) &&
				fixture.Append(EllipseArc({ 700, 300 }, 80, 80, 0, 20, 360, 1.2f)),
				"fixture: two separate circles append")) return failures + 1;
			const auto plan = CheckPlan(failures, fixture, 1, "E19 the latest of two separate circles is corrected on its own", &dataset);
			if (!Expect(dataset.collectedStrokeCount == 2 && dataset.evaluatedSuffixes == std::vector<std::size_t>{ 1 },
				"E19 two disconnected circles are never evaluated as one group"))
			{
				++failures;
				DumpDataset(dataset);
			}
			if (plan && !Expect(ReplacementPreset(*plan) == draw3::shapes::PresetKind::Circle,
				"E19 the latest circle becomes a circle")) ++failures;
		}

		// E20：45° 斜放的 200×44 单笔椭圆（从短轴端点起笔）。按轴对齐包围盒估算的“远离端点”要求过严，不能挡在完整评估之外。
		{
			CanvasFixture fixture(0x2F);
			if (!Expect(fixture.Append(EllipseArc({ 500, 500 }, 100, 22, 45, 90, 360, 0.5f)),
				"fixture: rotated slim ellipse appends")) return failures + 1;
			ShapeRecognitionDatasetDiagnostics slimEllipse;
			(void)BuildShapeCorrectionPlan(*fixture.canvas, fixture.history, 1.0f, &slimEllipse);
			if (!Expect(slimEllipse.evaluatedSuffixes == std::vector<std::size_t>{ 1 },
				"E20 a rotated slim single-stroke ellipse reaches full evaluation"))
			{
				++failures;
				DumpDataset(slimEllipse);
			}
		}

		// 细长矩形：末笔是右侧短边，前一笔的下边在离右下角 60 处收笔（周长的 5%）。
		// 回找不能只按末笔的大小估算连接距离而把下边截掉。
		{
			CanvasFixture fixture(0x2A);
			if (!Expect(fixture.Append(Line(0, 0, 500, 0)) && fixture.Append(Line(0, 0, 0, 100)) &&
				fixture.Append(Line(0, 100, 440, 100)) && fixture.Append(Line(500, 0, 500, 100)),
				"fixture: elongated rectangle with a corner gap appends")) return failures + 1;
			CheckPlan(failures, fixture, 4, "an elongated rectangle keeps its legal corner gap through lookback");
		}

		// 矩形上边另画一个两端贴边、中段离边的小尖角：它不属于矩形，不能连同原稿一起被隐藏。
		{
			CanvasFixture fixture(0x2B);
			if (!Expect(fixture.Append({{0,0,3},{600,0,3},{600,200,3},{0,200,3},{0,0,3}}) &&
				fixture.Append({{290,0,3},{300,30,3},{310,0,3}}),
				"fixture: rectangle with an unrelated bump appends")) return failures + 1;
			CheckPlan(failures, fixture, 0, "a stroke that mostly leaves the outline is not hidden with the rectangle");
		}

		// 相邻的两个矩形各自独立：只纠正最新的一个。
		{
			CanvasFixture fixture(0x26);
			if (!Expect(fixture.Append({{0,0,3},{240,0,3},{240,100,3},{0,100,3},{0,0,3}}) &&
				fixture.Append({{260,0,3},{500,0,3},{500,100,3},{260,100,3},{260,0,3}}),
				"fixture: adjacent rectangles append")) return failures + 1;
			CheckPlan(failures, fixture, 1, "adjacent rectangles are not consumed as one larger shape");
		}
		{
			CanvasFixture fixture(0x27);
			if (!Expect(fixture.Append(RoundedRectangleSample(240, 160, 32)),
				"fixture: soft-corner rectangle appends")) return failures + 1;
			CheckPlan(failures, fixture, 1, "the correction adapter accepts a supported soft-corner rectangle");
		}
		{
			CanvasFixture fixture(0x28);
			if (!Expect(fixture.Append({{0,36,3},{0,140,3},{240,140,3}}) && fixture.Append({{0,0,3},{240,0,3},{240,140,3}}),
				"fixture: two-stroke rectangle appends")) return failures + 1;
			CheckPlan(failures, fixture, 2, "a final straight side does not defeat a two-stroke endpoint closure");
		}

		// 回找的硬上限为 20 笔：22 条相邻的平行线只收集最近 20 条。
		{
			CanvasFixture fixture(0x29);
			bool appended = true;
			for (int k = 0; k < 22; ++k)
			{
				const float y = 20.0f + 10.0f * static_cast<float>(k);
				appended = appended && fixture.Append(Line(10.0f, y, 130.0f, y));
			}
			if (!Expect(appended, "fixture: parallel lines append")) return failures + 1;
			ShapeRecognitionDatasetDiagnostics capped;
			(void)BuildShapeCorrectionPlan(*fixture.canvas, fixture.history, 1.0f, &capped);
			if (!Expect(capped.collectedStrokeCount == 20 &&
				capped.collectionStopReason == ShapeCandidateCollectionStopReason::MaximumCandidateCount &&
				capped.attempts.size() <= 20,
				"lookback collects at most twenty related strokes"))
			{
				++failures;
				DumpDataset(capped);
			}
		}
		return failures;
	}

	// F19：修正计划的内容。原稿带压感宽度（每 5 点为 3、5、5、5、7，中位数 5）。
	int RunCorrectionPlanTests()
	{
		using namespace Inkeys::Drawing::Draw3;
		using draw3::shapes::PresetKind;
		int failures = 0;
		const StoredInkStyle style{ StoredInkType::Pen, 0x2468ACu, 0.6f, 0 };
		const auto withPressure = [](std::vector<CvStroke> strokes)
		{
			const std::array<float, 5> widths = { 3.0f, 5.0f, 5.0f, 5.0f, 7.0f };
			std::size_t index = 0;
			for (CvStroke& stroke : strokes)
				for (CvPoint& point : stroke) point.width = widths[index++ % widths.size()];
			return strokes;
		};
		struct Case
		{
			std::vector<CvStroke> strokes;
			PresetKind preset;
			std::string_view name;
		};
		const Path rectangle = { { 0, 0 }, { 260, 0 }, { 260, 170 }, { 0, 170 } };
		const std::array<Case, 4> cases = {
			Case{ withPressure(EdgeStrokes(rectangle, 2.5f)), PresetKind::Rectangle,
				"F19 rectangle plan replaces the sources with a rectangle preset in the pen style" },
			Case{ withPressure({ EllipseArc({ 300, 300 }, 110, 110, 0, 20, 360, 1.6f) }), PresetKind::Circle,
				"F19 circle plan replaces the source with a circle preset in the pen style" },
			Case{ withPressure({ HandDrawn(Closed({ { 130, 0 }, { 260, 200 }, { 0, 200 } }), 2.5f) }), PresetKind::Triangle,
				"F19 triangle plan replaces the source with a triangle preset in the pen style" },
			Case{ withPressure({ HandDrawn(Closed(RegularPolygonVertices({ 300, 300 }, 120, 6)), 2.0f) }),
				PresetKind::RegularPolygon,
				"F19 hexagon plan replaces the source with a regular polygon preset in the pen style" } };
		std::uint8_t tag = 0x31;
		for (const Case& item : cases)
		{
			CanvasFixture fixture(tag++);
			if (!Expect(fixture.AppendAll(item.strokes, style), "fixture: plan sources append")) return failures + 1;
			ShapeRecognitionDatasetDiagnostics dataset;
			// 被替换的笔画即全部原稿，顺序与落笔一致（CheckPlan 内断言）。
			const auto plan = CheckPlan(failures, fixture, item.strokes.size(), item.name, &dataset);
			if (!plan) continue;
			const auto& shape = plan->replacement.Shape();
			const bool ok = plan->replacement.IsValid() &&
				plan->replacement.Style().inkType == StoredInkType::Shape &&
				plan->replacement.Style().fallbackRgb == style.fallbackRgb &&
				plan->replacement.Style().opacity == style.opacity &&
				ReplacementPreset(*plan) == item.preset &&
				shape->style.stroke && !shape->style.fill &&
				shape->style.strokeRgb == style.fallbackRgb && shape->style.strokeOpacity == style.opacity &&
				shape->style.width == 5.0f &&
				(item.preset != PresetKind::RegularPolygon || shape->construction->tool.sides == 6);
			if (!Expect(ok, item.name))
			{
				++failures;
				std::cerr << "  ink_type=" << static_cast<int>(plan->replacement.Style().inkType) <<
					" valid=" << plan->replacement.IsValid() << " has_shape=" << shape.has_value();
				if (shape)
					std::cerr << " preset=" << (shape->construction ? static_cast<int>(shape->construction->tool.preset) : -1) <<
						" width=" << shape->style.width << " rgb=0x" << std::hex << shape->style.strokeRgb << std::dec <<
						" opacity=" << shape->style.strokeOpacity << " stroke=" << shape->style.stroke << " fill=" << shape->style.fill;
				std::cerr << '\n';
				DumpDataset(dataset);
			}
		}
		return failures;
	}

	std::string CaptureDatasetText(const Inkeys::Drawing::Draw3::ShapeRecognitionDatasetDiagnostics& diagnostics)
	{
		// 数据集写入日志通道，不再经过标准输出；这里直接取格式化结果。
		return Inkeys::Drawing::Draw3::FormatShapeRecognitionDatasetDiagnostics(diagnostics);
	}

	// 逐个检查键是否出现，缺失时列出键名。
	bool ContainsAll(const std::string& text, std::initializer_list<std::string_view> keys)
	{
		bool ok = true;
		for (const std::string_view key : keys)
		{
			if (text.find(key) != std::string::npos) continue;
			ok = false;
			std::cerr << "  missing diagnostic text: " << key << '\n';
		}
		return ok;
	}

	int RunAdapterAndTriggerTests()
	{
		using namespace Inkeys::Drawing::Draw3;
		int failures = 0;
		std::array<std::uint8_t, 16> bytes = {};
		bytes[15] = 1;
		InkPage page{ InkGuid(bytes) };
		InkCanvas* canvas = page.GetOrCreateCanvas(kDefaultDeviceKey);
		CanvasRuntimeHistory history;
		StoredInkStyle style{ StoredInkType::Pen, 0x123456u, 0.75f, 0 };
		for (const CvStroke& input : StandardRectangle())
		{
			std::vector<StoredInkPoint> points;
			for (const CvPoint& point : input)
				points.push_back({ point.x, point.y, point.width });
			const auto index = canvas->AppendStroke(InkStroke(style, std::move(points)));
			const auto footprint = index
				? BuildStrokeTileFootprint(canvas->Strokes()[*index]) : std::nullopt;
			if (!index || !footprint || !history.AppendStroke(*index, *footprint))
				return failures + 1;
		}
		ShapeRecognitionDatasetDiagnostics acceptedDataset;
		const auto plan = BuildShapeCorrectionPlan(
			*canvas, history, 1.0f, &acceptedDataset);
		if (!Expect(plan.has_value() && plan->sourceItems.size() == 4 &&
			plan->replacement.Style().inkType == StoredInkType::Shape &&
			plan->replacement.Style().fallbackRgb == style.fallbackRgb &&
			plan->replacement.Style().opacity == style.opacity &&
			ReplacementPreset(*plan) == draw3::shapes::PresetKind::Rectangle &&
			plan->replacement.Shape()->style.width == 5.0f,
			"adapter preserves style and all source strokes")) ++failures;
		// attempts 只含实际完整评估的后缀：四笔矩形只有“最近 4 笔”有闭合迹象。
		if (!Expect(acceptedDataset.accepted &&
			acceptedDataset.acceptedStrokeCount == 4 &&
			acceptedDataset.acceptedType == Inkeys::CV::ShapeType::AxisAlignedRectangle &&
			acceptedDataset.collectedStrokeCount == 4 &&
			acceptedDataset.suffixLooksClosed.size() == 4 &&
			acceptedDataset.suffixLooksClosed.back() == 1 &&
			acceptedDataset.evaluatedSuffixes == std::vector<std::size_t>{ 4 } &&
			acceptedDataset.attempts.size() == 1 &&
			acceptedDataset.attempts.front().outcome ==
				ShapeRecognitionAttemptOutcome::Accepted &&
			acceptedDataset.attempts.front().vision.accepted &&
			acceptedDataset.attempts.front().sourcePointCount == 8 &&
			acceptedDataset.attempts.front().sourceItems.size() == 4 &&
			acceptedDataset.strokes.size() == 4 &&
			acceptedDataset.strokes.front().pointsDip.size() == 2 &&
			acceptedDataset.strokes.front().pointsDip.front().x == 10.0f,
			"adapter reports the accepted suffix"))
		{
			++failures;
			DumpDataset(acceptedDataset);
		}

		std::array<std::uint8_t, 16> pressureBytes = {};
		pressureBytes[15] = 7;
		InkPage pressurePage{ InkGuid(pressureBytes) };
		InkCanvas* pressureCanvas = pressurePage.GetOrCreateCanvas(kDefaultDeviceKey);
		CanvasRuntimeHistory pressureHistory;
		const std::array<float, 4> pressureWidths = { 3.5f, 5.0f, 6.5f, 4.2f };
		const std::vector<CvStroke> pressureRectangle = StandardRectangle();
		for (std::size_t index = 0; index < pressureRectangle.size(); ++index)
		{
			std::vector<StoredInkPoint> points;
			for (const CvPoint& point : pressureRectangle[index])
				points.push_back({ point.x, point.y, pressureWidths[index] });
			const auto strokeIndex = pressureCanvas->AppendStroke(
				InkStroke(style, std::move(points)));
			const auto footprint = strokeIndex
				? BuildStrokeTileFootprint(pressureCanvas->Strokes()[*strokeIndex])
				: std::nullopt;
			if (!strokeIndex || !footprint ||
				!pressureHistory.AppendStroke(*strokeIndex, *footprint))
				return failures + 1;
		}
		ShapeRecognitionDatasetDiagnostics pressureDataset;
		const auto pressurePlan = BuildShapeCorrectionPlan(
			*pressureCanvas, pressureHistory, 1.0f, &pressureDataset);
		if (!Expect(pressurePlan.has_value() && pressurePlan->sourceItems.size() == 4 &&
			pressureDataset.collectedStrokeCount == 4 &&
			pressureDataset.collectionStopReason ==
				ShapeCandidateCollectionStopReason::HistoryStart,
			"pressure width changes do not split one pen style")) ++failures;
		if (!Expect(canvas->SetStrokeRenderOnlyWhenLatest(0, true) &&
			canvas->Strokes()[0].RenderOnlyWhenLatest() &&
			canvas->SetStrokeRenderOnlyWhenLatest(0, false) &&
			!canvas->Strokes()[0].RenderOnlyWhenLatest(),
			"conditional metadata stays on InkStroke")) ++failures;

		std::vector<StoredInkPoint> unrelated = {
			{ 200.0f, 200.0f, 5.0f }, { 240.0f, 230.0f, 5.0f } };
		// 尾段调试与识别条件标记必须独立，避免合并后的构造参数互相覆盖。
		InkStroke conditionalTail(style, unrelated, std::size_t{ 0 }, std::nullopt, true);
		if (!Expect(conditionalTail.DebugTailSegmentStart() == std::size_t{ 0 } &&
			conditionalTail.RenderOnlyWhenLatest(),
			"tail diagnostics coexist with conditional metadata")) ++failures;
		conditionalTail.SetRenderOnlyWhenLatest(false);
		if (!Expect(conditionalTail.DebugTailSegmentStart() == std::size_t{ 0 } &&
			!conditionalTail.RenderOnlyWhenLatest() &&
			!InkStroke(style, unrelated).DebugTailSegmentStart(),
			"conditional changes preserve tail diagnostics and default metadata")) ++failures;

		const auto unrelatedIndex = canvas->AppendStroke(InkStroke(style, std::move(unrelated)));
		const auto unrelatedFootprint = unrelatedIndex
			? BuildStrokeTileFootprint(canvas->Strokes()[*unrelatedIndex]) : std::nullopt;
		if (!unrelatedIndex || !unrelatedFootprint ||
			!history.AppendStroke(*unrelatedIndex, *unrelatedFootprint)) return failures + 1;
		if (!Expect(!BuildShapeCorrectionPlan(*canvas, history, 1.0f).has_value(),
			"latest unrelated stroke blocks replacement")) ++failures;
		if (!Expect(!canvas->RollbackLastStroke(*unrelatedIndex - 1) &&
			canvas->RollbackLastStroke(*unrelatedIndex) && canvas->Strokes().size() == 4,
			"uncommitted tail rollback is index-guarded")) ++failures;

		std::array<std::uint8_t, 16> diagnosticBytes = {};
		diagnosticBytes[15] = 2;
		InkPage diagnosticPage{ InkGuid(diagnosticBytes) };
		InkCanvas* diagnosticCanvas = diagnosticPage.GetOrCreateCanvas(kDefaultDeviceKey);
		CanvasRuntimeHistory diagnosticHistory;
		ShapeRecognitionDatasetDiagnostics collectionDiagnostics;
		if (!Expect(diagnosticCanvas &&
			!BuildShapeCorrectionPlan(*diagnosticCanvas, diagnosticHistory, 1.0f,
				&collectionDiagnostics).has_value() &&
			collectionDiagnostics.collectionStopReason ==
				ShapeCandidateCollectionStopReason::NoActiveItem,
			"adapter reports no active candidate")) ++failures;

		StoredInkStyle highlighterStyle = style;
		highlighterStyle.inkType = StoredInkType::Highlighter;
		const auto highlighterIndex = diagnosticCanvas->AppendStroke(InkStroke(
			highlighterStyle, { { 0.0f, 0.0f, 5.0f }, { 100.0f, 0.0f, 5.0f } }));
		const auto highlighterFootprint = highlighterIndex
			? BuildStrokeTileFootprint(diagnosticCanvas->Strokes()[*highlighterIndex])
			: std::nullopt;
		if (!highlighterIndex || !highlighterFootprint ||
			!diagnosticHistory.AppendStroke(*highlighterIndex, *highlighterFootprint))
			return failures + 1;
		if (!Expect(!BuildShapeCorrectionPlan(*diagnosticCanvas, diagnosticHistory,
			1.0f, &collectionDiagnostics).has_value() &&
			collectionDiagnostics.collectionStopReason ==
				ShapeCandidateCollectionStopReason::NonPenStroke &&
			collectionDiagnostics.collectedStrokeCount == 0,
			"adapter reports non-pen boundary")) ++failures;

		// E18：样式不同的笔画照旧截断回找。
		diagnosticBytes[15] = 3;
		InkPage stylePage{ InkGuid(diagnosticBytes) };
		InkCanvas* styleCanvas = stylePage.GetOrCreateCanvas(kDefaultDeviceKey);
		CanvasRuntimeHistory styleHistory;
		StoredInkStyle alternateStyle = style;
		alternateStyle.fallbackRgb = 0x654321u;
		const std::array<StoredInkStyle, 2> styles = { style, alternateStyle };
		for (std::size_t index = 0; index < styles.size(); ++index)
		{
			const auto strokeIndex = styleCanvas->AppendStroke(InkStroke(styles[index],
				{ { 10.0f, 20.0f + static_cast<float>(index) * 80.0f, 5.0f },
				{ 130.0f, 20.0f + static_cast<float>(index) * 80.0f, 5.0f } }));
			const auto footprint = strokeIndex
				? BuildStrokeTileFootprint(styleCanvas->Strokes()[*strokeIndex])
				: std::nullopt;
			if (!strokeIndex || !footprint ||
				!styleHistory.AppendStroke(*strokeIndex, *footprint)) return failures + 1;
		}
		if (!Expect(!BuildShapeCorrectionPlan(*styleCanvas, styleHistory, 1.0f,
			&collectionDiagnostics).has_value() &&
			collectionDiagnostics.collectionStopReason ==
				ShapeCandidateCollectionStopReason::StyleMismatch &&
			collectionDiagnostics.collectedStrokeCount == 1,
			"adapter stops lookback at a style boundary")) ++failures;

		diagnosticBytes[15] = 4;
		InkPage sixStrokePage{ InkGuid(diagnosticBytes) };
		InkCanvas* sixStrokeCanvas = sixStrokePage.GetOrCreateCanvas(kDefaultDeviceKey);
		CanvasRuntimeHistory sixStrokeHistory;
		for (std::size_t index = 0; index < 6; ++index)
		{
			const float y = 20.0f + static_cast<float>(index) * 10.0f;
			const auto strokeIndex = sixStrokeCanvas->AppendStroke(InkStroke(
				style, { { 10.0f, y, 5.0f }, { 130.0f, y, 5.0f } }));
			const auto footprint = strokeIndex
				? BuildStrokeTileFootprint(sixStrokeCanvas->Strokes()[*strokeIndex])
				: std::nullopt;
			if (!strokeIndex || !footprint ||
				!sixStrokeHistory.AppendStroke(*strokeIndex, *footprint)) return failures + 1;
		}
		if (!Expect(!BuildShapeCorrectionPlan(*sixStrokeCanvas, sixStrokeHistory, 1.0f,
			&collectionDiagnostics).has_value() &&
			collectionDiagnostics.collectedStrokeCount == 6 &&
			collectionDiagnostics.collectionStopReason ==
				ShapeCandidateCollectionStopReason::HistoryStart,
			"six-stroke history start is not reported as a truncated candidate")) ++failures;

		ShapeRecognitionDatasetDiagnostics formatterDiagnostics;
		formatterDiagnostics.attempts.emplace_back();
		auto& formatterAttempt = formatterDiagnostics.attempts.front();
		formatterAttempt.vision.dpiScale = 1.5f;
		formatterAttempt.vision.context.dipPerPixelX = formatterAttempt.vision.context.dipPerPixelY = 1 / 1.5f;
		formatterAttempt.vision.medianWidth = 7.0f;
		formatterAttempt.vision.bounds = { 1.0f, 2.0f, 31.0f, 42.0f };
		formatterAttempt.vision.rejectionReason =
			Inkeys::CV::ShapeRecognitionRejectReason::ShapeTooSmall;
		formatterAttempt.vision.failedConditions[0] =
			Inkeys::CV::ShapeRecognitionRejectReason::ShapeTooSmall;
		formatterAttempt.vision.failedConditionCount = 1;
		formatterAttempt.vision.hypothesisCount = 1;
		formatterAttempt.vision.hypotheses[0].quality = 0.9f;
		formatterAttempt.vision.inputStrokeCount = 1;
		formatterAttempt.vision.strokes[0].sourcePointCount = 2;
		formatterAttempt.vision.strokes[0].sampledPointCount = 2;
		formatterAttempt.vision.strokes[0].sampledPoints = {
			{ 1.5f, 3.0f, 4.5f }, { 6.0f, 7.5f, 4.5f } };
		formatterAttempt.representativeWidth = 0.0f;
		formatterDiagnostics.dpiScale = 1.5f;
		formatterDiagnostics.strokes.push_back({
			{ 3, 7 }, 11, 2, false,
			{ { 1.0f, 2.0f, 3.0f }, { 4.0f, 5.0f, 3.0f } } });
		const std::string formattedDataset = CaptureDatasetText(formatterDiagnostics);
		if (!Expect(ContainsAll(formattedDataset, {
			"dpi_scale=1.5000", "record=model", "quality=0.9000", "record=selection",
			"physical_trusted=false",
			"record=pen_up_begin format_version=7", "record=stroke ", "stroke_id=7:3",
			"record=stroke_points", "offset=0 count=2 points_dip=[(1.0000:2.0000:3.0000)",
			"record=stroke_fit_points", "offset=0 count=2 sampled_points_dip=[(1.0000:2.0000:3.0000)",
			"median_width_px=7.0000", "median_width_dip=4.6667", "replacement_width_px=0.0000",
			"vision_bounds_px=[1.0000,2.0000,31.0000,42.0000]",
			"primary_reject_reason=shape_too_small", "failed_conditions=[shape_too_small]" }),
			"dataset formatter preserves rejected-sample scale and geometry")) ++failures;
		// 日志单条记录上限为 16 KB：长笔画的点列必须分段，任何一行都不能超限而被截断。
		{
			ShapeRecognitionDatasetDiagnostics longDiagnostics = formatterDiagnostics;
			longDiagnostics.strokes.front().pointsDip.assign(1024, { 1234.5678f, 2345.6789f, 12.3456f });
			longDiagnostics.attempts.front().vision.strokes[0].sampledPoints.assign(1024, { 1234.5678f, 2345.6789f, 12.3456f });
			const std::string longText = CaptureDatasetText(longDiagnostics);
			std::size_t longestLine = 0, lineStart = 0, pointRecords = 0;
			while (lineStart < longText.size())
			{
				std::size_t lineEnd = longText.find('\n', lineStart);
				if (lineEnd == std::string::npos) lineEnd = longText.size();
				longestLine = (std::max)(longestLine, lineEnd - lineStart);
				if (longText.compare(lineStart, 48, "[ShapeRecognitionDataset] record=stroke_points s") == 0) ++pointRecords;
				lineStart = lineEnd + 1;
			}
			if (!Expect(longestLine < 12 * 1024 && pointRecords == 8 &&
				longText.find("offset=896 count=128 points_dip=[") != std::string::npos,
				"dataset formatter splits long point lists below the log record limit")) ++failures;
		}
		// 已删除字段对应的键不再输出。
		if (!Expect(formattedDataset.find("corner_transition_dip=") == std::string::npos &&
			formattedDataset.find("endpoint_closure_gap_dip=") == std::string::npos &&
			formattedDataset.find("corner_coverage_allowance=") == std::string::npos &&
			formattedDataset.find("max_closure_arc_ratio=") == std::string::npos,
			"dataset formatter omits the removed closure keys")) ++failures;

		if (!Expect(!ShapeRecognitionDiagnosticsEnabled(),
			"dataset diagnostics default disabled")) ++failures;
		SetShapeRecognitionDiagnosticsEnabled(true);
		if (!Expect(ShapeRecognitionDiagnosticsEnabled(),
			"dataset diagnostics can be enabled independently")) ++failures;

		// F21：开启诊断后，一次接受与一次拒绝的输出都带回找、参数档、闭合测量、耗时与评估次数。
		const std::string acceptedText = CaptureDatasetText(acceptedDataset);
		if (!Expect(ContainsAll(acceptedText, {
			"format_version=7", "record=lookback", "elapsed_us=", "full_evaluations=", "input_class=",
			"largest_gap_dip=", "longest_tail_dip=", "accepted_type=rectangle" }),
			"F21 accepted pen-up writes the complete version 4 diagnostics")) ++failures;
		{
			CanvasFixture fixture(0x41);
			if (!Expect(fixture.Append(EllipseArc({ 300, 300 }, 110, 110, 0, 20, 720, 3.0f, 2.5f)),
				"fixture: looped circle appends")) return failures + 1;
			ShapeRecognitionDatasetDiagnostics rejectedDataset;
			const auto rejectedPlan = BuildShapeCorrectionPlan(*fixture.canvas, fixture.history, 1.0f, &rejectedDataset);
			const std::string rejectedText = CaptureDatasetText(rejectedDataset);
			if (!Expect(!rejectedPlan.has_value() && !rejectedDataset.accepted && ContainsAll(rejectedText, {
				"format_version=7", "record=lookback", "elapsed_us=", "full_evaluations=", "input_class=",
				"largest_gap_dip=", "longest_tail_dip=", "accepted_type=unknown", "looped_stroke" }),
				"F21 rejected pen-up writes the complete version 4 diagnostics"))
			{
				++failures;
				DumpDataset(rejectedDataset);
			}
		}

		SetShapeRecognitionDiagnosticsEnabled(false);
		if (!Expect(!ShapeRecognitionDiagnosticsEnabled(),
			"dataset diagnostics can be disabled independently")) ++failures;
		// 触发锁存器已随同步识别一起删除：落地时机与有效性由识别线程的提案校验负责（见 RunWorkerTests）。
		return failures;
	}

	// 直线判定：合成轨迹同时给出点列、物理事件流与建模流（速度、加速度由轨迹差分得到）。
	// 速度剖面：0 最小加加速度（钟形，奔向终点）、1 匀速（抬笔时仍在高速）、2 梯形（描弧式的平台速度，末端减速）。
	struct SyntheticMove
	{
		double from = 0.0, to = 1.0, duration = 0.5;
		int profile = 0;
	};
	struct SyntheticStroke
	{
		CvStroke points;
		std::vector<Inkeys::CV::LineModelSample> modeled;
		std::vector<Inkeys::CV::LineInputSample> input;
	};

	SyntheticStroke Synthesize(const std::function<CvPoint(double)>& path, const std::vector<SyntheticMove>& moves,
		double holdSeconds = 0.0, CvPoint liftJitter = { 0, 0, 0 })
	{
		constexpr double rate = 120.0;
		const auto shape = [](int profile, double u)
		{
			if (profile == 1) return u;
			if (profile == 2)
			{
				// 梯形速度：10% 加速、80% 匀速、10% 减速。
				constexpr double ramp = 0.1, top = 1.0 / (1.0 - ramp);
				if (u < ramp) return 0.5 * top * u * u / ramp;
				if (u > 1.0 - ramp) { const double r = 1.0 - u; return 1.0 - 0.5 * top * r * r / ramp; }
				return 0.5 * top * ramp + top * (u - ramp);
			}
			return 10 * u * u * u - 15 * u * u * u * u + 6 * u * u * u * u * u;
		};
		std::vector<std::pair<double, CvPoint>> track;
		double base = 0.0;
		for (const SyntheticMove& move : moves)
		{
			const int steps = (std::max)(2, static_cast<int>(move.duration * rate));
			for (int i = track.empty() ? 0 : 1; i <= steps; ++i)
			{
				const double u = static_cast<double>(i) / steps;
				track.push_back({ base + u * move.duration, path(move.from + (move.to - move.from) * shape(move.profile, u)) });
			}
			base += move.duration;
		}
		for (int i = 1; i <= static_cast<int>(holdSeconds * rate); ++i)
			track.push_back({ base + i / rate, track.back().second });
		base = track.back().first;
		if (liftJitter.x != 0 || liftJitter.y != 0)
		{
			const CvPoint last = track.back().second;
			track.push_back({ base + 1.0 / rate, { last.x + liftJitter.x * 0.5f, last.y + liftJitter.y * 0.5f, 3.0f } });
			track.push_back({ base + 2.0 / rate, { last.x + liftJitter.x, last.y + liftJitter.y, 3.0f } });
		}
		SyntheticStroke stroke;
		for (std::size_t i = 0; i < track.size(); ++i)
		{
			const auto& [time, point] = track[i];
			if (stroke.points.empty() || stroke.points.back().x != point.x || stroke.points.back().y != point.y)
				stroke.points.push_back({ point.x, point.y, 3.0f });
			stroke.input.push_back({ point.x, point.y, time, static_cast<std::uint8_t>(i == 0 ? 0 : 1), false, 0 });
			const std::size_t prev = i ? i - 1 : 0, next = (std::min)(track.size() - 1, i + 1);
			const double dt = track[next].first - track[prev].first;
			const float vx = dt > 0 ? static_cast<float>((track[next].second.x - track[prev].second.x) / dt) : 0.0f;
			const float vy = dt > 0 ? static_cast<float>((track[next].second.y - track[prev].second.y) / dt) : 0.0f;
			stroke.modeled.push_back({ point.x, point.y, vx, vy, 0, 0, time, static_cast<std::uint8_t>(i == 0 ? 0 : 1), 0 });
		}
		for (std::size_t i = 0; i < stroke.modeled.size(); ++i)
		{
			const std::size_t prev = i ? i - 1 : 0, next = (std::min)(stroke.modeled.size() - 1, i + 1);
			const double dt = stroke.modeled[next].time - stroke.modeled[prev].time;
			if (dt <= 0) continue;
			stroke.modeled[i].accelerationX = static_cast<float>((stroke.modeled[next].velocityX - stroke.modeled[prev].velocityX) / dt);
			stroke.modeled[i].accelerationY = static_cast<float>((stroke.modeled[next].velocityY - stroke.modeled[prev].velocityY) / dt);
		}
		// 抬起在最后一个位置、晚一帧到达。
		const auto& last = stroke.input.back();
		stroke.input.push_back({ last.x, last.y, last.time + 1.0 / rate, 2, false, 0 });
		return stroke;
	}

	Inkeys::CV::LineRecognitionResult Judge(const SyntheticStroke& stroke,
		std::span<const Inkeys::CV::LineContextStroke> previous = {}, bool motionComplete = true, double startTime = 100.0)
	{
		Inkeys::CV::LineRecognitionInput input;
		input.points = stroke.points;
		input.modeled = stroke.modeled;
		input.input = stroke.input;
		input.motionComplete = motionComplete;
		input.startTime = startTime;
		input.previous = previous;
		return Inkeys::CV::RecognizeLine(input);
	}

	int RunLineRecognitionTests()
	{
		using Inkeys::CV::LineRejectReason;
		int failures = 0;
		const auto segment = [](CvPoint a, CvPoint b)
		{
			return [a, b](double s) { return CvPoint{ static_cast<float>(a.x + (b.x - a.x) * s), static_cast<float>(a.y + (b.y - a.y) * s), 3.0f }; };
		};
		const auto expectReason = [&](const Inkeys::CV::LineRecognitionResult& result, LineRejectReason reason, std::string_view name)
		{
			if (!Expect(!result.accepted && result.reason == reason, name))
			{
				std::cout << "  got accepted=" << result.accepted << " reason=" << Inkeys::CV::LineRejectReasonName(result.reason) << '\n';
				++failures;
			}
		};
		{
			// 正常直线（钟形速度）：拉直，两端就是真实落笔点与抬起点。
			const auto result = Judge(Synthesize(segment({ 100, 300 }, { 500, 380 }), { { 0, 1, 0.6, 0 } }));
			if (!Expect(result.accepted && result.start.x == 100.0f && result.start.y == 300.0f &&
				result.end.x == 500.0f && result.end.y == 380.0f, "a straight bell-shaped line is straightened between its real endpoints"))
			{
				std::cout << "  reason=" << Inkeys::CV::LineRejectReasonName(result.reason) << '\n';
				++failures;
			}
		}
		// 直笔出锋：同样的几何，抬笔时仍在高速。
		expectReason(Judge(Synthesize(segment({ 100, 300 }, { 500, 300 }), { { 0, 1, 0.4, 1 } })),
			LineRejectReason::Flick, "a flick that lifts at full speed is not straightened");
		// 太短。
		expectReason(Judge(Synthesize(segment({ 100, 300 }, { 200, 300 }), { { 0, 1, 0.3, 0 } })),
			LineRejectReason::TooShort, "a stroke shorter than the minimum length is not straightened");
		// 运动数据不完整。
		expectReason(Judge(Synthesize(segment({ 100, 300 }, { 500, 300 }), { { 0, 1, 0.6, 0 } }), {}, false),
			LineRejectReason::MotionIncomplete, "incomplete motion data keeps the original ink");
		{
			// 浅弧：同样 4.5% 的单侧弯曲，钟形速度（奔向终点）可以拉直；平台速度（描弧）不拉直。
			const auto bow = [](double s) { return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 72 * s * (1 - s)), 3.0f }; };
			const auto natural = Judge(Synthesize(bow, { { 0, 1, 0.7, 0 } }));
			if (!Expect(natural.accepted, "a shallow bow drawn with a target-directed bell profile is straightened"))
			{
				std::cout << "  reason=" << Inkeys::CV::LineRejectReasonName(natural.reason) << " bell=" << natural.features.bell <<
					" threshold=" << natural.features.bellThreshold << '\n';
				++failures;
			}
			// 4.5% 在直区以内；直区与上限之间（5.5%）以平台速度描出的弯曲按描弧否决。
			const auto bowWide = [](double s) { return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 88 * s * (1 - s)), 3.0f }; };
			expectReason(Judge(Synthesize(bowWide, { { 0, 1, 0.9, 2 } })), LineRejectReason::Arc,
				"a 5.5% bow traced at a plateau speed is treated as an arc");
			// 明显的弧（8% 单侧弯曲，弦长 200，偏离 16 在容差 17.7 以内）：钟形速度也不拉直。
			const auto arc = [](double s) { return CvPoint{ static_cast<float>(100 + 200 * s), static_cast<float>(300 - 64 * s * (1 - s)), 3.0f }; };
			expectReason(Judge(Synthesize(arc, { { 0, 1, 0.7, 0 } })), LineRejectReason::Arc,
				"an 8% bow is an arc even with a target-directed bell profile");
			// 同样的弧分两段画、中间减速（末段像修正）：修正证据不豁免。
			const auto arcCorrected = Judge(Synthesize(arc, { { 0, 0.8, 0.6, 0 }, { 0.8, 1, 0.3, 0 } }));
			expectReason(arcCorrected, LineRejectReason::Arc, "an 8% bow with a slow-down near the end is still an arc");
			if (!Expect(arcCorrected.features.correction > 0.0f, "the slowed-down bow does produce correction evidence (which no longer exempts it)"))
			{
				std::cout << "  correction=" << arcCorrected.features.correction << '\n';
				++failures;
			}
			// 同样超过上限、偏在一侧，但中间凹下去一截（两个峰，向心方向反复）：不是圆弧，不受圆弧专用规则限制。
			const auto humps = [](double s)
			{
				const double notch = 1.0 - 0.3 * std::exp(-((s - 0.5) / 0.1) * ((s - 0.5) / 0.1));
				return CvPoint{ static_cast<float>(100 + 200 * s), static_cast<float>(300 - 18.5 * std::sin(3.14159265358979 * s) * notch), 3.0f };
			};
			const auto twoHumps = Judge(Synthesize(humps, { { 0, 1, 0.7, 0 } }));
			if (!Expect(twoHumps.accepted && twoHumps.features.bowOneSided && twoHumps.features.bowHumps >= 2 &&
				twoHumps.features.maxDeviation / twoHumps.features.chord > 0.07f,
				"a one-sided stroke with two humps is not vetoed by the arc rules"))
			{
				std::cout << "  reason=" << Inkeys::CV::LineRejectReasonName(twoHumps.reason) << " humps=" << twoHumps.features.bowHumps <<
					" ratio=" << twoHumps.features.maxDeviation / twoHumps.features.chord << " one_sided=" << twoHumps.features.bowOneSided <<
					" peak_pos=" << twoHumps.features.bowPeakPosition << " corner=" << twoHumps.features.cornerAngleDegrees <<
					" wave=" << twoHumps.features.waveExtrema << '\n';
				++failures;
			}
			// 偏在一侧、只有一个峰，但下降段中途反向弯了一下（肩形，中段向心方向相反）：同样不受圆弧专用规则限制。
			const auto bump = [](double s)
			{
				const double dent = 6.0 * std::exp(-((s - 0.62) / 0.1) * ((s - 0.62) / 0.1));
				return CvPoint{ static_cast<float>(100 + 200 * s), static_cast<float>(300 - (17.0 * std::sin(3.14159265358979 * s) - dent)), 3.0f };
			};
			const auto bumped = Judge(Synthesize(bump, { { 0, 1, 0.7, 0 } }));
			if (!Expect(bumped.accepted && bumped.features.bowOneSided && bumped.features.bowHumps <= 1 && bumped.features.bowReversals >= 1 &&
				bumped.features.maxDeviation / bumped.features.chord > 0.07f,
				"a one-sided stroke whose curvature reverses mid-way is not vetoed by the arc rules"))
			{
				std::cout << "  reason=" << Inkeys::CV::LineRejectReasonName(bumped.reason) << " humps=" << bumped.features.bowHumps <<
					" reversals=" << bumped.features.bowReversals << " ratio=" << bumped.features.maxDeviation / bumped.features.chord <<
					" one_sided=" << bumped.features.bowOneSided << " corner=" << bumped.features.cornerAngleDegrees << '\n';
				++failures;
			}
			// 直区：没有单峰钟形也没有修正证据（三段子运动）时，4% 的单侧弯曲仍拉直；5.5% 按描弧否决。
			const auto bowOf = [](double ratio)
			{
				return [ratio](double s) { return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 1600 * ratio * s * (1 - s)), 3.0f }; };
			};
			// 速度谷都在弦向 0.45 之前，不构成修正证据。
			const std::vector<SyntheticMove> threeMoves = { { 0, 0.2, 0.25, 0 }, { 0.2, 0.42, 0.25, 0 }, { 0.42, 1, 0.5, 0 } };
			const auto freeBow = Judge(Synthesize(bowOf(0.04), threeMoves));
			const auto overBow = Judge(Synthesize(bowOf(0.055), threeMoves));
			if (!Expect(freeBow.accepted && freeBow.features.speedPeaks >= 3 && freeBow.features.correction <= 0.0f &&
				!overBow.accepted && overBow.reason == LineRejectReason::Arc && overBow.features.correction <= 0.0f,
				"without bell or correction evidence a 4% bow is straightened and a 5.5% bow is an arc"))
			{
				std::cout << "  free: reason=" << Inkeys::CV::LineRejectReasonName(freeBow.reason) << " peaks=" << freeBow.features.speedPeaks <<
					" correction=" << freeBow.features.correction << " over: reason=" << Inkeys::CV::LineRejectReasonName(overBow.reason) <<
					" correction=" << overBow.features.correction << '\n';
				++failures;
			}
		}
		{
			// 30° 折线。
			const auto bent = [](double s)
			{
				const double t = std::tan(15.0 * 3.14159265358979 / 180.0);
				if (s < 0.5) return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 400 * s * t), 3.0f };
				return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 400 * (1 - s) * t), 3.0f };
			};
			expectReason(Judge(Synthesize(bent, { { 0, 1, 0.7, 0 } })), LineRejectReason::Corner, "a 30 degree polyline is not straightened");
		}
		{
			// 末端小钩：直线最后 8% 折向一侧。
			const auto hooked = [](double s)
			{
				if (s < 0.92) return CvPoint{ static_cast<float>(100 + 400 * s), 300.0f, 3.0f };
				return CvPoint{ static_cast<float>(468 + 100 * (s - 0.92)), static_cast<float>(300 + 300 * (s - 0.92)), 3.0f };
			};
			expectReason(Judge(Synthesize(hooked, { { 0, 1, 0.7, 0 } })), LineRejectReason::Corner, "a hook at the end is not straightened");
		}
		// 低振幅多周期波浪。
		expectReason(Judge(Synthesize([](double s) { return CvPoint{ static_cast<float>(100 + 400 * s),
			static_cast<float>(300 + 9 * std::sin(2 * 3.14159265358979 * 3 * s)), 3.0f }; }, { { 0, 1, 0.8, 0 } })),
			LineRejectReason::Wave, "a low-amplitude wave is not straightened");
		// 过冲后回退。
		expectReason(Judge(Synthesize([](double s) { const double d = 480 * s;
			return CvPoint{ static_cast<float>(d <= 440 ? 100 + d : 540 - (d - 440)), 300.0f, 3.0f }; }, { { 0, 1, 0.7, 0 } })),
			LineRejectReason::Backtrack, "overshooting and pulling back is not straightened");
		{
			// 书写语境：紧接在一个字迹大小的笔画之后、挨得近的短横视为书写；同样的线放远或隔久则可以拉直。
			const auto stroke = Synthesize(segment({ 100, 300 }, { 230, 300 }), { { 0, 1, 0.4, 0 } });
			const Inkeys::CV::LineContextStroke character{ 120, 250, 180, 320, 3.0f, 99.5, 99.8 };
			expectReason(Judge(stroke, std::span(&character, 1)), LineRejectReason::Writing, "a short stroke right after handwriting is treated as writing");
			const Inkeys::CV::LineContextStroke earlier{ 120, 250, 180, 320, 3.0f, 98.0, 98.5 };
			if (!Expect(Judge(stroke, std::span(&earlier, 1)).accepted, "the same stroke after a pause is straightened")) ++failures;
			const Inkeys::CV::LineContextStroke dot{ 120, 250, 124, 254, 3.0f, 99.5, 99.8 };
			if (!Expect(Judge(stroke, std::span(&dot, 1)).accepted, "a dot does not count as handwriting")) ++failures;
		}
		{
			// 抬笔抖动：停住 100 ms 后侧向 4 px 再抬起，终点改回停住的位置。
			const auto result = Judge(Synthesize(segment({ 100, 300 }, { 500, 300 }), { { 0, 1, 0.6, 0 } }, 0.1, { 0, 4, 0 }));
			if (!Expect(result.accepted && result.end.x == 500.0f && result.end.y == 300.0f && result.features.endShift > 0.0f,
				"a lift jitter after stopping is trimmed back to the stop point")) ++failures;
		}
		{
			// 目标修正：先以 4.5° 偏向奔去（75% 处偏离 59 DIP，超过 1000 DIP 时的容差 45），减速后转向终点。
			// 同样的几何若是一次连贯运动（没有速度谷与修正），按偏离过大不拉直。
			const double t = std::tan(4.5 * 3.14159265358979 / 180.0);
			const auto drift = [t](double s)
			{
				if (s <= 0.75) return CvPoint{ static_cast<float>(100 + 1000 * s), static_cast<float>(300 + 1000 * s * t), 3.0f };
				const double k = (s - 0.75) / 0.25;
				return CvPoint{ static_cast<float>(850 + 250 * k), static_cast<float>(300 + 750 * t * (1 - k)), 3.0f };
			};
			const auto corrected = Judge(Synthesize(drift, { { 0, 0.75, 0.6, 0 }, { 0.75, 1, 0.3, 0 } }));
			if (!Expect(corrected.accepted && corrected.features.correction > 0.5f,
				"a target-directed line corrected near the end is straightened with relaxed tolerance"))
			{
				std::cout << "  reason=" << Inkeys::CV::LineRejectReasonName(corrected.reason) << " correction=" <<
					corrected.features.correction << " max_dev=" << corrected.features.maxDeviation << " tolerance=" <<
					corrected.features.relaxedTolerance << " corner=" << corrected.features.cornerAngleDegrees << '\n';
				++failures;
			}
			const auto single = Judge(Synthesize(drift, { { 0, 1, 0.9, 0 } }));
			if (!Expect(!single.accepted, "the same geometry without a corrective submovement is not straightened")) ++failures;
		}
		{
			// 大屏档：间接输入在大屏模式下仍按桌面档；屏幕笔按虚拟毫米。
			Inkeys::CV::LineRecognitionInput input;
			const auto stroke = Synthesize(segment({ 100, 300 }, { 500, 300 }), { { 0, 1, 0.6, 0 } });
			input.points = stroke.points; input.modeled = stroke.modeled; input.input = stroke.input;
			input.motionComplete = true;
			input.context.deviceMode = Inkeys::CV::ShapeDeviceMode::LargeTouch;
			input.context.inputClass = Inkeys::CV::ShapeInputClass::Indirect;
			const auto indirect = Inkeys::CV::RecognizeLine(input);
			input.context.inputClass = Inkeys::CV::ShapeInputClass::ScreenPen;
			input.context.screenShortSideDip = 4000.0f;
			const auto pen = Inkeys::CV::RecognizeLine(input);
			if (!Expect(indirect.features.tier == Inkeys::CV::LineTier::DesktopPen && indirect.accepted &&
				pen.features.tier == Inkeys::CV::LineTier::LargeScreen && !pen.accepted && pen.reason == LineRejectReason::TooShort,
				"indirect input stays on the desktop tier in large-screen mode; screen pen uses virtual millimetres")) ++failures;
		}
		{
			// 端到端：带运动块的记录经识别任务得到直线提案（只开直线时）；只开形状纠正时不出直线提案。
			using namespace Inkeys::Drawing::Draw3;
			const auto stroke = Synthesize(segment({ 100, 300 }, { 500, 300 }), { { 0, 1, 0.6, 0 } });
			auto value = std::make_shared<RecognitionStroke>();
			value->originId = 7;
			value->item = RenderItemId{ 3, 1 };
			value->pageGuid = CanvasFixture::Guid(42);
			value->sceneGeneration = 1;
			value->contentStampBefore = 1;
			value->contentStampAfter = 2;
			value->style = PenStyle();
			value->endReason = RecognitionStrokeEndReason::PenUp;
			for (const CvPoint& point : stroke.points) value->points.push_back({ point.x, point.y, point.width });
			(void)FinalizeRecognitionStrokeBounds(*value);
			value->motion.captured = true;
			value->motion.qpcFrequency = 10000000;
			value->motion.qpcOrigin = 1000000000;
			for (const auto& s : stroke.modeled)
				value->motion.modeled.push_back({ s.x, s.y, s.velocityX, s.velocityY, s.accelerationX, s.accelerationY, s.time, 0.0f, s.phase, s.segment });
			for (const auto& s : stroke.input)
				value->motion.input.push_back({ s.x, s.y, value->motion.qpcOrigin + static_cast<std::int64_t>(s.time * 1e7), s.phase, s.synthetic, s.segment });
			const auto run = [&](std::uint64_t switches) -> std::optional<RecognitionProposal>
			{
				RecognitionScheduler scheduler;
				scheduler.AcceptRecord(value, 0);
				std::optional<RecognitionJob> job = scheduler.NextJob(switches, true, 0);
				bool cancelled = false;
				return job ? RecognizeJob(*job, nullptr, cancelled, nullptr) : std::nullopt;
			};
			const auto lineOnly = run(2u), shapeOnly = run(1u);
			if (!Expect(lineOnly && lineOnly->kind == RecognitionProposalKind::Line && lineOnly->result &&
				lineOnly->result->type == Inkeys::CV::ShapeType::Line && lineOnly->sourceOrigins.size() == 1 &&
				lineOnly->expectedVisibleItems.size() == 1 && !shapeOnly,
				"a job with line straightening on proposes a line; shape correction alone does not")) ++failures;
			// 往返：带诊断的识别写出格式 7 数据集，回放读回点列、运动样本与判定上下文后重跑，结论一致。
			RecognitionScheduler scheduler;
			scheduler.AcceptRecord(value, 0);
			std::optional<RecognitionJob> job = scheduler.NextJob(2u, true, 0);
			ShapeRecognitionDatasetDiagnostics dataset;
			bool cancelled = false;
			if (job) (void)RecognizeJob(*job, nullptr, cancelled, &dataset);
			const std::filesystem::path folder = std::filesystem::temp_directory_path() / "inkeys-line-replay-test";
			std::error_code error;
			std::filesystem::create_directories(folder, error);
			const std::filesystem::path logFile = folder / "dataset.log", outFile = folder / "replay.log";
			{
				std::ofstream log(logFile, std::ios::binary | std::ios::trunc);
				log << FormatShapeRecognitionDatasetDiagnostics(dataset);
			}
			const int replayExit = RunDraw3ShapeRecognitionReplay(logFile.string().c_str(), outFile.string().c_str());
			std::ifstream replayed(outFile, std::ios::binary);
			const std::string replayText((std::istreambuf_iterator<char>(replayed)), std::istreambuf_iterator<char>());
			if (!Expect(replayExit == 0 && dataset.line && dataset.line->accepted &&
				ContainsAll(replayText, { "[LineRecognitionReplay]", "record=line ", "accepted=true", "reason=none" }),
				"a format 7 dataset replays the line judgement with the same result")) ++failures;
			std::filesystem::remove_all(folder, error);
		}
		{
			// 停留纠正的小图形：直径 32 DIP 的单笔圆低于抬笔下限（间接输入 56），但不低于停留下限（28）。
			// 闭合预筛的连接距离须随停留下限一起缩小，否则“离端点至少两倍连接距离”永远不成立。
			using namespace Inkeys::Drawing::Draw3;
			auto value = std::make_shared<RecognitionStroke>();
			value->originId = 8;
			value->item = RenderItemId{ 4, 1 };
			value->pageGuid = CanvasFixture::Guid(43);
			value->sceneGeneration = 1;
			value->contentStampBefore = 1;
			value->contentStampAfter = 2;
			value->style = PenStyle();
			value->endReason = RecognitionStrokeEndReason::PenUp;
			constexpr int kSteps = 220;
			for (int i = 0; i <= kSteps; ++i)
			{
				const double angle = 2.0 * 3.14159265358979323846 * 1.03 * i / kSteps;
				value->points.push_back({ static_cast<float>(300.0 + 16.0 * std::cos(angle)),
					static_cast<float>(300.0 + 16.0 * std::sin(angle)), 3.0f });
			}
			(void)FinalizeRecognitionStrokeBounds(*value);
			const auto run = [&](bool dwell) -> std::optional<RecognitionProposal>
			{
				RecognitionScheduler scheduler;
				scheduler.AcceptRecord(value, 0);
				std::optional<RecognitionJob> job = scheduler.NextJob(1u, true, 0);
				if (!job) return std::nullopt;
				job->dwell = dwell;
				job->holdPoint = { value->points.back().x, value->points.back().y, 0.0f };
				bool cancelled = false;
				return RecognizeJob(*job, nullptr, cancelled, nullptr);
			};
			const auto lift = run(false), dwell = run(true);
			if (!Expect(!lift && dwell && dwell->result && dwell->result->type == Inkeys::CV::ShapeType::Ellipse,
				"a 32 DIP circle is corrected on dwell but not on lift-up"))
				++failures;
		}
		return failures;
	}

	// 识别调度与识别线程的合同（调度权在绘制线程）：每笔依次作为末尾识别；内容戳接不上时窗口隔断；
	// 落地改写窗口后，新笔与被代表的原稿一起再识别；识别线程对每个任务都交回终态；停止不遗留线程。
	int RunWorkerTests()
	{
		using namespace Inkeys::Drawing::Draw3;
		int failures = 0;
		struct WakeCounter
		{
			std::mutex mutex;
			std::condition_variable changed;
			int count = 0;
		} wake;
		ShapeRecognitionWorker::Options options;
		options.wake = [](void* context) noexcept
		{
			auto& counter = *static_cast<WakeCounter*>(context);
			{
				std::scoped_lock lock(counter.mutex);
				++counter.count;
			}
			counter.changed.notify_all();
		};
		options.wakeContext = &wake;
		const InkGuid page = CanvasFixture::Guid(41);
		std::uint64_t nextOrigin = 100;
		std::uint32_t nextIndex = 0;
		const auto record = [&](const CvStroke& points, std::uint64_t before, std::uint64_t after)
		{
			auto value = std::make_shared<RecognitionStroke>();
			value->originId = nextOrigin++;
			value->item = RenderItemId{ nextIndex++, 1 };
			value->pageGuid = page;
			value->sceneGeneration = 3;
			value->interactionGeneration = 9;
			value->contentStampBefore = before;
			value->contentStampAfter = after;
			value->style = PenStyle();
			for (const CvPoint& point : points) value->points.push_back({ point.x, point.y, point.width });
			(void)FinalizeRecognitionStrokeBounds(*value);
			return value;
		};
		// 绘制线程的做法：逐个发任务、同步识别、结算；返回最后一个提案。
		constexpr std::uint64_t kShapeOnly = 1u;
		const auto drain = [&](RecognitionScheduler& scheduler) -> std::optional<RecognitionProposal>
		{
			std::optional<RecognitionProposal> last;
			while (std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0))
			{
				bool cancelled = false;
				std::optional<RecognitionProposal> proposal = RecognizeJob(*job, nullptr, cancelled, nullptr);
				scheduler.Settle(job->id);
				if (proposal) last = std::move(proposal);
			}
			return last;
		};
		const Path square = { { 0, 0 }, { 240, 0 }, { 240, 160 }, { 0, 160 } };
		const auto edges = EdgeStrokes(square, 1.5f);

		{
			// 四边各一笔连续入库：每笔依次作为末尾识别，最后一个提案来自四笔，基准是最后一笔的内容戳。
			RecognitionScheduler scheduler;
			for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], 10 + i, 11 + i), 0);
			const std::optional<RecognitionProposal> proposal = drain(scheduler);
			if (!Expect(proposal && proposal->result && proposal->contentStamp == 14 &&
				proposal->sourceOrigins.size() == 4 && proposal->expectedVisibleItems.size() == 4 &&
				!proposal->HasGroups() && proposal->result->type == Inkeys::CV::ShapeType::AxisAlignedRectangle &&
				!scheduler.NextJob(kShapeOnly, true, 0),
				"scheduler recognises each stroke as the tail and the last proposal covers four strokes")) ++failures;
		}
		{
			// A、B，撤回 B，再画 C：C 的追加前内容戳接不上，窗口清空，C 不与 A 成组。
			RecognitionScheduler scheduler;
			scheduler.AcceptRecord(record(edges[0], 20, 21), 0);
			scheduler.AcceptRecord(record(edges[1], 21, 22), 0);
			scheduler.AcceptRecord(record(edges[2], 23, 24), 0);
			scheduler.AcceptRecord(record(edges[3], 24, 25), 0);
			if (!Expect(scheduler.EntryCount() == 2 && !drain(scheduler).has_value(),
				"a content stamp gap breaks the window so earlier strokes do not join")) ++failures;
		}
		{
			// 纠正落地改写窗口：前四笔由代表项 Q 代表；第五笔到达后，后缀只能整体包含这个组，再识别的提案带上 Q 与后来各笔。
			RecognitionScheduler scheduler;
			std::vector<std::uint64_t> origins;
			for (std::size_t i = 0; i < edges.size(); ++i)
			{
				auto value = record(edges[i], 50 + i, 51 + i);
				origins.push_back(value->originId);
				scheduler.AcceptRecord(value, 0);
			}
			// 前三笔没有提案，结算；第四笔得到矩形并落地。
			std::optional<RecognitionProposal> first;
			while (std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0))
			{
				bool cancelled = false;
				first = RecognizeJob(*job, nullptr, cancelled, nullptr);
				if (first) break;
				scheduler.Settle(job->id);
			}
			const std::uint64_t versionBefore = scheduler.RewriteVersion();
			RecognitionLanding landing;
			landing.jobId = first ? first->jobId : 0;
			landing.baseContentStamp = 54;
			landing.contentStampAfter = 60;
			landing.representative = RenderItemId{ 900, 1 };
			landing.origins = origins;
			scheduler.ApplyLanding(landing);
			// 第五笔：沿上边再描一遍，接在落地后的内容戳之后。
			scheduler.AcceptRecord(record(HandDrawn({ { 10, 2 }, { 230, 2 } }, 1.0f), 60, 61), 0);
			const std::optional<RecognitionProposal> second = drain(scheduler);
			if (!Expect(first.has_value() && scheduler.RewriteVersion() == versionBefore + 1 && scheduler.GroupCount() == 1 &&
				second && second->HasGroups() && second->segments.size() == 2 &&
				second->segments.front().group && second->segments.front().representative == RenderItemId{ 900, 1 } &&
				second->segments.front().items.size() == 4 && !second->segments.back().group &&
				second->expectedVisibleItems.size() == 2 && second->expectedVisibleItems.front() == RenderItemId{ 900, 1 } &&
				second->sourceOrigins.size() == 5,
				"after a landing, a new stroke is recognised together with the represented originals")) ++failures;
		}
		{
			// 多组再识别：前三条边各自被拉直（各成一组），第四笔到达后，后缀可以跨过三个组，提案按段给出三个组与一笔普通笔画。
			RecognitionScheduler scheduler;
			std::uint64_t stamp = 400;
			std::uint32_t representativeIndex = 950;
			for (std::size_t i = 0; i < 3; ++i)
			{
				auto value = record(edges[i], stamp, stamp + 1);
				scheduler.AcceptRecord(value, 0);
				std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0);
				RecognitionLanding landing;
				landing.jobId = job ? job->id : 0;
				landing.baseContentStamp = stamp + 1;
				landing.contentStampAfter = stamp + 2;
				landing.representative = RenderItemId{ representativeIndex++, 1 };
				landing.origins = { value->originId };
				scheduler.ApplyLanding(landing);
				stamp += 2;
			}
			scheduler.AcceptRecord(record(edges[3], stamp, stamp + 1), 0);
			const std::optional<RecognitionProposal> proposal = drain(scheduler);
			if (!Expect(scheduler.GroupCount() == 3 && proposal && proposal->result &&
				proposal->result->type == Inkeys::CV::ShapeType::AxisAlignedRectangle && proposal->segments.size() == 4 &&
				proposal->segments[0].group && proposal->segments[1].group && proposal->segments[2].group &&
				!proposal->segments[3].group && proposal->expectedVisibleItems.size() == 4 && proposal->sourceOrigins.size() == 4,
				"three straightened edges and a fourth stroke are re-recognised together across three groups")) ++failures;
		}
		{
			// 延后落地：提案在途时又入库两笔，取后来各笔要求末尾仍在、内容戳一直接到现在；落地恢复后游标回到第一笔被恢复的笔。
			RecognitionScheduler scheduler;
			auto first = record(edges[0], 500, 501);
			scheduler.AcceptRecord(first, 0);
			std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0);
			auto second = record(edges[1], 501, 502), third = record(edges[2], 502, 503);
			scheduler.AcceptRecord(second, 0);
			scheduler.AcceptRecord(third, 0);
			std::vector<RecognitionFollower> followers;
			const std::uint64_t sources[] = { first->originId };
			const bool collected = scheduler.CollectFollowers(sources, 503, followers);
			std::vector<RecognitionFollower> stale;
			const bool staleRejected = !scheduler.CollectFollowers(sources, 504, stale);
			// 来源已被挤出窗口（这里用一个不在窗口里的身份模拟）时不延后。
			const std::uint64_t evicted[] = { first->originId - 1, first->originId };
			const bool evictedRejected = !scheduler.CollectFollowers(evicted, 503, stale);
			RecognitionLanding landing;
			landing.jobId = job ? job->id : 0;
			landing.baseContentStamp = 503;
			landing.contentStampAfter = 520;
			landing.representative = RenderItemId{ 990, 1 };
			landing.origins = { first->originId };
			landing.reappended = { { first->originId, RenderItemId{ 991, 1 } } };
			landing.restored = { { second->originId, RenderItemId{ 992, 1 }, 517, 518 }, { third->originId, RenderItemId{ 993, 1 }, 518, 520 } };
			scheduler.ApplyLanding(landing);
			const std::optional<RecognitionJob> next = scheduler.NextJob(kShapeOnly, true, 0);
			if (!Expect(job && collected && followers.size() == 2 && followers[0].origin == second->originId && staleRejected && evictedRejected &&
				scheduler.CursorOrigin() == second->originId && next && next->entries.back().record->originId == second->originId &&
				next->entries.back().item == RenderItemId{ 992, 1 } && next->entries.front().group != 0,
				"deferred landing restores later strokes and resumes recognition from the first restored stroke")) ++failures;
		}
		{
			// 在途任务期间被淘汰出窗口：结算后游标跳到仍在窗口里的下一笔，不会卡住。
			RecognitionScheduler scheduler;
			scheduler.AcceptRecord(record(edges[0], 80, 81), 0);
			const std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0);
			for (std::uint64_t i = 0; i < 25; ++i) scheduler.AcceptRecord(record(edges[i % 4], 81 + i, 82 + i), 0);
			const bool blocked = !scheduler.NextJob(kShapeOnly, true, 0).has_value();
			if (job) scheduler.Settle(job->id);
			const std::optional<RecognitionJob> next = scheduler.NextJob(kShapeOnly, true, 0);
			if (!Expect(job && blocked && scheduler.EntryCount() == 20 && next &&
				next->entries.back().record->originId == next->entries.front().record->originId,
				"after eviction the cursor moves to the oldest stroke still in the window")) ++failures;
		}
		{
			// 抬笔延迟只计由设备决定的等待：虚线暂扣、没有真实抬起、用户又落笔或仍有接触时都不计。
			RecognitionProposal proposal;
			proposal.kind = RecognitionProposalKind::Shape;
			proposal.liftQpc = 100; proposal.interactionGeneration = 7;
			const auto counts = [](RecognitionProposal value, auto&& change, std::uint64_t interaction = 7, bool followers = false)
			{ change(value); return CountsAsLiftLatency(value, interaction, followers); };
			const auto same = [](RecognitionProposal&) {};
			if (!Expect(counts(proposal, same) &&
				counts(proposal, [](RecognitionProposal& value) { value.kind = RecognitionProposalKind::Line; }) &&
				counts(proposal, [](RecognitionProposal& value) { value.kind = RecognitionProposalKind::Arrow; }) &&
				!counts(proposal, [](RecognitionProposal& value) { value.kind = RecognitionProposalKind::DashedLine; }) &&
				!counts(proposal, [](RecognitionProposal& value) { value.liftQpc = 0; }) &&
				!counts(proposal, [](RecognitionProposal& value) { value.waitedForUser = true; }) &&
				!counts(proposal, [](RecognitionProposal& value) { value.pausedMicroseconds = 5; }) &&
				!counts(proposal, same, 8) && !counts(proposal, same, 7, true),
				"lift latency counts only corrections whose wait was decided by the device")) ++failures;
		}
		const auto waitResult = [&](ShapeRecognitionWorker& worker) -> std::optional<RecognitionJobResult>
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			for (;;)
			{
				const int seen = [&] { std::scoped_lock lock(wake.mutex); return wake.count; }();
				if (std::optional<RecognitionJobResult> result = worker.TakeResult()) return result;
				std::unique_lock lock(wake.mutex);
				if (!wake.changed.wait_until(lock, deadline, [&] { return wake.count != seen; })) return std::nullopt;
			}
		};
		{
			// 识别线程：每个任务都交回终态——有提案、无提案各一例；未交回前拒收第二个任务。
			RecognitionScheduler scheduler;
			for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], 90 + i, 91 + i), 0);
			ShapeRecognitionWorker worker(options);
			std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0);
			RecognitionJob copy = *job;
			const bool accepted = worker.SubmitJob(std::move(*job));
			const bool refused = !worker.SubmitJob(copy);
			const std::optional<RecognitionJobResult> miss = waitResult(worker);
			bool sawProposal = false;
			bool computeMeasured = true;
			if (miss) scheduler.Settle(miss->jobId);
			while (std::optional<RecognitionJob> next = scheduler.NextJob(kShapeOnly, true, 0))
			{
				const std::uint64_t id = next->id;
				if (!worker.SubmitJob(std::move(*next))) break;
				const std::optional<RecognitionJobResult> result = waitResult(worker);
				if (!result || result->jobId != id) break;
				sawProposal = sawProposal || (result->outcome == RecognitionJobOutcome::Proposal && result->proposal);
				if (result->proposal) computeMeasured = computeMeasured && result->proposal->computeMicroseconds >= 0;
				scheduler.Settle(id);
			}
			if (!Expect(computeMeasured, "every proposal carries its compute time")) ++failures;
			if (!Expect(accepted && refused && miss && miss->outcome == RecognitionJobOutcome::NoProposal && sawProposal,
				"the worker returns a terminal result for every job and accepts one job at a time")) ++failures;
		}
		{
			// 跨后缀仲裁不再限 30 个假设：最佳结果排在第 30 个之后时仍能选中。
			std::vector<Inkeys::CV::ShapeHypothesis> hypotheses(36);
			for (std::size_t i = 0; i < hypotheses.size(); ++i)
			{
				auto& h = hypotheses[i];
				h.model = Inkeys::CV::ShapeModelKind::Triangle; h.closed = true; h.eligible = true; h.canCorrect = true;
				h.outputType = Inkeys::CV::ShapeType::Triangle; h.quality = h.baseQuality = 0.5f; h.toleranceDip = 4.0f;
				h.rejectionReason = Inkeys::CV::ShapeRecognitionRejectReason::None;
				h.group = 1 + i / Inkeys::CV::kShapeModelKindCount;
			}
			auto& best = hypotheses.back();
			best.model = Inkeys::CV::ShapeModelKind::Rectangle; best.outputType = Inkeys::CV::ShapeType::AxisAlignedRectangle;
			best.quality = best.baseQuality = 0.95f;
			const auto selection = Inkeys::CV::SelectShapeHypothesis(hypotheses, {});
			if (!Expect(selection.index == hypotheses.size() - 1 &&
				selection.rejectionReason == Inkeys::CV::ShapeRecognitionRejectReason::None,
				"arbitration accepts more than thirty hypotheses and picks the best from a long suffix")) ++failures;
		}
		{
			// 延后落地的历史语义：o → s 已入库，纠正 o 时 s 已落下。候选副本上撤回 s 与 o，带条件标记追加 o′、追加 R、原样追加 s′：
			// 显示 R 与 s′。撤回一次只少掉 s′，再撤回显露原手绘 o′；连续重做两次回到 R 与 s′。
			CanvasRuntimeHistory history;
			const auto o = history.AppendStroke(0, Footprint(0));
			const auto s = history.AppendStroke(1, Footprint(1));
			CanvasRuntimeHistory candidate = history;
			bool built = o && s && candidate.UndoLastVisible(*s) && candidate.UndoLastVisible(*o);
			const auto copy = built ? candidate.AppendStroke(2, Footprint(0), true, true) : std::nullopt;
			const auto r = copy ? candidate.AppendStroke(3, Footprint(2), true, false) : std::nullopt;
			const auto restored = r ? candidate.AppendStroke(4, Footprint(1), true, false) : std::nullopt;
			const auto shown = [&](RenderItemId id) { const auto* item = candidate.Find(id); return item && item->active && item->visible; };
			bool ok = restored && shown(*r) && shown(*restored) && !shown(*copy) && !shown(*o) && !shown(*s) && candidate.RedoDepth() == 0;
			ok = ok && candidate.UndoLastVisible(*restored) && shown(*r) && !shown(*copy);
			ok = ok && candidate.UndoLastVisible(*r) && shown(*copy) && !shown(*r);
			ok = ok && candidate.RedoLastUndone(*r) && shown(*r) && !shown(*copy);
			ok = ok && candidate.RedoLastUndone(*restored) && shown(*r) && shown(*restored) && !shown(*copy);
			if (!Expect(ok, "deferred landing history: the later stroke is undone first, then the correction reveals the original")) ++failures;
		}
		{
			// 多组再识别的历史语义：o1ᶜ L1 o2ᶜ L2 o3ᶜ L3 o4。保留第一组的原稿，撤回 o4、L3、o3、L2、o2、L1，
			// 带条件标记追加 o2′ o3′ o4′，再追加 R：只显示 R。撤回一次显示四笔原稿，拉直线始终不出现。
			CanvasRuntimeHistory history;
			std::vector<RenderItemId> lines, originals;
			bool built = true;
			for (int i = 0; i < 3; ++i)
			{
				const auto original = history.AppendStroke(static_cast<size_t>(2 * i), Footprint(i));
				built = built && original && history.SetRenderOnlyWhenLatest(std::span<const RenderItemId>(&*original, 1), true);
				const auto line = built ? history.AppendStroke(static_cast<size_t>(2 * i + 1), Footprint(i), true, false) : std::nullopt;
				built = built && line.has_value();
				if (original) originals.push_back(*original);
				if (line) lines.push_back(*line);
			}
			const auto o4 = history.AppendStroke(6, Footprint(3));
			CanvasRuntimeHistory candidate = history;
			built = built && o4 && candidate.UndoLastVisible(*o4) && candidate.UndoLastVisible(lines[2]) &&
				candidate.UndoLastVisible(originals[2]) && candidate.UndoLastVisible(lines[1]) &&
				candidate.UndoLastVisible(originals[1]) && candidate.UndoLastVisible(lines[0]);
			std::vector<RenderItemId> copies;
			for (int i = 0; built && i < 3; ++i)
			{
				const auto copy = candidate.AppendStroke(static_cast<size_t>(7 + i), Footprint(i + 1), true, true);
				built = copy.has_value();
				if (copy) copies.push_back(*copy);
			}
			const auto r = built ? candidate.AppendStroke(10, Footprint(4), true, false) : std::nullopt;
			const auto shown = [&](RenderItemId id) { const auto* item = candidate.Find(id); return item && item->active && item->visible; };
			const auto noLines = [&] { return std::none_of(lines.begin(), lines.end(), shown); };
			bool ok = r && shown(*r) && !shown(originals[0]) && std::none_of(copies.begin(), copies.end(), shown) && noLines();
			ok = ok && candidate.UndoLastVisible(*r) && shown(originals[0]) && std::all_of(copies.begin(), copies.end(), shown) && noLines();
			ok = ok && candidate.UndoLastVisible(copies.back()) && shown(originals[0]) && !shown(copies.back()) && noLines();
			ok = ok && candidate.RedoLastUndone(copies.back()) && candidate.RedoLastUndone(*r) && shown(*r) && noLines();
			if (!Expect(ok, "multi-group re-recognition history: one undo shows every original and straightened lines never reappear")) ++failures;
		}
		{
			// 再识别事务依赖的历史语义：o1..o4（条件、隐藏）→ Q → s5。候选副本上撤回 s5 与 Q，带条件标记追加 s5′，
			// 再追加 P：只显示 P。撤回一次显示原稿与 s5′，再撤回只少掉 s5′；连续重做两次回到 P。Q 始终不出现。
			CanvasRuntimeHistory history;
			std::vector<RenderItemId> originals;
			bool built = true;
			for (int i = 0; i < 4; ++i)
			{
				const auto id = history.AppendStroke(static_cast<size_t>(i), Footprint(i));
				built = built && id.has_value();
				if (id) originals.push_back(*id);
			}
			built = built && history.SetRenderOnlyWhenLatest(originals, true);
			const auto q = history.AppendStroke(4, Footprint(4), true, false);
			const auto s5 = history.AppendStroke(5, Footprint(5));
			CanvasRuntimeHistory candidate = history;
			built = built && q && s5 && candidate.UndoLastVisible(*s5) && candidate.UndoLastVisible(*q);
			const auto copy = built ? candidate.AppendStroke(6, Footprint(5), true, true) : std::nullopt;
			const auto p = copy ? candidate.AppendStroke(7, Footprint(6), true, false) : std::nullopt;
			const auto shown = [&](RenderItemId id) { const auto* item = candidate.Find(id); return item && item->active && item->visible; };
			const auto originalsShown = [&] { return std::all_of(originals.begin(), originals.end(), shown); };
			const auto originalsHidden = [&] { return std::none_of(originals.begin(), originals.end(), shown); };
			bool ok = built && p && shown(*p) && !shown(*copy) && originalsHidden() && !shown(*q) && !shown(*s5) &&
				candidate.RedoDepth() == 0 && candidate.LastVisibleItem() == *p;
			ok = ok && candidate.UndoLastVisible(*p) && originalsShown() && shown(*copy) && !shown(*q) &&
				candidate.LastVisibleItem() == *copy;
			ok = ok && candidate.UndoLastVisible(*copy) && originalsShown() && !shown(*copy) && !shown(*q);
			ok = ok && candidate.RedoLastUndone(*copy) && originalsShown() && shown(*copy) && !shown(*q);
			ok = ok && candidate.RedoLastUndone(*p) && shown(*p) && originalsHidden() && !shown(*copy) && !shown(*q);
			if (!Expect(ok, "re-recognition history: undo twice and redo twice never shows the old correction")) ++failures;
		}
		{
			// 汇合的最坏等待：20 笔各自闭合的密集圆（每个后缀都要完整评估），识别进行中请求停止，测析构耗时。
			auto worker = std::make_unique<ShapeRecognitionWorker>(options);
			RecognitionScheduler scheduler;
			for (int k = 0; k < 20; ++k)
			{
				CvStroke circle = EllipseArc({ 400, 400 }, 200.0f + static_cast<float>(k), 150.0f, 0, 0, 360, 1.5f);
				CvStroke dense;
				for (std::size_t i = 1; i < circle.size(); ++i)
					for (int j = 0; j < 4; ++j)
					{
						const float t = static_cast<float>(j) / 4.0f;
						dense.push_back({ circle[i - 1].x + (circle[i].x - circle[i - 1].x) * t,
							circle[i - 1].y + (circle[i].y - circle[i - 1].y) * t, circle[i].width });
					}
				scheduler.AcceptRecord(record(dense, 200 + static_cast<std::uint64_t>(k), 201 + static_cast<std::uint64_t>(k)), 0);
			}
			// 跳到最后一笔作末尾：前 19 笔逐个结算掉（不计算），最后一个任务带着全部 20 笔。
			std::optional<RecognitionJob> heavy;
			while (std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0))
			{
				if (job->entries.size() == 20) { heavy = std::move(job); break; }
				scheduler.Settle(job->id);
			}
			const bool submitted = heavy && worker->SubmitJob(std::move(*heavy));
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			const auto stopStart = std::chrono::steady_clock::now();
			worker.reset();
			const double joinMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stopStart).count();
			std::cout << "[Draw3ShapeRecognition] worker_join_ms=" << joinMs << '\n';
			if (!Expect(submitted && joinMs < 3000.0, "stopping mid-recognition joins within a bounded wait")) ++failures;
		}
		{
			// 取消：在途任务被取消后仍交回终态（取消或已经算完），之后可以接下一个任务。
			ShapeRecognitionWorker worker(options);
			RecognitionScheduler scheduler;
			for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], 300 + i, 301 + i), 0);
			std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0);
			const std::uint64_t id = job ? job->id : 0;
			const bool submitted = job && worker.SubmitJob(std::move(*job));
			worker.CancelJob(id);
			const std::optional<RecognitionJobResult> result = waitResult(worker);
			if (result) scheduler.Settle(result->jobId);
			std::optional<RecognitionJob> next = scheduler.NextJob(kShapeOnly, true, 0);
			const bool resubmitted = next && worker.SubmitJob(std::move(*next));
			if (!Expect(submitted && result && result->jobId == id && resubmitted,
				"a cancelled job still returns a terminal result and the worker accepts the next job")) ++failures;
		}
		{
			// 暂停（后台识别优先级“低”时画布有接触）：计算停在检查点不交回，恢复后交回，结果与不暂停时相同。
			RecognitionScheduler scheduler;
			for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], 400 + i, 401 + i), 0);
			std::optional<RecognitionJob> job;
			while ((job = scheduler.NextJob(kShapeOnly, true, 0)) && job->entries.size() < edges.size()) scheduler.Settle(job->id);
			bool referenceCancelled = false;
			const std::optional<RecognitionProposal> reference = job ? RecognizeJob(*job, nullptr, referenceCancelled, nullptr) : std::nullopt;
			ShapeRecognitionWorker worker(options);
			worker.SetPaused(true);
			const std::uint64_t id = job ? job->id : 0;
			const bool submitted = job && worker.SubmitJob(std::move(*job));
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			const bool heldWhilePaused = !worker.TakeResult().has_value();
			worker.SetPaused(false);
			const std::optional<RecognitionJobResult> result = waitResult(worker);
			const bool same = result && result->jobId == id && result->outcome == RecognitionJobOutcome::Proposal &&
				result->proposal && reference && result->proposal->result && reference->result &&
				result->proposal->result->type == reference->result->type &&
				result->proposal->result->quality == reference->result->quality &&
				result->proposal->sourceOrigins == reference->sourceOrigins;
			if (!Expect(submitted && heldWhilePaused && same && result->proposal->pausedMicroseconds >= 100000,
				"a paused job waits at a checkpoint and resumes with the same proposal")) ++failures;
		}
		{
			// 暂停中取消：被取消的任务醒来交回终态。
			RecognitionScheduler scheduler;
			for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], 500 + i, 501 + i), 0);
			std::optional<RecognitionJob> job;
			while ((job = scheduler.NextJob(kShapeOnly, true, 0)) && job->entries.size() < edges.size()) scheduler.Settle(job->id);
			ShapeRecognitionWorker worker(options);
			worker.SetPaused(true);
			const std::uint64_t id = job ? job->id : 0;
			const bool submitted = job && worker.SubmitJob(std::move(*job));
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			worker.CancelJob(id);
			const std::optional<RecognitionJobResult> result = waitResult(worker);
			if (!Expect(submitted && result && result->jobId == id && result->outcome == RecognitionJobOutcome::Cancelled,
				"cancelling a paused job wakes it and returns a cancelled terminal result")) ++failures;
		}
		{
			// 暂停中停止：析构汇合不被暂停卡住。
			auto worker = std::make_unique<ShapeRecognitionWorker>(options);
			RecognitionScheduler scheduler;
			for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], 600 + i, 601 + i), 0);
			std::optional<RecognitionJob> job;
			while ((job = scheduler.NextJob(kShapeOnly, true, 0)) && job->entries.size() < edges.size()) scheduler.Settle(job->id);
			worker->SetPaused(true);
			const bool submitted = job && worker->SubmitJob(std::move(*job));
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			const auto stopStart = std::chrono::steady_clock::now();
			worker.reset();
			const double joinMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stopStart).count();
			if (!Expect(submitted && joinMs < 1000.0, "stopping a paused worker joins promptly")) ++failures;
		}
		{
			// 停止：析构汇合，不遗留线程（走到这里即通过）。
			auto worker = std::make_unique<ShapeRecognitionWorker>(options);
			RecognitionScheduler scheduler;
			for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], 70 + i, 71 + i), 0);
			if (std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0)) (void)worker->SubmitJob(std::move(*job));
			worker->RequestStop();
			worker.reset();
			if (!Expect(true, "stopping joins the worker thread")) ++failures;
		}
		{
			// 优先级随任务档位切换；停止后提升到绘制线程的工作优先级，否则处理器占满时退出要等它几秒。
			ShapeRecognitionWorker worker(options);
			const auto priority = [&] { return worker.ThreadPriorityForTesting(); };
			const auto submit = [&](RecognitionPriority level, std::uint64_t origin)
			{
				RecognitionScheduler scheduler;
				for (std::size_t i = 0; i < edges.size(); ++i) scheduler.AcceptRecord(record(edges[i], origin + i, origin + 1 + i), 0);
				std::optional<RecognitionJob> job = scheduler.NextJob(kShapeOnly, true, 0);
				if (!job) return false;
				job->priority = level;
				return worker.SubmitJob(std::move(*job));
			};
			if (!Expect(priority() == THREAD_PRIORITY_BELOW_NORMAL, "a new recognition worker runs below normal priority")) ++failures;
			if (!Expect(submit(RecognitionPriority::Standard, 700) && priority() == THREAD_PRIORITY_NORMAL && waitResult(worker),
				"a standard job runs at normal priority")) ++failures;
			if (!Expect(submit(RecognitionPriority::Low, 800) && priority() == THREAD_PRIORITY_BELOW_NORMAL,
				"a low priority job lowers the worker again")) ++failures;
			worker.RequestStop(); // 低优先级任务可能还在计算
			if (!Expect(priority() == THREAD_PRIORITY_ABOVE_NORMAL, "stopping raises the worker to the drawing thread priority")) ++failures;
			// 先等在途任务交回终态，否则拒收可能只是因为线程还忙，测不到停止判断。
			// 停止时交回未开始的任务不发唤醒，这里直接轮询。
			bool returned = false;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			while (!(returned = worker.TakeResult().has_value()) && std::chrono::steady_clock::now() < deadline)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			if (!Expect(returned && !submit(RecognitionPriority::Low, 900) && priority() == THREAD_PRIORITY_ABOVE_NORMAL,
				"a job rejected after stopping does not lower the worker")) ++failures;
		}
		return failures;
	}
}

namespace
{
	// 停留纠正：停留判定（动态窗口、重新武装、设备档阈值）与识别的停留模式。
	int RunDwellTests()
	{
		namespace Dwell = Inkeys::Drawing::Draw3::Dwell;
		using Inkeys::CV::LineRejectReason;
		int failures = 0;
		const auto check = [&](bool condition, std::string_view name, std::source_location where = std::source_location::current()) { if (!Expect(condition, name, where)) ++failures; };
		constexpr double rate = 120.0;
		{
			// 先画 200 px，再停住：不足 1 秒不触发，满 1 秒触发一次并锁存。
			Dwell::Detector detector;
			detector.Reset(6.0f, 64.0f);
			double t = 0.0;
			for (int i = 0; i <= 60; ++i, t += 1.0 / rate) detector.Observe(100.0f + i * 200.0f / 60.0f, 100.0f, t);
			const double stop = t;
			for (; t < stop + 0.9; t += 1.0 / rate) detector.Observe(300.0f, 100.0f, t);
			check(!detector.Poll(t), "dwell does not trigger before the hold time");
			for (; t < stop + 1.05; t += 1.0 / rate) detector.Observe(300.0f, 100.0f, t);
			check(detector.Poll(t), "dwell triggers after holding still for one second");
			check(!detector.Poll(t + 0.5), "dwell triggers only once per still period");
			float x = 0.0f, y = 0.0f;
			check(detector.HoldPoint(x, y) && std::abs(x - 300.0f) < 0.5f && std::abs(y - 100.0f) < 0.5f, "the hold point is the still position");
			// 离开停留范围后重新武装，再次停留可以再触发。
			const std::uint64_t epoch = detector.Epoch();
			for (int i = 1; i <= 30; ++i, t += 1.0 / rate) detector.Observe(300.0f + i * 2.0f, 100.0f, t);
			check(detector.Epoch() != epoch && !detector.Triggered(), "leaving the hold area re-arms the detector");
			const double again = t;
			for (; t < again + 1.05; t += 1.0 / rate) detector.Observe(360.0f, 100.0f, t);
			check(detector.Poll(t), "a second hold in the same stroke triggers again");
		}
		{
			// 停住时窗口内抖动不超过阈值：照样触发；静止到数位板不再上报时，靠每帧的时间检查触发。
			Dwell::Detector detector;
			detector.Reset(6.0f, 64.0f);
			double t = 0.0;
			for (int i = 0; i <= 60; ++i, t += 1.0 / rate) detector.Observe(100.0f + i * 2.0f, 100.0f, t);
			const double stop = t;
			int k = 0;
			for (; t < stop + 0.5; t += 1.0 / rate, ++k)
				detector.Observe(220.0f + ((k * 7) % 5 - 2) * 0.9f, 100.0f + ((k * 3) % 5 - 2) * 0.9f, t);
			check(!detector.Poll(t), "jitter within the threshold does not trigger early");
			check(detector.Poll(stop + 1.1), "jitter within the threshold still counts as holding (polled without new samples)");
		}
		{
			// 缓慢移动：1 秒内位移超过阈值，不算停留（动态窗口）。
			Dwell::Detector detector;
			detector.Reset(6.0f, 64.0f);
			double t = 0.0;
			bool triggered = false;
			for (int i = 0; i <= 60; ++i, t += 1.0 / rate) detector.Observe(100.0f + i * 2.0f, 100.0f, t);
			const float base = 220.0f;
			for (int i = 0; i < static_cast<int>(3.0 * rate); ++i, t += 1.0 / rate)
			{
				detector.Observe(base + static_cast<float>(i) * 10.0f / static_cast<float>(rate), 100.0f, t);
				triggered = triggered || detector.Poll(t);
			}
			check(!triggered, "slow drift beyond the threshold within one second is not a hold");
		}
		{
			// 断触续接：旧窗口作废、重新武装，新接触要重新停满 1 秒；整笔路径长度保留。
			Dwell::Detector detector;
			detector.Reset(6.0f, 64.0f);
			double t = 0.0;
			for (int i = 0; i <= 60; ++i, t += 1.0 / rate) detector.Observe(100.0f + i * 2.0f, 100.0f, t);
			const double stop = t;
			for (; t < stop + 0.95; t += 1.0 / rate) detector.Observe(220.0f, 100.0f, t);
			const std::uint64_t epoch = detector.Epoch();
			const double path = detector.PathLength();
			detector.Restart();
			const double resumed = t + 0.05;
			detector.Observe(221.0f, 100.0f, resumed);
			check(detector.Epoch() != epoch && detector.PathLength() == path && !detector.Poll(resumed + 0.2),
				"a reconnected contact restarts the hold window but keeps the stroke path");
			check(detector.Poll(resumed + 1.05), "the reconnected contact triggers after its own full hold");
		}
		{
			// 路径太短（刚落笔就按住）：不触发。
			Dwell::Detector detector;
			detector.Reset(6.0f, 64.0f);
			double t = 0.0;
			for (; t < 1.5; t += 1.0 / rate) detector.Observe(100.0f, 100.0f, t);
			check(!detector.Poll(t), "holding right after pen-down does not trigger");
		}
		{
			// 设备档阈值（DIP）。
			check(std::abs(Dwell::ResolveDiameterDip(Dwell::DeviceClass::ScreenPen, true, 0.25f, 0.0f) - 6.0f) < 1e-4f &&
				Dwell::ResolveDiameterDip(Dwell::DeviceClass::ScreenPen, false, 0.0f, 0.0f) == 6.0f &&
				Dwell::ResolveDiameterDip(Dwell::DeviceClass::DirectTouch, false, 0.0f, 0.0f) == 12.0f &&
				Dwell::ResolveDiameterDip(Dwell::DeviceClass::Indirect, true, 0.25f, 0.0f) == 4.0f &&
				std::abs(Dwell::ResolveDiameterDip(Dwell::DeviceClass::LargeScreen, true, 1.0f, 0.0f) - 4.0f) < 1e-4f &&
				std::abs(Dwell::ResolveDiameterDip(Dwell::DeviceClass::LargeScreen, false, 0.0f, 2160.0f) - 7.992f) < 1e-3f &&
				Dwell::ResolveDiameterDip(Dwell::DeviceClass::DirectTouch, true, 0.01f, 0.0f) == 48.0f,
				"dwell diameter thresholds follow the device class and clamp");
		}
		{
			// 停留模式的直线判定：去掉抬起样本，终点取停留点；不看速度，偏离放宽，几何判定照常。
			const auto judgeDwell = [](SyntheticStroke stroke)
			{
				stroke.input.pop_back(); // 还没有抬起
				Inkeys::CV::LineRecognitionInput input;
				input.points = stroke.points;
				input.input = stroke.input;
				input.motionComplete = false;
				input.startTime = 100.0;
				input.dwell = true;
				input.holdPoint = { stroke.points.back().x, stroke.points.back().y, 0.0f };
				return Inkeys::CV::RecognizeLine(input);
			};
			const auto segment = [](CvPoint a, CvPoint b)
			{
				return [a, b](double s) { return CvPoint{ static_cast<float>(a.x + (b.x - a.x) * s), static_cast<float>(a.y + (b.y - a.y) * s), 3.0f }; };
			};
			const auto flat = judgeDwell(Synthesize(segment({ 100, 300 }, { 500, 300 }), { { 0, 1, 0.4, 1 } }, 1.0));
			check(flat.accepted && flat.end.x == 500.0f && flat.end.y == 300.0f,
				"a dwell line drawn at constant speed is straightened to the hold point");
			const auto bow = [](double s) { return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 72 * s * (1 - s)), 3.0f }; };
			check(judgeDwell(Synthesize(bow, { { 0, 1, 0.9, 2 } }, 1.0)).accepted,
				"a shallow bow traced at plateau speed is straightened on dwell (speed is not considered)");
			const auto bent = [](double s)
			{
				const double t = std::tan(15.0 * 3.14159265358979 / 180.0);
				if (s < 0.5) return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 400 * s * t), 3.0f };
				return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 400 * (1 - s) * t), 3.0f };
			};
			const auto corner = judgeDwell(Synthesize(bent, { { 0, 1, 0.6, 0 } }, 1.0));
			check(!corner.accepted && corner.reason == LineRejectReason::Corner, "a bent stroke is not straightened on dwell");
			const auto deep = [](double s) { return CvPoint{ static_cast<float>(100 + 400 * s), static_cast<float>(300 - 240 * s * (1 - s)), 3.0f }; };
			const auto arc = judgeDwell(Synthesize(deep, { { 0, 1, 0.6, 0 } }, 1.0));
			if (!Expect(!arc.accepted, "a clear arc is not straightened on dwell"))
			{
				std::cout << "  reason=" << Inkeys::CV::LineRejectReasonName(arc.reason) << " dev=" << arc.features.maxDeviation <<
					" tol=" << arc.features.tolerance << '\n';
				++failures;
			}
		}
		{
			// 形状门槛：停留模式放宽轮廓带与最低置信度，最小短边减半，其余不变。
			Inkeys::CV::ShapeRecognitionContext lift;
			lift.inputClass = Inkeys::CV::ShapeInputClass::ScreenPen;
			Inkeys::CV::ShapeRecognitionContext dwell = lift;
			dwell.dwell = true;
			const auto a = Inkeys::CV::ResolveShapeRecognitionThresholds(lift);
			const auto b = Inkeys::CV::ResolveShapeRecognitionThresholds(dwell);
			check(b.minimumEdgeBandDip > a.minimumEdgeBandDip && b.maximumEdgeBandDip > a.maximumEdgeBandDip &&
				b.edgeBandShortSideRatio > a.edgeBandShortSideRatio && b.minimumConfidence < a.minimumConfidence &&
				b.minimumShortSideDip == 0.5f * a.minimumShortSideDip &&
				b.minimumShortSideWidthMultiple == a.minimumShortSideWidthMultiple &&
				b.maximumGapPerimeterRatio == a.maximumGapPerimeterRatio,
				"dwell relaxes the shape error thresholds and halves the minimum short side");
		}
		return failures;
	}

	// 多笔线形：虚线、多笔直线、延伸与相邻拼接（默认上下文：桌面·间接档，单位 DIP = px）。
	int RunLineGroupTests()
	{
		using Inkeys::CV::LineGroupRejectReason;
		int failures = 0;
		const auto check = [&](bool condition, std::string_view name, const Inkeys::CV::LineGroupResult* result = nullptr, std::source_location where = std::source_location::current())
		{
			if (Expect(condition, name, where)) return;
			++failures;
			if (result)
				std::cout << "  accepted=" << result->accepted << " reason=" << Inkeys::CV::LineGroupRejectReasonName(result->reason) <<
					" piece_reason=" << Inkeys::CV::LineRejectReasonName(result->features.pieceReason) <<
					" start=(" << result->start.x << "," << result->start.y << ") end=(" << result->end.x << "," << result->end.y << ")\n";
		};
		const auto segment = [](CvPoint a, CvPoint b)
		{
			return [a, b](double s) { return CvPoint{ static_cast<float>(a.x + (b.x - a.x) * s), static_cast<float>(a.y + (b.y - a.y) * s), 3.0f }; };
		};
		const auto approx = [](float a, float b, float tolerance = 1.5f) { return std::abs(a - b) <= tolerance; };
		// 一组笔：每笔一段直线（钟形或指定剖面），起点时刻依次排开；strokes 保存数据，pieces 引用它。
		struct Group
		{
			std::vector<SyntheticStroke> strokes;
			std::vector<Inkeys::CV::LinePiece> pieces;
		};
		const auto build = [&](const std::vector<std::pair<CvPoint, CvPoint>>& lines, double duration = 0.15, double pause = 0.2,
			int profile = 0)
		{
			Group group;
			group.strokes.reserve(lines.size());
			for (const auto& [a, b] : lines) group.strokes.push_back(Synthesize(segment(a, b), { { 0, 1, duration, profile } }));
			double time = 100.0;
			for (const SyntheticStroke& stroke : group.strokes)
			{
				Inkeys::CV::LinePiece piece;
				piece.points = stroke.points;
				piece.modeled = stroke.modeled;
				piece.input = stroke.input;
				piece.motionComplete = true;
				piece.startTime = time;
				piece.endTime = time + stroke.input.back().time;
				group.pieces.push_back(piece);
				time = piece.endTime + pause;
			}
			return group;
		};
		const auto dashes = [&](CvPoint origin, double angleDegrees, const std::vector<double>& lengths, const std::vector<double>& gaps,
			bool reverse = false, double pause = 0.2)
		{
			const double angle = angleDegrees * 3.14159265358979 / 180.0;
			const double cx = std::cos(angle), cy = std::sin(angle);
			std::vector<std::pair<CvPoint, CvPoint>> lines;
			double at = 0.0;
			for (std::size_t i = 0; i < lengths.size(); ++i)
			{
				const CvPoint a{ static_cast<float>(origin.x + cx * at), static_cast<float>(origin.y + cy * at), 3.0f };
				at += lengths[i];
				const CvPoint b{ static_cast<float>(origin.x + cx * at), static_cast<float>(origin.y + cy * at), 3.0f };
				lines.push_back(reverse ? std::pair{ b, a } : std::pair{ a, b });
				if (i < gaps.size()) at += gaps[i];
			}
			if (reverse) std::reverse(lines.begin(), lines.end());
			return build(lines, 0.15, pause);
		};
		const auto dashed = [&](const Group& group, std::size_t leading = 0)
		{
			Inkeys::CV::DashedLineInput input;
			input.pieces = group.pieces;
			input.leadingGroupCount = leading;
			return Inkeys::CV::RecognizeDashedLine(input);
		};
		{
			const Group group = dashes({ 100, 300 }, 0, { 30, 30, 30, 30, 30 }, { 15, 15, 15, 15 });
			const auto result = dashed(group);
			check(result.accepted && approx(result.start.x, 100) && approx(result.start.y, 300) && approx(result.end.x, 310) && approx(result.end.y, 300),
				"five evenly spaced dashes become one dashed line between the outer ends", &result);
			check(result.accepted && approx(result.dashLength, 30) && approx(result.dashGap, 15),
				"a dashed line reports the average drawn dash length and gap", &result);
		}
		{
			// 节长拟合：线长正好是 3 节 2 隔时原样保留；线长变了按平均密度取整、同比例伸缩，首尾仍是完整一节。
			const auto same = Inkeys::CV::FitDashPattern(120.0, 30.0, 15.0, 3.0);
			check(same.valid && same.count == 3 && approx(same.dashUnits, 10.0f, 1e-4f) && approx(same.gapUnits, 5.0f, 1e-4f),
				"a dashed line keeps the drawn dash count and lengths when its length is unchanged");
			const auto longer = Inkeys::CV::FitDashPattern(200.0, 30.0, 15.0, 3.0);
			const double filled = longer.count * longer.dashUnits * 3.0 + (longer.count - 1) * longer.gapUnits * 3.0;
			check(longer.valid && longer.count == 5 && std::abs(filled - 200.0) < 1e-3,
				"a lengthened dashed line still starts and ends with a whole dash");
			const auto thick = Inkeys::CV::FitDashPattern(120.0, 30.0, 2.0, 3.0);
			// 中心间隔大于一个线宽，圆头之间仍留出可见间隔。
			check(thick.valid && thick.gapUnits > 1.0f, "a dash gap narrower than the round caps is widened");
			check(!Inkeys::CV::FitDashPattern(100.0, 0.0, 15.0, 3.0).valid, "a dash fit without a dash length is invalid");
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 30, 30, 30 }, { 15, 15 }, true));
			check(result.accepted && approx(result.start.x, 220) && approx(result.end.x, 100), "dashes drawn right to left keep the drawing direction", &result);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 30, { 25, 32, 28, 30 }, { 14, 18, 15 }));
			check(result.accepted, "slanted dashes with natural length variation are a dashed line", &result);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 4, 4, 4, 4, 4 }, { 10, 10, 10, 10 }));
			check(!result.accepted && result.reason == LineGroupRejectReason::Dot, "a dotted line is not a dashed line", &result);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 30, 30, 30, 100 }, { 15, 15, 15 }));
			check(!result.accepted && result.reason == LineGroupRejectReason::SegmentTooLong, "a piece above the dash maximum is not a dash", &result);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 20, 20, 20, 60 }, { 12, 12, 12 }));
			check(!result.accepted && result.reason == LineGroupRejectReason::SegmentTooLong,
				"an impatient long piece among short dashes is rejected", &result);
		}
		{
			// 折线：前三节水平，后三节转 20°。
			const Group group = dashes({ 100, 300 }, 0, { 30, 30, 30 }, { 15, 15 });
			const Group tail = dashes({ 250, 300 }, 20, { 30, 30, 30 }, { 15, 15 });
			std::vector<std::pair<CvPoint, CvPoint>> lines;
			for (const Group* part : { &group, &tail })
				for (const SyntheticStroke& stroke : part->strokes) lines.push_back({ stroke.points.front(), stroke.points.back() });
			const auto result = dashed(build(lines));
			check(!result.accepted, "dashes along a polyline are not a dashed line", &result);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 30, 30, 30, 30 }, { 2, 2, 2 }));
			check(!result.accepted && result.reason == LineGroupRejectReason::GapTooSmall,
				"a line drawn in touching pieces is not a dashed line", &result);
		}
		{
			const auto result = dashed(build({ { { 100, 300 }, { 130, 300 } }, { { 190, 300 }, { 220, 300 } }, { { 145, 300 }, { 175, 300 } } }));
			check(!result.accepted && result.reason == LineGroupRejectReason::Order, "dashes drawn out of order are rejected", &result);
		}
		{
			// “三”：三条平行的横。
			const auto result = dashed(build({ { { 100, 300 }, { 160, 300 } }, { { 100, 320 }, { 160, 320 } }, { { 100, 340 }, { 160, 340 } } }));
			check(!result.accepted, "parallel strokes stacked like a character are not a dashed line", &result);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 30, 30, 30, 30 }, { 15, 15, 120 }));
			check(!result.accepted && result.reason == LineGroupRejectReason::GapTooLarge, "a gap far larger than the dashes ends the line", &result);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 30, 30, 30, 30 }, { 10, 10, 40 }));
			check(!result.accepted && result.reason == LineGroupRejectReason::GapIrregular, "an irregular gap is rejected", &result);
		}
		{
			const Group slowGroup = dashes({ 100, 300 }, 0, { 30, 30, 30 }, { 15, 15 }, false, 1.5);
			const auto slow = dashed(slowGroup);
			check(!slow.accepted && slow.reason == LineGroupRejectReason::TimeGap, "pieces more than one second apart are not one dashed line", &slow);
			// 前三节正常（已落地的虚线组），只有第四节之前停了很久：组到第一条新节不查时间，新节之间照查。
			Group group = dashes({ 100, 300 }, 0, { 30, 30, 30, 30 }, { 15, 15, 15 });
			for (std::size_t i = 3; i < group.pieces.size(); ++i) { group.pieces[i].startTime += 5.0; group.pieces[i].endTime += 5.0; }
			const auto plain = dashed(group);
			check(!plain.accepted && plain.reason == LineGroupRejectReason::TimeGap, "a long pause before the fourth dash breaks a fresh dashed line", &plain);
			const auto extended = dashed(group, 3);
			check(extended.accepted, "the pause after a landed dashed line does not count when extending it", &extended);
		}
		{
			const auto result = dashed(dashes({ 100, 300 }, 0, { 10, 10, 10 }, { 8, 8 }));
			check(!result.accepted && result.reason == LineGroupRejectReason::TooShort, "a tiny dashed group below the minimum span is rejected", &result);
		}

		const auto multi = [&](const Group& group, bool anchor = false, CvPoint anchorStart = {}, CvPoint anchorEnd = {})
		{
			Inkeys::CV::MultiStrokeLineInput input;
			input.pieces = group.pieces;
			input.hasAnchor = anchor;
			input.anchorStart = anchorStart;
			input.anchorEnd = anchorEnd;
			input.anchorWidth = 3.0f;
			return Inkeys::CV::RecognizeMultiStrokeLine(input);
		};
		{
			const auto result = multi(build({ { { 100, 300 }, { 250, 300 } }, { { 255, 300 }, { 405, 300 } } }, 0.5));
			check(result.accepted && approx(result.start.x, 100) && approx(result.end.x, 405), "two collinear touching strokes become one line", &result);
		}
		{
			const auto result = multi(build({ { { 100, 300 }, { 250, 300 } }, { { 200, 301 }, { 420, 301 } } }, 0.5));
			check(result.accepted && approx(result.end.x, 420, 2.0f), "an overlapping continuation extends the line", &result);
		}
		{
			const auto result = multi(build({ { { 100, 300 }, { 300, 300 } }, { { 303, 300 }, { 330, 300 } } }, 0.5));
			check(result.accepted && result.features.measured == 1, "a short piece is exempt from the motion checks", &result);
		}
		{
			const auto result = multi(build({ { { 100, 300 }, { 150, 300 } }, { { 152, 300 }, { 202, 300 } }, { { 204, 300 }, { 254, 300 } } }, 0.3));
			check(!result.accepted && result.reason == LineGroupRejectReason::MotionUnmeasured,
				"a line made only of short pieces has no motion evidence", &result);
		}
		{
			Group group = build({ { { 100, 300 }, { 250, 300 } } }, 0.3, 0.2, 1);
			const Group second = build({ { { 255, 300 }, { 405, 300 } } }, 0.5);
			group.strokes.push_back(second.strokes.front());
			group.pieces.clear();
			double time = 100.0;
			for (const SyntheticStroke& stroke : group.strokes)
			{
				Inkeys::CV::LinePiece piece{ stroke.points, stroke.modeled, stroke.input, true, time, time + stroke.input.back().time };
				group.pieces.push_back(piece);
				time = piece.endTime + 0.2;
			}
			const auto result = multi(group);
			check(!result.accepted && result.reason == LineGroupRejectReason::Motion && result.features.failedPiece == 0,
				"a flick piece still fails the per-piece motion checks", &result);
		}
		{
			const auto result = multi(build({ { { 100, 300 }, { 250, 300 } }, { { 250, 300 }, { 380, 225 } } }, 0.5));
			check(!result.accepted, "two strokes meeting at a corner are not one line", &result);
		}
		{
			// 两段短节隔着虚线间隔：第三节还没画，先不合成实线。
			const auto result = multi(build({ { { 100, 300 }, { 170, 300 } }, { { 180, 300 }, { 250, 300 } } }, 0.3));
			check(!result.accepted && result.reason == LineGroupRejectReason::DashLike, "two short pieces at a dash gap are left for the dashed judgement", &result);
		}
		{
			// 沿线来回的一笔（弦长接近零）不能当延伸。
			const SyntheticStroke back = Synthesize(segment({ 310, 300 }, { 350, 300 }), { { 0, 1, 0.15, 0 }, { 1, 0, 0.15, 0 } });
			Group group;
			group.strokes.push_back(back);
			group.pieces.push_back({ group.strokes.back().points, group.strokes.back().modeled, group.strokes.back().input, true, 100.0, 100.4 });
			const auto result = multi(group, true, { 0, 300 }, { 300, 300 });
			check(!result.accepted && result.reason == LineGroupRejectReason::Backtrack, "a back-and-forth stroke at the line end is not an extension", &result);
		}
		{
			// 三段短笔，其中一个接头相接：不可能成虚线，三笔合成实线。
			const auto result = multi(build({ { { 100, 300 }, { 170, 300 } }, { { 180, 300 }, { 250, 300 } }, { { 250, 300 }, { 320, 300 } } }, 0.3));
			check(result.accepted && result.features.pieceCount == 3, "short pieces with a touching joint cannot be dashed and merge into one line", &result);
		}
		{
			// 第三笔超出节长：这组不可能再成虚线，三笔照常合成实线。
			const auto result = multi(build({ { { 100, 300 }, { 170, 300 } }, { { 180, 300 }, { 250, 300 } }, { { 250, 300 }, { 400, 300 } } }, 0.3));
			check(result.accepted, "a long third piece rules out a dashed line, so the pieces merge into a solid line", &result);
		}
		{
			const auto result = multi(build({ { { 301, 300 }, { 309, 300 } } }, 0.05), true, { 0, 300 }, { 300, 300 });
			check(result.accepted && approx(result.end.x, 309), "a tiny stroke at the end extends the straightened line", &result);
		}
		{
			const auto bend = [](double s) { return CvPoint{ static_cast<float>(305 + 26 * s), static_cast<float>(300 - 36 * s * (1 - s)), 3.0f }; };
			Group group;
			group.strokes.push_back(Synthesize(bend, { { 0, 1, 0.15, 0 } }));
			group.pieces.push_back({ group.strokes.back().points, group.strokes.back().modeled, group.strokes.back().input, true, 100.0, 100.2 });
			const auto result = multi(group, true, { 0, 300 }, { 300, 300 });
			check(result.reason != LineGroupRejectReason::Backtrack, "a sideways bend that keeps moving forward is not a backtrack", &result);
		}
		{
			const auto result = multi(build({ { { 100, 300 }, { 250, 300 } }, { { 290, 300 }, { 440, 300 } } }, 0.5));
			check(!result.accepted && result.reason == LineGroupRejectReason::Disconnected, "a gap beyond the join limit keeps strokes apart", &result);
		}
		{
			const auto result = multi(build({ { { 100, 300 }, { 250, 300 } }, { { 240, 330 }, { 400, 330 } } }, 0.5));
			check(!result.accepted, "parallel offset strokes are not one line", &result);
		}
		{
			const SyntheticStroke back = Synthesize(segment({ 100, 300 }, { 250, 300 }), { { 0, 1, 0.4, 0 }, { 1, 0.7, 0.2, 0 } });
			Group group = build({ { { 245, 300 }, { 395, 300 } } }, 0.5);
			group.strokes.insert(group.strokes.begin(), back);
			group.pieces.clear();
			double time = 100.0;
			for (const SyntheticStroke& stroke : group.strokes)
			{
				Inkeys::CV::LinePiece piece{ stroke.points, stroke.modeled, stroke.input, true, time, time + stroke.input.back().time };
				group.pieces.push_back(piece);
				time = piece.endTime + 0.2;
			}
			const auto result = multi(group);
			check(!result.accepted && result.reason == LineGroupRejectReason::Backtrack, "a piece that doubles back on itself is rejected", &result);
		}
		{
			const auto result = multi(build({ { { 405, 300 }, { 440, 301 } } }, 0.1), true, { 100, 300 }, { 400, 300 });
			check(result.accepted && approx(result.start.x, 100) && approx(result.start.y, 300) && approx(result.end.x, 440) && approx(result.end.y, 300),
				"a short stroke after a straightened line extends it along its own direction", &result);
		}
		{
			const auto result = multi(build({ { { 95, 300 }, { 60, 299 } } }, 0.1), true, { 100, 300 }, { 400, 300 });
			check(result.accepted && approx(result.start.x, 60) && approx(result.end.x, 400), "the line can also be extended at its start", &result);
		}
		{
			const auto result = multi(build({ { { 200, 300 }, { 300, 300 } } }, 0.2), true, { 100, 300 }, { 400, 300 });
			check(!result.accepted && result.reason == LineGroupRejectReason::NoExtension, "a stroke drawn over the line does not extend it", &result);
		}
		{
			const auto result = multi(build({ { { 95, 301 }, { 410, 301 } } }, 0.5), true, { 100, 300 }, { 400, 300 });
			check(!result.accepted && result.reason == LineGroupRejectReason::NoExtension,
				"redrawing the same line slightly longer does not swallow it into the original", &result);
		}
		{
			const auto result = multi(build({ { { 100, 300 }, { 400, 300 } }, { { 395, 302 }, { 102, 302 } } }, 0.5));
			check(!result.accepted && result.reason == LineGroupRejectReason::Retrace, "retracing a stroke is not a continuation", &result);
		}
		{
			const auto result = multi(build({ { { 405, 300 }, { 440, 330 } } }, 0.1), true, { 100, 300 }, { 400, 300 });
			check(!result.accepted && result.reason == LineGroupRejectReason::Direction, "a stroke leaving at an angle does not extend the line", &result);
		}

		const Inkeys::CV::LineUnits units{};
		{
			const auto result = Inkeys::CV::SnapLineToNeighbor({ 305, 302 }, { 500, 310 }, { 100, 300 }, { 300, 300 }, units);
			if (!Expect(result.snapped && result.nearEnd == 0 && approx(result.start.x, 300) && approx(result.start.y, 300) &&
				approx(result.end.x, 500) && approx(result.end.y, 300), "a new line next to the previous end is snapped onto its extension")) ++failures;
		}
		{
			const auto result = Inkeys::CV::SnapLineToNeighbor({ 500, 310 }, { 305, 302 }, { 100, 300 }, { 300, 300 }, units);
			if (!Expect(result.snapped && result.nearEnd == 1 && approx(result.end.x, 300) && approx(result.start.x, 500) && approx(result.start.y, 300),
				"snapping keeps the new line's own direction")) ++failures;
		}
		{
			const auto result = Inkeys::CV::SnapLineToNeighbor({ 95, 300 }, { -100, 302 }, { 100, 300 }, { 300, 300 }, units);
			if (!Expect(result.snapped && approx(result.start.x, 100) && approx(result.end.x, -100) && approx(result.end.y, 300),
				"a line can be snapped to the previous line's start")) ++failures;
		}
		{
			const auto result = Inkeys::CV::SnapLineToNeighbor({ -100, 302 }, { 95, 300 }, { 100, 300 }, { 300, 300 }, units);
			if (!Expect(result.snapped && result.nearEnd == 1 && approx(result.end.x, 100) && approx(result.start.x, -100) &&
				approx(result.start.y, 300), "a new line ending at the previous line's start is snapped")) ++failures;
		}
		if (!Expect(!Inkeys::CV::SnapLineToNeighbor({ 305, 300 }, { 500, 380 }, { 100, 300 }, { 300, 300 }, units).snapped,
			"a line at a different angle is not snapped")) ++failures;
		if (!Expect(!Inkeys::CV::SnapLineToNeighbor({ 305, 300 }, { 500, 330 }, { 100, 300 }, { 300, 300 }, units).snapped,
			"a far end too far from the extension is not snapped")) ++failures;
		if (!Expect(!Inkeys::CV::SnapLineToNeighbor({ 305, 300 }, { 200, 300 }, { 100, 300 }, { 300, 300 }, units).snapped,
			"a line folding back over the previous one is not snapped")) ++failures;
		if (!Expect(!Inkeys::CV::SnapLineToNeighbor({ 340, 300 }, { 500, 300 }, { 100, 300 }, { 300, 300 }, units).snapped,
			"a line starting away from the previous end is not snapped")) ++failures;
		{
			// 箭头头部：杆默认 100→400（y = 300，线宽 3），头部各笔是折线（每 1 px 取一点，笔宽 3）。
			using Inkeys::CV::ArrowRejectReason;
			const auto polyline = [](std::initializer_list<CvPoint> corners)
			{
				std::vector<CvPoint> points;
				const std::vector<CvPoint> c(corners);
				for (std::size_t i = 0; i + 1 < c.size(); ++i)
				{
					const double length = std::hypot(c[i + 1].x - c[i].x, c[i + 1].y - c[i].y);
					const int steps = (std::max)(1, static_cast<int>(length));
					for (int k = 0; k < steps; ++k)
					{
						const double s = static_cast<double>(k) / steps;
						points.push_back({ static_cast<float>(c[i].x + (c[i + 1].x - c[i].x) * s),
							static_cast<float>(c[i].y + (c[i + 1].y - c[i].y) * s), 3.0f });
					}
				}
				points.push_back({ c.back().x, c.back().y, 3.0f });
				return points;
			};
			const auto arrow = [&](const std::vector<std::vector<CvPoint>>& strokes, CvPoint start = { 100, 300 }, CvPoint end = { 400, 300 })
			{
				std::vector<Inkeys::CV::LinePiece> pieces;
				for (const auto& stroke : strokes)
				{
					Inkeys::CV::LinePiece piece;
					piece.points = stroke;
					pieces.push_back(piece);
				}
				Inkeys::CV::ArrowHeadInput input;
				input.shaftStart = start;
				input.shaftEnd = end;
				input.shaftWidth = 3.0f;
				input.pieces = pieces;
				return Inkeys::CV::RecognizeArrowHead(input);
			};
			// 以 tip 为顶点、朝 angle 方向（度）的杆端，画半张角 half、翼长 length 的一翼端点。
			const auto wingEnd = [](CvPoint tip, double angleDegrees, double halfDegrees, double length, int side)
			{
				const double back = (angleDegrees + 180.0 + side * halfDegrees) * 3.14159265358979 / 180.0;
				return CvPoint{ static_cast<float>(tip.x + length * std::cos(back)), static_cast<float>(tip.y + length * std::sin(back)), 3.0f };
			};
			const CvPoint tip{ 400, 300, 3.0f };
			const CvPoint left = wingEnd(tip, 0, 30, 30, 1), right = wingEnd(tip, 0, 30, 30, -1);
			const auto report = [&](bool condition, std::string_view name, const Inkeys::CV::ArrowHeadResult& result)
			{
				if (Expect(condition, name)) return;
				++failures;
				std::cout << "  accepted=" << result.accepted << " reason=" << Inkeys::CV::ArrowRejectReasonName(result.reason) <<
					" apex=" << result.features.apexDistance << " wings=(" << result.features.wingLength[0] << "," << result.features.wingLength[1] <<
					") deg=(" << result.features.wingAngle[0] << "," << result.features.wingAngle[1] << ")\n";
			};
			{
				const auto result = arrow({ polyline({ left, tip, right }) });
				report(result.accepted && result.tipAtEnd, "a one-stroke head at the end of a line makes an arrow", result);
				// 翼长 30、半张角 30°：头长 30·cos30 ≈ 26、总宽 30，以线宽 3 为单位。
				report(result.accepted && std::abs(result.headLength - 26.0f / 3.0f) < 0.6f && std::abs(result.headWidth - 10.0f) < 0.6f,
					"the arrow head follows the drawn length and opening", result);
			}
			report(arrow({ polyline({ left, tip }), polyline({ tip, right }) }).accepted, "a head drawn as two wings makes an arrow",
				arrow({ polyline({ left, tip }), polyline({ tip, right }) }));
			{
				const auto result = arrow({ polyline({ left, tip }), polyline({ { 401, 301, 3 }, right }), polyline({ { 397, 302, 3 }, { 382, 311, 3 } }) });
				report(result.accepted, "a head with a retouching stroke makes an arrow", result);
			}
			{
				const CvPoint start{ 100, 300, 3.0f };
				const auto result = arrow({ polyline({ wingEnd(start, 180, 30, 30, 1), start, wingEnd(start, 180, 30, 30, -1) }) });
				report(result.accepted && !result.tipAtEnd, "a head at the start of a line puts the tip at the start", result);
			}
			{
				const CvPoint slantEnd{ static_cast<float>(100 + 300 * std::cos(0.5235987756)), static_cast<float>(300 + 300 * std::sin(0.5235987756)), 3.0f };
				const auto result = arrow({ polyline({ wingEnd(slantEnd, 30, 25, 28, 1), slantEnd, wingEnd(slantEnd, 30, 25, 28, -1) }) },
					{ 100, 300 }, slantEnd);
				report(result.accepted && result.tipAtEnd, "a head on a slanted line makes an arrow", result);
			}
			{
				const auto result = arrow({ polyline({ left, tip }) });
				report(!result.accepted && result.reason == ArrowRejectReason::OneWing, "a single wing waits for the other one", result);
			}
			{
				const auto result = arrow({ polyline({ wingEnd(tip, 0, 30, 70, 1), tip, wingEnd(tip, 0, 30, 70, -1) }) });
				report(!result.accepted && result.reason == ArrowRejectReason::WingLong, "wings longer than the absolute limit are not a head", result);
			}
			{
				const CvPoint shortEnd{ 200, 300, 3.0f };
				const auto result = arrow({ polyline({ wingEnd(shortEnd, 0, 30, 30, 1), shortEnd, wingEnd(shortEnd, 0, 30, 30, -1) }) },
					{ 100, 300 }, shortEnd);
				report(!result.accepted && result.reason == ArrowRejectReason::WingLong, "wings longer than a quarter of the line are not a head", result);
			}
			{
				const auto result = arrow({ polyline({ wingEnd(tip, 0, 80, 25, 1), tip, wingEnd(tip, 0, 80, 25, -1) }) });
				report(!result.accepted && result.reason == ArrowRejectReason::WingAngle, "a head opened close to a straight angle is not an arrow", result);
			}
			{
				const CvPoint out{ 400, 300, 3.0f };
				const auto result = arrow({ polyline({ wingEnd(out, 180, 30, 30, 1), out, wingEnd(out, 180, 30, 30, -1) }) });
				report(!result.accepted, "a head opening away from the line is not an arrow", result);
			}
			{
				const CvPoint away{ 460, 300, 3.0f };
				const auto result = arrow({ polyline({ wingEnd(away, 0, 30, 30, 1), away, wingEnd(away, 0, 30, 30, -1) }) });
				report(!result.accepted && result.reason == ArrowRejectReason::ApexFar, "a head far from the line end is not an arrow", result);
			}
			{
				const auto result = arrow({ polyline({ left, tip }), polyline({ { 400, 301, 3 }, { 370, 302, 3 } }) });
				report(!result.accepted && result.reason == ArrowRejectReason::WingAngle, "a stroke retracing the line is not a wing", result);
			}
			{
				const auto result = arrow({ polyline({ wingEnd(tip, 0, 30, 40, 1), tip, wingEnd(tip, 0, 30, 10, -1) }) });
				report(!result.accepted && result.reason == ArrowRejectReason::WingUnbalanced, "very unequal wings are not a head", result);
			}
			{
				const auto result = arrow({ polyline({ left, tip, right }), polyline({ { 300, 250, 3 }, { 320, 250, 3 } }) });
				report(!result.accepted && result.reason == ArrowRejectReason::StrayStroke, "a stroke away from the head is not part of it", result);
			}
			{
				const auto stroke = polyline({ left, tip });
				const auto result = arrow({ stroke, stroke, stroke, stroke, polyline({ tip, right }) });
				report(!result.accepted && result.reason == ArrowRejectReason::TooManyPieces, "a head has at most four strokes", result);
			}
		}
		{
			// 任务级：记录经调度与识别任务得到线形提案；落地后续画走延长/延伸（再识别）。
			using namespace Inkeys::Drawing::Draw3;
			std::uint64_t origin = 500;
			std::uint32_t index = 0;
			std::uint64_t stamp = 1;
			const auto makeRecord = [&](const SyntheticStroke& stroke, double startSeconds)
			{
				auto value = std::make_shared<RecognitionStroke>();
				value->originId = origin++;
				value->item = RenderItemId{ index++, 1 };
				value->pageGuid = CanvasFixture::Guid(77);
				value->sceneGeneration = 1;
				value->contentStampBefore = stamp;
				value->contentStampAfter = ++stamp;
				value->style = PenStyle();
				value->endReason = RecognitionStrokeEndReason::PenUp;
				for (const CvPoint& point : stroke.points) value->points.push_back({ point.x, point.y, point.width });
				(void)FinalizeRecognitionStrokeBounds(*value);
				value->motion.captured = true;
				value->motion.qpcFrequency = 10000000;
				value->motion.qpcOrigin = 1000000000 + static_cast<std::int64_t>(startSeconds * 1e7);
				for (const auto& s : stroke.modeled)
					value->motion.modeled.push_back({ s.x, s.y, s.velocityX, s.velocityY, s.accelerationX, s.accelerationY, s.time, 0.0f, s.phase, s.segment });
				for (const auto& s : stroke.input)
					value->motion.input.push_back({ s.x, s.y, value->motion.qpcOrigin + static_cast<std::int64_t>(s.time * 1e7), s.phase, s.synthetic, s.segment });
				value->commitQpc = value->motion.input.back().qpc;
				return value;
			};
			const auto runJob = [&](RecognitionScheduler& scheduler) -> std::optional<RecognitionProposal>
			{
				std::optional<RecognitionProposal> last;
				while (std::optional<RecognitionJob> job = scheduler.NextJob(3u, true, 0))
				{
					bool cancelled = false;
					last = RecognizeJob(*job, nullptr, cancelled, nullptr);
					scheduler.Settle(job->id);
				}
				return last;
			};
			const auto land = [&](RecognitionScheduler& scheduler, const RecognitionProposal& proposal, RecognitionGroupKind kind)
			{
				RecognitionLanding landing;
				landing.jobId = proposal.jobId;
				landing.baseContentStamp = proposal.contentStamp;
				landing.contentStampAfter = ++stamp;
				landing.origins = proposal.sourceOrigins;
				landing.representative = RenderItemId{ index++, 1 };
				landing.kind = kind;
				landing.lineStart = proposal.lineFinalStart;
				landing.lineEnd = proposal.lineFinalEnd;
				landing.lineWidth = proposal.lineWidth;
				scheduler.ApplyLanding(landing);
			};
			const auto pattern = [](const RecognitionProposal& proposal)
			{
				const auto& shape = proposal.result ? proposal.result->replacement.Shape() : std::nullopt;
				return shape ? shape->style.linePattern : draw3::shapes::LinePattern::DashDot;
			};
			{
				RecognitionScheduler scheduler;
				double time = 0.0;
				for (int i = 0; i < 3; ++i)
				{
					const float x = static_cast<float>(100 + 45 * i);
					auto record = makeRecord(Synthesize(segment({ x, 300 }, { x + 30, 300 }), { { 0, 1, 0.15, 1 } }), time);
					// 笔的设定宽度 6 px 大于点宽 3 px：线宽取设定宽度。
					record->nominalWidth = 6.0f;
					scheduler.AcceptRecord(record, 0);
					time += 0.4;
				}
				const auto proposal = runJob(scheduler);
				if (!Expect(proposal && proposal->kind == RecognitionProposalKind::DashedLine && proposal->sourceOrigins.size() == 3 &&
					!proposal->HasGroups() && proposal->hasLineGeometry && pattern(*proposal) == draw3::shapes::LinePattern::Dashed &&
					proposal->tailLiftQpc > 0, "three dashes produce a dashed-line proposal")) ++failures;
				{
					// 平均密度：节长 30、间隔 15（中心线），线宽 6 → 5w 与 2.5w；线宽不低于笔的设定宽度。
					const auto& shape = proposal && proposal->result ? proposal->result->replacement.Shape() : std::nullopt;
					if (!Expect(shape && shape->style.width == 6.0f && std::abs(shape->style.dashLength - 5.0f) < 0.1f &&
						std::abs(shape->style.dashGap - 2.5f) < 0.1f && proposal->lineWidth == 6.0f,
						"a dashed correction matches the drawn density and is no thinner than the pen width")) ++failures;
				}
				if (proposal)
				{
					// 落地时经过相邻拼接，整条线下移 14 px、末端沿线外移 20 px；之后沿看得见的那条线、
					// 从看得见的末端留出正常间隔续画一节，仍能延长。
					RecognitionProposal snapped = *proposal;
					snapped.lineFinalStart.y += 14.0f;
					snapped.lineFinalEnd.y += 14.0f;
					snapped.lineFinalEnd.x += 20.0f;
					land(scheduler, snapped, RecognitionGroupKind::DashedLine);
					const float visibleEnd = snapped.lineFinalEnd.x;
					scheduler.AcceptRecord(makeRecord(Synthesize(segment({ visibleEnd + 15.0f, 314 }, { visibleEnd + 45.0f, 314 }), { { 0, 1, 0.15, 1 } }), time + 3.0), 0);
					const auto extended = runJob(scheduler);
					if (!Expect(extended && extended->kind == RecognitionProposalKind::DashedLine && extended->HasGroups() &&
						extended->sourceOrigins.size() == 4 && extended->lineFinalEnd.x > 270.0f && std::abs(extended->lineFinalEnd.y - 314.0f) < 1.0f,
						"a dash drawn along the visible (snapped) dashed line extends it through re-recognition")) ++failures;
				}
			}
			{
				RecognitionScheduler scheduler;
				scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 100, 300 }, { 400, 300 }), { { 0, 1, 0.6, 0 } }), 0.0), 0);
				const auto straight = runJob(scheduler);
				if (!Expect(straight && straight->kind == RecognitionProposalKind::Line && straight->hasLineGeometry &&
					std::abs(straight->lineFinalEnd.x - 400.0f) < 1.0f, "a single straight stroke still proposes a line with its geometry")) ++failures;
				if (straight)
				{
					land(scheduler, *straight, RecognitionGroupKind::Line);
					scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 404, 300 }, { 440, 301 }), { { 0, 1, 0.1, 1 } }), 2.0), 0);
					const auto extended = runJob(scheduler);
					if (!Expect(extended && extended->kind == RecognitionProposalKind::Line && extended->HasGroups() &&
						extended->sourceOrigins.size() == 2 && std::abs(extended->lineFinalEnd.x - 440.0f) < 1.5f &&
						std::abs(extended->lineFinalEnd.y - 300.0f) < 0.5f && pattern(*extended) == draw3::shapes::LinePattern::Solid,
						"a short stroke after a straightened line extends it along the original direction")) ++failures;
				}
			}
			{
				RecognitionScheduler scheduler;
				scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 100, 300 }, { 250, 300 }), { { 0, 1, 0.5, 0 } }), 0.0), 0);
				scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 254, 301 }, { 404, 301 }), { { 0, 1, 0.5, 0 } }), 1.0), 0);
				const auto merged = runJob(scheduler);
				if (!Expect(merged && merged->kind == RecognitionProposalKind::Line && !merged->HasGroups() &&
					merged->sourceOrigins.size() == 2, "two collinear raw strokes are proposed as one line")) ++failures;
				// 游标退回：结算过的笔在退回后会再作为末尾识别；有在途任务时不退回。
				const std::uint64_t firstOrigin = origin - 2;
				scheduler.RewindCursor(firstOrigin + 1);
				const bool pending = scheduler.HasPendingRecord();
				std::optional<RecognitionJob> again = scheduler.NextJob(3u, true, 0);
				const bool sameTail = again && again->entries.back().record->originId == firstOrigin + 1;
				scheduler.RewindCursor(firstOrigin);
				const bool heldWhileInFlight = scheduler.CursorOrigin() == firstOrigin + 1;
				if (again) scheduler.Settle(again->id);
				if (!Expect(pending && sameTail && heldWhileInFlight && !scheduler.HasPendingRecord(),
					"rewinding the cursor re-recognizes settled strokes but never while a job is in flight")) ++failures;
				if (merged && merged->result)
				{
					// 拼接后重建：身份与样式不变，端点换成新的；读回的端点一致。
					const auto id = merged->result->replacement.Shape()->id;
					ShapeGroupRecognition copy = *merged->result;
					Inkeys::CV::InkPoint start{}, end{};
					const bool rebuilt = RebuildLineReplacement(copy, { 90, 310, 0 }, { 420, 310, 0 }) &&
						ReadLineShapeEndpoints(copy.replacement, start, end);
					if (!Expect(rebuilt && copy.replacement.Shape()->id == id && std::abs(start.x - 90.0f) < 0.01f &&
						std::abs(end.x - 420.0f) < 0.01f && std::abs(end.y - 310.0f) < 0.01f,
						"a snapped line keeps its identity and reads back the new endpoints")) ++failures;
				}
			}
			const auto preset = [](const RecognitionProposal& proposal)
			{
				const auto& shape = proposal.result ? proposal.result->replacement.Shape() : std::nullopt;
				return shape && shape->construction ? shape->construction->tool.preset : draw3::shapes::PresetKind::Polygon;
			};
			{
				// 箭头（组杆）：拉直落地后先画一翼不成立；补上另一翼后成为箭头提案，带着直线组再识别，预期首项是组的代表项。
				RecognitionScheduler scheduler;
				scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 100, 300 }, { 400, 300 }), { { 0, 1, 0.6, 0 } }), 0.0), 0);
				const auto straight = runJob(scheduler);
				if (!Expect(straight && straight->kind == RecognitionProposalKind::Line, "a straight shaft is proposed first")) ++failures;
				if (straight)
				{
					land(scheduler, *straight, RecognitionGroupKind::Line);
					const RenderItemId representative{ index - 1, 1 };
					scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 374, 285 }, { 400, 300 }), { { 0, 1, 0.1, 1 } }), 2.0), 0);
					const auto half = runJob(scheduler);
					if (!Expect(!half, "one wing after a straightened line is left as drawn")) ++failures;
					scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 400, 300 }, { 374, 315 }), { { 0, 1, 0.1, 1 } }), 2.5), 0);
					const auto head = runJob(scheduler);
					if (!Expect(head && head->kind == RecognitionProposalKind::Arrow && head->HasGroups() && !head->anchorItem &&
						head->sourceOrigins.size() == 3 && head->expectedVisibleItems.size() == 3 &&
						head->expectedVisibleItems.front() == representative && head->arrowTipAtEnd && head->arrowHeadLength > 0.0f &&
						preset(*head) == draw3::shapes::PresetKind::Arrow && head->IsLineKind(),
						"the second wing turns the straightened line into an arrow through re-recognition")) ++failures;
					if (head && head->result)
					{
						// 落地前按杆的直线图形重建：箭尖可换到起点一端，样式与线宽照抄、身份不变；箭头不按直线重建。
						ShapeGroupRecognition copy = *head->result;
						const auto id = copy.replacement.Shape()->id;
						const bool rebuilt = straight->result && RebuildArrowReplacement(copy, straight->result->replacement, false, 4.0f, 3.0f);
						const auto& arrow = copy.replacement.Shape();
						const auto& line = straight->result->replacement.Shape();
						if (!Expect(rebuilt && arrow && line && arrow->id == id && arrow->construction &&
							arrow->construction->tool.preset == draw3::shapes::PresetKind::Arrow &&
							arrow->construction->end == line->geometry.start && arrow->style.width == line->style.width &&
							arrow->style.arrowHeadLength == 4.0f && arrow->style.arrowHeadWidth == 3.0f,
							"an arrow is rebuilt from the shaft line with the tip at the chosen end")) ++failures;
						if (!Expect(!RebuildLineReplacement(copy, { 90, 300, 0 }, { 420, 300, 0 }), "an arrow is never rebuilt as a line")) ++failures;
						using namespace draw3::shapes;
						const auto lineStroke = [](Vec2 a, Vec2 b, const ShapeStyle& style, const Transform& transform)
						{
							auto object = MakePresetShape({ PresetKind::Line, CreationMode::Drag }, a, b, style, ObjectId{ 7 });
							if (object) object->transform = transform;
							return InkStroke({ StoredInkType::Shape, style.strokeRgb, style.strokeOpacity, 0 }, {}, std::nullopt, std::move(object));
						};
						{
							// 箭尖放在形状工具虚线（预设节长，长度不是整周期）的起点：杆反向后各处的可见性不变。
							ShapeStyle dashedStyle; dashedStyle.width = 2.0f; dashedStyle.linePattern = LinePattern::Dashed; dashedStyle.dashOffset = 1.5f;
							const InkStroke shaft = lineStroke({ 100, 300 }, { 291, 300 }, dashedStyle, {});
							ShapeGroupRecognition reversed = *head->result;
							const bool ok = RebuildArrowReplacement(reversed, shaft, false, 4.0f, 3.0f) && reversed.replacement.Shape();
							bool same = ok;
							for (float s = 0.0f; same && s <= 191.0f; s += 0.5f)
								same = IsDashVisible(s, dashedStyle) == IsDashVisible(191.0f - s, reversed.replacement.Shape()->style);
							if (!Expect(same, "a tip at the start of a dashed line keeps every dash where it was")) ++failures;
						}
						{
							// 杆带缩放变换：箭头在画布空间重建，两端取变换后的位置，线宽乘等效比例，变换为单位矩阵。
							ShapeStyle solid; solid.width = 2.0f;
							const InkStroke shaft = lineStroke({ 10, 20 }, { 110, 20 }, solid, { 2, 0, 0, 2, 5, 7 });
							ShapeGroupRecognition scaled = *head->result;
							const bool ok = RebuildArrowReplacement(scaled, shaft, true, 4.0f, 3.0f);
							const auto& arrow = scaled.replacement.Shape();
							if (!Expect(ok && arrow && arrow->transform == Transform{} && arrow->style.width == 4.0f && arrow->construction &&
								arrow->construction->start == (Vec2{ 25, 47 }) && arrow->construction->end == (Vec2{ 225, 47 }),
								"an arrow on a transformed line is rebuilt in canvas space")) ++failures;
						}
					}
				}
			}
			{
				// 箭头（锚点杆）：窗口从头部第一笔开始，记录带着前一条形状直线的锚点；锚点排在预期可见末尾最前面。
				const RenderItemId anchorItem{ 900, 1 };
				const auto anchored = [&](std::uint32_t rgb)
				{
					RecognitionScheduler scheduler;
					auto first = makeRecord(Synthesize(segment({ 374, 285 }, { 400, 300 }), { { 0, 1, 0.1, 1 } }), 0.0);
					first->lineAnchor = { true, anchorItem, { 100, 300, 0 }, { 400, 300, 0 }, 3.0f, rgb, PenStyle().opacity };
					scheduler.AcceptRecord(first, 0);
					scheduler.AcceptRecord(makeRecord(Synthesize(segment({ 400, 300 }, { 374, 315 }), { { 0, 1, 0.1, 1 } }), 0.5), 0);
					return runJob(scheduler);
				};
				const auto head = anchored(PenStyle().fallbackRgb);
				if (!Expect(head && head->kind == RecognitionProposalKind::Arrow && !head->HasGroups() && head->anchorItem &&
					*head->anchorItem == anchorItem && head->expectedVisibleItems.size() == 3 && head->expectedVisibleItems.front() == anchorItem &&
					head->sourceOrigins.size() == 2, "a head after a shape-tool line becomes an arrow anchored on that line")) ++failures;
				const auto other = anchored(PenStyle().fallbackRgb ^ 0x00FFFFu);
				if (!Expect(!other || other->kind != RecognitionProposalKind::Arrow, "a head in another color does not make an arrow")) ++failures;
			}
		}
		return failures;
	}
}

int RunDraw3ShapeRecognitionTests()
{
	const int assertionsBefore = assertionCount;
	const int failedBefore = failedAssertionCount;
	const int failures = RunRectangleTests() + RunRoundedCornerTests() + RunEllipseTests() + RunTriangleTests() +
		RunRegularPolygonTests() + RunClosureTests() + RunIntentProtectionTests() + RunModelSelectionTests() +
		RunParameterProfileTests() + RunRecognitionScaleTests() + RunConditionalHistoryTests() +
		RunVariantTests() + RunLookbackTests() + RunCorrectionPlanTests() + RunAdapterAndTriggerTests() +
		RunLineRecognitionTests() + RunDwellTests() + RunLineGroupTests();
	std::cout << "[Draw3ShapeRecognition] assertions=" << (assertionCount - assertionsBefore) <<
		" failed=" << (failedAssertionCount - failedBefore) << '\n';
	return failures;
}

// 端到端验证：数据集确实写进日志文件，而且一条不丢、一行不截断。
// 会启动进程内唯一的日志服务，所以只在 --shape-recognition-only 的专项入口里运行。
int RunDraw3ShapeRecognitionLogTests()
{
	using namespace Inkeys::Drawing::Draw3;
	namespace Log = Inkeys::Log;
	int failures = 0;
	std::error_code error;
	const std::filesystem::path root = std::filesystem::temp_directory_path(error) /
		(L"inkeys-shape-log-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
	std::filesystem::create_directories(root, error);
	Log::SessionInfo info;
	info.rootPath = root.wstring() + L"\\";
	info.editionDate = info.editionVersion = info.buildTime = L"test";
	info.buildConfiguration = L"Dev";
	info.threshold = Log::Threshold::Info;
	if (!Expect(Log::Start(info), "log service starts in a temporary root")) return 1;
	Log::ApplyConfig(Log::Threshold::Info, 7, 0,
		1u << static_cast<std::uint32_t>(Log::Channel::ShapeRecognition));
	SetShapeRecognitionDiagnosticsEnabled(true);

	// 一次很大的抬笔记录：20 笔各 1024 点，外加 4 组候选的采样点。连写 3 次，总量超过日志的前台缓冲，
	// 覆盖“缓冲放不下时等待写线程”的路径。
	const Inkeys::CV::InkPoint point{ 1234.5678f, 2345.6789f, 12.3456f };
	ShapeRecognitionDatasetDiagnostics big;
	big.dpiScale = 1.0f;
	for (std::size_t stroke = 0; stroke < 20; ++stroke)
	{
		ShapeRecognitionStrokePathDiagnostics path;
		path.itemId.index = static_cast<decltype(path.itemId.index)>(stroke);
		path.itemId.generation = 1;
		path.strokeIndex = stroke;
		path.sourcePointCount = 1024;
		path.pointsDip.assign(1024, point);
		big.strokes.push_back(std::move(path));
	}
	for (std::size_t attempt = 0; attempt < 4; ++attempt)
	{
		big.attempts.emplace_back();
		auto& vision = big.attempts.back().vision;
		vision.dpiScale = 1.0f;
		vision.inputStrokeCount = 20;
		for (std::size_t stroke = 0; stroke < 20; ++stroke)
		{
			vision.strokes[stroke].sampledPointCount = 204;
			vision.strokes[stroke].sampledPoints.assign(204, point);
		}
	}
	const std::size_t penUps = 3;
	for (std::size_t index = 0; index < penUps; ++index) WriteShapeRecognitionDatasetDiagnostics(big);
	SetShapeRecognitionDiagnosticsEnabled(false);
	const std::filesystem::path directory = Log::Directory();
	Log::FlushAndStop();

	std::string text;
	for (const auto& entry : std::filesystem::directory_iterator(directory, error))
	{
		std::ifstream file(entry.path(), std::ios::binary);
		text.append(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}
	const auto count = [&](std::string_view key)
	{
		std::size_t total = 0;
		for (std::size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + key.size())) ++total;
		return total;
	};
	// 每笔 1024 点分成 8 条；每组候选每笔 204 个采样点分成 2 条。
	const std::size_t strokePoints = count("record=stroke_points ");
	const std::size_t fitPoints = count("record=stroke_fit_points ");
	const std::size_t ends = count("record=pen_up_end ");
	if (!Expect(count("record=startup format_version=7") == 1 && count("record=pen_up_begin ") == penUps &&
		ends == penUps && strokePoints == penUps * 20 * 8 && fitPoints == penUps * 4 * 20 * 2,
		"every dataset record of a large pen-up reaches the log file"))
	{
		++failures;
		std::cerr << "log bytes=" << text.size() << " stroke_points=" << strokePoints <<
			" stroke_fit_points=" << fitPoints << " pen_up_end=" << ends << '\n';
	}
	if (!Expect(count("[truncated]") == 0 && count("dropped debug=") == 0 && count("[ShapeRecognition]") > 0,
		"dataset lines are neither truncated nor dropped and carry the ShapeRecognition channel")) ++failures;
	std::cout << "[Draw3ShapeRecognitionLog] bytes=" << text.size() << " failures=" << failures << '\n';
	std::filesystem::remove_all(root, error);
	return failures;
}

// 把产品日志里的图形识别数据集重新喂给当前的识别器，按同样的格式输出，用来对照实测笔迹调门槛。
// 用法：InkeysHeadlessTests.exe --shape-recognition-replay <日志文件> [输出文件]
// 没有进入完整评估的抬笔在日志里不带输入方式与物理标尺，回放时沿用上一条已知的值。
int RunDraw3ShapeRecognitionReplay(const char* logPath, const char* outputPath)
{
	using namespace Inkeys::Drawing::Draw3;
	std::ifstream input(logPath, std::ios::binary);
	if (!input)
	{
		std::cerr << "[Draw3ShapeRecognitionReplay] cannot open " << logPath << '\n';
		return 1;
	}
	std::ofstream file;
	if (outputPath)
	{
		// 输出与输入是同一文件时，按截断方式打开会先清空原始日志（实测数据无法恢复）。
		std::error_code sameError;
		if (std::filesystem::equivalent(logPath, outputPath, sameError))
		{
			std::cerr << "[Draw3ShapeRecognitionReplay] output is the input log: " << outputPath << '\n';
			return 1;
		}
		file.open(outputPath, std::ios::binary | std::ios::trunc);
		if (!file)
		{
			std::cerr << "[Draw3ShapeRecognitionReplay] cannot open " << outputPath << '\n';
			return 1;
		}
	}
	std::ostream& output = outputPath ? static_cast<std::ostream&>(file) : std::cout;

	const auto field = [](std::string_view line, std::string_view key) -> std::string
	{
		const std::string token = " " + std::string(key) + "=";
		const auto at = line.find(token);
		if (at == std::string_view::npos) return {};
		const auto begin = at + token.size();
		auto end = line.find(' ', begin);
		if (end == std::string_view::npos) end = line.size();
		return std::string(line.substr(begin, end - begin));
	};
	const auto number = [](const std::string& text, float fallback)
	{
		if (text.empty()) return fallback;
		char* end = nullptr;
		const float value = std::strtof(text.c_str(), &end);
		return end == text.c_str() || !std::isfinite(value) ? fallback : value;
	};

	struct LoggedStroke
	{
		std::string id;
		CvStroke points;
	};
	std::vector<LoggedStroke> strokes;
	Inkeys::CV::ShapeRecognitionContext context;
	bool open = false, contextLogged = false;
	std::string loggedId;
	int replayed = 0, skipped = 0;
	// 版本 6 的块以 pen_up_end 的行数自证完整；版本 5 没有设备模式，按桌面绘制处理。
	int formatVersion = 5;
	std::size_t blockLines = 0, attemptCount = 0, selectionCount = 0;
	std::vector<std::string> attemptIds, selectionIds;
	// 直线判定的回放（格式 7）：末尾那笔的完整点列（画布 px）、两份运动样本与判定上下文。
	struct LoggedLine
	{
		bool motion = false, context = false, truncated = false;
		double frequency = 0.0, qpcOrigin = 0.0;
		CvStroke points;
		std::vector<Inkeys::CV::LineModelSample> modeled;
		std::vector<Inkeys::CV::LineInputSample> input;
		Inkeys::CV::ShapeRecognitionContext lineContext;
		double startTime = 0.0;
		std::vector<Inkeys::CV::LineContextStroke> previous;
	} logged;
	int lineReplayed = 0;
	// 多笔线形的误识别检查：按日志顺序保留最近 20 笔（同一时间轴），对以每一笔为末尾的后缀跑虚线与多笔直线判定，
	// 被接受的写到标准输出（不进回放日志，回放对照不受影响）。日志不带内容戳，相邻笔画一律按窗口连续处理（偏保守）。
	std::deque<LoggedLine> groupHistory;
	int dashedAccepted = 0, multiAccepted = 0;
	// 解析 key=[(a:b:...),(…)] 形式的列表。
	const auto tuples = [](const std::string& raw, std::string_view key)
	{
		std::vector<std::vector<double>> result;
		const std::string token = std::string(key) + "=[";
		const auto at = raw.find(token);
		if (at == std::string::npos) return result;
		const char* cursor = raw.c_str() + at + token.size();
		while (*cursor == '(' || *cursor == ',')
		{
			if (*cursor == ',') { ++cursor; continue; }
			++cursor;
			std::vector<double> values;
			for (;;)
			{
				char* end = nullptr;
				const double value = std::strtod(cursor, &end);
				if (end == cursor) return result;
				values.push_back(value);
				cursor = end;
				if (*cursor == ':') { ++cursor; continue; }
				if (*cursor == ')') { ++cursor; break; }
				return result;
			}
			result.push_back(std::move(values));
		}
		return result;
	};
	// 日志里的小整数字段：必须是有限的整数且在 0–255 内。
	const auto smallInteger = [](double value, std::uint8_t& out)
	{
		if (!std::isfinite(value) || value < 0.0 || value > 255.0 || value != std::floor(value)) return false;
		out = static_cast<std::uint8_t>(value);
		return true;
	};
	const auto flush = [&]
	{
		if (!open) return;
		open = false;
		if (logged.motion && logged.context && !logged.points.empty())
		{
			Inkeys::CV::LineRecognitionInput lineInput;
			lineInput.points = logged.points;
			lineInput.modeled = logged.modeled;
			lineInput.input = logged.input;
			lineInput.motionComplete = !logged.truncated && logged.frequency > 0.0;
			lineInput.context = logged.lineContext;
			lineInput.startTime = logged.startTime;
			lineInput.previous = logged.previous;
			ShapeRecognitionDatasetDiagnostics lineDataset;
			lineDataset.line = Inkeys::CV::RecognizeLine(lineInput);
			std::istringstream lineText(FormatShapeRecognitionDatasetDiagnostics(lineDataset));
			output << "[LineRecognitionReplay] logged_pen_up_id=" << loggedId << '\n';
			for (std::string line; std::getline(lineText, line);)
				if (line.find("record=line ") != std::string::npos) output << line << '\n';
			++lineReplayed;
			groupHistory.push_back(logged);
			if (groupHistory.size() > 20) groupHistory.pop_front();
			std::vector<Inkeys::CV::LinePiece> pieces;
			for (const LoggedLine& stroke : groupHistory)
				pieces.push_back({ stroke.points, stroke.modeled, stroke.input, !stroke.truncated && stroke.frequency > 0.0,
					stroke.startTime, stroke.startTime + (stroke.input.empty() ? 0.0 : stroke.input.back().time) });
			const std::span<const Inkeys::CV::LinePiece> all(pieces);
			for (std::size_t from = 0; from + 3 <= pieces.size(); ++from)
			{
				Inkeys::CV::DashedLineInput dashedInput;
				dashedInput.pieces = all.subspan(from);
				dashedInput.context = logged.lineContext;
				const auto value = Inkeys::CV::RecognizeDashedLine(dashedInput);
				if (!value.accepted) continue;
				++dashedAccepted;
				std::cout << "[LineGroupReplay] logged_pen_up_id=" << loggedId << " kind=dashed pieces=" << (pieces.size() - from) <<
					" length=" << value.features.length << " start=(" << value.start.x << "," << value.start.y << ") end=(" <<
					value.end.x << "," << value.end.y << ")\n";
				break;
			}
			for (std::size_t from = 0; from + 2 <= pieces.size(); ++from)
			{
				Inkeys::CV::MultiStrokeLineInput multiInput;
				multiInput.pieces = all.subspan(from);
				multiInput.context = logged.lineContext;
				const auto value = Inkeys::CV::RecognizeMultiStrokeLine(multiInput);
				if (!value.accepted) continue;
				++multiAccepted;
				std::cout << "[LineGroupReplay] logged_pen_up_id=" << loggedId << " kind=multi pieces=" << (pieces.size() - from) <<
					" length=" << value.features.length << " start=(" << value.start.x << "," << value.start.y << ") end=(" <<
					value.end.x << "," << value.end.y << ")\n";
				break;
			}
		}
		CanvasFixture fixture(1);
		const float pixelsPerDipX = context.dipPerPixelX > 0 ? 1.0f / context.dipPerPixelX : 1.0f;
		const float pixelsPerDipY = context.dipPerPixelY > 0 ? 1.0f / context.dipPerPixelY : 1.0f;
		for (auto& stroke : strokes)
		{
			for (auto& point : stroke.points)
			{
				point.x *= pixelsPerDipX; point.y *= pixelsPerDipY; point.width *= pixelsPerDipX;
			}
			if (!fixture.Append(stroke.points)) return;
		}
		ShapeRecognitionScaleSnapshot snapshot;
		snapshot.context = context;
		snapshot.physicalAvailable = context.physicalScaleTrusted;
		std::vector<ShapeStrokeProvenance> provenance;
		for (const auto item : fixture.items) provenance.push_back({ item, snapshot });
		ShapeRecognitionDatasetDiagnostics dataset;
		(void)BuildShapeCorrectionPlan(*fixture.canvas, fixture.history, snapshot, provenance, &dataset);
		std::istringstream text(FormatShapeRecognitionDatasetDiagnostics(dataset));
		output << "[ShapeRecognitionReplay] logged_pen_up_id=" << loggedId << " context=" <<
			(contextLogged ? "logged" : "carried") << '\n';
		for (std::string line; std::getline(text, line);)
		{
			// 点列不参与对照，省掉以控制输出体积。
			if (line.find("record=stroke_points") != std::string::npos ||
				line.find("record=stroke_fit_points") != std::string::npos) continue;
			output << line << '\n';
		}
		++replayed;
	};

	for (std::string raw; std::getline(input, raw);)
	{
		constexpr std::string_view prefix = "[ShapeRecognitionDataset] record=";
		const auto marker = raw.find(prefix);
		if (marker == std::string::npos) continue;
		while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n')) raw.pop_back();
		const std::string_view line = std::string_view(raw).substr(marker);
		const std::string record(line.substr(prefix.size(), line.find(' ', prefix.size()) - prefix.size()));
		if (record == "pen_up_begin")
		{
			// 版本 6 的块没有结尾就开始了下一块：残缺，跳过。
			if (open && formatVersion >= 6) { open = false; ++skipped; }
			flush();
			open = true; contextLogged = false;
			formatVersion = static_cast<int>(number(field(line, "format_version"), 5.0f));
			blockLines = 1; attemptCount = selectionCount = 0;
			attemptIds.clear(); selectionIds.clear();
			if (formatVersion >= 6)
			{
				context.deviceMode = Inkeys::CV::ShapeDeviceMode::Desktop;
				context.screenShortSideDip = 0.0f;
			}
			strokes.clear();
			logged = {};
			loggedId = field(line, "pen_up_id");
			const float dpiScale = number(field(line, "dpi_scale"), 1.0f);
			if (dpiScale > 0) context.dipPerPixelX = context.dipPerPixelY = 1.0f / dpiScale;
		}
		else if (!open) continue;
		else if (++blockLines; record == "attempt")
		{
			++attemptCount;
			attemptIds.push_back(field(line, "candidate_id"));
		}
		else if (record == "stroke_points")
		{
			const std::string id = field(line, "stroke_id");
			if (strokes.empty() || strokes.back().id != id) strokes.push_back({ id, {} });
			const auto list = line.find("points_dip=[");
			if (list == std::string_view::npos) continue;
			const char* cursor = raw.c_str() + marker + list + 12;
			while (*cursor == '(' || *cursor == ',')
			{
				if (*cursor == ',') { ++cursor; continue; }
				char* end = nullptr;
				const float x = std::strtof(cursor + 1, &end);
				if (*end != ':') break;
				const float y = std::strtof(end + 1, &end);
				if (*end != ':') break;
				const float width = std::strtof(end + 1, &end);
				if (*end != ')') break;
				strokes.back().points.push_back({ x, y, width });
				cursor = end + 1;
			}
		}
		else if (record == "motion_meta")
		{
			logged.motion = true;
			logged.truncated = field(line, "truncated") == "true";
			logged.qpcOrigin = std::strtod(field(line, "qpc_origin").c_str(), nullptr);
			logged.frequency = std::strtod(field(line, "qpc_frequency").c_str(), nullptr);
		}
		else if (record == "motion_modeled")
		{
			// (x:y:vx:vy:ax:ay:模型时间:偏移:阶段:段)
			for (const auto& v : tuples(raw, "samples"))
			{
				std::uint8_t phase = 0, segment = 0;
				if (v.size() == 10 && smallInteger(v[8], phase) && smallInteger(v[9], segment))
					logged.modeled.push_back({ static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]),
						static_cast<float>(v[3]), static_cast<float>(v[4]), static_cast<float>(v[5]), v[6] + v[7], phase, segment });
			}
		}
		else if (record == "motion_input")
		{
			// (x:y:qpc:阶段:合成:段)
			for (const auto& v : tuples(raw, "samples"))
			{
				std::uint8_t phase = 0, synthetic = 0, segment = 0;
				if (v.size() == 6 && smallInteger(v[3], phase) && smallInteger(v[4], synthetic) && smallInteger(v[5], segment))
					logged.input.push_back({ static_cast<float>(v[0]), static_cast<float>(v[1]),
						logged.frequency > 0.0 ? (v[2] - logged.qpcOrigin) / logged.frequency : 0.0, phase, synthetic != 0, segment });
			}
		}
		else if (record == "motion_points")
		{
			for (const auto& v : tuples(raw, "points_px"))
				if (v.size() == 3) logged.points.push_back({ static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]) });
		}
		else if (record == "line_context")
		{
			logged.context = true;
			Inkeys::CV::ShapeRecognitionContext& c = logged.lineContext;
			c.deviceMode = field(line, "device_mode") == "large_touch"
				? Inkeys::CV::ShapeDeviceMode::LargeTouch : Inkeys::CV::ShapeDeviceMode::Desktop;
			const std::string inputClass = field(line, "input_class");
			c.inputClass = inputClass == "direct_touch" ? Inkeys::CV::ShapeInputClass::DirectTouch :
				inputClass == "screen_pen" ? Inkeys::CV::ShapeInputClass::ScreenPen : Inkeys::CV::ShapeInputClass::Indirect;
			c.dipPerPixelX = number(field(line, "dip_per_pixel_x"), 1.0f);
			c.dipPerPixelY = number(field(line, "dip_per_pixel_y"), 1.0f);
			c.physicalScaleTrusted = field(line, "physical_trusted") == "true";
			c.millimetersPerDipX = number(field(line, "mm_per_dip_x"), 0.0f);
			c.millimetersPerDipY = number(field(line, "mm_per_dip_y"), 0.0f);
			c.screenShortSideDip = number(field(line, "screen_short_side_dip"), 0.0f);
			logged.startTime = std::strtod(field(line, "start_time").c_str(), nullptr);
			for (const auto& v : tuples(raw, "previous"))
				if (v.size() == 7)
					logged.previous.push_back({ static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]),
						static_cast<float>(v[3]), static_cast<float>(v[4]), v[5], v[6] });
		}
		else if (record == "selection")
		{
			// 版本 6 每个候选各带一份上下文；块的上下文取最新一笔单独成组的候选（candidate_id=0），与“取最新一笔”一致。
			// 每个候选都必须带设备模式，否则视为残缺。
			if (formatVersion >= 6)
			{
				if (field(line, "device_mode").empty()) continue;
				++selectionCount;
				selectionIds.push_back(field(line, "candidate_id"));
				if (field(line, "candidate_id") != "0") continue;
			}
			context.dipPerPixelX = number(field(line, "dip_per_pixel_x"), context.dipPerPixelX);
			context.dipPerPixelY = number(field(line, "dip_per_pixel_y"), context.dipPerPixelY);
			context.physicalScaleTrusted = field(line, "physical_trusted") == "true";
			context.millimetersPerDipX = number(field(line, "mm_per_dip_x"), 0.0f);
			context.millimetersPerDipY = number(field(line, "mm_per_dip_y"), 0.0f);
			context.surfaceLongEdgeMillimeters = number(field(line, "surface_long_edge_mm"), 0.0f);
			context.scaleFallbackReason = context.physicalScaleTrusted ?
				Inkeys::CV::ShapeScaleFallbackReason::None : Inkeys::CV::ShapeScaleFallbackReason::PhysicalUnavailable;
			if (formatVersion >= 6)
			{
				context.deviceMode = field(line, "device_mode") == "large_touch"
					? Inkeys::CV::ShapeDeviceMode::LargeTouch : Inkeys::CV::ShapeDeviceMode::Desktop;
				context.screenShortSideDip = number(field(line, "screen_short_side_dip"), 0.0f);
			}
		}
		else if (record == "thresholds")
		{
			if (formatVersion >= 6 && field(line, "candidate_id") != "0") continue;
			const std::string inputClass = field(line, "input_class");
			context.inputClass = inputClass == "direct_touch" ? Inkeys::CV::ShapeInputClass::DirectTouch :
				inputClass == "screen_pen" ? Inkeys::CV::ShapeInputClass::ScreenPen : Inkeys::CV::ShapeInputClass::Indirect;
			contextLogged = true;
		}
		else if (record == "pen_up_end")
		{
			// 版本 6：行数对不上或有候选缺少上下文时跳过整块，不拿残缺的块去跑。
			std::sort(attemptIds.begin(), attemptIds.end());
			std::sort(selectionIds.begin(), selectionIds.end());
			if (formatVersion >= 6 && (static_cast<std::size_t>(number(field(line, "lines"), 0.0f)) != blockLines ||
				selectionCount != attemptCount || attemptIds != selectionIds))
			{
				open = false;
				++skipped;
			}
			flush();
		}
	}
	if (open && formatVersion >= 6) { open = false; ++skipped; }
	flush();
	std::cout << "[Draw3ShapeRecognitionReplay] pen_ups=" << replayed << " skipped=" << skipped <<
		" line_pen_ups=" << lineReplayed << '\n';
	std::cout << "[LineGroupReplay] dashed_accepted=" << dashedAccepted << " multi_accepted=" << multiAccepted << '\n';
	return 0;
}

// 后台识别线程的优先级低于正常线程，机器满载时等不到结果，所以独占运行。
INKEYS_SUITE("shape-recognition-worker", "[pure][draw3][shape][timing]", RunWorkerTests);
INKEYS_SUITE("shape-recognition", "[pure][draw3][shape]", RunDraw3ShapeRecognitionTests);
INKEYS_SUITE("shape-recognition-log", "[pure][draw3][shape][alone]", RunDraw3ShapeRecognitionLogTests);
// 调门槛用：把产品日志里的识别数据集按当前识别器重跑一遍。draw3.exe --tool shape-replay <日志> [输出]
INKEYS_TOOL("shape-replay", [](int argc, char** argv)
	{ return argc < 1 ? 2 : RunDraw3ShapeRecognitionReplay(argv[0], argc > 1 ? argv[1] : nullptr); });
