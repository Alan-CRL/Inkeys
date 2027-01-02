#pragma once

#include "Inkeys/Drawing/Draw3/Draw3.SpeedEraser.h"
#include "Inkeys/Drawing/Draw3/Draw3.PalmEraser.h"

#include "IdtMain.h"

#include <cstdint>
#include <optional>
#include <memory>
#include "Inkeys/Business/PenWidthPolicy.hpp"
#include "../inkStrokeModelerTest/draw3/shape_core.h"

enum class StateModeSelectEnum
{
	IdtSelection,
	IdtPen,
	IdtEraser,
	IdtShape,

	IdtTouchTest,
	IdtClickThrough
};

constexpr bool IsComputerInteractionMode(StateModeSelectEnum mode) noexcept
{
	return mode == StateModeSelectEnum::IdtSelection ||
		mode == StateModeSelectEnum::IdtClickThrough;
}
enum class PenModeSelectEnum
{
	// Brush1 是历史名称，当前默认工具语义为软笔；保留别名避免旧调用失效。
	IdtPenSoftPen = 0,
	IdtPenBrush1 = IdtPenSoftPen,
	IdtPenHardPen,
	IdtPenBrush2 = IdtPenHardPen,
	IdtPenHighlighter1
};
enum class ShapeModeSelectEnum
{
	IdtShapeStraightLine1,
	IdtShapeDashedLine1,
	IdtShapeTriangle1,
	IdtShapeRectangle1,
	IdtShapeCircle1,
	IdtShapeArrow1,
	IdtShapeRoundedRectangle1,
	IdtShapeEllipse1,
	IdtShapeParallelogram1,
	IdtShapeRhombus1,
	IdtShapeTrapezoid1,
	IdtShapeRegularPolygon1,
	IdtShapePolyline1,
	IdtShapePolygon1,
	IdtShapeArc1,
	IdtShapeSector1,
	IdtShapeCuboid1,
	IdtShapeCube1,
	IdtShapeCylinder1,
	IdtShapeCone1,
	IdtShapePrism1,
	IdtShapePyramid1
};

// 开放图形与闭合图形分别复用现有直线、矩形的颜色和宽度槽。

class StateModeClass
{
public:
	StateModeClass()
	{
		{
			Pen.ModeSelect = PenModeSelectEnum::IdtPenSoftPen;
			Pen.Brush1.width = Pen.Brush1.widthPreset = static_cast<float>(Inkeys::Business::PenWidth::Resolve(
				{}, Inkeys::Business::PenWidth::Family::Brush, penWidthContext).resolvedWidthDip);
			Pen.Brush1.color = RGBA(255, 16, 0, 255);
			Pen.Highlighter1.width = Pen.Highlighter1.widthPreset = static_cast<float>(Inkeys::Business::PenWidth::Resolve(
				{}, Inkeys::Business::PenWidth::Family::Highlighter, penWidthContext).resolvedWidthDip);
			Pen.Highlighter1.color = RGBA(255, 30, 207, 255); // TODO 后续添加透明度选项
			for (int index = 0; index < 3; ++index)
				Pen.Laser.widthPreset[index] = static_cast<float>(Inkeys::Business::PenWidth::PresetDip(
					static_cast<Inkeys::Business::PenWidth::Preset>(index),
					Inkeys::Business::PenWidth::Family::Laser, penWidthContext));
			Pen.Laser.width = Pen.Laser.widthPreset[1];
			Pen.Laser.color = RGBA(255, 16, 0, 255);
		}
		{
			Shape.ModeSelect = ShapeModeSelectEnum::IdtShapeStraightLine1;
			Shape.StraightLine1.width = Pen.Brush1.width;
			Shape.StraightLine1.color = RGBA(255, 16, 0, 255);
			Shape.Rectangle1.width = Pen.Brush1.width;
			Shape.Rectangle1.color = RGBA(255, 16, 0, 255);
		}
	}

public:
	StateModeSelectEnum StateModeSelect = StateModeSelectEnum::IdtSelection;
	StateModeSelectEnum StateModeSelectTarget = StateModeSelectEnum::IdtSelection;
	StateModeSelectEnum StateModeSelectEcho = StateModeSelectEnum::IdtSelection;
	// 记录最后选择的笔型是否为 Laser；离开 Pen 时保留，返回 Pen 时恢复。
	bool laserActive = false;
	// 穿透退出或切到定格时只恢复顶层工具，具体笔型与属性仍使用原有记忆。
	StateModeSelectEnum lastAnnotationMode = StateModeSelectEnum::IdtPen;
	Inkeys::Business::PenWidth::Context penWidthContext;

