#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "Draw3.Bridge.h"
#include "Draw3.WhiteboardModel.h"

namespace Inkeys::Drawing::Draw3
{
	// 当前画布的背景由谁绘制。橡皮只擦画布墨迹，从不擦背景。
	enum class CanvasBackground : std::uint8_t
	{
		None,           // 桌面/PPT：透明画布，下面是外部内容。
		Draw3Pattern,   // 白板点阵/网格由 Draw3 合成路径画在墨迹下（后备归属）。
		ExternalFreeze, // 白板点阵/网格由 Freeze 窗口按 Draw3 发布的视口绘制（默认归属）。
	};

	// 渲染路径对“当前画布”需要知道的工作区相关性质。绘制主干只读这些性质，不再直接判断工作区；
	// 工作区只决定性质的取值（C3b）。第三步按环境组织呈现时，同一组性质可由环境给出。
	struct CanvasFrameTraits
	{
		CanvasBackground background = CanvasBackground::None;
		// 移动模式（选择态）是否平移画布。否则选择态是穿透到下方应用的“电脑操作”。
		bool movePansCanvas = false;
		// 选择态是否仍从主画布输出。否则在有辅助输出时改由辅助 ULW 输出（主窗可被穿透）。
		bool selectionKeepsPrimaryOutput = false;
	};

	[[nodiscard]] constexpr CanvasFrameTraits ResolveCanvasFrameTraits(Bridge::Workspace workspace,
		WhiteboardPatternOwner owner = kWhiteboardPatternOwner) noexcept
	{
		const bool whiteboard = workspace == Bridge::Workspace::Whiteboard;
		CanvasFrameTraits traits;
		if (WhiteboardPatternDrawnByDraw3(whiteboard, owner)) traits.background = CanvasBackground::Draw3Pattern;
		else if (whiteboard && WhiteboardPatternDrawnByFreeze(owner)) traits.background = CanvasBackground::ExternalFreeze;
		traits.movePansCanvas = Bridge::MoveModePansCanvas(true, workspace);
		traits.selectionKeepsPrimaryOutput = !Bridge::SelectionUsesAuxiliaryOutput(true, workspace, true);
		return traits;
	}

	// 当前画布的内容身份（C3c）：工作区 GUID + 页 GUID + DeviceKey，不含 HWND 或显示器。
	// 对外表示“控制器此刻正在绘制的内容”（内容已应用）；是否已上屏仍以 ShownFrameKey 回执为准。
	// 白板/PPT/桌面切换或翻页时变化（按发布点采样，同一批命令的中间身份可能合并）；视口平移不改变身份。
	struct CanvasContentIdentity
	{
		Bridge::Workspace workspace = Bridge::Workspace::Desktop;
		std::array<std::uint8_t, 16> workspaceGuid = {};
		std::array<std::uint8_t, 16> pageGuid = {};
		std::uint64_t deviceKey = 0;
		std::size_t pageIndex = 0;
		// 当前页存在该设备画布；无文档或当前页没有该设备画布时为 false。
		bool canvasAvailable = false;
		friend bool operator==(const CanvasContentIdentity&, const CanvasContentIdentity&) = default;
	};

	// 与 Bridge::SelectionUsesAuxiliaryOutput 等价，只是从画布性质而不是工作区得出。
	[[nodiscard]] constexpr bool CanvasSelectionUsesAuxiliaryOutput(const CanvasFrameTraits& traits,
		bool selectionMode, bool auxiliaryAvailable) noexcept
	{
		return selectionMode && !traits.selectionKeepsPrimaryOutput && auxiliaryAvailable;
	}

	// 选择态是穿透给下方应用的“电脑操作”（桌面/PPT）：这些帧不计入设备性能看板。
	// 单窗口 ULW 下主窗仍负责输出，但同样是穿透选择态。
	[[nodiscard]] constexpr bool CanvasSelectionIsPassThrough(const CanvasFrameTraits& traits,
		bool selectionMode) noexcept
	{
		return selectionMode && !traits.selectionKeepsPrimaryOutput;
	}
}
