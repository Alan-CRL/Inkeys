module;

#include <windows.h>
#include <d2d1_1.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

export module Inkeys.UI.UI3:Lighting;

namespace Inkeys::UI::UI3
{
export inline constexpr double BorderCursorLightRadius = 240.0;
export inline constexpr double BorderLightIntensity = 1.0;

// Surface 只消费 Main Bar 已经计算完成的两路光源，不复制第三光源状态机。
export struct UiFrameLightingSnapshot
{
	D2D1_POINT_2F primaryLight = D2D1::Point2F();
	FLOAT primaryRadius = 0.0F;
	D2D1_POINT_2F cursorLight = D2D1::Point2F();
	D2D1_POINT_2F cursorScreenLight = D2D1::Point2F();
	FLOAT cursorRadius = 0.0F;
	FLOAT cursorIntensity = 0.0F;
	COLORREF drawingPenColor = RGB(0, 0, 0);
	double drawingPenColorBlend = 0.0;
	double drawingLightOpacity = 1.0;
	bool primaryLightVisible = false;
	bool cursorLightVisible = false;
	bool edgeLightingEnabled = false;
};

// 产品层解析后的每帧输入；锚点和颜色源 id 只用于识别切换。
export struct UiFrameLightingInput
{
	D2D1_POINT_2F primaryAnchor{};
	bool primaryAnchorAvailable = false;
	int primaryAnchorId = 0;
	D2D1_POINT_2F cursorScreenPoint{};
	unsigned long long cursorSerial = 0;
	bool cursorAvailable = false;
	COLORREF initialAccentColor = RGB(0, 0, 0);
	COLORREF accentColor = RGB(0, 0, 0);
	bool usesAccentColor = false;
	int modeId = -1;
	int colorSourceId = -1;
	bool colorSourceCarriesHistory = false;
	bool takeOverAccentColor = false;
	int historyResetSourceId = -1;
	bool edgeLightingEnabled = false;
	bool dynamicEdgeLightingEnabled = false;
};

// 主栏推进唯一状态机，其他表面只消费帧快照。
export class LightingStateMachine
{
public:
	bool PrepareFrameLighting(double animationDtSeconds, POINT layoutScreenOrigin,
		const UiFrameLightingInput& input);
	[[nodiscard]] RECT GetFramePrimaryLightDamageBounds() const noexcept;
	[[nodiscard]] RECT GetFrameCursorLightDamageBounds() const noexcept;
	[[nodiscard]] bool DidFramePrimaryLightChange() const noexcept
	{
		return framePrimaryLightChanged;
	}
	[[nodiscard]] bool DidFrameCursorLightChange() const noexcept
	{
		return frameCursorLightChanged;
	}
	[[nodiscard]] UiFrameLightingSnapshot
		SnapshotFrameLighting() const noexcept;
	void SetFrameZoom(double zoom) noexcept
	{ frameZoom = std::isfinite(zoom) && zoom > 0.0 ? zoom : 1.0; }
private:
	D2D1_POINT_2F framePrimaryLight = D2D1::Point2F();
	D2D1_POINT_2F framePrimaryLightStart = D2D1::Point2F();
	D2D1_POINT_2F framePrimaryLightTarget = D2D1::Point2F();
	D2D1_POINT_2F frameCursorLight = D2D1::Point2F();
	D2D1_POINT_2F frameCursorScreenLight = D2D1::Point2F();
	FLOAT frameCursorLightIntensity = 0.0F;
	FLOAT frameCursorLightIntensityStart = 0.0F;
	FLOAT frameCursorLightIntensityTarget = 0.0F;
	FLOAT frameLightRadius = 0.0F;
	FLOAT frameCursorLightRadius = 0.0F;
	int framePrimaryLightAnchor = 0;
	bool framePrimaryLightAnchorInitialized = false;
	bool framePrimaryLightAnimating = false;
	bool frameCursorLightVisible = false;
	bool frameCursorLightAnimating = false;
	bool framePrimaryLightChanged = false;
	bool frameCursorLightChanged = false;
	bool framePrimaryLightWasAnimating = false;
	bool frameCursorLightWasAnimating = false;
	bool frameAnimationStateInitialized = false;
	bool frameLastAnimationEnabled = false;
	bool frameCursorInputAvailable = false;
	bool frameLightingWasAnimating = false;
	bool frameEdgeLightingEnabled = false;
	double frameZoom = 1.0;
	double framePrimaryLightMoveElapsed = 0.0;
	double frameCursorLightFadeElapsed = 0.0;
	double frameDrawingPenColorElapsed = 0.0;
	double frameDrawingModeTransitionElapsed = 0.0;
	double frameDrawingPenColorBlend = 0.0;
	double frameDrawingPenColorBlendStart = 0.0;
	double frameDrawingPenColorBlendTarget = 0.0;
	double frameDrawingLightOpacity = 1.0;
	double frameDrawingLightOpacityStart = 1.0;
	unsigned long long handledBorderCursorLightSerial = 0;
	COLORREF frameDrawingPenColor = RGB(0, 0, 0);
	COLORREF frameDrawingPenColorStart = RGB(0, 0, 0);
	COLORREF frameDrawingPenColorTarget = RGB(0, 0, 0);
	bool frameDrawingUsesPenColor = false;
	bool frameDrawingPenColorInitialized = false;
	bool frameDrawingPenColorAnimating = false;
	bool frameDrawingModeInitialized = false;
	bool frameDrawingModeTransitionAnimating = false;
	bool frameDrawingPenColorSourceInitialized = false;
	bool frameDrawingPenColorCarriesHighlighterHistory = false;
	int frameDrawingMode = -1;
	int frameDrawingPenColorSource = -1;
};

export struct SurfaceSharedLighting
{
	double primaryScreenX = 0, primaryScreenY = 0, primaryRadiusPixels = 0;
	double cursorScreenX = 0, cursorScreenY = 0, cursorRadiusPixels = 0;
	double cursorIntensity = 0;
	COLORREF drawingPenColor = RGB(0, 0, 0);
	double drawingPenColorBlend = 0, drawingLightOpacity = 1;
	bool primaryVisible = false, cursorVisible = false, edgeLightingEnabled = false;
};

// 回调在锁内按值快照；锁外通知不再访问订阅者 owner。
export struct LightingBorderBounds
{
	RECT outer{}, inner{};
	// 整块受光：范围内也有受光图元（如选中按钮的点光描边），按 outer ∩ 光照影响圆计入，不只取边框带。
	bool whole = false;
};
export struct LightingSubscriptionTarget
{
	std::vector<LightingBorderBounds> borders;
	double damageOutsetPixels = 0;
	bool enabled = false, allChanges = false;
	std::function<void()> notify;
};
export using LightingSubscriberToken = std::uint64_t;
// 共享光照按域独立：桌面（桌面主栏发布，PPT 翻页与桌面形状编辑器订阅）、白板（白板主栏发布，
// 白板翻页与白板形状编辑器订阅）。组件页预览用自有状态机，不经共享光照。
export enum class LightingDomain : unsigned char { Desktop, Whiteboard };
export struct SharedLightingSnapshot
{
	SurfaceSharedLighting lighting;
	std::uint64_t revision = 1;
};
export LightingSubscriberToken AddSharedLightingSubscriber(
	std::function<LightingSubscriptionTarget()> queryTarget, LightingDomain domain = LightingDomain::Desktop);
export void RemoveSharedLightingSubscriber(LightingSubscriberToken token) noexcept;
export void PublishSharedLighting(const SurfaceSharedLighting& value, LightingDomain domain = LightingDomain::Desktop) noexcept;
export SharedLightingSnapshot ReadSharedLighting(LightingDomain domain = LightingDomain::Desktop) noexcept;

// 点光的落笔抑制（与桌面主栏同一规则，不含 Win32 计时与宽限）：落笔即熄灭；之后只有指针进入表面才恢复跟随，
// 落笔时指针已在表面上则须先真实离开再进入。表面 = 会被点光照亮的控件（主栏、翻页等）。
export class PointLightContactGate
{
public:
	void ContactStarted(bool overSurface) noexcept
	{
		dormant_ = true;
		blockedUntilLeave_ = overSurface;
	}
	// 每次指针采样调用，返回点光是否跟随这一采样。
	[[nodiscard]] bool Sample(bool overSurface) noexcept
	{
		if (blockedUntilLeave_)
		{
			if (overSurface) return false;
			blockedUntilLeave_ = false;
		}
		if (dormant_)
		{
			if (!overSurface) return false;
			dormant_ = false;
		}
		return true;
	}
private:
	bool dormant_ = false, blockedUntilLeave_ = false;
};
export UiFrameLightingSnapshot ResolveSurfaceFrameLightingSnapshot(
	const SurfaceSharedLighting& lighting, const RECT& bounds, LONG outset) noexcept;

// 光照损伤：点光影响范围与“光照是否变化”比较各只此一份，状态机、绘制器、共享订阅与各表面共用。
// 影响范围 = 圆心 ± (半径 + 外扩)，取整到像素；非有限值返回空。
export RECT ResolvePointLightInfluence(double x, double y, double radius, double padding) noexcept;
// 共享光照（屏幕坐标）的主光或点光影响范围；不可见、关闭或半径为零时为空。
export RECT ResolveSharedLightInfluence(const SurfaceSharedLighting& lighting, bool cursor, double padding) noexcept;
export bool SameSharedLighting(const SurfaceSharedLighting& a, const SurfaceSharedLighting& b) noexcept;
// 笔色光变化同时计入两路：它只改变已被照亮的边框。
export bool SharedPrimaryLightChanged(const SurfaceSharedLighting& before, const SurfaceSharedLighting& after) noexcept;
export bool SharedCursorLightChanged(const SurfaceSharedLighting& before, const SurfaceSharedLighting& after) noexcept;
// 两次共享光照之间受影响的边框带之并（与 borders 同一坐标）；未变化的光源不计入。
export RECT ResolveSharedLightBorderDamage(const SurfaceSharedLighting& before, const SurfaceSharedLighting& after,
	const std::vector<LightingBorderBounds>& borders, double padding) noexcept;

// 每条通知单独唤醒并按序号读取，宿主可保持它与自身输入的原队列顺序。
export enum class LightingPointerEventKind { Entered, Left, Moved };
export struct LightingPointerNotification
{
	LightingPointerEventKind kind = LightingPointerEventKind::Moved;
	std::uintptr_t source = 0;
	POINT screenPoint{};
	bool screenPointAvailable = false;
	std::uint64_t sourceSerial = 0, serial = 0;
};
export void SetLightingPublisherWake(std::function<void(std::uint64_t)> wake);
export void NotifyLightingPointer(LightingPointerNotification notification) noexcept;
export bool ReadLightingPointerNotification(std::uint64_t serial,
	LightingPointerNotification& notification) noexcept;
}