	struct
	{
		PenModeSelectEnum ModeSelect;

		struct
		{
			float width;
			Inkeys::Business::PenWidth::Selection widthSelection;
			COLORREF color;

			float widthPreset;
		}Brush1;
		struct
		{
			float width;
			Inkeys::Business::PenWidth::Selection widthSelection;
			COLORREF color;

			float widthPreset;
		}Highlighter1;
		struct
		{
			float width;
			Inkeys::Business::PenWidth::Selection widthSelection;
			// 激光颜色独立于普通笔和荧光笔，默认使用红色预设。
			COLORREF color;
			// 激光粗细独立于硬笔和荧光笔，固定为细/中/粗三档。
			float widthPreset[3];
		}Laser;
	}Pen;
	struct
	{
		ShapeModeSelectEnum ModeSelect;
		// 创建方式、视觉样式与类别独立；仅会话记忆，不新增启动配置。
		draw3::shapes::CreationMode circleMode = draw3::shapes::CreationMode::CenterRadius;
		bool prismRight = false, pyramidRight = false;
		draw3::shapes::PlanarConstraint triangleConstraint = draw3::shapes::PlanarConstraint::Free;
		draw3::shapes::PlanarConstraint trapezoidConstraint = draw3::shapes::PlanarConstraint::Free;
		std::uint32_t polygonSides = 6;
		std::uint32_t prismSides = 6;
		std::uint32_t pyramidSides = 6;
		draw3::shapes::FillMode fillMode = draw3::shapes::FillMode::Outline;
		draw3::shapes::LinePattern openPattern = draw3::shapes::LinePattern::Solid;
		draw3::shapes::LinePattern closedPattern = draw3::shapes::LinePattern::Solid;
		draw3::shapes::Auxiliary auxiliary = draw3::shapes::Auxiliary::None;
		draw3::shapes::Auxiliary auxiliaryChoices = draw3::shapes::Auxiliary::None; // 每位首次选择前使用该模板默认值。
		// 长按固定只属于当前选择，切换到其他图形即清除；仅会话内有效，不写入配置。
		std::optional<draw3::shapes::PresetKind> pinnedPreset;

		struct
		{
			float width;
			Inkeys::Business::PenWidth::Selection widthSelection;
			COLORREF color;
		}StraightLine1;
		struct
		{
			float width;
			Inkeys::Business::PenWidth::Selection widthSelection;
			COLORREF color;
		}Rectangle1;
	}Shape;
};
extern StateModeClass stateMode;
StateModeClass GetStateModeSnapshot();
// 稳定主栏外观读取已提交工作区的既有工具记忆，准备目标仍用普通 getter。
StateModeClass GetCommittedStateModeSnapshot();
enum class WorkspaceScene : std::uint8_t { Desktop, Presentation, Whiteboard };
struct WorkspaceSceneSnapshot
{
	WorkspaceScene desired;
	WorkspaceScene committed;
	std::uint64_t revision;
	bool pending;
	bool minimized;
	bool committedMinimized;
};
WorkspaceSceneSnapshot GetWorkspaceSceneSnapshot() noexcept;
struct CommittedWorkspaceStateSnapshot
{
	WorkspaceSceneSnapshot workspace;
	StateModeClass state;
};
CommittedWorkspaceStateSnapshot GetCommittedWorkspaceStateSnapshot();
// 主栏实例按所属工作区读取工具（白板栏 / 桌面栏），三处主栏互不借用对方工作区的实时工具。
// 带场景的版本供渲染帧使用：场景与工具在同一次调用里取得。
CommittedWorkspaceStateSnapshot GetBarWorkspaceStateSnapshot(bool whiteboard);
StateModeClass GetBarWorkspaceStateModeSnapshot(bool whiteboard);
std::uint64_t WorkspaceTransitionFailureRevision() noexcept;
bool RetryWorkspaceTransitionIfRevision(std::uint64_t revision) noexcept;
bool CancelFailedWhiteboardTransitionIfRevision(std::uint64_t revision) noexcept;
bool RequestWhiteboardWindowView(bool minimized) noexcept;
void RequestWhiteboardFromShortcut() noexcept;
void NotifyWhiteboardWindowViewRequested(bool minimized) noexcept;
void NotifyWhiteboardWindowCloseRequested() noexcept;
bool PptScenePreparationAllowed() noexcept;
namespace Inkeys::Business { struct PptSessionToken; }
void PublishPptWorkspaceControlState(const Inkeys::Business::PptSessionToken& session, bool basicControl) noexcept;

