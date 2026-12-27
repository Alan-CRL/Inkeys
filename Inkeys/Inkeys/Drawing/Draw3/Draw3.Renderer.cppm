module;

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Draw3.Performance.h"
#include "../../../../inkStrokeModelerTest/draw3/shape_core.h"
#include "Draw3.EraserCursor.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <d3d11.h>
#include <d2d1_1.h>
#include <d3d11_1.h>
#include <DirectXMath.h>
#include <dxgi1_2.h>
#include <dxgi1_4.h>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>
#include <wrl/client.h>

#include "Draw3.WhiteboardPattern.h"

export module Inkeys.Drawing.Draw3.renderer;

export import Inkeys.Drawing.Draw3.laser_particles;
import Inkeys.Drawing.Draw3.background;
import Inkeys.Drawing.Draw3.ink_document;
import Inkeys.Drawing.Draw3.pen_cursor;
import Inkeys.Drawing.Draw3.graphics_initialization;

export namespace Inkeys::Drawing::Draw3
{
	inline const DirectX::XMFLOAT4 kTransparentLayerClearColor(0.0f, 0.0f, 0.0f, 0.0f);
	// L0 局部清除在声明范围外再扩的像素数：覆盖通用形状合成矩形比几何包络多出的 1 像素及取整误差。
	inline constexpr LONG kOperatorContentClearMargin = 2;
	// 每层登记的写入矩形上限；多指相距较远时各自成矩形，避免外包矩形接近整屏。
	inline constexpr size_t kOperatorContentRectCapacity = 8;
	// 各矩形面积之和超过画布的 1/N 时改用整屏清除（保守分界线，见阶段 B 设计）。
	inline constexpr long long kOperatorContentPartialClearDivisor = 16;
	// L0/L1 清除与合成的累计次数，只供自检和诊断读取。清除按“层”计（一层含 Add、Retain 两张图）。
	struct OperatorLayerCounters
	{
		uint64_t fullClears = 0;
		uint64_t partialClears = 0;
		uint64_t skippedClears = 0;
		uint64_t dualResolves = 0;
		uint64_t singleResolves = 0;
		uint64_t tailPathStrokes = 0;     // 抬笔走路径 A（沿用 L1 前缀，只画尾段）的笔数
		uint64_t isolatedPathStrokes = 0; // 抬笔走路径 B（整笔重画进隔离工作区）的笔数
		uint64_t shapeFullClears = 0;
		uint64_t shapePartialClears = 0;
		uint64_t shapeSkippedClears = 0;
		uint64_t regionalTailStrokes = 0;
		uint64_t skippedActiveLayerRebuilds = 0;
	};
	// 激光纹理操作按张累计，供自检读取。
	struct LaserSurfaceCounters
	{
		uint64_t fullClears = 0;
		uint64_t rectClears = 0;
		uint64_t skippedClears = 0;
		uint64_t bakeCopies = 0;
		uint64_t backupAllocations = 0;
	};
	// 绘制小对象（D2D 目标位图、RTV）的累计创建次数，供层诊断按差值报告、自检断言连续更新不增长。
	struct DrawObjectCounters
	{
		uint64_t d2dTargetBitmaps = 0;
		uint64_t renderTargetViews = 0;
	};
	// D2D 目标位图缓存：由持有目标纹理的一方保存，随纹理一起释放（位图持有表面引用，身份不会被新纹理复用）；
	// D2D 设备代次变化时重建。默认只作绘制目标；需要同时作 DrawBitmap 源时去掉 CANNOT_DRAW。
	struct D2DTargetBitmap
	{
		Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
		std::uint64_t generation = 0;
		D2D1_BITMAP_OPTIONS options = static_cast<D2D1_BITMAP_OPTIONS>(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
	};
	inline constexpr float kLaserSolidDiameterAt96Dpi = 5.0f;
	inline constexpr float kLaserCoreDiameterRatio = 1.0f / 3.0f;
	inline constexpr float kLaserDiffuseExtentAt96Dpi = 5.0f;
	inline constexpr float kLaserScatterHalfWidthToCoreRatio = 0.4f;
	inline constexpr float kShapeRoundedCornerRadiusAt96Dpi = 4.0f;
	inline constexpr float kShapeDashLengthToWidthRatio = 4.0f;
	inline constexpr float kShapeDashGapToWidthRatio = 6.0f;
	// Laser 的 InkPoint.r 统一表示彩色实体外半径；漫反射宽度不随压力变化。
	constexpr float LaserSolidRadius(float dpiScale = 1.0f) noexcept
	{
		return kLaserSolidDiameterAt96Dpi * 0.5f * dpiScale;
	}

	constexpr float LaserCoreRadius(float solidRadius) noexcept
	{
		return solidRadius * kLaserCoreDiameterRatio;
	}

	constexpr float LaserDiffuseExtent(float dpiScale = 1.0f) noexcept
	{
		return kLaserDiffuseExtentAt96Dpi * dpiScale;
	}

	constexpr float LaserVisualRadius(float solidRadius, float dpiScale = 1.0f) noexcept
	{
		return solidRadius + LaserDiffuseExtent(dpiScale);
	}

	// 表示渲染器支持的墨迹几何形状。
	enum class StrokeShape : uint32_t
	{
		RoundCapsule = 0,
		EraseRectSweep = 23 // 与 HLSL 共用编号；临时点 r/time 为矩形半宽/半高。
	};

	// 描述几何覆盖率要写入绘制墨水还是擦除墨水。
	enum class InkOperatorKind : uint32_t
	{
		Draw = 0,
		Erase = 1
	};

	// L1/L0 通常属于同一笔并取覆盖率并集；调试着色时可按时间顺序叠加。
	enum class OperatorLayerMergeMode : uint32_t
	{
		CoverageUnion = 0,
		Ordered = 1
	};

	// 描述一个带半径和时间戳的墨迹采样点。
	struct InkPoint
	{
		float x;
		float y;
		float r;
		float time;
	};

	static_assert(sizeof(InkPoint) == 16, "InkPoint 必须与结构化缓冲区布局保持一致");

	// 16..19 是既有墨迹 shader 协议；白板背景单独绑定形状 shader。
	enum class ShapePrimitiveKind : uint32_t
	{
		SolidLine = 16,
		DashedLine = 17,
		OutlineRectangle = 18,
		FilledRectangle = 19,
		WhiteboardBackground = 26
	};

	constexpr bool IsLineShapePrimitive(ShapePrimitiveKind kind) noexcept
	{
		return kind == ShapePrimitiveKind::SolidLine ||
			kind == ShapePrimitiveKind::DashedLine;
	}

	constexpr bool IsRectangleShapePrimitive(ShapePrimitiveKind kind) noexcept
	{
		return kind == ShapePrimitiveKind::OutlineRectangle ||
			kind == ShapePrimitiveKind::FilledRectangle;
	}

