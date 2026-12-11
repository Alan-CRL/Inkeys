#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <variant>

namespace draw3::shapes
{
	using ObjectId = std::array<uint8_t, 16>;
	struct Vec2 { float x = 0; float y = 0; bool operator==(const Vec2&) const = default; };
	struct Transform
	{
		float m11 = 1, m12 = 0, m21 = 0, m22 = 1, dx = 0, dy = 0;
		bool operator==(const Transform&) const = default;
	};
	// start/end 为线端点或矩形对角；圆/椭圆用 start 作圆心，end 作椭圆半轴，radius 作圆半径或矩形圆角。
	// 旧矩形例外：radius保存名义4 DIP，查询时由BuildOptions.displayScale转换。
	struct Geometry
	{
		Vec2 start, end;
		float radius = 0;
		std::vector<Vec2> vertices;
		bool operator==(const Geometry&) const = default;
	};
	enum class Kind : uint32_t { Line, Rectangle, Circle, Ellipse, Polyline, Polygon, Compound };
	enum class CreationMode : uint32_t { Drag, CenterRadius, Points, MultiStage, Parameters };
	enum class PresetKind : uint32_t { Line, Arrow, Rectangle, RoundedRectangle, Circle, Ellipse, Triangle, Parallelogram, Rhombus, Trapezoid, RegularPolygon,
		Polyline, Polygon, Arc, Sector, Cuboid, Cube, Cylinder, Cone, Prism, Pyramid };
	inline constexpr uint32_t kMinRegularSides = 3, kMaxRegularSides = 14, kMaxSolidSides = 8;
	enum class FillMode : uint32_t { Outline, Fill, OutlineAndFill };
	enum class PlanarConstraint : uint32_t { Free, Isosceles, Equilateral };
	enum class Auxiliary : uint8_t { None = 0, Center = 1, Foci = 2, Diagonals = 4 };
	constexpr Auxiliary operator|(Auxiliary a, Auxiliary b) noexcept
	{ return static_cast<Auxiliary>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b)); }
	constexpr Auxiliary operator&(Auxiliary a, Auxiliary b) noexcept
	{ return static_cast<Auxiliary>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b)); }
	Auxiliary SupportedAuxiliary(PresetKind) noexcept;
	Auxiliary DefaultAuxiliary(PresetKind) noexcept;
	struct ToolSpec
	{
		PresetKind preset = PresetKind::Line;
		CreationMode creationMode = CreationMode::Drag;
		uint32_t sides = 3;
		float rectangleCornerRadius = 4; // Bridge 使用 DIP；构造参数和工厂使用局部画布像素。
		PlanarConstraint constraint = PlanarConstraint::Free;
		uint32_t constraintVertex = 0; // 三角形约束顶角身份，不随屏幕旋转改变。
		bool rightSolid = false;
		bool operator==(const ToolSpec&) const = default;
	};
	struct VertexConstruction { std::vector<Vec2> vertices; bool operator==(const VertexConstruction&) const = default; };
	struct ArcConstruction { float sweepRadians = 0; bool operator==(const ArcConstruction&) const = default; };
	struct SolidConstruction
	{
		float height = 0; // 屏幕竖直高度，负值向上。
		Vec2 baseSize;
		float baseRotation = 0; // 模型空间绕Z轴旋转，投影视角固定。
		bool mirrored = false; // false为右上45度，true为左上135度，斜轴长度恒为一半。
		Vec2 offset; // 顶面/锥顶的模型空间偏移，随底面一起绕Z旋转。
		bool operator==(const SolidConstruction&) const = default;
	};
	using ConstructionParameters = std::variant<std::monostate, VertexConstruction, ArcConstruction, SolidConstruction>;
	// 局部构造参数是真值；geometry/parts 必须由同一构造器派生，保存后仍可按模板编辑。
	struct Construction
	{
		ToolSpec tool;
		Vec2 start, end;
		ConstructionParameters parameters;
		bool operator==(const Construction&) const = default;
	};
	enum class LinePattern : uint32_t { Solid, Dashed, Dotted, DashDot };
	enum class LegacyKind : uint32_t { None, SolidLine, DashedLine, OutlineRectangle, FilledRectangle };
	struct ShapeStyle
	{
		bool stroke = true, fill = false;
		uint32_t strokeRgb = 0, fillRgb = 0;
		float strokeOpacity = 1, fillOpacity = 1, width = 2;
		LinePattern linePattern = LinePattern::Solid;
		float dashOffset = 0;
		Auxiliary auxiliary = Auxiliary::None;
		// 自定义虚线（只对 Dashed 生效）：中心线上的实段与间隔，以线宽为单位；两者都为 0 时用预设 4、6。
		float dashLength = 0, dashGap = 0;
		// 自定义箭头头部（只对 PresetKind::Arrow 的头部生效）：头长与总宽，以线宽为单位；两者都为 0 时用预设 3、3。
		float arrowHeadLength = 0, arrowHeadWidth = 0;
		bool operator==(const ShapeStyle&) const = default;
	};
	// Dashed 的中心线实段与间隔（线宽单位）：自定义值或预设 4、6。
	inline std::array<float, 2> DashedPatternUnits(const ShapeStyle& style) noexcept
	{
		if (style.dashLength > 0 && style.dashGap > 0) return { style.dashLength, style.dashGap };
		return { 4.f, 6.f };
	}
	// 箭头头部的头长与总宽（线宽单位）：自定义值或预设 3、3（PRESET-9）。
	inline std::array<float, 2> ArrowHeadUnits(const ShapeStyle& style) noexcept
	{
		if (style.arrowHeadLength > 0 && style.arrowHeadWidth > 0) return { style.arrowHeadLength, style.arrowHeadWidth };
		return { 3.f, 3.f };
	}
	struct ShapePart
	{
		uint32_t id = 1;
		Kind kind = Kind::Line;
		Geometry geometry;
		Transform transform;
		std::optional<ShapeStyle> style;
		bool operator==(const ShapePart&) const = default;
	};
	struct ShapeObject
	{
		ObjectId id = {};
		uint64_t revision = 1;
		Kind kind = Kind::Line;
		CreationMode creationMode = CreationMode::Drag;
		Geometry geometry;
		Transform transform;
		ShapeStyle style;
		std::vector<ShapePart> parts;
		LegacyKind legacyKind = LegacyKind::None;
		std::optional<Construction> construction;
		bool operator==(const ShapeObject&) const = default;
	};
	struct Bounds
	{
		float left = 0, top = 0, right = 0, bottom = 0;
		bool valid = false;
		bool operator==(const Bounds&) const = default;
	};
	struct BuildOptions
	{
		float displayScale = 1;
		float maxErrorPixels = 0.25f;
		bool operator==(const BuildOptions&) const = default;
	};
	float ClosedDashCoordinate(float distance, float perimeter, const ShapeStyle&) noexcept;
	struct Path
	{
		std::vector<Vec2> points;
		std::vector<float> lengths; // 与 points 同长；闭合轮廓最后一点重复起点。
		bool closed = false;
	};
	using Triangle = std::array<Vec2, 3>;
	enum class ControlKind : uint32_t { Endpoint, Vertex, Center, Radius, Corner };
	struct ControlPoint { uint32_t partId = 0, index = 0; ControlKind kind = ControlKind::Vertex; Vec2 position; };
	struct GeometryPart
	{
		uint32_t partId = 0;
		Kind kind = Kind::Line;
		Geometry geometry; // 原始局部参数，解析渲染可与 transform 组合使用。
		Transform transform;
		ShapeStyle style; // width 已按局部变换的等效比例变换到画布像素。
		std::vector<Path> paths;
		std::vector<Triangle> triangles;
		std::vector<ControlPoint> controls;
		Bounds bounds;
	};
	struct GeometryResult { std::vector<GeometryPart> parts; Bounds bounds; };
	enum class PrimitiveKind : uint32_t { Segment, Triangle, Ellipse, RoundedRectangle };
	inline constexpr uint32_t kPrimitiveForceSolid = 16; // 同一覆盖批次中的实线箭头不参与箭杆虚线。
	struct alignas(16) GpuPrimitive
	{
		Vec2 p0, p1, p2, p3;
		float pathStart = 0, pathLength = 0, halfWidth = 0, radius = 0;
		uint32_t kind = 0, flags = 0;
		float padding[2] = {};
	};
	static_assert(sizeof(GpuPrimitive) == 64);
	static_assert(offsetof(GpuPrimitive, p0) == 0 && offsetof(GpuPrimitive, p1) == 8);
	static_assert(offsetof(GpuPrimitive, p2) == 16 && offsetof(GpuPrimitive, p3) == 24);
	static_assert(offsetof(GpuPrimitive, pathStart) == 32 && offsetof(GpuPrimitive, pathLength) == 36);
	static_assert(offsetof(GpuPrimitive, halfWidth) == 40 && offsetof(GpuPrimitive, radius) == 44);
	static_assert(offsetof(GpuPrimitive, kind) == 48 && offsetof(GpuPrimitive, flags) == 52 && offsetof(GpuPrimitive, padding) == 56);
	struct RenderBatch
	{
		ShapeStyle style;
		bool fill = false;
		uint32_t partId = 0;
		std::vector<GpuPrimitive> primitives;
		bool auxiliary = false; // 派生部件与相邻同材质批次求覆盖并集。
	};
	struct RenderData { std::vector<RenderBatch> batches; Bounds bounds; };
	struct ValidationResult
	{
		std::string error;
		explicit operator bool() const noexcept { return error.empty(); }
	};
	// 自定义处理器只输出局部几何；注册完成后 Freeze，渲染期间只读。
	using GeometryBuilder = std::function<bool(const Geometry&, const BuildOptions&, GeometryPart&, std::string&)>;
	class Registry
	{
	public:
		Registry();
		bool Register(Kind kind, GeometryBuilder builder);
		void Freeze() noexcept;
		bool IsFrozen() const noexcept;
		const GeometryBuilder* Find(Kind kind) const noexcept;
	private:
		std::vector<std::pair<Kind, GeometryBuilder>> builders_;
		bool frozen_ = false;
	};
	const Registry& DefaultRegistry();
	Vec2 ApplyTransform(const Transform&, Vec2) noexcept;
	Transform ComposeTransforms(const Transform& outer, const Transform& inner) noexcept;
	bool IsZeroId(const ObjectId&) noexcept;
	ValidationResult Validate(const ShapeObject&, const Registry& = DefaultRegistry());
	bool BuildGeometry(const ShapeObject&, GeometryResult&, const BuildOptions& = {},
		std::string* error = nullptr, const Registry& = DefaultRegistry());
	bool BuildRenderData(const ShapeObject&, RenderData&, const BuildOptions& = {},
		std::string* error = nullptr, const Registry& = DefaultRegistry());
	// 渲染与标准降级共用；不加入本体部件或控制点集合。
	bool BuildAuxiliaryGeometry(const ShapeObject&, GeometryResult&, const BuildOptions& = {},
		std::string* error = nullptr, const Registry& = DefaultRegistry());
	std::vector<ControlPoint> ControlPoints(const GeometryResult&);
	enum class HitKind : uint32_t { None, Fill, Stroke };
	struct HitResult { ObjectId objectId = {}; uint32_t partId = 0; HitKind kind = HitKind::None; float distance = 0; };
	HitResult HitTest(const ShapeObject&, const GeometryResult&, Vec2 point, float tolerance = 0);
	bool IsDashVisible(float pathDistance, const ShapeStyle&) noexcept;
	Bounds UnionBounds(Bounds, Bounds) noexcept;
	std::optional<ShapeObject> MakeConstructedShape(const Construction&, const ShapeStyle&,
		const ObjectId&, uint64_t revision = 1, std::string* error = nullptr);
	// 工具能力由当前预设定义；私有元数据仅解 v7，不迁移 v3/v4 棱柱/棱锥。
	struct ToolCapabilities
	{
		bool enabled = false, multiStage = false, points = false, fill = false, regularSides = false;
	};
	ToolCapabilities GetToolCapabilities(PresetKind) noexcept;
	CreationMode DefaultCreationMode(PresetKind) noexcept;
	std::optional<ShapeObject> MakePresetShape(const ToolSpec&, Vec2 start, Vec2 end,
		const ShapeStyle&, const ObjectId&, uint64_t revision = 1, std::string* error = nullptr);
	std::optional<ShapeObject> MakeLegacyShape(LegacyKind, Vec2 start, Vec2 end,
		float width, uint32_t rgb, float opacity, ObjectId);
	class GeometryCache
	{
	public:
		std::shared_ptr<const GeometryResult> Get(const ShapeObject&, const BuildOptions& = {}, std::string* error = nullptr);
		Bounds Invalidate(const ObjectId&, Bounds replacement = {});
		void Clear() noexcept;
	private:
		struct Entry { ObjectId id; uint64_t revision; BuildOptions options; std::shared_ptr<const GeometryResult> geometry; };
		std::vector<Entry> entries_;
	};
	enum class CommandKind : uint32_t { Create, ReplaceGeometry, ChangeStyle, Transform, Delete };
	struct ShapeCommand
	{
		CommandKind kind = CommandKind::Create;
		ObjectId objectId = {};
		uint64_t expectedRevision = 0;
		std::optional<ShapeObject> before, after;
	};
	// 先校验全部快照，再一次性替换目标；失败时不会部分修改。
	bool ApplyCommand(const ShapeCommand&, std::optional<ShapeObject>& target, std::string* error = nullptr);
	ShapeCommand InverseCommand(const ShapeCommand&);
	class CreationTransaction
	{
	public:
		bool Preview(ShapeObject candidate, std::string* error = nullptr);
		const std::optional<ShapeObject>& Candidate() const noexcept;
		std::optional<ShapeCommand> Commit(std::string* error = nullptr);
		void Cancel() noexcept;
	private:
		std::optional<ShapeObject> candidate_;
	};
}
