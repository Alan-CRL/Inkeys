#pragma once

#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace Inkeys::Window::Detail
{
	enum class FailureEdge { None, Failed, Recovered };

	[[nodiscard]] constexpr FailureEdge RecordFailureEdge(bool& active, bool failed) noexcept
	{
		if (active == failed) return FailureEdge::None;
		active = failed;
		return failed ? FailureEdge::Failed : FailureEdge::Recovered;
	}

	struct WhiteboardWindowEvent
	{
		std::string_view event;
		std::uint64_t tx;
		std::string_view state, result, from, to, shown, hidden;
		bool taskbar, fullscreen;
		std::string_view settingOwner;
		std::int64_t elapsedMs;
	};

	[[nodiscard]] inline std::string FormatWhiteboardWindowEvent(const WhiteboardWindowEvent& event)
	{
		return std::format("[WhiteboardWindow] event={} tx={} state={} result={} from={} to={} shown=[{}] hidden=[{}] "
			"taskbar={} fullscreen={} setting={}{} elapsedMs={}", event.event, event.tx, event.state, event.result,
			event.from, event.to, event.shown, event.hidden, event.taskbar ? "present" : "absent", event.fullscreen ? 1 : 0,
			event.settingOwner.empty() ? "none" : "owner:", event.settingOwner, event.elapsedMs);
	}

	struct WindowSnapshotDraw3Input
	{
		std::wstring_view workspace;
		std::wstring_view backend;
		bool running = false;
		bool selectionMode = false;
		bool presentationInputReady = false;
		std::uint64_t downPublished = 0;
		std::uint64_t movePublished = 0;
		std::uint64_t terminalPublished = 0;
	};

	// 纯格式化与窗口 API 隔离，生产日志和无窗口测试共享同一实现。
	template<class Snapshot>
	[[nodiscard]] std::wstring FormatDiagnosticSnapshot(const Snapshot& snapshot,
		const WindowSnapshotDraw3Input& input)
	{
		std::wstring line = std::format(L"[WindowSnapshot] env={} overlayTopmost={} whiteboardMode={} minimized={}",
			std::wstring(snapshot.environment.begin(), snapshot.environment.end()),
			snapshot.overlayTopmost, snapshot.whiteboardMode, snapshot.minimized);
		const auto appendWindow = [&](std::wstring_view role, const auto& window)
		{
			line += std::format(L" {}={{hwnd=0x{:X} generation={} owner=0x{:X} visible={} iconic={} topmost={} rect=({},{},{},{})}}",
				role, reinterpret_cast<std::uintptr_t>(window.hwnd), window.generation,
				reinterpret_cast<std::uintptr_t>(window.owner), window.visible, window.iconic, window.topmost,
				window.bounds.left, window.bounds.top, window.bounds.right, window.bounds.bottom);
		};
		appendWindow(L"Root", snapshot.root);
		appendWindow(L"Bar", snapshot.bar);
		appendWindow(L"Drawpad", snapshot.drawpad);
		appendWindow(L"DrawpadPresentation", snapshot.drawpadPresentation);
		appendWindow(L"Whiteboard", snapshot.whiteboard);
		appendWindow(L"MagnifierHost", snapshot.magnifierHost);

		const auto appendTarget = [&](std::wstring_view key, const auto& target)
		{
			line += std::format(L" {}.hwnd=0x{:X} {}.pid={} {}.class=\"",
				key, reinterpret_cast<std::uintptr_t>(target.hwnd), key, target.processId, key);
			// 外部类名放在带引号的单行字段内。
			for (const wchar_t ch : target.className)
			{
				switch (ch)
				{
				case L'\r': line += L"\\r"; break;
				case L'\n': line += L"\\n"; break;
				case L'"':
				case L'\\': line += L'\\'; [[fallthrough]];
				default: line += ch; break;
				}
			}
			line += L'"';
		};
		appendTarget(L"foreground", snapshot.foreground);
		line += std::format(L" foreground.sameProcess={} cursor.valid={} cursor.position=({},{})",
			snapshot.foregroundIsCurrentProcess, snapshot.cursorPositionValid, snapshot.cursor.x, snapshot.cursor.y);
		appendTarget(L"hit", snapshot.hit);
		line += std::format(L" hit.rootOwner=0x{:X}", reinterpret_cast<std::uintptr_t>(snapshot.hitRootOwner));
		line += std::format(L" draw3.workspace={} draw3.backend={} draw3.running={} draw3.selectionMode={} "
			L"draw3.presentationInputReady={} draw3.inputDownPublished={} draw3.inputMovePublished={} draw3.inputTerminalPublished={}",
			input.workspace, input.backend, input.running, input.selectionMode, input.presentationInputReady,
			input.downPublished, input.movePublished, input.terminalPublished);
		return line;
	}
}