	// 恰好占用两个 InkPoint 槽：start.r 保存半线宽，其余额外字段保留为零。
	struct ShapePrimitive
	{
		InkPoint start = {};
		InkPoint end = {};
	};

	static_assert(sizeof(ShapePrimitive) == 32,
		"ShapePrimitive 必须与两个连续 InkPoint 槽保持一致");

	// 与 shader 相同，把固定圆角钳制到矩形短边的一半。
	float ClampShapeRoundedCornerRadius(
		const ShapePrimitive& primitive, float configuredRadius) noexcept;

	// 荧光笔是固定竖直矩形沿中心线扫掠的 primitive；p1 == p2 表示单击矩形。
	struct HighlighterPrimitive
	{
		DirectX::XMFLOAT2 p1 = {};
		DirectX::XMFLOAT2 p2 = {};
		DirectX::XMFLOAT2 halfSize = { 1.25f, 25.0f };
	};

	static_assert(sizeof(HighlighterPrimitive) == 24,
		"HighlighterPrimitive 必须与结构化缓冲区布局保持一致");

	// Laser 笔尖的 radius 是彩色实体外半径；粒子改由独立 GPU 缓冲区保存。
	struct LaserDot
	{
		float x = 0.0f;
		float y = 0.0f;
		float radius = 0.0f;
		float opacity = 0.0f;
	};

	static_assert(sizeof(LaserDot) == 16,
		"LaserDot 必须与 InkPoint/结构化缓冲区布局保持一致");

	// 独立 b1 常量缓冲区；字段顺序必须与 ink.hlsli 的 LaserStyleBuffer 一致。
	struct LaserStyleConstants
	{
		DirectX::XMFLOAT4 radii = {};
		DirectX::XMFLOAT4 coreColor = {};
		DirectX::XMFLOAT4 scatterColor = {};
		DirectX::XMFLOAT4 borderColor = {};
		DirectX::XMFLOAT4 edgeColor = {};
		DirectX::XMFLOAT4 glowColor = {};
		DirectX::XMFLOAT4 parameters = {};
		DirectX::XMFLOAT4 dissolveProjection = {};
		DirectX::XMFLOAT4 dissolveEdge = {};
	};

	static_assert(sizeof(LaserStyleConstants) == 144,
		"LaserStyleConstants 必须与 HLSL b1 保持 16 字节对齐");

	struct HighlighterGeometry
	{
		std::vector<HighlighterPrimitive> primitives;
		RECT bounds = { 0, 0, 0, 0 };
	};

	// 一个临时层保存仿射操作 Result = Add + Retain * Below。
	struct OperatorLayerResources
	{
		Microsoft::WRL::ComPtr<ID3D11Texture2D> addTexture;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> addRTV;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> addSRV;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> retainTexture;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> retainRTV;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> retainSRV;
	};

	// 通用 RGBA8 Laser 层；按用途保存稳定预乘颜色或单笔 coverage。
	struct LaserCoverageResources
	{
		Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
		// 内容已知时，writtenBounds 之外全为零。刚创建或未声明范围的写入视为未知。
		RECT writtenBounds = {};
		bool contentUnknown = true;
	};

	// 低分辨率概览占位（C2a S6）：f = 0 只显示占位，f = 1 只显示 L2；结果 = f·L2 + (1 − f)·opacity·overview。
	struct OverviewPlaceholderTile
	{
		RECT rect = {};
		float fade = 0.0f;
	};

	struct OverviewPlaceholderRequest
	{
		ID3D11ShaderResourceView* overview = nullptr;
		// 屏幕像素 → 概览 uv：uv = screen × uvScale + uvOffset（按像素左上角）。
		float uvScaleX = 0.0f;
		float uvScaleY = 0.0f;
		float uvOffsetX = 0.0f;
		float uvOffsetY = 0.0f;
		float opacity = 0.5f;
		RECT coverage = {};
		std::span<const RECT> invalidRects;
		std::span<const OverviewPlaceholderTile> fading;
		uint64_t* drawnInvalidArea = nullptr;
	};

	// 无窗口生产上传/合成验证：只创建 WARP 离屏资源，不创建 HWND 或交换链。
	int RunRendererUploadValidation() noexcept;
	class InkRenderer;
	bool ValidateEraserCursorPreparation(InkRenderer& fixture) noexcept;
	// 无窗口生产验证：画布调试板在 L2/L1/L0 之下、关闭时字节一致，以及标记原语的真实像素读回。
	int RunCanvasDebugOverlayValidation() noexcept;
	// 无窗口生产验证：白板背景纹理 under pass 与主题预览 D2D 参考、alpha 不累积、相位和门控的真实像素读回。
	int RunWhiteboardPatternValidation() noexcept;
	bool ValidateD2DInterop(D3D_DRIVER_TYPE driver, HWND recoveryWindow = nullptr);
	int RunLaserResourceLifecycleValidation() noexcept;

	// 每段的屏幕矩形与物理纹理矩形等大。
	struct L2RectMapping
	{
		struct Piece { RECT screen, texture; };
		std::array<Piece, 4> pieces = {};
		size_t count = 0;
	};

	// 管理墨迹着色器、绘制图层及其 D3D11 资源。
	class InkRenderer
	{
	public:
		void SetPerformanceSession(PerformanceSession* session) noexcept
		{ performance_ = session; laserParticleSystem_.SetPerformanceSession(session); }
		void SetPerformancePass(PerformanceGraphicsPass pass) noexcept
		{ if (performance_) { performancePass_ = pass; laserParticleSystem_.SetPerformancePass(pass); } }
		// 仅绘制 owner 的历史缓存借用旁挂；参数和 view 匹配仍由 lazy builder 调用。
		PerformanceSession* PerformanceSessionForOwner() const noexcept { return performance_; }
		PerformanceGraphicsArguments PerformanceArgumentsForOwner(ID3D11Resource* resource = nullptr,
			std::uint64_t bytes = 0, std::uint64_t offset = 0, ID3D11Resource* related = nullptr,
			std::uint32_t argument0 = 0, std::uint32_t argument1 = 0) const noexcept
		{ return TraceArguments(resource, bytes, offset, related, argument0, argument1); }
		ID3D11Resource* PerformanceResourceForOwner(ID3D11View* view) const noexcept
		{ return TraceViewResource(view); }

		// 兼容上传是否实际生效（兆芯开关且为兆芯硬件设备，或兼容一下的任意硬件设备）；设备性能签名只记生效值。
		bool UsesZhaoxinCompatibleUpload() const noexcept { return useDefaultStructuredUpload_; }

		Microsoft::WRL::ComPtr<ID3D11Device> device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;