// 非 Desktop 不提供全局偏好保存快照。
bool TryGetDesktopStateModeSnapshot(StateModeClass& snapshot);
struct StateModeVersionedSnapshot
{
	StateModeClass state;
	std::uint64_t revision = 0;
};
StateModeVersionedSnapshot GetStateModeVersionedSnapshot();

bool IsLaserPenSelected() noexcept;
bool IsLaserToolActive() noexcept;
bool IsLaserToolActive(const StateModeClass& snapshot) noexcept;
bool SetPenWidth(double targetWidth, bool setMemory = true);
bool SetPenWidthIfRevision(double targetWidth,
	std::uint64_t expectedRevision, bool setMemory = true);
Inkeys::Business::PenWidth::Selection GetPenWidthSelection(const StateModeClass& snapshot) noexcept;
Inkeys::Business::PenWidth::Family GetPenWidthFamily(const StateModeClass& snapshot) noexcept;
Inkeys::Business::PenWidth::Metrics GetPenWidthMetrics(const StateModeClass& snapshot) noexcept;
Inkeys::Business::PenWidth::Context GetPenWidthContext();
Inkeys::Business::PenWidth::Context ReadPenWidthContext();
bool ApplyPenWidthContext(Inkeys::Business::PenWidth::Context context);
bool SetPenWidthPresetIfRevision(int index, std::uint64_t expectedRevision, bool setMemory = true);
void RestorePenWidthSelections(Inkeys::Business::PenWidth::Selection brush,
    Inkeys::Business::PenWidth::Selection highlighter, Inkeys::Business::PenWidth::Selection laser,
    const COLORREF* brushColor = nullptr, const COLORREF* highlighterColor = nullptr);
int RunPenWidthStateProductionTest() noexcept;
bool SetPenColor(COLORREF targetColor, bool setMemory = true);
bool SetPenColorIfRevision(COLORREF targetColor, std::uint64_t revision, bool setMemory = true);
float GetPenWidth();
float GetPenWidth(const StateModeClass& snapshot) noexcept;
COLORREF GetPenColor();
COLORREF GetPenColor(const StateModeClass& snapshot) noexcept;
float GetEffectivePenOpacity();
float GetEffectivePenOpacity(const StateModeClass& snapshot) noexcept;

bool ChangeStateModeToSelection();
bool ChangeStateModeToSelectionFromButton();
bool ChangeStateModeToClickThrough();
bool ToggleClickThroughFromButton();
int GetSelectAndClickThroughMode() noexcept;
bool SetSelectAndClickThroughMode(int mode);
bool ToggleFreezeFromButton();
// 画布调试：开关由设置页写入配置，可视化位只在最近一次工具修订上有效，任何后续工具/模式变化自动退出。
bool IsCanvasDebugEnabled() noexcept;
bool IsCanvasDebugVisualActive() noexcept;
// 设置页热切换：关闭时同时退出可视化模式；调用方负责 QueueConfigWrite。
void SetCanvasDebugEnabled(bool enabled);
// 主栏“可视化调试”按钮：未激活时进入（必要时离开选择/穿透），激活时退出，保持当前工具。
bool ToggleCanvasDebugVisualFromButton();
// 把开关与可视化位发布给 Draw3（启动同步及状态变化后调用；值不变时无开销）。
void PublishCanvasDebugOptions() noexcept;
std::uint64_t StateModeTransitionRevision() noexcept;
// PPT 真退出额外固定工作区身份；0 保持其它 revision-only 调用的原语义。
bool ChangeStateModeToSelectionIfRevision(std::uint64_t expectedRevision,
    std::uint64_t expectedPptWorkspaceEpoch = 0);