		Microsoft::WRL::ComPtr<ID3D11Texture2D> backBufferTexture;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> layerL2Texture;
		OperatorLayerResources layerL1;
		OperatorLayerResources layerL0;
		LaserCoverageResources laserCompositedColor;
		LaserCoverageResources laserStrokeCoverage;

		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> backBufferRTV;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> layerL2RTV;
		POINT L2Origin() const noexcept { return l2Origin_; }
		void AdvanceL2Origin(LONG dx, LONG dy) noexcept;
		L2RectMapping MapL2Rect(RECT screen) const noexcept;
		bool NormalizeL2();
		bool ApplyOperatorLayerToPhysicalL2(const OperatorLayerResources& layer, RECT tileLocalRect);
		// 丢失像素时同步更新就绪表；启用计时后也通知成功转回。
		std::function<void(bool preserved, unsigned axes, double ms)> onL2Normalized;
		bool measureL2Normalize = false;
		void SetL2ScratchAllocationFailureForTesting(bool fail) noexcept { forceL2ScratchAllocationFailure_ = fail; }

		Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader;
		Microsoft::WRL::ComPtr<ID3D11Buffer> globalCB;
		Microsoft::WRL::ComPtr<ID3D11Buffer> laserStyleCB;
		Microsoft::WRL::ComPtr<ID3D11Buffer> inkDataBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> inkDataSRV;
		Microsoft::WRL::ComPtr<ID3D11Buffer> compositeVertexBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> compositeVertexSRV;
		Microsoft::WRL::ComPtr<ID3D11Buffer> highlighterPrimitiveBuffer;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> highlighterPrimitiveSRV;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> operatorSampler;

		Microsoft::WRL::ComPtr<ID3D11BlendState> strokeOperatorBlendState;
		Microsoft::WRL::ComPtr<ID3D11BlendState> operatorResolveBlendState;
		Microsoft::WRL::ComPtr<ID3D11BlendState> laserCoverageBlendState;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterState;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState> laserScissorRasterState;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> dsState;

		size_t m_bufferHead = 0;
		// 仅在当前 D3D11 device 显式支持动态 SRV 的 NO_OVERWRITE 时使用环形写入。
		bool mapNoOverwriteOnDynamicBufferSRV = false;
		static constexpr size_t kMaxBufferCapacity = 200000;
		float viewportWidth = 0.0f;
		float viewportHeight = 0.0f;

		// 绘制一组墨迹点，并兼容只有一个点的点击。
		int DrawStrokeOrDot(std::span<const InkPoint> points, DirectX::XMFLOAT4 color,
			StrokeShape shape = StrokeShape::RoundCapsule,
			InkOperatorKind operatorKind = InkOperatorKind::Draw);
		// 将墨迹点分批写入结构化缓冲区并提交绘制。
		int DrawStroke(std::span<const InkPoint> points, DirectX::XMFLOAT4 color,
			StrokeShape shape = StrokeShape::RoundCapsule,
			InkOperatorKind operatorKind = InkOperatorKind::Draw);
		void SetSweepOnlyStrokeGeometryEnabled(bool enabled) noexcept { sweepOnlyStrokeGeometryEnabled_ = enabled; }
		// 绘制固定矩形 sweep，临时层使用 Add/MAX、Retain/MIN 累积覆盖率。
		int DrawHighlighterPrimitives(std::span<const HighlighterPrimitive> primitives,
			DirectX::XMFLOAT4 color, InkOperatorKind operatorKind = InkOperatorKind::Draw);
		// 同类 Shape 复用 InkData，一批 primitive 只提交一次 Draw。
		// 后两个参数仅供画布调试标记覆盖到 backbuffer：默认值保持原 L0/L1 operator 行为。
		int DrawShapePrimitives(std::span<const ShapePrimitive> primitives,
			ShapePrimitiveKind kind, DirectX::XMFLOAT4 color,
			InkOperatorKind operatorKind = InkOperatorKind::Draw,
			ID3D11BlendState* blendStateOverride = nullptr,
			float cornerRadiusOverride = -1.0f,
			ID3D11RasterizerState* rasterStateOverride = nullptr);
		// 混合新旧多点图形时保留旧 shader 像素，但逐对象按 source-over 提交。
		bool DrawOrderedLegacyShapePrimitive(const ShapePrimitive& primitive,
			ShapePrimitiveKind kind, DirectX::XMFLOAT4 color);
		// 通用图形接入当前操作层；内部先按材质合成，最后一次提交到调用方 MRT。
		bool DrawShapeObject(const ::draw3::shapes::ShapeObject& object,
			float originX = 0, float originY = 0, float displayScale = 1);
		bool DrawShapeRenderData(const ::draw3::shapes::RenderData& data,
			float originX = 0, float originY = 0);
		// 一次性候选（编辑拖动预览）不进入 id/revision 缓存，避免预览修订挤出其他图形。
		bool DrawTransientShapeObject(const ::draw3::shapes::ShapeObject& object,
			float originX = 0, float originY = 0, float displayScale = 1);
		std::size_t ShapeRenderCacheSize() const noexcept;
		// 页面权威安装清空派生缓存；单对象重放可仅淘汰其全部历史修订。
		void ClearShapeRenderCache() noexcept;
		void InvalidateShapeCache(const ::draw3::shapes::ObjectId& id) noexcept;
		// 按 DPI 配置固定 4 DIP 圆角。
		void ConfigureShapePrimitives(float dpiScale) noexcept;
		// 低分辨率概览（C2a S9）：临时替换笔画/图元的算子混合状态（如双源“Add + Retain × 目标”直接应用），
		// 传 nullptr 恢复默认；只影响 DrawStroke、荧光笔图元与形状图元。
		ID3D11BlendState* SetOperatorBlendOverride(ID3D11BlendState* blendState) noexcept
		{
			auto* previous = operatorBlendOverride_;
			operatorBlendOverride_ = blendState;
			return previous;
		}
		// 以零像素视口预热 shape 16..19，避免首次选用时驱动延迟编译。
		void WarmUpShapeShaders() noexcept;
		// 在当前 backbuffer 最上层绘制一枚瞬态应用光标，不修改 L0/L1/L2。
		bool DrawTransientDrawingCursor(const DrawingCursorVisual& visual);
		// cachedView：调用方随目标纹理保存的 RTV（仅子资源 0 的独占纹理）；为空时每次新建。
		// 须用 std::addressof 传入：WRL ComPtr 的 operator& 转成 ComPtr* 时会先清空原指针。
		HRESULT DrawCursorTile(ID3D11Texture2D* target, UINT subresource, POINT offset,
			SIZE request, SIZE extent, const std::function<bool()>& draw,
			Microsoft::WRL::ComPtr<ID3D11RenderTargetView>* cachedView = nullptr);
		// 仅绘制 owner 调用；外观切换与设备重建释放精灵，位置和档内尺寸不失效。
		void InvalidateEraserCursorCache() noexcept;
		uint32_t CachedEraserCursorBakeShortSide(const DrawingCursorAppearance& appearance) const noexcept;
		void SetEraserCursorTimingEnabled(bool enabled) noexcept { eraserCursorTimingEnabled_ = enabled; }
		// 把可变压力胶囊写入当前 Laser coverage，四通道使用 MAX 累积。
		int DrawLaserCoverage(std::span<const InkPoint> points, RECT scissorRect = {});
		// 将单笔 coverage 解析为材质，并按 source-over 叠加到目标。
		bool ResolveLaserStrokeCoverage(
			ID3D11RenderTargetView* dstRTV, RECT rect, float opacity = 1.0f);
		// 对稳定 L1 与实时 L0 coverage 逐通道取 MAX 后，只解析一次 Laser 材质。
		bool ResolveLaserIncrementalCoverage(
			ID3D11RenderTargetView* dstRTV, RECT rect, float opacity = 1.0f);
		// 将已烘干的预乘颜色层按整组 opacity 叠加到目标。
		bool ResolveLaserCompositedColor(
			ID3D11RenderTargetView* dstRTV, RECT rect, float opacity,
			const LaserDissolveFront& front = {});
		// 以不混合的矩形写零局部清理单笔 scratch。
		bool ClearLaserCoverageRect(RECT rect);
		bool ClearLaserLiveCoverageRect(RECT rect);
		// Laser 大纹理只在工具控制边界准备；失败不发布半套资源。
		bool EnsureLaserResources(UINT width, UINT height);
		bool LaserResourcesAvailable() const noexcept;
		void ReleaseLaserResources() noexcept;
		// 当前持有纹理的名义像素字节，不包含驱动/进程内存口径。
		uint64_t LaserResourceBytes() const noexcept;
		// 烘焙原位写颜色。多层先备份本批写域，失败时 Abort 拷回。
		bool BeginLaserBake(RECT bounds, bool needsBackup);
		ID3D11RenderTargetView* LaserBakeTarget() const noexcept;
		void CommitLaserBake(RECT bounds) noexcept;
		void AbortLaserBake() noexcept;
		// 撤回使用同一颜色事务；活动的增量 coverage 在期间临时换出。
		bool BeginLaserUndo(RECT rect, bool preserveIncrementalCoverage);
		bool ReplayLaserStroke(std::span<const InkPoint> points, RECT rect, int rasterWidth, int rasterHeight);
		void FinishLaserUndo(bool succeeded, RECT remainingBounds);
		// 仅在绘制线程选择 Laser 后创建 L0 coverage；失败在本次资源会话降级到完整重绘。
		bool EnsureLaserIncrementalCoverageResources();
		bool LaserIncrementalCoverageAvailable() const noexcept;
		void ClearLaserIncrementalCoverage();
		// 批量绘制 Laser 笔尖，不修改任何画布层。
		bool DrawLaserDots(std::span<const LaserDot> dots);
		// 固定实例绘制粒子池；过期、未释放和空槽在粒子顶点着色器中退化。
		void DrawLaserParticles(LaserParticlePass pass = LaserParticlePass::UnderBody);
		// 点击光波：独立的环形图元，走墨迹着色器的类型 10，不经过粒子池。
		void DrawLaserClickWaves(std::span<const LaserClickWaveVisual> waves);
		// 以零像素 draw call 预热可用路径；主体在选择时就绪后再预热完整 Laser 路径。
		// 消除 Qualcomm/Adreno 等延迟编译驱动的首笔卡顿；对 Nvidia/AMD/Intel/WARP 无额外开销。
		void WarmUpLaserShaders() noexcept;
		// 按 DPI 与所选颜色配置白芯、实体外套、散射和固定漫反射尺寸。
		void ConfigureLaserStyle(float dpiScale,
			DirectX::XMFLOAT4 shellColor) noexcept;
		void ConfigureLaserParticles(
			const LaserParticleConfig& configuration) noexcept;
		bool LaserParticlesAvailable() const noexcept;
		// 提前建好粒子池并预热粒子着色器（选中激光笔且开了粒子效果时调用），第一笔落下时不再现场创建。
		void PrepareLaserParticles() noexcept;
		// 没有存活粒子时归还粒子池（约 2 MB 显存与 2 MB 内存），下次有粒子时自动重建。
		void ReleaseIdleLaserParticles() noexcept;
		void ReleaseIdleLaserDriftPool() noexcept;
		// 清空飘散的过渡：清空前把画布层（L2）留一份，之后每帧用激光飘散同一张碎裂遮罩（类型 11）
		// 把它画在粒子下面，直到碎完后释放。CPU 退路传入已清除无效域的取样副本。
		bool CaptureCanvasClearSnapshot(std::span<const RECT> invalidRects = {}, ID3D11Texture2D* sampledCopy = nullptr);
		// 快照已不在（例如窗口尺寸变化后被释放）时返回 false。
		bool ResolveCanvasClearSnapshot(ID3D11RenderTargetView* dstRTV, RECT rect, const LaserDissolveFront& front);
		void ReleaseCanvasClearSnapshot() noexcept;
		bool HasCanvasClearSnapshot() const noexcept { return canvasClearSnapshotSRV_ != nullptr; }
		// 把已落定的画布层（L2，预乘 BGRA）映射给 visitor 只读访问，供清空时生成飘散粒子。
		// 无效域清透明；需要碎裂底图时，交出粒子实际读取的 staging 供快照复用。
		using CanvasPixelVisitor = void (*)(void* context, const uint32_t* pixels, size_t rowPitchBytes,
			uint32_t width, uint32_t height);
		bool VisitCanvasPixels(CanvasPixelVisitor visitor, void* context, std::span<const RECT> invalidRects = {},
			Microsoft::WRL::ComPtr<ID3D11Texture2D>* sampledCopy = nullptr);
		// 推进粒子时钟并写入本帧出生的粒子；只有 GPU 清空请求会派发生成着色器。
		bool HasActiveLaserParticles() const noexcept;
		// 返回生效档位是否变化（降档上限可能使请求无效）。
		bool SetLaserParticleLimit(LaserParticleLimit limit) noexcept;
		uint32_t LaserParticleMaximumSeeds() const noexcept;
		uint32_t PrepareLaserDriftPool() noexcept;
#if INKEYS_TESTING
		bool LaserDriftPoolResourcesCreatedForTest() const noexcept
		{
			return laserParticleSystem_.ResourcesCreated(LaserParticlePass::UnderBody);
		}
		void SetClearSpawnCreationFailureForTest(bool fail) noexcept
		{
			LaserParticleSystemTestAccess::SetClearSpawnCreationFailure(laserParticleSystem_, fail);
		}
		void SetMaximumLaserDriftTierForTest(int tier) noexcept
		{
			LaserParticleSystemTestAccess::SetMaximumDriftTier(laserParticleSystem_, tier);
		}
#endif
		LaserParticleStepResult StepLaserParticles(int64_t nowQpc, int64_t qpcFrequency,
			std::span<const LaserParticleSeed> trailSeeds, std::span<const LaserDriftParticle> plainDrift = {},
			std::span<const LaserDriftParticle> dissolveDrift = {}, float dipPerPixel = 1.0f,
			LaserDissolveParticleControl dissolve = {}, const LaserClearSpawnRequest* clearSpawn = nullptr) noexcept;
		bool GpuClearSpawnAvailable() noexcept;
		std::optional<LaserClearSpawnReadback> PollClearSpawn() noexcept;
		void RemoveLaserParticleGroup(uint32_t group, bool endDissolve = false) noexcept;
		void ResetLaserParticles() noexcept;
		// 返回本进程当前 local/non-local GPU 显存占用；旧 DXGI 不支持时返回负值。
		// 绘制线程按需查询。交换链缓冲由呈现会话计量。
		uint64_t SizeDependentBytes() const noexcept;
		std::optional<double> QueryVideoMemoryUsageMiB() const noexcept;
		// ---- 画布调试覆盖层：仅在启用画布调试时创建资源；关闭时全部为空操作 ----
		// 创建（或按新尺寸重建）板子与标签纹理及其管线；已就绪且尺寸一致时直接返回 true。
		// recreated 非空时报告本次是否（重新）创建了纹理，调用方据此重新上传内容。
		bool EnsureDebugOverlayResources(UINT plateWidth, UINT plateHeight,
			UINT labelWidth, UINT labelHeight, UINT labelSlots, bool* recreated = nullptr) noexcept;
		bool DebugOverlayResourcesReady() const noexcept;
		void ReleaseDebugOverlayResources() noexcept;
		// 位图为预乘 BGRA，行距以像素计；板子位图固定位于纹理左上角。
		bool UploadDebugPlate(const std::uint32_t* pixels, UINT width, UINT height,
			UINT stridePixels) noexcept;
		bool UploadDebugLabel(UINT slot, const std::uint32_t* pixels, UINT width, UINT height,
			UINT stridePixels) noexcept;
		// 板子在画布中的位置；visible=false 时合成路径不做任何额外工作。
		void SetDebugPlate(RECT screenRect, bool visible) noexcept;
		// 把板子画在 backbuffer 已合成内容（L2 + L1/L0）的下方，只写 dirty ∩ 板子矩形。
		bool DrawDebugPlateUnder(RECT dirty) noexcept;
		// 以 over 混合把标签位图画到 backbuffer（调用方保证区域已重新合成）。
		bool DrawDebugLabel(UINT slot, int x, int y, UINT width, UINT height) noexcept;
		// 在 backbuffer 上以 over 混合绘制解析 Shape（虚线/实线/矩形边框），不触碰 L0/L1/L2。
		int DrawDebugMarkerShapes(std::span<const ShapePrimitive> primitives,
			ShapePrimitiveKind kind, DirectX::XMFLOAT4 color, float cornerRadiusPx);
		// ---- 白板背景纹理：只写 backbuffer 的 under pass，绝不进入 L2/历史/快照 ----
		// 把点阵/网格画在 backbuffer 已合成内容（L2 + L1/L0 + 调试板）之下。under 混合
		// （Src=INV_DEST_ALPHA, Dest=ONE）不是幂等的：重复绘制同一像素会累积 alpha，
		// 因此只写 dirty∩画布并用 scissor 硬约束，调用方保证该矩形刚由 L2 重新拷贝。
		// params 未启用时为空操作；返回 false 表示 GPU 资源/提交失败（不得重试同一矩形）。
		bool DrawBackgroundStackUnder(const BackgroundStack& stack, const InkViewport& viewport,
			float dpiScale, std::span<const RECT> dirty);
		bool DrawWhiteboardSolidUnder(std::uint32_t rgb, RECT dirty);
		bool DrawWhiteboardPatternUnder(const WhiteboardPatternParams& params, RECT dirty) noexcept;
		// 复制纹理中的指定矩形区域。
		void CopyResource(ID3D11Texture2D* dst, ID3D11Texture2D* src, RECT rect);
		// 将 L1/L0 仿射操作统一应用到目标 RGBA。
		bool ApplyOperatorLayers(ID3D11RenderTargetView* dstRTV,
			const OperatorLayerResources& stableLayer, const OperatorLayerResources& liveLayer,
			RECT rect, OperatorLayerMergeMode mergeMode = OperatorLayerMergeMode::CoverageUnion);
		// 批量合成要求裁剪后的矩形两两不相交。
		bool ApplyOperatorLayers(ID3D11RenderTargetView* dstRTV,
			const OperatorLayerResources& stableLayer, const OperatorLayerResources& liveLayer,
			std::span<const RECT> rects, OperatorLayerMergeMode mergeMode = OperatorLayerMergeMode::CoverageUnion);
		// 替换无效域并淡入已补齐的矩形，只写与 clip 的交集。
		bool ResolveInkRegions(std::span<const RECT> rects, bool orderLiveOverStable,
			const OverviewPlaceholderRequest* placeholder);
		bool ApplyActiveOperatorLayers(ID3D11RenderTargetView* target, std::span<const RECT> rects,
			OperatorLayerMergeMode mergeMode);
		bool CompositeOverviewPlaceholder(const OverviewPlaceholderRequest& request, RECT clip) noexcept;
		// 仅绘制线程使用。设备丢失由呈现器转入现有恢复流程。
		// cache：调用方随目标纹理保存的位图；为空时后备缓冲用渲染器自己的缓存，其余目标每次新建
		// （DComp 图集表面只在 BeginDraw 到 EndDraw 之间有效，不能缓存）。
		HRESULT DrawD2DToTexture(GraphicsDeviceResources& graphics, ID3D11Texture2D* target,
			const std::function<HRESULT(ID2D1DeviceContext*, std::uint64_t)>& draw, D2DTargetBitmap* cache = nullptr);
		HRESULT DrawD2DToSurface(GraphicsDeviceResources& graphics, IDXGISurface* target,
			const std::function<HRESULT(ID2D1DeviceContext*, std::uint64_t)>& draw, D2DTargetBitmap* cache = nullptr);
		// 缓存命中（同一 D2D 设备代次）直接返回，否则按 cache.options 新建并计数。
		HRESULT BindD2DTarget(ID2D1DeviceContext* dc, std::uint64_t generation, IDXGISurface* surface, D2DTargetBitmap& cache);
		const DrawObjectCounters& DrawObjects() const noexcept { return drawObjectCounters_; }
		// 调试框画刷：按 D2D 设备代次缓存，仅调试绘制使用。
		HRESULT DebugFrameBrush(ID2D1DeviceContext* dc, std::uint64_t generation, ID2D1SolidColorBrush** brush);
		// 更新视口和屏幕尺寸。
		void SetScreenSize(float width, float height);
		// 设置当前输出合并目标。
		void SetOMTarget(ID3D11RenderTargetView* renderTargetView);
		// 同时绑定操作层的 Add/Retain 两个输出目标。绑定 L0 或 L1 而不声明范围时，视为写入范围未知（下一次局部清除退回整屏）。
		void SetOperatorTarget(const OperatorLayerResources& layer);
		// 同上，并声明本次绑定期间写入的像素范围（可超出画布，清除时裁剪；空矩形表示不写）。L0、L1 记账，其他层为空操作。
		// 范围须覆盖线宽、抗锯齿、笔尖锥形与预测段；局部清除另外外扩 kOperatorContentClearMargin。
		void SetOperatorTarget(const OperatorLayerResources& layer, const RECT& writeBounds);
		// 绑定但暂不记账：写域要到绘制完成后才知道时使用。调用方随后必须调用 NoteOperatorWrite（成功）
		// 或 MarkOperatorLayerUntracked（失败或范围不明），否则该层的登记与实际内容不一致。
		void BindOperatorTarget(const OperatorLayerResources& layer);
		void NoteOperatorWrite(const OperatorLayerResources& layer, const RECT& writeBounds) noexcept;
		// 未声明写域的绑定视为内容未知。预热显式声明空写域。
		void SetLaserCoverageTarget(LaserCoverageResources& layer);
		void SetLaserCoverageTarget(LaserCoverageResources& layer, RECT writeBounds);
		void SetLaserLiveCoverageTarget(RECT writeBounds);
		// 使用指定颜色清空渲染目标。
		void ClearRTV(ID3D11RenderTargetView* renderTargetView, DirectX::XMFLOAT4 color);
		bool CreateOperatorLayerResources(UINT width, UINT height, OperatorLayerResources& layer);
		// 将操作层恢复为不改变下层的单位操作。
		void ClearOperatorLayer(const OperatorLayerResources& layer);
		// L0/L1：只把自上次清除以来声明过的写入范围恢复为单位操作；没有写入时不清除；存在未声明写入、
		// 没有 ClearView 能力或各矩形面积之和超过画布 1/16 时退回整屏清除。其他层等同 ClearOperatorLayer。
		void ClearOperatorLayerContent(const OperatorLayerResources& layer);
		// 仅清除指定范围，保留写域登记与 L1 世代。
		bool SupportsClearView() const noexcept { return context1_ != nullptr; }
		bool CanClearOperatorLayerRegion(const OperatorLayerResources& layer) const noexcept;
		bool ClearOperatorLayerRegion(const OperatorLayerResources& layer, std::span<const RECT> rects) noexcept;
		// L0/L1 自上次清除以来确知没有任何写入（处处为单位操作）。其他层恒为 false。
		bool OperatorLayerEmpty(const OperatorLayerResources& layer) const noexcept;
		RECT OperatorContentBounds(const OperatorLayerResources& layer) const noexcept;
		// 绕过 SetOperatorTarget 直接改写层内容（拷贝、外部绑定）后调用，使下一次清除退回整屏。
		void MarkOperatorLayerUntracked(const OperatorLayerResources& layer) noexcept;
		// 只把一个操作层应用到目标 RGBA（另一层确知为空时使用，结果与双层合成逐像素相同）。
		bool ApplyOperatorLayer(ID3D11RenderTargetView* dstRTV, const OperatorLayerResources& layer, RECT rect);
		bool ApplyOperatorLayer(ID3D11RenderTargetView* dstRTV, const OperatorLayerResources& layer,
			std::span<const RECT> rects);
		const OperatorLayerCounters& OperatorCounters() const noexcept { return operatorCounters_; }
		// 整层清除、非接触写入、标记未知及纹理重建推进世代，接触前缀追加与局部清除保留世代。
		uint64_t StableLayerEpoch() const noexcept { return stableLayerEpoch_; }
		// 自上次整层清除以来，只有来源明确的接触写入。
		bool StableLayerContactOwned() const noexcept { return stableLayerEpoch_ == stableLayerOwnedEpoch_; }
		// 非接触绘制若已声明写域，仍须单独标记来源。
		void MarkStableLayerForeignWrite() noexcept { ++stableLayerEpoch_; }
		void CountCompletedStroke(bool tailPath) noexcept { ++(tailPath ? operatorCounters_.tailPathStrokes : operatorCounters_.isolatedPathStrokes); }
		void CountRegionalTailStroke() noexcept { ++operatorCounters_.regionalTailStrokes; }
		void CountSkippedActiveLayerRebuild() noexcept { ++operatorCounters_.skippedActiveLayerRebuilds; }
		const LaserSurfaceCounters& LaserCounters() const noexcept { return laserCounters_; }
		void ClearLaserCoverage(LaserCoverageResources& layer);
		void ClearAllLaserCoverage();
		void ClearLaserCompositedColor();
		// 创建依赖窗口尺寸的 backbuffer 和三层画布资源。
		bool CreateSizeDependentResources(IDXGISwapChain1* swapChain, UINT width, UINT height);
		// 释放依赖窗口尺寸的资源。
		void ReleaseSizeDependentResources();
		// 释放渲染器持有的全部 D3D11 资源。
		void ReleaseResources();
		// 调整交换链和三层画布尺寸，并保留左上角交集内容。
		bool Resize(IDXGISwapChain1* swapChain, UINT width, UINT height);
		// 初始化渲染器及其固定资源。forceCompatibleUpload 对应“硬件加速（兼容一）”：硬件设备上不看厂商启用兼容上传。
		bool Init(ID3D11Device* inDevice, ID3D11DeviceContext* inContext, IDXGISwapChain1* swapChain, UINT width, UINT height, D3D_DRIVER_TYPE driver,
			bool enableZhaoxinCompatibility, bool forceCompatibleUpload = false);