// 快捷键事务使用普通选择内核，不登记 PPT 真退出标识；恢复时沿用工具属性。
bool ChangeStateModeForShortcutIfRevision(bool restoreAnnotation,
	std::uint64_t expectedRevision, std::uint64_t freezeRevision);
bool ToggleFreezeForShortcutIfRevision(std::uint64_t expectedRevision);
// 插件策略开关“进入批注”（annotation.enter）：被禁用期间，从当前工具切到 target 是否会被拒绝。
// 规则：顶层工具只能保持不变或退到选择、穿透，不能变成另一个批注工具；不作用于白板。
// 没有插件禁用时只有一次原子读。真正的拦截在各写入点的状态锁内，这里供提前跳过（快捷键、PPT 接管）。
bool IsAnnotationEntryDenied(StateModeSelectEnum target);
bool ChangeStateModeToPen();
// 仅在“选择 / 穿透”时切到画笔（判断与切换在同一把锁内，不覆盖用户刚选的工具）；返回是否切换。
bool ChangeStateModeToPenIfIdle();
enum class PenToolSelectionEnum : std::uint8_t { SoftPen, HardPen, Highlighter, Laser };
bool PenToolSelectionWouldChange(PenToolSelectionEnum tool);
bool ChangeStateModeToPenTool(PenToolSelectionEnum tool);
enum class PptAnnotationTool : int { Pen = 1, Laser = 2, Highlighter = 3 };
bool ChangeStateModeToPptAnnotation(PptAnnotationTool tool, std::uint64_t expectedRevision);
bool ChangeStateModeToShape();
bool RestoreToolAfterShapeEditing(std::uint8_t workspace, std::uint64_t entryEpoch);
bool SetShapeModeSelect(ShapeModeSelectEnum shape);
bool SetShapeModeSelectIfRevision(ShapeModeSelectEnum shape,
	std::uint64_t expectedRevision);
draw3::shapes::ToolSpec GetShapeToolSpec(const StateModeClass& snapshot) noexcept;
draw3::shapes::ShapeStyle GetShapeStyle(const StateModeClass& snapshot) noexcept;
draw3::shapes::Auxiliary GetShapeAuxiliary(const StateModeClass& snapshot) noexcept;
bool SetShapeAuxiliaryIfRevision(draw3::shapes::Auxiliary bit, bool enabled, std::uint64_t expectedRevision);
draw3::shapes::FillMode GetShapeFillMode(const StateModeClass& snapshot) noexcept;
bool IsOpenShapeTool(const StateModeClass& snapshot) noexcept;
bool SetShapeToolPresetIfRevision(draw3::shapes::PresetKind preset, std::uint64_t expectedRevision);
// 直线/箭头恒为固定工具；其它图形由几何面板长按固定当前选择。
inline bool IsAlwaysPinnedShapePreset(draw3::shapes::PresetKind preset) noexcept
{
	return preset == draw3::shapes::PresetKind::Line || preset == draw3::shapes::PresetKind::Arrow;
}
bool IsShapeToolPinned(const StateModeClass& snapshot) noexcept;
// 长按：选中该图形并固定；对已手动固定的同一图形再次长按取消固定，直线/箭头保持固定。
bool ToggleShapeToolPinIfRevision(draw3::shapes::PresetKind preset, std::uint64_t expectedRevision);
bool SetShapeFillModeIfRevision(draw3::shapes::FillMode mode, std::uint64_t expectedRevision);
bool SetShapeLinePatternIfRevision(draw3::shapes::LinePattern pattern, std::uint64_t expectedRevision);
bool SetShapeCircleModeIfRevision(draw3::shapes::CreationMode mode, std::uint64_t expectedRevision);
bool SetShapeRightSolidIfRevision(bool right, std::uint64_t expectedRevision);
bool SetShapePlanarConstraintIfRevision(draw3::shapes::PlanarConstraint constraint, std::uint64_t expectedRevision);
bool SetShapePolygonSidesIfRevision(std::uint32_t sides, std::uint64_t expectedRevision);
int RunShapeToolStateProductionTest() noexcept;
bool ChangeStateModeToEraser();
bool ChangeStateModeToTouchTest();
// 将当前工具与显式选择模式发布到 Draw3 bridge。
void SyncDraw3State();
void InitializeEraserInputPreferences();
Inkeys::Drawing::Draw3::SpeedEraser::InputSettings EraserPreferencesSnapshot();
void SetGlobalEraserPreference(int baseDiameterDip = -1, int sensitivity = -1, int automatic = -1);
void SetEraserCursorPreference(int shape = -1, int pattern = -1, int theme = -1);
Inkeys::Drawing::Draw3::PalmEraser::Settings PalmEraserPreferencesSnapshot();
bool SetPalmEraserPreference(const Inkeys::Drawing::Draw3::PalmEraser::Settings& options, bool save = true);
bool AutomaticPenResponseAvailable() noexcept;
int EraserWidthPreference(int entry);
int EraserPenResponsePreference(int entry);
void SetEraserInputPreference(int entry,int kind,int penResponse = -1);
// 按当前模式和 Draw3 当前页内容统一同步 Drawpad 显隐、穿透和 Bar。
void ReconcileDraw3Presentation();
// PPT 事实同锁同步非白板工具和工作区；白板进退由 StateMonitoring 交接。
void SyncPrimaryWorkspaceStateMode(std::uint64_t expectedWorkspaceEpoch = 0);
namespace Inkeys::Drawing::Draw3::Bridge { struct PresentationTarget; }
// nullptr 撤销旧目标；场景 epoch 门控与发布共锁，Exiting 允许恢复完整目标。
std::optional<std::uint64_t> PublishPrimaryPresentationTarget(
	const Inkeys::Drawing::Draw3::Bridge::PresentationTarget* target, std::uint64_t expectedWorkspaceEpoch = 0);
// 同锁保存 PPT 工具、返回 Desktop，仅在退出版本仍有效时进入选择。
bool CompletePresentationExitStateMode(std::uint64_t expectedRevision, std::uint64_t expectedPptWorkspaceEpoch = 0);

// 白板按钮和翻页控件只提交请求，具体工作区事务由 StateMonitoring 串行执行。
inline constexpr bool IsWhiteboardFeatureEnabled() noexcept { return true; }
void RequestWhiteboardActive(bool active) noexcept;
bool WhiteboardRequested() noexcept;
bool WhiteboardActive() noexcept;
bool WhiteboardTransactionActive() noexcept;
// 仅进入/退出过渡（阶段非稳定或请求与稳定阶段不一致）；稳定打开的白板不算。
bool WhiteboardSwitching() noexcept;
// 0 表示白板事务期间不可准入；非零身份仅随白板意图切换，普通翻页不退休它。
std::uint64_t PptInputWorkspaceEpoch() noexcept;
std::uint64_t PptNavigationWorkspaceEpoch() noexcept;
// 仅场景事实允许在 Exiting 提前恢复；业务输入仍等待完整离场。
std::uint64_t PptSceneWorkspaceEpoch() noexcept;
void RequestWhiteboardPreviousPage() noexcept;
void RequestWhiteboardNextPage() noexcept;
// 已经请求的白板翻页还没有完成。
bool WhiteboardPageTurnPending() noexcept;
void RequestWhiteboardTheme(unsigned int rgb, int pattern, std::uint64_t generation, int currentPage) noexcept;

// 离屏 fixture 只布置真实协调结果/工具记忆；Host 或窗口 owner 已运行时拒绝使用。
namespace Inkeys::Testing
{
	class WorkspaceSceneScope
	{
	public:
		explicit WorkspaceSceneScope(WorkspaceScene scene = WorkspaceScene::Desktop);
		~WorkspaceSceneScope();
		WorkspaceSceneScope(const WorkspaceSceneScope&) = delete;
		WorkspaceSceneScope& operator=(const WorkspaceSceneScope&) = delete;
		explicit operator bool() const noexcept;
		bool Set(WorkspaceScene scene);
	private:
		struct Impl;
		std::unique_ptr<Impl> impl_;
	};
}

// 显式早期 CLI 不启动窗口；保存隔离检查仅使用独立临时目录，不读写用户配置。
int RunStateModeProductionTest() noexcept;

void StateMonitoring();

struct StateModeStruct_Discard
{
	float brushWidth;
	COLORREF brushColor;

	float brushMode;
	/* 过时设定，后续抛弃
	* 1 画笔
	* 2 荧光笔
	* 3 直线
	* 4 矩形
	*/
};
bool GetStateMode_Discard(StateModeStruct_Discard* stateModeInfo);