	private:
		// 与设备同寿命的独立 shader/b4，以及按当前目标尺寸惰性分配的操作层。
		bool EnsureShapePipeline();
		bool BindWhiteboardShapeShaders(std::uint32_t offset, DirectX::XMFLOAT4 color);
		bool EnsureShapeLayers();
		struct ShapeScratchContent;
		// 图形临时层（材质层、合成层）按上一次写域清除：没写过跳过；内容未知、无 ClearView 或超过画布 1/16 整屏清。
		void ClearShapeScratchLayer(const OperatorLayerResources& layer, ShapeScratchContent& content);
		// scissor 非空时图元只写入该矩形（需要带剪裁的光栅状态），材质层的写域随之可知。
		bool DrawShapeBatch(const ::draw3::shapes::RenderBatch&, float originX, float originY, const RECT* scissor);
		bool ResolveShapeLayer(const OperatorLayerResources&, ID3D11RenderTargetView* const*, RECT);
		Microsoft::WRL::ComPtr<ID3D11VertexShader> shapeVertexShader_;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> shapePixelShader_;
		Microsoft::WRL::ComPtr<ID3D11Buffer> shapeCB_;
		Microsoft::WRL::ComPtr<ID3D11BlendState> shapeOrderedBlend_;
		OperatorLayerResources shapeMaterialLayer_, shapeCompositeLayer_;
		struct ShapeScratchContent
		{
			RECT bounds = {};
			bool unknown = true;
		};
		ShapeScratchContent shapeMaterialContent_, shapeCompositeContent_;
		// L0/L1 内容记账（不变量：登记矩形之外处处为 Add=0、Retain=1）。untracked：有过未声明范围的写入或纹理内容未知。
		// 矩形按声明原样保存（可超出画布），清除时再外扩并裁剪；登记满后并入面积增量最小的一个。
		struct OperatorContentTracking
		{
			std::array<RECT, kOperatorContentRectCapacity> rects = {};
			uint32_t count = 0;
			bool untracked = true;
		};
		OperatorContentTracking l0Content_, l1Content_;
		OperatorLayerCounters operatorCounters_;
		LaserSurfaceCounters laserCounters_;
		uint64_t stableLayerEpoch_ = 0;
		uint64_t stableLayerOwnedEpoch_ = ~uint64_t{ 0 }; // 新纹理尚未清除，来源未知。
		Microsoft::WRL::ComPtr<ID3D11DeviceContext1> context1_; // 当前设备支持 ClearView 时才持有。
		// 只有 L0、L1 记账；其他操作层返回空指针。
		OperatorContentTracking* ContentTrackingFor(const OperatorLayerResources& layer) noexcept;
		const OperatorContentTracking* ContentTrackingFor(const OperatorLayerResources& layer) const noexcept;
		void NoteOperatorContent(const OperatorLayerResources& layer, const RECT* writeBounds) noexcept;
		void ClearOperatorLayerRects(const OperatorLayerResources& layer, std::span<const RECT> rects) noexcept;
		// stableLayer 为空时只读 liveLayer（PS 类型 25）。
		bool ResolveOperatorLayers(ID3D11RenderTargetView* dstRTV, const OperatorLayerResources* stableLayer,
			const OperatorLayerResources& liveLayer, RECT rect, float shapeType);
		bool ResolveOperatorLayers(ID3D11RenderTargetView* dstRTV, const OperatorLayerResources* stableLayer,
			const OperatorLayerResources& liveLayer, std::span<const RECT> rects, float shapeType);
		struct ShapeRenderCacheEntry
		{
			::draw3::shapes::ObjectId id;
			uint64_t revision;
			float displayScale;
			::draw3::shapes::RenderData data;
		};
		std::vector<ShapeRenderCacheEntry> shapeRenderCache_;
		bool sweepOnlyStrokeGeometryEnabled_ = true;
		friend int RunRendererUploadValidation() noexcept;
		friend bool ValidateEraserCursorPreparation(InkRenderer& fixture) noexcept;
		friend int RunCanvasDebugOverlayValidation() noexcept;
		friend int RunWhiteboardPatternValidation() noexcept;
		friend bool ValidateD2DInterop(D3D_DRIVER_TYPE driver, HWND recoveryWindow);
		HRESULT injectedD2DEndDrawResult_ = S_OK;
		friend int RunLaserResourceLifecycleValidation() noexcept;
#if INKEYS_TESTING
		bool failLaserPreparationAfterColor_ = false;
#endif
		struct EraserCursorSprite
		{
			EraserCursorRecipe recipe = {};
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
			UINT width = 0;
			UINT height = 0;
		};
		std::vector<EraserCursorSprite> eraserCursorSprites_;
		std::shared_ptr<const SystemArrowRaster> systemArrowRaster_;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> systemArrowSrv_;
		ID3D11ShaderResourceView* EnsureSystemArrowSprite(
			const std::shared_ptr<const SystemArrowRaster>& arrow) noexcept;
		struct EraserCursorPreparation
		{
			explicit EraserCursorPreparation(EraserCursorRecipe next, bool measure);
			~EraserCursorPreparation();
			const EraserCursorRecipe recipe;
			std::atomic<bool> cancelled{false};
			std::mutex mutex;
			std::condition_variable changed;
			bool finished = false;
			static constexpr std::chrono::seconds retention{5};
			std::chrono::steady_clock::time_point keepUntil;
			EraserCursorRaster raster;
			double cpuMs = -1.0;
			std::thread worker;
		};
		std::unique_ptr<EraserCursorPreparation> eraserPreparation_;
		uint64_t eraserPreparationHits_ = 0, eraserPreparationMisses_ = 0;
		uint64_t eraserSyncRasterizations_ = 0;
		void PrepareNextEraserCursor(const EraserCursorRecipe& current, float drawShortSide) noexcept;
		bool eraserCursorTimingEnabled_ = false;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> eraserCursorSampler_;
		EraserCursorSprite* EnsureEraserCursorSprite(
			const DrawingCursorAppearance& appearance) noexcept;
		bool useDefaultStructuredUpload_ = false;
		void InvalidateD3DState(ID3D11RenderTargetView* const* targets,
			std::span<const D3D11_VIEWPORT> viewports, std::span<const D3D11_RECT> scissors);
		bool CreateFixedResources(D3D_DRIVER_TYPE driver);
		HRESULT UploadStructuredBuffer(ID3D11Buffer* buffer, const void* data, UINT bytes,
			UINT offset, D3D11_MAP mapType, PerformanceGraphicsRole role,
			PerformanceGraphicsSite mapSite, PerformanceGraphicsSite copySite,
			PerformanceGraphicsSite unmapSite, PerformanceGraphicsSite updateSite);
		PerformanceSession* performance_ = nullptr;
		PerformanceGraphicsPass performancePass_ = PerformanceGraphicsPass::Unknown;
		PerformanceGraphicsArguments TraceArguments(ID3D11Resource* resource = nullptr,
			std::uint64_t bytes = 0, std::uint64_t offset = 0, ID3D11Resource* related = nullptr,
			std::uint32_t argument0 = 0, std::uint32_t argument1 = 0) const noexcept;
		ID3D11Resource* TraceViewResource(ID3D11View* view) const noexcept;
		template<class Resource, class Call>
		HRESULT TraceCreateResource(Microsoft::WRL::ComPtr<Resource>& resource,
			PerformanceGraphicsRole role, PerformanceGraphicsSite site, Call&& call)
		{
			const HRESULT result = PerformanceGraphicsCall(performance_, PerformanceGraphicsOperation::Other,
				role, site, [&] { return TraceArguments(); }, std::forward<Call>(call));
			if (performance_) performance_->RegisterResource(resource.Get(), role, site, result);
			return result;
		}
		// 独立形状管线沿用五参数入口，按墨迹缓冲区的真实上传方式计量。
		HRESULT UploadStructuredBuffer(ID3D11Buffer* buffer, const void* data, UINT bytes,
			UINT offset, D3D11_MAP mapType)
		{
			return UploadStructuredBuffer(buffer, data, bytes, offset, mapType, PerformanceGraphicsRole::InkData,
				"shape_batch_map_ink_data", "shape_batch_memcpy_ink_data",
				"shape_batch_unmap_ink_data", "shape_batch_update_ink_data");
		}
		// 创建 BGRA8 Add 与 R16F Retain 两张尺寸相关纹理。
		bool backBufferFromSwapChain_ = false;
		DrawObjectCounters drawObjectCounters_;
		// 后备缓冲的 D2D 目标位图：持有来源纹理引用以确认身份；ReleaseSizeDependentResources 中释放，
		// 必须早于 ResizeBuffers（DXGI 要求释放对后备缓冲的全部引用）。
		Microsoft::WRL::ComPtr<ID3D11Texture2D> backBufferTargetSource_;
		D2DTargetBitmap backBufferTarget_;
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> debugFrameBrush_;
		std::uint64_t debugFrameBrushGeneration_ = 0;
		SIZE l2Size_ = {};
		POINT l2Origin_ = {};
		Microsoft::WRL::ComPtr<ID3D11Texture2D> l2HorizontalBand_;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> l2VerticalBand_;
		bool forceL2ScratchAllocationFailure_ = false;
		bool CreateLaserCoverageResources(UINT width, UINT height, LaserCoverageResources& layer);
		bool ClearInvalidRects(ID3D11RenderTargetView* target, std::span<const RECT> invalidRects, RECT clip) noexcept;
		bool CreateOverviewPlaceholderPipeline() noexcept;
		void ReleaseOverviewPlaceholderPipeline() noexcept;
		void UnbindLaserCoverageShaderResources();
		void BindLaserCoverageTarget(const LaserCoverageResources& layer);
		void NoteLaserCoverageWrite(LaserCoverageResources& layer, RECT bounds) noexcept;
		void ClearLaserCoverageContent(LaserCoverageResources& layer);
		bool ClearLaserRect(LaserCoverageResources& layer, RECT rect);
		bool UpdateLaserStyleConstants(float opacity, const LaserDissolveFront& front = {});
		bool DrawDebugTexture(ID3D11ShaderResourceView* source, UINT sourceWidth, UINT sourceHeight,
			RECT target, int sourceLeft, int sourceTop, ID3D11BlendState* blendState) noexcept;
		bool DrawLaserRectPass(ID3D11RenderTargetView* dstRTV, RECT rect,
			float opacity, float shapeType, ID3D11ShaderResourceView* source,
			UINT sourceSlot, ID3D11BlendState* blendState,
			ID3D11ShaderResourceView* secondarySource = nullptr,
			UINT secondarySourceSlot = 0, const LaserDissolveFront& front = {});
		// 从资源中加载并创建墨迹着色器。
		bool LoadShaders(D3D_DRIVER_TYPE driver);
		float shapeRoundedCornerRadiusPixels_ = kShapeRoundedCornerRadiusAt96Dpi;
		LaserStyleConstants laserStyleConstants_ = {};
		uint64_t laserStyleGeneration_ = 1;
		uint64_t uploadedLaserStyleGeneration_ = 0;
		float uploadedLaserStyleOpacity_ = -1.0f;
		LaserDissolveFront uploadedLaserDissolveFront_ = {};
		bool laserStyleCacheValid_ = false;
		LaserParticleSystem laserParticleSystem_;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> canvasClearSnapshot_;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> canvasClearSnapshotSRV_;
		Microsoft::WRL::ComPtr<IDXGIAdapter3> videoMemoryAdapter_;
		// 单 contact Laser 的实时尾部 coverage 按需创建，避免非 Laser 会话分配额外画布。
		LaserCoverageResources laserLiveCoverage;
		// 多层烘焙和撤回按需分配。非空矩形记录当前事务备份了哪些像素。
		Microsoft::WRL::ComPtr<ID3D11Texture2D> laserBakeScratchColor_;
		RECT laserBakeBackupRect_ = {};
		LaserCoverageResources laserUndoSavedCoverage_;
		bool laserIncrementalCoverageEnabled_ = false;
		bool laserIncrementalCoverageUnavailable_ = false;
		Microsoft::WRL::ComPtr<ID3D11Buffer> overviewPlaceholderCB_;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> overviewPlaceholderSampler_;
		// 概览占位两遍混合：dest × factor；src × factor + dest。
		Microsoft::WRL::ComPtr<ID3D11BlendState> overviewScaleDestBlendState_;
		ID3D11BlendState* operatorBlendOverride_ = nullptr; // 不持有引用，由调用方保证存活
		Microsoft::WRL::ComPtr<ID3D11BlendState> overviewAddSourceBlendState_;
		// 画布调试覆盖层资源：复用 shape 20 的矩形采样 pass，不增加着色器。
		Microsoft::WRL::ComPtr<ID3D11Texture2D> debugPlateTexture_;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> debugPlateSRV_;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> debugLabelTexture_;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> debugLabelSRV_;
		Microsoft::WRL::ComPtr<ID3D11Buffer> debugOverlayCB_;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> debugOverlaySampler_;
		Microsoft::WRL::ComPtr<ID3D11BlendState> debugUnderBlendState_;
		UINT debugPlateWidth_ = 0;
		UINT debugPlateHeight_ = 0;
		UINT debugLabelWidth_ = 0;
		UINT debugLabelHeight_ = 0;
		UINT debugLabelSlots_ = 0;
		RECT debugPlateRect_ = {};
		bool debugPlateVisible_ = false;
		// 白板纹理沿用两槽图元上传，独立形状 PS 以固定像素宽度计算覆盖率。
		bool EnsureWhiteboardPatternPipeline() noexcept;
		Microsoft::WRL::ComPtr<ID3D11BlendState> whiteboardPatternUnderBlendState_;
		std::vector<ShapePrimitive> whiteboardPatternPrimitives_;
		// 最近一次 pass 的图元数，仅供性能记录和验证读取。
		std::size_t whiteboardPatternLastPrimitiveCount_ = 0;
	};
}

// 多个 Renderer 实现单元共享的 CPU/HLSL 布局，不导出到模块使用方。
namespace Inkeys::Drawing::Draw3::renderer_detail
{
	struct GlobalShaderConstants
	{
		float width;
		float height;
		float shapeType;
		uint32_t bufferOffset;
		DirectX::XMFLOAT4 color;
		uint32_t operatorKind;
		float padding[3];
	};

	static_assert(sizeof(GlobalShaderConstants) == 48);
	static_assert(sizeof(GlobalShaderConstants) % 16 == 0);

	struct TextureRectShaderConstants
	{
		DirectX::XMFLOAT4 targetRect;
		DirectX::XMFLOAT4 sourceUvRect;
		DirectX::XMFLOAT4 padding; // 兼容仍读取 b3 第三组常量的旧着色器字节码。
	};

	static_assert(sizeof(TextureRectShaderConstants) == 48);
	static_assert(sizeof(TextureRectShaderConstants) % 16 == 0);
}
